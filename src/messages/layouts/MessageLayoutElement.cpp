// SPDX-FileCopyrightText: 2018 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "messages/layouts/MessageLayoutElement.hpp"

#include "Application.hpp"
#include "common/UiLanguage.hpp"
#include "controllers/emotes/EmoteController.hpp"
#include "messages/Emote.hpp"
#include "messages/EmoteModifierEffects.hpp"
#include "messages/Image.hpp"
#include "messages/layouts/MessageLayoutContext.hpp"
#include "messages/MessageElement.hpp"
#include "providers/seventv/paints/PaintDropShadow.hpp"
#include "providers/seventv/SeventvPaints.hpp"
#include "providers/twitch/ClipPreview.hpp"
#include "providers/twitch/TwitchEmotes.hpp"
#include "singletons/Fonts.hpp"
#include "singletons/helper/GifTimer.hpp"
#include "singletons/Settings.hpp"
#include "util/DebugCount.hpp"

#include <QCache>
#include <QCoreApplication>
#include <QDebug>
#include <QFontMetricsF>
#include <QGraphicsDropShadowEffect>
#include <QGraphicsPixmapItem>
#include <QLabel>
#include <QMetaObject>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QSet>
#include <QThreadPool>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <limits>
#include <numbers>
#include <ranges>

namespace {

QRectF snapRectToDevicePixels(const QRectF &rect, const QPainter &painter)
{
    const auto dpr =
        painter.device() ? painter.device()->devicePixelRatioF() : 1.0;
    const auto snap = [dpr](qreal value) {
        return std::round(value * dpr) / dpr;
    };

    return QRectF(snap(rect.x()), snap(rect.y()),
                  std::max(1.0 / dpr, snap(rect.width())),
                  std::max(1.0 / dpr, snap(rect.height())));
}

const QChar RTL_EMBED(0x202B);

void alignRectBottomCenter(QRectF &rect, const QRectF &reference)
{
    QPointF newCenter(reference.center().x(),
                      reference.bottom() - (rect.height() / 2.0));
    rect.moveCenter(newCenter);
}

QRectF drawPixmapWithOptionalSmoothing(
    QPainter &painter, const QRectF &target, const QPixmap &pixmap,
    chatterino::FlagsEnum<chatterino::MessageElementFlag> flags)
{
    const bool smooth =
        flags.hasAny(chatterino::MessageElementFlag::BadgeMoltorino,
                     chatterino::MessageElementFlag::BadgeJilChat);
    const bool wasSmooth =
        painter.testRenderHint(QPainter::SmoothPixmapTransform);

    if (smooth && !wasSmooth)
    {
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    }

    const auto snapped = snapRectToDevicePixels(target, painter);
    painter.drawPixmap(snapped, pixmap, QRectF());

    if (smooth && !wasSmooth)
    {
        painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
    }
    return snapped;
}

constexpr int MODIFIER_FILTER_CACHE_KIB = 8 * 1024;

struct ModifierFilterKey {
    qint64 pixmapCacheKey{};
    uint32_t flags{};
    int phase{};

    bool operator==(const ModifierFilterKey &) const = default;
};

size_t qHash(const ModifierFilterKey &key, size_t seed = 0) noexcept
{
    return qHashMulti(seed, key.pixmapCacheKey, key.flags, key.phase);
}

struct ModifierFilterFrame {
    QPixmap pixmap;
    std::weak_ptr<chatterino::Image> source;
};

QCache<ModifierFilterKey, ModifierFilterFrame> *modifierFilterCache = nullptr;
QSet<ModifierFilterKey> *pendingModifierFilters = nullptr;
QThreadPool *modifierFilterPool = nullptr;
std::atomic_bool modifierFiltersShuttingDown{false};

void clearModifierFilterCache()
{
    modifierFiltersShuttingDown.store(true, std::memory_order_release);
    if (modifierFilterPool != nullptr)
    {
        modifierFilterPool->clear();
        modifierFilterPool->waitForDone();
        delete modifierFilterPool;
        modifierFilterPool = nullptr;
    }
    delete pendingModifierFilters;
    pendingModifierFilters = nullptr;
    delete modifierFilterCache;
    modifierFilterCache = nullptr;
}

QCache<ModifierFilterKey, ModifierFilterFrame> &getModifierFilterCache()
{
    if (modifierFilterCache == nullptr)
    {
        modifierFilterCache =
            new QCache<ModifierFilterKey, ModifierFilterFrame>(
                MODIFIER_FILTER_CACHE_KIB);
        pendingModifierFilters = new QSet<ModifierFilterKey>;
        modifierFilterPool = new QThreadPool;

        modifierFilterPool->setMaxThreadCount(1);
        modifierFilterPool->setExpiryTimeout(10'000);
        modifierFiltersShuttingDown.store(false, std::memory_order_release);

        qAddPostRoutine(clearModifierFilterCache);
    }
    return *modifierFilterCache;
}

int modifierColorPhase(uint32_t flags, unsigned long time)
{
    using namespace chatterino::emote_modifiers;
    if ((flags & (RAINBOW | PARTY)) == 0)
    {
        return 0;
    }
    constexpr int PHASES = 12;
    const auto duration = (flags & PARTY) != 0 ? 1500UL : 2000UL;
    return static_cast<int>((time % duration) * PHASES / duration);
}

int clampColor(qreal value)
{
    return std::clamp(static_cast<int>(std::lround(value)), 0, 255);
}

void applySepia(qreal amount, int &red, int &green, int &blue)
{
    const auto sepiaRed = 0.393 * red + 0.769 * green + 0.189 * blue;
    const auto sepiaGreen = 0.349 * red + 0.686 * green + 0.168 * blue;
    const auto sepiaBlue = 0.272 * red + 0.534 * green + 0.131 * blue;
    red = clampColor(red + (sepiaRed - red) * amount);
    green = clampColor(green + (sepiaGreen - green) * amount);
    blue = clampColor(blue + (sepiaBlue - blue) * amount);
}

void applySaturation(qreal amount, int &red, int &green, int &blue)
{
    const auto luminance = 0.2126 * red + 0.7152 * green + 0.0722 * blue;
    red = clampColor(luminance + (red - luminance) * amount);
    green = clampColor(luminance + (green - luminance) * amount);
    blue = clampColor(luminance + (blue - luminance) * amount);
}

void applyContrast(qreal amount, int &red, int &green, int &blue)
{
    const auto adjust = [amount](int channel) {
        return clampColor((channel - 127.5) * amount + 127.5);
    };
    red = adjust(red);
    green = adjust(green);
    blue = adjust(blue);
}

QImage filterModifierImage(QImage image, uint32_t filterFlags, int phase)
{
    using namespace chatterino::emote_modifiers;
    image = image.convertToFormat(QImage::Format_ARGB32);
    for (int y = 0; y < image.height(); ++y)
    {
        auto *line = reinterpret_cast<QRgb *>(image.scanLine(y));
        for (int x = 0; x < image.width(); ++x)
        {
            const auto pixel = line[x];
            const auto alpha = qAlpha(pixel);
            if (alpha == 0)
            {
                continue;
            }

            int red = qRed(pixel);
            int green = qGreen(pixel);
            int blue = qBlue(pixel);
            if ((filterFlags & CURSED) != 0)
            {
                const auto gray =
                    clampColor(0.2126 * red + 0.7152 * green + 0.0722 * blue);
                red = green = blue = clampColor(gray * 0.7);
                applyContrast(2.5, red, green, blue);
            }
            if ((filterFlags & HYPER_RED) != 0)
            {
                red = clampColor(red * 0.2);
                green = clampColor(green * 0.2);
                blue = clampColor(blue * 0.2);
                applySepia(1.0, red, green, blue);
                red = clampColor(red * 2.2);
                green = clampColor(green * 2.2);
                blue = clampColor(blue * 2.2);
                applyContrast(3.0, red, green, blue);
                applySaturation(8.0, red, green, blue);
            }
            if ((filterFlags & (RAINBOW | PARTY)) != 0)
            {
                if ((filterFlags & PARTY) != 0)
                {
                    applySepia(0.5, red, green, blue);
                    applySaturation(2.5, red, green, blue);
                }
                QColor color(red, green, blue);
                int hue = 0;
                int saturation = 0;
                int value = 0;
                color.getHsv(&hue, &saturation, &value);
                hue = (std::max(0, hue) + phase * 30) % 360;
                color.setHsv(hue, saturation, value);
                red = color.red();
                green = color.green();
                blue = color.blue();
            }
            line[x] = qRgba(red, green, blue, alpha);
        }
    }
    return image;
}

void insertModifierFilterResult(const ModifierFilterKey &key, QImage image,
                                qreal devicePixelRatio,
                                const ModifierFilterKey &fallbackKey,
                                const std::weak_ptr<chatterino::Image> &source)
{
    if (modifierFiltersShuttingDown.load(std::memory_order_acquire) ||
        modifierFilterCache == nullptr || pendingModifierFilters == nullptr)
    {
        return;
    }

    pendingModifierFilters->remove(key);
    auto result = QPixmap::fromImage(std::move(image));
    result.setDevicePixelRatio(devicePixelRatio);
    const auto costKiB = std::max<qsizetype>(
        1,
        (static_cast<qsizetype>(result.width()) * result.height() * 4 + 1023) /
            1024);
    if (costKiB <= MODIFIER_FILTER_CACHE_KIB)
    {
        modifierFilterCache->insert(key,
                                    new ModifierFilterFrame{result, source},
                                    static_cast<int>(costKiB));
        if (!source.expired())
        {
            modifierFilterCache->insert(
                fallbackKey, new ModifierFilterFrame{std::move(result), source},
                static_cast<int>(costKiB));
        }
    }
}

QPixmap filteredModifierPixmap(const QPixmap &source, uint32_t flags, int phase,
                               const chatterino::ImagePtr &sourceImage)
{
    using namespace chatterino::emote_modifiers;
    const auto filterFlags = flags & (RAINBOW | PARTY | HYPER_RED | CURSED);
    if (filterFlags == 0 || source.isNull())
    {
        return source;
    }

    const ModifierFilterKey key{
        .pixmapCacheKey = source.cacheKey(),
        .flags = filterFlags,
        .phase = phase,
    };
    auto &cache = getModifierFilterCache();
    if (const auto *cached = cache.object(key))
    {
        return cached->pixmap;
    }

    const bool deferFiltering =
        sourceImage->animated() || (filterFlags & (RAINBOW | PARTY)) != 0;
    const ModifierFilterKey fallbackKey{
        .pixmapCacheKey =
            static_cast<qint64>(reinterpret_cast<quintptr>(sourceImage.get())),
        .flags = filterFlags,
        .phase = -1,
    };
    if (deferFiltering)
    {
        QPixmap fallback;
        if (const auto *last = cache.object(fallbackKey);
            last && last->source.lock() == sourceImage)
        {
            fallback = last->pixmap;
        }
        if (fallback.isNull())
        {
            constexpr int PREVIEW_DIMENSION = 128;
            auto preview = source;
            if (std::max(source.width(), source.height()) > PREVIEW_DIMENSION)
            {
                preview = source.scaled(PREVIEW_DIMENSION, PREVIEW_DIMENSION,
                                        Qt::KeepAspectRatio);
            }
            fallback = QPixmap::fromImage(
                filterModifierImage(preview.toImage(), filterFlags, phase));
            fallback.setDevicePixelRatio(source.devicePixelRatio());
            const auto costKiB = std::max(
                1, (fallback.width() * fallback.height() * 4 + 1023) / 1024);
            cache.insert(fallbackKey,
                         new ModifierFilterFrame{fallback, sourceImage},
                         costKiB);
            if (preview.size() == source.size())
            {
                cache.insert(key,
                             new ModifierFilterFrame{fallback, sourceImage},
                             costKiB);
                return fallback;
            }
        }
        if (pendingModifierFilters == nullptr ||
            modifierFilterPool == nullptr ||
            pendingModifierFilters->contains(key) ||
            pendingModifierFilters->size() >= 16 ||
            modifierFilterPool->activeThreadCount() >=
                modifierFilterPool->maxThreadCount())
        {
            return fallback;
        }

        pendingModifierFilters->insert(key);
        const auto dpr = source.devicePixelRatio();
        auto image = source.toImage();
        std::weak_ptr<chatterino::Image> weakSource = sourceImage;
        auto *context = QCoreApplication::instance();
        const bool started =
            context != nullptr &&
            modifierFilterPool->tryStart([key, image = std::move(image),
                                          filterFlags, phase, dpr, fallbackKey,
                                          weakSource, context]() mutable {
                auto filtered =
                    filterModifierImage(std::move(image), filterFlags, phase);
                if (modifierFiltersShuttingDown.load(std::memory_order_acquire))
                {
                    return;
                }
                QMetaObject::invokeMethod(
                    context,
                    [key, filtered = std::move(filtered), dpr, fallbackKey,
                     weakSource]() mutable {
                        insertModifierFilterResult(key, std::move(filtered),
                                                   dpr, fallbackKey,
                                                   weakSource);
                    },
                    Qt::QueuedConnection);
            });
        if (!started)
        {
            pendingModifierFilters->remove(key);
        }
        return fallback;
    }

    auto result = QPixmap::fromImage(
        filterModifierImage(source.toImage(), filterFlags, phase));
    result.setDevicePixelRatio(source.devicePixelRatio());
    const auto costKiB = std::max<qsizetype>(
        1,
        (static_cast<qsizetype>(result.width()) * result.height() * 4 + 1023) /
            1024);
    if (costKiB <= MODIFIER_FILTER_CACHE_KIB)
    {
        cache.insert(key, new ModifierFilterFrame{result, {}},
                     static_cast<int>(costKiB));
    }
    return result;
}

}  // namespace

namespace chatterino {

const QRectF &MessageLayoutElement::getRect() const
{
    return this->rect_;
}

MessageLayoutElement::MessageLayoutElement(MessageElement &creator, QSizeF size)
    : rect_(QPointF{}, size)
    , creator_(creator)
{
    DebugCount::increase(DebugObject::MessageLayoutElement);
}

MessageLayoutElement::~MessageLayoutElement()
{
    DebugCount::decrease(DebugObject::MessageLayoutElement);
}

MessageElement &MessageLayoutElement::getCreator() const
{
    return this->creator_;
}

void MessageLayoutElement::setPosition(QPointF point)
{
    this->rect_.moveTopLeft(point);
}

bool MessageLayoutElement::hasTrailingSpace() const
{
    return this->trailingSpace;
}

size_t MessageLayoutElement::getLine() const
{
    return this->line_;
}

void MessageLayoutElement::setLine(size_t line)
{
    this->line_ = line;
}

MessageLayoutElement *MessageLayoutElement::setTrailingSpace(bool value)
{
    this->trailingSpace = value;

    return this;
}

MessageLayoutElement *MessageLayoutElement::setLink(const Link &link)
{
    this->link_ = link;
    return this;
}

MessageLayoutElement *MessageLayoutElement::setText(const QString &_text)
{
    this->text_ = _text;
    return this;
}

Link MessageLayoutElement::getLink() const
{
    if (this->link_)
    {
        return *this->link_;
    }
    return this->creator_.getLink();
}

const QString &MessageLayoutElement::getText() const
{
    return this->text_;
}

FlagsEnum<MessageElementFlag> MessageLayoutElement::getFlags() const
{
    return this->creator_.getFlags();
}

int MessageLayoutElement::getWordId() const
{
    return this->wordId_;
}

void MessageLayoutElement::setWordId(int wordId)
{
    this->wordId_ = wordId;
}

//
// IMAGE
//

ImageLayoutElement::ImageLayoutElement(MessageElement &creator, ImagePtr image,
                                       QSizeF size)
    : MessageLayoutElement(creator, size)
    , image_(std::move(image))
{
    this->trailingSpace = creator.hasTrailingSpace();
}

void ImageLayoutElement::addCopyTextToString(QString &str, uint32_t from,
                                             uint32_t to) const
{
    const auto *emoteElement =
        dynamic_cast<EmoteElement *>(&this->getCreator());
    if (emoteElement)
    {
        str += emoteElement->getEmote()->getCopyString();
        str = TwitchEmotes::cleanUpEmoteCode(str);
        if (this->hasTrailingSpace() && to >= 2)
        {
            str += ' ';
        }
    }
    else if (const auto *imageElement =
                 dynamic_cast<ScalingImageElement *>(&this->getCreator()))
    {
        str += imageElement->copyText();
        if (!imageElement->copyText().isEmpty() && this->hasTrailingSpace() &&
            to >= 2)
        {
            str += ' ';
        }
    }
}

size_t ImageLayoutElement::getSelectionIndexCount() const
{
    return this->trailingSpace ? 2 : 1;
}

void ImageLayoutElement::paint(QPainter &painter,
                               const MessageColors & /*messageColors*/)
{
    if (this->image_ == nullptr)
    {
        return;
    }

    auto pixmap = this->image_->pixmapOrLoad();
    if (pixmap && !this->image_->animated())
    {
        drawPixmapWithOptionalSmoothing(painter, QRectF(this->getRect()),
                                        *pixmap, this->getFlags());
    }
}

PaintedAnimation ImageLayoutElement::paintAnimated(QPainter &painter, qreal yOffset)
{
    if (this->image_ == nullptr)
    {
        return {};
    }

    if (this->image_->animated())
    {
        if (auto pixmap = this->image_->pixmapOrLoad())
        {
            auto rect = this->getRect();
            rect.moveTop(rect.y() + yOffset);
            const auto painted = drawPixmapWithOptionalSmoothing(
                                     painter, rect, *pixmap, this->getFlags())
                                     .toAlignedRect();
            const auto layout = rect.toAlignedRect();
            QRegion dirty(layout);
            if (!layout.contains(painted))
            {
                dirty += painted;
            }
            return {std::move(dirty), this->image_->ticksUntilFrameChange()};
        }
    }
    return {};
}

int ImageLayoutElement::getMouseOverIndex(QPointF abs) const
{
    if (abs.x() >= this->getRect().center().x())
    {
        return static_cast<int>(this->getSelectionIndexCount());
    }

    return 0;
}

qreal ImageLayoutElement::getXFromIndex(size_t index)
{
    if (index <= 0)
    {
        return this->getRect().left();
    }
    else if (index == 1)
    {
        // fourtf: remove space width
        return this->getRect().right();
    }
    else
    {
        return this->getRect().right();
    }
}

//
// LAYERED IMAGE
//

LayeredImageLayoutElement::LayeredImageLayoutElement(
    MessageElement &creator, std::vector<ImagePtr> images,
    std::vector<QSizeF> sizes, QSizeF largestSize, uint32_t modifierFlags, bool preview)
    : MessageLayoutElement(
          creator, emote_modifiers::layoutGeometry(largestSize, modifierFlags,
                                                    preview || getSettings()->animateEmotes).size)
    , images_(std::move(images))
    , sizes_(std::move(sizes))
    , contentSize_(largestSize)
    , modifierFlags_(modifierFlags)
    , preview_(preview)
{
    assert(this->images_.size() == this->sizes_.size());
    this->trailingSpace = creator.hasTrailingSpace();
}

bool LayeredImageLayoutElement::removesPreviousSpace() const
{
    return (this->modifierFlags_ & emote_modifiers::ZERO_SPACE) != 0;
}

void LayeredImageLayoutElement::addCopyTextToString(QString &str, uint32_t from,
                                                    uint32_t to) const
{
    const auto *layeredEmoteElement =
        dynamic_cast<LayeredEmoteElement *>(&this->getCreator());
    if (layeredEmoteElement)
    {
        // cleaning is taken care in call
        str += this->getText().isNull()
                   ? layeredEmoteElement->getCleanCopyString()
                   : this->getText();
        if (this->hasTrailingSpace() && to >= 2)
        {
            str += ' ';
        }
    }
}

size_t LayeredImageLayoutElement::getSelectionIndexCount() const
{
    return this->trailingSpace ? 2 : 1;
}

void LayeredImageLayoutElement::paint(QPainter &painter,
                                      const MessageColors & /*messageColors*/)
{
    if (this->modifierFlags_ != 0)
    {
        if (!this->needsAnimatedPaint())
        {
            (void)this->paintModified(painter, 0);
        }
        return;
    }

    auto fullRect = QRectF(this->getRect());

    for (size_t i = 0; i < this->images_.size(); ++i)
    {
        auto &img = this->images_[i];
        if (img == nullptr)
        {
            continue;
        }

        auto pixmap = img->pixmapOrLoad();
        if (img->animated())
        {
            // As soon as we see an animated emote layer, we can stop rendering
            // the static emotes. The paintAnimated function will render any
            // static emotes layered on top of the first seen animated emote.
            return;
        }

        if (pixmap)
        {
            // Matching the web chat behavior, we center the emote within the overall
            // binding box. E.g. small overlay emotes like cvMask will sit in the direct
            // center of even wide emotes.
            auto &size = this->sizes_[i];
            QRectF destRect(0, 0, size.width(), size.height());
            alignRectBottomCenter(destRect, fullRect);

            painter.drawPixmap(snapRectToDevicePixels(destRect, painter),
                               *pixmap, QRectF());
        }
    }
}

PaintedAnimation LayeredImageLayoutElement::paintAnimated(QPainter &painter,
                                                 qreal yOffset)
{
    if (this->modifierFlags_ != 0)
    {
        if (this->needsAnimatedPaint())
        {
            return {this->paintModified(painter, yOffset)};
        }
        return {};
    }

    auto fullRect = QRectF(this->getRect());
    fullRect.moveTop(fullRect.y() + yOffset);
    bool animatedFlag = false;
    unsigned nextChange = UINT_MAX;

    for (size_t i = 0; i < this->images_.size(); ++i)
    {
        auto &img = this->images_[i];
        if (img == nullptr)
        {
            continue;
        }

        // If we have a static emote layered on top of an animated emote, we need
        // to render the static emote again after animating anything below it.
        if (img->animated())
        {
            nextChange = std::min(nextChange, img->ticksUntilFrameChange());
        }
        if (nextChange != UINT_MAX)
        {
            if (auto pixmap = img->pixmapOrLoad())
            {
                // Matching the web chat behavior, we center the emote within the overall
                // binding box. E.g. small overlay emotes like cvMask will sit in the direct
                // center of even wide emotes.
                auto &size = this->sizes_[i];
                QRectF destRect(0, 0, size.width(), size.height());
                alignRectBottomCenter(destRect, fullRect);

                painter.drawPixmap(snapRectToDevicePixels(destRect, painter),
                                   *pixmap, QRectF());
                animatedFlag = true;
            }
        }
    }
    if (!animatedFlag)
    {
        return {};
    }
    return {QRegion(fullRect.toAlignedRect()), nextChange};
}

bool LayeredImageLayoutElement::needsAnimatedPaint() const
{
    if (getSettings()->animateEmotes &&
        (this->modifierFlags_ & emote_modifiers::ANIMATED) != 0)
    {
        return true;
    }
    return std::ranges::any_of(this->images_, [](const auto &image) {
        return image != nullptr && image->animated();
    });
}

QRegion LayeredImageLayoutElement::paintModified(QPainter &painter,
                                                 qreal yOffset, std::optional<unsigned long> previewTime)
{
    using namespace emote_modifiers;

    auto fullRect = QRectF(this->getRect());
    fullRect.translate(0, yOffset);
    QRectF contentRect(QPointF{}, this->contentSize_);
    const bool animate = this->preview_ || getSettings()->animateEmotes;
    const auto geometry = layoutGeometry(this->contentSize_, this->modifierFlags_, animate);
    contentRect.moveCenter(fullRect.topLeft() + geometry.contentCenter);

    const auto animatedFlags = animate ? this->modifierFlags_ : 0;
    const auto time = previewTime.has_value() ? *previewTime :
        (animate ? getApp()->getEmotes()->getGIFTimer()->position() : 0UL);
    const auto cycle = [](unsigned long position, unsigned long duration) {
        return static_cast<qreal>(position % duration) /
               static_cast<qreal>(duration);
    };
    constexpr qreal PI = 3.14159265358979323846;

    qreal scaleX = 1.0;
    qreal scaleY = 1.0;
    if ((this->modifierFlags_ & FLIP_X) != 0)
    {
        scaleX = -scaleX;
    }
    if ((this->modifierFlags_ & FLIP_Y) != 0)
    {
        scaleY = -scaleY;
    }

    qreal rotation = quarterTurns(this->modifierFlags_) * 90.0;
    if ((animatedFlags & SPIN) != 0)
    {
        rotation += cycle(time, 1500) * 360.0;
    }

    QPointF translation;
    if ((animatedFlags & SLIDE) != 0)
    {
        const auto duration = static_cast<unsigned long>(
            std::clamp(contentRect.width() / 32.0 * 500.0, 250.0, 2000.0));
        translation.rx() += std::sin(cycle(time, duration) * PI * 2.0) *
                            contentRect.width() * 0.28;
    }
    if ((animatedFlags & (HYPER_RED | SHAKE)) != 0)
    {
        static constexpr std::array<QPointF, 10> FFZ_SHAKE{
            QPointF{-2, 1}, QPointF{3, -2}, QPointF{-1, -3}, QPointF{2, 2},
            QPointF{-3, 0}, QPointF{1, 3},  QPointF{3, 1},   QPointF{-2, -1},
            QPointF{0, 2},  QPointF{1, -2},
        };
        translation += FFZ_SHAKE[(time / 10U) % FFZ_SHAKE.size()];
    }
    if ((animatedFlags & BTTV_SHAKE) != 0)
    {
        static constexpr std::array<QPointF, 10> BTTV_SHAKE_STEPS{
            QPointF{-1, 0}, QPointF{2, -1},  QPointF{-2, 1}, QPointF{1, 2},
            QPointF{0, -2}, QPointF{-2, -1}, QPointF{2, 1},  QPointF{-1, 2},
            QPointF{1, -1}, QPointF{0, 0},
        };
        translation += BTTV_SHAKE_STEPS[(time / 50U) % BTTV_SHAKE_STEPS.size()];
    }

    qreal opacity = 1.0;
    qreal animatedScaleX = 1.0;
    qreal animatedScaleY = 1.0;
    const bool appears = (animatedFlags & APPEAR) != 0;
    const bool leaves = (animatedFlags & LEAVE) != 0;
    const auto enter = [&](qreal progress) {
        progress = std::clamp(progress, 0.0, 1.0);
        const auto eased = 1.0 - std::pow(1.0 - progress, 3.0);
        opacity = progress;
        animatedScaleX = animatedScaleY =
            eased + std::sin(progress * PI) * 0.04;
        translation.rx() -= (1.0 - eased) * contentRect.width() * 0.65;
    };
    const auto leave = [&](qreal progress) {
        progress = std::clamp(progress, 0.0, 1.0);
        const auto remaining = 1.0 - progress;
        opacity = remaining;
        animatedScaleX = remaining * std::cos(progress * PI);
        animatedScaleY = remaining;
        translation.rx() -= progress * contentRect.width() * 0.65;
    };
    if (appears && leaves)
    {
        const auto progress = cycle(time, 6000);
        if (progress < 0.1 || progress >= 0.925)
        {
            opacity = 0.0;
            animatedScaleX = animatedScaleY = 0.0;
        }
        else if (progress < 0.325)
        {
            enter((progress - 0.1) / 0.225);
        }
        else if (progress >= 0.7)
        {
            leave((progress - 0.7) / 0.225);
        }
    }
    else if (appears)
    {
        const auto progress = cycle(time, 3000);
        if (progress < 0.2)
        {
            opacity = 0.0;
            animatedScaleX = animatedScaleY = 0.0;
        }
        else if (progress < 0.65)
        {
            enter((progress - 0.2) / 0.45);
        }
    }
    else if (leaves)
    {
        const auto progress = cycle(time, 3000);
        if (progress >= 0.85)
        {
            opacity = 0.0;
            animatedScaleX = animatedScaleY = 0.0;
        }
        else if (progress >= 0.4)
        {
            leave((progress - 0.4) / 0.45);
        }
    }
    if ((animatedFlags & JAM) != 0)
    {
        const auto beat = std::sin(cycle(time, 600) * PI * 2.0);
        scaleX *= 1.0 + beat * 0.08;
        scaleY *= 1.0 - beat * 0.12;
        translation +=
            QPointF(beat * 3.0, std::cos(cycle(time, 600) * PI * 2.0) * 4.0);
        rotation += -2.5 + beat * 5.5;
    }
    if ((animatedFlags & BOUNCE) != 0)
    {
        const auto progress = cycle(time, 500);
        const auto squash = std::sin(progress * PI);
        scaleX *= 1.0 + squash * 0.2;
        scaleY *= 1.0 - squash * 0.65;
        if (progress >= 0.25 && progress < 0.75)
        {
            scaleX = -scaleX;
        }
    }
    scaleX *= animatedScaleX;
    scaleY *= animatedScaleY;

    const auto oriented = rotatedBounds(
        {this->contentSize_.width() * std::abs(scaleX),
         this->contentSize_.height() * std::abs(scaleY)}, rotation);
    const auto stretch = widthScale(this->modifierFlags_, oriented);
    QTransform transform;
    auto origin = contentRect.center();
    // A reflected/rotated bounce must pivot around its actual center. Using
    // the bottom as a pivot with a vertical reflection placed the entire
    // emote below the reserved cell and made the combined effect disappear.
    if ((animatedFlags & BOUNCE) != 0 &&
        (this->modifierFlags_ & FLIP_Y) == 0 && rotation == 0.0 &&
        (animatedFlags & (SPIN | JAM)) == 0)
    {
        origin.setY(contentRect.bottom());
    }
    const auto center = contentRect.center();
    transform.translate(center.x(), center.y());
    transform.scale(geometry.fit, geometry.fit);
    transform.translate(origin.x() - center.x() + translation.x(),
                        origin.y() - center.y() + translation.y());
    // QTransform maps from right to left: flip/squash, rotate, then
    // stretch horizontally in chat coordinates, then fit the envelope.
    transform.scale(stretch, 1.0);
    transform.rotate(rotation);
    transform.scale(scaleX, scaleY);
    transform.translate(-origin.x(), -origin.y());

    const auto phase = modifierColorPhase(this->modifierFlags_, time);
    bool painted = false;
    QRegion paintedRegion;
    painter.save();
    painter.setClipRect(fullRect, Qt::IntersectClip);
    painter.setOpacity(std::clamp(opacity, 0.0, 1.0));
    painter.setWorldTransform(transform, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    for (size_t i = 0; i < this->images_.size(); ++i)
    {
        const auto &image = this->images_[i];
        if (image == nullptr)
        {
            continue;
        }
        const auto pixmap = image->pixmapOrLoad();
        if (!pixmap)
        {
            continue;
        }
        QRectF target(QPointF{}, this->sizes_[i]);
        alignRectBottomCenter(target, contentRect);
        const auto filtered =
            filteredModifierPixmap(*pixmap, this->modifierFlags_, phase, image);
        const auto snapped = snapRectToDevicePixels(target, painter);
        painter.drawPixmap(snapped, filtered, QRectF());
        paintedRegion += transform.mapRect(snapped).toAlignedRect();
        painted = true;
    }
    painter.restore();
    if (!painted)
    {
        return {};
    }

    paintedRegion += fullRect.toAlignedRect();
    return paintedRegion;
}

int LayeredImageLayoutElement::getMouseOverIndex(QPointF abs) const
{
    if (abs.x() >= this->getRect().center().x())
    {
        return static_cast<int>(this->getSelectionIndexCount());
    }

    return 0;
}

qreal LayeredImageLayoutElement::getXFromIndex(size_t index)
{
    if (index <= 0)
    {
        return this->getRect().left();
    }
    else if (index == 1)
    {
        // fourtf: remove space width
        return this->getRect().right();
    }
    else
    {
        return this->getRect().right();
    }
}

//
// IMAGE WITH BACKGROUND
//
ImageWithBackgroundLayoutElement::ImageWithBackgroundLayoutElement(
    MessageElement &creator, ImagePtr image, QSizeF size, QColor color)
    : ImageLayoutElement(creator, std::move(image), size)
    , color_(color)
{
}

void ImageWithBackgroundLayoutElement::paint(
    QPainter &painter, const MessageColors & /*messageColors*/)
{
    if (this->image_ == nullptr)
    {
        return;
    }

    auto pixmap = this->image_->pixmapOrLoad();
    if (pixmap && !this->image_->animated())
    {
        painter.fillRect(QRectF(this->getRect()), this->color_);

        // fourtf: make it use qreal values
        painter.drawPixmap(QRectF(this->getRect()), *pixmap, QRectF());
    }
}

//
// IMAGE WITH CIRCLE BACKGROUND
//
ImageWithCircleBackgroundLayoutElement::ImageWithCircleBackgroundLayoutElement(
    MessageElement &creator, ImagePtr image, const QSize &imageSize,
    QColor color, int padding)
    : ImageLayoutElement(creator, image,
                         imageSize + QSize(padding, padding) * 2)
    , color_(color)
    , imageSize_(imageSize)
    , padding_(padding)
{
}

void ImageWithCircleBackgroundLayoutElement::paint(
    QPainter &painter, const MessageColors & /*messageColors*/)
{
    if (this->image_ == nullptr)
    {
        return;
    }

    auto pixmap = this->image_->pixmapOrLoad();
    if (pixmap && !this->image_->animated())
    {
        QRectF boxRect(this->getRect());
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QBrush(this->color_, Qt::SolidPattern));
        painter.drawEllipse(boxRect);

        QRectF imgRect;
        imgRect.setTopLeft(boxRect.topLeft());
        imgRect.setSize(this->imageSize_);
        imgRect.translate(this->padding_, this->padding_);

        painter.drawPixmap(imgRect, *pixmap, QRectF());
    }
}

//
// TEXT
//

TextLayoutElement::TextLayoutElement(MessageElement &_creator, QString &_text,
                                     QSizeF size, QColor _color,
                                     FontStyle _style,
                                     MessageColor::Type messageColor,
                                     float _scale, float dpr)
    : MessageLayoutElement(_creator, size)
    , color_(_color)
    , style_(_style)
    , messageColor_(messageColor)
    , scale_(_scale)
    , dpr_(dpr)
{
    this->setText(_text);
}

void TextLayoutElement::addCopyTextToString(QString &str, uint32_t from,
                                            uint32_t to) const
{
    str += this->getText().mid(from, to - from);

    if (this->hasTrailingSpace() && to > this->getText().length())
    {
        str += ' ';
    }
}

size_t TextLayoutElement::getSelectionIndexCount() const
{
    return this->getText().length() + (this->trailingSpace ? 1 : 0);
}

std::optional<QColor> TextLayoutElement::overrideColor;

void TextLayoutElement::paint(QPainter &painter,
                              const MessageColors & /*messageColors*/)
{
    auto *app = getApp();
    QString text = this->getText();
    if (text.isRightToLeft() || this->reversedNeutral)
    {
        text.prepend(RTL_EMBED);
    }

    auto font = app->getFonts()->getFont(this->style_, this->scale_);

    bool isNametag = this->getLink().type == chatterino::Link::UserInfo ||
                     this->getLink().type == chatterino::Link::UserWhisper;
    bool drawPaint = isNametag && this->messageColor_ != MessageColor::System &&
                     getSettings()->displaySevenTVPaints && !overrideColor;
    if (drawPaint)
    {
        auto paint = app->getSeventvPaints()->getPaint(
            this->getLink().value.toLower(),
            this->getCreator().getFlags().has(
                MessageElementFlag::KickUsername));
        if (paint)
        {
            if (paint->animated())
            {
                return;
            }

            qreal margin = 0;
            auto paintPixmap = paint->getPixmap(
                this->getText(), font, this->color_, this->getRect().size(),
                this->scale_, this->dpr_, false, &margin);

            painter.drawPixmap(
                this->getRect().topLeft() - QPointF(margin, margin),
                paintPixmap);
            return;
        }
    }

    painter.setPen(overrideColor.value_or(this->color_));
    painter.setFont(font);

    const QFontMetricsF metrics(font);
    if (this->getRect().height() > std::ceil(metrics.height()))
    {
        const auto baseline = this->getRect().bottom() - metrics.descent();
        painter.drawText(QPointF(this->getRect().x(), baseline), text);
    }
    else
    {
        painter.drawText(
            QRectF(this->getRect().x(), this->getRect().y(), 10000, 10000),
            text, QTextOption(Qt::AlignLeft | Qt::AlignTop));
    }
}

PaintedAnimation TextLayoutElement::paintAnimated(QPainter &painter, const qreal yOffset)
{
    if (this->getRect().isEmpty())
    {
        return {};
    }

    const bool isNametag =
        this->getLink().type == chatterino::Link::UserInfo ||
        this->getLink().type == chatterino::Link::UserWhisper;
    const bool drawPaint = isNametag && getSettings()->displaySevenTVPaints;
    if (!drawPaint)
    {
        return {};
    }
    const auto paint = getApp()->getSeventvPaints()->getPaint(
        this->getLink().value.toLower(),
        this->getCreator().getFlags().has(MessageElementFlag::KickUsername));
    if (!paint || !paint->animated())
    {
        return {};
    }

    const auto font = getApp()->getFonts()->getFont(this->style_, this->scale_);
    qreal margin = 0;
    const auto paintPixmap = paint->getPixmap(
        this->getText(), font, this->color_, this->getRect().size(),
        this->scale_, this->dpr_, false, &margin);

    auto rect = this->getRect().adjusted(-margin, -margin, margin, margin);
    rect.moveTop(rect.y() + yOffset);
    // Keep the cached glyph mask at its native resolution. Resampling to
    // fractional bounds can shift a row of pixels on a partial repaint.
    const auto origin = snapRectToDevicePixels(rect, painter).topLeft();
    painter.drawPixmap(origin, paintPixmap);
    return {QRegion(QRectF(origin, paintPixmap.deviceIndependentSize())
                        .toAlignedRect()),
            paint->ticksUntilFrameChange()};
}

int TextLayoutElement::getMouseOverIndex(QPointF abs) const
{
    if (abs.x() < this->getRect().left())
    {
        return 0;
    }

    auto *app = getApp();

    auto metrics = app->getFonts()->getFontMetrics(this->style_, this->scale_);
    auto x = this->getRect().left();

    for (auto i = 0; i < this->getText().size(); i++)
    {
        auto &&text = this->getText();
        auto width = metrics.horizontalAdvance(this->getText()[i]);

        // accept mouse to be at only 50%+ of character width to increase index
        if (x + (width * 0.5) > abs.x())
        {
            if (text.size() > i + 1 &&
                QChar::isLowSurrogate(static_cast<char32_t>(text[i].unicode())))
            {
                i++;
            }

            return i;
        }

        x += width;
    }

    //    if (this->hasTrailingSpace() && abs.x() < this->getRect().right())
    //    {
    //        return this->getSelectionIndexCount() - 1;
    //    }

    return this->getSelectionIndexCount() - (this->hasTrailingSpace() ? 1 : 0);
}

qreal TextLayoutElement::getXFromIndex(size_t index)
{
    auto *app = getApp();

    auto metrics = app->getFonts()->getFontMetrics(this->style_, this->scale_);

    if (index <= 0)
    {
        return this->getRect().left();
    }
    else if (index < static_cast<size_t>(this->getText().size()))
    {
        qreal x = 0;
        for (size_t i = 0; i < index; i++)
        {
            x += metrics.horizontalAdvance(
                this->getText()[static_cast<QString::size_type>(i)]);
        }
        return x + this->getRect().left();
    }
    else
    {
        return this->getRect().right();
    }
}

// TEXT ICON
TextIconLayoutElement::TextIconLayoutElement(MessageElement &creator,
                                             const QString &_line1,
                                             const QString &_line2,
                                             float _scale, QSizeF size)
    : MessageLayoutElement(creator, size)
    , scale(_scale)
    , line1(_line1)
    , line2(_line2)
{
}

void TextIconLayoutElement::addCopyTextToString(QString &str, uint32_t from,
                                                uint32_t to) const
{
}

size_t TextIconLayoutElement::getSelectionIndexCount() const
{
    return this->trailingSpace ? 2 : 1;
}

void TextIconLayoutElement::paint(QPainter &painter,
                                  const MessageColors &messageColors)
{
    auto *app = getApp();

    QFont font = app->getFonts()->getFont(FontStyle::Tiny, this->scale);

    painter.setPen(messageColors.systemText);
    painter.setFont(font);

    QTextOption option;
    option.setAlignment(Qt::AlignHCenter);

    if (this->line2.isEmpty())
    {
        painter.drawText(this->getRect(), this->line1, option);
    }
    else
    {
        painter.drawText(
            QPointF{
                this->getRect().x(),
                this->getRect().y() + (this->getRect().height() / 2),
            },
            this->line1);
        painter.drawText(
            QPointF{
                this->getRect().x(),
                this->getRect().y() + this->getRect().height(),
            },
            this->line2);
    }
}

PaintedAnimation TextIconLayoutElement::paintAnimated(QPainter & /*painter*/,
                                             qreal /*yOffset*/)
{
    return {};
}

int TextIconLayoutElement::getMouseOverIndex(QPointF abs) const
{
    if (abs.x() >= this->getRect().center().x())
    {
        return static_cast<int>(this->getSelectionIndexCount());
    }

    return 0;
}

qreal TextIconLayoutElement::getXFromIndex(size_t index)
{
    if (index <= 0)
    {
        return this->getRect().left();
    }
    else if (index == 1)
    {
        // fourtf: remove space width
        return this->getRect().right();
    }
    else
    {
        return this->getRect().right();
    }
}

ClipCardLayoutElement::ClipCardLayoutElement(
    MessageElement &creator, std::shared_ptr<const ClipPreviewInfo> info,
    QSizeF size, float scale)
    : MessageLayoutElement(creator, size)
    , info_(std::move(info))
    , scale_(scale)
{
    this->trailingSpace = false;
}

void ClipCardLayoutElement::paint(QPainter &painter,
                                  const MessageColors &messageColors)
{
    const auto s = this->scale_;
    const auto &info = *this->info_;
    const QRectF card = QRectF(this->getRect()).adjusted(0, 3 * s, 0, -2 * s);

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);

    const bool light = messageColors.regularBg.lightnessF() > 0.5;
    painter.setPen(
        QPen(light ? QColor(0, 0, 0, 45) : QColor(255, 255, 255, 38), 1));
    painter.setBrush(light ? QColor(0, 0, 0, 8) : QColor(255, 255, 255, 10));
    painter.drawRoundedRect(card.adjusted(0.5, 0.5, -0.5, -0.5), 6 * s, 6 * s);

    // thumbnail, 16:9, cropped to fill
    const qreal pad = 5 * s;
    const qreal thumbH = card.height() - 2 * pad;
    const QRectF thumb(card.left() + pad, card.top() + pad, thumbH * 16 / 9,
                       thumbH);
    QPainterPath rounded;
    rounded.addRoundedRect(thumb, 4 * s, 4 * s);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0, 0, 0, 90));
    painter.drawPath(rounded);
    if (info.thumbnail)
    {
        if (auto pixmap = info.thumbnail->pixmapOrLoad())
        {
            QRectF source(pixmap->rect());
            const qreal want = thumb.width() / thumb.height();
            if (source.width() / source.height() > want)
            {
                const qreal w = source.height() * want;
                source.adjust((source.width() - w) / 2, 0,
                              -(source.width() - w) / 2, 0);
            }
            else
            {
                const qreal h = source.width() / want;
                source.adjust(0, (source.height() - h) / 2, 0,
                              -(source.height() - h) / 2);
            }
            painter.setClipPath(rounded);
            painter.drawPixmap(thumb, *pixmap, source);
            painter.setClipping(false);
        }
    }

    auto *fonts = getApp()->getFonts();
    // duration badge in the thumbnail's corner
    const auto duration = clippreview::formatDuration(info.durationSeconds);
    const auto smallFont = fonts->getFont(FontStyle::ChatSmall, s);
    const QFontMetricsF smallMetrics(smallFont);
    const QSizeF badgeSize(smallMetrics.horizontalAdvance(duration) + 6 * s,
                           smallMetrics.height() + 1 * s);
    const QRectF badge(thumb.right() - badgeSize.width() - 3 * s,
                       thumb.bottom() - badgeSize.height() - 3 * s,
                       badgeSize.width(), badgeSize.height());
    painter.setBrush(QColor(0, 0, 0, 190));
    painter.drawRoundedRect(badge, 3 * s, 3 * s);
    painter.setFont(smallFont);
    painter.setPen(Qt::white);
    painter.drawText(badge, Qt::AlignCenter, duration);

    // up to three lines of text next to it
    const qreal x = thumb.right() + 10 * s;
    const qreal width = card.right() - pad - x;
    if (width > 20 * s)
    {
        QStringList meta;
        if (!info.creator.isEmpty())
        {
            meta.append(info.creator);
        }
        meta.append(clippreview::formatViews(info.views));
        const auto age = clippreview::formatAge(
            info.createdAt, QDateTime::currentDateTimeUtc());
        if (!age.isEmpty())
        {
            meta.append(age);
        }
        struct Line {
            QString text;
            FontStyle style;
            QColor color;
        };
        std::vector<Line> lines{{info.broadcaster, FontStyle::ChatMediumBold,
                                 messageColors.regularText}};
        if (!info.gameName.isEmpty())
        {
            lines.push_back({uiText("playing %1").arg(info.gameName),
                             FontStyle::ChatMediumSmall,
                             messageColors.systemText});
        }
        lines.push_back({meta.join(QStringLiteral(" · ")),
                         FontStyle::ChatMediumSmall, messageColors.systemText});

        const qreal step = thumbH / 3;
        qreal y = thumb.top() + (thumbH - step * qreal(lines.size())) / 2;
        for (const auto &line : lines)
        {
            const auto font = fonts->getFont(line.style, s);
            const QFontMetricsF metrics(font);
            painter.setFont(font);
            painter.setPen(line.color);
            painter.drawText(
                QRectF(x, y, width, step), Qt::AlignLeft | Qt::AlignVCenter,
                metrics.elidedText(line.text, Qt::ElideRight, width));
            y += step;
        }
    }
    painter.restore();
}

PaintedAnimation ClipCardLayoutElement::paintAnimated(QPainter & /*painter*/,
                                             qreal /*yOffset*/)
{
    return {};
}

int ClipCardLayoutElement::getMouseOverIndex(QPointF abs) const
{
    return abs.x() >= this->getRect().center().x() ? 1 : 0;
}

qreal ClipCardLayoutElement::getXFromIndex(size_t index)
{
    return index == 0 ? this->getRect().left() : this->getRect().right();
}

void ClipCardLayoutElement::addCopyTextToString(QString & /*str*/,
                                                uint32_t /*from*/,
                                                uint32_t /*to*/) const
{
    // the link itself is already part of the message text
}

size_t ClipCardLayoutElement::getSelectionIndexCount() const
{
    return 1;
}

NoticeIconLayoutElement::NoticeIconLayoutElement(MessageElement &creator,
                                                 Icon icon, QColor color,
                                                 QSizeF size, float scale)
    : MessageLayoutElement(creator, size)
    , icon_(icon)
    , color_(color)
    , scale_(scale)
{
}

void NoticeIconLayoutElement::paint(QPainter &painter,
                                    const MessageColors & /*messageColors*/)
{
    if (this->getLink().type == Link::DeleteUploadedImage)
    {
        const auto box = this->getRect().adjusted(0.5, 0.5, -0.5, -0.5);
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing);
        auto tint = this->color_;
        tint.setAlpha(22);
        painter.setBrush(tint);
        tint.setAlpha(65);
        painter.setPen(QPen(tint, this->scale_));
        painter.drawRoundedRect(box, 5 * this->scale_, 5 * this->scale_);
        painter.restore();
        const auto pad = 3 * this->scale_;
        paintIcon(painter, this->icon_, this->color_,
                  box.adjusted(pad, pad, -pad, -pad));
        return;
    }
    paintIcon(painter, this->icon_, this->color_, QRectF(this->getRect()));
}

void NoticeIconLayoutElement::paintIcon(QPainter &painter, Icon icon,
                                        QColor color, const QRectF &rect)
{
    // drawn on a 16 x 16 grid, centered in the element
    const qreal unit = std::min(rect.width(), rect.height()) / 16.0;
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.translate(rect.center().x() - 8 * unit,
                      rect.center().y() - 8 * unit);
    painter.scale(unit, unit);
    color.setAlpha(215);
    QPen pen(color, 1.5);
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::RoundJoin);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);

    switch (icon)
    {
        case Icon::Ban:
            painter.drawEllipse(QPointF(8, 8), 6, 6);
            painter.drawLine(QPointF(3.8, 3.8), QPointF(12.2, 12.2));
            break;
        case Icon::Timeout:
            painter.drawEllipse(QPointF(8, 8), 6.2, 6.2);
            painter.drawLine(QPointF(8, 8), QPointF(8, 4.4));
            painter.drawLine(QPointF(8, 8), QPointF(10.6, 9.4));
            break;
        case Icon::Unban:
            painter.drawRoundedRect(QRectF(3, 7, 9, 7), 1.5, 1.5);
            painter.drawArc(QRectF(5.5, 2, 7, 7), 0, 180 * 16);
            painter.drawLine(QPointF(5.5, 5.5), QPointF(5.5, 7));
            painter.drawPoint(QPointF(7.5, 10.5));
            break;
        case Icon::Untimeout:
            painter.drawEllipse(QPointF(8, 8), 6.2, 6.2);
            painter.drawPolyline(QPolygonF{{5, 8}, {7.2, 10.1}, {11.3, 5.9}});
            break;
        case Icon::EmoteAdded:
        case Icon::EmoteRemoved:
            painter.drawEllipse(QPointF(8, 8), 6.2, 6.2);
            painter.drawLine(QPointF(5, 8), QPointF(11, 8));
            if (icon == Icon::EmoteAdded)
            {
                painter.drawLine(QPointF(8, 5), QPointF(8, 11));
            }
            break;
        case Icon::SevenTVEmoteAdded:
        case Icon::SevenTVEmoteRemoved: {
            // Filled, antialiased geometry scaled from the provider's mark.
            // The common cyan mark identifies the provider; the surrounding
            // green/red notice identifies the action.
            const QColor cyan(52, 181, 232);
            painter.setBrush(cyan);
            painter.setPen(QPen(cyan, 0.3, Qt::SolidLine, Qt::RoundCap,
                                Qt::RoundJoin));
            painter.drawPolygon(QPolygonF{{1, 3}, {7.8, 3}, {9.3, 5.8},
                {4.7, 13}, {2.1, 13}, {1.8, 12.2}, {5.4, 6}, {0.6, 6}});
            painter.drawPolygon(QPolygonF{{9.1, 3}, {12.5, 3}, {13.4, 4.5},
                {12.3, 6.2}, {10.8, 6.2}});
            painter.drawPolygon(QPolygonF{{9.1, 6.9}, {10.9, 9.8}, {12.8, 6.9},
                {14.7, 6.9}, {15.2, 8}, {12.3, 13}, {9.6, 13}, {7.4, 9.6}});
            break;
        }
        case Icon::Deletion: {
            painter.drawLine(QPointF(2.8, 4.4), QPointF(13.2, 4.4));
            painter.drawPolyline(
                QPolygonF{{6.3, 4.4}, {6.3, 2.6}, {9.7, 2.6}, {9.7, 4.4}});
            painter.drawPolyline(
                QPolygonF{{4.3, 4.4}, {5.1, 13.6}, {10.9, 13.6}, {11.7, 4.4}});
            painter.drawLine(QPointF(7, 7), QPointF(7, 11.2));
            painter.drawLine(QPointF(9, 7), QPointF(9, 11.2));
            break;
        }
        case Icon::Subscribers: {
            QPolygonF star;
            for (int i = 0; i < 10; ++i)
            {
                const qreal radius = i % 2 == 0 ? 6.6 : 2.8;
                const qreal angle =
                    std::numbers::pi / 5 * i - std::numbers::pi / 2;
                star << QPointF(8 + radius * std::cos(angle),
                                8.6 + radius * std::sin(angle));
            }
            painter.drawPolygon(star);
            break;
        }
        case Icon::Slow:
            painter.drawLine(QPointF(4, 2.4), QPointF(12, 2.4));
            painter.drawLine(QPointF(4, 13.6), QPointF(12, 13.6));
            painter.drawPolyline(QPolygonF{{5.2, 2.4}, {8, 8}, {5.2, 13.6}});
            painter.drawPolyline(QPolygonF{{10.8, 2.4}, {8, 8}, {10.8, 13.6}});
            break;
        case Icon::Followers: {
            QPainterPath heart;
            heart.moveTo(8, 13.2);
            heart.cubicTo(0.8, 8.6, 2.6, 2.2, 8, 5.4);
            heart.cubicTo(13.4, 2.2, 15.2, 8.6, 8, 13.2);
            painter.drawPath(heart);
            break;
        }
        case Icon::EmoteOnly: {
            painter.drawEllipse(QPointF(8, 8), 6.2, 6.2);
            QPainterPath smile;
            smile.arcMoveTo(QRectF(5, 5.4, 6, 5.4), 200);
            smile.arcTo(QRectF(5, 5.4, 6, 5.4), 200, 140);
            painter.drawPath(smile);
            painter.setPen(Qt::NoPen);
            painter.setBrush(color);
            painter.drawEllipse(QPointF(6, 6.6), 0.9, 0.9);
            painter.drawEllipse(QPointF(10, 6.6), 0.9, 0.9);
            break;
        }
        case Icon::UniqueChat:
            painter.drawEllipse(QPointF(8, 8), 6.2, 6.2);
            painter.drawPolyline(
                QPolygonF{{6.4, 6.2}, {8.2, 4.6}, {8.2, 11.4}});
            painter.drawLine(QPointF(6.6, 11.4), QPointF(9.8, 11.4));
            break;
        case Icon::Mail:
            painter.drawRoundedRect(QRectF(2.2, 3.8, 11.6, 8.6), 1.6, 1.6);
            painter.drawPolyline(QPolygonF{{2.8, 4.6}, {8, 8.6}, {13.2, 4.6}});
            break;
        case Icon::Gift:
            painter.drawRoundedRect(QRectF(3, 7, 10, 7), 0.7, 0.7);
            painter.drawRect(QRectF(2, 5, 12, 3));
            painter.drawLine(QPointF(8, 5), QPointF(8, 14));
            painter.drawEllipse(QRectF(4, 1.5, 4, 3.5));
            painter.drawEllipse(QRectF(8, 1.5, 4, 3.5));
            break;
        case Icon::Subscription:
            painter.drawPolyline(QPolygonF{{8, 1.8}, {9.8, 6}, {14.2, 6.3},
                                           {10.8, 9.3}, {12, 13.6}, {8, 11.2},
                                           {4, 13.6}, {5.2, 9.3}, {1.8, 6.3},
                                           {6.2, 6}, {8, 1.8}});
            break;
        case Icon::Prediction:
            // An upward trend, rather than a moderation or warning symbol.
            painter.drawPolyline(
                QPolygonF{{2.5, 11.5}, {6, 7.5}, {9, 9}, {13.5, 4}});
            painter.drawPolyline(QPolygonF{{10, 4}, {13.5, 4}, {13.5, 7.5}});
            break;
        case Icon::Poll:
            // Three result bars with a shared baseline.
            painter.drawLine(QPointF(2.5, 13), QPointF(13.5, 13));
            painter.drawLine(QPointF(4, 10.5), QPointF(4, 7.5));
            painter.drawLine(QPointF(8, 10.5), QPointF(8, 3.5));
            painter.drawLine(QPointF(12, 10.5), QPointF(12, 6));
            break;
        case Icon::Pinned:
        case Icon::Unpinned: {
            // Move the unpinned glyph left to leave space for the minus.
            painter.translate(icon == Icon::Unpinned ? -2 : 0, 0);
            painter.drawLine(QPointF(5, 2.5), QPointF(11, 2.5));
            painter.drawPolyline(QPolygonF{{6, 2.5}, {6, 6.5}, {4, 9}, {12, 9},
                                           {10, 6.5}, {10, 2.5}});
            painter.drawLine(QPointF(8, 9), QPointF(8, 13.7));
            if (icon == Icon::Unpinned)
            {
                painter.drawLine(QPointF(13.1, 5.4), QPointF(16.3, 5.4));
            }
            break;
        }
        case Icon::StreamLive:
            painter.drawArc(QRectF(2, 1.7, 12, 12.6), -41 * 16, 82 * 16);
            painter.drawArc(QRectF(2, 1.7, 12, 12.6), 139 * 16, 82 * 16);
            painter.setBrush(color);
            painter.drawPolygon(QPolygonF{{6.5, 5.2}, {10.4, 8}, {6.5, 10.8}});
            break;
        case Icon::StreamOffline:
            painter.drawRoundedRect(QRectF(2, 3.1, 12, 9.8), 2.4, 2.4);
            painter.setBrush(color);
            painter.drawRoundedRect(QRectF(6.5, 6.5, 3, 3), 0.4, 0.4);
            break;
        case Icon::PredictionWon: {
            QPainterPath cup;
            cup.moveTo(4.5, 2.4);
            cup.lineTo(11.5, 2.4);
            cup.cubicTo(11.5, 11.8, 4.5, 11.8, 4.5, 2.4);
            cup.closeSubpath();
            painter.drawPath(cup);
            painter.drawArc(QRectF(1.5, 3.6, 4, 4.7), 90 * 16, 155 * 16);
            painter.drawArc(QRectF(10.5, 3.6, 4, 4.7), -65 * 16, 155 * 16);
            painter.drawLine(QPointF(8, 9.6), QPointF(8, 13.1));
            painter.drawLine(QPointF(5.5, 13.4), QPointF(10.5, 13.4));
            break;
        }
        case Icon::PredictionLost:
            painter.drawPolyline(QPolygonF{{2, 4.4}, {6, 8.5}, {9, 6.5},
                                           {13.5, 11.7}});
            painter.drawPolyline(QPolygonF{{9.6, 11.7}, {13.5, 11.7},
                                           {13.5, 7.8}});
            break;
        case Icon::PredictionRefund: {
            QPainterPath turn;
            turn.moveTo(3, 5.5);
            turn.lineTo(9.6, 5.5);
            turn.cubicTo(15, 5.5, 15, 12.7, 9.6, 12.7);
            turn.lineTo(7, 12.7);
            painter.drawPath(turn);
            painter.drawPolyline(QPolygonF{{6, 2.4}, {2.8, 5.5}, {6, 8.6}});
            break;
        }
        case Icon::Raid:
            painter.drawLine(QPointF(2, 8), QPointF(9.5, 8));
            painter.drawPolyline(QPolygonF{{6, 4.5}, {9.5, 8}, {6, 11.5}});
            painter.drawPolyline(
                QPolygonF{{9.5, 2.5}, {13.5, 2.5}, {13.5, 13.5}, {9.5, 13.5}});
            break;
        case Icon::WatchStreak: {
            QPainterPath flame;
            flame.moveTo(8.5, 1.5);
            flame.cubicTo(11.0, 4.0, 12.8, 6.0, 12.8, 9.6);
            flame.cubicTo(12.8, 12.7, 10.7, 14.2, 8.1, 14.2);
            flame.cubicTo(5.4, 14.2, 3.3, 12.4, 3.3, 9.6);
            flame.cubicTo(3.3, 7.2, 4.5, 5.1, 5.9, 4.0);
            flame.cubicTo(5.8, 5.8, 6.5, 6.5, 7.2, 6.5);
            flame.cubicTo(8.7, 5.0, 8.7, 3.3, 8.5, 1.5);
            painter.drawPath(flame);
            painter.drawPolyline(QPolygonF{{5.9, 11.0}, {8.0, 8.5}, {10.0, 11.0}});
            break;
        }
        case Icon::AutoModHeld:
        case Icon::ModeratorAnniversary: {
            QPainterPath shield;
            shield.moveTo(8, 1.7);
            shield.lineTo(13.4, 4.0);
            shield.lineTo(13.4, 7.5);
            shield.cubicTo(13.4, 10.4, 10.7, 13.1, 8, 14.3);
            shield.cubicTo(5.3, 13.1, 2.6, 10.4, 2.6, 7.5);
            shield.lineTo(2.6, 4.0);
            shield.closeSubpath();
            painter.drawPath(shield);
            if (icon == Icon::ModeratorAnniversary)
            {
                painter.drawPolyline(QPolygonF{{5.2, 7.8}, {7.2, 9.8}, {10.8, 6.1}});
            }
            else
            {
                painter.drawLine(QPointF(8, 5.3), QPointF(8, 8.4));
                painter.drawPoint(QPointF(8, 10.7));
            }
            break;
        }
        case Icon::ConnectionReady:
            // A quiet, compact checkmark in an outlined circle.
            painter.drawEllipse(QPointF(8, 8), 6.1, 6.1);
            painter.drawPolyline(QPolygonF{{4.7, 8}, {7.1, 10.4}, {11.4, 5.8}});
            break;
        case Icon::ConnectionInterrupted:
            // A small Wi-Fi signal with a disconnected-state cross.
            painter.drawArc(QRectF(1.4, 3.0, 12.0, 12.0), 38 * 16, 104 * 16);
            painter.drawArc(QRectF(4.2, 6.0, 6.4, 6.4), 38 * 16, 104 * 16);
            painter.setBrush(color);
            painter.setPen(Qt::NoPen);
            painter.drawEllipse(QPointF(7.4, 11.8), 0.8, 0.8);
            painter.setBrush(Qt::NoBrush);
            painter.setPen(pen);
            painter.drawLine(QPointF(11.2, 10.8), QPointF(14.2, 13.8));
            painter.drawLine(QPointF(14.2, 10.8), QPointF(11.2, 13.8));
            break;
    }
    painter.restore();
}

PaintedAnimation NoticeIconLayoutElement::paintAnimated(QPainter & /*painter*/,
                                               qreal /*yOffset*/)
{
    return {};
}

int NoticeIconLayoutElement::getMouseOverIndex(QPointF /*abs*/) const
{
    return 0;
}

qreal NoticeIconLayoutElement::getXFromIndex(size_t index)
{
    return index == 0 ? this->getRect().left() : this->getRect().right();
}

void NoticeIconLayoutElement::addCopyTextToString(QString & /*str*/,
                                                  uint32_t /*from*/,
                                                  uint32_t /*to*/) const
{
    // only a picture: copied text stays the notice's text
}

size_t NoticeIconLayoutElement::getSelectionIndexCount() const
{
    return 1;
}

WhisperReplyLayoutElement::WhisperReplyLayoutElement(MessageElement &creator,
                                                     QString text, QSizeF size,
                                                     qreal buttonWidth,
                                                     float scale)
    : MessageLayoutElement(creator, size)
    , text_(std::move(text))
    , buttonWidth_(buttonWidth)
    , scale_(scale)
{
    this->trailingSpace = false;
}

void WhisperReplyLayoutElement::paint(QPainter &painter,
                                      const MessageColors & /*messageColors*/)
{
    const QRectF rect(this->getRect());
    const QRectF button(rect.right() - this->buttonWidth_, rect.top() + 1,
                        this->buttonWidth_, rect.height() - 2);
    QColor accent(168, 132, 242);
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    auto edge = accent;
    edge.setAlpha(110);
    painter.setPen(QPen(edge, 1));
    auto fill = accent;
    fill.setAlpha(22);
    painter.setBrush(fill);
    painter.drawRoundedRect(button.adjusted(0.5, 0.5, -0.5, -0.5),
                            5 * this->scale_, 5 * this->scale_);
    painter.setPen(accent.lighter(115));
    painter.setFont(getApp()->getFonts()->getFont(FontStyle::ChatMediumSmall,
                                                  this->scale_));
    painter.drawText(button, Qt::AlignCenter, this->text_);
    painter.restore();
}

PaintedAnimation WhisperReplyLayoutElement::paintAnimated(QPainter & /*painter*/,
                                                 qreal /*yOffset*/)
{
    return {};
}

int WhisperReplyLayoutElement::getMouseOverIndex(QPointF /*abs*/) const
{
    return 0;
}

qreal WhisperReplyLayoutElement::getXFromIndex(size_t index)
{
    return index == 0 ? this->getRect().left() : this->getRect().right();
}

void WhisperReplyLayoutElement::addCopyTextToString(QString & /*str*/,
                                                    uint32_t /*from*/,
                                                    uint32_t /*to*/) const
{
    // a button, not part of the message's text
}

size_t WhisperReplyLayoutElement::getSelectionIndexCount() const
{
    return 1;
}

ImagePreviewLayoutElement::ImagePreviewLayoutElement(MessageElement &creator,
                                                     ImagePtr image,
                                                     QSizeF size, float scale)
    : MessageLayoutElement(creator, size)
    , image_(std::move(image))
    , scale_(scale)
{
    this->trailingSpace = false;
}

void ImagePreviewLayoutElement::paint(QPainter &painter,
                                      const MessageColors &messageColors)
{
    const auto pixmap = this->image_->pixmapOrLoad();
    if (!pixmap || pixmap->isNull())
    {
        return;
    }
    const auto s = this->scale_;
    const auto frame = QRectF(this->getRect()).adjusted(0, 4 * s, 0, -s);
    const auto picture = frame.adjusted(3 * s, 3 * s, -3 * s, -3 * s);
    if (picture.isEmpty())
    {
        return;
    }
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    QColor surface = messageColors.regularText;
    surface.setAlpha(18);
    QColor edge = messageColors.linkText;
    edge.setAlpha(64);
    painter.setPen(QPen(edge, s));
    painter.setBrush(surface);
    painter.drawRoundedRect(frame.adjusted(s / 2, s / 2, -s / 2, -s / 2),
                            10 * s, 10 * s);

    // Filling an antialiased path with the image also smooths its fractional
    // corners on high-DPI displays. A raster clip alone gives jagged edges.
    // Area-filter large screenshots at the physical output resolution. A
    // bilinear brush alone skips fine strokes and text during minification.
    const auto physical = (picture.size() * painter.device()->devicePixelRatioF()).toSize();
    auto texture = *pixmap;
    if (!physical.isEmpty() && texture.width() > physical.width())
    {
        texture = texture.scaled(physical, Qt::IgnoreAspectRatio,
                                 Qt::SmoothTransformation);
    }
    const auto textureSize = texture.deviceIndependentSize();
    QTransform map;
    map.translate(picture.left(), picture.top());
    map.scale(picture.width() / textureSize.width(),
              picture.height() / textureSize.height());
    QBrush imageBrush(texture);
    imageBrush.setTransform(map);
    painter.setPen(Qt::NoPen);
    painter.setBrush(imageBrush);
    painter.drawRoundedRect(picture, 7 * s, 7 * s);
    painter.restore();
}

PaintedAnimation ImagePreviewLayoutElement::paintAnimated(QPainter & /*painter*/,
                                                 qreal /*yOffset*/)
{
    return {};
}

int ImagePreviewLayoutElement::getMouseOverIndex(QPointF abs) const
{
    return abs.x() >= this->getRect().center().x() ? 1 : 0;
}

qreal ImagePreviewLayoutElement::getXFromIndex(size_t index)
{
    return index == 0 ? this->getRect().left() : this->getRect().right();
}

void ImagePreviewLayoutElement::addCopyTextToString(QString & /*str*/,
                                                    uint32_t /*from*/,
                                                    uint32_t /*to*/) const
{
    // the link itself is already part of the message text
}

size_t ImagePreviewLayoutElement::getSelectionIndexCount() const
{
    return 1;
}

ReplyCurveLayoutElement::ReplyCurveLayoutElement(MessageElement &creator,
                                                 qreal width, float thickness,
                                                 float radius,
                                                 float neededMargin)
    : MessageLayoutElement(creator, QSizeF(width, 0))
    , pen_(QColor("#888"), thickness, Qt::SolidLine, Qt::RoundCap)
    , radius_(radius)
    , neededMargin_(neededMargin)
{
}

void ReplyCurveLayoutElement::paint(QPainter &painter,
                                    const MessageColors & /*messageColors*/)
{
    QRectF paintRect(this->getRect());
    QPainterPath path;

    QRectF curveRect = paintRect.marginsRemoved(QMarginsF(
        this->neededMargin_, this->neededMargin_, 0, this->neededMargin_));

    // Make sure that our curveRect can always fit the radius curve
    if (curveRect.height() < this->radius_)
    {
        curveRect.setTop(curveRect.top() -
                         (this->radius_ - curveRect.height()));
    }

    QPointF bStartPoint(curveRect.left(), curveRect.top() + this->radius_);
    QPointF bEndPoint(curveRect.left() + this->radius_, curveRect.top());
    QPointF bControlPoint(curveRect.topLeft());

    // Draw line from bottom left to curve
    path.moveTo(curveRect.bottomLeft());
    path.lineTo(bStartPoint);

    // Draw curve path
    path.quadTo(bControlPoint, bEndPoint);

    // Draw line from curve to top right
    path.lineTo(curveRect.topRight());

    // Render curve
    painter.setPen(this->pen_);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.drawPath(path);
}

PaintedAnimation ReplyCurveLayoutElement::paintAnimated(QPainter & /*painter*/,
                                               qreal /*yOffset*/)
{
    return {};
}

int ReplyCurveLayoutElement::getMouseOverIndex(QPointF abs) const
{
    if (abs.x() >= this->getRect().center().x())
    {
        return static_cast<int>(this->getSelectionIndexCount());
    }

    return 0;
}

qreal ReplyCurveLayoutElement::getXFromIndex(size_t index)
{
    if (index <= 0)
    {
        return this->getRect().left();
    }

    return this->getRect().right();
}

void ReplyCurveLayoutElement::addCopyTextToString(QString &str, uint32_t from,
                                                  uint32_t to) const
{
}

size_t ReplyCurveLayoutElement::getSelectionIndexCount() const
{
    return 1;
}

}  // namespace chatterino
