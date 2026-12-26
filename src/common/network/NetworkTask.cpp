// SPDX-FileCopyrightText: 2024 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "common/network/NetworkTask.hpp"
#include "providers/seventv/SeventvSnapshotStatus.hpp"
#include "common/network/RequestHints.hpp"
#include "common/network/PublicContentPath.hpp"

#ifdef NOCTIS_PUBLIC_RELAY
#    include "common/Mist1XVersion.hpp"
#    include "common/network/DirectFirstPolicy.hpp"
#    include <QDateTime>
#    include "common/network/ProviderRelayPath.hpp"
#    include "common/network/PublicServerAccess.hpp"
#    include "common/network/PublicServerAccessPolicy.hpp"
#    include "common/network/SeventvRelayMedia.hpp"
#    include <QNetworkAccessManager>
#    include <QNetworkProxy>
#    include <QRegularExpression>
#    include <array>
#endif

#include "Application.hpp"
#include "common/network/NetworkManager.hpp"
#include "common/network/NetworkPrivate.hpp"
#include "common/network/NetworkResult.hpp"
#include "common/QLogging.hpp"
#include "singletons/Paths.hpp"
#include "util/AbandonObject.hpp"
#include "util/DebugCount.hpp"

#include <QSaveFile>
#include <QIODevice>
#include <QNetworkReply>
#include <QtConcurrent>
#include <algorithm>
#include <cstring>

#ifndef signals
#    define signals public
#endif
#include <private/qnetworkreplyhttpimpl_p.h>
#undef signals

namespace {

// QNAM may need to rewind uploads after a connection failure. Never give it
// rewindable data for a chat POST: the first request may already be delivered.
class SingleUseUpload : public QIODevice
{
public:
    SingleUseUpload(QByteArray bytes, QObject *parent)
        : QIODevice(parent)
        , bytes_(std::move(bytes))
    {
        this->open(QIODevice::ReadOnly | QIODevice::Unbuffered);
    }
    bool isSequential() const override { return true; }
    bool reset() override { return false; }
    qint64 bytesAvailable() const override
    {
        return this->bytes_.size() - this->offset_ + QIODevice::bytesAvailable();
    }
    bool atEnd() const override { return this->offset_ == this->bytes_.size(); }

protected:
    qint64 readData(char *data, qint64 maximum) override
    {
        const auto count = std::min(maximum, qint64(this->bytes_.size()) - this->offset_);
        if (count <= 0)
        {
            return -1;
        }
        std::memcpy(data, this->bytes_.constData() + this->offset_, size_t(count));
        this->offset_ += count;
        return count;
    }
    qint64 writeData(const char *, qint64) override { return -1; }

private:
    QByteArray bytes_;
    qint64 offset_ = 0;
};

void forceCustomOperation(QNetworkReply *reply)
{
    auto *d = static_cast<QNetworkReplyPrivate *>(QObjectPrivate::get(reply));
    if (!d)
    {
        return;
    }
    d->operation = QNetworkAccessManager::CustomOperation;
}

bool publicOriginalOnly(const QNetworkRequest &request)
{
    return request.attribute(chatterino::noctis::PublicContentAttribute).toInt() ==
           int(chatterino::noctis::PublicContentKind::Original);
}

#ifdef NOCTIS_PUBLIC_RELAY
chatterino::noctis::DirectRouteCooldown publicDirectRoutes;

struct RelayPath {
    QString path;
    bool isContent = false;
};

RelayPath publicRelayPath(const chatterino::NetworkData &data)
{
    using namespace chatterino;
    const auto &source = data.request;
    const auto url = source.url();
    const auto path = url.path();
    const auto kind = data.requestType;
    if (source.hasRawHeader("Authorization") || source.hasRawHeader("Cookie") ||
        source.hasRawHeader("Proxy-Authorization") || data.singleUseUpload ||
        data.multiPartPayload || url.hasFragment() || !url.userInfo().isEmpty())
        return {};
    static const QRegularExpression metadata(QStringLiteral(
        "\\A/v3/(?:users/(?:twitch|kick)/[1-9][0-9]{0,19}|emote-sets/(?:global|[0-9a-fA-F]{24}|[0-9A-HJKMNP-TV-Z]{26}))\\z"));
    const auto contentKind = source.attribute(noctis::PublicContentAttribute).toInt();
    if (kind == NetworkRequestType::Get && contentKind)
    {
        const auto content = noctis::publicContentPath(url, noctis::PublicContentKind(contentKind));
        if (!content.isEmpty())
            return {content, true};
    }
    if (url.scheme() != u"https" || url.hasQuery() ||
        (url.port() != -1 && url.port() != 443))
        return {};
    if (url.host() == QStringLiteral("7tv.io") &&
        ((kind == NetworkRequestType::Get && metadata.match(path).hasMatch()) ||
         (kind == NetworkRequestType::Post && path == QStringLiteral("/v3/gql"))))
        return {path};
    if (kind == NetworkRequestType::Get)
    {
        const auto media = noctis::seventvMediaRelayPath(url);
        return {media.isEmpty() ? noctis::providerRelayPath(url) : media};
    }
    return {};
}
#endif

}  // namespace

namespace chatterino::network::detail {

NetworkTask::NetworkTask(std::shared_ptr<NetworkData> &&data)
    : data_(std::move(data))
{
}

NetworkTask::~NetworkTask()
{
    if (this->reply_)
    {
        this->reply_->deleteLater();
    }
}

void NetworkTask::run()
{
    if (this->completed_)
    {
        return;
    }
    this->data_->startDeadline();
    if (this->data_->hasCaller && this->data_->caller.isNull())
    {
        this->completed_ = true;
        this->deleteLater();
        return;
    }
#ifdef NOCTIS_PUBLIC_RELAY
    // Pace unrelated tab metadata reads on the network worker. Interactive
    // requests, messages, image downloads and access checks never queue here.
    if (!this->startupReadScheduled_ && this->data_->requestType == NetworkRequestType::Get &&
        this->data_->deadline && this->data_->deadline->remainingTime() > 7000)
    {
        const auto &request = this->data_->request;
        const auto url = request.url();
        const bool history = request.attribute(noctis::PublicContentAttribute).toInt() ==
                             int(noctis::PublicContentKind::History);
        const bool metadata = (url.host() == u"7tv.io" && url.path().startsWith(u"/v3/users/")) ||
                              (url.host() == u"api.betterttv.net" && url.path().startsWith(u"/3/cached/users/")) ||
                              url.host() == u"api.frankerfacez.com";
        if ((history || metadata) && !publicRelayPath(*this->data_).path.isEmpty())
        {
            this->startupReadScheduled_ = true;
            static thread_local noctis::TabReadPacer pacer;
            const auto delay = pacer.reserve(history, std::chrono::steady_clock::now());
            if (delay.count() > 0)
            {
                QTimer::singleShot(delay, this, &NetworkTask::run);
                return;
            }
        }
    }
    // Original image lookups require the resolved server-side source.
    if (publicOriginalOnly(this->data_->request) &&
        noctis::publicServerLeasePending() &&
        (this->publicRelayWait_.isValid() || !this->data_->deadline ||
         !this->data_->deadline->hasExpired()) &&
        !publicRelayPath(*this->data_).path.isEmpty())
    {
        if (!this->publicRelayWait_.isValid())
        {
            this->publicRelayWait_.start();
            if (this->data_->deadline)
                this->publicRelayWaitRemaining_ = this->data_->deadline->remainingTime();
        }
        if (this->publicRelayWait_.elapsed() < noctis::PublicStatusStartupWaitMs)
        {
            QTimer::singleShot(125, this, &NetworkTask::run);
            return;
        }
    }
    if (this->publicRelayWait_.isValid())
    {
        if (this->data_->deadline)
            this->data_->deadline->setRemainingTime(this->publicRelayWaitRemaining_, Qt::PreciseTimer);
        this->publicRelayWait_.invalidate();
    }
#endif
    if (this->data_->deadline)
    {
        if (this->data_->deadline->hasExpired())
        {
            this->timeout();
            return;
        }
        this->timer_ = new QTimer(this);
        this->timer_->setSingleShot(true);
        this->timer_->setTimerType(Qt::PreciseTimer);
        QObject::connect(this->timer_, &QTimer::timeout, this, &NetworkTask::timeout);
        this->timer_->start(std::chrono::milliseconds(this->data_->deadline->remainingTime()));
    }
    // The deadline is already running before the first proxy/TCP/TLS attempt.
#ifdef NOCTIS_PUBLIC_RELAY
    const auto credential = noctis::publicServerCredential();
    if ((credential || noctis::publicServerLeasePending()) &&
        !publicOriginalOnly(this->data_->request) &&
        !publicRelayPath(*this->data_).path.isEmpty())
    {
        this->publicDirectGeneration_ = credential ? credential->generation : 0;
        this->publicDirectKey_ = noctis::DirectRouteCooldown::key(
            this->data_->request.url(),
            this->data_->request.attribute(noctis::BackgroundChatterAttribute).toBool());
        const bool retrySnapshot = this->data_->request
            .attribute(seventv::IncompleteSnapshotRetry).toBool();
        this->publicDirectAttempt_ = !credential ||
            (!retrySnapshot && publicDirectRoutes.shouldTry(
                this->publicDirectKey_, QDateTime::currentMSecsSinceEpoch(),
                this->publicDirectGeneration_));
        if (!this->publicDirectAttempt_)
            this->reply_ = this->createPublicRelayReply();
    }
#endif
    if (!this->reply_)
    {
        if (publicOriginalOnly(this->data_->request))
            this->reply_ = this->createPublicRelayReply();
        else
        {
            this->publicDirectTried_ = true;
            this->reply_ = this->createReply();
        }
    }
    if (!this->reply_)
    {
        this->completed_ = true;
        if (this->timer_) this->timer_->stop();
        this->data_->emitError({NetworkResult::NetworkError::UnknownNetworkError, {}, {}});
        this->data_->emitFinally();
        this->deleteLater();
        return;
    }
    this->attachReply();
    if (this->data_->hasCaller)
    {
        if (this->data_->caller.isNull())
        {
            this->reply_->abort();
        }
        else
        {
            QObject::connect(this->data_->caller, &QObject::destroyed, this, [this] {
                if (!this->completed_ && this->reply_)
                {
                    this->reply_->abort();
                }
            });
        }
    }
}

void NetworkTask::attachReply()
{
    QObject::connect(this->reply_, &QNetworkReply::finished, this, &NetworkTask::finished);
#ifdef NOCTIS_PUBLIC_RELAY
    if (this->publicDirectAttempt_)
    {
        // Preserve room for the relay even if the first TCP or TLS attempt stalls.
        const auto remaining = this->data_->deadline ? this->data_->deadline->remainingTime() : 12000;
        const bool read = this->data_->requestType == NetworkRequestType::Get ||
            (this->data_->requestType == NetworkRequestType::Post &&
             this->data_->request.attribute(noctis::DirectReadAttribute).toBool() &&
             this->data_->request.url().host() == u"7tv.io" &&
             this->data_->request.url().path() == u"/v3/gql");
        const auto probe = std::min<qint64>(read ? 5000 : 2500, remaining - 3500);
        if (probe > 0)
        {
            QPointer<QNetworkReply> direct = this->reply_;
            auto *watch = new QTimer(direct.data());
            watch->setSingleShot(true);
            watch->start(std::chrono::milliseconds(probe));
            if (read)
            {
                // Restart only on actual bytes. Do not cut off a large download
                // just because the HTTP headers arrived early.
                QObject::connect(direct.data(), &QNetworkReply::downloadProgress, watch,
                                 [watch, previous = qint64(0)](qint64 received, qint64) mutable {
                    if (received > previous)
                    {
                        previous = received;
                        watch->start(3500);
                    }
                });
            }
            QObject::connect(watch, &QTimer::timeout, this, [this, direct, read] {
                if (!this->completed_ && direct && direct == this->reply_ &&
                    !direct->isFinished() &&
                    (!direct->attribute(QNetworkRequest::HttpStatusCodeAttribute).isValid() ||
                     (read && direct->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200)) &&
                    (!this->data_->deadline || this->data_->deadline->remainingTime() >= 3000) &&
                    !(this->data_->hasCaller && this->data_->caller.isNull()))
                {
                    this->publicDirectProbeTimeout_ = true;
                    direct->abort();
                }
            });
        }
    }
#endif
#ifndef NDEBUG
    if (this->data_->ignoreSslErrors && !this->publicRelayActive_)
    {
        QObject::connect(this->reply_, &QNetworkReply::sslErrors, this,
                         [this](const auto &) { this->reply_->ignoreSslErrors(); });
    }
#endif
    if (this->data_->deadline && this->data_->deadline->hasExpired())
    {
        this->timeout();
    }
    else if (this->reply_->isFinished())
    {
        // Preserve single completion even for a reply completed during creation.
        QMetaObject::invokeMethod(this, &NetworkTask::finished, Qt::QueuedConnection);
    }
}

QNetworkReply *NetworkTask::createPublicRelayReply()
{
#ifdef NOCTIS_PUBLIC_RELAY
    const auto &source = this->data_->request;
    const auto kind = this->data_->requestType;
    if (this->publicRelayRoute_ >= 2)
        return nullptr;
    const auto [relayPath, isContent] = publicRelayPath(*this->data_);
    if (relayPath.isEmpty())
        return nullptr;
    const auto credential = noctis::publicServerCredential();
    if (!credential || (this->publicRelayGeneration_ && this->publicRelayGeneration_ != credential->generation))
        return nullptr;
    const auto remaining = this->data_->deadline ? this->data_->deadline->remainingTime() : 12000;
    if (remaining < 3000)
        return nullptr;
    static std::array<QDeadlineTimer, 2> cooldown;
    while (this->publicRelayRoute_ < 2 && !cooldown[this->publicRelayRoute_].hasExpired())
        ++this->publicRelayRoute_;
    if (this->publicRelayRoute_ >= 2)
        return nullptr;
    const auto route = this->publicRelayRoute_++;
    auto *manager = NetworkManager::accessManager->findChild<QNetworkAccessManager *>(
        QStringLiteral("NoctisPublicRelay"), Qt::FindDirectChildrenOnly);
    if (!manager)
    {
        manager = new QNetworkAccessManager(NetworkManager::accessManager);
        manager->setObjectName(QStringLiteral("NoctisPublicRelay"));
        manager->setProxy(QNetworkProxy::NoProxy);
    }
    QNetworkRequest request(noctis::publicServerUrl(route, relayPath));
    if (kind == NetworkRequestType::Post)
        request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    const auto transfer = isContent ? std::min<qint64>(remaining * 3 / 4, 10000)
        : kind == NetworkRequestType::Get ? std::min<qint64>(remaining * 2 / 3, 8000)
                                          : std::min<qint64>(remaining / 3, 4000);
    request.setTransferTimeout(int(transfer));
    request.setRawHeader("X-Noctis-Client", credential->id);
    request.setRawHeader("X-Noctis-Key", credential->key);
    request.setRawHeader("X-Noctis-Version", MIST1X_VERSION);
    request.setRawHeader("X-Noctis-Route", route == 0 ? "tuna" : "cloudpub");
    if (source.attribute(noctis::BackgroundChatterAttribute).toBool())
        request.setRawHeader("X-Noctis-Cache-Class", "background-chatter");
    this->publicRelayGeneration_ = credential->generation;
    this->publicRelayActive_ = true;
    this->publicContentActive_ = isContent;
    auto *reply = kind == NetworkRequestType::Get ? manager->get(request)
        : manager->post(request, this->data_->payload);
    QObject::connect(reply, &QNetworkReply::finished, manager, [reply, route] {
        if (!reply->hasRawHeader("X-Noctis-Relay") && reply->error() != QNetworkReply::OperationCanceledError)
            cooldown[route] = QDeadlineTimer(10000);
    });
    return reply;
#else
    return nullptr;
#endif
}

QNetworkReply *NetworkTask::createReply()
{
    const auto &data = this->data_;
    const auto &request = this->data_->request;
    auto *accessManager = NetworkManager::accessManager;
    switch (this->data_->requestType)
    {
        case NetworkRequestType::Get:
            return accessManager->get(request);
        case NetworkRequestType::Head:
            return accessManager->head(request);

        case NetworkRequestType::Delete: {
            if (data->payload.isEmpty())
            {
                return accessManager->deleteResource(request);
            }

            auto *reply = accessManager->sendCustomRequest(request, "DELETE",
                                                           data->payload);
            if (!reply)
            {
                return reply;
            }
            forceCustomOperation(reply);
            return reply;
        }

        case NetworkRequestType::Put:
            if (data->multiPartPayload)
            {
                assert(data->payload.isNull());

                return accessManager->put(request,
                                          data->multiPartPayload.get());
            }
            else
            {
                assert(data->multiPartPayload == nullptr);

                return accessManager->put(request, data->payload);
            }

        case NetworkRequestType::Post:
            if (data->singleUseUpload)
            {
                assert(!data->multiPartPayload);
                auto oneShotRequest = request;
                if (request.attribute(noctis::ChatUploadAttribute).toBool())
                    oneShotRequest.setPriority(QNetworkRequest::HighPriority);
                oneShotRequest.setAttribute(QNetworkRequest::DoNotBufferUploadDataAttribute, true);
                oneShotRequest.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                                            QNetworkRequest::ManualRedirectPolicy);
                oneShotRequest.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
                oneShotRequest.setHeader(QNetworkRequest::ContentLengthHeader,
                                         data->payload.size());
                auto *upload = new SingleUseUpload(data->payload, this);
                auto *reply = accessManager->post(oneShotRequest, upload);
                if (reply)
                {
                    upload->setParent(reply);
                }
                return reply;
            }
            if (data->multiPartPayload)
            {
                assert(data->payload.isNull());

                return accessManager->post(request,
                                           data->multiPartPayload.get());
            }
            else
            {
                assert(data->multiPartPayload == nullptr);

                return accessManager->post(request, data->payload);
            }

        case NetworkRequestType::Patch:
            if (data->multiPartPayload)
            {
                assert(data->payload.isNull());

                return accessManager->sendCustomRequest(
                    request, "PATCH", data->multiPartPayload.get());
            }
            else
            {
                assert(data->multiPartPayload == nullptr);

                return NetworkManager::accessManager->sendCustomRequest(
                    request, "PATCH", data->payload);
            }
    }
    return nullptr;
}

void NetworkTask::logReply()
{
    auto status =
        this->reply_->attribute(QNetworkRequest::HttpStatusCodeAttribute)
            .toInt();
    if (this->data_->requestType == NetworkRequestType::Get)
    {
        qCDebug(chatterinoHTTP).noquote()
            << this->data_->typeString() << status
            << this->data_->diagnosticUrl();
    }
    else
    {
        QUtf8StringView payload = this->data_->payload;
#ifdef NDEBUG
        if (this->data_->hideRequestBody)
#else
        static bool alwaysShowRequestBodies =
            qEnvironmentVariableIntValue(
                "CHATTERINO_HTTP_ALWAYS_SHOW_REQUEST_BODY") != 0;
        if (this->data_->hideRequestBody && !alwaysShowRequestBodies)
#endif
        {
            payload = "(redacted)";
        }
        qCDebug(chatterinoHTTP).noquote()
            << this->data_->typeString()
            << this->data_->diagnosticUrl() << status << payload;
    }
}

void NetworkTask::writeToCache(const QByteArray &bytes) const
{
    std::ignore = QtConcurrent::run([data = this->data_, bytes] {
        if (isAppAboutToQuit())
        {
            qCDebug(chatterinoHTTP)
                << "Skipping cache write for" << data->diagnosticUrl()
                << "because app is about to quit";
            return;
        }

        auto *app = tryGetApp();
        if (!app)
        {
            qCDebug(chatterinoHTTP)
                << "Skipping cache write for" << data->diagnosticUrl()
                << "because app is null";
            return;
        }

        QSaveFile cachedFile(app->getPaths().cacheDirectory() + "/" +
                         data->getHash());

        if (!cachedFile.open(QIODevice::WriteOnly) ||
            cachedFile.write(bytes) != bytes.size() || !cachedFile.commit())
        {
            qCWarning(chatterinoHTTP) << "Could not save HTTP cache entry:"
                                      << cachedFile.errorString();
        }
    });
}

void NetworkTask::timeout()
{
    if (this->completed_) return;
    this->completed_ = true;
    AbandonObject guard(this);
    if (this->timer_) this->timer_->stop();
    if (this->reply_)
    {
        QObject::disconnect(this->reply_, &QNetworkReply::finished, this, &NetworkTask::finished);
        this->reply_->abort();
    }
    // Do not log URLs, query strings, headers or payloads for transport failures.
    qCDebug(chatterinoHTTP) << this->data_->typeString() << "[timed out]";
    this->data_->emitError({NetworkResult::NetworkError::TimeoutError, {}, {}});
    this->data_->emitFinally();
}

void NetworkTask::finished()
{
    if (this->completed_) return;
#ifdef NOCTIS_PUBLIC_RELAY
    if (std::exchange(this->publicDirectAttempt_, false) &&
        !(this->data_->hasCaller && this->data_->caller.isNull()) &&
        (!this->data_->deadline || !this->data_->deadline->hasExpired()))
    {
        const auto status = this->reply_->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto credential = noctis::publicServerCredential();
        const auto error = this->reply_->error();
        const bool lostTransport = this->publicDirectProbeTimeout_ ||
            noctis::directTransportUnavailable(status, error) ||
            (this->data_->requestType == NetworkRequestType::Get &&
             noctis::interruptedDownload(status, error));
        if (status != 0 && !lostTransport)
            publicDirectRoutes.reached(this->publicDirectKey_, this->publicDirectGeneration_);
        const bool mediaGatewayError = this->data_->requestType == NetworkRequestType::Get &&
            noctis::seventvMediaGatewayUnavailable(this->data_->request.url(), status,
                                                  this->reply_->hasRawHeader("Retry-After"));
        if (lostTransport || mediaGatewayError)
        {
            // Waiting for credentials can re-enter finished() for the same
            // reply. Count it once. Partial reads only retry the affected URL.
            if (lostTransport && !this->publicRelayWait_.isValid() &&
                (!status || !noctis::DirectRouteCooldown::isSevenTVRead(this->publicDirectKey_)))
            {
                publicDirectRoutes.failed(this->publicDirectKey_, QDateTime::currentMSecsSinceEpoch(),
                                          this->publicDirectGeneration_);
            }
            if (!credential && !this->publicDirectGeneration_ &&
                noctis::publicServerLeasePending() &&
                (!this->data_->deadline || this->data_->deadline->remainingTime() > 3500))
            {
                if (!this->publicRelayWait_.isValid())
                    this->publicRelayWait_.start();
                if (this->publicRelayWait_.elapsed() < noctis::PublicStatusStartupWaitMs)
                {
                    this->publicDirectAttempt_ = true;
                    QTimer::singleShot(125, this, &NetworkTask::finished);
                    return;
                }
            }
            if (credential && (!this->publicDirectGeneration_ ||
                credential->generation == this->publicDirectGeneration_))
            {
                if (auto *relay = this->createPublicRelayReply())
                {
                    this->reply_->deleteLater();
                    this->reply_ = relay;
                    this->attachReply();
                    return;
                }
            }
        }
    }
    if (this->publicRelayActive_ && !(this->data_->hasCaller && this->data_->caller.isNull()) &&
        (!this->data_->deadline || !this->data_->deadline->hasExpired()))
    {
        const auto code = this->reply_->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool recognized = this->reply_->rawHeader("X-Noctis-Relay") == "1";
        const bool backpressure = recognized && (code == 429 ||
            (code == 503 && this->reply_->rawHeader("X-Noctis-Backpressure") == "1"));
        const auto credential = noctis::publicServerCredential();
        const bool sameSession = credential && credential->generation == this->publicRelayGeneration_;
        const bool contentResponse = this->reply_->rawHeader("X-Noctis-Content") == "1";
        const bool upstreamContent = contentResponse && this->reply_->rawHeader("X-Noctis-Upstream") == "1";
        const bool accessDenied = recognized && code == 403 &&
            this->reply_->rawHeader("X-Noctis-Access") == "denied";
        if (accessDenied && sameSession)
            noctis::rejectPublicServerLease(this->publicRelayGeneration_);
        const bool valid = sameSession && recognized &&
            (backpressure || ((!this->publicContentActive_ || contentResponse) &&
                (code == 404 || (code == 200 && this->reply_->error() == QNetworkReply::NoError) ||
                 (this->publicContentActive_ && upstreamContent && (code==400 || code==403 || code==410)))));
        if (!valid)
        {
            auto *old = this->reply_;
            this->publicRelayActive_ = false;
            this->publicContentActive_ = false;
            this->reply_ = sameSession && !(recognized && code == 403) ? this->createPublicRelayReply() : nullptr;
            if (!this->reply_ && !this->publicDirectTried_ &&
                !publicOriginalOnly(this->data_->request))
            {
                this->publicDirectTried_ = true;
                this->reply_ = this->createReply();
            }
            if (this->reply_)
            {
                old->deleteLater();
                this->attachReply();
                return;
            }
            this->reply_ = old;
            if (publicOriginalOnly(this->data_->request))
            {
                this->completed_ = true;
                if (this->timer_) this->timer_->stop();
                this->data_->emitError({NetworkResult::NetworkError::UnknownNetworkError, {}, {}});
                this->data_->emitFinally();
                this->deleteLater();
                return;
            }
        }
    }
#endif
    this->completed_ = true;
    AbandonObject guard(this);

    if (this->timer_)
    {
        this->timer_->stop();
    }

    auto *reply = this->reply_;
    auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
    auto etag = reply->rawHeader("ETag");

    if (reply->error() != QNetworkReply::NoError)
    {
        if (reply->error() == QNetworkReply::OperationCanceledError)
        {
            qCDebug(chatterinoHTTP) << this->data_->typeString() << "[cancelled]";
        }
        else
        {
            this->logReply();
        }
        auto failure = reply->error();
#ifdef NOCTIS_PUBLIC_RELAY
        // Qt reports a transfer timeout as an abort. A destroyed caller,
        // explicit cancellation or expired account must not trigger a retry.
        if (failure == QNetworkReply::OperationCanceledError &&
            this->data_->requestType == NetworkRequestType::Get &&
            !(this->data_->hasCaller && this->data_->caller.isNull()) &&
            ((this->publicDirectProbeTimeout_ && !this->publicRelayGeneration_) ||
             (this->publicRelayGeneration_ && reply->request().transferTimeout() > 0 &&
              reply->request().hasRawHeader("X-Noctis-Route"))))
            failure = QNetworkReply::TimeoutError;
#endif
        this->data_->emitError(
            {failure, status, reply->readAll(), std::move(etag), {},
             reply->rawHeader("Retry-After")});
        this->data_->emitFinally();

        return;
    }

    QByteArray bytes = reply->readAll();

    if (this->data_->cache)
    {
        this->writeToCache(bytes);
    }

    DebugCount::increase(DebugObject::HTTPRequestSuccess);
    this->logReply();
    this->data_->emitSuccess({reply->error(), status, bytes, std::move(etag), {},
                             reply->rawHeader("Retry-After")});
    this->data_->emitFinally();
}

}  // namespace chatterino::network::detail
