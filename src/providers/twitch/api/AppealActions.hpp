// SPDX-License-Identifier: MIT
#pragma once

#include "providers/twitch/api/TwitchGql.hpp"
#include <algorithm>
#include <iterator>

namespace chatterino::appealcontext {
// Ascending timestamps. The appeal date is not a substitute for a ban time.
template <class Rows>
const typename Rows::value_type *lastBefore(const Rows &rows, const QDateTime &ban)
{
    if (!ban.isValid()) return nullptr;
    const auto it = std::lower_bound(rows.begin(), rows.end(), ban,
        [](const auto &row, const auto &time) { return row.time < time; });
    return it == rows.begin() ? nullptr : &*std::prev(it);
}
}  // namespace chatterino::appealcontext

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
std::optional<GqlUsercardMessagePage> parseSenderHistoryPage(
    const QJsonValue &response, const QString &senderId, const QString &cursor, bool appeal);
void getAppealMessages(const QString &channelId, const QString &senderId,
    const QString &cursor, const QString &oauthToken, const QObject *caller,
    std::function<void(GqlUsercardMessagePage)> successCallback,
    std::function<void(const QString &)> failureCallback, bool tv, bool appeal = true);
void getAppealActions(const QString &channelId, const QString &targetId,
    const QString &cursor, const QString &oauthToken, const QObject *caller,
    AppealSuccess success, std::function<void()> failure, bool tv);
void getAppealComments(const QString &channelId, const QString &targetId,
    const QString &cursor, const QString &oauthToken, const QObject *caller,
    AppealSuccess success, std::function<void()> failure, bool tv);

}  // namespace chatterino::TwitchGql
