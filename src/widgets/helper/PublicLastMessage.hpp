// SPDX-License-Identifier: MIT
#pragma once

#include "common/UiLanguage.hpp"
#include "messages/Message.hpp"

#include <QDateTime>
#include <QRegularExpression>

namespace chatterino::publiclast {

// Keep just the channel and Twitch timestamp. No message bodies or logins.
struct Stamp {
    QString channel;
    qint64 atMs = 0;

    bool operator==(const Stamp &) const = default;

    bool valid(qint64 nowMs) const
    {
        static const QRegularExpression room(QStringLiteral(R"(\A[a-zA-Z0-9_]{1,25}\z)"));
        return atMs > 0 && atMs <= nowMs + 60000 && room.match(channel).hasMatch();
    }

    void merge(const Stamp &other)
    {
        if (other.atMs > atMs)
            *this = other;
    }

    QString text() const
    {
        if (!atMs)
            return {};
        const auto pattern = activeUiLanguage() == u"ru"
            ? QStringLiteral("Последнее сообщение · %1 · %2")
            : QStringLiteral("Last message · %1 · %2");
        return pattern.arg(channel, QDateTime::fromMSecsSinceEpoch(atMs)
                                        .toString(QStringLiteral("dd.MM.yyyy HH:mm")));
    }
};

inline bool deleted(const Message &msg)
{
    return msg.flags.hasAny(MessageFlag::Disabled, MessageFlag::InvalidReplyTarget);
}

inline Stamp local(const QString &uid, const QString &room, const MessagePtr &msg)
{
    if (!msg || msg->userID != uid || uid.isEmpty() || msg->id.isEmpty() ||
        msg->loginName.isEmpty() || msg->platform != MessagePlatform::AnyOrTwitch ||
        !msg->serverReceivedTime.isValid() || deleted(*msg) || msg->giftNotice ||
        msg->channelNotice != Message::ChannelNotice::None ||
        msg->flags.hasAny(MessageFlag::System, MessageFlag::Whisper,
                          MessageFlag::HighlightedWhisper, MessageFlag::Timeout,
                          MessageFlag::Untimeout, MessageFlag::Deletion,
                          MessageFlag::ModerationAction, MessageFlag::AutoMod,
                          MessageFlag::AutoModOffendingMessage, MessageFlag::AutoModBlockedTerm,
                          MessageFlag::AutoModOffendingMessageHeader, MessageFlag::RestrictedMessage,
                          MessageFlag::SharedMessage, MessageFlag::Subscription,
                          MessageFlag::Raid, MessageFlag::WatchStreak, MessageFlag::Follow,
                          MessageFlag::ClearChat, MessageFlag::ChatWarning,
                          MessageFlag::UncategorizedNotification) ||
        (!msg->channelName.isEmpty() && msg->channelName.compare(room, Qt::CaseInsensitive) != 0))
        return {};
    Stamp stamp{room, msg->serverReceivedTime.toMSecsSinceEpoch()};
    return stamp.valid(QDateTime::currentMSecsSinceEpoch()) ? stamp : Stamp{};
}

inline Stamp remote(const QString &room, qint64 atMs, qint64 nowMs)
{
    Stamp stamp{room, atMs};
    return stamp.valid(nowMs) && atMs > nowMs - 86400000 ? stamp : Stamp{};
}

}  // namespace chatterino::publiclast
