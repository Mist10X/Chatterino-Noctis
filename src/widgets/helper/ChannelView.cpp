// SPDX-FileCopyrightText: 2017 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#ifdef NOCTIS_PUBLIC_RELAY
#    include "common/StartupDiagnostics.hpp"
#endif
#include "common/UiLanguage.hpp"
#include "widgets/helper/NoctisTooltip.hpp"
#ifdef NOCTIS_PUBLIC_RELAY
#    include "widgets/helper/ChatBanVisibility.hpp"
#    include "widgets/helper/PublicBanMarkers.hpp"
#endif
#include "widgets/helper/ChannelView.hpp"

#include "Application.hpp"
#include "common/Common.hpp"
#include "common/QLogging.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "controllers/commands/builtin/twitch/Pin.hpp"
#include "controllers/commands/Command.hpp"
#include "controllers/commands/CommandController.hpp"
#include "controllers/emotes/EmoteController.hpp"
#include "controllers/filters/FilterSet.hpp"
#include "debug/Benchmark.hpp"
#include "messages/Emote.hpp"
#include "messages/Image.hpp"
#include "messages/layouts/MessageLayout.hpp"
#include "messages/layouts/MessageLayoutContext.hpp"
#include "messages/layouts/MessageLayoutElement.hpp"
#include "messages/Message.hpp"
#include "messages/MessageBuilder.hpp"
#include "messages/MessageElement.hpp"
#include "messages/MessageThread.hpp"
#include "providers/colors/ColorProvider.hpp"
#include "providers/emoji/Emojis.hpp"
#include "providers/kick/KickApi.hpp"
#include "providers/kick/KickChannel.hpp"
#include "providers/kick/KickChatServer.hpp"
#include "providers/links/ImagePreview.hpp"
#include "providers/links/LinkInfo.hpp"
#include "providers/links/LinkResolver.hpp"
#include "providers/translation/Translator.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "providers/twitch/TwitchChannel.hpp"
#include "providers/twitch/LocalChatMute.hpp"
#include "providers/twitch/TwitchMention.hpp"
#include "providers/twitch/TwitchEmotes.hpp"
#include "providers/twitch/TwitchIrcServer.hpp"
#include "providers/youtube/YouTubeChannel.hpp"
#include "providers/youtube/YouTubeChatServer.hpp"
#include "singletons/Resources.hpp"
#include "singletons/ImageUploader.hpp"
#include "singletons/Settings.hpp"
#include "singletons/StreamerMode.hpp"
#include "singletons/Theme.hpp"
#include "singletons/WindowManager.hpp"
#include "util/Clipboard.hpp"
#include "util/DistanceBetweenPoints.hpp"
#include "util/FormatTime.hpp"
#include "util/Helpers.hpp"
#include "util/IncognitoBrowser.hpp"
#include "util/MultiChannel.hpp"
#include "util/QMagicEnum.hpp"
#include "util/Twitch.hpp"
#include "util/Variant.hpp"
#include "widgets/buttons/Button.hpp"
#include "widgets/dialogs/ReplyThreadPopup.hpp"
#include "widgets/dialogs/SettingsDialog.hpp"
#include "widgets/dialogs/UserInfoPopup.hpp"
#include "widgets/helper/ImageLightbox.hpp"
#include "widgets/helper/MenuStyle.hpp"
#include "widgets/helper/MessageMenu.hpp"
#include "widgets/helper/ScrollbarHighlight.hpp"
#include "widgets/helper/SearchPopup.hpp"
#include "widgets/Notebook.hpp"
#include "widgets/Scrollbar.hpp"
#include "widgets/splits/Split.hpp"
#include "widgets/splits/SplitInput.hpp"
#include "widgets/TooltipWidget.hpp"
#include "widgets/Window.hpp"

#include <magic_enum/magic_enum_flags.hpp>
#include <QApplication>
#include <QClipboard>
#include <QColor>
#include <QDate>
#include <QDebug>
#include <QDesktopServices>
#include <QEasingCurve>
#include <QGestureEvent>
#include <QGraphicsBlurEffect>
#include <QHash>
#include <QJsonDocument>
#include <QMessageBox>
#include <QPainter>
#include <QQueue>
#include <QScreen>
#include <QSet>
#include <QStringBuilder>
#include <QTextCursor>
#include <QTextEdit>
#include <QUrl>
#include <QVariantAnimation>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <variant>

namespace {

constexpr size_t TOOLTIP_EMOTE_ENTRIES_LIMIT = 7;

using namespace chatterino;

constexpr int SCROLLBAR_PADDING = 8;
constexpr int MAX_AUTO_TRANSLATIONS_IN_FLIGHT_PER_CHANNEL = 5;

void populatePinDurationMenu(QMenu *menu, const ChannelPtr &channel,
                             const QString &messageId)
{
    const std::pair<const char *, int> durations[] = {
        {"1 minute", 60}, {"5 minutes", 300}, {"10 minutes", 600},
        {"15 minutes", 900}, {"30 minutes", 1800}, {"Indefinitely", 0},
    };
    for (const auto &[label, seconds] : durations)
    {
        menu->addAction(uiText(label), menu, [channel, messageId, seconds] {
            auto *tc = dynamic_cast<TwitchChannel *>(channel.get());
            if (tc && tc->hasModRights() && !messageId.isEmpty())
            {
                tc->pinMessage(messageId, seconds);
            }
        });
    }
}

void deleteUploadedPicture(const QString &url, std::weak_ptr<Channel> weakChannel)
{
    getApp()->getImageUploader()->deleteImage(
        url, [url, weakChannel](ImageUploader::DeleteResult result, const QString &error) {
            auto channel = weakChannel.lock();
            if (!channel)
            {
                return;
            }
            using Result = ImageUploader::DeleteResult;
            if (result == Result::Deleted)
            {
                channel->addSystemMessage(uiText("The picture %1 was deleted from %2")
                                              .arg(url, QUrl(url).host()));
            }
            else if (result == Result::Failed)
            {
                channel->addSystemMessage(uiText("Could not delete the picture %1: %2")
                                              .arg(url, error));
            }
        });
}

QString clickedEmoteCopyText(const MessageLayoutElement *element)
{
    if (element == nullptr || element->getLink().type != Link::None)
    {
        return {};
    }

    const auto &creator = element->getCreator();
    const auto flags = creator.getFlags();
    if (!flags.hasAny(
            {MessageElementFlag::EmoteImage, MessageElementFlag::EmojiImage}) ||
        flags.hasAny(MessageElementFlag::Badges))
    {
        return {};
    }

    if (const auto *emote = dynamic_cast<const EmoteElement *>(&creator))
    {
        if (const auto data = emote->getEmote())
        {
            return TwitchEmotes::cleanUpEmoteCode(data->getCopyString());
        }
    }
    else if (const auto *layered =
                 dynamic_cast<const LayeredEmoteElement *>(&creator))
    {
        // Keep every zero-width layer and prefix/suffix modifier, in the same
        // order as copying the whole composed emote.
        if (std::ranges::any_of(layered->getEmotes(),
                               [](const auto &layer) { return !layer.ptr; }) ||
            std::ranges::any_of(layered->getModifiers(),
                                [](const auto &modifier) { return !modifier; }))
        {
            return {};
        }
        return layered->getCleanCopyString();
    }
    return {};
}

bool insertClickedEmote(Split *split, const MessageLayoutElement *element)
{
    if (split == nullptr)
    {
        return false;
    }
    auto text = clickedEmoteCopyText(element);
    if (text.trimmed().isEmpty())
    {
        return false;
    }

    auto &input = split->getInput();
    auto *edit = input.findChild<QTextEdit *>();
    if (edit == nullptr || edit->isReadOnly() || !edit->isEnabled())
    {
        return false;
    }

    auto cursor = edit->textCursor();
    const auto draft = edit->toPlainText();
    const auto start = cursor.selectionStart();
    const auto end = cursor.selectionEnd();
    if (start > 0 && !draft.at(start - 1).isSpace())
    {
        text.prepend(u' ');
    }
    const bool reuseSeparator = end < draft.size() && draft.at(end).isSpace();
    if (!reuseSeparator)
    {
        text.append(u' ');
    }

    cursor.beginEditBlock();
    cursor.insertText(text);
    cursor.endEditBlock();
    if (reuseSeparator)
    {
        cursor.movePosition(QTextCursor::NextCharacter);
    }
    edit->setTextCursor(cursor);
    edit->setFocus(Qt::MouseFocusReason);
    return true;
}

QString messageTextForTranslation(const MessagePtr &message)
{
    if (message == nullptr)
    {
        return {};
    }

    return trimTextForTranslation(message->messageText);
}

void addTranslationFailedMessage(const ChannelPtr &channel)
{
    if (channel != nullptr)
    {
        channel->addSystemMessage(
            "Translation failed. Try switching providers in Settings.");
    }
}

struct TranslationRequestText {
    QString text;
    QHash<QString, EmotePtr> placeholderEmotes;
};

MessagePtr originalMessageForTranslation(const MessagePtr &message)
{
    if (message == nullptr)
    {
        return nullptr;
    }

    return message->translatedFrom != nullptr ? message->translatedFrom
                                              : message;
}

QString translationTooltip(const TranslationResult &translation,
                           const QString &targetLanguage,
                           const QString &targetLanguageName)
{
    const auto detectedLanguage =
        normalizedLanguageCode(translation.detectedLanguage);
    const auto detectedLanguageName =
        translation.detectedLanguage.isEmpty()
            ? QString{}
            : translationLanguageName(translation.detectedLanguage);

    if (detectedLanguageName.isEmpty() || detectedLanguage == targetLanguage)
    {
        return uiText(QStringLiteral("Translated to %1")).arg(targetLanguageName);
    }

    return uiText(QStringLiteral("Translated from %1 to %2"))
        .arg(detectedLanguageName, targetLanguageName);
}

bool isTranslatableContentElement(const MessageElement &element,
                                  const Message &message)
{
    const auto flags = element.getFlags();
    if (flags.hasAny({MessageElementFlag::RepliedMessage,
                      MessageElementFlag::RepeatedMessageCounter,
                      MessageElementFlag::ReplyButton,
                      MessageElementFlag::ModeratorTools,
                      MessageElementFlag::Timestamp, MessageElementFlag::Badges,
                      MessageElementFlag::Username,
                      MessageElementFlag::KickUsername,
                      MessageElementFlag::ChannelName}))
    {
        return false;
    }
    if (message.flags.has(MessageFlag::AutoModOffendingMessage) &&
        flags.has(MessageElementFlag::Mention))
    {
        return false;
    }

    return flags.hasAny(
        {MessageElementFlag::Text, MessageElementFlag::Emote,
         MessageElementFlag::EmojiAll, MessageElementFlag::BitsStatic,
         MessageElementFlag::BitsAnimated, MessageElementFlag::BitsAmount,
         MessageElementFlag::Mention});
}

bool shouldPreserveAfterTranslatedContent(const MessageElement &element)
{
    return element.getFlags().has(MessageElementFlag::ReplyButton);
}

QHash<QString, EmotePtr> emotesFromOriginalMessage(const MessagePtr &message)
{
    QHash<QString, EmotePtr> emotes;
    if (message == nullptr)
    {
        return emotes;
    }

    for (const auto &element : message->elements)
    {
        const auto flags = element->getFlags();
        if (flags.has(MessageElementFlag::EmojiImage))
        {
            continue;
        }

        if (const auto *emoteElement =
                dynamic_cast<const EmoteElement *>(element.get()))
        {
            if (const auto emote = emoteElement->getEmote(); emote != nullptr)
            {
                emotes.insert(emote->getCopyString(), emote);
            }
            continue;
        }

        if (const auto *layeredElement =
                dynamic_cast<const LayeredEmoteElement *>(element.get()))
        {
            for (const auto &emoteLayer : layeredElement->getUniqueEmotes())
            {
                if (emoteLayer.ptr != nullptr &&
                    !emoteLayer.flags.has(MessageElementFlag::EmojiImage))
                {
                    emotes.insert(emoteLayer.ptr->getCopyString(),
                                  emoteLayer.ptr);
                }
            }
        }
    }

    return emotes;
}

bool shouldProtectEmoteForTranslation(const QString &name)
{
    return !name.trimmed().isEmpty();
}

TranslationRequestText prepareTranslationRequestText(
    const MessagePtr &message, const QHash<QString, EmotePtr> &originalEmotes)
{
    auto text = messageTextForTranslation(message);
    if (text.isEmpty())
    {
        return {};
    }

    auto words = text.split(' ');
    QHash<QString, EmotePtr> placeholderEmotes;
    int placeholderIndex = 0;

    for (auto &word : words)
    {
        const auto emoteIt = originalEmotes.constFind(word);
        if (emoteIt == originalEmotes.cend() ||
            !shouldProtectEmoteForTranslation(word))
        {
            continue;
        }

        const auto placeholder =
            QStringLiteral("MOLTOEMOTE%1")
                .arg(placeholderIndex++, 4, 10, QLatin1Char('0'));
        placeholderEmotes.insert(placeholder, *emoteIt);
        word = placeholder;
    }

    return {
        .text = words.join(' '),
        .placeholderEmotes = placeholderEmotes,
    };
}

QString expandTranslationPlaceholders(
    QString text, const QHash<QString, EmotePtr> &placeholderEmotes)
{
    auto placeholders = placeholderEmotes.keys();
    std::sort(placeholders.begin(), placeholders.end(),
              [](const QString &a, const QString &b) {
                  return a.size() > b.size();
              });

    for (const auto &placeholder : placeholders)
    {
        if (const auto it = placeholderEmotes.constFind(placeholder);
            it != placeholderEmotes.cend() && *it != nullptr)
        {
            text.replace(placeholder, (*it)->getCopyString());
        }
    }

    return text;
}

void appendTranslatedTextPart(MessageBuilder &builder, QStringView text,
                              TwitchChannel *channel,
                              const QHash<QString, EmotePtr> &placeholderEmotes,
                              const QHash<QString, EmotePtr> &originalEmotes)
{
    const auto textString = text.toString();
    if (const auto it = placeholderEmotes.constFind(textString);
        it != placeholderEmotes.cend())
    {
        builder.appendEmote(*it);
        return;
    }

    if (const auto it = originalEmotes.constFind(textString);
        it != originalEmotes.cend())
    {
        builder.appendEmote(*it);
        return;
    }

    builder.addWordFromUserMessage(text, channel);
}

void appendTranslatedContent(std::vector<std::unique_ptr<MessageElement>> &out,
                             const QString &translatedText,
                             const QString &tooltip, TwitchChannel *channel,
                             const QHash<QString, EmotePtr> &placeholderEmotes,
                             const QHash<QString, EmotePtr> &originalEmotes)
{
    MessageBuilder builder;

    for (const auto &word : translatedText.split(' '))
    {
        if (word.isEmpty())
        {
            continue;
        }

        for (const auto &variant :
             getApp()->getEmotes()->getEmojis()->parse(word))
        {
            std::visit(variant::Overloaded{
                           [&](const EmotePtr &emote) {
                               builder.emplace<EmoteElement>(
                                   emote, MessageElementFlag::EmojiAll);
                           },
                           [&](QStringView text) {
                               appendTranslatedTextPart(builder, text, channel,
                                                        placeholderEmotes,
                                                        originalEmotes);
                           },
                       },
                       variant);
        }
    }

    if (getSettings()->showTranslatedMessageIndicator)
    {
        builder
            .emplace<TextElement>(QStringLiteral("(translated)"),
                                  MessageElementFlag::Text,
                                  MessageColor::System)
            ->setTooltip(tooltip);
    }

    auto content = builder.release();
    for (auto &element : content->elements)
    {
        out.push_back(std::move(element));
    }
}

MessagePtrMut makeTranslatedMessage(
    const MessagePtr &message, const TranslationResult &translation,
    const QString &targetLanguage, const QString &targetLanguageName,
    Channel *channel, const QHash<QString, EmotePtr> &placeholderEmotes)
{
    auto sourceMessage = originalMessageForTranslation(message);
    if (sourceMessage == nullptr)
    {
        return nullptr;
    }

    auto translated = sourceMessage->clone();
    const auto translatedText = expandTranslationPlaceholders(
        translation.translatedText, placeholderEmotes);
    translated->translatedFrom = sourceMessage;
    translated->messageText = translatedText;
    translated->searchText =
        sourceMessage->searchText + QStringLiteral(" ") + translatedText;

    const auto contentStart =
        std::ranges::find_if(sourceMessage->elements, [&](const auto &element) {
            return isTranslatableContentElement(*element, *sourceMessage);
        });
    if (contentStart == sourceMessage->elements.end())
    {
        return nullptr;
    }

    std::vector<std::unique_ptr<MessageElement>> elements;
    elements.reserve(sourceMessage->elements.size() + 2);

    const auto tooltip =
        translationTooltip(translation, targetLanguage, targetLanguageName);
    auto *twitchChannel = dynamic_cast<TwitchChannel *>(channel);
    const auto originalEmotes = emotesFromOriginalMessage(sourceMessage);

    for (auto it = sourceMessage->elements.begin();
         it != sourceMessage->elements.end(); ++it)
    {
        if (it < contentStart)
        {
            elements.push_back((*it)->clone());
            continue;
        }

        if (it == contentStart)
        {
            appendTranslatedContent(elements, translation.translatedText,
                                    tooltip, twitchChannel, placeholderEmotes,
                                    originalEmotes);
            continue;
        }

        if (shouldPreserveAfterTranslatedContent(**it))
        {
            elements.push_back((*it)->clone());
        }
    }

    translated->elements = std::move(elements);
    return translated;
}

bool isAutoTranslatableChannel(const ChannelPtr &channel)
{
    if (channel == nullptr)
    {
        return false;
    }

    const auto type = channel->getType();
    return type == Channel::Type::Twitch || type == Channel::Type::Kick;
}

bool isAutoTranslatableMessage(const MessagePtr &message)
{
    if (message == nullptr || message->translatedFrom != nullptr ||
        messageTextForTranslation(message).isEmpty())
    {
        return false;
    }

    if (message->loginName.compare(
            getApp()->getAccounts()->twitch.getCurrent()->getUserName(),
            Qt::CaseInsensitive) == 0)
    {
        return false;
    }

    return !message->flags.hasAny({
        MessageFlag::System,
        MessageFlag::Timeout,
        MessageFlag::PubSub,
        MessageFlag::Whisper,
        MessageFlag::Debug,
        MessageFlag::AutoMod,
        MessageFlag::ModerationAction,
        MessageFlag::ConnectedMessage,
        MessageFlag::DisconnectedMessage,
        MessageFlag::ClearChat,
    });
}

QString autoTranslationChannelKey(const ChannelPtr &channel)
{
    return channel == nullptr ? QString{} : channel->getName().toLower();
}

QString autoTranslationRequestKey(const ChannelPtr &channel,
                                  const MessagePtr &message)
{
    const auto messageKey =
        message == nullptr || message->id.isEmpty()
            ? QString::number(reinterpret_cast<quintptr>(message.get()), 16)
            : message->id;

    return autoTranslationChannelKey(channel) % u':' % messageKey;
}

QSet<QString> &autoTranslationInFlightRequests()
{
    static QSet<QString> requests;
    return requests;
}

QHash<QString, int> &autoTranslationInFlightByChannel()
{
    static QHash<QString, int> requests;
    return requests;
}

bool shouldApplyAutomaticTranslation(
    const MessagePtr &message, const TranslationResult &translation,
    const QString &targetLanguage,
    const QHash<QString, EmotePtr> &placeholderEmotes)
{
    const auto detectedLanguage =
        normalizedLanguageCode(translation.detectedLanguage);
    if (!detectedLanguage.isEmpty() && detectedLanguage == targetLanguage)
    {
        return false;
    }

    const auto translatedText =
        expandTranslationPlaceholders(translation.translatedText,
                                      placeholderEmotes)
            .trimmed();
    return translatedText != messageTextForTranslation(message);
}

void translateMessageForChannel(const ChannelPtr &channel,
                                const MessagePtr &message, QObject *caller,
                                bool showErrors, bool skipSameLanguage,
                                std::function<void()> onFinished = {})
{
    if (channel == nullptr)
    {
        if (onFinished)
        {
            onFinished();
        }
        return;
    }

    const auto sourceMessage = originalMessageForTranslation(message);
    const auto originalEmotes = emotesFromOriginalMessage(sourceMessage);
    const auto requestText =
        prepareTranslationRequestText(sourceMessage, originalEmotes);
    if (requestText.text.isEmpty())
    {
        if (showErrors)
        {
            channel->addSystemMessage("There is no message text to translate.");
        }
        if (onFinished)
        {
            onFinished();
        }
        return;
    }

    const auto targetLanguage = normalizedTranslationTargetLanguage(
        getSettings()->messageTranslationTargetLanguage.getValue());
    const auto targetLanguageName = translationLanguageName(targetLanguage);

    requestTextTranslation(
        requestText.text, targetLanguage, caller,
        [channel, message, targetLanguage, targetLanguageName, showErrors,
         skipSameLanguage, placeholderEmotes = requestText.placeholderEmotes](
            const TranslationResult &translation) {
            if (skipSameLanguage &&
                !shouldApplyAutomaticTranslation(
                    message, translation, targetLanguage, placeholderEmotes))
            {
                return;
            }

            auto translated = makeTranslatedMessage(
                message, translation, targetLanguage, targetLanguageName,
                channel.get(), placeholderEmotes);
            if (translated == nullptr)
            {
                if (showErrors)
                {
                    addTranslationFailedMessage(channel);
                }
                return;
            }

            channel->replaceMessage(message, translated);
        },
        [channel, showErrors](const QString &) {
            if (showErrors)
            {
                addTranslationFailedMessage(channel);
            }
        },
        std::move(onFinished));
}

std::shared_ptr<QColor> nukePreviewScrollbarColor()
{
    static const auto color = std::make_shared<QColor>(255, 70, 70);
    return color;
}

bool hostMatches(const QString &host, QStringView domain)
{
    const auto lowerHost = host.toLower();
    const auto domainString = domain.toString();
    return lowerHost == domainString ||
           lowerHost.endsWith(QStringLiteral(".") + domainString);
}

struct ExternalEmoteRef {
    QString provider;
    QString id;
};

std::optional<QString> externalEmotePageUrl(QStringView pattern,
                                            const ExternalEmoteRef &ref)
{
    const auto trimmedID = ref.id.trimmed();
    if (trimmedID.isEmpty())
    {
        return std::nullopt;
    }

    return pattern.toString().arg(
        ref.provider, QString::fromLatin1(QUrl::toPercentEncoding(trimmedID)));
}

std::optional<QString> chatVaultEmoteUrl(const ExternalEmoteRef &ref)
{
    return externalEmotePageUrl(u"https://chatvau.lt/emote/%1/%2", ref);
}

std::optional<QString> lurkologyEmoteUrl(const ExternalEmoteRef &ref)
{
    return externalEmotePageUrl(u"https://lurkology.com/emotes/%1/%2", ref);
}

std::optional<ExternalEmoteRef> externalEmoteRefFromKnownUrl(
    const QString &urlString)
{
    const QUrl url(urlString);
    if (!url.isValid())
    {
        return std::nullopt;
    }

    const auto host = url.host();
    const auto path = url.path().split('/', Qt::SkipEmptyParts);
    if (path.isEmpty())
    {
        return std::nullopt;
    }

    const auto ref = [](QStringView provider,
                        const QString &id) -> std::optional<ExternalEmoteRef> {
        if (id.trimmed().isEmpty())
        {
            return std::nullopt;
        }
        return ExternalEmoteRef{provider.toString(), id};
    };

    if (hostMatches(host, u"7tv.app") && path.size() >= 2 &&
        (path[0] == QStringLiteral("emotes") ||
         path[0] == QStringLiteral("emote")))
    {
        return ref(u"7tv", path[1]);
    }

    if (hostMatches(host, u"betterttv.com") && path.size() >= 2 &&
        path[0] == QStringLiteral("emotes"))
    {
        return ref(u"bttv", path[1]);
    }

    if (hostMatches(host, u"betterttv.net") && path.size() >= 2 &&
        path[0] == QStringLiteral("emote"))
    {
        return ref(u"bttv", path[1]);
    }

    if (hostMatches(host, u"frankerfacez.com") && path.size() >= 2 &&
        (path[0] == QStringLiteral("emoticon") ||
         path[0] == QStringLiteral("emote")))
    {
        return ref(u"ffz", path[1].section('-', 0, 0));
    }

    if (host.compare(QStringLiteral("static-cdn.jtvnw.net"),
                     Qt::CaseInsensitive) == 0 &&
        path.size() >= 3 && path[0] == QStringLiteral("emoticons") &&
        (path[1] == QStringLiteral("v2") || path[1] == QStringLiteral("v1")))
    {
        return ref(u"twitch", path[2]);
    }

    return std::nullopt;
}

std::optional<ExternalEmoteRef> externalEmoteRef(const Emote &emote)
{
    if (auto ref = externalEmoteRefFromKnownUrl(emote.homePage.string))
    {
        return ref;
    }

    const auto tryImage =
        [](const ImagePtr &image) -> std::optional<ExternalEmoteRef> {
        if (image == nullptr || image->isEmpty())
        {
            return std::nullopt;
        }
        return externalEmoteRefFromKnownUrl(image->url().string);
    };

    if (auto ref = tryImage(emote.images.getImage1()))
    {
        return ref;
    }
    if (auto ref = tryImage(emote.images.getImage2()))
    {
        return ref;
    }
    if (auto ref = tryImage(emote.images.getImage3()))
    {
        return ref;
    }

    return std::nullopt;
}

ScrollbarHighlight scrollbarHighlightForMessage(
    const MessagePtr &message, const QSet<QString> &nukePreviewMessageIds)
{
    if (message == nullptr)
    {
        return {};
    }

    if (!message->id.isEmpty() && nukePreviewMessageIds.contains(message->id))
    {
        return {nukePreviewScrollbarColor()};
    }

    return message->getScrollBarHighlight();
}

enum class ImageMenuKind { Emote, Badge };

void addEmoteContextMenuItems(QMenu *menu, const Emote &emote,
                              ImageMenuKind kind,
                              const std::optional<QString> &badgePage = {})
{
    auto *openMenu = new QMenu(uiText("&Open"), menu);
    auto *copyMenu = new QMenu(uiText("&Copy"), menu);
    QSet<QString> imageUrls;
    const bool moltorino = kind == ImageMenuKind::Badge &&
                           emote.name.string.startsWith(u"moltorino:");
    const auto &images = emote.images;
    const auto baseScale = images.getImage1()->isEmpty()
                               ? 1.0
                               : images.getImage1()->scale();
    const auto addImage = [&](const ImagePtr &image, int slot) {
        if (image->isEmpty())
        {
            return;
        }
        const auto &url = image->url().string;
        if (url.isEmpty() || imageUrls.contains(url))
        {
            return;
        }
        imageUrls.insert(url);
        const auto factor = moltorino ? slot : qRound(baseScale / image->scale());
        openMenu->addAction(uiText("Image · &%1×").arg(factor), [url] {
            QDesktopServices::openUrl(QUrl(url));
        });
        copyMenu->addAction(uiText("Image link · &%1×").arg(factor), [url] {
            crossPlatformCopy(url);
        });
    };
    addImage(images.getImage1(), 1);
    addImage(images.getImage2(), 2);
    addImage(images.getImage3(), 3);
    addImage(images.getImage4(), 4);

    // QMenu collapses trailing separators when a section has no destinations.
    if (!imageUrls.isEmpty())
    {
        openMenu->addSeparator();
        copyMenu->addSeparator();
    }
    if (!emote.homePage.string.isEmpty() &&
        !imageUrls.contains(emote.homePage.string))
    {
        const auto title = kind == ImageMenuKind::Badge ? uiText("&Badge page")
                                                       : uiText("&Emote page");
        openMenu->addAction(title, [url = emote.homePage] {
            QDesktopServices::openUrl(QUrl(url.string));
        });
        copyMenu->addAction(title, [url = emote.homePage] {
            crossPlatformCopy(url.string);
        });
    }

    if (auto ref = externalEmoteRef(emote))
    {
        if (auto url = chatVaultEmoteUrl(*ref))
        {
            openMenu->addAction(QStringLiteral("&ChatVault"), [url = *url] {
                QDesktopServices::openUrl(QUrl(url));
            });
        }
        if (auto url = lurkologyEmoteUrl(*ref))
        {
            openMenu->addAction(QStringLiteral("Lur&kology"), [url = *url] {
                QDesktopServices::openUrl(QUrl(url));
            });
        }
    }
    if (badgePage)
    {
        openMenu->addAction(QStringLiteral("&ChatVault"), [url = *badgePage] {
            QDesktopServices::openUrl(QUrl(url));
        });
    }
    for (auto *submenu : {openMenu, copyMenu})
    {
        if (!submenu->isEmpty())
        {
            menu->addMenu(submenu);
        }
    }
}

void addImageContextMenuItems(QMenu *menu,
                              const MessageLayoutElement *hoveredElement,
                              const TwitchChannel *twitchChannel)
{
    if (hoveredElement == nullptr)
    {
        return;
    }

    const auto &creator = hoveredElement->getCreator();
    auto creatorFlags = creator.getFlags();

    // Badge actions
    if (creatorFlags.hasAny({MessageElementFlag::Badges}))
    {
        if (const auto *badgeElement =
                dynamic_cast<const BadgeElement *>(&creator))
        {
            std::optional<QString> badgePage;
            if (badgeElement->twitchBadgeSlug())
            {
                badgePage = chatVaultBadgeUrl(
                    *badgeElement->twitchBadgeSlug(),
                    badgeElement->twitchBadgeVersion().value_or(QString()),
                    twitchChannel);
            }
            addEmoteContextMenuItems(menu, *badgeElement->getEmote(),
                                     ImageMenuKind::Badge, badgePage);
        }
    }

    // Emote actions
    if (creatorFlags.hasAny(
            {MessageElementFlag::EmoteImage, MessageElementFlag::EmojiImage}))
    {
        if (const auto *emoteElement =
                dynamic_cast<const EmoteElement *>(&creator))
        {
            addEmoteContextMenuItems(menu, *emoteElement->getEmote(),
                                     ImageMenuKind::Emote);
        }
        else if (const auto *layeredElement =
                     dynamic_cast<const LayeredEmoteElement *>(&creator))
        {
            // Give each emote its own submenu
            for (auto &emote : layeredElement->getUniqueEmotes())
            {
                auto *emoteMenu = new QMenu(emote.ptr->name.string, menu);
                addEmoteContextMenuItems(emoteMenu, *emote.ptr,
                                         ImageMenuKind::Emote);
                if (!emoteMenu->isEmpty())
                {
                    menu->addMenu(emoteMenu);
                }
            }
        }
    }

    // add seperator
    if (!menu->actions().empty())
    {
        menu->addSeparator();
    }
}

void addLinkContextMenuItems(QMenu *menu,
                             const MessageLayoutElement *hoveredElement)
{
    if (hoveredElement == nullptr)
    {
        return;
    }

    const auto &link = hoveredElement->getLink();

    if (link.type != Link::Url)
    {
        return;
    }

    // Link copy
    QString url = link.value;

    // open link
    menu->addAction(uiText("&Open link"), [url] {
        QDesktopServices::openUrl(QUrl(url));
    });
    // open link default
    if (supportsIncognitoLinks())
    {
        menu->addAction(uiText("Open link &incognito"), [url] {
            openLinkIncognito(url);
        });
    }
    menu->addAction(uiText("&Copy link"), [url] {
        crossPlatformCopy(url);
    });

    menu->addSeparator();
}

void addHiddenContextMenuItems(QMenu *menu,
                               const MessageLayoutElement * /*hoveredElement*/,
                               const MessageLayoutPtr &layout,
                               QMouseEvent *event)
{
    if (!layout)
    {
        return;
    }

    if (event->modifiers() != Qt::ShiftModifier)
    {
        // NOTE: We currently require the modifier to be ONLY shift - we might want to check if shift is among the modifiers instead
        return;
    }

    if (!layout->getMessage()->id.isEmpty())
    {
        menu->addAction(uiText("Copy message &ID"),
                        [messageID = layout->getMessage()->id] {
                            crossPlatformCopy(messageID);
                        });
    }

    auto message = layout->getMessagePtr();

    if (message)
    {
        menu->addAction(uiText("Copy message &JSON"), [message] {
            auto jsonString = QJsonDocument{message->toJson()}.toJson(
                QJsonDocument::Indented);
            crossPlatformCopy(QString::fromUtf8(jsonString));
        });
    }
}

// Current function: https://www.desmos.com/calculator/vdyamchjwh
qreal highlightEasingFunction(qreal progress)
{
    if (progress <= 0.1)
    {
        return 1.0 - pow(10.0 * progress, 3.0);
    }
    return 1.0 + pow((20.0 / 9.0) * (0.5 * progress - 0.5), 3.0);
}

float getTooltipScale(EmoteTooltipScale emoteTooltipScale)
{
    switch (emoteTooltipScale)
    {
        case EmoteTooltipScale::Small:
            return 0.5F;
        case EmoteTooltipScale::Medium:
            return 1.0F;
        case EmoteTooltipScale::Large:
            return 1.5F;
        case EmoteTooltipScale::Huge:
            return 2.0F;

        default:
            return 1.0F;
    }
}

}  // namespace

namespace chatterino {

ChannelView::ChannelView(QWidget *parent, Context context, size_t messagesLimit)
    : ChannelView(InternalCtor{}, parent, nullptr, context, messagesLimit)
{
}

ChannelView::ChannelView(QWidget *parent, Split *split, Context context,
                         size_t messagesLimit)
    : ChannelView(InternalCtor{}, parent, split, context, messagesLimit)
{
    assert(parent != nullptr && split != nullptr &&
           "This constructor should only be used with non-null values (see "
           "documentation)");
}

ChannelView::ChannelView(InternalCtor /*tag*/, QWidget *parent, Split *split,
                         Context context, size_t messagesLimit)
    : BaseWidget(parent)
    , channel_(Channel::getEmpty())
    , split_(split)
    , scrollBar_(new Scrollbar(messagesLimit, this))
    , highlightAnimation_(this)
    , context_(context)
    , messages_(messagesLimit == 0 ? 1000 : std::min<size_t>(1000, messagesLimit))
    , messageLimit_(messagesLimit)
    , defaultMessageLimit_(messagesLimit)
    , tooltipWidget_(new TooltipWidget(this))
{
    this->setMouseTracking(true);

    this->initializeLayout();
    this->initializeScrollbar();
    this->initializeSignals();

    this->cursors_.neutral = QCursor(getResources().scrolling.neutralScroll);
    this->cursors_.up = QCursor(getResources().scrolling.upScroll);
    this->cursors_.down = QCursor(getResources().scrolling.downScroll);

    this->pauseTimer_.setSingleShot(true);
    QObject::connect(&this->pauseTimer_, &QTimer::timeout, this, [this] {
        // remove elements that are finite
        std::erase_if(this->pauses_, [](const auto &p) {
            return p.second.has_value();
        });

        this->updatePauses();
    });

    // This shortcut is not used in splits, it's used in views that
    // don't have a SplitInput like the SearchPopup or EmotePopup.
    // See SplitInput::installKeyPressedEvent for the copy event
    // from views with a SplitInput.
    auto *shortcut = new QShortcut(QKeySequence::StandardKey::Copy, this);
    QObject::connect(shortcut, &QShortcut::activated, [this] {
        this->copySelectedText();
    });

    this->clickTimer_.setSingleShot(true);
    this->clickTimer_.setInterval(500);

    this->linkHoverTimer_.setSingleShot(true);
    this->linkHoverTimer_.setInterval(350);
    QObject::connect(&this->linkHoverTimer_, &QTimer::timeout, this, [this] {
        this->showHoveredLinkPreview();
    });

    this->scrollTimer_.setInterval(20);
    QObject::connect(&this->scrollTimer_, &QTimer::timeout, this, [this] {
        this->scrollUpdateRequested();
    });

    this->grabGesture(Qt::PanGesture);

    // TODO: Figure out if we need this, and if so, why
    // StrongFocus means we can focus this event through clicking it
    // and tabbing to it from another widget. I don't currently know
    // of any place where you can, or where it would make sense,
    // to tab to a ChannelVieChannelView
    this->setFocusPolicy(Qt::FocusPolicy::ClickFocus);

    this->setupHighlightAnimationColors();
    this->highlightAnimation_.setDuration(1500);
    auto curve = QEasingCurve();
    curve.setCustomType(highlightEasingFunction);
    this->highlightAnimation_.setEasingCurve(curve);
    QObject::connect(&this->highlightAnimation_,
                     &QVariantAnimation::valueChanged, this, [this] {
                         this->queueUpdate();
                     });

    this->messageColors_.applyTheme(getTheme(), this->isOverlay_,
                                    getSettings()->overlayBackgroundOpacity);
    this->messagePreferences_.connectSettings(getSettings(),
                                              this->signalHolder_);
}

void ChannelView::initializeLayout()
{
    class JumpToLatestButton final : public Button
    {
    public:
        explicit JumpToLatestButton(ChannelView *view)
            : Button(view)
        {
            this->setCursor(Qt::PointingHandCursor);
            this->setAccessibleName(uiText("More messages below"));
        }

    protected:
        void paintEvent(QPaintEvent *) override
        {
            QPainter painter(this);
            painter.setRenderHint(QPainter::Antialiasing);
            auto fill = this->theme->splits.header.background;
            if (this->underMouse())
                fill = this->theme->tabs.selected.backgrounds.regular;
            painter.setBrush(fill);
            painter.setPen(QPen(this->theme->accent, 1.0));
            const auto radius = std::min<qreal>(this->height() / 2.0, 9 * this->scale());
            painter.drawRoundedRect(QRectF(this->rect()).adjusted(.5, .5, -.5, -.5), radius, radius);
            const auto scale = std::max(1.F, this->scale());
            const qreal iconWidth = 9 * scale;
            const qreal gap = 6 * scale;
            const qreal inset = 12 * scale;
            painter.setFont(this->font());
            const QFontMetricsF metrics(this->font());
            const auto fullText = this->accessibleName();
            const auto textWidth = std::max<qreal>(0, this->width() - 2 * inset - iconWidth - gap);
            const auto text = metrics.horizontalAdvance(fullText) <= textWidth
                ? fullText : metrics.elidedText(fullText, Qt::ElideRight, textWidth);
            const auto ink = metrics.tightBoundingRect(text);
            const auto groupWidth = iconWidth + (text.isEmpty() ? 0 : gap + ink.width());
            const auto left = (this->width() - groupWidth) / 2.0;
            const auto middle = this->height() / 2.0;
            const QPointF center(left + iconWidth / 2.0, middle - .25 * scale);
            painter.setPen(QPen(this->theme->window.text, 1.5 * scale,
                                Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.drawLine(center + QPointF(-3.5 * scale, -1.5 * scale), center + QPointF(0, 2 * scale));
            painter.drawLine(center + QPointF(0, 2 * scale), center + QPointF(3.5 * scale, -1.5 * scale));
            painter.setPen(this->theme->window.text);
            painter.drawText(QPointF(left + iconWidth + gap - ink.left(),
                middle - ink.center().y()), text);
        }

        void paintContent(QPainter &) override {}
    };
    this->goToBottom_ = new JumpToLatestButton(this);
    auto font = getApp()->getFonts()->getFont(FontStyle::UiMedium, std::max(1.F, this->scale()));
    font.setWeight(std::max(font.weight(), QFont::DemiBold));
    this->goToBottom_->setFont(font);
    this->goToBottom_->setVisible(false);

    QObject::connect(this->goToBottom_, &Button::leftClicked, this, [this] {
        this->scrollBar_->jumpToBottom();
    });
}

void ChannelView::initializeScrollbar()
{
    // We can safely ignore the scroll bar's signal connection since the scroll bar will
    // always be destroyed before the ChannelView
    std::ignore = this->scrollBar_->getCurrentValueChanged().connect([this] {
        if (this->isVisible())
        {
            this->performLayout(true);
            this->queueUpdate();
        }
        else
        {
            this->layoutQueued_ = true;
        }
    });
}

void ChannelView::initializeSignals()
{
    this->signalHolder_.managedConnect(getApp()->getWindows()->wordFlagsChanged,
                                       [this] {
                                           this->queueLayout();
                                           this->update();
                                       });

    getSettings()->showLastMessageIndicator.connect(
        [this](auto, auto) {
            this->update();
        },
        this->signalHolder_);

    this->signalHolder_.managedConnect(
        getApp()->getWindows()->gifRepaintRequested, [&] {
            if (!this->isVisible())
            {
                return;
            }

            const auto due = this->animations_.advance();
            if (!due.isEmpty())
            {
                this->update(due);
            }
        });

    this->signalHolder_.managedConnect(
        getApp()->getWindows()->layoutRequested, [&](Channel *channel) {
            if (channel == nullptr || this->underlyingChannel_.get() == channel)
            {
                this->queueLayout();
            }
        });

    this->signalHolder_.managedConnect(
        getApp()->getWindows()->invalidateBuffersRequested,
        [this](Channel *channel) {
            if (channel == nullptr || this->underlyingChannel_.get() == channel)
            {
                if (this->isVisible())
                {
                    this->invalidateBuffers();
                }
                else
                {
                    this->bufferInvalidationQueued_ = true;
                    this->layoutQueued_ = true;
                }
            }
        });

    this->signalHolder_.managedConnect(getApp()->getFonts()->fontChanged,
                                       [this] {
                                           this->queueLayout();
                                       });
}

Scrollbar *ChannelView::scrollbar()
{
    return this->scrollBar_;
}

Split *ChannelView::findParentSplit() const
{
    auto *split = dynamic_cast<Split *>(this->parentWidget());

    if (split)
    {
        return split;
    }

    auto *searchPopup = dynamic_cast<SearchPopup *>(this->parentWidget());
    if (!searchPopup)
    {
        return nullptr;
    }
    return dynamic_cast<Split *>(searchPopup->parentWidget());
}

bool ChannelView::pausable() const
{
    return this->pausable_;
}

void ChannelView::setPausable(bool value)
{
    const bool wasPaused = this->paused();
    this->pausable_ = value;
    if (this->paused() && !wasPaused)
    {
        this->pausedMessages_.emplace(this->messages_.begin(),
                                     this->messages_.end());
    }
    else if (!this->paused())
    {
        this->pausedMessages_.reset();
    }
}

bool ChannelView::paused() const
{
    /// No elements in the map -> not paused
    return this->pausable() && !this->pauses_.empty();
}

void ChannelView::pause(PauseReason reason, std::optional<uint> msecs)
{
    bool wasUnpaused = !this->paused();

    if (msecs)
    {
        /// Msecs has a value
        auto timePoint = SteadyClock::now() + std::chrono::milliseconds(*msecs);
        auto it = this->pauses_.find(reason);

        if (it == this->pauses_.end())
        {
            /// No value found so we insert a new one.
            this->pauses_[reason] = timePoint;
        }
        else
        {
            /// If the new time point is newer then we override.
            auto &previousTimePoint = it->second;
            if (previousTimePoint.has_value() &&
                previousTimePoint.value() < timePoint)
            {
                previousTimePoint = timePoint;
            }
        }
    }
    else
    {
        /// Msecs is none -> pause is infinite.
        /// We just override the value.
        this->pauses_[reason] = std::nullopt;
    }

    if (wasUnpaused && this->paused())
    {
        this->pausedMessages_.emplace(this->messages_.begin(),
                                     this->messages_.end());
    }
    this->updatePauses();

    if (wasUnpaused)
    {
        this->update();
    }
}

void ChannelView::unpause(PauseReason reason)
{
    if (this->pauses_.erase(reason) > 0)
    {
        this->updatePauses();
    }
}

void ChannelView::updatePauses()
{
    using namespace std::chrono;

    if (this->pauses_.empty())
    {
        this->unpaused();

        /// No pauses so we can stop the timer
        this->pauseEnd_ = std::nullopt;
        this->pauseTimer_.stop();

        this->scrollBar_->offsetMaximum(this->pauseScrollMaximumOffset_);
        this->scrollBar_->offsetMinimum(this->pauseScrollMinimumOffset_);
        this->pauseScrollMinimumOffset_ = 0;
        this->pauseScrollMaximumOffset_ = 0;

        const auto addedAtStart = std::exchange(this->pauseAddedAtStart_, 0);
        if (std::exchange(this->pauseMessagesUpdated_, false))
        {
            this->messagesUpdated();  // rebuilds everything, the start too
        }
        else if (addedAtStart > 0)
        {
            this->shiftForMessagesAtStart(addedAtStart);
        }

        this->queueLayout();
        // make sure we re-render
        this->update();
    }
    else if (std::any_of(this->pauses_.begin(), this->pauses_.end(),
                         [](auto &&value) {
                             return !value.second;
                         }))
    {
        /// Some of the pauses are infinite
        this->pauseEnd_ = std::nullopt;
        this->pauseTimer_.stop();
    }
    else
    {
        /// Get the maximum pause
        auto pauseEnd =
            std::max_element(this->pauses_.begin(), this->pauses_.end(),
                             [](auto &&a, auto &&b) {
                                 return a.second > b.second;
                             })
                ->second.value();

        if (pauseEnd != this->pauseEnd_)
        {
            /// Start the timer
            this->pauseEnd_ = pauseEnd;
            auto duration =
                duration_cast<milliseconds>(pauseEnd - SteadyClock::now());
            this->pauseTimer_.start(std::max(duration, 0ms));
        }
    }
}

void ChannelView::unpaused()
{
    this->pausedMessages_.reset();

    /// Move selection
    this->selection_.shiftMessageIndex(this->pauseSelectionOffset_);
    this->doubleClickSelection_.shiftMessageIndex(this->pauseSelectionOffset_);

    this->pauseSelectionOffset_ = 0;
}

void ChannelView::themeChangedEvent()
{
    BaseWidget::themeChangedEvent();

    if (this->goToBottom_)
    {
        this->goToBottom_->update();
    }

    this->setupHighlightAnimationColors();
    this->messageColors_.applyTheme(getTheme(), this->isOverlay_,
                                    getSettings()->overlayBackgroundOpacity);
    this->invalidateBuffers();
}

void ChannelView::updateColorTheme()
{
    this->themeChangedEvent();
}

void ChannelView::setIsOverlay(bool isOverlay)
{
    this->isOverlay_ = isOverlay;
    this->themeChangedEvent();
}

void ChannelView::setTransparentBackground(bool transparent)
{
    this->transparentBackground_ = transparent;
    if (transparent)
    {
        this->messageColors_.regularBg = Qt::transparent;
        this->messageColors_.alternateBg = Qt::transparent;
        this->messageColors_.channelBackground = Qt::transparent;
        this->messageColors_.hasTransparency = true;
    }
    this->update();
}

bool ChannelView::getTransparentBackground() const
{
    return this->transparentBackground_;
}

void ChannelView::setOverrideImageScale(std::optional<float> value)
{
    this->overrideImageScale_ = value;
    this->queueLayout();
}

std::optional<float> ChannelView::getOverrideImageScale() const
{
    return this->overrideImageScale_;
}

void ChannelView::setOverrideEmoteScale(std::optional<float> value)
{
    this->overrideEmoteScale_ = value;
    this->queueLayout();
}

std::optional<float> ChannelView::getOverrideEmoteScale() const
{
    return this->overrideEmoteScale_;
}

void ChannelView::setOverrideBadgeScale(std::optional<float> value)
{
    this->overrideBadgeScale_ = value;
    this->queueLayout();
}

std::optional<float> ChannelView::getOverrideBadgeScale() const
{
    return this->overrideBadgeScale_;
}

void ChannelView::setCenterBadges(bool value)
{
    this->centerBadges_ = value;
    this->queueLayout();
}

void ChannelView::setupHighlightAnimationColors()
{
    this->highlightAnimation_.setStartValue(
        this->theme->messages.highlightAnimationStart);
    this->highlightAnimation_.setEndValue(
        this->theme->messages.highlightAnimationEnd);
}

void ChannelView::scaleChangedEvent(float scale)
{
    BaseWidget::scaleChangedEvent(scale);

    if (this->goToBottom_)
    {
        auto factor = this->scale();
#ifdef Q_OS_MACOS
        factor = scale * 80.F /
                 std::max<float>(
                     0.01, this->logicalDpiX() * this->devicePixelRatioF());
#endif
        auto font = getApp()->getFonts()->getFont(FontStyle::UiMedium, std::max(1.F, factor));
        font.setWeight(std::max(font.weight(), QFont::DemiBold));
        this->goToBottom_->setFont(font);
    }

    this->updateScrollWidgetGeometries();

    this->queueLayout();
}

void ChannelView::updateScrollWidgetGeometries()
{
    if (this->scrollBar_)
    {
        const auto scrollbarWidth = int(16 * this->scale());
        this->scrollBar_->setGeometry(this->width() - scrollbarWidth, 0,
                                      scrollbarWidth, this->height());
    }

    if (this->goToBottom_)
    {
        const auto scale = std::max(1.F, this->scale());
        const int gap = qRound(5 * scale);
        const int goToBottomHeight = std::max(qRound(scale * 26),
            this->goToBottom_->fontMetrics().height() + qRound(8 * scale));
        const int availableWidth = std::max(1, this->width() - qRound(16 * this->scale()) - gap * 2);
        const QFontMetricsF metrics(this->goToBottom_->font());
        const auto text = this->goToBottom_->accessibleName();
        const int buttonWidth = std::min(availableWidth,
            int(std::ceil(std::max(metrics.horizontalAdvance(text),
                metrics.tightBoundingRect(text).width()) + 41 * scale)));
        this->goToBottom_->setGeometry(gap + (availableWidth - buttonWidth) / 2,
            std::max(0, this->height() - goToBottomHeight - gap), buttonWidth, goToBottomHeight);
    }
}

void ChannelView::queueUpdate()
{
    this->update();
}

void ChannelView::queueUpdate(const QRect &area)
{
    this->update(area);
}

void ChannelView::invalidateBuffers()
{
    this->bufferInvalidationQueued_ = true;
    this->queueLayout();
    this->update();
}

void ChannelView::queueLayout(bool disableAnimation)
{
    if (this->isVisible())
    {
        this->performLayout(/*causedByScrollbar=*/false, disableAnimation);
    }
    else
    {
        this->layoutQueued_ = true;
    }
}

void ChannelView::showEvent(QShowEvent * /*event*/)
{
    if (this->layoutQueued_
#ifdef NOCTIS_PUBLIC_RELAY
        || (this->showsBanHistoryMarkers() && this->context_ == Context::None && this->split_)
#endif
    )
    {
        this->performLayout(/*causedByScrollbar=*/false,
                            /*disableAnimation=*/true);
    }
}

void ChannelView::performLayout(bool causedByScrollbar, bool disableAnimation)
{
    // BenchmarkGuard benchmark("layout");

    this->layoutQueued_ = false;

    /// Get messages and check if there are at least 1
    const auto &messages = this->getMessagesSnapshot();

    this->showingLatestMessages_ =
        this->scrollBar_->isAtBottom() ||
        (!this->scrollBar_->isVisible() && !causedByScrollbar);

    /// Layout visible messages
    this->layoutVisibleMessages(messages);

    /// Update scrollbar
    this->updateScrollbar(messages, causedByScrollbar, disableAnimation);

    // The messages at the bottom got shorter (collapsed, trimmed, a preview
    // gone) while the view stayed: back to the real end, no blank space.
    if (this->scrollBar_->isVisible() && this->scrollBar_->isPastBottom())
    {
        QTimer::singleShot(0, this, [this] {
            if (this->scrollBar_->isPastBottom())
            {
                this->scrollBar_->scrollToBottom(false);
            }
        });
    }

    this->goToBottom_->setVisible(this->enableScrollingToBottom_ &&
                                  this->scrollBar_->isVisible() &&
                                  !this->scrollBar_->isAtBottom());
}

void ChannelView::layoutVisibleMessages(
    const MessageLayoutBuffer &messages)
{
    const auto start = size_t(this->scrollBar_->getRelativeCurrentValue());
    const auto layoutWidth = this->getLayoutWidth();
    const auto flags = this->getFlags();
    auto redrawRequired = false;
#ifdef NOCTIS_PUBLIC_RELAY
    auto *banMarkers = this->showsBanHistoryMarkers() && this->context_ == Context::None && this->split_
        ? &publicBanMarkers() : nullptr;
    QList<VisibleBanAuthor> visibleAuthors;
    const bool showBanMarkers = banMarkers && this->isVisible() &&
        !getApp()->getStreamerMode()->shouldHideModActions() && banMarkers->updateSession();
#endif

    if (messages.size() > start)
    {
        auto y = this->verticalOffset_ -
                 (messages[start]->getHeight() *
                  (fmod(this->scrollBar_->getRelativeCurrentValue(), 1)));

        auto [selectedChannel, mcFlags] = this->getMultiChannelInfo();
        auto layoutFlags = flags | mcFlags;
        for (auto i = start; i < messages.size() && y <= this->height(); i++)
        {
            const auto &message = messages[i];
#ifdef NOCTIS_PUBLIC_RELAY
            const auto *author = message->getMessage();
            const bool eligible = showBanMarkers && layoutFlags.has(MessageElementFlag::Username) &&
                !author->userID.isEmpty() && !author->channelName.isEmpty() &&
                author->platform == MessagePlatform::AnyOrTwitch &&
                !chatBanVisibility().hidden(author->userID) &&
                !author->flags.hasAny(MessageFlag::System, MessageFlag::Whisper,
                                      MessageFlag::AutoModOffendingMessage,
                                      MessageFlag::AutoModOffendingMessageHeader,
                                      MessageFlag::ModerationAction);
            const auto count = eligible ? banMarkers->markerCount(author->userID) : 0;
            message->setBanHistoryMarker(count, count > 0 && banMarkers->reviewed(author->userID));
#endif
            redrawRequired |= message->layout(
                {
                    .messageColors = this->messageColors_,
                    .flags = layoutFlags,
                    .width = layoutWidth,
                    .scale = this->scale(),
                    .imageScale = this->overrideImageScale_.value_or(
                        this->scale() *
                        static_cast<float>(this->devicePixelRatio())),
                    .emoteScale =
                        this->overrideEmoteScale_.value_or(this->scale()),
                    .badgeScale =
                        this->overrideBadgeScale_.value_or(this->scale()),
                    .centerBadges = this->centerBadges_,
                    .selectedChannel = selectedChannel,
                    .message = *message->getMessage(),
                },
                this->bufferInvalidationQueued_);

            y += message->getHeight();
#ifdef NOCTIS_PUBLIC_RELAY
            if (eligible && y > 0)
            {
                const auto &time = author->serverReceivedTime;
                visibleAuthors.append({author->userID, time.isValid() ? time.toMSecsSinceEpoch() : 0});
            }
#endif

            if (y > this->height())
            {
                break;
            }
        }
        this->bufferInvalidationQueued_ = false;
    }
#ifdef NOCTIS_PUBLIC_RELAY
    if (banMarkers)
        banMarkers->setVisibleAuthors(this, std::move(visibleAuthors));
#endif

    if (redrawRequired)
    {
        this->queueUpdate();
    }
}

void ChannelView::updateScrollbar(const MessageLayoutBuffer &messages,
                                  bool causedByScrollbar, bool disableAnimation)
{
    if (messages.size() == 0)
    {
        this->scrollBar_->setVisible(false);
        return;
    }

    /// Layout the messages at the bottom
    qreal h = this->height() - 8;
    auto flags = this->getFlags();
    auto layoutWidth = this->getLayoutWidth();
    auto showScrollbar = false;
    auto [selectedChannel, mcFlags] = this->getMultiChannelInfo();
    flags = flags | mcFlags;

    // convert i to int since it checks >= 0
    for (auto i = int(messages.size()) - 1; i >= 0; i--)
    {
        auto *message = messages[i].get();

        message->layout(
            {
                .messageColors = this->messageColors_,
                .flags = flags,
                .width = layoutWidth,
                .scale = this->scale(),
                .imageScale = this->overrideImageScale_.value_or(
                    this->scale() *
                    static_cast<float>(this->devicePixelRatio())),
                .emoteScale = this->overrideEmoteScale_.value_or(this->scale()),
                .badgeScale = this->overrideBadgeScale_.value_or(this->scale()),
                .centerBadges = this->centerBadges_,
                .selectedChannel = selectedChannel,
                .message = *message->getMessage(),
            },
            false);

        h -= message->getHeight();

        if (h < 0)  // break condition
        {
            this->scrollBar_->setPageSize(
                static_cast<qreal>(messages.size() - i) +
                (h / std::max(1, message->getHeight())));

            showScrollbar = true;
            break;
        }
    }

    /// Update scrollbar values
    this->scrollBar_->setVisible(showScrollbar);

    if (!showScrollbar)
    {
        // A short history can inherit a stale page size and scroll offset
        // from the previous layout. When everything fits, render from row 0
        // immediately, even for a layout triggered by the scrollbar itself.
        this->scrollBar_->setPageSize(qreal(messages.size()));
        this->scrollBar_->scrollToTop(false);
    }
    this->showScrollBar_ = showScrollbar;

    // If we were showing the latest messages and the scrollbar now wants to be
    // rendered, scroll to bottom
    if (this->enableScrollingToBottom_ && this->showingLatestMessages_ &&
        showScrollbar && !causedByScrollbar)
    {
        this->scrollBar_->scrollToBottom(
            !disableAnimation &&
            getSettings()->enableSmoothScrollingNewMessages.getValue());
    }
}

void ChannelView::setVerticalOffset(int offset)
{
    if (this->verticalOffset_ != offset)
    {
        this->verticalOffset_ = offset;
        this->queueLayout();
    }
}

void ChannelView::clearMessages()
{
    // The filtered channel belongs to this view. History updates must not
    // restore rows cleared here or clear a sibling view of the same channel.
    if (this->channel_)
    {
        this->channel_->clearMessages();
    }
    this->setSelection(Selection{});
    this->doubleClickSelection_ = {};
    if (this->pausedMessages_)
    {
        this->pausedMessages_->clear();
    }
    this->pauseMessagesUpdated_ = false;
    this->pauseAddedAtStart_ = 0;
    this->pauseSelectionOffset_ = 0;
    this->pauseScrollMinimumOffset_ = 0;
    this->pauseScrollMaximumOffset_ = 0;
    this->messagesOnScreen_.clear();
    this->messagesGuard_.guard();
    this->messages_.clear();
    this->nukePreviewMessageIds_.clear();
    this->scrollBar_->clearHighlights();
    this->scrollBar_->resetBounds();
    this->scrollBar_->setMaximum(0);
    this->scrollBar_->setMinimum(0);
    this->queueLayout();
    this->update();

    this->lastMessageHasAlternateBackground_ = false;
    this->lastMessageHasAlternateBackgroundReverse_ = true;
}

Scrollbar &ChannelView::getScrollBar()
{
    return *this->scrollBar_;
}

QString ChannelView::getSelectedText()
{
    QString result = "";

    const auto &messagesSnapshot = this->getMessagesSnapshot();

    Selection selection = this->selection_;

    if (selection.isEmpty())
    {
        return result;
    }

    const auto numMessages = messagesSnapshot.size();
    const auto indexStart = selection.selectionMin.messageIndex;
    const auto indexEnd = selection.selectionMax.messageIndex;

    if (indexEnd >= numMessages || indexStart >= numMessages)
    {
        // One of our messages is out of bounds
        return result;
    }

    for (auto msg = indexStart; msg <= indexEnd; msg++)
    {
        MessageLayoutPtr layout = messagesSnapshot[msg];
        auto from = msg == selection.selectionMin.messageIndex
                        ? selection.selectionMin.charIndex
                        : 0;
        auto to = msg == selection.selectionMax.messageIndex
                      ? selection.selectionMax.charIndex
                      : layout->getLastCharacterIndex() + 1;

        layout->addSelectionText(result, from, to);

        if (msg != indexEnd)
        {
            result += '\n';
        }
    }

    return result;
}

bool ChannelView::hasSelection()
{
    return !this->selection_.isEmpty();
}

void ChannelView::clearSelection()
{
    this->selection_ = Selection();
    this->queueLayout();
}

void ChannelView::copySelectedText()
{
    crossPlatformCopy(this->getSelectedText());
}

void ChannelView::setEnableScrollingToBottom(bool value)
{
    this->enableScrollingToBottom_ = value;
}

bool ChannelView::getEnableScrollingToBottom() const
{
    return this->enableScrollingToBottom_;
}

void ChannelView::setOverrideFlags(std::optional<MessageElementFlags> value)
{
    this->overrideFlags_ = value;
    this->queueUpdate();
}

void ChannelView::setCollapseMessages(bool value)
{
    if (this->collapseMessages_ == value)
    {
        return;
    }

    this->collapseMessages_ = value;
    this->invalidateBuffers();
}

void ChannelView::setOverrideSeparateMessages(std::optional<bool> value)
{
    this->overrideSeparateMessages_ = value;
    this->queueUpdate();
}

const std::optional<MessageElementFlags> &ChannelView::getOverrideFlags() const
{
    return this->overrideFlags_;
}

const ChannelView::MessageLayoutBuffer &ChannelView::getMessagesSnapshot() const
{
    this->messagesGuard_.guard();
    if (this->pausedMessages_)
    {
        return *this->pausedMessages_;
    }
    return this->messages_;
}

void ChannelView::setMessageLayoutLimit(size_t limit)
{
    this->messagesGuard_.guard();
    this->messageLimit_ = limit;
    const auto needed = std::max(size_t(1000), this->messages_.size());
    this->messages_.rset_capacity(limit == 0 ? needed
                                             : std::min(limit, needed));
}

void ChannelView::reserveMessageLayouts(size_t incoming)
{
    const auto capacity = this->messages_.capacity();
    const auto needed = this->messages_.size() + incoming;
    if (needed > capacity &&
        (this->messageLimit_ == 0 || capacity < this->messageLimit_))
    {
        const auto grow = std::max(needed, capacity * 2);
        this->messages_.set_capacity(this->messageLimit_ == 0
                                         ? grow
                                         : std::min(this->messageLimit_, grow));
    }
}

bool ChannelView::appendMessageLayout(MessageLayoutPtr layout)
{
    this->messagesGuard_.guard();
    this->reserveMessageLayouts(1);
    const bool droppedOldest = this->messages_.full();
    this->messages_.push_back(std::move(layout));
    return droppedOldest;
}

ChannelPtr ChannelView::channel() const
{
    assert(this->channel_ != nullptr);

    return this->channel_;
}

ChannelPtr ChannelView::underlyingChannel() const
{
    return this->underlyingChannel_;
}

ChannelPtr ChannelView::selectedChannel() const
{
    if (auto *mc = dynamic_cast<MultiChannel *>(this->underlyingChannel_.get()))
    {
        const auto *active = mc->activeChannel();
        if (active)
        {
            return active->channel;
        }
    }
    return this->underlyingChannel_;
}

ChannelPtr ChannelView::inferChannel(const Message &msg,
                                     InferChannel mode) const
{
    ChannelPtr base = this->underlyingChannel_;
    switch (mode)
    {
        case InferChannel::UnderlyingOnly:
            break;
        case InferChannel::SourceChannelIfAvailable: {
            if (this->hasSourceChannel())
            {
                base = this->sourceChannel_;
            }
        }
        break;
        case InferChannel::SearchParentIfAvailable: {
            auto *searchPopup =
                dynamic_cast<SearchPopup *>(this->parentWidget());
            if (searchPopup != nullptr)
            {
                auto *split =
                    dynamic_cast<Split *>(searchPopup->parentWidget());
                if (split != nullptr)
                {
                    base = split->getChannel();
                }
            }
        }
        break;
    }

    auto *mc = dynamic_cast<MultiChannel *>(base.get());
    if (!mc)
    {
        return base;
    }

    QStringView nameView = msg.channelName;
    bool kc = nameView.startsWith(u":kick:");
    if (kc)
    {
        nameView = nameView.sliced(sizeof(":kick:") - 1);
    }
    if (nameView.startsWith(u'#'))
    {
        nameView = nameView.sliced(1);
    }

    const auto *active = mc->activeChannel();
    auto matches = [&](const MultiChannel::ChildChannel &chan) {
        if (!platformMatches(msg.platform, chan.platform))
        {
            return false;
        }

        return nameView.compare(chan.channel->getName(), Qt::CaseInsensitive) ==
               0;
    };

    if (active && matches(*active))
    {
        return active->channel;
    }

    for (const auto &chan : mc->channels())
    {
        if (matches(chan))
        {
            return chan.channel;
        }
    }

    // This shouldn't happen, we should always find a channel.
    if (active)
    {
        return active->channel;
    }
    return this->underlyingChannel_;
}

std::pair<Channel *, MessageElementFlags> ChannelView::getMultiChannelInfo()
    const
{
    Channel *selectedChannel = this->underlyingChannel_.get();
    MessageElementFlags flags{};
    if (auto *mc = dynamic_cast<MultiChannel *>(selectedChannel))
    {
        const auto *active = mc->activeChannel();
        if (active)
        {
            selectedChannel = active->channel.get();
        }
        switch (mc->indicatorMode())
        {
            case MultiChannelIndicatorMode::None:
                break;
            case MultiChannelIndicatorMode::PlatformBadgeIfUnselected:
                flags.set(MessageElementFlag::PlatformBadgeIfUnselected);
                break;
            case MultiChannelIndicatorMode::PlatformBadgeAlways:
                flags.set(MessageElementFlag::PlatformBadgeAlways);
                break;
            case MultiChannelIndicatorMode::ChannelName:
                flags.set(MessageElementFlag::ChannelName);
                break;
        }
    }
    return {selectedChannel, flags};
}

bool ChannelView::showScrollbarHighlights() const
{
    return this->channel_->getType() != Channel::Type::TwitchMentions;
}

void ChannelView::refreshScrollbarHighlights()
{
    this->scrollBar_->clearHighlights();
    if (!this->showScrollbarHighlights())
    {
        this->scrollBar_->update();
        return;
    }

    this->messagesGuard_.guard();
    for (const auto &layout : this->messages_)
    {
        this->scrollBar_->addHighlight(scrollbarHighlightForMessage(
            layout != nullptr ? layout->getMessagePtr() : nullptr,
            this->nukePreviewMessageIds_));
    }

    this->scrollBar_->update();
}

void ChannelView::setChannel(const ChannelPtr &underlyingChannel)
{
    this->forgetHoveredLink();
    this->tooltipWidget_->hide();

    /// Clear connections from the last channel
    this->channelConnections_.clear();

    this->clearMessages();
    this->scrollBar_->clearHighlights();

    this->underlyingChannel_ = underlyingChannel;

    /// make copy of channel and expose
    this->channel_ = std::make_unique<Channel>(underlyingChannel->getName(),
                                               underlyingChannel->getType());

    if (underlyingChannel->getType() == Channel::Type::TwitchWhispers)
    {
        this->setMessageLayoutLimit(0);
        this->scrollBar_->setMessageLimit(0);
        this->channel_->setMessageLimit(0);
    }
    else
    {
        this->setMessageLayoutLimit(this->defaultMessageLimit_);
        this->scrollBar_->setMessageLimit(this->defaultMessageLimit_);
    }

    //
    // Proxy channel connections
    // Use a proxy channel to keep filtered messages past the time they are removed from their origin channel
    //

    this->channelConnections_.managedConnect(
        underlyingChannel->messageAppended,
        [this](MessagePtr &message,
               std::optional<MessageFlags> overridingFlags) {
            const bool include = this->shouldIncludeMessage(message);
#ifdef NOCTIS_PUBLIC_RELAY
            if (this->context_ == Context::None && !message->loginName.isEmpty() &&
                !message->flags.hasAny(MessageFlag::RecentMessage, MessageFlag::System) &&
                !message->id.isEmpty())
            {
                if (const auto *twitch = dynamic_cast<const TwitchChannel *>(
                        this->underlyingChannel_.get()))
                {
                    startupdiag::view(twitch->getName(), include ? startupdiag::View::Shown :
                        localchatmute::hides(*twitch, *message) ? startupdiag::View::Muted :
                                                                 startupdiag::View::Filtered);
                }
            }
#endif
            if (include)
            {
                if (this->context_ != Context::UserCard &&
                    this->channel_->lastDate_ != QDate::currentDate())
                {
                    // Day change message
                    this->channel_->lastDate_ = QDate::currentDate();
                    MessageBuilder divider(systemMessage,
                        QLocale().toString(QDate::currentDate(),
                                           QLocale::LongFormat),
                        QTime(0, 0));
                    divider->serverReceivedTime = this->channel_->lastDate_.startOfDay();
                    divider->channelNotice = Message::ChannelNotice::ChatDateDivider;
                    divider->flags.set(MessageFlag::DoNotLog,
                                       MessageFlag::DoNotTriggerNotification);
                    this->channel_->addMessage(divider.release(), MessageContext::Original);
                }
                this->channel_->addMessage(message, MessageContext::Repost,
                                           overridingFlags);
                this->messageAddedToChannel(message);
                this->maybeAutoTranslateMessage(message);
            }
        });

    this->channelConnections_.managedConnect(
        underlyingChannel->messagesAddedAtStart,
        [this](std::vector<MessagePtr> &messages) {
            std::vector<MessagePtr> filtered;
            std::copy_if(messages.begin(), messages.end(),
                         std::back_inserter(filtered), [this](const auto &msg) {
                             return this->shouldIncludeMessage(msg);
                         });

            if (!filtered.empty())
            {
                this->channel_->addMessagesAtStart(filtered);
            }
        });

    this->channelConnections_.managedConnect(
        underlyingChannel->messageReplaced,
        [this](auto index, const auto &prev, const auto &replacement) {
            if (this->shouldIncludeMessage(replacement))
            {
                this->channel_->replaceMessage(index, prev, replacement);
            }
        });

    this->channelConnections_.managedConnect(
        underlyingChannel->filledInMessages, [this](const auto &messages) {
            std::vector<MessagePtr> filtered;
            filtered.reserve(messages.size());
            std::copy_if(messages.begin(), messages.end(),
                         std::back_inserter(filtered), [this](const auto &msg) {
                             return this->shouldIncludeMessage(msg);
                         });
            this->channel_->fillInMissingMessages(filtered);
        });

    this->channelConnections_.managedConnect(underlyingChannel->messagesCleared,
                                             [this]() {
                                                 this->clearMessages();
                                             });

    // Copy over messages from the backing channel to the filtered one
    // and the ui.
    // A replay can rebuild an already read highlight as another Message.
    // Remember Twitch IDs across tab selections, scoped to this view binding.
    struct SeenAlerts {
        QSet<QString> ids;
        QQueue<QString> order;
        bool first(const QString &id)
        {
            if (id.isEmpty()) return true;
            if (this->ids.contains(id)) return false;
            if (this->order.size() == 512)
                this->ids.remove(this->order.dequeue());
            this->order.enqueue(id);
            this->ids.insert(id);
            return true;
        }
    };
    auto seen = std::make_shared<SeenAlerts>();
    // Busy rooms must not evict mention IDs from the existing replay guard.
    auto seenChat = std::make_shared<SeenAlerts>();
    auto snapshot = underlyingChannel->getMessageSnapshot();
    auto remaining = snapshot.size();

    for (const auto &msg : snapshot)
    {
        --remaining;
        if (!this->shouldIncludeMessage(msg))
        {
            continue;
        }

        auto messageLayout = std::make_shared<MessageLayout>(msg);

        if (this->lastMessageHasAlternateBackground_)
        {
            messageLayout->flags.set(MessageLayoutFlag::AlternateBackground);
        }
        this->lastMessageHasAlternateBackground_ =
            !this->lastMessageHasAlternateBackground_;

        if (underlyingChannel->shouldIgnoreHighlights())
        {
            messageLayout->flags.set(MessageLayoutFlag::IgnoreHighlights);
        }

        this->appendMessageLayout(std::move(messageLayout));

        if (msg->flags.hasAll(MessageFlag::Highlighted, MessageFlag::ShowInMentions))
            seen->first(msg->id);
        else if (remaining < 512 && underlyingChannel->getType() == Channel::Type::Twitch)
            seenChat->first(msg->id);
        this->channel_->addMessage(msg, MessageContext::Repost);

        if (this->showScrollbarHighlights())
        {
            this->scrollBar_->addHighlight(scrollbarHighlightForMessage(
                msg, this->nukePreviewMessageIds_));
        }
    }

    this->scrollBar_->setMaximum(static_cast<qreal>(this->messages_.size()));

    //
    // Standard channel connections
    //

    // on new message
    this->channelConnections_.managedConnect(
        this->channel_->messageAppended,
        [this, seen, seenChat](MessagePtr &message,
                     std::optional<MessageFlags> overridingFlags) {
            auto flags = overridingFlags.value_or(message->flags);
            const bool mention = flags.hasAll(MessageFlag::Highlighted, MessageFlag::ShowInMentions);
            if (this->channel_->getType() == Channel::Type::Twitch &&
                (mention || (!message->id.isEmpty() && !flags.has(MessageFlag::System))))
            {
                const auto &last = this->lastReadMessage_;
                const auto read = last ? last->getMessagePtr() : MessagePtr{};
                // Use Twitch time on both sides, never a local wall-clock cutoff.
                // Two distinct new messages may have the same millisecond.
                const bool beforeRead = read && !read->id.isEmpty() &&
                    read->channelName == message->channelName &&
                    !read->flags.has(MessageFlag::System) &&
                    read->serverReceivedTime.isValid() && message->serverReceivedTime.isValid() &&
                    (message->id == read->id ||
                     message->serverReceivedTime < read->serverReceivedTime);
                if (!(mention ? seen : seenChat)->first(message->id) || beforeRead)
                {
                    flags.set(MessageFlag::DoNotTriggerNotification);
                    overridingFlags = flags;
                }
            }
            this->messageAppended(message, overridingFlags);
        });

    this->channelConnections_.managedConnect(
        this->channel_->messagesAddedAtStart,
        [this](std::vector<MessagePtr> &messages) {
            this->messageAddedAtStart(messages);
        });

    // on message replaced
    this->channelConnections_.managedConnect(
        this->channel_->messageReplaced,
        [this](size_t index, const MessagePtr &prev,
               const MessagePtr &replacement) {
            this->messageReplaced(index, prev, replacement);
        });

    // on messages filled in
    this->channelConnections_.managedConnect(this->channel_->filledInMessages,
                                             [this](const auto &added) {
                                                 this->messagesUpdated(added);
                                             });

    this->updateID();

    // Installing a merged history is a snapshot replacement, not a stream
    // of new messages. Do not start a smooth scroll over the restored anchor.
    this->queueLayout(this->context_ == Context::UserCard);
    if (this->context_ == Context::UserCard)
    {
        // Reset the end after clearing the previous bounds. UserInfoPopup
        // restores an explicit reading position separately if scrolled up.
        this->scrollBar_->scrollToBottom(false);
    }
    else if (!this->isVisible() && !this->scrollBar_->isVisible())
    {
        this->scrollBar_->scrollToBottom();
    }
    this->queueUpdate();

    // Notifications
    auto *mc = dynamic_cast<MultiChannel *>(underlyingChannel.get());
    auto handleChan = [this](Channel *chan) {
        auto *twitchChannel = dynamic_cast<TwitchChannel *>(chan);
        if (twitchChannel != nullptr)
        {
            this->channelConnections_.managedConnect(
                twitchChannel->streamStatusChanged, [this]() {
                    this->liveStatusChanged.invoke();
                });
        }
        else if (auto *kickChannel = dynamic_cast<KickChannel *>(chan))
        {
            this->channelConnections_.managedConnect(
                kickChannel->liveStatusChanged, [this] {
                    this->liveStatusChanged.invoke();
                });
        }
        else if (auto *youtubeChannel = dynamic_cast<YouTubeChannel *>(chan))
        {
            this->channelConnections_.managedConnect(
                youtubeChannel->liveStatusChanged, [this] {
                    this->liveStatusChanged.invoke();
                });
        }
    };

    if (mc)
    {
        for (const auto &child : mc->channels())
        {
            handleChan(child.channel.get());
        }
        this->channelConnections_.managedConnect(
            mc->activeChannelChanged, [this] {
                this->liveStatusChanged.invoke();
            });
    }
    else
    {
        handleChan(underlyingChannel.get());
    }
}

void ChannelView::setFilters(const QList<QUuid> &ids)
{
    this->channelFilters_ = std::make_shared<FilterSet>(ids);

    this->updateID();
}

QList<QUuid> ChannelView::getFilterIds() const
{
    if (!this->channelFilters_)
    {
        return {};
    }

    return this->channelFilters_->filterIds();
}

FilterSetPtr ChannelView::getFilterSet() const
{
    return this->channelFilters_;
}

bool ChannelView::shouldIncludeMessage(const MessagePtr &m) const
{
    if (this->context_ == Context::None)
    {
        const auto *twitch = dynamic_cast<const TwitchChannel *>(this->underlyingChannel_.get());
        if (twitch && localchatmute::hides(*twitch, *m))
            return false;
    }

    if (!this->whisperPeer_.isEmpty() &&
        m->flags.has(MessageFlag::Whisper) &&
        m->whisperPeer != this->whisperPeer_)
    {
        return false;
    }
    if (this->channelFilters_)
    {
        if (getSettings()->excludeUserMessagesFromFilter &&
            getApp()->getAccounts()->twitch.getCurrent()->getUserName().compare(
                m->loginName, Qt::CaseInsensitive) == 0)
        {
            return true;
        }

        return this->channelFilters_->filter(m, this->underlyingChannel_);
    }

    return true;
}

void ChannelView::setWhisperPeer(const QString &peer)
{
    this->whisperPeer_ = peer;
}

ChannelPtr ChannelView::sourceChannel() const
{
    return this->sourceChannel_;
}

void ChannelView::setSourceChannel(ChannelPtr sourceChannel)
{
    this->sourceChannel_ = std::move(sourceChannel);
}

bool ChannelView::hasSourceChannel() const
{
    return this->sourceChannel_ != nullptr;
}

ChannelPtr ChannelView::effectiveSourceChannel() const
{
    ChannelPtr base = this->underlyingChannel_;
    if (this->sourceChannel_)
    {
        base = this->sourceChannel_;
    }
    auto *mc = dynamic_cast<MultiChannel *>(base.get());
    if (mc && mc->activeChannel())
    {
        base = mc->activeChannel()->channel;
    }
    return base;
}

void ChannelView::messageAppended(MessagePtr &message,
                                  std::optional<MessageFlags> overridingFlags)
{
    auto *messageFlags = &message->flags;
    if (overridingFlags)
    {
        messageFlags = &*overridingFlags;
    }

    auto messageRef = std::make_shared<MessageLayout>(message);

    if (this->lastMessageHasAlternateBackground_)
    {
        messageRef->flags.set(MessageLayoutFlag::AlternateBackground);
    }
    if (this->channel_->shouldIgnoreHighlights())
    {
        messageRef->flags.set(MessageLayoutFlag::IgnoreHighlights);
    }
    this->lastMessageHasAlternateBackground_ =
        !this->lastMessageHasAlternateBackground_;

    if (this->paused())
    {
        this->pauseScrollMaximumOffset_++;
    }
    else
    {
        this->scrollBar_->offsetMaximum(1);
    }

    if (this->appendMessageLayout(std::move(messageRef)))
    {
        if (this->paused())
        {
            this->pauseScrollMinimumOffset_++;
            this->pauseSelectionOffset_++;
        }
        else
        {
            this->scrollBar_->offsetMinimum(1);
            if (this->showingLatestMessages_ && !this->isVisible())
            {
                this->scrollBar_->scrollToBottom(false);
            }
            this->selection_.shiftMessageIndex(1);
            this->doubleClickSelection_.shiftMessageIndex(1);
        }
    }

    const bool silentRepeat = !getSettings()->shownSimilarTriggerHighlights &&
        (messageFlags->has(MessageFlag::Similar) || message->flags.has(MessageFlag::Similar));
    if (!silentRepeat && !messageFlags->hasAny(MessageFlag::DoNotTriggerNotification,
                              MessageFlag::RecentMessage) &&
        !message->flags.hasAny(MessageFlag::DoNotTriggerNotification,
                               MessageFlag::RecentMessage))
    {
        if ((messageFlags->has(MessageFlag::Highlighted) &&
             messageFlags->has(MessageFlag::ShowInMentions) &&
             !messageFlags->has(MessageFlag::Subscription) &&
             (getSettings()->highlightMentions ||
              this->channel_->getType() != Channel::Type::TwitchMentions)) ||
            (this->channel_->getType() == Channel::Type::TwitchAutomod &&
             getSettings()->enableAutomodHighlight))
        {
            this->tabHighlightRequested.invoke(
                {.state = HighlightState::Highlighted,
                 .color = message->highlightColor,
                 .message = message});
        }
        else if (!messageFlags->hasAny(MessageFlag::System, MessageFlag::ConnectedMessage,
                                       MessageFlag::DisconnectedMessage, MessageFlag::ModerationAction) &&
                 !message->flags.hasAny(MessageFlag::System, MessageFlag::ConnectedMessage,
                                        MessageFlag::DisconnectedMessage, MessageFlag::ModerationAction) &&
                 (!message->userID.isEmpty() || !message->loginName.isEmpty()) &&
                 (message->platform != MessagePlatform::AnyOrTwitch ||
                  (message->userID.isEmpty()
                       ? message->loginName.compare(getApp()->getAccounts()->twitch.getCurrent()->getUserName(),
                                                    Qt::CaseInsensitive) != 0
                       : !TwitchChannel::isOwnAccountId(message->userID))))
        {
            this->tabHighlightRequested.invoke(
                {.state = HighlightState::NewMessage, .message = message});
        }
    }

    if (this->showScrollbarHighlights())
    {
        this->scrollBar_->addHighlight(scrollbarHighlightForMessage(
            message, this->nukePreviewMessageIds_));
    }

    this->queueLayout();
}

void ChannelView::messageAddedAtStart(std::vector<MessagePtr> &messages)
{
    std::vector<MessageLayoutPtr> messageRefs;
    messageRefs.resize(messages.size());

    /// Create message layouts
    for (size_t i = 0; i < messages.size(); i++)
    {
        auto message = messages.at(i);
        auto layout = std::make_shared<MessageLayout>(message);

        // alternate color
        if (!this->lastMessageHasAlternateBackgroundReverse_)
        {
            layout->flags.set(MessageLayoutFlag::AlternateBackground);
        }
        this->lastMessageHasAlternateBackgroundReverse_ =
            !this->lastMessageHasAlternateBackgroundReverse_;

        messageRefs.at(i) = std::move(layout);
    }

    /// Add the messages at the start
    this->messagesGuard_.guard();
    this->reserveMessageLayouts(messageRefs.size());
    const auto addedMessages = std::min(messageRefs.size(),
        this->messages_.capacity() - this->messages_.size());
    for (size_t i = 0; i < addedMessages; ++i)
    {
        this->messages_.push_front(std::move(messageRefs[messageRefs.size() - 1 - i]));
    }
    if (addedMessages != 0)
    {
        if (this->paused())
        {
            this->pauseAddedAtStart_ += addedMessages;
        }
        else
        {
            this->shiftForMessagesAtStart(addedMessages);
        }
    }

    if (this->showScrollbarHighlights())
    {
        std::vector<ScrollbarHighlight> highlights;
        highlights.reserve(messages.size());
        for (const auto &message : messages)
        {
            highlights.push_back(scrollbarHighlightForMessage(
                message, this->nukePreviewMessageIds_));
        }

        this->scrollBar_->addHighlightsAtStart(highlights);
    }

    this->queueLayout();
}

void ChannelView::messageReplaced(size_t hint, const MessagePtr &prev,
                                  const MessagePtr &replacement)
{
    this->messagesGuard_.guard();
    auto index = hint;
    if (index >= this->messages_.size() ||
        this->messages_[index]->getMessagePtr() != prev)
    {
        const auto found = std::ranges::find_if(
            this->messages_, [&prev](const auto &layout) {
                return layout->getMessagePtr() == prev;
            });
        if (found == this->messages_.end())
        {
            return;
        }
        index = size_t(found - this->messages_.begin());
    }
    const auto &oldItem = this->messages_[index];

    auto newItem = std::make_shared<MessageLayout>(replacement);

    if (oldItem->flags.has(MessageLayoutFlag::AlternateBackground))
    {
        newItem->flags.set(MessageLayoutFlag::AlternateBackground);
    }

    this->scrollBar_->replaceHighlight(
        index, scrollbarHighlightForMessage(replacement,
                                            this->nukePreviewMessageIds_));

    this->messages_[index] = std::move(newItem);
    if (this->context_ == Context::UserCard)
    {
        // A decoration response can fill a whole page at once.
        if (!this->property("_noctisUsercardRowsQueued").toBool())
        {
            this->setProperty("_noctisUsercardRowsQueued", true);
            QTimer::singleShot(0, this, [this] {
                this->setProperty("_noctisUsercardRowsQueued", false);
                this->queueLayout();
                this->update();
            });
        }
        return;
    }
    this->queueLayout();
}

void ChannelView::shiftForMessagesAtStart(size_t count)
{
    // the maximum first: an offset before it is clamped at the old bottom
    const bool atBottom = this->scrollBar_->isAtBottom();
    this->scrollBar_->offsetMaximum(qreal(count));
    if (atBottom)
    {
        this->scrollBar_->scrollToBottom();
    }
    else
    {
        this->scrollBar_->offset(qreal(count));
    }
}

void ChannelView::messagesUpdated(const std::vector<MessagePtr> &added)
{
    if (this->paused())
    {
        this->pauseMessagesUpdated_ = true;
        return;
    }
    this->messagesGuard_.guard();

    const bool highlights = this->showScrollbarHighlights();
    const bool ignoreHighlights = this->channel_->shouldIgnoreHighlights();
    const auto makeLayout = [&](const MessagePtr &msg, bool alternate) {
        auto layout = std::make_shared<MessageLayout>(msg);
        layout->flags.set(MessageLayoutFlag::AlternateBackground, alternate);
        layout->flags.set(MessageLayoutFlag::IgnoreHighlights, ignoreHighlights);
        return layout;
    };

    // Appending a history page is not a live notification. Only build its
    // new layouts; prior rows and the user's reading position remain intact.
    if (!added.empty() && !this->messages_.empty())
    {
        const auto tail = this->channel_->getMessageSnapshot(added.size() + 1);
        if (tail.size() == added.size() + 1 &&
            tail.front() == this->messages_.back()->getMessagePtr() &&
            std::equal(added.begin(), added.end(), tail.begin() + 1))
        {
            size_t evicted = 0;
            for (const auto &msg : added)
            {
                evicted += this->appendMessageLayout(makeLayout(
                    msg, this->lastMessageHasAlternateBackground_));
                this->lastMessageHasAlternateBackground_ =
                    !this->lastMessageHasAlternateBackground_;
                if (highlights)
                {
                    this->scrollBar_->addHighlight(scrollbarHighlightForMessage(
                        msg, this->nukePreviewMessageIds_));
                }
            }
            this->scrollBar_->offsetMaximum(qreal(added.size()));
            if (evicted)
            {
                this->scrollBar_->offsetMinimum(qreal(evicted));
                this->selection_.shiftMessageIndex(evicted);
                this->doubleClickSelection_.shiftMessageIndex(evicted);
            }
            this->queueLayout();
            return;
        }
    }

    auto snapshot = this->messageLimit_ == 0
                        ? this->channel_->getMessageSnapshot()
                        : this->channel_->getMessageSnapshot(this->messageLimit_);
    const auto previousSize = this->messages_.size();
    if (snapshot.size() > previousSize)
    {
        this->reserveMessageLayouts(snapshot.size() - previousSize);
    }
    const auto atBottom = this->scrollBar_->isAtBottom();
    const qreal reading = this->scrollBar_->getRelativeCurrentValue();
    const auto remap = [&](size_t oldIndex) -> std::optional<size_t> {
        if (oldIndex >= previousSize)
        {
            return {};
        }
        const auto found = std::ranges::find(snapshot, this->messages_[oldIndex]->getMessagePtr());
        if (found == snapshot.end())
        {
            return {};
        }
        return size_t(found - snapshot.begin());
    };
    const auto top = atBottom ? std::optional<size_t>{}
                              : remap(size_t(std::max<qreal>(0, reading)));
    const auto keepSelection = [&](Selection &selection) {
        if (!selection.isEmpty())
        {
            const auto start = remap(selection.start.messageIndex);
            const auto end = remap(selection.end.messageIndex);
            if (start && end)
            {
                selection = Selection({*start, selection.start.charIndex},
                                      {*end, selection.end.charIndex});
            }
            else
            {
                selection = {};
            }
        }
    };
    keepSelection(this->selection_);
    keepSelection(this->doubleClickSelection_);

    // A merge only inserts rows and trims the oldest ones. Walk backwards
    // so the retained layouts, including their measured text and emote
    // geometry, can be moved into the new order without a full layout pass.
    MessageLayoutBuffer ordered(this->messages_.capacity());
    std::vector<Scrollbar::InsertedMark> inserted;
    if (highlights)
    {
        inserted.reserve(added.size());
    }
    auto old = previousSize;
    for (size_t i = snapshot.size(); i > 0; --i)
    {
        const auto &msg = snapshot[i - 1];
        const bool alternate = (i - 1) % 2 != 0;
        if (old && this->messages_[old - 1]->getMessagePtr() == msg)
        {
            auto layout = std::move(this->messages_[--old]);
            if (layout->flags.has(MessageLayoutFlag::AlternateBackground) != alternate)
            {
                layout->flags.set(MessageLayoutFlag::AlternateBackground, alternate);
                layout->invalidateBuffer();
            }
            ordered.push_front(std::move(layout));
        }
        else
        {
            ordered.push_front(makeLayout(msg, alternate));
            if (highlights)
            {
                inserted.push_back(
                    {i - 1, scrollbarHighlightForMessage(
                                msg, this->nukePreviewMessageIds_)});
            }
        }
    }
    this->messages_.swap(ordered);
    this->lastMessageHasAlternateBackground_ = snapshot.size() % 2 != 0;
    this->lastMessageHasAlternateBackgroundReverse_ = true;
    if (!highlights || !this->scrollBar_->mergeHighlights(
                           previousSize, snapshot.size(), inserted))
    {
        this->refreshScrollbarHighlights();
    }
    this->scrollBar_->resetBounds();
    this->scrollBar_->setMaximum(qreal(snapshot.size()));
    if (atBottom)
    {
        this->scrollBar_->scrollToBottom();
    }
    else
    {
        this->scrollBar_->setDesiredValue(top ? qreal(*top) + std::fmod(reading, 1.) : 0.);
    }
    this->queueLayout();
}

void ChannelView::updateLastReadMessage()
{
    this->messagesGuard_.guard();
    if (!this->messages_.empty())
    {
        this->lastReadMessage_ = this->messages_.back();
    }

    this->update();
}

void ChannelView::resizeEvent(QResizeEvent * /*event*/)
{
    this->updateScrollWidgetGeometries();

    this->scrollBar_->raise();

    this->queueLayout(/*disableAnimation=*/true);

    this->update();
}

void ChannelView::setSelection(const Selection &newSelection)
{
    if (this->selection_ != newSelection)
    {
        this->selection_ = newSelection;
        this->selectionChanged.invoke();
        this->update();
    }
}

void ChannelView::setSelection(const SelectionItem &start,
                               const SelectionItem &end)
{
    this->setSelection({start, end});
}

MessageElementFlags ChannelView::getFlags() const
{
    auto *app = getApp();

    if (this->overrideFlags_)
    {
        return *this->overrideFlags_;
    }

    MessageElementFlags flags = app->getWindows()->getWordFlags();

    auto *split = this->findParentSplit();

    if (split != nullptr)
    {
        if (split->getModerationMode())
        {
            flags.set(MessageElementFlag::ModeratorTools);
        }
        if (getSettings()->enableRepeatedMessageDetector &&
            (!getSettings()->repeatedMessagesShowOnlyModerationMode ||
             split->getModerationMode()))
        {
            flags.set(MessageElementFlag::RepeatedMessageCounter);
        }
        if (this->underlyingChannel_ ==
                getApp()->getTwitch()->getMentionsChannel() ||
            this->underlyingChannel_ ==
                getApp()->getTwitch()->getLiveChannel() ||
            this->underlyingChannel_ ==
                getApp()->getTwitch()->getAutomodChannel())
        {
            flags.set(MessageElementFlag::ChannelName);
            flags.unset(MessageElementFlag::ChannelPointReward);
        }
    }

    if (this->context_ == Context::UserCard &&
        getSettings()->enableRepeatedMessageDetector &&
        getSettings()->repeatedMessagesShowInUsercards)
    {
        flags.set(MessageElementFlag::RepeatedMessageCounter);
    }

    if (this->sourceChannel_ == getApp()->getTwitch()->getMentionsChannel() ||
        this->sourceChannel_ == getApp()->getTwitch()->getAutomodChannel())
    {
        flags.set(MessageElementFlag::ChannelName);
    }

    if (this->context_ == Context::ReplyThread ||
        getSettings()->hideReplyContext)
    {
        // Don't show inline replies within the ReplyThreadPopup
        // or if they're hidden
        flags.unset(MessageElementFlag::RepliedMessage);
    }

    if (!this->canReplyToMessages())
    {
        flags.unset(MessageElementFlag::ReplyButton);
    }

    return flags;
}

bool ChannelView::scrollToMessage(const MessagePtr &message, qreal topSpace)
{
    if (!this->mayContainMessage(message))
    {
        return false;
    }

    auto &messagesSnapshot = this->getMessagesSnapshot();
    if (messagesSnapshot.size() == 0)
    {
        return false;
    }

    // TODO: Figure out if we can somehow binary-search here.
    //       Currently, a message only sometimes stores a QDateTime,
    //       but always a QTime (inaccurate on midnight).
    //
    // We're searching from the bottom since it's more likely for a user
    // wanting to go to a message that recently scrolled out of view.
    size_t messageIdx = messagesSnapshot.size() - 1;
    for (; messageIdx < SIZE_MAX; messageIdx--)
    {
        if (messagesSnapshot[messageIdx]->getMessagePtr() == message)
        {
            break;
        }
    }

    if (messageIdx == SIZE_MAX)
    {
        return false;
    }

    this->scrollToMessageLayout(messagesSnapshot[messageIdx].get(), messageIdx,
                                topSpace);
    if (this->split_)
    {
        getApp()->getWindows()->select(this->split_);
    }
    return true;
}

bool ChannelView::scrollToMessageId(const QString &messageId)
{
    auto &messagesSnapshot = this->getMessagesSnapshot();
    if (messagesSnapshot.size() == 0)
    {
        return false;
    }

    // We're searching from the bottom since it's more likely for a user
    // wanting to go to a message that recently scrolled out of view.
    size_t messageIdx = messagesSnapshot.size() - 1;
    for (; messageIdx < SIZE_MAX; messageIdx--)
    {
        if (messagesSnapshot[messageIdx]->getMessagePtr()->id == messageId)
        {
            break;
        }
    }

    if (messageIdx == SIZE_MAX)
    {
        return false;
    }

    this->scrollToMessageLayout(messagesSnapshot[messageIdx].get(), messageIdx);
    if (this->split_)
    {
        getApp()->getWindows()->select(this->split_);
    }
    return true;
}

void ChannelView::setNukePreviewMessageIds(QSet<QString> messageIds)
{
    if (this->nukePreviewMessageIds_ == messageIds)
    {
        return;
    }

    this->nukePreviewMessageIds_ = std::move(messageIds);
    this->refreshScrollbarHighlights();
    this->queueUpdate();
}

void ChannelView::clearNukePreview()
{
    if (this->nukePreviewMessageIds_.isEmpty())
    {
        return;
    }

    this->nukePreviewMessageIds_.clear();
    this->refreshScrollbarHighlights();
    this->queueUpdate();
}

void ChannelView::scrollToMessageLayout(MessageLayout *layout,
                                        size_t messageIdx, qreal topSpace)
{
    this->highlightedMessage_ = layout;
    this->highlightAnimation_.setCurrentTime(0);
    this->highlightAnimation_.start(QAbstractAnimation::KeepWhenStopped);

    if (this->showScrollBar_)
    {
        // The scroll value is the top message's index plus the scrolled-off
        // part of it, so step back over whole messages to leave topSpace.
        qreal value = qreal(messageIdx);
        auto &snapshot = this->getMessagesSnapshot();
        for (size_t i = messageIdx;
             topSpace > 0 && i > 0 && i <= snapshot.size(); --i)
        {
            auto height = qreal(snapshot[i - 1]->getHeight());
            if (height <= 0)
            {
                height = 20 * this->scale();
            }
            if (height >= topSpace)
            {
                value = qreal(i - 1) + (1 - topSpace / height);
                break;
            }
            topSpace -= height;
            value = qreal(i - 1);
        }
        this->getScrollBar().setDesiredValue(this->scrollBar_->getMinimum() +
                                             value);
    }
}

void ChannelView::paintEvent(QPaintEvent *event)
{
    //    BenchmarkGuard benchmark("paint");

    QPainter painter(this);

    if (!this->transparentBackground_)
    {
        painter.fillRect(this->rect(), this->messageColors_.channelBackground);
    }

    // Clip painting strictly to the widget's bounds to hide wrapped text when collapsed
    painter.setClipRect(this->rect());

    // draw messages
    this->drawMessages(painter, event->region());

    // In a short chat the scrollbar is hidden, but its marks are still useful.
    if (this->context_ == Context::None && this->scrollBar_->isHidden() &&
        event->region().intersects(this->scrollBar_->geometry()))
    {
        this->scrollBar_->paintHighlights(painter, this->scrollBar_->geometry(), true);
    }

    // draw paused sign
    if (this->paused())
    {
        auto baseSize = 20;
        auto scale = this->scale();
        auto indicatorSize = baseSize * scale;
        auto color = QColor(180, 180, 180, 255);
        auto brush = QBrush(color);

        const auto pausedY = indicatorSize / 4;
        const auto pausedX = 5 * scale;

        QFont font = getApp()->getFonts()->getFont(FontStyle::ChatMedium, scale);
        font.setPixelSize(indicatorSize);
        painter.setFont(font);

        const QString text = uiText("Paused");
        const QFontMetrics metrics(font);
        const auto textWidth = metrics.horizontalAdvance(text);
        const auto textX = pausedX * 3 + 10 * scale;

        painter.fillRect(QRectF(0, 0, pausedX + textX + textWidth,
                                indicatorSize / 2 + indicatorSize),
                         QBrush(QColor(0, 0, 0, 200), Qt::SolidPattern));

        painter.fillRect(
            QRectF(pausedX, pausedY, indicatorSize / 4, indicatorSize), brush);
        painter.fillRect(
            QRectF(pausedX * 3, pausedY, indicatorSize / 4, indicatorSize),
            brush);

        painter.setPen(color);
        painter.drawText(QRectF(textX, pausedY, textWidth, indicatorSize),
                         Qt::AlignLeft | Qt::AlignVCenter, text);
    }
}

// if overlays is false then it draws the message, if true then it draws things
// such as the grey overlay when a message is disabled
void ChannelView::drawMessages(QPainter &painter, const QRegion &area)
{
    auto &messagesSnapshot = this->getMessagesSnapshot();

    const auto start = size_t(this->scrollBar_->getRelativeCurrentValue());

    if (start >= messagesSnapshot.size())
    {
        this->animations_ = {};
        return;
    }

    size_t pastLast = start;

    auto messagePreferences = this->messagePreferences_;
    if (this->overrideSeparateMessages_.has_value())
    {
        messagePreferences.separateMessages = *this->overrideSeparateMessages_;
    }

    bool tintByPlatform = false;
    if (auto *mc = dynamic_cast<MultiChannel *>(this->underlyingChannel_.get()))
    {
        tintByPlatform = mc->tintByPlatform();
    }

    MessagePaintContext ctx = {
        .painter = painter,
        .selection = this->selection_,
        .colorProvider = ColorProvider::instance(),
        .messageColors = this->messageColors_,
        .preferences = messagePreferences,

        .canvasWidth = this->width(),
        .isWindowFocused = this->window() == QApplication::activeWindow(),
        .isMentions = this->underlyingChannel_ ==
                      getApp()->getTwitch()->getMentionsChannel(),

        .y = this->verticalOffset_ -
             static_cast<int>(std::round(
                 messagesSnapshot[start]->getHeight() *
                 (fmod(this->scrollBar_->getRelativeCurrentValue(), 1)))),
        .messageIndex = start,
        .isLastReadMessage = false,
        .isCollapsed = this->collapseMessages_,
        .tintByPlatform = tintByPlatform,
    };
    bool showLastMessageIndicator = getSettings()->showLastMessageIndicator;

    this->animations_.beginPaint(area, this->rect());

    for (; ctx.messageIndex < messagesSnapshot.size(); ++ctx.messageIndex)
    {
        MessageLayout *layout = messagesSnapshot[ctx.messageIndex].get();

        if (showLastMessageIndicator)
        {
            ctx.isLastReadMessage = this->lastReadMessage_.get() == layout;
        }
        else
        {
            ctx.isLastReadMessage = false;
        }

        const QRect messageRect{0, ctx.y, layout->getWidth(),
                                layout->getHeight()};
        if (area.intersects(messageRect))
        {
            layout->paint(ctx, &this->animations_);
            const auto &message = layout->getMessagePtr();
            if (message != nullptr &&
                this->nukePreviewMessageIds_.contains(message->id))
            {
                const QRect previewRect{
                    0,
                    ctx.y,
                    layout->getWidth(),
                    layout->getHeight(),
                };
                painter.fillRect(previewRect, QColor(255, 70, 70, 38));
                painter.fillRect(
                    QRect{0, ctx.y, std::max(2, int(3 * this->scale())),
                          layout->getHeight()},
                    QColor(255, 70, 70, 145));
            }

            if (this->highlightedMessage_ == layout)
            {
                painter.fillRect(
                    QRect{
                        0,
                        ctx.y,
                        layout->getWidth(),
                        layout->getHeight(),
                    },
                    this->highlightAnimation_.currentValue().value<QColor>());
                if (this->highlightAnimation_.state() ==
                    QVariantAnimation::Stopped)
                {
                    this->highlightedMessage_ = nullptr;
                }
            }
        }

        ctx.y += layout->getHeight();

        pastLast = ctx.messageIndex + 1;
        if (ctx.y > this->height())
        {
            break;
        }
    }

#ifdef FOURTF
    if (!QRegion(this->rect()).subtracted(area).isEmpty())
    {
        // shows the updated area on partial repaints
        painter.setPen(Qt::red);
        const auto bounds = area.boundingRect();
        painter.drawRect(bounds.x(), bounds.y(), bounds.width() - 1,
                         bounds.height() - 1);
    }
#endif

    // A frame change usually touches the same visible messages. Do not
    // delete and allocate a set node per line on each animation tick.
    const auto first = messagesSnapshot.begin() + start;
    const auto last = messagesSnapshot.begin() + pastLast;
    if (this->messagesOnScreen_.size() == pastLast - start &&
        std::all_of(first, last, [this](const auto &layout) {
            return this->messagesOnScreen_.contains(layout);
        }))
    {
        return;
    }

    for (auto it = first; it != last; ++it)
    {
        this->messagesOnScreen_.erase(*it);
    }
    for (const auto &item : this->messagesOnScreen_)
    {
        item->deleteBuffer();
    }
    this->messagesOnScreen_.clear();
    this->messagesOnScreen_.insert(first, last);
}

void ChannelView::wheelEvent(QWheelEvent *event)
{
    if (this->hoveredLinkInfo_ || this->tooltipWidget_->isVisible())
    {
        this->forgetHoveredLink();
        this->tooltipWidget_->hide();
    }

    if (event->angleDelta().y() == 0)
    {
        // Ignore any scrolls where no vertical scrolling has taken place
        return;
    }

    if (event->modifiers().testFlag(Qt::ControlModifier))
    {
        // Ignore any scrolls where ctrl is held down - it is used for zoom
        event->ignore();
        return;
    }

    if (this->scrollBar_->isVisible())
    {
        float mouseMultiplier = getSettings()->mouseScrollMultiplier;

        // This ensures snapshot won't be indexed out of bounds when scrolling really fast
        qreal desired = std::max<qreal>(0, this->scrollBar_->getDesiredValue());
        qreal delta = event->angleDelta().y() * qreal(1.5) * mouseMultiplier;

        auto &snapshot = this->getMessagesSnapshot();
        int snapshotLength = int(snapshot.size());
        int i = std::min<int>(int(desired - this->scrollBar_->getMinimum()),
                              snapshotLength - 1);

        auto flags = this->getFlags();
        auto [selectedChannel, mcFlags] = this->getMultiChannelInfo();
        flags = flags | mcFlags;

        if (delta > 0)
        {
            qreal scrollFactor = fmod(desired, 1);
            qreal currentScrollLeft = std::max<qreal>(
                0.01, int(scrollFactor * snapshot[i]->getHeight()));

            for (; i >= 0; i--)
            {
                if (delta < currentScrollLeft)
                {
                    desired -= scrollFactor * (delta / currentScrollLeft);
                    break;
                }
                else
                {
                    delta -= currentScrollLeft;
                    desired -= scrollFactor;
                }

                if (i == 0)
                {
                    desired = 0;
                }
                else
                {
                    snapshot[i - 1]->layout(
                        {
                            .messageColors = this->messageColors_,
                            .flags = flags,
                            .width = this->getLayoutWidth(),
                            .scale = this->scale(),
                            .imageScale = this->overrideImageScale_.value_or(
                                this->scale() *
                                static_cast<float>(this->devicePixelRatio())),
                            .emoteScale = this->overrideEmoteScale_.value_or(
                                this->scale()),
                            .badgeScale = this->overrideBadgeScale_.value_or(
                                this->scale()),
                            .centerBadges = this->centerBadges_,
                            .selectedChannel = selectedChannel,
                            .message = *snapshot[i - 1]->getMessage(),
                        },
                        false);
                    scrollFactor = 1;
                    currentScrollLeft = snapshot[i - 1]->getHeight();
                }
            }
        }
        else
        {
            delta = -delta;
            qreal scrollFactor = 1 - fmod(desired, 1);
            qreal currentScrollLeft = std::max<qreal>(
                0.01, int(scrollFactor * snapshot[i]->getHeight()));

            for (; i < snapshotLength; i++)
            {
                if (delta < currentScrollLeft)
                {
                    desired +=
                        scrollFactor * (qreal(delta) / currentScrollLeft);
                    break;
                }
                else
                {
                    delta -= currentScrollLeft;
                    desired += scrollFactor;
                }

                if (i == snapshotLength - 1)
                {
                    desired = snapshot.size();
                }
                else
                {
                    snapshot[i + 1]->layout(
                        {
                            .messageColors = this->messageColors_,
                            .flags = flags,
                            .width = this->getLayoutWidth(),
                            .scale = this->scale(),
                            .imageScale = this->overrideImageScale_.value_or(
                                this->scale() *
                                static_cast<float>(this->devicePixelRatio())),
                            .emoteScale = this->overrideEmoteScale_.value_or(
                                this->scale()),
                            .badgeScale = this->overrideBadgeScale_.value_or(
                                this->scale()),
                            .centerBadges = this->centerBadges_,
                            .selectedChannel = selectedChannel,
                            .message = *snapshot[i + 1]->getMessage(),
                        },
                        false);

                    scrollFactor = 1;
                    currentScrollLeft = snapshot[i + 1]->getHeight();
                }
            }
        }

        this->scrollBar_->setDesiredValue(desired, true);
    }
}

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
void ChannelView::enterEvent(QEnterEvent * /*event*/)
#else
void ChannelView::enterEvent(QEvent * /*event*/)
#endif
{
}

void ChannelView::leaveEvent(QEvent * /*event*/)
{
    this->forgetHoveredLink();
    this->tooltipWidget_->hide();

    this->unpause(PauseReason::Mouse);
}

bool ChannelView::event(QEvent *event)
{
    if (event->type() == QEvent::Gesture)
    {
        if (const auto *gestureEvent = dynamic_cast<QGestureEvent *>(event))
        {
            return this->gestureEvent(gestureEvent);
        }
    }

    return BaseWidget::event(event);
}

bool ChannelView::gestureEvent(const QGestureEvent *event)
{
    if (QGesture *pan = event->gesture(Qt::PanGesture))
    {
        if (const auto *gesture = dynamic_cast<QPanGesture *>(pan))
        {
            switch (gesture->state())
            {
                case Qt::GestureStarted: {
                    this->isPanning_ = true;
                    // Remove any selections and hide tooltip while panning
                    this->clearSelection();
                    this->tooltipWidget_->hide();
                    if (this->isScrolling_)
                    {
                        this->disableScrolling();
                    }
                }
                break;

                case Qt::GestureUpdated: {
                    if (this->scrollBar_->isVisible())
                    {
                        this->scrollBar_->offset(-gesture->delta().y() * 0.1);
                    }
                }
                break;

                case Qt::GestureFinished:
                case Qt::GestureCanceled:
                default: {
                    this->clearSelection();
                    this->isPanning_ = false;
                }
                break;
            }

            return true;
        }
    }

    return false;
}

void ChannelView::mouseMoveEvent(QMouseEvent *event)
{
    if (this->isPanning_)
    {
        // Don't do any text selection, hovering, etc while panning
        return;
    }

    /// Pause on hover
    if (float pauseTime = getSettings()->pauseOnHoverDuration;
        pauseTime > 0.001F)
    {
        this->pause(PauseReason::Mouse,
                    static_cast<uint32_t>(pauseTime * 1000.F));
    }
    else if (pauseTime < -0.5F)
    {
        this->pause(PauseReason::Mouse);
    }

    std::shared_ptr<MessageLayout> layout;
    QPointF relativePos;
    int messageIndex;

    // no message under cursor
    if (!this->tryGetMessageAt(event->pos(), layout, relativePos, messageIndex))
    {
        this->setCursor(Qt::ArrowCursor);
        this->forgetHoveredLink();
        this->tooltipWidget_->hide();
        return;
    }

    if (this->isScrolling_)
    {
        this->currentMousePosition_ = event->globalPosition();
    }

    // check for word underneath cursor
    const MessageLayoutElement *hoverLayoutElement =
        layout->getElementAt(relativePos);

    // selecting single characters
    if (this->isLeftMouseDown_)
    {
        auto index = layout->getSelectionIndex(relativePos);
        this->setSelection(this->selection_.start,
                           SelectionItem(messageIndex, index));
    }

    // selecting whole words
    if (this->isDoubleClick_ && hoverLayoutElement)
    {
        auto [wordStart, wordEnd] =
            layout->getWordBounds(hoverLayoutElement, relativePos);
        auto hoveredWord = Selection{SelectionItem(messageIndex, wordStart),
                                     SelectionItem(messageIndex, wordEnd)};
        // combined selection spanning from initially selected word to hoveredWord
        auto selectUnion = this->doubleClickSelection_ | hoveredWord;

        this->setSelection(selectUnion);
    }

    // message under cursor is collapsed
    if (layout->flags.has(MessageLayoutFlag::Collapsed))
    {
        this->forgetHoveredLink();
        this->setCursor(Qt::PointingHandCursor);
        this->tooltipWidget_->hide();
        return;
    }

    if (hoverLayoutElement == nullptr)
    {
        this->setCursor(Qt::ArrowCursor);
        this->forgetHoveredLink();
        this->tooltipWidget_->hide();
        return;
    }

    if (hoverLayoutElement->getLink().type == Link::DeleteUploadedImage)
    {
        this->forgetHoveredLink();
        this->setCursor(Qt::PointingHandCursor);
        this->tooltipWidget_->setOne({.image = nullptr, .text = uiText("Delete uploaded picture")});
        this->tooltipWidget_->setWordWrap(false);
        this->tooltipWidget_->showNearCursor(event->globalPosition().toPoint());
        return;
    }
    if (hoverLayoutElement->getLink().type == Link::BanHistory)
    {
        this->forgetHoveredLink();
        this->setCursor(Qt::PointingHandCursor);
        this->tooltipWidget_->hide();
        const auto region = hoverLayoutElement->getRect().translated(event->position() - relativePos);
        noctistooltip::showText(event->globalPosition().toPoint(), uiText("View ban history"),
                               this, region.toAlignedRect());
        return;
    }
    if (hoverLayoutElement->getLink().type == Link::UserAction)
    {
        this->forgetHoveredLink();
        this->setCursor(Qt::PointingHandCursor);
        this->tooltipWidget_->hide();
        noctistooltip::hideText();
        return;
    }
    auto *element = &hoverLayoutElement->getCreator();
    bool isLinkValid = hoverLayoutElement->getLink().isValid();
    if (element->getFlags().has(MessageElementFlag::Timestamp))
    {
        this->forgetHoveredLink();
        this->tooltipWidget_->hide();
        this->setCursor(isLinkValid ? Qt::PointingHandCursor : Qt::ArrowCursor);
        auto tooltip = element->getTooltip();
        const auto &message = *layout->getMessage();
        if (message.platform == MessagePlatform::AnyOrTwitch &&
            !message.flags.has(MessageFlag::Whisper) &&
            !message.channelName.isEmpty())
        {
            auto channel = this->inferChannel(message);
            if (!channel || channel->getName().compare(message.channelName,
                                                       Qt::CaseInsensitive) != 0)
                channel = getApp()->getTwitch()->getChannelOrEmpty(message.channelName);
            if (const auto *twitch = dynamic_cast<TwitchChannel *>(channel.get()))
            {
                const auto status = twitch->accessStreamStatus();
                if (status->live)
                {
                    const auto timing = formatStreamTimestamp(
                        status->startedAt, message.serverReceivedTime);
                    if (!timing.isEmpty())
                    {
                        if (!tooltip.isEmpty())
                            tooltip += u'\n';
                        tooltip += tr("Тайминг стрима: %1").arg(timing);
                    }
                }
            }
        }
        if (!tooltip.isEmpty())
        {
            const auto region = hoverLayoutElement->getRect().translated(
                event->position() - relativePos);
            noctistooltip::showText(event->globalPosition().toPoint(), tooltip,
                                   this, region.toAlignedRect());
        }
        else
            noctistooltip::hideText();
        return;
    }
    if (dynamic_cast<const LinkElement *>(element) == nullptr)
    {
        this->forgetHoveredLink();
    }
    if (const auto *quote = dynamic_cast<const SingleLineTextElement *>(element);
        quote && quote->getFlags().has(MessageElementFlag::RepliedMessage))
    {
        this->tooltipWidget_->hide();
        this->setCursor(isLinkValid ? Qt::PointingHandCursor : Qt::ArrowCursor);
        if (hoverLayoutElement->isElidedText() &&
            (!isLinkValid || getSettings()->linkInfoTooltip))
        {
            const auto region = hoverLayoutElement->getRect().translated(
                event->position() - relativePos);
            noctistooltip::showText(event->globalPosition().toPoint(),
                                   quote->words().join(' '), this,
                                   region.toAlignedRect());
        }
        else
        {
            noctistooltip::hideText();
        }
        return;
    }
    if (dynamic_cast<const RaidOriginElement *>(element))
    {
        this->setCursor(Qt::ArrowCursor);
        this->tooltipWidget_->hide();
        const auto region = hoverLayoutElement->getRect().translated(event->position() - relativePos);
        noctistooltip::showText(event->globalPosition().toPoint(),
                               element->getTooltip(), this, region.toAlignedRect());
        return;
    }
    if (const auto *picture = dynamic_cast<const ImagePreviewLayoutElement *>(hoverLayoutElement))
    {
        this->setCursor(Qt::PointingHandCursor);
        const auto &image = picture->image();
        const auto dpr = this->devicePixelRatioF();
        const auto maxDips = QSize(640, 420).boundedTo(this->screen()->availableSize() * 0.8);
        const auto sourcePixels = image->size().toSize();
        auto pixels = sourcePixels;
        if (pixels.width() > maxDips.width() * dpr || pixels.height() > maxDips.height() * dpr)
        {
            pixels.scale(maxDips * dpr, Qt::KeepAspectRatio);
        }
        const auto *mode = getApp()->getStreamerMode();
        const auto &url = picture->getLink().value;
        if (!getSettings()->linkInfoTooltip || !getSettings()->showImagePreviews ||
            (getSettings()->streamerModeHideLinkThumbnails && mode && mode->isEnabled()) ||
            imagepreview::wasDeleted(url))
        {
            this->tooltipWidget_->hide();
            return;
        }
        auto original = imagepreview::hoverOriginal(url, image);
        if (!original && pixels.width() <= picture->getRect().width() * dpr)
        {
            this->tooltipWidget_->hide();
            return;
        }
        this->tooltipWidget_->setOne({.image = image, .text = {},
                                     .customWidth = pixels.width(),
                                     .customHeight = pixels.height(),
                                     .linkPreview = bool(original),
                                     .original = std::move(original)});
        this->tooltipWidget_->showNearCursor(event->globalPosition().toPoint());
        return;
    }
    const auto *emoteElement = dynamic_cast<const EmoteElement *>(element);
    const auto *emoteLinkElement =
        dynamic_cast<const EmoteLinkElement *>(element);
    const auto *layeredEmoteElement =
        dynamic_cast<const LayeredEmoteElement *>(element);
    bool isNotEmote = emoteElement == nullptr && emoteLinkElement == nullptr &&
                      layeredEmoteElement == nullptr;

    if (element->getTooltip().isEmpty() ||
        (isLinkValid && isNotEmote && !getSettings()->linkInfoTooltip))
    {
        this->tooltipWidget_->hide();
    }
    else
    {
        const auto *badgeElement = dynamic_cast<const BadgeElement *>(element);

        if (badgeElement || emoteElement || emoteLinkElement ||
            layeredEmoteElement)
        {
            auto showThumbnailSetting =
                getSettings()->emotesTooltipPreview.getEnum();

            bool showThumbnail =
                showThumbnailSetting == ThumbnailPreviewMode::AlwaysShow ||
                (showThumbnailSetting == ThumbnailPreviewMode::ShowOnShift &&
                 event->modifiers() == Qt::ShiftModifier);

            if (emoteElement || emoteLinkElement)
            {
                const auto emote = emoteElement ? emoteElement->getEmote()
                                                : emoteLinkElement->getEmote();
                auto tooltip = element->getTooltip();
                if (emote->modifierPlacement != EmoteModifierPlacement::None &&
                    !getSettings()->isEmoteModifierEnabled(emote->name.string))
                {
                    tooltip += "<br>Effect disabled";
                }
                auto scale = getSettings()->emoteTooltipScale.getEnum();
                this->tooltipWidget_->setOne(TooltipEntry::scaled(
                    showThumbnail ? emote->images.getImage(3.0) : nullptr,
                    tooltip, getTooltipScale(scale)));
            }
            else if (layeredEmoteElement)
            {
                const auto &layeredEmotes = layeredEmoteElement->getEmotes();
                // Should never be empty but ensure it
                if (!layeredEmotes.empty())
                {
                    std::vector<TooltipEntry> entries;
                    entries.reserve(layeredEmotes.size());

                    const auto &emoteTooltips =
                        layeredEmoteElement->getEmoteTooltips();
                    QStringList modifiers;
                    for (const auto &modifier :
                         layeredEmoteElement->getModifiers())
                    {
                        if (getSettings()->isEmoteModifierEnabled(
                                modifier->name.string))
                        {
                            modifiers.append(
                                modifier->name.string.toHtmlEscaped());
                        }
                    }
                    const auto modifierTooltip =
                        modifiers.isEmpty()
                            ? QString{}
                            : "<br>Modifiers: " + modifiers.join(", ");

                    // Someone performing some tomfoolery could put an emote with tens,
                    // if not hundreds of zero-width emotes on a single emote. If the
                    // tooltip may take up more than three rows, truncate everything else.
                    bool truncating = false;
                    size_t upperLimit = layeredEmotes.size();
                    if (layeredEmotes.size() > TOOLTIP_EMOTE_ENTRIES_LIMIT)
                    {
                        upperLimit = TOOLTIP_EMOTE_ENTRIES_LIMIT - 1;
                        truncating = true;
                    }

                    for (size_t i = 0; i < upperLimit; ++i)
                    {
                        const auto &emote = layeredEmotes[i].ptr;
                        if (i == 0)
                        {
                            // First entry gets a large image and full description
                            auto scale =
                                getSettings()->emoteTooltipScale.getEnum();
                            entries.push_back(TooltipEntry::scaled(
                                showThumbnail ? emote->images.getImage(3.0)
                                              : nullptr,
                                emoteTooltips[i] + modifierTooltip,
                                getTooltipScale(scale)));
                        }
                        else
                        {
                            // Every other entry gets a small image and just the emote name
                            auto scale =
                                getSettings()->emoteTooltipScale.getEnum();
                            entries.push_back(TooltipEntry::scaled(
                                showThumbnail ? emote->images.getImage(1.0)
                                              : nullptr,
                                emote->name.string, getTooltipScale(scale)));
                        }
                    }

                    if (truncating)
                    {
                        entries.push_back({nullptr, "..."});
                    }

                    auto style = layeredEmotes.size() > 2
                                     ? TooltipStyle::Grid
                                     : TooltipStyle::Vertical;
                    this->tooltipWidget_->set(entries, style);
                }
            }
            else if (badgeElement)
            {
                auto scale = getSettings()->emoteTooltipScale.getEnum();
                this->tooltipWidget_->setOne(TooltipEntry::scaled(
                    showThumbnail
                        ? badgeElement->getEmote()->images.getImage(3.0)
                        : nullptr,
                    element->getTooltip(), getTooltipScale(scale)));
            }
        }
        else if (auto *linkElement = dynamic_cast<LinkElement *>(element))
        {
            auto *info = linkElement->linkInfo();
            this->hoveredLinkInfo_ = info;
            this->hoveredLinkPos_ = event->globalPosition().toPoint();
            if (info->canResolve())
            {
                getApp()->getLinkResolver()->resolve(info);
            }
            this->setLinkInfoTooltip(info);
        }
        else
        {
            this->tooltipWidget_->setOne(TooltipEntry{
                .image = nullptr,
                .text = element->getTooltip(),
            });
        }

        this->tooltipWidget_->setWordWrap(isLinkValid);
        this->tooltipWidget_->showNearCursor(event->globalPosition().toPoint());
    }

    // check if word has a link
    if (isLinkValid)
    {
        this->setCursor(Qt::PointingHandCursor);
    }
    else
    {
        this->setCursor(Qt::ArrowCursor);
    }
}

void ChannelView::mousePressEvent(QMouseEvent *event)
{
    this->mouseDown.invoke(event);

    std::shared_ptr<MessageLayout> layout;
    QPointF relativePos;
    int messageIndex;

    if (!this->tryGetMessageAt(event->pos(), layout, relativePos, messageIndex))
    {
        this->setCursor(Qt::ArrowCursor);
        auto &messagesSnapshot = this->getMessagesSnapshot();
        if (messagesSnapshot.size() == 0)
        {
            return;
        }

        // Start selection at the last message at its last index
        if (event->button() == Qt::LeftButton)
        {
            auto lastMessageIndex = messagesSnapshot.size() - 1;
            auto lastMessage = messagesSnapshot[lastMessageIndex];
            auto lastCharacterIndex = lastMessage->getLastCharacterIndex();

            SelectionItem selectionItem(lastMessageIndex, lastCharacterIndex);
            this->setSelection(selectionItem, selectionItem);
        }
        return;
    }

    // check if message is collapsed
    switch (event->button())
    {
        case Qt::LeftButton: {
            if (this->isScrolling_)
            {
                this->disableScrolling();
            }

            this->lastLeftPressPosition_ = event->globalPosition();
            this->isLeftMouseDown_ = true;

            if (layout->flags.has(MessageLayoutFlag::Collapsed))
            {
                return;
            }

            if (getSettings()->linksDoubleClickOnly.getValue() &&
                !dynamic_cast<const ImagePreviewLayoutElement *>(layout->getElementAt(relativePos)))
            {
                this->pause(PauseReason::DoubleClick, 200);
            }

            int index = layout->getSelectionIndex(relativePos);
            auto selectionItem = SelectionItem(messageIndex, index);
            this->setSelection(selectionItem, selectionItem);
        }
        break;

        case Qt::RightButton: {
            if (this->isScrolling_)
            {
                this->disableScrolling();
            }

            this->lastRightPressPosition_ = event->globalPosition();
            this->isRightMouseDown_ = true;
        }
        break;

        case Qt::MiddleButton: {
            const MessageLayoutElement *hoverLayoutElement =
                layout->getElementAt(relativePos);

            if (hoverLayoutElement != nullptr &&
                hoverLayoutElement->getLink().isUrl() &&
                this->isScrolling_ == false)
            {
                break;
            }
            else
            {
                if (this->isScrolling_)
                {
                    this->disableScrolling();
                }
                else if (hoverLayoutElement != nullptr &&
                         hoverLayoutElement->getFlags().hasAny(
                             {MessageElementFlag::Username,
                              MessageElementFlag::Mention}))
                {
                    break;
                }
                else if (this->scrollBar_->isVisible())
                {
                    this->enableScrolling(event->globalPosition());
                }
            }
        }
        break;

        default:;
    }

    this->update();
}

void ChannelView::mouseReleaseEvent(QMouseEvent *event)
{
    // find message
    this->queueLayout();

    std::shared_ptr<MessageLayout> layout;
    QPointF relativePos;
    int messageIndex;

    bool foundElement =
        this->tryGetMessageAt(event->pos(), layout, relativePos, messageIndex);

    // check if mouse was pressed
    if (event->button() == Qt::LeftButton)
    {
        if (this->isDoubleClick_)
        {
            this->isDoubleClick_ = false;

            if (!this->selection_.isEmpty())
            {
                copyToSelection(this->getSelectedText());
            }

            // Was actually not a wanted triple-click
            if (std::abs(distanceBetweenPoints(this->lastDoubleClickPosition_,
                                               event->globalPosition())) > 10.F)
            {
                this->clickTimer_.stop();
                return;
            }
        }
        else if (this->isLeftMouseDown_)
        {
            this->isLeftMouseDown_ = false;

            if (!this->selection_.isEmpty())
            {
                copyToSelection(this->getSelectedText());
            }

            if (std::abs(distanceBetweenPoints(this->lastLeftPressPosition_,
                                               event->globalPosition())) > 15.F)
            {
                return;
            }

            // Triple-clicking a message selects the whole message
            if (foundElement && this->clickTimer_.isActive() &&
                (std::abs(distanceBetweenPoints(this->lastDoubleClickPosition_,
                                                event->globalPosition())) <
                 10.F))
            {
                this->selectWholeMessage(layout.get(), messageIndex);
                if (!this->selection_.isEmpty())
                {
                    copyToSelection(this->getSelectedText());
                }
                return;
            }
        }
        else
        {
            return;
        }
    }
    else if (event->button() == Qt::RightButton)
    {
        if (this->isRightMouseDown_)
        {
            this->isRightMouseDown_ = false;

            if (std::abs(distanceBetweenPoints(this->lastRightPressPosition_,
                                               event->globalPosition())) > 15.F)
            {
                return;
            }
        }
        else
        {
            return;
        }
    }
    else if (event->button() == Qt::MiddleButton)
    {
        if (this->isScrolling_ && this->scrollBar_->isVisible())
        {
            if (event->globalPosition() == this->lastMiddlePressPosition_)
            {
                this->enableScrolling(event->globalPosition());
            }
            else
            {
                this->disableScrolling();
            }

            return;
        }

        if (foundElement)
        {
            const MessageLayoutElement *hoverLayoutElement =
                layout->getElementAt(relativePos);

            if (hoverLayoutElement == nullptr)
            {
                return;
            }
            if (hoverLayoutElement->getFlags().hasAny(
                    {MessageElementFlag::Username,
                     MessageElementFlag::Mention}))
            {
                const auto userName = hoverLayoutElement->getLink().value;
                const auto type = this->effectiveSourceChannel()->getType();
                switch (type)
                {
                    case Channel::Type::TwitchWhispers:
                    case Channel::Type::TwitchLive:
                        QDesktopServices::openUrl(
                            QUrl(u"https://www.twitch.tv/" % userName));
                        break;
                    case Channel::Type::TwitchMentions:
                        openTwitchUsercard(layout->getMessage()->channelName,
                                           userName);
                        break;
                    default: {
                        auto source = this->inferChannel(*layout->getMessage());
                        MessagePlatform platform = MessagePlatform::AnyOrTwitch;
                        QString channelId;
                        if (dynamic_cast<YouTubeChannel *>(source.get()))
                        {
                            platform = MessagePlatform::YouTube;
                            channelId = YouTubeChannel::channelIdForDisplayName(
                                source, userName);
                        }
                        else if (dynamic_cast<KickChannel *>(source.get()))
                        {
                            platform = MessagePlatform::Kick;
                        }
                        UserInfoPopup::openUserChannelAction(
                            userName, platform, source->getName(), channelId);
                        break;
                    }
                }

                return;
            }
            if (hoverLayoutElement->getLink().isUrl() == false)
            {
                return;
            }
        }
    }
    else
    {
        // not left or right button
        return;
    }

    // no message found
    if (!foundElement)
    {
        // No message at clicked position
        return;
    }

    // message under cursor is collapsed
    if (layout->flags.has(MessageLayoutFlag::Collapsed))
    {
        layout->flags.set(MessageLayoutFlag::Expanded);
        layout->flags.set(MessageLayoutFlag::RequiresLayout);

        this->queueLayout();
        return;
    }

    const MessageLayoutElement *hoverLayoutElement =
        layout->getElementAt(relativePos);

    // handle the click
    this->handleMouseClick(event, hoverLayoutElement, layout);

    this->update();
}

void ChannelView::handleMouseClick(QMouseEvent *event,
                                   const MessageLayoutElement *hoveredElement,
                                   MessageLayoutPtr layout)
{
    switch (event->button())
    {
        case Qt::LeftButton: {
            if (hoveredElement == nullptr)
            {
                return;
            }

            if (handleImageLightboxClick(this, hoveredElement, event->button()))
            {
                this->forgetHoveredLink();
                this->tooltipWidget_->hide();
                noctistooltip::hideText();
                // Only release the hover pause; do not change a manual
                // scroll position or a pause imposed by another reason.
                this->unpause(PauseReason::Mouse);
                return;
            }

            if (hoveredElement->getLink().type == Link::DeleteUploadedImage)
            {
                const auto urls = getApp()->getImageUploader()->deletableImages(*layout->getMessage());
                if (!urls.isEmpty())
                {
                    auto *menu = new QMenu(this);
                    menu->setAttribute(Qt::WA_DeleteOnClose);
                    menu->setObjectName(QStringLiteral("deleteUploadedPictureMenu"));
                    for (const auto &url : urls)
                    {
                        const QUrl picture(url);
                        const auto label = urls.size() == 1
                                               ? picture.host()
                                               : picture.toDisplayString(QUrl::RemoveScheme | QUrl::RemoveUserInfo);
                        menu->addAction(uiText("&Delete the picture from %1").arg(label),
                            [weakChannel = std::weak_ptr<Channel>(this->underlyingChannel()), url] {
                                deleteUploadedPicture(url, weakChannel);
                            });
                    }
                    styleMenu(menu);
                    menu->popup(event->globalPosition().toPoint());
                }
                return;
            }
            this->elementClicked.invoke(hoveredElement, event->modifiers());

            const auto &link = hoveredElement->getLink();
            if (link.type == Link::BanHistory || !getSettings()->linksDoubleClickOnly)
            {
                this->handleLinkClick(event, link, layout.get());
            }

            // Invoke to signal from EmotePopup.
            if (link.type == Link::InsertText)
            {
                this->linkClicked.invoke(link, event->modifiers());

                if (this->context_ == Context::None)
                {
                    auto *split = dynamic_cast<Split *>(this->parentWidget());
                    if (split)
                    {
                        split->insertTextToInput(link.value);
                    }
                }
            }
        }
        break;
        case Qt::RightButton: {
            const auto &message = layout->getMessagePtr();
            const auto modifier = getSettings()->usernameRightClickModifier.getEnum();
            const auto replyStatus = message->isReplyable();
            if (this->context_ == Context::None &&
                modifier != Qt::NoModifier && event->modifiers() == modifier &&
                getSettings()->usernameRightClickModifierBehavior.getEnum() ==
                    UsernameRightClickBehavior::Reply &&
                this->canReplyToMessages() &&
                (replyStatus == Message::ReplyStatus::Replyable ||
                 replyStatus == Message::ReplyStatus::ReplyableWithThread))
            {
                this->setInputReply(message);
                return;
            }

            // insert user mention to input, only in default context
            if ((this->context_ == Context::None) &&
                (hoveredElement != nullptr))
            {
                auto *split = dynamic_cast<Split *>(this->parentWidget());
                // Shift keeps the original context menu. Ordinary right-click
                // inserts only a real chat emote, without touching the clipboard.
                if (!event->modifiers().testFlag(Qt::ShiftModifier) &&
                    insertClickedEmote(split, hoveredElement))
                {
                    return;
                }
                auto insertText = [=](QString text) {
                    if (split)
                    {
                        split->insertTextToInput(text);
                    }
                };
                const auto &link = hoveredElement->getLink();

                if (link.type == Link::UserInfo)
                {
                    // This is terrible because it FPs on messages where the
                    // user mentions themselves
                    bool canReply =
                        QString::compare(link.value,
                                         layout->getMessage()->loginName,
                                         Qt::CaseInsensitive) == 0;
                    UsernameRightClickBehavior action =
                        UsernameRightClickBehavior::Mention;
                    if (canReply)
                    {
                        Qt::KeyboardModifier userSpecifiedModifier =
                            getSettings()->usernameRightClickModifier;

                        if (userSpecifiedModifier ==
                            Qt::KeyboardModifier::NoModifier)
                        {
                            qCWarning(chatterinoCommon)
                                << "sanity check failed: "
                                   "invalid settings detected "
                                   "Settings::usernameRightClickModifier is "
                                   "NoModifier, which should never happen";
                            return;
                        }

                        Qt::KeyboardModifiers modifiers{userSpecifiedModifier};
                        auto isModifierHeld = event->modifiers() == modifiers;

                        if (isModifierHeld)
                        {
                            action = getSettings()
                                         ->usernameRightClickModifierBehavior;
                        }
                        else
                        {
                            action = getSettings()->usernameRightClickBehavior;
                        }
                    }
                    switch (action)
                    {
                        case UsernameRightClickBehavior::Mention: {
                            if (split == nullptr)
                            {
                                return;
                            }

                            if (link.value.startsWith("id:"))
                            {
                                return;
                            }

                            // Insert @username into split input
                            const bool commaMention =
                                getSettings()->mentionUsersWithComma;
                            const bool isFirstWord =
                                split->getInput().isEditFirstWord();
                            const auto name = twitchmention::resolve(
                                link.value, dynamic_cast<const TwitchChannel *>(
                                                this->underlyingChannel().get()),
                                layout->getMessage());
                            auto userMention = formatUserMention(
                                name, isFirstWord, commaMention);
                            insertText("@" + userMention + " ");
                        }
                        break;

                        case UsernameRightClickBehavior::Reply: {
                            // Start a new reply if matching user's settings
                            this->setInputReply(layout->getMessagePtr());
                        }
                        break;

                        case UsernameRightClickBehavior::Ignore:
                            break;

                        default: {
                            qCWarning(chatterinoCommon)
                                << "unhandled or corrupted "
                                   "UsernameRightClickBehavior value in "
                                   "ChannelView::handleMouseClick:"
                                << action;
                        }
                        break;  // unreachable
                    }

                    return;
                }

                if (link.type == Link::UserWhisper)
                {
                    insertText("/w " + link.value + " ");
                    return;
                }
            }

            this->addContextMenuItems(hoveredElement, layout, event);
        }
        break;
        case Qt::MiddleButton: {
            if (hoveredElement == nullptr)
            {
                return;
            }

            const auto &link = hoveredElement->getLink();
            if (!getSettings()->linksDoubleClickOnly)
            {
                this->handleLinkClick(event, link, layout.get());
            }
        }
        break;
        default:;
    }
}

void ChannelView::addContextMenuItems(
    const MessageLayoutElement *hoveredElement, MessageLayoutPtr layout,
    QMouseEvent *event)
{
    auto *menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);

    // Add image options if the element clicked contains an image (e.g. a badge or an emote)
    const auto *twitchChannel =
        dynamic_cast<TwitchChannel *>(this->underlyingChannel().get());
    addImageContextMenuItems(menu, hoveredElement, twitchChannel);

    // Add link options if the element clicked contains a link
    addLinkContextMenuItems(menu, hoveredElement);

    // A picture uploaded from here (its link or the picture under it): it
    // can be deleted from the site, also after it was sent.
    if (hoveredElement != nullptr &&
        hoveredElement->getLink().type == Link::Url &&
        getSettings()->imageUploaderEnabled)
    {
        const auto url = hoveredElement->getLink().value;
        auto *uploader = getApp()->getImageUploader();
        if (uploader != nullptr && !uploader->deletionLinkFor(url).isEmpty())
        {
            std::weak_ptr<Channel> weakChannel = this->underlyingChannel();
            menu->addAction(
                uiText("&Delete the picture from %1")
                    .arg(QUrl(url).host()),
                [url, weakChannel] { deleteUploadedPicture(url, weakChannel); });
            menu->addSeparator();
        }
    }

    // Add message options
    this->addMessageContextMenuItems(menu, layout);

    // Add Twitch-specific link options if the element clicked contains a link detected as a Twitch username
    this->addTwitchLinkContextMenuItems(menu, hoveredElement);

    // Add hidden options (e.g. copy message ID) if the user held down Shift
    addHiddenContextMenuItems(menu, hoveredElement, layout, event);

    // Add executable command options
    this->addCommandExecutionContextMenuItems(menu, hoveredElement, layout);

    this->messageMenuCreated.invoke(menu, hoveredElement);

    menu->addSeparator();

    getApp()->getWindows()->channelViewContextMenuRequested.invoke(
        *this, *layout, hoveredElement, *menu);

    if (menu->isEmpty())
    {
        menu->deleteLater();
        return;
    }
    menu->popup(QCursor::pos());
    menu->raise();
}

void ChannelView::addMessageContextMenuItems(QMenu *menu,
                                             const MessageLayoutPtr &layout)
{
    // Copy actions
    if (!this->selection_.isEmpty())
    {
        menu->addAction(uiText("&Copy selection"), [this] {
            crossPlatformCopy(this->getSelectedText());
        });
    }

    addMessageCopyActions(*menu, *layout);

    auto contextMessage = layout->getMessagePtr();
    if (contextMessage->translatedFrom != nullptr)
    {
        menu->addAction(uiText("Show &original"), [this, contextMessage] {
            auto channel = this->underlyingChannel_;
            if (channel != nullptr)
            {
                channel->replaceMessage(contextMessage,
                                        contextMessage->translatedFrom);
            }
        });
    }

    if (this->canReplyToMessages())
    {
        const auto status = contextMessage->isReplyable();
        if (status == Message::ReplyStatus::Replyable ||
            status == Message::ReplyStatus::ReplyableWithThread)
        {
            menu->addAction(uiText("&Reply to message"), [this, contextMessage] {
                this->setInputReply(contextMessage);
            });
        }
        if (status == Message::ReplyStatus::ReplyableWithThread ||
            status == Message::ReplyStatus::NotReplyableWithThread)
        {
            menu->addAction(uiText("Reply to &original thread"),
                            [this, contextMessage] {
                                this->setInputReply(contextMessage->replyThread->root());
                            });
        }
        if (contextMessage->replyThread != nullptr)
        {
            menu->addAction(uiText("View &thread"), [this, contextMessage] {
                this->showReplyThreadPopup(contextMessage);
            });
        }
    }

    auto chan = this->inferChannel(*layout->getMessage());

    // Pin / Unpin action (outside Moderate submenu)
    if (auto *twitchChannel = dynamic_cast<TwitchChannel *>(chan.get()))
    {
        if (!layout->getMessage()->flags.has(MessageFlag::Whisper) &&
            !layout->getMessage()->id.isEmpty() &&
            twitchChannel->hasModRights() &&
            !getSettings()->movePinToModerateMenu)
        {
            auto id = layout->getMessage()->id;
            auto pinnedMessage = twitchChannel->accessPinnedMessage();
            if (pinnedMessage->has_value() && (*pinnedMessage)->messageId == id)
            {
                menu->addAction(uiText("&Unpin message"), [twitchChannel] {
                    twitchChannel->unpinMessage();
                });
            }
            else
            {
                populatePinDurationMenu(menu->addMenu(uiText("&Pin message")), chan, id);
            }
        }
    }

    // Add search action when text is selected and search feature is enabled
    if (!this->selection_.isEmpty() && getSettings()->searchEnabled.getValue())
    {
        QString searchURL = getSettings()->searchEngineUrl.getValue();
        QString searchName = getSettings()->searchEngineName.getValue();

        if (!searchURL.isEmpty())
        {
            QString actionText =
                searchName.isEmpty() ? uiText("&Search")
                                     : uiText("&Search with %1").arg(searchName);

            if (getSettings()->searchIncognito && supportsIncognitoLinks())
            {
                actionText += uiText(" in private mode");
            }

            menu->addAction(actionText, [this, searchURL] {
                QString query = this->getSelectedText().trimmed();
                QString encodedQuery = QUrl::toPercentEncoding(query);
                QString url = searchURL + encodedQuery;

                if (getSettings()->searchIncognito && supportsIncognitoLinks())
                {
                    openLinkIncognito(url);
                }
                else
                {
                    QDesktopServices::openUrl(QUrl(url));
                }
            });
        }
    }

    if (!layout->getMessage()->flags.has(MessageFlag::Whisper) &&
        !layout->getMessage()->id.isEmpty() && chan->hasModRights())
    {
        menu->addSeparator();
        auto *moderateAction = menu->addAction(uiText("Mo&derate"));
        auto *moderateMenu = new QMenu(menu);
        moderateAction->setMenu(moderateMenu);

        auto id = layout->getMessage()->id;

        if (auto *twitchChannel = dynamic_cast<TwitchChannel *>(chan.get()))
        {
            if (twitchChannel->hasModRights() &&
                getSettings()->movePinToModerateMenu)
            {
                auto pinnedMessage = twitchChannel->accessPinnedMessage();
                if (pinnedMessage->has_value() &&
                    (*pinnedMessage)->messageId == id)
                {
                    moderateMenu->addAction(uiText("&Unpin message"), [twitchChannel] {
                        twitchChannel->unpinMessage();
                    });
                }
                else
                {
                    populatePinDurationMenu(
                        moderateMenu->addMenu(uiText("&Pin message")), chan, id);
                }
            }
        }

        moderateMenu->addAction(
            uiText("&Delete message"), [chan, id = layout->getMessage()->id] {
                auto *twitchChannel = dynamic_cast<TwitchChannel *>(chan.get());
                if (twitchChannel)
                {
                    twitchChannel->deleteMessagesAs(
                        id, getApp()->getAccounts()->twitch.getCurrent().get());
                }
                else if (auto *kc = dynamic_cast<KickChannel *>(chan.get()))
                {
                    kc->deleteMessage(id);
                }
            });
    }

    bool isSearch = this->context_ == Context::Search;
    bool isReplyOrUserCard = (this->context_ == Context::ReplyThread ||
                              this->context_ == Context::UserCard) &&
                             this->split_ != nullptr;
    bool isMentions =
        this->channel()->getType() == Channel::Type::TwitchMentions;
    bool isAutomod = this->channel()->getType() == Channel::Type::TwitchAutomod;
    if (isSearch || isMentions || isReplyOrUserCard || isAutomod)
    {
        const auto &messagePtr = layout->getMessagePtr();
        menu->addAction(uiText("&Go to message"), [this, messagePtr, isSearch,
                                           isMentions, isReplyOrUserCard,
                                           isAutomod] {
            if (isSearch)
            {
                if (const auto &search =
                        dynamic_cast<SearchPopup *>(this->parentWidget()))
                {
                    search->goToMessage(messagePtr);
                }
            }
            else if (isMentions || isAutomod)
            {
                getApp()->getWindows()->scrollToMessage(messagePtr);
            }
            else if (isReplyOrUserCard)
            {
                // If the thread is in the mentions or automod channel,
                // we need to find the original split.
                const auto type = this->split_->getChannel()->getType();
                if (type == Channel::Type::TwitchMentions ||
                    type == Channel::Type::TwitchAutomod)
                {
                    getApp()->getWindows()->scrollToMessage(messagePtr);
                }
                else
                {
                    this->split_->getChannelView().scrollToMessage(messagePtr);
                }
            }
        });
    }

}

void ChannelView::translateMessage(const MessagePtr &message)
{
    translateMessageForChannel(this->underlyingChannel_, message, this, true,
                               false);
}

void ChannelView::maybeAutoTranslateMessage(const MessagePtr &message)
{
    if (this->context_ != Context::None || this->split_ == nullptr)
    {
        return;
    }

    auto channel = this->inferChannel(*message, InferChannel::UnderlyingOnly);
    if (!isAutoTranslatableChannel(channel) ||
        !getSettings()->isAutoTranslateChannel(channel->getName()) ||
        !isAutoTranslatableMessage(message))
    {
        return;
    }

    const auto channelKey = autoTranslationChannelKey(channel);
    auto &inFlightByChannel = autoTranslationInFlightByChannel();
    if (inFlightByChannel.value(channelKey) >=
        MAX_AUTO_TRANSLATIONS_IN_FLIGHT_PER_CHANNEL)
    {
        return;
    }

    const auto requestKey = autoTranslationRequestKey(channel, message);
    auto &inFlightRequests = autoTranslationInFlightRequests();
    if (inFlightRequests.contains(requestKey))
    {
        return;
    }

    inFlightRequests.insert(requestKey);
    inFlightByChannel.insert(channelKey,
                             inFlightByChannel.value(channelKey) + 1);

    translateMessageForChannel(
        channel, message, nullptr, false, true, [channelKey, requestKey] {
            auto &requests = autoTranslationInFlightRequests();
            requests.remove(requestKey);

            auto &counts = autoTranslationInFlightByChannel();
            const auto remaining = counts.value(channelKey) - 1;
            if (remaining <= 0)
            {
                counts.remove(channelKey);
                return;
            }

            counts.insert(channelKey, remaining);
        });
}

void ChannelView::addTwitchLinkContextMenuItems(
    QMenu *menu, const MessageLayoutElement *hoveredElement)
{
    if (hoveredElement == nullptr)
    {
        return;
    }

    const auto &link = hoveredElement->getLink();

    if (link.type != Link::Url)
    {
        return;
    }

    static QRegularExpression twitchChannelRegex(
        R"(^(?:https?:\/\/)?(?:www\.|go\.)?twitch\.tv\/(?:popout\/)?(?<username>[a-z0-9_]{3,}))",
        QRegularExpression::CaseInsensitiveOption);
    static QSet<QString> ignoredUsernames{
        "directory",      //
        "downloads",      //
        "drops",          //
        "friends",        //
        "inventory",      //
        "jobs",           //
        "login",          //
        "messages",       //
        "payments",       //
        "profile",        //
        "security",       //
        "settings",       //
        "signup",         //
        "subscriptions",  //
        "turbo",          //
        "videos",         //
        "wallet",         //
    };

    auto twitchMatch = twitchChannelRegex.match(link.value);
    auto twitchUsername = twitchMatch.captured("username");
    if (!twitchUsername.isEmpty() && !ignoredUsernames.contains(twitchUsername))
    {
        menu->addSeparator();
        menu->addAction(uiText("&Open in new split"), [twitchUsername, this] {
            this->openChannelIn.invoke(twitchUsername,
                                       FromTwitchLinkOpenChannelIn::Split);
        });
        menu->addAction(uiText("Open in new &tab"), [twitchUsername, this] {
            this->openChannelIn.invoke(twitchUsername,
                                       FromTwitchLinkOpenChannelIn::Tab);
        });

        menu->addSeparator();
        menu->addAction(uiText("Open player in &browser"), [twitchUsername, this] {
            this->openChannelIn.invoke(
                twitchUsername, FromTwitchLinkOpenChannelIn::BrowserPlayer);
        });
        menu->addAction(uiText("Open in &streamlink"), [twitchUsername, this] {
            this->openChannelIn.invoke(twitchUsername,
                                       FromTwitchLinkOpenChannelIn::Streamlink);
        });

        if (!getSettings()->customURIScheme.getValue().isEmpty())
        {
            menu->addAction(uiText("Open in custom &player"), [twitchUsername, this] {
                this->openChannelIn.invoke(
                    twitchUsername, FromTwitchLinkOpenChannelIn::CustomPlayer);
            });
        }
    }
}

void ChannelView::addCommandExecutionContextMenuItems(
    QMenu *menu, const MessageLayoutElement *hoveredElement,
    const MessageLayoutPtr &layout)
{
    /* Get commands to be displayed in context menu;
     * only those that had the showInMsgContextMenu check box marked in the Commands page */
    std::vector<Command> cmds;
    for (const auto &cmd : getApp()->getCommands()->items)
    {
        if (cmd.showInMsgContextMenu)
        {
            cmds.push_back(cmd);
        }
    }

    if (cmds.empty())
    {
        return;
    }

    menu->addSeparator();
    auto *executeAction = menu->addAction(uiText("&Execute command"));
    auto *cmdMenu = new QMenu(menu);
    executeAction->setMenu(cmdMenu);

    QString elementCopyText;
    if (hoveredElement != nullptr)
    {
        hoveredElement->addCopyTextToString(elementCopyText);
        elementCopyText = elementCopyText.trimmed();
    }

    for (auto &cmd : cmds)
    {
        QString inputText = this->selection_.isEmpty()
                                ? layout->getMessage()->messageText
                                : this->getSelectedText();

        inputText.push_front(cmd.name + " ");

        cmdMenu->addAction(cmd.name, [this, layout, cmd, inputText,
                                      elementCopyText] {
            /* Search popups and user message history's underlyingChannels aren't of type TwitchChannel, but
             * we would still like to execute commands from them. Use their source channel instead if applicable. */
            ChannelPtr channel = this->inferChannel(*layout->getMessage());
            auto *split = dynamic_cast<Split *>(this->parentWidget());
            QString userText;
            if (split)
            {
                userText = split->getInput().getInputText();
            }

            // Execute command through right-clicking a message -> Execute command
            QString value = getApp()->getCommands()->execCustomCommand(
                inputText.split(' '), cmd, true, channel, layout->getMessage(),
                {
                    {"input.text", userText},
                    {"element.copytext", elementCopyText},
                });

            value = getApp()->getCommands()->execCommand(value, channel, false);

            channel->sendMessage(value);
        });
    }
}

void ChannelView::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton)
    {
        return;
    }

    std::shared_ptr<MessageLayout> layout;
    QPointF relativePos;
    int messageIndex;

    if (!this->tryGetMessageAt(event->pos(), layout, relativePos, messageIndex))
    {
        return;
    }

    this->isDoubleClick_ = true;
    this->lastDoubleClickPosition_ = event->globalPosition();
    this->clickTimer_.start();

    // message under cursor is collapsed
    if (layout->flags.has(MessageLayoutFlag::Collapsed))
    {
        return;
    }

    const MessageLayoutElement *hoverLayoutElement =
        layout->getElementAt(relativePos);

    if (hoverLayoutElement == nullptr)
    {
        // XXX: this is duplicate work
        auto idx = layout->getSelectionIndex(relativePos);
        SelectionItem item(messageIndex, idx);
        this->doubleClickSelection_ = {item, item};
        return;
    }

    if (handleImageLightboxClick(this, hoverLayoutElement, event->button()))
    {
        this->isDoubleClick_ = false;
        this->isLeftMouseDown_ = false;
        this->clickTimer_.stop();
        this->forgetHoveredLink();
        this->tooltipWidget_->hide();
        noctistooltip::hideText();
        this->unpause(PauseReason::Mouse);
        return;
    }

    auto [wordStart, wordEnd] =
        layout->getWordBounds(hoverLayoutElement, relativePos);

    this->doubleClickSelection_ = {SelectionItem(messageIndex, wordStart),
                                   SelectionItem(messageIndex, wordEnd)};
    this->setSelection(this->doubleClickSelection_);

    if (getSettings()->linksDoubleClickOnly)
    {
        const auto &link = hoverLayoutElement->getLink();
        this->handleLinkClick(event, link, layout.get());
    }
}

void ChannelView::hideEvent(QHideEvent * /*event*/)
{
    for (const auto &layout : this->messagesOnScreen_)
    {
        layout->deleteBuffer();
    }

    this->messagesOnScreen_.clear();
}

void ChannelView::showUserInfoPopup(const QString &userName,
                                    MessagePlatform platform,
                                    const QString &alternativePopoutChannel,
                                    const QString &expectedUserId,
                                    bool openBanHistory)
{
    if (!this->split_)
    {
        qCWarning(chatterinoCommon)
            << "Tried to show user info for" << userName
            << "but the channel view doesn't belong to a split.";
        return;
    }

    auto *userPopup =
        new UserInfoPopup(getSettings()->autoCloseUserPopup, this->split_);

    auto openingChannel = this->effectiveSourceChannel();
    ChannelPtr contextChannel;
    if (platform == MessagePlatform::YouTube)
    {
        userPopup->setYouTubeContext();
        contextChannel = getApp()->getYouTubeChatServer()->findByName(
            alternativePopoutChannel);
        if (!contextChannel)
        {
            contextChannel = Channel::getEmpty();
        }
    }
    else if (openingChannel && platform == MessagePlatform::Kick)
    {
        contextChannel =
            getApp()->getKickChatServer()->findBySlug(alternativePopoutChannel);
        if (!contextChannel)
        {
            contextChannel = Channel::getEmpty();
        }
    }
    else
    {
        contextChannel =
            getApp()->getTwitch()->getChannelOrEmpty(alternativePopoutChannel);
    }
    userPopup->setData(userName, contextChannel, openingChannel,
                       expectedUserId);
#ifdef NOCTIS_PUBLIC_RELAY
    if (openBanHistory)
        userPopup->showPublicBanHistory();
#else
    Q_UNUSED(openBanHistory);
#endif

    QPoint offset(userPopup->width() / 3, userPopup->height() / 5);
    userPopup->moveTo(QCursor::pos() - offset,
                      widgets::BoundsChecking::CursorPosition);
    userPopup->show();
}

bool ChannelView::mayContainMessage(const MessagePtr &message)
{
    switch (this->channel()->getType())
    {
        case Channel::Type::Direct:
        case Channel::Type::Twitch:
        case Channel::Type::TwitchWatching:
            // XXX: system messages may not have the channel set
            return message->flags.has(MessageFlag::System) ||
                   this->channel()->getName() == message->channelName;
        case Channel::Type::TwitchWhispers:
            return message->flags.has(MessageFlag::Whisper);
        case Channel::Type::TwitchMentions:
            return message->flags.has(MessageFlag::Highlighted);
        case Channel::Type::TwitchLive:
            return message->flags.has(MessageFlag::System);
        case Channel::Type::TwitchAutomod:
            return message->flags.has(MessageFlag::AutoMod);
        case Channel::Type::TwitchEnd:  // TODO: not used?
        case Channel::Type::None:       // Unspecific
        case Channel::Type::Misc:       // Unspecific
            return true;
        default:
            return true;  // unreachable
    }
}

void ChannelView::handleLinkClick(QMouseEvent *event, const Link &link,
                                  MessageLayout *layout)
{
    if (event->button() != Qt::LeftButton &&
        event->button() != Qt::MiddleButton)
    {
        return;
    }

    switch (link.type)
    {
        case Link::DeleteUploadedImage:
            // This action uses the single left click path with its message as context.
            break;
        case Link::BanHistory: {
            const auto *author = layout->getMessage();
            if (event->button() == Qt::LeftButton && link.value == author->userID)
                this->showUserInfoPopup(author->loginName, author->platform,
                                        author->channelName, author->userID, true);
        }
        break;
        case Link::UserWhisper:
        case Link::UserInfo: {
            auto user = link.value;
            const auto *message = layout->getMessage();
            // A mention or reply target is not necessarily the message author.
            const auto authorId =
                message->platform == MessagePlatform::AnyOrTwitch &&
                        user.compare(message->loginName, Qt::CaseInsensitive) ==
                            0
                    ? (message->flags.has(MessageFlag::AutoModOffendingMessage)
                           ? message->timeoutUserID
                           : message->userID)
                    : QString{};
            this->showUserInfoPopup(user, message->platform,
                                    message->channelName, authorId);
        }
        break;

        case Link::Url: {
            if (getSettings()->openLinksIncognito && supportsIncognitoLinks())
            {
                openLinkIncognito(link.value);
            }
            else
            {
                QDesktopServices::openUrl(QUrl(link.value));
            }
        }
        break;

        case Link::UserAction: {
            if (layout->getMessage()->flags.has(MessageFlag::Whisper))
                return;
            QString value = link.value;

            ChannelPtr channel = this->effectiveSourceChannel();

            if (value.startsWith("/pin") &&
                (value == "/pin" || value.startsWith("/pin ")))
            {
                auto *tc = dynamic_cast<TwitchChannel *>(channel.get());
                if (tc)
                {
                    QString id = layout->getMessage()->id;
                    if (id.isEmpty())
                    {
                        return;
                    }

                    QString durationStr = value.mid(4).trimmed();
                    if (durationStr.isEmpty())
                    {
                        if (tc->hasModRights())
                        {
                            auto *menu = new QMenu(this);
                            menu->setAttribute(Qt::WA_DeleteOnClose);
                            populatePinDurationMenu(menu, channel, id);
                            menu->popup(QCursor::pos());
                        }
                        return;
                    }

                    const auto parsedDuration =
                        commands::parsePinDuration(durationStr);
                    if (parsedDuration.matched)
                    {
                        if (!parsedDuration.error.isEmpty())
                        {
                            tc->addSystemMessage(parsedDuration.error);
                            return;
                        }

                        tc->pinMessage(id, parsedDuration.durationSeconds);
                        return;
                    }
                }
            }

            // Execute command clicking a moderator button
            value = getApp()->getCommands()->execCustomCommand(
                QStringList(), Command{"(modaction)", value}, true, channel,
                layout->getMessage());

            value = getApp()->getCommands()->execCommand(value, channel, false);

            channel->sendMessage(value);
        }
        break;

        case Link::AutoModAllow: {
            getApp()->getAccounts()->twitch.getCurrent()->autoModAllow(
                link.value, this->channel());
        }
        break;

        case Link::AutoModDeny: {
            getApp()->getAccounts()->twitch.getCurrent()->autoModDeny(
                link.value, this->channel());
        }
        break;

        case Link::AcknowledgeChatWarning: {
            auto channel = std::dynamic_pointer_cast<TwitchChannel>(
                getApp()->getTwitch()->getChannelOrEmptyByID(link.value));

            if (channel == nullptr)
            {
                auto fallback = std::dynamic_pointer_cast<TwitchChannel>(
                    this->underlyingChannel_);
                if (fallback != nullptr &&
                    (link.value.isEmpty() || fallback->roomId() == link.value))
                {
                    channel = std::move(fallback);
                }
            }

            if (channel != nullptr)
            {
                channel->acknowledgeChatWarning();
            }
        }
        break;

        case Link::OpenAccountsPage: {
            SettingsDialog::showDialog(this,
                                       SettingsDialogPreference::Accounts);
        }
        break;
        case Link::JumpToOrCreateChannel:
        case Link::JumpToChannel: {
            // Get all currently open pages
            QList<SplitContainer *> openPages;
            bool found = false;

            auto &nb = getApp()->getWindows()->getMainWindow().getNotebook();
            for (int i = 0; i < nb.getPageCount(); ++i)
            {
                openPages.push_back(
                    static_cast<SplitContainer *>(nb.getPageAt(i)));
            }
            QStringView searchName = link.value;
            bool searchKickChannel = link.value.startsWith(u":kick:");
            if (searchKickChannel)
            {
                searchName = searchName.sliced(sizeof(":kick:") - 1);
            }

            for (auto *page : openPages)
            {
                auto splits = page->getSplits();

                // Search for channel matching link in page/split container
                // TODO(zneix): Consider opening a channel if it's closed (?)
                auto it = std::ranges::find_if(
                    splits, [searchName, searchKickChannel](Split *split) {
                        return split->getChannel()->getName() == searchName &&
                               split->getChannel()->isKickChannel() ==
                                   searchKickChannel;
                    });

                if (it != splits.end())
                {
                    // Select SplitContainer and Split itself where mention message was sent
                    // TODO(zneix): Try exploring ways of scrolling to a certain message as well
                    nb.select(page);

                    Split *split = *it;
                    page->setSelected(split);
                    found = true;
                    break;
                }
            }

            if (!found && link.type == Link::JumpToOrCreateChannel)
            {
                ChannelPtr channel =
                    getApp()->getTwitch()->getOrAddChannel(link.value);
                auto &nb =
                    getApp()->getWindows()->getMainWindow().getNotebook();
                SplitContainer *container = nb.addPage(true);
                auto *split = new Split(container);
                split->setChannel(channel);
                container->insertSplit(split);
            }
        }
        break;
        case Link::CopyToClipboard: {
            crossPlatformCopy(link.value);
        }
        break;
        case Link::Reconnect: {
            this->underlyingChannel_.get()->reconnect();
        }
        break;
        case Link::ReplyToMessage: {
            const auto &message = layout->getMessagePtr();
            switch (message->isReplyable())
            {
                case Message::ReplyStatus::Replyable:
                case Message::ReplyStatus::ReplyableWithThread:
                    this->setInputReply(message);
                    break;
                case Message::ReplyStatus::NotReplyableWithThread:
                    this->setInputReply(message->replyThread->root());
                    break;
                default:
                    break;
            }
        }
        break;
        case Link::ViewThread: {
            this->showReplyThreadPopup(layout->getMessagePtr());
        }
        break;
        case Link::JumpToMessage: {
            if (this->context_ == Context::Search)
            {
                auto *search =
                    dynamic_cast<SearchPopup *>(this->parentWidget());
                if (search != nullptr)
                {
                    search->goToMessageId(link.value);
                }
                return;
            }

            this->scrollToMessageId(link.value);
        }
        break;

        default:;
    }
}

bool ChannelView::tryGetMessageAt(QPointF p,
                                  std::shared_ptr<MessageLayout> &_message,
                                  QPointF &relativePos, int &index)
{
    auto &messagesSnapshot = this->getMessagesSnapshot();

    const auto start = size_t(this->scrollBar_->getRelativeCurrentValue());

    if (start >= messagesSnapshot.size())
    {
        return false;
    }

    qreal y = -(messagesSnapshot[start]->getHeight() *
                (fmod(this->scrollBar_->getRelativeCurrentValue(), 1)));

    for (size_t i = start; i < messagesSnapshot.size(); ++i)
    {
        auto message = messagesSnapshot[i];

        if (p.y() < y + message->getHeight())
        {
            relativePos = QPointF(p.x(), p.y() - y);
            _message = message;
            index = i;
            return true;
        }

        y += message->getHeight();
    }

    return false;
}

int ChannelView::getLayoutWidth() const
{
    if (this->scrollBar_->isVisible())
    {
        return int(this->width() - SCROLLBAR_PADDING * this->scale());
    }

    return this->width();
}

void ChannelView::selectWholeMessage(MessageLayout *layout, int &messageIndex)
{
    SelectionItem msgStart(messageIndex,
                           layout->getFirstMessageCharacterIndex());
    SelectionItem msgEnd(messageIndex, layout->getLastCharacterIndex());
    this->setSelection(msgStart, msgEnd);
}

void ChannelView::enableScrolling(const QPointF &scrollStart)
{
    this->isScrolling_ = true;
    this->lastMiddlePressPosition_ = scrollStart;
    // The line below prevents a sudden jerk at the beginning
    this->currentMousePosition_ = scrollStart;

    this->scrollTimer_.start();

    if (!QGuiApplication::overrideCursor())
    {
        QGuiApplication::setOverrideCursor(this->cursors_.neutral);
    }
}

void ChannelView::disableScrolling()
{
    this->isScrolling_ = false;
    this->scrollTimer_.stop();
    QGuiApplication::restoreOverrideCursor();
}

void ChannelView::scrollUpdateRequested()
{
    const qreal dpi = this->devicePixelRatioF();
    const qreal delta = dpi * (this->currentMousePosition_.y() -
                               this->lastMiddlePressPosition_.y());
    const int cursorHeight = this->cursors_.neutral.pixmap().height();

    if (fabs(delta) <= cursorHeight * dpi)
    {
        /*
         * If within an area close to the initial position, don't do any
         * scrolling at all.
         */
        QGuiApplication::changeOverrideCursor(this->cursors_.neutral);
        return;
    }

    qreal offset;
    if (delta > 0)
    {
        QGuiApplication::changeOverrideCursor(this->cursors_.down);
        offset = delta - cursorHeight;
    }
    else
    {
        QGuiApplication::changeOverrideCursor(this->cursors_.up);
        offset = delta + cursorHeight;
    }

    // "Good" feeling multiplier found by trial-and-error
    const qreal multiplier(0.02);
    this->scrollBar_->offset(multiplier * offset);
}

void ChannelView::setInputReply(const MessagePtr &message)
{
    assertInGuiThread();

    if (message == nullptr || this->split_ == nullptr)
    {
        return;
    }

    auto chan = this->inferChannel(*message);
    if (!message->replyThread)
    {
        // Message did not already have a thread attached, try to find or create one
        auto *tc = dynamic_cast<TwitchChannel *>(chan.get());
        auto *kc = dynamic_cast<KickChannel *>(chan.get());

        if (tc)
        {
            tc->getOrCreateThread(message);
        }
        else if (kc)
        {
            kc->getOrCreateThread(message->id);
        }
        else
        {
            qCWarning(chatterinoCommon) << "Failed to create new reply thread";
            // Unable to create new reply thread.
            // TODO(dnsge): Should probably notify user?
            return;
        }
    }

    this->split_->setInputReply(message, chan);
}

void ChannelView::showReplyThreadPopup(const MessagePtr &message)
{
    if (message == nullptr || message->replyThread == nullptr)
    {
        return;
    }

    if (!this->split_)
    {
        qCWarning(chatterinoCommon)
            << "Tried to show reply thread popup but the "
               "channel view doesn't belong to a split.";
        return;
    }

    auto *popup =
        new ReplyThreadPopup(getSettings()->autoCloseThreadPopup, this->split_);

    popup->setThread(message->replyThread, this->inferChannel(*message));

    QPoint offset(int(150 * this->scale()), int(70 * this->scale()));
    popup->showAndMoveTo(QCursor::pos() - offset,
                         widgets::BoundsChecking::CursorPosition);
    popup->giveFocus(Qt::MouseFocusReason);
}

ChannelView::Context ChannelView::getContext() const
{
    return this->context_;
}

bool ChannelView::canReplyToMessages() const
{
    if (this->context_ == ChannelView::Context::ReplyThread ||
        this->context_ == ChannelView::Context::Search)
    {
        return false;
    }

    assert(this->channel_ != nullptr);

    auto chan = this->selectedChannel();
    if (!chan)
    {
        return false;
    }

    if (!chan->isTwitchOrKickChannel())
    {
        return false;
    }

    if (chan->getType() == Channel::Type::TwitchWhispers ||
        chan->getType() == Channel::Type::TwitchLive)
    {
        return false;
    }

    return true;
}

void ChannelView::setLinkInfoTooltip(LinkInfo *info)
{
    assert(info);

    if (this->pendingLinkInfo_ && this->pendingLinkInfo_ != info)
    {
        QObject::disconnect(this->pendingLinkInfo_, &LinkInfo::stateChanged,
                            this, &ChannelView::pendingLinkInfoStateChanged);
        this->pendingLinkInfo_.clear();
    }

    ImagePtr thumbnail;
    ImagePtr original;
    const int thumbnailSize = getSettings()->thumbnailSize;
    if (thumbnailSize > 0 && !imagepreview::wasDeleted(info->originalUrl()))
    {
        thumbnail = imagepreview::cachedUpload(info->originalUrl());
        if (!thumbnail)
        {
            thumbnail = info->thumbnail();
        }
        if (thumbnail && getSettings()->streamerModeHideLinkThumbnails &&
            getApp()->getStreamerMode()->isEnabled())
        {
            thumbnail = Image::fromResourcePixmap(getResources().streamerMode);
        }
        else
        {
            original = imagepreview::hoverOriginal(info->originalUrl(), thumbnail);
        }
    }

    const auto thumbnailPixels = qRound(thumbnailSize * this->devicePixelRatioF());
    this->tooltipWidget_->setOne({
        .image = thumbnail,
        .text = info->tooltip(),
        .customWidth = thumbnailPixels,
        .customHeight = thumbnailPixels,
        .linkPreview = true,
        .original = std::move(original),
    });

    if (info->isLoaded())
    {
        if (this->pendingLinkInfo_)
        {
            QObject::disconnect(info, &LinkInfo::stateChanged, this,
                                &ChannelView::pendingLinkInfoStateChanged);
            this->pendingLinkInfo_.clear();
        }
        return;
    }
    if (this->pendingLinkInfo_ == info)
    {
        return;
    }
    QObject::connect(info, &LinkInfo::stateChanged, this,
                     &ChannelView::pendingLinkInfoStateChanged);
    this->pendingLinkInfo_ = info;
}

void ChannelView::showHoveredLinkPreview()
{
    auto *info = this->hoveredLinkInfo_.data();
    // Leaving the link or the view already forgets it (leaveEvent/mouseMove).
    if (info == nullptr || !this->isVisible() ||
        !getSettings()->linkInfoTooltip)
    {
        return;
    }
    if (info->canResolve())
    {
        getApp()->getLinkResolver()->resolve(info);
    }
    this->setLinkInfoTooltip(info);
    this->tooltipWidget_->setWordWrap(true);
    this->tooltipWidget_->showNearCursor(this->hoveredLinkPos_);
}

void ChannelView::forgetHoveredLink()
{
    this->linkHoverTimer_.stop();
    this->hoveredLinkInfo_.clear();
    if (this->pendingLinkInfo_)
    {
        QObject::disconnect(this->pendingLinkInfo_, &LinkInfo::stateChanged,
                            this, &ChannelView::pendingLinkInfoStateChanged);
        this->pendingLinkInfo_.clear();
    }
}

void ChannelView::pendingLinkInfoStateChanged()
{
    if (!this->pendingLinkInfo_)
    {
        return;
    }
    this->setLinkInfoTooltip(this->pendingLinkInfo_.data());
}

void ChannelView::updateID()
{
    if (!this->underlyingChannel_)
    {
        // cannot update
        return;
    }

    std::size_t seed = 0;
    auto first = qHash(this->underlyingChannel_->getName());
    auto second = qHash(this->getFilterIds());

    boost::hash_combine(seed, first);
    boost::hash_combine(seed, second);
    boost::hash_combine(seed, this->underlyingChannel_->getType());

    this->id_ = seed;
}

ChannelView::ChannelViewID ChannelView::getID() const
{
    return this->id_;
}

}  // namespace chatterino
