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
    , highlights_(messagesLimit)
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
    return this->highlights_;
}

void Scrollbar::setMessageLimit(size_t limit)
{
    this->messageLimit_ = limit;
    this->highlights_.rset_capacity(limit == 0 ? std::max(size_t(1000), this->highlights_.size()) : limit);
}

void Scrollbar::reserveHighlights(size_t count)
{
    if (this->messageLimit_ == 0 && this->highlights_.size() + count > this->highlights_.capacity())
        this->highlights_.set_capacity(std::max(this->highlights_.size() + count, this->highlights_.capacity() * 2));
}

void Scrollbar::addHighlight(ScrollbarHighlight highlight)
{
    this->reserveHighlights(1);
    this->highlights_.push_back(std::move(highlight));
}

void Scrollbar::addHighlightsAtStart(
    const std::vector<ScrollbarHighlight> &highlights)
{
    this->reserveHighlights(highlights.size());
    size_t nItems = std::min(highlights.size(), this->highlights_.capacity() -
                                                    this->highlights_.size());

    if (nItems == 0)
    {
        return;
    }

    for (size_t i = 0; i < nItems; i++)
    {
        this->highlights_.push_front(highlights[highlights.size() - 1 - i]);
    }
}

void Scrollbar::replaceHighlight(size_t index, ScrollbarHighlight replacement)
{
    if (this->highlights_.size() <= index)
    {
        return;
    }

    this->highlights_[index] = std::move(replacement);
}

void Scrollbar::clearHighlights()
{
    this->highlights_.clear();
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
    const auto count = this->highlights_.size();
    const float step = float(area.height()) / float(count);
    const int markerHeight = compact
        ? std::max(1, qRound(std::min(step, 8.0F * this->scale())))
        : static_cast<int>(std::ceil(std::max(this->scale() * 2.0F, step)));
    const int markerWidth = std::max(1, area.width() / 4);

    for (size_t i = 0; i < count; ++i)
    {
        const auto &highlight = this->highlights_[i];
        if (highlight.isNull() ||
            (highlight.isRedeemedHighlight() && !enableRedeemedHighlights) ||
            (highlight.isFirstMessageHighlight() && !enableFirstMessageHighlights))
        {
            continue;
        }

        auto color = highlight.getColor();
        color.setAlpha(255);
        const int offset = compact
            ? qRound(step * (float(i) + 0.5F) - float(markerHeight) / 2.0F)
            : static_cast<int>(step * float(i));
        const int y = area.top() + offset;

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
