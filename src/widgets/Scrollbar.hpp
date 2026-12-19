// SPDX-FileCopyrightText: 2017 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include "widgets/BaseWidget.hpp"
#include "widgets/helper/ScrollbarHighlight.hpp"

#include <boost/circular_buffer.hpp>
#include <pajlada/signals/signal.hpp>
#include <pajlada/signals/signalholder.hpp>
#include <QList>
#include <QPropertyAnimation>
#include <QWidget>

#include <vector>

class QPainter;

namespace chatterino {

class ChannelView;

class Scrollbar : public BaseWidget
{
    Q_OBJECT

public:
    Scrollbar(size_t messagesLimit, ChannelView *parent);

    boost::circular_buffer<ScrollbarHighlight> getHighlights() const;
    void addHighlight(ScrollbarHighlight highlight);
    void addHighlightsAtStart(
        const std::vector<ScrollbarHighlight> &highlights_);
    void replaceHighlight(size_t index, ScrollbarHighlight replacement);

    struct InsertedMark {
        size_t index;
        ScrollbarHighlight value;
    };
    bool mergeHighlights(size_t previousSize, size_t newSize,
                         const std::vector<InsertedMark> &inserted);
    void clearHighlights();
    void setMessageLimit(size_t limit);

    void scrollToBottom(bool animate = false);
    /// Explicit user action: animate independently of automatic chat scrolling.
    void jumpToBottom();
    void scrollToTop(bool animate = false);
    bool isAtBottom() const;
    /// Shown past the end (the page grew under it, e.g. messages got
    /// shorter): blank space below the last message. False while animating.
    bool isPastBottom() const;

    qreal getMaximum() const;
    void setMaximum(qreal value);
    void offsetMaximum(qreal value);

    qreal getMinimum() const;
    void setMinimum(qreal value);
    void offsetMinimum(qreal value);

    void resetBounds();

    qreal getPageSize() const;
    void setPageSize(qreal value);

    qreal getDesiredValue() const;
    void setDesiredValue(qreal value, bool animated = false);

    qreal getBottom() const;
    qreal getCurrentValue() const;

    qreal getRelativeCurrentValue() const;

    void setHideThumb(bool hideThumb);

    bool shouldShowThumb() const;

    void setHideHighlights(bool hideHighlights);

    bool shouldShowHighlights() const;
    void paintHighlights(QPainter &painter, const QRect &area,
                         bool compact = false) const;

    bool shouldHandleMouseEvents() const;

    void offset(qreal value);
    pajlada::Signals::NoArgSignal &getCurrentValueChanged();
    pajlada::Signals::NoArgSignal &getDesiredValueChanged();
    void setCurrentValue(qreal value);

    void printCurrentState(
        const QString &prefix = QStringLiteral("Scrollbar")) const;

    Q_PROPERTY(qreal desiredValue_ READ getDesiredValue WRITE setDesiredValue)

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    Q_PROPERTY(qreal currentValue_ READ getCurrentValue WRITE setCurrentValue)

    void updateScroll();

    enum class MouseLocation {

        Outside,

        AboveThumb,

        InsideThumb,

        BelowThumb,
    };

    MouseLocation locationOfMouseEvent(QMouseEvent *event) const;

    QPropertyAnimation currentValueAnimation_;
    bool jumpingToBottom_ = false;

    // Row numbers stay stable when the oldest message scrolls off. Empty
    // rows count towards the scale but require no storage or paint work.
    struct MarkedRow {
        qint64 row;
        ScrollbarHighlight value;
    };
    QList<MarkedRow> highlights_;
    qint64 firstRow_ = 0;
    size_t highlightRows_ = 0;
    size_t messageLimit_;
    void trimHighlights();

    bool atBottom_{true};

    bool hideThumb{false};

    bool settingHideThumb{false};

    bool hideHighlights = false;

    bool settingHideHighlights{false};

    MouseLocation mouseOverLocation_ = MouseLocation::Outside;
    MouseLocation mouseDownLocation_ = MouseLocation::Outside;
    QPoint lastMousePosition_;

    int trackHeight_ = 100;

    QRect thumbRect_;

    qreal maximum_ = 0;
    qreal minimum_ = 0;
    qreal pageSize_ = 0;
    qreal desiredValue_ = 0;
    qreal currentValue_ = 0;

    pajlada::Signals::NoArgSignal currentValueChanged_;
    pajlada::Signals::NoArgSignal desiredValueChanged_;

    pajlada::Signals::SignalHolder signalHolder;
};

}  // namespace chatterino
