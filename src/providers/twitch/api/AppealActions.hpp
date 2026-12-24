// SPDX-License-Identifier: MIT
#pragma once

#include "providers/twitch/api/TwitchGql.hpp"

namespace chatterino::TwitchGql {

// Keep the continuation opaque: each action type advances independently.
enum class AppealHistory { Actions, BasicActions, Comments };
struct AppealPage {
    GqlModerationActionLogPage data;
    bool incomplete = false;
};

std::optional<AppealPage> parseAppealPage(const QJsonValue &response,
    const QString &channelId, const QString &targetId, const QString &cursor,
    AppealHistory history);

using AppealSuccess = std::function<void(GqlModerationActionLogPage, bool)>;
void getAppealMessages(const QString &channelId, const QString &senderId,
    const QString &cursor, const QString &oauthToken, const QObject *caller,
    std::function<void(GqlUsercardMessagePage)> successCallback,
    std::function<void(const QString &)> failureCallback, bool tv);
void getAppealActions(const QString &channelId, const QString &targetId,
    const QString &cursor, const QString &oauthToken, const QObject *caller,
    AppealSuccess success, std::function<void()> failure, bool tv);
void getAppealComments(const QString &channelId, const QString &targetId,
    const QString &cursor, const QString &oauthToken, const QObject *caller,
    AppealSuccess success, std::function<void()> failure, bool tv);

}  // namespace chatterino::TwitchGql
