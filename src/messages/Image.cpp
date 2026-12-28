// SPDX-FileCopyrightText: 2017 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "messages/Image.hpp"
#include "messages/layouts/PendingLayoutImages.hpp"

#include "Application.hpp"
#include "common/Common.hpp"
#include "common/network/NetworkProxy.hpp"
#include "common/network/NetworkRequest.hpp"
#include "providers/twitch/NoctisBadgeCatalog.hpp"
#include "common/network/PublicContentPath.hpp"
#include "common/network/NetworkResult.hpp"
#include "common/network/RetryAfterDelay.hpp"
#include "common/network/SeventvRelayMedia.hpp"
#include "common/network/DirectFirstPolicy.hpp"
#include "common/QLogging.hpp"
#include "controllers/emotes/EmoteController.hpp"
#include "debug/AssertInGuiThread.hpp"
#include "debug/Benchmark.hpp"
#include "singletons/helper/GifTimer.hpp"
#include "singletons/WindowManager.hpp"
#include "util/DebugCount.hpp"
#include "util/Helpers.hpp"
#include "util/PostToThread.hpp"

#include <boost/functional/hash.hpp>
#include <pajlada/signals/scoped-connection.hpp>
#include <QBuffer>
#include <QDateTime>
#include <QFile>
#include <QImageReader>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <atomic>
#include <numeric>
#include <utility>

const auto IMAGE_POOL_CLEANUP_INTERVAL = std::chrono::minutes(1);

const auto IMAGE_POOL_IMAGE_LIFETIME = std::chrono::minutes(10);

namespace {

using namespace chatterino;

bool isTransientImageError(const NetworkResult &result)
{
    // HTTP errors describe the resource or server response, not a lost route.
    if (result.status().value_or(0) >= 400)
    {
        return false;
    }

    switch (result.error())
    {
        case QNetworkReply::ConnectionRefusedError:
        case QNetworkReply::RemoteHostClosedError:
        case QNetworkReply::HostNotFoundError:
        case QNetworkReply::TimeoutError:
        case QNetworkReply::TemporaryNetworkFailureError:
        case QNetworkReply::NetworkSessionFailedError:
        case QNetworkReply::UnknownNetworkError:
        case QNetworkReply::ProxyConnectionRefusedError:
        case QNetworkReply::ProxyConnectionClosedError:
        case QNetworkReply::ProxyNotFoundError:
        case QNetworkReply::ProxyTimeoutError:
        case QNetworkReply::UnknownProxyError:
            return true;
        default:
            return false;
    }
}

void queueImageLayout()
{
    static bool queued = false;
    if (queued || isAppAboutToQuit()) return;
    queued = true;
    QTimer::singleShot(16, Qt::PreciseTimer, qApp, [] {
        queued = false;
        PendingLayoutImages::advance();
        if (auto *app = tryGetApp())
        {
            app->getWindows()->layoutChannelViews();
        }
    });
}

std::pair<QSize, bool> limitedAutoScaleSize(
    QSize original, std::optional<uint16_t> optAutoScale)
{
    if (!optAutoScale)
    {
        return {original, false};
    }
    // 2x ought to be enough for everyone.
    int maxAutoScale = *optAutoScale * 2;
    int maxDim = std::max({original.width(), original.height(), 1});
    if (maxDim <= maxAutoScale)
    {
        return {original, false};
    }
    return {
        original.scaled({maxAutoScale, maxAutoScale},
                        Qt::KeepAspectRatioByExpanding),
        true,
    };
}

}  // namespace

namespace chatterino::detail {

struct Frames::Storage {
    Storage() = default;
    virtual ~Storage() = default;
    Storage(const Storage &) = delete;
    Storage &operator=(const Storage &) = delete;
    Storage(Storage &&) = delete;
    Storage &operator=(Storage &&) = delete;

    virtual int64_t memoryUsage() const = 0;
    virtual bool empty() const = 0;
    virtual bool animated() const = 0;
    virtual unsigned ticksUntilFrameChange() const = 0;
    virtual void start(GIFTimer *timer) = 0;
    virtual std::optional<QPixmap> current() const = 0;
    virtual std::optional<QSize> frameSize() const = 0;
};

/// Stores all decoded frames in memory.
struct Frames::CachedFrames : Storage {
    CachedFrames() = default;
    explicit CachedFrames(QList<Frame> frames)
        : items(std::move(frames))
    {
    }
    ~CachedFrames() override = default;
    CachedFrames(const CachedFrames &) = delete;
    CachedFrames &operator=(const CachedFrames &) = delete;
    CachedFrames(CachedFrames &&) = delete;
    CachedFrames &operator=(CachedFrames &&) = delete;

    int64_t memoryUsage() const override
    {
        int64_t usage = 0;
        for (const auto &frame : this->items)
        {
            auto sz = frame.image.size();
            auto area = sz.width() * sz.height();
            auto memory = area * frame.image.depth() / 8;
            usage += memory;
        }
        return usage;
    }

    bool empty() const override
    {
        return this->items.empty();
    }

    bool animated() const override
    {
        return this->items.size() > 1;
    }

    unsigned ticksUntilFrameChange() const override
    {
        if (!this->animated())
        {
            return 1;
        }
        this->sync();
        // Advance only after exceeding the duration, not on equality.
        const auto remaining =
            this->items.at(this->index).duration - this->durationOffset;
        return 1U + static_cast<unsigned>(std::max(0, remaining)) /
                        static_cast<unsigned>(GIF_FRAME_LENGTH);
    }

    void start(GIFTimer *timer) override
    {
        if (!this->animated())
        {
            return;
        }

        this->clock = timer->clock();
        this->lastPosition = *this->clock;
        this->period =
            std::accumulate(this->items.cbegin(), this->items.cend(),
                            quint64{0}, [](quint64 total, const Frame &frame) {
                                return total + std::max(1, frame.duration);
                            });
        this->setOffset(
            std::min<quint64>(timer->position() % this->period, 60000));
    }

    // Advance on demand. A decoded image outside the viewport no longer
    // wakes up on every pulse, and repeated draws share the same position.
    void sync() const
    {
        if (!this->clock || *this->clock == this->lastPosition)
        {
            return;
        }
        const auto elapsed = *this->clock - this->lastPosition;
        this->lastPosition = *this->clock;
        this->setOffset(elapsed + this->durationOffset);
    }

    void setOffset(quint64 offset) const
    {
        // Skip whole loops in constant time. The exact end of a loop still
        // belongs to the last frame, just like the other frame boundaries.
        if (offset > this->period)
        {
            offset = 1 + (offset - 1) % this->period;
        }
        for (;;)
        {
            const auto duration = static_cast<quint64>(
                std::max(1, this->items.at(this->index).duration));
            if (offset <= duration)
            {
                this->durationOffset = static_cast<int>(offset);
                return;
            }
            offset -= duration;
            this->index = (this->index + 1) % this->items.size();
        }
    }

    std::optional<QPixmap> current() const override
    {
        if (this->empty())
        {
            return std::nullopt;
        }
        this->sync();
        return this->items[this->index].image;
    }

    std::optional<QSize> frameSize() const override
    {
        if (this->empty())
        {
            return std::nullopt;
        }
        return this->items.front().image.size();
    }

    QList<Frame> items;
    std::shared_ptr<const quint64> clock;
    quint64 period = 0;
    mutable quint64 lastPosition = 0;
    mutable QList<Frame>::size_type index = 0;
    mutable int durationOffset = 0;
};

Frames::Frames()
    : storage_(std::make_unique<CachedFrames>())
{
    DebugCount::increase(DebugObject::Image);
}

Frames::Frames(QList<Frame> &&frames)
    : storage_(std::make_unique<CachedFrames>(std::move(frames)))
{
    assertInGuiThread();
    auto *app = tryGetApp();
    if (app == nullptr)
    {
        qCDebug(chatterinoImage)
            << "Frames constructor called while app is shutting down";
        return;
    }

    DebugCount::increase(DebugObject::Image);
    if (!this->empty())
    {
        DebugCount::increase(DebugObject::LoadedImage);
    }

    if (this->animated())
    {
        DebugCount::increase(DebugObject::AnimatedImage);

        this->storage_->start(app->getEmotes()->getGIFTimer());
    }

    DebugCount::increase(DebugObject::BytesImageCurrent, this->memoryUsage());
    DebugCount::increase(DebugObject::BytesImageLoaded, this->memoryUsage());
}

Frames::~Frames()
{
    assertInGuiThread();
    DebugCount::decrease(DebugObject::Image);
    if (!this->empty())
    {
        DebugCount::decrease(DebugObject::LoadedImage);
    }

    if (this->animated())
    {
        DebugCount::decrease(DebugObject::AnimatedImage);
    }
    DebugCount::decrease(DebugObject::BytesImageCurrent, this->memoryUsage());
    DebugCount::increase(DebugObject::BytesImageUnloaded, this->memoryUsage());
}

int64_t Frames::memoryUsage() const
{
    return this->storage_->memoryUsage();
}

void Frames::clear()
{
    assertInGuiThread();
    if (this->animated())
        DebugCount::decrease(DebugObject::AnimatedImage);
    if (!this->empty())
    {
        DebugCount::decrease(DebugObject::LoadedImage);
    }
    DebugCount::decrease(DebugObject::BytesImageCurrent, this->memoryUsage());
    DebugCount::increase(DebugObject::BytesImageUnloaded, this->memoryUsage());

    this->storage_ = std::make_unique<CachedFrames>();
}

bool Frames::empty() const
{
    return this->storage_->empty();
}

unsigned Frames::ticksUntilFrameChange() const
{
    return this->storage_->ticksUntilFrameChange();
}

bool Frames::animated() const
{
    return this->storage_->animated();
}

std::optional<QPixmap> Frames::current() const
{
    return this->storage_->current();
}

std::optional<QSize> Frames::frameSize() const
{
    return this->storage_->frameSize();
}

QList<Frame> readFrames(QImageReader &reader, const Url &url,
                        std::optional<QSize> rescale)
{
    QList<Frame> frames;
    frames.reserve(reader.imageCount());

    for (int index = 0; index < reader.imageCount(); ++index)
    {
        auto pixmap = QPixmap::fromImageReader(&reader);
        if (!pixmap.isNull())
        {
            int duration = reader.nextImageDelay();
            if (duration <= 10)
            {
                duration = 100;
            }
            duration = std::max(20, duration);

            if (rescale)
            {
                assert(!isGuiThread());
                // We're not on the main thread - put some effort into scaling.
                pixmap = pixmap.scaled(*rescale, Qt::IgnoreAspectRatio,
                                       Qt::SmoothTransformation);
            }

            frames.append(Frame{
                .image = std::move(pixmap),
                .duration = duration,
            });
        }
    }

    if (frames.empty())
    {
        qCDebug(chatterinoImage) << "Error while reading image" << url.string
                                 << ": '" << reader.errorString() << "'";
    }

    return frames;
}

void assignFrames(std::weak_ptr<Image> weak, QList<Frame> parsed)
{
    auto cb = [parsed = std::move(parsed), weak = std::move(weak)]() mutable {
        auto shared = weak.lock();
        if (!shared)
        {
            return;
        }
        shared->loadRetry_.finished();
        shared->shouldLoad_ = false;
        shared->empty_ = parsed.empty();
        shared->frames_ = std::make_unique<detail::Frames>(std::move(parsed));
        if (shared->autoScale_)
        {
            // FIXME: We should actually scale the pixmaps. However, we'd also
            //        need to cache that.
            auto frameSize = shared->frames_->frameSize();
            if (frameSize)
            {
                shared->scale_ =
                    static_cast<qreal>(*shared->autoScale_) /
                    std::max(std::min(frameSize->width(), frameSize->height()),
                             1);
            }
        }

        if (!shared->fullOriginal_)
            queueImageLayout();
    };

    postToGuiThread(cb);
}

}  // namespace chatterino::detail

namespace chatterino {

Image::~Image()
{
    // Static images can outlive QApplication even when the client shutdown
    // sequence was never entered (for example, in a standalone tool).
    if (!QCoreApplication::instance())
    {
        std::ignore = this->frames_.release();
        return;
    }
#ifndef DISABLE_IMAGE_EXPIRATION_POOL
    ImageExpirationPool::instance().removeImagePtr(this);
#endif

    if (this->empty_ && !this->frames_)
    {
        return;
    }

    if (isAppAboutToQuit())
    {
        if (this->frames_)
        {
            std::ignore = this->frames_.release();
        }
        return;
    }

    if (!isGuiThread())
    {
        postToThread([frames = this->frames_.release()]() {
            delete frames;
        });
    }
}

ImagePtr Image::fromUrl(const Url &url, qreal scale, QSize expectedSize)
{
    struct CacheKey {
        Url url;
        qreal scale;
        QSize expectedSize;
        bool useExpectedSizeForRead;

        bool operator==(const CacheKey &other) const
        {
            return this->url == other.url && this->scale == other.scale &&
                   this->expectedSize == other.expectedSize &&
                   this->useExpectedSizeForRead == other.useExpectedSizeForRead;
        }
    };

    struct CacheKeyHash {
        size_t operator()(const CacheKey &key) const
        {
            size_t seed = qHash(key.url.string);
            boost::hash_combine(seed, key.scale);
            boost::hash_combine(seed, key.expectedSize.width());
            boost::hash_combine(seed, key.expectedSize.height());
            boost::hash_combine(seed, key.useExpectedSizeForRead);
            return seed;
        }
    };

    struct Registry {
        std::unordered_map<CacheKey, std::weak_ptr<Image>, CacheKeyHash> entries;
        std::mutex mutex;
    };
    // Late-shutdown image destructors can outlive ordinary function statics.
    static auto *registry = new Registry;

    const CacheKey key{
        .url = url,
        .scale = scale,
        .expectedSize =
            expectedSize.isValid() ? expectedSize : (QSize(16, 16) * scale),
        .useExpectedSizeForRead = expectedSize.isValid(),
    };

    {
        std::lock_guard lock(registry->mutex);
        auto it = registry->entries.find(key);
        if (it != registry->entries.end())
            if (auto image = it->second.lock()) return image;
    }
    auto candidate = ImagePtr(new Image(url, scale, expectedSize), [scale](Image *image) {
        {
            const CacheKey dead{image->url_, scale, image->expectedSize_,
                                image->useExpectedSizeForRead_};
            std::lock_guard lock(registry->mutex);
            auto it = registry->entries.find(dead);
            if (it != registry->entries.end() && it->second.expired())
                registry->entries.erase(it);
        }
        delete image;
    });
    std::lock_guard lock(registry->mutex);
    auto &entry = registry->entries[key];
    if (auto image = entry.lock()) return image;
    entry = candidate;
    return candidate;
}

ImagePtr Image::fromAutoscaledUrl(const Url &url, uint16_t autoScale)
{
    auto shared = Image::fromUrl(url, 1.0, {autoScale, autoScale});
    shared->autoScale_ = autoScale;

    return shared;
}

ImagePtr Image::fromLinkThumbnail(const Url &url)
{
    assertInGuiThread();
    auto image = Image::fromUrl(url);
    image->retryThumbnailGatewayErrors_ = true;
    return image;
}

ImagePtr Image::fromLinkOriginal(const Url &url)
{
    assertInGuiThread();
    // A separate viewer-only image: never change the chat thumbnail cache.
    auto image = ImagePtr(new Image(url, 1.0, {}));
    image->fullOriginal_ = true;
    return image;
}

ImagePtr Image::fromPixmap(const QPixmap &pixmap, qreal scale)
{
    auto image = ImagePtr(new Image(scale));
    image->setPixmap(pixmap);
    return image;
}

ImagePtr Image::fromResourcePixmap(const QPixmap &pixmap, qreal scale)
{
    using key_t = std::pair<const QPixmap *, qreal>;
    static std::unordered_map<key_t, std::weak_ptr<Image>, boost::hash<key_t>>
        cache;
    static std::mutex mutex;

    std::lock_guard<std::mutex> lock(mutex);

    auto it = cache.find({&pixmap, scale});
    if (it != cache.end())
    {
        auto shared = it->second.lock();
        if (shared)
        {
            return shared;
        }

        cache.erase(it);
    }

    auto newImage = Image::fromPixmap(pixmap, scale);

    cache.insert({{&pixmap, scale}, std::weak_ptr<Image>(newImage)});

    return newImage;
}

ImagePtr Image::getEmpty()
{
    static auto empty = ImagePtr(new Image);
    return empty;
}

ImagePtr getEmptyImagePtr()
{
    return Image::getEmpty();
}

Image::Image()
    : empty_(true)
    , frames_(std::make_unique<detail::Frames>())
{
}

Image::Image(const Url &url, qreal scale, QSize expectedSize)
    : url_(url)
    , scale_(scale)
    , expectedSize_(expectedSize.isValid() ? expectedSize
                                           : (QSize(16, 16) * scale))
    , useExpectedSizeForRead_(expectedSize.isValid())
    , shouldLoad_(true)
    , frames_(std::make_unique<detail::Frames>())
{
}

Image::Image(qreal scale)
    : scale_(scale)
    , frames_(std::make_unique<detail::Frames>())
{
}

void Image::setPixmap(const QPixmap &pixmap)
{
    auto setFrames = [shared = this->shared_from_this(), pixmap]() {
        shared->frames_ = std::make_unique<detail::Frames>(
            QList<detail::Frame>{detail::Frame{pixmap, 1}});
    };

    if (isGuiThread())
    {
        setFrames();
    }
    else
    {
        postToThread(setFrames);
    }
}

const Url &Image::url() const
{
    return this->url_;
}

bool Image::loaded() const
{
    assertInGuiThread();

    return this->frames_->current().has_value();
}

std::optional<QPixmap> Image::pixmapOrLoad() const
{
    assertInGuiThread();

    this->load();

    auto frame = this->frames_->current();
    if (!frame)
    {
        PendingLayoutImages::watch(*this);
    }
    return frame;
}

void Image::load() const
{
    assertInGuiThread();

    this->lastUsed_ = std::chrono::steady_clock::now();
    const_cast<Image *>(this)->loadIfNeeded();
}

void Image::loadIfNeeded()
{
    assertInGuiThread();

    if (this->empty_ || (!this->shouldLoad_ && !this->loadRetry_.pending()))
    {
        return;
    }

    const bool retry = this->loadRetry_.pending();
    if (!this->url_.string.startsWith(u":/"))
    {
        if (this->shouldLoad_)
        {
            this->loadRetry_.request();
        }
        if (!this->loadRetry_.tryStart(httpNetworkGeneration(),
                                      std::chrono::steady_clock::now()))
        {
            this->scheduleRetry();
            return;
        }
    }

    this->shouldLoad_ = false;
    // A previous 200 may have been cached before the decoder rejected it.
    this->actuallyLoad(retry && !noctis::seventvMediaRelayPath(QUrl(this->url_.string)).isEmpty());
#ifndef DISABLE_IMAGE_EXPIRATION_POOL
    ImageExpirationPool::instance().addImagePtr(this->shared_from_this());
#endif
}

qreal Image::scale() const
{
    return this->scale_;
}

bool Image::isEmpty() const
{
    return this->empty_;
}

unsigned Image::ticksUntilFrameChange() const
{
    assertInGuiThread();
    return this->frames_->ticksUntilFrameChange();
}

bool Image::animated() const
{
    assertInGuiThread();

    return this->frames_->animated();
}

void Image::setFrameCacheLifetime(std::chrono::milliseconds lifetime)
{
    this->frameCacheLifetimeMs_.store(std::max<int64_t>(0, lifetime.count()),
                                      std::memory_order_relaxed);
}

int Image::width() const
{
    assertInGuiThread();

    if (!this->frames_)
    {
        return 0;
    }

    if (auto size = this->frames_->frameSize())
    {
        return static_cast<int>(size->width() * this->scale_);
    }

    PendingLayoutImages::watch(*this, this->expectedSize_.toSizeF() * this->scale_);
    return static_cast<int>(this->expectedSize_.width() * this->scale_);
}

int Image::height() const
{
    assertInGuiThread();

    if (!this->frames_)
    {
        return 0;
    }

    if (auto size = this->frames_->frameSize())
    {
        return static_cast<int>(size->height() * this->scale_);
    }

    PendingLayoutImages::watch(*this, this->expectedSize_.toSizeF() * this->scale_);
    return static_cast<int>(this->expectedSize_.height() * this->scale_);
}

QSizeF Image::size() const
{
    assertInGuiThread();

    if (!this->frames_)
    {
        return {0, 0};
    }

    if (auto size = this->frames_->frameSize())
    {
        return size->toSizeF() * this->scale_;
    }

    const auto expected = this->expectedSize_.toSizeF() * this->scale_;
    PendingLayoutImages::watch(*this, expected);
    return expected;
}

void Image::actuallyLoad(bool refreshCache)
{
    assertInGuiThread();

    auto weak = weakOf(this);
    auto onFailure = [weak](bool retryable, std::chrono::milliseconds delay = {}) {
        runInGuiThread([weak, retryable, delay] {
            if (auto shared = weak.lock())
            {
                shared->failLoad(retryable, delay);
            }
        });
    };
    auto onSuccess = [weak, onFailure](const NetworkResult &result) {
        auto shared = weak.lock();
        if (!shared)
        {
            return;
        }

        assert(!isAppAboutToQuit());

        const auto decodeFailed = [&] {
            if (result.cachedFile().isEmpty())
            {
                onFailure(noctis::retrySevenTVDecode(QUrl(shared->url().string),
                                                     result.status().value_or(0)));
                return;
            }
            QFile::remove(result.cachedFile());
            runInGuiThread([weak] {
                if (auto image = weak.lock())
                {
                    image->actuallyLoad(true);
                }
            });
        };

        QBuffer buffer;
        buffer.setData(result.getData());
        QImageReader reader(&buffer);

        if (!reader.canRead())
        {
            qCDebug(chatterinoImage)
                << "Error: image cant be read " << shared->url().string;
            decodeFailed();
            return;
        }

        const auto size = reader.size();
        if (size.isEmpty())
        {
            decodeFailed();
            return;
        }

        if (reader.imageCount() <= 0)
        {
            qCDebug(chatterinoImage)
                << "Error: image has less than 1 frame " << shared->url().string
                << ": " << reader.errorString();
            decodeFailed();
            return;
        }

        // Autoscaled images only use expectedSize_ as a layout placeholder.
        // Decoding at that size throws away the source pixels (JilChat badges
        // are 128px and would become an 18px bitmap).
        if (shared->useExpectedSizeForRead_ && !shared->autoScale_)
        {
            reader.setScaledSize(shared->expectedSize_);
        }

        auto [limitedSize, needsLimit] =
            limitedAutoScaleSize(size, shared->autoScale_);

        // use "double" to prevent int overflows
        if (double(limitedSize.width()) * double(limitedSize.height()) *
                double(reader.imageCount()) * 4.0 >
            double(shared->fullOriginal_ ? 64 * 1024 * 1024 : Image::maxBytesRam))
        {
            qCDebug(chatterinoImage) << "image too large in RAM";

            onFailure(false);
            return;
        }

        const int expectedFrames = reader.imageCount();
        auto parsed = detail::readFrames(
            reader, shared->url(),
            makeConditionedOptional(needsLimit, limitedSize));

        if (parsed.isEmpty() || (parsed.size() != expectedFrames &&
            (!result.cachedFile().isEmpty() || noctis::retrySevenTVDecode(
                QUrl(shared->url().string), result.status().value_or(0)))))
        {
            decodeFailed();
            return;
        }
        assignFrames(shared, std::move(parsed));
    };
    auto onError = [onFailure](const auto &result) {
        const int status = result.status().value_or(0);
        const bool temporary = status == 408 || status == 429 || status == 500 ||
                               status == 502 || status == 503 || status == 504;
        onFailure(temporary || isTransientImageError(result) ||
                      noctis::interruptedDownload(status, result.error()),
                  temporary ? noctis::retryAfterDelay(result.retryAfter()) : std::chrono::milliseconds{});
        return true;
    };

    if (this->url_.string.startsWith(u"noctisbadge:"))
    {
        personal_badges::load(this->url_.string, [onSuccess, onFailure](QByteArray data) {
            if (data.isEmpty())
            {
                onFailure(true);
                return;
            }
            QThreadPool::globalInstance()->start([onSuccess, data = std::move(data)]() mutable {
                if (!isAppAboutToQuit())
                    onSuccess(NetworkResult{NetworkResult::NetworkError::NoError,
                                            200, std::move(data)});
            });
        });
        return;
    }
    if (this->url_.string.startsWith(u":/"))
    {
        QThreadPool::globalInstance()->start([onSuccess = std::move(onSuccess),
                                              onError = std::move(onError),
                                              url = this->url_.string] {
            QByteArray data;
            {
                QFile file(url);
                if (!file.open(QFile::ReadOnly))
                {
                    onError(NetworkResult{
                        NetworkResult::NetworkError::ContentNotFoundError,
                        404,
                        {},
                    });
                    return;
                }
                data = file.readAll();
            }
            onSuccess(NetworkResult{
                NetworkResult::NetworkError::NoError,
                200,
                std::move(data),
            });
        });
    }
    else
    {
        auto request = NetworkRequest(this->url().string);
        if (this->fullOriginal_)
            request = std::move(request).followRedirects(false);
        else
            request = std::move(request).cache(refreshCache);
        std::move(request)
            .attribute(noctis::PublicContentAttribute,this->fullOriginal_ ? int(noctis::PublicContentKind::Original) : this->retryThumbnailGatewayErrors_ ? int(noctis::PublicContentKind::Thumbnail) : 0)
            .concurrent()
            .timeout(15000)
            .onSuccess(std::move(onSuccess))
            .onError(std::move(onError))
            .execute();
    }
}

void Image::failLoad(bool retryable, std::chrono::milliseconds delay)
{
    assertInGuiThread();

    this->shouldLoad_ = false;
    if (retryable && !this->url_.string.startsWith(u":/"))
    {
        // Keep the image selectable by ImageSet so renewed demand can recover it.
        this->loadRetry_.failed(std::chrono::steady_clock::now(), delay);
        this->scheduleRetry();
        return;
    }

    this->loadRetry_.finished();
    this->empty_ = true;
    if (!this->fullOriginal_)
        queueImageLayout();
}

void Image::scheduleRetry()
{
    assertInGuiThread();

    const auto now = std::chrono::steady_clock::now();
    if (this->retryScheduled_ || !this->loadRetry_.canSchedule() ||
        this->loadRetry_.delay(now) > detail::ImageLoadRetry::demandLifetime ||
        !detail::ImageLoadRetry::recentlyNeeded(now, this->lastUsed_))
    {
        return;
    }

    this->retryScheduled_ = true;
    QTimer::singleShot(
        this->loadRetry_.delay(now), qApp, [weak = weakOf(this)] {
            auto shared = weak.lock();
            if (!shared)
            {
                return;
            }
            shared->retryScheduled_ = false;
            if (detail::ImageLoadRetry::recentlyNeeded(
                    std::chrono::steady_clock::now(), shared->lastUsed_))
            {
                shared->loadIfNeeded();
            }
        });
}

void Image::expireFrames()
{
    assertInGuiThread();
    this->frames_->clear();
    this->shouldLoad_ = true;
}

#ifndef DISABLE_IMAGE_EXPIRATION_POOL

ImageExpirationPool::ImageExpirationPool()
    : freeTimer_(new QTimer)
{
    QObject::connect(this->freeTimer_, &QTimer::timeout, [this] {
        if (isGuiThread())
        {
            this->freeOld();
        }
        else
        {
            postToThread([this] {
                this->freeOld();
            });
        }
    });

    this->freeTimer_->start(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            IMAGE_POOL_CLEANUP_INTERVAL));
}

ImageExpirationPool &ImageExpirationPool::instance()
{
    static auto *instance = new ImageExpirationPool;
    return *instance;
}

void ImageExpirationPool::addImagePtr(ImagePtr imgPtr)
{
    std::lock_guard<std::mutex> lock(this->mutex_);
    this->allImages_.emplace(imgPtr.get(), std::weak_ptr<Image>(imgPtr));
}

void ImageExpirationPool::removeImagePtr(Image *rawPtr)
{
    std::lock_guard<std::mutex> lock(this->mutex_);
    this->allImages_.erase(rawPtr);
}

std::vector<ImagePtr> ImageExpirationPool::snapshot()
{
    std::vector<ImagePtr> result;
    std::lock_guard lock(this->mutex_);
    result.reserve(this->allImages_.size());
    for (auto it = this->allImages_.begin(); it != this->allImages_.end();)
    {
        if (auto image = it->second.lock())
        {
            result.push_back(std::move(image));
            ++it;
        }
        else it = this->allImages_.erase(it);
    }
    return result;
}

void ImageExpirationPool::freeAll()
{
    for (const auto &image : this->snapshot())
    {
        image->expireFrames();
        this->removeImagePtr(image.get());
    }
    this->freeOld();
}

void ImageExpirationPool::freeOld()
{
    const auto images = this->snapshot();
    const auto now = std::chrono::steady_clock::now();
    size_t expired = 0;
    size_t eligible = 0;
    for (const auto &image : images)
    {
        if (image->frames_->empty()) continue;
        ++eligible;
        const auto custom = image->frameCacheLifetimeMs_.load(std::memory_order_relaxed);
        const auto lifetime = custom > 0 ? std::chrono::milliseconds(custom) : IMAGE_POOL_IMAGE_LIFETIME;
        if (now - image->lastUsed_ > lifetime)
        {
            image->expireFrames();
            this->removeImagePtr(image.get());
            ++expired;
        }
    }
    DebugCount::set(DebugObject::LastImageGcExpired, expired);
    DebugCount::set(DebugObject::LastImageGcEligible, eligible);
    DebugCount::set(DebugObject::LastImageGcLeft, images.size() - expired);
}

std::vector<ImageExpirationPool::ProviderUsage>
    ImageExpirationPool::getProviderUsageSnapshot()
{
    const auto providerForUrl = [](const QString &url) {
        if (url.isEmpty())
        {
            return QStringLiteral("internal");
        }
        if (url.startsWith(u":/"))
        {
            return QStringLiteral("resources");
        }

        const QUrl parsed(url);
        const auto host = parsed.host().toLower();
        const auto path = parsed.path().toLower();
        if (host.isEmpty())
        {
            return QStringLiteral("unknown");
        }

        if (host.contains(u"chatterinohomies.com") ||
            host == u"itzalex.github.io")
        {
            return QStringLiteral("Homies");
        }
        if (host.contains(u"7tv"))
        {
            if (path.contains(u"/emote/"))
            {
                return QStringLiteral("7TV emotes");
            }
            if (path.contains(u"/paint/"))
            {
                return QStringLiteral("7TV paints");
            }
            if (path.contains(u"/badge/"))
            {
                return QStringLiteral("7TV badges");
            }
            if (path.contains(u"/cosmetic/"))
            {
                return QStringLiteral("7TV cosmetics");
            }
            return QStringLiteral("7TV");
        }
        if (host.contains(u"jtvnw.net") || host.contains(u"ttvnw.net") ||
            host.contains(u"twitch.tv"))
        {
            return QStringLiteral("Twitch");
        }
        if (host.contains(u"betterttv") || host.contains(u"bttv"))
        {
            return QStringLiteral("BTTV");
        }
        if (host.contains(u"frankerfacez") || host.contains(u"ffzap"))
        {
            return QStringLiteral("FFZ");
        }
        if (host.contains(u"chatterino"))
        {
            return QStringLiteral("Chatterino");
        }

        return host;
    };

    std::map<QString, ProviderUsage> providers;

    for (const auto &img : this->snapshot())
    {
        if (img->frames_->empty())
        {
            continue;
        }

        const auto bytes = img->frames_->memoryUsage();
        if (bytes <= 0)
        {
            continue;
        }

        const auto provider = providerForUrl(img->url_.string);
        auto &usage = providers[provider];
        usage.provider = provider;
        usage.bytes += bytes;
        usage.images += 1;
        if (img->frames_->animated())
        {
            usage.animatedImages += 1;
        }

    }

    std::vector<ProviderUsage> result;
    result.reserve(providers.size());
    for (auto &[_, usage] : providers)
    {
        result.push_back(std::move(usage));
    }

    std::ranges::sort(result, [](const auto &a, const auto &b) {
        return a.bytes > b.bytes;
    });

    return result;
}

#endif

}  // namespace chatterino
