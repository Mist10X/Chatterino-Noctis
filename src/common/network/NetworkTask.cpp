// SPDX-FileCopyrightText: 2024 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "common/network/NetworkTask.hpp"

#ifdef NOCTIS_PUBLIC_RELAY
#    include "common/Mist1XVersion.hpp"
#    include "common/network/ProviderRelayPath.hpp"
#    include "common/network/PublicServerAccess.hpp"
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
    this->reply_ = this->createPublicRelayReply();
    if (!this->reply_)
        this->reply_ = this->createReply();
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
    const auto url = source.url();
    const auto path = url.path();
    const auto kind = this->data_->requestType;
    if (this->publicRelayRoute_ >= 2 || source.hasRawHeader("Authorization") ||
        source.hasRawHeader("Cookie") || source.hasRawHeader("Proxy-Authorization") ||
        this->data_->singleUseUpload || this->data_->multiPartPayload ||
        url.scheme() != QStringLiteral("https") || url.hasQuery() || url.hasFragment() ||
        !url.userInfo().isEmpty() || (url.port() != -1 && url.port() != 443))
        return nullptr;
    static const QRegularExpression metadata(QStringLiteral(
        "\\A/v3/(?:users/(?:twitch|kick)/[1-9][0-9]{0,19}|emote-sets/(?:global|[0-9a-fA-F]{24}|[0-9A-HJKMNP-TV-Z]{26}))\\z"));
    static const QRegularExpression media(QStringLiteral(
        "\\A/(?:emote|badge|paint)/(?:[0-9a-fA-F]{24}|[0-9A-HJKMNP-TV-Z]{26})/[1-4]x(?:_static)?\\.(?:webp|avif|png|gif)\\z"));
    QString relayPath;
    if (url.host() == QStringLiteral("7tv.io") &&
        ((kind == NetworkRequestType::Get && metadata.match(path).hasMatch()) ||
         (kind == NetworkRequestType::Post && path == QStringLiteral("/v3/gql"))))
        relayPath = path;
    else if (kind == NetworkRequestType::Get &&
             (url.host() == QStringLiteral("cdn.7tv.app") || url.host() == QStringLiteral("cdn.7tv.io")) &&
             media.match(path).hasMatch())
        relayPath = QStringLiteral("/media") + path;
    else if (kind == NetworkRequestType::Get)
        relayPath = noctis::providerRelayPath(url);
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
    request.setTransferTimeout(int(std::min<qint64>(remaining / 3, 4000)));
    request.setRawHeader("X-Noctis-Client", credential->id);
    request.setRawHeader("X-Noctis-Key", credential->key);
    request.setRawHeader("X-Noctis-Version", MIST1X_VERSION);
    request.setRawHeader("X-Noctis-Route", route == 0 ? "tuna" : "cloudpub");
    if (source.hasRawHeader("X-Noctis-Cache-Class"))
        request.setRawHeader("X-Noctis-Cache-Class", source.rawHeader("X-Noctis-Cache-Class"));
    this->publicRelayGeneration_ = credential->generation;
    this->publicRelayActive_ = true;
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
    if (this->publicRelayActive_ && !(this->data_->hasCaller && this->data_->caller.isNull()) &&
        (!this->data_->deadline || !this->data_->deadline->hasExpired()))
    {
        const auto code = this->reply_->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool recognized = this->reply_->rawHeader("X-Noctis-Relay") == "1";
        const bool backpressure = recognized && (code == 429 ||
            (code == 503 && this->reply_->rawHeader("X-Noctis-Backpressure") == "1"));
        const auto credential = noctis::publicServerCredential();
        const bool sameSession = credential && credential->generation == this->publicRelayGeneration_;
        const bool valid = sameSession && recognized &&
            (backpressure || code == 404 || (code == 200 && this->reply_->error() == QNetworkReply::NoError));
        if (!valid)
        {
            auto *old = this->reply_;
            this->publicRelayActive_ = false;
            this->reply_ = sameSession && !(recognized && code == 403) ? this->createPublicRelayReply() : nullptr;
            if (!this->reply_)
                this->reply_ = this->createReply();
            if (this->reply_)
            {
                old->deleteLater();
                this->attachReply();
                return;
            }
            this->reply_ = old;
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
        this->data_->emitError(
            {reply->error(), status, reply->readAll(), std::move(etag)});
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
    this->data_->emitSuccess({reply->error(), status, bytes, std::move(etag)});
    this->data_->emitFinally();
}

}  // namespace chatterino::network::detail
