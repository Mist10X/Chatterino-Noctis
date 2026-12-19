// SPDX-FileCopyrightText: 2023 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "widgets/TooltipEntryWidget.hpp"
#include "widgets/helper/TextFont.hpp"

#include <QAbstractTextDocumentLayout>
#include <QEvent>
#include <QPainter>
#include <QTextDocument>
#include <QTextOption>
#include <QVBoxLayout>
#include <QtMath>

#include <algorithm>

namespace chatterino {

namespace {

// Keep emote/badge captions compact but legible. This does not affect media
// sizing, ordinary link tooltips, or the chat's own font.
void applyCaptionFont(QLabel *label, QFont font, bool compactPreview)
{
    if (compactPreview)
    {
        if (font.pointSizeF() > 0)
        {
            font.setPointSizeF(std::max(7.5, font.pointSizeF() * 0.88));
        }
        font = withSemiBoldText(font);
    }
    label->setFont(font);
}

}  // namespace

class TooltipEntryWidget::Caption : public QLabel
{
public:
    using QLabel::QLabel;

    bool setLimit(QSize limit, int ordinaryWidth)
    {
        if (!limit.isValid())
        {
            const bool hadLimit = this->limit_.isValid();
            if (hadLimit)
            {
                this->setMinimumSize(0, 0);
                this->setMaximumHeight(QWIDGETSIZE_MAX);
            }
            this->limit_ = limit;
            this->setMaximumWidth(ordinaryWidth);
            this->update();
            return hadLimit;
        }
        if (this->limit_ == limit && this->text_ == this->text() &&
            this->document_.defaultFont() == this->font())
        {
            return false;
        }

        this->limit_ = limit;
        this->text_ = this->text();
        this->document_.setDocumentMargin(0);
        this->document_.setDefaultFont(this->font());
        auto option = this->document_.defaultTextOption();
        option.setAlignment(Qt::AlignHCenter);
        option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        this->document_.setDefaultTextOption(option);
        if (Qt::mightBeRichText(this->text_))
        {
            this->document_.setHtml(this->text_);
        }
        else
        {
            this->document_.setPlainText(this->text_);
        }
        this->document_.setTextWidth(-1);
        const int width = std::clamp(qCeil(this->document_.idealWidth()), 1,
                                     limit.width());
        this->document_.setTextWidth(width);
        const int height = qCeil(this->document_.size().height());
        this->clipped_ = height > limit.height();
        this->setFixedSize(width, std::clamp(height, 1, limit.height()));
        this->update();
        return true;
    }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        if (!this->limit_.isValid())
        {
            QLabel::paintEvent(event);
            return;
        }

        QPainter painter(this);
        QAbstractTextDocumentLayout::PaintContext context;
        context.palette = this->palette();
        context.palette.setColor(QPalette::Text,
                                 this->palette().color(QPalette::WindowText));
        context.clip = this->rect();
        if (this->clipped_)
        {
            const int lineHeight = this->fontMetrics().lineSpacing();
            const auto overflow = this->rect().adjusted(
                0, std::max(0, this->height() - lineHeight), 0, 0);
            painter.setFont(this->font());
            painter.setPen(context.palette.color(QPalette::Text));
            painter.drawText(overflow, Qt::AlignCenter, QStringLiteral("…"));
            context.clip.setBottom(overflow.top() - 1);
        }
        if (!context.clip.isEmpty())
        {
            painter.setClipRect(context.clip);
            this->document_.documentLayout()->draw(&painter, context);
        }
    }

private:
    QSize limit_;
    QString text_;
    QTextDocument document_;
    bool clipped_ = false;
};

TooltipEntryWidget::TooltipEntryWidget(QWidget *parent)
    : TooltipEntryWidget(nullptr, "", 0, 0, parent)
{
}

TooltipEntryWidget::TooltipEntryWidget(ImagePtr image, const QString &text,
                                       int customWidth, int customHeight,
                                       QWidget *parent)
    : QWidget(parent)
    , image_(image)
    , customSize(customWidth, customHeight)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(3);
    this->setLayout(layout);

    this->displayImage_ = new QLabel();
    this->displayImage_->setAlignment(Qt::AlignHCenter);
    this->displayImage_->setStyleSheet("background: transparent");
    this->displayImage_->hide();
    this->displayText_ = new Caption(text);
    this->displayText_->setAlignment(Qt::AlignHCenter);
    this->displayText_->setStyleSheet("background: transparent");
    this->displayText_->setVisible(!text.isEmpty());

    layout->addWidget(this->displayImage_);
    layout->addWidget(this->displayText_);
}

void TooltipEntryWidget::setWordWrap(bool wrap)
{
    this->wordWrap_ = wrap;
    this->displayText_->setWordWrap(wrap || this->previewScale_ > 0.F);
}

void TooltipEntryWidget::setPreviewScale(float scale)
{
    if (this->previewScale_ == scale)
    {
        return;
    }
    this->previewScale_ = scale;
    applyCaptionFont(this->displayText_, this->font(), scale > 0.F);
    this->setWordWrap(this->wordWrap_);
    if (!this->refreshPixmap())
    {
        this->updateCaptionLimit();
    }
}

bool TooltipEntryWidget::event(QEvent *event)
{
    const bool handled = QWidget::event(event);
    if (event->type() == QEvent::DevicePixelRatioChange && this->displayImage_)
    {
        this->refreshPixmap();
    }
    if (event->type() == QEvent::FontChange && this->displayText_)
    {
        applyCaptionFont(this->displayText_, this->font(),
                         this->previewScale_ > 0.F);
        this->updateCaptionLimit();
    }
    return handled;
}

void TooltipEntryWidget::setImageScale(int w, int h)
{
    if (this->customSize == QSize{w, h})
    {
        return;
    }
    this->customSize = QSize{w, h};
    this->refreshPixmap();
}

bool TooltipEntryWidget::setContentLimit(const QSize &limit)
{
    if (this->contentLimit_ == limit)
    {
        return false;
    }
    this->contentLimit_ = limit;
    if (!this->refreshPixmap())
    {
        this->updateCaptionLimit();
    }
    return true;
}

void TooltipEntryWidget::updateCaptionLimit()
{
    auto limit = this->contentLimit_;
    if (limit.isValid() && !this->displayImage_->isHidden())
    {
        const auto imageHeight =
            qCeil(this->displayImage_->pixmap().deviceIndependentSize().height());
        limit.setHeight(std::max(1, limit.height() - imageHeight - this->layout()->spacing()));
    }
    if (this->displayText_->setLimit(limit, this->previewScale_ > 0.F ? 264 : QWIDGETSIZE_MAX))
    {
        this->layout()->activate();
        this->updateGeometry();
    }
}

void TooltipEntryWidget::setText(const QString &text)
{
    if (this->displayText_->text() == text)
    {
        return;
    }
    this->displayText_->setText(text);
    this->displayText_->setVisible(!text.isEmpty());
    if (!this->refreshPixmap())
    {
        this->updateCaptionLimit();
    }
}

void TooltipEntryWidget::setImage(ImagePtr image)
{
    if (this->image_ == image)
    {
        return;
    }

    this->clearImage();
    this->image_ = std::move(image);
    this->refreshPixmap();
}

void TooltipEntryWidget::clearImage()
{
    this->displayImage_->hide();
    this->image_ = nullptr;
    this->nextFrame_.reset();
    this->attemptRefresh_ = false;
    this->setImageScale(0, 0);
    this->updateCaptionLimit();
}

bool TooltipEntryWidget::refreshPixmap()
{
    this->nextFrame_.reset();
    if (!this->image_)
    {
        return false;
    }

    auto pixmap = this->image_->pixmapOrLoad();
    if (!pixmap)
    {
        this->attemptRefresh_ = true;
        return false;
    }
    if (this->image_->animated())
    {
        this->nextFrame_.include(this->image_->ticksUntilFrameChange());
    }
    // Do not round the monitor's fractional DPR (125%, 150%, etc.). The
    // physical custom size is already derived from the selected image's
    // resolution, exactly as it is for the chat's own previews.
    pixmap->setDevicePixelRatio(this->devicePixelRatioF());

    auto target = this->customSize;
    if (this->previewScale_ > 0.F)
    {
        // Size the decoded image, including images that were still loading
        // when the tooltip was opened. Keep the source resolution for smooth
        // downscaling and limit unusually wide or tall emotes on each monitor.
        target = pixmap->size() * (0.78F * this->previewScale_);
        const auto limitScale = std::min(this->previewScale_, 1.5F) * this->devicePixelRatioF();
        const QSize limit(qRound(232 * limitScale), qRound(160 * limitScale));
        if (target.width() > limit.width() || target.height() > limit.height())
        {
            target.scale(limit, Qt::KeepAspectRatio);
        }
        target = target.expandedTo(QSize(1, 1));
    }

    if (this->contentLimit_.isValid())
    {
        const int captionReserve = this->displayText_->text().isEmpty()
            ? 0
            : this->displayText_->fontMetrics().lineSpacing() * 2 + this->layout()->spacing();
        const qreal dpr = this->devicePixelRatioF();
        const QSize limit(std::max(1, qFloor(this->contentLimit_.width() * dpr)),
                          std::max(1, qFloor((this->contentLimit_.height() - captionReserve) * dpr)));
        if (target.isEmpty())
        {
            target = pixmap->size();
        }
        target = pixmap->size().scaled(target, Qt::KeepAspectRatio);
        if (target.width() > limit.width() || target.height() > limit.height())
        {
            target.scale(limit, Qt::KeepAspectRatio);
        }
        target = target.expandedTo(QSize(1, 1));
    }
    if (!target.isEmpty())
    {
        this->displayImage_->setPixmap(pixmap->size() == target
            ? *pixmap
            : pixmap->scaled(target, this->contentLimit_.isValid()
                                         ? Qt::IgnoreAspectRatio
                                         : Qt::KeepAspectRatio,
                             Qt::SmoothTransformation));

        if (this->displayImage_->pixmap().size() != target)
        {
            this->adjustSize();
        }
    }
    else
    {
        this->displayImage_->setPixmap(*pixmap);
    }
    this->displayImage_->show();
    this->updateCaptionLimit();
    // The image arrived; unrelated later layout notifications shouldn't
    // rescale it and call adjustSize repeatedly while the cursor is moving.
    this->attemptRefresh_ = false;

    return true;
}

bool TooltipEntryWidget::advanceAnimation()
{
    return this->nextFrame_.advance();
}

bool TooltipEntryWidget::hasImage() const
{
    return this->image_ != nullptr;
}

bool TooltipEntryWidget::attemptRefresh() const
{
    return this->attemptRefresh_;
}

}  // namespace chatterino
