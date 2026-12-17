// SPDX-FileCopyrightText: 2017 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "messages/MessageBuilder.hpp"
#include "providers/twitch/ModeratorAutoReplies.hpp"
#include "widgets/helper/HighlightToast.hpp"
#include "util/PostToThread.hpp"

#include "Application.hpp"
#include "common/LinkParser.hpp"
#include "common/Literals.hpp"
#include "common/QLogging.hpp"
#include "common/UiLanguage.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "controllers/emotes/EmoteController.hpp"
#include "controllers/highlights/HighlightController.hpp"
#include "controllers/highlights/HighlightResult.hpp"
#include "controllers/ignores/IgnoreController.hpp"
#include "controllers/ignores/IgnorePhrase.hpp"
#include "controllers/userdata/UserDataController.hpp"
#include "messages/AsciiArt.hpp"
#include "messages/layouts/MessageLayoutElement.hpp"
#include "messages/ast/Parser.hpp"
#include "messages/Emote.hpp"
#include "messages/EmoteModifierEffects.hpp"
#include "messages/Image.hpp"
#include "messages/Message.hpp"
#include "messages/MessageColor.hpp"
#include "messages/MessageElement.hpp"
#include "messages/MessageThread.hpp"
#include "providers/badgehq/BadgeHQBadges.hpp"
#include "providers/bluzyrino/BluzyrinoBadges.hpp"
#include "providers/bttv/BttvBadges.hpp"
#include "providers/bttv/BttvEmotes.hpp"
#include "providers/chatsen/ChatsenBadges.hpp"
#include "providers/chatterino/ChatterinoBadges.hpp"
#include "providers/colors/ColorProvider.hpp"
#include "providers/dankchat/DankChatBadges.hpp"
#include "providers/emoji/Emojis.hpp"
#include "providers/ffz/FfzBadges.hpp"
#include "providers/ffz/FfzEmotes.hpp"
#include "providers/ffzap/FfzApBadges.hpp"
#include "providers/folhinha/FolhinhaBadges.hpp"
#include "providers/homies/HomiesBadges.hpp"
#include "providers/jilchat/JilChatBadges.hpp"
#include "providers/limerino/LimerinoBadges.hpp"
#include "providers/links/LinkResolver.hpp"
#include "providers/moltorino/MoltorinoSupporterBadges.hpp"
#include "providers/repetitions/RepeatedMessageDetector.hpp"
#include "providers/seventv/SeventvBadges.hpp"
#include "providers/seventv/SeventvPaints.hpp"
#include "providers/twitch/Mist1XMark.hpp"
#include "providers/seventv/SeventvEmotes.hpp"
#include "providers/seventv/SeventvPersonalEmotes.hpp"
#include "providers/twitch/api/Helix.hpp"
#include "providers/twitch/ChannelPointReward.hpp"
#include "providers/links/ImagePreview.hpp"
#include "providers/twitch/ClipPreview.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "providers/twitch/TwitchBadge.hpp"
#include "providers/twitch/TwitchBadges.hpp"
#include "providers/twitch/TwitchChannel.hpp"
#include "providers/twitch/TwitchIrc.hpp"
#include "providers/twitch/TwitchIrcServer.hpp"
#include "providers/twitch/TwitchUsers.hpp"
#include "providers/twitch/UserColor.hpp"
#include "singletons/Resources.hpp"
#include "singletons/Settings.hpp"
#include "singletons/StreamerMode.hpp"
#include "singletons/Theme.hpp"
#include "singletons/WindowManager.hpp"
#include "util/FormatTime.hpp"
#include "util/Helpers.hpp"
#include "util/IrcHelpers.hpp"
#include "util/QStringHash.hpp"
#include "util/Variant.hpp"
#include "widgets/Window.hpp"

#include <boost/variant.hpp>
#include <QApplication>
#include <QColor>
#include <QDateTime>
#include <QDebug>
#include <QFileInfo>
#include <QStringBuilder>
#include <QTimeZone>

#include <algorithm>
#include <chrono>
#include <unordered_set>
#include <variant>

using namespace chatterino::literals;

namespace {

using namespace chatterino;
using namespace std::chrono_literals;

const QColor AUTOMOD_USER_COLOR{"blue"};

const QString regexHelpString("(\\w+)[.,!?;:]*?$");

// matches a mention with punctuation at the end, like "@username," or "@username!!!" where capture group would return "username"
const QRegularExpression mentionRegex("^@" + regexHelpString);

const QRegularExpression SPACE_REGEX("\\s");

bool isDigit(QChar c)
{
    const auto value = c.unicode();
    return value >= '0' && value <= '9';
}

bool isLowerHexLetter(QChar c)
{
    const auto value = c.unicode();
    return value >= 'a' && value <= 'f';
}

bool isUpperHexLetter(QChar c)
{
    const auto value = c.unicode();
    return value >= 'A' && value <= 'F';
}

bool isLowerLetter(QChar c)
{
    const auto value = c.unicode();
    return value >= 'a' && value <= 'z';
}

QStringView unprefixedUsername(QStringView word)
{
    const auto end = std::ranges::find_if_not(word, [](QChar c) {
        return isDigit(c) || isLowerLetter(c) ||
               (c >= u'A' && c <= u'Z') || c == u'_';
    });
    const auto length = end - word.begin();
    if (length == 0 || !std::all_of(end, word.end(), [](QChar c) {
            return QStringView(u".,!?;:").contains(c);
        }))
    {
        return {};
    }
    return word.first(length);
}

Message::ClientDetectionStatus performClientDetection(const QString &nonce)
{
    using Status = Message::ClientDetectionStatus;

    if (nonce.isEmpty())
    {
        return Status::Abnormal;
    }

    if (nonce.size() >= 8 && nonce.size() <= 12)
    {
        // matches /[a-z0-9]{8,12}/
        const bool mobile =
            std::all_of(nonce.cbegin(), nonce.cend(), [](QChar c) {
                return isDigit(c) || isLowerLetter(c);
            });
        return mobile ? Status::MobileNew : Status::Abnormal;
    }

    if (nonce.size() == 32)
    {
        const bool web = std::all_of(nonce.cbegin(), nonce.cend(), [](QChar c) {
            return isDigit(c) || isLowerHexLetter(c);
        });
        return web ? Status::Web : Status::Abnormal;
    }

    if (nonce.size() == 36)
    {
        if (nonce.at(8) != QLatin1Char('-') ||
            nonce.at(13) != QLatin1Char('-') ||
            nonce.at(18) != QLatin1Char('-') ||
            nonce.at(23) != QLatin1Char('-') ||
            nonce.at(14) != QLatin1Char('4'))
        {
            return Status::Abnormal;
        }

        bool sawLower = false;
        bool sawUpper = false;
        for (const auto c : nonce)
        {
            if (c == QLatin1Char('-'))
            {
                continue;
            }
            if (isDigit(c))
            {
                continue;
            }
            if (isLowerHexLetter(c))
            {
                sawLower = true;
                continue;
            }
            if (isUpperHexLetter(c))
            {
                sawUpper = true;
                continue;
            }

            return Status::Abnormal;
        }

        if (sawLower && sawUpper)
        {
            return Status::Abnormal;
        }
        if (sawUpper)
        {
            return Status::IOS;
        }
        return Status::Android;
    }

    return Status::Abnormal;
}
constexpr QStringView ANONYMOUS_GIFTER_ID = u"274598607";

/// MessageFlag::Subscription message types
const QSet<QString> SUB_MESSAGE_TYPES{
    "sub",      //
    "subgift",  //
    "resub",    // resub messages
};

bool hasBadge(QStringView badges, QStringView badgeName)
{
    for (const auto badge : badges.tokenize(u','))
    {
        if (badge.size() > badgeName.size() && badge.startsWith(badgeName) &&
            badge.at(badgeName.size()) == u'/')
        {
            return true;
        }
    }
    return false;
}

char32_t codePointBefore(const QString &text, qsizetype end, qsizetype &start)
{
    start = end - 1;
    const auto last = text.at(start).unicode();
    if (QChar::isLowSurrogate(last) && start > 0)
    {
        const auto previous = text.at(start - 1).unicode();
        if (QChar::isHighSurrogate(previous))
        {
            --start;
            return QChar::surrogateToUcs4(previous, last);
        }
    }

    return last;
}

bool isDuplicateBypassCodePoint(char32_t codePoint)
{
    // U+034F is Chatterino's own duplicate-message bypass character.
    // U+E0000..U+E007F are Unicode tag characters used by some extensions for
    // the same invisible suffix trick.
    return codePoint == 0x034F ||
           (codePoint >= 0xE0000 && codePoint <= 0xE007F);
}

QString stripTrailingDuplicateBypassSuffix(const QString &content)
{
    qsizetype scan = content.size();
    bool foundBypassCharacter = false;

    while (scan > 0)
    {
        qsizetype start = scan - 1;
        const auto codePoint = codePointBefore(content, scan, start);
        if (isDuplicateBypassCodePoint(codePoint))
        {
            foundBypassCharacter = true;
            scan = start;
            continue;
        }
        if (start == scan - 1 && content.at(start).isSpace())
        {
            scan = start;
            continue;
        }
        break;
    }

    if (!foundBypassCharacter)
    {
        return content;
    }

    return content.left(scan);
}

void appendRepeatedMessageCounter(MessageBuilder &builder, Channel *channel,
                                  Communi::TagsRef tags, const QString &content,
                                  bool senderIsBroadcaster)
{
    auto *detector = getApp()->getRepeatedMessageDetector();
    if (detector == nullptr)
    {
        return;
    }

    const auto badges = tags.getOrEmpty("badges");
    const RepeatedMessageCheck check{
        .channelID = tags.getOrEmpty("room-id"),
        .userID = tags.getOrEmpty("user-id"),
        .messageID = tags.getOrEmpty("id"),
        .message = content,
        .historical = tags.has("historical"),
        .channelCanModerate = channel->hasModRights(),
        .senderIsModerator = tags.getOrEmpty("user-type") == u"mod"_s ||
                             hasBadge(badges, u"moderator"_s),
        .senderIsBroadcaster =
            senderIsBroadcaster || hasBadge(badges, u"broadcaster"_s),
        .senderIsVip = hasBadge(badges, u"vip"_s),
    };

    auto count = detector->check(check);
    if (!count)
    {
        return;
    }

    builder.message().flags.set(MessageFlag::RepeatedMessage);

    QColor color(getSettings()->repeatedMessagesCounterColor.getValue());
    if (!color.isValid())
    {
        color = QColor("#ff3b3b");
    }

    builder
        .emplace<TextElement>(QStringLiteral("x%1").arg(*count),
                              MessageElementFlag::RepeatedMessageCounter,
                              MessageColor(color), FontStyle::ChatMedium)
        ->setTrailingSpace(false);
}

TextElement *appendLiveUpdateEmoteName(MessageBuilder &builder,
                                       const QString &name, const EmotePtr &emote,
                                       QString &messageText)
{
    if (!emote)
    {
        return builder.emplaceSystemTextAndUpdate(name, messageText);
    }
    messageText.append(name);
    messageText.append(' ');
    return builder.emplace<EmoteLinkElement>(emote, MessageElementFlag::Text,
                                              MessageColor::System);
}

void appendLiveUpdateAddRemoveElements(
    MessageBuilder &builder, const QString &platform,
    const std::vector<LiveUpdateEmote> &emotes, bool isAdd, bool isFirstWord,
    QString &messageText)
{
    if (isAdd)
    {
        builder.emplaceSystemTextAndUpdate(uiText(isFirstWord ? "Added" : "added"),
                                           messageText);
    }
    else
    {
        builder.emplaceSystemTextAndUpdate(uiText(isFirstWord ? "Removed" : "removed"),
                                           messageText);
    }

    if (emotes.size() == 1)
    {
        builder.emplaceSystemTextAndUpdate(uiText(" %1 emote ").arg(platform),
                                           messageText);
    }
    else
    {
        builder.emplaceSystemTextAndUpdate(
            uiText(" %1 %2 emotes ").arg(emotes.size()).arg(platform),
            messageText);
    }

    for (size_t i = 0; i < emotes.size(); ++i)
    {
        if (i > 0)
        {
            const auto sep =
                (i == emotes.size() - 1) ? uiText(" and ") : QString(", ");
            builder.emplaceSystemTextAndUpdate(sep, messageText);
        }

        MessageElement *el;
        if (emotes[i].emote)
        {
            messageText.append(emotes[i].name);
            messageText.append(' ');
            el = builder.emplace<EmoteElement>(
                emotes[i].emote, MessageElementFlags{MessageElementFlag::Text,
                                                     MessageElementFlag::Emote},
                MessageColor::System);
            if (!emotes[i].url.isEmpty())
            {
                el->setLink({Link::Url, emotes[i].url});
            }
        }
        else
        {
            el = builder.emplaceSystemTextAndUpdate(emotes[i].name, messageText);
        }
        if (i == emotes.size() - 1)
        {
            el->setTrailingSpace(false);
        }
    }
}

/**
 * Gets the default sound url if the user set one,
 * or the chatterino default ping sound if no url is set.
 */
QUrl getFallbackHighlightSound()
{
    QString path = getSettings()->pathHighlightSound;
    bool fileExists =
        !path.isEmpty() && QFileInfo::exists(path) && QFileInfo(path).isFile();

    if (fileExists)
    {
        return QUrl::fromLocalFile(path);
    }

    return QUrl("qrc:/sounds/ping2.wav");
}

void actuallyTriggerHighlights(const QString &channelName, bool playSound,
                               const QUrl &customSoundUrl, bool windowAlert)
{
    const bool hasFocus = (QApplication::focusWidget() != nullptr);
    const bool resolveFocus =
        !hasFocus || getSettings()->highlightAlwaysPlaySound;

    if (playSound && resolveFocus)
    {
        QUrl soundUrl = customSoundUrl;
        if (soundUrl.isEmpty())
        {
            soundUrl = getFallbackHighlightSound();
        }
        getApp()->getSound()->play(soundUrl);
    }

    if (windowAlert)
    {
        getApp()->getWindows()->sendAlert();
    }
}

bool shouldSuppressHighlightAlert(const QString &channelName)
{
    if (getApp()->getStreamerMode()->isEnabled() &&
        getSettings()->streamerModeMuteMentions)
    {
        // We are in streamer mode with muting mention sounds enabled. Do nothing.
        return true;
    }

    if (getSettings()->isMutedChannel(channelName))
    {
        // Do nothing. Pings are muted in this channel.
        return true;
    }

    return false;
}

QString stylizeUsername(const QString &username, const Message &message)
{
    const QString &localizedName = message.localizedName;
    bool hasLocalizedName = !localizedName.isEmpty();

    // The full string that will be rendered in the chat widget
    QString usernameText;

    switch (getSettings()->usernameDisplayMode.getValue())
    {
        case UsernameDisplayMode::Username: {
            usernameText = username;
        }
        break;

        case UsernameDisplayMode::LocalizedName: {
            if (hasLocalizedName)
            {
                usernameText = localizedName;
            }
            else
            {
                usernameText = username;
            }
        }
        break;

        default:
        case UsernameDisplayMode::UsernameAndLocalizedName: {
            if (hasLocalizedName)
            {
                usernameText = username + "(" + localizedName + ")";
            }
            else
            {
                usernameText = username;
            }
        }
        break;
    }

    if (auto nicknameText = getSettings()->matchNickname(usernameText))
    {
        usernameText = *nicknameText;
    }

    return usernameText;
}

std::optional<EmotePtr> getTwitchBadge(const TwitchBadge &badge,
                                       const TwitchChannel *twitchChannel)
{
    if (auto channelBadge =
            twitchChannel->twitchBadge(badge.key_, badge.value_))
    {
        return channelBadge;
    }

    if (auto globalBadge =
            getApp()->getTwitchBadges()->badge(badge.key_, badge.value_))
    {
        return globalBadge;
    }

    return std::nullopt;
}

void appendBadges(MessageBuilder *builder,
                  const std::vector<TwitchBadge> &badges,
                  const std::unordered_map<QString, QString> &badgeInfos,
                  const TwitchChannel *twitchChannel)
{
    if (twitchChannel == nullptr)
    {
        return;
    }

    for (const auto &badge : badges)
    {
        auto badgeEmote = getTwitchBadge(badge, twitchChannel);
        if (!badgeEmote)
        {
            continue;
        }
        auto tooltip = (*badgeEmote)->tooltip.string;

        if (badge.key_ == "bits")
        {
            const auto &cheerAmount = badge.value_;
            tooltip = QString("Twitch cheer %0").arg(cheerAmount);
        }
        else if (badge.key_ == "moderator" &&
                 getSettings()->useCustomFfzModeratorBadges)
        {
            if (auto customModBadge = twitchChannel->ffzCustomModBadge())
            {
                auto *modBadgeEl = builder->emplace<ModBadgeElement>(
                    *customModBadge, MessageElementFlag::BadgeChannelAuthority);
                modBadgeEl->setTooltip((*customModBadge)->tooltip.string);
                modBadgeEl->setTwitchBadge(badge.key_, badge.value_);
                // early out, since we have to add a custom badge element here
                continue;
            }
        }
        else if (badge.key_ == "vip" && getSettings()->useCustomFfzVipBadges)
        {
            if (auto customVipBadge = twitchChannel->ffzCustomVipBadge())
            {
                auto *vipBadgeEl = builder->emplace<VipBadgeElement>(
                    *customVipBadge, MessageElementFlag::BadgeChannelAuthority);
                vipBadgeEl->setTooltip((*customVipBadge)->tooltip.string);
                vipBadgeEl->setTwitchBadge(badge.key_, badge.value_);
                // early out, since we have to add a custom badge element here
                continue;
            }
        }
        else if (badge.flag_ == MessageElementFlag::BadgeSubscription)
        {
            auto badgeInfoIt = badgeInfos.find(badge.key_);
            if (badgeInfoIt != badgeInfos.end())
            {
                // badge.value_ is 4 chars long if user is subbed on higher tier
                // (tier + amount of months with leading zero if less than 100)
                // e.g. 3054 - tier 3 4,5-year sub. 2108 - tier 2 9-year sub
                const auto &subTier =
                    badge.value_.length() > 3 ? badge.value_.at(0) : '1';
                const auto &subMonths = badgeInfoIt->second;
                tooltip +=
                    QString(" (%1%2 months)")
                        .arg(subTier != '1' ? QString("Tier %1, ").arg(subTier)
                                            : "")
                        .arg(subMonths);
            }
        }
        else if (badge.flag_ == MessageElementFlag::BadgePredictions)
        {
            auto badgeInfoIt = badgeInfos.find(badge.key_);
            if (badgeInfoIt != badgeInfos.end())
            {
                auto infoValue = badgeInfoIt->second;
                auto predictionText =
                    infoValue
                        .replace(R"(\s)", " ")  // standard IRC escapes
                        .replace(R"(\:)", ";")
                        .replace(R"(\\)", R"(\)")
                        .replace("⸝", ",");  // twitch's comma escape
                // Careful, the first character is RIGHT LOW PARAPHRASE BRACKET or U+2E1D, which just looks like a comma

                tooltip = QString("Predicted %1").arg(predictionText);
            }
        }

        auto *badgeEl =
            builder->emplace<BadgeElement>(*badgeEmote, badge.flag_);
        badgeEl->setTooltip(tooltip);
        badgeEl->setTwitchBadge(badge.key_, badge.value_);
    }

    builder->message().twitchBadges = badges;
    builder->message().twitchBadgeInfos = badgeInfos;
}

std::vector<TwitchBadge> appendSharedChatBadges(
    MessageBuilder *builder, const std::vector<TwitchBadge> &sharedBadges,
    const QString &sharedChannelName, const TwitchChannel *twitchChannel)
{
    auto appendedBadges = std::vector<TwitchBadge>{};
    for (const auto &badge : sharedBadges)
    {
        if (badge.key_ != "moderator" && badge.key_ != "vip" &&
            badge.key_ != "lead_moderator")
        {
            continue;
        }

        auto badgeEmote = getTwitchBadge(badge, twitchChannel);
        if (!badgeEmote)
        {
            continue;
        }

        auto tooltip = (*badgeEmote)->tooltip.string;
        if (sharedChannelName != "")
        {
            tooltip = QString("%1 (%2)").arg(tooltip, sharedChannelName);
        }

        auto *badgeEl =
            builder->emplace<BadgeElement>(*badgeEmote, badge.flag_);
        badgeEl->setTooltip(tooltip);
        badgeEl->setTwitchBadge(badge.key_, badge.value_);
        appendedBadges.push_back(badge);
    }

    return appendedBadges;
}

EmotePtr makeSharedChatBadge(const QString &sourceName,
                             const QString &sourceProfileURL,
                             const QString &sourceLogin)
{
    if (!sourceProfileURL.isEmpty())
    {
        auto [urlBegin, urlEnd] = splitOnce(sourceProfileURL, u"300x300");
        QString url28px = urlBegin % u"28x28" % urlEnd;
        QString url70px = urlBegin % u"70x70" % urlEnd;
        QString url150px = urlBegin % u"150x150" % urlEnd;

        auto badgeLink = [&] {
            if (sourceLogin.isEmpty())
            {
                return Url{"https://link.twitch.tv/SharedChatViewer"};
            }

            return Url{u"https://www.twitch.tv/%1"_s.arg(sourceLogin)};
        }();

        return std::make_shared<Emote>(Emote{
            .name = EmoteName{},
            .images =
                ImageSet{
                    // The images should be displayed like an 18x18 image
                    Image::fromUrl({url28px}, 18.F / 28.F),
                    Image::fromUrl({url70px}, 18.F / 70.F),
                    Image::fromUrl({url150px}, 18.F / 150.F),
                },
            .tooltip =
                Tooltip{"Shared Message" +
                        (sourceName.isEmpty() ? "" : " from " + sourceName)},
            .homePage = badgeLink,
        });
    }

    return std::make_shared<Emote>(Emote{
        .name = EmoteName{},
        .images = ImageSet{Image::fromResourcePixmap(
            getResources().twitch.sharedChat, 0.25)},
        .tooltip = Tooltip{"Shared Message" +
                           (sourceName.isEmpty() ? "" : " from " + sourceName)},
        .homePage = Url{"https://link.twitch.tv/SharedChatViewer"},
    });
}

EmotePtr parseEmote(TwitchChannel *twitchChannel, const QString &userID,
                    EmoteNameView name)
{
    // Emote order:
    //  - 7TV Personal Emotes
    //  - FrankerFaceZ Channel
    //  - BetterTTV Channel
    //  - 7TV Channel
    //  - FrankerFaceZ Global
    //  - BetterTTV Global
    //  - 7TV Global

    const auto *globalFfzEmotes = getApp()->getFfzEmotes();
    const auto *globalBttvEmotes = getApp()->getBttvEmotes();
    const auto *globalSeventvEmotes = getApp()->getSeventvEmotes();

    // These are reserved syntax tokens, not ordinary emote aliases. Use the
    // provider icon when available, but effect recognition must not depend on
    // a network request, cold history reload, or an unrelated channel alias.
    if (const auto *spec = emote_modifiers::effectSpec(name.string))
    {
        const auto actual = spec->source == EmoteModifierSource::BetterTTV
                                ? globalBttvEmotes->emote(name)
                                : globalFfzEmotes->emote(name);
        if (actual && (*actual)->modifierPlacement != EmoteModifierPlacement::None)
            return *actual;
        static const auto builtins = [] {
            EmoteMap result;
            for (const auto &effect : emote_modifiers::EFFECT_SPECS)
            {
                Emote emote;
                emote.name = EmoteName{effect.name.toString()};
                emote.tooltip = Tooltip{uiText(effect.description)};
                emote.modifierFlags = effect.flags;
                emote.modifierSource = effect.source;
                emote.modifierPlacement = effect.source == EmoteModifierSource::BetterTTV
                                              ? EmoteModifierPlacement::Prefix : EmoteModifierPlacement::Suffix;
                auto key = emote.name;
                result.emplace(std::move(key), std::make_shared<const Emote>(std::move(emote)));
            }
            return result;
        }();
        const auto found = builtins.find(EmoteName{spec->name.toString()});
        if (found != builtins.end() && getSettings()->enableEmoteModifiers)
            return found->second;
    }

    std::optional<EmotePtr> emote{};

    if (twitchChannel != nullptr)
    {
        // Check for channel emotes
        emote = getApp()->getSeventvPersonalEmotes()->getEmoteForTwitchUser(
            userID, name);
        if (*emote)
        {
            return *emote;
        }

        emote = twitchChannel->ffzEmote(name);
        if (emote)
        {
            return *emote;
        }

        emote = twitchChannel->bttvEmote(name);
        if (emote)
        {
            return *emote;
        }

        emote = twitchChannel->seventvEmote(name);
        if (emote)
        {
            return *emote;
        }
    }

    // Check for global emotes

    emote = globalFfzEmotes->emote(name);
    if (emote)
    {
        return *emote;
    }

    emote = globalBttvEmotes->emote(name);
    if (emote)
    {
        return *emote;
    }

    emote = globalSeventvEmotes->globalEmote(name);
    if (emote)
    {
        return *emote;
    }

    return {};
}

std::pair<QString, bool> parseMessageType(Communi::TagsRef tags)
{
    auto msgId = tags.getOrEmpty("msg-id");

    bool mirrored = msgId == "sharedchatnotice";

    if (mirrored)
    {
        msgId = tags.getOrEmpty("source-msg-id");
    }

    // TODO: room-id & source-room-id comparison?

    return {msgId, mirrored};
}

struct TokenizedText {
    QStringView text;
};
struct TokenizedEmote {
    EmotePtr emote;
    bool trailingSpace = true;
    bool gigantified = false;
};
struct TokenizedGif {
    QString id;
    QStringView originalText;
};
struct TokenizedEmoji {
    EmotePtr emote;
};
struct TokenizedBreak {
};

/// Tokenizes `text` into words and special Twitch items (emotes).
///
/// `visitor` gets called with one of `TokenizedText`, `TokenizedEmote`,
/// `TokenizedGif`.
void tokenizeWords(QStringView text,
                   std::span<const TwitchSpecialOccurrence> specials,
                   int gigantifiedEmoteStart, auto &&visitor)
{
    const char16_t *const start = text.utf16();
    const char16_t *const end = text.utf16() + text.size();

    const char16_t *current = start;
    const char16_t *wordBegin = nullptr;
    bool previousWasSpace = false;
    while (current != end)
    {
        bool isSpecial =
            !specials.empty() && (current - start) == specials[0].start;
        bool isSpace = *current == u' ';
        if (isSpace && previousWasSpace)
        {
            visitor(TokenizedBreak{});
        }
        previousWasSpace = isSpace;
        // Eat the last word if there was one.
        if ((isSpecial || isSpace) && wordBegin)
        {
            visitor(TokenizedText{
                .text = QStringView(wordBegin, current),
            });
            wordBegin = nullptr;
        }

        if (isSpecial)
        {
            const auto &special = specials[0];
            if (current + special.length > end)
            {
                // We should never get out of bounds here as we compute the end
                // ourselves.
                assert(false && "faulty tag parsing");
                return;
            }
            QStringView originalText(current,
                                     static_cast<qsizetype>(special.length));
            current += special.length;

            // A special item at the end always has a trailing space.
            bool trailingSpace = current == end || *current == ' ';
            std::visit(variant::Overloaded{
                           [&](const TwitchEmoteOccurrence &emote) {
                               visitor(TokenizedEmote{
                                   .emote = emote.ptr,
                                   .trailingSpace = trailingSpace,
                                   .gigantified =
                                       special.start == gigantifiedEmoteStart,
                               });
                           },
                           [&](const TwitchGifOccurrence &gif) {
                               visitor(TokenizedGif{
                                   .id = gif.id,
                                   .originalText = originalText,
                               });
                           }},
                       special.data);

            specials = specials.subspan(1);
            continue;
        }

        if (!isSpace && !wordBegin)
        {
            wordBegin = current;
        }
        ++current;
    }

    if (wordBegin)
    {
        visitor(TokenizedText{
            .text = QStringView(wordBegin, end),
        });
    }
}

/// Tokenizes `text` into words, Twitch emotes, and emojis.
///
/// `visitor` gets called with one of `TokenizedText`, `TokenizedEmote`,
/// `TokenizedGif`, `TokenizedEmoji`.
void tokenizeWordsWithEmoji(QStringView text,
                            std::span<const TwitchSpecialOccurrence> emotes,
                            int gigantifiedEmoteStart, auto &&visitor)
{
    tokenizeWords(
        text, emotes, gigantifiedEmoteStart,
        variant::Overloaded{
            [&](TokenizedText tok) {
                for (const auto &item :
                     getApp()->getEmotes()->getEmojis()->parse(tok.text))
                {
                    std::visit(variant::Overloaded{
                                   [&](const EmotePtr &emote) {
                                       visitor(TokenizedEmoji{
                                           .emote = emote,
                                       });
                                   },
                                   [&](QStringView text) {
                                       visitor(TokenizedText{
                                           .text = text,
                                       });
                                   },
                               },
                               item);
                }
            },
            [&](const TokenizedEmote &emote) {
                visitor(emote);
            },
            [&](const TokenizedGif &gif) {
                visitor(gif);
            },
            [&](const TokenizedBreak &) {
                visitor(TokenizedBreak{});
            }});
}

}  // namespace

namespace chatterino {

LiveUpdateEmote::LiveUpdateEmote(EmotePtr emote)
    : name(emote->name.string)
    , url(emote->homePage.string)
    , emote(std::move(emote))
{
}

MessagePtr makeSystemMessage(const QString &text)
{
    return MessageBuilder(systemMessage, text).release();
}

MessagePtr makeSystemMessage(const QString &text, const QTime &time)
{
    return MessageBuilder(systemMessage, text, time).release();
}

MessagePtr makeRaidMessage(const QString &text)
{
    MessageBuilder builder(systemMessage, text);
    builder->flags.set(MessageFlag::Raid);
    return builder.release();
}

MessagePtr tryMakeAutoModHeldNotice(const QString &reason, const QString &code,
                                    const QTime &time)
{
    if (code != u"automod_held" && code != u"msg_automod_held" &&
        reason.compare(u"Your message has been held for review by AutoMod.",
                       Qt::CaseInsensitive) != 0 &&
        reason.compare(u"Hey! Your message is being checked by mods and has not been sent.",
                       Qt::CaseInsensitive) != 0)
    {
        return nullptr;
    }

    return makeAutoModHeldNotice(QDateTime(QDate::currentDate(), time));
}

MessagePtr makeAutoModHeldNotice(const QDateTime &time,
                                 const QString &eventMessageId)
{
    const auto text = uiText("Your message has been held for review by AutoMod.");
    MessageBuilder builder;
    builder.emplace<TimestampElement>(time.toLocalTime().time());
    builder.emplace<TextElement>(text, MessageElementFlag::Text,
                                 MessageColor::Text, FontStyle::ChatMediumBold);
    builder->flags.set(MessageFlag::System, MessageFlag::DoNotTriggerNotification);
    builder->channelNotice = Message::ChannelNotice::AutoModHeld;
    builder->serverReceivedTime = time;
    if (!eventMessageId.isEmpty())
        builder->id = QStringLiteral("automod_") + eventMessageId;
    builder->messageText = text;
    builder->searchText = text;
    return builder.release();
}

MessagePtr makeChatSendDropMessage(const QString &reason, const QString &code)
{
    if (auto held = tryMakeAutoModHeldNotice(reason, code))
    {
        return held;
    }
    return makeSystemMessage(uiText(reason));
}

MessageBuilder::MessageBuilder()
    : message_(std::make_shared<Message>())
{
}

MessageBuilder::MessageBuilder(SystemMessageTag, const QString &text,
                               const QTime &time)
    : MessageBuilder()
{
    this->emplace<TimestampElement>(time);

    // check system message for links
    // (e.g. needed for sub ticket message in sub only mode)
    const QStringList textFragments =
        text.split(SPACE_REGEX, Qt::SkipEmptyParts);
    for (const auto &word : textFragments)
    {
        auto link = linkparser::parse(word);
        if (link)
        {
            this->addLink(*link, word);
            continue;
        }

        this->appendOrEmplaceText(word, MessageColor::System);
    }
    this->message().flags.set(MessageFlag::System);
    this->message().flags.set(MessageFlag::DoNotTriggerNotification);
    this->message().messageText = text;
    this->message().searchText = text;
}

MessagePtrMut MessageBuilder::makeSystemMessageWithUser(
    const QString &text, const QString &loginName, const QString &displayName,
    const MessageColor &userColor, const QTime &time,
    const Communi::IrcMessage &ircMessage, TwitchChannel *channel)
{
    MessageBuilder builder;
    builder.emplace<TimestampElement>(time);

    const auto textFragments = text.split(SPACE_REGEX, Qt::SkipEmptyParts);
    for (const auto &word : textFragments)
    {
        if (word == displayName)
        {
            builder.emplace<MentionElement>(displayName, loginName,
                                            MessageColor::System, userColor);
            continue;
        }

        builder.appendOrEmplaceText(word, MessageColor::System);
    }

    builder->flags.set(MessageFlag::System);
    builder->flags.set(MessageFlag::DoNotTriggerNotification);
    builder->messageText = text;
    builder->searchText = text;

    auto tags = ircMessage.tags();

    builder.parseMessageTags(tags, channel, true);

    return builder.release();
}

MessagePtrMut MessageBuilder::makeSubgiftMessage(Communi::TagsRef tags,
                                                 const QTime &time,
                                                 TwitchChannel *channel)
{
    auto text = parseTagString(tags.getOrEmpty("system-msg"));

    if (auto monthsStr = tags.get("msg-param-gift-months"))
    {
        int months = monthsStr->toInt();
        if (months > 1)
        {
            auto plan = tags.getOrEmpty("msg-param-sub-plan");
            QString name = ANONYMOUS_GIFTER_ID == tags.getOrEmpty("user-id")
                               ? "An anonymous user"
                               : tags.getOrEmpty("display-name");
            text =
                QString("%1 gifted %2 months of a Tier %3 sub to %4!")
                    .arg(name, QString::number(months),
                         plan.isEmpty() ? '1' : plan.at(0),
                         tags.getOrEmpty("msg-param-recipient-display-name"));

            if (auto countStr = tags.get("msg-param-sender-count"))
            {
                int count = countStr->toInt();
                if (count > months)
                {
                    text += QString(" They've gifted %1 months in the channel.")
                                .arg(QString::number(count));
                }
            }
        }
    }

    const auto *userDataController = getApp()->getUserData();
    assert(userDataController != nullptr);

    MessageBuilder builder;
    builder.emplace<TimestampElement>(time);

    auto gifterLogin = tags.getOrEmpty("login");
    auto gifterDisplayName = tags.getOrEmpty("display-name");
    if (gifterDisplayName.isEmpty())
    {
        gifterDisplayName = gifterLogin;
    }

    auto gifterColor =
        twitch::getUserColor(
            {
                .userLogin = gifterLogin,
                .userID = tags.getOrEmpty("user-id"),
                .userDataController = userDataController,
                .channelChatters = channel,
                .color = QColor::fromString(tags.getOrEmpty("color")),
            })
            .value_or(MessageColor::System);

    auto recipientLogin = tags.getOrEmpty("msg-param-recipient-user-name");
    if (recipientLogin.isEmpty())
    {
        recipientLogin = tags.getOrEmpty("msg-param-recipient-name");
    }
    auto recipientDisplayName =
        tags.getOrEmpty("msg-param-recipient-display-name");
    if (recipientDisplayName.isEmpty())
    {
        recipientDisplayName = recipientLogin;
    }

    auto recipientColor =
        twitch::getUserColor(
            {
                .userLogin = recipientLogin,
                .userID = tags.getOrEmpty("msg-param-recipient-id"),

                .userDataController = userDataController,
                .channelChatters = channel,
            })
            .value_or(MessageColor::System);

    const auto textFragments = text.split(SPACE_REGEX, Qt::SkipEmptyParts);
    for (const auto &word : textFragments)
    {
        if (word == gifterDisplayName)
        {
            builder.emplace<MentionElement>(gifterDisplayName, gifterLogin,
                                            MessageColor::System, gifterColor);
            continue;
        }
        if (word.endsWith('!') &&
            word.size() == recipientDisplayName.size() + 1 &&
            word.startsWith(recipientDisplayName))
        {
            builder
                .emplace<MentionElement>(recipientDisplayName, recipientLogin,
                                         MessageColor::System, recipientColor)
                ->setTrailingSpace(false);
            builder.emplace<TextElement>(u"!"_s, MessageElementFlag::Text,
                                         MessageColor::System);
            continue;
        }

        builder.appendOrEmplaceText(word, MessageColor::System);
    }

    builder->flags.set(MessageFlag::System);
    builder->flags.set(MessageFlag::DoNotTriggerNotification);
    builder->messageText = text;
    builder->searchText = text;

    builder.parseMessageTags(tags, channel, true);

    return builder.release();
}

MessageBuilder::MessageBuilder(TimeoutMessageTag, const QString &timeoutUser,
                               const QString &sourceUser,
                               const QString &channel,
                               const QString &systemMessageText, uint32_t times,
                               const QDateTime &time)
    : MessageBuilder()
{
    QString usernameText = systemMessageText.split(" ").at(0);
    QString remainder = systemMessageText.mid(usernameText.length() + 1);
    bool timeoutUserIsFirst =
        usernameText == "You" || timeoutUser == usernameText;
    QString messageText;

    this->emplace<TimestampElement>(time.time());
    this->emplaceSystemTextAndUpdate(usernameText, messageText)
        ->setLink(
            {Link::UserInfo, timeoutUserIsFirst ? timeoutUser : sourceUser});

    auto appendUser = [&](const QString &name) {
        auto pos = remainder.indexOf(name);
        if (pos > 0)
        {
            QString start = remainder.mid(0, pos - 1);
            remainder = remainder.mid(pos + name.length());

            this->emplaceSystemTextAndUpdate(start, messageText);
            auto *el = this->emplaceSystemTextAndUpdate(name, messageText)
                           ->setLink({Link::UserInfo, name});
            if (remainder.startsWith(' '))
            {
                removeFirstQS(remainder);
            }
            else if (!remainder.isEmpty())
            {
                assert(messageText.endsWith(' '));
                removeLastQS(messageText);
                el->setTrailingSpace(false);
            }
        }
    };

    if (!sourceUser.isEmpty())
    {
        // the second username in the message
        appendUser(timeoutUserIsFirst ? sourceUser : timeoutUser);
    }

    if (!channel.isEmpty())
    {
        appendUser(channel);
    }

    const auto suffix = remainder.trimmed();
    this->emplaceSystemTextAndUpdate(
        suffix.isEmpty() ? uiText("(%1 times)").arg(times)
                         : uiText("%1 (%2 times)").arg(suffix).arg(times),
        messageText);

    this->message().messageText = messageText;
    this->message().searchText = messageText;
    this->message().serverReceivedTime = time;
}

MessageBuilder::MessageBuilder(TimeoutMessageTag, const QString &username,
                               const QString &durationInSeconds,
                               bool multipleTimes, const QDateTime &time)
    : MessageBuilder()
{
    QString fullText;
    QString text;

    this->emplace<TimestampElement>(time.time());
    this->emplaceSystemTextAndUpdate(username, fullText)
        ->setLink({Link::UserInfo, username});

    if (!durationInSeconds.isEmpty())
    {
        this->message().channelNotice = Message::ChannelNotice::ModerationTimeout;
        text.append(uiText("has been timed out"));

        // TODO: Implement who timed the user out

        text.append(' ' + uiText("for") + ' ');
        bool ok = true;
        int timeoutSeconds = durationInSeconds.toInt(&ok);
        if (ok)
        {
            text.append(formatUiTime(timeoutSeconds));
        }
    }
    else
    {
        this->message().channelNotice = Message::ChannelNotice::ModerationBan;
        text.append(uiText("has been permanently banned"));
    }

    if (multipleTimes)
    {
        text.append(' ' + uiText("(multiple times)"));
    }

    this->message().flags.set(MessageFlag::System);
    this->message().flags.set(MessageFlag::Timeout);
    this->message().flags.set(MessageFlag::ModerationAction);
    this->message().flags.set(MessageFlag::DoNotTriggerNotification);
    this->message().timeoutUser = username;

    this->emplaceSystemTextAndUpdate(text, fullText);
    this->message().messageText = fullText;
    this->message().searchText = fullText;
    this->message().serverReceivedTime = time;
}

MessageBuilder::MessageBuilder(LiveUpdatesAddEmoteMessageTag /*unused*/,
                               const QString &platform, const QString &actor,
                               const std::vector<LiveUpdateEmote> &emotes,
                               const QDateTime &time)
    : MessageBuilder()
{
    QString messageText;

    this->emplace<TimestampElement>(time.time());
    if (!actor.isEmpty())
    {
        this->emplace<TextElement>(actor, MessageElementFlag::Username,
                                   MessageColor::System)
            ->setLink({Link::UserInfo, actor});
    }
    appendLiveUpdateAddRemoveElements(*this, platform, emotes, true,
                                      actor.isEmpty(), messageText);

    QString finalText;
    if (actor.isEmpty())
    {
        finalText = messageText.trimmed();
    }
    else
    {
        finalText = QString("%1 %2").arg(actor, messageText.trimmed());
    }

    this->message().loginName = actor;
    this->message().messageText = finalText;
    this->message().searchText = finalText;
    this->message().serverReceivedTime = time;

    this->message().flags.set(MessageFlag::System);
    this->message().flags.set(MessageFlag::LiveUpdatesAdd);
    if (platform == u"7TV")
    {
        this->message().channelNotice = Message::ChannelNotice::SevenTVEmoteAdded;
    }
    this->message().flags.set(MessageFlag::DoNotTriggerNotification);
}

MessageBuilder::MessageBuilder(LiveUpdatesRemoveEmoteMessageTag /*unused*/,
                               const QString &platform, const QString &actor,
                               const std::vector<LiveUpdateEmote> &emotes,
                               const QDateTime &time)
    : MessageBuilder()
{
    QString messageText;

    this->emplace<TimestampElement>(time.time());
    if (!actor.isEmpty())
    {
        this->emplace<TextElement>(actor, MessageElementFlag::Username,
                                   MessageColor::System)
            ->setLink({Link::UserInfo, actor});
    }
    appendLiveUpdateAddRemoveElements(*this, platform, emotes, false,
                                      actor.isEmpty(), messageText);

    QString finalText;
    if (actor.isEmpty())
    {
        finalText = messageText.trimmed();
    }
    else
    {
        finalText = QString("%1 %2").arg(actor, messageText.trimmed());
    }

    this->message().loginName = actor;
    this->message().messageText = finalText;
    this->message().searchText = finalText;
    this->message().serverReceivedTime = time;

    this->message().flags.set(MessageFlag::System);
    this->message().flags.set(MessageFlag::LiveUpdatesRemove);
    if (platform == u"7TV")
    {
        this->message().channelNotice = Message::ChannelNotice::SevenTVEmoteRemoved;
    }
    this->message().flags.set(MessageFlag::DoNotTriggerNotification);
}

MessageBuilder::MessageBuilder(LiveUpdatesUpdateEmoteMessageTag /*unused*/,
                               const QString &platform, const QString &actor,
                               const QString &emoteName,
                               const QString &oldEmoteName,
                               const EmotePtr &emote)
    : MessageBuilder()
{
    QString messageText;

    this->emplace<TimestampElement>();
    if (!actor.isEmpty())
    {
        this->emplace<TextElement>(actor, MessageElementFlag::Username,
                                   MessageColor::System)
            ->setLink({Link::UserInfo, actor});
    }
    this->emplaceSystemTextAndUpdate(uiText(actor.isEmpty() ? "Renamed" : "renamed"),
                                     messageText);
    this->emplaceSystemTextAndUpdate(uiText(" %1 emote ").arg(platform),
                                     messageText);
    appendLiveUpdateEmoteName(*this, oldEmoteName, emote, messageText)
        ->setTrailingSpace(false);
    this->emplaceSystemTextAndUpdate(uiText(" to "), messageText);
    appendLiveUpdateEmoteName(*this, emoteName, emote, messageText)
        ->setTrailingSpace(false);
    this->emplaceSystemTextAndUpdate(".", messageText);

    QString finalText;
    if (actor.isEmpty())
    {
        finalText = messageText.trimmed();
    }
    else
    {
        finalText = QString("%1 %2").arg(actor, messageText.trimmed());
    }

    this->message().loginName = actor;
    this->message().messageText = finalText;
    this->message().searchText = finalText;

    this->message().flags.set(MessageFlag::System);
    this->message().flags.set(MessageFlag::LiveUpdatesUpdate);
    this->message().flags.set(MessageFlag::DoNotTriggerNotification);
}

MessageBuilder::MessageBuilder(LiveUpdatesUpdateEmoteSetMessageTag /*unused*/,
                               const QString &platform, const QString &actor,
                               const QString &emoteSetName)
    : MessageBuilder()
{
    auto text = uiText("switched the active %1 Emote Set to \"%2\".")
                    .arg(platform, emoteSetName);

    this->emplace<TimestampElement>();
    this->emplace<TextElement>(actor, MessageElementFlag::Username,
                               MessageColor::System)
        ->setLink({Link::UserInfo, actor});
    this->emplace<TextElement>(text, MessageElementFlag::Text,
                               MessageColor::System);

    auto finalText = QString("%1 %2").arg(actor, text);

    this->message().loginName = actor;
    this->message().messageText = finalText;
    this->message().searchText = finalText;

    this->message().flags.set(MessageFlag::System);
    this->message().flags.set(MessageFlag::LiveUpdatesUpdate);
    this->message().flags.set(MessageFlag::DoNotTriggerNotification);
}

MessageBuilder::MessageBuilder(ImageUploaderResultTag /*unused*/,
                               const QString &imageLink,
                               const QString &deletionLink,
                               size_t imagesStillQueued, size_t secondsLeft)
    : MessageBuilder()
{
    this->message().flags.set(MessageFlag::System);
    this->message().flags.set(MessageFlag::DoNotTriggerNotification);

    this->emplace<TimestampElement>();

    using MEF = MessageElementFlag;
    auto addText = [this](QString text,
                          MessageColor color =
                              MessageColor::System) -> TextElement * {
        this->message().searchText += text;
        this->message().messageText += text;
        return this->emplace<TextElement>(text, MEF::Text, color);
    };

    addText(uiText("Your image has been uploaded to"));

    // ASSUMPTION: the user gave this uploader configuration to the program
    // therefore they trust that the host is not wrong/malicious. This doesn't obey getSettings()->lowercaseDomains.
    // This also ensures that the LinkResolver doesn't get these links.
    addText(imageLink, MessageColor::Link)
        ->setLink({Link::Url, imageLink})
        ->setTrailingSpace(!deletionLink.isEmpty());

    if (!deletionLink.isEmpty())
    {
        addText("(Deletion link:");
        addText(deletionLink, MessageColor::Link)
            ->setLink({Link::Url, deletionLink})
            ->setTrailingSpace(false);
        addText(")")->setTrailingSpace(false);
    }
    addText(".");

    if (imagesStillQueued == 0)
    {
        return;
    }

    addText(uiText("%1 left. Please wait until all of them are uploaded. "
                    "About %2 seconds left.")
                .arg(imagesStillQueued)
                .arg(secondsLeft));
}

Message *MessageBuilder::operator->()
{
    return this->message_.get();
}

Message &MessageBuilder::message()
{
    return *this->message_;
}

MessagePtrMut MessageBuilder::release()
{
    if (this->message_ != nullptr)
    {
        this->flushPendingModifiers();
        for (auto &[slug, url] : this->clipCards_)
        {
            this->emplace<ClipCardElement>(std::move(slug), std::move(url));
        }
        for (auto &url : this->imagePreviews_)
        {
            this->emplace<ImagePreviewElement>(std::move(url));
        }
    }
    this->clipCards_.clear();
    this->imagePreviews_.clear();
    std::shared_ptr<Message> ptr;
    this->message_.swap(ptr);
    return ptr;
}

std::weak_ptr<const Message> MessageBuilder::weakOf()
{
    return this->message_;
}

void MessageBuilder::append(std::unique_ptr<MessageElement> element)
{
    this->message().elements.push_back(std::move(element));
}

void MessageBuilder::addLink(const linkparser::Parsed &parsedLink,
                             QStringView source, const QString &textOverride)
{
    this->addLink(parsedLink, source, textOverride, true);
}

void MessageBuilder::addLink(const linkparser::Parsed &parsedLink,
                             QStringView source, const QString &textOverride, bool withPreviews)
{
    QString lowercaseLinkString;
    QString origLink = parsedLink.link.toString();
    QString fullUrl;

    if (parsedLink.protocol.isNull())
    {
        fullUrl = QStringLiteral("http://") + origLink;
    }
    else
    {
        lowercaseLinkString += parsedLink.protocol;
        fullUrl = origLink;
    }

    lowercaseLinkString += parsedLink.host.toString().toLower();
    lowercaseLinkString += parsedLink.rest;

    if (!textOverride.isEmpty())
    {
        origLink = textOverride;
        lowercaseLinkString = textOverride;
    }

    auto textColor = MessageColor(MessageColor::Link);

    if (parsedLink.hasPrefix(source))
    {
        this->emplace<TextElement>(parsedLink.prefix(source).toString(),
                                   MessageElementFlag::Text, this->textColor_)
            ->setTrailingSpace(false);
    }
    auto *el = this->emplace<LinkElement>(
        LinkElement::Parsed{.lowercase = lowercaseLinkString,
                            .original = origLink},
        fullUrl, MessageElementFlag::Text, textColor);
    if (parsedLink.hasSuffix(source))
    {
        el->setTrailingSpace(false);
        this->emplace<TextElement>(parsedLink.suffix(source).toString(),
                                   MessageElementFlag::Text, this->textColor_);
    }

    if (!withPreviews)
        return;

    // Titles in chat and unshortening need the page info up front;
    // otherwise previews load on hover.
    if (getSettings()->unshortLinks || getSettings()->showLinkTitles)
    {
        getApp()->getLinkResolver()->resolve(el->linkInfo());
    }

    // A Twitch clip also gets a card under the message (two at most).
    if (this->clipCards_.size() < 2)
    {
        auto slug = clippreview::clipSlug(fullUrl);
        if (!slug.isEmpty() &&
            std::ranges::none_of(this->clipCards_, [&](const auto &card) {
                return card.first == slug;
            }))
        {
            this->clipCards_.emplace_back(std::move(slug), fullUrl);
            return;
        }
    }

    // A link to a picture shows the picture under the message (two at most).
    if (this->imagePreviews_.size() < 2 && getSettings()->showImagePreviews &&
        imagepreview::isImageLink(fullUrl))
    {
        const auto key = imagepreview::key(fullUrl);
        if (std::ranges::none_of(this->imagePreviews_, [&](const auto &url) {
                return imagepreview::key(url) == key;
            }))
        {
            this->imagePreviews_.push_back(fullUrl);
        }
    }
}

bool MessageBuilder::isIgnored(const QString &originalMessage,
                               const QString &userID, const Channel *channel)
{
    return isIgnoredMessage({
        .message = originalMessage,
        .twitchUserID = userID,
        .isMod = channel->isMod(),
        .isBroadcaster = channel->isBroadcaster(),
    });
}

MessageElement *MessageBuilder::appendOrEmplaceText(
    const QString &text, MessageColor color, MessageElementFlags messageFlags,
    FontStyle style)
{
    auto fallback = [&] {
        return this->emplace<TextElement>(text, messageFlags, color, style);
    };
    if (this->message_->elements.empty())
    {
        return fallback();
    }

    auto *back =
        dynamic_cast<TextElement *>(this->message_->elements.back().get());
    if (!back ||                                 //
        back->fontStyle() != style ||            //
        dynamic_cast<MentionElement *>(back) ||  //
        dynamic_cast<LinkElement *>(back) ||     //
        !back->hasTrailingSpace() ||             //
        back->getFlags() != messageFlags ||      //
        back->color() != color)
    {
        return fallback();
    }

    back->appendText(text);

    return back;
}

void MessageBuilder::appendOrEmplaceSystemTextAndUpdate(const QString &text,
                                                        QString &toUpdate)
{
    toUpdate.append(text);
    toUpdate.append(' ');
    this->appendOrEmplaceText(text, MessageColor::System);
}

void MessageBuilder::triggerHighlights(const Channel *channel,
                                       const HighlightAlert &alert)
{
    MessageBuilder::triggerHighlights(channel, nullptr, alert);
}

void MessageBuilder::triggerHighlights(const Channel *channel,
                                       const MessagePtr &message,
                                       const HighlightAlert &alert)
{
    if (!alert.windowAlert && !alert.playSound)
    {
        return;
    }

    if (channel == nullptr)
    {
        return;
    }

    const auto &channelName = channel->getName();
    if (shouldSuppressHighlightAlert(channelName))
    {
        return;
    }

    actuallyTriggerHighlights(channelName, alert.playSound, alert.customSound,
                              alert.windowAlert);

    // «Мигать на панели задач» also shows a card at the top of the window
    // unless that channel is on the open tab.
    if (alert.windowAlert && message)
    {
        runInGuiThread([channelName, message] {
            showHighlightToast(channelName, message);
        });
    }

    if (alert.playSound)
    {
        getApp()->getWindows()->notifyTrayHighlight(channel, message, true);
    }
}

void MessageBuilder::appendChannelPointRewardMessage(
    const ChannelPointReward &reward, bool isMod, bool isBroadcaster)
{
    if (isIgnoredMessage({
            .message = {},
            .twitchUserID = reward.user.id,
            .isMod = isMod,
            .isBroadcaster = isBroadcaster,
        }))
    {
        return;
    }

    this->emplace<TimestampElement>();
    QString redeemed = uiText("Redeemed");
    QStringList textList;
    if (!reward.isUserInputRequired)
    {
        this->emplace<TextElement>(
                reward.user.login, MessageElementFlag::ChannelPointReward,
                MessageColor::Text, FontStyle::ChatMediumBold)
            ->setLink({Link::UserInfo, reward.user.login});
        redeemed = uiText("redeemed");
        textList.append(reward.user.login);
    }
    this->emplace<TextElement>(redeemed,
                               MessageElementFlag::ChannelPointReward);
    if (reward.id == "CELEBRATION")
    {
        const auto emotePtr =
            getApp()->getEmotes()->getTwitchEmotes()->getOrCreateEmote(
                EmoteId{reward.emoteId}, EmoteName{reward.emoteName});
        this->emplace<EmoteElement>(emotePtr,
                                    MessageElementFlag::ChannelPointReward,
                                    MessageColor::Text);
    }
    this->emplace<TextElement>(reward.title,
                               MessageElementFlag::ChannelPointReward,
                               MessageColor::Text, FontStyle::ChatMediumBold);
    this->emplace<ScalingImageElement>(
        reward.image, MessageElementFlag::ChannelPointRewardImage);
    this->emplace<TextElement>(QString::number(reward.cost),
                               MessageElementFlag::ChannelPointReward,
                               MessageColor::Text, FontStyle::ChatMediumBold);
    if (reward.isBits)
    {
        this->emplace<TextElement>(
            uiText("bits"), MessageElementFlag::ChannelPointReward, MessageColor::Text,
            FontStyle::ChatMediumBold);
    }
    if (reward.isUserInputRequired)
    {
        this->emplace<LinebreakElement>(MessageElementFlag::ChannelPointReward);
    }

    this->message().flags.set(MessageFlag::RedeemedChannelPointReward);

    textList.append({redeemed, reward.title, QString::number(reward.cost)});
    this->message().messageText = textList.join(" ");
    this->message().searchText = textList.join(" ");
    if (!reward.user.login.isEmpty())
    {
        this->message().loginName = reward.user.login;
    }

    this->message().reward = std::make_shared<ChannelPointReward>(reward);
}

MessagePtr MessageBuilder::makeChannelPointRewardMessage(
    const ChannelPointReward &reward, bool isMod, bool isBroadcaster)
{
    MessageBuilder builder;

    builder.appendChannelPointRewardMessage(reward, isMod, isBroadcaster);

    return builder.release();
}

MessagePtr MessageBuilder::makeLiveMessage(const HelixMinimalUser &channel,
                                           const QString &title,
                                           MessageFlags extraFlags)
{
    MessageBuilder builder;
    builder->channelNotice = Message::ChannelNotice::StreamLive;

    const auto channelName =
        channel.formatted(getSettings()->usernameDisplayMode.getEnum());
    builder.emplace<TimestampElement>();
    builder.emplace<MentionElement>(channelName, channel.login,
                                    MessageColor::Text, MessageColor::Text,
                                    MessageElementFlag::Username);

    const auto status = getSettings()->showTitleInLiveMessage && !title.isEmpty()
                            ? uiText("is live: %1").arg(title)
                            : uiText("is live!");
    builder.emplace<TextElement>(status, MessageElementFlag::Text,
                                 MessageColor::Text);
    builder.message().messageText = channelName % u' ' % status;
    builder.message().searchText = builder.message().messageText;
    builder.message().id = channel.id;

    if (!extraFlags.isEmpty())
    {
        builder.message().flags.set(extraFlags);
    }

    return builder.release();
}

MessagePtr MessageBuilder::makeOfflineSystemMessage(
    const HelixMinimalUser &channel)
{
    MessageBuilder builder;
    builder->channelNotice = Message::ChannelNotice::StreamOffline;
    const auto channelName =
        channel.formatted(getSettings()->usernameDisplayMode.getEnum());
    builder.emplace<TimestampElement>();
    builder.message().flags.set(MessageFlag::System);
    builder.message().flags.set(MessageFlag::DoNotTriggerNotification);
    builder.emplace<MentionElement>(channelName, channel.login,
                                    MessageColor::System, MessageColor::System,
                                    MessageElementFlag::Username);
    const auto status = uiText("is now offline.");
    builder.emplace<TextElement>(status, MessageElementFlag::Text,
                                 MessageColor::System);
    builder.message().messageText = channelName % u' ' % status;
    builder.message().searchText = builder.message().messageText;
    builder.message().id = channel.id;

    return builder.release();
}

MessagePtr MessageBuilder::makeHostingSystemMessage(const QString &channelName,
                                                    bool hostOn)
{
    MessageBuilder builder;
    QString text;
    builder.emplace<TimestampElement>();
    builder.message().flags.set(MessageFlag::System);
    builder.message().flags.set(MessageFlag::DoNotTriggerNotification);
    if (hostOn)
    {
        builder.emplace<TextElement>("Now hosting", MessageElementFlag::Text,
                                     MessageColor::System);
        builder
            .emplace<TextElement>(
                channelName + ".", MessageElementFlag::Username,
                MessageColor::System, FontStyle::ChatMediumBold)
            ->setLink({Link::UserInfo, channelName});
        text = QString("Now hosting %1.").arg(channelName);
    }
    else
    {
        builder
            .emplace<TextElement>(channelName, MessageElementFlag::Username,
                                  MessageColor::System,
                                  FontStyle::ChatMediumBold)
            ->setLink({Link::UserInfo, channelName});
        builder.emplace<TextElement>("has gone offline. Exiting host mode.",
                                     MessageElementFlag::Text,
                                     MessageColor::System);
        text =
            QString("%1 has gone offline. Exiting host mode.").arg(channelName);
    }
    builder.message().messageText = text;
    builder.message().searchText = text;
    return builder.release();
}

MessagePtr MessageBuilder::makeDeletionMessageFromIRC(
    const MessagePtr &originalMessage, const QDateTime &time)
{
    MessageBuilder builder;

    // History and live IRC use the deletion event's full timestamp. If an
    // older history provider omitted it, never sort the deletion before its
    // original message.
    const auto &originalTime = originalMessage->serverReceivedTime;
    const auto eventTime = originalTime.isValid() &&
                                   (!time.isValid() || time < originalTime)
                               ? originalTime
                               : time;
    builder.emplace<TimestampElement>(eventTime.time());
    builder.message().serverReceivedTime = eventTime;
    builder.message().channelName = originalMessage->channelName;
    builder.message().platform = originalMessage->platform;
    builder.message().flags.set(MessageFlag::System);
    builder.message().flags.set(MessageFlag::DoNotTriggerNotification);
    builder.message().flags.set(MessageFlag::ModerationAction);
    builder.message().flags.set(MessageFlag::Deletion);
    // TODO(mm2pl): If or when jumping to a single message gets implemented a link,
    // add a link to the originalMessage
    builder.emplace<TextElement>(uiText("A message from"), MessageElementFlag::Text,
                                 MessageColor::System);
    // YouTube stores channel IDs in loginName; UserInfo links expect the
    // display name (same as normal YouTube chat messages).
    const QString userInfoName =
        originalMessage->platform == MessagePlatform::YouTube &&
                !originalMessage->displayName.isEmpty()
            ? originalMessage->displayName
            : originalMessage->loginName;
    builder
        .emplace<TextElement>(originalMessage->displayName,
                              MessageElementFlag::Username,
                              MessageColor::System, FontStyle::ChatMediumBold)
        ->setLink({Link::UserInfo, userInfoName});
    builder.emplace<TextElement>(uiText("was deleted:"), MessageElementFlag::Text,
                                 MessageColor::System);

    auto deletedMessageText = originalMessage->messageText;
    auto limit = getSettings()->deletedMessageLengthLimit.getValue();
    if (limit > 0 && deletedMessageText.length() > limit)
    {
        deletedMessageText = deletedMessageText.left(limit) + "…";
    }

    builder
        .emplace<TextElement>(deletedMessageText, MessageElementFlag::Text,
                              MessageColor::Text)
        ->setLink({Link::JumpToMessage, originalMessage->id});
    builder.message().timeoutUser = originalMessage->loginName;
    builder.message().timeoutUserID = originalMessage->userID;

    const auto deletionText =
        uiText("A message from %1 was deleted: %2")
            .arg(originalMessage->loginName, deletedMessageText);
    builder.message().messageText = deletionText;
    builder.message().searchText = deletionText;

    return builder.release();
}

MessagePtr MessageBuilder::makeListOfUsersMessage(QString prefix,
                                                  QStringList users,
                                                  Channel *channel,
                                                  MessageFlags extraFlags)
{
    MessageBuilder builder;

    QString text = prefix + users.join(", ");

    builder.message().messageText = text;
    builder.message().searchText = text;

    builder.emplace<TimestampElement>();
    builder.message().flags.set(MessageFlag::System);
    builder.message().flags.set(MessageFlag::DoNotTriggerNotification);
    builder.emplace<TextElement>(prefix, MessageElementFlag::Text,
                                 MessageColor::System);
    bool isFirst = true;
    auto *tc = dynamic_cast<TwitchChannel *>(channel);
    for (const QString &username : users)
    {
        if (!isFirst)
        {
            // this is used to add the ", " after each but the last entry
            builder.emplace<TextElement>(",", MessageElementFlag::Text,
                                         MessageColor::System);
        }
        isFirst = false;

        MessageColor color = MessageColor::System;

        if (tc)
        {
            if (auto userColor = tc->getUserColor(username);
                userColor.isValid())
            {
                color = MessageColor(userColor);
            }
        }

        // TODO: Ensure we make use of display name / username(login name) correctly here
        builder
            .emplace<MentionElement>(username, username, MessageColor::System,
                                     color)
            ->setTrailingSpace(false);
    }

    if (!extraFlags.isEmpty())
    {
        builder.message().flags.set(extraFlags);
    }

    return builder.release();
}

MessagePtr MessageBuilder::makeListOfUsersMessage(
    QString prefix, const std::vector<HelixModerator> &users, Channel *channel,
    MessageFlags extraFlags)
{
    MessageBuilder builder;

    QString text = prefix;

    builder.emplace<TimestampElement>();
    builder.message().flags.set(MessageFlag::System);
    builder.message().flags.set(MessageFlag::DoNotTriggerNotification);
    builder.emplace<TextElement>(prefix, MessageElementFlag::Text,
                                 MessageColor::System);
    bool isFirst = true;
    auto *tc = dynamic_cast<TwitchChannel *>(channel);
    for (const auto &user : users)
    {
        if (!isFirst)
        {
            // this is used to add the ", " after each but the last entry
            builder.emplace<TextElement>(",", MessageElementFlag::Text,
                                         MessageColor::System);
            text += QString(", %1").arg(user.userName);
        }
        else
        {
            text += user.userName;
        }
        isFirst = false;

        MessageColor color = MessageColor::System;

        if (tc)
        {
            if (auto userColor = tc->getUserColor(user.userLogin);
                userColor.isValid())
            {
                color = MessageColor(userColor);
            }
        }

        builder
            .emplace<MentionElement>(user.userName, user.userLogin,
                                     MessageColor::System, color)
            ->setTrailingSpace(false);
    }

    builder.message().messageText = text;
    builder.message().searchText = text;

    if (!extraFlags.isEmpty())
    {
        builder.message().flags.set(extraFlags);
    }

    return builder.release();
}

MessagePtrMut MessageBuilder::makeMissingScopesMessage(
    const QString &missingScopes)
{
    QString warnText =
        u"Your account is missing the following permission(s): " %
        missingScopes % u". Some features might not work correctly.";
    auto linkText = u"Consider re-adding your account."_s;

    MessageBuilder builder;
    QString text = warnText % ' ' % linkText;
    builder->messageText = text;
    builder->searchText = text;
    builder->flags.set(MessageFlag::System,
                       MessageFlag::DoNotTriggerNotification);

    builder.emplace<TimestampElement>();
    builder.emplace<TextElement>(warnText, MessageElementFlag::Text,
                                 MessageColor::System);
    builder
        .emplace<TextElement>(linkText, MessageElementFlag::Text,
                              MessageColor::Link)
        ->setLink({Link::OpenAccountsPage, {}});

    return builder.release();
}

MessagePtrMut MessageBuilder::makeClearChatMessage(const QDateTime &now,
                                                   const QString &actor,
                                                   const QString &channelName,
                                                   uint32_t count)
{
    MessageBuilder builder;
    builder.emplace<TimestampElement>(now.time());
    builder->channelName = channelName;
    builder->count = count;
    builder->serverReceivedTime = now;
    builder.message().flags.set(
        MessageFlag::System, MessageFlag::DoNotTriggerNotification,
        MessageFlag::ClearChat, MessageFlag::ModerationAction);

    QString messageText;
    if (actor.isEmpty())
    {
        builder.emplaceSystemTextAndUpdate(
            uiText("Chat has been cleared by a moderator"), messageText);
    }
    else
    {
        builder.message().flags.set(MessageFlag::PubSub);
        builder.emplace<MentionElement>(actor, actor, MessageColor::System,
                                        MessageColor::System);
        messageText = actor + ' ';
        builder.emplaceSystemTextAndUpdate(uiText("cleared the chat"), messageText);
        builder->timeoutUser = actor;
    }

    if (count > 1)
    {
        builder.appendOrEmplaceSystemTextAndUpdate(
            uiText("(%1 times)").arg(count), messageText);
    }

    builder->messageText = messageText;
    builder->searchText = messageText;

    return builder.release();
}

std::pair<MessagePtrMut, HighlightAlert> MessageBuilder::makeIrcMessage(
    /* mutable */ Channel *channel, const Communi::IrcMessage *ircMessage,
    const MessageParseArgs &args, /* mutable */ QString content,
    const QString::size_type messageOffset,
    const std::shared_ptr<MessageThread> &thread, const MessagePtr &parent)
{
    assert(ircMessage != nullptr);
    assert(channel != nullptr);

    auto tags = ircMessage->tags();
    content = stripTrailingDuplicateBypassSuffix(content);
    if (args.allowIgnore)
    {
        bool ignored = MessageBuilder::isIgnored(
            content, tags.getOrEmpty("user-id"), channel);
        if (ignored)
        {
            return {};
        }
    }

    const auto hasContent = !content.isEmpty();

    auto *twitchChannel = dynamic_cast<TwitchChannel *>(channel);

    // Resolve the receiving room before matching the first live message.
    MessageBuilder::parseRoomID(tags, twitchChannel);
    if (args.allowModeratorAutoReply && twitchChannel)
    {
        if (auto *moderator = ModeratorAutoReplies::existing())
            moderator->maybeReply(*twitchChannel, tags, content, ircMessage->nick());
    }

    auto userID = tags.getOrEmpty("user-id");

    MessageBuilder builder;
    // calculate timestamp
    builder->serverReceivedTime = calculateMessageTime(ircMessage);

    builder.parseUsernameColor(tags, userID);
    builder->userID = userID;

    if (args.isAction)
    {
        builder.textColor_ = builder.message_->usernameColor;
        builder->flags.set(MessageFlag::Action);
    }

    builder->flags.set(MessageFlag::GigantifiedEmote, args.isGigantifiedEmote);

    builder.parseUsername(ircMessage, twitchChannel,
                          args.trimSubscriberUsername);

    builder->flags.set(MessageFlag::Collapsed);

    bool senderIsBroadcaster = builder->loginName == channel->getName();
    bool userIsStaffOrBroadcaster = channel->isBroadcaster();

    builder->channelName = channel->getName();

    builder.parseMessageID(tags);

    twitchChannel = builder.parseSharedChatInfo(tags, twitchChannel);

    // If it is a reward it has to be appended first
    if (!args.channelPointRewardId.isEmpty())
    {
        assert(twitchChannel != nullptr);
        auto reward =
            twitchChannel->channelPointReward(args.channelPointRewardId);
        if (reward)
        {
            builder.appendChannelPointRewardMessage(*reward, channel->isMod(),
                                                    channel->isBroadcaster());
        }
        builder->flags.set(MessageFlag::RedeemedChannelPointReward);
    }

    builder.appendChannelName(channel);
    builder->serverReceivedTime = calculateMessageTime(ircMessage);

    if (auto nonce = tags.get("client-nonce"))
    {
        const auto &nonceString = *nonce;
        const auto status = performClientDetection(nonceString);
        if (getSettings()->nonceFuckeryEnabled &&
            status == Message::ClientDetectionStatus::Abnormal &&
            getSettings()->abnormalNonceDetection)
        {
            auto link = linkparser::parse(nonceString);

            builder.emplace<TimestampElement>(
                builder->serverReceivedTime.time());
            builder.emplace<TextElement>(
                "Abnormal nonce:", MessageElementFlag::ChannelPointReward,
                MessageColor::System);
            if (link)
            {
                builder.addLink(*link, nonceString);
            }
            else
            {
                builder.emplace<TextElement>(
                    nonceString, MessageElementFlag::ChannelPointReward,
                    MessageColor::Text);
            }
            builder.emplace<LinebreakElement>(
                MessageElementFlag::ChannelPointReward);
        }
        builder.message().clientDetection = status;
        if (mist1xmark::isMarked(nonceString))
        {
            mist1xmark::remember(tags.getOrEmpty("user-id"));
        }
    }

    if (tags.has("rm-deleted"))
    {
        builder->flags.set(MessageFlag::Disabled);
    }

    builder.parseMessageTags(tags, twitchChannel, hasContent);

    if (hasContent)
    {
        // Message has text contents
        if (tags.getOrEmpty("first-msg") == "1")
        {
            builder->flags.set(MessageFlag::FirstMessage);
        }

        if (auto bits = tags.get("bits"))
        {
            builder->flags.set(MessageFlag::CheerMessage);
            builder->bits = bits->toInt();
        }

        // reply threads
        builder.parseThread(content, tags, channel, thread, parent);

        // add timestamp
        builder.emplace<TimestampElement>(builder->serverReceivedTime.time());

        const bool senderIsModerator =
            tags.getOrEmpty("user-type") == u"mod"_s ||
            hasBadge(tags.getOrEmpty("badges"), u"moderator"_s) ||
            hasBadge(tags.getOrEmpty("badges"), u"lead_moderator"_s);
        const bool senderIsModOrBroadcaster =
            senderIsModerator || senderIsBroadcaster;
        const auto currentUser = getApp()->getAccounts()->twitch.getCurrent();
        const bool senderIsCurrentUser =
            (currentUser->getUserId().isEmpty()
                 ? builder->loginName.compare(currentUser->getUserName(),
                                              Qt::CaseInsensitive) == 0
                 : userID == currentUser->getUserId());

        bool canModerateUser = [&] {
            if (senderIsBroadcaster)
            {
                // You cannot timeout the broadcaster
                return false;
            }

            if (senderIsModerator && !userIsStaffOrBroadcaster)
            {
                // You cannot timeout moderators UNLESS you are Twitch Staff or the broadcaster of the channel
                // TODO: This is actually incorrect now - Twitch Staff do not have universal permission to timeout moderators anymore
                return false;
            }

            return true;
        }();
        if (!args.isReceivedWhisper && !args.isSentWhisper &&
            (canModerateUser || senderIsModOrBroadcaster || senderIsCurrentUser))
        {
            builder.emplace<TwitchModerationElement>(
                canModerateUser, senderIsModOrBroadcaster, senderIsCurrentUser);
        }

        builder.appendTwitchBadges(tags, twitchChannel);

        builder.appendGlobalBadges(userID, twitchChannel);

        builder.appendUsername(tags, args);

        TextState textState{.twitchChannel = twitchChannel, .userID = userID};

        if (auto optBits = tags.get("bits"))
        {
            textState.hasBits = true;
            textState.bitsLeft = optBits->toInt();
        }

        // Twitch emotes
        auto twitchSpecials = parseTwitchOccurrences(
            tags, content, static_cast<int>(messageOffset));

        // This runs through all ignored phrases and runs its replacements on content
        processIgnorePhrases(*getSettings()->ignoredMessages.readOnly(),
                             content, twitchSpecials);

        std::ranges::sort(twitchSpecials, [](const auto &a, const auto &b) {
            return a.start < b.start;
        });
        auto uniqueEmotes = std::ranges::unique(
            twitchSpecials, [](const auto &first, const auto &second) {
                return first.start == second.start;
            });
        twitchSpecials.erase(uniqueEmotes.begin(), uniqueEmotes.end());

        const bool hasGif =
            std::ranges::any_of(twitchSpecials, [](const auto &item) {
                return std::holds_alternative<TwitchGifOccurrence>(item.data);
            });

        if (getSettings()->wrapAsciiArt && isAsciiArt(content))
        {
            builder->flags.set(MessageFlag::AsciiArt);
        }

        int gigantifiedEmoteStart = -1;
        if (args.isGigantifiedEmote)
        {
            for (auto it = twitchSpecials.rbegin(); it != twitchSpecials.rend();
                 ++it)
            {
                const auto *emote =
                    std::get_if<TwitchEmoteOccurrence>(&it->data);
                if (emote == nullptr)
                {
                    continue;
                }

                const auto emoteEnd = it->start + it->length - 1;
                const bool isFinalEmote =
                    it->start >= 0 && it->length > 0 &&
                    emoteEnd == static_cast<int>(content.size()) - 1 &&
                    content.mid(it->start, it->length) == emote->name.string;
                if (isFinalEmote)
                {
                    gigantifiedEmoteStart = it->start;
                }
                break;
            }
        }

        bool traditionalParsing = true;
        if (getSettings()->markdownParsing && !hasGif)
        {
            auto tokens = ast::lex(content);

            QVector<ast::ASTNode> ast;
            try
            {
                ast::MatchResponse response = ast::matchMarkdown(0, &tokens);
                if (response.accepted)
                {
                    traditionalParsing = false;
                    ast = ast::normalizeTextNodes(response.nodes);
                }
            }
            catch (const std::exception &e)
            {
                traditionalParsing = true;
                qWarning() << "Exception parsing message:" << e.what();
            }

            if (!traditionalParsing)
            {
                builder.addWordsFromAstNodes(ast, twitchSpecials, textState,
                                             FontStyle::ChatMedium,
                                             gigantifiedEmoteStart);
            }
        }

        if (traditionalParsing)
        {
            builder.addWords(content, twitchSpecials, textState,
                             gigantifiedEmoteStart);
        }

        appendRepeatedMessageCounter(builder, channel, tags, content,
                                     senderIsBroadcaster);

        QString stylizedUsername =
            stylizeUsername(builder->loginName, builder.message());

        builder->messageText = content;
        builder->searchText = stylizedUsername + " " + builder->localizedName +
                              " " + builder->loginName + ": " + content + " " +
                              builder->searchText;

        if (!args.isReceivedWhisper &&
            tags.getOrEmpty("msg-id") != "announcement" &&
            !builder->flags.has(MessageFlag::Subscription))
        {
            const auto &image = thread ? getResources().buttons.replyThreadDark
                                       : getResources().buttons.replyDark;
            builder
                .emplace<CircularImageElement>(
                    Image::fromResourcePixmap(image, 0.15), 2, Qt::gray,
                    MessageElementFlag::ReplyButton)
                ->setLink({Link::ReplyToMessage, builder->id});
        }
    }

    // highlighting incoming whispers if requested per setting
    if (args.isReceivedWhisper && getSettings()->highlightInlineWhispers)
    {
        builder->flags.set(MessageFlag::HighlightedWhisper);
        builder->highlightColor =
            ColorProvider::instance().color(ColorType::Whisper);
    }

    // highlights
    HighlightAlert highlight = builder.parseHighlights(tags, content, args);
    if (tags.has("historical"))
    {
        builder.message().flags.set(MessageFlag::DoNotTriggerNotification);
        highlight.playSound = false;
        highlight.windowAlert = false;
    }

    return {builder.release(), highlight};
}

void MessageBuilder::addEmoji(const EmotePtr &emote)
{
    this->flushPendingModifiers();
    this->emplace<EmoteElement>(emote, MessageElementFlag::EmojiAll);
}

void MessageBuilder::addTextOrEmote(TextState &state, QString string,
                                    FontStyle style)
{
    if (string.size() > 2)
    {
        QStringView remainder{string};
        std::vector<EmotePtr> directModifiers;
        constexpr size_t MAX_MODIFIERS = 16;
        while (remainder.size() > 2 && remainder.at(1) == u'!' &&
               directModifiers.size() < MAX_MODIFIERS)
        {
            const auto modifier = parseEmote(state.twitchChannel, state.userID,
                                             EmoteNameView{remainder.first(2)});
            if (modifier == nullptr ||
                modifier->modifierPlacement != EmoteModifierPlacement::Prefix)
            {
                break;
            }
            directModifiers.push_back(modifier);
            remainder = remainder.sliced(2);
        }

        if (!directModifiers.empty())
        {
            const auto base = parseEmote(state.twitchChannel, state.userID,
                                         EmoteNameView{remainder});
            if (base != nullptr &&
                base->modifierPlacement == EmoteModifierPlacement::None)
            {
                for (const auto &modifier : directModifiers)
                {
                    this->appendModifier(modifier);
                }
                this->appendParsedEmote(base);
                return;
            }
        }
    }

    if (!this->pendingPrefixModifiers_.empty())
    {
        if (this->tryAppendEmote(state.twitchChannel, state.userID,
                                 EmoteNameView{string}))
        {
            return;
        }
        this->flushPendingModifiers();
    }

    if (state.hasBits && this->tryAppendCheermote(state, string))
    {
        // This string was parsed as a cheermote
        return;
    }

    // TODO: Implement ignored emotes
    // Format of ignored emotes:
    // Emote name: "forsenPuke" - if string in ignoredEmotes
    // Will match emote regardless of source (i.e. bttv, ffz)
    // Emote source + name: "bttv:nyanPls"
    if (this->tryAppendEmote(state.twitchChannel, state.userID,
                             EmoteNameView{string}))
    {
        // Successfully appended an emote
        return;
    }
    this->addWordFromUserMessage(string, state.twitchChannel, style);
}

void MessageBuilder::addWordFromUserMessage(QStringView string,
                                            ChannelChatters *chatters,
                                            FontStyle style)
{
    // Actually just text
    auto link = linkparser::parse(string);
    auto textColor = this->textColor_;

    if (link)
    {
        this->addLink(*link, string);
        return;
    }

    if (string.startsWith('@'))
    {
        auto match = mentionRegex.match(string);
        // Only treat as @mention if valid username
        if (match.hasMatch())
        {
            QString username = match.captured(1);
            auto originalTextColor = textColor;
            if (dynamic_cast<TwitchChannel *>(chatters) != nullptr &&
                !this->message_->flags.has(MessageFlag::RecentMessage))
            {
                getApp()->getSeventvPaints()->noteTwitchMention(username);
            }

            MessageElementFlag mentionFlag{};
            if (chatters != nullptr)
            {
                if (auto userColor = chatters->getUserColor(username);
                    userColor.isValid())
                {
                    textColor = userColor;
                }
                mentionFlag = chatters->mentionFlag();
            }

            auto prefixedUsername = '@' + username;
            auto remainder = string.sliced(prefixedUsername.size());
            this->emplace<MentionElement>(prefixedUsername, username,
                                          originalTextColor, textColor)
                ->setTrailingSpace(remainder.isEmpty())
                ->addFlags(mentionFlag);

            if (!remainder.isEmpty())
            {
                this->emplace<TextElement>(remainder.toString(),
                                           MessageElementFlag::Text,
                                           originalTextColor);
            }

            return;
        }
    }
    else if (getSettings()->channelLinks && string.startsWith('#') &&
             string.size() > 1)
    {
        QString channelName = string.sliced(1).toString().toLower();

        if (Channel::isValidChannelName(channelName))
        {
            Link link(Link::JumpToOrCreateChannel, channelName);
            this->emplace<TextElement>(string.toString(),
                                       MessageElementFlag::Text,
                                       MessageColor::Link)
                ->setLink(link);
            return;
        }
    }

    if (chatters != nullptr && getSettings()->findAllUsernames)
    {
        const auto candidate = unprefixedUsername(string);
        if (!candidate.isEmpty())
        {
            const auto username = candidate.toString();
            const auto *twitchChannel = dynamic_cast<TwitchChannel *>(chatters);
            const bool knownInChannel = chatters->accessChatters()->contains(username);
            if (knownInChannel || (twitchChannel &&
                getApp()->getAccounts()->twitch.userExists(username)))
            {
                if (twitchChannel &&
                    !this->message_->flags.has(MessageFlag::RecentMessage))
                {
                    getApp()->getSeventvPaints()->noteTwitchMention(username);
                }
                const auto knownColor = chatters->getUserColor(username);
                const auto color = knownColor.isValid()
                    ? MessageColor(knownColor)
                    : MessageColor(MessageColor::Link);
                const auto remainder = string.sliced(candidate.size());
                this->emplace<MentionElement>(username, username, textColor, color)
                    ->setTrailingSpace(remainder.isEmpty())
                    ->addFlags(chatters->mentionFlag());
                if (!remainder.isEmpty())
                {
                    this->emplace<TextElement>(remainder.toString(),
                                               MessageElementFlag::Text, textColor);
                }
                return;
            }
        }
    }

    this->appendOrEmplaceText(string.toString(), textColor,
                              MessageElementFlag::Text, style);
}

void MessageBuilder::addTwitchGif(const QString &id, QStringView originalText)
{
    this->flushPendingModifiers();
    QString link = u"https://i.giphy.com/" % id % u".webp";
    QString original = originalText.toString();
    if (getSettings()->showTwitchGifs)
    {
        ImageSet set{
            Image::fromUrl(
                Url{u"https://media4.giphy.com/media/" % id % u"/100.webp"},
                1.0),
            Image::fromUrl(
                Url{u"https://media4.giphy.com/media/" % id % u"/200.webp"},
                0.5),
        };
        this->emplace<LinebreakElement>(MessageElementFlag::TwitchGif);
        this->emplace<ScalingImageElement>(set, MessageElementFlag::TwitchGif,
                                           original)
            ->setLink(Link{Link::Url, link})
            ->setTooltip(original.toHtmlEscaped());
    }
    else
    {
        auto *el = this->emplace<LinkElement>(
            LinkElement::Parsed{
                .lowercase = original,
                .original = original,
            },
            link, MessageElementFlag::Text, MessageColor::Link);

        // Titles in chat and unshortening need the page info up front;
        // otherwise previews load on hover.
        if (getSettings()->unshortLinks || getSettings()->showLinkTitles)
        {
            getApp()->getLinkResolver()->resolve(el->linkInfo());
        }
    }
}

bool MessageBuilder::isEmpty() const
{
    return this->message_->elements.empty();
}

MessageElement &MessageBuilder::back()
{
    assert(!this->isEmpty());
    return *this->message().elements.back();
}

std::unique_ptr<MessageElement> MessageBuilder::releaseBack()
{
    assert(!this->isEmpty());

    auto ptr = std::move(this->message().elements.back());
    this->message().elements.pop_back();
    return ptr;
}

TextElement *MessageBuilder::emplaceSystemTextAndUpdate(const QString &text,
                                                        QString &toUpdate)
{
    toUpdate.append(text + " ");
    return this->emplace<TextElement>(text, MessageElementFlag::Text,
                                      MessageColor::System);
}

void MessageBuilder::parseUsernameColor(Communi::TagsRef tags,
                                        const QString &userID)
{
    const auto *userData = getApp()->getUserData();
    assert(userData != nullptr);

    if (const auto &user = userData->getUser(userID))
    {
        if (user->color)
        {
            this->usernameColor_ = user->color.value();
            this->message().usernameColor = this->usernameColor_;
            return;
        }
    }

    if (const auto color = tags.getOrEmpty("color"); !color.isEmpty())
    {
        this->usernameColor_ = QColor(color);
        this->message().usernameColor = this->usernameColor_;
        return;
    }

    if (getSettings()->colorizeNicknames)
    {
        if (auto userID = tags.get("user-id"))
        {
            this->usernameColor_ = getRandomColor(*userID);
            this->message().usernameColor = this->usernameColor_;
        }
    }
}

void MessageBuilder::parseUsername(const Communi::IrcMessage *ircMessage,
                                   TwitchChannel *twitchChannel,
                                   bool trimSubscriberUsername)
{
    // username
    auto userName = ircMessage->nick();

    if (userName.isEmpty() || trimSubscriberUsername)
    {
        userName = ircMessage->tag("login").toString();
    }

    this->message_->loginName = userName;
    if (twitchChannel != nullptr)
    {
        twitchChannel->setUserColor(userName, this->message_->usernameColor);
    }

    // Update current user color if this is our message
    auto currentUser = getApp()->getAccounts()->twitch.getCurrent();
    if (ircMessage->nick() == currentUser->getUserName())
    {
        currentUser->setColor(this->message_->usernameColor);
    }
}

void MessageBuilder::parseMessageID(Communi::TagsRef tags)
{
    if (auto id = tags.get("id"))
    {
        this->message().id = *id;
    }
}

void MessageBuilder::appendOrEmplaceTextWithUser(
    TwitchChannel *channel, const QString &userID, const QString &userLoginName,
    const QString &userDisplayName, const QString &userColorString,
    const QString &messageText, MessageElementFlags mentionFlags,
    MessageElementFlags textFlags)
{
    const auto *userDataController = getApp()->getUserData();
    assert(userDataController != nullptr);

    auto userColor =
        twitch::getUserColor({
                                 .userLogin = userLoginName,
                                 .userID = userID,
                                 .userDataController = userDataController,
                                 .channelChatters = channel,
                                 .color = QColor::fromString(userColorString),
                             })
            .value_or(MessageColor::System);

    const auto textFragments =
        messageText.split(SPACE_REGEX, Qt::SkipEmptyParts);

    for (const auto &word : textFragments)
    {
        if (word == userDisplayName)
        {
            this->emplace<MentionElement>(userDisplayName, userLoginName,
                                          MessageColor::System, userColor,
                                          mentionFlags)
                ->exhaustiveFlags = true;
            continue;
        }
        this->appendOrEmplaceText(word, MessageColor::System, textFlags)
            ->exhaustiveFlags = true;
    }
}

QString MessageBuilder::formatSubscriptionNotice(Communi::TagsRef tags,
                                                   const QString &login, bool renewal,
                                                   const QString &fallback)
{
    if (activeUiLanguage() != "ru")
        return fallback;
    QString name = tags.getOrEmpty("display-name");
    if (name.isEmpty())
        name = login;
    const auto plan = tags.getOrEmpty("msg-param-sub-plan");
    const int tier = plan.toInt() / 1000;
    QString text;
    if (plan == "Prime")
        text = uiText(renewal ? "%1 renewed a Prime subscription" : "%1 subscribed with Prime").arg(name);
    else if (tier >= 1 && tier <= 3)
        text = uiText(renewal ? "%1 renewed a Tier %2 subscription" : "%1 subscribed at Tier %2").arg(name, QString::number(tier));
    else
        text = uiText(renewal ? "%1 renewed a subscription" : "%1 subscribed").arg(name);
    const int cumulative = tags.getOrEmpty("msg-param-cumulative-months").toInt();
    const int advance = tags.getOrEmpty("msg-param-multimonth-duration").toInt();
    const int streak = tags.getOrEmpty("msg-param-streak-months").toInt();
    if (advance > 1 && tags.getOrEmpty("msg-param-multimonth-tenure") == "0")
        text += " · " + uiText("%1 months in advance").arg(advance);
    if (cumulative > 0)
        text += " · " + uiText("Total: %1 months").arg(cumulative);
    if (streak > 0 && tags.getOrEmpty("msg-param-should-share-streak") == "1")
        text += " · " + uiText("Streak: %1 months").arg(streak);
    return text;
}

void MessageBuilder::parseMessageTags(Communi::TagsRef tags,
                                      TwitchChannel *channel, bool hasContent)
{
    const auto [messageType, mirrored] = parseMessageType(tags);

    if (!messageType.isEmpty())
    {
        if (messageType == "highlighted-message")
        {
            this->message().flags.set(MessageFlag::RedeemedHighlight);
        }
        else if (SUB_MESSAGE_TYPES.contains(messageType))
        {
            this->message().flags.set(MessageFlag::Subscription);

            if (channel == nullptr)
            {
                return;
            }

            if (messageType == "sub" || messageType == "resub")
            {
                if (auto optSystemMsg = tags.get("system-msg"))
                {
                    auto messageText = *std::move(optSystemMsg);
                    if (auto tenure = tags.get("msg-param-multimonth-tenure");
                        tenure && tenure->toInt() == 0)
                    {
                        int months =
                            tags.getOrEmpty("msg-param-multimonth-duration")
                                .toInt();
                        if (months > 1)
                        {
                            int tier =
                                tags.getOrEmpty("msg-param-sub-plan").toInt() /
                                1000;
                            messageText =
                                QString("%1 subscribed at Tier %2 for %3 "
                                        "months in advance")
                                    .arg(tags.getOrEmpty("display-name"),
                                         QString::number(tier),
                                         QString::number(months));
                            if (messageType == "resub")
                            {
                                int cumulative =
                                    tags.getOrEmpty(
                                            "msg-param-cumulative-months")
                                        .toInt();
                                messageText +=
                                    QString(", reaching %1 months cumulatively "
                                            "so far!")
                                        .arg(QString::number(cumulative));
                            }
                            else
                            {
                                messageText += "!";
                            }
                        }
                    }

                    messageText = parseTagString(messageText);

                    messageText = formatSubscriptionNotice(tags, this->message_->loginName,
                                                           messageType == "resub", messageText);

                    auto timestampFlags = hasContent ? MessageElementFlags{
                            MessageElementFlag::HeaderTimestamp,
                            MessageElementFlag::SubscriptionHeader,
                        } : MessageElementFlags{};

                    auto textFlags = hasContent ? MessageElementFlags{
                            MessageElementFlag::Text,
                            MessageElementFlag::SubscriptionHeader,
                        } : MessageElementFlags{
                            MessageElementFlag::Text,
                        };

                    auto mentionFlags = hasContent ? MessageElementFlags{
                            MessageElementFlag::Text,
                            MessageElementFlag::Mention,
                            MessageElementFlag::SubscriptionHeader,
                        } : MessageElementFlags{
                            MessageElementFlag::Text,
                            MessageElementFlag::Mention,
                        };

                    this->emplace<TimestampElement>(
                            this->message().serverReceivedTime.time(),
                            timestampFlags)
                        ->exhaustiveFlags = true;

                    auto displayName = tags.getOrEmpty("display-name");
                    if (displayName.isEmpty())
                    {
                        displayName = this->message_->loginName;
                    }
                    const auto userID = tags.getOrEmpty("user-id");
                    this->appendOrEmplaceTextWithUser(
                        channel, userID, this->message_->loginName, displayName,
                        tags.getOrEmpty("color"), messageText, mentionFlags,
                        textFlags);

                    if (hasContent)
                    {
                        this
                            ->emplace<LinebreakElement>(MessageElementFlags{
                                MessageElementFlag::SubscriptionHeader,
                            })
                            ->exhaustiveFlags = true;
                    }
                    else
                    {
                        this->message_->messageText = messageText;
                        this->message_->searchText = messageText;

                        // Message doesn't contain any user input, flag it as a system message
                        this->message().flags.set(MessageFlag::System);
                    }
                }
            }
        }
        else if (messageType == "announcement")
        {
            this->message().flags.set(MessageFlag::Announcement);

            if (auto color = tags.get("msg-param-color"))
            {
                this->message().announcementColor =
                    qmagicenum::enumCast<HelixAnnouncementColor>(
                        *color, qmagicenum::CASE_INSENSITIVE)
                        .value_or(HelixAnnouncementColor::Primary);
            }

            this->emplace<TimestampElement>(
                    this->message().serverReceivedTime.time(),
                    MessageElementFlags{
                        MessageElementFlag::HeaderTimestamp,
                        MessageElementFlag::AnnouncementHeader,
                    })
                ->exhaustiveFlags = true;

            this->emplace<TextElement>(
                    uiText("Announcement"),
                    MessageElementFlags({
                        MessageElementFlag::Text,
                        MessageElementFlag::AnnouncementHeader,
                    }),
                    MessageColor::System, FontStyle::ChatMediumBold)
                ->exhaustiveFlags = true;

            this
                ->emplace<LinebreakElement>(MessageElementFlags{
                    MessageElementFlag::AnnouncementHeader,
                })
                ->exhaustiveFlags = true;
        }
        else if (messageType == "viewermilestone")
        {
            this->message().flags.set(MessageFlag::WatchStreak);

            auto timestampFlags = hasContent ? MessageElementFlags{
                            MessageElementFlag::HeaderTimestamp,
                            MessageElementFlag::WatchStreakHeader,
                        } : MessageElementFlags{};

            auto textFlags = hasContent ? MessageElementFlags{
                            MessageElementFlag::Text,
                            MessageElementFlag::WatchStreakHeader,
                        } : MessageElementFlags{
                            MessageElementFlag::Text,
                        };

            auto mentionFlags = hasContent ? MessageElementFlags{
                            MessageElementFlag::Text,
                            MessageElementFlag::Mention,
                            MessageElementFlag::WatchStreakHeader,
                        } : MessageElementFlags{
                            MessageElementFlag::Text,
                            MessageElementFlag::Mention,
                        };

            this->emplace<TimestampElement>(
                    this->message().serverReceivedTime.time(), timestampFlags)
                ->exhaustiveFlags = true;

            auto messageText =
                parseTagString(tags.getOrEmpty("system-msg"));

            auto displayName = tags.getOrEmpty("display-name");
            if (displayName.isEmpty())
            {
                displayName = this->message_->loginName;
            }
            if (tags.getOrEmpty("msg-param-category") == u"watch-streak")
            {
                bool validCount = false;
                const auto count = tags.getOrEmpty("msg-param-value").toInt(&validCount);
                if (activeUiLanguage() == u"ru" && validCount && count > 0 &&
                    !displayName.isEmpty())
                {
                    const auto tail = count % 10;
                    const bool teen = count % 100 >= 11 && count % 100 <= 14;
                    const auto source = !teen && tail == 1
                                            ? "%1 · Watch streak: %2 stream in a row"
                                            : (!teen && tail >= 2 && tail <= 4
                                                   ? "%1 · Watch streak: %2 streams in a row (few)"
                                                   : "%1 · Watch streak: %2 streams in a row");
                    messageText = uiText(source).arg(displayName, QString::number(count));
                }
                this->message_->channelNotice = Message::ChannelNotice::WatchStreak;
            }
            const auto userID = tags.getOrEmpty("user-id");
            this->appendOrEmplaceTextWithUser(
                channel, userID, this->message_->loginName, displayName,
                tags.getOrEmpty("color"), messageText, mentionFlags, textFlags);

            if (hasContent)
            {
                this
                    ->emplace<LinebreakElement>(MessageElementFlags{
                        MessageElementFlag::WatchStreakHeader,
                    })
                    ->exhaustiveFlags = true;
            }
            else
            {
                this->message_->messageText = messageText;
                this->message_->searchText = messageText;

                // Message doesn't contain any user input, flag it as a system message
                this->message().flags.set(MessageFlag::System);
            }
        }
        else if (messageType == "raid")
        {
            this->message().flags.set(MessageFlag::Raid);
        }
        else if (messageType == "modiversary")
        {
            if (this->message().flags.has(MessageFlag::System))
            {
                this->message().channelNotice = Message::ChannelNotice::ModeratorAnniversary;
            }
        }
        else
        {
            this->message().flags.set(MessageFlag::UncategorizedNotification);
        }
    }

    if (mirrored)
    {
        this->message().flags.set(MessageFlag::SharedMessage);
    }
}

QString MessageBuilder::parseRoomID(Communi::TagsRef tags,
                                    TwitchChannel *twitchChannel)
{
    if (twitchChannel == nullptr)
    {
        return {};
    }

    if (auto optRoomID = tags.get("room-id"))
    {
        const auto &roomID = *optRoomID;
        if (twitchChannel->roomId() != roomID)
        {
            if (twitchChannel->roomId().isEmpty())
            {
                twitchChannel->setRoomId(roomID);
            }
            else
            {
                qCWarning(chatterinoTwitch)
                    << "The room-ID of the received message doesn't match the "
                       "room-ID of the channel - received:"
                    << roomID << "channel:" << twitchChannel->roomId();
            }
        }
        return roomID;
    }

    return {};
}

TwitchChannel *MessageBuilder::parseSharedChatInfo(Communi::TagsRef tags,
                                                   TwitchChannel *twitchChannel)
{
    if (!twitchChannel)
    {
        return twitchChannel;
    }

    if (auto optSourceRoom = tags.get("source-room-id"))
    {
        const auto &sourceRoom = *optSourceRoom;
        if (twitchChannel->roomId() != sourceRoom)
        {
            this->message().flags.set(MessageFlag::SharedMessage);

            auto sourceChan =
                getApp()->getTwitch()->getChannelOrEmptyByID(sourceRoom);
            if (sourceChan && !sourceChan->isEmpty())
            {
                // avoid duplicate pings
                this->message().flags.set(
                    MessageFlag::DoNotTriggerNotification);

                auto *chan = dynamic_cast<TwitchChannel *>(sourceChan.get());
                if (chan)
                {
                    return chan;
                }
            }
        }
    }
    return twitchChannel;
}

void MessageBuilder::parseThread(const QString &messageContent,
                                 Communi::TagsRef tags, const Channel *channel,
                                 const std::shared_ptr<MessageThread> &thread,
                                 const MessagePtr &parent)
{
    if (thread)
    {
        // set references
        this->message().replyThread = thread;
        this->message().replyParent = parent;
        thread->addToThread(std::weak_ptr{this->message_});

        if (thread->subscribed())
        {
            this->message().flags.set(MessageFlag::SubscribedThread);
        }

        // enable reply flag
        this->message().flags.set(MessageFlag::ReplyMessage);

        MessagePtr threadRoot;
        if (!parent)
        {
            threadRoot = thread->root();
        }
        else
        {
            threadRoot = parent;
        }

        QString usernameText =
            stylizeUsername(threadRoot->loginName, *threadRoot);

        this->emplace<ReplyCurveElement>();

        // construct reply elements
        this->emplace<TextElement>(
                uiText("Replying to"), MessageElementFlag::RepliedMessage,
                MessageColor::System, FontStyle::ChatReply)
            ->setLink({Link::ViewThread, thread->rootId()});

        this->emplace<TextElement>(
                "@" + usernameText +
                    (threadRoot->flags.has(MessageFlag::Action) ? "" : ":"),
                MessageElementFlag::RepliedMessage, threadRoot->usernameColor,
                FontStyle::ChatReply)
            ->setLink({Link::UserInfo, threadRoot->loginName});

        MessageColor color = MessageColor::Text;
        if (threadRoot->flags.has(MessageFlag::Action))
        {
            color = threadRoot->usernameColor;
        }
        this->emplace<SingleLineTextElement>(
                threadRoot->messageText,
                MessageElementFlags({MessageElementFlag::RepliedMessage,
                                     MessageElementFlag::Text}),
                color, FontStyle::ChatReply)
            ->setLink({Link::ViewThread, thread->rootId()});
    }
    else if (tags.has("reply-parent-msg-id"))
    {
        // Message is a reply but we couldn't find the original message.
        // Render the message using the additional reply tags

        auto replyDisplayName = tags.get("reply-parent-display-name");
        auto replyBody = tags.get("reply-parent-msg-body");

        if (replyDisplayName && replyBody)
        {
            QString body;

            this->emplace<ReplyCurveElement>();
            this->emplace<TextElement>(
                uiText("Replying to"), MessageElementFlag::RepliedMessage,
                MessageColor::System, FontStyle::ChatReply);

            bool ignored = MessageBuilder::isIgnored(
                messageContent, tags.getOrEmpty("reply-parent-user-id"),
                channel);
            if (ignored)
            {
                body = uiText("[Blocked user]");
            }
            else
            {
                const auto &name = *replyDisplayName;
                body = parseTagString(*replyBody);

                this->emplace<TextElement>(
                        "@" + name + ":", MessageElementFlag::RepliedMessage,
                        this->textColor_, FontStyle::ChatReply)
                    ->setLink({Link::UserInfo, name});
            }

            this->emplace<SingleLineTextElement>(
                body,
                MessageElementFlags({MessageElementFlag::RepliedMessage,
                                     MessageElementFlag::Text}),
                this->textColor_, FontStyle::ChatReply);
        }
    }
}

HighlightAlert MessageBuilder::parseHighlights(Communi::TagsRef tags,
                                               const QString &originalMessage,
                                               const MessageParseArgs &args)
{
    auto &settings = *getSettings();
    if (settings.isBlacklistedUser(this->message().loginName))
    {
        // Do nothing. We ignore highlights from this user.
        return {};
    }

    const bool directReplySound = settings.enableDirectReplySound;
    const bool directReplyAlert =
        settings.enableThreadHighlight && settings.enableThreadHighlightTaskbar;
    // Twitch identifies the immediate parent even if we haven't loaded the thread.
    bool directReply = false;
    if ((directReplySound || directReplyAlert) && !args.isReceivedWhisper &&
        !args.isSentWhisper &&
        this->message().platform == MessagePlatform::AnyOrTwitch &&
        !tags.getOrEmpty("reply-parent-msg-id").isEmpty())
    {
        const auto current = getApp()->getAccounts()->twitch.getCurrent();
        const auto &myId = current->getUserId();
        directReply = !current->isAnon() && !myId.isEmpty() &&
                      tags.getOrEmpty("reply-parent-user-id") == myId &&
                      !this->message().userID.isEmpty() &&
                      this->message().userID != myId;
    }

    auto badges = parseBadgeTag(tags);
    auto [highlighted, highlightResult] = getApp()->getHighlights()->check(
        args, badges, this->message().loginName, originalMessage,
        this->message().flags, this->message().platform);

    if (!highlighted)
    {
        return {
            .playSound = directReply && directReplySound,
            .windowAlert = directReply && directReplyAlert,
        };
    }

    // This message triggered one or more highlights, act upon the highlight result

    this->message().flags.set(MessageFlag::Highlighted);

    this->message().highlightColor = highlightResult.color;

    if (highlightResult.showInMentions)
    {
        // Keep thread colouring and the mentions log. In direct-only mode,
        // notify for a side conversation only if another rule also matches.
        auto flags = this->message().flags;
        if (directReplySound && !directReply && flags.has(MessageFlag::SubscribedThread))
        {
            flags.unset(MessageFlag::SubscribedThread);
            const auto other = getApp()->getHighlights()->check(
                args, badges, this->message().loginName, originalMessage,
                flags, this->message().platform);
            if (!other.second.showInMentions)
                this->message().flags.set(MessageFlag::DoNotTriggerNotification);
        }
        this->message().flags.set(MessageFlag::ShowInMentions);
    }

    auto customSound = [&] {
        if (highlightResult.customSoundUrl)
        {
            return *highlightResult.customSoundUrl;
        }
        return QUrl{};
    }();
    return {
        .customSound = customSound,
        .playSound = highlightResult.playSound || (directReply && directReplySound),
        .windowAlert = highlightResult.alert || (directReply && directReplyAlert),
    };
}

void MessageBuilder::appendChannelName(const Channel *channel)
{
    const QString channelName = channel->getName();
    Link link(Link::JumpToChannel, channel->getName());

    this->emplace<TextElement>(channelName, MessageElementFlag::ChannelName,
                               MessageColor::System)
        ->setLink(link);
}

void MessageBuilder::appendUsername(Communi::TagsRef tags,
                                    const MessageParseArgs &args)
{
    auto *app = getApp();

    QString username = this->message_->loginName;
    QString localizedName;

    if (auto optDisplayName = tags.get("display-name"))
    {
        QString displayName = parseTagString(*optDisplayName).trimmed();

        if (QString::compare(displayName, username, Qt::CaseInsensitive) == 0)
        {
            username = displayName;

            this->message().displayName = displayName;
        }
        else
        {
            localizedName = displayName;

            this->message().displayName = username;
            this->message().localizedName = displayName;
        }
    }

    QString usernameText = stylizeUsername(username, this->message());

    if (args.isSentWhisper)
    {
        // TODO(pajlada): Re-implement
        // userDisplayString +=
        // IrcManager::instance().getUser().getUserName();
    }
    else if (args.isReceivedWhisper)
    {
        // Sender username; the card's header says it is a whisper to you
        this->emplace<TextElement>(usernameText + u':',
                                   MessageElementFlag::Username,
                                   this->usernameColor_,
                                   FontStyle::ChatMediumBold)
            ->setLink({Link::UserWhisper, this->message().displayName});
    }
    else
    {
        if (!args.isAction)
        {
            usernameText += ":";
        }

        this->emplace<TextElement>(usernameText, MessageElementFlag::Username,
                                   this->usernameColor_,
                                   FontStyle::ChatMediumBold)
            ->setLink({Link::UserInfo, this->message().loginName});
    }
}

Outcome MessageBuilder::tryAppendEmote(TwitchChannel *twitchChannel,
                                       const QString &userID,
                                       EmoteNameView name)
{
    auto emote = parseEmote(twitchChannel, userID, name);

    if (!emote)
    {
        return Failure;
    }

    if (emote->modifierPlacement != EmoteModifierPlacement::None)
    {
        if (this->appendModifier(emote))
        {
            return Success;
        }
        if (emote->images.getImage1()->isEmpty())
        {
            this->emplace<TextElement>(emote->getCopyString(), MessageElementFlag::Text, this->textColor_);
            return Success;
        }
    }

    this->appendParsedEmote(emote);
    return Success;
}

bool MessageBuilder::appendModifier(const EmotePtr &modifier)
{
    constexpr size_t MAX_MODIFIERS = 16;

    if (modifier->modifierPlacement == EmoteModifierPlacement::Prefix)
    {
        if (this->pendingPrefixModifiers_.size() >= MAX_MODIFIERS)
        {
            this->flushPendingModifiers();
            this->emplace<TextElement>(modifier->getCopyString(),
                                       MessageElementFlag::Text,
                                       this->textColor_);
            return true;
        }
        this->pendingPrefixModifiers_.push_back(modifier);
        return true;
    }

    if (modifier->modifierPlacement != EmoteModifierPlacement::Suffix ||
        this->isEmpty())
    {
        return false;
    }

    if (!this->pendingPrefixModifiers_.empty())
    {
        this->flushPendingModifiers();
        this->emplace<TextElement>(modifier->getCopyString(),
                                   MessageElementFlag::Text, this->textColor_);
        return true;
    }

    if (auto *layered = dynamic_cast<LayeredEmoteElement *>(&this->back()))
    {
        if (layered->getModifiers().size() >= MAX_MODIFIERS)
        {
            this->emplace<TextElement>(modifier->getCopyString(),
                                       MessageElementFlag::Text,
                                       this->textColor_);
            return true;
        }
        layered->addModifier(modifier);
        return true;
    }

    auto *base = dynamic_cast<EmoteElement *>(&this->back());
    if (base == nullptr ||
        !base->getFlags().has(MessageElementFlag::EmoteImage) ||
        base->isGigantified())
    {
        return false;
    }

    const auto baseEmote = base->getEmote();
    const auto baseFlags = base->getFlags();
    const auto trailingSpace = base->hasTrailingSpace();
    auto oldBase = this->releaseBack();
    (void)oldBase;

    std::vector<LayeredEmoteElement::Emote> layers{
        {baseEmote, baseFlags},
    };
    auto *layered = this->emplace<LayeredEmoteElement>(
        std::move(layers), baseFlags | MessageElementFlag::Emote,
        this->textColor_);
    layered->setTrailingSpace(trailingSpace);
    layered->addModifier(modifier);
    return true;
}

void MessageBuilder::flushPendingModifiers()
{
    for (const auto &modifier : this->pendingPrefixModifiers_)
    {
        this->emplace<TextElement>(modifier->getCopyString(),
                                   MessageElementFlag::Text, this->textColor_);
    }
    this->pendingPrefixModifiers_.clear();
}

MessageElement *MessageBuilder::appendParsedEmote(const EmotePtr &emote,
                                                  bool gigantified)
{
    if (emote->zeroWidth || gigantified ||
        this->pendingPrefixModifiers_.empty())
    {
        if (!this->pendingPrefixModifiers_.empty())
        {
            this->flushPendingModifiers();
        }
        if (gigantified)
        {
            return this->emplace<EmoteElement>(emote, MessageElementFlag::Emote,
                                               this->textColor_, true);
        }
        this->appendEmote(emote);
        return &this->back();
    }

    std::vector<LayeredEmoteElement::Emote> layers{
        {emote, MessageElementFlag::Emote},
    };
    auto *layered = this->emplace<LayeredEmoteElement>(
        std::move(layers), MessageElementFlag::Emote, this->textColor_);
    for (const auto &modifier : this->pendingPrefixModifiers_)
    {
        layered->addModifier(modifier);
    }
    this->pendingPrefixModifiers_.clear();
    return layered;
}

void MessageBuilder::appendEmote(const EmotePtr &emote)
{
    if (emote->zeroWidth && getSettings()->enableZeroWidthEmotes &&
        !this->isEmpty())
    {
        // Attempt to merge current zero-width emote into any previous emotes
        auto *asEmote = dynamic_cast<EmoteElement *>(&this->back());
        if (asEmote)
        {
            // Make sure to access asEmote before taking ownership when releasing
            auto baseEmote = asEmote->getEmote();
            // Need to remove EmoteElement and replace with LayeredEmoteElement
            auto baseEmoteElement = this->releaseBack();

            std::vector<LayeredEmoteElement::Emote> layers = {
                {baseEmote, baseEmoteElement->getFlags()},
                {emote, MessageElementFlag::Emote},
            };
            this->emplace<LayeredEmoteElement>(
                std::move(layers),
                baseEmoteElement->getFlags() | MessageElementFlag::Emote,
                this->textColor_);
            return;
        }

        auto *asLayered = dynamic_cast<LayeredEmoteElement *>(&this->back());
        if (asLayered)
        {
            asLayered->addEmoteLayer({emote, MessageElementFlag::Emote});
            asLayered->addFlags(MessageElementFlag::Emote);
            return;
        }

        // No emote to merge with, just show as regular emote
    }

    this->emplace<EmoteElement>(emote, MessageElementFlag::Emote,
                                this->textColor_);
}

namespace {

bool doesWordContainATwitchEmote(
    int cursor, const QString &word,
    const std::vector<TwitchSpecialOccurrence> &twitchSpecials,
    std::vector<TwitchSpecialOccurrence>::const_iterator &currentIt)
{
    if (currentIt == twitchSpecials.end())
    {
        return false;
    }

    const auto &current = *currentIt;
    if (!std::holds_alternative<TwitchEmoteOccurrence>(current.data))
    {
        return false;
    }

    auto wordEnd = cursor + word.length();
    auto end = current.start + current.length - 1;
    if (current.start < cursor || end > wordEnd)
    {
        return false;
    }

    return true;
}

}  // namespace

void MessageBuilder::addWordsFromAstNodes(
    const QVector<ast::ASTNode> &nodes,
    const std::vector<TwitchSpecialOccurrence> &twitchSpecials,
    TextState &state, FontStyle style, int gigantifiedEmoteStart)
{
    for (auto node : nodes)
    {
        std::visit(
            variant::Overloaded{
                [&](const ast::TextASTNode &node) {
                    QStringList splits = node.data.split(' ');
                    this->addWords(splits, twitchSpecials, state, style,
                                   gigantifiedEmoteStart);
                },
                [&](const ast::LinkASTNode &node) {
                    QString textStr;
                    QString linkStr;

                    for (auto n : node.text)
                    {
                        if (std::holds_alternative<ast::TextASTNode>(n))
                        {
                            ast::TextASTNode textNode =
                                std::get<ast::TextASTNode>(n);
                            textStr.append(textNode.data);
                        }
                    }

                    for (auto n : node.url)
                    {
                        if (std::holds_alternative<ast::TextASTNode>(n))
                        {
                            ast::TextASTNode textNode =
                                std::get<ast::TextASTNode>(n);
                            linkStr.append(textNode.data);
                        }
                    }

                    auto link = linkparser::parse(linkStr);
                    if (link)
                    {
                        this->addLink(*link, linkStr, textStr);
                    }
                    else
                    {
                        // QString::arg doesnt work here and i dont know why
                        QString out = "[";
                        out.append(textStr);
                        out.append("](");
                        out.append(linkStr);
                        out.append(")");

                        this->addWords(out.split(' '), twitchSpecials, state,
                                       FontStyle::ChatMedium,
                                       gigantifiedEmoteStart);
                    }
                },
                [&](const ast::ItalicASTNode &node) {
                    this->addWordsFromAstNodes(node.data, twitchSpecials, state,
                                               FontStyle::ChatMediumItalic,
                                               gigantifiedEmoteStart);
                },
                [&](const ast::BoldASTNode &node) {
                    this->addWordsFromAstNodes(node.data, twitchSpecials, state,
                                               FontStyle::ChatMediumBold,
                                               gigantifiedEmoteStart);
                },
                [&](const ast::StrikethroughASTNode &node) {
                    this->addWordsFromAstNodes(
                        node.data, twitchSpecials, state,
                        FontStyle::ChatMediumStrikethrough,
                        gigantifiedEmoteStart);
                },
                [&](const ast::CodeASTNode &node) {
                    // TODO: coloured box around code?
                    this->addWordsFromAstNodes(node.data, twitchSpecials, state,
                                               FontStyle::ChatMediumMono,
                                               gigantifiedEmoteStart);
                },
            },
            node);
    }
}

void MessageBuilder::addWords(
    const QStringList &words,
    const std::vector<TwitchSpecialOccurrence> &twitchSpecials,
    TextState &state, FontStyle style, int gigantifiedEmoteStart)
{
    int cursor = 0;
    auto currentIt = twitchSpecials.begin();

    for (auto word : words)
    {
        if (word.isEmpty())
        {
            cursor++;
            continue;
        }

        while (doesWordContainATwitchEmote(cursor, word, twitchSpecials,
                                           currentIt))
        {
            const auto &current = *currentIt;
            const auto *emote =
                std::get_if<TwitchEmoteOccurrence>(&current.data);
            assert(emote != nullptr);

            if (current.start == cursor)
            {
                this->appendParsedEmote(emote->ptr,
                                        current.start == gigantifiedEmoteStart);

                auto len = current.length;
                cursor += len;
                word = word.mid(len);

                ++currentIt;

                if (word.isEmpty())
                {
                    cursor += 1;
                    break;
                }

                this->message().elements.back()->setTrailingSpace(false);
                continue;
            }

            QString preText = word.left(current.start - cursor);
            for (auto variant :
                 getApp()->getEmotes()->getEmojis()->parse(preText))
            {
                std::visit(variant::Overloaded{
                               [&](const EmotePtr &parsedEmote) {
                                   this->addEmoji(parsedEmote);
                               },
                               [&](QStringView text) {
                                   this->addTextOrEmote(state, text.toString(),
                                                        style);
                               },
                           },
                           variant);
            }

            cursor += preText.size();
            word = word.mid(preText.size());
        }

        if (word.isEmpty())
        {
            continue;
        }

        for (auto variant : getApp()->getEmotes()->getEmojis()->parse(word))
        {
            std::visit(variant::Overloaded{
                           [&](const EmotePtr &parsedEmote) {
                               this->addEmoji(parsedEmote);
                           },
                           [&](QStringView text) {
                               this->addTextOrEmote(state, text.toString(),
                                                    style);
                           },
                       },
                       variant);
        }

        cursor += word.size() + 1;
    }

    this->flushPendingModifiers();
}

void MessageBuilder::addWords(
    QStringView text,
    const std::vector<TwitchSpecialOccurrence> &twitchSpecials,
    TextState &state, int gigantifiedEmoteStart)
{
    tokenizeWordsWithEmoji(
        text, twitchSpecials, gigantifiedEmoteStart,
        variant::Overloaded{
            [&](TokenizedText tok) {
                this->addTextOrEmote(state, tok.text.toString());
            },
            [&](const TokenizedEmoji &tok) {
                this->addEmoji(tok.emote);
            },
            [&](const TokenizedEmote &tok) {
                this->appendParsedEmote(tok.emote, tok.gigantified)
                    ->setTrailingSpace(tok.trailingSpace);
            },
            [&](const TokenizedGif &gif) {
                this->addTwitchGif(gif.id, gif.originalText);
            },
            [&](const TokenizedBreak &) {},
        });
    this->flushPendingModifiers();
}

void MessageBuilder::makeWhisperCard(Message &message, const QString &title,
                                     const QString &replyTo)
{
    auto &elements = message.elements;
    // Inline whispers may start as cloned chat layouts. Never inherit
    // channel-scoped actions when turning one into a private message.
    std::erase_if(elements, [](const auto &element) {
        return dynamic_cast<TwitchModerationElement *>(element.get()) != nullptr;
    });
    std::unique_ptr<MessageElement> timestamp;
    if (auto it = std::ranges::find_if(elements,
                                       [](const auto &element) {
                                           return dynamic_cast<TimestampElement *>(
                                                      element.get()) != nullptr;
                                       });
        it != elements.end())
    {
        timestamp = std::move(*it);
        elements.erase(it);
    }
    std::vector<std::unique_ptr<MessageElement>> header;
    header.push_back(std::make_unique<NoticeIconElement>(
        uint8_t(NoticeIconLayoutElement::Icon::Mail), QColor(168, 132, 242)));
    header.push_back(std::make_unique<TextElement>(
        title, MessageElementFlag::Text, MessageColor::System,
        FontStyle::ChatMediumSmall));
    if (timestamp)
    {
        header.push_back(std::make_unique<TextElement>(
            u"·"_s, MessageElementFlag::Text, MessageColor::System,
            FontStyle::ChatMediumSmall));
        header.push_back(std::move(timestamp));
    }
    header.push_back(
        std::make_unique<LinebreakElement>(MessageElementFlag::Text));
    elements.insert(elements.begin(), std::make_move_iterator(header.begin()),
                    std::make_move_iterator(header.end()));
    if (!replyTo.isEmpty())
    {
        elements.push_back(std::make_unique<WhisperReplyElement>(replyTo));
    }
    message.flags.set(MessageFlag::Whisper);
}

void MessageBuilder::appendGlobalBadges(const QString &userID,
                                         TwitchChannel *channel)
{
    this->appendChatterinoBadges(userID);
    this->appendFfzBadges(channel, userID);
    this->appendFfzApBadges(userID);
    this->appendBttvBadges(userID);
    this->appendMoltorinoBadges(userID);
    this->appendSeventvBadges(userID);
    this->appendDankChatBadges(userID);
    this->appendChatsenBadges(userID);
    this->appendBluzyrinoBadges(userID);
    this->appendJilChatBadges(userID);
    this->appendBadgeHQBadges(userID);
    this->appendLimerinoBadges(userID);
    this->appendHomiesBadges(userID);
    this->appendFolhinhaBadges(userID);
    this->appendMist1XBadge(userID);
}

namespace {

bool sameBadgeImage(const ImagePtr &left, const ImagePtr &right)
{
    if (left == right)
    {
        return true;
    }
    return left && right && !left->url().string.isEmpty() &&
           left->url() == right->url() &&
           left->scale() == right->scale();
}

bool sameBadgeAppearance(const BadgeElement &left, const BadgeElement &right)
{
    const auto leftEmote = left.getEmote();
    const auto rightEmote = right.getEmote();
    if (left.type() != right.type() || left.getFlags() != right.getFlags() ||
        left.getTooltip() != right.getTooltip() ||
        leftEmote->name != rightEmote->name ||
        leftEmote->homePage != rightEmote->homePage)
    {
        return false;
    }
    const auto &lhs = leftEmote->images;
    const auto &rhs = rightEmote->images;
    if (!(sameBadgeImage(lhs.getImage1(), rhs.getImage1()) &&
          sameBadgeImage(lhs.getImage2(), rhs.getImage2()) &&
          sameBadgeImage(lhs.getImage3(), rhs.getImage3()) &&
          sameBadgeImage(lhs.getImage4(), rhs.getImage4())))
    {
        return false;
    }
    // FFZ badges can have a custom background with the same image.
    return left.type() != FfzBadgeElement::TYPE ||
           left.toJson().value("color") == right.toJson().value("color");
}

bool isNativeBadge(const BadgeElement &badge)
{
    return badge.twitchBadgeSlug().has_value() ||
           badge.getFlags().hasAny(MessageElementFlag::BadgeSharedChannel,
                                   MessageElementFlag::BadgeGlobalAuthority,
                                   MessageElementFlag::BadgeChannelAuthority,
                                   MessageElementFlag::BadgeSubscription,
                                   MessageElementFlag::BadgePredictions,
                                   MessageElementFlag::BadgeVanity);
}

}  // namespace

MessagePtr MessageBuilder::refreshHistoryBadges(const Message &message,
                                                TwitchChannel *channel,
                                                const MessagePtr &externalBadges)
{
    if (channel == nullptr || message.userID.isEmpty() ||
        message.platform != MessagePlatform::AnyOrTwitch ||
        message.flags.hasAny(MessageFlag::Whisper, MessageFlag::System))
    {
        return {};
    }

    const auto username = std::ranges::find_if(message.elements, [](const auto &element) {
        return element->getFlags().has(MessageElementFlag::Username) &&
               !element->getFlags().has(MessageElementFlag::RepliedMessage);
    });
    if (username == message.elements.end())
    {
        return {};
    }

    // Older builds inserted a raid-origin element in this author block.
    // Treat it as part of the block when repairing messages, but do not
    // display it: otherwise the old badges survive before the marker and
    // a second complete set gets inserted after it.
    auto start = username;
    while (start != message.elements.begin() &&
           (dynamic_cast<const BadgeElement *>(std::prev(start)->get()) ||
            dynamic_cast<const RaidOriginElement *>(std::prev(start)->get())))
    {
        --start;
    }

    std::vector<const BadgeElement *> native;
    std::vector<const BadgeElement *> external;
    for (auto it = start; it != username; ++it)
    {
        const auto *badge = dynamic_cast<const BadgeElement *>(it->get());
        if (!badge)
            continue;
        auto &group = isNativeBadge(*badge) ? native : external;
        if (!std::ranges::any_of(group, [&](const auto *prior) {
                return (badge->twitchBadgeSlug().has_value() &&
                        prior->twitchBadgeSlug() == badge->twitchBadgeSlug() &&
                        prior->twitchBadgeVersion() == badge->twitchBadgeVersion()) ||
                       sameBadgeAppearance(*prior, *badge);
            }))
            group.push_back(badge);
    }

    std::vector<const BadgeElement *> badges;
    MessageBuilder resolved;
    if (message.flags.has(MessageFlag::SharedMessage))
    {
        // The receiving channel may differ from the source. The original
        // badge snapshot is safer than another channel's subscription art.
        badges.insert(badges.end(), native.begin(), native.end());
    }
    else
    {
        appendBadges(&resolved, message.twitchBadges, message.twitchBadgeInfos,
                     channel);
        // Preserve shared-chat source-only badges and special badge elements
        // that aren't represented in the receiving message's badge tags.
        for (const auto *badge : native)
        {
            const auto presentInTags = std::ranges::any_of(
                message.twitchBadges, [&](const auto &tag) {
                    return badge->twitchBadgeSlug() == tag.key_ &&
                           badge->twitchBadgeVersion() == tag.value_;
                });
            if (!presentInTags)
            {
                badges.push_back(badge);
            }
        }
        QSet<QString> insertedTags;
        for (const auto &tag : message.twitchBadges)
        {
            const auto identity = tag.key_ + u'/' + tag.value_;
            if (insertedTags.contains(identity))
                continue;
            insertedTags.insert(identity);
            const auto matchesTag = [&](const BadgeElement *badge) {
                return badge->twitchBadgeSlug() == tag.key_ &&
                       badge->twitchBadgeVersion() == tag.value_;
            };
            const auto old = std::ranges::find_if(native, matchesTag);
            const auto fresh = std::ranges::find_if(resolved->elements,
                                                    [&](const auto &element) {
                return matchesTag(static_cast<const BadgeElement *>(element.get()));
            });
            if (fresh == resolved->elements.end())
            {
                if (old != native.end())
                {
                    badges.push_back(*old);
                }
                continue;
            }
            const auto *updated = static_cast<const BadgeElement *>(fresh->get());
            if (old != native.end() && sameBadgeAppearance(**old, *updated))
            {
                badges.push_back(*old);
            }
            else
            {
                badges.push_back(updated);
            }
        }
    }

    auto names = message.externalBadges;
    // Merge the currently available external badges in their normal order,
    // allowing multiple badges from a provider without adding duplicates.
    // Retain a badge that was already displayed if a provider didn't load.
    if (externalBadges)
    {
        std::vector<bool> matched(external.size(), false);
        std::vector<const BadgeElement *> orderedExternal;
        std::vector<const BadgeElement *> previousExternal;
        for (const auto &element : externalBadges->elements)
        {
            const auto *fresh = dynamic_cast<const BadgeElement *>(element.get());
            if (!fresh)
            {
                continue;
            }
            if (std::ranges::any_of(orderedExternal, [&](const auto *prior) {
                    return sameBadgeAppearance(*prior, *fresh);
                }))
                continue;
            const auto sameIdentity = [&](const BadgeElement *old) {
                return old->getFlags() == fresh->getFlags() &&
                       old->getEmote()->name == fresh->getEmote()->name;
            };
            size_t index = external.size();
            // Prefer the exact badge when a user owns several with the same
            // provider title. Otherwise use a matching badge's updated art.
            for (size_t i = 0; i < external.size(); ++i)
            {
                if (!matched[i] && sameIdentity(external[i]))
                {
                    if (index == external.size())
                    {
                        index = i;
                    }
                    if (sameBadgeAppearance(*external[i], *fresh))
                    {
                        index = i;
                        break;
                    }
                }
            }
            const auto *old = index < external.size() ? external[index] : nullptr;
            if (old)
            {
                matched[index] = true;
            }
            previousExternal.push_back(old);
            orderedExternal.push_back(old && sameBadgeAppearance(*old, *fresh)
                                          ? old
                                          : fresh);
            const auto &name = fresh->getEmote()->name.string;
            if (!name.isEmpty() && !names.contains(name))
            {
                names.append(name);
            }
        }
        for (size_t i = 0; i < external.size(); ++i)
        {
            if (matched[i])
            {
                continue;
            }
            // Keep the original order for previously known badges that are
            // absent from today's incomplete provider catalogs.
            auto pos = orderedExternal.end();
            for (size_t next = i + 1; next < external.size(); ++next)
            {
                const auto found = std::ranges::find(previousExternal, external[next]);
                if (found != previousExternal.end())
                {
                    pos = orderedExternal.begin() +
                          std::distance(previousExternal.begin(), found);
                    break;
                }
            }
            const auto offset = std::distance(orderedExternal.begin(), pos);
            orderedExternal.insert(pos, external[i]);
            previousExternal.insert(previousExternal.begin() + offset, external[i]);
        }
        external = std::move(orderedExternal);
    }
    badges.insert(badges.end(), external.begin(), external.end());

    if (names == message.externalBadges &&
        std::ranges::equal(start, username, badges.begin(), badges.end(),
                          [](const auto &element, const auto *badge) {
                              return element.get() == badge;
                          }))
    {
        return {};
    }

    auto corrected = message.clone();
    corrected->externalBadges = std::move(names);
    auto first = corrected->elements.begin() +
                 std::distance(message.elements.begin(), start);
    auto last = first + std::distance(start, username);
    first = corrected->elements.erase(first, last);
    std::vector<std::unique_ptr<MessageElement>> correctedBadges;
    correctedBadges.reserve(badges.size());
    for (const auto *badge : badges)
    {
        correctedBadges.push_back(badge->clone());
    }
    corrected->elements.insert(first,
                               std::make_move_iterator(correctedBadges.begin()),
                               std::make_move_iterator(correctedBadges.end()));
    return corrected;
}

void MessageBuilder::appendTwitchBadges(Communi::TagsRef tags,
                                        TwitchChannel *twitchChannel)
{
    if (twitchChannel == nullptr)
    {
        // A whisper: only the badges a person has on all of Twitch (staff,
        // partner, Turbo, Prime...), none of a channel's.
        auto *twitchBadges = getApp()->getTwitchBadges();
        if (twitchBadges == nullptr)
        {
            return;
        }
        for (const auto &badge : parseBadgeTag(tags))
        {
            if (badge.flag_ == MessageElementFlag::BadgeSubscription ||
                badge.flag_ == MessageElementFlag::BadgeChannelAuthority ||
                badge.flag_ == MessageElementFlag::BadgePredictions ||
                badge.key_ == u"bits" || badge.key_ == u"bits-leader" ||
                badge.key_ == u"sub-gifter" || badge.key_ == u"founder")
            {
                continue;
            }
            if (auto emote = twitchBadges->badge(badge.key_, badge.value_))
            {
                this->emplace<BadgeElement>(*emote, badge.flag_)
                    ->setTooltip((*emote)->tooltip.string);
            }
        }
        return;
    }

    auto badges = parseBadgeTag(tags);

    if (this->message().flags.has(MessageFlag::SharedMessage) ||
        (getSettings()->sharedChatAlwaysShowBadge &&
         !twitchChannel->getSharedChatSessionParticipants().empty()))
    {
        const QString sourceId = tags.getOrEmpty("source-room-id");
        QString sourceName;
        QString sourceProfilePicture;
        QString sourceLogin;

        if (sourceId.isEmpty())
        {
            sourceName = "";
        }
        else
        {
            auto twitchUser = getApp()->getTwitchUsers()->resolveID({sourceId});
            sourceProfilePicture = twitchUser->profilePictureUrl;
            sourceLogin = twitchUser->name;

            if (twitchChannel->roomId() == sourceId)
            {
                // We have the source channel open, but we still need to load the profile picture URL
                sourceName = twitchChannel->getName();
            }
            else
            {
                sourceName = twitchUser->displayName;
            }
        }

        this->emplace<BadgeElement>(
            makeSharedChatBadge(sourceName, sourceProfilePicture, sourceLogin),
            MessageElementFlag::BadgeSharedChannel);

        const auto sourceBadges = parseBadgeTag(tags, "source-badges");
        const auto appendedBadges = appendSharedChatBadges(
            this, sourceBadges, sourceName, twitchChannel);

        // Dedup authority badges if user has them in both chats,
        // preferring source channel's badges for the tooltips
        for (const auto &appendedBadge : appendedBadges)
        {
            if (auto b = std::ranges::find(badges, appendedBadge);
                b != badges.end())
            {
                badges.erase(b);
            }
        }
    }

    auto badgeInfos = parseBadgeInfoTag(tags);
    appendBadges(this, badges, badgeInfos, twitchChannel);
}

void MessageBuilder::appendMist1XBadge(const QString &userID)
{
    if (auto badge = mist1xmark::badgeFor(userID))
    {
        this->emplace<BadgeElement>(*badge,
                                    MessageElementFlag::BadgeChatterino);
        this->message().externalBadges.emplace_back(
            QStringLiteral("mist1x:Chatterino Noctis"));
    }
}

void MessageBuilder::appendChatterinoBadges(const QString &userID)
{
    if (auto badge = getApp()->getChatterinoBadges()->getBadge({userID}))
    {
        this->emplace<BadgeElement>(*badge,
                                    MessageElementFlag::BadgeChatterino);

        /// e.g. "chatterino:Chatterino Top donator"
        this->message().externalBadges.emplace_back((*badge)->name.string);
    }
}

void MessageBuilder::appendFfzBadges(TwitchChannel *twitchChannel,
                                     const QString &userID)
{
    for (const auto &badge : getApp()->getFfzBadges()->getUserBadges({userID}))
    {
        this->emplace<FfzBadgeElement>(
            badge.emote, MessageElementFlag::BadgeFfz, badge.color);

        /// e.g. "frankerfacez:subwoofer"
        this->message().externalBadges.emplace_back(badge.emote->name.string);
    }

    if (twitchChannel == nullptr)
    {
        return;
    }

    for (const auto &badge : twitchChannel->ffzChannelBadges(userID))
    {
        this->emplace<FfzBadgeElement>(
            badge.emote, MessageElementFlag::BadgeFfz, badge.color);

        /// e.g. "frankerfacez:subwoofer"
        this->message().externalBadges.emplace_back(badge.emote->name.string);
    }
}

void MessageBuilder::appendBttvBadges(const QString &userID)
{
    if (auto badge = getApp()->getBttvBadges()->getBadge({userID}))
    {
        this->emplace<BadgeElement>(*badge, MessageElementFlag::BadgeBttv);

        /// e.g. "betterttv:Pro Subscriber"
        this->message().externalBadges.emplace_back((*badge)->name.string);
    }
}

void MessageBuilder::appendSeventvBadges(const QString &userID)
{
    // badges remembered on disk are registered on the first look
    getApp()->getSeventvPaints()->ensureLoaded();
    if (auto badge = getApp()->getSeventvBadges()->getBadge({userID}))
    {
        this->emplace<BadgeElement>(*badge, MessageElementFlag::BadgeSevenTV);

        /// e.g. "7tv:NNYS 2024"
        this->message().externalBadges.emplace_back((*badge)->name.string);
    }
}

void MessageBuilder::appendHomiesBadges(const QString &userID)
{
    const auto *settings = getSettings();
    const auto showSupporter = settings->showBadgesHomiesSupporter.getValue();
    const auto showCustom = settings->showBadgesHomiesCustom.getValue();
    if (!showSupporter && !showCustom)
    {
        return;
    }

    auto homies = getApp()->getHomiesBadges();
    if (homies == nullptr)
    {
        return;
    }

    const auto badges = homies->getBadges(userID);
    for (size_t i = 0; i < badges.size(); ++i)
    {
        const auto &badge = badges[i];
        if (!badge)
        {
            continue;
        }

        const auto isSupporterBadge = i != 0;
        if ((isSupporterBadge && !showSupporter) ||
            (!isSupporterBadge && !showCustom))
        {
            continue;
        }

        const auto badgeFlag = isSupporterBadge
                                   ? MessageElementFlag::BadgeHomiesSupporter
                                   : MessageElementFlag::BadgeHomiesCustom;
        this->emplace<BadgeElement>(badge, badgeFlag);
        this->message().externalBadges.emplace_back(badge->name.string);
    }
}

void MessageBuilder::appendFolhinhaBadges(const QString &userID)
{
    if (auto badge = getApp()->getFolhinhaBadges()->getBadge({userID}))
    {
        this->emplace<BadgeElement>(*badge, MessageElementFlag::BadgeFolhinha);
        this->message().externalBadges.emplace_back((*badge)->name.string);
    }
}

void MessageBuilder::appendFfzApBadges(const QString &userID)
{
    if (auto badge = getApp()->getFfzApBadges()->getBadge(userID))
    {
        this->emplace<FfzBadgeElement>(
            badge->emote, MessageElementFlag::BadgeFfzAp, badge->color);

        this->message().externalBadges.emplace_back(badge->emote->name.string);
    }
}

void MessageBuilder::appendDankChatBadges(const QString &userID)
{
    if (auto badge = getApp()->getDankChatBadges()->getBadge(userID))
    {
        this->emplace<BadgeElement>(*badge, MessageElementFlag::BadgeDankChat);
        this->message().externalBadges.emplace_back((*badge)->name.string);
    }
}

void MessageBuilder::appendChatsenBadges(const QString &userID)
{
    if (auto badge = getApp()->getChatsenBadges()->getBadge(userID))
    {
        this->emplace<BadgeElement>(*badge, MessageElementFlag::BadgeChatsen);
        this->message().externalBadges.emplace_back((*badge)->name.string);
    }
}

void MessageBuilder::appendBluzyrinoBadges(const QString &userID)
{
    auto *provider = getApp()->getBluzyrinoBadges();
    if (provider == nullptr)
    {
        return;
    }
    for (const auto &badge : provider->getBadges({userID}))
    {
        this->emplace<BadgeElement>(badge, MessageElementFlag::BadgeBluzyrino);
        this->message().externalBadges.emplace_back(badge->name.string);
    }
}

void MessageBuilder::appendJilChatBadges(const QString &userID)
{
    auto *provider = getApp()->getJilChatBadges();
    if (provider == nullptr)
    {
        return;
    }
    for (const auto &badge : provider->getBadges({userID}))
    {
        this->emplace<BadgeElement>(badge, MessageElementFlag::BadgeJilChat);
        this->message().externalBadges.emplace_back(badge->name.string);
    }
}

void MessageBuilder::appendBadgeHQBadges(const QString &userID)
{
    auto *provider = getApp()->getBadgeHQBadges();
    if (provider == nullptr)
    {
        return;
    }
    for (const auto &badge : provider->getBadges({userID}))
    {
        this->emplace<BadgeElement>(badge, MessageElementFlag::BadgeBadgeHQ);
        this->message().externalBadges.emplace_back(badge->name.string);
    }
}

void MessageBuilder::appendLimerinoBadges(const QString &userID)
{
    auto *provider = getApp()->getLimerinoBadges();
    if (provider == nullptr)
    {
        return;
    }
    for (const auto &badge : provider->getBadges({userID}))
    {
        this->emplace<BadgeElement>(badge, MessageElementFlag::BadgeLimerino);
        this->message().externalBadges.emplace_back(badge->name.string);
    }
}

void MessageBuilder::appendMoltorinoBadges(const QString &userID)
{
    if (!getSettings()->showBadgesMoltorino)
    {
        return;
    }

    auto *provider = getApp()->getMoltorinoSupporterBadges();
    if (provider == nullptr)
    {
        return;
    }

    for (const auto &badge : provider->getBadges(userID))
    {
        if (!badge.emote)
        {
            continue;
        }

        this->emplace<BadgeElement>(badge.emote,
                                    MessageElementFlag::BadgeMoltorino);
        this->message().externalBadges.emplace_back(badge.emote->name.string);
        return;
    }
}

Outcome MessageBuilder::tryAppendCheermote(TextState &state,
                                           const QString &string)
{
    if (state.bitsLeft == 0)
    {
        return Failure;
    }

    auto cheerOpt = state.twitchChannel->cheerEmote(string);

    if (!cheerOpt)
    {
        return Failure;
    }

    auto &cheerEmote = *cheerOpt;
    auto match = cheerEmote.regex.match(string);

    if (!match.hasMatch())
    {
        return Failure;
    }

    int cheerValue = match.captured(1).toInt();

    if (getSettings()->stackBits)
    {
        if (state.bitsStacked)
        {
            return Success;
        }
        if (cheerEmote.staticEmote)
        {
            this->emplace<EmoteElement>(cheerEmote.staticEmote,
                                        MessageElementFlag::BitsStatic,
                                        this->textColor_);
        }
        if (cheerEmote.animatedEmote)
        {
            this->emplace<EmoteElement>(cheerEmote.animatedEmote,
                                        MessageElementFlag::BitsAnimated,
                                        this->textColor_);
        }
        if (cheerEmote.color != QColor())
        {
            this->emplace<TextElement>(QString::number(state.bitsLeft),
                                       MessageElementFlag::BitsAmount,
                                       cheerEmote.color);
        }
        state.bitsStacked = true;
        return Success;
    }

    if (state.bitsLeft >= cheerValue)
    {
        state.bitsLeft -= cheerValue;
    }
    else
    {
        QString newString = string;
        newString.chop(QString::number(cheerValue).length());
        newString += QString::number(cheerValue - state.bitsLeft);

        return this->tryAppendCheermote(state, newString);
    }

    if (cheerEmote.staticEmote)
    {
        this->emplace<EmoteElement>(cheerEmote.staticEmote,
                                    MessageElementFlag::BitsStatic,
                                    this->textColor_);
    }
    if (cheerEmote.animatedEmote)
    {
        this->emplace<EmoteElement>(cheerEmote.animatedEmote,
                                    MessageElementFlag::BitsAnimated,
                                    this->textColor_);
    }
    if (cheerEmote.color != QColor())
    {
        this->emplace<TextElement>(match.captured(1),
                                   MessageElementFlag::BitsAmount,
                                   cheerEmote.color);
    }

    return Success;
}

MessageColor MessageBuilder::textColor() const
{
    return this->textColor_;
}

namespace {

constexpr QSize BADGE_PREVIEW_ICON_SIZE(36, 36);

ImageSet badgePreviewImages(const BadgePreviewFallback &badge)
{
    const auto base = BADGE_PREVIEW_ICON_SIZE / 2;

    ImagePtr image1;
    ImagePtr image2;
    ImagePtr image3;

    if (!badge.image1x.isEmpty())
    {
        image1 = Image::fromUrl(Url{badge.image1x}, 2, base);
    }
    if (!badge.image2x.isEmpty())
    {
        image2 = Image::fromUrl(Url{badge.image2x}, 1, BADGE_PREVIEW_ICON_SIZE);
    }
    if (!badge.image4x.isEmpty())
    {
        image3 = Image::fromUrl(Url{badge.image4x}, 0.5,
                                BADGE_PREVIEW_ICON_SIZE * 2);
    }

    if (!image2 && image1)
    {
        image2 = image1;
    }
    if (!image3 && image2)
    {
        image3 = image2;
    }
    if (!image1 && image2)
    {
        image1 = image2;
    }
    if (!image2 && image3)
    {
        image2 = image3;
    }
    if (!image1 && image3)
    {
        image1 = image3;
    }

    const auto empty = getEmptyImagePtr();
    return ImageSet{
        image1 ? image1 : empty,
        image2 ? image2 : empty,
        image3 ? image3 : empty,
    };
}

EmotePtr emoteFromBadgePreviewFallback(const BadgePreviewFallback &badge)
{
    return std::make_shared<const Emote>(Emote{
        .name = EmoteName{},
        .images = badgePreviewImages(badge),
        .tooltip = Tooltip{badge.title},
    });
}

void appendPreviewTwitchBadge(MessageBuilder &builder, const TwitchBadge &badge,
                              const BadgePreviewFallback *fallback,
                              TwitchChannel *channel)
{
    std::optional<EmotePtr> badgeEmote = getTwitchBadge(badge, channel);
    if (!badgeEmote && fallback != nullptr && !fallback->setID.isEmpty())
    {
        badgeEmote = emoteFromBadgePreviewFallback(*fallback);
    }

    if (!badgeEmote)
    {
        return;
    }

    auto tooltip = (*badgeEmote)->tooltip.string;

    if (badge.key_ == "moderator" && getSettings()->useCustomFfzModeratorBadges)
    {
        if (auto customModBadge = channel->ffzCustomModBadge())
        {
            auto *modBadgeEl = builder.emplace<ModBadgeElement>(
                *customModBadge, MessageElementFlag::BadgeChannelAuthority);
            modBadgeEl->setTooltip((*customModBadge)->tooltip.string);
            modBadgeEl->setTwitchBadge(badge.key_, badge.value_);
            return;
        }
    }
    else if (badge.key_ == "vip" && getSettings()->useCustomFfzVipBadges)
    {
        if (auto customVipBadge = channel->ffzCustomVipBadge())
        {
            auto *vipBadgeEl = builder.emplace<VipBadgeElement>(
                *customVipBadge, MessageElementFlag::BadgeChannelAuthority);
            vipBadgeEl->setTooltip((*customVipBadge)->tooltip.string);
            vipBadgeEl->setTwitchBadge(badge.key_, badge.value_);
            return;
        }
    }

    auto *badgeEl = builder.emplace<BadgeElement>(*badgeEmote, badge.flag_);
    badgeEl->setTooltip(tooltip);
    badgeEl->setTwitchBadge(badge.key_, badge.value_);
}

}  // namespace

MessagePtr MessageBuilder::makeSelfBadgePreviewMessage(
    TwitchChannel *channel, const QString &userId, const QString &loginName,
    const QString &displayName, const std::optional<QColor> &userColor,
    const std::vector<TwitchBadge> &twitchBadges,
    const std::vector<BadgePreviewFallback> &badgeFallbacks)
{
    if (channel == nullptr)
    {
        return nullptr;
    }

    std::unordered_map<QString, const BadgePreviewFallback *> fallbackBySetID;
    for (const auto &fallback : badgeFallbacks)
    {
        if (!fallback.setID.isEmpty())
        {
            fallbackBySetID[fallback.setID] = &fallback;
        }
    }

    MessageBuilder builder;
    builder->id = QStringLiteral("badge-picker-preview");
    builder->loginName = loginName;
    builder->userID = userId;
    builder->channelName = channel->getName();

    QVariantMap tags;
    tags[QStringLiteral("display-name")] =
        displayName.isEmpty() ? loginName : displayName;
    tags[QStringLiteral("user-id")] = userId;

    if (userColor && userColor->isValid())
    {
        tags[QStringLiteral("color")] = userColor->name(QColor::HexRgb);
    }
    builder.parseUsernameColor(Communi::TagsRef{tags}, userId);

    for (const auto &badge : twitchBadges)
    {
        const BadgePreviewFallback *fallback = nullptr;
        if (const auto it = fallbackBySetID.find(badge.key_);
            it != fallbackBySetID.end())
        {
            fallback = it->second;
        }

        appendPreviewTwitchBadge(builder, badge, fallback, channel);
    }

    builder.message().twitchBadges = twitchBadges;

    builder.appendChatterinoBadges(userId);
    builder.appendFfzBadges(channel, userId);
    builder.appendFfzApBadges(userId);
    builder.appendBttvBadges(userId);
    builder.appendMoltorinoBadges(userId);
    builder.appendSeventvBadges(userId);
    builder.appendDankChatBadges(userId);
    builder.appendChatsenBadges(userId);
    builder.appendBluzyrinoBadges(userId);
    builder.appendJilChatBadges(userId);
    builder.appendBadgeHQBadges(userId);
    builder.appendLimerinoBadges(userId);
    builder.appendHomiesBadges(userId);
    builder.appendFolhinhaBadges(userId);
    builder.appendMist1XBadge(userId);

    MessageParseArgs args;
    args.isAction = true;
    builder.appendUsername(Communi::TagsRef{tags}, args);

    return builder.release();
}

}  // namespace chatterino
