// SPDX-FileCopyrightText: 2017 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "common/UiLanguage.hpp"
#include "providers/twitch/TwitchChannel.hpp"
#include "providers/twitch/AutomationEchoes.hpp"
#include "providers/twitch/LocalChatMute.hpp"
#include "providers/twitch/PublicChatLogs.hpp"
#include "providers/twitch/ChatSendTracker.hpp"
#include <QScopedValueRollback>
#include "providers/twitch/PredictionStake.hpp"
#include "util/ProviderEmoteCache.hpp"
#include "providers/twitch/CategoryTracker.hpp"
#include "providers/twitch/ChannelStats.hpp"
#include "providers/twitch/ModeratorAutoReplies.hpp"

#include "Application.hpp"
#include "common/Common.hpp"
#include "common/ProfileDiskQueue.hpp"
#include "common/network/NetworkRequest.hpp"
#ifdef NOCTIS_PUBLIC_RELAY
#    include "common/network/PublicServerAccess.hpp"
#endif
#include "common/network/NetworkResult.hpp"  // IWYU pragma: keep
#include "common/QLogging.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "controllers/channelpoints/ChannelPointsBackgroundPoll.hpp"
#include "controllers/channelpoints/ChannelPointsChartStore.hpp"
#include "controllers/emotes/EmoteController.hpp"
#include "controllers/notifications/NotificationController.hpp"
#include "controllers/twitch/LiveController.hpp"
#include "debug/AssertInGuiThread.hpp"
#include "messages/Emote.hpp"
#include "messages/Image.hpp"
#include "messages/Link.hpp"
#include "messages/Message.hpp"
#include "messages/MessageBuilder.hpp"
#include "messages/MessageElement.hpp"
#include "messages/MessageThread.hpp"
#include "providers/bttv/BttvEmotes.hpp"
#include "providers/bttv/BttvLiveUpdates.hpp"
#include "providers/bttv/liveupdates/BttvLiveUpdateMessages.hpp"
#include "providers/emoji/Emojis.hpp"
#include "providers/ffz/FfzBadges.hpp"
#include "providers/ffz/FfzEmotes.hpp"
#include "providers/folhinha/FolhinhaBadges.hpp"
#include "providers/homies/HomiesBadges.hpp"
#include "providers/moltorino/MoltorinoAuth.hpp"
#include "providers/moltorino/MoltorinoSupporterBadges.hpp"
#include "providers/recentmessages/Api.hpp"
#include "providers/seventv/eventapi/Dispatch.hpp"
#include "providers/seventv/SeventvAPI.hpp"
#include "providers/seventv/SeventvEmotes.hpp"
#include "providers/seventv/SeventvRecent.hpp"
#include "providers/seventv/SeventvEventAPI.hpp"
#include "providers/seventv/SeventvPaints.hpp"
#include "providers/twitch/api/Helix.hpp"
#include "providers/twitch/api/TwitchGql.hpp"
#include "providers/twitch/TwitchBadge.hpp"
#include "providers/twitch/TwitchBadges.hpp"
#include "providers/twitch/UsercardBadges.hpp"
#include "providers/twitch/ChannelPointReward.hpp"
#include "providers/twitch/eventsub/Controller.hpp"
#include "providers/twitch/eventsub/MessageBuilder.hpp"
#include "providers/twitch/eventsub/ModerationLiftHistory.hpp"
#include "providers/twitch/LiveRestriction.hpp"
#include "providers/twitch/IrcMessageHandler.hpp"
#include "providers/twitch/AutoModeration.hpp"
#include "providers/twitch/PubSubManager.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "providers/twitch/TwitchIrcServer.hpp"
#include "providers/twitch/TwitchUsers.hpp"
#include "singletons/Paths.hpp"
#include "singletons/Settings.hpp"
#include "singletons/WindowManager.hpp"
#include "util/FormatTime.hpp"
#include "util/Helpers.hpp"
#include "util/PostToThread.hpp"
#include "util/VectorMessageSink.hpp"
#include "widgets/Window.hpp"

#include <IrcConnection>
#include <QDateTime>
#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QCryptographicHash>
#include <QDir>
#include <QJsonObject>
#include <QJsonValue>
#include <QLocale>
#include <QSaveFile>
#include <QStringBuilder>
#include <QThread>
#include <QTimer>
#include <rapidjson/document.h>

#include <algorithm>
#include <deque>
#include <limits>
#include <memory>

using namespace Qt::StringLiterals;

namespace chatterino {

using namespace std::chrono_literals;

namespace detail {

bool isUnknownCommand(const QString &text)
{
    static QRegularExpression isUnknownCommand(
        R"(^(?:\.(?!\.|$)|\/)(?!me(?:\s|$)|\s))",
        QRegularExpression::CaseInsensitiveOption);

    auto match = isUnknownCommand.match(text);

    return match.hasMatch();
}

}  // namespace detail

using detail::isUnknownCommand;

namespace {
const QString MAGIC_MESSAGE_SUFFIX = u" \u034f"_s;

// One application-wide queue so many channels cannot all consume a frame at once.
std::deque<std::weak_ptr<TwitchChannel>> historyBadgeRefreshQueue;
QHash<TwitchChannel *, std::weak_ptr<TwitchChannel>> historyBadgeChannels;
bool historyBadgeRefreshTimerActive = false;
std::mutex globalBadgeRefreshMutex;
bool globalBadgeRefreshQueued = false;
bool globalBadgeRefreshAll = false;
QSet<QString> globalBadgeRefreshUsers;

constexpr int CLIP_CREATION_COOLDOWN = 5000;
constexpr qint64 CHANNEL_POINTS_MIN_REFRESH_INTERVAL_MS = 10'000;
constexpr qint64 CHANNEL_POINTS_STALE_AFTER_MS = 120'000;
constexpr qint64 PREDICTION_MIN_REFRESH_INTERVAL_MS = 10'000;
constexpr qint64 PREDICTION_STALE_AFTER_MS = 120'000;
constexpr qint64 POLL_MIN_REFRESH_INTERVAL_MS = 10'000;
constexpr qint64 POLL_STALE_AFTER_MS = 120'000;
constexpr qint64 CHAT_WARNING_MIN_REFRESH_INTERVAL_MS = 15'000;
constexpr qint64 CHAT_WARNING_STALE_AFTER_MS = 120'000;
constexpr qint64 CHAT_WARNING_AUTH_PROMPT_COOLDOWN_MS = 30'000;
constexpr qint64 LEAD_MOD_RETRY_INTERVAL_MS = 30'000;
constexpr qint64 FOLLOWING_STATUS_RETRY_INTERVAL_MS = 30'000;
constexpr qint64 LOCALLY_CLEARED_RAID_SUPPRESSION_MS = 120'000;
const QString CLIPS_LINK("https://clips.twitch.tv/%1");
const QString CLIPS_FAILURE_CLIPS_UNAVAILABLE_TEXT(
    "Failed to create a clip - clips are temporarily unavailable: %1");

QString duplicateBypassSuffix(int nonce)
{
    const auto tagCodePoint =
        static_cast<char32_t>(0xE0000 + std::clamp(nonce, 1, 0x7F));
    return MAGIC_MESSAGE_SUFFIX + QString::fromUcs4(&tagCodePoint, 1);
}

QString helixSendMessageErrorText(HelixSendMessageError error, QString message)
{
    if (message.isEmpty())
    {
        message = uiText("(empty message)");
    }

    switch (error)
    {
        case HelixSendMessageError::DeliveryUnknown:
            return uiText("Message delivery to Twitch could not be confirmed. No automatic resend.");
        case HelixSendMessageError::MissingText:
            return uiText("You can't send an empty message.");
        case HelixSendMessageError::BadRequest:
            return uiText("Failed to send message: %1").arg(uiText(message));
        case HelixSendMessageError::Forbidden:
            return uiText("You are not allowed to send messages in this channel.");
        case HelixSendMessageError::MessageTooLarge:
            return uiText("Your message was too long.");
        case HelixSendMessageError::UserMissingScope:
            return uiText("Missing required scope. Re-login with your account and "
                          "try again.");
        case HelixSendMessageError::Forwarded:
            return uiText(message);
        case HelixSendMessageError::Unknown:
        default:
            return uiText("Unknown error: %1").arg(uiText(message));
    }
}

const QString CLIPS_FAILURE_CLIPS_DISABLED_TEXT(
    "Failed to create a clip - the streamer has clips disabled in their "
    "channel.");
const QString CLIPS_FAILURE_CLIPS_RESTRICTED_TEXT(
    "Failed to create a clip - the streamer has restricted clip creation "
    "to subscribers, or followers of an unknown duration.");
const QString CLIPS_FAILURE_CLIPS_RESTRICTED_CATEGORY_TEXT(
    "Failed to create a clip - the streamer has disabled clips while in "
    "this category.");
const QString CLIPS_FAILURE_NOT_AUTHENTICATED_TEXT(
    "Failed to create a clip - you need to re-authenticate.");
const QString CLIPS_FAILURE_UNKNOWN_ERROR_TEXT("Failed to create a clip: %1");
const QString LOGIN_PROMPT_TEXT("Click here to add your account again.");
const Link ACCOUNTS_LINK(Link::OpenAccountsPage, QString());

bool authTokenBelongsToChannel(const MoltorinoAuthToken &auth,
                               const TwitchChannel &channel)
{
    const auto userId = auth.userId.trimmed();
    if (!userId.isEmpty() && userId == channel.roomId())
    {
        return true;
    }

    const auto login = auth.login.trimmed();
    return !login.isEmpty() &&
           login.compare(channel.getName(), Qt::CaseInsensitive) == 0;
}

bool authTokenHasKnownIdentity(const MoltorinoAuthToken &auth)
{
    const auto login = auth.login.trimmed();
    return !auth.userId.trimmed().isEmpty() ||
           (!login.isEmpty() &&
            login.compare("legacy token", Qt::CaseInsensitive) != 0);
}

QString normalizeMoltorinoAuthError(const QString &action, const QString &error)
{
    return MoltorinoAuth::normalizeAuthError(action, error);
}

QString getUserPointsChannelId(const QJsonObject &payload)
{
    const auto dataValue = payload.value("data");
    if (!dataValue.isObject())
    {
        return {};
    }

    const auto data = dataValue.toObject();
    const auto balanceValue = data.value("balance");
    if (!balanceValue.isObject())
    {
        return {};
    }

    const auto balanceObj = balanceValue.toObject();
    auto channelId = balanceObj.value("channel_id").toString();
    if (channelId.isEmpty())
    {
        channelId = data.value("channel_id").toString();
    }

    return channelId;
}

QDateTime parseIsoDateTime(const QJsonValue &value)
{
    if (!value.isString())
    {
        return {};
    }

    auto dt = QDateTime::fromString(value.toString(), Qt::ISODate);
    if (!dt.isValid())
    {
        dt = QDateTime::fromString(value.toString(), Qt::ISODateWithMs);
    }
    return dt;
}

qint64 parseJsonInteger(const QJsonValue &value)
{
    if (value.isDouble())
    {
        return qint64(value.toDouble());
    }
    if (value.isString())
    {
        bool ok = false;
        const auto parsed = value.toString().trimmed().toLongLong(&ok);
        return ok ? parsed : 0;
    }
    return 0;
}

QString userDisplayNameFromObject(const QJsonObject &obj)
{
    auto name = obj.value("displayName").toString();
    if (name.isEmpty())
    {
        name = obj.value("display_name").toString();
    }
    if (name.isEmpty())
    {
        name = obj.value("user_display_name").toString();
    }
    if (name.isEmpty())
    {
        name = obj.value("login").toString();
    }
    if (name.isEmpty())
    {
        name = obj.value("user_login").toString();
    }
    if (name.isEmpty())
    {
        name = obj.value("user_name").toString();
    }
    if (name.isEmpty())
    {
        name = obj.value("name").toString();
    }
    return name;
}

QJsonObject objectFromAnyKey(const QJsonObject &obj, const QString &snakeKey,
                             const QString &camelKey)
{
    auto value = obj.value(snakeKey).toObject();
    if (value.isEmpty())
    {
        value = obj.value(camelKey).toObject();
    }
    return value;
}

QString predictionActorOrFallback(const QString &actor)
{
    return actor.trimmed().isEmpty() ? QStringLiteral("Twitch") : actor;
}

QString pinnedChatEventPinId(const QJsonObject &data)
{
    auto id = data.value("id").toString();
    if (id.isEmpty())
    {
        id = data.value("pin_id").toString();
    }
    if (id.isEmpty())
    {
        id = data.value("pinned_chat_message_id").toString();
    }
    if (id.isEmpty())
    {
        id = data.value("pinnedChatMessageId").toString();
    }
    if (id.isEmpty())
    {
        id = data.value("pinnedChatMessageID").toString();
    }

    return id;
}

QString pinnedChatEventPinnerName(const QJsonObject &data)
{
    return userDisplayNameFromObject(
        objectFromAnyKey(data, "pinned_by", "pinnedBy"));
}

QString pinnedChatPinSystemMessageKey(const QJsonObject &innerData)
{
    const auto pinId = pinnedChatEventPinId(innerData);
    if (!pinId.isEmpty())
    {
        return pinId;
    }

    const auto message = innerData.value("message").toObject();
    return message.value("id").toString();
}

QString pinnedChatMessagePreviewText(const QJsonObject &innerData)
{
    const auto message = innerData.value("message").toObject();
    const auto content = message.value("content").toObject();
    auto text = content.value("text").toString().simplified();

    const auto limit = getSettings()->deletedMessageLengthLimit.getValue();
    if (limit > 0 && text.length() > limit)
    {
        text = QStringView(text).left(limit) % u'…';
    }

    return text;
}

QString predictionWinnerTitle(const TwitchChannel::PredictionEvent &prediction)
{
    if (prediction.winningOutcomeId.isEmpty())
    {
        return {};
    }

    for (const auto &outcome : prediction.outcomes)
    {
        if (outcome.id == prediction.winningOutcomeId)
        {
            return outcome.title;
        }
    }

    return {};
}

void addChannelNotice(Channel &channel, Message::ChannelNotice kind,
                     const QString &text)
{
    MessageBuilder builder(systemMessage, text);
    builder->channelNotice = kind;
    channel.addMessage(builder.release(), MessageContext::Original);
}

QString predictionSystemMessageKind(
    const QString &type, const TwitchChannel::PredictionEvent &prediction)
{
    if (type == "event-created")
    {
        return QStringLiteral("created");
    }
    if (type == "event-locked" ||
        (type == "event-updated" &&
         prediction.status.compare("LOCKED", Qt::CaseInsensitive) == 0))
    {
        return QStringLiteral("locked");
    }
    if (type == "event-canceled" ||
        (type == "event-updated" &&
         prediction.status.compare("CANCELED", Qt::CaseInsensitive) == 0))
    {
        return QStringLiteral("canceled");
    }
    if (type == "event-resolved" ||
        (type == "event-updated" &&
         prediction.status.compare("RESOLVED", Qt::CaseInsensitive) == 0))
    {
        return QStringLiteral("resolved");
    }

    return {};
}

QString predictionSystemMessageKey(
    const QString &kind, const TwitchChannel::PredictionEvent &prediction)
{
    if (kind.isEmpty())
    {
        return {};
    }

    auto subject = prediction.id;
    if (subject.isEmpty())
    {
        subject = prediction.title;
    }

    return subject + ':' + kind + ':' + prediction.winningOutcomeId;
}

QString pollWinnerTitle(const TwitchChannel::PollEvent &poll)
{
    if (poll.choices.empty())
    {
        return {};
    }

    const auto leaderIt =
        std::max_element(poll.choices.begin(), poll.choices.end(),
                         [](const auto &a, const auto &b) {
                             return a.totalVotes < b.totalVotes;
                         });
    if (leaderIt->totalVotes <= 0)
    {
        return {};
    }

    return leaderIt->title;
}

QString pollTerminalSystemMessageKind(const QString &status)
{
    if (status.compare("TERMINATED", Qt::CaseInsensitive) == 0)
    {
        return QStringLiteral("terminated");
    }
    if (status.compare("ARCHIVED", Qt::CaseInsensitive) == 0)
    {
        return QStringLiteral("archived");
    }
    if (status.compare("COMPLETED", Qt::CaseInsensitive) == 0)
    {
        return QStringLiteral("completed");
    }

    return {};
}

QString pollSystemMessageKind(const QString &type,
                              const TwitchChannel::PollEvent &poll)
{
    if (type == "POLL_CREATE")
    {
        return QStringLiteral("created");
    }
    if (type == "POLL_END" || type == "POLL_UPDATE")
    {
        return pollTerminalSystemMessageKind(poll.status);
    }

    return {};
}

QString pollSystemMessageKey(const QString &kind,
                             const TwitchChannel::PollEvent &poll)
{
    if (kind.isEmpty())
    {
        return {};
    }

    auto subject = poll.id;
    if (subject.isEmpty())
    {
        subject = poll.title;
    }

    return subject + ':' + kind + ':' + poll.status;
}

QString sanitizeChatWarningReason(QString reason)
{
    reason.replace(QChar(0x034F), QString());
    reason = reason.simplified();
    if (reason.isEmpty())
    {
        return QStringLiteral("No moderator message was provided");
    }
    return reason;
}

QString chatWarningMessageId(const TwitchChannel::ChatWarning &warning)
{
    auto id = warning.id;
    if (id.isEmpty())
    {
        id = warning.channelId % u"_" %
             QString::number(warning.createdAt.toMSecsSinceEpoch());
    }

    return u"moltorino_chat_warning_" % warning.channelId % u"_" % id;
}

bool isWarningAcknowledgeNotice(const QString &text)
{
    return text.startsWith(
               "You received a Warning from a moderator in this channel.",
               Qt::CaseInsensitive) ||
           text.contains("Acknowledge the Warning at", Qt::CaseInsensitive);
}

QString chatWarningAuthFallbackText(const QString &channelName)
{
    return QString("You have an active warning in this channel. "
                   "Authenticate in Settings -> Sign-in for extra features -> Authentication to "
                   "view and acknowledge it in Chatterino Noctis, or open "
                   "https://www.twitch.tv/%1 in your browser.")
        .arg(channelName);
}

QString chatWarningMissingDetailsText(const QString &channelName)
{
    return QString(
               "Your message was blocked because of an active warning, but "
               "Chatterino Noctis could not load the warning details yet. Try again in "
               "a moment, or open https://www.twitch.tv/%1 in your browser to "
               "acknowledge it.")
        .arg(channelName);
}

bool isChannelCurrentlyVisible(const TwitchChannel &channel)
{
    const auto visibleChannels =
        getApp()->getWindows()->getVisibleChannelNames();
    for (const auto &visible : visibleChannels)
    {
        if (visible.compare(channel.getName(), Qt::CaseInsensitive) == 0)
        {
            return true;
        }
    }
    return false;
}

MessagePtr makeChatWarningMessage(const TwitchChannel &channel,
                                  const TwitchChannel::ChatWarning &warning)
{
    const auto reason = sanitizeChatWarningReason(warning.reason);
    const auto text =
        QStringLiteral("Chatterino Noctis: You received a warning: \"%1\" Acknowledge")
            .arg(reason);
    const auto timestamp = warning.createdAt.isValid()
                               ? warning.createdAt.toLocalTime().time()
                               : QTime::currentTime();

    MessageBuilder builder;
    builder.message().id = chatWarningMessageId(warning);
    builder.message().channelName = channel.getName();
    builder.message().loginName = QStringLiteral("chatterino-noctis");
    builder.message().displayName = QStringLiteral("Chatterino Noctis");
    builder.message().localizedName = QStringLiteral("Chatterino Noctis");
    builder.message().usernameColor = QColor("#FFA500");
    builder.message().serverReceivedTime =
        warning.createdAt.isValid() ? warning.createdAt
                                    : QDateTime::currentDateTimeUtc();
    builder.message().messageText = text;
    builder.message().searchText = text;
    builder.message().flags.set(MessageFlag::System);
    builder.message().flags.set(MessageFlag::PubSub);
    builder.message().flags.set(MessageFlag::ChatWarning);
    builder.message().flags.set(MessageFlag::DoNotTriggerNotification);

    builder.emplace<TimestampElement>(timestamp);
    builder.emplace<TextElement>("Chatterino Noctis:", MessageElementFlag::Text,
                                 MessageColor(QColor("#FFA500")),
                                 FontStyle::ChatMediumBold);
    builder.emplace<TextElement>("You received a warning:",
                                 MessageElementFlag::Text, MessageColor::Text);
    builder.emplace<TextElement>(u"\"" % reason % u"\"",
                                 MessageElementFlag::Text, MessageColor::Text,
                                 FontStyle::ChatMediumBold);
    builder.emplace<TextElement>("-", MessageElementFlag::Text,
                                 MessageColor::Text);
    auto *acknowledge = builder.emplace<TextElement>(
        "Acknowledge", MessageElementFlag::Text,
        MessageColor(QColor("#00C853")), FontStyle::ChatMediumBold);
    acknowledge->setLink({Link::AcknowledgeChatWarning, warning.channelId});
    acknowledge->setTooltip(uiText("Acknowledge this warning"));

    return builder.release();
}

// Maximum number of chatters to fetch when refreshing chatters
constexpr auto MAX_CHATTERS_TO_FETCH = 5000;

// From Twitch docs - expected size for a badge (1x)
constexpr QSize BASE_BADGE_SIZE(18, 18);

}  // namespace

bool TwitchChannel::sendFromInput(const QString &text, const QString &replyId,
                                  ChatDeliveryEvidence::Clock::time_point inputAt,
                                  std::function<void()> restore)
{
    if (!this->sendTracker_)
        this->sendTracker_ = std::make_unique<ChatSendTracker>();
    ChatSendTracker::Input input{inputAt, std::move(restore)};
    QScopedValueRollback scope(this->sendTracker_->input, &input);
    const bool submitted = replyId.isEmpty() ? this->trySendMessage(text)
                                             : this->sendReply(text, replyId);
    if (!submitted && !input.attempted)
    {
        this->sendTracker_->localFailure(inputAt, ChatDeliveryEvidence::Clock::now());
        this->expireSendTracker();
        return false;
    }
    // A failed socket write may still have reached Twitch. In that case the
    // normal input history is available, but don't encourage a duplicate.
    return true;
}

quint64 TwitchChannel::watchChatDelivery(const QString &sender,
                                         ChatSendTransport transport,
                                         const QString &nonce)
{
    if (!this->sendTracker_)
        this->sendTracker_ = std::make_unique<ChatSendTracker>();
    const auto ticket = this->sendTracker_->begin(
        sender, transport, nonce, ChatDeliveryEvidence::Clock::now());
    this->expireSendTracker();
    return ticket;
}

void TwitchChannel::expireSendTracker()
{
    if (this->sendTrackerExpiryPending_)
        return;
    this->sendTrackerExpiryPending_ = true;
    QTimer::singleShot(15000, &this->lifetimeGuard_, [this] {
        this->sendTrackerExpiryPending_ = false;
        if (!this->sendTracker_->input &&
            this->sendTracker_->prune(ChatDeliveryEvidence::Clock::now()))
            this->sendTracker_.reset();
        else
            this->expireSendTracker();
    });
}

void TwitchChannel::observeChatDelivery(const QString &sender, const QString &id,
                                        const QString &nonce)
{
    if (this->sendTracker_)
        this->sendTracker_->observe(sender, id, nonce, ChatDeliveryEvidence::Clock::now());
}

void TwitchChannel::confirmChatDelivery(const QString &sender, const QString &id,
                                        const QString &nonce, quint64 ticket)
{
    if (!this->sendTracker_ ||
        !this->sendTracker_->confirm(sender, id, nonce, ticket, ChatDeliveryEvidence::Clock::now()))
        return;
    QTimer::singleShot(12000, &this->lifetimeGuard_, [this, sender, id] {
        if (!this->sendTracker_ ||
            !this->sendTracker_->awaiting(sender, id, ChatDeliveryEvidence::Clock::now()))
            return;
        auto warning = makeSystemMessage(uiText(
            "Twitch accepted your message, but it was not observed in the live chat. No automatic resend."));
        this->sendTracker_->warned(sender, id, [this, weak = std::weak_ptr<const Message>(warning)] {
            if (auto old = weak.lock())
                this->replaceMessage(old, makeSystemMessage(uiText("Your message arrived in chat after a delay.")));
        });
        this->addMessage(warning, MessageContext::Original);
    });
}

void TwitchChannel::failChatDelivery(quint64 ticket, bool rejected)
{
    if (this->sendTracker_)
        this->sendTracker_->fail(ticket, rejected);
}

void TwitchChannel::rejectChatDelivery(const QString &nonce, bool unique)
{
    if (this->sendTracker_)
        this->sendTracker_->reject(nonce, unique);
}

void TwitchChannel::reportUnconfirmed(const QStringList &nonces)
{
    auto warning = makeSystemMessage(uiText(
        "Message delivery to Twitch could not be confirmed. No automatic resend."));
    if (this->sendTracker_)
    {
        this->sendTracker_->unknown(nonces, [this, weak = std::weak_ptr<const Message>(warning)] {
            if (auto old = weak.lock())
                this->replaceMessage(old, makeSystemMessage(uiText("Delayed delivery to chat was confirmed.")));
        });
    }
    this->addMessage(warning, MessageContext::Original);
}

namespace {

// A new vanity badge may reach chat before it appears in the Helix catalog.
// Only inspect our own live messages. Reuse the usercard cache and pending
// requests, and supply artwork solely for the exact tags received from IRC.
void recoverOwnBadgeArt(TwitchChannel &channel, const Message &message, QObject *context)
{
    if (message.twitchBadges.empty() ||
        message.flags.hasAny(MessageFlag::RecentMessage, MessageFlag::SharedMessage))
        return;
    const auto user = getApp()->getAccounts()->twitch.getCurrent();
    if (!user || user->isAnon() || message.userID != user->getUserId())
        return;

    const auto *global = getApp()->getTwitchBadges();
    std::vector<TwitchBadge> missing;
    for (const auto &tag : message.twitchBadges)
    {
        if (tag.flag_ == MessageElementFlag::BadgeVanity &&
            !channel.twitchBadge(tag.key_, tag.value_) &&
            !(global && global->badge(tag.key_, tag.value_)))
            missing.push_back(tag);
    }
    if (missing.empty())
        return;

    requestUsercardBadges(
        message.userID, message.loginName, channel.getName(), context,
        [weak = channel.weakFromThis(), room = channel.roomId(),
         missing = std::move(missing)](const QVector<GqlBadge> &items) {
            const auto target = weak.lock();
            if (!target || target->roomId() != room)
                return;
            QVector<GqlBadge> matches;
            for (const auto &item : items)
            {
                if (std::ranges::any_of(missing, [&](const auto &tag) {
                        return item.setID == tag.key_ && item.version == tag.value_;
                    }))
                    matches.append(item);
            }
            supplementChatBadges(*target, matches);
        }, [](const QString &) {});
}

}  // namespace

TwitchChannel::TwitchChannel(const QString &name, bool anonymous)
    : Channel(name, Channel::Type::Twitch)
    , ChannelChatters(*static_cast<Channel *>(this))
    , nameOptions{name, name, name}
    , anonymous_(anonymous)
    , subscriptionUrl_("https://www.twitch.tv/subs/" + name)
    , channelUrl_("https://www.twitch.tv/" + name)
    , popoutPlayerUrl_(TWITCH_PLAYER_URL.arg(name))
    , localTwitchEmotes_(std::make_shared<EmoteMap>())
    , bttvEmotes_(std::make_shared<EmoteMap>())
    , ffzEmotes_(std::make_shared<EmoteMap>())
    , seventvEmotes_(std::make_shared<EmoteMap>())
    , mod_(getApp()->getTwitch()->isModeratorIn(name))
    , nextSharedChatSessionProbe_(QDateTime::currentDateTime())
{
    qCDebug(chatterinoTwitch) << "[TwitchChannel" << name << "] Opened";

    auto clearPersonalAuthState = [this](bool clearFollowingStatus) {
        this->setLeadMod(false, false);
        this->leadModFetchInFlight_.store(false);
        this->leadModLookupAttempted_ = false;
        this->lastLeadModRefreshAt_ = QDateTime();
        if (clearFollowingStatus)
        {
            this->followingStatusFetchInFlight_.store(false);
            this->followingStatusUserId_.clear();
            this->lastFollowingStatusRefreshAt_ = QDateTime();
            const bool hadFollowingStatus =
                this->followingStatusKnown_ || this->following_;
            this->following_ = false;
            this->followingStatusKnown_ = false;
            this->followedAt_.reset();
            if (hadFollowingStatus)
            {
                this->followingStatusChanged.invoke();
            }
        }
        this->channelPointsIdentityGeneration_.fetch_add(1);
        this->channelPointsFetchInFlight_.store(false);
        this->lastChannelPointsRefreshAt_ = QDateTime();
        this->lastChannelPointsUpdateAt_ = QDateTime();
        this->lastChannelPointsObservationAt_ = QDateTime();
        this->lastChannelPointsError_.clear();
        this->channelPoints_.store(-1);
        // Reload the chart for an account change even if neither account has
        // supplied its balance yet.
        this->channelPointsChanged.invoke();
    };

    this->signalHolder_.managedConnect(
        getApp()->getAccounts()->twitch.currentUserAboutToChange,
        [this](const auto &oldAccount, const auto & /*newAccount*/) {
            qCDebug(chatterinoTwitchEventSub)
                << "Current user about to change, drop all eventsub handles in "
                   "preparation"
                << this->roomId();
            if (oldAccount && !oldAccount->isAnon() &&
                !oldAccount->getUserId().isEmpty())
            {
                getApp()->getTwitchPubSub()->forgetUserAuthenticatedTopics(
                    oldAccount->getUserId());
            }
            this->eventSubChannelChatUserMessageHoldHandle.reset();
            this->eventSubChannelChatUserMessageUpdateHandle.reset();
            this->eventSubChannelFollowHandle.reset();
            this->eventSubChannelModerateHandle.reset();
            this->eventSubAutomodMessageHoldHandle.reset();
            this->eventSubAutomodMessageUpdateHandle.reset();
            this->eventSubSuspiciousUserMessageHandle.reset();
            this->eventSubSuspiciousUserUpdateHandle.reset();
        });

    this->bSignals_.emplace_back(
        getApp()->getAccounts()->twitch.currentUserChanged.connect(
            [this, clearPersonalAuthState] {
                this->resetAutoModHeldNotices();
                // Queued user actions belong to the former account; do not
                // release them later under a different login.
                this->slowQueue_.clear();
                this->slowQueueTimer_.stop();
                this->setSendWait(0);
                this->setMod(false);
                // the input shows the new account's own timeout, if any
                this->ownRestrictionChanged.invoke();
                clearPersonalAuthState(true);
                this->setPredictionStakeAccount({});
                this->refreshPubSub();
                this->refreshTwitchChannelEmotes(false);

                auto account = getApp()->getAccounts()->twitch.getCurrent();
                if (account && !account->isAnon() && !this->roomId().isEmpty())
                {
                    this->refreshBadges();
                    auto shared = std::dynamic_pointer_cast<TwitchChannel>(
                        this->weak_from_this().lock());
                    if (shared)
                    {
                        getApp()->getTwitchLiveController()->add(shared);
                    }
                }
            }));
    getSettings()->customPinAuthToken.connect(
        [this](const QString &, auto) {
            this->refreshPubSub();
        },
        this->signalHolder_);
    getSettings()->moltorinoAuthAccounts.connect(
        [this, clearPersonalAuthState](const QString &, auto) {
            clearPersonalAuthState(false);
            this->refreshPubSub();
        },
        this->signalHolder_);
    getSettings()->showRaidStatusAboveInput.connect(
        [this](const auto &, auto) {
            this->refreshPubSub();
        },
        this->signalHolder_);
    getSettings()->followRaids.connect(
        [this](const auto &, auto) {
            this->refreshPubSub();
        },
        this->signalHolder_);
    getSettings()->showFollowEventsInChat.connect(
        [this](const auto &, auto) {
            this->refreshPubSub();
        },
        this->signalHolder_);

    this->refreshPubSub();
    // We can safely ignore this signal connection since it's a private signal, meaning
    // it will only ever be invoked by TwitchChannel itself
    std::ignore = this->userStateChanged.connect([this] {
        this->refreshPubSub();
    });

    // We can safely ignore this signal connection this has no external dependencies - once the signal
    // is destroyed, it will no longer be able to fire
    std::ignore = this->joined.connect([this]() {
        if (this->disconnected_)
        {
            const auto now = std::chrono::system_clock::now();
            if (this->lastConnectedAt_ && *this->lastConnectedAt_ < now)
            {
                const auto millis = [](const auto &time) {
                    return std::chrono::duration_cast<std::chrono::milliseconds>(
                               time.time_since_epoch()).count();
                };
                const auto oldest = millis(now - std::chrono::days(30));
                std::erase_if(this->historyDisconnects_, [&](const auto &range) {
                    return range.second < oldest;
                });
                if (this->historyDisconnects_.size() == 128)
                    this->historyDisconnects_.erase(this->historyDisconnects_.begin());
                this->historyDisconnects_.emplace_back(millis(*this->lastConnectedAt_),
                                                        millis(now));
            }
            this->loadRecentMessagesReconnect({this->lastConnectedAt_, now});
            this->lastConnectedAt_ = now;
            this->disconnected_ = false;
        }
    });

    // timers
    QObject::connect(&this->chattersListTimer_, &QTimer::timeout, [this] {
        this->refreshChatters();
    });

    this->chattersListTimer_.start(5 * 60 * 1000);

    QObject::connect(&this->threadClearTimer_, &QTimer::timeout, [this] {
        // We periodically check for any dangling reply threads that missed
        // being cleaned up on messageRemovedFromStart. This could occur if
        // some other part of the program, like a user card, held a reference
        // to the message.
        //
        // It seems difficult to actually replicate a situation where things
        // are actually cleaned up, but I've verified that cleanups DO happen.
        this->cleanUpReplyThreads();
    });
    this->threadClearTimer_.start(5 * 60 * 1000);

    QObject::connect(&this->nextSharedChatSessionUpdateTimer_, &QTimer::timeout,
                     &this->lifetimeGuard_, [this] {
                         this->refreshSharedChatSessionState();
                     });

    this->signalHolder_.managedConnect(
        getApp()->getAccounts()->twitch.emotesReloaded,
        [this](auto *caller, const auto &result) {
            if (result)
            {
                // emotes were reloaded - clear follower emotes if the user is
                // now subscribed to the streamer
                if (!this->localTwitchEmotes_.get()->empty() &&
                    getApp()->getAccounts()->twitch.getCurrent()->hasEmoteSet(
                        EmoteSetId{this->localTwitchEmoteSetID_.get()}))
                {
                    this->localTwitchEmotes_.set(std::make_shared<EmoteMap>());
                }

                if (caller == this)
                {
                    this->addSystemMessage(
                        "Twitch subscriber emotes reloaded.");
                }
                return;
            }

            if (caller == this || caller == nullptr)
            {
                this->addSystemMessage(
                    u"Failed to load Twitch subscriber emotes: " %
                    result.error());
            }
        });

    this->signalHolder_.managedConnect(
        getApp()->getTwitchPubSub()->poll.updated, [this](const auto &d) {
            if (!d["topic"].toString().endsWith(this->roomId()))
            {
                return;
            }

            const auto payload = d;
            const auto weak = this->weak_from_this();
            runInGuiThread([this, weak, payload] {
                if (auto shared = weak.lock())
                {
                    this->handlePollUpdate(payload);
                }
            });
        });

    this->signalHolder_.managedConnect(
        getApp()->getTwitchPubSub()->raid.updated, [this](const auto &d) {
            const auto expectedTopic =
                QStringLiteral("raid.%1").arg(this->roomId());
            if (d["topic"].toString() != expectedTopic)
            {
                return;
            }

            const auto payload = d;
            const auto weak = this->weak_from_this();
            runInGuiThread([weak, payload] {
                if (auto shared =
                        std::dynamic_pointer_cast<TwitchChannel>(weak.lock()))
                {
                    shared->handleRaidUpdate(payload);
                }
            });
        });

    this->signalHolder_.managedConnect(
        getApp()->getTwitchPubSub()->userPoints.updated, [this](const auto &d) {
            const auto channelId = getUserPointsChannelId(d);
            if (channelId.isEmpty() || channelId != this->roomId())
            {
                return;
            }
            const auto payload = d;
            const auto weak = this->weak_from_this();
            const auto generation = this->channelPointsIdentityGeneration_.load();
            runInGuiThread([weak, payload, generation] {
                auto channel = std::dynamic_pointer_cast<TwitchChannel>(weak.lock());
                auto account = getApp()->getAccounts()->twitch.getCurrent();
                if (!channel || !account || account->isAnon() ||
                    channel->channelPointsIdentityGeneration_.load() != generation)
                {
                    return;
                }

                const auto auth = MoltorinoAuth::resolveCurrentUserToken();
                const auto expectedUserId =
                    auth.userId.isEmpty() ? account->getUserId() : auth.userId;
                // Compare the full topic and re-evaluate the effective token
                // on the GUI thread. A queued event from a previous login
                // must not update the new account's balance or history.
                if (!auth.hasToken() || expectedUserId.isEmpty() ||
                    payload.value("topic").toString() !=
                        QStringLiteral("community-points-user-v1.%1").arg(expectedUserId))
                {
                    return;
                }
                channel->handleUserPointsUpdate(payload, auth.userId);
            });
        });

    this->ownRestrictionProbe_.setSingleShot(true);
    QObject::connect(&this->ownRestrictionProbe_, &QTimer::timeout, [this] {
        // No "timed out" / "banned" answer since that send: it went through.
        const auto it =
            this->ownRestrictions_.find(this->ownRestrictionProbeUser_);
        if (it != this->ownRestrictions_.end() &&
            it->second.confirmedAtMs < this->ownRestrictionProbeAtMs_)
        {
            this->liftOwnRestriction(this->ownRestrictionProbeUser_);
        }
    });
    // "X unbanned / untimed out Y" in this chat lifts Y's restriction, also
    // for an account that is not signed in right now.
    std::ignore = this->messageAppended.connect(
        [this](MessagePtr &message, auto) {
            // A message may arrive before the badge catalogs on a cold
            // start. Track live authors too; a later catalog refresh will
            // use their original IRC badge tags, not their current badges.
            if (message && !message->userID.isEmpty() &&
                !message->flags.hasAny(MessageFlag::System, MessageFlag::Whisper))
            {
                // A large history can itself contain more than 20,000
                // authors. Prune after accumulating extra IDs so rebuilding
                // the set cannot run for every incoming message.
                constexpr size_t MAX_EXTRA_AUTHORS = 20000;
                const auto knownAuthors =
                    size_t(this->historyBadgeUserIds_.size());
                if (knownAuthors >= MAX_EXTRA_AUTHORS &&
                    knownAuthors - MAX_EXTRA_AUTHORS >= this->countMessages())
                {
                    this->historyBadgeUserIds_.clear();
                    for (const auto &row : this->getMessageSnapshot())
                    {
                        if (!row->userID.isEmpty())
                        {
                            this->historyBadgeUserIds_.insert(row->userID);
                        }
                    }
                }
                this->historyBadgeUserIds_.insert(message->userID);
                if (this->historyBadgeRefreshStarted_ &&
                    this->historyBadgeRefreshUsers_.isEmpty())
                {
                    this->historyBadgeRefreshAuthors_.insert(message->userID);
                }
                historyBadgeChannels.insert(this, this->weakFromThis());

                publiclogs::rememberChatBadges(*message, this->getName());
                recoverOwnBadgeArt(*this, *message, &this->lifetimeGuard_);
            }
            if (message && message->flags.has(MessageFlag::Untimeout) &&
                !message->timeoutUserID.isEmpty() &&
                this->ownRestrictions_.contains(message->timeoutUserID))
            {
                this->liftOwnRestriction(message->timeoutUserID);
            }
        });
    this->sendWaitTimer_.setSingleShot(true);
    this->sendWaitTimer_.setTimerType(Qt::PreciseTimer);
    QObject::connect(&this->sendWaitTimer_, &QTimer::timeout,
                     &this->lifetimeGuard_, [this] {
                         this->syncSendWaitTimer();
                     });
    this->slowQueueTimer_.setSingleShot(true);
    QObject::connect(&this->slowQueueTimer_, &QTimer::timeout,
                     &this->lifetimeGuard_, [this] {
                         this->flushSlowQueue();
                     });

    // debugging
#if 0
    for (int i = 0; i < 1000; i++) {
        // this->addSystemMessage("asef");
    }
#endif
}

TwitchChannel::~TwitchChannel()
{
    if (isAppAboutToQuit())
    {
        return;
    }

    getApp()->getTwitch()->dropSeventvChannel(this->seventvUserID_,
                                              this->seventvEmoteSetID_);

    if (getApp()->getBttvLiveUpdates())
    {
        getApp()->getBttvLiveUpdates()->partChannel(this->roomId());
    }

    if (getApp()->getSeventvEventAPI())
    {
        getApp()->getSeventvEventAPI()->unsubscribeTwitchChannel(
            this->roomId());
    }

    this->destroyed.invoke();
}

std::shared_ptr<TwitchChannel> TwitchChannel::sharedFromThis()
{
    return std::static_pointer_cast<TwitchChannel>(this->shared_from_this());
}

std::weak_ptr<TwitchChannel> TwitchChannel::weakFromThis()
{
    return this->sharedFromThis();
}

void TwitchChannel::initialize()
{
    this->refreshBadges();
}

bool TwitchChannel::isEmpty() const
{
    return this->getName().isEmpty();
}

bool TwitchChannel::canSendMessage() const
{
    return !this->isEmpty() && !this->anonymous_;
}

bool TwitchChannel::isAnonymous() const
{
    return this->anonymous_;
}

const QString &TwitchChannel::getDisplayName() const
{
    return this->nameOptions.displayName;
}

void TwitchChannel::setDisplayName(const QString &name)
{
    this->nameOptions.displayName = name;
}

const QString &TwitchChannel::getLocalizedName() const
{
    return this->nameOptions.localizedName;
}

void TwitchChannel::setLocalizedName(const QString &name)
{
    this->nameOptions.localizedName = name;
}

void TwitchChannel::refreshTwitchChannelEmotes(bool manualRefresh)
{
    if (getApp()->isTest())
    {
        return;
    }

    if (manualRefresh)
    {
        getApp()->getAccounts()->twitch.getCurrent()->reloadEmotes(this);
    }

    // Twitch's 'Get User Emotes' doesn't assigns a different set-ID to follower
    // emotes compared to subscriber emotes.
    QString setID = TWITCH_SUB_EMOTE_SET_PREFIX % this->roomId();
    this->localTwitchEmoteSetID_.set(setID);
    if (getApp()->getAccounts()->twitch.getCurrent()->hasEmoteSet(
            EmoteSetId{setID}))
    {
        this->localTwitchEmotes_.set(std::make_shared<EmoteMap>());
        return;
    }

    auto makeEmotes = [](const auto &emotes) {
        EmoteMap map;
        for (const auto &emote : emotes)
        {
            if (emote.type != u"follower")
            {
                continue;
            }
            map.emplace(
                EmoteName{emote.name},
                getApp()->getEmotes()->getTwitchEmotes()->getOrCreateEmote(
                    EmoteId{emote.id}, EmoteName{emote.name}));
        }
        return map;
    };

    const auto requestUserId =
        getApp()->getAccounts()->twitch.getCurrent()->getUserId();
    const auto requestRoomId = this->roomId();

    getHelix()->getFollowedChannel(
        requestUserId, requestRoomId, nullptr,
        [weak{this->weakFromThis()}, makeEmotes, requestUserId,
         requestRoomId](const auto &chan) {
            auto self = weak.lock();
            if (!self)
            {
                return;
            }

            auto current = getApp()->getAccounts()->twitch.getCurrent();
            const auto currentUserId = current && !current->isAnon()
                                           ? current->getUserId()
                                           : QString();
            if (currentUserId != requestUserId ||
                self->roomId() != requestRoomId)
            {
                return;
            }

            self->setFollowingStatus(
                chan.has_value(),
                chan ? std::optional<QDateTime>(chan->followedAt)
                     : std::nullopt);
            if (!chan)
            {
                return;
            }
            getHelix()->getChannelEmotes(
                self->roomId(),
                [weak, makeEmotes](const auto &emotes) {
                    auto self = weak.lock();
                    if (!self)
                    {
                        return;
                    }

                    self->localTwitchEmotes_.set(
                        std::make_shared<EmoteMap>(makeEmotes(emotes)));
                },
                [weak] {
                    auto self = weak.lock();
                    if (!self)
                    {
                        return;
                    }
                    self->addSystemMessage(uiText("Failed to load follower emotes."));
                });
        },
        [](const auto &error) {
            qCWarning(chatterinoTwitch)
                << "Failed to get following status:" << error;
        });
}

void TwitchChannel::refreshBTTVChannelEmotes(bool manualRefresh)
{
    if (!Settings::instance().enableBTTVChannelEmotes)
    {
        this->bttvEmotes_.set(EMPTY_EMOTE_MAP);
        return;
    }

    bool cacheHit = readProviderEmotesCache(
        this->roomId(), "betterttv",
        [weak = this->weakFromThis()](const auto &jsonDoc) {
            if (auto shared = weak.lock())
            {
                auto emoteMap = bttv::detail::parseChannelEmotes(
                    jsonDoc.object(), shared->getLocalizedName());
                shared->setBttvEmotes(
                    std::make_shared<const EmoteMap>(emoteMap));
            }
        });

    BttvEmotes::loadChannel(
        this->weak_from_this(), this->roomId(), this->getLocalizedName(),
        [weak = this->weakFromThis()](auto &&emoteMap) {
            if (auto shared = weak.lock())
            {
                shared->setBttvEmotes(
                    std::make_shared<const EmoteMap>(emoteMap));
            }
        },
        manualRefresh, cacheHit);
}

void TwitchChannel::refreshFFZChannelEmotes(bool manualRefresh)
{
    if (!Settings::instance().enableFFZChannelEmotes)
    {
        this->ffzEmotes_.set(EMPTY_EMOTE_MAP);
        return;
    }

    bool cacheHit = readProviderEmotesCache(
        this->roomId(), "frankerfacez", [this](const auto &jsonDoc) {
            auto emoteMap = ffz::detail::parseChannelEmotes(jsonDoc.object());
            this->setFfzEmotes(std::make_shared<const EmoteMap>(emoteMap));
        });

    FfzEmotes::loadChannel(
        this->weak_from_this(), this->roomId(),
        [weak = this->weakFromThis()](auto &&emoteMap) {
            if (auto shared = weak.lock())
            {
                shared->setFfzEmotes(
                    std::make_shared<const EmoteMap>(emoteMap));
            }
        },
        [weak = this->weakFromThis()](auto &&modBadge) {
            if (auto shared = weak.lock())
            {
                shared->ffzCustomModBadge_.set(
                    std::forward<decltype(modBadge)>(modBadge));
            }
        },
        [weak = this->weakFromThis()](auto &&vipBadge) {
            if (auto shared = weak.lock())
            {
                shared->ffzCustomVipBadge_.set(
                    std::forward<decltype(vipBadge)>(vipBadge));
            }
        },
        [weak = this->weakFromThis()](auto &&channelBadges) {
            if (auto shared = weak.lock())
            {
                shared->tgFfzChannelBadges_.guard();
                shared->ffzChannelBadges_ =
                    std::forward<decltype(channelBadges)>(channelBadges);
            }
        },
        manualRefresh, cacheHit);
}

void TwitchChannel::refreshBadgesProviders()
{
    getApp()->getHomiesBadges()->loadHomiesBadges();
    this->addSystemMessage(uiText("Homies badges reloaded."));
    getApp()->getFolhinhaBadges()->loadFolhinhaBadges();
    this->addSystemMessage(uiText("FolhinhaBot badges reloaded."));
    if (auto *badges = getApp()->getMoltorinoSupporterBadges())
    {
        badges->refreshNow();
        this->addSystemMessage(uiText("Moltorino badges reloaded."));
    }
}

namespace {
void repairRecentSevenTVCodes(TwitchChannel &channel, const EmoteMap &map, qint64 maxAgeMs)
{
    const auto now = QDateTime::currentDateTimeUtc();
    const auto messages = channel.getMessageSnapshot(128);
    size_t index = channel.countMessages() - messages.size();
    for (const auto &message : messages)
    {
        auto updated = seventv::detail::resolveLateEmotes(*message, map, now, maxAgeMs);
        if (updated && channel.replaceMessage(index, message, updated))
        {
            if (message->replyThread)
                message->replyThread->replaceReply(message, updated);
            if (message->flags.hasAll(MessageFlag::Highlighted, MessageFlag::ShowInMentions))
                getApp()->getTwitch()->getMentionsChannel()->replaceMessage(message, updated);
        }
        ++index;
    }
}
}  // namespace

bool TwitchChannel::isSevenTVSnapshotDue() const
{
    if (this->roomId().isEmpty() || !getSettings()->enableSevenTVChannelEmotes) return false;
    if (!this->seventvSnapshotAttempt_.isValid()) return true;
    const auto age = this->seventvSnapshotAttempt_.elapsed();
    // Missed socket updates matter most in the open split. Keep the existing
    // one-request-per-tick budget and the normal interval for background tabs.
    return age >= 60000 || (age >= 15000 && this->seventvSnapshotLoaded_ &&
                             !this->seventvEmoteSetID_.isEmpty() && isChannelCurrentlyVisible(*this));
}

void TwitchChannel::requestSevenTVSnapshot()
{
    // A partial live event is evidence that the set is out of sync.
    // Advance the revision so in-flight snapshots cannot roll it back.
    ++this->seventvLiveRevision_;
    if (!this->seventvSnapshotAttempt_.isValid()) return;
    this->seventvSnapshotAttempt_.invalidate();
    // Batch the individual changes of a single dispatch. A manual reload or
    // scheduler tick that already started a request supersedes this one.
    QTimer::singleShot(200, &this->lifetimeGuard_, [this, room = this->roomId()] {
        if (!isAppAboutToQuit() && !getApp()->isTest() && room == this->roomId() &&
            !this->seventvSnapshotAttempt_.isValid() && this->isSevenTVSnapshotDue())
            this->refreshSevenTVChannelEmotes(false, true);
    });
}

void TwitchChannel::refreshSevenTVChannelEmotes(bool manualRefresh, bool backgroundRefresh)
{
    if (!Settings::instance().enableSevenTVChannelEmotes)
    {
        ++this->seventvSnapshotRequest_;
        this->seventvSnapshotLoaded_ = false;
        this->seventvEmotes_.set(EMPTY_EMOTE_MAP);
        return;
    }
    if (this->roomId().isEmpty())
        return;

    this->seventvSnapshotAttempt_.start();
    const auto request = ++this->seventvSnapshotRequest_;
    const auto revision = this->seventvLiveRevision_;
    const auto room = this->roomId();
    auto current = [weak = this->weakFromThis(), room, request, revision] {
        auto self = weak.lock();
        return self && self->roomId() == room && self->seventvSnapshotRequest_ == request &&
               self->seventvLiveRevision_ == revision && getSettings()->enableSevenTVChannelEmotes;
    };
    if (!this->seventvSnapshotLoaded_ && !backgroundRefresh)
    {
        auto cacheCurrent = [weak = this->weakFromThis(), current] {
            auto self = weak.lock();
            return self && !self->seventvSnapshotLoaded_ && current();
        };
        readProviderEmotesCacheAsync(room, "seventv", [weak = this->weakFromThis(), room, cacheCurrent](const auto &doc) {
            if (!cacheCurrent()) return;
            const auto json = doc.object();
            const QJsonValue rows = json["emote_set"].toObject()["emotes"];
            if (!rows.isArray()) return;
            const auto info = SeventvEmotes::twitchChannelInfo(json, room);
            seventv::detail::buildEmoteSnapshot(rows.toArray(), SeventvEmoteSetKind::Channel, cacheCurrent,
                [weak, info](auto &&map) {
                    if (auto self = weak.lock())
                    {
                        self->setSeventvEmotes(std::make_shared<const EmoteMap>(std::move(map)));
                        self->seventvUserTwitchConnectionIndex_ = info.twitchConnectionIndex;
                        self->updateSeventvData(info.userID, info.emoteSetID);
                        self->seventvSnapshotLoaded_ = true;
                    }
                });
        });
    }
    const bool cacheHit = this->seventvSnapshotLoaded_;

    SeventvEmotes::loadChannelEmotes(
        this->weak_from_this(), this->roomId(),
        [weak = this->weakFromThis(), request, revision, backgroundRefresh](auto &&emoteMap,
                                      const auto &channelInfo) {
            if (auto shared = weak.lock())
            {
                if (shared->seventvSnapshotRequest_ != request ||
                    shared->seventvLiveRevision_ != revision ||
                    !getSettings()->enableSevenTVChannelEmotes)
                    return;
                const auto previous = shared->seventvEmotes();
                const bool announce = backgroundRefresh && shared->seventvSnapshotLoaded_ &&
                    shared->seventvEmoteSetID() == channelInfo.emoteSetID;
                shared->setSeventvEmotes(
                    std::make_shared<const EmoteMap>(std::move(emoteMap)));
                shared->updateSeventvData(channelInfo.userID,
                                          channelInfo.emoteSetID);
                shared->seventvUserTwitchConnectionIndex_ =
                    channelInfo.twitchConnectionIndex;
                shared->seventvSnapshotLoaded_ = true;
                if (announce)
                {
                    const auto current = shared->seventvEmotes();
                    const auto [added, removed] = seventv::detail::diffEmotes(*previous, *current);
                    // A REST snapshot has no dependable actor information.
                    // Report the actual differences, without inventing a nickname.
                    if (added.size() + removed.size() <= 12)
                    {
                        for (const auto &emote : removed)
                            shared->addOrReplaceLiveUpdatesAddRemove(false,"7TV",{},LiveUpdateEmote{emote});
                        for (const auto &emote : added)
                        {
                            shared->addOrReplaceLiveUpdatesAddRemove(true,"7TV",{},LiveUpdateEmote{emote});
                        }
                    }
                    else
                        shared->addSystemMessage(uiText("7TV channel emotes synchronized."));
                }
            }
        },
        manualRefresh, cacheHit, backgroundRefresh, std::move(current));
}

void TwitchChannel::setBttvEmotes(std::shared_ptr<const EmoteMap> &&map)
{
    this->bttvEmotes_.set(std::move(map));
}

void TwitchChannel::setFfzEmotes(std::shared_ptr<const EmoteMap> &&map)
{
    this->ffzEmotes_.set(std::move(map));
}

void TwitchChannel::setSeventvEmotes(std::shared_ptr<const EmoteMap> &&map)
{
    this->seventvEmotes_.set(std::move(map));
    const auto installed = this->seventvEmotes();
    if (installed && !installed->empty())
        repairRecentSevenTVCodes(*this, *installed, 90000);
}

void TwitchChannel::addQueuedRedemption(const QString &rewardId,
                                        const QString &originalContent,
                                        Communi::IrcMessage *message)
{
    this->waitingRedemptions_.push_back({
        rewardId,
        originalContent,
        {message->clone(), {}},
    });
}

void TwitchChannel::addChannelPointReward(const ChannelPointReward &reward)
{
    assertInGuiThread();

    if (!reward.redemptionKey.isEmpty() &&
        !this->markChannelPointRedemptionSeen(u"pubsub:" %
                                              reward.redemptionKey))
    {
        return;
    }

    if (!reward.isUserInputRequired)
    {
        this->addMessage(MessageBuilder::makeChannelPointRewardMessage(
                             reward, this->isMod(), this->isBroadcaster()),
                         MessageContext::Original);
        return;
    }

    bool result = false;
    {
        auto channelPointRewards = this->channelPointRewards_.access();
        result = channelPointRewards->try_emplace(reward.id, reward).second;
    }
    if (result)
    {
        const auto &channelName = this->getName();
        qCDebug(chatterinoTwitch)
            << "[TwitchChannel" << channelName
            << "] Channel point reward added:" << reward.id << ","
            << reward.title << "," << reward.isUserInputRequired;

        auto *server = getApp()->getTwitch();
        auto it = std::remove_if(
            this->waitingRedemptions_.begin(), this->waitingRedemptions_.end(),
            [&](const QueuedRedemption &msg) {
                if (reward.id == msg.rewardID)
                {
                    VectorMessageSink sink(
                        MessageSinkTrait::AddMentionsToGlobalChannel);
                    IrcMessageHandler::addMessage(msg.message.get(), sink, this,
                                                  msg.originalContent, *server,
                                                  AddMessageArgs{});
                    if (sink.messages().empty())
                    {
                        return true;
                    }
                    MessagePtr next = sink.messages().back();
                    auto prev = this->findMessageByID(next->id);
                    if (!prev)
                    {
                        // message gone
                        this->addMessage(next, MessageContext::Repost);
                        return true;
                    }
                    this->replaceMessage(prev, next);
                    return true;
                }
                return false;
            });
        this->waitingRedemptions_.erase(it, this->waitingRedemptions_.end());
    }
}

bool TwitchChannel::markChannelPointRedemptionSeen(const QString &key)
{
    assertInGuiThread();

    if (key.isEmpty())
    {
        return true;
    }

    auto &recent = this->recentChannelPointRedemptions_;
    if (std::find(recent.begin(), recent.end(), key) != recent.end())
    {
        return false;
    }

    recent.push_back(key);
    return true;
}

void TwitchChannel::addKnownChannelPointReward(const ChannelPointReward &reward)
{
    assert(getApp()->isTest());

    auto channelPointRewards = this->channelPointRewards_.access();
    channelPointRewards->try_emplace(reward.id, reward);
}

bool TwitchChannel::isChannelPointRewardKnown(const QString &rewardId)
{
    const auto &pointRewards = this->channelPointRewards_.accessConst();
    const auto &it = pointRewards->find(rewardId);
    return it != pointRewards->end();
}

std::optional<ChannelPointReward> TwitchChannel::channelPointReward(
    const QString &rewardId) const
{
    auto rewards = this->channelPointRewards_.accessConst();
    auto it = rewards->find(rewardId);

    if (it == rewards->end())
    {
        return std::nullopt;
    }
    return it->second;
}

void TwitchChannel::updateStreamStatus(
    const std::optional<HelixStream> &helixStream, bool isInitialUpdate)
{
    if (helixStream)
    {
        auto stream = *helixStream;
        if (!stream.userName.isEmpty())
        {
            this->updateDisplayName(stream.userName);
        }
        {
            auto status = this->streamStatus_.access();
            status->streamId = stream.id;
            status->viewerCount = stream.viewerCount;
            status->gameId = stream.gameId;
            status->game = stream.gameName;
            status->title = stream.title;
            QDateTime since =
                QDateTime::fromString(stream.startedAt, Qt::ISODate);
            auto diff = since.secsTo(QDateTime::currentDateTime());
            status->uptime = QString::number(diff / 3600) + "h " +
                             QString::number(diff % 3600 / 60) + "m";
            status->uptimeSeconds = diff;
            status->startedAt = since;

            status->rerun = false;
            status->streamType = stream.type;
            for (const auto &tag : stream.tags)
            {
                if (QString::compare(tag, "Rerun", Qt::CaseInsensitive) == 0)
                {
                    status->rerun = true;
                    status->streamType = "rerun";
                    break;
                }
            }
        }
        if (this->setLive(true))
        {
            this->onLiveStatusChanged(true, isInitialUpdate);
        }
        if (!stream.id.isEmpty())
            localchatmute::store().observeStream(this->roomId(), stream.id, isInitialUpdate);
        categorytracker::observe(this->roomId(), stream.id, stream.gameId, stream.gameName,
                                 QDateTime::fromString(stream.startedAt, Qt::ISODate));
        ChannelStats::observeStreamStatus(*this);
        if (auto *moderator = ModeratorAutoReplies::existing()) moderator->observeStream(*this);
        this->streamStatusChanged.invoke();
    }
    else
    {
        const bool changed = this->setLive(false);
        localchatmute::store().observeStream(this->roomId(), {}, isInitialUpdate);
        if (changed)
        {
            this->onLiveStatusChanged(false, isInitialUpdate);
        }
        const bool statsChanged = ChannelStats::observeStreamStatus(*this);
        if (changed || statsChanged)
        {
            this->streamStatusChanged.invoke();
        }
    }
}

void TwitchChannel::onLiveStatusChanged(bool isLive, bool isInitialUpdate)
{
    if (!isLive && this->activeRaid_.accessConst()->has_value())
    {
        this->clearActiveRaid();
    }

    // Similar code exists in NotificationController::updateFakeChannel.
    // Since we're a TwitchChannel, we also send a message here.
    const HelixMinimalUser channel{
        .id = this->roomId(),
        .login = this->getName(),
        .displayName = this->nameOptions.actualDisplayName,
    };
    if (isLive)
    {
        qCDebug(chatterinoTwitch).nospace().noquote()
            << "[TwitchChannel " << this->getName() << "] Online";

        QString streamId;
        QString title;
        {
            const auto streamStatus = this->accessStreamStatus();
            streamId = streamStatus->streamId;
            title = streamStatus->title;
        }
        getApp()->getNotifications()->notifyTwitchChannelLive({
            .channelId = this->roomId(),
            .streamId = streamId,
            .channelName = this->getName(),
            .displayName = channel.displayName,
            .title = title,
            .isInitialUpdate = isInitialUpdate,
        });

        // Channel live message
        this->addMessage(
            MessageBuilder::makeLiveMessage(
                channel, title,
                {MessageFlag::System, MessageFlag::DoNotTriggerNotification}),
            MessageContext::Original);
    }
    else
    {
        qCDebug(chatterinoTwitch).nospace().noquote()
            << "[TwitchChannel " << this->getName() << "] Offline";

        // Channel offline message
        this->addMessage(MessageBuilder::makeOfflineSystemMessage(channel),
                         MessageContext::Original);

        getApp()->getNotifications()->notifyTwitchChannelOffline(
            this->roomId());
    }
};

void TwitchChannel::updateStreamTitle(const QString &title)
{
    {
        auto status = this->streamStatus_.access();
        if (status->title == title)
        {
            // Title has not changed
            return;
        }
        status->title = title;
    }
    this->streamStatusChanged.invoke();
}

void TwitchChannel::updateStreamGame(const QString &gameName,
                                     const QString &gameId)
{
    QString streamId;
    QDateTime streamStart;
    {
        auto status = this->streamStatus_.access();
        if (status->game == gameName && status->gameId == gameId)
        {
            return;
        }
        status->game = gameName;
        status->gameId = gameId;
        if (status->live)
        {
            streamId = status->streamId;
            streamStart = status->startedAt;
        }
    }
    if (!streamId.isEmpty())
    {
        categorytracker::observe(this->roomId(), streamId, gameId, gameName, streamStart);
        ChannelStats::observeStreamStatus(*this);
    }
    if (auto *moderator = ModeratorAutoReplies::existing()) moderator->observeStream(*this);
    this->streamStatusChanged.invoke();
}

void TwitchChannel::updateDisplayName(const QString &displayName)
{
    if (displayName == this->nameOptions.actualDisplayName)
    {
        // Display name has not changed
        return;
    }

    // Display name has changed

    this->nameOptions.actualDisplayName = displayName;

    if (QString::compare(displayName, this->getName(), Qt::CaseInsensitive) ==
        0)
    {
        // Display name is only a case variation of the login name
        this->setDisplayName(displayName);

        this->setLocalizedName(displayName);
    }
    else
    {
        // Display name contains Chinese, Japanese, or Korean characters
        this->setDisplayName(this->getName());

        this->setLocalizedName(
            QString("%1(%2)").arg(this->getName()).arg(displayName));
    }

    this->addRecentChatter(this->getDisplayName());

    this->displayNameChanged.invoke();
}

void TwitchChannel::showLoginMessage()
{
    const auto linkColor = MessageColor(MessageColor::Link);
    const auto accountsLink = Link(Link::OpenAccountsPage, QString());
    const auto currentUser = getApp()->getAccounts()->twitch.getCurrent();
    const auto expirationText =
        QStringLiteral("You need to log in to send messages. You can link your "
                       "Twitch account");
    const auto loginPromptText = QStringLiteral("in the settings.");

    auto builder = MessageBuilder();
    builder.message().flags.set(MessageFlag::System);
    builder.message().flags.set(MessageFlag::DoNotTriggerNotification);

    builder.emplace<TimestampElement>();
    builder.emplace<TextElement>(expirationText, MessageElementFlag::Text,
                                 MessageColor::System);
    builder
        .emplace<TextElement>(loginPromptText, MessageElementFlag::Text,
                              linkColor)
        ->setLink(accountsLink);

    this->addMessage(builder.release(), MessageContext::Original);
}

void TwitchChannel::showAnonymousReadOnlyMessage()
{
    this->addSystemMessage(uiText("Anonymous channels are read only."));
}

void TwitchChannel::roomIdChanged()
{
    if (getApp()->isTest())
    {
        return;
    }
    const auto roomId = this->roomId();
    // The broadcaster does not have to speak in chat before their name has
    // cosmetic metadata. Resolve the already-known Twitch identity at join.
    getApp()->getSeventvPaints()->noteTwitchChatter(this->getName(), roomId);
    this->refreshPubSub();
    this->refreshBadges();
    this->refreshCheerEmotes();
    this->refreshTwitchChannelEmotes(false);
    this->joinBttvChannel();
    this->listenSevenTVCosmetics();
    getApp()->getTwitchLiveController()->add(this->sharedFromThis());

    this->refreshFFZChannelEmotes(false);
    this->refreshBTTVChannelEmotes(false);
    this->refreshSevenTVChannelEmotes(false);
    this->refreshPinnedMessage();
    this->checkOwnBan();
}

void TwitchChannel::checkOwnBan()
{
    if (this->isAnonymous() || !getSettings()->readChatWhileBanned ||
        this->roomId().isEmpty())
    {
        return;
    }
    auto current = getApp()->getAccounts()->twitch.getCurrent();
    if (!current || current->isAnon())
    {
        return;
    }
    // Only the account's own web login may ask about itself.
    const auto token = MoltorinoAuth::resolveCurrentUserToken();
    if (!token.hasToken() || token.userId != current->getUserId())
    {
        return;
    }
    TwitchGql::getChatBanStatus(
        this->roomId(), current->getUserId(), token.token,
        [weak = this->weakFromThis(), userId = current->getUserId()](
            bool banned) {
            auto self = weak.lock();
            if (self && banned)
            {
                self->setOwnBanned(userId);
            }
        },
        [name = this->getName()](const QString &error) {
            qCDebug(chatterinoTwitch)
                << "Own ban check failed in" << name << error;
        });
}

QString TwitchChannel::prepareMessage(const QString &message,
                                      int duplicateNonce) const
{
    auto *app = getApp();
    QString parsedMessage =
        app->getEmotes()->getEmojis()->replaceShortCodes(message);

    parsedMessage = parsedMessage.simplified();

    if (parsedMessage.isEmpty())
    {
        return "";
    }

    if (duplicateNonce > 0)
    {
        parsedMessage.append(duplicateBypassSuffix(duplicateNonce));
    }
    else if (!this->hasHighRateLimit())
    {
        if (getSettings()->allowDuplicateMessages)
        {
            if (parsedMessage == this->lastSentMessage_)
            {
                auto spaceIndex = parsedMessage.indexOf(' ');
                // If the message starts with either '/' or '.' Twitch will treat it as a command, omitting
                // first space and only rest of the arguments treated as actual message content
                // In cases when user sends a message like ". .a b" first character and first space are omitted as well
                bool ignoreFirstSpace =
                    parsedMessage.at(0) == '/' || parsedMessage.at(0) == '.';
                if (ignoreFirstSpace)
                {
                    spaceIndex = parsedMessage.indexOf(' ', spaceIndex + 1);
                }

                if (spaceIndex == -1)
                {
                    // no spaces found, fall back to old magic character
                    parsedMessage.append(MAGIC_MESSAGE_SUFFIX);
                }
                else
                {
                    // replace the space we found in spaceIndex with two spaces
                    parsedMessage.replace(spaceIndex, 1, "  ");
                }
            }
        }
    }

    return parsedMessage;
}

bool TwitchChannel::sendMessageViaIrc(const QString &message,
                                      int duplicateNonce)
{
    if (this->isAnonymous())
    {
        if (!message.isEmpty())
        {
            this->showAnonymousReadOnlyMessage();
        }

        return false;
    }

    auto *app = getApp();
    if (!app->getAccounts()->twitch.isLoggedIn())
    {
        if (!message.isEmpty())
        {
            this->showLoginMessage();
        }

        return false;
    }

    QString parsedMessage = this->prepareMessage(message, duplicateNonce);
    if (duplicateNonce > 0)
        parsedMessage = automationorigin::mark(std::move(parsedMessage));
    if (parsedMessage.isEmpty())
    {
        return false;
    }

    // /spam intentionally runs faster than Chatterino's normal client-side
    // send limiter. Twitch can still reject or rate-limit these server-side.
    app->getTwitch()->sendMessage(this->getName(), parsedMessage);
    if (duplicateNonce > 0)
        automationorigin::echoes().sent(this->roomId(),
            app->getAccounts()->twitch.getCurrent()->getUserId(), {}, parsedMessage);
    this->updateBttvActivity();
    this->updateSevenTVActivity();
    this->lastSentMessage_ = parsedMessage;
    return true;
}

bool TwitchChannel::sendSpamMessageViaHelix(
    const QString &message, int duplicateNonce,
    std::function<void(bool sent, QString error)> callback)
{
    if (this->isAnonymous())
    {
        if (!message.isEmpty())
        {
            this->showAnonymousReadOnlyMessage();
        }

        return false;
    }

    auto *app = getApp();
    if (!app->getAccounts()->twitch.isLoggedIn())
    {
        if (!message.isEmpty())
        {
            this->showLoginMessage();
        }

        return false;
    }

    const auto broadcasterID = this->roomId();
    if (broadcasterID.isEmpty())
    {
        this->addSystemMessage(
            "Sending messages in this channel isn't possible.");
        return false;
    }

    QString parsedMessage = this->prepareMessage(message, duplicateNonce);
    if (duplicateNonce > 0)
        parsedMessage = automationorigin::mark(std::move(parsedMessage));
    if (parsedMessage.isEmpty())
    {
        return false;
    }

    if (duplicateNonce > 0)
        automationorigin::echoes().sent(broadcasterID,
            app->getAccounts()->twitch.getCurrent()->getUserId(), {}, parsedMessage);
    auto sharedCallback =
        std::make_shared<std::function<void(bool sent, QString error)>>(
            std::move(callback));

    getHelix()->sendChatMessage(
        {
            .broadcasterID = broadcasterID,
            .senderID = app->getAccounts()->twitch.getCurrent()->getUserId(),
            .message = parsedMessage,
        },
        [weak = weakOf<Channel>(this), parsedMessage,
         sharedCallback](const auto &res) {
            auto channel =
                std::dynamic_pointer_cast<TwitchChannel>(weak.lock());
            if (!channel)
            {
                return;
            }

            if (!res.isSent)
            {
                const auto error =
                    res.dropReason
                        ? res.dropReason->message
                        : QStringLiteral("Your message was not sent.");
                if (isWarningAcknowledgeNotice(error))
                {
                    channel->handleChatWarningNotice();
                }
                if (*sharedCallback)
                {
                    (*sharedCallback)(false, error);
                }
                return;
            }

            channel->updateBttvActivity();
            channel->updateSevenTVActivity();
            channel->lastSentMessage_ = parsedMessage;

            if (*sharedCallback)
            {
                (*sharedCallback)(true, {});
            }
        },
        [weak = weakOf<Channel>(this), sharedCallback](auto error,
                                                       auto message) {
            auto channel =
                std::dynamic_pointer_cast<TwitchChannel>(weak.lock());
            if (!channel)
            {
                return;
            }

            if (*sharedCallback)
            {
                auto errorText = helixSendMessageErrorText(error, message);
                if (isWarningAcknowledgeNotice(message))
                {
                    channel->handleChatWarningNotice();
                }
                (*sharedCallback)(false, errorText);
            }
        });

    return true;
}

void TwitchChannel::sendMessage(const QString &message)
{
    this->trySendMessage(message);
}

bool TwitchChannel::trySendMessage(const QString &message)
{
    if (this->isAnonymous())
    {
        if (!message.isEmpty())
        {
            this->showAnonymousReadOnlyMessage();
        }

        return false;
    }

    auto *app = getApp();
    if (!app->getAccounts()->twitch.isLoggedIn())
    {
        if (!message.isEmpty())
        {
            this->showLoginMessage();
        }

        return false;
    }

    qCDebug(chatterinoTwitch)
        << "[TwitchChannel" << this->getName() << "] Send message:" << message;

    // Do last message processing
    QString parsedMessage = this->prepareMessage(message);
    if (parsedMessage.isEmpty())
    {
        return false;
    }

    if (getSettings()->shouldSendHelixChat() && isUnknownCommand(parsedMessage))
    {
        this->addSystemMessage(QString("%1 is not a known command.")
                                   .arg(parsedMessage.split(' ').first()));
        return false;
    }

    bool messageSent = false;
    this->sendMessageSignal.invoke(parsedMessage, messageSent);
    this->updateBttvActivity();
    this->updateSevenTVActivity();
    if (messageSent)
    {
        qCDebug(chatterinoTwitch) << "sent";
        this->lastSentMessage_ = parsedMessage;
    }
    return messageSent;
}

bool TwitchChannel::sendReply(const QString &message, const QString &replyId)
{
    if (this->isAnonymous())
    {
        if (!message.isEmpty())
        {
            this->showAnonymousReadOnlyMessage();
        }

        return false;
    }

    auto *app = getApp();
    if (!app->getAccounts()->twitch.isLoggedIn())
    {
        if (!message.isEmpty())
        {
            this->showLoginMessage();
        }

        return false;
    }

    qCDebug(chatterinoTwitch) << "[TwitchChannel" << this->getName()
                              << "] Send reply message:" << message;

    // Do last message processing
    QString parsedMessage = this->prepareMessage(message);
    if (parsedMessage.isEmpty())
    {
        return false;
    }

    if (getSettings()->shouldSendHelixChat() && isUnknownCommand(parsedMessage))
    {
        this->addSystemMessage(QString("%1 is not a known command.")
                                   .arg(parsedMessage.split(' ').first()));
        return false;
    }

    bool messageSent = false;
    this->sendReplySignal.invoke(parsedMessage, replyId, messageSent);
    if (messageSent)
    {
        qCDebug(chatterinoTwitch) << "sent";
        this->lastSentMessage_ = parsedMessage;
    }
    return messageSent;
}

bool TwitchChannel::isMod() const
{
    return this->mod_;
}

bool TwitchChannel::isLeadMod() const
{
    return this->leadMod_;
}

bool TwitchChannel::isVip() const
{
    return this->vip_;
}

bool TwitchChannel::isStaff() const
{
    return this->staff_;
}

bool TwitchChannel::isFollowing() const
{
    return this->following_;
}

bool TwitchChannel::isFollowingStatusKnown() const
{
    return this->followingStatusKnown_;
}

void TwitchChannel::setFollowingStatus(bool following,
                                       std::optional<QDateTime> followedAt)
{
    const bool changed = this->followingStatusKnown_ != true ||
                         this->following_ != following ||
                         this->followedAt_ != followedAt;

    this->following_ = following;
    this->followingStatusKnown_ = true;
    this->followedAt_ = std::move(followedAt);
    auto account = getApp()->getAccounts()->twitch.getCurrent();
    if (account && !account->isAnon())
    {
        this->followingStatusUserId_ = account->getUserId();
    }

    if (changed)
    {
        this->followingStatusChanged.invoke();
    }
}

void TwitchChannel::refreshFollowingStatus(bool force)
{
    if (getApp()->isTest())
    {
        return;
    }

    const auto roomId = this->roomId();
    auto account = getApp()->getAccounts()->twitch.getCurrent();
    const auto userId =
        account && !account->isAnon() ? account->getUserId() : QString();

    auto clearUnknown = [this] {
        const bool changed = this->followingStatusKnown_ || this->following_;
        this->following_ = false;
        this->followingStatusKnown_ = false;
        this->followedAt_.reset();
        this->followingStatusUserId_.clear();
        if (changed)
        {
            this->followingStatusChanged.invoke();
        }
    };

    if (roomId.isEmpty() || userId.isEmpty())
    {
        clearUnknown();
        return;
    }

    if (userId == roomId)
    {
        this->followingStatusUserId_ = userId;
        this->setFollowingStatus(false);
        return;
    }

    if (!force && this->followingStatusKnown_ &&
        this->followingStatusUserId_ == userId)
    {
        return;
    }

    const auto now = QDateTime::currentDateTimeUtc();
    if (!force && this->lastFollowingStatusRefreshAt_.isValid() &&
        this->lastFollowingStatusRefreshAt_.msecsTo(now) <
            FOLLOWING_STATUS_RETRY_INTERVAL_MS)
    {
        return;
    }

    if (this->followingStatusFetchInFlight_.exchange(true))
    {
        return;
    }

    this->lastFollowingStatusRefreshAt_ = now;
    const auto requestUserId = userId;
    const auto requestRoomId = roomId;
    const auto weak = this->weak_from_this();

    getHelix()->getFollowedChannel(
        requestUserId, requestRoomId, &this->lifetimeGuard_,
        [weak, requestUserId, requestRoomId](const auto &chan) {
            auto shared = std::dynamic_pointer_cast<TwitchChannel>(weak.lock());
            if (!shared)
            {
                return;
            }

            shared->followingStatusFetchInFlight_.store(false);

            auto current = getApp()->getAccounts()->twitch.getCurrent();
            const auto currentUserId = current && !current->isAnon()
                                           ? current->getUserId()
                                           : QString();
            if (currentUserId != requestUserId ||
                shared->roomId() != requestRoomId)
            {
                shared->refreshFollowingStatus(true);
                return;
            }

            shared->followingStatusUserId_ = requestUserId;
            shared->setFollowingStatus(
                chan.has_value(),
                chan ? std::optional<QDateTime>(chan->followedAt)
                     : std::nullopt);
        },
        [weak](const auto &error) {
            auto shared = std::dynamic_pointer_cast<TwitchChannel>(weak.lock());
            if (!shared)
            {
                return;
            }

            shared->followingStatusFetchInFlight_.store(false);
            qCDebug(chatterinoTwitch)
                << "Failed to refresh following status for" << shared->getName()
                << ':' << error;
        });
}

void TwitchChannel::setMod(bool value)
{
    if (this->mod_ != value)
    {
        this->mod_ = value;

        this->userStateChanged.invoke();

        if (value)
        {
            // Gained mod privileges - fetch the current pin
            this->refreshPinnedMessage();
            this->restoreModerationLiftHistory();
        }
    }
}

void TwitchChannel::setLeadMod(bool value, bool known)
{
    if (this->leadMod_ != value || this->leadModStatusKnown_ != known)
    {
        const bool changedValue = this->leadMod_ != value;
        const bool wasKnown = this->leadModStatusKnown_;

        this->leadMod_ = value;
        this->leadModStatusKnown_ = known;
        if (known)
        {
            this->leadModLookupAttempted_ = true;
        }
        else if (changedValue || wasKnown)
        {
            this->leadModLookupAttempted_ = false;
        }

        if (changedValue)
        {
            this->userStateChanged.invoke();
        }
    }
}

void TwitchChannel::refreshLeadModStatus(bool force)
{
    const bool needsLeadModForUsercardActions =
        getSettings()->hideModActionsOnModUsercards &&
        getSettings()->showModActionsOnModUsercardsAsLeadMod;
    if (!getSettings()->showLeadModRoleButtons &&
        !needsLeadModForUsercardActions)
    {
        return;
    }

    if (this->leadModStatusKnown_ && !force)
    {
        return;
    }

    if (this->isBroadcaster())
    {
        this->setLeadMod(false, true);
        return;
    }

    if (this->getName().isEmpty())
    {
        return;
    }

    auto auth = MoltorinoAuth::resolveCurrentUserToken();
    if (!auth.hasToken())
    {
        this->setLeadMod(false, true);
        return;
    }
    const auto requestToken = auth.token;

    if (this->leadModLookupAttempted_ && !force)
    {
        return;
    }

    const auto now = QDateTime::currentDateTimeUtc();
    if (!force && this->lastLeadModRefreshAt_.isValid() &&
        this->lastLeadModRefreshAt_.msecsTo(now) < LEAD_MOD_RETRY_INTERVAL_MS)
    {
        return;
    }

    if (this->leadModFetchInFlight_.exchange(true))
    {
        return;
    }
    this->leadModLookupAttempted_ = true;
    this->lastLeadModRefreshAt_ = now;

    const auto weak = this->weak_from_this();
    TwitchGql::getChannelSelfData(
        this->getName(), requestToken,
        [weak, requestToken](GqlChannelSelfData data) {
            runInGuiThread([weak, requestToken, data] {
                auto shared = weak.lock();
                if (!shared)
                {
                    return;
                }

                auto *channel = dynamic_cast<TwitchChannel *>(shared.get());
                if (!channel)
                {
                    return;
                }

                channel->leadModFetchInFlight_.store(false);

                const auto currentAuth =
                    MoltorinoAuth::resolveCurrentUserToken();
                if (!currentAuth.hasToken() ||
                    currentAuth.token != requestToken)
                {
                    channel->setLeadMod(false, false);
                    channel->leadModLookupAttempted_ = false;
                    channel->refreshLeadModStatus(true);
                    return;
                }

                channel->setLeadMod(data.isLeadModerator, true);
            });
        },
        [weak](const QString &error) {
            runInGuiThread([weak, error] {
                auto shared = weak.lock();
                if (!shared)
                {
                    return;
                }

                auto *channel = dynamic_cast<TwitchChannel *>(shared.get());
                if (!channel)
                {
                    return;
                }

                channel->leadModFetchInFlight_.store(false);
                channel->leadModLookupAttempted_ = false;
                qCDebug(chatterinoTwitch)
                    << "[LeadMod] Failed to refresh lead mod status for"
                    << channel->getName() << ':' << error;
            });
        });
}

void TwitchChannel::setVIP(bool value)
{
    if (this->vip_ != value)
    {
        this->vip_ = value;

        this->userStateChanged.invoke();
    }
}

void TwitchChannel::setStaff(bool value)
{
    if (this->staff_ != value)
    {
        this->staff_ = value;

        this->userStateChanged.invoke();
    }
}

bool TwitchChannel::isBroadcaster() const
{
    auto *app = getApp();

    return this->getName() ==
           app->getAccounts()->twitch.getCurrent()->getUserName();
}

bool TwitchChannel::hasHighRateLimit() const
{
    return this->isMod() || this->isBroadcaster() || this->isVip();
}

bool TwitchChannel::canReconnect() const
{
    return true;
}

void TwitchChannel::reconnect()
{
    if (this->isAnonymous())
    {
        getApp()->getTwitch()->reconnectAnonymousChannels();
        return;
    }

    getApp()->getTwitch()->connect();
}

QString TwitchChannel::getCurrentStreamID() const
{
    auto streamStatus = this->accessStreamStatus();
    if (streamStatus->live)
    {
        return streamStatus->streamId;
    }

    return {};
}

QString TwitchChannel::roomId() const
{
    return *this->roomID_.access();
}

void TwitchChannel::setRoomId(const QString &id)
{
    if (*this->roomID_.accessConst() != id)
    {
        if (!this->roomId().isEmpty())
        {
            // Only a change between two identities invalidates existing art.
            this->badgeSets_.access()->clear();
        }
        *this->roomID_.access() = id;
        // This is intended for tests and benchmarks. See comment in constructor.
        if (!getApp()->isTest())
        {
            this->roomIdChanged();
            this->loadRecentMessages();
        }
        this->disconnected_ = false;
        this->lastConnectedAt_ = std::chrono::system_clock::now();
        this->roomIdAssigned.invoke();
    }
}

SharedAccessGuard<const TwitchChannel::RoomModes>
    TwitchChannel::accessRoomModes() const
{
    return this->roomModes.accessConst();
}

void TwitchChannel::setRoomModes(const RoomModes &newRoomModes)
{
    this->roomModes = newRoomModes;

    // Clear send wait timer when slow mode is disabled
    if (newRoomModes.slowMode == 0)
    {
        this->setSendWait(newRoomModes.slowMode);
    }

    this->roomModesChanged.invoke();
}

SharedAccessGuard<const std::optional<TwitchChannel::PinnedMessage>>
    TwitchChannel::accessPinnedMessage() const
{
    return this->currentPin_.accessConst();
}

void TwitchChannel::setPinnedMessage(std::optional<PinnedMessage> pin)
{
    {
        auto locked = this->currentPin_.access();
        if (!locked->has_value() && !pin.has_value())
        {
            return;
        }
        *locked = std::move(pin);
    }
    this->pinnedMessageChanged.invoke();
}

void TwitchChannel::refreshPinnedMessage()
{
    if (!getSettings()->enablePinnedMessages || this->roomId().isEmpty())
    {
        return;
    }
    auto account = getApp()->getAccounts()->twitch.getCurrent();
    const auto weak = this->weak_from_this();
    TwitchGql::getCurrentPin(
        this->roomId(), account,
        [weak](std::optional<PinnedMessage> pin) {
            auto shared = std::dynamic_pointer_cast<TwitchChannel>(weak.lock());
            if (!shared)
            {
                return;
            }
            if (pin)
            {
                qCDebug(chatterinoTwitch)
                    << "Found pinned message for" << shared->getName() << ":"
                    << pin->text;
            }
            else
            {
                qCDebug(chatterinoTwitch)
                    << "No pinned message for" << shared->getName();
            }
            shared->pinnedMessageRefreshFailures_ = 0;
            shared->setPinnedMessage(std::move(pin));
        },
        [weak](const QString &error) {
            auto shared = std::dynamic_pointer_cast<TwitchChannel>(weak.lock());
            if (!shared)
            {
                return;
            }
            qCDebug(chatterinoTwitch) << "Failed to fetch pinned message for"
                                      << shared->getName() << ":" << error;
            const auto failureCount =
                shared->pinnedMessageRefreshFailures_.fetch_add(1);
            if (failureCount >= 2)
            {
                return;
            }

            const auto delayMs = failureCount == 0 ? 1500 : 5000;
            QTimer::singleShot(delayMs, [weak] {
                if (isAppAboutToQuit())
                {
                    return;
                }

                auto retry =
                    std::dynamic_pointer_cast<TwitchChannel>(weak.lock());
                if (retry)
                {
                    retry->refreshPinnedMessage();
                }
            });
        });
}

void TwitchChannel::pinMessage(const QString &messageId, int durationSeconds)
{
    QString authError;
    auto auth = MoltorinoAuth::resolveModerationToken(
        this->roomId(), this->getName(), &authError);
    if (!auth.hasToken())
    {
        this->addSystemMessage(authError);
        return;
    }

    const auto weak = this->weak_from_this();
    TwitchGql::pinMessage(
        this->roomId(), messageId, durationSeconds, auth.token, []() {},
        [weak](const QString &error) {
            auto shared = std::dynamic_pointer_cast<TwitchChannel>(weak.lock());
            if (!shared)
            {
                return;
            }
            shared->addSystemMessage(
                uiText("Failed to pin message: %1").arg(
                    uiText(normalizeMoltorinoAuthError("pinning messages", error))));
        });
}

void TwitchChannel::unpinMessage()
{
    QString authError;
    auto auth = MoltorinoAuth::resolveModerationToken(
        this->roomId(), this->getName(), &authError);
    if (!auth.hasToken())
    {
        this->addSystemMessage(authError);
        return;
    }

    auto pinGuard = this->accessPinnedMessage();
    if (!pinGuard->has_value())
    {
        this->addSystemMessage(uiText("No message is currently pinned to unpin."));
        return;
    }
    QString pinId = (*pinGuard)->pinId;

    const auto weak = this->weak_from_this();
    TwitchGql::unpinMessage(
        pinId, auth.token, []() {},
        [weak](const QString &error) {
            auto shared = std::dynamic_pointer_cast<TwitchChannel>(weak.lock());
            if (!shared)
            {
                return;
            }
            shared->addSystemMessage(
                uiText("Failed to unpin message: %1").arg(
                    uiText(normalizeMoltorinoAuthError("unpinning messages", error))));
        });
}

void TwitchChannel::keepPinned()
{
    QString authError;
    auto auth = MoltorinoAuth::resolveModerationToken(
        this->roomId(), this->getName(), &authError);
    if (!auth.hasToken())
    {
        this->addSystemMessage(authError);
        return;
    }

    auto pinGuard = this->accessPinnedMessage();
    if (!pinGuard->has_value())
    {
        return;
    }
    QString pinId = (*pinGuard)->pinId;

    const auto weak = this->weak_from_this();
    TwitchGql::updatePinnedMessage(
        pinId, std::nullopt, auth.token, []() {},
        [weak](const QString &error) {
            auto shared = std::dynamic_pointer_cast<TwitchChannel>(weak.lock());
            if (!shared)
            {
                return;
            }
            shared->addSystemMessage(
                uiText("Failed to keep message pinned: %1").arg(
                    uiText(normalizeMoltorinoAuthError("changing pin duration", error))));
        });
}

bool TwitchChannel::isLive() const
{
    return this->streamStatus_.accessConst()->live;
}

bool TwitchChannel::isRerun() const
{
    return this->streamStatus_.accessConst()->rerun;
}

SharedAccessGuard<const TwitchChannel::StreamStatus>
    TwitchChannel::accessStreamStatus() const
{
    return this->streamStatus_.accessConst();
}

std::optional<EmotePtr> TwitchChannel::twitchEmote(EmoteNameView name) const
{
    auto emotes = this->localTwitchEmotes();
    auto it = emotes->find(name);

    if (it == emotes->end())
    {
        return getApp()->getAccounts()->twitch.getCurrent()->twitchEmote(name);
    }
    return it->second;
}

std::optional<EmotePtr> TwitchChannel::bttvEmote(EmoteNameView name) const
{
    auto emotes = this->bttvEmotes_.get();
    auto it = emotes->find(name);

    if (it == emotes->end())
    {
        return std::nullopt;
    }
    return it->second;
}

std::optional<EmotePtr> TwitchChannel::ffzEmote(EmoteNameView name) const
{
    auto emotes = this->ffzEmotes_.get();
    auto it = emotes->find(name);

    if (it == emotes->end())
    {
        return std::nullopt;
    }
    return it->second;
}

std::optional<EmotePtr> TwitchChannel::seventvEmote(EmoteNameView name) const
{
    auto emotes = this->seventvEmotes_.get();
    auto it = emotes->find(name);

    if (it == emotes->end())
    {
        return std::nullopt;
    }
    return it->second;
}

std::shared_ptr<const EmoteMap> TwitchChannel::localTwitchEmotes() const
{
    return this->localTwitchEmotes_.get();
}

std::shared_ptr<const EmoteMap> TwitchChannel::bttvEmotes() const
{
    return this->bttvEmotes_.get();
}

std::shared_ptr<const EmoteMap> TwitchChannel::ffzEmotes() const
{
    return this->ffzEmotes_.get();
}

std::shared_ptr<const EmoteMap> TwitchChannel::seventvEmotes() const
{
    return this->seventvEmotes_.get();
}

const QString &TwitchChannel::seventvUserID() const
{
    return this->seventvUserID_;
}
const QString &TwitchChannel::seventvEmoteSetID() const
{
    return this->seventvEmoteSetID_;
}

void TwitchChannel::joinBttvChannel() const
{
    if (getApp()->getBttvLiveUpdates())
    {
        const auto currentAccount =
            getApp()->getAccounts()->twitch.getCurrent();
        QString userID;
        if (currentAccount && !currentAccount->isAnon())
        {
            userID = currentAccount->getUserId();
        }
        getApp()->getBttvLiveUpdates()->joinChannel(this->roomId(), userID);
    }
}

void TwitchChannel::addBttvEmote(
    const BttvLiveUpdateEmoteUpdateAddMessage &message)
{
    auto emote = BttvEmotes::addEmote(this->getDisplayName(), this->bttvEmotes_,
                                      message);

    this->addOrReplaceLiveUpdatesAddRemove(true, "BTTV", QString() /*actor*/,
                                           LiveUpdateEmote{emote});
}

void TwitchChannel::updateBttvEmote(
    const BttvLiveUpdateEmoteUpdateAddMessage &message)
{
    auto updated = BttvEmotes::updateEmote(this->getDisplayName(),
                                           this->bttvEmotes_, message);
    if (!updated)
    {
        return;
    }

    const auto [oldEmote, newEmote] = *updated;
    if (oldEmote->name == newEmote->name)
    {
        return;  // only the creator changed
    }

    auto builder = MessageBuilder(liveUpdatesUpdateEmoteMessage, "BTTV",
                                  QString() /* actor */, newEmote->name.string,
                                  oldEmote->name.string, newEmote);
    this->addMessage(builder.release(), MessageContext::Original);
}

void TwitchChannel::removeBttvEmote(
    const BttvLiveUpdateEmoteRemoveMessage &message)
{
    auto removed = BttvEmotes::removeEmote(this->bttvEmotes_, message);
    if (!removed)
    {
        return;
    }

    this->addOrReplaceLiveUpdatesAddRemove(false, "BTTV", QString() /*actor*/,
                                           LiveUpdateEmote{*removed});
}

void TwitchChannel::addSeventvEmote(
    const seventv::eventapi::EmoteAddDispatch &dispatch)
{
    if (!getSettings()->enableSevenTVChannelEmotes) return;
    ++this->seventvLiveRevision_;
    const auto previous = this->seventvEmotes();
    const auto existing = previous->find(EmoteName{dispatch.emoteJson["name"].toString()});
    if (existing != previous->end() && existing->second->id.string == dispatch.emoteID)
        return;
    auto emote = SeventvEmotes::addEmote(this->seventvEmotes_, dispatch);
    if (!emote)
    {
        this->requestSevenTVSnapshot();
        return;
    }

    if (*emote)
    {
        EmoteMap changed;
        changed.emplace((*emote)->name, *emote);
        repairRecentSevenTVCodes(*this, changed, 20000);
    }
    this->addOrReplaceLiveUpdatesAddRemove(true, "7TV", dispatch.actorName,
                                           LiveUpdateEmote{*emote});
}

void TwitchChannel::updateSeventvEmote(
    const seventv::eventapi::EmoteUpdateDispatch &dispatch)
{
    if (!getSettings()->enableSevenTVChannelEmotes) return;
    ++this->seventvLiveRevision_;
    const auto current = this->seventvEmotes();
    const auto existing = current->find(EmoteName{dispatch.emoteName});
    if (existing != current->end() && existing->second->id.string == dispatch.emoteID &&
        dispatch.oldEmoteName != dispatch.emoteName)
        return;
    auto updated = SeventvEmotes::updateEmote(this->seventvEmotes_, dispatch);
    if (!updated)
    {
        this->requestSevenTVSnapshot();
        return;
    }

    if (*updated)
    {
        EmoteMap changed;
        changed.emplace((*updated)->name, *updated);
        repairRecentSevenTVCodes(*this, changed, 20000);
    }
    auto builder = MessageBuilder(liveUpdatesUpdateEmoteMessage, "7TV",
                                  dispatch.actorName, (*updated)->name.string,
                                  dispatch.oldEmoteName, *updated);
    this->addMessage(builder.release(), MessageContext::Original);
}

void TwitchChannel::removeSeventvEmote(
    const seventv::eventapi::EmoteRemoveDispatch &dispatch)
{
    if (!getSettings()->enableSevenTVChannelEmotes) return;
    ++this->seventvLiveRevision_;
    auto removed = SeventvEmotes::removeEmote(this->seventvEmotes_, dispatch);
    if (!removed)
    {
        return;
    }

    this->addOrReplaceLiveUpdatesAddRemove(false, "7TV", dispatch.actorName,
                                           LiveUpdateEmote{*removed});
}

void TwitchChannel::updateSeventvUser(
    const seventv::eventapi::UserConnectionUpdateDispatch &dispatch)
{
    if (!getSettings()->enableSevenTVChannelEmotes) return;
    if (dispatch.connectionIndex != this->seventvUserTwitchConnectionIndex_)
    {
        // A different connection was updated
        return;
    }

    ++this->seventvLiveRevision_;
    const auto revision = this->seventvLiveRevision_;
    this->updateSeventvData(this->seventvUserID_, dispatch.emoteSetID);
    this->seventvSnapshotAttempt_.invalidate();
    SeventvEmotes::getEmoteSet(
        dispatch.emoteSetID,
        [weak = this->weakFromThis(), dispatch, revision](auto &&emotes,
                                                const auto &name) {
            postToThread([weak, dispatch, map = std::make_shared<EmoteMap>(std::move(emotes)), name, revision]() {
                if (auto shared = weak.lock())
                {
                    if (shared->seventvLiveRevision_ != revision ||
                        shared->seventvEmoteSetID() != dispatch.emoteSetID ||
                        !getSettings()->enableSevenTVChannelEmotes) return;
                    shared->seventvEmotes_.set(
                        map);
                    shared->seventvSnapshotLoaded_ = true;
                    shared->seventvSnapshotAttempt_.start();
                    auto builder =
                        MessageBuilder(liveUpdatesUpdateEmoteSetMessage, "7TV",
                                       dispatch.actorName, name);
                    shared->addMessage(builder.release(),
                                       MessageContext::Original);
                }
            });
        },
        [weak = this->weakFromThis(), dispatch, revision](const auto &reason) {
            postToThread([weak, reason, dispatch, revision]() {
                if (auto shared = weak.lock())
                {
                    if (shared->seventvLiveRevision_ != revision ||
                        shared->seventvEmoteSetID() != dispatch.emoteSetID ||
                        !getSettings()->enableSevenTVChannelEmotes) return;
                    // Retain the last usable set until the automatic snapshot succeeds.
                    shared->seventvSnapshotAttempt_.invalidate();
                    shared->addSystemMessage(
                        QString("Failed updating 7TV emote set (%1).")
                            .arg(reason));
                }
            });
        });
}

void TwitchChannel::updateSeventvData(const QString &newUserID,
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
    // Registry iteration may hold the channel mutex. Queue this operation
    // instead of synchronously reentering dropSeventvChannel from it.
    QMetaObject::invokeMethod(QCoreApplication::instance(),
        [weak = this->weakFromThis(), oldUserID, oldEmoteSetID]() {
        if (isAppAboutToQuit()) return;
        if (getApp()->getSeventvEventAPI())
        {
            if (const auto shared = weak.lock())
                getApp()->getSeventvEventAPI()->subscribeUser(
                    shared->seventvUserID_, shared->seventvEmoteSetID_);

            if (oldUserID || oldEmoteSetID)
            {
                getApp()->getTwitch()->dropSeventvChannel(
                    oldUserID.value_or(QString()),
                    oldEmoteSetID.value_or(QString()));
            }
        }
    }, Qt::QueuedConnection);
}

void TwitchChannel::addOrReplaceLiveUpdatesAddRemove(bool isEmoteAdd,
                                                     const QString &platform,
                                                     const QString &actor,
                                                     const QString &emoteName,
                                                     const QDateTime &now)
{
    LiveUpdateEmote emote;
    emote.name = emoteName;
    this->addOrReplaceLiveUpdatesAddRemove(isEmoteAdd, platform, actor, emote,
                                           now);
}

void TwitchChannel::addOrReplaceLiveUpdatesAddRemove(
    bool isEmoteAdd, const QString &platform, const QString &actor,
    const LiveUpdateEmote &emote, const QDateTime &now)
{
    if (this->tryReplaceLastLiveUpdateAddOrRemove(
            isEmoteAdd ? MessageFlag::LiveUpdatesAdd
                       : MessageFlag::LiveUpdatesRemove,
            platform, actor, emote, now))
    {
        return;
    }

    this->lastLiveUpdateEmotes_ = {emote};

    MessagePtr msg;
    if (isEmoteAdd)
    {
        msg = MessageBuilder(liveUpdatesAddEmoteMessage, platform, actor,
                             this->lastLiveUpdateEmotes_, now)
                  .release();
    }
    else
    {
        msg = MessageBuilder(liveUpdatesRemoveEmoteMessage, platform, actor,
                             this->lastLiveUpdateEmotes_, now)
                  .release();
    }
    this->lastLiveUpdateEmotePlatform_ = platform;
    this->lastLiveUpdateMessage_ = msg;
    this->lastLiveUpdateEmoteActor_ = actor;
    this->addMessage(msg, MessageContext::Original);
}

bool TwitchChannel::tryReplaceLastLiveUpdateAddOrRemove(
    MessageFlag op, const QString &platform, const QString &actor,
    const LiveUpdateEmote &emote, const QDateTime &now)
{
    if (this->lastLiveUpdateEmotePlatform_ != platform)
    {
        return false;
    }
    auto last = this->lastLiveUpdateMessage_.lock();
    if (!last || !last->flags.has(op) ||
        last->serverReceivedTime < now.addSecs(-5) || last->loginName != actor)
    {
        return false;
    }
    // Update the message
    this->lastLiveUpdateEmotes_.push_back(emote);

    auto makeReplacement = [&](MessageFlag op) -> MessageBuilder {
        if (op == MessageFlag::LiveUpdatesAdd)
        {
            return {
                liveUpdatesAddEmoteMessage,  platform, last->loginName,
                this->lastLiveUpdateEmotes_, now,
            };
        }

        // op == RemoveEmoteMessage
        return {
            liveUpdatesRemoveEmoteMessage, platform, last->loginName,
            this->lastLiveUpdateEmotes_,   now,
        };
    };

    auto replacement = makeReplacement(op);

    replacement->flags = last->flags;

    auto msg = replacement.release();
    this->lastLiveUpdateMessage_ = msg;
    this->replaceMessage(last, msg);

    return true;
}

void TwitchChannel::messageRemovedFromStart(const MessagePtr &msg)
{
    if (msg->id == this->shownChatWarningMessageId_)
    {
        this->shownChatWarningMessageId_.clear();
    }

    if (msg->replyThread)
    {
        if (msg->replyThread->liveCount(msg) == 0)
        {
            this->threads_.erase(msg->replyThread->rootId());
        }
    }
}

const QString &TwitchChannel::subscriptionUrl()
{
    return this->subscriptionUrl_;
}

const QString &TwitchChannel::channelUrl()
{
    return this->channelUrl_;
}

const QString &TwitchChannel::popoutPlayerUrl()
{
    return this->popoutPlayerUrl_;
}

int TwitchChannel::chatterCount() const
{
    return this->chatterCount_;
}

bool TwitchChannel::setLive(bool newLiveStatus)
{
    auto guard = this->streamStatus_.access();
    if (guard->live == newLiveStatus)
    {
        return false;
    }
    guard->live = newLiveStatus;
    if (!newLiveStatus)
    {
        // A rerun is just a fancy livestream
        guard->rerun = false;
    }

    return true;
}

void TwitchChannel::markConnected()
{
    if (this->lastConnectedAt_.has_value() && !this->disconnected_)
    {
        this->lastConnectedAt_ = std::chrono::system_clock::now();
    }
}

void TwitchChannel::markDisconnected()
{
    if (this->roomId().isEmpty())
    {
        // we were never joined in the first place
        return;
    }

    invalidateAutoModerationTimeouts(*this);
    liveRestriction::disconnectRoom(this->roomId());
    this->leadModLookupAttempted_ = false;
    this->lastLeadModRefreshAt_ = QDateTime();
    this->setLeadMod(false, false);
    this->disconnected_ = true;
}

void TwitchChannel::loadRecentMessages()
{
    if (!getSettings()->loadTwitchMessageHistoryOnConnect)
    {
        return;
    }

    if (this->loadingRecentMessages_.test_and_set())
    {
        return;  // already loading
    }

    auto weak = this->weakFromThis();
    std::function<void()> retryOnAccess;
#ifdef NOCTIS_PUBLIC_RELAY
    // Only failed startup loads that began without a session need a listener.
    // Retry the original interval, not a second page at the later approval time.
    if (!getApp()->isTest() && !noctis::publicServerCredential())
    {
        const auto account = getApp()->getAccounts()->twitch.getCurrent();
        const auto user = account && !account->isAnon() ? account->getUserId() : QString{};
        retryOnAccess = [weak, user, room = this->roomId(),
                         before = std::chrono::system_clock::now()] {
            auto channel = weak.lock();
            if (!channel || room.isEmpty() || channel->roomId() != room || isAppAboutToQuit())
                return;
            auto &guard = channel->lifetimeGuard_;
            const auto key = QStringLiteral("startup-history-retry");
            if (auto *old = guard.findChild<QObject *>(key, Qt::FindDirectChildrenOnly))
            {
                old->setObjectName(QString{});
                old->deleteLater();
            }
            auto *pending = new QObject(&guard);
            pending->setObjectName(key);
            auto retry = [weak, user, room, before, pending] {
                if (pending->objectName().isEmpty())
                    return;
                pending->setObjectName(QString{});
                pending->deleteLater();
                auto current = weak.lock();
                if (!current || isAppAboutToQuit() || room != current->roomId() ||
                    !getSettings()->loadTwitchMessageHistoryOnConnect ||
                    !noctis::publicServerCredential())
                    return;
                const auto activeAccount = getApp()->getAccounts()->twitch.getCurrent();
                if (!user.isEmpty() && (!activeAccount || activeAccount->getUserId() != user))
                    return;
                current->loadRecentMessagesReconnect({std::nullopt, before});
            };
            if (noctis::publicServerCredential())
                QTimer::singleShot(0, pending, std::move(retry));
            else
                noctis::watchPublicServerConnected(pending, std::move(retry));
        };
    }
#endif
    recentmessages::load(
        this->getName(), weak,
        [weak](const auto &receivedMessages, bool fallback, bool finished) {
            assert(!isAppAboutToQuit());
            auto tc = weak.lock();
            if (!tc)
            {
                return;
            }

            const auto page = fallback ? tc->filterHistoryPage(receivedMessages)
                                       : Channel::HistoryPage{};
            const auto &messages = fallback ? page.unseen : receivedMessages;
            if (page.hasChat)
            {
                tc->fillInMissingMessages(messages);
                for (const auto &message : messages)
                    tc->noteChatter(*message);
            }
            else
            {
                tc->addMessagesAtStart(messages);
            }
            std::vector<MessagePtr> msgs;
            for (const auto &msg : messages)
            {
                const auto highlighted =
                    msg->flags.has(MessageFlag::Highlighted);
                const auto showInMentions =
                    msg->flags.has(MessageFlag::ShowInMentions);
                if (highlighted && showInMentions && !localchatmute::hides(*tc, *msg))
                {
                    msgs.push_back(msg);
                }
            }

            getApp()->getTwitch()->getMentionsChannel()->fillInMissingMessages(
                msgs);
            tc->noteLoadedHistoryForBadges(messages);
            if (finished)
                tc->finishRecentMessages();
        },
        [weak]() {
            auto shared = weak.lock();
            if (!shared)
            {
                return;
            }

            shared->finishRecentMessages();
        },
        getSettings()->twitchMessageHistoryLimit.getValue(), std::nullopt,
        std::nullopt, false, std::move(retryOnAccess));
}

void TwitchChannel::finishRecentMessages()
{
    this->loadingRecentMessages_.clear();
    this->restoreModerationLiftHistory();
    if (auto pending = std::exchange(this->pendingReconnectHistory_, {});
        pending && !isAppAboutToQuit())
    {
        this->loadRecentMessagesReconnect(*pending);
    }
}

std::vector<QJsonObject> TwitchChannel::readModerationHistory() const
{
    if (getApp()->isTest() || isAppAboutToQuit() ||
        !getSettings()->loadTwitchMessageHistoryOnConnect || !this->hasModRights())
        return {};
    const auto account = getApp()->getAccounts()->twitch.getCurrent();
    if (!account || account->isAnon())
        return {};
    const auto name = eventsub::liftHistory::fileName(account->getUserId(), this->roomId());
    if (name.isEmpty())
        return {};
    return eventsub::liftHistory::read(getApp()->getPaths().cacheFilePath(name),
                                      QDateTime::currentDateTimeUtc());
}

std::vector<MessagePtr> TwitchChannel::cachedModerationHistoryForUser(const QString &targetId)
{
    if (targetId.isEmpty())
        return {};
    auto rows = this->readModerationHistory();
    std::erase_if(rows, [&](const auto &row) {
        const auto source = row.value("source").toString();
        return row.value("targetId").toString() != targetId ||
               (!source.isEmpty() && source.compare(this->getName(), Qt::CaseInsensitive) != 0);
    });
    std::vector<MessagePtr> messages;
    if (!rows.empty())
    {
        auto snapshot = this->getModerationSnapshot();
        std::erase_if(snapshot, [&](const auto &message) {
            return message->timeoutUserID != targetId;
        });
        for (const auto &record : eventsub::liftHistory::missingRecords(rows, snapshot))
            messages.push_back(this->buildCachedModerationMessage(record));
    }
    return messages;
}

void TwitchChannel::restoreModerationLiftHistory()
{
    if (getApp()->isTest() || isAppAboutToQuit() || this->loadingRecentMessages_.test() ||
        !getSettings()->loadTwitchMessageHistoryOnConnect || !this->hasModRights())
        return;
    auto rows = this->readModerationHistory();
    this->enrichModerationHistoryActors(rows);
    if (!rows.empty())
    {
        const auto snapshot = this->getMessageSnapshot();
        eventsub::liftHistory::keepWithinBufferedChat(rows, snapshot, this->getName(),
                                                       this->historyDisconnects_);
        std::vector<MessagePtr> messages;
        for (const auto &record : eventsub::liftHistory::missingRecords(rows, snapshot))
            messages.push_back(this->buildCachedModerationMessage(record));
        this->fillInMissingMessages(messages);
    }
    this->recoverModerationHistoryActors();
}

MessagePtr TwitchChannel::buildCachedModerationMessage(const QJsonObject &record)
{
    const auto kind = record.value("kind").toString();
    const auto id = record.value("id").toString();
    const bool lift = kind == u"unban" || kind == u"untimeout";
    eventsub::EventSubMessageBuilder builder(this, eventsub::liftHistory::time(record).toLocalTime());
    builder->flags.set(MessageFlag::ModerationAction, MessageFlag::RecentMessage);
    builder->flags.set(lift ? MessageFlag::Untimeout : MessageFlag::Timeout);
    if (lift)
    {
        builder->channelNotice = kind == u"unban" ? Message::ChannelNotice::ModerationUnban
                                                 : Message::ChannelNotice::ModerationUntimeout;
    }
    else
    {
        builder->channelNotice = eventsub::liftHistory::punishmentNotice(record);
    }
    builder->id = id;
    builder->loginName = record.value("actor").toString();
    builder->timeoutUser = record.value("target").toString();
    builder->timeoutUserID = record.value("targetId").toString();
    QString text;
    const auto appendUser = [&](const QString &login, const QString &displayName, bool trailing) {
        auto *el = builder.emplace<MentionElement>(displayName.isEmpty() ? login : displayName,
            login, MessageColor::System, this->getUserColor(login));
        el->setTrailingSpace(trailing);
        text += login;
        if (trailing)
            text += u' ';
    };
    if (!builder->loginName.isEmpty())
    {
        appendUser(builder->loginName, record.value("actorName").toString(), true);
    }
    const auto action = kind == u"ban" ? "banned" :
        kind == u"timeout" ? "timed out" : kind == u"unban" ? "unbanned" : "untimedout";
    builder.emplaceSystemTextAndUpdate(uiText(action), text);
    const auto source = record.value("source").toString();
    const int seconds = kind == u"timeout" ? record.value("duration").toInt() : 0;
    appendUser(builder->timeoutUser, record.value("targetName").toString(),
               seconds > 0 || !source.isEmpty());
    if (seconds > 0)
    {
        builder.emplaceSystemTextAndUpdate(uiText("for"), text);
        builder.emplaceSystemTextAndUpdate(formatUiTime(seconds), text)
            ->setTrailingSpace(!source.isEmpty());
    }
    if (!source.isEmpty())
    {
        builder.emplaceSystemTextAndUpdate(uiText("in"), text);
        appendUser(source, record.value("sourceName").toString(), false);
        builder->flags.set(MessageFlag::SharedMessage);
        builder->channelName = source;
    }
    builder.setMessageAndSearchText(text);
    return builder.release();
}

void TwitchChannel::enrichModerationHistoryActors(const std::vector<QJsonObject> &rows,
                                                  const QString &cachePath)
{
    if (rows.empty() || !this->hasModRights())
        return;
    const auto snapshot = this->getModerationSnapshot();
    QHash<QString, std::vector<MessagePtr>> pending;
    for (const auto &message : snapshot)
    {
        if (message->flags.has(MessageFlag::RecentMessage) &&
            !eventsub::liftHistory::missingKind(*message).isEmpty())
            pending[message->timeoutUserID].push_back(message);
    }
    QHash<QString, std::vector<QJsonObject>> byTarget;
    for (const auto &row : rows)
    {
        const auto target = row.value("targetId").toString();
        if (pending.contains(target))
            byTarget[target].push_back(row);
    }
    for (auto it = pending.cbegin(); it != pending.cend(); ++it)
    {
        const auto records = byTarget.constFind(it.key());
        if (records == byTarget.cend())
            continue;
        for (const auto &message : it.value())
        {
            const auto *match = eventsub::liftHistory::uniqueMatch(*message, *records);
            if (!match || std::ranges::count_if(it.value(), [&](const auto &other) {
                              return eventsub::liftHistory::matches(*other, *match);
                          }) != 1)
                continue;
            if (auto enriched = eventsub::liftHistory::withActor(*message, *match))
            {
                this->replaceMessage(message, enriched);
                if (!cachePath.isEmpty())
                    eventsub::liftHistory::append(cachePath, *match, QDateTime::currentDateTimeUtc());
            }
        }
    }
}

void TwitchChannel::recoverModerationHistoryActors()
{
    // Only ask Twitch for the missing attribution of actual loaded IRC
    // notices. A bounded read, with the CURRENT moderator's credentials.
    const auto account = getApp()->getAccounts()->twitch.getCurrent();
    const auto room = this->roomId();
    if (!account || account->isAnon() || account->getOAuthToken().isEmpty() ||
        room.isEmpty() || !this->hasModRights())
        return;
    const auto scope = account->getUserId() + u'/' + room;
    const auto now = QDateTime::currentDateTimeUtc();
    if (this->moderationActorRecoveryScope_ == scope &&
        this->moderationActorRecoveryAt_.secsTo(now) < 60)
        return;
    QDateTime earliest;
    const auto cutoff = now.addDays(-30);
    for (const auto &message : this->getModerationSnapshot())
    {
        if (message->flags.has(MessageFlag::RecentMessage) &&
            message->serverReceivedTime >= cutoff &&
            !eventsub::liftHistory::missingKind(*message).isEmpty() &&
            (!earliest.isValid() || message->serverReceivedTime < earliest))
            earliest = message->serverReceivedTime;
    }
    if (!earliest.isValid())
        return;
    this->moderationActorRecoveryScope_ = scope;
    this->moderationActorRecoveryAt_ = now;
    const auto accountId = account->getUserId();
    const auto saved = MoltorinoAuth::resolveSelectedUserToken();
    const auto auth = saved.userId == accountId && saved.hasToken()
                          ? saved.token : account->getOAuthToken();
    auto weak = this->weakFromThis();
    const auto allowed = [weak, accountId, room]() {
        if (isAppAboutToQuit())
            return false;
        const auto channel = weak.lock();
        const auto current = getApp()->getAccounts()->twitch.getCurrent();
        return channel && current && !current->isAnon() &&
               current->getUserId() == accountId && channel->roomId() == room &&
               channel->hasModRights();
    };
    auto rows = std::make_shared<std::vector<QJsonObject>>();
    auto seen = std::make_shared<QSet<QString>>();
    using Fetch = std::function<void(QString, int)>;
    auto fetch = std::make_shared<Fetch>();
    const std::weak_ptr<Fetch> weakFetch(fetch);
    *fetch = [weak, weakFetch, allowed, rows, seen, earliest, accountId, room, auth]
        (QString cursor, int pages) {
        if (!allowed())
            return;
        auto next = weakFetch.lock();
        if (!next)
            return;
        TwitchGql::getModerationActionLogs(room, cursor, auth,
            [weak, next, allowed, rows, seen, earliest, accountId, room, cursor, pages](GqlModerationActionLogPage page) {
                if (!allowed())
                    return;
                QDateTime oldest;
                for (const auto &action : page.actions)
                {
                    if (action.createdAt.isValid() && (!oldest.isValid() || action.createdAt < oldest))
                        oldest = action.createdAt;
                    if ((action.kind != GqlModerationActionKind::Ban && action.kind != GqlModerationActionKind::Timeout) ||
                        action.id.isEmpty() || !action.createdAt.isValid() || action.moderatorLogin.isEmpty() ||
                        action.targetId.isEmpty() || action.targetLogin.isEmpty() || seen->contains(action.id))
                        continue;
                    seen->insert(action.id);
                    rows->push_back(QJsonObject{{"id", QStringLiteral("twitch-modlog:") + action.id},
                        {"time", action.createdAt.toUTC().toString(Qt::ISODateWithMs)},
                        {"kind", action.kind == GqlModerationActionKind::Ban ? QStringLiteral("ban") : QStringLiteral("timeout")},
                        {"actor", action.moderatorLogin}, {"actorName", action.moderatorDisplayName},
                        {"targetId", action.targetId}, {"target", action.targetLogin}});
                }
                if (pages > 1 && page.hasNextPage && !page.nextCursor.isEmpty() &&
                    page.nextCursor != cursor && (!oldest.isValid() || oldest >= earliest.addMSecs(-2500)))
                {
                    QTimer::singleShot(150, [next, cursor = page.nextCursor, pages] { (*next)(cursor, pages - 1); });
                    return;
                }
                // No attribution at a truncated lower boundary: a following
                // page could contain another matching action.
                if (page.hasNextPage)
                {
                    if (!oldest.isValid())
                        return;
                    std::erase_if(*rows, [&](const auto &row) { return eventsub::liftHistory::time(row) <= oldest.addMSecs(5000); });
                }
                if (const auto channel = weak.lock())
                {
                    const auto path = getApp()->getPaths().cacheFilePath(eventsub::liftHistory::fileName(accountId, room));
                    channel->enrichModerationHistoryActors(*rows, path);
                }
            }, [](const QString &) {});
    };
    (*fetch)({}, 4);
}

void TwitchChannel::loadRecentMessagesReconnect(HistoryRange range)
{
    if (!getSettings()->loadTwitchMessageHistoryOnConnect)
    {
        return;
    }

    if (this->loadingRecentMessages_.test_and_set())
    {
        // A rejoin can arrive while startup or a previous outage is still
        // fetching. Keep the union before the next heartbeat moves the cursor.
        if (this->pendingReconnectHistory_)
        {
            range.after = std::min(range.after, this->pendingReconnectHistory_->after);
            range.before = std::max(range.before, this->pendingReconnectHistory_->before);
        }
        this->pendingReconnectHistory_ = range;
        return;
    }

    auto weak = this->weakFromThis();
    recentmessages::load(
        this->getName(), weak,
        [weak](const auto &receivedMessages, bool fallback, bool finished) {
            auto shared = weak.lock();
            if (!shared)
            {
                return;
            }

            const auto unseen = fallback
                                    ? shared->filterHistoryPage(receivedMessages).unseen
                                    : std::vector<MessagePtr>{};
            const auto &messages = fallback ? unseen : receivedMessages;
            shared->fillInMissingMessages(messages);
            if (fallback)
            {
                for (const auto &message : messages)
                    shared->noteChatter(*message);
            }
            shared->noteLoadedHistoryForBadges(messages);
            if (finished)
                shared->finishRecentMessages();
        },
        [weak]() {
            auto shared = weak.lock();
            if (!shared)
            {
                return;
            }

            shared->finishRecentMessages();
        },
        getSettings()->twitchMessageHistoryLimit.getValue(), range.after,
        range.before, true);
}

namespace {

void queueGlobalBadgeRefresh(bool all, QSet<QString> userIds)
{
    if (isAppAboutToQuit() || !QCoreApplication::instance() ||
        (!all && userIds.isEmpty()))
    {
        return;
    }
    {
        std::lock_guard lock(globalBadgeRefreshMutex);
        globalBadgeRefreshAll |= all;
        if (globalBadgeRefreshAll)
        {
            globalBadgeRefreshUsers.clear();
        }
        else
        {
            globalBadgeRefreshUsers.unite(userIds);
        }
        if (std::exchange(globalBadgeRefreshQueued, true))
        {
            return;
        }
    }

    QTimer::singleShot(250, QCoreApplication::instance(), [] {
        QSet<QString> users;
        {
            std::lock_guard lock(globalBadgeRefreshMutex);
            globalBadgeRefreshQueued = false;
            if (!std::exchange(globalBadgeRefreshAll, false))
            {
                users.swap(globalBadgeRefreshUsers);
            }
            else
            {
                globalBadgeRefreshUsers.clear();
            }
        }
        auto *app = tryGetApp();
        if (!app || app->isTest() || isAppAboutToQuit())
        {
            return;
        }
        // The history loader registers both ordinary and anonymous channels.
        for (auto it = historyBadgeChannels.begin();
             it != historyBadgeChannels.end();)
        {
            if (auto channel = it.value().lock())
            {
                channel->scheduleHistoryBadgeRefresh(users);
                ++it;
            }
            else
            {
                it = historyBadgeChannels.erase(it);
            }
        }
    });
}

}  // namespace

void notifyGlobalChatBadgesChanged()
{
    queueGlobalBadgeRefresh(true, {});
}

void notifyChatBadgesChangedForUsers(QSet<QString> userIds)
{
    queueGlobalBadgeRefresh(false, std::move(userIds));
}

void TwitchChannel::noteLoadedHistoryForBadges(
    const std::vector<MessagePtr> &messages)
{
    QSet<QString> users;
    for (const auto &message : messages)
    {
        if (message->flags.has(MessageFlag::RecentMessage) &&
            !message->userID.isEmpty() &&
            !message->flags.has(MessageFlag::System))
        {
            users.insert(message->userID);
        }
    }
    if (!users.isEmpty())
    {
        historyBadgeChannels.insert(this, this->weakFromThis());
        this->historyBadgeUserIds_.unite(users);
        if (this->historyBadgeRefreshStarted_ &&
            this->historyBadgeRefreshUsers_.isEmpty())
        {
            this->historyBadgeRefreshAuthors_.unite(users);
        }
        this->scheduleHistoryBadgeRefresh(users);
    }
}

void TwitchChannel::scheduleHistoryBadgeRefresh(const QSet<QString> &userIds)
{
    assertInGuiThread();
    if (isAppAboutToQuit() ||
        (this->historyBadgeUserIds_.isEmpty() && !this->historyBadgeProviderForTesting))
    {
        return;
    }
    if (userIds.isEmpty())
    {
        this->historyBadgeRefreshAllPending_ = true;
        this->historyBadgeRefreshUsersPending_.clear();
    }
    else if (!this->historyBadgeRefreshAllPending_)
    {
        auto relevant = userIds;
        if (!this->historyBadgeProviderForTesting)
        {
            relevant.intersect(this->historyBadgeUserIds_);
        }
        if (relevant.isEmpty())
        {
            return;
        }
        this->historyBadgeRefreshUsersPending_.unite(relevant);
    }
    if (this->historyBadgeRefreshQueued_)
    {
        return;
    }

    this->historyBadgeRefreshQueued_ = true;
    historyBadgeRefreshQueue.push_back(this->weakFromThis());
    if (!historyBadgeRefreshTimerActive)
    {
        historyBadgeRefreshTimerActive = true;
        QTimer::singleShot(1, QCoreApplication::instance(),
                           &TwitchChannel::processQueuedHistoryBadgeRefreshes);
    }
}

void TwitchChannel::processQueuedHistoryBadgeRefreshes()
{
    assertInGuiThread();
    if (isAppAboutToQuit())
    {
        historyBadgeRefreshQueue.clear();
        historyBadgeRefreshTimerActive = false;
        return;
    }
    if (!historyBadgeRefreshQueue.empty())
    {
        auto channel = historyBadgeRefreshQueue.front().lock();
        historyBadgeRefreshQueue.pop_front();
        if (channel && channel->refreshHistoryBadgeBatch())
        {
            historyBadgeRefreshQueue.push_back(channel);
        }
    }
    if (!historyBadgeRefreshQueue.empty())
    {
        QTimer::singleShot(1, QCoreApplication::instance(),
                           &TwitchChannel::processQueuedHistoryBadgeRefreshes);
    }
    else
    {
        historyBadgeRefreshTimerActive = false;
    }
}

bool TwitchChannel::refreshHistoryBadgeBatch()
{
    QElapsedTimer budget;
    budget.start();
    if (!this->historyBadgeRefreshStarted_)
    {
        this->historyBadgeRefreshStarted_ = true;
        this->historyBadgeRefreshUsers_.clear();
        if (!std::exchange(this->historyBadgeRefreshAllPending_, false))
        {
            this->historyBadgeRefreshUsers_.swap(
                this->historyBadgeRefreshUsersPending_);
        }
        this->historyBadgeRefreshSnapshot_ =
            this->userMessageCandidates(this->historyBadgeRefreshUsers_);
    }
    auto &cursor = this->historyBadgeRefreshCursor_;
    auto &snapshot = this->historyBadgeRefreshSnapshot_;
    auto &cache = this->historyBadgeRefreshCache_;
    while (cursor < snapshot.size())
    {
        // Release each row as we go. Preserve its position in the channel,
        // which need not equal its position in a filtered snapshot.
        const auto [index, message] = std::move(snapshot[cursor++]);
        if (this->historyBadgeRefreshUsers_.isEmpty() &&
            !message->userID.isEmpty())
        {
            this->historyBadgeRefreshAuthors_.insert(message->userID);
        }
        if (!message->flags.hasAny(MessageFlag::System, MessageFlag::Whisper) &&
            !message->userID.isEmpty() &&
            (this->historyBadgeRefreshUsers_.isEmpty() ||
             this->historyBadgeRefreshUsers_.contains(message->userID)))
        {
            auto *badgeChannel = message->flags.has(MessageFlag::SharedMessage)
                                     ? nullptr : this;
            const auto key = badgeChannel ? message->userID
                                         : u"shared:"_s + message->userID;
            auto it = cache.find(key);
            if (it == cache.end())
            {
                MessagePtr external;
                if (this->historyBadgeProviderForTesting)
                {
                    external = this->historyBadgeProviderForTesting(message->userID, badgeChannel);
                }
                else
                {
                    MessageBuilder builder;
                    builder.appendGlobalBadges(message->userID, badgeChannel);
                    external = builder.release();
                }
                it = cache.insert(key, std::move(external));
            }
            if (auto corrected = MessageBuilder::refreshHistoryBadges(
                    *message, this, it.value()))
            {
                if (this->replaceMessage(index, message, corrected))
                {
                    if (message->replyThread)
                    {
                        message->replyThread->replaceReply(message, corrected);
                    }
                    if (message->flags.hasAll(MessageFlag::Highlighted, MessageFlag::ShowInMentions))
                    {
                        getApp()->getTwitch()->getMentionsChannel()->replaceMessage(
                            message, corrected);
                    }
                }
            }
        }
        // Keep the GUI responsive even with many channels and many old rows.
        if (budget.elapsed() >= 3)
        {
            break;
        }
    }
    if (cursor < snapshot.size())
    {
        return true;
    }
    // Clearing thousands of cached badge messages used to run outside
    // the frame budget. Drain them here, yielding just like the repair pass.
    auto it = cache.begin();
    while (it != cache.end())
    {
        it = cache.erase(it);
        if (budget.elapsed() >= 3)
        {
            return true;
        }
    }
    if (this->historyBadgeRefreshUsers_.isEmpty())
    {
        // The pass collected all authors, including live or backfilled rows
        // added while it yielded. No second full scan of chat is necessary.
        this->historyBadgeUserIds_.swap(this->historyBadgeRefreshAuthors_);
        this->historyBadgeRefreshAuthors_.clear();
    }
    snapshot.clear();
    cache.clear();
    cursor = 0;
    this->historyBadgeRefreshStarted_ = false;
    if (this->historyBadgeRefreshAllPending_ ||
        !this->historyBadgeRefreshUsersPending_.isEmpty())
    {
        return true;
    }
    this->historyBadgeRefreshQueued_ = false;
    return false;
}

void TwitchChannel::refreshPubSub()
{
    if (getApp()->isTest())
    {
        return;
    }

    auto resetEventSubHandles = [this] {
        this->eventSubChannelModerateHandle.reset();
        this->eventSubAutomodMessageHoldHandle.reset();
        this->eventSubAutomodMessageUpdateHandle.reset();
        this->eventSubSuspiciousUserMessageHandle.reset();
        this->eventSubSuspiciousUserUpdateHandle.reset();
        this->eventSubChannelChatUserMessageHoldHandle.reset();
        this->eventSubChannelChatUserMessageUpdateHandle.reset();
        this->eventSubChannelFollowHandle.reset();
    };

    if (this->isAnonymous())
    {
        resetEventSubHandles();
        return;
    }

    auto roomId = this->roomId();
    if (roomId.isEmpty())
    {
        return;
    }

    auto currentAccount = getApp()->getAccounts()->twitch.getCurrent();

    getApp()->getTwitchPubSub()->listenToChannelPointRewards(roomId);
    getApp()->getTwitchPubSub()->listenToPinnedChatUpdates(roomId);

    if (getSettings()->enablePinnedMessages)
    {
        getApp()->getTwitchPubSub()->listenToPinnedChatUpdates(roomId);
        this->refreshPinnedMessage();
    }

    if (getSettings()->enablePredictions)
    {
        getApp()->getTwitchPubSub()->listenToPredictions(roomId);
    }
    if (getSettings()->enablePolls)
    {
        getApp()->getTwitchPubSub()->listenToPolls(roomId);
    }
    if (getSettings()->showRaidStatusAboveInput || getSettings()->followRaids)
    {
        getApp()->getTwitchPubSub()->listenToRaids(roomId);
    }

    const auto currentUserId = currentAccount->getUserId();
    if (!currentAccount->isAnon() && !currentUserId.isEmpty())
    {
        auto auth = MoltorinoAuth::resolveCurrentUserToken();
        if (auth.hasToken())
        {
            this->setPredictionStakeAccount(auth.userId);
            const auto authUserId =
                auth.userId.isEmpty() ? currentUserId : auth.userId;
            getApp()->getTwitchPubSub()->forgetOtherUserAuthenticatedTopics(
                authUserId);
            getApp()->getTwitchPubSub()->listenToChatWarnings(authUserId,
                                                              auth.token);

            if (getSettings()->enablePredictions)
            {
                getApp()->getTwitchPubSub()->listenToUserPredictions(
                    authUserId, auth.token);
            }

            if (getSettings()->enableChannelPointsDisplay)
            {
                getApp()->getTwitchPubSub()->listenToUserChannelPoints(
                    authUserId, auth.token);
            }
        }
        else
        {
            this->setPredictionStakeAccount({});
            getApp()->getTwitchPubSub()->forgetOtherUserAuthenticatedTopics(
                QString());
        }
    }

    if (currentAccount->isAnon())
    {
        qCDebug(chatterinoTwitchEventSub)
            << "Current account is anon - drop all privileged eventsub handles"
            << this->roomId();
        getApp()->getTwitchPubSub()->forgetOtherUserAuthenticatedTopics(
            QString());
        resetEventSubHandles();
        return;
    }

    const auto &currentTwitchUserID = currentAccount->getUserId();

    if (getSettings()->showFollowEventsInChat && this->hasModRights())
    {
        MoltorinoAuthToken followAuth;
        if (this->isBroadcaster())
        {
            followAuth = MoltorinoAuth::resolveSavedBroadcasterToken(
                roomId, this->getName());
            if (!followAuth.hasToken())
            {
                followAuth = MoltorinoAuth::resolveCurrentUserToken();
            }
        }
        else
        {
            followAuth =
                MoltorinoAuth::resolveModerationToken(roomId, this->getName());
        }

        const auto moderatorUserId = followAuth.userId.isEmpty()
                                         ? currentTwitchUserID
                                         : followAuth.userId;

        if (followAuth.hasToken())
        {
            this->eventSubChannelFollowHandle =
                getApp()->getEventSub()->subscribe(
                    eventsub::SubscriptionRequest{
                        .subscriptionType = "channel.follow",
                        .subscriptionVersion = "2",
                        .ownerTwitchUserID = currentTwitchUserID,
                        .conditions =
                            {
                                {
                                    "broadcaster_user_id",
                                    roomId,
                                },
                                {
                                    "moderator_user_id",
                                    moderatorUserId,
                                },
                            },
                        .helixClientId = MoltorinoAuth::twitchTvClientId(),
                        .helixOAuthToken = followAuth.token,
                    });
        }
        else
        {
            this->eventSubChannelFollowHandle.reset();
        }
    }
    else
    {
        this->eventSubChannelFollowHandle.reset();
    }

    if (this->hasModRights())
    {
        qCDebug(chatterinoTwitchEventSub)
            << "Current account is mod - subscribe to privileged eventsub "
               "handles"
            << this->roomId();
        this->eventSubChannelModerateHandle =
            getApp()->getEventSub()->subscribe(eventsub::SubscriptionRequest{
                .subscriptionType = "channel.moderate",
                .subscriptionVersion = "2",
                .ownerTwitchUserID = currentTwitchUserID,
                .conditions =
                    {
                        {
                            "broadcaster_user_id",
                            roomId,
                        },
                        {
                            "moderator_user_id",
                            currentTwitchUserID,
                        },
                    },
            });
        this->eventSubAutomodMessageHoldHandle =
            getApp()->getEventSub()->subscribe(eventsub::SubscriptionRequest{
                .subscriptionType = "automod.message.hold",
                .subscriptionVersion = "2",
                .ownerTwitchUserID = currentTwitchUserID,
                .conditions =
                    {
                        {
                            "broadcaster_user_id",
                            roomId,
                        },
                        {
                            "moderator_user_id",
                            currentTwitchUserID,
                        },
                    },
            });
        this->eventSubAutomodMessageUpdateHandle =
            getApp()->getEventSub()->subscribe(eventsub::SubscriptionRequest{
                .subscriptionType = "automod.message.update",
                .subscriptionVersion = "2",
                .ownerTwitchUserID = currentTwitchUserID,
                .conditions =
                    {
                        {
                            "broadcaster_user_id",
                            roomId,
                        },
                        {
                            "moderator_user_id",
                            currentTwitchUserID,
                        },
                    },
            });
        this->eventSubSuspiciousUserMessageHandle =
            getApp()->getEventSub()->subscribe(eventsub::SubscriptionRequest{
                .subscriptionType = "channel.suspicious_user.message",
                .subscriptionVersion = "1",
                .ownerTwitchUserID = currentTwitchUserID,
                .conditions =
                    {
                        {
                            "broadcaster_user_id",
                            roomId,
                        },
                        {
                            "moderator_user_id",
                            currentTwitchUserID,
                        },
                    },
            });
        this->eventSubSuspiciousUserUpdateHandle =
            getApp()->getEventSub()->subscribe(eventsub::SubscriptionRequest{
                .subscriptionType = "channel.suspicious_user.update",
                .subscriptionVersion = "1",
                .ownerTwitchUserID = currentTwitchUserID,
                .conditions =
                    {
                        {
                            "broadcaster_user_id",
                            roomId,
                        },
                        {
                            "moderator_user_id",
                            currentTwitchUserID,
                        },
                    },
            });

        this->eventSubChannelChatUserMessageHoldHandle.reset();
        this->eventSubChannelChatUserMessageUpdateHandle.reset();
    }
    else
    {
        qCDebug(chatterinoTwitchEventSub)
            << "Current account is no longer a moderator - drop privileged "
               "eventsub handles"
            << this->roomId();
        this->eventSubChannelModerateHandle.reset();
        this->eventSubAutomodMessageHoldHandle.reset();
        this->eventSubAutomodMessageUpdateHandle.reset();
        this->eventSubSuspiciousUserMessageHandle.reset();
        this->eventSubSuspiciousUserUpdateHandle.reset();

        this->eventSubChannelChatUserMessageHoldHandle =
            getApp()->getEventSub()->subscribe(eventsub::SubscriptionRequest{
                .subscriptionType = "channel.chat.user_message_hold",
                .subscriptionVersion = "1",
                .ownerTwitchUserID = currentTwitchUserID,
                .conditions =
                    {
                        {
                            "broadcaster_user_id",
                            roomId,
                        },
                        {
                            "user_id",
                            currentTwitchUserID,
                        },
                    },
            });

        this->eventSubChannelChatUserMessageUpdateHandle =
            getApp()->getEventSub()->subscribe(eventsub::SubscriptionRequest{
                .subscriptionType = "channel.chat.user_message_update",
                .subscriptionVersion = "1",
                .ownerTwitchUserID = currentTwitchUserID,
                .conditions =
                    {
                        {
                            "broadcaster_user_id",
                            roomId,
                        },
                        {
                            "user_id",
                            currentTwitchUserID,
                        },
                    },
            });
    }
}

void TwitchChannel::refreshChatters()
{
    // helix endpoint only works for mods
    if (!this->hasModRights())
    {
        return;
    }

    if (this->chatterFetchInFlight_.load())
    {
        return;
    }

    const auto now = QDateTime::currentDateTimeUtc();
    if (this->lastChatterRefreshAt_.isValid() &&
        this->lastChatterRefreshAt_.msecsTo(now) < 60000)
    {
        return;
    }

    this->chatterFetchInFlight_.store(true);

    // setting?
    const auto streamStatus = this->accessStreamStatus();
    const auto viewerCount = static_cast<int>(streamStatus->viewerCount);
    if (getSettings()->onlyFetchChattersForSmallerStreamers)
    {
        if (streamStatus->live &&
            viewerCount > getSettings()->smallStreamerLimit)
        {
            this->chatterFetchInFlight_.store(false);
            return;
        }
    }

    // Get chatter list via helix api
    getHelix()->getChatters(
        this->roomId(),
        getApp()->getAccounts()->twitch.getCurrent()->getUserId(),
        MAX_CHATTERS_TO_FETCH, nullptr,
        [weak = this->weakFromThis()](const auto &result) {
            if (auto shared = weak.lock())
            {
                shared->updateOnlineChatters(result.chatters);
                shared->chatterCount_ = result.total;
                shared->lastChatterRefreshAt_ = QDateTime::currentDateTimeUtc();
                shared->chatterFetchInFlight_.store(false);
            }
        },
        [this, weak = weakOf<Channel>(this)](auto error, auto message) {
            if (auto shared = weak.lock())
            {
                this->chatterFetchInFlight_.store(false);
            }
            (void)error;
            (void)message;
        });
}

void TwitchChannel::addReplyThread(const std::shared_ptr<MessageThread> &thread)
{
    this->threads_[thread->rootId()] = thread;
}

const std::unordered_map<QString, std::weak_ptr<MessageThread>> &
    TwitchChannel::threads() const
{
    return this->threads_;
}

std::shared_ptr<MessageThread> TwitchChannel::getOrCreateThread(
    const MessagePtr &message)
{
    assert(message != nullptr);

    auto threadIt = this->threads_.find(message->id);
    if (threadIt != this->threads_.end() && !threadIt->second.expired())
    {
        return threadIt->second.lock();
    }

    auto thread = std::make_shared<MessageThread>(message);
    this->addReplyThread(thread);
    return thread;
}

void TwitchChannel::cleanUpReplyThreads()
{
    for (auto it = this->threads_.begin(), last = this->threads_.end();
         it != last;)
    {
        bool doErase = true;
        if (auto thread = it->second.lock())
        {
            doErase = thread->liveCount() == 0;
        }

        if (doErase)
        {
            it = this->threads_.erase(it);
        }
        else
        {
            ++it;
        }
    }
}

namespace {

QString channelBadgeCachePath(const QString &id)
{
    return getApp()->getPaths().cacheFilePath(id + u".twitch-channel-badges"_s);
}

void saveChannelBadgeCatalog(const QString &path, const HelixChannelBadges &catalog)
{
    // Merge by exact set and version; older subscriptions may still appear
    // in restored history even if a newer response omits their artwork.
    std::map<QString, std::map<QString, QJsonObject>> merged;
    const auto merge = [&merged](const HelixChannelBadges &source) {
        for (const auto &set : source.badgeSets)
        {
            for (const auto &version : set.versions)
            {
                if (set.setID.isEmpty() || version.id.isEmpty() ||
                    (version.imageURL1x.string.isEmpty() &&
                     version.imageURL2x.string.isEmpty() &&
                     version.imageURL4x.string.isEmpty()))
                {
                    continue;
                }
                merged[set.setID][version.id] = QJsonObject{
                    {"id", version.id}, {"image_url_1x", version.imageURL1x.string},
                    {"image_url_2x", version.imageURL2x.string},
                    {"image_url_4x", version.imageURL4x.string},
                    {"title", version.title}, {"click_url", version.clickURL.string}};
            }
        }
    };
    QElapsedTimer clock;
    clock.start();
    QByteArray oldBytes;
    QFile previous(path);
    if (previous.open(QIODevice::ReadOnly) && previous.size() <= 2 * 1024 * 1024)
    {
        oldBytes = previous.readAll();
        merge(HelixChannelBadges(QJsonDocument::fromJson(oldBytes).object()));
    }
    previous.close();
    const auto read = clock.elapsed();
    merge(catalog);
    QJsonArray sets;
    for (const auto &[setId, entries] : merged)
    {
        QJsonArray versions;
        for (const auto &[versionId, version] : entries)
        {
            versions.append(version);
        }
        sets.append(QJsonObject{{"set_id", setId}, {"versions", versions}});
    }
    // A partial/empty response must never erase a previously usable catalog.
    if (sets.isEmpty())
    {
        return;
    }
    const auto bytes = QJsonDocument(QJsonObject{{"data", sets}}).toJson(QJsonDocument::Compact);
    if (bytes == oldBytes)
    {
        // The general cache cleanup expires files by mtime after 14 days.
        // Renew active catalogs sparingly, including historical versions.
        const auto now = QDateTime::currentDateTimeUtc();
        if (previous.fileTime(QFileDevice::FileModificationTime) > now.addDays(-7))
            return;
        if (previous.open(QIODevice::ReadWrite))
        {
            if (previous.setFileTime(now, QFileDevice::FileModificationTime))
                return;
            previous.close();
        }
    }

    const auto encoded = clock.elapsed();
    QSaveFile file(path);
    const bool written = file.open(QIODevice::WriteOnly) &&
                         file.write(bytes) == bytes.size();
    const auto beforeCommit = clock.elapsed();
    if (!written || !file.commit())
        qCWarning(chatterinoTwitch) << "Cannot persist Twitch badge catalog";
    if (clock.elapsed() > 100)
        qCWarning(chatterinoTwitch) << "Slow badge save (ms) read/merge/write/commit"
                                    << read << encoded - read << beforeCommit - encoded
                                    << clock.elapsed() - beforeCommit;
}

}  // namespace

void TwitchChannel::refreshBadges()
{
    const auto id = this->roomId();
    if (id.isEmpty() || !std::ranges::all_of(id, [](QChar c) {
            return c >= u'0' && c <= u'9';
        }))
    {
        return;
    }

    const auto generation = ++this->channelBadgeRequestGeneration_;
    if (this->badgeSets_.accessConst()->empty())
    {
        ProfileDiskQueue::badges().enqueue(
            [weak = this->weakFromThis(), id, path = channelBadgeCachePath(id)] {
                QFile file(path);
                if (!file.open(QIODevice::ReadOnly) || file.size() > 2 * 1024 * 1024)
                    return;
                HelixChannelBadges cached(QJsonDocument::fromJson(file.readAll()).object());
                if (cached.badgeSets.empty())
                    return;
                postToThread([weak, id, cached = std::move(cached)]() mutable {
                    const auto channel = weak.lock();
                    if (!channel || isAppAboutToQuit() || channel->roomId() != id)
                        return;

                    // Network and disk race. A late cache can still fill missing
                    // historical versions, but never undo fresh Twitch artwork.
                    {
                        const auto live = channel->badgeSets_.accessConst();
                        for (auto &set : cached.badgeSets)
                        {
                            const auto found = live->find(set.setID);
                            if (found != live->end())
                                std::erase_if(set.versions, [&](const auto &v) {
                                    return found->second.contains(v.id);
                                });
                        }
                    }
                    if (std::ranges::any_of(cached.badgeSets, [](const auto &set) {
                            return !set.versions.empty();
                        }))
                        channel->addTwitchBadgeSets(cached);
                });
            });
    }
    this->requestChannelBadges(id, generation, 0);
}

void TwitchChannel::requestChannelBadges(const QString &id, uint64_t generation, int attempt)
{
    // Superseded requests, channel closures and stale room IDs cannot publish.
    const auto current = [weak = this->weakFromThis(), id, generation] {
        auto shared = weak.lock();
        if (shared && shared->roomId() == id &&
            shared->channelBadgeRequestGeneration_ == generation && !isAppAboutToQuit())
        {
            return shared;
        }
        return std::shared_ptr<TwitchChannel>{};
    };
    const auto publish = [current, id](const HelixChannelBadges &catalog) {
        if (auto shared = current())
        {
            shared->addTwitchBadgeSets(catalog);
            ProfileDiskQueue::badges().enqueue(
                [path = channelBadgeCachePath(id), catalog] {
                    saveChannelBadgeCatalog(path, catalog);
                });
        }
    };
    const auto retry = [current, id, generation, attempt] {
        auto shared = current();
        if (!shared)
        {
            return;
        }
        if (attempt >= 2)
        {
            qCWarning(chatterinoTwitch) << "Channel badge catalog unavailable after retries for"
                                      << shared->getName();
            return;
        }
        const int delay = (attempt == 0 ? 5000 : 20000) + int(qHash(id) % 3000);
        QTimer::singleShot(delay, QCoreApplication::instance(), [current, id, generation, attempt] {
            if (auto shared = current())
            {
                shared->requestChannelBadges(id, generation, attempt + 1);
            }
        });
    };
    const auto publicCatalog = [current, publish, retry, id] {
        if (!current())
        {
            return;
        }
        // Public channel badge art needs no account data, also when Helix
        // has temporarily failed for a signed-in viewer.
        NetworkRequest("https://api.ivr.fi/v2/twitch/badges/channel?id=" + id)
            .timeout(12000)
            .onSuccess([publish, retry](const NetworkResult &result) {
                const auto doc = QJsonDocument::fromJson(result.getData());
                const auto sets = doc.isArray() ? doc.array() : doc.object().value("data").toArray();
                if (sets.isEmpty())
                {
                    retry();
                    return;
                }
                publish(HelixChannelBadges(QJsonObject{{"data", sets}}));
            })
            .onError([retry](const NetworkResult &) { retry(); })
            .execute();
    };
    if (getApp()->getAccounts()->twitch.getCurrent()->isAnon())
    {
        publicCatalog();
        return;
    }
    getHelix()->getChannelBadges(id, publish,
        [current, publicCatalog](auto, const auto &message) {
            if (auto shared = current())
            {
                qCWarning(chatterinoTwitch) << "Channel badge catalog request failed for"
                                          << shared->getName() << message;
                publicCatalog();
            }
        });
}

void TwitchChannel::addTwitchBadgeSets(const HelixChannelBadges &channelBadges)
{
    {
        auto badgeSets = this->badgeSets_.access();
        for (const auto &badgeSet : channelBadges.badgeSets)
        {
            const auto &setID = badgeSet.setID;
            for (const auto &version : badgeSet.versions)
            {
                if (setID.isEmpty() || version.id.isEmpty())
                    continue;
                // Some catalog entries only have high resolution artwork.
                // Reuse the image with its own scale, never a 4x URL at 1x.
                const auto image = [](const Url &url, int factor) -> ImagePtr {
                    if (url.string.isEmpty())
                        return {};
                    return Image::fromUrl(url, 1.0 / factor, BASE_BADGE_SIZE * factor);
                };
                auto one = image(version.imageURL1x, 1);
                auto two = image(version.imageURL2x, 2);
                auto four = image(version.imageURL4x, 4);
                if (!one && !two && !four)
                    continue;
                if (!one) one = two ? two : four;
                if (!two) two = four ? four : one;
                if (!four) four = two;
                auto emote = Emote{
                    .name = EmoteName{},
                    .images = ImageSet{one, two, four},
                    .tooltip = Tooltip{version.title},
                    .homePage = version.clickURL,
                };
                (*badgeSets)[setID][version.id] = std::make_shared<Emote>(emote);
            }
        }
    }
    this->scheduleHistoryBadgeRefresh();
}

void TwitchChannel::refreshCheerEmotes()
{
    getHelix()->getCheermotes(
        this->roomId(),
        [weak = this->weakFromThis()](
            const std::vector<HelixCheermoteSet> &cheermoteSets) {
            auto shared = weak.lock();
            if (!shared)
            {
                return;
            }

            shared->setCheerEmoteSets(cheermoteSets);
        },
        [] {
            // Failure
        });
}

void TwitchChannel::setCheerEmoteSets(
    const std::vector<HelixCheermoteSet> &cheermoteSets)
{
    std::vector<CheerEmoteSet> emoteSets;

    for (const auto &set : cheermoteSets)
    {
        auto cheerEmoteSet = CheerEmoteSet();
        cheerEmoteSet.regex =
            QRegularExpression("^" + set.prefix + "([1-9][0-9]*)$",
                               QRegularExpression::CaseInsensitiveOption);

        for (const auto &tier : set.tiers)
        {
            CheerEmote cheerEmote;

            cheerEmote.color = QColor(tier.color);
            cheerEmote.minBits = tier.minBits;
            cheerEmote.regex = cheerEmoteSet.regex;

            // TODO(pajlada): We currently hardcode dark here :|
            // We will continue to do so for now since we haven't had to
            // solve that anywhere else

            // Combine the prefix (e.g. BibleThump) with the tier (1, 100 etc.)
            auto emoteTooltip = set.prefix + tier.id + "<br>Twitch Cheer Emote";
            auto makeImageSet = [](const HelixCheermoteImage &image) {
                return ImageSet{
                    Image::fromUrl(image.imageURL1x, 1.0, BASE_BADGE_SIZE),
                    Image::fromUrl(image.imageURL2x, 0.5, BASE_BADGE_SIZE * 2),
                    Image::fromUrl(image.imageURL4x, 0.25, BASE_BADGE_SIZE * 4),
                };
            };
            cheerEmote.animatedEmote = std::make_shared<Emote>(Emote{
                .name = EmoteName{u"cheer emote"_s},
                .images = makeImageSet(tier.darkAnimated),
                .tooltip = Tooltip{emoteTooltip},
                .homePage = Url{},
            });
            cheerEmote.staticEmote = std::make_shared<Emote>(Emote{
                .name = EmoteName{u"cheer emote"_s},
                .images = makeImageSet(tier.darkStatic),
                .tooltip = Tooltip{emoteTooltip},
                .homePage = Url{},
            });

            cheerEmoteSet.cheerEmotes.emplace_back(std::move(cheerEmote));
        }

        // Sort cheermotes by cost
        std::sort(cheerEmoteSet.cheerEmotes.begin(),
                  cheerEmoteSet.cheerEmotes.end(),
                  [](const auto &lhs, const auto &rhs) {
                      return lhs.minBits > rhs.minBits;
                  });

        emoteSets.emplace_back(std::move(cheerEmoteSet));
    }

    *this->cheerEmoteSets_.access() = std::move(emoteSets);
}

void TwitchChannel::createClip(const QString &title,
                               const std::optional<int> duration)
{
    if (!this->isLive())
    {
        this->addSystemMessage(
            "Cannot create clip while the channel is offline!");
        return;
    }

    // timer has never started, proceed and start it
    if (!this->clipCreationTimer_.isValid())
    {
        this->clipCreationTimer_.start();
    }
    else if (this->clipCreationTimer_.elapsed() < CLIP_CREATION_COOLDOWN ||
             this->isClipCreationInProgress)
    {
        return;
    }

    this->addSystemMessage(uiText("Creating clip..."));
    this->isClipCreationInProgress = true;

    getHelix()->createClip(
        this->roomId(), title, duration,
        // successCallback
        [this](const HelixClip &clip) {
            MessageBuilder builder;
            QString text = uiText(
                "Clip created! Copy link to clipboard or edit it in browser.");
            builder.message().messageText = text;
            builder.message().searchText = text;
            builder.message().flags.set(MessageFlag::System);

            builder.emplace<TimestampElement>();
            // text
            builder.emplace<TextElement>(uiText("Clip created!"),
                                         MessageElementFlag::Text,
                                         MessageColor::System);
            // clip link
            builder
                .emplace<TextElement>(uiText("Copy link to clipboard"),
                                      MessageElementFlag::Text,
                                      MessageColor::Link)
                ->setLink(Link(Link::CopyToClipboard, CLIPS_LINK.arg(clip.id)));
            // separator text
            builder.emplace<TextElement>(uiText("or"), MessageElementFlag::Text,
                                         MessageColor::System);
            // edit link
            builder
                .emplace<TextElement>(uiText("edit it in browser."),
                                      MessageElementFlag::Text,
                                      MessageColor::Link)
                ->setLink(Link(Link::Url, clip.editUrl));

            this->addMessage(builder.release(), MessageContext::Original);
        },
        // failureCallback
        [this](auto error, auto errorMessage) {
            MessageBuilder builder;
            QString text;
            builder.message().flags.set(MessageFlag::System);

            builder.emplace<TimestampElement>();

            switch (error)
            {
                case HelixClipError::ClipsUnavailable: {
                    builder.emplace<TextElement>(
                        uiText(CLIPS_FAILURE_CLIPS_UNAVAILABLE_TEXT).arg(errorMessage),
                        MessageElementFlag::Text, MessageColor::System);
                    text =
                        uiText(CLIPS_FAILURE_CLIPS_UNAVAILABLE_TEXT).arg(errorMessage);
                }
                break;

                case HelixClipError::ClipsDisabled: {
                    builder.emplace<TextElement>(
                        uiText(CLIPS_FAILURE_CLIPS_DISABLED_TEXT),
                        MessageElementFlag::Text, MessageColor::System);
                    text = uiText(CLIPS_FAILURE_CLIPS_DISABLED_TEXT);
                }
                break;

                case HelixClipError::ClipsRestricted: {
                    builder.emplace<TextElement>(
                        uiText(CLIPS_FAILURE_CLIPS_RESTRICTED_TEXT),
                        MessageElementFlag::Text, MessageColor::System);
                    text = uiText(CLIPS_FAILURE_CLIPS_RESTRICTED_TEXT);
                }
                break;

                case HelixClipError::ClipsRestrictedCategory: {
                    builder.emplace<TextElement>(
                        uiText(CLIPS_FAILURE_CLIPS_RESTRICTED_CATEGORY_TEXT),
                        MessageElementFlag::Text, MessageColor::System);
                    text = uiText(CLIPS_FAILURE_CLIPS_RESTRICTED_CATEGORY_TEXT);
                }
                break;

                case HelixClipError::UserNotAuthenticated: {
                    builder.emplace<TextElement>(
                        uiText(CLIPS_FAILURE_NOT_AUTHENTICATED_TEXT),
                        MessageElementFlag::Text, MessageColor::System);
                    builder
                        .emplace<TextElement>(uiText(LOGIN_PROMPT_TEXT),
                                              MessageElementFlag::Text,
                                              MessageColor::Link)
                        ->setLink(ACCOUNTS_LINK);
                    text = QString("%1 %2").arg(
                        uiText(CLIPS_FAILURE_NOT_AUTHENTICATED_TEXT),
                        uiText(LOGIN_PROMPT_TEXT));
                }
                break;

                // This would most likely happen if the service is down, or if the JSON payload returned has changed format
                case HelixClipError::Unknown:
                default: {
                    builder.emplace<TextElement>(
                        uiText(CLIPS_FAILURE_UNKNOWN_ERROR_TEXT).arg(errorMessage),
                        MessageElementFlag::Text, MessageColor::System);
                    text = uiText(CLIPS_FAILURE_UNKNOWN_ERROR_TEXT).arg(errorMessage);
                }
                break;
            }

            builder.message().messageText = text;
            builder.message().searchText = text;

            this->addMessage(builder.release(), MessageContext::Original);
        },
        // finallyCallback - this will always execute, so clip creation won't ever be stuck
        [this] {
            this->clipCreationTimer_.restart();
            this->isClipCreationInProgress = false;
        });
}

void TwitchChannel::deleteMessagesAs(const QString &messageID,
                                     TwitchAccount *moderator)
{
    getHelix()->deleteChatMessages(
        this->roomId(), moderator->getUserId(), messageID,
        []() {
            // Success handling, we do nothing: IRC/pubsub will dispatch the correct
            // events to update state for us.
        },
        [lifetime{this->weakFromThis()}, messageID](auto error,
                                                    const auto &message) {
            auto self = lifetime.lock();
            if (!self)
            {
                return;
            }

            QString errorMessage = uiText("Failed to delete chat messages - ");

            switch (error)
            {
                case HelixDeleteChatMessagesError::UserMissingScope: {
                    errorMessage += uiText(
                        "Missing required scope. Re-login with your "
                        "account and try again.");
                }
                break;

                case HelixDeleteChatMessagesError::UserNotAuthorized: {
                    errorMessage += uiText("You don't have permission to perform that action.");
                }
                break;

                case HelixDeleteChatMessagesError::MessageUnavailable: {
                    // Override default message prefix to match with IRC message format
                    errorMessage =
                        uiText("The message %1 does not exist, was deleted, "
                                "or is too old to be deleted.")
                            .arg(messageID);
                }
                break;

                case HelixDeleteChatMessagesError::UserNotAuthenticated: {
                    errorMessage += uiText("You need to re-authenticate.");
                }
                break;

                case HelixDeleteChatMessagesError::Forwarded: {
                    errorMessage += uiText(message);
                }
                break;

                case HelixDeleteChatMessagesError::Unknown:
                default: {
                    errorMessage += uiText("An unknown error has occurred.");
                }
                break;
            }

            self->addSystemMessage(errorMessage);
        });
}

std::optional<EmotePtr> TwitchChannel::twitchBadge(const QString &set,
                                                   const QString &version) const
{
    auto badgeSets = this->badgeSets_.access();
    auto it = badgeSets->find(set);
    if (it != badgeSets->end())
    {
        auto it2 = it->second.find(version);
        if (it2 != it->second.end())
        {
            return it2->second;
        }
    }
    return std::nullopt;
}

std::vector<FfzBadges::Badge> TwitchChannel::ffzChannelBadges(
    const QString &userID) const
{
    this->tgFfzChannelBadges_.guard();

    auto it = this->ffzChannelBadges_.find(userID);
    if (it == this->ffzChannelBadges_.end())
    {
        return {};
    }

    std::vector<FfzBadges::Badge> badges;

    const auto *ffzBadges = getApp()->getFfzBadges();

    for (const auto &badgeID : it->second)
    {
        auto badge = ffzBadges->getBadge(badgeID);
        if (badge.has_value())
        {
            badges.emplace_back(*badge);
        }
    }

    return badges;
}

void TwitchChannel::setFfzChannelBadges(FfzChannelBadgeMap map)
{
    this->tgFfzChannelBadges_.guard();
    this->ffzChannelBadges_ = std::move(map);
    this->scheduleHistoryBadgeRefresh();
}

std::optional<EmotePtr> TwitchChannel::ffzCustomModBadge() const
{
    return this->ffzCustomModBadge_.get();
}

std::optional<EmotePtr> TwitchChannel::ffzCustomVipBadge() const
{
    return this->ffzCustomVipBadge_.get();
}

void TwitchChannel::setFfzCustomModBadge(std::optional<EmotePtr> badge)
{
    this->ffzCustomModBadge_.set(std::move(badge));
    this->scheduleHistoryBadgeRefresh();
}

void TwitchChannel::setFfzCustomVipBadge(std::optional<EmotePtr> badge)
{
    this->ffzCustomVipBadge_.set(std::move(badge));
    this->scheduleHistoryBadgeRefresh();
}

std::optional<CheerEmote> TwitchChannel::cheerEmote(const QString &string) const
{
    auto sets = this->cheerEmoteSets_.access();
    for (const auto &set : *sets)
    {
        auto match = set.regex.match(string);
        if (!match.hasMatch())
        {
            continue;
        }
        QString amount = match.captured(1);
        bool ok = false;
        int bitAmount = amount.toInt(&ok);
        if (!ok)
        {
            qCDebug(chatterinoTwitch)
                << "Error parsing bit amount in cheerEmote";
        }
        for (const auto &emote : set.cheerEmotes)
        {
            if (bitAmount >= emote.minBits)
            {
                return emote;
            }
        }
    }
    return std::nullopt;
}

void TwitchChannel::updateBttvActivity()
{
    if (!getApp()->getBttvLiveUpdates())
    {
        return;
    }

    auto now = QDateTime::currentDateTimeUtc();
    if (this->nextBttvActivity_.isValid() && now < this->nextBttvActivity_)
    {
        return;
    }
    this->nextBttvActivity_ = now.addSecs(60);

    qCDebug(chatterinoBttv) << "Sending activity in" << this->getName();

    auto acc = getApp()->getAccounts()->twitch.getCurrent();
    if (acc->isAnon())
    {
        return;
    }
    getApp()->getBttvLiveUpdates()->broadcastMe(this->roomId(),
                                                acc->getUserId());
}

void TwitchChannel::updateSevenTVActivity()
{
    static const QString seventvActivityUrl =
        QStringLiteral("https://7tv.io/v3/users/%1/presences");

    const auto currentSeventvUserID =
        getApp()->getAccounts()->twitch.getCurrent()->getSeventvUserID();
    if (currentSeventvUserID.isEmpty())
    {
        return;
    }

    if (!getSettings()->enableSevenTVEventAPI ||
        !getSettings()->sendSevenTVActivity)
    {
        return;
    }

    const auto now = QDateTime::currentDateTimeUtc();
    if (this->nextSeventvActivity_.isValid() && now < this->nextSeventvActivity_)
    {
        return;
    }
    // Make sure to not send activity again before receiving the response
    this->nextSeventvActivity_ = now.addSecs(300);

    qCDebug(chatterinoSeventv) << "Sending activity in" << this->getName();

    getApp()->getSeventvAPI()->updateTwitchPresence(
        this->roomId(), currentSeventvUserID,
        [chan = this->weakFromThis()]() {
            const auto self = chan.lock();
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

void TwitchChannel::listenSevenTVCosmetics() const
{
    if (getApp()->getSeventvEventAPI())
    {
        getApp()->getSeventvEventAPI()->subscribeTwitchChannel(this->roomId());
    }
}

void TwitchChannel::syncSendWaitTimer()
{
    auto now = std::chrono::steady_clock::now();
    const auto leftMs =
        this->sendWaitEnd_.has_value()
            ? std::chrono::duration_cast<std::chrono::milliseconds>(
                  this->sendWaitEnd_.value() - now)
                  .count()
            : 0;
    if (leftMs <= 0)
    {
        this->sendWaitTimer_.stop();
        this->sendWaitUpdate.invoke("");
        return;
    }
    // The next tick lands where the shown (rounded up) second changes, so the
    // countdown never sticks at "1 s" after the wait is over.
    const auto toNextSecond = leftMs % 1000 == 0 ? 1000 : leftMs % 1000;
    this->sendWaitTimer_.start(int(toNextSecond) + 2);
    this->sendWaitUpdate.invoke(
        formatTime(std::chrono::seconds((leftMs + 999) / 1000), 2));
}

namespace {

QString currentTwitchUserId()
{
    auto current = getApp()->getAccounts()->twitch.getCurrent();
    return current && !current->isAnon() ? current->getUserId() : QString();
}

}  // namespace

bool TwitchChannel::isOwnAccountId(const QString &userId)
{
    if (userId.isEmpty())
    {
        return false;
    }
    for (const auto &account :
         *getApp()->getAccounts()->twitch.accounts.readOnly())
    {
        if (account && !account->isAnon() && account->getUserId() == userId)
        {
            return true;
        }
    }
    return userId == currentTwitchUserId();
}

const TwitchChannel::OwnRestriction &TwitchChannel::ownRestriction() const
{
    return this->ownRestrictionOf(currentTwitchUserId());
}

const TwitchChannel::OwnRestriction &TwitchChannel::ownRestrictionOf(
    const QString &userId) const
{
    static const OwnRestriction none{};
    const auto it = this->ownRestrictions_.find(userId);
    return it == this->ownRestrictions_.end() ? none : it->second;
}

void TwitchChannel::setOwnTimedOut(const QDateTime &until,
                                   const QString &userId)
{
    const auto id = userId.isEmpty() ? currentTwitchUserId() : userId;
    const auto now = QDateTime::currentDateTimeUtc();
    if (!until.isValid() || until <= now)
    {
        return;
    }
    auto &own = this->ownRestrictions_[id];
    own.confirmedAtMs = now.toMSecsSinceEpoch();
    // Repeated notices about the same timeout differ by a second or so.
    if (own.kind == OwnRestriction::Kind::TimedOut &&
        std::abs(own.until.secsTo(until)) < 3)
    {
        return;
    }
    own.kind = OwnRestriction::Kind::TimedOut;
    own.until = until.toUTC();
    own.liftedBan = false;
    this->ownRestrictionChanged.invoke();
}

void TwitchChannel::setOwnBanned(const QString &userId)
{
    const auto id = userId.isEmpty() ? currentTwitchUserId() : userId;
    auto &own = this->ownRestrictions_[id];
    own.confirmedAtMs = QDateTime::currentMSecsSinceEpoch();
    if (own.kind == OwnRestriction::Kind::Banned)
    {
        return;
    }
    own.kind = OwnRestriction::Kind::Banned;
    own.until = {};
    own.liftedBan = false;
    this->ownRestrictionChanged.invoke();
}

void TwitchChannel::liftOwnRestriction(const QString &userId)
{
    const auto id = userId.isEmpty() ? currentTwitchUserId() : userId;
    const auto it = this->ownRestrictions_.find(id);
    if (it == this->ownRestrictions_.end())
    {
        return;
    }
    auto &own = it->second;
    if (own.kind != OwnRestriction::Kind::TimedOut &&
        own.kind != OwnRestriction::Kind::Banned)
    {
        return;
    }
    own.liftedBan = own.kind == OwnRestriction::Kind::Banned;
    own.kind = OwnRestriction::Kind::Lifted;
    own.until = {};
    if (id == currentTwitchUserId())
    {
        this->setSendWait(0);
    }
    this->ownRestrictionChanged.invoke();
}

void TwitchChannel::acknowledgeOwnRestrictionLifted()
{
    const auto it = this->ownRestrictions_.find(currentTwitchUserId());
    if (it == this->ownRestrictions_.end() ||
        it->second.kind != OwnRestriction::Kind::Lifted)
    {
        return;
    }
    this->ownRestrictions_.erase(it);
    this->ownRestrictionChanged.invoke();
}

void TwitchChannel::noteSendWhileRestricted()
{
    const auto kind = this->ownRestriction().kind;
    if (kind != OwnRestriction::Kind::TimedOut &&
        kind != OwnRestriction::Kind::Banned)
    {
        return;
    }
    this->ownRestrictionProbeUser_ = currentTwitchUserId();
    this->ownRestrictionProbeAtMs_ = QDateTime::currentMSecsSinceEpoch();
    this->ownRestrictionProbe_.start(5000);
}

void TwitchChannel::handleOwnModerationPubSub(const QJsonObject &data)
{
    const auto action = data.value("action").toString();
    // The topic is per user: target_id is that user.
    const auto userId = data.value("target_id").toString();
    if (action == "timeout")
    {
        auto until = QDateTime::fromString(data.value("expires_at").toString(),
                                           Qt::ISODateWithMs);
        if (!until.isValid())
        {
            const auto ms = data.value("expires_in_ms").toVariant().toLongLong();
            if (ms > 0)
            {
                until = QDateTime::currentDateTimeUtc().addMSecs(ms);
            }
        }
        this->setOwnTimedOut(until, userId);
    }
    else if (action == "ban")
    {
        this->setOwnBanned(userId);
    }
    else if (action == "untimeout" || action == "unban")
    {
        this->liftOwnRestriction(userId);
    }
}

void TwitchChannel::updateViewerCount(unsigned count)
{
    {
        auto status = this->streamStatus_.access();
        if (!status->live || status->viewerCount == count)
        {
            return;
        }
        status->viewerCount = count;
    }
    this->streamStatusChanged.invoke();
}

void TwitchChannel::setSendWait(int seconds)
{
    if (seconds <= 0)
    {
        if (this->sendWaitEnd_.has_value())
        {
            this->sendWaitEnd_ = std::nullopt;
            this->syncSendWaitTimer();
        }
        return;
    }
    this->sendWaitEnd_ =
        std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    this->syncSendWaitTimer();
    this->scheduleSlowQueue();
}

int TwitchChannel::sendWaitSeconds() const
{
    if (!this->sendWaitEnd_)
    {
        return 0;
    }
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
                          *this->sendWaitEnd_ - std::chrono::steady_clock::now())
                          .count();
    return left > 0 ? int((left + 999) / 1000) : 0;
}

bool TwitchChannel::queueWhileSlow(const QString &message,
                                   const QString &replyId,
                                   ChatDeliveryEvidence::Clock::time_point inputAt,
                                   std::function<void()> restore)
{
    using Kind = OwnRestriction::Kind;
    const auto kind = this->ownRestriction().kind;
    // Only slow mode: a timeout or ban is not a wait to queue for.
    if (!getSettings()->queueSlowModeMessages || this->sendWaitSeconds() <= 0 ||
        this->hasHighRateLimit() || kind == Kind::TimedOut ||
        kind == Kind::Banned || this->accessRoomModes()->slowMode <= 0)
    {
        return false;
    }
    this->slowQueue_.push_back({message, replyId, inputAt, std::move(restore)});
    this->scheduleSlowQueue();
    this->syncSendWaitTimer();
    return true;
}

size_t TwitchChannel::slowQueueSize() const
{
    return this->slowQueue_.size();
}

QString TwitchChannel::takeLastQueued()
{
    if (this->slowQueue_.empty())
    {
        return {};
    }
    auto text = this->slowQueue_.back().text;
    this->slowQueue_.pop_back();
    this->scheduleSlowQueue();
    this->syncSendWaitTimer();
    return text;
}

void TwitchChannel::noteOwnMessageSent()
{
    if (this->hasHighRateLimit())
    {
        return;
    }
    const auto slow = this->accessRoomModes()->slowMode;
    if (slow > 0)
    {
        this->setSendWait(slow);
    }
}

void TwitchChannel::scheduleSlowQueue()
{
    if (this->slowQueue_.empty())
    {
        this->slowQueueTimer_.stop();
        return;
    }
    qint64 left = 0;
    if (this->sendWaitEnd_)
    {
        left = std::chrono::duration_cast<std::chrono::milliseconds>(
                   *this->sendWaitEnd_ - std::chrono::steady_clock::now())
                   .count();
    }
    // A small margin: Twitch counts the wait from its own receipt.
    this->slowQueueTimer_.start(int(std::max<qint64>(0, left)) + 250);
}

void TwitchChannel::flushSlowQueue()
{
    if (this->slowQueue_.empty())
    {
        return;
    }
    if (this->sendWaitSeconds() > 0)
    {
        this->scheduleSlowQueue();
        return;
    }
    const auto next = this->slowQueue_.front();
    this->slowQueue_.erase(this->slowQueue_.begin());
    if (this->slowQueueSenderForTesting)
    {
        this->slowQueueSenderForTesting(next.text, next.replyId);
    }
    else if (!this->sendFromInput(next.text, next.replyId, next.inputAt, next.restore) &&
             next.restore)
    {
        next.restore();
    }
    // The next distinct user-queued message waits for the live echo to
    // start the slow mode countdown. The removed entry is never replayed,
    // including if its delivery is unknown.
    this->slowQueueTimer_.start(2500);
    this->syncSendWaitTimer();
}

bool TwitchChannel::isLoadingRecentMessages() const
{
    return this->loadingRecentMessages_.test();
}

void TwitchChannel::tryEmitPinnedChatPinSystemMessage(
    const QJsonObject &innerData)
{
    if (!getSettings()->showPinNotifications)
    {
        return;
    }

    const auto key = pinnedChatPinSystemMessageKey(innerData);
    if (!key.isEmpty() && key == this->lastPinSystemMessageKey_)
    {
        return;
    }

    {
        auto locked = this->currentPin_.accessConst();
        if (locked->has_value() && (**locked).pinId == key)
        {
            return;
        }
    }

    const auto pinnerName = pinnedChatEventPinnerName(innerData);
    const auto messageText = pinnedChatMessagePreviewText(innerData);

    QString systemText;
    if (!pinnerName.isEmpty() && !messageText.isEmpty())
    {
        systemText = uiText("%1 pinned: \"%2\"").arg(pinnerName, messageText);
    }
    else if (!pinnerName.isEmpty())
    {
        systemText = uiText("%1 pinned a message.").arg(pinnerName);
    }
    else if (!messageText.isEmpty())
    {
        systemText = uiText("A message was pinned: \"%1\"").arg(messageText);
    }
    else
    {
        systemText = uiText("A message was pinned.");
    }

    if (!key.isEmpty())
    {
        this->lastPinSystemMessageKey_ = key;
    }

    addChannelNotice(*this, Message::ChannelNotice::Pinned, systemText);
}

void TwitchChannel::handlePinnedChatUpdate(const QJsonObject &data)
{
    QString type = data.value("type").toString();
    const auto innerDataValue = data.value("data");
    const auto innerData =
        innerDataValue.isObject() ? innerDataValue.toObject() : QJsonObject{};

    if (type == "pin-message")
    {
        this->tryEmitPinnedChatPinSystemMessage(innerData);
        this->refreshPinnedMessage();
    }
    else if (type == "update-message")
    {
        this->refreshPinnedMessage();
    }
    else if (type == "unpin-message")
    {
        const auto eventPinId = pinnedChatEventPinId(innerData);
        auto currentPin = std::optional<PinnedMessage>{};
        {
            auto locked = this->currentPin_.accessConst();
            if (locked->has_value())
            {
                currentPin = **locked;
            }
        }

        if (currentPin.has_value() && !eventPinId.isEmpty() &&
            !currentPin->pinId.isEmpty() && eventPinId != currentPin->pinId)
        {
            qCDebug(chatterinoTwitch)
                << "Ignoring stale pinned chat unpin for" << this->getName()
                << "event pin:" << eventPinId
                << "current pin:" << currentPin->pinId;
            return;
        }

        if (currentPin.has_value() && getSettings()->showUnpinNotifications)
        {
            const auto unpinnerName = userDisplayNameFromObject(
                objectFromAnyKey(innerData, "unpinned_by", "unpinnedBy"));
            const auto text = unpinnerName.isEmpty()
                                  ? uiText("Pinned message was removed.")
                                  : uiText("%1 unpinned the message.")
                                        .arg(unpinnerName);
            addChannelNotice(*this, Message::ChannelNotice::Unpinned, text);
        }
        this->lastPinSystemMessageKey_.clear();
        this->setPinnedMessage(std::nullopt);
    }
}

SharedAccessGuard<const std::optional<TwitchChannel::PredictionEvent>>
    TwitchChannel::accessPrediction() const
{
    return this->activePrediction_.accessConst();
}

SharedAccessGuard<const std::optional<TwitchChannel::PollEvent>>
    TwitchChannel::accessPoll() const
{
    return this->activePoll_.accessConst();
}

SharedAccessGuard<const std::optional<TwitchChannel::RaidEvent>>
    TwitchChannel::accessRaid() const
{
    return this->activeRaid_.accessConst();
}

namespace {

QString predictionStakePath(const QString &accountId, const QString &roomId)
{
    const auto &directory = getApp()->getPaths().settingsDirectory;
    if (directory.isEmpty())
    {
        return {};
    }
    // Both identifiers are scoped to this profile. Store no token in the file.
    const auto key = QCryptographicHash::hash(
        (accountId + '\n' + roomId).toUtf8(), QCryptographicHash::Sha256);
    return QDir(directory).filePath(
        QStringLiteral("prediction-stake-%1.json")
            .arg(QString::fromLatin1(key.toHex())));
}

}  // namespace

void TwitchChannel::setPredictionStakeAccount(const QString &accountId)
{
    if (accountId == this->predictionStakeAccountId_)
    {
        return;
    }
    this->predictionStakeAccountId_ = accountId;
    this->predictionStakeRestoredFor_.clear();

    const auto current = [&] { return *this->accessPrediction(); }();
    if (current)
    {
        auto prediction = *current;
        prediction.selfOutcomeId.clear();
        prediction.selfPoints = 0;
        prediction.selfResult.clear();
        prediction.selfPointsWon = 0;
        this->setActivePrediction(std::move(prediction));
    }
}

void TwitchChannel::rememberPredictionStake(const PredictionEvent &prediction) const
{
    if (this->predictionStakeAccountId_.isEmpty() || this->roomId().isEmpty() ||
        prediction.id.isEmpty() || prediction.selfOutcomeId.isEmpty() ||
        prediction.selfPoints <= 0 || !prediction.selfResult.isEmpty() ||
        (prediction.status != "ACTIVE" && prediction.status != "LOCKED"))
    {
        return;
    }

    const auto bytes = QJsonDocument(QJsonObject{
        {"event", prediction.id}, {"outcome", prediction.selfOutcomeId},
        {"points", prediction.selfPoints},
    }).toJson(QJsonDocument::Compact);
    QSaveFile file(predictionStakePath(this->predictionStakeAccountId_,
                                      this->roomId()));
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() ||
        !file.commit())
    {
        qCWarning(chatterinoTwitch) << "Could not save the active prediction stake";
    }
}

void TwitchChannel::setActivePrediction(
    std::optional<PredictionEvent> prediction)
{
    assertInGuiThread();

    if (!prediction)
    {
        this->predictionStakeRestoredFor_.clear();
    }
    else if (!this->predictionStakeAccountId_.isEmpty() &&
             !this->roomId().isEmpty() && !prediction->id.isEmpty() &&
             this->predictionStakeRestoredFor_ != prediction->id &&
             (prediction->status == "ACTIVE" || prediction->status == "LOCKED"))
    {
        this->predictionStakeRestoredFor_ = prediction->id;
        QFile file(predictionStakePath(this->predictionStakeAccountId_,
                                       this->roomId()));
        bool shouldSave = prediction->selfPoints > 0;
        if (file.open(QIODevice::ReadOnly) && file.size() <= 2048)
        {
            const auto saved = QJsonDocument::fromJson(file.readAll()).object();
            const auto outcome = saved.value("outcome").toString();
            const int points = saved.value("points").toInt();
            if (saved.value("event").toString() == prediction->id &&
                points > prediction->selfPoints && !outcome.isEmpty() &&
                (prediction->selfOutcomeId.isEmpty() ||
                 prediction->selfOutcomeId == outcome) &&
                std::ranges::any_of(prediction->outcomes, [&](const auto &item) {
                    return item.id == outcome;
                }))
            {
                prediction->selfOutcomeId = outcome;
                prediction->selfPoints = points;
            }
            if (saved.value("event").toString() == prediction->id &&
                prediction->selfOutcomeId == outcome && points >= prediction->selfPoints)
                shouldSave = false;
            file.close();
        }
        if (shouldSave)
            this->rememberPredictionStake(*prediction);
    }

    this->lastPredictionUpdateAt_ = QDateTime::currentDateTimeUtc();

    {
        auto locked = this->activePrediction_.access();
        *locked = std::move(prediction);
    }
    this->predictionChanged.invoke();
}

void TwitchChannel::setActivePoll(std::optional<PollEvent> poll)
{
    assertInGuiThread();

    this->lastPollUpdateAt_ = QDateTime::currentDateTimeUtc();

    {
        auto locked = this->activePoll_.access();
        if (poll && locked->has_value() && (*locked)->id == poll->id)
        {
            const auto &previous = **locked;

            if (!poll->channelPointsVotingEnabled &&
                previous.channelPointsVotingEnabled)
            {
                poll->channelPointsVotingEnabled = true;
                poll->pointsPerVote = previous.pointsPerVote;
            }
            else if (poll->channelPointsVotingEnabled &&
                     poll->pointsPerVote <= 0 && previous.pointsPerVote > 0)
            {
                poll->pointsPerVote = previous.pointsPerVote;
            }

            // Event-only snapshots do not include the voter. Preserve the
            // confirmed choice from the same account, never another login's.
            if (poll->currentUserId.isEmpty() && poll->selfVotes.empty())
            {
                poll->selfVotes = previous.selfVotes;
                poll->currentUserId = previous.currentUserId;
            }
            else if (poll->selfVotes.empty() &&
                     poll->currentUserId == previous.currentUserId)
            {
                poll->selfVotes = previous.selfVotes;
            }
            if (!poll->createdAt.isValid())
            {
                poll->createdAt = previous.createdAt;
            }
            if (!poll->endsAt && previous.endsAt)
            {
                poll->endsAt = previous.endsAt;
            }
            if (poll->createdByName.isEmpty())
            {
                poll->createdByName = previous.createdByName;
            }
            if (poll->endedByName.isEmpty())
            {
                poll->endedByName = previous.endedByName;
            }
        }
        *locked = std::move(poll);
    }

    {
        auto locked = this->activePoll_.accessConst();
        if (locked->has_value())
        {
            this->tryEmitPollCreatedSystemMessage(**locked);
        }
    }

    this->pollChanged.invoke();
}

void TwitchChannel::tryEmitPollCreatedSystemMessage(const PollEvent &poll)
{
    if (poll.createdByName.isEmpty() || poll.title.isEmpty() ||
        poll.status.compare("ACTIVE", Qt::CaseInsensitive) != 0)
    {
        return;
    }

    const auto kind = QStringLiteral("created");
    const auto key = pollSystemMessageKey(kind, poll);
    if (!getSettings()->showPredictionSystemMessages || key.isEmpty() ||
        key == this->lastPollSystemMessageKey_)
    {
        return;
    }

    this->lastPollSystemMessageKey_ = key;
    addChannelNotice(*this, Message::ChannelNotice::Poll,
                    uiText(QString("%1 created a poll: \"%2\""))
                        .arg(poll.createdByName, poll.title));
}

void TwitchChannel::setActiveRaid(std::optional<RaidEvent> raid)
{
    assertInGuiThread();

    if (raid && raid->id != this->locallyClearedRaidId_)
    {
        this->locallyClearedRaidId_.clear();
        this->locallyClearedRaidAt_ = QDateTime();
    }

    {
        auto locked = this->activeRaid_.access();
        *locked = std::move(raid);
    }
    this->raidChanged.invoke();
}

void TwitchChannel::clearActiveRaid()
{
    assertInGuiThread();

    {
        auto locked = this->activeRaid_.access();
        if (locked->has_value() && !(**locked).id.isEmpty())
        {
            this->locallyClearedRaidId_ = (**locked).id;
            this->locallyClearedRaidAt_ = QDateTime::currentDateTimeUtc();
        }
        *locked = std::nullopt;
    }
    this->raidChanged.invoke();
}

void TwitchChannel::handlePredictionUpdate(const QJsonObject &payload)
{
    assertInGuiThread();

    QString type = payload.value("type").toString();
    auto data = payload.value("data").toObject();

    auto event = data.value("event").toObject();
    if (event.isEmpty())
    {
        event = data;
    }

    PredictionEvent prediction;
    prediction.id = event.value("id").toString();
    prediction.title = event.value("title").toString();
    prediction.status = event.value("status").toString();
    prediction.predictionWindowSeconds =
        event.value("prediction_window_seconds").toInt();
    prediction.winningOutcomeId = event.value("winning_outcome_id").toString();
    if (prediction.winningOutcomeId.isEmpty())
    {
        prediction.winningOutcomeId =
            event.value("winningOutcomeId").toString();
    }

    auto createdAtStr = event.value("created_at").toString();
    if (!createdAtStr.isEmpty())
    {
        prediction.createdAt = QDateTime::fromString(createdAtStr, Qt::ISODate);
    }

    auto lockedAtStr = event.value("locked_at").toString();
    if (!lockedAtStr.isEmpty())
    {
        prediction.lockedAt = QDateTime::fromString(lockedAtStr, Qt::ISODate);
    }

    const auto createdBy = objectFromAnyKey(event, "created_by", "createdBy");
    prediction.createdByName = userDisplayNameFromObject(createdBy);

    const auto lockedBy = objectFromAnyKey(event, "locked_by", "lockedBy");
    prediction.lockedByName = userDisplayNameFromObject(lockedBy);

    const auto endedBy = objectFromAnyKey(event, "ended_by", "endedBy");
    prediction.endedByName = userDisplayNameFromObject(endedBy);

    auto outcomesArray = event.value("outcomes").toArray();
    int outcomeCount = outcomesArray.size();
    for (int i = 0; i < outcomeCount; ++i)
    {
        auto o = outcomesArray[i].toObject();
        PredictionOutcome outcome;
        outcome.id = o.value("id").toString();
        outcome.title = o.value("title").toString();
        outcome.totalPoints = o.value("total_points").toInteger();
        outcome.totalUsers = o.value("total_users").toInt();

        if (outcomeCount == 2)
        {
            outcome.color = (i == 0) ? "BLUE" : "PINK";
        }
        else if (outcomeCount == 3)
        {
            if (i == 0)
                outcome.color = "BLUE";
            else if (i == 1)
                outcome.color = "PINK";
            else
                outcome.color = "GREEN";
        }
        else
        {
            outcome.color = "BLUE";
        }

        // Override with server-provided color if available
        auto serverColor = o.value("color").toString();
        if (!serverColor.isEmpty())
        {
            outcome.color = serverColor;
        }

        // Parse top predictors (for crown icon)
        auto topPredictors = o.value("top_predictors").toArray();
        if (!topPredictors.isEmpty())
        {
            auto top = topPredictors[0].toObject();
            outcome.topPoints = top.value("points").toVariant().toLongLong();
            outcome.topPredictorName =
                top.value("user_display_name").toString();
            if (outcome.topPredictorName.isEmpty())
            {
                outcome.topPredictorName = top.value("user_name").toString();
            }
        }

        prediction.outcomes.push_back(std::move(outcome));
    }

    const auto systemMessageKind =
        predictionSystemMessageKind(type, prediction);
    const auto systemMessageKey =
        predictionSystemMessageKey(systemMessageKind, prediction);
    if (getSettings()->showPredictionSystemMessages &&
        !systemMessageKind.isEmpty() &&
        systemMessageKey != this->lastPredictionSystemMessageKey_)
    {
        this->lastPredictionSystemMessageKey_ = systemMessageKey;
        if (systemMessageKind == "created")
        {
            addChannelNotice(
                *this, Message::ChannelNotice::Prediction,
                uiText(QString("%1 created a prediction: \"%2\""))
                    .arg(predictionActorOrFallback(prediction.createdByName),
                         prediction.title));
        }
        else if (systemMessageKind == "locked")
        {
            addChannelNotice(
                *this, Message::ChannelNotice::Prediction,
                uiText(QString("%1 locked the prediction"))
                    .arg(predictionActorOrFallback(prediction.lockedByName)));
        }
        else if (systemMessageKind == "canceled")
        {
            addChannelNotice(
                *this, Message::ChannelNotice::Prediction,
                uiText(QString("%1 deleted and refunded the prediction"))
                    .arg(predictionActorOrFallback(prediction.endedByName)));
        }
        else if (systemMessageKind == "resolved")
        {
            const auto winnerTitle = predictionWinnerTitle(prediction);
            if (winnerTitle.isEmpty())
            {
                addChannelNotice(
                    *this, Message::ChannelNotice::Prediction,
                    uiText(QString("%1 paid out the prediction"))
                        .arg(predictionActorOrFallback(prediction.endedByName)));
            }
            else
            {
                addChannelNotice(
                    *this, Message::ChannelNotice::Prediction,
                    uiText(QString("%1 paid out the prediction: \"%2\" won"))
                        .arg(predictionActorOrFallback(prediction.endedByName),
                             winnerTitle));
            }
        }
    }

    if (systemMessageKind == "canceled")
    {
        this->setActivePrediction(std::nullopt);
        return;
    }

    {
        auto cur = this->activePrediction_.access();
        if (cur->has_value() && (*cur)->id == prediction.id &&
            (*cur)->selfPoints > 0)
        {
            prediction.selfPoints = (*cur)->selfPoints;
            prediction.selfOutcomeId = (*cur)->selfOutcomeId;
            prediction.selfResult = (*cur)->selfResult;
            prediction.selfPointsWon = (*cur)->selfPointsWon;
        }
    }

    if (prediction.status == "RESOLVED")
    {
        this->announceOwnPredictionResult(prediction);
    }
    this->setActivePrediction(std::move(prediction));
}

std::optional<qlonglong> TwitchChannel::predictionPayout(
    const PredictionEvent &prediction)
{
    if (prediction.selfResult == "WIN" && prediction.selfPointsWon > 0)
    {
        return prediction.selfPointsWon;
    }
    if (prediction.selfResult == "LOSE")
    {
        return 0;
    }
    if (prediction.selfPoints <= 0 || prediction.status != "RESOLVED" ||
        prediction.winningOutcomeId.isEmpty() ||
        prediction.selfOutcomeId.isEmpty())
    {
        return std::nullopt;
    }
    if (prediction.selfOutcomeId != prediction.winningOutcomeId)
    {
        return 0;
    }
    qlonglong total = 0;
    qlonglong winner = 0;
    for (const auto &outcome : prediction.outcomes)
    {
        total += outcome.totalPoints;
        if (outcome.id == prediction.winningOutcomeId)
        {
            winner = outcome.totalPoints;
        }
    }
    if (winner <= 0)
    {
        return std::nullopt;
    }
    // the winners split the whole pool by their share of the winning side
    return qlonglong(double(prediction.selfPoints) * double(total) /
                     double(winner));
}

void TwitchChannel::announceOwnPredictionResult(
    const PredictionEvent &prediction)
{
    if (prediction.id.isEmpty() || prediction.selfPoints <= 0 ||
        this->ownPredictionResultShownFor_ == prediction.id ||
        !getSettings()->showPredictionSystemMessages)
    {
        return;
    }
    const bool refunded = prediction.selfResult == u"REFUND";
    const auto payout = refunded ? std::optional<qlonglong>(prediction.selfPoints)
                                 : predictionPayout(prediction);
    if (!payout)
    {
        return;
    }
    this->ownPredictionResultShownFor_ = prediction.id;
    const QLocale locale(activeUiLanguage());
    if (refunded)
    {
        addChannelNotice(*this, Message::ChannelNotice::PredictionRefund,
                         uiText("Prediction refunded · Channel points: +%1")
                             .arg(locale.toString(*payout)));
    }
    else if (*payout > 0)
    {
        const auto profit = *payout - prediction.selfPoints;
        addChannelNotice(*this, Message::ChannelNotice::PredictionWon,
                         uiText("Prediction won · Payout: %1 (+%2)")
                             .arg(locale.toString(*payout),
                                  locale.toString(std::max<qlonglong>(0, profit))));
    }
    else
    {
        addChannelNotice(*this, Message::ChannelNotice::PredictionLost,
                         uiText("Prediction lost · Channel points: −%1")
                             .arg(locale.toString(prediction.selfPoints)));
    }
}

void TwitchChannel::handlePredictionUserEvent(const QJsonObject &payload)
{
    assertInGuiThread();

    const auto topic = payload.value("topic").toString();
    if (!topic.isEmpty() && !this->predictionStakeAccountId_.isEmpty() &&
        topic != QStringLiteral("predictions-user-v1.") + this->predictionStakeAccountId_)
    {
        return;
    }

    const auto type = payload.value("type").toString();
    const auto bet =
        payload.value("data").toObject().value("prediction").toObject();
    const auto eventId = bet.value("event_id").toString();
    if (eventId.isEmpty())
    {
        return;
    }

    std::optional<PredictionEvent> current;
    {
        auto locked = this->activePrediction_.accessConst();
        if (locked->has_value() && (*locked)->id == eventId)
        {
            current = **locked;
        }
    }

    const auto points = bet.value("points").toInteger();
    const auto outcomeId = bet.value("outcome_id").toString();
    const auto result = bet.value("result").toObject();
    const auto resultType = result.value("type").toString();

    if (current)
    {
        // a bet made on the website or another device shows here too
        const auto previousPoints = current->selfPoints;
        const auto previousOutcome = current->selfOutcomeId;
        if (points > 0 && points <= std::numeric_limits<int>::max())
        {
            if (type == "prediction-result" ||
                (!outcomeId.isEmpty() && current->selfOutcomeId != outcomeId))
            {
                current->selfPoints = int(points);
            }
            else
            {
                current->selfPoints = std::max(current->selfPoints, int(points));
            }
        }
        if (!outcomeId.isEmpty())
        {
            current->selfOutcomeId = outcomeId;
        }
        if (type == "prediction-result" && !resultType.isEmpty())
        {
            current->selfResult = resultType;
            current->selfPointsWon = result.value("points_won").toInteger();
        }
        this->announceOwnPredictionResult(*current);
        if (type == "prediction-made" &&
            (previousPoints != current->selfPoints ||
             previousOutcome != current->selfOutcomeId))
        {
            this->rememberPredictionStake(*current);
        }
        this->setActivePrediction(std::move(current));
        return;
    }

    // the prediction is already gone from here: still say how it went
    if (type == "prediction-result" &&
        (resultType == "WIN" || resultType == "LOSE" || resultType == "REFUND"))
    {
        PredictionEvent gone;
        gone.id = eventId;
        gone.selfPoints = int(points);
        gone.selfOutcomeId = outcomeId;
        gone.selfResult = resultType;
        gone.selfPointsWon = result.value("points_won").toInteger();
        this->announceOwnPredictionResult(gone);
    }
}

void TwitchChannel::confirmPredictionBet(const QString &eventId,
                                         const QString &outcomeId,
                                         int expectedTotal)
{
    assertInGuiThread();

    if (eventId.isEmpty() || outcomeId.isEmpty() || expectedTotal <= 0)
    {
        return;
    }

    PredictionEvent updated;
    {
        auto current = this->accessPrediction();
        if (!*current || (*current)->id != eventId ||
            ((*current)->status != "ACTIVE" && (*current)->status != "LOCKED") ||
            !(*current)->selfResult.isEmpty() ||
            (!(*current)->selfOutcomeId.isEmpty() &&
             (*current)->selfOutcomeId != outcomeId))
        {
            return;
        }

        if ((*current)->selfPoints >= expectedTotal &&
            (*current)->selfOutcomeId == outcomeId)
        {
            return;
        }
        updated = **current;
    }

    // Twitch may have sent the absolute stake on PubSub before the mutation
    // reply. Apply only the floor calculated before sending the wager.
    updated.selfPoints = std::max(updated.selfPoints, expectedTotal);
    updated.selfOutcomeId = outcomeId;
    this->rememberPredictionStake(updated);
    this->setActivePrediction(std::move(updated));
}

void TwitchChannel::placePredictionBet(
    const QString &eventId, const QString &outcomeId, int points,
    const MoltorinoAuthToken &auth, std::function<void()> successCallback,
    std::function<void(const QString &)> failureCallback)
{
    assertInGuiThread();

    if (this->predictionBetInFlight_)
    {
        failureCallback(uiText("A prediction bet is already being submitted."));
        return;
    }

    this->setPredictionStakeAccount(auth.userId);
    int baseline = 0;
    {
        auto current = this->accessPrediction();
        if (*current && (*current)->id == eventId &&
            (*current)->status == "ACTIVE" && (*current)->selfResult.isEmpty() &&
            ((*current)->selfOutcomeId.isEmpty() ||
             (*current)->selfOutcomeId == outcomeId))
        {
            baseline = std::max((*current)->selfPoints, 0);
        }
        else
        {
            baseline = -1;
        }
    }
    if (baseline < 0 || eventId.isEmpty() || outcomeId.isEmpty() || points <= 0 ||
        !auth.hasToken())
    {
        failureCallback(uiText("This prediction is no longer open for betting."));
        return;
    }

    const auto expectedTotal = int(std::min(
        qint64(baseline) + points, qint64(std::numeric_limits<int>::max())));
    const auto account = getApp()->getAccounts()->twitch.getCurrent();
    const auto identity = this->channelPointsIdentityGeneration_.load();
    const auto weak = this->weak_from_this();
    this->predictionBetInFlight_ = true;

    auto finish = [weak, account, identity, token = auth.token, eventId, outcomeId,
                   expectedTotal, success = std::move(successCallback),
                   failure = std::move(failureCallback)](
                      const std::optional<QString> &error) {
        auto channel = std::dynamic_pointer_cast<TwitchChannel>(weak.lock());
        if (!channel || isAppAboutToQuit())
        {
            return;
        }

        channel->predictionBetInFlight_ = false;
        if (identity != channel->channelPointsIdentityGeneration_.load() ||
            account != getApp()->getAccounts()->twitch.getCurrent() ||
            token != MoltorinoAuth::resolveCurrentUserToken().token)
        {
            failure(uiText("The account changed before the prediction was confirmed."));
            return;
        }
        if (error)
        {
            failure(*error);
            return;
        }

        channel->confirmPredictionBet(eventId, outcomeId, expectedTotal);
        // The user points stream may already contain the post-bet balance.
        channel->refreshChannelPointsIfStale(true);
        success();
    };

    TwitchGql::makePrediction(
        eventId, outcomeId, points, auth.token,
        [finish] {
            runInGuiThread([finish] { finish(std::nullopt); });
        },
        [finish](const QString &error) {
            runInGuiThread([finish, error] { finish(error); });
        });
}

void TwitchChannel::handlePollUpdate(const QJsonObject &payload)
{
    assertInGuiThread();

    const auto type = payload.value("type").toString();
    const auto data = payload.value("data").toObject();
    auto poll = data.value("poll").toObject();
    if (poll.isEmpty())
    {
        poll = data;
    }

    auto emitPollSystemMessages = [this](const QString &messageType,
                                         const PollEvent &pollEvent) {
        const auto systemMessageKind =
            pollSystemMessageKind(messageType, pollEvent);
        const auto systemMessageKey =
            pollSystemMessageKey(systemMessageKind, pollEvent);
        if (!getSettings()->showPredictionSystemMessages ||
            systemMessageKind.isEmpty())
        {
            return;
        }

        if (systemMessageKind == "created")
        {
            this->tryEmitPollCreatedSystemMessage(pollEvent);
            return;
        }

        if (systemMessageKey == this->lastPollSystemMessageKey_)
        {
            return;
        }

        this->lastPollSystemMessageKey_ = systemMessageKey;
        if (systemMessageKind == "completed")
        {
            const auto actor = predictionActorOrFallback(pollEvent.endedByName);
            const auto winnerTitle = pollWinnerTitle(pollEvent);
            if (winnerTitle.isEmpty())
            {
                addChannelNotice(
                    *this, Message::ChannelNotice::Poll,
                    uiText(QString("%1 ended the poll: \"%2\""))
                        .arg(actor, pollEvent.title));
            }
            else
            {
                addChannelNotice(
                    *this, Message::ChannelNotice::Poll,
                    uiText(QString("%1 ended the poll: \"%2\" won"))
                        .arg(actor, winnerTitle));
            }
        }
        else if (systemMessageKind == "terminated")
        {
            addChannelNotice(
                *this, Message::ChannelNotice::Poll,
                uiText(QString("%1 ended the poll early"))
                    .arg(predictionActorOrFallback(pollEvent.endedByName)));
        }
        else if (systemMessageKind == "archived")
        {
            addChannelNotice(
                *this, Message::ChannelNotice::Poll,
                uiText(QString("%1 archived the poll"))
                    .arg(predictionActorOrFallback(pollEvent.endedByName)));
        }
    };

    auto finishCurrentPoll = [this, &poll, &type, &emitPollSystemMessages] {
        std::optional<PollEvent> currentPoll;
        {
            auto locked = this->activePoll_.accessConst();
            if (locked->has_value())
            {
                currentPoll = **locked;
            }
        }

        if (!currentPoll)
        {
            this->setActivePoll(std::nullopt);
            return;
        }

        auto status = poll.value("status").toString();
        if (status.isEmpty())
        {
            status = "COMPLETED";
        }
        currentPoll->status = status;
        currentPoll->remainingDurationMilliseconds = 0;
        currentPoll->endsAt = QDateTime::currentDateTimeUtc();

        const auto endedBy = objectFromAnyKey(poll, "ended_by", "endedBy");
        const auto endedByName = userDisplayNameFromObject(endedBy);
        if (!endedByName.isEmpty())
        {
            currentPoll->endedByName = endedByName;
        }

        emitPollSystemMessages(type, *currentPoll);

        const bool needsEndedByBackfill =
            type == "POLL_END" &&
            (status.compare("TERMINATED", Qt::CaseInsensitive) == 0 ||
             status.compare("ARCHIVED", Qt::CaseInsensitive) == 0) &&
            currentPoll->endedByName.isEmpty();

        this->setActivePoll(std::move(currentPoll));

        if (needsEndedByBackfill)
        {
            this->refreshPollIfStale(true);
        }
    };

    if (poll.isEmpty())
    {
        if (type == "POLL_END")
        {
            finishCurrentPoll();
            return;
        }

        qCWarning(chatterinoTwitch)
            << "[Polls] Ignoring malformed PubSub payload for"
            << this->getName() << "type:" << type;
        return;
    }

    PollEvent event;
    event.id = poll.value("poll_id").toString();
    if (event.id.isEmpty())
    {
        event.id = poll.value("id").toString();
    }
    event.title = poll.value("title").toString();
    event.status = poll.value("status").toString();
    if (event.status.isEmpty())
    {
        event.status = (type == "POLL_END") ? "COMPLETED" : "ACTIVE";
    }
    event.remainingDurationMilliseconds =
        poll.value("remaining_duration_milliseconds")
            .toInt(poll.value("remainingDurationMilliseconds").toInt());
    event.createdAt = parseIsoDateTime(poll.value("created_at"));
    if (!event.createdAt.isValid())
    {
        event.createdAt = parseIsoDateTime(poll.value("createdAt"));
    }
    auto endsAt = parseIsoDateTime(poll.value("ends_at"));
    if (!endsAt.isValid())
    {
        endsAt = parseIsoDateTime(poll.value("endsAt"));
    }
    if (endsAt.isValid())
    {
        event.endsAt = endsAt;
        if (event.createdAt.isValid())
        {
            event.durationSeconds =
                std::max(0, int(event.createdAt.secsTo(*event.endsAt)));
        }
    }

    const auto settings = poll.value("settings").toObject();
    const auto pointsVotes =
        settings.value("channel_points_votes").toObject().isEmpty()
            ? settings.value("communityPointsVotes").toObject()
            : settings.value("channel_points_votes").toObject();
    event.channelPointsVotingEnabled =
        pointsVotes.value("isEnabled")
            .toBool(pointsVotes.value("is_enabled").toBool());
    event.pointsPerVote = pointsVotes.value("cost").toInt(
        pointsVotes.value("community_points_cost").toInt());

    const auto createdBy = objectFromAnyKey(poll, "created_by", "createdBy");
    event.createdByName = userDisplayNameFromObject(createdBy);

    const auto endedBy = objectFromAnyKey(poll, "ended_by", "endedBy");
    event.endedByName = userDisplayNameFromObject(endedBy);

    const auto topContributor =
        poll.value("top_channel_points_contributor").toObject();
    const auto topContributorName = userDisplayNameFromObject(topContributor);
    const auto topContribution =
        topContributor.value("contribution")
            .toInt(topContributor.value("amount").toInt());

    const auto choices = poll.value("choices").toArray();
    event.choices.reserve(size_t(choices.size()));
    for (const auto &choiceVal : choices)
    {
        const auto choiceObj = choiceVal.toObject();
        PollChoice choice;
        choice.id = choiceObj.value("choice_id").toString();
        if (choice.id.isEmpty())
        {
            choice.id = choiceObj.value("id").toString();
        }
        choice.title = choiceObj.value("title").toString();

        const auto votesObj = choiceObj.value("votes").toObject();
        choice.totalVotes = votesObj.value("total").toInt();
        choice.freeVotes = votesObj.value("base").toInt();
        choice.channelPointsVotes =
            votesObj.value("channel_points")
                .toInt(votesObj.value("communityPoints").toInt());
        choice.totalVoters = choiceObj.value("total_voters")
                                 .toInt(choiceObj.value("totalVoters").toInt());
        if (!topContributorName.isEmpty() && choice.channelPointsVotes > 0)
        {
            choice.topChannelPointsContribution = topContribution;
            choice.topChannelPointsContributorName = topContributorName;
        }

        event.totalVotes += choice.totalVotes;
        event.choices.push_back(std::move(choice));
    }

    if (event.id.isEmpty() || event.title.isEmpty() || event.choices.empty())
    {
        if (type == "POLL_END")
        {
            finishCurrentPoll();
            return;
        }

        qCWarning(chatterinoTwitch)
            << "[Polls] Ignoring incomplete PubSub payload for"
            << this->getName() << "type:" << type;
        return;
    }

    if (type == "POLL_END")
    {
        event.remainingDurationMilliseconds = 0;
        if (!event.endsAt.has_value() || !event.endsAt->isValid())
        {
            event.endsAt = QDateTime::currentDateTimeUtc();
        }
    }

    emitPollSystemMessages(type, event);

    const bool needsCreatorBackfill =
        type == "POLL_CREATE" && event.createdByName.isEmpty();
    const bool needsEndedByBackfill =
        type == "POLL_END" &&
        (event.status.compare("TERMINATED", Qt::CaseInsensitive) == 0 ||
         event.status.compare("ARCHIVED", Qt::CaseInsensitive) == 0) &&
        event.endedByName.isEmpty();

    this->setActivePoll(std::move(event));

    if (needsCreatorBackfill || needsEndedByBackfill)
    {
        this->refreshPollIfStale(true);
    }
}

void TwitchChannel::handleRaidUpdate(const QJsonObject &payload)
{
    assertInGuiThread();

    const auto topic = payload.value("topic").toString();
    if (topic != QStringLiteral("raid.%1").arg(this->roomId()))
    {
        return;
    }

    auto raid = payload.value("raid").toObject();
    if (raid.isEmpty())
    {
        raid = payload.value("data").toObject().value("raid").toObject();
    }
    if (raid.isEmpty())
    {
        return;
    }

    const auto type = payload.value("type").toString();
    if (type == u"raid_go_v2" || type == u"raid_cancel_v2")
    {
        const auto id = raid.value("id").toString();
        bool active = false;
        QString target;
        {
            auto locked = this->activeRaid_.accessConst();
            active = locked->has_value() &&
                     (id.isEmpty() || (**locked).id == id);
            if (active)
            {
                target = (**locked).targetLogin;
            }
        }
        if (target.isEmpty())
        {
            target = raid.value("target_login")
                         .toString(raid.value("targetLogin").toString());
        }
        if (active)
        {
            this->clearActiveRaid();
        }
        if (type == u"raid_go_v2" && !target.isEmpty() &&
            target.compare(this->getName(), Qt::CaseInsensitive) != 0)
        {
            this->raidWent.invoke(target.toLower());
        }
        return;
    }

    const auto sourceId =
        raid.value("source_id").toString(raid.value("sourceID").toString());
    if (!sourceId.isEmpty() && sourceId != this->roomId())
    {
        return;
    }

    RaidEvent event;
    event.id = raid.value("id").toString();
    event.sourceId = sourceId.isEmpty() ? this->roomId() : sourceId;
    event.targetId =
        raid.value("target_id").toString(raid.value("targetID").toString());
    event.targetLogin = raid.value("target_login")
                            .toString(raid.value("targetLogin").toString());
    event.targetDisplayName =
        raid.value("target_display_name")
            .toString(
                raid.value("targetDisplayName").toString(event.targetLogin));
    event.targetProfileImage =
        raid.value("target_profile_image")
            .toString(raid.value("targetProfileImage").toString());
    event.viewerCount = int(std::max<qint64>(
        0, parseJsonInteger(raid.value("viewer_count").isUndefined()
                                ? raid.value("viewerCount")
                                : raid.value("viewer_count"))));
    event.forceRaidNowSeconds =
        int(parseJsonInteger(raid.value("force_raid_now_seconds").isUndefined()
                                 ? raid.value("forceRaidNowSeconds")
                                 : raid.value("force_raid_now_seconds")));
    if (event.forceRaidNowSeconds <= 0)
    {
        event.forceRaidNowSeconds = 90;
    }

    const auto createdAt =
        parseJsonInteger(raid.value("raid_created_at").isUndefined()
                             ? raid.value("raidCreatedAt")
                             : raid.value("raid_created_at"));
    if (createdAt > 0)
    {
        event.raidCreatedAt = QDateTime::fromSecsSinceEpoch(createdAt, Qt::UTC);
    }
    event.receivedAt = QDateTime::currentDateTimeUtc();

    if (!event.raidCreatedAt.isValid())
    {
        auto locked = this->activeRaid_.accessConst();
        if (locked->has_value() && (**locked).id == event.id)
        {
            event.raidCreatedAt = (**locked).raidCreatedAt;
            if ((**locked).receivedAt.isValid())
            {
                event.receivedAt = (**locked).receivedAt;
            }
        }
    }

    if (event.id.isEmpty() || event.targetId.isEmpty())
    {
        return;
    }

    if (!this->locallyClearedRaidId_.isEmpty())
    {
        const auto elapsedMs = this->locallyClearedRaidAt_.isValid()
                                   ? this->locallyClearedRaidAt_.msecsTo(
                                         QDateTime::currentDateTimeUtc())
                                   : LOCALLY_CLEARED_RAID_SUPPRESSION_MS;
        if (event.id == this->locallyClearedRaidId_ && elapsedMs >= 0 &&
            elapsedMs < LOCALLY_CLEARED_RAID_SUPPRESSION_MS)
        {
            return;
        }

        this->locallyClearedRaidId_.clear();
        this->locallyClearedRaidAt_ = QDateTime();
    }

    this->setActiveRaid(std::move(event));
}

void TwitchChannel::handleUserPointsUpdate(const QJsonObject &payload,
                                           const QString &observedAccountId)
{
    assertInGuiThread();
    if (!getSettings()->enableChannelPointsDisplay)
    {
        return;
    }

    const QString type = payload.value("type").toString();

    if (type != "points-earned" && type != "points-spent")
    {
        return;
    }

    const auto dataValue = payload.value("data");
    if (!dataValue.isObject())
    {
        qCWarning(chatterinoTwitch)
            << "[Points] Ignoring malformed PubSub payload for"
            << this->getName() << "type:" << type << "missing data object";
        return;
    }

    const auto data = dataValue.toObject();
    const auto balanceValue = data.value("balance");
    if (!balanceValue.isObject())
    {
        qCWarning(chatterinoTwitch)
            << "[Points] Ignoring malformed PubSub payload for"
            << this->getName() << "type:" << type << "missing balance object";
        return;
    }

    const auto balanceObj = balanceValue.toObject();
    QString channelId = balanceObj.value("channel_id").toString();
    if (channelId.isEmpty())
    {
        channelId = data.value("channel_id").toString();
    }
    if (channelId.isEmpty())
    {
        qCWarning(chatterinoTwitch)
            << "[Points] Ignoring PubSub payload for" << this->getName()
            << "type:" << type << "missing channel id";
        return;
    }
    if (channelId != this->roomId())
    {
        return;
    }

    const auto newBalance = balanceObj.value("balance").toInteger(-1);
    if (newBalance < 0)
    {
        qCWarning(chatterinoTwitch)
            << "[Points] Ignoring malformed PubSub payload for"
            << this->getName() << "type:" << type << "invalid integer balance";
        return;
    }

    const auto observedAt = QDateTime::currentDateTimeUtc();
    this->lastChannelPointsObservationAt_ = observedAt;
    this->lastChannelPointsUpdateAt_ = observedAt;
    ++this->channelPointsObservationRevision_;
    const bool hadError = !this->lastChannelPointsError_.isEmpty();
    this->lastChannelPointsError_.clear();
    ChannelPointsChartStore::enqueueSample(
        channelId, observedAccountId, newBalance, observedAt,
        [weak = this->weak_from_this()] {
            if (const auto channel = weak.lock(); channel && !isAppAboutToQuit())
            {
                static_cast<TwitchChannel &>(*channel).channelPointsChanged.invoke();
            }
        });
    if (this->channelPoints_.load() == newBalance)
    {
        if (hadError)
        {
            this->channelPointsChanged.invoke();
        }
        return;
    }

    qCDebug(chatterinoTwitch) << "[Points] PubSub update for" << this->getName()
                              << "type:" << type << "balance:" << newBalance;

    this->setChannelPointBalance(newBalance);
}

void TwitchChannel::refreshActivePrediction()
{
    auto account = getApp()->getAccounts()->twitch.getCurrent();
    if (!account)
    {
        return;
    }

    auto auth = MoltorinoAuth::resolveReadToken();
    if (!auth.hasToken())
    {
        qCDebug(chatterinoTwitch)
            << "[Predictions] Skipping active prediction fetch for"
            << this->getName() << "because no auth token is available";
        return;
    }

    if (this->predictionFetchInFlight_.exchange(true))
    {
        return;
    }

    this->setPredictionStakeAccount(auth.userId);
    const auto identity = this->channelPointsIdentityGeneration_.load();
    const auto weak = this->weak_from_this();
    this->lastPredictionRefreshAt_ = QDateTime::currentDateTimeUtc();

    qCDebug(chatterinoTwitch)
        << "[Predictions] Fetching active prediction for" << this->getName();

    TwitchGql::getActivePrediction(
        this->getName(), auth.token,
        [weak, identity](std::optional<PredictionEvent> prediction) {
            if (auto shared =
                    std::dynamic_pointer_cast<TwitchChannel>(weak.lock()))
            {
                shared->predictionFetchInFlight_.store(false);
            }
            runInGuiThread([weak, identity,
                            prediction = std::move(prediction)]() mutable {
                auto shared =
                    std::dynamic_pointer_cast<TwitchChannel>(weak.lock());
                if (!shared || shared->channelPointsIdentityGeneration_.load() != identity)
                {
                    return;
                }

                shared->lastPredictionUpdateAt_ =
                    QDateTime::currentDateTimeUtc();
                if (prediction)
                {
                    bool increased;
                    {
                        const auto cur = shared->activePrediction_.access();
                        if (*cur && (*cur)->id == prediction->id &&
                            ((*cur)->status == "RESOLVED" || (*cur)->status == "CANCELED" ||
                             ((*cur)->status == "LOCKED" && prediction->status == "ACTIVE")))
                            return;
                        increased = predictionStake::merge(*prediction, *cur);
                    }
                    if (increased && shared->predictionStakeRestoredFor_ == prediction->id)
                        shared->rememberPredictionStake(*prediction);

                    qCDebug(chatterinoTwitch)
                        << "[Predictions] Got active prediction:"
                        << prediction->title << "status:" << prediction->status;
                }
                else
                {
                    qCDebug(chatterinoTwitch)
                        << "[Predictions] No active prediction for"
                        << shared->getName();
                    // An empty active-events response is not a settlement
                    // event. Preserve the last confirmed locked/result view
                    // until an explicit cancellation or a new prediction.
                    const auto current = shared->accessPrediction();
                    if (*current && ((*current)->status == "LOCKED" ||
                                     (*current)->status == "RESOLVED"))
                    {
                        return;
                    }
                }
                shared->setActivePrediction(std::move(prediction));
            });
        },
        [weak](const QString &error) {
            auto shared = std::dynamic_pointer_cast<TwitchChannel>(weak.lock());
            if (!shared)
            {
                return;
            }

            shared->predictionFetchInFlight_.store(false);
            qCDebug(chatterinoTwitch)
                << "[Predictions] Failed to fetch active prediction for"
                << shared->getName() << ":" << error;
        });
}

void TwitchChannel::refreshPrediction(bool force)
{
    if (!getSettings()->enablePredictions)
    {
        return;
    }

    if (this->roomId().isEmpty())
    {
        return;
    }

    if (this->predictionFetchInFlight_.load())
    {
        return;
    }

    const auto now = QDateTime::currentDateTimeUtc();

    if (!force && this->lastPredictionUpdateAt_.isValid() &&
        this->lastPredictionUpdateAt_.msecsTo(now) < PREDICTION_STALE_AFTER_MS)
    {
        return;
    }

    if (!force && this->lastPredictionRefreshAt_.isValid() &&
        this->lastPredictionRefreshAt_.msecsTo(now) <
            PREDICTION_MIN_REFRESH_INTERVAL_MS)
    {
        return;
    }

    this->refreshActivePrediction();
}

void TwitchChannel::refreshActivePoll()
{
    auto account = getApp()->getAccounts()->twitch.getCurrent();
    if (!account)
    {
        return;
    }

    auto auth = MoltorinoAuth::resolveReadToken();
    if (!auth.hasToken())
    {
        qCDebug(chatterinoTwitch)
            << "[Polls] Skipping active poll fetch for" << this->getName()
            << "because no auth token is available";
        return;
    }

    if (this->pollFetchInFlight_.exchange(true))
    {
        return;
    }

    this->lastPollRefreshAt_ = QDateTime::currentDateTimeUtc();

    const auto weak = this->weak_from_this();
    TwitchGql::getActivePoll(
        this->getName(), auth.token,
        [weak](std::optional<PollEvent> poll) {
            runInGuiThread([weak, poll = std::move(poll)]() mutable {
                auto shared =
                    std::dynamic_pointer_cast<TwitchChannel>(weak.lock());
                if (!shared)
                {
                    return;
                }

                shared->pollFetchInFlight_.store(false);
                shared->lastPollUpdateAt_ = QDateTime::currentDateTimeUtc();
                shared->setActivePoll(std::move(poll));
            });
        },
        [weak](const QString &error) {
            auto shared = std::dynamic_pointer_cast<TwitchChannel>(weak.lock());
            if (!shared)
            {
                return;
            }

            shared->pollFetchInFlight_.store(false);
            qCDebug(chatterinoTwitch)
                << "[Polls] Failed to fetch active poll for"
                << shared->getName() << ':' << error;
        });
}

void TwitchChannel::refreshPollIfStale(bool force)
{
    if (!getSettings()->enablePolls)
    {
        return;
    }

    if (this->roomId().isEmpty())
    {
        return;
    }

    if (this->pollFetchInFlight_.load())
    {
        return;
    }

    const auto now = QDateTime::currentDateTimeUtc();

    if (!force && this->lastPollUpdateAt_.isValid() &&
        this->lastPollUpdateAt_.msecsTo(now) < POLL_STALE_AFTER_MS)
    {
        return;
    }

    if (!force && this->lastPollRefreshAt_.isValid() &&
        this->lastPollRefreshAt_.msecsTo(now) < POLL_MIN_REFRESH_INTERVAL_MS)
    {
        return;
    }

    this->refreshActivePoll();
}

void TwitchChannel::handleChatWarningPubSub(const QJsonObject &payload)
{
    assertInGuiThread();

    const auto data = payload.value("data").toObject();
    const auto channelId = data.value("channel_id").toString();
    if (channelId.isEmpty() || channelId != this->roomId())
    {
        return;
    }

    auto account = getApp()->getAccounts()->twitch.getCurrent();
    const auto targetId = data.value("target_id").toString();
    const auto auth = MoltorinoAuth::resolveCurrentUserToken();
    const auto expectedTargetId =
        auth.userId.isEmpty() ? (account ? account->getUserId() : QString())
                              : auth.userId;
    if (!targetId.isEmpty() &&
        (expectedTargetId.isEmpty() || targetId != expectedTargetId))
    {
        return;
    }

    const auto action = data.value("action").toString();
    if (action == "acknowledge_warning")
    {
        this->clearChatWarning();
        return;
    }

    if (action != "warn")
    {
        return;
    }

    ChatWarning warning;
    warning.id = data.value("id").toString();
    warning.channelId = channelId;
    warning.reason = data.value("reason").toString();
    warning.createdAt = QDateTime::currentDateTimeUtc();

    this->setActiveChatWarning(std::move(warning), true);
}

void TwitchChannel::handleChatWarningNotice()
{
    this->showPendingChatWarningIfVisible();

    auto auth = MoltorinoAuth::resolveCurrentUserToken();
    if (!auth.hasToken())
    {
        this->showChatWarningAuthFallback();
        return;
    }

    this->refreshChatWarningIfStale(true, true);
}

void TwitchChannel::refreshChatWarningIfStale(bool force, bool notifyOnError)
{
    if (this->roomId().isEmpty())
    {
        return;
    }

    if (this->chatWarningFetchInFlight_.load())
    {
        if (notifyOnError)
        {
            this->chatWarningFetchNotifyOnError_.store(true);
        }
        return;
    }

    auto account = getApp()->getAccounts()->twitch.getCurrent();
    if (!account || account->isAnon() || account->getUserId().isEmpty())
    {
        return;
    }

    const auto now = QDateTime::currentDateTimeUtc();
    if (!force && this->lastChatWarningUpdateAt_.isValid() &&
        this->lastChatWarningUpdateAt_.msecsTo(now) <
            CHAT_WARNING_STALE_AFTER_MS)
    {
        return;
    }

    if (!force && this->lastChatWarningRefreshAt_.isValid() &&
        this->lastChatWarningRefreshAt_.msecsTo(now) <
            CHAT_WARNING_MIN_REFRESH_INTERVAL_MS)
    {
        return;
    }

    auto auth = MoltorinoAuth::resolveCurrentUserToken();
    if (!auth.hasToken())
    {
        this->lastChatWarningRefreshAt_ = now;
        if (notifyOnError)
        {
            this->showChatWarningAuthFallback();
        }
        return;
    }

    if (this->chatWarningFetchInFlight_.exchange(true))
    {
        if (notifyOnError)
        {
            this->chatWarningFetchNotifyOnError_.store(true);
        }
        return;
    }
    this->chatWarningFetchNotifyOnError_.store(notifyOnError);
    this->lastChatWarningRefreshAt_ = now;

    const auto weak = this->weak_from_this();
    const auto targetUserId =
        auth.userId.isEmpty() ? account->getUserId() : auth.userId;
    TwitchGql::getChatWarningStatus(
        this->roomId(), targetUserId, auth.token,
        [weak](std::optional<ChatWarning> warning) mutable {
            runInGuiThread([weak, warning = std::move(warning)]() mutable {
                auto shared =
                    std::dynamic_pointer_cast<TwitchChannel>(weak.lock());
                if (!shared)
                {
                    return;
                }

                shared->chatWarningFetchInFlight_.store(false);
                const bool shouldNotify =
                    shared->chatWarningFetchNotifyOnError_.exchange(false);
                shared->lastChatWarningUpdateAt_ =
                    QDateTime::currentDateTimeUtc();
                if (warning)
                {
                    if (warning->channelId.isEmpty())
                    {
                        warning->channelId = shared->roomId();
                    }
                    shared->setActiveChatWarning(std::move(warning), true);
                }
                else
                {
                    shared->clearChatWarning();
                    if (shouldNotify)
                    {
                        shared->addSystemMessage(
                            chatWarningMissingDetailsText(shared->getName()));
                    }
                }
            });
        },
        [weak, notifyOnError](const QString &error) {
            runInGuiThread([weak, notifyOnError, error] {
                auto shared =
                    std::dynamic_pointer_cast<TwitchChannel>(weak.lock());
                if (!shared)
                {
                    return;
                }

                shared->chatWarningFetchInFlight_.store(false);
                const bool shouldNotify =
                    notifyOnError ||
                    shared->chatWarningFetchNotifyOnError_.exchange(false);
                if (shouldNotify)
                {
                    shared->addSystemMessage(
                        uiText("Failed to load warning: %1").arg(
                            uiText(normalizeMoltorinoAuthError("viewing Twitch warnings",
                                                               error))));
                }
            });
        });
}

void TwitchChannel::acknowledgeChatWarning()
{
    if (this->roomId().isEmpty())
    {
        return;
    }

    auto auth = MoltorinoAuth::resolveCurrentUserToken();
    if (!auth.hasToken())
    {
        this->showChatWarningAuthFallback();
        return;
    }

    if (this->chatWarningAckInFlight_.exchange(true))
    {
        return;
    }

    if (!this->shownChatWarningMessageId_.isEmpty())
    {
        this->disableMessage(this->shownChatWarningMessageId_);
        getApp()->getWindows()->repaintVisibleChatWidgets(this);
    }

    const auto weak = this->weak_from_this();
    TwitchGql::acknowledgeChatWarning(
        this->roomId(), auth.token,
        [weak] {
            runInGuiThread([weak] {
                auto shared =
                    std::dynamic_pointer_cast<TwitchChannel>(weak.lock());
                if (!shared)
                {
                    return;
                }

                shared->chatWarningAckInFlight_.store(false);
                shared->clearChatWarning();
            });
        },
        [weak](const QString &error) {
            runInGuiThread([weak, error] {
                auto shared =
                    std::dynamic_pointer_cast<TwitchChannel>(weak.lock());
                if (!shared)
                {
                    return;
                }

                shared->chatWarningAckInFlight_.store(false);
                shared->addSystemMessage(
                    uiText("Failed to acknowledge warning: %1").arg(
                        uiText(normalizeMoltorinoAuthError("acknowledging Twitch warnings",
                                                           error))));
                shared->showPendingChatWarningIfVisible();
            });
        });
}

void TwitchChannel::showPendingChatWarningIfVisible()
{
    assertInGuiThread();

    if (this->chatWarningAckInFlight_.load())
    {
        return;
    }

    if (!isChannelCurrentlyVisible(*this))
    {
        return;
    }

    std::optional<ChatWarning> warning;
    {
        auto locked = this->activeChatWarning_.accessConst();
        if (!locked->has_value())
        {
            return;
        }
        warning = **locked;
    }

    this->showChatWarningMessage(*warning);
}

void TwitchChannel::setActiveChatWarning(std::optional<ChatWarning> warning,
                                         bool showIfVisible)
{
    assertInGuiThread();

    if (warning)
    {
        if (warning->channelId.isEmpty())
        {
            warning->channelId = this->roomId();
        }
        warning->reason = sanitizeChatWarningReason(warning->reason);
        if (!warning->createdAt.isValid())
        {
            warning->createdAt = QDateTime::currentDateTimeUtc();
        }
    }

    {
        auto locked = this->activeChatWarning_.access();
        *locked = std::move(warning);
    }
    this->lastChatWarningUpdateAt_ = QDateTime::currentDateTimeUtc();

    if (showIfVisible)
    {
        this->showPendingChatWarningIfVisible();
    }
}

void TwitchChannel::clearChatWarning()
{
    assertInGuiThread();

    {
        auto locked = this->activeChatWarning_.access();
        *locked = std::nullopt;
    }
    this->lastChatWarningUpdateAt_ = QDateTime::currentDateTimeUtc();

    if (!this->shownChatWarningMessageId_.isEmpty())
    {
        this->disableMessage(this->shownChatWarningMessageId_);
        this->shownChatWarningMessageId_.clear();
        getApp()->getWindows()->repaintVisibleChatWidgets(this);
    }
}

void TwitchChannel::showChatWarningMessage(const ChatWarning &warning)
{
    assertInGuiThread();

    const auto messageId = chatWarningMessageId(warning);
    if (messageId == this->shownChatWarningMessageId_)
    {
        auto existing = this->findMessageByID(messageId);
        if (existing && !existing->flags.has(MessageFlag::Disabled))
        {
            getApp()->getWindows()->scrollToMessage(existing);
            return;
        }

        this->shownChatWarningMessageId_.clear();
    }

    if (!this->shownChatWarningMessageId_.isEmpty())
    {
        this->disableMessage(this->shownChatWarningMessageId_);
        getApp()->getWindows()->repaintVisibleChatWidgets(this);
    }

    this->addMessage(makeChatWarningMessage(*this, warning),
                     MessageContext::Original);
    this->shownChatWarningMessageId_ = messageId;
}

void TwitchChannel::showChatWarningAuthFallback()
{
    assertInGuiThread();

    const auto now = QDateTime::currentDateTimeUtc();
    if (this->lastChatWarningAuthPromptAt_.isValid() &&
        this->lastChatWarningAuthPromptAt_.msecsTo(now) <
            CHAT_WARNING_AUTH_PROMPT_COOLDOWN_MS)
    {
        return;
    }

    this->lastChatWarningAuthPromptAt_ = now;
    this->addSystemMessage(chatWarningAuthFallbackText(this->getName()));
}

void TwitchChannel::refreshChannelPointsIfStale(bool force)
{
    if (this->roomId().isEmpty())
    {
        return;
    }

    this->refreshLeadModStatus();

    if (this->channelPointsFetchInFlight_.load())
    {
        return;
    }

    const auto now = QDateTime::currentDateTimeUtc();

    if (!force && this->lastChannelPointsUpdateAt_.isValid() &&
        this->lastChannelPointsUpdateAt_.msecsTo(now) <
            CHANNEL_POINTS_STALE_AFTER_MS)
    {
        return;
    }

    if (!force && this->lastChannelPointsRefreshAt_.isValid() &&
        this->lastChannelPointsRefreshAt_.msecsTo(now) <
            CHANNEL_POINTS_MIN_REFRESH_INTERVAL_MS)
    {
        return;
    }

    this->refreshChannelPoints();
}

void TwitchChannel::refreshChannelPoints()
{
    this->requestChannelPoints(MoltorinoAuth::resolveCurrentUserToken(),
                               QDateTime::currentDateTimeUtc(), false);
}

bool TwitchChannel::isChannelPointsBackgroundRefreshDue(
    const QDateTime &now) const
{
    return !this->isAnonymous() && !this->roomId().isEmpty() &&
           channelpoints::backgroundRefreshDue(
               now, this->lastChannelPointsObservationAt_,
               this->lastChannelPointsRefreshAt_,
               this->channelPointsFetchInFlight_.load());
}

bool TwitchChannel::refreshChannelPointsInBackground(
    const MoltorinoAuthToken &auth, const QDateTime &now)
{
    // Never clear UI state or make requests for an ineligible channel just
    // because the background sweep visited it.
    if (isAppAboutToQuit() || !getSettings()->enableChannelPointsDisplay ||
        !this->isChannelPointsBackgroundRefreshDue(now) || !auth.hasToken() ||
        authTokenBelongsToChannel(auth, *this) ||
        (!authTokenHasKnownIdentity(auth) && this->isBroadcaster()))
    {
        return false;
    }
    return this->requestChannelPoints(auth, now, true);
}

bool TwitchChannel::requestChannelPoints(const MoltorinoAuthToken &auth,
                                        const QDateTime &now, bool background)
{
    auto clearUnavailablePoints = [this, now](bool resetRefreshGate = false,
                                              bool forceSignal = false) {
        this->channelPointsIdentityGeneration_.fetch_add(1);
        this->channelPointsFetchInFlight_.store(false);
        this->lastChannelPointsRefreshAt_ = now;
        const bool hadError = !this->lastChannelPointsError_.isEmpty();
        this->lastChannelPointsError_.clear();
        const auto previousBalance = this->channelPoints_.load();
        this->lastChannelPointsObservationAt_ = QDateTime();
        this->setChannelPointBalance(-1);
        if (resetRefreshGate)
        {
            this->lastChannelPointsRefreshAt_ = QDateTime();
            this->lastChannelPointsUpdateAt_ = QDateTime();
        }
        if (forceSignal || (previousBalance == -1 && hadError))
        {
            this->channelPointsChanged.invoke();
        }
    };

    if (!auth.hasToken())
    {
        clearUnavailablePoints();
        qCDebug(chatterinoTwitch)
            << "[Points] Skipping points fetch for" << this->getName()
            << "because no matching Twitch device login token is set";
        return false;
    }

    if (!authTokenHasKnownIdentity(auth) && this->isBroadcaster())
    {
        const bool wasInFlight =
            this->channelPointsFetchInFlight_.exchange(false);
        clearUnavailablePoints(true, wasInFlight);
        return false;
    }

    if (authTokenBelongsToChannel(auth, *this))
    {
        const bool wasInFlight =
            this->channelPointsFetchInFlight_.exchange(false);
        clearUnavailablePoints(true, wasInFlight);
        return false;
    }

    if (this->roomId().isEmpty())
    {
        return false;
    }

    if (this->channelPointsFetchInFlight_.exchange(true))
    {
        return false;
    }

    this->channelPointsChanged.invoke();

    this->lastChannelPointsRefreshAt_ = now;

    const auto weak = this->weak_from_this();
    const auto requestToken = auth.token;
    const auto requestChannelId = this->roomId();
    const auto generation = this->channelPointsIdentityGeneration_.load();
    const auto observationRevision = this->channelPointsObservationRevision_;

    TwitchGql::getChannelPoints(
        this->getName(), auth.token,
        [weak, requestToken, requestChannelId, generation, observationRevision, background](qint64 points, QString iconUrl) {
            runInGuiThread([weak, requestToken, requestChannelId, generation, observationRevision, background, points, iconUrl]() {
                auto shared = weak.lock();
                if (!shared || isAppAboutToQuit())
                {
                    return;
                }
                auto *channel = dynamic_cast<TwitchChannel *>(shared.get());
                if (!channel || channel->channelPointsIdentityGeneration_.load() != generation)
                {
                    return;
                }
                channel->channelPointsFetchInFlight_.store(false);
                if (background && !getSettings()->enableChannelPointsDisplay)
                {
                    channel->channelPointsChanged.invoke();
                    return;
                }
                const auto currentAuth =
                    MoltorinoAuth::resolveCurrentUserToken();
                if (!currentAuth.hasToken() ||
                    currentAuth.token != requestToken ||
                    channel->roomId() != requestChannelId)
                {
                    if (!background)
                        channel->refreshChannelPointsIfStale(true);
                    return;
                }

                // A points event received after this request is a newer
                // observation. Do not let a delayed response move its balance
                // or chart backwards, or record invalid values.
                if (points < 0 || channel->channelPointsObservationRevision_ != observationRevision)
                {
                    channel->channelPointsChanged.invoke();
                    return;
                }

                /*
                qCDebug(chatterinoTwitch)
                    << "[Points] Got" << points << "channel points for"
                    << channel->getName();
                */
                const auto observedAt = QDateTime::currentDateTimeUtc();
                channel->lastChannelPointsObservationAt_ = observedAt;
                ++channel->channelPointsObservationRevision_;
                ChannelPointsChartStore::enqueueSample(
                    requestChannelId, currentAuth.userId, points, observedAt,
                    [weak] {
                        if (const auto channel = weak.lock();
                            channel && !isAppAboutToQuit())
                        {
                            static_cast<TwitchChannel &>(*channel).channelPointsChanged.invoke();
                        }
                    });
                channel->setChannelPointBalance(points);
                channel->channelPointsIconUrl_ = iconUrl;
                channel->lastChannelPointsError_.clear();
                channel->channelPointsChanged.invoke();
            });
        },
        [weak, requestToken, requestChannelId, generation, observationRevision, background](const QString &error) {
            runInGuiThread([weak, requestToken, requestChannelId, generation, observationRevision, background, error]() {
                auto shared = weak.lock();
                if (!shared || isAppAboutToQuit())
                {
                    return;
                }
                auto *channel = dynamic_cast<TwitchChannel *>(shared.get());
                if (!channel || channel->channelPointsIdentityGeneration_.load() != generation)
                {
                    return;
                }
                channel->channelPointsFetchInFlight_.store(false);
                if (background && !getSettings()->enableChannelPointsDisplay)
                {
                    channel->channelPointsChanged.invoke();
                    return;
                }
                const auto currentAuth =
                    MoltorinoAuth::resolveCurrentUserToken();
                if (!currentAuth.hasToken() ||
                    currentAuth.token != requestToken ||
                    channel->roomId() != requestChannelId)
                {
                    if (!background)
                        channel->refreshChannelPointsIfStale(true);
                    return;
                }

                // Keep the last confirmed observation. A single failed
                // request does not mean this whole interval was missing.
                if (channel->channelPointsObservationRevision_ != observationRevision)
                {
                    channel->channelPointsChanged.invoke();
                    return;
                }
                channel->lastChannelPointsError_ = normalizeMoltorinoAuthError(
                    "loading channel points", error);
                qCWarning(chatterinoTwitch)
                    << "[Points] Failed to fetch points for"
                    << channel->getName() << ':' << error;
                channel->channelPointsChanged.invoke();
            });
        });
    return true;
}

qint64 TwitchChannel::channelPointBalance() const
{
    return this->channelPoints_.load();
}

const QString &TwitchChannel::channelPointsIconUrl() const
{
    return this->channelPointsIconUrl_;
}

bool TwitchChannel::isChannelPointsFetchInFlight() const
{
    return this->channelPointsFetchInFlight_.load();
}

bool TwitchChannel::shouldShowChannelPoints() const
{
    const auto auth = MoltorinoAuth::resolveCurrentUserToken();
    if (auth.hasToken() && authTokenHasKnownIdentity(auth))
    {
        return !authTokenBelongsToChannel(auth, *this);
    }

    return !this->isBroadcaster();
}

void TwitchChannel::setChannelPointBalance(qint64 balance)
{
    this->lastChannelPointsUpdateAt_ = QDateTime::currentDateTimeUtc();

    const qint64 previousBalance = this->channelPoints_.exchange(balance);
    if (previousBalance != balance)
    {
        this->channelPointsChanged.invoke();
    }
}

const std::vector<HelixMinimalUser> &
    TwitchChannel::getSharedChatSessionParticipants() const
{
    return this->sharedChatSessionParticipants_;
}

void TwitchChannel::probeSharedChatSession()
{
    auto now = QDateTime::currentDateTime();

    if (!this->nextSharedChatSessionUpdateTimer_.isActive() &&
        now >= this->nextSharedChatSessionProbe_)
    {
        this->nextSharedChatSessionProbe_ = now.addSecs(30);
        this->refreshSharedChatSessionState();
    }
}

void TwitchChannel::refreshSharedChatSessionState()
{
    getHelix()->getSharedChatSession(
        this->roomId(),
        [this,
         weak = this->weakFromThis()](const HelixSharedChatSession &session) {
            const auto self = weak.lock();
            if (!self)
            {
                return;
            }

            auto intervalSecs = std::clamp(
                getSettings()->sharedChatSessionRefreshInterval.getValue(), 5,
                999);
            this->nextSharedChatSessionUpdateTimer_.setInterval(intervalSecs *
                                                                1000);

            if (session.participantIds.empty())
            {
                // Allow immediate re-probe
                this->nextSharedChatSessionProbe_ =
                    QDateTime::currentDateTime();
                this->nextSharedChatSessionUpdateTimer_.stop();

                this->sharedChatSessionParticipants_.clear();
                this->sharedChatSessionParticipantIds_.clear();

                this->sharedChatStatusChanged.invoke({});

                return;
            }

            bool participantsDiffer =
                session.participantIds.size() - 1 !=
                this->sharedChatSessionParticipantIds_.size();
            if (!participantsDiffer)
            {
                for (const auto &broadcasterID : session.participantIds)
                {
                    if (this->roomId() == broadcasterID)
                    {
                        continue;
                    }

                    if (!this->sharedChatSessionParticipantIds_.contains(
                            broadcasterID))
                    {
                        participantsDiffer = true;
                        break;
                    }
                }
            }

            if (!participantsDiffer)
            {
                return;
            }

            getHelix()->fetchUsers(
                session.participantIds, {},
                [this, weak = this->weakFromThis()](const auto &users) {
                    const auto self = weak.lock();
                    if (!self)
                    {
                        return;
                    }

                    this->sharedChatSessionParticipants_.clear();
                    this->sharedChatSessionParticipantIds_.clear();

                    for (const auto &user : users)
                    {
                        if (user.id != this->roomId())
                        {
                            this->sharedChatSessionParticipantIds_.insert(
                                user.id);
                            this->sharedChatSessionParticipants_.push_back(
                                {user.id, user.login, user.displayName});
                        }
                    }

                    this->nextSharedChatSessionUpdateTimer_.start();

                    this->sharedChatStatusChanged.invoke(
                        this->sharedChatSessionParticipants_);
                },
                [] {
                    qCWarning(chatterinoTwitch) << "Failed to get user info";
                });
        },
        [](HelixGetSharedChatSessionError error, const QString &message) {
            QString errorMessage = "Failed to get shared chat session state: ";

            switch (error)
            {
                case HelixGetSharedChatSessionError::InvalidBroadcasterId: {
                    errorMessage += "Invalid broadcaster ID";
                }
                break;

                case HelixGetSharedChatSessionError::UserMissingScope: {
                    errorMessage +=
                        "Missing required scope. Re-login with your "
                        "account and try again.";
                }
                break;

                case HelixGetSharedChatSessionError::UserNotAuthorized: {
                    errorMessage +=
                        "you don't have permission to perform that action.";
                }
                break;

                case HelixGetSharedChatSessionError::Unknown: {
                    errorMessage += "Unknown error";
                }
                break;

                case HelixGetSharedChatSessionError::Forwarded: {
                    errorMessage += message;
                }
                break;
            }

            qCWarning(chatterinoTwitch) << errorMessage;
        });
}

}  // namespace chatterino
