#pragma once

#include "providers/twitch/api/TwitchGql.hpp"

namespace chatterino::TwitchGql {

// Keep the event timestamp returned by Twitch for matching an appeal to a ban.
void getTimedChatRestriction(
    const QString &channelId, const QString &userId, const QString &oauthToken,
    std::function<void(GqlChatRestrictionStatus, QDateTime)> successCallback,
    std::function<void(const QString &)> failureCallback, bool tv = false);

}  // namespace chatterino::TwitchGql
