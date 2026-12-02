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

inline qreal widthScale(uint32_t flags, QSizeF oriented)
{
    // Stretch in chat coordinates, after rotation. Never compress an
    // already wide image, and keep both providers within the same 4:1 limit.
    // Identical effects from two providers do not compound.
    if ((flags & (BTTV_WIDE | WIDE)) != 0 && oriented.width() > 0 &&
        oriented.height() > 0)
        return std::clamp(4.0 * oriented.height() / oriented.width(), 1.0, 2.0);
    return 1.0;
}

inline constexpr int quarterTurns(uint32_t flags)
{
    return int((flags & ROTATE_90) != 0) + int((flags & ROTATE_RIGHT) != 0) - int((flags & ROTATE_LEFT) != 0);
}

struct LayoutGeometry {
    QSizeF size;
    QPointF contentCenter;
    qreal fit = 1.0;
};

inline QSizeF rotatedBounds(QSizeF content, qreal degrees)
{
    constexpr qreal radiansPerDegree = 3.14159265358979323846 / 180.0;
    const auto exact = [](qreal value) {
        return value < 1e-10 ? 0.0 : value > 1.0 - 1e-10 ? 1.0 : value;
    };
    const auto cosine = exact(std::abs(std::cos(degrees * radiansPerDegree)));
    const auto sine = exact(std::abs(std::sin(degrees * radiansPerDegree)));
    return {content.width() * cosine + content.height() * sine,
            content.width() * sine + content.height() * cosine};
}

// Reserve a stable envelope for the exact static orientation and the maximum
// animated excursion. Both layout and painting share the same origin.
inline LayoutGeometry layoutGeometry(QSizeF content, uint32_t flags, bool animate)
{
    const uint32_t active = animate ? flags : 0;
    qreal width = content.width();
    qreal height = content.height();
    if (active & BOUNCE) width *= 1.2;
    if (active & JAM) { width *= 1.08; height *= 1.12; }
    if (active & (APPEAR | LEAVE)) { width *= 1.04; height *= 1.04; }
    if (std::abs(quarterTurns(flags)) % 2 != 0) std::swap(width, height);
    if (active & SPIN) width = height = std::hypot(width, height);
    else if (active & JAM)
    {
        constexpr qreal radians = 8.0 * 3.14159265358979323846 / 180.0;
        const qreal w = width + height * std::sin(radians);
        const qreal h = height + width * std::sin(radians);
        width = w; height = h;
    }
    // This is the upper bound of all per-frame horizontal stretches.
    width *= widthScale(flags, {width, height});
    qreal left = 0, right = 0, top = 0, bottom = 0;
    if (active & SLIDE) left += content.width() * .28, right += content.width() * .28;
    if (active & (APPEAR | LEAVE)) left += content.width() * .65;
    if (active & (SHAKE | HYPER_RED)) left += 3, right += 3, top += 3, bottom += 3;
    if (active & BTTV_SHAKE) left += 2, right += 2, top += 2, bottom += 2;
    if (active & JAM) left += 3, right += 3, top += 4, bottom += 4;
    const QSizeF envelope(width + left + right, height + top + bottom);
    // Fit the entire maximum excursion, including shake/slide padding, once.
    // No frame can grow the chat row or lose parts of the emote to the clip.
    // A natural unmodified image retains its original size.
    const auto fit = envelope.height() > 0 && content.height() > 0
        ? std::min(1.0, content.height() * 1.5 / envelope.height()) : 1.0;
    return {envelope * fit, QPointF(width / 2 + left, height / 2 + top) * fit, fit};
}

}  // namespace chatterino::emote_modifiers
