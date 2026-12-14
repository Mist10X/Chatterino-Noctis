// SPDX-License-Identifier: MIT
#pragma once

#include <QDateTime>
#include <QString>
#include <QStringView>

#include <functional>
#include <memory>

class QJsonArray;

namespace chatterino {
class TwitchAccount;
class TwitchChannel;

namespace autoreply {

inline constexpr QStringView FollowageToken = u"{followage}";

enum class FollowageLookup { Unavailable, OwnFollow, ChannelFollower };

inline FollowageLookup followageLookup(bool own, bool moderator,
                                       bool readOwn, bool readFollowers)
{
    if (own && readOwn)
        return FollowageLookup::OwnFollow;
    if (moderator && readFollowers)
        return FollowageLookup::ChannelFollower;
    return FollowageLookup::Unavailable;
}

QString formatFollowage(const QDateTime &followedAt, const QDateTime &now);
QString unavailableFollowage();

void rememberFollowageScopes(const std::shared_ptr<TwitchAccount> &account,
                             const QJsonArray &scopes);
void forgetFollowageScopes(const TwitchAccount *account);

// Performs at most one lookup for the chosen reply and never blocks the GUI.
void resolveFollowage(TwitchChannel &channel, const QString &authorId,
                      QString reply, std::function<void(QString)> ready);

}  // namespace autoreply
}  // namespace chatterino
