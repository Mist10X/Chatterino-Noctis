// SPDX-FileCopyrightText: 2018 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "messages/layouts/MessageLayout.hpp"
#include "messages/layouts/PendingLayoutImages.hpp"

#include "messages/layouts/BanHistoryMarker.hpp"

#include "Application.hpp"
#include "common/UiLanguage.hpp"
#include "controllers/highlights/HighlightPhrase.hpp"
#include "messages/layouts/MessageLayoutContainer.hpp"
#include "messages/layouts/MessageLayoutContext.hpp"
#include "messages/layouts/MessageLayoutElement.hpp"
#include "providers/twitch/NoctisBadgeCatalog.hpp"
#include "messages/Message.hpp"
#include "messages/MessageElement.hpp"
#include "messages/Selection.hpp"
#include "providers/colors/ColorProvider.hpp"
#include "singletons/ImageUploader.hpp"
#include "singletons/Resources.hpp"
#include "singletons/Settings.hpp"
#include "singletons/StreamerMode.hpp"
#include "singletons/Theme.hpp"
#include "singletons/WindowManager.hpp"
#include "util/DebugCount.hpp"
#include "widgets/helper/ModerationChrome.hpp"

#include <QApplication>
#include <QDebug>
#include <QFontMetricsF>
#include <QPainter>
#include <QtGlobal>
#include <QThread>
#include <QtMath>

#include <algorithm>
#include <optional>

namespace chatterino {

namespace {

constexpr int SCROLLBAR_PADDING = 20;
constexpr int CLIENT_ICON_SIZE = 16;
constexpr int ACTION_GAP = 6;

class AutoModActionLayoutElement final : public TextLayoutElement
{
public:
    AutoModActionLayoutElement(MessageElement &source, const QFont &font,
                               float scale, QSizeF size, QString label)
        : TextLayoutElement(source, label, size, {}, FontStyle::ChatMediumBold,
                            MessageColor::Text, scale)
        , font_(font)
        , visibleLabel_(QFontMetricsF(font).elidedText(
              label, Qt::ElideRight,
              std::max(qreal(0), size.width() - 6 * scale)))
    {
        this->setLink(source.getLink());
        this->setTrailingSpace(false);
        this->setElidedText(this->visibleLabel_ != label);
    }

    void paint(QPainter &painter, const MessageColors &) override
    {
        using moderationchrome::Kind;
        const auto kind = this->getLink().type == Link::AutoModAllow
                              ? Kind::AutoModAllow : Kind::AutoModDeny;
        moderationchrome::paintPill(painter, this->getRect(), kind,
                                    this->visibleLabel_, this->font_, this->scale_,
                                    getTheme()->isLightTheme());
    }

private:
    QFont font_;
    QString visibleLabel_;
};

void addAutoModActions(MessageLayoutContainer &container, MessageElement *allow,
                       MessageElement *deny, qreal rightInset, float scale)
{
    const auto font =
        getApp()->getFonts()->getFont(FontStyle::ChatMediumBold, scale);
    const QFontMetricsF metrics(font);
    const auto height = std::max(24.0 * scale, metrics.height() + 6 * scale);
    const auto buttonWidth = [&](const QString &label) {
        return metrics.horizontalAdvance(label) + 16 * scale;
    };
    const auto addButton = [&](MessageElement &source, const QString &label,
                               qreal inset, bool trailingSpace) {
        const auto width = std::min(buttonWidth(label), container.remainingWidth() - inset);
        if (width > 0)
        {
            auto *button = new AutoModActionLayoutElement(
                source, font, scale, QSizeF(width, height), label);
            button->setTrailingSpace(trailingSpace);
            container.addTrailingAction(button, inset);
        }
    };
    const auto allowLabel = uiText("Allow");
    const auto denyLabel = uiText("Deny");
    const auto gap = std::max(qreal(ACTION_GAP * scale),
                              metrics.horizontalAdvance(QLatin1Char(' ')));
    const auto actionsWidth = (allow ? buttonWidth(allowLabel) : 0) +
        (deny ? buttonWidth(denyLabel) : 0) + (allow && deny ? gap : 0) + rightInset;
    if (!container.atStartOfLine() &&
        !container.canFitInlineTrailingAction(actionsWidth + gap))
    {
        container.breakLine();
    }
    if (allow && deny && container.fitsInLine(actionsWidth))
    {
        addButton(*allow, allowLabel, rightInset + gap + buttonWidth(denyLabel), true);
    }
    else if (allow)
    {
        addButton(*allow, allowLabel, rightInset, false);
        if (deny && !container.atStartOfLine())
        {
            container.breakLine();
        }
    }
    if (deny)
    {
        addButton(*deny, denyLabel, rightInset, false);
    }
}

using NoticeIcon = NoticeIconLayoutElement::Icon;

/// Moderation, chat modes and public event notices: a soft box and an icon.
std::optional<NoticeIcon> noticeKind(const Message &message)
{
    if (message.giftNotice)
    {
        return NoticeIcon::Gift;
    }
    using ChannelNotice = Message::ChannelNotice;
    switch (message.channelNotice)
    {
        case ChannelNotice::Prediction:
            return NoticeIcon::Prediction;
        case ChannelNotice::Poll:
            return NoticeIcon::Poll;
        case ChannelNotice::Pinned:
            return NoticeIcon::Pinned;
        case ChannelNotice::Unpinned:
            return NoticeIcon::Unpinned;
        case ChannelNotice::StreamLive:
            return NoticeIcon::StreamLive;
        case ChannelNotice::StreamOffline:
            return NoticeIcon::StreamOffline;
        case ChannelNotice::PredictionWon:
            return NoticeIcon::PredictionWon;
        case ChannelNotice::PredictionLost:
            return NoticeIcon::PredictionLost;
        case ChannelNotice::PredictionRefund:
            return NoticeIcon::PredictionRefund;
        case ChannelNotice::WatchStreak:
            return NoticeIcon::WatchStreak;
        case ChannelNotice::ModeratorAnniversary:
            return NoticeIcon::ModeratorAnniversary;
        case ChannelNotice::SevenTVEmoteAdded:
            return NoticeIcon::SevenTVEmoteAdded;
        case ChannelNotice::SevenTVEmoteRemoved:
            return NoticeIcon::SevenTVEmoteRemoved;
        case ChannelNotice::AutoModHeld:
            return NoticeIcon::AutoModHeld;
        case ChannelNotice::ModerationBan:
            return NoticeIcon::Ban;
        case ChannelNotice::ModerationTimeout:
            return NoticeIcon::Timeout;
        case ChannelNotice::ModerationUnban:
            return NoticeIcon::Unban;
        case ChannelNotice::ModerationUntimeout:
            return NoticeIcon::Untimeout;
        case ChannelNotice::ChatDateDivider:
        case ChannelNotice::None:
            break;
    }
    switch (message.roomMode)
    {
        case Message::RoomMode::Subscribers:
            return NoticeIcon::Subscribers;
        case Message::RoomMode::Slow:
            return NoticeIcon::Slow;
        case Message::RoomMode::Followers:
            return NoticeIcon::Followers;
        case Message::RoomMode::EmoteOnly:
            return NoticeIcon::EmoteOnly;
        case Message::RoomMode::UniqueChat:
            return NoticeIcon::UniqueChat;
        case Message::RoomMode::None:
            break;
    }
    const auto &flags = message.flags;
    if (flags.has(MessageFlag::LiveUpdatesAdd))
    {
        return NoticeIcon::EmoteAdded;
    }
    if (flags.has(MessageFlag::LiveUpdatesRemove))
    {
        return NoticeIcon::EmoteRemoved;
    }
    if (flags.has(MessageFlag::Subscription))
    {
        return NoticeIcon::Subscription;
    }
    if (flags.has(MessageFlag::Raid))
    {
        return NoticeIcon::Raid;
    }
    // Do not infer a connection status from ordinary chat text. Join and
    // server reconnect notices predate the explicit connection-state flags.
    if (flags.has(MessageFlag::DisconnectedMessage) ||
        (flags.has(MessageFlag::System) &&
         (message.messageText == u"Twitch Servers requested us to reconnect, reconnecting" ||
          message.messageText == uiText("Twitch Servers requested us to reconnect, reconnecting"))))
    {
        return NoticeIcon::ConnectionInterrupted;
    }
    if (flags.has(MessageFlag::ConnectedMessage) ||
        (flags.has(MessageFlag::System) &&
         (message.messageText == u"joined channel" ||
          message.messageText == uiText("joined channel"))))
    {
        return NoticeIcon::ConnectionReady;
    }
    // ModerationAction also includes unbans, chat modes and term-list changes.
    // Disabled marks the original chat text, not a punishment notice.
    if (flags.hasAny(MessageFlag::Untimeout, MessageFlag::ClearChat))
    {
        return std::nullopt;
    }
    if (flags.hasAny(MessageFlag::Deletion,
                     MessageFlag::AutoModOffendingMessage))
    {
        return NoticeIcon::Deletion;
    }
    if (flags.has(MessageFlag::Timeout))
    {
        // Bans and timeouts share the flag; only the text tells them apart.
        const auto &text = message.messageText;
        if (!text.contains(u"timed out") && text.contains(u"banned"))
        {
            return NoticeIcon::Ban;
        }
        return NoticeIcon::Timeout;
    }
    return std::nullopt;
}

QColor noticeColor(NoticeIcon kind)
{
    switch (kind)
    {
        case NoticeIcon::Ban:
            return {239, 68, 84};
        case NoticeIcon::Timeout:
            return {234, 179, 8};
        case NoticeIcon::Unban:
            return {99, 190, 145};
        case NoticeIcon::Untimeout:
            return {108, 183, 166};
        case NoticeIcon::Deletion:
            return {150, 150, 160};
        case NoticeIcon::EmoteAdded:
        case NoticeIcon::SevenTVEmoteAdded:
            return {94, 205, 151};
        case NoticeIcon::EmoteRemoved:
        case NoticeIcon::SevenTVEmoteRemoved:
            return {230, 105, 126};
        case NoticeIcon::Subscribers:
        case NoticeIcon::Slow:
        case NoticeIcon::Followers:
        case NoticeIcon::EmoteOnly:
        case NoticeIcon::UniqueChat:
            // chat modes: a muted purple
            return {157, 118, 230};
        case NoticeIcon::Gift:
            return {145, 132, 168};
        case NoticeIcon::Subscription:
            return {167, 135, 212};
        case NoticeIcon::Prediction:
            return {112, 144, 189};
        case NoticeIcon::Poll:
            return {94, 155, 151};
        case NoticeIcon::Raid:
            return {154, 137, 205};
        case NoticeIcon::ConnectionReady:
            // Noctis's blue-violet accent, without coloring the whole row.
            return {143, 151, 211};
        case NoticeIcon::ConnectionInterrupted:
            // Muted sand rather than the red/yellow moderation palette.
            return {181, 155, 126};
        case NoticeIcon::Pinned:
            return {168, 149, 204};
        case NoticeIcon::Unpinned:
        case NoticeIcon::StreamOffline:
            return {146, 150, 171};
        case NoticeIcon::StreamLive:
            return {133, 179, 163};
        case NoticeIcon::PredictionWon:
            return {146, 182, 148};
        case NoticeIcon::PredictionLost:
            return {198, 144, 153};
        case NoticeIcon::PredictionRefund:
            return {132, 164, 190};
        case NoticeIcon::WatchStreak:
            return {156, 145, 212};
        case NoticeIcon::ModeratorAnniversary:
            return {132, 181, 164};
        case NoticeIcon::AutoModHeld:
            return {224, 174, 95};
        case NoticeIcon::Mail:
            break;
    }
    return {};
}

std::optional<QColor> clientDetectionHighlightColor(
    Message::ClientDetectionStatus status,
    const MessagePreferences &preferences)
{
    if (!preferences.enableClientDetectionHighlight)
    {
        return std::nullopt;
    }

    switch (status)
    {
        case Message::ClientDetectionStatus::Web:
            return preferences.clientDetectionWebColor;
        case Message::ClientDetectionStatus::Android:
            return preferences.clientDetectionAndroidColor;
        case Message::ClientDetectionStatus::IOS:
            return preferences.clientDetectionIosColor;
        case Message::ClientDetectionStatus::MobileNew:
            return preferences.clientDetectionMobileNewColor;
        case Message::ClientDetectionStatus::Unknown:
        case Message::ClientDetectionStatus::Abnormal:
            return std::nullopt;
    }

    return std::nullopt;
}

QColor blendColors(const QColor &base, const QColor &apply)
{
    const qreal &alpha = apply.alphaF();
    QColor result;
    result.setRgbF(base.redF() * (1 - alpha) + apply.redF() * alpha,
                   base.greenF() * (1 - alpha) + apply.greenF() * alpha,
                   base.blueF() * (1 - alpha) + apply.blueF() * alpha);
    return result;
}

QColor platformTint(MessagePlatform platform)
{
    constexpr int a = 22;
    switch (platform)
    {
        case MessagePlatform::AnyOrTwitch:
            return {145, 70, 255, a};
        case MessagePlatform::YouTube:
            return {255, 0, 0, a};
        case MessagePlatform::Kick:
            return {83, 252, 24, a};
    }
    return Qt::transparent;
}
}  // namespace

MessageLayout::MessageLayout(MessagePtr message)
    : message_(std::move(message))
{
    DebugCount::increase(DebugObject::MessageLayout);
}

MessageLayout::~MessageLayout()
{
    this->deleteBuffer();
    DebugCount::decrease(DebugObject::MessageLayout);
}

const Message *MessageLayout::getMessage()
{
    return this->message_.get();
}

const MessagePtr &MessageLayout::getMessagePtr() const
{
    return this->message_;
}

int MessageLayout::getHeight() const
{
    return static_cast<int>(this->container_.getHeight());
}

int MessageLayout::getFirstLineHeight() const
{
    return this->container_.getFirstLineHeight();
}

int MessageLayout::getWidth() const
{
    return static_cast<int>(this->container_.getWidth());
}

int MessageLayout::getLayoutContentWidth() const
{
    return static_cast<int>(
        std::ceil(this->container_.getLayoutContentWidth()));
}

size_t MessageLayout::getLineCount() const
{
    return this->container_.getLineCount();
}

void MessageLayout::setBanHistoryMarker(qint64 count, bool reviewed)
{
    if (this->banCount_ == count && this->banHistoryReviewed_ == reviewed)
        return;
    this->banCount_ = count;
    this->banHistoryReviewed_ = reviewed;
    this->flags.set(MessageLayoutFlag::RequiresLayout);
    this->flags.set(MessageLayoutFlag::RequiresBufferUpdate);
}

bool MessageLayout::layout(const MessageLayoutContext &ctx,
                           bool shouldInvalidateBuffer)
{
    const auto images = PendingLayoutImages::take(this->pendingImages_);
    bool layoutRequired = images == PendingLayoutImages::Change::Layout;
    shouldInvalidateBuffer |= images == PendingLayoutImages::Change::Pixels;

    bool widthChanged = ctx.width != this->currentLayoutWidth_;
    layoutRequired |= widthChanged;
    this->currentLayoutWidth_ = ctx.width;

    const auto layoutGeneration = getApp()->getWindows()->getGeneration();
    if (this->layoutState_ != layoutGeneration)
    {
        layoutRequired = true;
        this->flags.set(MessageLayoutFlag::RequiresBufferUpdate);
        this->layoutState_ = layoutGeneration;
    }

    layoutRequired |= this->currentWordFlags_ != ctx.flags;
    this->currentWordFlags_ = ctx.flags;

    layoutRequired |= this->flags.has(MessageLayoutFlag::RequiresLayout);
    this->flags.unset(MessageLayoutFlag::RequiresLayout);

    bool scaleChanged = this->scale_ != ctx.scale ||
                        this->imageScale_ != ctx.imageScale ||
                        this->emoteScale_ != ctx.emoteScale ||
                        this->badgeScale_ != ctx.badgeScale ||
                        this->centerBadges_ != ctx.centerBadges;
    layoutRequired |= scaleChanged;
    this->scale_ = ctx.scale;
    this->imageScale_ = ctx.imageScale;
    this->emoteScale_ = ctx.emoteScale;
    this->badgeScale_ = ctx.badgeScale;
    this->centerBadges_ = ctx.centerBadges;

    if (!layoutRequired)
    {
        if (shouldInvalidateBuffer)
        {
            this->invalidateBuffer();
            return true;
        }
        return false;
    }

    qreal oldHeight = this->container_.getHeight();
    this->pendingImages_.reset();
    const auto collecting = PendingLayoutImages::collect(this->pendingImages_);
    this->actuallyLayout(ctx);
    if (widthChanged || this->container_.getHeight() != oldHeight)
    {
        this->deleteBuffer();
    }
    this->invalidateBuffer();

    return true;
}

void MessageLayout::actuallyLayout(const MessageLayoutContext &ctx)
{
#ifdef FOURTF
    this->layoutCount_++;
#endif

    auto messageFlags = this->message_->flags;
    if (messageFlags.hasAny(MessageFlag::LiveUpdatesAdd,
                            MessageFlag::LiveUpdatesRemove))
    {
        // The colored notice has its own bounds. The compact-chat emote
        // overlap must not extend past the notice's outline.
        messageFlags.set(MessageFlag::DisableCompactEmotes);
    }

    if (this->flags.has(MessageLayoutFlag::Expanded) ||
        (ctx.flags.has(MessageElementFlag::ModeratorTools) &&
         !this->message_->flags.has(MessageFlag::Disabled)))
    {
        messageFlags.unset(MessageFlag::Collapsed);
    }

    bool hideModerated = getSettings()->hideModerated;
    bool hideModerationActions = getSettings()->hideModerationActions;
    bool hideBlockedTermAutomodMessages =
        getSettings()->showBlockedTermAutomodMessages.getEnum() ==
        ShowModerationState::Never;
    bool hideReplies = !ctx.flags.has(MessageElementFlag::RepliedMessage);
    const bool hideGigantifyReward =
        this->message_->usesTwitchGigantifyPresentation();

    this->banHistoryMarker_.reset();
    const bool showBanMarker = this->banCount_ > 0 &&
        ctx.flags.has(MessageElementFlag::Username) && ctx.width >= 110 * this->scale_;
    const auto markerLabel = showBanMarker
        ? BanHistoryMarker::label(this->banCount_, this->banHistoryReviewed_) : QString{};
    const auto markerSize = showBanMarker
        ? BanHistoryMarker::size(markerLabel, this->scale_) : QSizeF(0, 0);
    const bool hasClientIcon =
        getSettings()->clientDetectionIcon &&
        this->message_->clientDetection != Message::ClientDetectionStatus::Unknown;
    const qreal markerInset = showBanMarker
        ? markerSize.width() + ACTION_GAP * this->scale_ : 0;
    const qreal rightInset = showBanMarker && hasClientIcon
        ? markerInset + (CLIENT_ICON_SIZE + ACTION_GAP) * this->scale_ : markerInset;
    this->container_.beginLayout(ctx.width, this->scale_, this->imageScale_,
                                 this->emoteScale_, this->badgeScale_,
                                 this->centerBadges_, messageFlags, rightInset);
    MessageElement *markerAuthor = nullptr;

    // the notice's icon goes right after the time
    // Held chat already includes the AutoMod badge.
    auto icon = this->message_->flags.has(MessageFlag::AutoModOffendingMessage)
                    ? std::nullopt
                    : noticeKind(*this->message_);
    LinkElement *postedLink = nullptr;
    const bool heldAutoMod =
        this->message_->flags.has(MessageFlag::AutoModOffendingMessageHeader);
    MessageElement *autoModAllow = nullptr;
    MessageElement *autoModDeny = nullptr;

    personal_badges::Slot noctisBadge;
    for (const auto &element : this->message_->elements)
    {
        if (hideModerated && this->message_->flags.has(MessageFlag::Disabled))
        {
            continue;
        }

        if (hideBlockedTermAutomodMessages &&
            this->message_->flags.has(MessageFlag::AutoModBlockedTerm))
        {
            continue;
        }

        if (this->message_->flags.has(MessageFlag::RestrictedMessage))
        {
            if (getApp()->getStreamerMode()->shouldHideRestrictedUsers())
            {
                continue;
            }
        }

        if (this->message_->flags.has(MessageFlag::ModerationAction))
        {
            if (hideModerationActions ||
                getApp()->getStreamerMode()->shouldHideModActions())
            {
                continue;
            }
        }

        if (hideReplies &&
            element->getFlags().has(MessageElementFlag::RepliedMessage))
        {
            continue;
        }

        if (hideGigantifyReward &&
            element->getFlags().has(MessageElementFlag::ChannelPointReward))
        {
            continue;
        }

        if (heldAutoMod)
        {
            const auto linkType = element->getLink().type;
            if (linkType == Link::AutoModAllow || linkType == Link::AutoModDeny)
            {
                const auto flags = element->getFlags();
                if (element->exhaustiveFlags ? ctx.flags.hasAll(flags) : ctx.flags.hasAny(flags))
                {
                    auto *&action = linkType == Link::AutoModAllow ? autoModAllow : autoModDeny;
                    action = element.get();
                }
                continue;
            }
        }

        if (icon && element->getFlags().hasAny(ctx.flags) &&
            (*icon != NoticeIcon::Subscription ||
             this->message_->flags.has(MessageFlag::System) ||
             (ctx.flags.has(MessageElementFlag::SubscriptionHeader) &&
              element->getFlags().has(MessageElementFlag::SubscriptionHeader))) &&
            (*icon != NoticeIcon::WatchStreak ||
             this->message_->flags.has(MessageFlag::System) ||
             (ctx.flags.has(MessageElementFlag::WatchStreakHeader) &&
              element->getFlags().has(MessageElementFlag::WatchStreakHeader))) &&
            dynamic_cast<TimestampElement *>(element.get()) == nullptr)
        {
            auto color = noticeColor(*icon);
            const qreal side = 14.0 * this->scale_;
            this->container_.addElement(new NoticeIconLayoutElement(
                *element, *icon, color, QSizeF(side, side), this->scale_));
            icon.reset();
        }

        if (!element->getFlags().hasAny({MessageElementFlag::Username,
                                          MessageElementFlag::BadgeChatterino}) ||
            !noctisBadge.handle(*element, this->container_, ctx))
        {
            element->addToContainer(this->container_, ctx);
        }
        if (showBanMarker && !markerAuthor && element->getFlags().has(MessageElementFlag::Username))
        {
            const auto link = element->getLink();
            if (link.type == Link::UserInfo &&
                link.value.compare(this->message_->loginName, Qt::CaseInsensitive) == 0)
                markerAuthor = element.get();
        }
        if (!postedLink && element->getFlags().has(MessageElementFlag::Text) &&
            element->getFlags().hasNone(MessageElementFlag::RepliedMessage))
        {
            postedLink = dynamic_cast<LinkElement *>(element.get());
        }
    }

    if (postedLink && ctx.flags.has(MessageElementFlag::Text) &&
        !this->message_->loginName.isEmpty() &&
        this->message_->platform == MessagePlatform::AnyOrTwitch)
    {
        auto *uploader = getApp()->getImageUploader();
        if (uploader && !uploader->deletableImages(*this->message_).isEmpty())
        {
            const auto side = 20 * this->scale_;
            auto *action = new NoticeIconLayoutElement(
                *postedLink, NoticeIconLayoutElement::Icon::Deletion,
                ctx.messageColors.systemText, QSizeF(side, side), this->scale_);
            action->setLink({Link::DeleteUploadedImage, {}});
            action->setTrailingSpace(false);
            const auto inset = hasClientIcon && !showBanMarker
                                   ? (CLIENT_ICON_SIZE + SCROLLBAR_PADDING)
                                   : ACTION_GAP;
            this->container_.addTrailingAction(action, inset * this->scale_);
        }
    }

    if (autoModAllow || autoModDeny)
    {
        const auto inset = hasClientIcon && !showBanMarker
                               ? (CLIENT_ICON_SIZE + SCROLLBAR_PADDING)
                               : ACTION_GAP;
        addAutoModActions(this->container_, autoModAllow, autoModDeny,
                          inset * this->scale_, this->scale_);
    }

    if (this->height_ != this->container_.getHeight())
    {
        this->deleteBuffer();
    }

    this->container_.endLayout();
    this->height_ = this->container_.getHeight();
    if (markerAuthor && this->container_.getLineCount() != 0)
    {
        auto marker = std::make_unique<BanHistoryMarker>(
            *markerAuthor, markerLabel, this->banCount_ >= 4, this->scale_);
        marker->setLink({Link::BanHistory, this->message_->userID});
        marker->setPosition({ctx.width - ACTION_GAP * this->scale_ - markerSize.width(),
                             this->container_.getLastLineCenter() - markerSize.height() / 2});
        this->banHistoryMarker_ = std::move(marker);
    }
    this->flags.unset(MessageLayoutFlag::Collapsed);
    if (this->container_.isCollapsed())
    {
        this->flags.set(MessageLayoutFlag::Collapsed);
    }
}

void MessageLayout::paint(const MessagePaintContext &ctx,
                          AnimationRegions *animations)
{
    QPixmap *pixmap = this->ensureBuffer(ctx.painter, ctx.canvasWidth,
                                         ctx.messageColors.hasTransparency);

    if (!this->bufferValid_)
    {
        if (ctx.messageColors.hasTransparency)
        {
            pixmap->fill(Qt::transparent);
        }
        const auto collecting = PendingLayoutImages::collect(this->pendingImages_);
        this->updateBuffer(pixmap, ctx);
    }

    ctx.painter.drawPixmap(QPoint{0, ctx.y}, *pixmap);

    this->container_.paintAnimatedElements(ctx.painter, ctx.y, ctx.isCollapsed,
                                           animations);

    if (this->message_->flags.has(MessageFlag::Disabled))
    {
        ctx.painter.fillRect(
            QRect{
                0,
                ctx.y,
                pixmap->width(),
                pixmap->height(),
            },
            ctx.messageColors.disabled);
    }

    if (this->message_->flags.has(MessageFlag::RecentMessage) &&
        ctx.preferences.fadeMessageHistory)
    {
        ctx.painter.fillRect(
            QRect{
                0,
                ctx.y,
                pixmap->width(),
                pixmap->height(),
            },
            ctx.messageColors.disabled);
    }

    if (!ctx.isMentions &&
        ((this->message_->flags.has(MessageFlag::RedeemedChannelPointReward) &&
          !this->message_->usesTwitchGigantifyPresentation()) ||
         this->message_->flags.has(MessageFlag::RedeemedHighlight)) &&
        ctx.preferences.enableRedeemedHighlight)
    {
        ctx.painter.fillRect(
            QRect{
                0,
                ctx.y,
                static_cast<int>(this->scale_ * 4),
                pixmap->height(),
            },
            *ColorProvider::instance().color(ColorType::RedeemedHighlight));
    }

    if (!ctx.selection.isEmpty())
    {
        this->container_.paintSelection(ctx.painter, ctx.messageIndex,
                                        ctx.selection, ctx.y);
    }

    if (ctx.preferences.separateMessages)
    {
        ctx.painter.fillRect(
            QRectF{
                0.0,
                static_cast<qreal>(ctx.y),
                static_cast<qreal>(ctx.canvasWidth),
                1.0,
            },
            ctx.messageColors.messageSeperator);
    }

    if (ctx.isLastReadMessage)
    {
        QColor color;
        if (ctx.preferences.lastMessageColor.isValid())
        {
            color = ctx.preferences.lastMessageColor;
        }
        else
        {
            color = ctx.isWindowFocused
                        ? ctx.messageColors.focusedLastMessageLine
                        : ctx.messageColors.unfocusedLastMessageLine;
        }

        QBrush brush(color, ctx.preferences.lastMessagePattern);

        ctx.painter.fillRect(
            QRectF{
                0,
                ctx.y + this->container_.getHeight() - 1,
                static_cast<qreal>(pixmap->width()),
                1,
            },
            brush);
    }

    this->bufferValid_ = true;
}

QPixmap *MessageLayout::ensureBuffer(QPainter &painter, qreal width, bool clear)
{
    const auto dpr = painter.device()->devicePixelRatioF();
    const QSize pixels(qCeil(width * dpr), qCeil(this->container_.getHeight() * dpr));
    if (this->buffer_ && this->buffer_->size() == pixels &&
        qFuzzyCompare(this->buffer_->devicePixelRatioF(), dpr))
    {
        return this->buffer_.get();
    }

    this->deleteBuffer();
    this->buffer_ = std::make_unique<QPixmap>(pixels);
    this->buffer_->setDevicePixelRatio(dpr);

    if (clear)
    {
        this->buffer_->fill(Qt::transparent);
    }

    this->bufferValid_ = false;
    DebugCount::increase(DebugObject::MessageDrawingBuffer);
    return this->buffer_.get();
}

void MessageLayout::updateBuffer(QPixmap *buffer,
                                 const MessagePaintContext &ctx)
{
    if (buffer->isNull())
    {
        return;
    }

    QPainter painter(buffer);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);

    QColor backgroundColor = [&] {
        if (ctx.preferences.alternateMessages &&
            this->flags.has(MessageLayoutFlag::AlternateBackground))
        {
            return ctx.messageColors.alternateBg;
        }

        return ctx.messageColors.regularBg;
    }();

    const bool autoModHold = this->message_->flags.hasAny(
        MessageFlag::AutoModOffendingMessage, MessageFlag::AutoModOffendingMessageHeader) ||
        this->message_->channelNotice == Message::ChannelNotice::AutoModHeld;
    if (autoModHold)
    {
        auto tint = noticeColor(NoticeIcon::AutoModHeld);
        tint.setAlpha(58);
        if (ctx.preferences.enableAutomodHighlight)
        {
            const auto &configured =
                *ctx.colorProvider.color(ColorType::AutomodHighlight);
            // Older profiles may store the original default explicitly.
            if (configured != HighlightPhrase::FALLBACK_AUTOMOD_HIGHLIGHT_COLOR)
            {
                tint = configured;
            }
        }
        backgroundColor = blendColors(backgroundColor, tint);
    }
    else if (this->message_->flags.has(MessageFlag::FirstMessage) &&
             ctx.preferences.enableFirstMessageHighlight)
    {
        backgroundColor = blendColors(
            backgroundColor,
            *ctx.colorProvider.color(ColorType::FirstMessageHighlight));
    }
    else if (this->message_->flags.has(MessageFlag::WatchStreak) &&
             ctx.preferences.enableWatchStreakHighlight)
    {
        backgroundColor = blendColors(
            backgroundColor, *ctx.colorProvider.color(ColorType::WatchStreak));
    }
    else if ((this->message_->flags.has(MessageFlag::Highlighted) ||
              this->message_->flags.has(MessageFlag::HighlightedWhisper)) &&
             !this->flags.has(MessageLayoutFlag::IgnoreHighlights))
    {
        assert(this->message_->highlightColor);
        if (this->message_->highlightColor)
        {
            backgroundColor =
                blendColors(backgroundColor, *this->message_->highlightColor);
        }
    }
    else if (this->message_->flags.has(MessageFlag::Announcement) &&
             ctx.preferences.enableAnnouncementHighlight)
    {
        backgroundColor = blendColors(
            backgroundColor,
            *ctx.colorProvider.color(colorTypeFromHelixAnnouncementColor(
                this->message_->announcementColor,
                ctx.preferences.enableColoredAnnouncementHighlight)));
    }
    else if (this->message_->flags.has(MessageFlag::Subscription) &&
             !this->message_->giftNotice &&
             !this->message_->flags.has(MessageFlag::System) &&
             ctx.preferences.enableSubHighlight)
    {
        backgroundColor = blendColors(
            backgroundColor, *ctx.colorProvider.color(ColorType::Subscription));
    }
    else if (this->message_->flags.has(MessageFlag::Follow) &&
             ctx.preferences.enableFollowHighlight)
    {
        backgroundColor = blendColors(
            backgroundColor, *ctx.colorProvider.color(ColorType::Follow));
    }
    else if ((this->message_->flags.has(MessageFlag::RedeemedHighlight) ||
              (this->message_->flags.has(
                   MessageFlag::RedeemedChannelPointReward) &&
               !this->message_->usesTwitchGigantifyPresentation())) &&
             ctx.preferences.enableRedeemedHighlight)
    {
        backgroundColor =
            blendColors(backgroundColor,
                        *ctx.colorProvider.color(ColorType::RedeemedHighlight));
    }
    else if (this->message_->flags.has(MessageFlag::ChatWarning) &&
             ctx.preferences.enableAutomodHighlight)
    {
        backgroundColor =
            blendColors(backgroundColor,
                        *ctx.colorProvider.color(ColorType::AutomodHighlight));
    }
    else if (this->message_->flags.has(MessageFlag::AutoMod) ||
             this->message_->flags.has(MessageFlag::LowTrustUsers))
    {
        backgroundColor = QColor("#404040");
    }
    else if (this->message_->flags.has(MessageFlag::Debug))
    {
        backgroundColor = QColor("#4A273D");
    }
    else if (const auto clientColor = clientDetectionHighlightColor(
                 this->message_->clientDetection, ctx.preferences))
    {
        backgroundColor = blendColors(backgroundColor, *clientColor);
    }
    else if (this->message_->flags.has(MessageFlag::UncategorizedNotification) &&
             !this->message_->giftNotice)
    {
        // TODO: Give this a better/its own color :-)
        backgroundColor = blendColors(
            backgroundColor, *ctx.colorProvider.color(ColorType::Subscription));
    }

    if (ctx.tintByPlatform)
    {
        backgroundColor = blendColors(backgroundColor,
                                      platformTint(this->message_->platform));
    }

    std::optional<QPixmap> clientDetectionIcon = {};

    if (getSettings()->clientDetectionIcon)
    {
        auto resources = getResources();

        switch (this->message_->clientDetection)
        {
            using enum Message::ClientDetectionStatus;
            case Webchat: {
                clientDetectionIcon = resources.chat.twitch;
                break;
            }
            case Android: {
                clientDetectionIcon = resources.chat.android;
                break;
            }
            case IOS: {
                clientDetectionIcon = resources.chat.ios;
                break;
            }
            case MobileNew: {
                clientDetectionIcon = resources.chat.mobile;
                break;
            }

            case Unknown:
            case Abnormal:
                break;
        }
    }

    painter.fillRect(buffer->rect(), backgroundColor);

    if (getSettings()->clientDetectionIcon && clientDetectionIcon.has_value())
    {
        const qreal size = CLIENT_ICON_SIZE * this->scale_;
        const qreal right = this->banHistoryMarker_
            ? this->banHistoryMarker_->getRect().left() - ACTION_GAP * this->scale_
            : buffer->rect().right() - SCROLLBAR_PADDING * this->scale_;
        const int left = int(right - size);
        const int top = this->banHistoryMarker_
            ? int(this->container_.getLastLineCenter() - size / 2)
            : int((buffer->height() - size) / 2);

        painter.drawPixmap(QRect(left, top, int(size), int(size)),
                           clientDetectionIcon.value());
    }

    if (this->message_->flags.has(MessageFlag::Whisper) &&
        this->container_.getLineCount() != 0)
    {
        // A whisper is a card across the chat's width.
        const qreal s = this->scale_;
        auto box = this->container_.getContentBounds().adjusted(-5 * s, -2 * s,
                                                                5 * s, 2 * s);
        box.setLeft(std::max(box.left(), qreal(s)));
        box.setRight(
            std::max(box.right(), this->container_.getWidth() - 4 * s));
        box.setTop(std::max(box.top(), qreal(0.5)));
        box.setBottom(
            std::min(box.bottom(), this->container_.getHeight() - 0.5));
        const bool light = this->message_->flags.has(MessageFlag::Whisper) &&
                           getApp()->getThemes()->isLightTheme();
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(
            QPen(light ? QColor(0, 0, 0, 40) : QColor(255, 255, 255, 26), 1.0));
        painter.setBrush(light ? QColor(120, 90, 200, 14)
                               : QColor(168, 132, 242, 16));
        painter.drawRoundedRect(box, 7 * s, 7 * s);
        painter.restore();
    }

    if (const auto kind = noticeKind(*this->message_);
        kind && !autoModHold && this->container_.getLineCount() != 0)
    {
        // A soft rounded box around just the visible text, drawn under it.
        const qreal padX = 3.0 * this->scale_;
        const qreal padY = 1.0 * this->scale_;
        const bool hasComment = !this->message_->flags.has(MessageFlag::System);
        auto box = this->container_.getContentBounds();
        if (hasComment &&
            ((kind == NoticeIcon::Subscription &&
              this->container_.getContentBounds(MessageElementFlag::SubscriptionHeader).isEmpty()) ||
             (kind == NoticeIcon::WatchStreak &&
              this->container_.getContentBounds(MessageElementFlag::WatchStreakHeader).isEmpty())))
        {
            // A hidden event header must not style the ordinary chat text.
            box = {};
        }
        if (!box.isEmpty())
        {
            box = box.adjusted(-padX, -padY, padX, padY);
        }
        box.setLeft(std::max(box.left(), qreal(this->scale_)));
        box.setTop(std::max(box.top(), qreal(0.5)));
        box.setBottom(
            std::min(box.bottom(), this->container_.getHeight() - 0.5));
        if (box.width() > 0 && box.height() > 0)
        {
            auto fill = noticeColor(*kind);
            auto edge = fill;
            const bool channelEvent =
                (this->message_->channelNotice != Message::ChannelNotice::None &&
                 this->message_->channelNotice != Message::ChannelNotice::ModerationBan &&
                 this->message_->channelNotice != Message::ChannelNotice::ModerationTimeout) ||
                kind == NoticeIcon::Raid || kind == NoticeIcon::EmoteAdded ||
                kind == NoticeIcon::EmoteRemoved;
            const bool connection = kind == NoticeIcon::ConnectionReady ||
                                    kind == NoticeIcon::ConnectionInterrupted;
            const bool emoteEvent = this->message_->flags.hasAny(
                MessageFlag::LiveUpdatesAdd, MessageFlag::LiveUpdatesRemove);
            fill.setAlpha(kind == NoticeIcon::Gift ? 10
                                : emoteEvent ? 46 : (connection ? 30 : (channelEvent ? 18 : 26)));
            edge.setAlpha(kind == NoticeIcon::Gift ? 35
                                : emoteEvent ? 145 : (connection ? 108 : (channelEvent ? 65 : 90)));
            const qreal radius = (connection ? 5.0 : 4.0) * this->scale_;
            painter.save();
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(QPen(edge, 1.0));
            painter.setBrush(fill);
            painter.drawRoundedRect(box, radius, radius);
            painter.restore();
        }
    }

    this->container_.paintElements(painter, ctx);
    if (this->banHistoryMarker_)
        this->banHistoryMarker_->paint(painter, ctx.messageColors);

#ifdef FOURTF

    painter.setPen(QColor(255, 0, 0));
    painter.drawRect(buffer->rect().x(), buffer->rect().y(),
                     buffer->rect().width() - 1, buffer->rect().height() - 1);

    QTextOption option;
    option.setAlignment(Qt::AlignRight | Qt::AlignTop);

    painter.drawText(QRectF(1, 1, this->container_.getWidth() - 3, 1000),
                     QString::number(this->layoutCount_) + ", " +
                         QString::number(++this->bufferUpdatedCount_),
                     option);
#endif
}

void MessageLayout::invalidateBuffer()
{
    this->bufferValid_ = false;
}

void MessageLayout::deleteBuffer()
{
    if (this->buffer_ != nullptr)
    {
        DebugCount::decrease(DebugObject::MessageDrawingBuffer);

        this->buffer_ = nullptr;
    }
}

void MessageLayout::deleteCache()
{
    this->deleteBuffer();

#ifdef XD
    this->container_.clear();
#endif
}

const MessageLayoutElement *MessageLayout::getElementAt(QPointF point) const
{
    if (this->banHistoryMarker_ && this->banHistoryMarker_->getRect().contains(point))
        return this->banHistoryMarker_.get();
    return this->container_.getElementAt(point);
}

std::pair<int, int> MessageLayout::getWordBounds(
    const MessageLayoutElement *hoveredElement, QPointF relativePos) const
{
    if (hoveredElement->getWordId() != -1)
    {
        return this->container_.getWordBounds(hoveredElement);
    }

    const auto wordStart = this->getSelectionIndex(relativePos) -
                           hoveredElement->getMouseOverIndex(relativePos);
    const auto selectionLength = hoveredElement->getSelectionIndexCount();
    const auto length = hoveredElement->hasTrailingSpace() ? selectionLength - 1
                                                           : selectionLength;

    return {wordStart, wordStart + length};
}

size_t MessageLayout::getLastCharacterIndex() const
{
    return this->container_.getLastCharacterIndex();
}

size_t MessageLayout::getFirstMessageCharacterIndex() const
{
    return this->container_.getFirstMessageCharacterIndex();
}

size_t MessageLayout::getSelectionIndex(QPointF position) const
{
    return this->container_.getSelectionIndex(position);
}

void MessageLayout::addSelectionText(QString &str, uint32_t from, uint32_t to,
                                     CopyMode copymode)
{
    this->container_.addSelectionText(str, from, to, copymode);
}

}  // namespace chatterino
