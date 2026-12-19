#include "providers/seventv/paints/Paint.hpp"

#include <cmath>

#include "Application.hpp"
#include "singletons/Settings.hpp"
#include "singletons/Theme.hpp"

#include <private/qpixmapfilter_p.h>
#include <QCache>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QImage>
#include <QLabel>
#include <QPainter>

#include <algorithm>
#include <optional>

namespace chatterino {

using namespace Qt::Literals::StringLiterals;

namespace {

qreal textBaseline(const QFont &font, const QRectF &rect)
{
    const QFontMetricsF metrics(font);

    return rect.bottom() - metrics.descent();
}

/// The drop-shadow filter returns a flattened foreground-over-shadow image.
/// Interpolate it with the original glyph image in premultiplied alpha space
/// wherever the widget would cut the glow. Unlike fading the whole pixmap,
/// this cannot make the actual lettering transparent at the top/bottom edge.
void featherClippedShadows(QPixmap &composite, const QPixmap &foreground,
                           const QRectF &clip, qreal pad, qreal glyphHeight)
{
    const auto ratio = composite.devicePixelRatio();
    auto image = composite.toImage().convertToFormat(
        QImage::Format_ARGB32_Premultiplied);
    const auto original = foreground.toImage().convertToFormat(
        QImage::Format_ARGB32_Premultiplied);
    const auto region = clip.translated(pad, pad).intersected(
        QRectF(0, 0, image.width() / ratio, image.height() / ratio));
    const auto feather = std::max<qreal>(2, glyphHeight * 0.28);

    auto blend = [](int original, int composite, int amount) {
        return (original * (256 - amount) + composite * amount + 128) / 256;
    };
    for (int y = 0; y < image.height(); ++y)
    {
        auto *row = reinterpret_cast<QRgb *>(image.scanLine(y));
        const auto *glyphRow =
            reinterpret_cast<const QRgb *>(original.constScanLine(y));
        const qreal ly = (y + 0.5) / ratio;
        const qreal dy = std::min(ly - region.top(), region.bottom() - ly);
        for (int x = 0; x < image.width(); ++x)
        {
            const qreal lx = (x + 0.5) / ratio;
            const qreal distance = std::min(
                dy, std::min(lx - region.left(), region.right() - lx));
            const qreal t = std::clamp(
                (distance - 0.5 / ratio) / feather, qreal(0), qreal(1));
            if (t == 1)
            {
                continue;
            }
            if (t == 0)
            {
                row[x] = glyphRow[x];
                continue;
            }

            const int amount = qRound(t * t * (3 - 2 * t) * 256);
            const QRgb glyph = glyphRow[x];
            const QRgb shadowed = row[x];
            row[x] = qRgba(blend(qRed(glyph), qRed(shadowed), amount),
                           blend(qGreen(glyph), qGreen(shadowed), amount),
                           blend(qBlue(glyph), qBlue(shadowed), amount),
                           blend(qAlpha(glyph), qAlpha(shadowed), amount));
        }
    }
    composite = QPixmap::fromImage(std::move(image));
    composite.setDevicePixelRatio(ratio);
}

// Give dark and midtone pixels more value without adding white. All channels
// use the same gain, fading to unity when the strongest channel reaches alpha.
void brightenPaint(QImage &glyphs)
{
    for (int y = 0; y < glyphs.height(); ++y)
    {
        auto *row = reinterpret_cast<QRgb *>(glyphs.scanLine(y));
        for (int x = 0; x < glyphs.width(); ++x)
        {
            const QRgb pixel = row[x];
            const int a = qAlpha(pixel);
            const int peak = std::max({qRed(pixel), qGreen(pixel), qBlue(pixel)});
            if (peak == 0 || peak >= a)
            {
                continue;
            }

            // Premultiplied RGB, fixed-point gain. At most +32/255 at mid-grey.
            const int gain = 256 + (128 * (a - peak) + a / 2) / a;
            const auto lift = [gain](int c) {
                return (c * gain + 128) >> 8;
            };
            row[x] = qRgba(lift(qRed(pixel)), lift(qGreen(pixel)),
                           lift(qBlue(pixel)), a);
        }
    }
}

// Only shape and coverage are shared across animation frames. The brush,
// shadows and theme-colored colon are composed from their current inputs.
struct GlyphMaskKey {
    QString text;
    QFont font;
    qreal width;
    qreal height;
    qreal drawHeight;
    qreal pad;
    float dpr;
    qreal fontDpi;
    bool centerVertically;
    bool enhanceCardName;

    bool operator==(const GlyphMaskKey &) const = default;
};

size_t qHash(const GlyphMaskKey &key, size_t seed = 0) noexcept
{
    return qHashMulti(seed, key.text, key.font, key.width, key.height,
                      key.drawHeight, key.pad, key.dpr, key.fontDpi,
                      key.centerVertically, key.enhanceCardName);
}

struct GlyphMask {
    QImage image;
    QRectF textBounds;
};

GlyphMask rasterizeGlyphMask(const GlyphMaskKey &key)
{
    const QSizeF size(key.width, key.height);
    const QSizeF drawSize(key.width, key.drawHeight);
    const QSizeF canvasSize(drawSize.width() + 2 * key.pad,
                            drawSize.height() + 2 * key.pad);
    // Render a grayscale glyph mask on a transparent raster image first.
    // Windows' subpixel text rasterization assumes an opaque backing surface;
    // its RGB coverage must not become the alpha source for the glow.
    const auto nativeSize = (canvasSize * key.dpr).toSize();
    // Supersample only the mask, once per name/font/scale. Bound the
    // temporary 4x raster to 8 MiB even for unusually large custom fonts.
    const auto pixels = qint64(nativeSize.width()) * nativeSize.height();
    const int samples = key.enhanceCardName && pixels <= 128 * 1024 ? 4 : 1;
    QImage glyphImage(nativeSize * samples, QImage::Format_ARGB32_Premultiplied);
    glyphImage.setDevicePixelRatio(key.dpr * samples);
    glyphImage.fill(Qt::transparent);

    QPainter pixmapPainter(&glyphImage);
    pixmapPainter.setRenderHint(QPainter::SmoothPixmapTransform);
    pixmapPainter.setRenderHint(QPainter::TextAntialiasing);
    auto maskFont = key.font;
    maskFont.setStyleStrategy(static_cast<QFont::StyleStrategy>(
        maskFont.styleStrategy() | QFont::NoSubpixelAntialias));
    pixmapPainter.setFont(maskFont);
    pixmapPainter.translate(key.pad, key.pad);

    const QRectF pixmapRect(QPointF{}, drawSize);
    const QRectF textRect(QPointF{}, size);

    // NOTE: draw colon separately from the nametag
    // otherwise the paint would extend onto the colon
    QRectF nametagBoundingRect = key.centerVertically ? textRect : pixmapRect;
    QString nametagText = key.text;
    if (nametagText.endsWith(':'))
    {
        nametagText = nametagText.chopped(1);
        const auto textBounds = pixmapPainter.boundingRect(
            QRectF(0, 0, 10000, 10000), nametagText,
            QTextOption(Qt::AlignLeft | Qt::AlignTop));
        nametagBoundingRect =
            QRectF(0, 0, textBounds.width(),
                   key.centerVertically ? textRect.height() : pixmapRect.height());
    }

    pixmapPainter.setPen(Qt::white);

    if (key.centerVertically)
    {
        const QTextOption align(Qt::AlignLeft | Qt::AlignVCenter);
        pixmapPainter.drawText(nametagBoundingRect, nametagText, align);
        if (samples > 1)
        {
            // Extend coverage by one sample (1/4 of a physical pixel)
            // without changing font metrics, kerning or the paint rectangle.
            const qreal step = 1.0 / glyphImage.devicePixelRatio();
            for (const auto offset : {QPointF(step, 0), QPointF(-step, 0),
                                      QPointF(0, step), QPointF(0, -step)})
            {
                pixmapPainter.drawText(nametagBoundingRect.translated(offset),
                                       nametagText, align);
            }
        }
    }
    else
    {
        const auto baseline = textBaseline(key.font, nametagBoundingRect);
        pixmapPainter.drawText(QPointF(nametagBoundingRect.left(), baseline),
                               nametagText);
    }
    pixmapPainter.end();
    if (samples > 1)
    {
        glyphImage = glyphImage.scaled(nativeSize, Qt::IgnoreAspectRatio,
                                       Qt::SmoothTransformation);
        glyphImage.setDevicePixelRatio(key.dpr);
    }
    // Grayscale coverage is visually thinner than native Windows LCD
    // text. Recover a little edge contrast without dilating the glyph or
    // making transparent pixels contribute to the paint or its glow.
    for (int y = 0; y < glyphImage.height(); ++y)
    {
        auto *row = reinterpret_cast<QRgb *>(glyphImage.scanLine(y));
        for (int x = 0; x < glyphImage.width(); ++x)
        {
            const int a = qAlpha(row[x]);
            const int coverage = a + (a * (255 - a) + 255) / 510;
            row[x] = qRgba(coverage, coverage, coverage, coverage);
        }
    }
    return {std::move(glyphImage), nametagBoundingRect};
}

GlyphMask maskForPaint(const GlyphMaskKey &key, bool animated)
{
    if (!animated && !key.enhanceCardName)
    {
        return rasterizeGlyphMask(key);
    }
    // Painting and font database changes both run on the GUI thread.
    static QCache<GlyphMaskKey, GlyphMask> cache(4 * 1024 * 1024);
    [[maybe_unused]] static const auto connection =
        QObject::connect(qGuiApp, &QGuiApplication::fontDatabaseChanged, qGuiApp,
                         [] { cache.clear(); });
    if (const auto *hit = cache.object(key))
    {
        return *hit;
    }

    auto mask = rasterizeGlyphMask(key);
    const auto bytes = mask.image.sizeInBytes() + key.text.size() * sizeof(QChar)
                       + sizeof(GlyphMaskKey) + sizeof(GlyphMask) + 128;
    if (!mask.image.isNull() && bytes <= static_cast<size_t>(cache.maxCost()))
    {
        cache.insert(key, new GlyphMask(mask), static_cast<qsizetype>(bytes));
    }
    return mask;
}

// The cached mask already identifies text, font, DPI, size and padding. Use
// Qt's content keys rather than holding images, messages or paint objects
// alive. A different frame or rebuilt mask gets a new key automatically.
struct PaintFrameKey {
    qint64 mask;
    qint64 texture;
    bool operator==(const PaintFrameKey &) const = default;
};

size_t qHash(const PaintFrameKey &key, size_t seed = 0) noexcept
{
    return qHashMulti(seed, key.mask, key.texture);
}

struct PaintFrameStyle {
    QTransform transform;
    QColor colon;
    std::optional<QRectF> clip;
    float scale;
    bool dark;
    bool shadows;
    bool operator==(const PaintFrameStyle &) const = default;
};

struct PaintFrame {
    PaintFrameStyle style;
    std::vector<PaintDropShadow> shadows;
    QPixmap pixmap;
};

QCache<PaintFrameKey, PaintFrame> &paintFrames()
{
    static QCache<PaintFrameKey, PaintFrame> frames(6 * 1024 * 1024);
    [[maybe_unused]] static const auto connection =
        QObject::connect(qGuiApp, &QGuiApplication::aboutToQuit, qGuiApp, [] {
            frames.clear();
        });
    return frames;
}

}  // namespace

QPixmap Paint::getPixmap(const QString &text, const QFont &font,
                         QColor userColor, QSizeF size, float scale, float dpr,
                         bool centerVertically, qreal *margin,
                         const QRectF *shadowClip) const
{
    QSizeF drawSize = size;
    qreal pad = 0;
    if (margin != nullptr && getSettings()->displaySevenTVPaintShadows)
    {
        for (const auto &shadow : this->getDropShadows())
        {
            if (shadow.isValid())
            {
                pad = std::max<qreal>(
                    pad, shadow.scaled(scale / dpr).extentAround());
            }
        }
        pad = std::ceil(pad);
        *margin = pad;
    }
    if (centerVertically && margin == nullptr &&
        getSettings()->displaySevenTVPaintShadows)
    {
        float shadowExtent = 0;
        for (const auto &shadow : this->getDropShadows())
        {
            if (!shadow.isValid())
            {
                continue;
            }

            shadowExtent = std::max(shadowExtent,
                                    shadow.scaled(scale / dpr).extentBelow());
        }

        drawSize.setHeight(size.height() + shadowExtent);
    }

    const QSizeF canvasSize(drawSize.width() + 2 * pad,
                            drawSize.height() + 2 * pad);
    // Only the compact card name supplies the label's shadow clip. The
    // chat renderer and paint previews keep their original native masks.
#ifdef Q_OS_WIN
    const bool enhanceCardName = centerVertically && shadowClip != nullptr;
#else
    constexpr bool enhanceCardName = false;
#endif
    GlyphMaskKey key{text, font, size.width(), size.height(), drawSize.height(),
                     pad, dpr, QFontMetricsF(font).fontDpi(), centerVertically,
                     enhanceCardName};
    const bool animated = this->animated();
    auto mask = maskForPaint(key, animated);
    const auto &nametagBoundingRect = mask.textBounds;
    const QBrush brush = this->asBrush(userColor, nametagBoundingRect);
    const auto *theme = getApp()->getThemes();
    const bool dark = !theme->isLightTheme();
    const bool shadows = !this->getDropShadows().empty() &&
                         getSettings()->displaySevenTVPaintShadows;
    const auto colon =
        text.endsWith(':') ? theme->messages.textColors.regular : QColor{};
    std::optional<PaintFrameKey> frameKey;
    std::optional<PaintFrameStyle> style;
    if (animated && brush.style() == Qt::TexturePattern && !mask.image.isNull())
    {
        frameKey.emplace(mask.image.cacheKey(), brush.texture().cacheKey());
        style.emplace(brush.transform(), colon,
                      shadowClip ? std::optional(*shadowClip) : std::nullopt,
                      scale, dark, shadows);
        const auto *hit = paintFrames().object(*frameKey);
        if (hit && hit->style == *style &&
            (!shadows || hit->shadows == this->getDropShadows()))
        {
            return hit->pixmap;
        }
    }

    auto glyphImage = std::move(mask.image);
    QPainter pixmapPainter;
    pixmapPainter.begin(&glyphImage);
    // Sample the original texture at the display resolution, including fractional DPI.
    pixmapPainter.setRenderHint(QPainter::SmoothPixmapTransform);
    pixmapPainter.translate(pad, pad);
    pixmapPainter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    pixmapPainter.fillRect(QRectF(-pad, -pad, canvasSize.width(),
                                 canvasSize.height()), brush);
    pixmapPainter.end();
    if (dark)
    {
        brightenPaint(glyphImage);
    }
    QPixmap pixmap = QPixmap::fromImage(std::move(glyphImage));
    pixmap.setDevicePixelRatio(dpr);

    if (shadows)
    {
        const QPixmap foreground = shadowClip ? pixmap : QPixmap{};
        QPixmap outMap((canvasSize * dpr).toSize());
        outMap.setDevicePixelRatio(dpr);
        bool shadowDrawn = false;
        for (const auto &shadow : this->getDropShadows())
        {
            if (!shadow.isValid())
            {
                continue;
            }
            outMap.fill(Qt::transparent);

            {
                QPainter outPainter(&outMap);
                auto scaled = shadow.scaled(
                    scale / static_cast<float>(outMap.devicePixelRatio()));

                QPixmapDropShadowFilter filter;
                scaled.apply(filter);
                filter.draw(&outPainter, {0, 0}, pixmap);
            }
            outMap.swap(pixmap);
            shadowDrawn = true;
        }
        if (shadowClip != nullptr && shadowDrawn)
        {
            featherClippedShadows(pixmap, foreground, *shadowClip, pad,
                                  size.height());
        }
    }

    if (text.endsWith(':'))
    {
        const auto baseline = textBaseline(font, nametagBoundingRect);

        pixmapPainter.begin(&pixmap);
        pixmapPainter.translate(pad, pad);

        pixmapPainter.setPen(QPen(colon));
        pixmapPainter.setFont(font);

        pixmapPainter.drawText(QPointF(nametagBoundingRect.right(), baseline),
                               u":"_s);
        pixmapPainter.end();
    }

    if (frameKey && !pixmap.isNull())
    {
        auto &frames = paintFrames();
        const auto &effects = this->getDropShadows();
        const auto bytes =
            static_cast<size_t>(pixmap.width()) * pixmap.height() * 4 +
            sizeof(PaintFrame) + effects.size() * sizeof(PaintDropShadow) + 128;
        if (bytes <= static_cast<size_t>(frames.maxCost()))
        {
            frames.insert(*frameKey, new PaintFrame{*style, effects, pixmap},
                          static_cast<qsizetype>(bytes));
        }
    }
    return pixmap;
}

QColor Paint::overlayColors(QColor background, QColor foreground)
{
    auto alpha = foreground.alphaF();

    auto r = ((1 - alpha) * static_cast<float>(background.red())) +
             (alpha * static_cast<float>(foreground.red()));
    auto g = ((1 - alpha) * static_cast<float>(background.green())) +
             (alpha * static_cast<float>(foreground.green()));
    auto b = ((1 - alpha) * static_cast<float>(background.blue())) +
             (alpha * static_cast<float>(foreground.blue()));

    return {static_cast<int>(r), static_cast<int>(g), static_cast<int>(b)};
}

qreal Paint::offsetRepeatingStopPosition(const qreal position,
                                         const QGradientStops &stops)
{
    const qreal gradientStart = stops.first().first;
    const qreal gradientEnd = stops.last().first;
    const qreal gradientLength = gradientEnd - gradientStart;
    const qreal offsetPosition = (position - gradientStart) / gradientLength;

    return offsetPosition;
}

}  // namespace chatterino
