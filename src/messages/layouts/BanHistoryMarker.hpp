#pragma once

#include "Application.hpp"
#include "messages/layouts/MessageLayoutElement.hpp"
#include "singletons/Fonts.hpp"
#include "singletons/Theme.hpp"

#include <QFontMetricsF>
#include <QPainter>
#include <QPainterPath>

namespace chatterino {

class BanHistoryMarker final : public NoticeIconLayoutElement
{
public:
    static QString label(qint64 count, bool reviewed)
    {
        return reviewed ? QString{} : (count > 999 ? QStringLiteral("999+")
                                                  : QString::number(count));
    }

    static QFont countFont(float scale)
    {
        return getApp()->getFonts()->getFont(FontStyle::ChatMediumBold,
                                            scale * .71F);
    }

    static QSizeF size(const QString &label, float scale)
    {
        if (label.isEmpty())
            return {14.F * scale, 16.F * scale};
        return {24.F * scale + QFontMetricsF(countFont(scale)).horizontalAdvance(label),
                17.F * scale};
    }

    BanHistoryMarker(MessageElement &creator, QString label, bool manyBans, float scale)
        : NoticeIconLayoutElement(creator, Icon::Ban, {}, size(label, scale), scale)
        , label_(std::move(label))
        , manyBans_(manyBans)
        , scale_(scale)
    {
        this->setTrailingSpace(false);
    }

    void paint(QPainter &painter, const MessageColors &) override
    {
        const auto bounds = this->getRect();
        const bool light = getApp()->getThemes()->isLightTheme();
        const bool reviewed = this->label_.isEmpty();
        const QColor tint = reviewed ? QColor(light ? "#716a7a" : "#9992a5")
            : this->manyBans_ ? QColor(light ? "#ae304b" : "#ff8094")
                              : QColor(light ? "#865900" : "#edc364");
        const auto s = this->scale_;
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing);
        if (!reviewed)
        {
            auto fill = tint;
            fill.setAlpha(28);
            auto border = tint;
            border.setAlpha(90);
            painter.setBrush(fill);
            painter.setPen(QPen(border, s));
            painter.drawRoundedRect(bounds.adjusted(.5 * s, .5 * s, -.5 * s, -.5 * s),
                                    5 * s, 5 * s);
        }

        const qreal x = bounds.left() + (reviewed ? 7 : 10) * s;
        const qreal y = bounds.center().y();
        QPainterPath triangle;
        triangle.moveTo(x, y - 5.5 * s);
        triangle.lineTo(x + 5.7 * s, y + 4.5 * s);
        triangle.lineTo(x - 5.7 * s, y + 4.5 * s);
        triangle.closeSubpath();
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(tint, 1.15 * s, Qt::SolidLine, Qt::RoundCap,
                            Qt::RoundJoin));
        painter.drawPath(triangle);
        painter.drawLine(QPointF(x, y - 2 * s), QPointF(x, y + .7 * s));
        painter.setPen(Qt::NoPen);
        painter.setBrush(tint);
        painter.drawEllipse(QPointF(x, y + 2.7 * s), .68 * s, .68 * s);

        if (!reviewed)
        {
            painter.setPen(tint);
            painter.setFont(countFont(s));
            painter.drawText(bounds.adjusted(17 * s, 0, -4 * s, 0),
                             Qt::AlignCenter, this->label_);
        }
        painter.restore();
    }

private:
    const QString label_;
    const bool manyBans_;
    const float scale_;
};

}  // namespace chatterino
