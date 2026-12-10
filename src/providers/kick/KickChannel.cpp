#include "providers/kick/KickChannel.hpp"
#include "util/ProviderEmoteCache.hpp"

#include "Application.hpp"
#include "common/network/NetworkResult.hpp"
#include "common/QLogging.hpp"
#include "common/UiLanguage.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "controllers/emotes/EmoteController.hpp"
#include "messages/Emote.hpp"
#include "messages/Link.hpp"
#include "messages/Message.hpp"
#include "messages/MessageBuilder.hpp"
#include "messages/MessageElement.hpp"
#include "messages/MessageFlag.hpp"
#include "messages/MessageThread.hpp"
#include "providers/emoji/Emojis.hpp"
#include "providers/kick/KickAccount.hpp"
#include "providers/kick/KickApi.hpp"
#include "providers/kick/KickChatServer.hpp"
#include "providers/kick/KickLiveUpdates.hpp"
#include "providers/kick/KickMessageBuilder.hpp"
#include "providers/seventv/eventapi/Dispatch.hpp"
#include "providers/seventv/SeventvAPI.hpp"
#include "providers/seventv/SeventvEmotes.hpp"
#include "providers/seventv/SeventvEventAPI.hpp"
#include "providers/twitch/api/Helix.hpp"
#include "providers/twitch/TwitchIrcServer.hpp"
#include "singletons/Settings.hpp"
#include "util/BoostJsonWrap.hpp"
#include "util/FormatTime.hpp"
#include "util/Helpers.hpp"
#include "util/PostToThread.hpp"

#include <algorithm>

using namespace Qt::Literals::StringLiterals;
using namespace std::chrono_literals;

namespace chatterino {

KickChannel::KickChannel(const QString &name)
    : Channel(name.toLower(), Type::Kick)
    , ChannelChatters(static_cast<Channel &>(*this))
    , displayName_(name)
    , slug_(KickApi::slugify(this->getName()))
    , seventvEmotes_(std::make_shared<const EmoteMap>())
{
    this->setMentionFlag(MessageElementFlag::KickUsername);

    this->sendWaitTimer_.setInterval(1s);
    this->sendWaitTimer_.setSingleShot(false);
    QObject::connect(&this->sendWaitTimer_, &QTimer::timeout, [this] {
        this->emitSendWait();
    });
}

KickChannel::~KickChannel()
{
    auto *app = getApp();
    if (app)
    {
        app->getKickChatServer()->liveUpdates().leaveRoom(this->roomID(),
                                                          this->channelID());
        auto *eventApi = app->getSeventvEventAPI();
        if (eventApi)
        {
            eventApi->unsubscribeKickChannel(QString::number(this->userID()));
        }
    }
}

void KickChannel::initialize(const UserInit &init)
{
    this->setUserInfo(init);
    this->resolveChannelInfo();
}

std::shared_ptr<KickChannel> KickChannel::sharedFromThis()
{
    return std::static_pointer_cast<KickChannel>(this->shared_from_this());
}

std::weak_ptr<KickChannel> KickChannel::weakFromThis()
{
    return this->sharedFromThis();
}

std::pair<std::shared_ptr<MessageThread>, MessagePtr>
    KickChannel::getOrCreateThread(const QString &messageID)
{
    auto existingIt = this->threads_.find(messageID);
    if (existingIt != this->threads_.end())
    {
        auto existing = existingIt->second.lock();
        if (existing)
        {
            return {existing, existing->root()};
        }
    }

    auto msg = this->findMessageByID(messageID);
    if (!msg)
    {
        return {nullptr, nullptr};
    }

    if (msg->replyThread)
    {
        return {msg->replyThread, msg};
    }

    auto thread = std::make_shared<MessageThread>(msg);
    this->threads_[messageID] = thread;
    return {thread, msg};
}

void KickChannel::reloadSeventvEmotes(bool manualRefresh)
{
    const auto revision = ++this->seventvRevision_;
    const auto user = this->userID();
    auto current = [weak = this->weakFromThis(), revision, user] {
        auto self = weak.lock();
        return self && self->seventvRevision_ == revision && self->userID() == user;
    };
    const bool cacheHit = !this->seventvEmotes_.get()->empty();
    auto networkReady = std::make_shared<bool>(false);
    if (!cacheHit)
    {
        readProviderEmotesCacheAsync(u"kick." % QString::number(user), "seventv",
            [weak = this->weakFromThis(), current, networkReady](const auto &doc) {
                const QJsonValue rows = doc.object()["emote_set"].toObject()["emotes"];
                if (!rows.isArray()) return;
                seventv::detail::buildEmoteSnapshot(rows.toArray(), SeventvEmoteSetKind::Channel,
                    [current, networkReady] { return current() && !*networkReady; },
                    [weak](auto &&map) {
                        if (auto self = weak.lock())
                            self->seventvEmotes_.set(std::make_shared<const EmoteMap>(std::move(map)));
                    });
            });
    }
    SeventvEmotes::loadKickChannelEmotes(
        this->weakFromThis(), this->userID(),
        [weak = this->weakFromThis(), networkReady](EmoteMap &&emotes,
                                      const SeventvEmotes::ChannelInfo &info) {
            auto self = weak.lock();
            if (!self)
            {
                return;
            }

            *networkReady = true;
            self->seventvEmotes_.set(
                std::make_shared<const EmoteMap>(std::move(emotes)));
            self->seventvKickConnectionIndex_ = info.twitchConnectionIndex;
            self->updateSeventvData(info.userID, info.emoteSetID);
        },
        manualRefresh, cacheHit, std::move(current));
}

std::shared_ptr<const EmoteMap> KickChannel::seventvEmotes() const
{
    return this->seventvEmotes_.get();
}

EmotePtr KickChannel::seventvEmote(EmoteNameView name) const
{
    auto emotes = this->seventvEmotes_.get();

    auto it = emotes->find(name);
    if (it != emotes->end())
    {
        return it->second;
    }
    return nullptr;
}

void KickChannel::addSeventvEmote(
    const seventv::eventapi::EmoteAddDispatch &dispatch)
{
    ++this->seventvRevision_;
    auto emote = SeventvEmotes::addEmote(this->seventvEmotes_, dispatch);
    if (!emote)
    {
        return;
    }

    this->addOrReplaceSeventvAddRemove(true, dispatch.actorName,
                                       LiveUpdateEmote{*emote});
}

void KickChannel::updateSeventvEmote(
    const seventv::eventapi::EmoteUpdateDispatch &dispatch)
{
    ++this->seventvRevision_;
    auto updated = SeventvEmotes::updateEmote(this->seventvEmotes_, dispatch);
    if (!updated)
    {
        return;
    }

    auto builder = MessageBuilder(liveUpdatesUpdateEmoteMessage, "7TV",
                                  dispatch.actorName, (*updated)->name.string,
                                  dispatch.oldEmoteName, *updated);
    this->addMessage(builder.release(), MessageContext::Original);
}

void KickChannel::removeSeventvEmote(
    const seventv::eventapi::EmoteRemoveDispatch &dispatch)
{
    ++this->seventvRevision_;
    auto removed = SeventvEmotes::removeEmote(this->seventvEmotes_, dispatch);
    if (!removed)
    {
        return;
    }

    this->addOrReplaceSeventvAddRemove(false, dispatch.actorName,
                                       LiveUpdateEmote{*removed});
}

void KickChannel::updateSeventvUser(
    const seventv::eventapi::UserConnectionUpdateDispatch &dispatch)
{
    if (dispatch.connectionIndex != this->seventvKickConnectionIndex_)
    {
        return;
    }

    const auto revision = ++this->seventvRevision_;
    this->updateSeventvData(this->seventvUserID_, dispatch.emoteSetID);
    SeventvEmotes::getEmoteSet(
        dispatch.emoteSetID,
        [this, weak = weakOf<Channel>(this), dispatch, revision](auto &&emotes,
                                                       const auto &name) {
            postToThread([this, weak, dispatch, map = std::make_shared<EmoteMap>(std::move(emotes)), name, revision]() {
                if (auto shared = weak.lock(); shared && this->seventvRevision_ == revision)
                {
                    this->seventvEmotes_.set(
                        map);
                    auto builder =
                        MessageBuilder(liveUpdatesUpdateEmoteSetMessage, "7TV",
                                       dispatch.actorName, name);
                    this->addMessage(builder.release(),
                                     MessageContext::Original);
                }
            });
        },
        [this, weak = weakOf<Channel>(this), revision](const auto &reason) {
            postToThread([this, weak, reason, revision]() {
                if (auto shared = weak.lock(); shared && this->seventvRevision_ == revision)
                {
                    this->seventvEmotes_.set(EMPTY_EMOTE_MAP);
                    this->addSystemMessage(
                        QString("Failed updating 7TV emote set (%1).")
                            .arg(reason));
                }
            });
        });
}

const QString &KickChannel::seventvUserID() const
{
    return this->seventvUserID_;
}

const QString &KickChannel::seventvEmoteSetID() const
{
    return this->seventvEmoteSetID_;
}

bool KickChannel::canSendMessage() const
{
    return getApp()->getAccounts()->kick.isLoggedIn();
}

void KickChannel::sendMessage(const QString &message)
{
    this->sendReply(message, {});
}

void KickChannel::sendReply(const QString &message, const QString &replyToId)
{
    if (!getApp()->getAccounts()->kick.isLoggedIn())
    {
        this->addLoginMessage();
        return;
    }

    auto prepared = this->prepareMessage(message);
    if (prepared.isEmpty())
    {
        return;
    }

    if (!this->checkMessageRatelimit())
    {
        return;
    }

    this->updateSevenTVActivity();
    getKickApi()->sendMessage(
        this->userID(), prepared, replyToId,
        [weak = this->weakFromThis()](const auto &res) {
            auto self = weak.lock();
            if (!self)
            {
                return;
            }
            if (res)
            {
                if (self->roomModes_.slowModeDuration)
                {
                    self->setSendWait(*self->roomModes_.slowModeDuration);
                }
                return;
            }
            if (self)
            {
                self->addSystemMessage(u"Failed to send message: " %
                                       res.error());
            }
        });
}

void KickChannel::deleteMessage(const QString &messageID)
{
    getKickApi()->deleteChatMessage(
        messageID, [weak = this->weakFromThis()](const auto &res) {
            auto self = weak.lock();
            if (!self || res)
            {
                return;
            }
            self->addSystemMessage(u"Failed to delete message: " % res.error());
        });
}

bool KickChannel::isMod() const
{
    return this->isMod_;
}

void KickChannel::setMod(bool mod)
{
    if (this->isMod_ == mod)
    {
        return;
    }
    this->isMod_ = mod;
    this->userStateChanged.invoke();
}

bool KickChannel::isVip() const
{
    return this->isVip_;
}

void KickChannel::setVip(bool vip)
{
    if (this->isVip_ == vip)
    {
        return;
    }
    this->isVip_ = vip;
    this->userStateChanged.invoke();
}

bool KickChannel::isBroadcaster() const
{
    return this->userID() == getApp()->getAccounts()->kick.current()->userID();
}

bool KickChannel::hasModRights() const
{
    return this->isMod() || this->isBroadcaster();
}

bool KickChannel::hasHighRateLimit() const
{
    return this->hasModRights() || this->isVip();
}

bool KickChannel::isLive() const
{
    return this->streamData_.isLive;
}

void KickChannel::updateStreamData(const KickChannelInfo &info)
{
    assert(info.userID == this->userID());

    bool changed = false;
    if (this->streamData_.isLive != info.stream.isLive)
    {
        changed = true;
        this->streamData_.isLive = info.stream.isLive;

        if (this->streamData_.isLive)
        {
            this->addMessage(MessageBuilder::makeLiveMessage(
                                 HelixMinimalUser{
                                     .id = QString::number(this->userID()),
                                     .login = this->getDisplayName(),
                                     .displayName = this->getDisplayName(),
                                 },
                                 info.streamTitle,
                                 {MessageFlag::System,
                                  MessageFlag::DoNotTriggerNotification}),
                             MessageContext::Original);
        }
        else
        {
            this->addMessage(
                MessageBuilder::makeOfflineSystemMessage(HelixMinimalUser{
                    .id = QString::number(this->userID()),
                    .login = this->getDisplayName(),
                    .displayName = this->getDisplayName(),
                }),
                MessageContext::Original);
        }
        this->liveStatusChanged.invoke();
    }
    if (this->streamData_.title != info.streamTitle)
    {
        changed = true;
        this->streamData_.title = info.streamTitle;
    }
    if (this->streamData_.category != info.category.name)
    {
        changed = true;
        this->streamData_.category = info.category.name;
    }

    if (this->streamData_.isLive)
    {
        changed = true;
        this->streamData_.thumbnailUrl = info.stream.thumbnailUrl;
        this->streamData_.viewerCount = info.stream.viewerCount;
        auto uptimeMinutes =
            info.stream.startTime.secsTo(QDateTime::currentDateTime()) / 60;
        this->streamData_.uptime = QString::number(uptimeMinutes / 60) % u"h " %
                                   QString::number(uptimeMinutes % 60) % u"m";
    }

    if (changed)
    {
        this->streamDataChanged.invoke();
    }
}

const KickChannel::StreamData &KickChannel::streamData() const
{
    return this->streamData_;
}

const KickChannel::RoomModes &KickChannel::roomModes() const
{
    return this->roomModes_;
}

void KickChannel::updateRoomModes(const RoomModes &modes)
{
    if (modes == this->roomModes_)
    {
        return;
    }

    this->roomModes_ = modes;
    this->roomModesChanged.invoke();

    if (!modes.slowModeDuration || *modes.slowModeDuration == 0s)
    {
        this->setSendWait(0s);
    }
}

void KickChannel::setSendWait(std::chrono::seconds waitTime)
{
    if (waitTime <= 0s)
    {
        if (this->sendWaitEnd_)
        {
            this->sendWaitEnd_ = std::nullopt;
            this->emitSendWait();
        }
        return;
    }

    this->sendWaitEnd_ = std::chrono::steady_clock::now() + waitTime;
    if (!this->sendWaitTimer_.isActive())
    {
        this->sendWaitTimer_.start();
        this->emitSendWait();
    }
}

EmotePtr KickChannel::getSubBadge(unsigned months)
{
    auto cIt = this->subBadges_.find(months);
    if (cIt != this->subBadges_.end())
    {
        return cIt->second;
    }

    auto baseIt = this->subBadgeImages_.lower_bound(months);
    if (this->subBadgeImages_.empty())
    {
        return {};
    }

    if (baseIt == this->subBadgeImages_.begin())
    {
        if (baseIt->first != months)
        {
            return {};
        }
    }
    else if (baseIt == this->subBadgeImages_.end() || baseIt->first != months)
    {
        --baseIt;
    }

    auto name = [&]() -> QString {
        if (months == 1)
        {
            return u"1-Month Subscriber"_s;
        }
        return QString::number(months) % u"-Months Subscriber";
    }();
    auto emote = std::make_shared<const Emote>(Emote{
        .name = {name},
        .images = ImageSet{baseIt->second},
        .tooltip = Tooltip{name},
    });
    this->subBadges_.emplace(months, emote);
    return emote;
}

void KickChannel::messageRemovedFromStart(const MessagePtr &msg)
{
    if (msg->replyThread)
    {
        if (msg->replyThread->liveCount(msg) == 0)
        {
            this->threads_.erase(msg->replyThread->rootId());
        }
    }
}

void KickChannel::resolveChannelInfo(bool retrying)
{
    KickApi::privateChannelInfoWithStatus(
        this->getName(),
        [weak = this->weakFromThis(), retrying](const auto &res) {
            auto self = weak.lock();
            if (!self)
            {
                return;
            }

            if (!res)
            {
                const auto &error = res.error();
                qCWarning(chatterinoKick)
                    << *self << "Failed to resolve channel info:" << error.message;
                if (!error.isRetryable())
                {
                    self->addSystemMessage(
                        error.status == 404 ? uiText("Kick channel not found.")
                                            : uiText("Could not open the Kick chat."));
                    return;
                }
                if (!retrying)
                {
                    self->addSystemMessage(
                        uiText("Kick chat is unavailable. Reconnecting…"));
                }
                auto delay = self->channelInfoBackoff_.next();
                if (error.status == 429)
                {
                    delay = std::max(delay, std::chrono::milliseconds(30000));
                }
                QTimer::singleShot(delay, [weak] {
                    if (auto channel = weak.lock(); channel && !isAppAboutToQuit())
                    {
                        channel->resolveChannelInfo(true);
                    }
                });
                return;
            }

            self->channelInfoBackoff_.reset();
            self->initSubBadges(res->subBadges);
            self->slug_ = res->slug;
            self->setUserInfo(UserInit{
                .roomID = res->chatroom.roomID,
                .userID = res->user.userID,
                .channelID = res->channelID,
            });
            auto oldDisplayName =
                std::exchange(self->displayName_, res->user.username);
            if (oldDisplayName != self->displayName_)
            {
                self->displayNameChanged.invoke();
            }

            self->updateRoomModes(RoomModes{
                .subscribersMode = res->chatroom.subscribersMode,
                .emotesMode = res->chatroom.emotesMode,
                .slowModeDuration = res->chatroom.slowModeDuration,
                .followersModeDuration = res->chatroom.followersModeDuration,
            });
            self->loadChannelHistory();
        });
}

void KickChannel::setUserInfo(UserInit init)
{
    auto oldUserID = std::exchange(this->userID_, init.userID);
    auto oldChannelID = std::exchange(this->channelID_, init.channelID);
    auto oldRoomID = std::exchange(this->roomID_, init.roomID);

    if (oldChannelID != this->channelID() || oldRoomID != this->roomID())
    {
        if (oldChannelID != 0 || oldRoomID != 0)
        {
            qCWarning(chatterinoKick)
                << *this << "Unexpected room/channel ID change - oldChannelID:"
                << oldChannelID << "channelID:" << this->channelID()
                << "oldRoomID:" << oldRoomID << "roomID:" << this->roomID();
            return;
        }

        auto *srv = getApp()->getKickChatServer();
        srv->registerRoomID(this->roomID(), this->channelID(),
                            this->weakFromThis());
        srv->liveUpdates().joinRoom(this->roomID(), this->channelID());
    }

    if (oldUserID != this->userID())
    {
        this->reloadSeventvEmotes(false);
        this->userIDChanged.invoke();
    }
}

size_t KickChannel::maxBurstMessages() const
{
    if (this->hasHighRateLimit())
    {
        return 20;
    }
    return 5;
}

std::chrono::milliseconds KickChannel::minMessageOffset() const
{
    if (this->hasHighRateLimit())
    {
        return 50ms;
    }
    if (this->roomModes().slowModeDuration)
    {
        return 500ms;
    }
    return 100ms;
}

bool KickChannel::checkMessageRatelimit()
{
    auto now = std::chrono::steady_clock::now();
    auto &timestamps = this->lastMessageTimestamps_;

    const auto cooldown = 5s;

    if (!timestamps.empty() &&
        timestamps.back() + this->minMessageOffset() > now)
    {
        if (this->lastMessageSpeedErrorTs_ + 30s < now)
        {
            this->addSystemMessage(u"You are sending messages too quickly."_s);
            this->lastMessageSpeedErrorTs_ = now;
        }
        return false;
    }

    while (!timestamps.empty() && timestamps.front() + cooldown < now)
    {
        timestamps.pop();
    }

    if (timestamps.size() >= this->maxBurstMessages())
    {
        if (this->lastMessageAmountErrorTs_ + 30s < now)
        {
            this->addSystemMessage(u"You are sending too many messages."_s);

            this->lastMessageAmountErrorTs_ = now;
        }
        return false;
    }

    timestamps.push(now);
    return true;
}

QString KickChannel::prepareMessage(const QString &message) const
{
    const QString baseMessage = getApp()
                                    ->getEmotes()
                                    ->getEmojis()
                                    ->replaceShortCodes(message)
                                    .simplified();

    auto globalEmotes = getApp()->getKickChatServer()->globalEmotes();
    QString outMessage;
    const QChar *lastEnd = nullptr;
    for (QStringView word : baseMessage.tokenize(u' '))
    {
        EmoteName emote{word.toString()};
        auto it = globalEmotes->find(emote);
        if (it == globalEmotes->end())
        {
            continue;
        }

        if (lastEnd)
        {
            outMessage += QStringView(lastEnd, word.begin());
        }
        else if (word.begin() != baseMessage.begin())
        {
            outMessage += QStringView(baseMessage.begin(), word.begin());
        }

        lastEnd = word.end();
        outMessage += QStringLiteral("[emote:");
        outMessage += it->second->id.string;
        outMessage += ':';
        outMessage += it->second->name.string;
        outMessage += ']';
    }

    if (lastEnd)
    {
        outMessage += QStringView(lastEnd, baseMessage.end());
    }
    else
    {
        outMessage = baseMessage;
    }
    return outMessage;
}

void KickChannel::updateSevenTVActivity()
{
    const auto currentSeventvUserID =
        getApp()->getAccounts()->kick.current()->seventvUserID();
    if (currentSeventvUserID.isEmpty())
    {
        return;
    }

    if (!getSettings()->enableSevenTVEventAPI ||
        !getSettings()->sendSevenTVActivity)
    {
        return;
    }

    if (this->nextSeventvActivity_.isValid() &&
        QDateTime::currentDateTimeUtc() < this->nextSeventvActivity_)
    {
        return;
    }

    this->nextSeventvActivity_ = this->nextSeventvActivity_.addSecs(300);

    qCDebug(chatterinoSeventv) << "Sending activity in" << this->getName();

    getApp()->getSeventvAPI()->updateKickPresence(
        this->userID(), currentSeventvUserID,
        [weak = this->weakFromThis()]() {
            auto self = weak.lock();
            if (!self)
            {
                return;
            }
            self->nextSeventvActivity_ =
                QDateTime::currentDateTimeUtc().addSecs(60);
        },
        [](const auto &result) {
            qCDebug(chatterinoSeventv)
                << "Failed to update 7TV activity:" << result.formatError();
        });
}

void KickChannel::addLoginMessage()
{
    auto builder = MessageBuilder();
    builder->flags.set(MessageFlag::System);
    builder->flags.set(MessageFlag::DoNotTriggerNotification);

    builder.emplace<TimestampElement>();
    builder.emplace<TextElement>(
        u"You need to log in to send messages. You can link your "_s
        "Kick account",
        MessageElementFlag::Text, MessageColor::System);
    builder
        .emplace<TextElement>(u"in the settings."_s, MessageElementFlag::Text,
                              MessageColor::Link)
        ->setLink({Link::OpenAccountsPage, {}});

    this->addMessage(builder.release(), MessageContext::Original);
}

void KickChannel::updateSeventvData(const QString &newUserID,
                                    const QString &newEmoteSetID)
{
    if (this->seventvUserID_ == newUserID &&
        this->seventvEmoteSetID_ == newEmoteSetID)
    {
        return;
    }

    const auto oldUserID = makeConditionedOptional(
        !this->seventvUserID_.isEmpty() && this->seventvUserID_ != newUserID,
        this->seventvUserID_);
    const auto oldEmoteSetID =
        makeConditionedOptional(!this->seventvEmoteSetID_.isEmpty() &&
                                    this->seventvEmoteSetID_ != newEmoteSetID,
                                this->seventvEmoteSetID_);

    this->seventvUserID_ = newUserID;
    this->seventvEmoteSetID_ = newEmoteSetID;
    runInGuiThread([this, oldUserID, oldEmoteSetID]() {
        if (getApp()->getSeventvEventAPI())
        {
            getApp()->getSeventvEventAPI()->subscribeUser(
                this->seventvUserID_, this->seventvEmoteSetID_);

            if (oldUserID || oldEmoteSetID)
            {
                getApp()->getTwitch()->dropSeventvChannel(
                    oldUserID.value_or(QString()),
                    oldEmoteSetID.value_or(QString()));
            }
        }
    });
}

void KickChannel::addOrReplaceSeventvAddRemove(bool isEmoteAdd,
                                               const QString &actor,
                                               const LiveUpdateEmote &emote)
{
    if (this->tryReplaceLastSeventvAddOrRemove(
            isEmoteAdd ? MessageFlag::LiveUpdatesAdd
                       : MessageFlag::LiveUpdatesRemove,
            actor, emote))
    {
        return;
    }

    this->lastSeventvEmotes_ = {emote};

    MessagePtr msg;
    if (isEmoteAdd)
    {
        msg = MessageBuilder(liveUpdatesAddEmoteMessage, "7TV", actor,
                             this->lastSeventvEmotes_,
                             QDateTime::currentDateTime())
                  .release();
    }
    else
    {
        msg = MessageBuilder(liveUpdatesRemoveEmoteMessage, "7TV", actor,
                             this->lastSeventvEmotes_,
                             QDateTime::currentDateTime())
                  .release();
    }
    this->lastSeventvMessage_ = msg;
    this->lastSeventvEmoteActor_ = actor;
    this->addMessage(msg, MessageContext::Original);
}

bool KickChannel::tryReplaceLastSeventvAddOrRemove(MessageFlag op,
                                                   const QString &actor,
                                                   const LiveUpdateEmote &emote)
{
    auto now = QDateTime::currentDateTime();
    auto last = this->lastSeventvMessage_.lock();
    if (!last || !last->flags.has(op) ||
        last->serverReceivedTime < now.addSecs(-5) || last->loginName != actor)
    {
        return false;
    }

    this->lastSeventvEmotes_.push_back(emote);

    auto makeReplacement = [&](MessageFlag op) -> MessageBuilder {
        if (op == MessageFlag::LiveUpdatesAdd)
        {
            return {
                liveUpdatesAddEmoteMessage,
                "7TV",
                last->loginName,
                this->lastSeventvEmotes_,
                QDateTime::currentDateTime(),
            };
        }

        return {
            liveUpdatesRemoveEmoteMessage,
            "7TV",
            last->loginName,
            this->lastSeventvEmotes_,
            QDateTime::currentDateTime(),
        };
    };

    auto replacement = makeReplacement(op);

    replacement->flags = last->flags;

    auto msg = replacement.release();
    this->lastSeventvMessage_ = msg;
    this->replaceMessage(last, msg);

    return true;
}

void KickChannel::emitSendWait()
{
    auto now = std::chrono::steady_clock::now();
    std::chrono::seconds remaining = 0s;
    if (this->sendWaitEnd_)
    {
        remaining = std::chrono::duration_cast<std::chrono::seconds>(
            *this->sendWaitEnd_ - now);
    }
    if (remaining <= 0s)
    {
        this->sendWaitTimer_.stop();
        this->sendWaitUpdate.invoke({});
    }
    else
    {
        this->sendWaitUpdate.invoke(formatTime(remaining, 2));
    }
}

void KickChannel::initSubBadges(
    std::span<const KickPrivateChannelSubBadge> infos)
{
    this->subBadges_.clear();
    this->subBadgeImages_.clear();
    for (const auto &info : infos)
    {
        this->subBadgeImages_.emplace(
            info.months, Image::fromAutoscaledUrl({info.badgeImageUrl}, 18));
    }
}

void KickChannel::onChatJoined()
{
    const bool rejoined = std::exchange(this->hasJoinedChat_, true);
    MessageBuilder status(
        systemMessage, rejoined ? uiText("reconnected") : uiText("connected"));
    status->platform = MessagePlatform::Kick;
    status->flags.set(MessageFlag::ConnectedMessage);
    this->addMessage(status.release(), MessageContext::Original);

    if (rejoined)
    {
        this->loadChannelHistory();
    }
}

bool KickChannel::rememberChatMessageID(const QString &id)
{
    if (id.isEmpty())
    {
        return true;
    }
    if (!this->recentChatMessageIDs_.insert(id).second)
    {
        return false;
    }

    // Only keep the recent overlap between the live feed and the history page.
    constexpr size_t MAX_RECENT_CHAT_IDS = 256;
    this->recentChatMessageOrder_.push(id);
    if (this->recentChatMessageOrder_.size() > MAX_RECENT_CHAT_IDS)
    {
        this->recentChatMessageIDs_.erase(this->recentChatMessageOrder_.front());
        this->recentChatMessageOrder_.pop();
    }
    return true;
}

void KickChannel::loadChannelHistory()
{
    if (!getSettings()->loadTwitchMessageHistoryOnConnect)
    {
        return;
    }
    if (this->loadingHistory_)
    {
        this->historyReloadPending_ = true;
        return;
    }
    this->loadingHistory_ = true;
    KickApi::privateChannelHistory(
        this->channelID_, [weak = this->weakFromThis()](const auto &res) {
            auto self = weak.lock();
            if (!self)
            {
                return;
            }
            if (!res)
            {
                qCWarning(chatterinoKick)
                    << *self << "Failed to load channel history" << res.error();
            }
            else if (getSettings()->loadTwitchMessageHistoryOnConnect)
            {
                auto rows = (*res)["data"]["messages"].toArray();
                std::vector<MessagePtr> messages;
                messages.reserve(rows.size());
                for (auto i = rows.size(); i > 0; --i)
                {
                    auto row = rows.at(i - 1);
                    const auto type = row["type"].toStringView();
                    if ((type != "message" && type != "reply") ||
                        !self->rememberChatMessageID(row["id"].toQString()))
                    {
                        continue;
                    }
                    auto [message, highlight] =
                        KickMessageBuilder::makeChatMessage(self.get(),
                                                            row.toObject());
                    message->flags.set(MessageFlag::RecentMessage);
                    messages.emplace_back(std::move(message));
                }
                self->fillInMissingMessages(messages);
            }

            self->loadingHistory_ = false;
            if (std::exchange(self->historyReloadPending_, false))
            {
                self->loadChannelHistory();
            }
        });
}

QDebug operator<<(QDebug dbg, const KickChannel &chan)
{
    QDebugStateSaver s(dbg);
    dbg.nospace().noquote() << "[KickChannel " << chan.getName() << ']';
    return dbg;
}

}  // namespace chatterino
