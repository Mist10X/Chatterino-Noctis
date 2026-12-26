// SPDX-License-Identifier: MIT
#pragma once

#include "Application.hpp"
#include "common/UiLanguage.hpp"
#include "singletons/Fonts.hpp"
#include "singletons/Theme.hpp"
#include "widgets/buttons/Button.hpp"

#include <QPainter>
#include <QPainterPath>

namespace chatterino {

// Keep room for the channel title and chat modes in a narrow split.
class ModerationShortcut final : public Button
{
public:
    explicit ModerationShortcut(BaseWidget *header)
        : Button(header)
    {
        setObjectName("NoctisModerationShortcut");
        setAccessibleName(uiText("Moderation workspace"));
        setCursor(Qt::PointingHandCursor);
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
        setContentCacheEnabled(false);
        header->installEventFilter(this);
        fit();
    }

protected:
    void scaleChangedEvent(float value) override
    {
        Button::scaleChangedEvent(value);
        fit();
    }

    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched == parentWidget() && event->type() == QEvent::Resize)
            fit();
        return Button::eventFilter(watched, event);
    }

    void paintContent(QPainter &p) override
    {
        p.setFont(font());
        p.setRenderHint(QPainter::Antialiasing);
        const auto accent = QColor(theme->isLightTheme() ? "#146859" : "#86d9bd");
        const auto h = height();
        if (wide_)
        {
            auto tint = accent;
            tint.setAlpha(mouseOver() ? 46 : 20);
            p.setBrush(tint);
            p.setPen(Qt::NoPen);
            p.drawRoundedRect(QRectF(1, 2, width() - 2, h - 4), 5 * scale(), 5 * scale());
        }
        const auto side = std::min(h - 6., 16. * scale());
        const auto left = wide_ ? 7 * scale() : (width() - side) / 2.;
        p.save();
        p.translate(left, (h - side) / 2.);
        p.scale(side / 16., side / 16.);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(accent, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        QPainterPath shield;
        shield.moveTo(8, 1);
        shield.lineTo(14, 3.2);
        shield.cubicTo(14, 9.5, 13, 12, 8, 15);
        shield.cubicTo(3, 12, 2, 9.5, 2, 3.2);
        shield.closeSubpath();
        shield.moveTo(5.3, 7.5);
        shield.lineTo(7.2, 9.4);
        shield.lineTo(10.8, 5.9);
        p.drawPath(shield);
        p.restore();
        if (wide_)
        {
            p.setPen(accent);
            p.drawText(rect().adjusted(qRound(left + side + 5 * scale()), 0, 0, 0),
                       Qt::AlignVCenter | Qt::AlignLeft, uiText("Moderation"));
        }
    }

private:
    void fit()
    {
        const auto s = scale();
        wide_ = parentWidget() && parentWidget()->width() >= 740 * s;
        const auto f = getApp()->getFonts()->getFont(FontStyle::ChatMediumSmall, s);
        if (font() != f) setFont(f);
        const auto w = wide_ ? fontMetrics().horizontalAdvance(uiText("Moderation")) + qRound(37 * s)
                             : qRound(28 * s);
        if (minimumWidth() != w) setFixedWidth(w);
        const auto tip = wide_ ? QString{} : uiText("Moderation workspace");
        if (toolTip() != tip) setToolTip(tip);
    }

    bool wide_ = false;
};

} // namespace chatterino
