#pragma once

#include <QColor>

class QPixmapDropShadowFilter;

namespace chatterino {

class PaintDropShadow
{
public:
    PaintDropShadow(float xOffset, float yOffset, float radius, QColor color);

    bool operator==(const PaintDropShadow &) const = default;
    bool isValid() const;
    PaintDropShadow scaled(float scale) const;
    void apply(QPixmapDropShadowFilter &effect) const;

    /// Approximate space needed below the painted text for the shadow.
    float extentBelow() const;
    /// how far the shadow reaches past the text in any direction
    float extentAround() const;

private:
    const float xOffset_;
    const float yOffset_;
    const float radius_;
    const QColor color_;
};

}  // namespace chatterino
