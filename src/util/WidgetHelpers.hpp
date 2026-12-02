// SPDX-FileCopyrightText: 2023 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include <QSize>

class QApplication;
class QWidget;
class QPoint;
class QScreen;
class QRect;

namespace chatterino::widgets {

enum class BoundsChecking {

    Off,

    CursorPosition,

    DesiredPosition,
};

// Measure an already configured layout in logical pixels and keep its opening
// size inside the target work area wherever the widget's minimum permits it.
void fitWindowToContent(QWidget *window, const QScreen *screen = nullptr,
                        QSize preferred = {});

// Apply content measurement on the first opening of ordinary Qt dialogs.
void installInitialDialogSizing(QApplication &application);

QRect checkInitialBounds(QRect initialBounds,
                         BoundsChecking mode = BoundsChecking::DesiredPosition);

void moveWindowTo(QWidget *window, QPoint position,
                  BoundsChecking mode = BoundsChecking::DesiredPosition);

void showAndMoveWindowTo(QWidget *window, QPoint position,
                         BoundsChecking mode = BoundsChecking::DesiredPosition);

}  // namespace chatterino::widgets
