// SPDX-FileCopyrightText: 2025 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "providers/twitch/eventsub/MessageBuilder.hpp"

#include "Application.hpp"
#include "common/Literals.hpp"
#include "common/UiLanguage.hpp"
#include "messages/Emote.hpp"
#include "messages/Image.hpp"
#include "messages/Message.hpp"
#include "messages/MessageBuilder.hpp"
#include "messages/MessageElement.hpp"
#include "singletons/Resources.hpp"
#include "singletons/Settings.hpp"
#include "singletons/StreamerMode.hpp"
#include "util/Helpers.hpp"

#include <QRegularExpression>
#include <QSet>
#include <QStringBuilder>

#include <algorithm>

namespace {

using namespace chatterino;
using namespace chatterino::eventsub;
using namespace chatterino::literals;

/// <MODERATOR> turned {on/off} <MODE> mode. [<DURATION>]
void makeModeMessage(EventSubMessageBuilder &builder,
                     const lib::payload::channel_moderate::v2::Event &event,
                     const QString &mode, bool on, const QString &duration = {})
{
    QString text;

    using Mode = Message::RoomMode;
    builder->roomMode = mode == u"slow" ? Mode::Slow
                        : mode == u"followers-only" ? Mode::Followers
                        : mode == u"subscribers-only" ? Mode::Subscribers
                        : mode == u"emote-only" ? Mode::EmoteOnly
                        : mode == u"unique-chat" ? Mode::UniqueChat
                                                 : Mode::None;

    builder.appendUser(event.moderatorUserName, event.moderatorUserLogin, text);
    // "turned on" / "slow mode." as whole phrases, so they can be translated
    builder.emplaceSystemTextAndUpdate(
        on ? uiText("turned on") : uiText("turned off"), text);
    builder.emplaceSystemTextAndUpdate(uiText(mode + u" mode."_s), text);

    if (!duration.isEmpty())
    {
        builder.emplaceSystemTextAndUpdate(duration, text);
    }

    builder.setMessageAndSearchText(text);
}

QString stringifyAutomodReason(const lib::automod::AutomodReason &reason,
                               QStringView /* message */)
{
    return uiText("%1 level %2").arg(uiText(reason.category.qt()),
                                    QString::number(reason.level));
}

QString stringifyAutomodReason(const std::string &reason,
                               QStringView /* message */)
{
    return uiText(QString::fromStdString(reason).replace(u'_', u' '));
}

QStringView automodMatch(QStringView message, lib::automod::Boundary boundary)
{
    // Twitch's inclusive offsets count Unicode code points, while QString
    // indexes UTF-16 code units.
    return codepointSlice(message, boundary.startPos,
                          qsizetype(boundary.endPos) + 1);
}

bool shouldHideBlockedTermText()
{
    return getSettings()->streamerModeHideBlockedTermText &&
           getApp()->getStreamerMode()->isEnabled();
}

QString stringifyAutomodReason(const lib::automod::BlockedTermReason &reason,
                               QStringView message)
{
    if (reason.termsFound.empty())
    {
        return uiText("blocked term usage");
    }

    QString msg = [&] {
        if (reason.termsFound.size() == 1)
        {
            return uiText("matches 1 blocked term");
        }
        return uiText("matches %1 blocked terms").arg(reason.termsFound.size());
    }();

    if (shouldHideBlockedTermText())
    {
        return msg;
    }

    for (size_t i = 0; i < reason.termsFound.size(); i++)
    {
        if (i == 0)
        {
            msg.append(u" \"");
        }
        else
        {
            msg.append(u"\", \"");
        }
        msg.append(automodMatch(message, reason.termsFound[i].boundary));
    }
    msg.append(u'"');

    return msg;
}

void appendAutomodBody(EventSubMessageBuilder &builder,
                       const lib::payload::automod_message_hold::v2::Event &event)
{
    const auto message = event.message.text.qt();
    std::vector<QStringView> matches;
    const auto addMatch = [&](lib::automod::Boundary boundary) {
        const auto text = automodMatch(message, boundary);
        if (!text.isEmpty())
        {
            matches.push_back(text);
        }
    };
    if (const auto *reason =
            std::get_if<lib::automod::AutomodReason>(&event.reason))
    {
        for (const auto &boundary : reason->boundaries)
        {
            addMatch(boundary);
        }
    }
    else if (const auto *blocked =
                 std::get_if<lib::automod::BlockedTermReason>(&event.reason);
             blocked && !shouldHideBlockedTermText())
    {
        for (const auto &term : blocked->termsFound)
        {
            addMatch(term.boundary);
        }
    }
    std::ranges::sort(matches, {}, &QStringView::data);

    // Twitch may report one occurrence even though the same word appears
    // elsewhere in the message. Keep the reported range and match repeats
    // at word boundaries so, for example, "три" does not color "трио".
    const QStringView body(message);
    QSet<QString> searched;
    std::vector<QStringView> repeats;
    qsizetype reportedEnd = 0;
    for (const auto match : matches)
    {
        const auto end = match.data() - body.data() + match.size();
        if (end <= reportedEnd)
        {
            continue;
        }
        reportedEnd = end;
        const auto term = match.toString();
        const auto key = term.toCaseFolded();
        if (searched.contains(key))
        {
            continue;
        }
        searched.insert(key);
        const QRegularExpression expression(
            QStringLiteral("(?<!\\w)") + QRegularExpression::escape(term) +
                QStringLiteral("(?!\\w)"),
            QRegularExpression::UseUnicodePropertiesOption |
                QRegularExpression::CaseInsensitiveOption);
        for (auto repeat : expression.globalMatch(message))
        {
            repeats.push_back(body.sliced(repeat.capturedStart(),
                                          repeat.capturedLength()));
        }
    }
    matches.insert(matches.end(), repeats.begin(), repeats.end());
    std::ranges::sort(matches, {}, &QStringView::data);

    const auto append = [&](QStringView text, const MessageColor &color) {
        if (text.isEmpty())
        {
            return;
        }
        const bool trailingSpace = text.endsWith(u' ');
        if (trailingSpace)
        {
            text.chop(1);
        }
        builder.emplace<TextElement>(text.toString(), MessageElementFlag::Text,
                                     color)->setTrailingSpace(trailingSpace);
    };

    const MessageColor matchColor(QColor(255, 100, 110));
    qsizetype cursor = 0;
    for (const auto match : matches)
    {
        const auto start = match.data() - body.data();
        const auto end = start + match.size();
        if (end <= cursor)
        {
            continue;
        }
        const auto matchStart = std::max(cursor, start);
        append(body.sliced(cursor, matchStart - cursor), MessageColor::Text);
        append(body.sliced(matchStart, end - matchStart), matchColor);
        cursor = end;
    }
    append(body.sliced(cursor), MessageColor::Text);
}

// XXX: this is a duplicate from messages/MessageBuilder.cpp
EmotePtr makeAutoModBadge()
{
    return std::make_shared<Emote>(Emote{
        .name = EmoteName{},
        .images =
            ImageSet{Image::fromResourcePixmap(getResources().twitch.automod)},
        .tooltip = Tooltip{"AutoMod"},
        .homePage =
            Url{"https://dashboard.twitch.tv/settings/moderation/automod"},
    });
}

QString localizedDisplayName(
    const lib::payload::automod_message_hold::v2::Event &event)
{
    QString displayName = event.userName.qt();
    bool hasLocalizedName =
        displayName.compare(event.userLogin.qt(), Qt::CaseInsensitive) != 0;

    switch (getSettings()->usernameDisplayMode.getValue())
    {
        case UsernameDisplayMode::Username: {
            if (hasLocalizedName)
            {
                displayName = event.userLogin.qt();
            }
            break;
        }
        case UsernameDisplayMode::LocalizedName: {
            break;
        }
        case UsernameDisplayMode::UsernameAndLocalizedName: {
            if (hasLocalizedName)
            {
                displayName =
                    event.userLogin.qt() % '(' % event.userName.qt() % ')';
            }
            break;
        }
        default:
            break;
    }
    return displayName;
}

}  // namespace

namespace chatterino::eventsub {

EventSubMessageBuilder::EventSubMessageBuilder(TwitchChannel *channel,
                                               const QDateTime &time)
    : channel(channel)
{
    this->emplace<TimestampElement>(time.time());
    this->message().flags.set(MessageFlag::System, MessageFlag::EventSub);
    this->message().serverReceivedTime = time;
}

EventSubMessageBuilder::EventSubMessageBuilder(TwitchChannel *channel)
    : channel(channel)
{
    this->message().flags.set(MessageFlag::EventSub);
}

EventSubMessageBuilder::~EventSubMessageBuilder() = default;

void EventSubMessageBuilder::appendUser(const lib::String &userName,
                                        const lib::String &userLogin,
                                        QString &text, bool trailingSpace)
{
    auto login = userLogin.qt();
    auto *el = this->emplace<MentionElement>(
        userName.qt(), login, MessageColor::System,
        this->channel->getUserColor(login));
    text.append(login);

    if (trailingSpace)
    {
        text.append(u' ');
    }
    else
    {
        el->setTrailingSpace(false);
    }
}

void EventSubMessageBuilder::setMessageAndSearchText(const QString &text)
{
    assert(this->message().messageText.isNull());
    assert(this->message().searchText.isNull());

    this->message().messageText = text;
    this->message().searchText = text;
}

void makeModerateMessage(EventSubMessageBuilder &builder,
                         const lib::payload::channel_moderate::v2::Event &event,
                         const lib::payload::channel_moderate::v2::Vip &action)
{
    QString text;

    builder.appendUser(event.moderatorUserName, event.moderatorUserLogin, text);
    builder.emplaceSystemTextAndUpdate(uiText("has added"), text);
    builder.appendUser(action.userName, action.userLogin, text);
    builder.emplaceSystemTextAndUpdate(uiText("as a VIP of this channel."), text);

    builder.setMessageAndSearchText(text);
}

void makeModerateMessage(
    EventSubMessageBuilder &builder,
    const lib::payload::channel_moderate::v2::Event &event,
    const lib::payload::channel_moderate::v2::Unvip &action)
{
    QString text;

    builder.appendUser(event.moderatorUserName, event.moderatorUserLogin, text);
    builder.emplaceSystemTextAndUpdate(uiText("has removed"), text);
    builder.appendUser(action.userName, action.userLogin, text);
    builder.emplaceSystemTextAndUpdate(uiText("from the VIPs of this channel."), text);

    builder.setMessageAndSearchText(text);
}

void makeModerateMessage(EventSubMessageBuilder &builder,
                         const lib::payload::channel_moderate::v2::Event &event,
                         const lib::payload::channel_moderate::v2::Warn &action)
{
    builder->flags.set(MessageFlag::ModerationAction);
    QString text;

    builder.appendUser(event.moderatorUserName, event.moderatorUserLogin, text);
    builder.emplaceSystemTextAndUpdate(uiText("has warned"), text);
    builder.appendUser(action.userName, action.userLogin, text, false);

    QStringList reasons;

    if (!action.reason.qt().isEmpty())
    {
        reasons.append(action.reason.qt());
    }

    for (const auto &rule : action.chatRulesCited)
    {
        if (!rule.qt().isEmpty())
        {
            reasons.append(rule.qt());
        }
    }

    if (!reasons.isEmpty())
    {
        builder.emplaceSystemTextAndUpdate(":", text);
        builder.emplaceSystemTextAndUpdate(reasons.join(", "), text);
    }

    builder.setMessageAndSearchText(text);
}

void makeModerateMessage(
    EventSubMessageBuilder &builder,
    const lib::payload::channel_moderate::v2::Event &event,
    const lib::payload::channel_moderate::v2::Unban &action)
{
    builder->channelNotice = Message::ChannelNotice::ModerationUnban;
    builder->flags.set(MessageFlag::ModerationAction, MessageFlag::Untimeout);

    QString text;
    bool isShared = event.isFromSharedChat();

    builder.appendUser(event.moderatorUserName, event.moderatorUserLogin, text);
    builder.emplaceSystemTextAndUpdate(uiText("unbanned"), text);
    builder.appendUser(action.userName, action.userLogin, text, isShared);

    if (isShared)
    {
        builder.emplaceSystemTextAndUpdate(uiText("in"), text);
        builder.appendUser(*event.sourceBroadcasterUserName,
                           *event.sourceBroadcasterUserLogin, text, false);
    }

    builder.setMessageAndSearchText(text);
    builder->timeoutUser = action.userLogin.qt();
    builder->timeoutUserID = action.userID.qt();
}

void makeModerateMessage(
    EventSubMessageBuilder &builder,
    const lib::payload::channel_moderate::v2::Event &event,
    const lib::payload::channel_moderate::v2::Untimeout &action)
{
    builder->channelNotice = Message::ChannelNotice::ModerationUntimeout;
    builder->flags.set(MessageFlag::ModerationAction, MessageFlag::Untimeout);

    QString text;
    bool isShared = event.isFromSharedChat();

    builder.appendUser(event.moderatorUserName, event.moderatorUserLogin, text);
    builder.emplaceSystemTextAndUpdate(uiText("untimedout"), text);
    builder.appendUser(action.userName, action.userLogin, text, isShared);

    if (isShared)
    {
        builder.emplaceSystemTextAndUpdate(uiText("in"), text);
        builder.appendUser(*event.sourceBroadcasterUserName,
                           *event.sourceBroadcasterUserLogin, text, false);
    }

    builder.setMessageAndSearchText(text);
    builder->timeoutUser = action.userLogin.qt();
    builder->timeoutUserID = action.userID.qt();
}

void makeModerateMessage(
    EventSubMessageBuilder &builder,
    const lib::payload::channel_moderate::v2::Event &event,
    const lib::payload::channel_moderate::v2::Delete &action)
{
    builder->flags.set(MessageFlag::DoNotTriggerNotification,
                       MessageFlag::ModerationAction, MessageFlag::Deletion);

    (void)event;
    builder->loginName.clear();
    QString text;
    builder.emplace<TextElement>(uiText("A message from"), MessageElementFlag::Text,
                                 MessageColor::System);
    builder
        .emplace<TextElement>(action.userName.qt(),
                              MessageElementFlag::Username,
                              MessageColor::System, FontStyle::ChatMediumBold)
        ->setLink({Link::UserInfo, action.userLogin.qt()});
    builder.emplace<TextElement>(uiText("was deleted:"), MessageElementFlag::Text,
                                 MessageColor::System);

    auto limit = getSettings()->deletedMessageLengthLimit.getValue();
    if (limit > 0 && action.messageBody.view().length() > limit)
    {
        builder
            .emplace<TextElement>(action.messageBody.qt().left(limit) + "…",
                                  MessageElementFlag::Text, MessageColor::Text)
            ->setLink({Link::JumpToMessage, action.messageID.qt()});

        text.append(action.messageBody.qt().left(limit) + "…");
    }
    else
    {
        builder
            .emplace<TextElement>(action.messageBody.qt(),
                                  MessageElementFlag::Text, MessageColor::Text)
            ->setLink({Link::JumpToMessage, action.messageID.qt()});

        text.append(action.messageBody.qt());
    }

    text = uiText("A message from %1 was deleted: %2")
               .arg(action.userLogin.qt(), text);
    builder.setMessageAndSearchText(text);
    builder->timeoutUser = action.userLogin.qt();
    builder->timeoutUserID = action.userID.qt();
}

void makeModerateMessage(
    EventSubMessageBuilder &builder,
    const lib::payload::channel_moderate::v2::Event &event,
    const lib::payload::channel_moderate::v2::Followers &action)
{
    QString duration;
    if (action.followDurationMinutes > 0)
    {
        duration = uiText("(%1 minutes)").arg(action.followDurationMinutes);
    }
    makeModeMessage(builder, event, u"followers-only"_s, true, duration);
}
void makeModerateMessage(
    EventSubMessageBuilder &builder,
    const lib::payload::channel_moderate::v2::Event &event,
    const lib::payload::channel_moderate::v2::FollowersOff & /*action*/)
{
    makeModeMessage(builder, event, u"followers-only"_s, false);
}

void makeModerateMessage(
    EventSubMessageBuilder &builder,
    const lib::payload::channel_moderate::v2::Event &event,
    const lib::payload::channel_moderate::v2::EmoteOnly & /*action*/)
{
    makeModeMessage(builder, event, u"emote-only"_s, true);
}
void makeModerateMessage(
    EventSubMessageBuilder &builder,
    const lib::payload::channel_moderate::v2::Event &event,
    const lib::payload::channel_moderate::v2::EmoteOnlyOff & /*action*/)
{
    makeModeMessage(builder, event, u"emote-only"_s, false);
}

void makeModerateMessage(EventSubMessageBuilder &builder,
                         const lib::payload::channel_moderate::v2::Event &event,
                         const lib::payload::channel_moderate::v2::Slow &action)
{
    makeModeMessage(builder, event, u"slow"_s, true,
                    uiText("(%1 seconds)").arg(action.waitTimeSeconds));
}
void makeModerateMessage(
    EventSubMessageBuilder &builder,
    const lib::payload::channel_moderate::v2::Event &event,
    const lib::payload::channel_moderate::v2::SlowOff & /*action*/)
{
    makeModeMessage(builder, event, u"slow"_s, false);
}

void makeModerateMessage(
    EventSubMessageBuilder &builder,
    const lib::payload::channel_moderate::v2::Event &event,
    const lib::payload::channel_moderate::v2::Subscribers & /*action*/)
{
    makeModeMessage(builder, event, u"subscribers-only"_s, true);
}
void makeModerateMessage(
    EventSubMessageBuilder &builder,
    const lib::payload::channel_moderate::v2::Event &event,
    const lib::payload::channel_moderate::v2::SubscribersOff & /*action*/)
{
    makeModeMessage(builder, event, u"subscribers-only"_s, false);
}

void makeModerateMessage(
    EventSubMessageBuilder &builder,
    const lib::payload::channel_moderate::v2::Event &event,
    const lib::payload::channel_moderate::v2::Uniquechat & /*action*/)
{
    makeModeMessage(builder, event, u"unique-chat"_s, true);
}
void makeModerateMessage(
    EventSubMessageBuilder &builder,
    const lib::payload::channel_moderate::v2::Event &event,
    const lib::payload::channel_moderate::v2::UniquechatOff & /*action*/)
{
    makeModeMessage(builder, event, u"unique-chat"_s, false);
}

void makeModerateMessage(
    EventSubMessageBuilder &builder,
    const lib::payload::channel_moderate::v2::Event &event,
    const lib::payload::channel_moderate::v2::AutomodTerms &action)
{
    builder->flags.set(MessageFlag::ModerationAction);

    QString text;

    builder.appendUser(event.moderatorUserName, event.moderatorUserLogin, text);
    if (action.action == "add")
    {
        builder.emplaceSystemTextAndUpdate(uiText("added"), text);
    }
    else
    {
        builder.emplaceSystemTextAndUpdate(uiText("removed"), text);
    }

    QString terms;
    for (size_t i = 0; i < action.terms.size(); i++)
    {
        if (i != 0)
        {
            if (i == action.terms.size() - 1)
            {
                if (action.terms.size() == 2)
                {
                    terms.append(uiText(" and "));
                }
                else
                {
                    terms.append(uiText(", and "));
                }
            }
            else
            {
                terms.append(u", ");
            }
        }
        terms.append(u'"');
        terms.append(action.terms[i].qt());
        terms.append(u'"');
    }
    builder.emplaceSystemTextAndUpdate(terms, text);
    // Russian uses a single phrase with the correct agreement for the list.
    if (activeUiLanguage() == u"ru")
    {
        builder.emplaceSystemTextAndUpdate(
            uiText(action.list.qt() == u"blocked"
                       ? "on the AutoMod blocked terms list."
                       : "on the AutoMod permitted terms list."), text);
    }
    else
    {
        builder.emplaceSystemTextAndUpdate(u"as"_s, text);
        if (action.terms.size() == 1)
        {
            builder.emplaceSystemTextAndUpdate(u"a"_s, text);
        }
        builder.emplaceSystemTextAndUpdate(action.list.qt(), text);
        builder.emplaceSystemTextAndUpdate(
            action.terms.size() == 1 ? u"term"_s : u"terms"_s, text);
        builder.emplaceSystemTextAndUpdate(u"on AutoMod."_s, text);
    }

    builder.setMessageAndSearchText(text);
}

void makeModerateMessage(EventSubMessageBuilder &builder,
                         const lib::payload::channel_moderate::v2::Event &event,
                         const lib::payload::channel_moderate::v2::Mod &action)
{
    QString text;

    builder.appendUser(event.moderatorUserName, event.moderatorUserLogin, text);
    builder.emplaceSystemTextAndUpdate(uiText("modded"), text);
    builder.appendUser(action.userName, action.userLogin, text, false);
    builder.emplaceSystemTextAndUpdate(u"."_s, text);

    builder.setMessageAndSearchText(text);
}

void makeModerateMessage(
    EventSubMessageBuilder &builder,
    const lib::payload::channel_moderate::v2::Event &event,
    const lib::payload::channel_moderate::v2::Unmod &action)
{
    QString text;

    builder.appendUser(event.moderatorUserName, event.moderatorUserLogin, text);
    builder.emplaceSystemTextAndUpdate(uiText("unmodded"), text);
    builder.appendUser(action.userName, action.userLogin, text, false);
    builder.emplaceSystemTextAndUpdate(u"."_s, text);

    builder.setMessageAndSearchText(text);
}

void makeModerateMessage(EventSubMessageBuilder &builder,
                         const lib::payload::channel_moderate::v2::Event &event,
                         const lib::payload::channel_moderate::v2::Raid &action)
{
    QString text;

    builder.appendUser(event.moderatorUserName, event.moderatorUserLogin, text);
    builder->flags.set(MessageFlag::Raid);
    builder.emplaceSystemTextAndUpdate(uiText("initiated a raid to"), text);
    builder.appendUser(action.userName, action.userLogin, text, false);
    builder.emplaceSystemTextAndUpdate(u"."_s, text);

    builder.setMessageAndSearchText(text);
}

void makeModerateMessage(
    EventSubMessageBuilder &builder,
    const lib::payload::channel_moderate::v2::Event &event,
    const lib::payload::channel_moderate::v2::Unraid &action)
{
    QString text;

    builder.appendUser(event.moderatorUserName, event.moderatorUserLogin, text);
    builder->flags.set(MessageFlag::Raid);
    builder.emplaceSystemTextAndUpdate(uiText("canceled the raid to"), text);
    builder.appendUser(action.userName, action.userLogin, text, false);
    builder.emplaceSystemTextAndUpdate(u"."_s, text);

    builder.setMessageAndSearchText(text);
}

void makeModerateMessage(
    EventSubMessageBuilder &builder,
    const lib::payload::channel_moderate::v2::Event &event,
    const lib::payload::channel_moderate::v2::UnbanRequest &action)
{
    builder->flags.set(MessageFlag::ModerationAction);

    QString text;

    builder.appendUser(event.moderatorUserName, event.moderatorUserLogin, text);
    if (action.isApproved)
    {
        builder.emplaceSystemTextAndUpdate(uiText("approved"), text);
    }
    else
    {
        builder.emplaceSystemTextAndUpdate(uiText("denied"), text);
    }
    builder.appendOrEmplaceSystemTextAndUpdate(uiText("the unban request from"), text);
    builder.appendUser(action.userName, action.userLogin, text, false);
    if (!action.moderatorMessage.isEmpty())
    {
        builder.emplaceSystemTextAndUpdate(":", text);
        builder.appendOrEmplaceSystemTextAndUpdate(action.moderatorMessage.qt(),
                                                   text);
    }

    builder.setMessageAndSearchText(text);
}

std::pair<MessagePtr, HighlightAlert> makeAutomodHoldMessage(
    TwitchChannel *channel, const QDateTime &time,
    const lib::payload::automod_message_hold::v2::Event &event)
{
    EventSubMessageBuilder builder(channel);
    builder->id = u"automod_" % event.messageID.qt();
    builder->serverReceivedTime = time;
    builder->flags.set(MessageFlag::PubSub, MessageFlag::ModerationAction,
                       MessageFlag::AutoMod,
                       MessageFlag::AutoModOffendingMessageHeader,
                       MessageFlag::AutoModOffendingMessage);
    builder->flags.set(
        MessageFlag::AutoModBlockedTerm,
        std::holds_alternative<lib::automod::BlockedTermReason>(event.reason));

    builder->channelName = event.broadcasterUserLogin.qt();

    // AutoMod shield badge
    builder.emplace<BadgeElement>(makeAutoModBadge(),
                                  MessageElementFlag::BadgeChannelAuthority);
    // AutoMod "username"
    builder.emplace<TextElement>("AutoMod:", MessageElementFlag::Text,
                                 QColor(0, 0, 255), FontStyle::ChatMediumBold);

    // AutoMod header message
    auto reason = std::visit(
        [&](const auto &r) {
            return stringifyAutomodReason(r, event.message.text.qt());
        },
        event.reason);
    const auto header = uiText("Held a message for reason: %1. Allow will post it in chat. ").arg(reason);
    builder.emplace<TextElement>(header,
                                 MessageElementFlag::Text, MessageColor::Text);
    // Allow link button
    builder
        .emplace<TextElement>(uiText("Allow"), MessageElementFlag::Text,
                              MessageColor(QColor(0, 255, 0)),
                              FontStyle::ChatMediumBold)
        ->setLink({Link::AutoModAllow, event.messageID.qt()});
    // Deny link button
    builder
        .emplace<TextElement>(uiText(" Deny"), MessageElementFlag::Text,
                              MessageColor(QColor(255, 0, 0)),
                              FontStyle::ChatMediumBold)
        ->setLink({Link::AutoModDeny, event.messageID.qt()});
    builder.emplace<LinebreakElement>(MessageElementFlag::Text);

    builder
        .emplace<TextElement>(event.broadcasterUserLogin.qt(),
                              MessageElementFlag::ChannelName,
                              MessageColor::System)
        ->setLink({Link::JumpToChannel, event.broadcasterUserLogin.qt()});
    builder.emplace<TimestampElement>(time.time());
    builder.emplace<TwitchModerationElement>();
    builder->loginName = event.userLogin.qt();
    // A held message is a moderation event about this user, not a
    // published chat line. Keep it out of author-only history and counts.
    builder->timeoutUser = builder->loginName;
    builder->timeoutUserID = event.userID.qt();

    auto displayName = localizedDisplayName(event);
    // sender username
    builder.emplace<MentionElement>(
        displayName + ':', event.userLogin.qt(), MessageColor::Text,
        channel->getUserColor(event.userLogin.qt()));
    appendAutomodBody(builder, event);

    builder.setMessageAndSearchText(
        u"AutoMod: " % header % uiText("Allow") % uiText(" Deny") % u" " % displayName % u": " %
        event.message.text.qt());

    QVariantMap tagsMap;
    Communi::TagsRef tags(tagsMap);
    auto highlights =
        builder.parseHighlights(tags, event.message.text.qt(), {});

    return {builder.release(), highlights};
}

MessagePtr makeSuspiciousUserMessageHeader(
    TwitchChannel *channel, const QDateTime &time,
    const lib::payload::channel_suspicious_user_message::v1::Event &event)
{
    EventSubMessageBuilder builder(channel);

    // Builder for low trust user message with explanation
    builder->channelName = event.broadcasterUserLogin.qt();
    builder->serverReceivedTime = time;
    builder->flags.set(MessageFlag::LowTrustUsers);

    // AutoMod shield badge
    builder.emplace<BadgeElement>(makeAutoModBadge(),
                                  MessageElementFlag::BadgeChannelAuthority);

    // Suspicious user header message
    QString prefix = uiText("Suspicious User:");
    builder.emplace<TextElement>(prefix, MessageElementFlag::Text,
                                 MessageColor(QColor(0, 0, 255)),
                                 FontStyle::ChatMediumBold);

    QString headerMessage;
    if (event.lowTrustStatus == lib::suspicious_users::Status::Restricted)
    {
        headerMessage = uiText("Restricted");
        builder->flags.set(MessageFlag::RestrictedMessage);
    }
    else
    {
        headerMessage = uiText("Monitored");
        builder->flags.set(MessageFlag::MonitoredMessage);
    }

    auto hasType = [&](lib::suspicious_users::Type type) {
        return std::ranges::find(event.types, type) != event.types.end();
    };

    if (hasType(lib::suspicious_users::Type::BanEvaderDetector))
    {
        QString evader;
        if (event.banEvasionEvaluation ==
            lib::suspicious_users::BanEvasionEvaluation::Likely)
        {
            evader = uiText("likely");
        }
        else
        {
            evader = uiText("possible");
        }

        headerMessage += uiText(". Detected as %1 ban evader").arg(evader);
    }

    if (hasType(lib::suspicious_users::Type::SharedChannelBan))
    {
        headerMessage += uiText(". Banned in %1 shared channels").arg(event.sharedBanChannelIds.size());
    }

    builder.emplace<TextElement>(headerMessage, MessageElementFlag::Text,
                                 MessageColor::Text);

    builder.setMessageAndSearchText(prefix % u" " % headerMessage);

    return builder.release();
}

MessagePtr makeSuspiciousUserMessageBody(
    TwitchChannel *channel, const QDateTime &time,
    const lib::payload::channel_suspicious_user_message::v1::Event &event)
{
    EventSubMessageBuilder builder(channel);
    builder->channelName = event.broadcasterUserLogin.qt();
    builder->serverReceivedTime = time;
    if (event.lowTrustStatus == lib::suspicious_users::Status::Restricted)
    {
        builder->flags.set(MessageFlag::RestrictedMessage);
    }
    else
    {
        builder->flags.set(MessageFlag::MonitoredMessage);
    }

    builder
        .emplace<TextElement>(event.broadcasterUserLogin.qt(),
                              MessageElementFlag::ChannelName,
                              MessageColor::System)
        ->setLink({Link::JumpToChannel, event.broadcasterUserLogin.qt()});
    builder.emplace<TimestampElement>(time.time());
    builder.emplace<TwitchModerationElement>();
    builder->loginName = event.userLogin.qt();
    builder->flags.set(MessageFlag::PubSub, MessageFlag::LowTrustUsers);

    // sender username
    builder.emplace<MentionElement>(
        event.userName.qt() + ":", event.userLogin.qt(), MessageColor::Text,
        channel->getUserColor(event.userLogin.qt()));

    // sender's message caught by AutoMod
    // XXX: add the structured message here
    builder.emplace<TextElement>(event.message.text.qt(),
                                 MessageElementFlag::Text, MessageColor::Text);

    builder.setMessageAndSearchText(event.userName.qt() % u": " %
                                    event.message.text.qt());

    return builder.release();
}

MessagePtr makeSuspiciousUserUpdate(
    TwitchChannel *channel, const QDateTime &time,
    const lib::payload::channel_suspicious_user_update::v1::Event &event)
{
    EventSubMessageBuilder builder(channel, time);
    builder->flags.set(MessageFlag::DoNotTriggerNotification,
                       MessageFlag::ModerationAction);
    builder->loginName = event.moderatorUserLogin.qt();

    QString text;
    builder.appendUser(event.moderatorUserName, event.moderatorUserLogin, text);

    switch (event.lowTrustStatus)
    {
        case lib::suspicious_users::Status::None: {
            builder.emplaceSystemTextAndUpdate(uiText("removed"), text);
            builder.appendUser(event.userName, event.userLogin, text);
            builder.emplaceSystemTextAndUpdate(
                uiText("from the suspicious user list."), text);
        }
        break;

        case lib::suspicious_users::Status::ActiveMonitoring: {
            builder.emplaceSystemTextAndUpdate(uiText("added"), text);
            builder.appendUser(event.userName, event.userLogin, text);
            builder.emplaceSystemTextAndUpdate(
                uiText("as a monitored suspicious chatter."), text);
        }
        break;

        case lib::suspicious_users::Status::Restricted: {
            builder.emplaceSystemTextAndUpdate(uiText("added"), text);
            builder.appendUser(event.userName, event.userLogin, text);
            builder.emplaceSystemTextAndUpdate(
                uiText("as a restricted suspicious chatter."), text);
        }
        break;
    }

    builder.setMessageAndSearchText(text);

    return builder.release();
}

MessagePtr makeUserMessageHeldMessage(
    TwitchChannel *, const QDateTime &time,
    const lib::payload::channel_chat_user_message_hold::v1::Event &event)
{
    return makeAutoModHeldNotice(time, event.messageID.qt());
}

MessagePtr makeUserMessageUpdateMessage(
    TwitchChannel *channel, const QDateTime &time,
    const lib::payload::channel_chat_user_message_update::v1::Event &event)
{
    using lib::payload::channel_chat_user_message_update::v1::Status;

    QString text("AutoMod: ");
    EventSubMessageBuilder builder(channel);
    builder->serverReceivedTime = time;
    builder->id = u"automod_" % event.messageID.qt();
    builder->loginName = u"automod"_s;
    builder->channelName = event.broadcasterUserLogin.qt();
    builder->flags.set(MessageFlag::PubSub, MessageFlag::AutoMod);

    // AutoMod shield badge
    builder.emplace<BadgeElement>(makeAutoModBadge(),
                                  MessageElementFlag::BadgeChannelAuthority);
    // AutoMod "username"
    builder.emplace<TextElement>("AutoMod:", MessageElementFlag::Text,
                                 QColor(0, 0, 255), FontStyle::ChatMediumBold);

    switch (event.status)
    {
        case Status::Approved:
            text += uiText("Mods have accepted your message.");
            builder.emplace<TextElement>(uiText("Mods have accepted your message."),
                                         MessageElementFlag::Text,
                                         MessageColor::Text);
            break;

        case Status::Denied:
            text += uiText("Mods have denied your message.");
            builder.emplace<TextElement>(uiText("Mods have denied your message."),
                                         MessageElementFlag::Text,
                                         MessageColor::Text);
            break;

        case Status::Invalid:
            text += uiText("Your message was lost in the void.");
            builder.emplace<TextElement>(uiText("Your message was lost in the void."),
                                         MessageElementFlag::Text,
                                         MessageColor::Text);
            break;
    }

    builder.setMessageAndSearchText(text);

    return builder.release();
}

MessagePtrMut makeFollowMessage(
    TwitchChannel *channel, const QDateTime &time,
    const lib::payload::channel_follow::v2::Event &event)
{
    EventSubMessageBuilder builder(channel, time);
    QString text;
    builder.appendUser(event.userName, event.userLogin, text);
    builder.emplaceSystemTextAndUpdate(uiText("followed the channel."), text);
    builder.setMessageAndSearchText(text);
    auto msg = builder.release();
    msg->flags.set(MessageFlag::Follow);
    return msg;
}

}  // namespace chatterino::eventsub
