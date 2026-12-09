// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
// SPDX-License-Identifier: MIT

#include "widgets/helper/PublicServerNoticeBanner.hpp"

#include "Application.hpp"
#include "common/UiLanguage.hpp"
#include "singletons/Fonts.hpp"
#include "singletons/Theme.hpp"

#include <QFile>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QSaveFile>
#include <QVBoxLayout>

namespace chatterino {

PublicServerNoticeBanner::PublicServerNoticeBanner(
    QWidget *parent, QString dismissalPath, std::function<void(bool)> layoutChanged)
    : BaseWidget(parent)
    , dismissalPath_(std::move(dismissalPath))
    , layoutChanged_(std::move(layoutChanged))
    , layout_(new QHBoxLayout(this))
    , title_(new QLabel(this))
    , body_(new QLabel(this))
    , close_(new QPushButton(QStringLiteral("×"), this))
{
    this->setObjectName("NoctisServerNotice");
    if (!this->dismissalPath_.isEmpty())
    {
        QFile saved(this->dismissalPath_);
        if (saved.open(QIODevice::ReadOnly))
            this->dismissedId_ = QString::fromLatin1(saved.read(37));
    }

    auto *copy = new QVBoxLayout;
    copy->setSpacing(1);
    for (auto *label : {this->title_, this->body_})
    {
        label->setTextFormat(Qt::PlainText);
        label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        label->setWordWrap(true);
        copy->addWidget(label);
    }
    this->body_->setObjectName("NoctisServerNoticeBody");
    this->layout_->addLayout(copy, 1);
    this->close_->setObjectName("NoctisDismissServerNotice");
    this->close_->setAccessibleName(uiText("Dismiss"));
    this->close_->setToolTip(uiText("Dismiss"));
    this->layout_->addWidget(this->close_, 0, Qt::AlignTop);
    QObject::connect(this->close_, &QPushButton::clicked, this,
                     [this] { this->dismiss(); });
    this->signalHolder_.managedConnect(
        getApp()->getFonts()->fontChanged, [this] {
            this->updateAppearance();
            if (!this->isHidden())
                this->layoutChanged_(false);
        });
    this->hide();
    this->updateAppearance();
}

void PublicServerNoticeBanner::setNotice(
    std::optional<noctis::PublicServerNotice> notice)
{
    if ((!this->notice_ && !notice) ||
        (this->notice_ && notice && this->notice_->id == notice->id &&
         this->notice_->type == notice->type && this->notice_->text == notice->text))
        return;
    this->notice_ = std::move(notice);
    this->refresh();
}

void PublicServerNoticeBanner::reopen()
{
    if (!this->notice_)
        return;
    this->dismissedId_.clear();
    this->saveDismissal();
    this->refresh();
}

void PublicServerNoticeBanner::dismiss()
{
    if (!this->notice_)
        return;
    this->dismissedId_ = this->notice_->id;
    this->saveDismissal();
    this->refresh();
}

void PublicServerNoticeBanner::saveDismissal()
{
    if (this->dismissalPath_.isEmpty())
        return;
    QSaveFile file(this->dismissalPath_);
    const auto id = this->dismissedId_.toLatin1();
    if (file.open(QIODevice::WriteOnly) && file.write(id) == id.size())
        file.commit();
}

void PublicServerNoticeBanner::refresh()
{
    const bool shown = this->notice_ && this->notice_->id != this->dismissedId_;
    if (shown)
    {
        const auto kind = this->notice_->type == QStringLiteral("maintenance")
            ? uiText("Maintenance") : uiText("Announcement");
        this->title_->setText(uiText("Noctis Server") + QStringLiteral(" · ") + kind);
        this->body_->setText(this->notice_->text);
        this->updateAppearance();
    }
    this->setVisible(shown);
    this->layoutChanged_(this->notice_.has_value() && !shown);
}

void PublicServerNoticeBanner::scaleChangedEvent(float scale)
{
    BaseWidget::scaleChangedEvent(scale);
    this->updateAppearance();
    if (!this->isHidden())
        this->layoutChanged_(false);
}

void PublicServerNoticeBanner::themeChangedEvent()
{
    this->updateAppearance();
}

void PublicServerNoticeBanner::updateAppearance()
{
    const auto scale = this->scale();
    const auto light = this->theme->isLightTheme();
    const bool maintenance = this->notice_ && this->notice_->type == QStringLiteral("maintenance");
    this->accent_ = maintenance ? QColor(light ? "#7a5218" : "#f2cb90")
                                : QColor(light ? "#36569a" : "#b9cbff");
    const auto background = this->theme->window.background;
    this->surface_ = QColor::fromRgbF(
        background.redF() * 0.90F + this->accent_.redF() * 0.10F,
        background.greenF() * 0.90F + this->accent_.greenF() * 0.10F,
        background.blueF() * 0.90F + this->accent_.blueF() * 0.10F);
    this->layout_->setContentsMargins(qRound(16 * scale), qRound(6 * scale),
                                      qRound(11 * scale), qRound(6 * scale));
    this->layout_->setSpacing(qRound(6 * scale));
    auto *fonts = getApp()->getFonts();
    this->title_->setFont(fonts->getFont(FontStyle::ChatMediumBold, scale));
    this->body_->setFont(fonts->getFont(FontStyle::ChatMedium, scale));
    this->close_->setFont(this->title_->font());
    this->close_->setFixedSize(qRound(23 * scale), qRound(23 * scale));
    auto titlePalette = this->title_->palette();
    titlePalette.setColor(QPalette::WindowText, this->accent_);
    this->title_->setPalette(titlePalette);
    auto bodyPalette = this->body_->palette();
    bodyPalette.setColor(QPalette::WindowText, this->theme->window.text);
    this->body_->setPalette(bodyPalette);
    this->close_->setStyleSheet(QStringLiteral(
        "QPushButton { background: transparent; border: 0; color: %1; border-radius: %2px; }"
        "QPushButton:hover, QPushButton:focus { background: %3; }")
        .arg(this->theme->window.text.name()).arg(qRound(4 * scale)).arg(background.name()));
    this->updateGeometry();
    this->update();
}

void PublicServerNoticeBanner::paintEvent(QPaintEvent *)
{
    const auto scale = this->scale();
    const auto area = QRectF(this->rect()).adjusted(7 * scale, 2 * scale,
                                                  -7 * scale, -2 * scale);
    if (area.isEmpty())
        return;
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(this->surface_);
    painter.drawRoundedRect(area, 6 * scale, 6 * scale);
    painter.setBrush(this->accent_);
    painter.drawRoundedRect(QRectF(area.x() + 1, area.y() + 3 * scale,
                                   2 * scale, qMax(0., area.height() - 6 * scale)),
                            scale, scale);
}

}  // namespace chatterino
