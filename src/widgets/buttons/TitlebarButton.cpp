// SPDX-FileCopyrightText: 2019 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "widgets/buttons/TitlebarButton.hpp"

#include "common/NoctisSurfaces.hpp"
#include "singletons/Theme.hpp"

#include <QPainterPath>

namespace chatterino {

TitleBarButton::TitleBarButton(TitleBarButtonStyle style)
    : DimButton(nullptr)
    , style_(style)
{
    this->setContentCacheEnabled(true);
}

TitleBarButtonStyle TitleBarButton::getButtonStyle() const
{
    return this->style_;
}

void TitleBarButton::setButtonStyle(TitleBarButtonStyle style)
{
    this->style_ = style;
    this->invalidateContent();
}

void TitleBarButton::themeChangedEvent()
{
    this->invalidateContent();
}

void TitleBarButton::paintContent(QPainter &painter)
{
    painter.setOpacity(this->currentContentOpacity());

    const QColor color = this->theme->window.text;

    int xD = this->height() / 3;
    int centerX = this->width() / 2;

    painter.setRenderHint(QPainter::Antialiasing, false);

    switch (this->style_)
    {
        case TitleBarButtonStyle::Minimize: {
            painter.fillRect(centerX - xD / 2, xD * 3 / 2, xD, 1, color);
            break;
        }
        case TitleBarButtonStyle::Maximize: {
            painter.setPen(color);
            painter.drawRect(centerX - xD / 2, xD, xD - 1, xD - 1);
            break;
        }
        case TitleBarButtonStyle::Unmaximize: {
            int xD2 = xD * 1 / 5;
            int xD3 = xD * 4 / 5;

            painter.setPen(color);
            painter.drawRect(centerX - xD / 2 + xD2, xD, xD3, xD3);
            painter.setBrush(this->theme->window.background);
            painter.drawRect(centerX - xD / 2, xD + xD2, xD3, xD3);
            break;
        }
        case TitleBarButtonStyle::Close: {
            QRect rect(centerX - xD / 2, xD, xD - 1, xD - 1);
            painter.setPen(QPen(color, 1));

            painter.drawLine(rect.topLeft(), rect.bottomRight());
            painter.drawLine(rect.topRight(), rect.bottomLeft());
            break;
        }
        case TitleBarButtonStyle::Settings: {
            painter.save();
            painter.setRenderHint(QPainter::Antialiasing);
            painter.translate(QRectF(this->rect()).center());
            const auto scale = qMin(this->width(), this->height()) / 30.0;
            painter.scale(scale, scale);
            const auto ink = surfaces::mix(color, this->theme->accent, 0.4);
            painter.setPen(QPen(ink, 1.65, Qt::SolidLine, Qt::RoundCap,
                                Qt::RoundJoin));
            painter.setBrush(Qt::NoBrush);

            const QRectF tips(-8, -8, 16, 16);
            const QRectF rim(-6, -6, 12, 12);
            QPainterPath gear;
            gear.arcMoveTo(tips, 21);
            for (int angle = 30; angle < 360; angle += 60)
            {
                gear.arcTo(tips, angle - 9, 18);
                gear.arcTo(rim, angle + 17, 26);
            }
            gear.closeSubpath();
            gear.addEllipse(QPointF(), 2.6, 2.6);
            painter.drawPath(gear);
            painter.restore();
            break;
        }
        default:;
    }

    painter.setOpacity(1.0);
}

void TitleBarButton::ncEnter()
{
    this->enterEvent(nullptr);
    this->update();
}

void TitleBarButton::ncLeave()
{
    this->leaveEvent(nullptr);
    this->update();
}

void TitleBarButton::ncMove(QPoint at)
{
    QMouseEvent evt(QMouseEvent::MouseMove, at, QCursor::pos(), Qt::NoButton,
                    Qt::NoButton, Qt::NoModifier);
    this->mouseMoveEvent(&evt);
}

void TitleBarButton::ncMousePress(QPoint at)
{
    QMouseEvent evt(QMouseEvent::MouseButtonPress, at, QCursor::pos(),
                    Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    this->mousePressEvent(&evt);
    this->update();
}

void TitleBarButton::ncMouseRelease(QPoint at)
{
    QMouseEvent evt(QMouseEvent::MouseButtonRelease, at, QCursor::pos(),
                    Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    this->mouseReleaseEvent(&evt);
    this->update();
}

}  // namespace chatterino
