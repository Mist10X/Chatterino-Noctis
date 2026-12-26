// SPDX-License-Identifier: MIT
#pragma once

#include <QColor>
#include <QPalette>
#include <QString>

#include <algorithm>
#include <cmath>
#include <optional>

namespace chatterino::surfaces {

struct Colors {
    QString profile, messages, foreground, border, accent, cover, panel, muted,
        disabled, scroll;
};

// The GUI has one application palette. Cache its matching QSS and painter
// colors at theme change time, not on every paint. Noctis Dark keeps its
// original hand-tuned surfaces. No settings are written here.
inline thread_local std::optional<Colors> custom;

inline QColor mix(const QColor &base, const QColor &tint, double amount)
{
    const auto channel = [amount](int a, int b) {
        return qRound(a + (b - a) * amount);
    };
    return {channel(base.red(), tint.red()), channel(base.green(), tint.green()),
            channel(base.blue(), tint.blue())};
}

inline double luminance(const QColor &color)
{
    const auto linear = [](double x) {
        return x <= 0.04045 ? x / 12.92 : std::pow((x + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * linear(color.redF()) + 0.7152 * linear(color.greenF()) +
           0.0722 * linear(color.blueF());
}

inline double contrast(const QColor &a, const QColor &b)
{
    const auto x = luminance(a);
    const auto y = luminance(b);
    return (std::max(x, y) + 0.05) / (std::min(x, y) + 0.05);
}

// Some themes use their accent only for a thin indicator, or even make
// dividers transparent. They also need to work as text and control outlines.
inline Colors derive(QColor base, QColor window, QColor text, QColor accent,
                     QColor divider)
{
    base.setAlpha(255);
    window = mix(base, window, window.alphaF());
    if (contrast(base, window) > 1.5)
    {
        window = mix(base, window, 0.08);
    }
    const auto ink = luminance(base) > 0.179 ? QColor(Qt::black)
                                             : QColor(Qt::white);
    text = mix(base, text, text.alphaF());
    if (contrast(base, text) < 4.5)
    {
        text = ink;
    }
    const auto panel = mix(window, text, 0.045);
    const auto readable = [&](QColor color, double minimum) {
        for (int step = 0; step <= 20; ++step)
        {
            const auto candidate = mix(color, ink, step / 20.);
            if (contrast(candidate, panel) >= minimum &&
                contrast(candidate, base) >= minimum &&
                contrast(candidate, window) >= minimum)
            {
                return candidate;
            }
        }
        return ink;
    };
    text = readable(text, 4.5);
    accent = readable(mix(base, accent, accent.alphaF()), 4.5);
    auto border = mix(window, divider, divider.alphaF());
    if (contrast(border, window) < 1.35 || contrast(border, window) > 3.0)
    {
        border = mix(window, text, 0.22);
    }
    const auto cover = mix(panel, accent, 0.16);
    const auto muted = readable(mix(window, text, 0.68), 4.5);
    return {window.name(), base.name(), text.name(), border.name(),
            accent.name(), cover.name(), panel.name(), muted.name(),
            mix(window, text, 0.47).name(), mix(window, text, 0.35).name()};
}

inline void apply(QPalette &palette, const Colors &c)
{
    palette.setColor(QPalette::Window, QColor(c.profile));
    palette.setColor(QPalette::Base, QColor(c.messages));
    palette.setColor(QPalette::AlternateBase, QColor(c.panel));
    palette.setColor(QPalette::Button, QColor(c.panel));
    palette.setColor(QPalette::Mid, QColor(c.border));
    palette.setColor(QPalette::Dark, QColor(c.border));
    palette.setColor(QPalette::ToolTipBase, QColor(c.panel));
    palette.setColor(QPalette::PlaceholderText, QColor(c.muted));
    palette.setColor(QPalette::Highlight, QColor(c.cover));
    palette.setColor(QPalette::Link, QColor(c.accent));
    palette.setColor(QPalette::LinkVisited, QColor(c.accent));
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    palette.setColor(QPalette::Accent, QColor(c.accent));
#endif
    for (const auto role : {QPalette::WindowText, QPalette::Text,
                            QPalette::ButtonText, QPalette::ToolTipText,
                            QPalette::HighlightedText})
    {
        palette.setColor(role, QColor(c.foreground));
        palette.setColor(QPalette::Disabled, role, QColor(c.disabled));
    }
}

}  // namespace chatterino::surfaces
