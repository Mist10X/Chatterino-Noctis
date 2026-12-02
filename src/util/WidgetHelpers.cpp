// SPDX-FileCopyrightText: 2023 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "util/WidgetHelpers.hpp"

#include <QApplication>
#include <QColorDialog>
#include <QCursor>
#include <QDialog>
#include <QEvent>
#include <QFileDialog>
#include <QFontDialog>
#include <QGuiApplication>
#include <QLayout>
#include <QMessageBox>
#include <QPoint>
#include <QScreen>
#include <QVariant>
#include <QWidget>

#include <algorithm>

namespace {

QPoint applyBounds(const QScreen *screen, QPoint point, QSize frameSize,
                   bool avoidCursor)
{
    if (screen == nullptr)
    {
        screen = QGuiApplication::primaryScreen();
    }

    if (screen == nullptr)
    {
        return point;
    }
    const auto bounds = screen->availableGeometry();
    const auto lastX = bounds.left() + std::max(0, bounds.width() - frameSize.width());
    const auto lastY = bounds.top() + std::max(0, bounds.height() - frameSize.height());
    if (avoidCursor && point.x() > lastX && point.y() > lastY)
    {
        point.setY(QCursor::pos().y() - frameSize.height() - 16);
    }
    return {std::clamp(point.x(), bounds.left(), lastX),
            std::clamp(point.y(), bounds.top(), lastY)};
}

void moveWithinScreen(QWidget *window, const QScreen *screen, QPoint point,
                      bool avoidCursor = false)
{
    window->move(applyBounds(screen, point, window->frameSize(), avoidCursor));
}

const QScreen *openingScreen(const QWidget &window)
{
    if (window.testAttribute(Qt::WA_Moved))
    {
        if (const auto *screen = QGuiApplication::screenAt(window.frameGeometry().center()))
        {
            return screen;
        }
    }
    return window.parentWidget() != nullptr ? window.parentWidget()->screen() :
                                              window.screen();
}

class InitialDialogSizing : public QObject
{
public:
    using QObject::QObject;

    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (event->type() != QEvent::Show || object->property("noctisInitialDialogSized").toBool())
        {
            return false;
        }
        auto *dialog = qobject_cast<QDialog *>(object);
        if (dialog == nullptr || !dialog->isWindow() ||
            dialog->windowType() == Qt::Popup || dialog->windowType() == Qt::ToolTip ||
            qobject_cast<QFileDialog *>(dialog) || qobject_cast<QMessageBox *>(dialog) ||
            qobject_cast<QColorDialog *>(dialog) || qobject_cast<QFontDialog *>(dialog))
        {
            return false;
        }

        dialog->setProperty("noctisInitialDialogSized", true);
        if (!dialog->isMaximized() && !dialog->isMinimized() && !dialog->isFullScreen())
        {
            const auto *screen = openingScreen(*dialog);
            chatterino::widgets::fitWindowToContent(dialog, screen);
            moveWithinScreen(dialog, screen, dialog->pos());
        }
        return false;
    }
};

}  // namespace

namespace chatterino::widgets {

void fitWindowToContent(QWidget *window, const QScreen *screen, QSize preferred)
{
    if (window == nullptr || window->layout() == nullptr)
    {
        return;
    }
    window->ensurePolished();
    auto *layout = window->layout();
    layout->activate();
    if (screen == nullptr)
    {
        screen = openingScreen(*window);
    }
    auto maximum = window->maximumSize();
    if (screen != nullptr)
    {
        const auto frame = (window->frameSize() - window->size()).expandedTo(QSize(0, 0));
        maximum = maximum.boundedTo(screen->availableGeometry().size() - frame);
    }
    const auto minimum = window->minimumSize();
    const auto hint = window->sizeHint().expandedTo(layout->totalSizeHint());
    const auto starting = preferred.isValid() ? preferred : window->size();
    auto target = starting.expandedTo(hint).boundedTo(maximum).expandedTo(minimum);
    if (layout->hasHeightForWidth())
    {
        const auto contentHeight = layout->totalHeightForWidth(target.width());
        target.setHeight(std::clamp(std::max(target.height(), contentHeight),
                                    minimum.height(), std::max(minimum.height(), maximum.height())));
    }
    if (target.isValid() && target != window->size())
    {
        window->resize(target);
    }
}

void installInitialDialogSizing(QApplication &application)
{
    if (application.property("noctisDialogSizingInstalled").toBool())
    {
        return;
    }
    application.setProperty("noctisDialogSizingInstalled", true);
    application.installEventFilter(new InitialDialogSizing(&application));
}

QRect checkInitialBounds(QRect initialBounds, BoundsChecking mode)
{
    switch (mode)
    {
        case BoundsChecking::Off: {
            return initialBounds;
        }
        break;

        case BoundsChecking::CursorPosition: {
            return QRect{
                applyBounds(QGuiApplication::screenAt(QCursor::pos()),
                            initialBounds.topLeft(), initialBounds.size(), true),
                initialBounds.size(),
            };
        }
        break;

        case BoundsChecking::DesiredPosition: {
            return QRect{
                applyBounds(QGuiApplication::screenAt(initialBounds.topLeft()),
                            initialBounds.topLeft(), initialBounds.size(), false),
                initialBounds.size(),
            };
        }
        break;
        default:
            assert(false && "Invalid bounds checking mode");
            return initialBounds;
    }
}

void moveWindowTo(QWidget *window, QPoint position, BoundsChecking mode)
{
    switch (mode)
    {
        case BoundsChecking::Off: {
            window->move(position);
        }
        break;

        case BoundsChecking::CursorPosition: {
            moveWithinScreen(window, QGuiApplication::screenAt(QCursor::pos()),
                             position, true);
        }
        break;

        case BoundsChecking::DesiredPosition: {
            moveWithinScreen(window, QGuiApplication::screenAt(position),
                             position);
        }
        break;
    }
}

void showAndMoveWindowTo(QWidget *window, QPoint position, BoundsChecking mode)
{
#ifdef Q_OS_WINDOWS
    window->show();

    moveWindowTo(window, position, mode);
#else
    moveWindowTo(window, position, mode);

    window->show();
#endif
}

}  // namespace chatterino::widgets
