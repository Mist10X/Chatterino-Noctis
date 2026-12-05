// SPDX-FileCopyrightText: 2023 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "providers/recentmessages/Impl.hpp"

#include "common/Env.hpp"
#include "messages/MessageBuilder.hpp"
#include "providers/twitch/IrcMessageHandler.hpp"
#include "providers/twitch/TwitchChannel.hpp"
#include "singletons/Settings.hpp"
#include "util/Helpers.hpp"
#include "util/VectorMessageSink.hpp"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QSet>
#include <QTimer>
#include <QUrlQuery>

#include <algorithm>
#include <utility>

namespace chatterino::recentmessages::detail {

namespace {

Communi::IrcMessage *parseRow(const QJsonValue &line)
{
    const auto content = unescapeZeroWidthJoiner(line.toString());
    return Communi::IrcMessage::fromData(content.toUtf8(), nullptr);
}

constexpr qint64 SliceBudgetMs = 2;

struct PendingIrcPage {
    QJsonArray lines;
    qsizetype next = 0;
    std::vector<Communi::IrcMessage *> rows;
    HistoryChannel active;
    std::function<bool(Communi::IrcMessage *)> keep;
    HistoryRowsReady ready;

    ~PendingIrcPage()
    {
        qDeleteAll(rows);
    }
};

void parseHistorySlice(const std::shared_ptr<PendingIrcPage> &page)
{
    auto channel = page->active();
    if (!channel)
    {
        return;
    }
    QElapsedTimer clock;
    clock.start();
    while (page->next < page->lines.size())
    {
        std::unique_ptr<Communi::IrcMessage> row(
            parseRow(page->lines.at(page->next++)));
        if (row && page->keep(row.get()))
        {
            page->rows.push_back(row.release());
        }
        if (clock.elapsed() >= SliceBudgetMs)
        {
            break;
        }
    }
    if (page->next < page->lines.size())
    {
        QTimer::singleShot(0, QCoreApplication::instance(),
                           [page] { parseHistorySlice(page); });
        return;
    }
    page->ready(channel, std::exchange(page->rows, {}));
}

}  // namespace

void parseRecentMessagesAsync(QJsonArray lines, HistoryChannel active,
                              std::function<bool(Communi::IrcMessage *)> keep,
                              HistoryRowsReady ready)
{
    auto page = std::make_shared<PendingIrcPage>();
    page->lines = std::move(lines);
    page->rows.reserve(page->lines.size());
    page->active = std::move(active);
    page->keep = std::move(keep);
    page->ready = std::move(ready);
    parseHistorySlice(page);
}

std::vector<Communi::IrcMessage *> parseRecentMessages(
    const QJsonObject &jsonRoot)
{
    const auto jsonMessages = jsonRoot.value("messages").toArray();
    std::vector<Communi::IrcMessage *> messages;

    messages.reserve(jsonMessages.size());

    for (const auto &jsonMessage : jsonMessages)
    {
        messages.emplace_back(parseRow(jsonMessage));
    }

    return messages;
}

namespace {

void appendHistoryRow(Communi::IrcMessage &row, TwitchChannel &channel,
                      VectorMessageSink &sink, bool includeDateMarkers,
                      QDate &lastDate)
{
    if (includeDateMarkers)
    {
        if (auto timestamp = row.tags().get("rm-received-ts"))
        {
            const auto date =
                QDateTime::fromMSecsSinceEpoch(timestamp->toLongLong()).date();
            if (date != lastDate)
            {
                lastDate = date;
                MessageBuilder divider(systemMessage,
                    QLocale().toString(date, QLocale::LongFormat), QTime(0, 0));
                divider->serverReceivedTime = date.startOfDay();
                divider->channelNotice = Message::ChannelNotice::ChatDateDivider;
                sink.addMessage(divider.release(), MessageContext::Original);
            }
        }
    }

    IrcMessageHandler::parseMessageInto(&row, sink, &channel);
}

constexpr size_t MaxSliceRows = 48;

struct PendingHistoryPage {
    std::vector<Communi::IrcMessage *> rows;
    size_t cursor = 0;
    VectorMessageSink sink{{}, MessageFlag::RecentMessage};
    QDate initialDate;
    QDate pageDate;
    bool dateMarkers = true;
    bool yielded = false;
    HistoryChannel active;
    HistoryPageReady ready;
    QSet<QString> incomingIds;
    pajlada::Signals::SignalHolder connections;

    ~PendingHistoryPage()
    {
        // Already consumed rows have been scheduled for deletion on the GUI
        // thread. Only unconsumed rows remain ours if a timer is cancelled.
        for (; cursor < rows.size(); ++cursor)
        {
            delete rows[cursor];
        }
    }

    void watch(Channel &channel)
    {
        auto record = [this](const MessagePtr &msg) {
            if (!msg->id.isEmpty())
            {
                incomingIds.insert(msg->id);
            }
        };
        auto recordBatch = [record](const std::vector<MessagePtr> &batch) {
            for (const auto &msg : batch)
            {
                record(msg);
            }
        };
        connections.managedConnect(channel.messageAppended,
            [record](const MessagePtr &msg, auto) { record(msg); });
        connections.managedConnect(channel.messagesAddedAtStart, recordBatch);
        connections.managedConnect(channel.filledInMessages, recordBatch);
        connections.managedConnect(channel.messageReplaced,
            [record](size_t, const auto &, const auto &msg) { record(msg); });
    }

    std::vector<MessagePtr> finish()
    {
        connections.clear();
        auto messages = std::move(sink).takeMessages();
        if (incomingIds.isEmpty() ||
            std::none_of(messages.begin(), messages.end(), [&](const auto &msg) {
                return incomingIds.contains(msg->id);
            }))
        {
            return messages;
        }
        // An IRC message can arrive after its historical copy was built.
        // Keep the live copy and avoid leaving an empty day heading.
        std::vector<MessagePtr> result;
        result.reserve(messages.size());
        MessagePtr divider;
        for (auto &msg : messages)
        {
            if (msg->channelNotice == Message::ChannelNotice::ChatDateDivider)
            {
                divider = std::move(msg);
                continue;
            }
            if (incomingIds.contains(msg->id))
            {
                continue;
            }
            if (divider)
            {
                result.push_back(std::move(divider));
            }
            result.push_back(std::move(msg));
        }
        return result;
    }
};

void buildHistorySlice(const std::shared_ptr<PendingHistoryPage> &page)
{
    auto channel = page->active();
    if (!channel)
    {
        return;
    }
    auto *twitch = dynamic_cast<TwitchChannel *>(channel.get());
    if (!twitch)
    {
        page->ready(channel, {});
        return;
    }
    if (page->cursor == 0)
    {
        page->initialDate = channel->lastDate_;
        page->pageDate = page->initialDate;
    }
    QElapsedTimer clock;
    clock.start();
    const auto end = std::min(page->rows.size(), page->cursor + MaxSliceRows);
    while (page->cursor < end)
    {
        auto *row = page->rows[page->cursor++];
        if (row)
        {
            if (page->incomingIds.isEmpty() ||
                !page->incomingIds.contains(row->tags().getOrEmpty("id")))
            {
                appendHistoryRow(*row, *twitch, page->sink, page->dateMarkers,
                                 page->pageDate);
            }
            row->deleteLater();
        }
        if (clock.elapsed() >= SliceBudgetMs)
        {
            break;
        }
    }
    if (page->cursor < page->rows.size())
    {
        if (!page->yielded)
        {
            page->watch(*channel);
            page->yielded = true;
        }
        QTimer::singleShot(0, QCoreApplication::instance(),
                           [page] { buildHistorySlice(page); });
        return;
    }
    if (page->dateMarkers && page->incomingIds.isEmpty() &&
        channel->lastDate_ == page->initialDate)
    {
        channel->lastDate_ = page->pageDate;
    }
    page->ready(channel, page->finish());
}

}  // namespace

std::vector<MessagePtr> buildRecentMessages(
    std::vector<Communi::IrcMessage *> &messages, Channel *channel,
    bool includeDateMarkers)
{
    VectorMessageSink sink({}, MessageFlag::RecentMessage);
    auto *twitch = dynamic_cast<TwitchChannel *>(channel);
    for (auto *message : messages)
    {
        if (message)
        {
            if (twitch)
            {
                appendHistoryRow(*message, *twitch, sink, includeDateMarkers,
                                 channel->lastDate_);
            }
            message->deleteLater();
        }
    }
    return std::move(sink).takeMessages();
}

void buildRecentMessagesAsync(std::vector<Communi::IrcMessage *> rows,
                              bool includeDateMarkers, HistoryChannel active,
                              HistoryPageReady ready)
{
    auto page = std::make_shared<PendingHistoryPage>();
    page->rows = std::move(rows);
    page->dateMarkers = includeDateMarkers;
    page->active = std::move(active);
    page->ready = std::move(ready);
    buildHistorySlice(page);
}

QString recentMessagesApiUrlTemplate()
{
    if (!qEnvironmentVariable("CHATTERINO2_RECENT_MESSAGES_URL").isEmpty())
    {
        return Env::get().recentMessagesApiUrl;
    }

    switch (getSettings()->recentMessagesApi.getEnum())
    {
        case RecentMessagesApi::Zneix:
            return QStringLiteral("https://recent-messages.zneix.eu/api/v2/"
                                  "recent-messages/%1");

        case RecentMessagesApi::Lilb:
            return QStringLiteral(
                "https://rm.lilb.dev/api/v2/recent-messages/%1");

        case RecentMessagesApi::Zonian:
            return QStringLiteral("https://logs.zonian.dev/rm/%1");

        case RecentMessagesApi::Robotty:
        default:
            return QStringLiteral("https://recent-messages.robotty.de/api/v2/"
                                  "recent-messages/%1");
    }
}

QString fallbackRecentMessagesApiUrlTemplate()
{
    // An explicit custom primary (including a loopback fixture) must never
    // silently send requests to a production provider.
    if (!qEnvironmentVariable("CHATTERINO2_RECENT_MESSAGES_URL").isEmpty())
    {
        return qEnvironmentVariable("CHATTERINO2_RECENT_MESSAGES_FALLBACK_URL");
    }
    if (getSettings()->recentMessagesApi.getEnum() == RecentMessagesApi::Robotty)
    {
        return QStringLiteral("https://recent-messages.zneix.eu/api/v2/"
                              "recent-messages/%1");
    }
    return QStringLiteral("https://recent-messages.robotty.de/api/v2/"
                          "recent-messages/%1");
}

QUrl constructRecentMessagesUrl(
    const QString &name, const int limit,
    const std::optional<std::chrono::time_point<std::chrono::system_clock>>
        after,
    const std::optional<std::chrono::time_point<std::chrono::system_clock>>
        before,
    const QString &urlTemplate)
{
    QUrl url((urlTemplate.isEmpty() ? recentMessagesApiUrlTemplate()
                                    : urlTemplate).arg(name));
    QUrlQuery urlQuery(url);
    if (!urlQuery.hasQueryItem("limit"))
    {
        urlQuery.addQueryItem("limit", QString::number(limit));
    }
    if (after.has_value())
    {
        urlQuery.addQueryItem(
            "after", QString::number(
                         std::chrono::duration_cast<std::chrono::milliseconds>(
                             after->time_since_epoch())
                             .count()));
    }
    if (before.has_value())
    {
        urlQuery.addQueryItem(
            "before", QString::number(
                          std::chrono::duration_cast<std::chrono::milliseconds>(
                              before->time_since_epoch())
                              .count()));
    }
    url.setQuery(urlQuery);
    return url;
}

}  // namespace chatterino::recentmessages::detail
