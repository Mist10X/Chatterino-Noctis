// SPDX-FileCopyrightText: 2019 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "common/ChannelChatters.hpp"

#include "common/Channel.hpp"
#include "controllers/ignores/IgnoreController.hpp"
#include "debug/AssertInGuiThread.hpp"
#include "messages/MessageBuilder.hpp"
#include "providers/twitch/TwitchAccount.hpp"

#include <QColor>

namespace chatterino {
namespace {

auto &twitchChatterColors()
{
    static UniqueAccess<cache::lru_cache<QString, QRgb>> colors(
        ChannelChatters::maxChatterColorCount);
    return colors;
}

}  // namespace

ChannelChatters::ChannelChatters(Channel &channel)
    : channel_(channel)
    , chatterColors_(ChannelChatters::maxChatterColorCount)
{
}

SharedAccessGuard<const ChatterSet> ChannelChatters::accessChatters() const
{
    return this->chatters_.accessConst();
}

void ChannelChatters::addRecentChatter(const QString &user)
{
    auto chatters = this->chatters_.access();
    chatters->addRecentChatter(user);
}

void ChannelChatters::addJoinedUser(const QString &user, bool isMod,
                                    bool isBroadcaster)
{
    assertInGuiThread();

    if (isIgnoredMessage(IgnoredMessageParameters{
            .message = {},
            .twitchUserID = {},
            .twitchUserLogin = user,
            .isMod = isMod,
            .isBroadcaster = isBroadcaster,
        }))
    {
        return;
    }

    this->joinedUsers_.access()->append(user);

    if (!this->joinedUsersMergeQueued_)
    {
        this->joinedUsersMergeQueued_ = true;

        QTimer::singleShot(500, &this->lifetimeGuard_, [this] {
            auto joinedUsers = this->joinedUsers_.access();
            joinedUsers->sort();

            this->channel_.addMessage(
                MessageBuilder::makeListOfUsersMessage(
                    "Users joined:", *joinedUsers, &this->channel_,
                    {MessageFlag::Collapsed}),
                MessageContext::Original);

            joinedUsers->clear();
            this->joinedUsersMergeQueued_ = false;
        });
    }
}

void ChannelChatters::addPartedUser(const QString &user, bool isMod,
                                    bool isBroadcaster)
{
    assertInGuiThread();

    if (isIgnoredMessage(IgnoredMessageParameters{
            .message = {},
            .twitchUserID = {},
            .twitchUserLogin = user,
            .isMod = isMod,
            .isBroadcaster = isBroadcaster,
        }))
    {
        return;
    }

    this->partedUsers_.access()->append(user);

    if (!this->partedUsersMergeQueued_)
    {
        this->partedUsersMergeQueued_ = true;

        QTimer::singleShot(500, &this->lifetimeGuard_, [this] {
            auto partedUsers = this->partedUsers_.access();
            partedUsers->sort();

            this->channel_.addMessage(
                MessageBuilder::makeListOfUsersMessage(
                    "Users parted:", *partedUsers, &this->channel_,
                    {MessageFlag::Collapsed}),
                MessageContext::Original);

            partedUsers->clear();
            this->partedUsersMergeQueued_ = false;
        });
    }
}

void ChannelChatters::updateOnlineChatters(
    const std::unordered_set<QString> &usernames)
{
    auto chatters = this->chatters_.access();
    chatters->updateOnlineChatters(usernames);
}

size_t ChannelChatters::colorsSize() const
{
    auto size = this->chatterColors_.access()->size();
    return size;
}

void ChannelChatters::setMentionFlag(MessageElementFlag flag)
{
    this->mentionFlags_ = flag;
}

QColor ChannelChatters::getUserColor(const QString &user) const
{
    const auto lowerUser = user.toLower();
    {
        const auto chatterColors = this->chatterColors_.access();
        if (chatterColors->exists(lowerUser))
        {
            return QColor::fromRgb(chatterColors->get(lowerUser));
        }
    }
    if (this->channel_.getType() == Channel::Type::Twitch)
    {
        const auto colors = twitchChatterColors().access();
        if (colors->exists(lowerUser))
        {
            return QColor::fromRgb(colors->get(lowerUser));
        }
    }
    return {};
}

void ChannelChatters::setUserColor(const QString &user, const QColor &color)
{
    if (user.isEmpty() || !color.isValid())
    {
        return;
    }
    const auto lowerUser = user.toLower();
    this->chatterColors_.access()->put(lowerUser, color.rgb());
    if (this->channel_.getType() == Channel::Type::Twitch)
    {
        twitchChatterColors().access()->put(lowerUser, color.rgb());
    }
}

}  // namespace chatterino
