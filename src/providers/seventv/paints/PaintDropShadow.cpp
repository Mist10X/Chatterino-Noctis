#include "providers/seventv/paints/PaintDropShadow.hpp"

#include "singletons/Settings.hpp"

#include <algorithm>
#include <cmath>

#include <private/qpixmapfilter_p.h>

namespace chatterino {

PaintDropShadow::PaintDropShadow(float xOffset, float yOffset, float radius,
                                 QColor color)
    : xOffset_(xOffset)
    , yOffset_(yOffset)
    , radius_(radius)
    , color_(color)
{
}

bool PaintDropShadow::isValid() const
{
    // A zero blur radius still draws a hard shadow when it has an offset.
    return this->radius_ > 0 ||
           (this->radius_ == 0 && (this->xOffset_ != 0 || this->yOffset_ != 0));
}

float PaintDropShadow::extentBelow() const
{
    auto radius = this->radius_;
    if (getSettings()->largeSevenTVPaintShadows)
    {
        radius *= 3;
    }

    return this->yOffset_ + radius;
}

float PaintDropShadow::extentAround() const
{
    auto radius = this->radius_;
    if (getSettings()->largeSevenTVPaintShadows)
    {
        radius *= 3;
    }
    return std::max(std::abs(this->xOffset_), std::abs(this->yOffset_)) +
           radius;
}

PaintDropShadow PaintDropShadow::scaled(float scale) const
{
    return {this->xOffset_ * scale, this->yOffset_ * scale,
            this->radius_ * scale, this->color_};
}

void PaintDropShadow::apply(QPixmapDropShadowFilter &effect) const
{
    effect.setOffset({this->xOffset_, this->yOffset_});
    auto radius = this->radius_;
    if (getSettings()->largeSevenTVPaintShadows)
    {
        radius *= 3;
    }
    effect.setBlurRadius(radius);
    // Hard offsets can read as a second copy of the name at chat sizes.
    // Keep the original hue and preserve the relative softness of each layer.
    auto color = this->color_;
    color.setAlphaF(color.alphaF() * (radius == 0 ? 0.30F : 0.75F));
    effect.setColor(color);
}

}  // namespace chatterino
