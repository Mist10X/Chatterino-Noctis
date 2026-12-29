// SPDX-FileCopyrightText: 2023 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "providers/recentmessages/Api.hpp"

#include "Application.hpp"
#include "common/network/NetworkRequest.hpp"
#include "common/network/PublicContentPath.hpp"
#ifdef NOCTIS_PUBLIC_RELAY
#    include "common/network/PublicServerAccess.hpp"
#    include "common/StartupDiagnostics.hpp"
#    include "controllers/accounts/AccountController.hpp"
#    include "providers/twitch/TwitchAccount.hpp"
#endif
#include "common/network/NetworkResult.hpp"
#include "common/network/ServiceHealth.hpp"
#include "common/QLogging.hpp"
#include "common/UiLanguage.hpp"
#include "messages/Message.hpp"
#include "providers/recentmessages/Impl.hpp"
#include "providers/recentmessages/RetryPolicy.hpp"
#include "singletons/Settings.hpp"
#include "util/PostToThread.hpp"

#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QRandomGenerator>
#include <QSet>
#include <QTimeZone>
#include <QUrlQuery>

#include <algorithm>
#include <set>

namespace chatterino::recentmessages {

using namespace recentmessages::detail;

namespace {

using Time = std::chrono::system_clock::time_point;
constexpr qint64 CheckGapMs = 5 * 60 * 1000;
constexpr qint64 MaxLookbackMs = 24 * 60 * 60 * 1000;
constexpr qint64 EndOfYear9999Ms = 253402300800000LL;
constexpr qsizetype MaxRawBytes = 8 * 1024 * 1024;

int historyTimeout()
{
#ifdef NOCTIS_PUBLIC_RELAY
    if (noctis::publicServerCredential() || noctis::publicServerLeasePending())
        return 15000;
#endif
    return 8000;
}

struct Window {
    qint64 from;
    qint64 to;
};

struct RequestState {
    QString name;
#ifdef NOCTIS_PUBLIC_RELAY
    QString accountId;
#endif
    std::weak_ptr<Channel> channel;
    ResultCallback loaded;
    ErrorCallback failed;
    std::function<void()> onTransportFailure;
    QUrl primary;
    QString backup;
    QString raw;
    std::optional<Time> after;
    qint64 cutoff;
    int limit;
    bool startup = false;
    int probeLimit = 0;
    qsizetype rawDelivered = 0;
    bool transportFailed = false;
    bool partial = false;
    bool rmAnswered = false;
    int retries = 0;
    std::set<qint64> timestamps;
    QSet<QString> ids;
    QSet<QString> deleted;
    QHash<QString, qint64> clearedUsers;
    qint64 clearedAll = 0;
    std::optional<Window> search;
};

using State = std::shared_ptr<RequestState>;

qint64 milliseconds(Time time)
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(time.time_since_epoch()).count();
}

Time timePoint(qint64 ms)
{
    return Time(std::chrono::milliseconds(ms));
}

qint64 serverTime(const Communi::IrcMessage &row)
{
    const auto tags = row.tags();
    const auto sent = tags.getOrEmpty("tmi-sent-ts").toLongLong();
    return sent > 0 ? sent : tags.getOrEmpty("rm-received-ts").toLongLong();
}

bool isChat(const Communi::IrcMessage &row, const QString &name)
{
    return row.command() == QStringLiteral("PRIVMSG") &&
           row.parameter(0).compare(QStringLiteral("#") + name, Qt::CaseInsensitive) == 0 &&
           !row.tags().getOrEmpty("id").isEmpty();
}

Window allowedWindow(const RequestState &state)
{
    const auto earliest = state.cutoff - MaxLookbackMs;
    return {state.after ? std::max(milliseconds(*state.after), earliest) : earliest,
            state.cutoff};
}

// Fast channels can lose hundreds of lines in a minute. Estimate their usual
// cadence only from real messages, without including startup/reconnect bounds.
qint64 verificationGap(const std::set<qint64> &times, Window bounds)
{
    auto it = times.upper_bound(bounds.from);
    if (it == times.end() || *it >= bounds.to)
        return CheckGapMs;
    auto previous = *it++;
    std::vector<qint64> intervals;
    for (; it != times.end() && *it < bounds.to; ++it)
    {
        intervals.push_back(*it - previous);
        previous = *it;
    }
    if (intervals.size() < 20)
        return CheckGapMs;
    const auto median = intervals.begin() + intervals.size() / 2;
    std::nth_element(intervals.begin(), median, intervals.end());
    return std::clamp<qint64>(*median * 8, 60000, CheckGapMs);
}

// A short, dense startup page can be a truncated prefix or have holes smaller
// than the normal silence threshold. Check only the boundary once, without
// escalating an inconclusive overlap check to retries or a full log download.
std::optional<Window> boundaryCheck(const RequestState &state)
{
    if (state.timestamps.empty() || state.ids.size() >= state.limit ||
        state.backup.isEmpty())
        return {};
    const auto bounds = allowedWindow(state);
    if (state.after)
    {
        if (bounds.to - bounds.from < 5000)
            return {};
        return Window{std::max(bounds.from, bounds.to - 120000), bounds.to};
    }
    if (!state.startup || state.ids.size() < 4 || state.ids.size() > 64 ||
        *state.timestamps.begin() < bounds.to - 120000 ||
        *state.timestamps.rbegin() < bounds.to - 30000)
        return {};
    return Window{bounds.to - 120000, bounds.to};
}

// A silence warrants verification, never a warning by itself. Check internal
// gaps and the tail; a page's truncated startup head is not a gap.
std::optional<Window> suspectWindow(const RequestState &state)
{
    const auto bounds = allowedWindow(state);
    const auto minGap = verificationGap(state.timestamps, bounds);
    std::optional<Window> missing;
    std::optional<qint64> previous;
    if (state.after || (!state.timestamps.empty() && *state.timestamps.begin() <= bounds.from))
        previous = bounds.from;
    const auto observe = [&](qint64 at) {
        if (previous && at - *previous >= minGap)
        {
            if (missing)
                missing->to = at;
            else
                missing = Window{*previous, at};
        }
        previous = at;
    };
    for (auto at : state.timestamps)
        if (at > bounds.from && at < bounds.to)
            observe(at);
    observe(bounds.to);
    return missing;
}

void warnPartial(const ChannelPtr &channel)
{
    channel->addSystemMessage(uiText("Message history service recovering, there may be gaps in the message history."));
}

#ifdef NOCTIS_PUBLIC_RELAY
QString signedInAccount()
{
    if (getApp()->isTest())
        return {};
    const auto account = getApp()->getAccounts()->twitch.getCurrent();
    return account && !account->isAnon() ? account->getUserId() : QString{};
}
#endif

ChannelPtr active(const State &state)
{
    if (isAppAboutToQuit())
        return {};
    auto channel = state->channel.lock();
    if (!channel)
        return {};
    bool cancelled = !getSettings()->loadTwitchMessageHistoryOnConnect;
#ifdef NOCTIS_PUBLIC_RELAY
    // Never let an old request select a mirror or use a server lease belonging
    // to the next signed-in account. Anonymous startup may finish after login.
    cancelled |= !state->accountId.isEmpty() && state->accountId != signedInAccount();
#endif
    if (cancelled)
    {
        state->failed();
        return {};
    }
    return channel;
}

void finalFailure(const State &state, bool retryOnAccess)
{
    if (!state->ids.empty())
        return;
#ifdef NOCTIS_PUBLIC_RELAY
    startupdiag::historyError(state->name);
#endif
    if (retryOnAccess && state->onTransportFailure)
        state->onTransportFailure();
}

#ifdef NOCTIS_PUBLIC_RELAY
qsizetype deliveredRows(const std::vector<MessagePtr> &messages)
{
    return std::count_if(messages.begin(), messages.end(), [](const auto &message) {
        return message->channelNotice != Message::ChannelNotice::ChatDateDivider;
    });
}
#endif

bool retryLater(const State &state, const NetworkResult &result,
                std::function<void()> retry)
{
    const auto delay = historyRetryDelayMs(result, state->retries, QDateTime::currentDateTimeUtc());
    if (!delay)
        return false;
    ++state->retries;
    QTimer::singleShot(*delay + QRandomGenerator::global()->bounded(400),
                       std::move(retry));
    return true;
}

void deliverRaw(const State &state, const std::shared_ptr<QJsonArray> &lines, qsizetype offset)
{
    auto channel = active(state);
    if (!channel)
        return;
    QJsonArray batch;
    const auto end = std::min(lines->size(), offset + 48);
    for (; offset < end; ++offset)
        batch.append(lines->at(offset));
    auto rows = parseRecentMessages({{"messages", batch}});
    auto messages = buildRecentMessages(rows, channel.get(), false);
    const bool last = end == lines->size();
#ifdef NOCTIS_PUBLIC_RELAY
    state->rawDelivered += deliveredRows(messages);
    if (last)
        startupdiag::historyPage(state->name, 2, lines->size(), state->rawDelivered);
#endif
    state->loaded(messages, true, last);
    if (!last)
        QTimer::singleShot(0, [state, lines, end] { deliverRaw(state, lines, end); });
}

// Parse on a network worker. Mirrors may ignore order, bounds or row limit.
// Carry moderation information across delivery slices.
QJsonArray rawRows(const QByteArray &body, const QString &name, Window range,
                   int limit, QSet<QString> seen, QSet<QString> deleted,
                   QHash<QString, qint64> clearedUsers, qint64 clearedAll)
{
    struct Row {
        qint64 at;
        QString id;
        QString uid;
        QByteArray data;
    };
    std::vector<Row> valid;
    if (body.size() > MaxRawBytes)
        return {};
    qsizetype start = 0;
    while (start < body.size())
    {
        auto newline = body.indexOf('\n', start);
        if (newline < 0)
            newline = body.size();
        auto line = QByteArrayView(body).sliced(start, newline - start);
        if (line.endsWith('\r'))
            line.chop(1);
        start = newline + 1;
        if (!line.startsWith('@') || line.size() > 16384)
            continue;
        auto data = line.toByteArray();
        std::unique_ptr<Communi::IrcMessage> row(Communi::IrcMessage::fromData(data, nullptr));
        if (!row || row->parameter(0).compare(QStringLiteral("#") + name, Qt::CaseInsensitive) != 0)
            continue;
        const auto tags = row->tags();
        const auto at = serverTime(*row);
        if (row->command() == QStringLiteral("CLEARMSG"))
        {
            deleted.insert(tags.getOrEmpty("target-msg-id"));
            continue;
        }
        if (row->command() == QStringLiteral("CLEARCHAT"))
        {
            const auto uid = tags.getOrEmpty("target-user-id");
            if (!uid.isEmpty())
                clearedUsers[uid] = std::max(clearedUsers.value(uid), at);
            else if (row->parameters().size() == 1)
                clearedAll = std::max(clearedAll, at);
            continue;
        }
        if (!isChat(*row, name) || at <= range.from || at >= range.to)
            continue;
        const auto id = tags.getOrEmpty("id");
        if (seen.contains(id))
            continue;
        seen.insert(id);
        // Append canonical tags last. Raw chat must never trigger live IRC logic.
        const auto tagEnd = data.indexOf(' ');
        data.insert(tagEnd, ";historical=1;rm-received-ts=" + QByteArray::number(at));
        valid.push_back({at, id, tags.getOrEmpty("user-id"), std::move(data)});
    }
    std::stable_sort(valid.begin(), valid.end(), [](const Row &a, const Row &b) {
        return a.at < b.at;
    });
    QJsonArray lines;
    const auto first = valid.size() > size_t(limit) ? valid.size() - size_t(limit) : 0;
    for (size_t i = first; i < valid.size(); ++i)
    {
        auto &row = valid[i];
        if (deleted.contains(row.id) || row.at <= clearedAll || row.at <= clearedUsers.value(row.uid))
            row.data.insert(1, "rm-deleted=1;");
        lines.append(QString::fromUtf8(row.data));
    }
    return lines;
}

void requestRaw(const State &state, Window range)
{
    if (!active(state))
        return;
    QUrl url(state->raw.arg(state->name));
    QUrlQuery query(url);
    query.addQueryItem("raw", {});
    query.addQueryItem("reverse", "true");
    query.addQueryItem("limit", QString::number(state->limit));
    const auto utc = [](qint64 ms) {
        return QDateTime::fromMSecsSinceEpoch(ms, QTimeZone::utc()).toString(Qt::ISODateWithMs);
    };
    query.addQueryItem("from", utc(range.from));
    query.addQueryItem("to", utc(range.to));
    url.setQuery(query);
    NetworkRequest(url).timeout(historyTimeout()).followRedirects(false)
        .attribute(noctis::PublicContentAttribute,int(noctis::PublicContentKind::History))
        .header("Accept", "text/plain").concurrent()
        .onSuccess([state, range](const NetworkResult &result) {
            auto lines = std::make_shared<QJsonArray>(
                rawRows(result.getData(), state->name, range, state->limit, state->ids,
                        state->deleted, state->clearedUsers, state->clearedAll));
            postToThread([state, lines] {
                auto channel = active(state);
                if (!channel)
                    return;
                if (lines->empty() && state->partial)
                {
                    finalFailure(state, state->transportFailed);
                    warnPartial(channel);
                }
                deliverRaw(state, lines, 0);
            });
        })
        .onError([state, range](const NetworkResult &result) {
            postToThread([state, range, result] {
                if (auto channel = active(state))
                {
                    if (retryLater(state, result, [state, range] { requestRaw(state, range); }))
                        return;
                    if (!state->rmAnswered)
                        servicehealth::failed(servicehealth::History,
                            constructRecentMessagesUrl(state->name, 1, {}, {}), result);
                    if (state->partial)
                        warnPartial(channel);
                    finalFailure(state, servicehealth::relevant(result));
                    state->failed();
                }
            });
        }).execute();
}

void requestHistory(const State &state, bool backup);

struct HistoryResponse {
    State state;
    NetworkResult result;
    bool backup;
    bool success;
    bool partial;
    bool valid;
    qsizetype received;
};

void deliverHistoryPage(const HistoryResponse &response, qsizetype initialCount,
                        const ChannelPtr &channel, std::vector<MessagePtr> messages)
{
    const auto &[state, result, backup, success, partial, valid, received] = response;
    if (backup)
        std::erase_if(messages, [](const auto &m) {
            return m->id.isEmpty() || !m->serverReceivedTime.isValid();
        });
#ifdef NOCTIS_PUBLIC_RELAY
    startupdiag::historyPage(state->name, backup ? 1 : 0, received, deliveredRows(messages));
#endif
    if (backup && state->probeLimit > 0)
    {
        state->loaded(messages, true, true);
        return;
    }
    auto missing = suspectWindow(*state);
    if (backup && missing && state->search)
    {
        missing->from = std::max(missing->from, state->search->from);
        missing->to = std::min(missing->to, state->search->to);
        if (missing->from >= missing->to)
            missing.reset();
    }
    // JOIN/ROOMSTATE/NOTICE may occupy an entire apparently successful page.
    // Those events say nothing about coverage of actual chat messages.
    const bool noChat = state->timestamps.empty();
    const bool added = state->ids.size() > initialCount;
    // An optional source failing to confirm a lull cannot turn a successful
    // primary response into a known outage. Keep that separate from deciding
    // whether the final available source is worth asking.
    state->partial = backup ? state->partial && (partial || !valid || !added)
                            : partial || !valid;
    if (!backup && !state->partial && !missing && !noChat)
    {
        missing = boundaryCheck(*state);
        if (missing)
            state->probeLimit = std::min(state->limit, 96);
    }
    const bool verify = partial || !valid || state->partial || missing || noChat;
    const bool tryBackup = !backup && verify && !state->backup.isEmpty();
    const bool tryRaw = verify && !tryBackup && !state->raw.isEmpty();
    qCDebug(chatterinoRecentMessages) << "Recent history" << state->name
        << (backup ? "backup" : "primary") << "rows" << messages.size()
        << "partial" << state->partial << "checking another source" << (tryBackup || tryRaw);
    if (tryBackup || tryRaw)
    {
        state->loaded(messages, backup, false);
        if (!backup)
            state->search = missing;
        if (tryBackup)
            QTimer::singleShot(0, [state] { requestHistory(state, true); });
        else
        {
            const auto target = missing.value_or(state->search.value_or(allowedWindow(*state)));
            QTimer::singleShot(0, [state, target] { requestRaw(state, target); });
        }
        return;
    }
    if (!state->rmAnswered && !success)
        servicehealth::failed(servicehealth::History, backup
            ? constructRecentMessagesUrl(state->name, 1, {}, {}, state->backup)
            : constructRecentMessagesUrl(state->name, 1, {}, {}), result);
    if (state->partial)
    {
        finalFailure(state, state->transportFailed);
        warnPartial(channel);
    }
    state->loaded(messages, backup, true);
}

// These fields are read once while decoding each row. Backup sort compares
// resolved timestamps instead of converting both IRC tags for every comparison.
struct HistoryRowFields {
    QString id;
    qint64 time;
    bool chat;
};
using PageFields = QHash<const Communi::IrcMessage *, HistoryRowFields>;

void buildHistoryPage(const HistoryResponse &response, const ChannelPtr &channel,
                      const PageFields &fields, std::vector<Communi::IrcMessage *> parsed)
{
    const auto &state = response.state;
    const bool backup = response.backup;
    if (backup || std::all_of(parsed.begin(), parsed.end(), [&](const auto *row) {
            return fields.constFind(row)->chat;
        }))
    {
        // Prefer Twitch time even when a relay received a batch out of order.
        // Do not reorder moderation notifications relative to their targets.
        const auto earlier = [&](const auto *a, const auto *b) {
            return fields.constFind(a)->time < fields.constFind(b)->time;
        };
        if (!std::is_sorted(parsed.begin(), parsed.end(), earlier))
            std::stable_sort(parsed.begin(), parsed.end(), earlier);
    }
    if (backup)
    {
        // A missing message can be followed by a removal on either mirror.
        // Apply those flags only after the whole page has been read.
        for (auto *row : parsed)
        {
            const auto &info = *fields.constFind(row);
            if (state->deleted.contains(info.id) || info.time <= state->clearedAll ||
                info.time <= state->clearedUsers.value(row->tags().getOrEmpty("user-id")))
                row->setTag(QStringLiteral("rm-deleted"), QStringLiteral("1"));
        }
        // Some mirrors ignore the query limit. An optional check must never
        // push already received rows out of a user's configured history size.
        const auto limit = state->probeLimit > 0
            ? std::min<qsizetype>(state->probeLimit, state->limit - state->ids.size())
            : state->limit;
        if (parsed.size() > size_t(limit))
        {
            const auto keep = parsed.end() - limit;
            for (auto it = parsed.begin(); it != keep; ++it)
                (*it)->deleteLater();
            parsed.erase(parsed.begin(), keep);
        }
    }
    const auto initialCount = state->ids.size();
    QSet<QString> unseenIds;
    unseenIds.reserve(static_cast<qsizetype>(parsed.size()));
    for (const auto *row : parsed)
    {
        const auto &info = *fields.constFind(row);
        const auto &id = info.id;
        if (!id.isEmpty())
            unseenIds.insert(id);
        if (info.chat)
        {
            state->ids.insert(id);
            state->timestamps.insert(info.time);
        }
    }
    // Keep an overlap check on Twitch time when the local clock lags behind.
    if (state->startup && !backup && !state->timestamps.empty())
    {
        const auto newest = *state->timestamps.rbegin();
        if (newest >= state->cutoff)
            state->cutoff = newest + 1;
    }
    // Live IRC can win the race with either HTTP response. Preserve coverage
    // evidence, but only look for IDs from this page in the channel buffer.
    if (!unseenIds.isEmpty())
    {
        const auto pageIds = unseenIds.size();
        for (const auto &message : channel->getMessageSnapshot())
        {
            if (unseenIds.remove(message->id) && unseenIds.isEmpty())
                break;
        }
        if (unseenIds.size() != pageIds)
        {
            std::erase_if(parsed, [&](auto *row) {
                const auto &id = fields.constFind(row)->id;
                if (id.isEmpty() || unseenIds.contains(id))
                    return false;
                row->deleteLater();
                return true;
            });
        }
    }
    buildRecentMessagesAsync(std::move(parsed), !backup,
        [state] { return active(state); },
        [response, initialCount](const ChannelPtr &current, std::vector<MessagePtr> messages) {
            deliverHistoryPage(response, initialCount, current, std::move(messages));
        });
}

void handleResponse(const State &state, bool backup, bool success, const NetworkResult &result)
{
    auto channel = active(state);
    if (!channel)
        return;
    const auto status = result.status().value_or(0);
    const bool optional = backup && state->probeLimit > 0;
    if (!optional && retryLater(state, result, [state, backup] { requestHistory(state, backup); }))
        return;
    const auto root = result.parseJson();
    const auto error = root.value("error_code").toString();
    const bool partial = error == QStringLiteral("channel_not_joined");
    const bool refused = status == 401 || status == 403 || status == 429 ||
                         (!error.isEmpty() && !partial);
    // A backup 404 without an opt-out only says that mirror lacks the
    // channel. It can still be present on the independent interval source.
    const bool absentOnBackup = backup && status == 404 && error.isEmpty();
    if (refused || (!success && !partial && !absentOnBackup && !servicehealth::relevant(result)))
    {
        if (optional)
        {
            state->loaded({}, true, true);
            return;
        }
        if (!backup)
            channel->addSystemMessage(uiText("Message history service unavailable (Error: %1)")
                                          .arg(error.isEmpty() ? result.formatError() : error));
        else if (state->partial)
            warnPartial(channel);
        finalFailure(state, false);
        state->failed();
        return;
    }
    const bool valid = (success || partial) && root.value("messages").isArray();
    state->transportFailed |= !valid && (success || servicehealth::relevant(result));
    if (valid)
    {
        state->rmAnswered = true;
        servicehealth::success(servicehealth::History);
    }
    auto lines = valid ? root.value("messages").toArray() : QJsonArray{};
    const auto received = lines.size();
    auto fields = std::make_shared<PageFields>();
    fields->reserve(lines.size());
    auto keep = [state, backup, fields, range = state->search.value_or(allowedWindow(*state)),
                 batchIds = QSet<QString>{}](auto *row) mutable {
        const auto at = serverTime(*row);
        const bool chat = isChat(*row, state->name);
        const bool wrongChannel = row->parameter(0).startsWith(u'#') &&
            row->parameter(0).mid(1).compare(state->name, Qt::CaseInsensitive) != 0;
        // The initial request has no "before". Its start time on this PC is
        // not an upper bound on Twitch's clock, or on rows sent in flight.
        const bool outsideReconnect = !state->startup && at > 0 &&
            ((state->after && at <= milliseconds(*state->after)) || at >= state->cutoff);
        bool discard = wrongChannel || outsideReconnect ||
            (backup && (!chat || at <= range.from || at >= range.to));
        auto id = row->tags().getOrEmpty("id");
        if (!wrongChannel && !outsideReconnect)
        {
            if (row->command() == QStringLiteral("CLEARMSG"))
                state->deleted.insert(row->tags().getOrEmpty("target-msg-id"));
            if (row->command() == QStringLiteral("CLEARCHAT"))
            {
                const auto uid = row->tags().getOrEmpty("target-user-id");
                if (!uid.isEmpty())
                    state->clearedUsers[uid] = std::max(state->clearedUsers.value(uid), at);
                else if (row->parameters().size() == 1)
                    state->clearedAll = std::max(state->clearedAll, at);
            }
        }
        if (chat)
        {
            discard |= at <= 0 || at >= EndOfYear9999Ms ||
                       batchIds.contains(id) || state->ids.contains(id);
            if (!discard)
            {
                batchIds.insert(id);
                row->setTag(QStringLiteral("historical"), QStringLiteral("1"));
                row->setTag(QStringLiteral("rm-received-ts"), QString::number(at));
            }
        }
        if (!discard)
        {
            fields->insert(row, {std::move(id), at, chat});
        }
        return !discard;
    };
    parseRecentMessagesAsync(std::move(lines),
        [state] { return active(state); }, std::move(keep),
        [fields, response = HistoryResponse{state, result, backup, success, partial, valid, received}](
            const ChannelPtr &current, std::vector<Communi::IrcMessage *> parsed) {
            buildHistoryPage(response, current, *fields, std::move(parsed));
        });
}

void requestHistory(const State &state, bool backup)
{
    if (!active(state))
        return;
    const auto after = backup && state->search
        ? std::optional<Time>(timePoint(state->search->from)) : state->after;
    const auto before = timePoint(state->search ? state->search->to : state->cutoff);
    const int limit = state->probeLimit > 0 ? state->probeLimit : state->limit;
    const auto url = backup
        ? constructRecentMessagesUrl(state->name, limit, after, before, state->backup)
        : state->primary;
    NetworkRequest(url).timeout(historyTimeout())
        .attribute(noctis::PublicContentAttribute,int(noctis::PublicContentKind::History))
        .onSuccess([state, backup](const NetworkResult &result) {
            postToThread([state, backup, result] {
                handleResponse(state, backup, true, result);
            });
        })
        .onError([state, backup](const NetworkResult &result) {
            postToThread([state, backup, result] {
                handleResponse(state, backup, false, result);
            });
        }).execute();
}

}  // namespace

void load(const QString &channelName, std::weak_ptr<Channel> channelPtr,
          ResultCallback onLoaded, ErrorCallback onError, int limit,
          std::optional<Time> after, std::optional<Time> before, bool jitter,
          std::function<void()> onTransportFailure)
{
    auto state = std::make_shared<RequestState>();
    state->name = channelName;
#ifdef NOCTIS_PUBLIC_RELAY
    state->accountId = signedInAccount();
#endif
    state->channel = std::move(channelPtr);
    state->loaded = std::move(onLoaded);
    state->failed = std::move(onError);
    state->onTransportFailure = std::move(onTransportFailure);
    state->startup = !after && !before;
    state->limit = std::clamp(limit, 1, 10000);
    state->primary = constructRecentMessagesUrl(channelName, state->limit, after, before);
    state->after = after;
    state->cutoff = milliseconds(before.value_or(std::chrono::system_clock::now()));
    const auto alternative = fallbackRecentMessagesApiUrlTemplate();
    if (alternative != recentMessagesApiUrlTemplate())
        state->backup = alternative;
    // Custom primaries never contact unspecified production mirrors.
    state->raw = qEnvironmentVariableIsEmpty("CHATTERINO2_RECENT_MESSAGES_URL")
        ? QStringLiteral("https://logs.zonian.dev/channel/%1")
        : qEnvironmentVariable("CHATTERINO2_RECENT_MESSAGES_RAW_URL");
    const int delayMs = jitter ? std::rand() % 100 : 0;
    QTimer::singleShot(delayMs, [state] { requestHistory(state, false); });
}

}  // namespace chatterino::recentmessages
