// SPDX-FileCopyrightText: 2023 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "util/WidgetHelpers.hpp"

#include "Application.hpp"
#include "common/UiLanguage.hpp"
#include "singletons/Fonts.hpp"
#include "widgets/dialogs/NoctisDialogHeader.hpp"
#include "widgets/helper/UsercardResizeGrip.hpp"

#include <QApplication>
#include <QHBoxLayout>
#include <QPainter>
#include <QProgressDialog>
#include <QStyle>
#include <QToolButton>
#include <QWindow>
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

// Use a layout menu bar so the body keeps its original layout, focus order,
// dialog result handling and connections (including nested editors).
class DialogCaption final : public QWidget
{
public:
    explicit DialogCaption(QDialog &dialog)
        : QWidget(&dialog)
        , dialog_(dialog)
    {
        this->setObjectName("NoctisDialogHeader");
        this->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        auto *row = new QHBoxLayout(this);
        row->setSpacing(2);
        row->setContentsMargins(12, 6, 8, 6);
        row->addStretch();
        const auto makeButton = [this, row](QString id, QString label, QStyle::StandardPixmap icon) {
            auto *button = new QToolButton(this);
            button->setObjectName(id);
            button->setAccessibleName(label);
            button->setCursor(Qt::PointingHandCursor);
            button->setAutoRaise(true);
            button->setFixedSize(26, 26);
            button->setIconSize(QSize(14, 14));
            button->setIcon(this->style()->standardIcon(icon));
            button->setStyleSheet(QStringLiteral(
                "QToolButton {background:transparent; border:0; border-radius:6px; padding:0;}"
                "QToolButton:hover, QToolButton:focus {background:palette(highlight);}"));
            row->addWidget(button);
            return button;
        };
        if (dialog.windowFlags().testFlag(Qt::WindowMinimizeButtonHint))
        {
            auto *minimize = makeButton("DialogMinimize", chatterino::uiText("Minimize"),
                                        QStyle::SP_TitleBarMinButton);
            connect(minimize, &QToolButton::clicked, &dialog, &QWidget::showMinimized);
        }
        if (dialog.windowFlags().testFlag(Qt::WindowMaximizeButtonHint))
        {
            this->maximize_ = makeButton("DialogMaximize", chatterino::uiText("Maximize"),
                                         QStyle::SP_TitleBarMaxButton);
            connect(this->maximize_, &QToolButton::clicked, this, [this] { this->toggleSize(); });
        }
        this->close_ = makeButton("DialogClose", chatterino::uiText("Close"),
                                  QStyle::SP_TitleBarCloseButton);
        this->close_->setIconSize(QSize(15, 15));
        connect(this->close_, &QToolButton::clicked, &dialog, &QWidget::close);
        connect(&dialog, &QWidget::windowTitleChanged, this, [this](const QString &title) {
            this->setAccessibleName(title);
            this->update();
        });
        this->setAccessibleName(dialog.windowTitle());
        this->grip_ = new chatterino::UsercardResizeGrip(&dialog);
        this->grip_->setObjectName("NoctisDialogResizeGrip");
        dialog.installEventFilter(this);
        this->refresh();
    }

    QSize sizeHint() const override
    {
        return {this->layout()->sizeHint().width() + 120,
                std::max(38, QFontMetrics(this->headingFont()).height() + 16)};
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        const auto palette = this->dialog_.palette();
        painter.setFont(this->headingFont());
        painter.setPen(palette.windowText().color());
        const auto firstButton = this->layout()->itemAt(1)->widget();
        const QRect label(14, 0, std::max(0, firstButton->x() - 20), this->height() - 1);
        painter.drawText(label, Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine,
                         painter.fontMetrics().elidedText(this->dialog_.windowTitle(),
                                                          Qt::ElideRight, label.width()));
        auto line = palette.windowText().color();
        line.setAlpha(36);
        painter.fillRect(10, this->height() - 1, this->width() - 20, 1, line);
    }

    bool eventFilter(QObject *, QEvent *event) override
    {
        switch (event->type())
        {
            case QEvent::Resize:
            case QEvent::Show:
            case QEvent::WindowStateChange:
                this->syncGrip();
                break;
            case QEvent::FontChange:
            case QEvent::PaletteChange:
                this->refresh();
                break;
            default:
                break;
        }
        return false;
    }

    void mouseDoubleClickEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton && this->maximize_)
            this->toggleSize();
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() != Qt::LeftButton)
            return;
        this->manualMove_ = false;
        if (auto *handle = this->dialog_.windowHandle(); handle && handle->startSystemMove())
            return;
        this->manualMove_ = !this->dialog_.isMaximized();
        this->offset_ = event->globalPosition().toPoint() - this->dialog_.pos();
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (this->manualMove_ && event->buttons().testFlag(Qt::LeftButton))
            this->dialog_.move(event->globalPosition().toPoint() - this->offset_);
    }

private:
    QFont headingFont() const
    {
        auto font = this->dialog_.font();
        if (!this->dialog_.testAttribute(Qt::WA_SetFont))
        {
            if (auto *app = chatterino::tryGetApp(); app && app->getFonts())
                font = app->getFonts()->getFont(chatterino::FontStyle::ChatMedium, 1.F);
        }
        font.setWeight(std::max(QFont::DemiBold, font.weight()));
        return font;
    }

    void refresh()
    {
        const bool dark = this->dialog_.palette().window().color().lightness() < 128;
        this->close_->setIcon(QIcon(dark ? ":/buttons/cancel.svg" : ":/buttons/cancelDark.svg"));
        this->updateGeometry();
        this->update();
    }

    void toggleSize()
    {
        if (this->dialog_.isMaximized())
            this->dialog_.showNormal();
        else
            this->dialog_.showMaximized();
    }

    void syncGrip()
    {
        const bool maximized = this->dialog_.isMaximized();
        if (this->maximize_)
        {
            this->maximize_->setAccessibleName(chatterino::uiText(maximized ? "Restore" : "Maximize"));
            this->maximize_->setIcon(this->style()->standardIcon(
                maximized ? QStyle::SP_TitleBarNormalButton : QStyle::SP_TitleBarMaxButton));
        }
        const bool resizable = !maximized && !this->dialog_.isFullScreen() &&
                               this->dialog_.minimumSize() != this->dialog_.maximumSize();
        this->grip_->setVisible(resizable);
        if (resizable)
        {
            this->grip_->syncGeometry(1.F);
            this->grip_->raise();
        }
    }

    QDialog &dialog_;
    QToolButton *close_{};
    QToolButton *maximize_{};
    chatterino::UsercardResizeGrip *grip_{};
    QPoint offset_;
    bool manualMove_{};
};

bool usesNativeDialog(const QDialog &dialog)
{
    return !dialog.isWindow() || dialog.windowType() == Qt::Popup ||
           dialog.windowType() == Qt::ToolTip || dialog.windowType() == Qt::SplashScreen ||
           qobject_cast<const QFileDialog *>(&dialog) || qobject_cast<const QMessageBox *>(&dialog) ||
           qobject_cast<const QColorDialog *>(&dialog) || qobject_cast<const QFontDialog *>(&dialog) ||
           qobject_cast<const QProgressDialog *>(&dialog);
}


class InitialDialogSizing : public QObject
{
public:
    using QObject::QObject;

    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (event->type() != QEvent::Show && event->type() != QEvent::Polish)
            return false;
        auto *dialog = qobject_cast<QDialog *>(object);
        if (!dialog || usesNativeDialog(*dialog))
            return false;
        if (event->type() == QEvent::Polish)
        {
            chatterino::widgets::installDialogHeader(*dialog);
            return false;
        }
        if (dialog->property("noctisInitialDialogSized").toBool())
            return false;

        dialog->setProperty("noctisInitialDialogSized", true);
        if (!dialog->isMaximized() && !dialog->isMinimized() && !dialog->isFullScreen())
        {
            const auto *screen = openingScreen(*dialog);
            if (!dialog->property("noctisPreferredOpeningSize").toBool())
                chatterino::widgets::fitWindowToContent(dialog, screen);
            moveWithinScreen(dialog, screen, dialog->pos());
        }
        return false;
    }
};

}  // namespace

namespace chatterino::widgets {

void installDialogHeader(QDialog &dialog)
{
    auto *layout = dialog.layout();
    if (!layout || layout->menuBar() || dialog.isVisible() ||
        dialog.windowTitle().isEmpty() || usesNativeDialog(dialog) ||
        dialog.windowFlags().testFlag(Qt::FramelessWindowHint))
        return;
    // Do not recreate the native parent of a live browser surface.
    for (auto *child : dialog.findChildren<QWidget *>(Qt::FindDirectChildrenOnly))
        if (child->testAttribute(Qt::WA_NativeWindow) && !child->isWindow())
            return;
    dialog.setWindowFlag(Qt::FramelessWindowHint);
    dialog.setSizeGripEnabled(false);
    layout->setMenuBar(new DialogCaption(dialog));
}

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
