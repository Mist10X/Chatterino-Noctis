// SPDX-FileCopyrightText: 2018 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "providers/twitch/TwitchIrcServer.hpp"
#include "providers/twitch/WhisperHistory.hpp"

#include "providers/twitch/Mist1XMark.hpp"
#include "providers/twitch/AutomationEchoes.hpp"

#include "Application.hpp"
#include "common/Channel.hpp"
#include "common/Common.hpp"
#include "common/Env.hpp"
#include "common/Literals.hpp"
#include "common/QLogging.hpp"
#include "common/UiLanguage.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "controllers/channelpoints/ChannelPointsBackgroundPoll.hpp"
#include "messages/Message.hpp"
#include "messages/Emote.hpp"
#include "messages/MessageBuilder.hpp"
#include "providers/bttv/BttvEmotes.hpp"
#include "providers/bttv/BttvLiveUpdates.hpp"
#include "providers/bttv/liveupdates/BttvLiveUpdateMessages.hpp"  // IWYU pragma: keep
#include "providers/ffz/FfzEmotes.hpp"
#include "providers/irc/IrcConnection2.hpp"
#include "providers/moltorino/MoltorinoSupporterBadges.hpp"
#include "providers/moltorino/MoltorinoAuth.hpp"
#include "providers/seventv/eventapi/Dispatch.hpp"
#include "providers/seventv/SeventvEmotes.hpp"
#include "providers/seventv/SeventvEventAPI.hpp"
#include "providers/seventv/SeventvPersonalEmotes.hpp"
#include "providers/seventv/SeventvPersonalLookup.hpp"
#include "providers/twitch/api/Helix.hpp"
#include "providers/twitch/IrcMessageHandler.hpp"
#include "providers/twitch/EventReplyInput.hpp"
#include "providers/twitch/RepeatCommand.hpp"
#include "providers/twitch/PubSubManager.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "providers/twitch/TwitchBadges.hpp"
#include "providers/twitch/TwitchChannel.hpp"
#include "providers/twitch/ChatSendTracker.hpp"
#include "providers/twitch/TwitchCommon.hpp"
#include "providers/twitch/TwitchHelpers.hpp"
#include "singletons/Settings.hpp"
#include "singletons/WindowManager.hpp"
#include "widgets/helper/TabAvatars.hpp"
#include "util/PostToThread.hpp"
#include "util/RatelimitBucket.hpp"
#include "util/Twitch.hpp"

#include <IrcCommand>
#include <IrcMessage>
#include <pajlada/signals/signal.hpp>
#include <pajlada/signals/signalholder.hpp>
#include <QCoreApplication>
#include <QMetaEnum>
#include <QRandomGenerator>
#include <QTimer>

#include <algorithm>
#include <cassert>
#include <functional>
#include <mutex>
#include <ranges>

using namespace std::chrono_literals;

namespace {

using namespace chatterino;

// Ratelimits for anonymousJoinBucket_
constexpr int JOIN_RATELIMIT_BUDGET = 18;
constexpr int BOT_JOIN_RATELIMIT_BUDGET = 2000;
constexpr int JOIN_RATELIMIT_COOLDOWN = 12500;

bool isWarningAcknowledgeNotice(const QString &text)
{
    return text.startsWith(
               "You received a Warning from a moderator in this channel.",
               Qt::CaseInsensitive) ||
           text.contains("Acknowledge the Warning at", Qt::CaseInsensitive);
}

void refreshOwnWhisperSpelling(const ChannelPtr &channel)
{
    const auto account = getApp()->getAccounts()->twitch.getCurrent();
    const auto uid = account->getUserId();
    const auto login = account->getUserName();
    if (account->isAnon())
        return;
    if (account->hasVerifiedDisplayName())
    {
        whisperhistory::applyDisplayName(*channel, uid, login,
                                         account->getDisplayName());
        return;
    }
    const auto messages = channel->getMessageSnapshot();
    if (!std::ranges::any_of(messages, [&](const auto &message) {
            return message->userID == uid &&
                   message->loginName.compare(login, Qt::CaseInsensitive) == 0 &&
                   (message->displayName.isEmpty() ||
                    message->displayName == message->displayName.toLower());
        }))
        return;
    getHelix()->getUserById(uid, [weak = std::weak_ptr(channel), uid, login](const HelixUser &user) {
        if (user.id != uid || user.login.compare(login, Qt::CaseInsensitive) != 0)
            return;
        whisperhistory::rememberDisplayName(uid, uid, login, user.displayName);
        if (getApp()->getAccounts()->twitch.getCurrent()->getUserId() == uid)
            if (const auto locked = weak.lock())
                whisperhistory::applyDisplayName(*locked, uid, login, user.displayName);
    }, [] {});
}

void restoreWhispersWithBadges(const ChannelPtr &channel)
{
    const auto uid = getApp()->getAccounts()->twitch.getCurrent()->getUserId();
    whisperhistory::loadPage(uid, channel, true, [uid, channel](QSet<QString> legacy) {
        refreshOwnWhisperSpelling(channel);
        if (legacy.isEmpty() || !dynamic_cast<Application *>(tryGetApp()))
            return;
        auto keys = std::make_shared<const QSet<QString>>(std::move(legacy));
        // Global badge providers load asynchronously. Only recover old records
        // that never stored an actual badge snapshot; keep new records exact.
        for (int delay : {1000, 5000, 15000, 45000})
        {
            QTimer::singleShot(delay, QCoreApplication::instance(),
                [weak = std::weak_ptr(channel), uid, keys] {
                    if (isAppAboutToQuit() ||
                        getApp()->getAccounts()->twitch.getCurrent()->getUserId() != uid)
                        return;
                    if (const auto locked = weak.lock())
                        whisperhistory::refreshLegacyBadges(*locked, *keys);
                });
        }
    });
}

QString makeWebClientNonce()
{
    QString nonce;
    nonce.reserve(32);

    auto *random = QRandomGenerator::global();
    for (int i = 0; i < 4; ++i)
    {
        nonce += QStringLiteral("%1").arg(random->generate(), 8, 16,
                                          QLatin1Char('0'));
    }

    return nonce.toLower();
}

thread_local bool preferAnonymousTwitchChannels = false;

class ScopedAnonymousTwitchLookup
{
public:
    explicit ScopedAnonymousTwitchLookup(bool enabled)
        : previous_(preferAnonymousTwitchChannels)
    {
        preferAnonymousTwitchChannels = enabled;
    }

    ~ScopedAnonymousTwitchLookup()
    {
        preferAnonymousTwitchChannels = this->previous_;
    }

private:
    bool previous_;
};

QStringList makeIrcTags(const QString &message, QStringList tags = {})
{
    const bool automatic = automationorigin::hasMark(message);
    const bool share = getSettings()->mist1xMarkMessages && getSettings()->mist1xShareId;
    auto nonce = share ? mist1xmark::makeNonce(automatic) : makeWebClientNonce();
    if (automatic && !share)
        nonce.replace(0, automationorigin::noncePrefix.size(), automationorigin::noncePrefix.toString());
    tags.prepend(QStringLiteral("client-nonce=") + nonce);
    return tags;
}

QString makePrivmsg(const QString &channelName, const QString &message,
                    QStringList tags = {})
{
    QString prefix;
    if (!tags.isEmpty())
    {
        prefix = QStringLiteral("@") + tags.join(QLatin1Char(';')) +
                 QStringLiteral(" ");
    }

    return prefix + QStringLiteral("PRIVMSG #") + channelName +
           QStringLiteral(" :") + message;
}

bool sendHelixMessage(const std::shared_ptr<TwitchChannel> &channel,
                      const QString &message, const QString &replyParentId = {},
                      ChatSendTransport transport = ChatSendTransport::Helix)
{
    auto broadcasterID = channel->roomId();
    if (broadcasterID.isEmpty())
    {
        channel->addSystemMessage(
            "Sending messages in this channel isn't possible.");
        return false;
    }

    const auto account = getApp()->getAccounts()->twitch.getCurrent();
    if (account->isAnon() || account->getOAuthClient().isEmpty() ||
        account->getOAuthToken().isEmpty())
    {
        channel->addSystemMessage(uiText("Your message was not sent."));
        return false;
    }
    const auto sender = account->getUserId();
    const auto ticket = channel->watchChatDelivery(sender, transport);
    getHelix()->sendChatMessage(
        {
            .broadcasterID = broadcasterID,
            .senderID = sender,
            .message = message,
            .replyParentMessageID = replyParentId,
            .clientId = account->getOAuthClient(),
            .oauthToken = account->getOAuthToken(),
        },
        [weak = std::weak_ptr(channel), sender, ticket](const auto &res) {
            auto chan = weak.lock();
            if (!chan)
            {
                return;
            }

            if (res.isSent)
            {
                chan->confirmChatDelivery(sender, res.id, {}, ticket);
                return;
            }

            chan->failChatDelivery(ticket, true);
            if (res.dropReason)
            {
                if (isWarningAcknowledgeNotice(res.dropReason->message))
                {
                    chan->handleChatWarningNotice();
                    return;
                }

                chan->addMessage(makeChatSendDropMessage(res.dropReason->message,
                                                        res.dropReason->code),
                                 MessageContext::Original);
            }
            else
            {
                chan->addSystemMessage(uiText("Your message was not sent."));
            }
        },
        [weak = std::weak_ptr(channel), ticket](auto error, auto message) {
            auto chan = weak.lock();
            if (!chan)
            {
                return;
            }

            if (message.isEmpty())
            {
                message = "(empty message)";
            }

            using Error = decltype(error);
            chan->failChatDelivery(ticket, error != Error::DeliveryUnknown &&
                                              error != Error::Unknown);

            auto errorMessage = [&]() -> QString {
                switch (error)
                {
                    case Error::DeliveryUnknown:
                        return uiText("Message delivery to Twitch could not be confirmed. No automatic resend.");
                    case Error::MissingText:
                        return uiText("You can't send an empty message.");
                    case Error::BadRequest:
                        return "Failed to send message: " + message;
                    case Error::Forbidden:
                        return "You are not allowed to send messages in this "
                               "channel.";
                    case Error::MessageTooLarge:
                        return uiText("Your message was too long.");
                    case Error::UserMissingScope:
                        return "Missing required scope. Re-login with your "
                               "account and try again.";
                    case Error::Forwarded:
                        return message;
                    case Error::Unknown:
                    default:
                        return "Unknown error: " + message;
                }
            }();
            if (isWarningAcknowledgeNotice(errorMessage))
            {
                chan->handleChatWarningNotice();
                return;
            }

            chan->addSystemMessage(errorMessage);
        });
    return true;
}

}  // namespace

namespace chatterino {

using namespace literals;

TwitchIrcServer::TwitchIrcServer()
    : whispersChannel(new Channel("/whispers", Channel::Type::TwitchWhispers))
    , mentionsChannel(new Channel("/mentions", Channel::Type::TwitchMentions))
    , liveChannel(new Channel("/live", Channel::Type::TwitchLive))
    , automodChannel(new Channel("/automod", Channel::Type::TwitchAutomod))
    , watchingChannel(Channel::getEmpty(), Channel::Type::TwitchWatching)
    , readConnection_(
          createTwitchConnectionPool(
              this, getSettings()->twitchReadConnectionMode ==
                        TwitchReadConnectionMode::AnonymousParallel),
          {})
{
    // Initialize the connections
    // XXX: don't create write connection if there is no separate write connection.
    this->writeLoginTimeout_.setSingleShot(true);
    this->writeLoginTimeout_.setInterval(20000);
    this->writeReconnectTimer_.setSingleShot(true);
    QObject::connect(&this->writeReconnectTimer_, &QTimer::timeout, this,
                     [this] {
        if (!isAppAboutToQuit())
        {
            TwitchIrcServer::initializeConnection(this->writeConnection_.get(),
                                                  ConnectionType::Write);
        }
    });
    QObject::connect(&this->writeLoginTimeout_, &QTimer::timeout, this,
                     [this] {
        const auto account = getApp()->getAccounts()->twitch.getCurrent();
        if (this->writeRecovery_.belongsTo(account->getUserId()) &&
            !this->writeConnection_->isConnected())
        {
            qCDebug(chatterinoIrc)
                << "Write connection did not finish login; reconnecting";
            this->writeConnection_->logEvent(QStringLiteral("login timed out; reconnecting"));
            this->reconnectWriteConnection(true);
        }
    });
    this->writeConfirmationWatchdog_.setInterval(1000);
    QObject::connect(&this->writeConfirmationWatchdog_, &QTimer::timeout,
                     this, [this] {
        const auto account = getApp()->getAccounts()->twitch.getCurrent();
        if (!this->writeRecovery_.belongsTo(account->getUserId()))
        {
            this->writeConfirmationWatchdog_.stop();
            return;
        }
        const auto now = IrcWriteRecovery::Clock::now();
        IrcWriteRecovery::Nonces nonces;
        const auto expired = this->writeRecovery_.takeExpiredUnconfirmedChannels(now, &nonces);
        if (!expired.isEmpty())
        {
            // Missing an ACK/nonce is not proof that the socket is dead. The
            // independent IRC heartbeat and socket failure still reconnect it.
            this->writeConnection_->logEvent(QStringLiteral("delivery confirmation timed out; keeping current connection"));
            this->notifyUnconfirmedChannels(expired, nonces);
        }
        this->writeRecovery_.pruneConfirmed(now);
        if (!this->writeRecovery_.hasPending())
        {
            this->writeConfirmationWatchdog_.stop();
        }
    });
    this->createWriteConnection();
    this->signalHolder.managedConnect(
        this->readConnection_->messageReceived, [this](auto *msg) {
            // A channel read through the anonymous connection (banned
            // account) gets its chat events from there only: no doubles.
            const auto &command = msg->command();
            if ((command == "CLEARCHAT" || command == "CLEARMSG" ||
                 command == "USERNOTICE") &&
                this->readsBannedChat(msg->parameter(0).mid(1)))
            {
                return;
            }
            this->readConnectionMessageReceived(msg);
        });
    this->signalHolder.managedConnect(
        this->readConnection_->privateMessageReceived, [this](auto *msg) {
            if (this->readsBannedChat(msg->target().mid(1)))
            {
                return;
            }
            this->observeLiveChatDelivery(msg);
            this->privateMessageReceived(msg);
        });

    auto actuallyJoinAnonymous = [this](QString message) {
        if ((!this->anonymousChannels.contains(message) &&
             !this->bannedChatChannels_.contains(message)) ||
            !this->anonymousReadConnection_)
        {
            return;
        }
        this->anonymousReadConnection_->sendRaw("JOIN #" + message);
    };
    const int joinBudget = getSettings()->useBotLimitsJoin
                               ? BOT_JOIN_RATELIMIT_BUDGET
                               : JOIN_RATELIMIT_BUDGET;
    this->anonymousJoinBucket_.reset(new RatelimitBucket(
        joinBudget, JOIN_RATELIMIT_COOLDOWN, actuallyJoinAnonymous, this));

    this->anonymousReadConnection_.reset(new IrcConnection);
    this->anonymousReadConnection_->setDiagnosticsLabel(
        QStringLiteral("anonymous"));
    this->anonymousReadConnection_->moveToThread(
        QCoreApplication::instance()->thread());

    QObject::connect(this->anonymousReadConnection_.get(),
                     &Communi::IrcConnection::messageReceived, this,
                     [this](auto *msg) {
                         if (msg->type() == Communi::IrcMessage::Type::Private)
                         {
                             return;
                         }
                         if (msg->command() == "RECONNECT")
                         {
                             this->markAnonymousChannelsConnected();
                             this->reconnectAnonymousChannels();
                             return;
                         }
                         this->anonymousMessageReceived(msg);
                     });
    QObject::connect(this->anonymousReadConnection_.get(),
                     &Communi::IrcConnection::privateMessageReceived, this,
                     [this](auto *msg) {
                         ScopedAnonymousTwitchLookup lookup(true);
                         this->observeLiveChatDelivery(msg);
                         this->privateMessageReceived(msg);
                     });
    QObject::connect(this->anonymousReadConnection_.get(),
                     &Communi::IrcConnection::connected, this, [this] {
                         this->onAnonymousReadConnected(
                             this->anonymousReadConnection_.get());
                     });
    QObject::connect(this->anonymousReadConnection_.get(),
                     &Communi::IrcConnection::disconnected, this, [this] {
                         this->onAnonymousDisconnected();
                         this->anonymousReadConnectionStarted_ = false;
                     });
    this->signalHolder.managedConnect(
        this->anonymousReadConnection_->connectionLost, [this](bool timeout) {
            qCDebug(chatterinoIrc)
                << "Anonymous read connection reconnect requested. Timeout:"
                << timeout;
            this->anonymousReadConnection_->smartReconnect();
        });
    this->signalHolder.managedConnect(
        this->anonymousReadConnection_->heartbeat, [this] {
            this->markAnonymousChannelsConnected();
        });
}

void TwitchIrcServer::initialize()
{
    // Poll registered channels, not the selected split. A single staggered
    // request per tick keeps startup and large tab sets from creating bursts.
    this->channelPointsBackgroundTimer_.setInterval(
        channelpoints::BackgroundPollTickMs);
    QObject::connect(&this->channelPointsBackgroundTimer_, &QTimer::timeout,
                     this, &TwitchIrcServer::pollChannelPointsInBackground);
    this->channelPointsBackgroundTimer_.start();
    this->sevenTVSnapshotTimer_.setInterval(2000);
    // Give visible splits first choice on alternate ticks. Keep the
    // normal round-robin cursor independent so background tabs still advance.
    QObject::connect(&this->sevenTVSnapshotTimer_, &QTimer::timeout, this,
                     [this, preferVisible = false, lastVisible = QString{}]() mutable {
        preferVisible = !preferVisible;
        if (preferVisible && !isAppAboutToQuit() && !getApp()->isTest() &&
            getSettings()->enableSevenTVChannelEmotes)
        {
            std::vector<std::shared_ptr<TwitchChannel>> due;
            for (const auto &name : getApp()->getWindows()->getVisibleChannelNames())
            {
                auto chan = std::dynamic_pointer_cast<TwitchChannel>(this->getChannelOrEmpty(name));
                if (chan && chan->isSevenTVSnapshotDue())
                    due.push_back(std::move(chan));
            }
            if (!due.empty())
            {
                channelpoints::pollNextChannel(due, lastVisible,
                    [](const auto &channel) { return channel->getName(); },
                    [](const auto &channel) {
                        channel->refreshSevenTVChannelEmotes(false, true);
                        return true;
                    });
                return;
            }
        }
        this->pollSevenTVSnapshots();
    });
    this->sevenTVSnapshotTimer_.start();
    restoreWhispersWithBadges(this->whispersChannel);
    this->signalHolder.managedConnect(
        getApp()->getAccounts()->twitch.currentUserDisplayNameChanged, [this] {
            const auto account = getApp()->getAccounts()->twitch.getCurrent();
            if (account->hasVerifiedDisplayName())
            {
                const auto uid = account->getUserId();
                const auto login = account->getUserName();
                const auto name = account->getDisplayName();
                whisperhistory::applyDisplayName(*this->whispersChannel, uid, login, name);
                if (getSettings()->inlineWhispers)
                    this->forEachChannel([&](const auto &channel) {
                        whisperhistory::applyDisplayName(*channel, uid, login, name);
                    });
            }
        });
    getApp()->getAccounts()->twitch.currentUserChanged.connect([this]() {
        const auto epoch = ++this->writeAccountEpoch_;
        this->setLastUserThatWhisperedMe({});
        this->reportUnconfirmedWrites();
        this->writeRecovery_.unbindAccount();
        this->writeLoginTimeout_.stop();
        this->writeReconnectTimer_.stop();
        restoreWhispersWithBadges(this->whispersChannel);
        postToThread([this, epoch] {
            if (epoch != this->writeAccountEpoch_ || isAppAboutToQuit())
            {
                // Ignore queued work from an earlier account change.
                return;
            }
            const auto account = getApp()->getAccounts()->twitch.getCurrent();
            if (!account->isAnon())
            {
                getApp()->getTwitchBadges()->loadTwitchBadges();
                TabAvatars::instance().retryFailed();
                getApp()->getSeventvEmotes()->loadGlobalEmotes();
                this->forEachChannel([](const auto &channel) {
                    if (auto *twitch = dynamic_cast<TwitchChannel *>(channel.get());
                        twitch && !twitch->roomId().isEmpty() &&
                        twitch->seventvEmotes()->empty())
                    {
                        twitch->refreshSevenTVChannelEmotes(false);
                    }
                });
            }
            // Bans are per account: read them again for the new one.
            this->updateAllBannedChatReading();
            if (getSettings()->twitchReadConnectionMode ==
                TwitchReadConnectionMode::Authenticated)
            {
                this->connect();
            }
            else
            {
                this->reconnectWriteConnection();
            }
        });
    });

    this->signalHolder.managedConnect(
        getApp()->getTwitchPubSub()->pointReward.redeemed, [this](auto &data) {
            QString channelId = data.value("channel_id").toString();
            if (channelId.isEmpty())
            {
                qCDebug(chatterinoApp)
                    << "Couldn't find channel id of point reward";
                return;
            }

            auto chan = this->getChannelOrEmptyByID(channelId);

            auto reward = ChannelPointReward(data);
            const auto event = eventreply::fromRedemption(
                data, QDateTime::currentMSecsSinceEpoch());
            const auto account = getApp()->getAccounts()->twitch.getCurrent()->getUserId();

            postToThread([chan, reward, event, account] {
                if (isAppAboutToQuit())
                {
                    return;
                }

                if (auto *channel = dynamic_cast<TwitchChannel *>(chan.get()))
                {
                    channel->addChannelPointReward(reward);
                    if (event && account == getApp()->getAccounts()->twitch.getCurrent()->getUserId())
                        eventreply::observe(*channel, *event);
                }
            });
        });

    this->signalHolder.managedConnect(
        getApp()->getTwitchPubSub()->pinnedChat.updated, [this](auto &data) {
            if (!getSettings()->enablePinnedMessages)
            {
                return;
            }
            QString topic = data.value("topic").toString();

            if (!topic.startsWith("pinned-chat-updates-v1."))
            {
                return;
            }
            QString channelId = topic.mid(23);
            if (channelId.isEmpty())
            {
                return;
            }

            auto chan = this->getChannelOrEmptyByID(channelId);

            postToThread([chan, data] {
                if (isAppAboutToQuit())
                {
                    return;
                }

                if (auto *channel = dynamic_cast<TwitchChannel *>(chan.get()))
                {
                    channel->handlePinnedChatUpdate(data);
                }
            });
        });

    this->signalHolder.managedConnect(
        getApp()->getTwitchPubSub()->prediction.updated,
        [this](const auto &data) {
            QString topic = data.value("topic").toString();

            if (!topic.startsWith("predictions-channel-v1."))
            {
                return;
            }
            QString channelId = topic.mid(23);
            if (channelId.isEmpty())
            {
                return;
            }

            auto chan = this->getChannelOrEmptyByID(channelId);

            postToThread([chan, data] {
                if (isAppAboutToQuit())
                {
                    return;
                }

                if (auto *channel = dynamic_cast<TwitchChannel *>(chan.get()))
                {
                    channel->handlePredictionUpdate(data);
                }
            });
        });

    // the own bet: placed (maybe on the website) and paid out
    this->signalHolder.managedConnect(
        getApp()->getTwitchPubSub()->prediction.userResult,
        [this](const auto &payload) {
            const auto channelId = payload.value("data")
                                       .toObject()
                                       .value("prediction")
                                       .toObject()
                                       .value("channel_id")
                                       .toString();
            if (channelId.isEmpty())
            {
                return;
            }
            auto chan = this->getChannelOrEmptyByID(channelId);
            postToThread([chan, payload] {
                if (isAppAboutToQuit())
                {
                    return;
                }
                if (auto *channel = dynamic_cast<TwitchChannel *>(chan.get()))
                {
                    channel->handlePredictionUserEvent(payload);
                }
            });
        });

    this->signalHolder.managedConnect(
        getApp()->getTwitchPubSub()->chatWarning.updated,
        [this](const auto &payload) {
            const auto data = payload.value("data").toObject();
            const auto channelId = data.value("channel_id").toString();
            if (channelId.isEmpty())
            {
                qCDebug(chatterinoApp)
                    << "Couldn't find channel id of chat warning";
                return;
            }

            auto chan = this->getChannelOrEmptyByID(channelId);

            postToThread([chan, payload] {
                if (isAppAboutToQuit())
                {
                    return;
                }

                if (auto *channel = dynamic_cast<TwitchChannel *>(chan.get()))
                {
                    channel->handleChatWarningPubSub(payload);
                }
            });
        });

    this->signalHolder.managedConnect(
        getApp()->getTwitchPubSub()->ownModeration.updated,
        [this](const auto &data) {
            const auto channelId = data.value("channel_id").toString();
            if (channelId.isEmpty())
            {
                return;
            }

            auto chan = this->getChannelOrEmptyByID(channelId);

            postToThread([chan, data] {
                if (isAppAboutToQuit())
                {
                    return;
                }

                if (auto *channel = dynamic_cast<TwitchChannel *>(chan.get()))
                {
                    channel->handleOwnModerationPubSub(data);
                }
            });
        });

    getSettings()->readChatWhileBanned.connect(
        [this] {
            this->updateAllBannedChatReading();
        },
        this->signalHolder, false);
    getSettings()->enableBTTVChannelEmotes.connect(
        [this] {
            this->reloadAllBTTVChannelEmotes();
        },
        this->signalHolder, false);
    getSettings()->enableFFZChannelEmotes.connect(
        [this] {
            this->reloadAllFFZChannelEmotes();
        },
        this->signalHolder, false);
    getSettings()->enableSevenTVChannelEmotes.connect(
        [this] {
            this->reloadAllSevenTVChannelEmotes();
        },
        this->signalHolder, false);
}

void TwitchIrcServer::aboutToQuit()
{
    this->channelPointsBackgroundTimer_.stop();
    this->sevenTVSnapshotTimer_.stop();
    ++this->writeAccountEpoch_;
    this->writeLoginTimeout_.stop();
    this->writeConfirmationWatchdog_.stop();
    this->writeSignalHolder_.clear();
    this->writeRecovery_.unbindAccount();
    this->writeConnection_->close();
    this->signalHolder.clear();

    this->channels.clear();
    this->anonymousChannels.clear();
}

void TwitchIrcServer::initializeConnection(IrcConnection *connection,
                                           ConnectionType type)
{
    std::shared_ptr<TwitchAccount> account =
        getApp()->getAccounts()->twitch.getCurrent();

    // twitch.tv/tags enables IRCv3 tags on messages. See https://dev.twitch.tv/docs/irc/tags
    // twitch.tv/commands enables a bunch of miscellaneous command capabilities. See https://dev.twitch.tv/docs/irc/commands
    // twitch.tv/membership enables the JOIN/PART/NAMES commands. See https://dev.twitch.tv/docs/irc/membership
    // This is enabled so we receive USERSTATE messages when joining channels / typing messages, along with the other command capabilities
    QStringList caps{"twitch.tv/tags", "twitch.tv/commands"};
    if (type != ConnectionType::Write)
    {
        caps.push_back("twitch.tv/membership");
    }

    connection->network()->setSkipCapabilityValidation(true);
    connection->network()->setRequestedCapabilities(caps);

    QString username = account->getUserName();
    QString oauthToken = account->getOAuthToken();

    if (!oauthToken.startsWith("oauth:"))
    {
        oauthToken.prepend("oauth:");
    }

    bool anon = account->isAnon();
    if (type == ConnectionType::AnonymousRead)
    {
        username =
            QStringLiteral("justinfan%1")
                .arg(QRandomGenerator::global()->bounded(100000, 1000000));
        oauthToken = {};
        anon = true;
    }
    else if (type == ConnectionType::Read &&
             getSettings()->twitchReadConnectionMode !=
                 TwitchReadConnectionMode::Authenticated)
    {
        username = ANONYMOUS_USERNAME;
        oauthToken = {};
        anon = true;
    }

    qCDebug(chatterinoIrc).noquote()
        << "Initializing a" << qmagicenum::enumName(type) << "connection {"
        << "username:" << username << "anon:" << anon << "}";

    connection->setUserName(username);
    connection->setNickName(username);
    connection->setRealName(username);

    // A reused read connection must not keep the previous account's password
    // when switching to anonymous mode.
    connection->setPassword(anon ? QString() : oauthToken);

    // https://dev.twitch.tv/docs/irc#connecting-to-the-twitch-irc-server
    // SSL disabled: irc://irc.chat.twitch.tv:6667 (or port 80)
    // SSL enabled: irc://irc.chat.twitch.tv:6697 (or port 443)
    connection->setHost(Env::get().twitchServerHost);
    connection->setPort(Env::get().twitchServerPort);
    connection->setSecure(Env::get().twitchServerSecure);
    connection->setReadLoginDeadline(type != ConnectionType::Write);

    connection->open();
}

std::shared_ptr<Channel> TwitchIrcServer::createChannel(
    const QString &channelName, bool anonymous)
{
    auto channel = std::make_shared<TwitchChannel>(channelName, anonymous);
    channel->initialize();
    if (!anonymous)
    {
        std::ignore = channel->ownRestrictionChanged.connect(
            [this, channelName] {
                this->updateBannedChatReading(channelName);
            });
        std::ignore = channel->destroyed.connect([this, channelName] {
            QTimer::singleShot(0, this, [this, channelName] {
                this->updateBannedChatReading(channelName);
            });
        });
    }

    // We can safely ignore these signal connections since the TwitchIrcServer is only
    // ever destroyed when the full Application state is about to be destroyed, at which point
    // no Channel's should live
    // NOTE: CHANNEL_LIFETIME
    std::ignore = channel->sendMessageSignal.connect(
        [this, channel = std::weak_ptr(channel)](auto &msg, bool &sent) {
            auto c = channel.lock();
            if (!c)
            {
                return;
            }
            this->onMessageSendRequested(c, msg, sent);
        });
    std::ignore = channel->sendReplySignal.connect(
        [this, channel = std::weak_ptr(channel)](auto &msg, auto &replyId,
                                                 bool &sent) {
            auto c = channel.lock();
            if (!c)
            {
                return;
            }
            this->onReplySendRequested(c, msg, replyId, sent);
        });

    return channel;
}

void TwitchIrcServer::observeLiveChatDelivery(Communi::IrcPrivateMessage *message)
{
    ScopedAnonymousTwitchLookup normal(false);
    QString name;
    if (!trimChannelName(message->target(), name))
    {
        return;
    }
    const auto sender = message->tag("user-id").toString();
    const auto id = message->tag("id").toString();
    const auto nonce = message->tag("client-nonce").toString();
    this->writeRecovery_.noteEcho(name, sender, nonce, id);
    auto channel = this->getChannelOrEmpty(name);
    if (auto *twitch = dynamic_cast<TwitchChannel *>(channel.get()))
    {
        twitch->observeChatDelivery(sender, id, nonce);
    }
}

void TwitchIrcServer::privateMessageReceived(
    Communi::IrcPrivateMessage *message)
{
    if (preferAnonymousTwitchChannels)
    {
        QString channelName;
        if (!trimChannelName(message->target(), channelName))
        {
            return;
        }

        auto chan = this->getAnonymousChannelOrEmpty(channelName);
        if (auto *twitchChannel = dynamic_cast<TwitchChannel *>(chan.get()))
        {
            IrcMessageHandler::parsePrivMessageInto(message, *twitchChannel,
                                                    twitchChannel);
        }
        if (this->readsBannedChat(channelName))
        {
            // The normal channel of a banned account, as if read normally.
            ScopedAnonymousTwitchLookup normal(false);
            IrcMessageHandler::instance().handlePrivMessage(message, *this);
        }
        return;
    }

    IrcMessageHandler::instance().handlePrivMessage(message, *this);
}

void TwitchIrcServer::readConnectionMessageReceived(
    Communi::IrcMessage *message)
{
    const QString &command = message->command();

    auto &handler = IrcMessageHandler::instance();

    // Below commands enabled through the twitch.tv/membership CAP REQ
    if (command == "JOIN")
    {
        handler.handleJoinMessage(message);
    }
    else if (command == "PART")
    {
        handler.handlePartMessage(message);
    }
    else if (command == "USERSTATE")
    {
        // Received USERSTATE upon JOINing a channel
        handler.handleUserStateMessage(message);
    }
    else if (command == "ROOMSTATE")
    {
        // Received ROOMSTATE upon JOINing a channel
        handler.handleRoomStateMessage(message);
    }
    else if (command == "CLEARCHAT")
    {
        handler.handleClearChatMessage(message);
    }
    else if (command == "CLEARMSG")
    {
        handler.handleClearMessageMessage(message);
    }
    else if (command == "USERNOTICE")
    {
        handler.handleUserNoticeMessage(message, *this);
    }
    else if (command == "NOTICE")
    {
        handler.handleNoticeMessage(
            static_cast<Communi::IrcNoticeMessage *>(message));
    }
}

void TwitchIrcServer::writeConnectionMessageReceived(
    Communi::IrcMessage *message)
{
    const QString &command = message->command();

    auto &handler = IrcMessageHandler::instance();
    // Below commands enabled through the twitch.tv/commands CAP REQ
    if (command == "USERSTATE")
    {
        // Received USERSTATE upon sending PRIVMSG messages
        handler.handleUserStateMessage(message);
    }
    else if (command == "NOTICE")
    {
        // List of expected NOTICE messages on write connection
        // https://git.kotmisia.pl/Mm2PL/docs/src/branch/master/irc_msg_ids.md#command-results
        handler.handleNoticeMessage(
            static_cast<Communi::IrcNoticeMessage *>(message));
    }
    else if (command == "RECONNECT")
    {
        this->addGlobalSystemMessage(
            uiText("Twitch Servers requested us to reconnect, reconnecting"));
        this->connect();
    }
    else if (command == "WHISPER")
    {
        handler.handleWhisperMessage(message);
    }
}

void TwitchIrcServer::anonymousMessageReceived(Communi::IrcMessage *message)
{
    const auto &command = message->command();
    const auto target = message->parameter(0).startsWith('#')
                            ? message->parameter(0).mid(1)
                            : QString();
    if (command == "JOIN" && !target.isEmpty() &&
        this->anonymousReadConnection_ &&
        message->nick().compare(this->anonymousReadConnection_->nickName(),
                                Qt::CaseInsensitive) == 0)
    {
        const auto name = target.toLower();
        auto chan = this->getAnonymousChannelOrEmpty(name);
        if (chan && !chan->isEmpty())
        {
            bool firstJoin;
            {
                std::lock_guard lock(this->channelMutex);
                firstJoin = !this->anonymousJoinedChannels_.contains(name);
                this->anonymousJoinedChannels_.insert(name);
            }
            if (firstJoin)
            {
                if (!noteTwitchReadConnected(*chan))
                {
                    auto connected =
                        makeSystemMessage(uiText("connected anonymously"));
                    connected->flags.set(MessageFlag::ConnectedMessage);
                    chan->addMessage(connected, MessageContext::Original);
                }
                // The tab's guest nickname is randomly generated, rather
                // than the shared ANONYMOUS_USERNAME of anonymous-read mode.
                if (auto *twitch = dynamic_cast<TwitchChannel *>(chan.get()))
                {
                    twitch->joined.invoke();
                }
            }
        }
        return;
    }
    if (target.isEmpty() || this->hasAnonymousTab(target))
    {
        ScopedAnonymousTwitchLookup lookup(true);
        this->readConnectionMessageReceived(message);
    }
    // The guest's own JOIN/PART and notices are not the banned account's.
    if (!target.isEmpty() && this->readsBannedChat(target) &&
        command != "JOIN" && command != "PART" && command != "NOTICE" &&
        command != "USERSTATE")
    {
        ScopedAnonymousTwitchLookup normal(false);
        this->readConnectionMessageReceived(message);
    }
}

bool TwitchIrcServer::readsBannedChat(const QString &channelName)
{
    std::lock_guard lock(this->channelMutex);
    return this->bannedChatChannels_.contains(channelName.toLower());
}

bool TwitchIrcServer::hasAnonymousTab(const QString &channelName)
{
    std::lock_guard lock(this->channelMutex);
    auto it = this->anonymousChannels.find(channelName.toLower());
    return it != this->anonymousChannels.end() && !it.value().expired();
}

void TwitchIrcServer::updateBannedChatReading(const QString &channelName)
{
    std::shared_ptr<TwitchChannel> channel;
    {
        std::lock_guard lock(this->channelMutex);
        auto it = this->channels.find(channelName);
        if (it != this->channels.end())
        {
            channel =
                std::dynamic_pointer_cast<TwitchChannel>(it.value().lock());
        }
    }
    const bool want =
        channel && getSettings()->readChatWhileBanned &&
        getSettings()->twitchReadConnectionMode ==
            TwitchReadConnectionMode::Authenticated &&
        channel->ownRestriction().kind ==
            TwitchChannel::OwnRestriction::Kind::Banned;

    bool closeConnection = false;
    {
        std::lock_guard lock(this->channelMutex);
        if (want == this->bannedChatChannels_.contains(channelName))
        {
            return;
        }
        if (want)
        {
            this->bannedChatChannels_.insert(channelName);
        }
        else
        {
            this->bannedChatChannels_.remove(channelName);
            closeConnection = this->bannedChatChannels_.isEmpty() &&
                              this->anonymousChannels.isEmpty();
        }
    }
    const bool tab = this->hasAnonymousTab(channelName);

    if (want)
    {
        channel->addSystemMessage(
            "Вы забанены на этом канале. Чат показывается через гостевое "
            "подключение Twitch — только чтение.");
        this->ensureAnonymousReadConnection();
        std::lock_guard lock(this->connectionMutex_);
        if (this->anonymousReadConnection_ &&
            this->anonymousReadConnection_->isConnected())
        {
            this->anonymousJoinBucket_->send(channelName);
        }
        return;
    }

    if (channel)
    {
        channel->addSystemMessage("Чат снова читается через ваш аккаунт.");
        this->readConnection_->rejoin(channelName);
    }
    std::lock_guard lock(this->connectionMutex_);
    if (!this->anonymousReadConnection_)
    {
        return;
    }
    if (!tab)
    {
        this->anonymousReadConnection_->sendRaw("PART #" + channelName);
    }
    if (closeConnection)
    {
        this->anonymousReadConnectionStarted_ = false;
        this->anonymousReadConnection_->close();
    }
}

void TwitchIrcServer::updateAllBannedChatReading()
{
    std::vector<std::shared_ptr<TwitchChannel>> all;
    {
        std::lock_guard lock(this->channelMutex);
        for (const auto &weak : this->channels)
        {
            if (auto channel =
                    std::dynamic_pointer_cast<TwitchChannel>(weak.lock()))
            {
                all.push_back(channel);
            }
        }
    }
    for (const auto &channel : all)
    {
        this->updateBannedChatReading(channel->getName());
        channel->checkOwnBan();
    }
}

void TwitchIrcServer::onAnonymousReadConnected(IrcConnection *connection)
{
    (void)connection;

    std::vector<ChannelPtr> activeChannels;
    QStringList bannedChat;
    {
        std::lock_guard lock(this->channelMutex);
        bannedChat = this->bannedChatChannels_.values();

        activeChannels.reserve(this->anonymousChannels.size());
        for (const auto &weak : this->anonymousChannels)
        {
            if (auto channel = weak.lock())
            {
                activeChannels.push_back(channel);
            }
        }
    }

    auto visible = getApp()->getWindows()->getVisibleChannelNames();

    std::ranges::stable_partition(activeChannels, [&](const auto &chan) {
        return visible.contains(chan->getName());
    });

    for (const auto &channel : activeChannels)
    {
        if (channel->getName().startsWith("/"))
        {
            continue;
        }
        this->anonymousJoinBucket_->send(channel->getName());
    }
    for (const auto &name : bannedChat)
    {
        this->anonymousJoinBucket_->send(name);
    }

    // The channel is not recovered until Twitch acknowledges its JOIN.
}

void TwitchIrcServer::onAnonymousDisconnected()
{
    std::lock_guard<std::mutex> lock(this->channelMutex);
    this->anonymousJoinedChannels_.clear();

    for (std::weak_ptr<Channel> &weak : this->anonymousChannels.values())
    {
        std::shared_ptr<Channel> chan = weak.lock();
        if (!chan)
        {
            continue;
        }

        noteTwitchReadDisconnected(*chan);

        if (auto *channel = dynamic_cast<TwitchChannel *>(chan.get()))
        {
            channel->markDisconnected();
        }
    }
}

void TwitchIrcServer::markAnonymousChannelsConnected()
{
    std::lock_guard<std::mutex> lock(this->channelMutex);

    for (std::weak_ptr<Channel> &weak : this->anonymousChannels.values())
    {
        auto chan = weak.lock();
        if (!chan)
        {
            continue;
        }

        if (auto *channel = dynamic_cast<TwitchChannel *>(chan.get());
            channel && this->anonymousJoinedChannels_.contains(channel->getName()))
        {
            channel->markConnected();
        }
    }
}

void TwitchIrcServer::ensureAnonymousReadConnection()
{
    bool shouldStart = false;
    {
        std::lock_guard<std::mutex> locker(this->connectionMutex_);

        if (this->anonymousReadConnection_ &&
            !this->anonymousReadConnection_->isConnected() &&
            !this->anonymousReadConnectionStarted_)
        {
            this->anonymousReadConnectionStarted_ = true;
            shouldStart = true;
        }
    }

    if (!shouldStart)
    {
        return;
    }

    TwitchIrcServer::initializeConnection(this->anonymousReadConnection_.get(),
                                          ConnectionType::AnonymousRead);
}

std::shared_ptr<Channel> TwitchIrcServer::getCustomChannel(
    const QString &channelName)
{
    if (channelName == "/whispers")
    {
        return this->whispersChannel;
    }

    if (channelName == "/mentions")
    {
        return this->mentionsChannel;
    }

    if (channelName == "/live")
    {
        return this->liveChannel;
    }

    if (channelName == "/automod")
    {
        return this->automodChannel;
    }

    static auto getTimer = [this](ChannelPtr channel, int msBetweenMessages,
                                  bool addInitialMessages) {
        if (addInitialMessages)
        {
            for (auto i = 0; i < 1000; i++)
            {
                channel->addSystemMessage(QString::number(i + 1));
            }
        }

        auto *timer = new QTimer;
        QObject::connect(timer, &QTimer::timeout, this, [channel] {
            channel->addSystemMessage(QTime::currentTime().toString());
        });
        timer->start(msBetweenMessages);
        return timer;
    };

    if (channelName == "$$$")
    {
        static auto channel = std::make_shared<Channel>(
            channelName, chatterino::Channel::Type::Misc);
        getTimer(channel, 500, true);

        return channel;
    }
    if (channelName == "$$$:e")
    {
        static auto channel = std::make_shared<Channel>(
            channelName, chatterino::Channel::Type::Misc);
        getTimer(channel, 500, false);

        return channel;
    }
    if (channelName == "$$$$")
    {
        static auto channel = std::make_shared<Channel>(
            channelName, chatterino::Channel::Type::Misc);
        getTimer(channel, 250, true);

        return channel;
    }
    if (channelName == "$$$$:e")
    {
        static auto channel = std::make_shared<Channel>(
            channelName, chatterino::Channel::Type::Misc);
        getTimer(channel, 250, false);

        return channel;
    }
    if (channelName == "$$$$$")
    {
        static auto channel = std::make_shared<Channel>(
            channelName, chatterino::Channel::Type::Misc);
        getTimer(channel, 100, true);

        return channel;
    }
    if (channelName == "$$$$$:e")
    {
        static auto channel = std::make_shared<Channel>(
            channelName, chatterino::Channel::Type::Misc);
        getTimer(channel, 100, false);

        return channel;
    }
    if (channelName == "$$$$$$")
    {
        static auto channel = std::make_shared<Channel>(
            channelName, chatterino::Channel::Type::Misc);
        getTimer(channel, 50, true);

        return channel;
    }
    if (channelName == "$$$$$$:e")
    {
        static auto channel = std::make_shared<Channel>(
            channelName, chatterino::Channel::Type::Misc);
        getTimer(channel, 50, false);

        return channel;
    }
    if (channelName == "$$$$$$$")
    {
        static auto channel = std::make_shared<Channel>(
            channelName, chatterino::Channel::Type::Misc);
        getTimer(channel, 25, true);

        return channel;
    }
    if (channelName == "$$$$$$$:e")
    {
        static auto channel = std::make_shared<Channel>(
            channelName, chatterino::Channel::Type::Misc);
        getTimer(channel, 25, false);

        return channel;
    }

    return nullptr;
}

void TwitchIrcServer::forEachChannelAndSpecialChannels(
    std::function<void(ChannelPtr)> func)
{
    this->forEachChannel(func);

    func(this->whispersChannel);
    func(this->mentionsChannel);
    func(this->liveChannel);
    func(this->automodChannel);
}

std::shared_ptr<Channel> TwitchIrcServer::getChannelOrEmptyByID(
    const QString &channelId)
{
    std::lock_guard<std::mutex> lock(this->channelMutex);

    for (const auto &weakChannel : this->channels)
    {
        auto channel = weakChannel.lock();
        if (!channel)
        {
            continue;
        }

        auto twitchChannel = std::dynamic_pointer_cast<TwitchChannel>(channel);
        if (!twitchChannel)
        {
            continue;
        }

        if (twitchChannel->roomId() == channelId &&
            twitchChannel->getName().count(':') < 2)
        {
            return twitchChannel;
        }
    }

    return Channel::getEmpty();
}

bool TwitchIrcServer::prepareToSend(
    const std::shared_ptr<TwitchChannel> &channel)
{
    std::lock_guard<std::mutex> guard(this->lastMessageMutex_);

    auto &history = this->lastMessagesByAccount_[getApp()->getAccounts()->twitch.getCurrent()->getUserId()];
    auto &lastMessage = channel->hasHighRateLimit() ? history.privileged
                                                    : history.normal;
    size_t maxMessageCount = channel->hasHighRateLimit() ? 99 : 19;
    if (getSettings()->useBotLimitsMessage)
    {
        maxMessageCount = 7499;
    }
    auto minMessageOffset = channel->hasHighRateLimit()
        ? std::chrono::milliseconds(repeatcommand::privilegedSpacing(channel.get())) : 1100ms;

    auto now = std::chrono::steady_clock::now();

    // check if you are sending messages too fast
    if (!lastMessage.empty() && lastMessage.back() + minMessageOffset > now)
    {
        // A local rejection must never silently look like a successful send,
        // even if a previous rejection was reported in another busy tab.
        channel->addSystemMessage(uiText("You are sending messages too quickly."));
        return false;
    }

    // Both kinds of messages share Twitch's account-level budget.
    for (auto *bucket : {&history.normal, &history.privileged})
    {
        while (!bucket->empty() && bucket->front() + 32s < now)
        {
            bucket->pop();
        }
    }

    // check if you are sending too many messages
    if (history.normal.size() + history.privileged.size() >= maxMessageCount)
    {
        channel->addSystemMessage(uiText("You are sending too many messages."));
        return false;
    }

    lastMessage.push(now);
    return true;
}

void TwitchIrcServer::onMessageSendRequested(
    const std::shared_ptr<TwitchChannel> &channel, const QString &message,
    bool &sent)
{
    if (getSettings()->shouldSendHelixChat())
    {
        sent = this->prepareToSend(channel);
        if (sent)
        {
            sent = sendHelixMessage(channel, message);
        }
    }
    else
    {
        sent = this->trySendChatMessage(channel, message);
    }
    if (sent && automationorigin::hasMark(message))
        automationorigin::echoes().sent(channel->roomId(),
            getApp()->getAccounts()->twitch.getCurrent()->getUserId(), {}, message);
}

void TwitchIrcServer::onReplySendRequested(
    const std::shared_ptr<TwitchChannel> &channel, const QString &message,
    const QString &replyId, bool &sent)
{
    if (getSettings()->shouldSendHelixChat())
    {
        sent = this->prepareToSend(channel);
        if (sent)
        {
            sent = sendHelixMessage(channel, message, replyId);
        }
    }
    else
    {
        sent = this->trySendChatMessage(channel, message, replyId);
    }
    if (sent && automationorigin::hasMark(message))
        automationorigin::echoes().sent(channel->roomId(),
            getApp()->getAccounts()->twitch.getCurrent()->getUserId(), replyId, message);
}

const IndirectChannel &TwitchIrcServer::getWatchingChannel() const
{
    return this->watchingChannel;
}

void TwitchIrcServer::setWatchingChannel(ChannelPtr newWatchingChannel)
{
    assertInGuiThread();

    this->watchingChannel.reset(newWatchingChannel);
}

ChannelPtr TwitchIrcServer::getWhispersChannel() const
{
    return this->whispersChannel;
}

ChannelPtr TwitchIrcServer::getMentionsChannel() const
{
    return this->mentionsChannel;
}

ChannelPtr TwitchIrcServer::getLiveChannel() const
{
    return this->liveChannel;
}

ChannelPtr TwitchIrcServer::getAutomodChannel() const
{
    return this->automodChannel;
}

QString TwitchIrcServer::getLastUserThatWhisperedMe() const
{
    return this->lastUserThatWhisperedMe.get();
}

void TwitchIrcServer::setLastUserThatWhisperedMe(const QString &user)
{
    assertInGuiThread();

    this->lastUserThatWhisperedMe.set(user);
}

void TwitchIrcServer::initEventAPIs(BttvLiveUpdates *bttvLiveUpdates,
                                    SeventvEventAPI *seventvEventAPI)
{
    assertInGuiThread();

    if (bttvLiveUpdates != nullptr)
    {
        this->signalHolder.managedConnect(
            bttvLiveUpdates->signals_.emoteAdded, [&](const auto &data) {
                auto chan = this->getChannelOrEmptyByID(data.channelID);

                postToThread(
                    [chan, data] {
                        if (auto *channel =
                                dynamic_cast<TwitchChannel *>(chan.get()))
                        {
                            channel->addBttvEmote(data);
                        }
                    },
                    this);
            });
        this->signalHolder.managedConnect(
            bttvLiveUpdates->signals_.emoteUpdated, [&](const auto &data) {
                auto chan = this->getChannelOrEmptyByID(data.channelID);

                postToThread(
                    [chan, data] {
                        if (auto *channel =
                                dynamic_cast<TwitchChannel *>(chan.get()))
                        {
                            channel->updateBttvEmote(data);
                        }
                    },
                    this);
            });
        this->signalHolder.managedConnect(
            bttvLiveUpdates->signals_.emoteRemoved, [&](const auto &data) {
                auto chan = this->getChannelOrEmptyByID(data.channelID);

                postToThread(
                    [chan, data] {
                        if (auto *channel =
                                dynamic_cast<TwitchChannel *>(chan.get()))
                        {
                            channel->removeBttvEmote(data);
                        }
                    },
                    this);
            });
    }
    else
    {
        qCDebug(chatterinoBttv)
            << "Skipping initialization of Live Updates as it's disabled";
    }

    if (seventvEventAPI != nullptr)
    {
        this->signalHolder.managedConnect(
            seventvEventAPI->signals_.emoteSetNeedsRefresh, [&](const QString &set) {
                postToThread([this, set] {
                    this->forEachSeventvEmoteSet(set, [](TwitchChannel &channel) {
                        channel.requestSevenTVSnapshot();
                    });
                }, this);
            });
        this->signalHolder.managedConnect(
            seventvEventAPI->signals_.emoteAdded, [&](const auto &data) {
                if (getApp()->getSeventvPersonalEmotes()->hasEmoteSet(
                        data.emoteSetID))
                {
                    getApp()->getSeventvPersonalEmotes()->updateEmoteSet(
                        data.emoteSetID, data);
                }
                postToThread(
                        [this, data] {
                            this->forEachSeventvEmoteSet(
                                data.emoteSetID, [data](TwitchChannel &chan) {
                                    chan.addSeventvEmote(data);
                                });
                        },
                        this);
            });
        this->signalHolder.managedConnect(
            seventvEventAPI->signals_.emoteUpdated, [&](const auto &data) {
                if (getApp()->getSeventvPersonalEmotes()->hasEmoteSet(
                        data.emoteSetID))
                {
                    getApp()->getSeventvPersonalEmotes()->updateEmoteSet(
                        data.emoteSetID, data);
                }
                postToThread(
                        [this, data] {
                            this->forEachSeventvEmoteSet(
                                data.emoteSetID, [data](TwitchChannel &chan) {
                                    chan.updateSeventvEmote(data);
                                });
                        },
                        this);
            });
        this->signalHolder.managedConnect(
            seventvEventAPI->signals_.emoteRemoved, [&](const auto &data) {
                if (getApp()->getSeventvPersonalEmotes()->hasEmoteSet(
                        data.emoteSetID))
                {
                    getApp()->getSeventvPersonalEmotes()->updateEmoteSet(
                        data.emoteSetID, data);
                }
                postToThread(
                        [this, data] {
                            this->forEachSeventvEmoteSet(
                                data.emoteSetID, [data](TwitchChannel &chan) {
                                    chan.removeSeventvEmote(data);
                                });
                        },
                        this);
            });
        this->signalHolder.managedConnect(
            seventvEventAPI->signals_.userUpdated, [&](const auto &data) {
                postToThread([this, data] {
                    this->forEachSeventvUser(data.userID,
                                         [data](TwitchChannel &chan) {
                                             chan.updateSeventvUser(data);
                                         });
                }, this);
            });
        this->signalHolder.managedConnect(
            seventvEventAPI->signals_.personalEmoteSetAdded,
            [&](const seventv::eventapi::PersonalEmoteSetAdded &data) {
                QVarLengthArray<QString, 1> names;
                for (const auto &user : data.connections)
                {
                    if (const auto *u =
                            std::get_if<seventv::eventapi::TwitchUser>(&user))
                    {
                        names.emplace_back(u->userName);
                    }
                }
                if (names.empty())
                {
                    return;
                }

                postToThread(
                    [this, emoteSet = data.emoteSet,
                     names{std::move(names)}]() {
                        this->forEachChannelAndSpecialChannels([&](const auto
                                                                       &chan) {
                            if (auto *twitchChannel =
                                    dynamic_cast<TwitchChannel *>(chan.get()))
                            {
                                for (const auto &name : names)
                                {
                                    twitchChannel->upsertPersonalSeventvEmotes(
                                        name, emoteSet);
                                }
                            }
                        });
                    },
                    this);
            });
    }
    else
    {
        qCDebug(chatterinoSeventvEventAPI)
            << "Skipping initialization as the EventAPI is disabled";
    }
}

void TwitchIrcServer::reloadAllBTTVChannelEmotes()
{
    this->forEachChannel([](const auto &chan) {
        if (auto *channel = dynamic_cast<TwitchChannel *>(chan.get()))
        {
            channel->refreshBTTVChannelEmotes(false);
        }
    });
}

void TwitchIrcServer::reloadAllFFZChannelEmotes()
{
    this->forEachChannel([](const auto &chan) {
        if (auto *channel = dynamic_cast<TwitchChannel *>(chan.get()))
        {
            channel->refreshFFZChannelEmotes(false);
        }
    });
}

void TwitchIrcServer::reloadAllSevenTVChannelEmotes()
{
    this->forEachChannel([](const auto &chan) {
        if (auto *channel = dynamic_cast<TwitchChannel *>(chan.get()))
        {
            channel->refreshSevenTVChannelEmotes(false);
        }
    });
}

void TwitchIrcServer::forEachSeventvEmoteSet(
    const QString &emoteSetId, std::function<void(TwitchChannel &)> func)
{
    this->forEachChannel([emoteSetId, func](const auto &chan) {
        if (auto *channel = dynamic_cast<TwitchChannel *>(chan.get());
            channel && channel->seventvEmoteSetID() == emoteSetId)
        {
            func(*channel);
        }
    });
}
void TwitchIrcServer::forEachSeventvUser(
    const QString &userId, std::function<void(TwitchChannel &)> func)
{
    this->forEachChannel([userId, func](const auto &chan) {
        if (auto *channel = dynamic_cast<TwitchChannel *>(chan.get());
            channel && channel->seventvUserID() == userId)
        {
            func(*channel);
        }
    });
}

void TwitchIrcServer::dropSeventvChannel(const QString &userID,
                                         const QString &emoteSetID)
{
    if (!getApp()->getSeventvEventAPI())
    {
        return;
    }

    std::lock_guard<std::mutex> lock(this->channelMutex);

    // ignore empty values
    bool skipUser = userID.isEmpty();
    bool skipSet = emoteSetID.isEmpty();

    bool foundUser = skipUser;
    bool foundSet = skipSet;
    for (std::weak_ptr<Channel> &weak : this->channels)
    {
        ChannelPtr chan = weak.lock();
        if (!chan)
        {
            continue;
        }

        auto *channel = dynamic_cast<TwitchChannel *>(chan.get());
        if (!foundSet && channel->seventvEmoteSetID() == emoteSetID)
        {
            foundSet = true;
        }
        if (!foundUser && channel->seventvUserID() == userID)
        {
            foundUser = true;
        }

        if (foundSet && foundUser)
        {
            break;
        }
    }

    if (!foundUser)
    {
        getApp()->getSeventvEventAPI()->unsubscribeUser(userID);
    }
    if (!foundSet)
    {
        getApp()->getSeventvEventAPI()->unsubscribeEmoteSet(emoteSetID);
    }
}

void TwitchIrcServer::addFakeMessage(const QString &data)
{
    assertInGuiThread();

    auto *fakeMessage = Communi::IrcMessage::fromData(
        data.toUtf8(), this->writeConnection_.get());

    if (fakeMessage->command() == "PRIVMSG")
    {
        this->privateMessageReceived(
            static_cast<Communi::IrcPrivateMessage *>(fakeMessage));
    }
    else
    {
        this->readConnectionMessageReceived(fakeMessage);
    }
}

void TwitchIrcServer::addGlobalSystemMessage(const QString &messageText)
{
    std::lock_guard<std::mutex> lock(this->channelMutex);

    MessageBuilder b(systemMessage, messageText);
    auto message = b.release();

    for (std::weak_ptr<Channel> &weak : this->channels.values())
    {
        std::shared_ptr<Channel> chan = weak.lock();
        if (!chan)
        {
            continue;
        }

        chan->addMessage(message, MessageContext::Original);
    }
}

void TwitchIrcServer::forEachChannel(std::function<void(ChannelPtr)> func)
{
    std::lock_guard<std::mutex> lock(this->channelMutex);

    for (std::weak_ptr<Channel> &weak : this->channels.values())
    {
        ChannelPtr chan = weak.lock();
        if (!chan)
        {
            continue;
        }

        func(chan);
    }
}

void TwitchIrcServer::pollChannelPointsInBackground()
{
    assertInGuiThread();
    if (isAppAboutToQuit() || !getSettings()->enableChannelPointsDisplay)
    {
        return;
    }
    const auto account = getApp()->getAccounts()->twitch.getCurrent();
    if (!account || account->isAnon())
    {
        return;
    }

    const auto now = QDateTime::currentDateTimeUtc();
    // forEachChannel walks the sorted, weak channel registry. Copy only
    // eligible channels for this tick, and never hold its mutex over a
    // network request or retain a channel after the user closes its tab.
    std::vector<std::shared_ptr<TwitchChannel>> candidates;
    this->forEachChannel([&](const ChannelPtr &channel) {
        auto twitch = std::dynamic_pointer_cast<TwitchChannel>(channel);
        if (twitch && twitch->isChannelPointsBackgroundRefreshDue(now))
        {
            candidates.push_back(std::move(twitch));
        }
    });
    if (candidates.empty())
    {
        return;
    }
    const auto auth = MoltorinoAuth::resolveCurrentUserToken();
    if (!auth.hasToken())
    {
        return;
    }
    channelpoints::pollNextChannel(
        candidates, this->lastBackgroundPointsChannel_,
        [](const auto &channel) { return channel->getName(); },
        [&](const auto &channel) {
            return channel->refreshChannelPointsInBackground(auth, now);
        });
}

void TwitchIrcServer::pollSevenTVSnapshots()
{
    assertInGuiThread();
    if (isAppAboutToQuit() || getApp()->isTest())
        return;
    SeventvPersonalLookup::instance().refreshOwn();
    getApp()->getSeventvEmotes()->refreshGlobalEmotesIfDue();
    if (!getSettings()->enableSevenTVChannelEmotes) return;
    std::vector<std::shared_ptr<TwitchChannel>> candidates;
    this->forEachChannel([&](const ChannelPtr &channel) {
        auto twitch = std::dynamic_pointer_cast<TwitchChannel>(channel);
        if (twitch && twitch->isSevenTVSnapshotDue())
            candidates.push_back(std::move(twitch));
    });
    // One staggered HTTP snapshot per tick, even with many tabs.
    channelpoints::pollNextChannel(candidates, this->lastSevenTVSnapshotChannel_,
        [](const auto &channel) { return channel->getName(); },
        [](const auto &channel) {
            channel->refreshSevenTVChannelEmotes(false, true);
            return true;
        });
}

void TwitchIrcServer::connect()
{
    assertInGuiThread();

    if (auto *provider = getApp()->getMoltorinoSupporterBadges())
    {
        provider->refreshPassive();
    }

    this->disconnect();

    this->reconnectWriteConnection();
    this->readConnection_->reconnect();

    this->refreshModeratedChannels();
}

void TwitchIrcServer::disconnect()
{
    std::lock_guard<std::mutex> locker(this->connectionMutex_);

    this->readConnection_->close();
    this->writeLoginTimeout_.stop();
    this->writeReconnectTimer_.stop();
    this->writeConfirmationWatchdog_.stop();
    this->writeConnection_->close();
}

void TwitchIrcServer::createWriteConnection()
{
    this->writeConnection_.reset(new IrcConnection);
    auto *writer = this->writeConnection_.get();
    writer->setDiagnosticsLabel(QStringLiteral("write"));
    writer->moveToThread(QCoreApplication::instance()->thread());

    QObject::connect(writer, &Communi::IrcConnection::connecting, this,
                     [this, writer] {
        if (this->writeConnection_.get() == writer)
        {
            this->writeLoginTimeout_.start();
        }
    });
    QObject::connect(writer, &Communi::IrcConnection::connected, this,
                     [this, writer] {
        if (this->writeConnection_.get() == writer)
        {
            this->writeLoginTimeout_.stop();
            this->writeReconnectDelayMs_ = 1000;
        }
    });
    QObject::connect(writer, &Communi::IrcConnection::messageReceived, this,
                     [this, writer](Communi::IrcMessage *message) {
        const auto account = getApp()->getAccounts()->twitch.getCurrent();
        if (this->writeConnection_.get() != writer ||
            !this->writeRecovery_.belongsTo(account->getUserId()))
        {
            return;
        }
        const auto &command = message->command();
        const auto target = message->parameter(0);
        if (target.startsWith('#'))
        {
            const auto name = target.mid(1);
            const auto id = message->tag("id").toString();
            const auto notice = message->tag("msg-id").toString();
            QString nonce;
            if (command == "USERSTATE" && !id.isEmpty())
            {
                this->writeRecovery_.noteResponse(name, id, &nonce);
                if (!nonce.isEmpty())
                {
                    auto channel = this->getChannelOrEmpty(name);
                    if (auto *twitch = dynamic_cast<TwitchChannel *>(channel.get()))
                        twitch->confirmChatDelivery(account->getUserId(), id, nonce);
                }
            }
            else if (command == "NOTICE" &&
                     (notice.startsWith("msg_") ||
                      notice == "automod_rejected"))
            {
                bool unique = false;
                this->writeRecovery_.noteResponse(name, {}, &nonce, &unique);
                if (!nonce.isEmpty())
                {
                    auto channel = this->getChannelOrEmpty(name);
                    if (auto *twitch = dynamic_cast<TwitchChannel *>(channel.get()))
                        twitch->rejectChatDelivery(nonce, unique);
                }
            }
            if (!this->writeRecovery_.hasPending())
            {
                this->writeConfirmationWatchdog_.stop();
            }
        }
        this->writeConnectionMessageReceived(message);
    });
    this->writeSignalHolder_.managedConnect(
        writer->connectionLost, [this, writer](bool timeout) {
        if (this->writeConnection_.get() != writer)
        {
            return;
        }
        this->writeLoginTimeout_.stop();
        this->reportUnconfirmedWrites();
        const auto account = getApp()->getAccounts()->twitch.getCurrent();
        if (!this->writeRecovery_.belongsTo(account->getUserId()))
        {
            return;  // this socket is being retired by an account change
        }
        qCDebug(chatterinoIrc)
            << "Write connection reconnect requested. Timeout:" << timeout;
        writer->logEvent(timeout ? QStringLiteral("reconnect reason: heartbeat timeout")
                                 : QStringLiteral("reconnect reason: socket disconnected"));
        this->reconnectWriteConnection(true);
    });
}

void TwitchIrcServer::reconnectWriteConnection(bool delayed)
{
    assertInGuiThread();
    this->reportUnconfirmedWrites();
    this->writeLoginTimeout_.stop();
    this->writeReconnectTimer_.stop();
    this->writeRecovery_.unbindAccount();
    this->writeSignalHolder_.clear();
    if (this->writeConnection_)
    {
        // Communi retains pending raw bytes across close/open. Retire the
        // entire socket so they cannot leak into a later login.
        QObject::disconnect(this->writeConnection_.get(), nullptr, this,
                            nullptr);
        this->writeConnection_->close();
    }
    this->createWriteConnection();
    const auto account = getApp()->getAccounts()->twitch.getCurrent();
    this->writeRecovery_.bindAccount(account->getUserId());
    if (delayed)
    {
        this->writeReconnectTimer_.start(this->writeReconnectDelayMs_);
        this->writeReconnectDelayMs_ = std::min(30000, this->writeReconnectDelayMs_ * 2);
    }
    else
    {
        this->writeReconnectDelayMs_ = 1000;
        TwitchIrcServer::initializeConnection(this->writeConnection_.get(),
                                              ConnectionType::Write);
    }
}

bool TwitchIrcServer::ensureWriteConnection()
{
    assertInGuiThread();
    const auto account = getApp()->getAccounts()->twitch.getCurrent();
    if (account->isAnon() || isAppAboutToQuit())
    {
        return false;
    }
    if (!this->writeRecovery_.belongsTo(account->getUserId()))
    {
        this->reconnectWriteConnection();
        return false;
    }
    if (this->writeReconnectTimer_.isActive())
    {
        return false;
    }
    if (this->writeRecovery_.canSend(account->getUserId(),
                                     this->writeConnection_->isConnected()))
    {
        return true;
    }
    if (!this->writeConnection_->isActive())
    {
        this->reconnectWriteConnection(true);
    }
    else if (!this->writeLoginTimeout_.isActive())
    {
        // Connecting can stall before the socket emits Communi's connecting
        // signal (e.g. DNS lookup). A user trying to send must still get
        // automatic recovery rather than waiting indefinitely.
        this->writeLoginTimeout_.start();
    }
    return false;
}

bool TwitchIrcServer::trySendRawMessage(const QString &rawMessage)
{
    if (!this->ensureWriteConnection())
    {
        return false;
    }
    bool accepted = false;
    {
        std::lock_guard<std::mutex> locker(this->connectionMutex_);
        // Inactive Communi sockets queue raw bytes internally even when the
        // send call returns false. Only call it after the IRC welcome.
        if (this->writeConnection_->isConnected())
        {
            accepted = this->writeConnection_->sendRaw(rawMessage);
        }
    }
    if (!accepted)
    {
        qCDebug(chatterinoIrc)
            << "Write socket refused command; reconnecting without replay";
        this->writeConnection_->logEvent(QStringLiteral("reconnect reason: raw write refused (no replay)"));
        this->reconnectWriteConnection();
    }
    return accepted;
}

bool TwitchIrcServer::trySendChatMessage(
    const std::shared_ptr<TwitchChannel> &channel, const QString &message,
    const QString &replyId)
{
    const auto reportNotSent = [&channel] {
        channel->addSystemMessage(uiText(
            "Message was not sent: the Twitch send connection is reconnecting. "
            "Please try again."));
    };
    // ensureWriteConnection may bind a replacement account. Never carry a
    // message into that new session, or retry it once IRC was attempted.
    const auto account = getApp()->getAccounts()->twitch.getCurrent();
    const auto uid = account->getUserId();
    const bool bound = this->writeRecovery_.belongsTo(uid);
    const bool ready = this->ensureWriteConnection();
    if (!ready || this->writeConnection_->hasDelayedPing())
    {
        if (bound && !isAppAboutToQuit() && !account->isAnon() &&
            account == getApp()->getAccounts()->twitch.getCurrent() &&
            !account->getOAuthClient().isEmpty() && !account->getOAuthToken().isEmpty() &&
            !channel->isAnonymous() && !channel->roomId().isEmpty() &&
            this->writeRecovery_.allowsHelixBackup(
                uid, account->hasHelixChatWriteScope(), message))
        {
            using Kind = TwitchChannel::OwnRestriction::Kind;
            const auto &restriction = channel->ownRestrictionOf(uid);
            if (restriction.kind != Kind::Banned &&
                !(restriction.kind == Kind::TimedOut &&
                  restriction.until > QDateTime::currentDateTimeUtc()))
            {
                if (!this->prepareToSend(channel))
                    return false;
                return sendHelixMessage(channel, message, replyId,
                                        ChatSendTransport::Backup);
            }
        }
        // Without a verified backup, a slow PONG alone must not disable
        // working IRC. A disconnected socket must not consume send quota.
        if (!ready)
        {
            reportNotSent();
            return false;
        }
    }
    if (!this->prepareToSend(channel))
    {
        return false;
    }

    QStringList tags;
    if (!replyId.isEmpty())
    {
        tags.append(QStringLiteral("reply-parent-msg-id=") + replyId);
    }
    tags = makeIrcTags(message, tags);
    const auto nonce = tags.front().mid(QStringLiteral("client-nonce=").size());
    const auto ticket = channel->watchChatDelivery(uid, ChatSendTransport::Irc, nonce);
    if (!this->trySendRawMessage(makePrivmsg(channel->getName(), message, tags)))
    {
        channel->failChatDelivery(ticket, false);
        channel->reportUnconfirmed({nonce});
        return false;
    }
    this->writeRecovery_.noteWrite(channel->getName(),
                                   IrcWriteRecovery::Clock::now(), nonce);
    if (!this->writeConfirmationWatchdog_.isActive())
    {
        this->writeConfirmationWatchdog_.start();
    }
    return true;
}

void TwitchIrcServer::reportUnconfirmedWrites()
{
    this->writeConfirmationWatchdog_.stop();
    IrcWriteRecovery::Nonces nonces;
    const auto channels = this->writeRecovery_.takeUnconfirmedChannels(&nonces);
    this->notifyUnconfirmedChannels(channels, nonces);
}

void TwitchIrcServer::notifyUnconfirmedChannels(
    const QStringList &channels, const IrcWriteRecovery::Nonces &nonces)
{
    for (const auto &name : channels)
    {
        auto channel = this->getChannelOrEmpty(name);
        if (auto *twitch = dynamic_cast<TwitchChannel *>(channel.get()))
            twitch->reportUnconfirmed(nonces.value(name.toLower()));
    }
}

void TwitchIrcServer::sendMessage(const QString &channelName,
                                  const QString &message)
{
    if (!this->trySendRawMessage(
            makePrivmsg(channelName, message, makeIrcTags(message))))
    {
        auto channel = this->getChannelOrEmpty(channelName);
        if (channel && !channel->isEmpty())
        {
            channel->addSystemMessage(uiText(
                "Message was not sent: the Twitch send connection is reconnecting. "
                "Please try again."));
        }
    }
}

void TwitchIrcServer::sendRawMessage(const QString &rawMessage)
{
    if (!this->trySendRawMessage(rawMessage))
    {
        qCDebug(chatterinoIrc) << "Raw command not sent: writer unavailable";
    }
}

ChannelPtr TwitchIrcServer::getOrAddChannel(const QString &dirtyChannelName)
{
    auto channelName = cleanChannelName(dirtyChannelName);

    if (auto custom = this->getCustomChannel(channelName))
    {
        return custom;
    }

    {
        std::lock_guard<std::mutex> lock(this->channelMutex);

        auto it = this->channels.find(channelName);
        if (it != this->channels.end())
        {
            if (auto chan = it.value().lock())
            {
                return chan;
            }
        }
    }

    std::lock_guard<std::mutex> lock(this->channelMutex);

    ChannelPtr chan = this->createChannel(channelName);
    auto *twitchChannel = dynamic_cast<TwitchChannel *>(chan.get());
    if (!chan || !twitchChannel)
    {
        return Channel::getEmpty();
    }

    this->channels.insert(channelName, chan);
    this->signalHolder.managedConnect(
        twitchChannel->destroyed, [this, channelName] {
            // fourtf: issues when the server itself is destroyed

            qCDebug(chatterinoIrc) << "[TwitchIrcServer::addChannel]"
                                   << channelName << "was destroyed";
            this->channels.remove(channelName);
        });

    // HACK(mm2pl): This prevents custom invalid twitch channels used by plugins from being joined
    if (!channelName.startsWith("/"))
    {
        this->readConnection_->onChannelCreated(*twitchChannel);
    }

    return chan;
}

ChannelPtr TwitchIrcServer::getOrAddAnonymousChannel(
    const QString &dirtyChannelName)
{
    auto channelName = cleanChannelName(dirtyChannelName);

    if (auto custom = this->getCustomChannel(channelName))
    {
        return custom;
    }

    {
        std::lock_guard<std::mutex> lock(this->channelMutex);

        auto it = this->anonymousChannels.find(channelName);
        if (it != this->anonymousChannels.end())
        {
            if (auto chan = it.value().lock())
            {
                return chan;
            }
        }
    }

    ChannelPtr chan;
    {
        std::lock_guard<std::mutex> lock(this->channelMutex);

        chan = this->createChannel(channelName, true);
        auto *twitchChannel = dynamic_cast<TwitchChannel *>(chan.get());
        if (!chan || !twitchChannel)
        {
            return Channel::getEmpty();
        }

        this->anonymousChannels.insert(channelName, chan);
        this->signalHolder.managedConnect(
            twitchChannel->destroyed, [this, channelName] {
                qCDebug(chatterinoIrc)
                    << "[TwitchIrcServer::addAnonymousChannel]" << channelName
                    << "was destroyed";
                this->anonymousChannels.remove(channelName);
                this->anonymousJoinedChannels_.remove(channelName);
                const bool hasAnonymousChannels =
                    !this->anonymousChannels.isEmpty();

                if (this->anonymousReadConnection_)
                {
                    if (!channelName.startsWith("/"))
                    {
                        this->anonymousReadConnection_->sendRaw("PART #" +
                                                                channelName);
                    }

                    if (!hasAnonymousChannels &&
                        this->bannedChatChannels_.isEmpty())
                    {
                        this->anonymousReadConnectionStarted_ = false;
                        this->anonymousReadConnection_->close();
                    }
                }
            });
    }

    this->ensureAnonymousReadConnection();

    {
        std::lock_guard<std::mutex> lock2(this->connectionMutex_);

        if (this->anonymousReadConnection_ &&
            this->anonymousReadConnection_->isConnected() &&
            !channelName.startsWith("/"))
        {
            this->anonymousJoinBucket_->send(channelName);
        }
    }

    return chan;
}

ChannelPtr TwitchIrcServer::getChannelOrEmpty(const QString &dirtyChannelName)
{
    auto channelName = cleanChannelName(dirtyChannelName);

    std::lock_guard<std::mutex> lock(this->channelMutex);

    // try get special channel
    ChannelPtr chan = this->getCustomChannel(channelName);
    if (chan)
    {
        return chan;
    }

    if (preferAnonymousTwitchChannels)
    {
        auto anonymous = this->anonymousChannels.find(channelName);
        if (anonymous != this->anonymousChannels.end())
        {
            chan = anonymous.value().lock();

            if (chan)
            {
                return chan;
            }
        }
    }

    // value exists
    auto it = this->channels.find(channelName);
    if (it != this->channels.end())
    {
        chan = it.value().lock();

        if (chan)
        {
            return chan;
        }
    }

    if (!preferAnonymousTwitchChannels)
    {
        auto anonymous = this->anonymousChannels.find(channelName);
        if (anonymous != this->anonymousChannels.end())
        {
            chan = anonymous.value().lock();

            if (chan)
            {
                return chan;
            }
        }
    }

    return Channel::getEmpty();
}

ChannelPtr TwitchIrcServer::getAnonymousChannelOrEmpty(
    const QString &dirtyChannelName)
{
    auto channelName = cleanChannelName(dirtyChannelName);

    std::lock_guard<std::mutex> lock(this->channelMutex);

    auto it = this->anonymousChannels.find(channelName);
    if (it != this->anonymousChannels.end())
    {
        if (auto chan = it.value().lock())
        {
            return chan;
        }
    }

    return Channel::getEmpty();
}

void TwitchIrcServer::reconnectAnonymousChannels()
{
    {
        std::lock_guard<std::mutex> lock(this->channelMutex);
        if (this->anonymousChannels.isEmpty() &&
            this->bannedChatChannels_.isEmpty())
        {
            return;
        }
    }

    {
        std::lock_guard<std::mutex> lock(this->connectionMutex_);
        this->anonymousReadConnectionStarted_ = false;
        if (this->anonymousReadConnection_)
        {
            this->anonymousReadConnection_->close();
        }
    }

    QTimer::singleShot(0, this, [this] {
        this->ensureAnonymousReadConnection();
    });
}

bool TwitchIrcServer::isModeratorIn(const QString &broadcasterLogin) const
{
    return this->moderatedChannels.contains(broadcasterLogin);
}

void TwitchIrcServer::refreshModeratedChannels()
{
    auto currentUser = getApp()->getAccounts()->twitch.getCurrent();
    if (currentUser->isAnon())
    {
        return;
    }
    CancellationToken token{false};
    this->moderatedChannelFetchToken = token;
    getHelix()->getModeratedChannels(
        currentUser->getUserId(),
        [this](const HelixModeratedChannels &rooms) {
            const auto logins = rooms.keys();
            this->moderatedChannels = QSet<QString>(logins.cbegin(), logins.cend());
            this->applyModeratedChannelInfo();
        },
        [](const auto &message) {
            qCWarning(chatterinoTwitch)
                << "Failed to fetch moderated channels:" << message;
        },
        std::move(token));
}

void TwitchIrcServer::applyModeratedChannelInfo()
{
    if (this->moderatedChannels.empty())
    {
        return;
    }

    auto currentUserName =
        getApp()->getAccounts()->twitch.getCurrent()->getUserName();
    std::scoped_lock g(this->channelMutex);
    for (const auto &weak : std::as_const(this->channels))
    {
        if (auto chan = std::dynamic_pointer_cast<TwitchChannel>(weak.lock()))
        {
            if (chan->getName() != currentUserName)
            {
                chan->setMod(this->moderatedChannels.contains(chan->getName()));
            }
        }
    }
}

}  // namespace chatterino
