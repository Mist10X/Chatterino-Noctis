// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include "common/Channel.hpp"
#include "messages/Message.hpp"
#include "messages/MessageElement.hpp"

#include <QSet>

#include <algorithm>

namespace chatterino::usercardautomod {

inline constexpr QStringView PREFIX = u"automod_";

inline bool isHold(const Message &message)
{
    return message.flags.has(MessageFlag::AutoModOffendingMessage);
}

inline bool visibleTo(const Message &message, const QString &userId,
                      const Channel &channel)
{
    return !userId.isEmpty() && message.timeoutUserID == userId &&
           message.id.startsWith(PREFIX) && message.id.size() > PREFIX.size() &&
           channel.getType() == Channel::Type::Twitch && channel.hasModRights() &&
           !message.channelName.isEmpty() &&
           message.channelName.compare(channel.getName(), Qt::CaseInsensitive) == 0;
}

// Keep the amber background, shield, timestamp, username and the original
// highlighted spans. Approval controls belong to the live moderation queue.
inline MessagePtr readOnlyRow(const Message &held)
{
    auto row = held.clone();
    row->flags.unset(MessageFlag::AutoModOffendingMessageHeader);
    row->flags.unset(MessageFlag::Highlighted);
    row->highlightColor.reset();
    bool body = false;
    std::erase_if(row->elements, [&](const auto &element) {
        const auto flags = element->getFlags();
        body |= flags.has(MessageElementFlag::Mention);
        return !body && !flags.hasAny(MessageElementFlag::BadgeChannelAuthority,
                                      MessageElementFlag::Timestamp);
    });
    return row;
}

// EventSub marks the moderation row as automod_<id>. Once Twitch delivers
// the approved PRIVMSG, prefer the chat version regardless of arrival order.
inline void prepare(std::vector<MessagePtr> &rows)
{
    if (std::ranges::none_of(rows, [](const auto &row) { return isHold(*row); }))
        return;

    QSet<QString> seen;
    for (const auto &row : rows)
    {
        if (!row->id.isEmpty() && !row->userID.isEmpty() &&
            !row->flags.hasAny(MessageFlag::System, MessageFlag::ModerationAction))
            seen.insert(PREFIX.toString() + row->id);
    }
    std::erase_if(rows, [&](const auto &row) {
        if (!isHold(*row))
            return false;
        if (seen.contains(row->id))
            return true;
        seen.insert(row->id);
        return false;
    });
    for (auto &row : rows)
        if (isHold(*row))
            row = readOnlyRow(*row);
}

// Called only for a live message already filtered to this user's card.
inline MessagePtr forAppend(Channel &card, const MessagePtr &message)
{
    if (isHold(*message))
    {
        if (card.findMessageByID(message->id) ||
            card.findMessageByID(QStringView(message->id).mid(PREFIX.size())))
            return {};
        return readOnlyRow(*message);
    }
    if (!message->id.isEmpty() && !message->userID.isEmpty() &&
        !message->flags.hasAny(MessageFlag::System, MessageFlag::ModerationAction))
    {
        const auto held = card.findMessageByID(PREFIX.toString() + message->id);
        if (held && isHold(*held) && held->timeoutUserID == message->userID)
        {
            card.replaceMessage(held, message);
            return {};
        }
    }
    return message;
}

}  // namespace chatterino::usercardautomod
