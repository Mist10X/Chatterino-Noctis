// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "providers/twitch/PublicChatLogs.hpp"

#include "common/network/NetworkRequest.hpp"
#include "common/network/NetworkResult.hpp"
#include "messages/Message.hpp"
#include "providers/twitch/TwitchBadge.hpp"

#include <IrcMessage>
#include <QCache>
#include <QDateTime>
#include <QElapsedTimer>
#include <QHash>
#include <QJsonArray>
#include <QPointer>
#include <QSet>
#include <QTimer>
#include <QTimeZone>
#include <QUrl>

#include <algorithm>
#include <deque>
#include <memory>
#include <utility>
#include <vector>

namespace chatterino::publiclogs {

namespace {

// The mirrors keep different stretches of time, so every page asks all of them.
QStringList &mirrors()
{
    static QStringList list{
        QStringLiteral("https://logs.zonian.dev"),
        QStringLiteral("https://logs.twitchmetrics.xyz"),
        QStringLiteral("https://logs.spanix.team"),
    };
    return list;
}
qint64 SPACING_MS = 1500;
constexpr qint64 COOLDOWN_MS = 30000;
// A mirror that failed or kept a page waiting is left out for a while so one
// unavailable service cannot slow every page.
constexpr qint64 COLD_MS = 30 * 60 * 1000;
// Once one mirror has answered, a page waits this long for the others. The
// working mirrors answer within a second of each other (measured 31.10:
// 0.4 s and 0.8 s); a slow one (14 s) would not make the timeout anyway.
constexpr int GRACE_MS = 800;
// A prefetched newest page is handed out for this long.
constexpr qint64 PREFETCH_FRESH_MS = 90 * 1000;
constexpr int REQUEST_TIMEOUT_MS = 8000;
// A page that waited this long for its turn gives up on that mirror.
constexpr qint64 PAGE_DEADLINE_MS = 25000;

qint64 nowMs()
{
    static const QElapsedTimer clock = [] {
        QElapsedTimer timer;
        timer.start();
        return timer;
    }();
    return clock.elapsed();
}

/// One service: one request at a time, spaced, held back after a 429/503.
struct Host {
    bool busy = false;
    bool waiting = false;
    qint64 nextAt = 0;
    qint64 coldUntil = 0;
    std::deque<std::function<void()>> queue;
};

std::deque<Host> &hosts()
{
    static std::deque<Host> list(size_t(mirrors().size()));
    return list;
}

Host &host(size_t index)
{
    return hosts()[index];
}

void pump(size_t index)
{
    auto &h = host(index);
    if (h.busy || h.waiting || h.queue.empty())
    {
        return;
    }
    const auto wait = h.nextAt - nowMs();
    if (wait > 0)
    {
        h.waiting = true;
        // Precise: a coarse timer may fire a little early.
        QTimer::singleShot(int(wait), Qt::PreciseTimer, [index] {
            host(index).waiting = false;
            pump(index);
        });
        return;
    }
    auto job = std::move(h.queue.front());
    h.queue.pop_front();
    h.busy = true;
    h.nextAt = nowMs() + SPACING_MS;
    job();
}

void release(size_t index, bool throttled)
{
    auto &h = host(index);
    h.busy = false;
    if (throttled)
    {
        h.nextAt = std::max(h.nextAt, nowMs() + COOLDOWN_MS);
    }
    pump(index);
}

// Opt-outs seen this session: not asked again, through any mirror.
QSet<QString> &refusedUsers()
{
    static QSet<QString> users;
    return users;
}

QSet<QString> &refusedChannels()
{
    static QSet<QString> channels;
    return channels;
}

bool isRefused(const QString &userId, const QString &channel)
{
    return refusedUsers().contains(userId) ||
           refusedChannels().contains(channel);
}

QString utcText(qint64 ms)
{
    return QDateTime::fromMSecsSinceEpoch(ms, QTimeZone::UTC)
        .toString(QStringLiteral("yyyy-MM-dd'T'HH:mm:ss.zzz'Z'"));
}

struct Page {
    QString userId;
    QString login;
    QString channel;
    qint64 untilMs = 0;
    bool hasCursor = false;
    qint64 beforeMs = 0;
    QString beforeId;
    QPointer<QObject> caller;
    bool hasCaller = false;
    PageCallback callback;
    int fetchLimit = PAGE_SIZE + 2;
    bool sampleCount = false;
    std::vector<std::pair<QPointer<QObject>, PageCallback>> countListeners;
    qint64 deadline = 0;

    size_t pending = 0;
    // Mirrors this page still waits for (by index).
    std::vector<bool> waitingOn;
    bool finished = false;
    bool graceArmed = false;
    bool tagsOnly = false;
    QSet<QString> wanted;
    QSet<QString> emotesDelivered;
    size_t answered = 0;
    size_t failures = 0;
    bool refused = false;
    QHash<QString, QJsonObject> rows;
    // The newest "oldest row" among the mirrors that returned a full page:
    // below it a full mirror may hold rows this page has not seen.
    std::optional<qint64> horizon;
};

using PagePtr = std::shared_ptr<Page>;

void updateLateCount(const PagePtr &page);

bool beforeCursor(const Page &page, qint64 at, const QString &id)
{
    return !page.hasCursor || at < page.beforeMs ||
           (at == page.beforeMs && id < page.beforeId);
}

QJsonObject emptyResult(const Page &page)
{
    return {
        {"identity",
         QJsonObject{{"user_id", page.userId}, {"user", page.login}}},
        {"channel", page.channel},
        {"scope", "channel"},
        {"source", "public_logs"},
        {"status", "empty"},
        {"rows", QJsonArray{}},
        {"more", false},
        {"next_cursor", QJsonValue::Null},
    };
}

void deliver(const PagePtr &page, QJsonObject result)
{
    if (page->hasCaller && page->caller.isNull())
    {
        return;
    }
    if (page->callback)
    {
        auto callback = std::move(page->callback);
        page->callback = nullptr;
        callback(result);
    }
}

// Only keep a short, bounded window of IRC metadata already received for
// counts or history. Never use a user's present-day roles for an older row.
struct Decoration
{
    qint64 at;
    QJsonObject row;
};
QCache<QString, Decoration> decorations(4096);

struct LiveTags
{
    QString uid, room, badges, info;
};
QCache<QString, LiveTags> liveTags(32768);

QString decorationKey(const QString &uid, const QString &channel, const QString &id)
{
    return uid + u'#' + channel.toLower() + u'#' + id;
}

// Pagination can discard an older mirror's rows, but their exact IDs are
// still useful for restoring messages already present in the card.
void cacheRows(const PagePtr &page)
{
    const auto now = nowMs();
    for (const auto &row : page->rows)
    {
        const auto id = row.value("id").toString();
        QJsonObject data{{"user_id", page->userId}, {"channel", page->channel},
                         {"id", id}, {"badges", row.value("badges")},
                         {"badge_info", row.value("badge_info")}};
        if (!row.value("emotes").toString().isEmpty())
        {
            data.insert("emotes", row.value("emotes"));
            data.insert("text", row.value("text"));
        }
        const auto key = decorationKey(page->userId, page->channel, id);
        if (const auto *old = decorations.object(key))
        {
            if (data.value("badges").toString().isEmpty())
            {
                data.insert("badges", old->row.value("badges"));
                data.insert("badge_info", old->row.value("badge_info"));
            }
            if (!data.contains("emotes") && old->row.contains("emotes"))
            {
                data.insert("emotes", old->row.value("emotes"));
                data.insert("text", old->row.value("text"));
            }
        }
        decorations.insert(key, new Decoration{now, std::move(data)});
    }
}

// A text page and a badge lookup have different completion conditions.
// Stream exact matches without waiting for unrelated or throttled mirrors.
void sendTags(const PagePtr &page)
{
    if (!page->tagsOnly || !page->callback || page->caller.isNull() || page->refused ||
        isRefused(page->userId, page->channel))
        return;
    QJsonArray hits;
    for (auto it = page->wanted.begin(); it != page->wanted.end();)
    {
        const auto *item = decorations.object(decorationKey(page->userId, page->channel, *it));
        if (!item || nowMs() - item->at > PREFETCH_FRESH_MS ||
            (item->row.value("badges").toString().isEmpty() && !item->row.contains("emotes")))
        {
            ++it;
            continue;
        }
        if (item->row.value("badges").toString().isEmpty())
        {
            // An emote-only mirror must not mask a later badge result.
            if (!page->emotesDelivered.contains(*it))
            {
                hits.append(item->row);
                page->emotesDelivered.insert(*it);
            }
            ++it;
            continue;
        }
        hits.append(item->row);
        it = page->wanted.erase(it);
    }
    if (!hits.isEmpty())
        page->callback(QJsonObject{{"status", "found"}, {"rows", hits}});
}

void finish(const PagePtr &page)
{
    auto result = emptyResult(*page);
    if (page->refused || isRefused(page->userId, page->channel))
    {
        result.insert("status", "refused");
        result.insert("error", "refused");
        deliver(page, result);
        return;
    }
    if (page->answered == 0)
    {
        result.insert("status", "error");
        result.insert("error", "source_unavailable");
        deliver(page, result);
        return;
    }

    cacheRows(page);
    std::vector<QJsonObject> rows;
    rows.reserve(size_t(page->rows.size()));
    for (const auto &row : page->rows)
    {
        if (!page->horizon ||
            qint64(row.value("at_ms").toDouble()) >= *page->horizon)
        {
            rows.push_back(row);
        }
    }
    std::sort(rows.begin(), rows.end(), [](const auto &a, const auto &b) {
        const auto at = qint64(a.value("at_ms").toDouble());
        const auto bt = qint64(b.value("at_ms").toDouble());
        return at == bt ? a.value("id").toString() > b.value("id").toString()
                        : at > bt;
    });

    QJsonArray pageRows;
    for (size_t i = 0; i < rows.size() && i < size_t(PAGE_SIZE); ++i)
    {
        pageRows.append(rows[i]);
    }
    bool more = page->horizon.has_value() || rows.size() > size_t(PAGE_SIZE);
    result.insert("rows", pageRows);
    result.insert("status", pageRows.isEmpty() ? "empty" : "found");
    if (more && !pageRows.isEmpty())
    {
        const auto last = pageRows.last().toObject();
        result.insert("next_cursor",
                      QJsonObject{{"time_utc", last.value("time_utc")},
                                  {"id", last.value("id")}});
    }
    else if (more)
    {
        // A full page without a single usable row: never claim the end.
        more = false;
        result.insert("status", "error");
        result.insert("error", "cursor_stalled");
    }
    result.insert("more", more);
    // Keep an ID summary even for ordinary history pages: the next page can
    // contain messages missing from the original sample, including overlap.
    QJsonArray countIds;
    for (auto it = page->rows.cbegin();
         it != page->rows.cend() && countIds.size() < COUNT_LIMIT;
         ++it)
    {
        countIds.append(it.key());
    }
    result.insert("known_count", int(countIds.size()));
    result.insert("count_ids", countIds);
    result.insert("count_partial", page->failures > 0 ||
        (countIds.size() < COUNT_LIMIT && page->horizon.has_value()));
    // Some sources return fewer rows than requested or contain repeated IDs.
    // Verify a near-boundary sample with one older page; do not round 998 up.
    if (page->sampleCount && countIds.size() < COUNT_LIMIT &&
        page->horizon.has_value() && !rows.empty())
    {
        const auto &last = rows.back();
        result.insert("count_probe_cursor",
            QJsonObject{{"time_utc", last.value("time_utc")},
                        {"id", last.value("id")}});
    }
    if (page->failures > 0)
    {
        // Another mirror may hold rows in this range: not the end of history.
        result.insert("error", "partial_source");
    }
    deliver(page, result);
}

void read(Page &page, const QByteArray &body)
{
    int lines = 0;
    std::optional<qint64> oldest;
    for (const auto &line : body.split('\n'))
    {
        const auto trimmed = line.trimmed();
        if (trimmed.isEmpty())
        {
            continue;
        }
        if (++lines > page.fetchLimit)
            break;
        auto row = parseLine(trimmed, page.userId, page.channel);
        if (!row)
        {
            continue;
        }
        const auto at = qint64(row->value("at_ms").toDouble());
        oldest = oldest ? std::min(*oldest, at) : at;
        const auto id = row->value("id").toString();
        if (at > page.untilMs || !beforeCursor(page, at, id))
        {
            continue;
        }
        if (auto existing = page.rows.find(id); existing != page.rows.end())
        {
            // The fastest mirror may have stripped IRC tags.
            if (existing->value("badges").toString().isEmpty() &&
                !row->value("badges").toString().isEmpty())
            {
                existing->insert("badges", row->value("badges"));
                existing->insert("badge_info", row->value("badge_info"));
            }
            if (existing->value("emotes").toString().isEmpty() &&
                existing->value("text") == row->value("text"))
                existing->insert("emotes", row->value("emotes"));
            continue;
        }
        page.rows.insert(id, *row);
    }
    // Leave room for the inclusive cursor and upstream off-by-one caps.
    // Even a mirror that stops at 998 rows might still have older data.
    const int horizonThreshold = page.sampleCount ? COUNT_LIMIT - 1
                                                   : PAGE_SIZE;
    if (lines >= horizonThreshold && oldest)
    {
        page.horizon = page.horizon ? std::max(*page.horizon, *oldest) : *oldest;
    }
}

QString requestUrl(size_t index, const Page &page)
{
    return mirrors()[qsizetype(index)] + u"/channel/" +
           QString::fromUtf8(QUrl::toPercentEncoding(page.channel)) +
           u"/userid/" + page.userId + u"?raw&reverse=true&from=" +
           QString::fromUtf8(QUrl::toPercentEncoding(utcText(0))) + u"&to=" +
           QString::fromUtf8(QUrl::toPercentEncoding(utcText(page.untilMs))) +
           u"&limit=" + QString::number(page.fetchLimit);
}

void answered(const PagePtr &page, size_t index)
{
    if (page->finished)
    {
        return;  // a late mirror: the page was already delivered
    }
    page->waitingOn[index] = false;
    if (page->tagsOnly)
    {
        sendTags(page);
        page->finished = --page->pending == 0 || page->wanted.isEmpty() ||
                         page->caller.isNull() || page->refused;
        return;
    }
    if (--page->pending == 0)
    {
        page->finished = true;
        finish(page);
        return;
    }
    if (page->answered > 0 && !page->graceArmed)
    {
        page->graceArmed = true;
        QTimer::singleShot(GRACE_MS, [page] {
            if (page->finished)
            {
                return;
            }
            for (size_t i = 0; i < page->waitingOn.size(); ++i)
            {
                if (page->waitingOn[i])
                {
                    // A request still queued behind a cooldown is not a
                    // failed response. Keep it eligible for the badge lookup.
                    if (host(i).busy)
                        host(i).coldUntil = nowMs() + COLD_MS;
                    ++page->failures;
                }
            }
            page->pending = 0;
            page->finished = true;
            finish(page);
        });
    }
}

void ask(const PagePtr &page, size_t index)
{
    host(index).queue.push_back([page, index] {
        // A slow count request may have populated the cache while queued.
        if (page->tagsOnly && !page->finished)
        {
            sendTags(page);
            page->finished = page->wanted.isEmpty();
        }
        if (page->finished)
        {
            host(index).nextAt = nowMs();
            release(index, false);
            return;
        }
        if ((page->hasCaller && page->caller.isNull()) || page->refused ||
            isRefused(page->userId, page->channel) ||
            nowMs() > page->deadline)
        {
            if (!page->refused && isRefused(page->userId, page->channel))
            {
                page->refused = true;
            }
            else if (!page->refused)
            {
                ++page->failures;
            }
            // Nothing was sent: the next request need not wait for spacing.
            host(index).nextAt = nowMs();
            release(index, false);
            answered(page, index);
            return;
        }
        auto throttled = std::make_shared<bool>(false);
        auto failed = std::make_shared<bool>(false);
        NetworkRequest(QUrl(requestUrl(index, *page)))
            .timeout(REQUEST_TIMEOUT_MS)
            .followRedirects(false)
            .header("Accept", "text/plain")
            .onSuccess([page, failed](const NetworkResult &result) {
                const auto &data = result.getData();
                const auto first = data.trimmed().left(1);
                if (!data.trimmed().isEmpty() && first != "@" && first != ":")
                {
                    *failed = true;  // not rustlog's raw format
                    return;
                }
                if (page->refused || isRefused(page->userId, page->channel) ||
                    (page->hasCaller && page->caller.isNull()))
                    return;
                if (!page->finished || !page->tagsOnly)
                {
                    ++page->answered;
                    read(*page, data);
                    if (page->finished || page->tagsOnly)
                    {
                        // Do not reopen an already delivered history page.
                        cacheRows(page);
                        if (page->sampleCount && page->finished)
                            updateLateCount(page);
                        page->rows.clear();
                    }
                }
            })
            .onError([page, throttled, failed](const NetworkResult &result) {
                const auto status = result.status().value_or(0);
                const auto &body = result.getData();
                if (status == 404)
                {
                    // «No user logs found»: this mirror logs the channel and
                    // the person wrote nothing there. Other 404s: nothing here.
                    if (!page->finished)
                    {
                        ++page->answered;
                    }
                    return;
                }
                if (status == 403)
                {
                    const auto kind = refusalKind(body);
                    if (kind == u"user")
                    {
                        refusedUsers().insert(page->userId);
                        page->refused = true;
                        return;
                    }
                    if (kind == u"channel")
                    {
                        refusedChannels().insert(page->channel);
                        page->refused = true;
                        return;
                    }
                }
                *throttled = status == 429 || status == 503;
                *failed = true;
            })
            .finally([page, index, throttled, failed] {
                if (page->finished && page->sampleCount && page->refused)
                    updateLateCount(page);
                if (*failed)
                {
                    if (!*throttled)
                    {
                        host(index).coldUntil = nowMs() + COLD_MS;
                    }
                    if (!page->finished)
                    {
                        ++page->failures;
                    }
                }
                else
                {
                    host(index).coldUntil = 0;
                }
                release(index, *throttled);
                answered(page, index);
            })
            .execute();
    });
    pump(index);
}

}  // namespace

void rememberChatBadges(const Message &message, const QString &channel)
{
    if (message.twitchBadges.empty() || message.id.isEmpty() || channel.isEmpty() ||
        message.userID.isEmpty() || message.platform != MessagePlatform::AnyOrTwitch ||
        message.flags.hasAny(MessageFlag::System, MessageFlag::Whisper,
                             MessageFlag::SharedMessage) ||
        (!message.channelName.isEmpty() &&
         message.channelName.compare(channel, Qt::CaseInsensitive) != 0))
        return;

    QString badges, info;
    for (const auto &badge : message.twitchBadges)
    {
        if (!badges.isEmpty())
            badges += u',';
        badges += badge.key_ + u'/' + badge.value_;
    }
    for (const auto &[key, value] : message.twitchBadgeInfos)
    {
        if (!info.isEmpty())
            info += u',';
        info += key + u'/' + value;
    }
    liveTags.insert(message.id, new LiveTags{message.userID, channel,
                                              std::move(badges), std::move(info)});
}

QJsonObject cachedChatBadges(const QString &uid, const QString &channel,
                             const QString &id)
{
    const auto *item = liveTags.object(id);
    if (!item || item->uid != uid || item->room.compare(channel, Qt::CaseInsensitive) != 0)
        return {};
    return {{"badges", item->badges}, {"badge_info", item->info}};
}

QString refusalKind(const QByteArray &body)
{
    const auto text = body.left(2048);
    if (!text.contains("has opted out of being logged"))
    {
        return {};
    }
    return text.contains("requested user") ? QStringLiteral("user")
                                           : QStringLiteral("channel");
}

QString countDisplay(int count)
{
    if (count < 0)
        return QStringLiteral("—");
    if (count >= COUNT_LIMIT)
        return QStringLiteral("999+");
    return QString::number(count);
}

MessageCount::Observed &MessageCount::bucket(Source source)
{
    if (source == Source::Twitch)
        return this->twitch_;
    return source == Source::Public ? this->public_ : this->other_;
}

void MessageCount::markAvailable(Source source)
{
    this->bucket(source).available = true;
}

void MessageCount::observeMessage(const QString &id, Source source)
{
    if (id.isEmpty())
        return;
    auto &observed = this->bucket(source);
    observed.available = true;
    if (observed.ids.size() < COUNT_LIMIT)
        observed.ids.insert(id);
}

bool MessageCount::observeChatMessage(const Message &message,
                                      const QString &userId,
                                      const QString &channel)
{
    if (userId.isEmpty() || channel.isEmpty() || message.userID != userId ||
        message.id.isEmpty() || message.loginName.isEmpty() ||
        message.platform != MessagePlatform::AnyOrTwitch ||
        message.flags.hasAny(MessageFlag::System, MessageFlag::Whisper,
                             MessageFlag::Timeout, MessageFlag::Untimeout,
                             MessageFlag::Deletion, MessageFlag::ModerationAction,
                             MessageFlag::AutoMod, MessageFlag::AutoModOffendingMessage,
                             MessageFlag::AutoModOffendingMessageHeader) ||
        (!message.channelName.isEmpty() &&
         message.channelName.compare(channel, Qt::CaseInsensitive) != 0) ||
        (message.channelName.isEmpty() && message.flags.has(MessageFlag::SharedMessage)))
        return false;
    this->observeMessage(message.id, Source::Other);
    return true;
}

void MessageCount::observePage(const QJsonObject &page, const QString &userId,
                               const QString &channel, Source source)
{
    if (userId.isEmpty() || channel.isEmpty() ||
        page.value("identity").toObject().value("user_id").toString() != userId ||
        page.value("channel").toString().compare(channel, Qt::CaseInsensitive) != 0)
        return;
    const auto status = page.value("status").toString();
    if (status == u"refused" && source == Source::Public)
    {
        this->public_ = {};
        return;
    }
    if (status != u"found" && status != u"empty" && status != u"end")
        return;
    this->markAvailable(source);
    // These IDs were already validated by the direct public-log reader.
    if (source == Source::Public && page.value("source").toString() == u"public_logs")
    {
        for (const auto &value : page.value("count_ids").toArray())
            this->observeMessage(value.toString(), source);
    }
    // Local/older pages may not include a count summary.
    for (const auto &value : page.value("rows").toArray())
    {
        const auto row = value.toObject();
        if (row.value("user_id").toString() == userId &&
            row.value("channel").toString().compare(channel, Qt::CaseInsensitive) == 0 &&
            !row.value("user").toString().isEmpty() &&
            QDateTime::fromString(row.value("time_utc").toString(), Qt::ISODateWithMs).isValid())
            this->observeMessage(row.value("id").toString(), source);
    }
}

int MessageCount::total() const
{
    if (!this->public_.available && !this->other_.available &&
        !this->twitch_.available && !this->twitchCount_)
        return -1;
    if (this->twitchCount_.value_or(0) >= COUNT_LIMIT)
        return COUNT_LIMIT;
    int count = int(this->other_.ids.size());
    for (const auto &id : this->public_.ids)
    {
        if (!this->other_.ids.contains(id) && ++count >= COUNT_LIMIT)
            return COUNT_LIMIT;
    }
    for (const auto &id : this->twitch_.ids)
    {
        if (!this->other_.ids.contains(id) && !this->public_.ids.contains(id) &&
            ++count >= COUNT_LIMIT)
            return COUNT_LIMIT;
    }
    // Twitch's aggregate may cover the very same messages as the mirrors;
    // the two totals cannot be added. Older externally found messages can
    // exceed the moderated-history retention window.
    return std::min(std::max(count, this->twitchCount_.value_or(0)), COUNT_LIMIT);
}

void MessageCount::setTwitchCount(std::optional<int> count)
{
    this->twitchCount_ = count && *count >= 0 ? count : std::nullopt;
}

void MessageCount::clearTwitch()
{
    this->twitch_ = {};
    this->twitchCount_.reset();
}

QJsonArray MessageCount::publicIds() const
{
    QJsonArray ids;
    for (const auto &id : this->public_.ids)
        ids.append(id);
    return ids;
}

std::optional<QJsonObject> parseLine(const QByteArray &line,
                                     const QString &userId,
                                     const QString &channel)
{
    std::unique_ptr<Communi::IrcMessage> message(
        Communi::IrcMessage::fromData(line.trimmed(), nullptr));
    if (!message || message->command() != u"PRIVMSG")
    {
        return std::nullopt;
    }
    auto *privmsg = dynamic_cast<Communi::IrcPrivateMessage *>(message.get());
    if (privmsg == nullptr ||
        privmsg->target().compare(u'#' + channel, Qt::CaseInsensitive) != 0)
    {
        return std::nullopt;
    }
    const auto tags = message->tags();
    const auto id = tags.getOrEmpty("id");
    if (id.isEmpty() || tags.getOrEmpty("user-id") != userId)
    {
        return std::nullopt;
    }
    bool ok = false;
    const auto at = tags.getOrEmpty("tmi-sent-ts").toLongLong(&ok);
    if (!ok || at <= 0)
    {
        return std::nullopt;
    }
    QJsonObject row{
        {"id", id},
        {"user", message->nick().toLower()},
        {"user_id", userId},
        {"channel", channel.toLower()},
        {"time_utc", utcText(at)},
        {"at_ms", double(at)},
        {"text", privmsg->content()},
        {"display_name", tags.getOrEmpty("display-name")},
        {"color", tags.getOrEmpty("color")},
        {"badges", tags.getOrEmpty("badges")},
        {"badge_info", tags.getOrEmpty("badge-info")},
        {"emotes", tags.getOrEmpty("emotes")},
    };
    if (tags.getOrEmpty("first-msg") == u"1")
    {
        row.insert("first_msg", true);
    }
    return row;
}

namespace {

/// The newest page of one person in one channel, asked for when the card
/// opened.
struct Prefetched {
    std::weak_ptr<Page> sample;
    QSet<QString> pendingIds;
    qint64 at = 0;
    bool done = false;
    bool tagsReady = false;
    std::vector<std::function<void()>> tagWaiters;
    QJsonObject result;
    std::vector<std::pair<QPointer<QObject>, PageCallback>> waiting;
};

QHash<QString, std::shared_ptr<Prefetched>> &prefetched()
{
    static QHash<QString, std::shared_ptr<Prefetched>> value;
    return value;
}

QString prefetchKey(const QString &userId, const QString &channel)
{
    return userId + u'#' + channel.toLower();
}

/// A fresh or running prefetch of this page, or nullptr.
std::shared_ptr<Prefetched> livePrefetch(const QString &key)
{
    auto entry = prefetched().value(key);
    if (entry && entry->done && nowMs() - entry->at > PREFETCH_FRESH_MS)
    {
        prefetched().remove(key);
        return nullptr;
    }
    return entry;
}

void clearRefusedData(QJsonObject &page)
{
    page.insert("status", "refused");
    page.insert("error", "refused");
    page.insert("rows", QJsonArray{});
    page.insert("more", false);
    page.insert("next_cursor", QJsonValue::Null);
    page.remove("known_count");
    page.remove("count_ids");
    page.remove("count_partial");
    page.remove("count_probe_cursor");
}

// A fast mirror may have only recent messages. Keep the 800 ms UI deadline
// and merge delayed evidence separately, without replaying the history page.
bool mergeCountIds(QJsonObject &result, const QSet<QString> &extra)
{
    const auto original = result.value("count_ids").toArray();
    if (original.size() >= COUNT_LIMIT || extra.isEmpty())
        return false;
    QSet<QString> seen;
    for (const auto &value : original)
        seen.insert(value.toString());
    auto ids = original;
    for (const auto &id : extra)
    {
        if (!seen.contains(id))
            ids.append(id);
        if (ids.size() >= COUNT_LIMIT)
            break;
    }
    if (ids.size() == original.size())
        return false;
    result.insert("count_ids", ids);
    result.insert("known_count", int(ids.size()));
    return true;
}

void updateLateCount(const PagePtr &page)
{
    auto entry = livePrefetch(prefetchKey(page->userId, page->channel));
    if (!entry || entry->sample.lock() != page)
        return;
    if (!page->refused)
    {
        for (auto it = page->rows.cbegin(); it != page->rows.cend() &&
             entry->pendingIds.size() < COUNT_LIMIT; ++it)
            entry->pendingIds.insert(it.key());
    }
    if (!entry->done)
        return;  // an older boundary probe is still running
    if (page->refused || isRefused(page->userId, page->channel))
        clearRefusedData(entry->result);
    else if (!mergeCountIds(entry->result, std::exchange(entry->pendingIds, {})))
        return;

    auto summary = entry->result;
    summary.remove("rows");
    const auto listeners = page->countListeners;
    for (const auto &[caller, callback] : listeners)
        if (caller)
            callback(summary);
}

void completePrefetch(const QString &key,
                      const std::shared_ptr<Prefetched> &entry,
                      QJsonObject page)
{
    page.remove("count_probe_cursor");
    mergeCountIds(page, std::exchange(entry->pendingIds, {}));
    if (isRefused(page.value("identity").toObject().value("user_id").toString(),
                  page.value("channel").toString().toLower()))
        clearRefusedData(page);
    entry->done = true;
    entry->at = nowMs();
    entry->result = page;
    const auto status = page.value("status").toString();
    if (status != u"found" && status != u"empty" &&
        prefetched().value(key) == entry)
    {
        prefetched().remove(key);
    }
    for (auto &[caller, callback] : std::exchange(entry->waiting, {}))
    {
        if (caller)
            callback(page);
    }
}

}  // namespace

void prefetch(const QString &userId, const QString &login,
              const QString &channel)
{
    const auto key = prefetchKey(userId, channel);
    if (userId.isEmpty() || channel.isEmpty() || livePrefetch(key))
    {
        return;
    }
    if (prefetched().size() > 50)
    {
        prefetched().clear();  // cards of long ago
    }
    auto entry = std::make_shared<Prefetched>();
    entry->at = nowMs();
    prefetched().insert(key, entry);
    requestPage(userId, login, channel, {}, nullptr,
                [key, entry, userId, login, channel](const QJsonObject &page) {
                    entry->tagsReady = true;
                    for (auto &resume : std::exchange(entry->tagWaiters, {}))
                        resume();
                    const auto probe = page.value("count_probe_cursor").toObject();
                    if (probe.isEmpty())
                    {
                        completePrefetch(key, entry, page);
                        return;
                    }
                    // This is a count-only continuation at the sample's
                    // oldest bound; keep the history page and its cursor
                    // unchanged, and share the result with all callers.
                    requestPage(userId, login, channel, probe, nullptr,
                        [key, entry, userId, channel, page](const QJsonObject &older) {
                            if (older.value("status").toString() == u"refused")
                            {
                                completePrefetch(key, entry, older);
                                return;
                            }
                            MessageCount count;
                            count.observePage(page, userId, channel, MessageCount::Source::Public);
                            count.observePage(older, userId, channel, MessageCount::Source::Public);
                            auto combined = page;
                            combined.insert("known_count", count.total());
                            combined.insert("count_ids", count.publicIds());
                            completePrefetch(key, entry, combined);
                        });
                }, true);
}

static void startPage(const PagePtr &page, const QJsonObject &before)
{
    const auto &userId = page->userId;
    page->fetchLimit = page->sampleCount ? COUNT_FETCH_LIMIT : PAGE_SIZE + 2;
    // A throttled host waits 30 s, longer than the ordinary page deadline.
    // Allow one queued lookup to survive that wait while its card is open.
    page->deadline = nowMs() + PAGE_DEADLINE_MS + (page->tagsOnly ? COOLDOWN_MS : 0);
    page->untilMs = QDateTime::currentMSecsSinceEpoch();

    const auto digits = !userId.isEmpty() && userId.size() <= 20 &&
                        std::all_of(userId.begin(), userId.end(),
                                    [](QChar c) { return c.isDigit(); });
    if (!digits || page->channel.isEmpty())
    {
        auto result = emptyResult(*page);
        result.insert("status", "error");
        result.insert("error", "invalid_request");
        deliver(page, result);
        return;
    }
    if (!before.isEmpty())
    {
        const auto stamp = QDateTime::fromString(
            before.value("time_utc").toString(), Qt::ISODateWithMs);
        if (!stamp.isValid() || before.value("id").toString().isEmpty())
        {
            auto result = emptyResult(*page);
            result.insert("status", "error");
            result.insert("error", "invalid_cursor");
            deliver(page, result);
            return;
        }
        page->hasCursor = true;
        page->beforeMs = stamp.toMSecsSinceEpoch();
        page->beforeId = before.value("id").toString();
        page->untilMs = page->beforeMs;
    }
    if (isRefused(page->userId, page->channel))
    {
        page->refused = true;
        finish(page);
        return;
    }

    // Mirrors that recently failed are skipped, unless all of them did.
    const auto count = size_t(mirrors().size());
    std::vector<size_t> asked;
    for (size_t i = 0; i < count; ++i)
    {
        if (host(i).coldUntil <= nowMs() || (page->tagsOnly && host(i).busy))
        {
            asked.push_back(i);
        }
    }
    if (asked.empty())
    {
        for (size_t i = 0; i < count; ++i)
        {
            asked.push_back(i);
        }
    }
    // a mirror left out may hold rows here: the page is not the end
    page->failures += count - asked.size();
    page->waitingOn.assign(count, false);
    page->pending = asked.size();
    for (auto i : asked)
    {
        page->waitingOn[i] = true;
    }
    for (auto i : asked)
    {
        ask(page, i);
    }
}

void requestPage(const QString &userId, const QString &login,
                 const QString &channel, const QJsonObject &before,
                 const QObject *caller, PageCallback callback, bool sampleCount,
                 bool fresh)
{
    // The newest page may be on its way already (asked when the card opened).
    if (!fresh && before.isEmpty() && caller != nullptr &&
        !isRefused(userId, channel.toLower()))
    {
        if (auto entry = livePrefetch(prefetchKey(userId, channel)))
        {
            QPointer<QObject> guard(const_cast<QObject *>(caller));
            if (sampleCount)
            {
                if (auto sample = entry->sample.lock())
                    sample->countListeners.emplace_back(guard, callback);
            }
            if (!entry->done)
            {
                entry->waiting.emplace_back(guard, std::move(callback));
                return;
            }
            // as a request would: answered later, not inside this call
            QTimer::singleShot(0, guard.data(),
                               [result = entry->result,
                                userId, channel,
                                callback = std::move(callback)] {
                                   if (isRefused(userId, channel.toLower()))
                                   {
                                       auto refused = result;
                                       clearRefusedData(refused);
                                       callback(refused);
                                       return;
                                   }
                                   callback(result);
                               });
            return;
        }
    }

    auto page = std::make_shared<Page>();
    page->userId = userId;
    page->login = login.toLower();
    page->channel = channel.toLower();
    page->caller = const_cast<QObject *>(caller);
    page->hasCaller = caller != nullptr;
    page->callback = std::move(callback);
    page->sampleCount = sampleCount && before.isEmpty();
    if (page->sampleCount && !caller && !fresh)
    {
        if (const auto entry = livePrefetch(prefetchKey(userId, channel)))
            entry->sample = page;
    }
    startPage(page, before);
}

void requestDecorations(const QString &uid, const QString &login, const QString &room,
                        const QJsonObject &before, const QSet<QString> &ids,
                        const QObject *caller, PageCallback callback)
{
    if (!caller || ids.isEmpty() || isRefused(uid, room.toLower()))
        return;
    QTimer::singleShot(0, caller, [uid, login, room, before, ids,
        guard = QPointer<const QObject>(caller), callback = std::move(callback)] {
        if (!guard || isRefused(uid, room.toLower()))
            return;

        auto pending = std::make_shared<Page>();
        pending->userId = uid;
        pending->channel = room.toLower();
        pending->caller = const_cast<QObject *>(guard.data());
        pending->hasCaller = true;
        pending->login = login.toLower();
        pending->callback = callback;
        pending->tagsOnly = true;
        pending->wanted = ids;
        sendTags(pending);
        if (!guard || pending->wanted.isEmpty())
            return;

        auto resume = [pending, before] {
            if (!pending->caller || isRefused(pending->userId, pending->channel))
                return;
            sendTags(pending);
            if (pending->caller && !pending->wanted.isEmpty())
                startPage(pending, before);
        };
        auto entry = livePrefetch(prefetchKey(uid, room));
        if (entry && !entry->tagsReady)
            entry->tagWaiters.emplace_back(std::move(resume));
        else
            startPage(pending, before);
    });
}

void setMirrorsForTesting(const QStringList &list, int spacingMs)
{
    mirrors() = list;
    hosts().clear();
    hosts().resize(size_t(list.size()));
    decorations.clear();
    liveTags.clear();
    refusedUsers().clear();
    refusedChannels().clear();
    prefetched().clear();
    SPACING_MS = spacingMs;
}

}  // namespace chatterino::publiclogs
