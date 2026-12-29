// SPDX-FileCopyrightText: 2025 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "providers/twitch/eventsub/Connection.hpp"
#ifdef NOCTIS_PUBLIC_RELAY
#    include "widgets/helper/PublicBanMarkers.hpp"
#endif

#include "Application.hpp"
#include "common/QLogging.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "controllers/highlights/HighlightController.hpp"
#include "controllers/highlights/HighlightResult.hpp"
#include "messages/Link.hpp"
#include "messages/Message.hpp"
#include "messages/MessageBuilder.hpp"
#include "messages/MessageElement.hpp"
#include "providers/twitch/AutoModeration.hpp"
#include "providers/twitch/AutomationEventFields.hpp"
#include "providers/twitch/eventsub/Controller.hpp"
#include "providers/twitch/eventsub/HeldQueue.hpp"
#include "providers/twitch/JournalDeletion.hpp"
#include "common/UiLanguage.hpp"
#include "providers/twitch/eventsub/MessageBuilder.hpp"
#include "providers/twitch/eventsub/MessageHandlers.hpp"
#include "providers/twitch/eventsub/ModerationLiftHistory.hpp"
#include "providers/twitch/LiveRestriction.hpp"
#include "providers/twitch/PubSubManager.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "providers/twitch/TwitchBadge.hpp"
#include "providers/twitch/TwitchChannel.hpp"
#include "providers/twitch/TwitchIrcServer.hpp"
#include "singletons/Settings.hpp"
#include "singletons/Paths.hpp"
#include "singletons/StreamerMode.hpp"
#include "singletons/WindowManager.hpp"
#include "util/Helpers.hpp"
#include "util/PostToThread.hpp"

#include <boost/json.hpp>
#include <QCoreApplication>
#include <QTimer>
#include <QVariant>
#include <QVector>
#include <twitch-eventsub-ws/listener.hpp>
#include <twitch-eventsub-ws/session.hpp>

#include <algorithm>
#include <chrono>
#include <optional>

namespace {

using namespace chatterino;
using namespace chatterino::eventsub;

void notifyAutoModSubscription(const SubscriptionRequest &request,
                               const QString &session, heldqueue::Link state)
{
    const bool holds = request.subscriptionType == "automod.message.hold";
    if (!holds && request.subscriptionType != "automod.message.update")
        return;
    for (const auto &[key, room] : request.conditions)
    {
        if (key != "broadcaster_user_id")
            continue;
        // Never capture the request's authentication fields or notify while
        // holding the EventSub controller's subscription mutex.
        QTimer::singleShot(0, QCoreApplication::instance(),
                           [roomId = room, actor = request.ownerTwitchUserID, session, holds, state] {
            heldqueue::link(roomId, actor, session, holds, state);
        });
        return;
    }
}

namespace channel_moderate = lib::payload::channel_moderate::v2;

// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
const auto &LOG = chatterinoTwitchEventSub;

template <typename Action>
concept CanMakeModMessage = requires(
    EventSubMessageBuilder &builder, const channel_moderate::Event &event,
    const std::remove_cvref_t<Action> &action) {
    makeModerateMessage(builder, event, action);
};

template <typename Action>
concept CanHandleModMessage =
    requires(TwitchChannel *channel, const QDateTime &time,
             const channel_moderate::Event &event,
             const std::remove_cvref_t<Action> &action) {
        handleModerateMessage(channel, time, event, action);
    };

struct RecentRoleMod {
    QString key;
    QDateTime expiresAt;
};

// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
QVector<RecentRoleMod> recentRoleMods;

QString roleEventKey(const channel_moderate::Event &event,
                     const lib::String &targetLogin)
{
    const auto broadcaster = event.broadcasterUserLogin.qt().toLower();
    const auto moderator = event.moderatorUserLogin.qt().toLower();
    const auto target = targetLogin.qt().toLower();

    QString key;
    key.reserve(broadcaster.size() + moderator.size() + target.size() + 2);
    key.append(broadcaster);
    key.append(u'|');
    key.append(moderator);
    key.append(u'|');
    key.append(target);
    return key;
}

void pruneRecentRoleMods(const QDateTime &now)
{
    recentRoleMods.erase(
        std::remove_if(recentRoleMods.begin(), recentRoleMods.end(),
                       [&now](const auto &entry) {
                           return entry.expiresAt <= now;
                       }),
        recentRoleMods.end());
}

void rememberRecentRoleMod(const QString &key)
{
    const auto now = QDateTime::currentDateTimeUtc();
    pruneRecentRoleMods(now);

    recentRoleMods.push_back({key, now.addMSecs(2500)});
}

bool hasRecentRoleMod(const QString &key)
{
    const auto now = QDateTime::currentDateTimeUtc();
    pruneRecentRoleMods(now);

    return std::any_of(recentRoleMods.cbegin(), recentRoleMods.cend(),
                       [&key](const auto &entry) {
                           return entry.key == key;
                       });
}

std::optional<QString> deletedMessageID(const MessagePtr &message)
{
    if (!message || !message->flags.has(MessageFlag::ModerationAction))
    {
        return std::nullopt;
    }

    for (const auto &element : message->elements)
    {
        const auto link = element->getLink();
        if (link.type == Link::JumpToMessage && !link.value.isEmpty())
        {
            return link.value;
        }
    }

    return std::nullopt;
}

void addOrReplaceDeleteAction(TwitchChannel *channel, MessagePtr message)
{
    const auto messageID = deletedMessageID(message);
    if (!messageID)
    {
        channel->addMessage(message, MessageContext::Original);
        return;
    }

    if (auto original = channel->findMessageByID(*messageID))
    {
        original->flags.set(MessageFlag::Disabled);
        original->flags.set(MessageFlag::InvalidReplyTarget);
    }

    const auto messages = channel->getModerationSnapshot();
    auto it =
        std::find_if(messages.rbegin(), messages.rend(), [&](const auto &m) {
            const auto existingID = deletedMessageID(m);
            return existingID && *existingID == *messageID;
        });
    if (it != messages.rend())
    {
        channel->replaceMessage(*it, message);
        return;
    }

    channel->addMessage(message, MessageContext::Original);
}

}  // namespace

namespace chatterino::eventsub {

void Connection::onSessionWelcome(
    const lib::messages::Metadata &metadata,
    const lib::payload::session_welcome::Payload &payload)
{
    (void)metadata;
    qCDebug(LOG) << "On session welcome:" << payload.id.c_str();

    this->sessionID = QString::fromStdString(payload.id);
    for (const auto &request : this->subscriptions)
        notifyAutoModSubscription(request, this->sessionID, heldqueue::Link::Ready);
}

void Connection::onNotification(const lib::messages::Metadata &metadata,
                                const boost::json::value &jv)
{
    (void)metadata;
    auto jsonString = boost::json::serialize(jv);
    qCDebug(LOG) << "on notification: " << jsonString.c_str();
}

void Connection::onClose(std::unique_ptr<lib::Listener> self,
                         const std::optional<std::string> &reconnectURL)
{
    if (isAppAboutToQuit())
    {
        return;
    }

    auto *app = tryGetApp();
    if (!app)
    {
        return;
    }

    for (const auto &request : this->subscriptions)
        notifyAutoModSubscription(request, this->sessionID, heldqueue::Link::Interrupted);

    app->getEventSub()->reconnectConnection(std::move(self), reconnectURL,
                                            this->subscriptions);
}

void Connection::onChannelBan(
    const lib::messages::Metadata &metadata,
    const lib::payload::channel_ban::v1::Payload &payload)
{
    (void)metadata;
    qCDebug(LOG) << "On channel ban event for channel"
                 << payload.event.broadcasterUserLogin.c_str();
}

void Connection::onStreamOnline(
    const lib::messages::Metadata &metadata,
    const lib::payload::stream_online::v1::Payload &payload)
{
    (void)metadata;
    qCDebug(LOG) << "On stream online event for channel"
                 << payload.event.broadcasterUserLogin.c_str();
}

void Connection::onStreamOffline(
    const lib::messages::Metadata &metadata,
    const lib::payload::stream_offline::v1::Payload &payload)
{
    (void)metadata;
    qCDebug(LOG) << "On stream offline event for channel"
                 << payload.event.broadcasterUserLogin.c_str();
}

void Connection::onChannelChatNotification(
    const lib::messages::Metadata &metadata,
    const lib::payload::channel_chat_notification::v1::Payload &payload)
{
    (void)metadata;
    qCDebug(LOG) << "On channel chat notification for"
                 << payload.event.broadcasterUserLogin.c_str();
}

void Connection::onChannelUpdate(
    const lib::messages::Metadata &metadata,
    const lib::payload::channel_update::v1::Payload &payload)
{
    (void)metadata;
    qCDebug(LOG) << "On channel update for"
                 << payload.event.broadcasterUserLogin.c_str();
}

void Connection::onChannelChatMessage(
    const lib::messages::Metadata &metadata,
    const lib::payload::channel_chat_message::v1::Payload &payload)
{
    (void)metadata;

    qCDebug(LOG) << "Channel chat message event for"
                 << payload.event.broadcasterUserLogin.c_str();
}

void Connection::onChannelModerate(
    const lib::messages::Metadata &metadata,
    const lib::payload::channel_moderate::v2::Payload &payload)
{
    (void)metadata;

    auto channelPtr = getApp()->getTwitch()->getChannelOrEmpty(
        payload.event.broadcasterUserLogin.qt());
    if (channelPtr->isEmpty())
    {
        qCDebug(LOG)
            << "Channel moderate event for broadcaster we're not interested in"
            << payload.event.broadcasterUserLogin.qt();
        return;
    }

    auto *channel = dynamic_cast<TwitchChannel *>(channelPtr.get());
    if (channel == nullptr)
    {
        qCDebug(LOG)
            << "Channel moderate event for broadcaster is not a Twitch channel?"
            << payload.event.broadcasterUserLogin.qt();
        return;
    }

    auto now = chronoToQDateTime(metadata.messageTimestamp);

    std::visit(
        [&](auto &&action) {
            using Action = std::remove_cvref_t<decltype(action)>;
#ifdef NOCTIS_PUBLIC_RELAY
            // A hidden moderation line must still invalidate the marker. Never
            // use the event itself as evidence for showing a ban count.
            if constexpr (std::is_base_of_v<channel_moderate::Ban, Action> ||
                          std::is_base_of_v<channel_moderate::Unban, Action>)
            {
                if (!payload.event.isFromSharedChat() && !this->twitchUserID.isEmpty())
                    runInGuiThread([channelPtr, actor = this->twitchUserID,
                                    room = payload.event.broadcasterUserID.qt(),
                                    uid = action.userID.qt()] {
                        const auto account = getApp()->getAccounts()->twitch.getCurrent();
                        const auto *source = dynamic_cast<TwitchChannel *>(channelPtr.get());
                        if (!getApp()->isTest() && source && source->roomId() == room &&
                            account && account->getUserId() == actor)
                            publicBanMarkers().observeChange(uid);
                    });
            }
#endif
            if constexpr (std::is_same_v<Action, channel_moderate::Delete>)
            {
                if (!payload.event.isFromSharedChat() && !this->twitchUserID.isEmpty())
                {
                    runInGuiThread([channelPtr, now, actor = this->twitchUserID,
                                    room = payload.event.broadcasterUserID.qt(),
                                    uid = action.userID.qt(),
                                    moderator = payload.event.moderatorUserID.qt(),
                                    messageId = action.messageID.qt(), body = action.messageBody.qt()] {
                        const auto account = getApp()->getAccounts()->twitch.getCurrent();
                        const auto *source = dynamic_cast<TwitchChannel *>(channelPtr.get());
                        if (source && source->roomId() == room && account && account->getUserId() == actor)
                            journalDeletion::remember(actor, room, uid, moderator, messageId, body, now);
                    });
                }
            }
            static_assert(CanMakeModMessage<Action> ||
                              CanHandleModMessage<Action> ||
                              std::is_same_v<Action, std::string>,
                          "All actions must be handled");

            if constexpr (std::is_same_v<Action, std::string>)
            {
                qCWarning(LOG) << "Unhandled moderation action:"
                               << QUtf8StringView(action);
            }

            if constexpr (CanMakeModMessage<Action>)
            {
                // FIXME: This message should still be added, but instead hidden during layout if the setting is enabled.
                if (getSettings()->hideDeletionActions)
                {
                    return;
                }
                EventSubMessageBuilder builder(channel, now);
                builder->loginName = payload.event.moderatorUserLogin.qt();
                makeModerateMessage(builder, payload.event, action);
                auto msg = builder.release();
                if constexpr (std::is_base_of_v<channel_moderate::Unban, Action> ||
                              std::is_base_of_v<channel_moderate::Untimeout, Action>)
                {
                    const auto eventId = QString::fromStdString(metadata.messageID);
                    const auto accountId = this->twitchUserID;
                    const auto room = payload.event.broadcasterUserID.qt();
                    const auto &event = payload.event;
                    const auto id = eventId.isEmpty() ? QString{} : QStringLiteral("eventsub-lift:") + eventId;
                    QJsonObject record{{"id", id}, {"time", now.toUTC().toString(Qt::ISODateWithMs)},
                        {"kind", std::is_base_of_v<channel_moderate::Unban, Action> ? QStringLiteral("unban") : QStringLiteral("untimeout")},
                        {"actor", event.moderatorUserLogin.qt()}, {"actorName", event.moderatorUserName.qt()},
                        {"targetId", action.userID.qt()}, {"target", action.userLogin.qt()}, {"targetName", action.userName.qt()}};
                    if (event.isFromSharedChat())
                    {
                        record.insert("source", event.sourceBroadcasterUserLogin->qt());
                        record.insert("sourceName", event.sourceBroadcasterUserName->qt());
                    }
                    runInGuiThread([channelPtr, msg, record, accountId, room, id] {
                        auto *source = dynamic_cast<TwitchChannel *>(channelPtr.get());
                        const auto account = getApp()->getAccounts()->twitch.getCurrent();
                        if (!source || source->isEmpty())
                            return;
                        // Keep the established live-display path for events without
                        // a bound subscription (including snapshot fixtures). Only
                        // confirmed account/room deliveries receive a persistent ID.
                        if (accountId.isEmpty())
                        {
                            source->addMessage(msg, MessageContext::Original);
                            return;
                        }
                        if (!account || account->isAnon() || account->getUserId() != accountId ||
                            source->roomId() != room)
                            return;
                        msg->id = id;
                        if (!id.isEmpty() && source->hasModRights() && !record.contains("source"))
                            liveRestriction::observe(accountId, room, record.value("targetId").toString(),
                                {liveRestriction::Kind::Lift, liftHistory::time(record), {}});
                        const auto name = liftHistory::fileName(accountId, room);
                        if (!id.isEmpty() && !name.isEmpty() && !getApp()->isTest())
                        {
                            if (!liftHistory::append(getApp()->getPaths().cacheFilePath(name), record, QDateTime::currentDateTimeUtc()))
                                qCWarning(LOG) << "Failed to save moderation lift history";
                        }
                        if (id.isEmpty() || !source->findMessageByID(id))
                            source->addMessage(msg, MessageContext::Original);
                    });
                }
                else if constexpr (std::is_same_v<Action, channel_moderate::Mod>)
                {
                    const auto key =
                        roleEventKey(payload.event, action.userLogin);
                    runInGuiThread([channelPtr, msg, key] {
                        auto *roleChannel =
                            dynamic_cast<TwitchChannel *>(channelPtr.get());
                        if (roleChannel == nullptr || roleChannel->isEmpty())
                        {
                            return;
                        }

                        rememberRecentRoleMod(key);
                        roleChannel->addMessage(msg, MessageContext::Original);
                    });
                }
                else if constexpr (std::is_same_v<Action,
                                                  channel_moderate::Unvip>)
                {
                    const auto key =
                        roleEventKey(payload.event, action.userLogin);
                    runInGuiThread([channelPtr, msg, key] {
                        QTimer::singleShot(1500, [channelPtr, msg, key] {
                            if (hasRecentRoleMod(key))
                            {
                                return;
                            }

                            auto *delayedChannel =
                                dynamic_cast<TwitchChannel *>(channelPtr.get());
                            if (delayedChannel == nullptr ||
                                delayedChannel->isEmpty())
                            {
                                return;
                            }

                            delayedChannel->addMessage(
                                msg, MessageContext::Original);
                        });
                    });
                }
                else
                {
                    runInGuiThread([channel, msg] {
                        if constexpr (std::is_same_v<Action,
                                                     channel_moderate::Delete>)
                        {
                            addOrReplaceDeleteAction(channel, msg);
                        }
                        else
                        {
                            channel->addMessage(msg, MessageContext::Original);
                        }
                    });
                }
            }

            if constexpr (CanHandleModMessage<Action>)
            {
                if constexpr (std::is_base_of_v<channel_moderate::Ban, Action> ||
                              std::is_base_of_v<channel_moderate::Timeout, Action>)
                {
                    const auto &event = payload.event;
                    const auto eventId = QString::fromStdString(metadata.messageID);
                    const auto accountId = this->twitchUserID;
                    const auto room = event.broadcasterUserID.qt();
                    if (!eventId.isEmpty() && !accountId.isEmpty())
                    {
                        QJsonObject record{{"id", QStringLiteral("eventsub-action:") + eventId},
                            {"time", now.toUTC().toString(Qt::ISODateWithMs)},
                            {"kind", std::is_base_of_v<channel_moderate::Ban, Action> ? QStringLiteral("ban") : QStringLiteral("timeout")},
                            {"actor", event.moderatorUserLogin.qt()}, {"actorName", event.moderatorUserName.qt()},
                            {"targetId", action.userID.qt()}, {"target", action.userLogin.qt()},
                            {"targetName", action.userName.qt()}};
                        QDateTime timeoutEnd;
                        if constexpr (std::is_base_of_v<channel_moderate::Timeout, Action>)
                        {
                            timeoutEnd = QDateTime::fromMSecsSinceEpoch(
                                std::chrono::duration_cast<std::chrono::milliseconds>(
                                    action.expiresAt.time_since_epoch()).count(), Qt::UTC);
                            const std::chrono::system_clock::time_point stamp{
                                std::chrono::milliseconds{now.toMSecsSinceEpoch()}};
                            const auto duration = std::chrono::round<std::chrono::seconds>(action.expiresAt - stamp).count();
                            if (duration > 0 && duration <= 14 * 24 * 60 * 60)
                                record.insert("duration", int(duration));
                        }
                        if (event.isFromSharedChat())
                            record.insert("source", event.sourceBroadcasterUserLogin->qt());
                        runInGuiThread([channelPtr, accountId, room, record, timeoutEnd] {
                            const auto account = getApp()->getAccounts()->twitch.getCurrent();
                            const auto *source = dynamic_cast<TwitchChannel *>(channelPtr.get());
                            if (getApp()->isTest() || !source || !account || account->isAnon() ||
                                account->getUserId() != accountId || source->roomId() != room)
                                return;
                            if (source->hasModRights() && !record.contains("source"))
                                liveRestriction::observe(accountId, room, record.value("targetId").toString(),
                                    {record.value("kind").toString() == u"ban" ? liveRestriction::Kind::Ban
                                                                               : liveRestriction::Kind::Timeout,
                                     liftHistory::time(record), timeoutEnd});
                            const auto name = liftHistory::fileName(accountId, room);
                            if (!name.isEmpty() &&
                                !liftHistory::append(getApp()->getPaths().cacheFilePath(name), record, QDateTime::currentDateTimeUtc()))
                                qCWarning(LOG) << "Failed to save moderation actor history";
                        });
                    }
                }
                handleModerateMessage(channel, now, payload.event, action);
            }
        },
        payload.event.action);
}

void Connection::onAutomodMessageHold(
    const lib::messages::Metadata &metadata,
    const lib::payload::automod_message_hold::v2::Payload &payload)
{
    const auto channel = std::dynamic_pointer_cast<TwitchChannel>(
        getApp()->getTwitch()->getChannelOrEmpty(payload.event.broadcasterUserLogin.qt()));
    if (!channel || channel->isEmpty())
    {
        qCDebug(LOG)
            << "Automod message hold for broadcaster we're not interested in"
            << payload.event.broadcasterUserLogin.qt();
        return;
    }

    auto time = chronoToQDateTime(metadata.messageTimestamp);
    auto [message, messageAlert] =
        makeAutomodHoldMessage(channel.get(), time, payload.event);

    const auto held = automoderation::heldTimestamp(
        QString::fromStdString(payload.event.heldAt));
    const auto room = payload.event.broadcasterUserID.qt();
    const auto sender = payload.event.userID.qt();
    const auto author = payload.event.userLogin.qt();
    const auto messageId = payload.event.messageID.qt();
    const auto text = payload.event.message.text.qt();
    const auto reason = std::visit([](const auto &value) -> QString {
        using Reason = std::remove_cvref_t<decltype(value)>;
        if constexpr (std::is_same_v<Reason, lib::automod::AutomodReason>)
            return uiText("%1 level %2").arg(uiText(value.category.qt()), QString::number(value.level));
        else if constexpr (std::is_same_v<Reason, lib::automod::BlockedTermReason>)
            return uiText("blocked term usage");
        else
            return uiText(QString::fromStdString(value).replace(u'_', u' '));
    }, payload.event.reason);
    runInGuiThread([channel, message, messageAlert, room, sender, author, messageId, text, held,
                    time, reason, actor = this->twitchUserID] {
        // The socket may belong to a previous account by the time the GUI
        // processes this event. Actorless snapshots only render in tests.
        if (actor.isEmpty())
        {
            if (!getApp()->isTest()) return;
        }
        else
        {
            const auto account = getApp()->getAccounts()->twitch.getCurrent();
            if (!account || account->isAnon() || account->getUserId() != actor ||
                room.isEmpty() || channel->roomId() != room || messageId.isEmpty() ||
                !heldqueue::hold(room, actor, message->id,
                                 {message, sender, text, reason, held.isValid() ? held : time}))
                return;
        }
        MessageBuilder::triggerHighlights(channel.get(), messageAlert);
        if (!actor.isEmpty() && held.isValid())
            observeAutoModerationHeldMessage(*channel, room, sender, author,
                messageId, text, held.toMSecsSinceEpoch(), time.toMSecsSinceEpoch());

        channel->addMessage(message, MessageContext::Original);

        getApp()->getTwitch()->getAutomodChannel()->addMessage(
            message, MessageContext::Original);

        if (getSettings()->showAutomodInMentions)
        {
            getApp()->getTwitch()->getMentionsChannel()->addMessage(
                message, MessageContext::Original);
        }
    });
}
void Connection::onAutomodMessageUpdate(
    const lib::messages::Metadata &metadata,
    const lib::payload::automod_message_update::v2::Payload &payload)
{
    const auto channel = std::dynamic_pointer_cast<TwitchChannel>(
        getApp()->getTwitch()->getChannelOrEmpty(payload.event.broadcasterUserLogin.qt()));
    if (!channel || channel->isEmpty())
    {
        qCDebug(LOG)
            << "Automod message hold for broadcaster we're not interested in"
            << payload.event.broadcasterUserLogin.qt();
        return;
    }

    // Gray out approve/deny button upon "ALLOWED" and "DENIED" statuses
    // They are versions of automod_message_(denied|approved) but for mods.
    auto id = "automod_" + payload.event.messageID.qt();
    const auto &event = payload.event;
    const heldqueue::Decision decision{
        id, QString::fromStdString(event.moderatorUserID),
        QString::fromStdString(event.moderatorUserLogin),
        QString::fromStdString(event.status).toLower(), chronoToQDateTime(metadata.messageTimestamp)};
    runInGuiThread([channel, id, decision, actor = this->twitchUserID,
                    room = event.broadcasterUserID.qt()] {
        if (!actor.isEmpty())
        {
            if (room.isEmpty() || channel->roomId() != room)
                return;
            // Close the original actor's queue, but never touch the chat
            // now displayed for another account.
            heldqueue::resolve(room, actor, id, decision);
            const auto account = getApp()->getAccounts()->twitch.getCurrent();
            if (!account || account->isAnon() || account->getUserId() != actor)
                return;
        }
        else if (!getApp()->isTest())
            return;
        channel->disableMessage(id);
    });
}

void Connection::onChannelSuspiciousUserMessage(
    const lib::messages::Metadata &metadata,
    const lib::payload::channel_suspicious_user_message::v1::Payload &payload)
{
    // monitored chats are received over irc; in the future, we will use eventsub instead
    if (payload.event.lowTrustStatus !=
        lib::suspicious_users::Status::Restricted)
    {
        qCInfo(LOG) << "Ignoring low trust status message from user"
                    << payload.event.userLogin.qt() << "because status is"
                    << static_cast<std::uint8_t>(payload.event.lowTrustStatus);
        return;
    }

    auto *channel = dynamic_cast<TwitchChannel *>(
        getApp()
            ->getTwitch()
            ->getChannelOrEmpty(payload.event.broadcasterUserLogin.qt())
            .get());
    if (!channel || channel->isEmpty())
    {
        qCDebug(LOG)
            << "Suspicious message for broadcaster we're not interested in"
            << payload.event.broadcasterUserLogin.qt();
        return;
    }

    auto time = chronoToQDateTime(metadata.messageTimestamp);
    auto header = makeSuspiciousUserMessageHeader(channel, time, payload.event);
    auto body = makeSuspiciousUserMessageBody(channel, time, payload.event);

    runInGuiThread([channel, header, body] {
        channel->addMessage(header, MessageContext::Original);
        channel->addMessage(body, MessageContext::Original);
    });
}

void Connection::onChannelSuspiciousUserUpdate(
    const lib::messages::Metadata &metadata,
    const lib::payload::channel_suspicious_user_update::v1::Payload &payload)
{
    auto *channel = dynamic_cast<TwitchChannel *>(
        getApp()
            ->getTwitch()
            ->getChannelOrEmpty(payload.event.broadcasterUserLogin.qt())
            .get());
    if (!channel || channel->isEmpty())
    {
        qCDebug(LOG) << "Channel Suspicious User Update for broadcaster we're "
                        "not interested in"
                     << payload.event.broadcasterUserLogin.qt();
        return;
    }

    auto time = chronoToQDateTime(metadata.messageTimestamp);
    auto message = makeSuspiciousUserUpdate(channel, time, payload.event);

    runInGuiThread([channel, message] {
        channel->addMessage(message, MessageContext::Original);
    });
}

void Connection::onChannelChatUserMessageHold(
    const lib::messages::Metadata &metadata,
    const lib::payload::channel_chat_user_message_hold::v1::Payload &payload)
{
    auto channel = std::dynamic_pointer_cast<TwitchChannel>(
        getApp()->getTwitch()->getChannelOrEmpty(
            payload.event.broadcasterUserLogin.qt()));
    if (!channel || channel->isEmpty())
    {
        qCDebug(LOG) << "Channel Chat User Message Hold for broadcaster we're "
                        "not interested in"
                     << payload.event.broadcasterUserLogin.qt();
        return;
    }

    auto time = chronoToQDateTime(metadata.messageTimestamp);
    auto message = makeUserMessageHeldMessage(channel.get(), time, payload.event);

    runInGuiThread([channel, message, userId = payload.event.userID.qt()] {
        const auto account = getApp()->getAccounts()->twitch.getCurrent();
        if (account && !account->isAnon() && account->getUserId() == userId)
            channel->addMessage(message, MessageContext::Original);
    });
}

void Connection::onChannelChatUserMessageUpdate(
    const lib::messages::Metadata &metadata,
    const lib::payload::channel_chat_user_message_update::v1::Payload &payload)
{
    auto *channel = dynamic_cast<TwitchChannel *>(
        getApp()
            ->getTwitch()
            ->getChannelOrEmpty(payload.event.broadcasterUserLogin.qt())
            .get());
    if (!channel || channel->isEmpty())
    {
        qCDebug(LOG)
            << "Channel Chat User Message Update for broadcaster we're "
               "not interested in"
            << payload.event.broadcasterUserLogin.qt();
        return;
    }

    auto time = chronoToQDateTime(metadata.messageTimestamp);
    auto message = makeUserMessageUpdateMessage(channel, time, payload.event);

    runInGuiThread([channel, message] {
        channel->addMessage(message, MessageContext::Original);
    });
}

void Connection::onChannelFollow(
    const lib::messages::Metadata &metadata,
    const lib::payload::channel_follow::v2::Payload &payload)
{
    if (!getSettings()->showFollowEventsInChat)
    {
        return;
    }

    auto *channel = dynamic_cast<TwitchChannel *>(
        getApp()
            ->getTwitch()
            ->getChannelOrEmpty(payload.event.broadcasterUserLogin.qt())
            .get());
    if (!channel || channel->isEmpty())
    {
        qCDebug(LOG) << "Channel follow event for broadcaster we're not "
                        "interested in"
                     << payload.event.broadcasterUserLogin.qt();
        return;
    }

    const auto login = payload.event.userLogin.qt();
    const auto time = chronoToQDateTime(metadata.messageTimestamp);
    auto message = makeFollowMessage(channel, time, payload.event);

    runInGuiThread([channel, login, message = std::move(message)] {
        auto msg = message;

        auto [highlighted, highlightResult] = getApp()->getHighlights()->check(
            {}, {}, login, msg->messageText, msg->flags);
        if (highlighted)
        {
            msg->flags.set(MessageFlag::Highlighted);
            msg->highlightColor = highlightResult.color;

            MessageBuilder::triggerHighlights(
                channel, msg,
                {
                    .customSound =
                        highlightResult.customSoundUrl.value_or<QUrl>({}),
                    .playSound = highlightResult.playSound,
                    .windowAlert = highlightResult.alert,
                });
        }

        channel->addMessage(msg, MessageContext::Original);
    });
}

QString Connection::getSessionID() const
{
    return this->sessionID;
}

bool Connection::isSubscribedTo(const SubscriptionRequest &request) const
{
    return this->subscriptions.contains(request);
}

void Connection::markRequestSubscribed(const SubscriptionRequest &request)
{
    assert((this->twitchUserID.isEmpty() ||
            this->twitchUserID == request.ownerTwitchUserID) &&
           "A subscription was made when another user's subscriptions were "
           "still active");

    this->twitchUserID = request.ownerTwitchUserID;

    this->subscriptions.emplace(request);
    notifyAutoModSubscription(request, this->sessionID, heldqueue::Link::Ready);
}

void Connection::markRequestUnsubscribed(const SubscriptionRequest &request)
{
    this->subscriptions.erase(request);
    notifyAutoModSubscription(request, this->sessionID, heldqueue::Link::Unsubscribed);

    if (this->subscriptions.empty())
    {
        // TODO: Verify that it's fine for us to reuse a connection for another
        // user after all old subscriptions are gone
        this->twitchUserID.clear();
        this->alternateHelixAuth.reset();
    }
}

void Connection::claimHelixAuthMode(bool alternate)
{
    if (!this->alternateHelixAuth.has_value())
    {
        this->alternateHelixAuth = alternate;
    }
}

bool Connection::canHandleSubscription(const SubscriptionRequest &request) const
{
    if (!this->twitchUserID.isEmpty() &&
        this->twitchUserID != request.ownerTwitchUserID)
    {
        return false;
    }

    const bool wantsAlternateAuth = !request.helixOAuthToken.isEmpty();
    if (this->alternateHelixAuth.has_value() &&
        *this->alternateHelixAuth != wantsAlternateAuth)
    {
        return false;
    }

    return true;
}

void Connection::debug()
{
    for (const auto &request : this->subscriptions)
    {
        qCInfo(LOG).noquote().nospace()
            << this->getSessionID() << " -> " << request;
    }
}

}  // namespace chatterino::eventsub
