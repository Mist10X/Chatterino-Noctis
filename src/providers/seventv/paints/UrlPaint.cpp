#include "providers/seventv/paints/UrlPaint.hpp"

#include <QPixmap>

#include <algorithm>
#include <utility>

namespace chatterino {

UrlPaint::UrlPaint(QString name, QString id, ImagePtr image,
                   std::vector<PaintDropShadow> dropShadows)
    : Paint(std::move(id), std::move(name))
    , image_(std::move(image))
    , dropShadows_(std::move(dropShadows))
{
}

unsigned UrlPaint::ticksUntilFrameChange() const
{
    return this->image_->ticksUntilFrameChange();
}

bool UrlPaint::animated() const
{
    return image_->animated();
}

QBrush UrlPaint::asBrush(const QColor userColor, const QRectF drawingRect) const
{
    const auto frame = this->image_->pixmapOrLoad();
    if (!frame || frame->isNull() || drawingRect.isEmpty())
    {
        return {userColor};
    }

    // Equivalent to a centered CSS background with background-size: cover.
    const auto size = frame->deviceIndependentSize();
    const auto scale = std::max(drawingRect.width() / size.width(),
                                drawingRect.height() / size.height());
    const auto origin = drawingRect.center() -
                        QPointF(size.width(), size.height()) * (scale / 2);
    QTransform transform;
    transform.translate(origin.x(), origin.y());
    transform.scale(scale, scale);
    QBrush brush(*frame);
    brush.setTransform(transform);
    return brush;
}

const std::vector<PaintDropShadow> &UrlPaint::getDropShadows() const
{
    return this->dropShadows_;
}

}  // namespace chatterino
