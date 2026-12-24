// SPDX-License-Identifier: MIT
#pragma once

#include "providers/twitch/api/TwitchGql.hpp"

namespace chatterino::TwitchGql {

enum class CardError { Network, Login, Permission };

struct CardModeration {
    std::optional<GqlChatRestrictionStatus> status;
    GqlUsercardModerationCounts counts;
    CardError error = CardError::Network;

    bool complete() const
    {
        return status && counts.bans && counts.timeouts;
    }
};

CardModeration parseCardModeration(const QJsonValue &response, const QString &actor);
void getCardModeration(const QString &channel, const QString &target, const QString &actor,
    const QString &token, bool tv, const QObject *caller,
    std::function<void(CardModeration)> callback);

}  // namespace chatterino::TwitchGql
