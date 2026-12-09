// SPDX-License-Identifier: MIT
#pragma once

#include "common/UiLanguage.hpp"
#include "widgets/helper/UsercardChrome.hpp"

#include <QElapsedTimer>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonValue>
#include <QLabel>
#include <QPainter>
#include <QPointer>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QScopedValueRollback>
#include <QScreen>
#include <QSignalBlocker>
#include <QTimer>
#include <QToolButton>
#include <QVariantAnimation>
#include <QVBoxLayout>
#include <QWheelEvent>

#ifdef Q_OS_WIN
#    include <QWinEventNotifier>
#    include <qt_windows.h>
#endif

#include <algorithm>
#include <functional>
#include <memory>
#include <optional>
#include <utility>

namespace chatterino {

struct ChannelBanTimelineEvent
{
    QString date;
    QString status;
    QString message;
    bool resolved = false;
    bool automod = false;
};

struct ChannelBanTimelinePage
{
    QList<ChannelBanTimelineEvent> events;
    QJsonValue next;
};

using ChannelBanTimelineReply = std::function<void(std::optional<ChannelBanTimelinePage>)>;
using ChannelBanTimelineLoader = std::function<void(QJsonValue, QObject *, ChannelBanTimelineReply)>;

class ChannelBanButton final : public QToolButton
{
public:
    ChannelBanButton(bool disclosure, bool light, QWidget *parent)
        : QToolButton(parent)
        , disclosure_(disclosure)
        , colors_(usercardChrome::palette(light))
    {
        this->setCursor(Qt::PointingHandCursor);
        this->setFocusPolicy(Qt::StrongFocus);
        this->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        this->setCheckable(disclosure);
    }

    void updatePalette(bool light)
    {
        this->colors_ = usercardChrome::palette(light);
        this->update();
    }

    QSize sizeHint() const override
    {
        const auto font = this->fontMetrics();
        return {font.horizontalAdvance(this->text()) + (this->disclosure_ ? 31 : 18),
                font.height() + 8};
    }

    QSize minimumSizeHint() const override
    {
        return this->sizeHint();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const bool highlighted = this->isEnabled() &&
            (this->underMouse() || this->hasFocus() || this->isChecked());
        auto fill = QColor(highlighted ? this->colors_.accent : this->colors_.border);
        fill.setAlpha(highlighted ? 36 : 43);
        auto rim = QColor(highlighted ? this->colors_.accent : this->colors_.border);
        const auto box = QRectF(this->rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        painter.setPen(rim);
        painter.setBrush(fill);
        painter.drawRoundedRect(box, 6, 6);
        painter.setPen(QColor(this->isEnabled() ? this->colors_.foreground : this->colors_.muted));
        painter.drawText(this->rect().adjusted(9, 0, this->disclosure_ ? -22 : -9, 0),
                         Qt::AlignVCenter | Qt::AlignLeft, this->text());
        if (!this->disclosure_)
            return;
        const auto center = QPointF(this->width() - 12.5, box.center().y());
        auto ink = QPen(QColor(highlighted ? this->colors_.accent : this->colors_.muted), 1.4);
        ink.setCapStyle(Qt::RoundCap);
        ink.setJoinStyle(Qt::RoundJoin);
        painter.setPen(ink);
        painter.setBrush(Qt::NoBrush);
        const bool open = this->isChecked();
        const QPointF points[] = {
            center + (open ? QPointF(-2.8, -1.3) : QPointF(-1.3, -2.8)),
            center + (open ? QPointF(0, 1.5) : QPointF(1.5, 0)),
            center + (open ? QPointF(2.8, -1.3) : QPointF(-1.3, 2.8)),
        };
        painter.drawPolyline(points, 3);
    }

private:
    bool disclosure_;
    usercardChrome::Palette colors_;
};

inline void styleChannelBanTimeline(QWidget *panel, bool light)
{
    const auto colors = usercardChrome::palette(light);
    panel->setStyleSheet(QStringLiteral(
        "QFrame#ChannelBanTimelineEvent {background:%1;border:1px solid %2;border-radius:7px;}"
        "QLabel#ChannelBanTimelineState {color:%3;background:%2;border-radius:4px;padding:2px 6px;}"
        "QLabel#ChannelBanTimelineState[resolved=false] {color:%4;background:%5;}"
        "QLabel#ChannelBanTimelineDate {color:%6;background:transparent;}"
        "QLabel#ChannelBanTimelineMessage {color:%3;background:transparent;"
        "border:0;border-left:2px solid %2;padding:1px 5px;}"
        "QLabel#ChannelBanTimelineMessage[missing=true] {color:%6;}"
        "QLabel#ChannelBanTimelineMessage[automod=true] {color:%7;}")
        .arg(colors.panel, colors.border, colors.foreground,
             light ? QStringLiteral("#a8273e") : QStringLiteral("#ffadb8"),
             light ? QStringLiteral("#f6dce1") : QStringLiteral("#472930"),
             colors.muted, light ? QStringLiteral("#214a83") : QStringLiteral("#a8ceff")));
}

// During opening, freeze only the part of the viewport below the selected
// row. The real rows are already at their final geometry. Painting the seam
// between two cached surfaces avoids a scroll layout pass on every frame.
class ChannelBanOpeningOverlay final : public QWidget
{
public:
    ChannelBanOpeningOverlay(QWidget *viewport, QRect area, QPixmap before,
                             QPixmap after, int distance, int duration,
                             std::function<void()> finished)
        : QWidget(viewport)
        , before_(std::move(before))
        , after_(std::move(after))
        , timer_(this)
        , distance_(distance)
        , duration_(duration)
        , finished_(std::move(finished))
    {
        this->setObjectName("ChannelBanOpeningOverlay");
        this->setGeometry(area);
        this->setAttribute(Qt::WA_OpaquePaintEvent);
        this->timer_.setTimerType(Qt::PreciseTimer);
        const auto refreshRate = this->screen() ? this->screen()->refreshRate() : 120.0;
        this->timer_.setInterval(qRound(1000.0 / std::clamp(refreshRate, 120.0, 144.0)));
        QObject::connect(&this->timer_, &QTimer::timeout, this, [this] {
            this->drawNextFrame();
        });
#ifdef Q_OS_WIN
        // Some Windows GUI sessions deliver even precise Qt timers only at
        // the system timer's ~15.6 ms cadence. Opt in for this timer only.
        this->frameWake_.reset(CreateWaitableTimerExW(
            nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
            TIMER_MODIFY_STATE | SYNCHRONIZE));
        this->frameNotifier_.setHandle(this->frameWake_.get());
        QObject::connect(&this->frameNotifier_, &QWinEventNotifier::activated, this, [this] {
            this->drawNextFrame();
        });
#endif
    }

    void start()
    {
        this->show();
        this->raise();
        this->clock_.start();
#ifdef Q_OS_WIN
        LARGE_INTEGER due{};
        due.QuadPart = -10000LL * this->timer_.interval();
        if (this->frameWake_ && SetWaitableTimer(this->frameWake_.get(), &due,
                                               this->timer_.interval(), nullptr, nullptr, FALSE))
        {
            this->frameNotifier_.setEnabled(true);
            return;
        }
#endif
        this->timer_.start();
    }

    void stop()
    {
        this->timer_.stop();
#ifdef Q_OS_WIN
        if (this->frameNotifier_.isEnabled())
        {
            this->frameNotifier_.setEnabled(false);
            CancelWaitableTimer(this->frameWake_.get());
        }
#endif
        this->hide();
    }

    int paintedOffset() const
    {
        return this->paintedOffset_;
    }

    void complete()
    {
        this->stop();
        this->finished_();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setClipRect(0, 0, this->width(), this->offset_);
        painter.drawPixmap(0, 0, this->after_);
        painter.setClipRect(0, this->offset_, this->width(), this->height() - this->offset_);
        painter.drawPixmap(0, this->offset_ - this->y(), this->before_);
        this->paintedOffset_ = this->offset_;
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        event->accept();
        this->complete();
    }

    void wheelEvent(QWheelEvent *event) override
    {
        // Reveal live content in time for the viewport to handle the wheel.
        event->ignore();
        this->complete();
    }

private:
    void drawNextFrame()
    {
        const double progress = this->clock_.nsecsElapsed() / (this->duration_ * 1.0e6);
        if (progress >= 1.0)
        {
            this->complete();
            return;
        }
        const int offset = qRound(this->distance_ * this->easing_.valueForProgress(progress));
        if (this->offset_ == offset)
            return;
        this->offset_ = offset;
        // Submit only the cached transition layer on this frame.
        this->repaint();
    }

    QPixmap before_;
    QPixmap after_;
    QElapsedTimer clock_;
    QTimer timer_;
#ifdef Q_OS_WIN
    std::unique_ptr<void, decltype(&CloseHandle)> frameWake_{nullptr, &CloseHandle};
    QWinEventNotifier frameNotifier_{this};
#endif
    QEasingCurve easing_{QEasingCurve::InOutSine};
    int distance_;
    int duration_;
    std::function<void()> finished_;
    int offset_ = 0;
    int paintedOffset_ = 0;
};
class ChannelBanTimelineViewport final : public QWidget
{
public:
    explicit ChannelBanTimelineViewport(QWidget *parent)
        : QWidget(parent)
        , content_(new QWidget(this))
    {
        this->setObjectName("ChannelBanTimeline");
        this->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        this->setFixedHeight(0);
        this->hide();
        // Keep the Qt range constant. Changing an endpoint on a stopped
        // animation can publish a value at its old time before start().
        this->animation_.setStartValue(0.);
        this->animation_.setEndValue(1.);
        this->animation_.setEasingCurve(QEasingCurve::InOutSine);
        QObject::connect(&this->animation_, &QVariantAnimation::valueChanged, this,
                         [this](const QVariant &value) {
                             const auto height = qRound(this->startHeight_ +
                                 (this->targetHeight_ - this->startHeight_) * value.toReal());
                             this->applyHeight(height);
                         });
        QObject::connect(&this->animation_, &QVariantAnimation::finished, this, [this] {
            this->settle();
        });
        this->content_->installEventFilter(this);
    }

    ~ChannelBanTimelineViewport() override
    {
        delete this->opening_.data();
    }

    QWidget *content() const
    {
        return this->content_;
    }

    int displayedHeight() const
    {
        if (this->opening_)
            return this->openingBaseHeight_ + this->opening_->paintedOffset();
        return this->preparingOpening_ ? this->openingBaseHeight_ : this->visibleHeight_;
    }

    bool isAnimating() const
    {
        return this->opening_ || this->animation_.state() == QAbstractAnimation::Running;
    }

    void reveal(bool opened)
    {
        this->opened_ = opened;
        this->fitContents();
    }

    void contentReady()
    {
        this->ready_ = true;
        this->fitContents();
    }

    void fitContents()
    {
        if (this->preparingOpening_)
            return;
        auto *layout = this->content_->layout();
        if (!layout)
            return;
        const auto margins = this->parentWidget()->layout()->contentsMargins();
        const int width = std::max(1, this->parentWidget()->width() - margins.left() - margins.right());
        const int heightForWidth = layout->totalHeightForWidth(width);
        const int fullHeight = heightForWidth >= 0 ? heightForWidth : layout->totalSizeHint().height();
        this->content_->resize(width, fullHeight);
        const int target = this->opened_ && this->ready_ ? fullHeight : 0;
        if (this->isAnimating() && this->settledHeight_ == target)
            return;

        this->stopOpening(true);
        this->animation_.stop();
        this->settledHeight_ = target;
        if (this->visibleHeight_ == target)
        {
            this->settle();
            return;
        }

        // Only the visible part moves. The rest stays accessible through
        // the existing scrollbar once the transition settles.
        const int limit = this->motionLimit();
        if (target > this->visibleHeight_ && limit > this->visibleHeight_ &&
            this->startOpening())
            return;
        this->startHeight_ = std::min(this->visibleHeight_, limit);
        this->targetHeight_ = std::min(target, limit);
        if (this->startHeight_ == this->targetHeight_)
        {
            this->settle();
            return;
        }

        const int distance = std::abs(this->targetHeight_ - this->startHeight_);
        {
            const QSignalBlocker reset(&this->animation_);
            this->animation_.setCurrentTime(0);
            this->animation_.setDuration(durationForDistance(distance));
        }
        this->animation_.start();
        this->applyHeight(this->startHeight_, true);
        if (target > 0 && this->isHidden())
            this->show();
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (this->opening_ && watched == this->opening_->parentWidget() &&
            (event->type() == QEvent::Resize || event->type() == QEvent::Hide))
            this->stopOpening(false);
        if (watched == this->content_ && event->type() == QEvent::LayoutRequest)
            this->fitContents();
        return QWidget::eventFilter(watched, event);
    }

    void resizeEvent(QResizeEvent *event) override
    {
        QWidget::resizeEvent(event);
        if (event->size().width() != event->oldSize().width())
            this->fitContents();
    }

private:
    static int durationForDistance(int distance)
    {
        return std::clamp(240 + 3 * distance / 4, 240, 700);
    }

    bool startOpening()
    {
        auto *scroll = this->scrollArea();
        if (!scroll || !scroll->viewport()->isVisible())
            return false;

        auto *viewport = scroll->viewport();
        this->openingBaseHeight_ = this->visibleHeight_;
        // Grabbing the viewport can activate pending layouts synchronously.
        const QScopedValueRollback prepare(this->preparingOpening_, true);
        for (auto *other : viewport->findChildren<QWidget *>(
                 QStringLiteral("ChannelBanOpeningOverlay"), Qt::FindDirectChildrenOnly))
        {
            if (other->isVisible())
                static_cast<ChannelBanOpeningOverlay *>(other)->complete();
        }
        const auto before = viewport->grab();
        if (before.isNull())
            return false;

        this->show();
        this->applyHeight(this->settledHeight_, true);
        const int top = std::max(0, this->mapTo(viewport, QPoint()).y() + this->openingBaseHeight_);
        const QRect area(0, top, viewport->width(), viewport->height() - top);
        const int distance = std::min(area.height(), this->settledHeight_ - this->openingBaseHeight_);
        if (area.isEmpty() || distance <= 0)
            return true;

        const auto after = viewport->grab(area);
        if (after.isNull())
            return true;
        this->opening_ = new ChannelBanOpeningOverlay(
            viewport, area, before, after, distance, durationForDistance(distance),
            [this] { this->stopOpening(false); });
        viewport->installEventFilter(this);
        QObject::connect(scroll->verticalScrollBar(), &QScrollBar::valueChanged,
                         this->opening_, [this, opening = this->opening_.data()] {
                             if (this->opening_ == opening)
                                 this->stopOpening(false);
                         });
        this->opening_->start();
        return true;
    }

    void stopOpening(bool keepVisibleHeight)
    {
        auto *opening = this->opening_.data();
        if (!opening)
            return;
        const int height = this->displayedHeight();
        this->opening_.clear();
        if (keepVisibleHeight)
        {
            this->openingBaseHeight_ = height;
            const QScopedValueRollback prepare(this->preparingOpening_, true);
            this->applyHeight(height, true);
        }
        opening->stop();
        opening->deleteLater();
    }

    QScrollArea *scrollArea() const
    {
        for (auto *parent = this->parentWidget(); parent; parent = parent->parentWidget())
        {
            if (auto *scroll = qobject_cast<QScrollArea *>(parent))
                return scroll;
        }
        return nullptr;
    }

    int motionLimit() const
    {
        const auto *scroll = this->scrollArea();
        if (!scroll)
            return QWIDGETSIZE_MAX;
        const auto *viewport = scroll->viewport();
        const auto *row = this->parentWidget();
        // The closed panel has no layout position yet. Its insertion point
        // is just after the currently visible content in the row.
        const int top = this->isHidden()
            ? row->mapTo(viewport, QPoint(0, row->height() -
                                               row->layout()->contentsMargins().bottom())).y()
            : this->mapTo(viewport, QPoint()).y();
        return std::max(0, viewport->height() - top);
    }

    void applyHeight(int height, bool settleScroll = false)
    {
        if (this->visibleHeight_ == height)
            return;
        const bool shrinking = height < this->visibleHeight_;
        this->visibleHeight_ = height;
        auto *scroll = settleScroll || shrinking ? this->scrollArea() : nullptr;
        auto *layout = scroll && scroll->widget() ? scroll->widget()->layout() : nullptr;
        if (!layout)
        {
            this->setFixedHeight(height);
            return;
        }

        // Resolve the inner row before updating the scroll area's minimum
        // height. Painting during this change can use the new row height
        // with the old, much taller scroll contents and shift every row.
        auto *viewport = scroll->viewport();
        const bool updatesEnabled = viewport->updatesEnabled();
        if (updatesEnabled)
            viewport->setUpdatesEnabled(false);
        this->setFixedHeight(height);
        this->parentWidget()->layout()->activate();
        layout->activate();
        scroll->setWidgetResizable(scroll->widgetResizable());
        layout->activate();
        if (updatesEnabled)
            viewport->setUpdatesEnabled(true);
    }

    void settle()
    {
        this->applyHeight(this->settledHeight_, true);
        this->setVisible(this->settledHeight_ > 0);
    }

    QWidget *content_;
    QVariantAnimation animation_;
    QPointer<ChannelBanOpeningOverlay> opening_;
    int openingBaseHeight_ = 0;
    bool preparingOpening_ = false;
    int startHeight_ = 0;
    int targetHeight_ = 0;
    int visibleHeight_ = 0;
    int settledHeight_ = 0;
    bool opened_ = false;
    bool ready_ = false;
};

inline QLabel *channelBanLabel(const QString &text, const char *name, const QFont &font, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setTextFormat(Qt::PlainText);
    label->setObjectName(QString::fromLatin1(name));
    label->setFont(font);
    return label;
}

inline void appendChannelBanEvent(QVBoxLayout *list, const ChannelBanTimelineEvent &event, const QFont &font)
{
    auto *card = new QFrame(list->parentWidget());
    card->setObjectName("ChannelBanTimelineEvent");
    auto *body = new QVBoxLayout(card);
    body->setContentsMargins(8, 6, 8, 6);
    body->setSpacing(4);
    auto *top = new QHBoxLayout;
    auto *status = channelBanLabel(event.status, "ChannelBanTimelineState", font, card);
    status->setProperty("resolved", event.resolved);
    status->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    status->setWordWrap(true);
    top->addWidget(status, 0, Qt::AlignLeft | Qt::AlignVCenter);
    top->addStretch();
    auto *date = channelBanLabel(event.date, "ChannelBanTimelineDate", font, card);
    top->addWidget(date, 0, Qt::AlignRight | Qt::AlignVCenter);
    body->addLayout(top);
    const auto missing = event.message.isEmpty() && !event.automod;
    auto *message = channelBanLabel(event.automod ? uiText("Ban after AutoMod")
                                      : missing ? uiText("Message unavailable") : event.message,
                                    "ChannelBanTimelineMessage", font, card);
    message->setProperty("missing", missing);
    message->setProperty("automod", event.automod);
    message->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    message->setWordWrap(true);
    if (!missing && !event.automod)
        message->setTextInteractionFlags(Qt::TextSelectableByMouse);
    body->addWidget(message);
    list->insertWidget(list->count() - 1, card);
}

inline void addChannelBanTimeline(QToolButton *toggle, QVBoxLayout *card,
                                  ChannelBanTimelineLoader loader, bool light = false)
{
    auto *panel = new ChannelBanTimelineViewport(card->parentWidget());
    auto *layout = new QVBoxLayout(panel->content());
    layout->setContentsMargins(0, 3, 0, 0);
    layout->setSpacing(5);
    auto *more = new ChannelBanButton(false, light, panel->content());
    more->setObjectName("ChannelBanTimelineMore");
    more->setFont(toggle->font());
    layout->addWidget(more, 0, Qt::AlignLeft);
    styleChannelBanTimeline(panel, light);
    card->addWidget(panel);

    struct State
    {
        QJsonValue cursor;
        bool loaded = false;
        bool reload = false;
    };
    auto state = std::make_shared<State>();
    const auto load = [panel, layout, more, state, loader = std::move(loader)] {
        if (!more->isEnabled())
            return;
        more->setText(uiText("Loading ban history…"));
        more->setEnabled(false);
        panel->fitContents();
        loader(state->reload ? QJsonValue{} : state->cursor, panel,
            [alive = QPointer<ChannelBanTimelineViewport>(panel), layout, more, state](auto page) {
                if (!alive)
                    return;
                if (!page)
                {
                    state->reload = state->loaded;
                    more->setText(uiText("Try again"));
                    more->setEnabled(true);
                    alive->contentReady();
                    return;
                }
                if (state->reload)
                {
                    while (layout->count() > 1)
                    {
                        auto *item = layout->takeAt(0);
                        delete item->widget();
                        delete item;
                    }
                    state->reload = false;
                }
                state->loaded = true;
                if (layout->count() == 1 && page->events.isEmpty())
                    layout->insertWidget(0, channelBanLabel(uiText("No recorded bans."),
                                         "ChannelBanTimelineEmpty", more->font(), alive->content()));
                for (const auto &event : page->events)
                    appendChannelBanEvent(layout, event, more->font());
                state->cursor = page->next;
                more->setText(uiText("Show older bans"));
                more->setEnabled(true);
                more->setVisible(!state->cursor.isNull() && !state->cursor.isUndefined());
                alive->contentReady();
            });
    };
    QObject::connect(more, &QToolButton::clicked, panel, load);
    QObject::connect(toggle, &QToolButton::toggled, panel, [=](bool opened) {
        if (opened && !state->loaded)
            load();
        panel->reveal(opened);
    });
}

}  // namespace chatterino
