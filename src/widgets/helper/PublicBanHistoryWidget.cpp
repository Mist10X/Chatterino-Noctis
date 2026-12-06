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
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QScrollArea>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace chatterino {
namespace {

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
    auto *scroll = new QScrollArea(this);
    scroll->setObjectName("UsercardBanScroll");
    scroll->viewport()->setObjectName("UsercardBanViewport");
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    page->addWidget(scroll);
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
    auto *footer = new QHBoxLayout;
    footer->setContentsMargins(10, 5, 10, 8);
    this->moreButton_ = new QToolButton(this);
    this->moreButton_->setObjectName("UsercardMoreBanHistory");
    this->moreButton_->setToolButtonStyle(Qt::ToolButtonTextOnly);
    this->moreButton_->setCursor(Qt::PointingHandCursor);
    footer->addWidget(this->moreButton_);
    page->addLayout(footer);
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
        "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }"
        "QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: none; }")
        .arg(colors.messages, colors.foreground, colors.muted, unresolved, resolved,
             colors.panel, colors.border, colors.accent, colors.scroll,
             light ? QStringLiteral("#3d2a6b") : QStringLiteral("#ddd3f7")));
    for (auto *label : this->findChildren<QLabel *>())
        label->setFont(compact);
    for (auto *label : this->findChildren<QLabel *>("BanAutoModContext"))
        styleBanAutoModContext(label, light);
    this->moreButton_->setFont(compact);
    for (auto *icon : this->findChildren<QLabel *>("UsercardBanIcon"))
        setBanIcon(icon, light, scale);
}

void PublicBanHistoryWidget::clear()
{
    this->setAccessStatus({});
    this->clearRows();
}

void PublicBanHistoryWidget::clearRows()
{
    while (auto *item = this->rows_->takeAt(0))
    {
        delete item->widget();
        delete item;
    }
    this->setPageStatus({});
    this->setMore({}, false);
}

void PublicBanHistoryWidget::setAccessStatus(const QString &text)
{
    setOptionalText(this->accessStatus_, text);
}

void PublicBanHistoryWidget::setPageStatus(const QString &text)
{
    setOptionalText(this->pageStatus_, text);
}

void PublicBanHistoryWidget::setMore(const QString &text, bool enabled)
{
    this->moreButton_->setText(text);
    this->moreButton_->setEnabled(enabled);
    this->moreButton_->setVisible(!text.isEmpty());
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
        auto *body = new QVBoxLayout(card);
        body->setContentsMargins(10, 6, 10, 7);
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
        auto *identity = new QHBoxLayout;
        identity->setSpacing(5);
        identity->addWidget(avatar, 0, Qt::AlignTop);
        identity->addWidget(channel, 1);
        body->addLayout(identity);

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
                case BanStatus::Superseded: details = uiText("Replaced by a later ban"); break;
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
        this->rows_->addWidget(card);
    }
}

}  // namespace chatterino
