// SPDX-License-Identifier: MIT
#include "providers/twitch/AutoReplyFollowage.hpp"

#include "Application.hpp"
#include "common/UiLanguage.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "providers/twitch/TwitchChannel.hpp"
#include "providers/twitch/api/Helix.hpp"

#include <QCoreApplication>
#include <QJsonArray>

#include <algorithm>
#include <optional>
#include <utility>

namespace chatterino::autoreply {
namespace {

struct ValidatedScopes
{
    std::weak_ptr<TwitchAccount> account;
    bool readOwn = false;
    bool readFollowers = false;
};

ValidatedScopes scopes;

bool validUserId(const QString &id)
{
    return !id.isEmpty() && id.size() <= 20 && id.front() != u'0' &&
           std::ranges::all_of(id, [](const QChar ch) { return ch >= u'0' && ch <= u'9'; });
}

bool canReadFollowers(const TwitchChannel &channel, const TwitchAccount &account)
{
    return channel.roomId() == account.getUserId() || channel.isMod();
}

}  // namespace

QString unavailableFollowage()
{
    return uiText("follow date unavailable");
}

QString formatFollowage(const QDateTime &followedAt, const QDateTime &now)
{
    if (!followedAt.isValid() || !now.isValid() || followedAt > now)
        return unavailableFollowage();
    return followedAt.toLocalTime().toString(QStringLiteral("dd.MM.yyyy"));
}

void rememberFollowageScopes(const std::shared_ptr<TwitchAccount> &account,
                             const QJsonArray &validated)
{
    const auto has = [&](QStringView scope) {
        return std::ranges::any_of(validated, [&](const auto &value) {
            return value.toString() == scope;
        });
    };
    scopes = {account, has(u"user:read:follows"), has(u"moderator:read:followers")};
}

void forgetFollowageScopes(const TwitchAccount *account)
{
    if (scopes.account.lock().get() == account)
        scopes = {};
}

void resolveFollowage(TwitchChannel &channel, const QString &authorId,
                      QString reply, std::function<void(QString)> ready)
{
    if (!reply.contains(FollowageToken))
    {
        ready(std::move(reply));
        return;
    }
    const auto substitute = [reply = std::move(reply), ready = std::move(ready)](const QString &value) {
        QString resolved = reply;
        resolved.replace(FollowageToken.toString(), value);
        ready(std::move(resolved));
    };
    const auto account = getApp()->getAccounts()->twitch.getCurrent();
    const auto room = channel.roomId();
    if (!account || account->isAnon() || channel.isAnonymous() ||
        !validUserId(room) || !validUserId(authorId) ||
        scopes.account.lock() != account)
    {
        substitute(unavailableFollowage());
        return;
    }

    const auto lookup = followageLookup(authorId == account->getUserId(),
        canReadFollowers(channel, *account), scopes.readOwn, scopes.readFollowers);
    static int pending = 0;
    if (lookup == FollowageLookup::Unavailable || pending >= 8)
    {
        substitute(unavailableFollowage());
        return;
    }

    // Only the selected account's authenticated Helix client is used, even
    // when an Owner reply is configured to send from a different account.
    ++pending;
    const auto done = [account, room, lookup, weak = channel.weakFromThis(), substitute](
                          bool success, std::optional<QDateTime> followedAt) {
        --pending;
        const auto live = weak.lock();
        if (isAppAboutToQuit() || !live || live->roomId() != room ||
            live->isAnonymous() || account != getApp()->getAccounts()->twitch.getCurrent())
            return;
        if (!success || scopes.account.lock() != account ||
            (lookup == FollowageLookup::ChannelFollower &&
             (!scopes.readFollowers || !canReadFollowers(*live, *account))) ||
            (lookup == FollowageLookup::OwnFollow && !scopes.readOwn))
        {
            substitute(unavailableFollowage());
            return;
        }
        substitute(followedAt ? formatFollowage(*followedAt, QDateTime::currentDateTimeUtc())
                              : uiText("does not follow this channel"));
    };
    const auto failed = [done](const QString &) { done(false, std::nullopt); };
    if (lookup == FollowageLookup::OwnFollow)
    {
        getHelix()->getFollowedChannel(authorId, room, QCoreApplication::instance(),
            [done, room](const std::optional<HelixFollowedChannel> &response) {
                done(!response || response->broadcasterID == room,
                     response ? std::optional{response->followedAt} : std::nullopt);
            }, failed);
    }
    else
    {
        getHelix()->getChannelFollowers(room, authorId,
            [done](const HelixGetChannelFollowersResponse &response) {
                done(true, response.specifiedFollower
                               ? std::optional{response.specifiedFollower->followedAt}
                               : std::nullopt);
            }, failed);
    }
}

}  // namespace chatterino::autoreply
