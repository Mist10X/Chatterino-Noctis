#pragma once

#include <QHash>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>
#include <cstdint>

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

inline bool directBeforeWrite(int status, QNetworkReply::NetworkError error)
{
    // Unknown write outcome, including timeout/connection reset, is final.
    return status == 0 && (error == QNetworkReply::ConnectionRefusedError ||
                          error == QNetworkReply::HostNotFoundError ||
                          error == QNetworkReply::ProxyConnectionRefusedError ||
                          error == QNetworkReply::ProxyNotFoundError);
}

class DirectRouteCooldown
{
public:
    static QString key(const QUrl &url)
    {
        return url.scheme() + u"://" + url.host().toLower() + u':' +
               QString::number(url.port(url.scheme() == u"https" ? 443 : 80));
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
        if (this->failures_.size() >= 256 && !this->failures_.contains(key))
            this->failures_.erase(this->failures_.begin());
        this->failures_[key] = now + 30000;
    }

    void reached(const QString &key, uint64_t generation)
    {
        if (generation == this->generation_) this->failures_.remove(key);
    }

private:
    void resetIfChanged(uint64_t generation)
    {
        if (generation == this->generation_) return;
        this->generation_ = generation;
        this->failures_.clear();
    }
    uint64_t generation_ = 0;
    QHash<QString, qint64> failures_;
};

} // namespace chatterino::noctis
