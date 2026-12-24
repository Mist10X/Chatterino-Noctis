#pragma once

#include <QHash>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>
#include <cstdint>
#include <chrono>
#include <algorithm>

namespace chatterino::noctis {

// Set only by the known read-only 7TV paint query call site.
constexpr auto DirectReadAttribute = static_cast<QNetworkRequest::Attribute>(QNetworkRequest::User + 49);
// Non-replayable presence update: a failed connection before sending may
// use the fallback, but an uncertain POST is never submitted twice.
constexpr auto DirectWriteAttribute = static_cast<QNetworkRequest::Attribute>(QNetworkRequest::User + 50);

// Failure of a route is not failure of an account or resource. Never replay
// an HTTP denial, a missing resource or upstream rate limiting via a relay.
inline bool directTransportUnavailable(int status, QNetworkReply::NetworkError error)
{
    if (status != 0)
        return false;
    using E = QNetworkReply;
    switch (error)
    {
        case E::ConnectionRefusedError:
        case E::RemoteHostClosedError:
        case E::HostNotFoundError:
        case E::TimeoutError:
        case E::TemporaryNetworkFailureError:
        case E::NetworkSessionFailedError:
        case E::ProxyConnectionRefusedError:
        case E::ProxyConnectionClosedError:
        case E::ProxyNotFoundError:
        case E::ProxyTimeoutError:
            return true;
        default:
            return false;
    }
}

// Only for read-only downloads. A successful status is delivered before
// the body, which can still fail halfway through an HTTP/2 stream.
inline bool interruptedDownload(int status, QNetworkReply::NetworkError error)
{
    using E = QNetworkReply;
    if (status != 200)
        return false;
    return directTransportUnavailable(0, error) ||
           error == E::ProtocolFailure || error == E::UnknownNetworkError ||
           error == E::UnknownContentError;
}

inline bool directBeforeWrite(int status, QNetworkReply::NetworkError error)
{
    // Unknown write outcome, including timeout/connection reset, is final.
    return status == 0 && (error == QNetworkReply::ConnectionRefusedError ||
                          error == QNetworkReply::HostNotFoundError ||
                          error == QNetworkReply::ProxyConnectionRefusedError ||
                          error == QNetworkReply::ProxyNotFoundError);
}

// One clock for each group so background decorations cannot delay history.
// Allow the first two requests immediately and bound the added delay.
class TabReadPacer
{
public:
    using Clock = std::chrono::steady_clock;
    std::chrono::milliseconds reserve(bool history, Clock::time_point now)
    {
        using namespace std::chrono_literals;
        auto &next = history ? this->history_ : this->metadata_;
        const auto step = history ? 250ms : 120ms;
        next = std::clamp(next, now - step, now + 2400ms);
        const auto delay = next > now ? next - now : Clock::duration::zero();
        next += step;
        return std::chrono::duration_cast<std::chrono::milliseconds>(delay);
    }

private:
    Clock::time_point history_{};
    Clock::time_point metadata_{};
};

class DirectRouteCooldown
{
public:
    static QString key(const QUrl &url, bool backgroundChatter = false)
    {
        const auto host = url.host().toLower();
        const auto origin = url.scheme() + u"://" + host + u':' +
                            QString::number(url.port(url.scheme() == u"https" ? 443 : 80));
        // A slow paint query or profile lookup says nothing about a channel set.
        // Keep the number of keys bounded independently of users and emote IDs.
        if (host == u"7tv.io")
        {
            const auto path = url.path();
            if (path == u"/v3/gql") return origin + u"|7tv:paint";
            if (path.startsWith(u"/v3/users/"))
                return origin + (backgroundChatter ? u"|7tv:chatter" : u"|7tv:channel");
            if (path.startsWith(u"/v3/emote-sets/")) return origin + u"|7tv:set";
        }
        if (host == u"cdn.7tv.app" || host == u"cdn.7tv.io")
            return origin + (url.path().startsWith(u"/emote/") ? u"|7tv:emote" : u"|7tv:cosmetic");
        return origin;
    }

    static bool isSevenTVRead(const QString &key)
    {
        return key.contains(u"|7tv:");
    }

    bool shouldTry(const QString &key, qint64 now, uint64_t generation)
    {
        this->resetIfChanged(generation);
        auto it = this->failures_.find(key);
        if (it == this->failures_.end()) return true;
        if (it.value() > now) return false;
        // Only one recovery probe at a time for a known failed origin. All
        // concurrent reads can use the established fallback meanwhile.
        it.value() = now + 10000;
        return true;
    }

    void failed(const QString &key, qint64 now, uint64_t generation)
    {
        if (generation != this->generation_) return;
        const bool sevenTV = isSevenTVRead(key);
        if (sevenTV)
        {
            // Retry the affected read through the relay immediately, but do
            // not switch other reads unless a second connection also failed.
            if (this->failures_.value(key, 0) > now) return;
            if (this->firstFailureUntil_.take(key) <= now)
            {
                if (this->firstFailureUntil_.size() >= 64)
                    this->firstFailureUntil_.erase(this->firstFailureUntil_.begin());
                this->firstFailureUntil_.insert(key, now + 8000);
                return;
            }
        }
        if (this->failures_.size() >= 256 && !this->failures_.contains(key))
            this->failures_.erase(this->failures_.begin());
        this->failures_[key] = now + (sevenTV ? 10000 : 30000);
    }

    void reached(const QString &key, uint64_t generation)
    {
        if (generation != this->generation_) return;
        this->failures_.remove(key);
        this->firstFailureUntil_.remove(key);
    }

private:
    void resetIfChanged(uint64_t generation)
    {
        if (generation == this->generation_) return;
        this->generation_ = generation;
        this->failures_.clear();
        this->firstFailureUntil_.clear();
    }
    uint64_t generation_ = 0;
    QHash<QString, qint64> failures_;
    QHash<QString, qint64> firstFailureUntil_;
};

} // namespace chatterino::noctis
