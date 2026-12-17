// SPDX-License-Identifier: MIT

#include "widgets/helper/PublicBanHistoryWidget.hpp"

#include "Application.hpp"
#include "common/UiLanguage.hpp"
#include "messages/layouts/MessageLayoutElement.hpp"
#include "singletons/Fonts.hpp"
#include "widgets/helper/BanAutoModContext.hpp"
#include "widgets/helper/ChannelAvatarLabel.hpp"
#include "widgets/helper/UsercardChrome.hpp"

#include <QDateTime>
#include <QFontDatabase>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QScrollArea>
#include <QResizeEvent>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace chatterino {
namespace {

QCursor banPreviewResizeCursor(qreal dpr)
{
    constexpr int size = 24;
    QPixmap pixmap(qRound(size * dpr), qRound(size * dpr));
    pixmap.setDevicePixelRatio(dpr);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    const QPolygonF up{{8, 7.5}, {12, 3.5}, {16, 7.5}};
    const QPolygonF down{{8, 16.5}, {12, 20.5}, {16, 16.5}};
    const auto draw = [&](const QColor &color, qreal weight) {
        painter.setPen(QPen(color, weight, Qt::SolidLine, Qt::RoundCap,
                            Qt::RoundJoin));
        painter.drawPolyline(up);
        painter.drawPolyline(down);
        painter.drawLine(QPointF(6.5, 12), QPointF(17.5, 12));
    };
    draw(QColor("#171320"), 4.5);
    draw(QColor("#d9c5ff"), 2);
    painter.end();
    return QCursor(pixmap);
}

using BanStatus = noctis::PublicBanHistoryStatus;

QLabel *wrappedLabel(QWidget *parent, const char *name = nullptr)
{
    auto *label = new QLabel(parent);
    if (name)
        label->setObjectName(QString::fromLatin1(name));
    label->setWordWrap(true);
    label->setTextFormat(Qt::PlainText);
    auto policy = label->sizePolicy();
    policy.setHorizontalPolicy(QSizePolicy::Ignored);
    label->setSizePolicy(policy);
    return label;
}

void setOptionalText(QLabel *label, const QString &text)
{
    if (label->text() != text)
        label->setText(text);
    label->setVisible(!text.isEmpty());
}

class ChannelBanHeading final : public QWidget
{
public:
    ChannelBanHeading(QLabel *channel, ChannelAvatarLabel *avatar, QToolButton *count,
                      QWidget *parent)
        : QWidget(parent)
        , channel_(channel)
        , avatar_(avatar)
        , count_(count)
        , layout_(new QGridLayout(this))
    {
        this->setObjectName("UsercardBanChannelHeading");
        this->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        this->layout_->setContentsMargins(0, 0, 0, 0);
        this->layout_->setHorizontalSpacing(5);
        this->layout_->setVerticalSpacing(2);
        this->layout_->setColumnStretch(1, 1);
        this->layout_->addWidget(avatar, 0, 0, Qt::AlignTop);
        this->layout_->addWidget(channel, 0, 1);
        if (count)
            this->layout_->addWidget(count, 0, 2, Qt::AlignTop);
    }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QWidget::resizeEvent(event);
        if (!this->count_)
            return;
        const int inlineWidth = this->avatar_->sizeHint().width() +
            this->channel_->fontMetrics().horizontalAdvance(this->channel_->text()) +
            this->count_->sizeHint().width() + 2 * this->layout_->horizontalSpacing();
        const bool stacked = inlineWidth > event->size().width();
        if (stacked == this->stacked_)
            return;
        this->stacked_ = stacked;
        this->layout_->removeWidget(this->count_);
        this->layout_->addWidget(this->count_, stacked ? 1 : 0, stacked ? 1 : 2,
                                 Qt::AlignLeft | Qt::AlignTop);
    }

private:
    QLabel *channel_;
    ChannelAvatarLabel *avatar_;
    QToolButton *count_;
    QGridLayout *layout_;
    bool stacked_ = false;
};

QString timestamp(qint64 atMs)
{
    return QDateTime::fromMSecsSinceEpoch(atMs).toString(
        QStringLiteral("dd.MM.yyyy HH:mm"));
}

QColor banColor(bool light, bool resolved)
{
    return resolved ? QColor(light ? "#236a53" : "#86d6b0")
                    : QColor(light ? "#a8273e" : "#ff8899");
}

QFont banCardFont(float scale)
{
    auto font = getApp()->getFonts()->getFont(FontStyle::ChatMedium, scale);
    font.setStyleName({});
    if (font.pointSizeF() > 0)
        font.setPointSizeF(std::max(7.5, font.pointSizeF() * 0.84));
    else if (font.pixelSize() > 0)
        font.setPixelSize(std::max(10, qRound(font.pixelSize() * 0.84)));
    font.setWeight(std::max(QFont::DemiBold, font.weight()));
    if (font.family().compare(QStringLiteral("Noctis Montserrat"), Qt::CaseInsensitive) == 0)
    {
        const bool bold = font.weight() >= QFont::Bold;
        for (const auto &style : QFontDatabase::styles(font.family()))
        {
            auto face = style.toLower();
            face.remove(u' ');
            face.remove(u'-');
            if (face == (bold ? QStringLiteral("bold") : QStringLiteral("semibold")) ||
                (!bold && face == QStringLiteral("demibold")))
            {
                font.setStyleName(style);
                break;
            }
        }
    }
    return font;
}

void setBanIcon(QLabel *icon, bool light, float scale)
{
    const int size = qRound(14.F * scale);
    const auto ratio = icon->devicePixelRatioF();
    QPixmap pixmap(qRound(size * ratio), qRound(size * ratio));
    pixmap.setDevicePixelRatio(ratio);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    NoticeIconLayoutElement::paintIcon(
        painter, NoticeIconLayoutElement::Icon::Ban,
        banColor(light, icon->property("resolvedBan").toBool()),
        QRectF(0, 0, size, size));
    painter.end();
    icon->setPixmap(pixmap);
    icon->setFixedSize(size, size);
}

}  // namespace

PublicBanHistoryWidget::PublicBanHistoryWidget(QWidget *parent)
    : QWidget(parent)
{
    this->setObjectName("UsercardBanHistory");
    auto *page = new QVBoxLayout(this);
    page->setContentsMargins(0, 0, 0, 0);
    page->setSpacing(0);
    this->total_ = new QToolButton(this);
    this->total_->setObjectName("UsercardBanTotal");
    this->total_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    this->total_->setCursor(Qt::PointingHandCursor);
    this->total_->setIconSize({12, 12});
    this->total_->setText(uiText("Bans"));
    this->total_->hide();
    page->addWidget(this->total_, 0, Qt::AlignHCenter);
    connect(this->total_, &QToolButton::clicked, this, [this] {
        this->setCollapsed(!this->collapsed_);
    });

    auto *scroll = new QScrollArea(this);
    this->scroll_ = scroll;
    scroll->setMinimumSize(0, 0);
    scroll->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored);
    scroll->setObjectName("UsercardBanScroll");
    scroll->viewport()->setObjectName("UsercardBanViewport");
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    page->addWidget(scroll, 1);
    auto *content = new QWidget;
    content->setObjectName("UsercardBanContent");
    auto *contentLayout = new QVBoxLayout(content);
    contentLayout->setSizeConstraint(QLayout::SetMinimumSize);
    contentLayout->setContentsMargins(10, 8, 10, 8);
    contentLayout->setSpacing(6);
    this->accessStatus_ = wrappedLabel(content, "UsercardBanAccessStatus");
    this->pageStatus_ = wrappedLabel(content, "UsercardBanHistoryStatus");
    contentLayout->addWidget(this->accessStatus_);
    this->rows_ = new QVBoxLayout;
    this->rows_->setSpacing(6);
    contentLayout->addLayout(this->rows_);
    contentLayout->addWidget(this->pageStatus_);
    contentLayout->addStretch();
    scroll->setWidget(content);
    this->footer_ = new QWidget(this);
    auto *footer = new QHBoxLayout(this->footer_);
    footer->setContentsMargins(10, 5, 10, 8);
    this->progress_ = wrappedLabel(this, "UsercardBanChannelProgress");
    footer->addWidget(this->progress_, 1);
    this->moreButton_ = new QToolButton(this);
    this->moreButton_->setObjectName("UsercardMoreBanHistory");
    this->moreButton_->setToolButtonStyle(Qt::ToolButtonTextOnly);
    this->moreButton_->setCursor(Qt::PointingHandCursor);
    footer->addWidget(this->moreButton_);
    page->addWidget(this->footer_);
    this->divider_ = new QWidget(this);
    this->divider_->setObjectName("UsercardBanDivider");
    this->divider_->setFixedHeight(8);
    this->divider_->installEventFilter(this);
    this->divider_->hide();
    page->addWidget(this->divider_);
    this->clear();
}

QToolButton *PublicBanHistoryWidget::moreButton() const
{
    return this->moreButton_;
}

void PublicBanHistoryWidget::updateTheme(bool light, float scale)
{
    this->light_ = light;
    this->scale_ = scale;
    const auto colors = usercardChrome::palette(light);
    const auto unresolved = banColor(light, false).name();
    const auto resolved = banColor(light, true).name();
    const auto compact = banCardFont(scale);
    this->setFont(compact);
    this->setStyleSheet(QStringLiteral(
        "QWidget#UsercardBanHistory, QScrollArea#UsercardBanScroll, "
        "QWidget#UsercardBanViewport, QWidget#UsercardBanContent { background: %1; }"
        "QLabel { color: %3; background: transparent; }"
        "QWidget#UsercardBanDivider { background: transparent; border-bottom: 2px solid %7; }"
        "QWidget#UsercardBanDivider:enabled:hover { border-bottom-color: %8; }"
        "QToolButton#UsercardBanTotal { background: %6; color: %2; border: 1px solid %7;"
        " border-radius: 6px; padding: 2px 9px; margin-top: 4px; }"
        "QToolButton#UsercardBanTotal:hover { border-color: %8; }"
        "QLabel#UsercardBanChannel { color: %10; }"
        "QLabel#UsercardBanContext[hasContext=true] { color: %2; }"
        "QFrame#UsercardBanHistoryCard { border: 1px solid rgba(239,68,84,86); "
        "background: rgba(239,68,84,24); border-radius: 8px; }"
        "QFrame#UsercardBanHistoryCard[resolvedBan=true] { border-color: rgba(108,192,154,92); "
        "background: rgba(108,192,154,27); }"
        "QLabel[banAccent=true] { color: %4; }"
        "QLabel[banAccent=true][resolvedBan=true] { color: %5; }"
        "QToolButton#UsercardMoreBanHistory { background: %6; color: %2; "
        "border: 1px solid %7; border-radius: 6px; padding: 4px 8px; }"
        "QToolButton#UsercardMoreBanHistory:hover, QToolButton#UsercardMoreBanHistory:focus "
        "{ border-color: %8; }"
        "QToolButton#UsercardMoreBanHistory:disabled { color: %3; }"
        "QScrollBar:vertical { background: transparent; width: 7px; margin: 2px 0; border: 0; }"
        "QScrollBar::handle:vertical { background: %9; min-height: 24px; border-radius: 3px; }"
        "QScrollBar::handle:vertical:disabled { background: transparent; }"
        "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }"
        "QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: none; }")
        .arg(colors.messages, colors.foreground, colors.muted, unresolved, resolved,
             colors.panel, colors.border, colors.accent, colors.scroll,
             light ? QStringLiteral("#3d2a6b") : QStringLiteral("#ddd3f7")));
    for (auto *label : this->findChildren<QLabel *>())
        label->setFont(compact);
    for (auto *label : this->findChildren<QLabel *>("BanAutoModContext"))
        styleBanAutoModContext(label, light);
    for (auto *button : this->findChildren<QToolButton *>())
    {
        button->setFont(compact);
        if (auto *chip = dynamic_cast<ChannelBanButton *>(button))
            chip->updatePalette(light);
    }
    for (auto *panel : this->findChildren<QWidget *>("ChannelBanTimeline"))
        styleChannelBanTimeline(panel, light);
    for (auto *icon : this->findChildren<QLabel *>("UsercardBanIcon"))
        setBanIcon(icon, light, scale);
    this->updateCompactHeight();
}

void PublicBanHistoryWidget::setTotalText(const QString &text)
{
    this->total_->setText(text);
}

void PublicBanHistoryWidget::setCompact(bool compact)
{
    if (this->compact_ == compact)
        return;
    this->compact_ = compact;
    this->divider_->setVisible(compact);
    this->pageStatus_->setAlignment(compact ? Qt::AlignCenter : Qt::AlignLeft);
    this->accessStatus_->setAlignment(compact ? Qt::AlignCenter : Qt::AlignLeft);
    this->setCollapsed(false);
}

void PublicBanHistoryWidget::setCollapsed(bool collapsed)
{
    this->drag_.reset();
    this->collapsed_ = collapsed;
    this->total_->setIcon(collapsed ? QIcon(":/buttons/settings-chevron.svg") : QIcon{});
    this->scroll_->setVisible(!collapsed);
    this->updateCompactHeight();
}

void PublicBanHistoryWidget::updateCompactHeight()
{
    const bool rows = this->rows_->count() != 0;
    this->footer_->setVisible(!this->collapsed_ &&
        (!this->moreButton_->isHidden() || (!this->compact_ && rows)));
    this->progress_->setVisible(!this->compact_ && rows);
    this->total_->setVisible(this->compact_ && rows);
    if (!this->compact_)
    {
        this->setMaximumHeight(QWIDGETSIZE_MAX);
        return;
    }

    this->divider_->setEnabled(rows);
    if (rows && this->divider_->cursor().shape() != Qt::BitmapCursor)
        this->divider_->setCursor(banPreviewResizeCursor(this->devicePixelRatioF()));
    if (!rows)
        this->divider_->unsetCursor();

    const int chrome = this->divider_->height() +
        (rows ? this->total_->sizeHint().height() : 0) +
        (this->footer_->isHidden() ? 0 : this->footer_->sizeHint().height());
    if (this->collapsed_)
    {
        this->setMaximumHeight(chrome);
        return;
    }

    const auto margins = this->scroll_->widget()->layout()->contentsMargins();
    const int width = std::max(1, this->width() - margins.left() - margins.right() -
        this->scroll_->verticalScrollBar()->sizeHint().width());
    // Leave the next channel entirely below the fold.
    const int padding = margins.top() + (rows && this->rows_->count() > 1
        ? this->rows_->spacing() : margins.bottom());
    int height = chrome + padding;
    if (rows)
    {
        // The timeline below the summary scrolls inside this same viewport.
        auto *card = this->rows_->itemAt(0)->widget();
        auto *summary = card->layout()->itemAt(0)->layout();
        const auto inset = card->contentsMargins() + card->layout()->contentsMargins();
        const int inner = std::max(1, width - inset.left() - inset.right());
        height += inset.top() + inset.bottom() + (summary->hasHeightForWidth()
            ? summary->heightForWidth(inner) : summary->sizeHint().height());
    }
    else
    {
        auto *status = this->accessStatus_->isHidden() ? this->pageStatus_ : this->accessStatus_;
        height += std::max(this->fontMetrics().height(), status->heightForWidth(width));
    }
    const int limit = std::max(0, this->parentWidget()->height() - 110);
    const int minimum = std::min(height, limit);
    this->setMaximumHeight(rows && this->preferredHeight_ > 0
        ? std::clamp(this->preferredHeight_, minimum, limit) : minimum);
}

void PublicBanHistoryWidget::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (event->size().width() != event->oldSize().width())
        this->updateCompactHeight();
}

bool PublicBanHistoryWidget::eventFilter(QObject *watched, QEvent *event)
{
    if (watched != this->divider_)
        return QWidget::eventFilter(watched, event);
    if (event->type() == QEvent::MouseButtonPress)
    {
        auto *mouse = static_cast<QMouseEvent *>(event);
        if (mouse->button() == Qt::LeftButton && this->divider_->isEnabled())
        {
            this->drag_ = Drag{qRound(mouse->globalPosition().y()), this->height(),
                               this->preferredHeight_};
            return true;
        }
    }
    else if (event->type() == QEvent::MouseMove && this->drag_)
    {
        auto *mouse = static_cast<QMouseEvent *>(event);
        if (!mouse->buttons().testFlag(Qt::LeftButton))
            return false;
        int y = qRound(mouse->globalPosition().y());
        int delta = y - this->drag_->globalY;
        if (this->collapsed_)
        {
            if (delta >= 32)
                this->setCollapsed(false);
        }
        else if (this->rows_->count())
        {
            const int trigger = this->scroll_->mapToGlobal(QPoint(0, 14)).y() +
                                this->fontMetrics().height() / 2;
            if (delta < 0 && y <= trigger)
            {
                this->preferredHeight_ = this->drag_->previous;
                this->setCollapsed(true);
            }
            else
            {
                this->preferredHeight_ = std::max(1, this->drag_->height + delta);
                this->updateCompactHeight();
                this->preferredHeight_ = this->maximumHeight();
            }
        }
        return true;
    }
    else if (event->type() == QEvent::MouseButtonRelease ||
             event->type() == QEvent::Hide || event->type() == QEvent::UngrabMouse)
        this->drag_.reset();
    return QWidget::eventFilter(watched, event);
}

void PublicBanHistoryWidget::clear()
{
    this->setAccessStatus({});
    this->clearRows();
    this->preferredHeight_ = 0;
    this->setTotalText(uiText("Bans"));
    this->setCollapsed(false);
}

void PublicBanHistoryWidget::clearRows()
{
    while (auto *item = this->rows_->takeAt(0))
    {
        delete item->widget();
        delete item;
    }
    this->setPageStatus({});
    setOptionalText(this->progress_, {});
    this->setMore({}, false);
}

void PublicBanHistoryWidget::setAccessStatus(const QString &text)
{
    setOptionalText(this->accessStatus_, text);
    this->updateCompactHeight();
}

void PublicBanHistoryWidget::setPageStatus(const QString &text)
{
    setOptionalText(this->pageStatus_, text);
    this->updateCompactHeight();
}

void PublicBanHistoryWidget::setMore(const QString &text, bool enabled)
{
    this->moreButton_->setText(text);
    this->moreButton_->setEnabled(enabled);
    this->moreButton_->setVisible(!text.isEmpty());
    this->updateCompactHeight();
}

void PublicBanHistoryWidget::setChannelLoader(ChannelLoader loader)
{
    this->channelLoader_ = std::move(loader);
}

void PublicBanHistoryWidget::appendRows(
    const QList<noctis::PublicBanHistoryRow> &bans, bool loadAvatars)
{
    const auto compact = this->font();
    for (const auto &ban : bans)
    {
        const bool resolved = ban.status != BanStatus::Unresolved;
        auto *card = new QFrame(this->rows_->parentWidget());
        card->setObjectName("UsercardBanHistoryCard");
        card->setProperty("resolvedBan", resolved);
        auto *outer = new QVBoxLayout(card);
        outer->setContentsMargins(10, 6, 10, 7);
        outer->setSpacing(4);
        auto *body = new QVBoxLayout;
        outer->addLayout(body);
        body->setSpacing(4);
        auto *heading = new QHBoxLayout;
        heading->setSpacing(5);
        auto *icon = new QLabel(card);
        icon->setObjectName("UsercardBanIcon");
        icon->setProperty("resolvedBan", resolved);
        setBanIcon(icon, this->light_, this->scale_);
        heading->addWidget(icon, 0, Qt::AlignTop);
        auto *kind = wrappedLabel(card, "UsercardBanKind");
        kind->setFont(compact);
        kind->setProperty("banAccent", true);
        kind->setProperty("resolvedBan", resolved);
        kind->setText(!resolved ? uiText("Ban")
                     : ban.status == BanStatus::Superseded ? uiText("Ban replaced")
                                                           : uiText("Ban lifted"));
        heading->addWidget(kind, 1);
        auto *time = new QLabel(timestamp(ban.atMs), card);
        time->setObjectName("UsercardBanTime");
        time->setFont(compact);
        heading->addWidget(time, 0, Qt::AlignTop);
        body->addLayout(heading);

        auto *channel = wrappedLabel(card, "UsercardBanChannel");
        channel->setText(ban.channel);
        channel->setFont(compact);
        auto *avatar = new ChannelAvatarLabel(channel, card);
        avatar->setChannel(ban.channel, loadAvatars);
        QToolButton *count = nullptr;
        if (ban.banCount)
        {
            count = new ChannelBanButton(true, this->light_, card);
            count->setObjectName("UsercardBanChannelCount");
            count->setToolButtonStyle(Qt::ToolButtonTextOnly);
            count->setEnabled(bool(this->channelLoader_));
            count->setFont(compact);
            count->setText(uiText("Channel bans: %1").arg(*ban.banCount));
        }
        body->addWidget(new ChannelBanHeading(channel, avatar, count, card));

        if (ban.automod)
        {
            auto *context = makeBanAutoModContext(card, this->light_);
            context->setFont(compact);
            body->addWidget(context);
        }
        else
        {
            auto *message = wrappedLabel(card, "UsercardBanContext");
            message->setFont(compact);
            message->setProperty("hasContext", !ban.lastMessage.isEmpty());
            message->setText(ban.lastMessage.isEmpty() ? uiText("Message unavailable")
                                                       : ban.lastMessage);
            message->setTextInteractionFlags(Qt::TextSelectableByMouse);
            body->addWidget(message);
        }

        if (resolved)
        {
            QString details;
            switch (ban.status)
            {
                case BanStatus::Unbanned: details = uiText("Unban observed"); break;
                case BanStatus::Returned: details = uiText("User wrote again"); break;
                case BanStatus::Superseded: details = uiText("Closed by a later moderation action"); break;
                case BanStatus::Unresolved: break;
            }
            if (ban.liftedAtMs)
                details += QStringLiteral(" · ") + timestamp(*ban.liftedAtMs);
            auto *status = wrappedLabel(card, "UsercardBanEnd");
            status->setFont(compact);
            status->setProperty("banAccent", true);
            status->setProperty("resolvedBan", true);
            status->setText(details);
            body->addWidget(status);
        }
        if (count && this->channelLoader_)
        {
            addChannelBanTimeline(count, outer,
                [this, name = ban.channel](QJsonValue cursor, QObject *caller,
                                           ChannelBanTimelineReply done) {
                    this->channelLoader_(name, cursor, caller, std::move(done));
                }, this->light_);
        }
        this->rows_->addWidget(card);
    }
    setOptionalText(this->progress_, this->rows_->count()
        ? uiText("Channels shown: %1").arg(this->rows_->count()) : QString{});
    this->updateCompactHeight();
}

}  // namespace chatterino
