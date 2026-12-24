// SPDX-License-Identifier: MIT
#pragma once

#include "providers/twitch/AutomationEventFields.hpp"
#include "providers/twitch/EventReplies.hpp"
#include "providers/twitch/TwitchMention.hpp"

#include <IrcTagsRef>
#include <QJsonObject>

namespace chatterino::eventreply {

inline bool liveIrcEvent(Communi::TagsRef tags, const QString &roomId,
                         qint64 now)
{
    const auto sourceRoom = tags.getOrEmpty("source-room-id");
    const auto id = tags.getOrEmpty("id");
    return !tags.has("historical") && automoderation::validId(roomId) &&
           tags.getOrEmpty("room-id") == roomId &&
           (sourceRoom.isEmpty() || sourceRoom == roomId) &&
           tags.getOrEmpty("msg-id") != u"sharedchatnotice" &&
           automoderation::rewardId(id) &&
           id != u"00000000-0000-0000-0000-000000000000" &&
           automoderation::validId(tags.getOrEmpty("user-id")) &&
           automoderation::freshEvent(
               tags.getOrEmpty("tmi-sent-ts").toLongLong(), now);
}

inline std::optional<Event> fromUserNotice(Communi::TagsRef tags,
                                           const QString &roomId, qint64 now)
{
    const auto type = tags.getOrEmpty("msg-id");
    if ((type != u"sub" && type != u"resub" && type != u"submysterygift" &&
         type != u"raid") ||
        !liveIrcEvent(tags, roomId, now))
    {
        return std::nullopt;
    }

    const auto id = tags.getOrEmpty("id").toLower();
    if (type == u"sub" || type == u"resub")
    {
        const auto plan = tags.getOrEmpty("msg-param-sub-plan");
        const auto gifted = tags.getOrEmpty("msg-param-was-gifted");
        if ((plan != u"1000" && plan != u"2000" && plan != u"3000") ||
            (!gifted.isEmpty() && gifted != u"false" && gifted != u"0") ||
            tags.has("msg-param-recipient-id") ||
            tags.has("msg-param-gift-month-being-redeemed"))
        {
            return std::nullopt;
        }
        return Event{.kind = Kind::PaidSubscription,
                     .id = id,
                     .roomId = roomId,
                     .user = twitchmention::casedLogin(tags.getOrEmpty("login"),
                                                       tags.getOrEmpty("display-name"))};
    }

    if (type == u"submysterygift")
    {
        const auto count = tags.getOrEmpty("msg-param-mass-gift-count").toInt();
        if (count < 1)
        {
            return std::nullopt;
        }
        return Event{.kind = Kind::GiftBatch,
                     .id = id,
                     .roomId = roomId,
                     .user = twitchmention::casedLogin(tags.getOrEmpty("login"),
                                                       tags.getOrEmpty("display-name")),
                     .count = count};
    }

    bool valid = false;
    const auto count = tags.getOrEmpty("msg-param-viewerCount").toInt(&valid);
    if (!valid || count < 0)
    {
        return std::nullopt;
    }
    return Event{.kind = Kind::Raid,
                 .id = id,
                 .roomId = roomId,
                 .user = twitchmention::casedLogin(tags.getOrEmpty("msg-param-login"),
                    tags.getOrEmpty("msg-param-displayName").isEmpty()
                        ? tags.getOrEmpty("display-name")
                        : tags.getOrEmpty("msg-param-displayName")),
                 .count = count};
}

// Text-input redemptions arrive as a tagged chat message. Delivery of both a
// chat message and a redemption notification must not create two batches.
inline std::optional<Event> fromRewardMessage(Communi::TagsRef tags,
                                              const QString &roomId,
                                              const QString &login, qint64 now)
{
    const auto id = tags.getOrEmpty("custom-reward-id");
    if (id.isEmpty() || !automoderation::rewardId(id) ||
        !liveIrcEvent(tags, roomId, now))
    {
        return std::nullopt;
    }
    return Event{.kind = Kind::Reward,
                 .id = tags.getOrEmpty("id").toLower(),
                 .roomId = roomId,
                 .user = twitchmention::casedLogin(login, tags.getOrEmpty("display-name")),
                 .rewardId = id.toLower()};
}

// This adapter uses the existing real-time redemption signal for rewards
// with no chat input. There is deliberately no fallback for missing metadata.
inline std::optional<Event> fromRedemption(const QJsonObject &data, qint64 now)
{
    const auto reward = data.value("reward").toObject();
    const auto needsInput = reward.value("is_user_input_required");
    const auto room = data.value("channel_id").toString();
    const auto rewardId = reward.value("id").toString();
    const auto id = data.value("id").toString();
    const auto user = data.value("user").toObject();
    if (!needsInput.isBool() || needsInput.toBool() ||
        reward.value("pricing_type").toString() == u"BITS" ||
        !automoderation::validId(room) ||
        reward.value("channel_id").toString() != room ||
        !automoderation::rewardId(rewardId) || !automoderation::rewardId(id) ||
        id == u"00000000-0000-0000-0000-000000000000" ||
        !automoderation::validId(user.value("id").toString()))
    {
        return std::nullopt;
    }
    const auto time = automoderation::heldTimestamp(data.value("redeemed_at").toString());
    if (!time.isValid() || !automoderation::freshEvent(time.toMSecsSinceEpoch(), now))
    {
        return std::nullopt;
    }
    return Event{.kind = Kind::Reward,
                 .id = id.toLower(),
                 .roomId = room,
                 .user = twitchmention::casedLogin(user.value("login").toString(),
                                                   user.value("display_name").toString()),
                 .rewardId = rewardId.toLower()};
}

}  // namespace chatterino::eventreply
