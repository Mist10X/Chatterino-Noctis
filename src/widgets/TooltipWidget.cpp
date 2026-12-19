// SPDX-FileCopyrightText: 2019 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "widgets/TooltipWidget.hpp"

#include "Application.hpp"
#include "messages/Image.hpp"
#include "singletons/Fonts.hpp"
#include "singletons/WindowManager.hpp"
#include "widgets/helper/NoctisTooltip.hpp"

#include <QCursor>
#include <QPainter>

#include <algorithm>
#include <utility>

namespace {

constexpr int GRID_NUM_COLS = 3;

#ifdef Q_OS_WIN
template <typename T>
inline constexpr T *tooltipParentFor(T *)
{
    return nullptr;
}
#else
template <typename T>
inline constexpr T *tooltipParentFor(T *desiredParent)
{
    return desiredParent;
}
#endif

}  // namespace

namespace chatterino {

TooltipEntry TooltipEntry::scaled(ImagePtr image, QString text, float scale)
{
    return TooltipEntry{
        .image = std::move(image),
        .text = std::move(text),
        .previewScale = scale,
    };
}

TooltipWidget::TooltipWidget(BaseWidget *parent)
    : BaseWindow({BaseWindow::TopMost, BaseWindow::DontFocus,
                  BaseWindow::DisableLayoutSave},
                 tooltipParentFor(parent))
    , source_(parent)
{
    assert(parent != nullptr);
    QObject::connect(parent, &QObject::destroyed, this, &QObject::deleteLater);

    // One translucent, rounded surface is painted below the entries. A
    // background style on the widget (or its children) would fill the corners
    // with opaque rectangles again.
    this->setStyleSheet("color: #fff; background: transparent");
    this->setAttribute(Qt::WA_TranslucentBackground);
    this->setAutoFillBackground(false);
    this->setAttribute(Qt::WA_TransparentForMouseEvents);
    this->setWindowFlag(Qt::WindowStaysOnTopHint, true);
    this->setWindowFlag(Qt::WindowTransparentForInput, true);

    this->initializeVLayout();
    this->setLayout(this->vLayout_);
    this->currentStyle_ = TooltipStyle::Vertical;

    this->connections_.managedConnect(getApp()->getFonts()->fontChanged,
                                      [this] {
                                          this->updateFont();
                                      });
    this->updateFont();

    this->originalTimer_.setInterval(100);
    connect(&this->originalTimer_, &QTimer::timeout, this,
            &TooltipWidget::refreshOriginal);

    auto *windows = getApp()->getWindows();
    this->connections_.managedConnect(windows->gifRepaintRequested, [this] {
        if (!this->isVisible())
        {
            return;
        }

        for (int i = 0; i < this->visibleEntries_; ++i)
        {
            auto *entry = this->entryAt(i);
            if (entry && entry->advanceAnimation())
            {
                entry->refreshPixmap();
            }
        }
    });

    this->connections_.managedConnect(
        windows->layoutRequested, [this](auto *chan) {
            if (chan != nullptr || !this->isVisible())
            {
                return;
            }

            bool needSizeAdjustment = false;
            for (int i = 0; i < this->visibleEntries_; ++i)
            {
                auto *entry = this->entryAt(i);
                if (entry->hasImage() && entry->attemptRefresh())
                {
                    bool successfullyUpdated = entry->refreshPixmap();
                    needSizeAdjustment |= successfullyUpdated;
                }
            }

            if (needSizeAdjustment)
            {
                this->currentLayout()->activate();
                this->adjustSize();
                this->placeNearCursor();
            }
        });
}

void TooltipWidget::setOne(const TooltipEntry &entry, TooltipStyle style)
{
    this->set({entry}, style);
}

void TooltipWidget::set(const std::vector<TooltipEntry> &entries,
                        TooltipStyle style)
{
    this->setCurrentStyle(style);

    int delta = entries.size() - this->currentLayoutCount();
    if (delta > 0)
    {
        int base = this->currentLayoutCount();
        for (int i = 0; i < delta; ++i)
        {
            this->addNewEntry(base + i);
        }
    }

    this->setVisibleEntries(entries.size());
    this->hasLinkPreview_ = entries.size() == 1 && entries.front().linkPreview;
    this->original_ = this->hasLinkPreview_ ? entries.front().original : nullptr;
    this->originalTimer_.stop();
    const bool originalReady = this->original_ && this->original_->pixmapOrLoad().has_value();
    const auto limit = this->hasLinkPreview_
        ? this->linkPreviewLimit(this->cursorPosition_.value_or(QCursor::pos()))
        : QSize{};

    for (size_t i = 0; i < entries.size(); ++i)
    {
        if (auto *entryWidget = this->entryAt(static_cast<int>(i)))
        {
            const auto &entry = entries[i];
            entryWidget->setContentLimit(limit);
            entryWidget->setPreviewScale(entry.previewScale);
            entryWidget->setImage(originalReady ? this->original_ : entry.image);
            entryWidget->setText(entry.text);
            entryWidget->setImageScale(originalReady ? 0 : entry.customWidth,
                                       originalReady ? 0 : entry.customHeight);
        }
    }
    this->currentLayout()->activate();
    this->adjustSize();
    if (!originalReady && this->original_ && !this->original_->isEmpty() &&
        this->isVisible())
        this->originalTimer_.start();
}

void TooltipWidget::refreshOriginal()
{
    if (!this->original_ || this->original_->isEmpty())
    {
        this->originalTimer_.stop();
        return;
    }
    if (!this->original_->pixmapOrLoad())
        return;

    this->originalTimer_.stop();
    auto *entry = this->entryAt(0);
    entry->setImage(this->original_);
    entry->setImageScale(0, 0);
    this->currentLayout()->activate();
    this->adjustSize();
    this->placeNearCursor();
}

void TooltipWidget::setVisibleEntries(int n)
{
    for (int i = 0; i < this->currentLayoutCount(); ++i)
    {
        auto *entry = this->entryAt(i);
        if (entry == nullptr)
        {
            continue;
        }

        if (i >= n)
        {
            entry->hide();
            entry->clearImage();
        }
        else
        {
            entry->show();
        }
    }
    this->visibleEntries_ = n;
}

void TooltipWidget::addNewEntry(int absoluteIndex)
{
    switch (this->currentStyle_)
    {
        case TooltipStyle::Vertical:
            this->vLayout_->addWidget(new TooltipEntryWidget(),
                                      Qt::AlignHCenter);
            return;
        case TooltipStyle::Grid:
            if (absoluteIndex == 0)
            {
                this->gLayout_->addWidget(new TooltipEntryWidget(), 0, 0, 1,
                                          GRID_NUM_COLS, Qt::AlignCenter);
            }
            else
            {
                int row = ((absoluteIndex - 1) / GRID_NUM_COLS) + 1;
                int col = (absoluteIndex - 1) % GRID_NUM_COLS;
                this->gLayout_->addWidget(new TooltipEntryWidget(), row, col,
                                          Qt::AlignHCenter | Qt::AlignBottom);
            }
            return;
        default:
            return;
    }
}

QLayout *TooltipWidget::currentLayout() const
{
    switch (this->currentStyle_)
    {
        case TooltipStyle::Vertical:
            return this->vLayout_;
        case TooltipStyle::Grid:
            return this->gLayout_;
        default:
            return nullptr;
    }
}

int TooltipWidget::currentLayoutCount() const
{
    if (auto *layout = this->currentLayout())
    {
        return layout->count();
    }
    return 0;
}

TooltipEntryWidget *TooltipWidget::entryAt(int n)
{
    if (auto *layout = this->currentLayout())
    {
        return dynamic_cast<TooltipEntryWidget *>(layout->itemAt(n)->widget());
    }
    return nullptr;
}

void TooltipWidget::setCurrentStyle(TooltipStyle style)
{
    if (this->currentStyle_ == style)
    {
        return;
    }

    this->clearEntries();
    this->deleteCurrentLayout();

    switch (style)
    {
        case TooltipStyle::Vertical:
            this->initializeVLayout();
            this->setLayout(this->vLayout_);
            break;
        case TooltipStyle::Grid:
            this->initializeGLayout();
            this->setLayout(this->gLayout_);
            break;
        default:
            break;
    }

    this->currentStyle_ = style;
}

void TooltipWidget::deleteCurrentLayout()
{
    auto *currentLayout = this->layout();
    delete currentLayout;

    switch (this->currentStyle_)
    {
        case TooltipStyle::Vertical:
            this->vLayout_ = nullptr;
            break;
        case TooltipStyle::Grid:
            this->gLayout_ = nullptr;
            break;
        default:
            break;
    }
}

void TooltipWidget::initializeVLayout()
{
    auto *vLayout = new QVBoxLayout(this);
    vLayout->setSizeConstraint(QLayout::SetFixedSize);
    vLayout->setContentsMargins(8, 5, 8, 5);
    vLayout->setSpacing(6);
    this->vLayout_ = vLayout;
}

void TooltipWidget::initializeGLayout()
{
    auto *gLayout = new QGridLayout(this);
    gLayout->setSizeConstraint(QLayout::SetFixedSize);
    gLayout->setContentsMargins(8, 5, 8, 5);
    gLayout->setHorizontalSpacing(8);
    gLayout->setVerticalSpacing(6);
    this->gLayout_ = gLayout;
}

void TooltipWidget::themeChangedEvent()
{
}

void TooltipWidget::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    // Source composition clears every pixel outside the antialiased path,
    // including previously painted pixels after an entry changes size.
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.fillRect(this->rect(), Qt::transparent);
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0, 0, 0, int(0.8 * 255)));
    const auto radius = std::min({7.0 * this->scale(), this->width() / 2.0,
                                  this->height() / 2.0});
    painter.drawRoundedRect(QRectF(this->rect()), radius, radius);
}

void TooltipWidget::scaleChangedEvent(float)
{
    this->updateFont();
}

void TooltipWidget::updateFont()
{
    this->setFont(getApp()->getFonts()->getFont(FontStyle::ChatMediumSmall,
        std::clamp(this->scale() * 0.88F, 0.9F, 1.3F)));
}

void TooltipWidget::setWordWrap(bool wrap)
{
    for (int i = 0; i < this->visibleEntries_; ++i)
    {
        auto *entry = this->entryAt(i);
        if (entry)
        {
            entry->setWordWrap(wrap);
        }
    }
}

void TooltipWidget::clearEntries()
{
    this->originalTimer_.stop();
    this->original_.reset();
    this->setVisibleEntries(0);
}

QRect TooltipWidget::linkPreviewArea(const QPoint &cursor) const
{
    const auto workArea = noctistooltip::cursorWorkArea(cursor, this->source_);
    if (!this->source_)
    {
        return workArea;
    }
    const auto *window = this->source_->window();
    const QRect chat(window->mapToGlobal(QPoint{}), window->size());
    const auto visible = workArea.isValid() ? chat.intersected(workArea) : chat;
    return visible.isValid() ? visible : workArea;
}

QSize TooltipWidget::linkPreviewLimit(const QPoint &cursor) const
{
    constexpr QSize maximumPreview(540, 500);
    const auto bounds = this->linkPreviewArea(cursor);
    const auto size = bounds.isValid() ? bounds.size() : maximumPreview;
    const auto margins = this->currentLayout()->contentsMargins();
    return maximumPreview.boundedTo(
        size - QSize(margins.left() + margins.right() + 16,
                     margins.top() + margins.bottom() + 16)).expandedTo(QSize(1, 1));
}

void TooltipWidget::showNearCursor(const QPoint &cursor)
{
    this->cursorPosition_ = cursor;
    if (this->hasLinkPreview_ &&
        this->entryAt(0)->setContentLimit(this->linkPreviewLimit(cursor)))
    {
        this->currentLayout()->activate();
        this->adjustSize();
    }
    if (!this->isVisible())
    {
        noctistooltip::hideText();
        this->adjustSize();
        this->placeNearCursor();
        this->show();
        return;
    }
    this->placeNearCursor();
}

void TooltipWidget::placeNearCursor()
{
    if (!this->cursorPosition_)
        return;
    const auto &cursor = *this->cursorPosition_;
    const auto available = this->hasLinkPreview_
        ? this->linkPreviewArea(cursor)
        : noctistooltip::cursorWorkArea(cursor, this);
    const auto point = noctistooltip::positionNearCursor(cursor, this->size(), available);
    if (this->pos() != point)
        this->move(point);
}

void TooltipWidget::hideEvent(QHideEvent *)
{
    this->cursorPosition_.reset();
    this->hasLinkPreview_ = false;
    this->clearEntries();
}

void TooltipWidget::showEvent(QShowEvent *)
{
    if (this->original_ && !this->original_->isEmpty() && !this->original_->pixmapOrLoad())
        this->originalTimer_.start();
    this->adjustSize();
    this->placeNearCursor();
}

void TooltipWidget::resizeEvent(QResizeEvent *event)
{
    BaseWindow::resizeEvent(event);
    this->placeNearCursor();
}

void TooltipWidget::changeEvent(QEvent *)
{
}

void TooltipWidget::leaveEvent(QEvent *)
{
}

}  // namespace chatterino
