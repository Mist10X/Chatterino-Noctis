#pragma once

#include "messages/Emote.hpp"

#include <QPointF>
#include <QRectF>
#include <QStringView>

#include <algorithm>
#include <array>
#include <cmath>

namespace chatterino::emote_modifiers {

struct EffectSpec {
    QStringView name;
    uint32_t flags;
    EmoteModifierSource source;
    const char *description;
};

inline constexpr auto BTTV = EmoteModifierSource::BetterTTV;
inline constexpr auto FFZ = EmoteModifierSource::FrankerFaceZ;
inline constexpr std::array<EffectSpec, 21> EFFECT_SPECS{{
    {u"w!", BTTV_WIDE, BTTV, "Stretches the emote wide."},
    {u"h!", FLIP_X, BTTV, "Flips the emote horizontally."},
    {u"v!", FLIP_Y, BTTV, "Flips the emote vertically."},
    {u"l!", ROTATE_LEFT, BTTV, "Rotates the emote left."},
    {u"r!", ROTATE_RIGHT, BTTV, "Rotates the emote right."},
    {u"z!", ZERO_SPACE, BTTV, "Removes the space before the emote."},
    {u"c!", CURSED, BTTV, "Darkens the emote with high contrast."},
    {u"p!", PARTY, BTTV, "Cycles the emote through party colors."},
    {u"s!", BTTV_SHAKE, BTTV, "Shakes the emote."},
    {u"ffzArrive", APPEAR, FFZ, "Fades the emote in."},
    {u"ffzBounce", BOUNCE, FFZ, "Squashes and flips the emote."},
    {u"ffzCursed", CURSED, FFZ, "Darkens the emote with high contrast."},
    {u"ffzHyper", HYPER_RED | SHAKE, FFZ, "Turns the emote hyper-red and shakes it."},
    {u"ffzJam", JAM, FFZ, "Pulses the emote to a beat."},
    {u"ffzLeave", LEAVE, FFZ, "Fades the emote out."},
    {u"ffzRainbow", RAINBOW, FFZ, "Cycles the emote's colors."},
    {u"ffzSlide", SLIDE, FFZ, "Slides the emote from side to side."},
    {u"ffzSpin", SPIN, FFZ, "Spins the emote."},
    {u"ffzW", WIDE, FFZ, "Stretches the emote wide."},
    {u"ffzX", FLIP_X, FFZ, "Flips the emote horizontally."},
    {u"ffzY", FLIP_Y, FFZ, "Flips the emote vertically."},
}};

inline const EffectSpec *effectSpec(QStringView name)
{
    for (const auto &spec : EFFECT_SPECS)
        if (spec.name == name)
            return &spec;
    return nullptr;
}

inline qreal widthScale(uint32_t flags, QSizeF content)
{
    // BTTV w! stretches the original at most twice, up to a 4:1 aspect
    // ratio. Naturally wider emotes remain unchanged, never compressed.
    // Identical effects from two providers do not compound.
    if ((flags & BTTV_WIDE) != 0 && content.width() > 0 && content.height() > 0)
        return std::clamp(4.0 * content.height() / content.width(), 1.0, 2.0);
    return (flags & WIDE) != 0 ? 2.0 : 1.0;
}

inline constexpr int quarterTurns(uint32_t flags)
{
    return int((flags & ROTATE_90) != 0) + int((flags & ROTATE_RIGHT) != 0) - int((flags & ROTATE_LEFT) != 0);
}

struct LayoutGeometry {
    QSizeF size;
    QPointF contentCenter;
};

// Reserve a stable envelope for the exact static orientation and the maximum
// animated excursion. Both layout and painting share the same origin.
inline LayoutGeometry layoutGeometry(QSizeF content, uint32_t flags, bool animate)
{
    const uint32_t active = animate ? flags : 0;
    qreal width = content.width() * widthScale(flags, content);
    qreal height = content.height();
    if (active & BOUNCE) width *= 1.2;
    if (active & JAM) { width *= 1.08; height *= 1.12; }
    if (active & (APPEAR | LEAVE)) { width *= 1.04; height *= 1.04; }
    if (std::abs(quarterTurns(flags)) % 2 != 0) std::swap(width, height);
    if (active & SPIN) width = height = std::hypot(width, height);
    else if (active & JAM)
    {
        constexpr qreal radians = 8.0 * 3.14159265358979323846 / 180.0;
        const qreal w = width * std::cos(radians) + height * std::sin(radians);
        const qreal h = height * std::cos(radians) + width * std::sin(radians);
        width = w; height = h;
    }
    qreal left = 0, right = 0, top = 0, bottom = 0;
    if (active & SLIDE) left += content.width() * .28, right += content.width() * .28;
    if (active & (APPEAR | LEAVE)) left += content.width() * .65;
    if (active & (SHAKE | HYPER_RED)) left += 3, right += 3, top += 3, bottom += 3;
    if (active & BTTV_SHAKE) left += 2, right += 2, top += 2, bottom += 2;
    if (active & JAM) left += 3, right += 3, top += 4, bottom += 4;
    return {{width + left + right, height + top + bottom}, {width / 2 + left, height / 2 + top}};
}

}  // namespace chatterino::emote_modifiers
