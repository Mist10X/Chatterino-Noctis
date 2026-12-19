// SPDX-FileCopyrightText: 2017 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "widgets/Scrollbar.hpp"

#include "common/QLogging.hpp"
#include "singletons/Settings.hpp"
#include "singletons/Theme.hpp"
#include "singletons/WindowManager.hpp"
#include "widgets/helper/ChannelView.hpp"

#include <QMouseEvent>
#include <QPainter>
#include <QTimer>

#include <algorithm>
#include <cmath>

namespace {

constexpr int MIN_THUMB_HEIGHT = 10;

constexpr qreal SCROLL_DELTA = 5.0;
constexpr int SCROLL_DURATION_MS = 150;
constexpr int JUMP_DURATION_MS = 210;

bool areClose(auto a, auto b)
{
    return std::abs(a - b) <= 0.0001;
}

}  // namespace

namespace chatterino {

Scrollbar::Scrollbar(size_t messagesLimit, ChannelView *parent)
    : BaseWidget(parent)
    , currentValueAnimation_(this, "currentValue_")
    , messageLimit_(messagesLimit)
{
    this->resize(static_cast<int>(16 * this->scale()), 100);
    this->currentValueAnimation_.setDuration(SCROLL_DURATION_MS);
    this->currentValueAnimation_.setEasingCurve(
        QEasingCurve(QEasingCurve::OutCubic));
    connect(&this->currentValueAnimation_, &QAbstractAnimation::finished, this,
            [this] {
                if (this->jumpingToBottom_)
                {
                    this->jumpingToBottom_ = false;
                    // The chat may have received messages or changed page
                    // height while the animation was running.
                    this->scrollToBottom(false);
                }
                this->resetBounds();
            });

    this->setMouseTracking(true);

    getSettings()->hideScrollbarThumb.connect(
        [this](bool newValue) {
            this->settingHideThumb = newValue;
            this->update();
        },
        this->signalHolder);

    getSettings()->hideScrollbarHighlights.connect(
        [this](bool newValue) {
            this->settingHideHighlights = newValue;
            if (auto *parent = this->parentWidget(); parent && this->isHidden())
            {
                parent->update(this->geometry());
            }
            this->update();
        },
        this->signalHolder);
}

boost::circular_buffer<ScrollbarHighlight> Scrollbar::getHighlights() const
{
    const auto capacity = this->messageLimit_ == 0
                              ? std::max(size_t(1000), this->highlightRows_)
                              : this->messageLimit_;
    boost::circular_buffer<ScrollbarHighlight> rows(capacity);
    rows.resize(this->highlightRows_);
    for (const auto &mark : this->highlights_)
    {
        rows[static_cast<size_t>(mark.row - this->firstRow_)] = mark.value;
    }
    return rows;
}

void Scrollbar::setMessageLimit(size_t limit)
{
    this->messageLimit_ = limit;
    this->trimHighlights();
}

void Scrollbar::trimHighlights()
{
    if (this->messageLimit_ == 0 || this->highlightRows_ <= this->messageLimit_)
    {
        return;
    }
    this->firstRow_ +=
        static_cast<qint64>(this->highlightRows_ - this->messageLimit_);
    this->highlightRows_ = this->messageLimit_;
    while (!this->highlights_.empty() &&
           this->highlights_.front().row < this->firstRow_)
    {
        this->highlights_.removeFirst();
    }
}

void Scrollbar::addHighlight(ScrollbarHighlight highlight)
{
    if (!highlight.isNull())
    {
        const auto row =
            this->firstRow_ + static_cast<qint64>(this->highlightRows_);
        this->highlights_.push_back({row, std::move(highlight)});
    }
    ++this->highlightRows_;
    this->trimHighlights();
}

void Scrollbar::addHighlightsAtStart(
    const std::vector<ScrollbarHighlight> &highlights)
{
    const auto count =
        this->messageLimit_ == 0
            ? highlights.size()
            : std::min(highlights.size(),
                       this->messageLimit_ - this->highlightRows_);
    for (size_t i = 0; i < count; ++i)
    {
        --this->firstRow_;
        const auto &highlight = highlights[highlights.size() - 1 - i];
        if (!highlight.isNull())
        {
            this->highlights_.push_front({this->firstRow_, highlight});
        }
    }
    this->highlightRows_ += count;
}

void Scrollbar::replaceHighlight(size_t index, ScrollbarHighlight replacement)
{
    if (index >= this->highlightRows_)
    {
        return;
    }

    const auto row = this->firstRow_ + static_cast<qint64>(index);
    const auto it =
        std::lower_bound(this->highlights_.begin(), this->highlights_.end(),
                         row, [](const MarkedRow &mark, qint64 target) {
                             return mark.row < target;
                         });
    if (it != this->highlights_.end() && it->row == row)
    {
        if (replacement.isNull())
        {
            this->highlights_.erase(it);
        }
        else
        {
            it->value = std::move(replacement);
        }
    }
    else if (!replacement.isNull())
    {
        this->highlights_.insert(it, MarkedRow{row, std::move(replacement)});
    }
}

bool Scrollbar::mergeHighlights(size_t previousSize, size_t newSize,
                                const std::vector<InsertedMark> &inserted)
{
    if (previousSize != this->highlightRows_ || newSize < inserted.size() ||
        newSize - inserted.size() > previousSize ||
        (this->messageLimit_ && newSize > this->messageLimit_))
    {
        return false;
    }

    // The layout merge keeps a suffix of the old rows. Shift only the
    // stored marks, in one pass, and weave in the newly inserted rows.
    const auto trimmed = previousSize - (newSize - inserted.size());
    const auto first = this->firstRow_ + static_cast<qint64>(trimmed);
    QList<MarkedRow> merged;
    merged.reserve(this->highlights_.size());
    auto old = this->highlights_.cbegin();
    qint64 shift = 0;
    const auto copyUntil = [&](qint64 end) {
        while (old != this->highlights_.cend() && old->row + shift < end)
        {
            if (old->row >= first)
            {
                merged.push_back({old->row + shift, old->value});
            }
            ++old;
        }
    };
    // ChannelView builds the layout from the end of the page backwards.
    for (auto it = inserted.crbegin(); it != inserted.crend(); ++it)
    {
        const auto row = first + static_cast<qint64>(it->index);
        copyUntil(row);
        if (!it->value.isNull())
        {
            merged.push_back({row, it->value});
        }
        ++shift;
    }
    copyUntil(first + static_cast<qint64>(newSize));
    this->firstRow_ = first;
    this->highlightRows_ = newSize;
    this->highlights_.swap(merged);
    this->update();
    return true;
}

void Scrollbar::clearHighlights()
{
    this->highlights_.clear();
    this->firstRow_ = 0;
    this->highlightRows_ = 0;
}

void Scrollbar::scrollToBottom(bool animate)
{
    this->setDesiredValue(this->getBottom(), animate);
}

void Scrollbar::jumpToBottom()
{
    if (this->jumpingToBottom_)
        return;
    this->currentValueAnimation_.stop();
    this->jumpingToBottom_ = true;
    this->setDesiredValue(this->getBottom(), true);
}

void Scrollbar::scrollToTop(bool animate)
{
    this->setDesiredValue(this->minimum_, animate);
}

bool Scrollbar::isAtBottom() const
{
    return this->atBottom_;
}

bool Scrollbar::isPastBottom() const
{
    return this->currentValueAnimation_.state() ==
               QPropertyAnimation::Stopped &&
           this->getBottom() > this->minimum_ &&
           this->currentValue_ > this->getBottom() + 0.001;
}

void Scrollbar::setMaximum(qreal value)
{
    this->maximum_ = value;

    this->updateScroll();
}

void Scrollbar::offsetMaximum(qreal value)
{
    this->maximum_ += value;

    this->updateScroll();
}

void Scrollbar::resetBounds()
{
    if (this->minimum_ > 0)
    {
        this->maximum_ -= this->minimum_;
        this->desiredValue_ -= this->minimum_;
        this->currentValue_ -= this->minimum_;
        this->minimum_ = 0;
    }
}

void Scrollbar::setMinimum(qreal value)
{
    this->minimum_ = value;

    this->updateScroll();
}

void Scrollbar::offsetMinimum(qreal value)
{
    this->minimum_ += value;

    if (this->minimum_ > this->desiredValue_)
    {
        this->scrollToTop();
    }

    this->updateScroll();
}

void Scrollbar::setPageSize(qreal value)
{
    this->pageSize_ = value;

    this->updateScroll();
}

void Scrollbar::setDesiredValue(qreal value, bool animated)
{
    value = std::max(this->minimum_, std::min(this->getBottom(), value));
    if (this->jumpingToBottom_ && !areClose(this->getBottom(), value))
    {
        // A deliberate scroll away from the bottom interrupts the jump.
        this->jumpingToBottom_ = false;
        this->currentValueAnimation_.stop();
    }
    // already there - unless an animation is still heading somewhere else
    // (past a bottom that has moved up since: blank space under the chat)
    if (areClose(this->currentValue_, value) &&
        this->currentValueAnimation_.state() == QPropertyAnimation::Stopped)
    {
        this->jumpingToBottom_ = false;
        this->desiredValue_ = value;
        this->atBottom_ = areClose(this->getBottom(), value);
        return;
    }
    if (areClose(this->currentValue_, value))
    {
        this->jumpingToBottom_ = false;
        this->currentValueAnimation_.stop();
        this->desiredValue_ = value;
        this->atBottom_ = areClose(this->getBottom(), value);
        this->setCurrentValue(value);
        return;
    }

    this->desiredValue_ = value;

    this->desiredValueChanged_.invoke();

    this->atBottom_ = areClose(this->getBottom(), value);

    if (this->jumpingToBottom_)
    {
        if (this->currentValueAnimation_.state() == QPropertyAnimation::Running)
        {
            // New chat messages retarget the existing jump, without resetting
            // its elapsed time or extending the animation indefinitely.
            if (!areClose(this->currentValueAnimation_.endValue().toReal(), value))
                this->currentValueAnimation_.setEndValue(value);
            return;
        }
        this->currentValueAnimation_.setDuration(JUMP_DURATION_MS);
        this->currentValueAnimation_.setStartValue(this->currentValue_);
        this->currentValueAnimation_.setEndValue(value);
        this->currentValueAnimation_.start();
    }
    else if (animated && getSettings()->enableSmoothScrolling)
    {
        this->currentValueAnimation_.stop();
        this->currentValueAnimation_.setDuration(SCROLL_DURATION_MS);
        this->currentValueAnimation_.setStartValue(this->currentValue_);
        this->currentValueAnimation_.setEndValue(value);
        this->currentValueAnimation_.start();
    }
    else
    {
        if (this->currentValueAnimation_.state() != QPropertyAnimation::Stopped)
        {
            this->currentValueAnimation_.setEndValue(value);
        }
        else
        {
            this->setCurrentValue(value);
            this->resetBounds();
        }
    }
}

qreal Scrollbar::getMaximum() const
{
    return this->maximum_;
}

qreal Scrollbar::getMinimum() const
{
    return this->minimum_;
}

qreal Scrollbar::getPageSize() const
{
    return this->pageSize_;
}

qreal Scrollbar::getBottom() const
{
    return this->maximum_ - this->pageSize_;
}

qreal Scrollbar::getDesiredValue() const
{
    return this->desiredValue_;
}

qreal Scrollbar::getCurrentValue() const
{
    return this->currentValue_;
}

qreal Scrollbar::getRelativeCurrentValue() const
{
    return std::clamp(this->currentValue_ - this->minimum_, 0.0,
                      this->currentValue_);
}

void Scrollbar::offset(qreal value)
{
    this->setDesiredValue(this->desiredValue_ + value);
}

pajlada::Signals::NoArgSignal &Scrollbar::getCurrentValueChanged()
{
    return this->currentValueChanged_;
}

pajlada::Signals::NoArgSignal &Scrollbar::getDesiredValueChanged()
{
    return this->desiredValueChanged_;
}

void Scrollbar::setCurrentValue(qreal value)
{
    value = std::max(this->minimum_, std::min(this->getBottom(), value));
    if (areClose(this->currentValue_, value))
    {
        return;
    }

    this->currentValue_ = value;

    this->updateScroll();
    this->currentValueChanged_.invoke();
}

void Scrollbar::printCurrentState(const QString &prefix) const
{
    qCDebug(chatterinoWidget).nospace().noquote()
        << prefix << " { currentValue: " << this->getCurrentValue()
        << ", desiredValue: " << this->getDesiredValue()
        << ", maximum: " << this->getMaximum()
        << ", minimum: " << this->getMinimum()
        << ", pageSize: " << this->getPageSize() << " }";
}

void Scrollbar::paintEvent(QPaintEvent *)
{
    bool mouseOver = this->mouseOverLocation_ != MouseLocation::Outside;
    int xOffset =
        mouseOver ? 0 : this->width() - static_cast<int>(4.0F * this->scale());

    QPainter painter(this);
    painter.fillRect(this->rect(), this->theme->scrollbars.background);

    if (this->shouldShowThumb())
    {
        this->thumbRect_.setX(xOffset);

        if (this->mouseDownLocation_ == MouseLocation::InsideThumb)
        {
            painter.fillRect(this->thumbRect_,
                             this->theme->scrollbars.thumbSelected);
        }

        else
        {
            painter.fillRect(this->thumbRect_, this->theme->scrollbars.thumb);
        }
    }

    this->paintHighlights(painter, this->rect());
}

void Scrollbar::paintHighlights(QPainter &painter, const QRect &area,
                                bool compact) const
{
    if (!this->shouldShowHighlights() || this->highlights_.empty())
    {
        return;
    }

    const bool enableRedeemedHighlights = getSettings()->enableRedeemedHighlight;
    const bool enableFirstMessageHighlights = getSettings()->enableFirstMessageHighlight;
    const auto count = this->highlightRows_;
    const float step = float(area.height()) / float(count);
    const int markerHeight = compact
        ? std::max(1, qRound(std::min(step, 8.0F * this->scale())))
        : static_cast<int>(std::ceil(std::max(this->scale() * 2.0F, step)));
    const int markerWidth = std::max(1, area.width() / 4);

    const auto draw = [&](const ScrollbarHighlight &highlight, int y) {
        auto color = highlight.getColor();
        color.setAlpha(255);
        switch (highlight.getStyle())
        {
            case ScrollbarHighlight::Default: {
                const int x = compact ? area.right() - markerWidth + 1
                                      : area.left() + area.width() / 8 * 3;
                painter.fillRect(x, y, markerWidth, markerHeight, color);
                break;
            }
            case ScrollbarHighlight::Line:
                painter.fillRect(area.left(), y, area.width(), 1, color);
                break;
            case ScrollbarHighlight::None:
                break;
        }
    };
    // Opaque rectangles of the same style at the same position overwrite
    // one another. Keep the last of each run, preserving order across styles.
    const bool combine =
        painter.opacity() == 1.0 &&
        painter.compositionMode() == QPainter::CompositionMode_SourceOver &&
        !painter.testRenderHint(QPainter::Antialiasing) &&
        painter.deviceTransform().type() <= QTransform::TxScale;
    const ScrollbarHighlight *pending = nullptr;
    int pendingY = 0;
    for (const auto &mark : this->highlights_)
    {
        const auto i = mark.row - this->firstRow_;
        const auto &highlight = mark.value;
        if ((highlight.isRedeemedHighlight() && !enableRedeemedHighlights) ||
            (highlight.isFirstMessageHighlight() &&
             !enableFirstMessageHighlights))
        {
            continue;
        }

        const int offset =
            compact
                ? qRound(step * (float(i) + 0.5F) - float(markerHeight) / 2.0F)
                : static_cast<int>(step * float(i));
        const int y = area.top() + offset;

        if (pending && (!combine || y != pendingY ||
                        pending->getStyle() != highlight.getStyle()))
        {
            draw(*pending, pendingY);
        }
        pending = &highlight;
        pendingY = y;
    }
    if (pending)
    {
        draw(*pending, pendingY);
    }
}

void Scrollbar::resizeEvent(QResizeEvent *)
{
    this->resize(static_cast<int>(16 * this->scale()), this->height());
}

void Scrollbar::mouseMoveEvent(QMouseEvent *event)
{
    if (!this->shouldHandleMouseEvents())
    {
        return;
    }

    if (this->mouseDownLocation_ == MouseLocation::Outside)
    {
        auto moveLocation = this->locationOfMouseEvent(event);
        if (this->mouseOverLocation_ != moveLocation)
        {
            this->mouseOverLocation_ = moveLocation;
            this->update();
        }
    }
    else if (this->mouseDownLocation_ == MouseLocation::InsideThumb)
    {
        qreal delta =
            static_cast<qreal>(event->pos().y() - this->lastMousePosition_.y());

        this->setDesiredValue(
            this->desiredValue_ +
            (delta / std::max<qreal>(0.00000002, this->trackHeight_)) *
                this->maximum_);
    }

    this->lastMousePosition_ = event->pos();
}

void Scrollbar::mousePressEvent(QMouseEvent *event)
{
    if (!this->shouldHandleMouseEvents())
    {
        return;
    }

    this->mouseDownLocation_ = this->locationOfMouseEvent(event);
    this->update();
}

void Scrollbar::mouseReleaseEvent(QMouseEvent *event)
{
    if (!this->shouldHandleMouseEvents())
    {
        return;
    }

    auto releaseLocation = this->locationOfMouseEvent(event);
    if (this->mouseDownLocation_ != releaseLocation)
    {
        this->mouseDownLocation_ = MouseLocation::Outside;
        return;
    }

    switch (releaseLocation)
    {
        case MouseLocation::AboveThumb:

            this->setDesiredValue(this->desiredValue_ - SCROLL_DELTA, true);
            break;
        case MouseLocation::BelowThumb:

            this->setDesiredValue(this->desiredValue_ + SCROLL_DELTA, true);
            break;
        default:
            break;
    }

    this->mouseDownLocation_ = MouseLocation::Outside;
    this->update();
}

void Scrollbar::leaveEvent(QEvent *)
{
    this->mouseOverLocation_ = MouseLocation::Outside;
    this->update();
}

void Scrollbar::updateScroll()
{
    this->trackHeight_ = this->height() - MIN_THUMB_HEIGHT - 1;

    auto nMessages = std::max<qreal>(1.0, this->maximum_ - this->minimum_);

    this->thumbRect_ = QRect{
        0,
        static_cast<int>((this->getRelativeCurrentValue()) / nMessages *
                         this->trackHeight_) +
            1,
        this->width(),
        static_cast<int>(this->pageSize_ / nMessages * this->trackHeight_) +
            MIN_THUMB_HEIGHT,
    };

    this->update();
}

void Scrollbar::setHideThumb(bool hideThumb)
{
    if (this->hideThumb == hideThumb)
    {
        return;
    }

    this->hideThumb = hideThumb;
    this->update();
}

bool Scrollbar::shouldShowThumb() const
{
    return !(this->hideThumb || this->settingHideThumb);
}

void Scrollbar::setHideHighlights(bool hideHighlights)
{
    if (this->hideHighlights == hideHighlights)
    {
        return;
    }

    this->hideHighlights = hideHighlights;
    this->update();
}

bool Scrollbar::shouldShowHighlights() const
{
    return !(this->hideHighlights || this->settingHideHighlights);
}

bool Scrollbar::shouldHandleMouseEvents() const
{
    return this->shouldShowThumb();
}

Scrollbar::MouseLocation Scrollbar::locationOfMouseEvent(
    QMouseEvent *event) const
{
    int y = event->pos().y();

    if (y < this->thumbRect_.y())
    {
        return MouseLocation::AboveThumb;
    }

    if (this->thumbRect_.contains(2, y))
    {
        return MouseLocation::InsideThumb;
    }

    return MouseLocation::BelowThumb;
}

}  // namespace chatterino
