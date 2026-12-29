// SPDX-FileCopyrightText: 2018 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "providers/twitch/AutoModeration.hpp"
#include "providers/twitch/LiveRestriction.hpp"
#ifdef NOCTIS_PUBLIC_RELAY
#    include "common/StartupDiagnostics.hpp"
#    include "widgets/helper/PublicBanMarkers.hpp"
#endif
#include "providers/twitch/EventReplyInput.hpp"
#include "providers/twitch/IrcMessageHandler.hpp"
#include "providers/twitch/AutomationEchoes.hpp"
#include "providers/twitch/WhisperHistory.hpp"

#include "Application.hpp"
#include "common/Channel.hpp"
#include "common/Common.hpp"
#include "common/QLogging.hpp"
#include "common/UiLanguage.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "controllers/ignores/IgnoreController.hpp"
#include "messages/Link.hpp"
#include "messages/Message.hpp"
#include "messages/MessageBuilder.hpp"
#include "messages/MessageColor.hpp"
#include "messages/MessageElement.hpp"
#include "messages/MessageSink.hpp"
#include "messages/MessageThread.hpp"
#include "providers/seventv/SeventvPersonalLookup.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "providers/twitch/TwitchAccountManager.hpp"
#include "providers/twitch/TwitchChannel.hpp"
#include "providers/twitch/LocalChatMute.hpp"
#include "providers/twitch/TwitchCommon.hpp"
#include "providers/twitch/TwitchHelpers.hpp"
#include "providers/twitch/TwitchIrcServer.hpp"
#include "providers/twitch/TwitchReadConnectionPool.hpp"
#include "providers/twitch/UserColor.hpp"
#include "singletons/Settings.hpp"
#include "singletons/StreamerMode.hpp"
#include "singletons/WindowManager.hpp"
#include "util/FormatTime.hpp"
#include "util/Helpers.hpp"
#include "util/IrcHelpers.hpp"

#include <IrcMessage>
#include <QHash>
#include <QLocale>
#include <QRegularExpression>
#include <QStringBuilder>

#include <algorithm>
#include <array>
#include <memory>

using namespace Qt::StringLiterals;

namespace {

using namespace chatterino;

// Message types below are the ones that might contain special user's message on USERNOTICE
const QSet<QString> SPECIAL_MESSAGE_TYPES{
    "sub",                 //
    "resub",               // resub messages
    "bitsbadgetier",       // bits badge upgrade
    "ritual",              // new viewer ritual
    "announcement",        // new mod announcement thing
    "modiversary",         // Mod anniversary.
    "socialsharingbadge",  // social media badge from sharing clips
};

/// MessageFlag::Subscription message types
/// This is duplicated with SUB_MESSAGE_TYPES in MessageBuilder.cpp until the `isSubscriptionMessage` parameter
/// in `MessageParseArgs` is no longer used for highlights.
const QSet<QString> SUB_MESSAGE_TYPES{
    "sub",    //
    "resub",  // resub messages
};

bool deleteActionTargetsMessage(const MessagePtr &message,
                                const QString &messageID)
{
    if (!message || messageID.isEmpty() ||
        !message->flags.has(MessageFlag::ModerationAction))
    {
        return false;
    }

    return std::any_of(message->elements.cbegin(), message->elements.cend(),
                       [&](const auto &element) {
                           const auto link = element->getLink();
                           return link.type == Link::JumpToMessage &&
                                  link.value == messageID;
                       });
}

bool hasDeleteActionForMessage(Channel *channel, const QString &messageID)
{
    if (messageID.isEmpty())
    {
        return false;
    }

    const auto messages = channel->getModerationSnapshot();
    return std::any_of(messages.cbegin(), messages.cend(), [&](const auto &m) {
        return deleteActionTargetsMessage(m, messageID);
    });
}

MessagePtr generateBannedMessage(bool confirmedBan)
{
    const auto linkColor = MessageColor(MessageColor::Link);
    const auto accountsLink = Link(Link::Reconnect, QString());
    const auto bannedText =
        confirmedBan
            ? QString("You were banned from this channel!")
            : QString(
                  "Your connection to this channel was unexpectedly dropped.");

    const auto reconnectPromptText =
        confirmedBan
            ? QString(
                  "If you believe you have been unbanned, try reconnecting.")
            : QString("Try reconnecting.");

    MessageBuilder builder;
    auto text = QString("%1 %2").arg(bannedText, reconnectPromptText);
    builder.message().messageText = text;
    builder.message().searchText = text;
    builder.message().flags.set(MessageFlag::System);

    builder.emplace<TimestampElement>();
    builder.emplace<TextElement>(bannedText, MessageElementFlag::Text,
                                 MessageColor::System);
    builder
        .emplace<TextElement>(reconnectPromptText, MessageElementFlag::Text,
                              linkColor)
        ->setLink(accountsLink);

    return builder.release();
}

int stripLeadingReplyMention(Communi::TagsRef tags, QString &content)
{
    if (!getSettings()->stripReplyMention)
    {
        return 0;
    }
    if (getSettings()->hideReplyContext)
    {
        // Never strip reply mentions if reply contexts are hidden
        return 0;
    }

    if (auto optDisplayName = tags.get("reply-parent-display-name"))
    {
        auto displayName = parseTagString(*optDisplayName);

        if (content.length() <= 1 + displayName.length())
        {
            // The reply contains no content
            return 0;
        }

        if (content.startsWith('@') &&
            content.at(1 + displayName.length()) == ' ' &&
            content.indexOf(displayName, 1) == 1)
        {
            int messageOffset = 1 + displayName.length() + 1;
            content.remove(0, messageOffset);
            return messageOffset;
        }
    }
    return 0;
}

void checkThreadSubscription(Communi::TagsRef tags, const QString &senderLogin,
                             std::shared_ptr<MessageThread> &thread)
{
    if (thread->subscribed() || thread->unsubscribed())
    {
        return;
    }

    if (getSettings()->autoSubToParticipatedThreads)
    {
        const auto &currentLogin =
            getApp()->getAccounts()->twitch.getCurrent()->getUserName();

        if (senderLogin == currentLogin)
        {
            thread->markSubscribed();
        }
        else if (auto optName = tags.get("reply-parent-user-login"))
        {
            if (*optName == currentLogin)
            {
                thread->markSubscribed();
            }
        }
    }
}

ChannelPtr channelOrEmptyByTarget(const QString &target,
                                  ITwitchIrcServer &server)
{
    QString channelName;
    if (!trimChannelName(target, channelName))
    {
        return Channel::getEmpty();
    }

    return server.getChannelOrEmpty(channelName);
}

QMap<QString, QString> parseBadges(const QString &badgesString)
{
    QMap<QString, QString> badges;

    for (const auto &badgeData : badgesString.split(','))
    {
        auto parts = badgeData.split('/');
        if (parts.length() != 2)
        {
            continue;
        }

        badges.insert(parts[0], parts[1]);
    }

    return badges;
}

struct ReplyContext {
    std::shared_ptr<MessageThread> thread;
    MessagePtr parent;
};

std::optional<ClearChatMessage> parseClearChatMessage(
    Communi::IrcMessage *message)
{
    // check parameter count
    if (message->parameters().length() < 1)
    {
        return std::nullopt;
    }

    // check if the chat has been cleared by a moderator
    if (message->parameters().length() == 1)
    {
        QString channelName;
        trimChannelName(message->parameter(0), channelName);

        return ClearChatMessage{
            .message = MessageBuilder::makeClearChatMessage(
                calculateMessageTime(message), {}, channelName),
            .disableAllMessages = true,
        };
    }

    // get username, duration and message of the timed out user
    QString username = message->parameter(1);
    QString durationInSeconds;
    QVariant v = message->tag("ban-duration");
    if (v.isValid())
    {
        durationInSeconds = v.toString();
    }

    auto timeoutMsg =
        MessageBuilder(timeoutMessage, username, durationInSeconds, false,
                       calculateMessageTime(message))
            .release();
    trimChannelName(message->parameter(0), timeoutMsg->channelName);
    timeoutMsg->timeoutUserID = message->tag("target-user-id").toString();

    return ClearChatMessage{.message = timeoutMsg,
                            .disableAllMessages = false,
                            .username = username};
}

/**
 * Parse a single IRC NOTICE message into a Chatterino message
 **/
/// "10 minutes", "1 week" in the UI language.
QString roomModeDuration(const QString &english)
{
    if (!activeUiLanguage().startsWith(u"ru"_s))
    {
        return english;
    }
    static const QRegularExpression part(
        uR"((\d+)\s*(minute|hour|day|week|month)s?)"_s,
        QRegularExpression::CaseInsensitiveOption);
    // one / few / many
    static const QHash<QString, std::array<QString, 3>> units{
        {u"minute"_s, {u"минута"_s, u"минуты"_s, u"минут"_s}},
        {u"hour"_s, {u"час"_s, u"часа"_s, u"часов"_s}},
        {u"day"_s, {u"день"_s, u"дня"_s, u"дней"_s}},
        {u"week"_s, {u"неделя"_s, u"недели"_s, u"недель"_s}},
        {u"month"_s, {u"месяц"_s, u"месяца"_s, u"месяцев"_s}},
    };
    QStringList parts;
    auto it = part.globalMatch(english);
    while (it.hasNext())
    {
        const auto match = it.next();
        const auto n = match.captured(1).toLongLong();
        const auto &forms = units.value(match.captured(2).toLower());
        const auto mod10 = n % 10;
        const auto mod100 = n % 100;
        const auto &form =
            mod10 == 1 && mod100 != 11 ? forms[0]
            : mod10 >= 2 && mod10 <= 4 && (mod100 < 12 || mod100 > 14)
                ? forms[1]
                : forms[2];
        parts.append(QString::number(n) + u' ' + form);
    }
    return parts.isEmpty() ? english : parts.join(u' ');
}

/// Room mode changes ("This room is now in slow mode..."): in the UI
/// language and marked for the purple box. nullptr for other notices.
MessagePtr roomModeNotice(Communi::IrcNoticeMessage *message)
{
    using Mode = Message::RoomMode;
    const auto id = message->tags().getOrEmpty("msg-id");
    const auto content = message->content();
    Mode mode = Mode::None;
    QString text;
    if (id == u"subs_on")
    {
        mode = Mode::Subscribers;
        text = uiText("This room is now in subscribers-only mode.");
    }
    else if (id == u"subs_off")
    {
        mode = Mode::Subscribers;
        text = uiText("This room is no longer in subscribers-only mode.");
    }
    else if (id == u"slow_on")
    {
        // This room is now in slow mode. You may send messages every 30 seconds.
        static const QRegularExpression seconds(uR"(every (\d+) second)"_s);
        const auto match = seconds.match(content);
        mode = Mode::Slow;
        text = match.hasMatch()
                   ? uiText("This room is now in slow mode. You may send "
                            "messages every %1 seconds.")
                         .arg(match.captured(1))
                   : uiText("This room is now in slow mode.");
    }
    else if (id == u"slow_off")
    {
        mode = Mode::Slow;
        text = uiText("This room is no longer in slow mode.");
    }
    else if (id == u"followers_on")
    {
        // This room is now in 10 minutes followers-only mode.
        static const QRegularExpression duration(
            uR"(now in (.+) followers-only)"_s);
        const auto match = duration.match(content);
        mode = Mode::Followers;
        text = match.hasMatch()
                   ? uiText("This room is now in %1 followers-only mode.")
                         .arg(roomModeDuration(match.captured(1)))
                   : uiText("This room is now in followers-only mode.");
    }
    else if (id == u"followers_on_zero")
    {
        mode = Mode::Followers;
        text = uiText("This room is now in followers-only mode.");
    }
    else if (id == u"followers_off")
    {
        mode = Mode::Followers;
        text = uiText("This room is no longer in followers-only mode.");
    }
    else if (id == u"emote_only_on")
    {
        mode = Mode::EmoteOnly;
        text = uiText("This room is now in emote-only mode.");
    }
    else if (id == u"emote_only_off")
    {
        mode = Mode::EmoteOnly;
        text = uiText("This room is no longer in emote-only mode.");
    }
    else if (id == u"r9k_on")
    {
        mode = Mode::UniqueChat;
        text = uiText("This room is now in unique-chat mode.");
    }
    else if (id == u"r9k_off")
    {
        mode = Mode::UniqueChat;
        text = uiText("This room is no longer in unique-chat mode.");
    }
    if (mode == Mode::None)
    {
        return nullptr;
    }
    MessageBuilder builder(systemMessage, text,
                           calculateMessageTime(message).time());
    builder->roomMode = mode;
    return builder.release();
}

MessagePtr parseNoticeMessage(Communi::IrcNoticeMessage *message)
{
    assert(message != nullptr);

    if (message->content().startsWith("Login auth", Qt::CaseInsensitive))
    {
        const auto linkColor = MessageColor(MessageColor::Link);
        const auto accountsLink = Link(Link::OpenAccountsPage, QString());
        const auto curUser = getApp()->getAccounts()->twitch.getCurrent();
        const auto expirationText = uiText("Login expired for user \"%1\"!")
                                        .arg(curUser->getUserName());
        const auto loginPromptText = uiText("Try adding your account again.");

        MessageBuilder builder;
        auto text = QString("%1 %2").arg(expirationText, loginPromptText);
        builder.message().messageText = text;
        builder.message().searchText = text;
        builder.message().flags.set(MessageFlag::System);
        builder.message().flags.set(MessageFlag::DoNotTriggerNotification);

        builder.emplace<TimestampElement>();
        builder.emplace<TextElement>(expirationText, MessageElementFlag::Text,
                                     MessageColor::System);
        builder
            .emplace<TextElement>(loginPromptText, MessageElementFlag::Text,
                                  linkColor)
            ->setLink(accountsLink);

        return builder.release();
    }

    if (message->content().startsWith("You are permanently banned "))
    {
        return {generateBannedMessage(true)};
    }

    if (message->tags().getOrEmpty("msg-id") == "msg_timedout")
    {
        bool durationOk = false;
        const auto duration = message->content().split(" ").value(5).toInt(&durationOk);
        QString remainingTime = durationOk ? formatUiTime(duration) : uiText("n/a");
        QString formattedMessage =
            uiText("You are timed out for %1.")
                .arg(remainingTime.isEmpty() ? uiText("0s") : remainingTime);

        return makeSystemMessage(formattedMessage,
                                 calculateMessageTime(message).time());
    }

    if (auto mode = roomModeNotice(message))
    {
        return mode;
    }

    const auto id = message->tags().getOrEmpty("msg-id");
    QString text = message->content();
    if (auto held = tryMakeAutoModHeldNotice(text, id,
                                            calculateMessageTime(message).time()))
    {
        return held;
    }
    if (id == "msg_duplicate")
        text = uiText("Your message was not sent because it is identical to the previous one you sent, less than 30 seconds ago.");
    else if (id == "msg_ratelimit")
        text = uiText("You are sending messages too quickly.");
    else if (id == "msg_subsonly")
        text = uiText("This room is in subscribers-only mode.");
    else if (id == "msg_emoteonly")
        text = uiText("This room is in emote-only mode.");
    else if (id == "msg_followersonly")
        text = uiText("This room is in followers-only mode.");
    else if (id == "msg_slowmode")
    {
        static const QRegularExpression seconds(uR"((\d+) seconds?)"_s);
        const auto match = seconds.match(text);
        if (match.hasMatch())
            text = uiText("Slow mode is enabled. You can send another message in %1 s.").arg(match.captured(1));
        else
            text = uiText("You are sending messages too quickly.");
    }
    // Preserve unrecognized Twitch notices verbatim.
    return makeSystemMessage(text,
                             calculateMessageTime(message).time());
}

// Only inspect Twitch service text, never chat or a subscriber's comment.
bool isHiddenRewardNotice(const QString &text)
{
    if (text.contains(u"chest"_s, Qt::CaseInsensitive))
    {
        static const QRegularExpression chest(
            uR"(^Opened a chest and got [0-9][0-9,]* emote(?:\(s\)|s)?[!.]?$)"_s,
            QRegularExpression::CaseInsensitiveOption);
        if (chest.match(parseTagString(text).trimmed()).hasMatch())
            return true;
    }
    if (!text.contains(u"drops"_s, Qt::CaseInsensitive))
        return false;
    static const QRegularExpression progress(
        uR"(^.+['’]s gift gave drops progress to [0-9][0-9,]* users?[!.]?$)"_s,
        QRegularExpression::CaseInsensitiveOption);
    return progress.match(parseTagString(text).trimmed()).hasMatch();
}

bool isWarningAcknowledgeNotice(const QString &text)
{
    return text.startsWith(
               "You received a Warning from a moderator in this channel.",
               Qt::CaseInsensitive) ||
           text.contains("Acknowledge the Warning at", Qt::CaseInsensitive);
}

bool isRaidCanceledNoticeText(const QString &text)
{
    const auto content = parseTagString(text).trimmed();
    return content.contains("raid has been canceled", Qt::CaseInsensitive) ||
           content.contains("raid has been cancelled", Qt::CaseInsensitive);
}

bool isRaidCanceledNotice(Communi::IrcNoticeMessage *message)
{
    return message != nullptr && isRaidCanceledNoticeText(message->content());
}

}  // namespace

namespace chatterino {

IrcMessageHandler &IrcMessageHandler::instance()
{
    static IrcMessageHandler instance;
    return instance;
}

void IrcMessageHandler::parseMessageInto(Communi::IrcMessage *message,
                                         MessageSink &sink,
                                         TwitchChannel *channel)
{
    auto command = message->command();

    if (command == u"PRIVMSG"_s)
    {
        parsePrivMessageInto(
            dynamic_cast<Communi::IrcPrivateMessage *>(message), sink, channel);
    }
    else if (command == u"USERNOTICE"_s)
    {
        parseUserNoticeMessageInto(message, sink, channel);
    }

    if (command == u"NOTICE"_s)
    {
        auto *notice = dynamic_cast<Communi::IrcNoticeMessage *>(message);
        if (notice && isHiddenRewardNotice(notice->content()))
            return;
        if (isRaidCanceledNotice(notice))
        {
            if (channel != nullptr)
            {
                channel->clearActiveRaid();
            }
            return;
        }
        if (notice != nullptr && channel != nullptr &&
            isWarningAcknowledgeNotice(notice->content()))
        {
            channel->handleChatWarningNotice();
            return;
        }

        auto parsed = parseNoticeMessage(notice);
        if (parsed && isRaidCanceledNoticeText(parsed->messageText))
        {
            if (channel != nullptr)
            {
                channel->clearActiveRaid();
            }
            return;
        }
        sink.addMessage(parsed, MessageContext::Original);
    }

    if (command == u"CLEARCHAT"_s)
    {
        auto cc = parseClearChatMessage(message);
        if (!cc)
        {
            return;
        }
        auto &clearChat = *cc;
        auto time = calculateMessageTime(message);
        if (clearChat.disableAllMessages)
        {
            sink.addOrReplaceClearChat(std::move(clearChat.message), time);
        }
        else
        {
            sink.addOrReplaceTimeout(std::move(clearChat.message), time);
        }
    }

    if (command == u"CLEARMSG"_s)
    {
        // check parameter count
        if (message->parameters().length() < 1)
        {
            return;
        }

        QString chanName;
        if (!trimChannelName(message->parameter(0), chanName))
        {
            return;
        }

        auto tags = message->tags();

        QString targetID = tags.getOrEmpty("target-msg-id");

        auto msg = sink.findMessageByID(targetID);
        if (msg == nullptr)
        {
            return;
        }

        msg->flags.set(MessageFlag::Disabled);
        msg->flags.set(MessageFlag::InvalidReplyTarget);
        if (!getSettings()->hideDeletionActions)
        {
            sink.addMessage(MessageBuilder::makeDeletionMessageFromIRC(
                                msg, calculateMessageTime(message)),
                            MessageContext::Original);
        }
    }
}

void IrcMessageHandler::handlePrivMessage(Communi::IrcPrivateMessage *message,
                                          ITwitchIrcServer &twitchServer)
{
    auto chan = channelOrEmptyByTarget(message->target(), twitchServer);
    if (chan->isEmpty())
    {
        return;
    }

    auto *twitchChannel = dynamic_cast<TwitchChannel *>(chan.get());
    if (!twitchChannel)
    {
        return;
    }

    const auto originTags = message->tags();
    const bool automatic = automationorigin::echoes().observe(
        originTags.getOrEmpty("room-id"), originTags.getOrEmpty("user-id"),
        originTags.getOrEmpty("reply-parent-msg-id"), originTags.getOrEmpty("id"),
        message->content(), originTags.getOrEmpty("client-nonce"));
    parsePrivMessageInto(message, *twitchChannel, twitchChannel, true);
    if (!automatic && !message->isAction() && !twitchChannel->isAnonymous())
    {
        if (const auto redemption = eventreply::fromRewardMessage(
                message->tags(), twitchChannel->roomId(), message->nick(),
                QDateTime::currentMSecsSinceEpoch()))
            eventreply::observe(*twitchChannel, *redemption);
    }

    // a 7TV personal set the EventAPI did not announce (yet)
    SeventvPersonalLookup::instance().noteChatter(
        message->tag("user-id").toString(), message->nick());
}

void IrcMessageHandler::parsePrivMessageInto(
    Communi::IrcPrivateMessage *message, MessageSink &sink,
    TwitchChannel *channel, bool live)
{
#ifdef NOCTIS_PUBLIC_RELAY
    if (live && channel)
        startupdiag::liveReceived(channel->getName());
#endif
    auto currentUser = getApp()->getAccounts()->twitch.getCurrent();
    auto isCurrentUser = message->tag("user-id") == currentUser->getUserId();
    auto shouldUpdateChannelFromMessage =
        isCurrentUser &&
        sink.sinkTraits().has(MessageSinkTrait::UpdateCurrentUserState);

    if (shouldUpdateChannelFromMessage)
    {
        auto badgesTag = message->tag("badges");
        if (badgesTag.isValid())
        {
            auto parsedBadges = parseBadges(badgesTag.toString());
            channel->setMod(parsedBadges.contains("moderator") ||
                            parsedBadges.contains("lead_moderator"));
            channel->setVIP(parsedBadges.contains("vip"));
            channel->setStaff(parsedBadges.contains("staff"));
        }

        // Our message is in the chat: the slow mode wait starts now (only for
        // messages that really went through; not for mods and VIPs).
        channel->setSendWait(0);
        channel->noteOwnMessageSent();
    }

    const auto content = unescapeZeroWidthJoiner(message->content());
    const bool isAction = message->isAction();
    IrcMessageHandler::addMessage(message, sink, channel, content,
                                  *getApp()->getTwitch(),
                                  {
                                      .isAction = isAction,
                                      .allowModeratorAutoReply = live,
                                  });
    if (live && channel && !isAction)
    {
        observeAutoModerationMessage(*channel, message->tags(), message->nick(),
                                     content);
    }
}

void IrcMessageHandler::handleRoomStateMessage(Communi::IrcMessage *message)
{
    const auto &tags = message->tags();

    // get Twitch channel
    QString chanName;
    if (!trimChannelName(message->parameter(0), chanName))
    {
        return;
    }
    auto chan = getApp()->getTwitch()->getChannelOrEmpty(chanName);

    auto *twitchChannel = dynamic_cast<TwitchChannel *>(chan.get());
    if (!twitchChannel)
    {
        return;
    }

    // room-id

    if (auto optRoomId = tags.get("room-id"))
    {
        twitchChannel->setRoomId(*std::move(optRoomId));
    }

    // Room modes
    {
        auto roomModes = *twitchChannel->accessRoomModes();

        if (auto value = tags.get("emote-only"))
        {
            roomModes.emoteOnly = *value == "1";
        }
        if (auto value = tags.get("subs-only"))
        {
            roomModes.submode = *value == "1";
        }
        if (auto value = tags.get("slow"))
        {
            roomModes.slowMode = value->toInt();
        }
        if (auto value = tags.get("r9k"))
        {
            roomModes.r9k = *value == "1";
        }
        if (auto value = tags.get("followers-only"))
        {
            roomModes.followerOnly = value->toInt();
        }
        twitchChannel->setRoomModes(roomModes);
    }

    twitchChannel->roomModesChanged.invoke();
}

void IrcMessageHandler::handleClearChatMessage(Communi::IrcMessage *message)
{
    auto cc = parseClearChatMessage(message);
    if (!cc)
    {
        return;
    }
    auto &clearChat = *cc;

    QString chanName;
    if (!trimChannelName(message->parameter(0), chanName))
    {
        return;
    }

    // get channel
    auto chan = getApp()->getTwitch()->getChannelOrEmpty(chanName);

    if (chan->isEmpty())
    {
        qCDebug(chatterinoTwitch)
            << "[IrcMessageHandler::handleClearChatMessage] Twitch channel"
            << chanName << "not found";
        return;
    }

    if (auto *tc = dynamic_cast<TwitchChannel *>(chan.get()))
        observeAutoModerationTimeout(*tc, message->tags());
    auto time = calculateMessageTime(message);
    // chat has been cleared by a moderator
    if (clearChat.disableAllMessages)
    {
        chan->disableAllMessages();
        chan->addOrReplaceClearChat(std::move(clearChat.message), time);
    }
    else
    {
        // Set send wait timer when the user is timed out
        const auto current = getApp()->getAccounts()->twitch.getCurrent();
        const auto currentUsername = current->getUserName();
        const auto targetId = message->tag("target-user-id").toString();
#ifdef NOCTIS_PUBLIC_RELAY
        if (!message->tags().has("historical") && !message->tags().has("source-room-id") &&
            !message->tags().has("ban-duration") && !getApp()->isTest())
            publicBanMarkers().observeChange(targetId);
#endif
        if (const auto *tc = dynamic_cast<TwitchChannel *>(chan.get());
            tc && tc->hasModRights() && !current->isAnon() &&
            !message->tags().has("historical") && !message->tags().has("source-room-id") &&
            message->tag("room-id").toString() == tc->roomId())
        {
            const auto sent = QDateTime::fromMSecsSinceEpoch(
                message->tag("tmi-sent-ts").toString().toLongLong(), Qt::UTC);
            const bool timed = message->tags().has("ban-duration");
            liveRestriction::observe(current->getUserId(), tc->roomId(), targetId,
                {timed ? liveRestriction::Kind::Timeout : liveRestriction::Kind::Ban,
                 sent, timed ? sent.addSecs(message->tag("ban-duration").toString().toInt())
                             : QDateTime{}});
        }
        const bool currentUser =
            !current->isAnon() &&
            ((!targetId.isEmpty() && targetId == current->getUserId()) ||
             currentUsername.compare(clearChat.username.value_or(QString()),
                                     Qt::CaseInsensitive) == 0);
        // Another of the user's own accounts counts too: switching to it
        // must show its timeout.
        if (currentUser || TwitchChannel::isOwnAccountId(targetId))
        {
            const auto userId =
                targetId.isEmpty() ? current->getUserId() : targetId;
            bool ok = false;
            int remainingTime =
                message->tags().getOrEmpty("ban-duration").toInt(&ok);
            auto *tc = dynamic_cast<TwitchChannel *>(chan.get());
            assert(tc != nullptr);
            if (tc != nullptr)
            {
                if (ok)
                {
                    if (currentUser)
                    {
                        tc->setSendWait(remainingTime);
                    }
                    tc->setOwnTimedOut(
                        QDateTime::currentDateTimeUtc().addSecs(remainingTime),
                        userId);
                }
                else
                {
                    tc->setOwnBanned(userId);
                }
            }
        }

        chan->addOrReplaceTimeout(std::move(clearChat.message), time);
    }

    if (getSettings()->hideModerated)
    {
        // XXX: This is expensive. We could use a layout request if the layout
        //      would store the previous message flags.
        getApp()->getWindows()->forceLayoutChannelViews();
    }
}

void IrcMessageHandler::handleClearMessageMessage(Communi::IrcMessage *message)
{
    // check parameter count
    if (message->parameters().length() < 1)
    {
        return;
    }

    QString chanName;
    if (!trimChannelName(message->parameter(0), chanName))
    {
        return;
    }

    // get channel
    auto chan = getApp()->getTwitch()->getChannelOrEmpty(chanName);

    if (chan->isEmpty())
    {
        qCDebug(chatterinoTwitch)
            << "[IrcMessageHandler:handleClearMessageMessage] Twitch "
               "channel"
            << chanName << "not found";
        return;
    }

    auto tags = message->tags();

    QString targetID = tags.getOrEmpty("target-msg-id");

    auto msg = chan->findMessageByID(targetID);
    if (msg == nullptr)
    {
        return;
    }

    msg->flags.set(MessageFlag::Disabled);
    msg->flags.set(MessageFlag::InvalidReplyTarget);
    if (!getSettings()->hideDeletionActions &&
        !hasDeleteActionForMessage(chan.get(), targetID))
    {
        chan->addMessage(MessageBuilder::makeDeletionMessageFromIRC(
                             msg, calculateMessageTime(message)),
                         MessageContext::Original);
    }

    if (getSettings()->hideModerated && !tags.has("historical"))
    {
        // XXX: This is expensive. We could use a layout request if the layout
        //      would store the previous message flags.
        getApp()->getWindows()->forceLayoutChannelViews();
    }
}

void IrcMessageHandler::handleUserStateMessage(Communi::IrcMessage *message)
{
    QString channelName;
    if (!trimChannelName(message->parameter(0), channelName))
    {
        return;
    }

    auto c = getApp()->getTwitch()->getChannelOrEmpty(channelName);
    if (c->isEmpty())
    {
        return;
    }

    auto *tc = dynamic_cast<TwitchChannel *>(c.get());
    if (tc != nullptr)
    {
        bool hasModBadge = false;

        // Checking if currentUser is a VIP, staff member or has moderator badges
        QVariant badgesTag = message->tag("badges");
        if (badgesTag.isValid())
        {
            auto parsedBadges = parseBadges(badgesTag.toString());
            tc->setVIP(parsedBadges.contains("vip"));
            tc->setStaff(parsedBadges.contains("staff"));

            hasModBadge = parsedBadges.contains("moderator") ||
                          parsedBadges.contains("lead_moderator");
        }

        if (hasModBadge)
        {
            tc->setMod(true);
        }
        else
        {
            QVariant modTag = message->tag("mod");
            if (modTag.isValid())
            {
                // Also checking if the mod tag is present, since badges sometimes disappear in IRC
                tc->setMod(modTag == "1");
            }
        }

        // When a user is updated to mod or vip status, any previous
        // slow mode or timeout timers are no longer in effect.
        if (tc->hasHighRateLimit())
        {
            tc->setSendWait(0);
        }
        else
        {
            // USERSTATE reflects the current ability to chat for the
            // logged-in user. Recompute the send-wait timer from the
            // current room state instead of keeping an old timeout value
            // that may have already been removed by an untimeout/unban.
            tc->setSendWait(0);

            auto roomModes = *tc->accessRoomModes();
            if (roomModes.slowMode > 0)
            {
                tc->setSendWait(roomModes.slowMode);
            }
        }
    }
}

void IrcMessageHandler::handleWhisperMessage(Communi::IrcMessage *ircMessage)
{
    const auto account = getApp()->getAccounts()->twitch.getCurrent();
    if (account->isAnon() ||
        ircMessage->parameter(0).compare(account->getUserName(),
                                         Qt::CaseInsensitive) != 0)
    {
        return;
    }
    MessageParseArgs args;

    args.isReceivedWhisper = true;

    auto *c = getApp()->getTwitch()->getWhispersChannel().get();

    auto [message, alert] = MessageBuilder::makeIrcMessage(
        c, ircMessage, args, unescapeZeroWidthJoiner(ircMessage->parameter(1)),
        0);
    if (!message)
    {
        return;
    }
    if (!message->id.isEmpty() && c->findMessageByID(message->id))
    {
        return;
    }
    message->whisperPeer = message->loginName.toLower();
    const bool stored=whisperhistory::append(account->getUserId(), *message, false);

    message->flags.set(MessageFlag::Whisper);
    MessageBuilder::makeWhisperCard(*message, uiText("Whisper"),
                                    message->loginName);
    MessageBuilder::triggerHighlights(c, message, alert);

    getApp()->getTwitch()->setLastUserThatWhisperedMe(message->loginName);

    if (message->flags.has(MessageFlag::ShowInMentions))
    {
        getApp()->getTwitch()->getMentionsChannel()->addMessage(
            message, MessageContext::Original);
    }

    c->addMessage(message, MessageContext::Original);
    if (!stored)
        c->addSystemMessage(uiText("Whisper could not be saved locally. Check disk space and folder permissions."));

    auto overrideFlags = std::optional<MessageFlags>(message->flags);
    overrideFlags->set(MessageFlag::DoNotTriggerNotification);
    overrideFlags->set(MessageFlag::DoNotLog);

    if (getSettings()->inlineWhispers &&
        !(getSettings()->streamerModeSuppressInlineWhispers &&
          getApp()->getStreamerMode()->isEnabled()))
    {
        getApp()->getTwitch()->forEachChannel([&message, overrideFlags](
                                                  ChannelPtr channel) {
            channel->addMessage(message, MessageContext::Repost, overrideFlags);
        });
    }
}

void IrcMessageHandler::handleUserNoticeMessage(Communi::IrcMessage *message,
                                                ITwitchIrcServer &twitchServer)
{
    auto target = message->parameter(0);
    auto *channel = dynamic_cast<TwitchChannel *>(
        twitchServer.getChannelOrEmpty(target).get());
    if (!channel)
    {
        return;
    }
    parseUserNoticeMessageInto(message, *channel, channel);

    // Live events only (history goes through parseUserNoticeMessageInto alone)
    if (!channel->isAnonymous())
    {
        if (const auto event = eventreply::fromUserNotice(
                message->tags(), channel->roomId(), QDateTime::currentMSecsSinceEpoch()))
            eventreply::observe(*channel, *event);
    }
    const auto msgId = message->tag("msg-id").toString();
    if (msgId == u"raid")
    {
        channel->incomingRaid.invoke(
            message->tag("msg-param-login").toString(),
            message->tag("msg-param-displayName").toString(),
            message->tag("msg-param-viewerCount").toInt());
    }
    else if (msgId == u"submysterygift" || msgId == u"anonsubmysterygift")
    {
        channel->massGiftSubs.invoke(
            message->tag("login").toString(),
            message->tag("display-name").toString(),
            message->tag("msg-param-mass-gift-count").toInt());
    }
}

void IrcMessageHandler::parseUserNoticeMessageInto(Communi::IrcMessage *message,
                                                   MessageSink &sink,
                                                   TwitchChannel *channel)
{
    assert(message != nullptr);
    assert(channel != nullptr);

    const auto *userDataController = getApp()->getUserData();
    assert(userDataController != nullptr);

    auto tags = message->tags();
    auto parameters = message->parameters();

    if (isHiddenRewardNotice(tags.getOrEmpty("system-msg")))
        return;

    QString msgType = tags.getOrEmpty("msg-id");
    bool mirrored = msgType == "sharedchatnotice";
    if (mirrored)
    {
        msgType = tags.getOrEmpty("source-msg-id");
    }
    else
    {
        auto rID = tags.get("room-id");
        auto sID = tags.get("source-room-id");
        if (rID && sID)
        {
            mirrored = *rID != *sID;
        }
    }

    if (mirrored && msgType != "announcement")
    {
        // avoid confusing broadcasters with user payments to other channels
        return;
    }

    if (msgType == "raid")
    {
        // History also provides raid context; never revive an undated raid.
        auto sent = tags.getOrEmpty("tmi-sent-ts").toLongLong();
        if (sent <= 0 && !tags.has("historical") &&
            sink.sinkTraits().has(MessageSinkTrait::UpdateCurrentUserState))
            sent = QDateTime::currentMSecsSinceEpoch();
        auto sourceRoom = tags.getOrEmpty("source-room-id");
        if (sourceRoom.isEmpty() || sourceRoom == tags.getOrEmpty("room-id") ||
            sourceRoom == channel->roomId())
        {
            channel->raidOrigins.remember(
                tags.getOrEmpty("msg-param-login"),
                tags.getOrEmpty("msg-param-displayName"), sent,
                tags.getOrEmpty("user-id"));
        }
    }

    if (msgType == "standardpayforward" || msgType == "communitypayforward" ||
        msgType == "giftpaidupgrade" || msgType == "anongiftpaidupgrade")
    {
        return;
    }

    QString content;
    if (parameters.size() >= 2)
    {
        content = parameters[1];
    }

    if (isIgnoredMessage({
            .message = content,
            .twitchUserID = tags.getOrEmpty("user-id"),
            .isMod = channel->isMod(),
            .isBroadcaster = channel->isBroadcaster(),
        }))
    {
        return;
    }

    // Only replace gifts with a banner when they actually meet its threshold.
    // Remember the parent decision so recipient notices follow the same rule.
    // A missing parent (e.g. joining mid-gift) must never lose a chat notice.
    bool hideGift = false;
    if (msgType == "submysterygift" || msgType == "anonsubmysterygift")
    {
        hideGift = getSettings()->hideCommunityGiftMessages &&
                   getSettings()->showMassGiftBanner &&
                   tags.getOrEmpty("msg-param-mass-gift-count").toInt() >=
                       getSettings()->massGiftBannerMinimum;
        const auto parentID = tags.getOrEmpty("id");
        if (!parentID.isEmpty())
        {
            channel->communityGiftBanners.insert(parentID, new bool(hideGift));
        }
    }
    else if (getSettings()->hideCommunityGiftMessages &&
             getSettings()->showMassGiftBanner &&
             (msgType == "subgift" || msgType == "anonsubgift"))
    {
        const auto parentID = tags.getOrEmpty("msg-param-community-gift-id");
        if (auto *decision = channel->communityGiftBanners.object(parentID))
        {
            hideGift = *decision;
        }
    }
    if (hideGift)
    {
        return;
    }

    const bool raid = msgType == u"raid";
    if (raid)
    {
        if (getSettings()->hideRaidMessages)
        {
            return;
        }
        // A history batch can overlap live IRC and can contain repeated IDs.
        const auto id = tags.getOrEmpty("id");
        if (!id.isEmpty() &&
            (sink.findMessageByID(id) ||
             (&sink != channel && channel->findMessageByID(id))))
        {
            return;
        }
    }

    if (msgType == "subgift")
    {
        // subgifts are special because they include two users
        const auto msg = MessageBuilder::makeSubgiftMessage(
            tags, calculateMessageTime(message).time(), channel);
        msg->giftNotice = true;
        sink.addMessage(msg, MessageContext::Original);
        return;
    }

    if (SUB_MESSAGE_TYPES.contains(msgType))
    {
        addMessage(
            message, sink, channel, content, *getApp()->getTwitch(),
            {
                .isSub = true,
                .isSpecial =
                    true,  // TODO: isSpecial should probably be renamed to trimUsername or something
            });
        return;
    }

    if (msgType == "viewermilestone")
    {
        addMessage(message, sink, channel, content, *getApp()->getTwitch(),
                   {
                       .isSub = false,
                       .isSpecial = true,
                   });
        return;
    }

    // TODO: Why are we ONLY allowing these message types to have an additional message with their content added?
    if (SPECIAL_MESSAGE_TYPES.contains(msgType))
    {
        // Messages are not required, so they might be empty
        if (!content.isEmpty())
        {
            addMessage(message, sink, channel, content, *getApp()->getTwitch(),
                       {
                           .isSub = SUB_MESSAGE_TYPES.contains(msgType),
                           .isSpecial = true,
                       });
        }
    }

    if (raid || msgType == "modiversary" || tags.has("system-msg"))
    {
        QString messageText = tags.getOrEmpty("system-msg");
        auto displayName = tags.getOrEmpty("display-name");
        auto login = tags.getOrEmpty("login");
        if (raid)
        {
            login = tags.getOr("msg-param-login", login);
            displayName = tags.getOr("msg-param-displayName", displayName);
        }
        if (displayName.isEmpty())
        {
            displayName = login;
        }

        if (raid)
        {
            messageText = displayName.isEmpty()
                              ? uiText("Incoming raid")
                              : uiText("Raid from %1").arg(displayName);
            bool validCount = false;
            const int viewers =
                tags.getOrEmpty("msg-param-viewerCount").toInt(&validCount);
            if (validCount && viewers >= 0)
            {
                messageText += u" · "_s + uiText("Viewers: %1").arg(
                    QLocale(activeUiLanguage()).toString(viewers));
            }
        }
        else if (msgType == "bitsbadgetier")
        {
            messageText =
                QString("%1 just earned a new %2 Bits badge!")
                    .arg(tags.getOrEmpty("display-name"),
                         kFormatNumbers(
                             tags.getOrEmpty("msg-param-threshold").toInt()));
        }
        else if (msgType == "announcement")
        {
            // Early out - announcement headers are added in MessageBuilder
            return;
        }
        else if (msgType == "sub" || msgType == "resub")
        {
            // Early out - sub & resub headers are added in MessageBuilder
            return;
        }
        else if (msgType == "socialsharingbadge")
        {
            int level =
                tags.getOrEmpty("msg-param-current-badge-level").toInt();
            messageText = QString("%1 earned a Level %2 Social Media Badge!")
                              .arg(tags.getOrEmpty("display-name"),
                                   QString::number(level));
        }
        else if (msgType == "modiversary")
        {
            bool valid = false;
            const int months = tags.getOrEmpty("msg-param-months").toInt(&valid);
            if (valid && months > 0 && !displayName.isEmpty())
            {
                const bool russian = activeUiLanguage() == u"ru";
                const bool teen = months % 100 >= 11 && months % 100 <= 14;
                const int tail = months % 10;
                const bool one = russian ? !teen && tail == 1 : months == 1;
                const bool few = russian && !teen && tail >= 2 && tail <= 4;
                const auto source = one ? "%1 has been a moderator for %2 month!"
                    : few ? "%1 has been a moderator for %2 months! (few)"
                          : "%1 has been a moderator for %2 months!";
                messageText = uiText(source).arg(displayName, QString::number(months));
            }
            else
            {
                messageText = displayName.isEmpty() ? uiText("Moderator anniversary")
                    : uiText("%1 · Moderator anniversary").arg(displayName);
            }
        }

        auto userID = tags.getOrEmpty("user-id");
        auto userColor =
            twitch::getUserColor(
                {
                    .userLogin = login,
                    .userID = userID,
                    .userDataController = userDataController,
                    .channelChatters = channel,
                    .color = QColor::fromString(tags.getOrEmpty("color")),
                })
                .value_or(MessageColor::System);

        if (isRaidCanceledNoticeText(messageText))
        {
            if (channel != nullptr)
            {
                channel->clearActiveRaid();
            }
            return;
        }

        auto msg = MessageBuilder::makeSystemMessageWithUser(
            parseTagString(messageText), login, displayName, userColor,
            calculateMessageTime(message).time(), *message, channel);

        if (raid)
        {
            msg->id = tags.getOrEmpty("id");
        }
        msg->giftNotice = msgType == "submysterygift" ||
                          msgType == "anonsubmysterygift" ||
                          msgType == "anonsubgift";

        sink.addMessage(msg, MessageContext::Original);
    }
}

void IrcMessageHandler::handleNoticeMessage(Communi::IrcNoticeMessage *message)
{
    if (isHiddenRewardNotice(message->content()))
        return;
    auto msg = parseNoticeMessage(message);
    const auto isRaidCancelNotice =
        isRaidCanceledNotice(message) ||
        (msg && isRaidCanceledNoticeText(msg->messageText));

    if (message->content().startsWith("Login auth", Qt::CaseInsensitive))
    {
        getApp()->getAccounts()->twitch.loginExpired.invoke();
    }

    QString channelName;
    if (!trimChannelName(message->target(), channelName) ||
        channelName == "jtv")
    {
        if (isRaidCancelNotice)
        {
            return;
        }

        // Notice wasn't targeted at a single channel, send to all twitch
        // channels
        getApp()->getTwitch()->forEachChannelAndSpecialChannels(
            [msg](const auto &c) {
                c->addMessage(msg, MessageContext::Original);
            });

        return;
    }

    auto channel = getApp()->getTwitch()->getChannelOrEmpty(channelName);

    if (channel->isEmpty())
    {
        qCDebug(chatterinoTwitch)
            << "[IrcManager:handleNoticeMessage] Channel" << channelName
            << "not found in channel manager";
        return;
    }

    if (isRaidCancelNotice)
    {
        if (auto *tc = dynamic_cast<TwitchChannel *>(channel.get()))
        {
            tc->clearActiveRaid();
        }
        return;
    }

    if (isWarningAcknowledgeNotice(message->content()))
    {
        if (auto *tc = dynamic_cast<TwitchChannel *>(channel.get()))
        {
            tc->handleChatWarningNotice();
        }
        return;
    }

    QString tags = message->tags().getOrEmpty("msg-id");
    if (tags == "usage_delete")
    {
        channel->addSystemMessage(
            "Usage: /delete <msg-id> - Deletes the specified message. "
            "Can't take more than one argument.");
    }
    else if (tags == "bad_delete_message_error")
    {
        channel->addSystemMessage(
            "There was a problem deleting the message. "
            "It might be from another channel or too old to delete.");
    }
    else if (tags == "host_on" || tags == "host_target_went_offline")
    {
        bool hostOn = (tags == "host_on");
        QStringList parts = msg->messageText.split(QLatin1Char(' '));
        if ((hostOn && parts.size() != 3) || (!hostOn && parts.size() != 7))
        {
            return;
        }
        auto &hostedChannelName = hostOn ? parts[2] : parts[0];
        if (hostedChannelName.size() < 2)
        {
            return;
        }
        if (hostOn)
        {
            hostedChannelName.chop(1);
        }
        channel->addMessage(
            MessageBuilder::makeHostingSystemMessage(hostedChannelName, hostOn),
            MessageContext::Original);
    }
    else if (tags == "room_mods" || tags == "vips_success")
    {
        // /mods and /vips
        // room_mods: The moderators of this channel are: ampzyh, antichriststollen, apa420, ...
        // vips_success: The VIPs of this channel are: 8008, aiden, botfactory, ...

        QString noticeText = msg->messageText;
        if (tags == "vips_success")
        {
            // this one has a trailing period, need to get rid of it.
            noticeText.chop(1);
        }

        QStringList msgParts = noticeText.split(':');
        MessageBuilder builder;

        auto *tc = dynamic_cast<TwitchChannel *>(channel.get());
        assert(tc != nullptr &&
               "IrcMessageHandler::handleNoticeMessage. Twitch specific "
               "functionality called in non twitch channel");

        auto users = msgParts.at(1)
                         .mid(1)  // there is a space before the first user
                         .split(", ");
        users.sort(Qt::CaseInsensitive);
        channel->addMessage(
            MessageBuilder::makeListOfUsersMessage(msgParts.at(0), users, tc),
            MessageContext::Original);
    }
    else
    {
        channel->addMessage(msg, MessageContext::Original);
    }

    auto handleSendWait = [&channel](const QString &remaining) {
        bool ok = false;
        int seconds = remaining.toInt(&ok);
        if (ok)
        {
            auto *tc = dynamic_cast<TwitchChannel *>(channel.get());
            assert(tc != nullptr);
            if (tc != nullptr)
            {
                tc->setSendWait(seconds);
            }
        }
    };

    if (tags == "msg_slowmode")
    {
        // Notice received when the user sends a message too quickly during slow mode.
        // @msg-id=msg_slowmode :tmi.twitch.tv NOTICE #channel :This room is in slow mode and you are sending messages too quickly. You will be able to talk again in 10 seconds.
        handleSendWait(message->content().split(u' ').value(21));
    }
    else if (tags == "msg_timedout")
    {
        // Notice received when the user sends a message while timed out.
        // @msg-id=msg_timedout :tmi.twitch.tv NOTICE #twitch :You are timed out for 3600 more seconds.
        const auto remaining = message->content().split(u' ').value(5);
        handleSendWait(remaining);
        bool ok = false;
        const int seconds = remaining.toInt(&ok);
        if (auto *tc = dynamic_cast<TwitchChannel *>(channel.get());
            tc != nullptr && ok && seconds > 0)
        {
            tc->setOwnTimedOut(
                QDateTime::currentDateTimeUtc().addSecs(seconds));
        }
    }
    else if (tags == "msg_banned")
    {
        // @msg-id=msg_banned :tmi.twitch.tv NOTICE #channel :You are permanently banned from talking in channel.
        if (auto *tc = dynamic_cast<TwitchChannel *>(channel.get()))
        {
            tc->setOwnBanned();
        }
    }
}

void IrcMessageHandler::handleJoinMessage(Communi::IrcMessage *message)
{
    auto channel = getApp()->getTwitch()->getChannelOrEmpty(
        message->parameter(0).remove(0, 1));

    auto *twitchChannel = dynamic_cast<TwitchChannel *>(channel.get());
    if (!twitchChannel)
    {
        return;
    }

    bool ownUser = [&] {
        // The separate guest connection handles its own random nickname.
        if (twitchChannel->isAnonymous())
            return false;
        if (getSettings()->twitchReadConnectionMode ==
            TwitchReadConnectionMode::Authenticated)
        {
            return message->nick().compare(
                getApp()->getAccounts()->twitch.getCurrent()->getUserName(),
                Qt::CaseInsensitive) == 0;
        }
        return message->nick().compare(ANONYMOUS_USERNAME,
                                       Qt::CaseInsensitive) == 0;
    }();
    if (ownUser)
    {
        // After a drop the connection status line already says so.
        if (!connectionTroubleRecent(*twitchChannel))
        {
            twitchChannel->addSystemMessage(uiText("joined channel"));
        }
        twitchChannel->joined.invoke();
    }
    else if (getSettings()->showJoins.getValue())
    {
        twitchChannel->addJoinedUser(message->nick(), twitchChannel->isMod(),
                                     twitchChannel->isBroadcaster());
    }
}

void IrcMessageHandler::handlePartMessage(Communi::IrcMessage *message)
{
    auto channel = getApp()->getTwitch()->getChannelOrEmpty(
        message->parameter(0).remove(0, 1));

    auto *twitchChannel = dynamic_cast<TwitchChannel *>(channel.get());
    if (!twitchChannel)
    {
        return;
    }

    bool ownUser = [&] {
        if (twitchChannel->isAnonymous())
            return false;
        if (getSettings()->twitchReadConnectionMode ==
            TwitchReadConnectionMode::Authenticated)
        {
            return message->nick().compare(
                getApp()->getAccounts()->twitch.getCurrent()->getUserName(),
                Qt::CaseInsensitive) == 0;
        }
        return message->nick().compare(ANONYMOUS_USERNAME,
                                       Qt::CaseInsensitive) == 0;
    }();
    if (!ownUser && getSettings()->showParts.getValue())
    {
        twitchChannel->addPartedUser(message->nick(), twitchChannel->isMod(),
                                     twitchChannel->isBroadcaster());
    }

    if (ownUser)
    {
        channel->addMessage(generateBannedMessage(false),
                            MessageContext::Original);
    }
}

void IrcMessageHandler::addMessage(Communi::IrcMessage *message,
                                   MessageSink &sink, TwitchChannel *chan,
                                   const QString &originalContent,
                                   ITwitchIrcServer &twitch,
                                   AddMessageArgs addArgs)
{
    assert(chan);

    auto isSub = addArgs.isSub;
    auto isAction = addArgs.isAction;

    MessageParseArgs args;
    args.isSubscriptionMessage = isSub;
    if (addArgs.isSpecial)
    {
        args.trimSubscriberUsername = true;
    }

    args.isAction = isAction;

    auto tags = message->tags();
    args.allowModeratorAutoReply = addArgs.allowModeratorAutoReply && !isAction && !isSub &&
                                   !tags.has("historical") &&
                                   !automationorigin::echoes().matched(tags.getOrEmpty("id")) &&
                                   !automationorigin::isAutomatic(originalContent, tags.getOrEmpty("client-nonce"));
    args.isGigantifiedEmote =
        tags.getOrEmpty("msg-id") == "gigantified-emote-message";

    if (!isSub && getSettings()->enableTwitchBlockedUsers &&
        getSettings()->showBlockedUsersMessages.getValue() ==
            static_cast<int>(ShowIgnoredUsersMessages::Placeholder))
    {
        auto senderLogin = message->nick();
        if (senderLogin.isEmpty())
        {
            senderLogin = tags.getOrEmpty("login");
        }

        bool isBlocked = false;
        const auto twitchUserID = tags.getOrEmpty("user-id");
        const auto currentAccount =
            getApp()->getAccounts()->twitch.getCurrent();
        if (!twitchUserID.isEmpty())
        {
            isBlocked = currentAccount->blockedUserIds().contains(twitchUserID);
        }
        else if (!senderLogin.isEmpty())
        {
            isBlocked =
                currentAccount->blockedUserLogins().contains(senderLogin);
        }

        if (isBlocked)
        {
            const auto time = calculateMessageTime(message);
            const auto placeholderText = u"Message from blocked user"_s;
            const auto showUserText = u"(show user)"_s;

            MessageBuilder builder;
            builder.message().channelName = chan->getName();
            builder.message().serverReceivedTime = time;
            builder.message().flags.set(MessageFlag::System);
            builder.message().flags.set(MessageFlag::DoNotTriggerNotification);

            builder.message().messageText =
                placeholderText % u" "_s % showUserText;
            builder.message().searchText = builder.message().messageText;

            builder.emplace<TimestampElement>(time.time());
            builder.emplace<TextElement>(placeholderText,
                                         MessageElementFlag::Text,
                                         MessageColor::System);
            builder
                .emplace<TextElement>(showUserText, MessageElementFlag::Text,
                                      MessageColor::Link)
                ->setLink({Link::UserInfo, senderLogin})
                ->setTrailingSpace(false);

            sink.addMessage(builder.release(), MessageContext::Original);
#ifdef NOCTIS_PUBLIC_RELAY
            if (addArgs.allowModeratorAutoReply)
                startupdiag::liveAccepted(chan->getName());
#endif
            return;
        }
    }
    QString rewardId;
    if (auto optRewardId = tags.get("custom-reward-id"))
    {
        rewardId = *std::move(optRewardId);
    }
    else if (auto optMsgId = tags.get("msg-id"))
    {
        // slight hack to treat bits power-ups as channel point redemptions
        const auto msgId = *std::move(optMsgId);
        if (msgId == "animated-message" || msgId == "gigantified-emote-message")
        {
            rewardId = msgId;
        }
    }
    if (!rewardId.isEmpty() &&
        sink.sinkTraits().has(
            MessageSinkTrait::RequiresKnownChannelPointReward))
    {
        const auto messageId = tags.getOrEmpty("id");
        if (!messageId.isEmpty())
        {
            auto roomId = tags.getOrEmpty("room-id");
            if (roomId.isEmpty())
            {
                roomId = chan->roomId();
            }

            if (!chan->markChannelPointRedemptionSeen(u"irc:" % roomId % u':' %
                                                      messageId))
            {
                return;
            }
        }
    }

    if (!rewardId.isEmpty() &&
        sink.sinkTraits().has(
            MessageSinkTrait::RequiresKnownChannelPointReward) &&
        !chan->isChannelPointRewardKnown(rewardId))
    {
        // Need to wait for pubsub reward notification
        qCDebug(chatterinoTwitch) << "TwitchChannel reward added ADD "
                                     "callback since reward is not known:"
                                  << rewardId;
        chan->addQueuedRedemption(rewardId, originalContent, message);
    }
    args.channelPointRewardId = rewardId;

    QString content = originalContent;
    int messageOffset = stripLeadingReplyMention(tags, content);

    ReplyContext replyCtx;

    if (auto optReplyID = tags.get("reply-thread-parent-msg-id"))
    {
        const QString replyID = *std::move(optReplyID);
        auto threadIt = chan->threads().find(replyID);
        std::shared_ptr<MessageThread> rootThread;
        if (threadIt != chan->threads().end() && !threadIt->second.expired())
        {
            // Thread already exists (has a reply)
            auto thread = threadIt->second.lock();
            checkThreadSubscription(tags, message->nick(), thread);
            replyCtx.thread = thread;
            rootThread = thread;
        }
        else
        {
            // Thread does not yet exist, find root reply and create thread.
            auto root = sink.findMessageByID(replyID);
            if (root)
            {
                // Found root reply message
                auto newThread = std::make_shared<MessageThread>(root);
                checkThreadSubscription(tags, message->nick(), newThread);

                replyCtx.thread = newThread;
                rootThread = newThread;
                // Store weak reference to thread in channel
                chan->addReplyThread(newThread);
            }
        }

        if (auto optParentID = tags.get("reply-parent-msg-id"))
        {
            const QString parentID = *std::move(optParentID);
            if (replyID == parentID)
            {
                if (rootThread)
                {
                    replyCtx.parent = rootThread->root();
                }
            }
            else
            {
                auto parentThreadIt = chan->threads().find(parentID);
                if (parentThreadIt != chan->threads().end())
                {
                    auto thread = parentThreadIt->second.lock();
                    if (thread)
                    {
                        replyCtx.parent = thread->root();
                    }
                }
                else
                {
                    auto parent = sink.findMessageByID(parentID);
                    if (parent)
                    {
                        replyCtx.parent = parent;
                    }
                }
            }
        }
    }

    args.allowIgnore = !isSub;
    auto [msg, alert] = MessageBuilder::makeIrcMessage(
        chan, message, args, content, messageOffset, replyCtx.thread,
        replyCtx.parent);

    if (msg)
    {
        sink.applySimilarityFilters(msg);

        const auto *twitchChannel = dynamic_cast<const TwitchChannel *>(chan);
        const bool locallyMuted = twitchChannel && localchatmute::hides(*twitchChannel, *msg);
        if (!locallyMuted && (!msg->flags.has(MessageFlag::Similar) ||
                              getSettings()->shownSimilarTriggerHighlights))
        {
            MessageBuilder::triggerHighlights(chan, msg, alert);
        }

        const auto highlighted = msg->flags.has(MessageFlag::Highlighted);
        const auto showInMentions = msg->flags.has(MessageFlag::ShowInMentions);

        if (!locallyMuted && highlighted && showInMentions &&
            sink.sinkTraits().has(MessageSinkTrait::AddMentionsToGlobalChannel))
        {
            twitch.getMentionsChannel()->addMessage(msg,
                                                    MessageContext::Original);
        }

        if (msg->flags.has(MessageFlag::SharedMessage))
        {
            chan->probeSharedChatSession();
        }

        sink.addMessage(msg, MessageContext::Original);
#ifdef NOCTIS_PUBLIC_RELAY
        if (addArgs.allowModeratorAutoReply)
            startupdiag::liveAccepted(chan->getName());
#endif
        chan->addRecentChatter(msg->displayName);
    }
}

}  // namespace chatterino
