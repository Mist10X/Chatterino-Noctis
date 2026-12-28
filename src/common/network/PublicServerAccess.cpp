#include "common/network/PublicServerAccess.hpp"
#include "common/network/PublicLastMessageApi.hpp"
#include "common/network/PublicModsAccess.hpp"
#include "common/network/PublicBanCountsProtocol.hpp"
#include "common/network/PublicBanSummaryProtocol.hpp"
#include "common/network/PublicBanHistoryProtocol.hpp"
#include "common/network/PublicServerAccessPolicy.hpp"
#include "common/network/PublicServerIntro.hpp"
#include "common/network/PublicServerNoticeProtocol.hpp"

#include "Application.hpp"
#include "common/Args.hpp"
#include "common/Mist1XVersion.hpp"
#include "common/UiLanguage.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "singletons/Paths.hpp"
#include "singletons/Settings.hpp"
#include "util/PostToThread.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QMutex>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QPointer>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTimer>
#include <QUuid>

#include <boost/signals2/signal.hpp>

#include <windows.h>
#include <wincrypt.h>

#include <array>
#include <limits>
#include <memory>

namespace chatterino::noctis {
namespace {

QMutex leaseMutex;
std::optional<PublicServerCredential> lease;
std::optional<PublicServerCredential> policyCredential;
QDeadlineTimer leaseExpiry;
bool leasePending = false;
boost::signals2::signal<void()> publicNoticeChanged;

enum class CredentialState { Missing, Unavailable, Unreadable };

bool autoApplicationEnabled()
{
    const auto &args = getApp()->getArgs();
    return getSettings()->noctisAutoServerApplication &&
           getSettings()->mist1xShareId && !args.uiSnapshot &&
           !args.dontSaveSettings && !args.isolationReport;
}

QString appliedMarker(const PublicServerCredential &credential)
{
    return QDir(getApp()->getPaths().miscDirectory)
        .filePath(QStringLiteral("noctis-relay-%1-%2.applied")
            .arg(QString::fromLatin1(credential.twitchId), QString::fromLatin1(credential.id)));
}

void rememberApplied(const PublicServerCredential &credential)
{
    const auto &args = getApp()->getArgs();
    if (args.uiSnapshot || args.dontSaveSettings || args.isolationReport)
        return;
    const auto path = appliedMarker(credential);
    if (QFileInfo::exists(path))
        return;
    QSaveFile marker(path);
    if (marker.open(QIODevice::WriteOnly) && marker.write("1") == 1)
        marker.commit();
}

std::optional<PublicServerCredential> readCredential(const QString &path,
                                                     const QByteArray &uid,
                                                     CredentialState &state)
{
    const QFileInfo info(path);
    state = CredentialState::Unavailable;
    if (info.isSymLink())
        return {};
    if (!info.exists())
    {
        state = CredentialState::Missing;
        return {};
    }
    QFile file(path);
    if (!info.isFile() || !file.open(QIODevice::ReadOnly))
        return {};
    if (file.size() < 1 || file.size() > 4096)
    {
        state = CredentialState::Unreadable;
        return {};
    }
    auto encrypted = file.readAll();
    if (file.error() != QFileDevice::NoError)
        return {};
    state = CredentialState::Unreadable;
    DATA_BLOB input{DWORD(encrypted.size()), reinterpret_cast<BYTE *>(encrypted.data())};
    DATA_BLOB output{};
    if (!CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr,
                            CRYPTPROTECT_UI_FORBIDDEN, &output))
        return {};
    QByteArray plain(reinterpret_cast<const char *>(output.pbData), output.cbData);
    SecureZeroMemory(output.pbData, output.cbData);
    LocalFree(output.pbData);
    const auto json = QJsonDocument::fromJson(plain).object();
    plain.fill('\0');
    const auto id = json.value("id").toString();
    const auto key = json.value("key").toString();
    static const QRegularExpression keyPattern(QStringLiteral("\\A[A-Za-z0-9_-]{43}\\z"));
    if (QUuid(id).isNull() || QUuid(id).toString(QUuid::WithoutBraces) != id ||
        !keyPattern.match(key).hasMatch())
        return {};
    return PublicServerCredential{id.toLatin1(), key.toLatin1(), uid, 0};
}

bool saveCredential(const QString &path)
{
    QByteArray random(32, '\0');
    for (auto &byte : random)
        byte = char(QRandomGenerator::system()->generate());
    auto plain = QJsonDocument(QJsonObject{
        {"id", QUuid::createUuid().toString(QUuid::WithoutBraces)},
        {"key", QString::fromLatin1(random.toBase64(QByteArray::Base64UrlEncoding |
                                                  QByteArray::OmitTrailingEquals))},
    }).toJson(QJsonDocument::Compact);
    random.fill('\0');
    DATA_BLOB input{DWORD(plain.size()), reinterpret_cast<BYTE *>(plain.data())};
    DATA_BLOB output{};
    const bool encrypted = CryptProtectData(&input, nullptr, nullptr, nullptr,
                                            nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output);
    plain.fill('\0');
    if (!encrypted)
        return false;
    QSaveFile saved(path);
    const bool written = saved.open(QIODevice::WriteOnly) &&
        saved.write(reinterpret_cast<const char *>(output.pbData), output.cbData) == output.cbData &&
        saved.commit();
    LocalFree(output.pbData);
    return written;
}

std::optional<PublicServerCredential> loadCredential(const QByteArray &uid,
                                                    bool create, bool recover,
                                                    CredentialState &state)
{
    const auto directory = getApp()->getPaths().miscDirectory;
    const auto path = QDir(directory).filePath(QStringLiteral("noctis-relay-%1.dpapi")
                                                  .arg(QString::fromLatin1(uid)));
    QLockFile lock(path + QStringLiteral(".lock"));
    state = CredentialState::Unavailable;
    if (!lock.tryLock())
        return {};
    auto credential = readCredential(path, uid, state);
    if (credential || !create ||
        (state != CredentialState::Missing && !(recover && state == CredentialState::Unreadable)))
        return credential;
    if (state == CredentialState::Unreadable)
    {
        // A separate explicit request is required after showing the key
        // problem. Keep the encrypted original for recovery on its old PC.
        const auto backup = path + QStringLiteral(".unreadable-") +
            QUuid::createUuid().toString(QUuid::WithoutBraces);
        if (!QFile::copy(path, backup))
            return {};
    }
    if (!saveCredential(path))
        return {};
    return readCredential(path, uid, state);
}

// One encrypted notice per profile. DPAPI's extra entropy binds it to the
// current installation, account and relay client. It cannot grant access.
QString noticeCachePath()
{
    return QDir(getApp()->getPaths().miscDirectory)
        .filePath(QStringLiteral("active-server-notice.dpapi"));
}

std::optional<PublicServerNotice> loadNotice(QByteArray binding)
{
    QFile file(noticeCachePath());
    const QFileInfo info(file);
    if (binding.isEmpty() || info.isSymLink() || !info.isFile() ||
        !file.open(QIODevice::ReadOnly))
        return {};
    auto encoded = file.read(8193);
    if (encoded.isEmpty() || encoded.size() > 8192 || file.error() != QFileDevice::NoError)
        return {};
    DATA_BLOB input{DWORD(encoded.size()), reinterpret_cast<BYTE *>(encoded.data())};
    DATA_BLOB entropy{DWORD(binding.size()), reinterpret_cast<BYTE *>(binding.data())};
    DATA_BLOB output{};
    if (!CryptUnprotectData(&input, nullptr, &entropy, nullptr, nullptr,
                            CRYPTPROTECT_UI_FORBIDDEN, &output))
        return {};
    const auto json = QJsonDocument::fromJson(QByteArray::fromRawData(
        reinterpret_cast<const char *>(output.pbData), output.cbData)).object();
    SecureZeroMemory(output.pbData, output.cbData);
    LocalFree(output.pbData);
    auto notice = readPublicServerNotice(json, QDateTime::currentMSecsSinceEpoch());
    if (!notice)
        file.remove();
    return notice;
}

void saveNotice(QByteArray binding, const std::optional<PublicServerNotice> &notice)
{
    if (binding.isEmpty())
        return;
    const auto path = noticeCachePath();
    if (!notice)
    {
        QFile::remove(path);
        return;
    }
    if (QFileInfo(path).isSymLink())
        return;
    auto plain = serializePublicNotice(*notice);
    DATA_BLOB input{DWORD(plain.size()), reinterpret_cast<BYTE *>(plain.data())};
    DATA_BLOB entropy{DWORD(binding.size()), reinterpret_cast<BYTE *>(binding.data())};
    DATA_BLOB output{};
    if (!CryptProtectData(&input, nullptr, &entropy, nullptr, nullptr,
                          CRYPTPROTECT_UI_FORBIDDEN, &output))
        return;
    QSaveFile file(path);
    if (file.open(QIODevice::WriteOnly) &&
        file.write(reinterpret_cast<const char *>(output.pbData), output.cbData) == output.cbData)
        file.commit();
    LocalFree(output.pbData);
}

class PublicAccess : public QObject
{
public:
    explicit PublicAccess(QObject *parent)
        : QObject(parent)
    {
        this->manager_.setProxy(QNetworkProxy::NoProxy);
        this->timer_.setInterval(25000);
        QObject::connect(&this->timer_, &QTimer::timeout, this, [this] {
            this->update(false);
        });
        this->noticeTimer_.setSingleShot(true);
        this->noticeTimer_.setTimerType(Qt::PreciseTimer);
        QObject::connect(&this->noticeTimer_, &QTimer::timeout, this, [this] {
            this->updateNoticeExpiry(QDateTime::currentMSecsSinceEpoch());
        });
        this->connection_ = getApp()->getAccounts()->twitch.currentUserChanged.connect([this] {
            this->update(false);
        });
        getSettings()->mist1xShareId.connect([guard = QPointer<PublicAccess>(this)](bool) {
            if (guard)
                guard->update(false);
        }, false);
        getSettings()->noctisAutoServerApplication.connect([guard = QPointer<PublicAccess>(this)](bool) {
            if (guard)
                guard->update(false);
        }, false);
        this->timer_.start();
        this->update(false);
    }

    void update(bool interactive)
    {
        const auto account = getApp()->getAccounts()->twitch.getCurrent();
        auto uid = getSettings()->mist1xShareId && account && !account->isAnon()
                       ? account->getUserId().toLatin1() : QByteArray{};
        static const QRegularExpression uidPattern(QStringLiteral("\\A[1-9][0-9]{0,19}\\z"));
        if (!uidPattern.match(QString::fromLatin1(uid)).hasMatch())
            uid.clear();
        if (uid != this->uid_)
        {
            ++this->generation_;
            this->banStatusRefresh_ = QDeadlineTimer();
            {
                QMutexLocker guard(&leaseMutex);
                lease.reset();
                policyCredential.reset();
                leasePending = false;
            }
            if (auto oldReply = this->reply_)
            {
                this->reply_.clear();
                oldReply->abort();
            }
            if (this->credential_)
            {
                auto *logout = this->send(QStringLiteral("/client/logout"), *this->credential_, this->lastRoute_);
                QObject::connect(logout, &QNetworkReply::finished, logout, &QObject::deleteLater);
            }
            this->uid_ = uid;
            this->credential_.reset();
            this->status_ = QStringLiteral("request");
            this->manualStatusRequested_ = false;
            this->requestCode_.clear();
            this->requestClicked_ = false;
            this->applicationRetryQueued_ = false;
            this->applicationRetries_ = 0;
            this->timer_.setInterval(25000);
            this->setNotice(std::nullopt);
            this->noticeBinding_.clear();
        }
        if (uid.isEmpty())
        {
            this->status_ = getSettings()->mist1xShareId ? QStringLiteral("sign_in")
                                                        : QStringLiteral("participation");
            return;
        }
        this->login_ = account->getUserName().toLatin1();
        this->manualStatusRequested_ |= interactive;
        if (this->applicationRetryQueued_)
            return; // the explicit click remains pending; periodic status does not cancel it
        if (interactive)
            this->applicationRetries_ = 0;
        if (this->reply_)
        {
            this->requestClicked_ |= interactive;
            return;
        }
        CredentialState state = CredentialState::Missing;
        if (!this->credential_)
        {
            this->credential_ = loadCredential(uid, interactive || autoApplicationEnabled(),
                interactive && this->status_ == QStringLiteral("credential_unreadable"), state);
            if (this->credential_)
            {
                this->noticeBinding_ = noticeCacheBinding(
                    *this->credential_, modsaccess::installationId());
                this->setNotice(loadNotice(this->noticeBinding_), false);
            }
        }
        if (!this->credential_)
        {
            this->status_ = state == CredentialState::Unreadable
                ? QStringLiteral("credential_unreadable")
                : state == CredentialState::Missing && !interactive
                    ? QStringLiteral("request") : QStringLiteral("unavailable");
            return;
        }
        this->credential_->generation = this->generation_;
        {
            QMutexLocker guard(&leaseMutex);
            policyCredential = this->credential_;
        }
        this->query(interactive, interactive, 0);
    }

    QString status() const
    {
        return this->status_;
    }

    std::optional<PublicServerNotice> notice() const
    {
        if (this->notice_ &&
            this->notice_->expiresAtMs > QDateTime::currentMSecsSinceEpoch())
        {
            return this->notice_;
        }
        return std::nullopt;
    }

    void refreshAfterLeaseRejection(quint64 generation)
    {
        // The relay can also reject an expired lease during an outage. Ask
        // for the account's status before removing an active announcement.
        if (generation == this->generation_ && !publicServerCredential())
            this->update(false);
    }

    bool shouldShowPrompt() const
    {
        return getSettings()->mist1xShareId;
    }

    bool shouldShowOutage() const
    {
        return this->shouldShowPrompt() || this->manualStatusRequested_;
    }

    QString requestCode() const
    {
        return this->requestCode_;
    }

    void requestBanSummary(const QString &targetId, QObject *caller,
                           PublicBanSummaryCallback callback)
    {
        this->requestBanData(targetId, std::nullopt, caller, std::move(callback),
                             ban_summary::readSummary);
    }

    void requestBanHistory(const QString &targetId, QString cursor, QObject *caller,
                           PublicBanHistoryCallback callback, const QString &channel)
    {
        const auto readPage = [cursor, channel](const QJsonObject &response,
                                       const QString &userId, qint64 nowMs) {
            return ban_history::readPage(response, userId, cursor, nowMs, channel);
        };
        this->requestBanData(targetId, std::move(cursor), caller, std::move(callback),
                             readPage, channel);
    }

    void requestBanCounts(const QStringList &userIds, QObject *caller,
                          PublicBanCountsCallback callback)
    {
        if (!ban_counts::validUserIds(userIds))
        {
            callback(std::nullopt);
            return;
        }
        this->requestSignedBanData(
            QStringLiteral("/client/ban-counts"), ban_counts::MaxReplyBytes,
            caller, std::move(callback),
            [userIds](QByteArrayView clientId) {
                return ban_counts::targetBody(clientId, userIds);
            },
            [userIds](QByteArrayView keyHash, QByteArrayView clientId,
                      QByteArrayView nonce) {
                return ban_counts::proofBody(keyHash, clientId, userIds, nonce);
            },
            [userIds](const QJsonObject &response, qint64 nowMs) {
                return ban_counts::readCounts(response, userIds, nowMs);
            });
    }

    void requestLastMessage(const QString &userId, QObject *caller,
                            LastMessageCallback done, int retryRoute = -1)
    {
        const auto credential = publicServerCredential();
        if (!credential || !validLastMessageUser(userId) || isAppAboutToQuit() ||
            getApp()->isTest())
            return done(std::nullopt);
        const auto current = [actor = credential->twitchId, id = credential->id,
                              generation = credential->generation] {
            if (isAppAboutToQuit())
                return false;
            const auto account = getApp()->getAccounts()->twitch.getCurrent();
            const auto active = publicServerCredential();
            return getSettings()->mist1xShareId && account && !account->isAnon() &&
                   account->getUserId().toLatin1() == actor && active &&
                   active->twitchId == actor && active->id == id &&
                   active->generation == generation;
        };
        if (!current())
            return done(std::nullopt);

        const int route = retryRoute < 0 ? this->lastRoute_ : retryRoute;
        QNetworkRequest req(publicServerUrl(route, QStringLiteral("/client/last-message")));
        req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        req.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
        req.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
        req.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
        req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        req.setRawHeader("X-Noctis-Client", credential->id);
        req.setRawHeader("X-Noctis-Key", credential->key);
        req.setRawHeader("X-Noctis-Twitch", credential->twitchId);
        const QJsonObject body{{"op", "last"}, {"user", userId}};
        auto *reply = this->manager_.post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
        reply->setReadBufferSize(513);
        QObject::connect(caller, &QObject::destroyed, reply, &QNetworkReply::abort);
        QTimer::singleShot(3000, reply, [reply] {
            if (!reply->isFinished())
                reply->abort();
        });
        QObject::connect(reply, &QNetworkReply::readyRead, reply, [reply] {
            if (reply->bytesAvailable() > 512)
                reply->abort();
        });
        QObject::connect(reply, &QNetworkReply::finished, this,
            [this, reply, alive = QPointer<QObject>(caller), userId, route, retryRoute,
             current, done = std::move(done)]() mutable {
                reply->deleteLater();
                if (!alive)
                    return;
                if (!current())
                    return done(std::nullopt);
                const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                if (retryRoute < 0 && (code == 0 || code >= 500))
                    return this->requestLastMessage(userId, alive, std::move(done), 1 - route);
                if (code != 200 || reply->error() != QNetworkReply::NoError ||
                    reply->rawHeader("X-Noctis-Relay") != "1" || reply->bytesAvailable() > 512)
                    return done(std::nullopt);
                done(parseLastMessage(QJsonDocument::fromJson(reply->readAll()).object(),
                                      userId, QDateTime::currentMSecsSinceEpoch()));
            });
    }

private:
    void setNotice(std::optional<PublicServerNotice> notice, bool persist = true)
    {
        const auto now = QDateTime::currentMSecsSinceEpoch();
        if (notice && notice->expiresAtMs <= now)
            notice.reset();
        if (this->notice_ == notice)
            return;

        this->notice_ = std::move(notice);
        if (persist)
            saveNotice(this->noticeBinding_, this->notice_);
        this->noticeTimer_.stop();
        if (this->notice_)
            this->updateNoticeExpiry(now);
        publicNoticeChanged();
    }

    void updateNoticeExpiry(qint64 now)
    {
        if (!this->notice_)
            return;

        const auto expiry = this->notice_->expiresAtMs;
        if (expiry <= now)
        {
            this->setNotice(std::nullopt);
            return;
        }

        constexpr int maxInterval = std::numeric_limits<int>::max();
        this->noticeTimer_.start(expiry - maxInterval > now ? maxInterval
                                                            : int(expiry - now));
    }

    template <typename Result, typename ReadResponse>
    void requestBanData(const QString &targetId, std::optional<QString> cursor,
                        QObject *caller,
                        std::function<void(std::optional<Result>)> callback,
                        ReadResponse readResponse, const QString &channel = {})
    {
        if (!ban_summary::validUserId(targetId) ||
            (cursor && !ban_history::validCursor(*cursor)) ||
            (!channel.isEmpty() && !ban_history::validChannel(channel)))
        {
            callback(std::nullopt);
            return;
        }

        this->requestSignedBanData(
            cursor ? QStringLiteral("/client/ban-history")
                   : QStringLiteral("/client/ban-summary"),
            cursor ? ban_history::MaxReplyBytes : ban_summary::MaxReplyBytes,
            caller, std::move(callback),
            [targetId, cursor, channel](QByteArrayView clientId) {
                return cursor ? ban_history::targetBody(clientId, targetId, *cursor, channel)
                              : ban_summary::targetBody(clientId, targetId);
            },
            [targetId, cursor, channel](QByteArrayView keyHash, QByteArrayView clientId,
                               QByteArrayView nonce) {
                return cursor
                    ? ban_history::proofBody(keyHash, clientId, targetId, *cursor, nonce, channel)
                    : ban_summary::proofBody(keyHash, clientId, targetId, nonce);
            },
            [targetId, readResponse = std::move(readResponse)](
                const QJsonObject &response, qint64 nowMs) {
                return readResponse(response, targetId, nowMs);
            });
    }

    template <typename Result, typename MakeTarget, typename MakeProof,
              typename ReadResponse>
    void requestSignedBanData(
        const QString &path, int maxReplyBytes, QObject *caller,
        std::function<void(std::optional<Result>)> callback,
        MakeTarget makeTarget, MakeProof makeProof, ReadResponse readResponse)
    {
        const auto credential = publicServerCredential();
        if (!credential)
        {
            callback(std::nullopt);
            return;
        }
        const auto clientId = credential->id;
        const auto current = [clientId, accountId = credential->twitchId,
                              generation = credential->generation] {
            const auto account = getApp()->getAccounts()->twitch.getCurrent();
            const auto activeLease = publicServerCredential();
            return getSettings()->mist1xShareId && account && !account->isAnon() &&
                   account->getUserId().toLatin1() == accountId && activeLease &&
                   activeLease->id == clientId && activeLease->twitchId == accountId &&
                   activeLease->generation == generation;
        };
        if (!current())
        {
            callback(std::nullopt);
            return;
        }

        const QPointer<QObject> alive(caller);
        const int route = this->lastRoute_;
        auto complete = [alive, current, callback = std::move(callback)](
                            std::optional<Result> data) {
            if (alive)
            {
                callback(current() ? std::move(data) : std::nullopt);
            }
        };
        auto *challenge = this->postBanData(
            route, path, makeTarget(clientId),
            ban_summary::MaxReplyBytes, caller);
        QObject::connect(
            challenge, &QNetworkReply::finished, this,
            [this, challenge, route, path, clientId, alive, current,
             maxReplyBytes, makeProof = std::move(makeProof), readResponse = std::move(readResponse),
             complete = std::move(complete),
             keyHash = QCryptographicHash::hash(credential->key,
                                                QCryptographicHash::Sha256)]() mutable {
                challenge->deleteLater();
                if (!alive || !current())
                {
                    keyHash.fill('\0');
                    complete(std::nullopt);
                    return;
                }
                const auto nonce = ban_summary::challengeNonce(
                    this->banDataReply(*challenge, ban_summary::MaxReplyBytes));
                if (nonce.isEmpty())
                {
                    keyHash.fill('\0');
                    complete(std::nullopt);
                    return;
                }

                const auto body = makeProof(keyHash, clientId, nonce);
                keyHash.fill('\0');
                auto *reply = this->postBanData(route, path, body, maxReplyBytes, alive.data());
                QObject::connect(
                    reply, &QNetworkReply::finished, this,
                    [this, reply, maxReplyBytes, readResponse = std::move(readResponse),
                     complete = std::move(complete)] {
                        reply->deleteLater();
                        complete(readResponse(
                            this->banDataReply(*reply, maxReplyBytes),
                            QDateTime::currentMSecsSinceEpoch()));
                    });
            });
    }

    QNetworkReply *postBanData(int route, const QString &path,
                              const QJsonObject &body, int maxReplyBytes,
                              QObject *caller)
    {
        const auto url = publicServerUrl(route, path);
        const auto request = path == QStringLiteral("/client/ban-history")
            ? ban_history::makeRequest(url, PublicStatusTimeoutMs, body.contains("channel"))
            : ban_summary::makeRequest(url, PublicStatusTimeoutMs);

        auto *reply = this->manager_.post(
            request, QJsonDocument(body).toJson(QJsonDocument::Compact));
        reply->setReadBufferSize(maxReplyBytes + 1);
        // After a service restart the client may still hold a local lease.
        // Confirm status once, without resending the signed request or
        // discarding access on a feature-specific 403.
        QObject::connect(reply, &QNetworkReply::finished, this,
                         [this, reply, generation = this->generation_] {
            if (generation != this->generation_ || this->reply_ ||
                !this->banStatusRefresh_.hasExpired() ||
                reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 403 ||
                reply->rawHeader("X-Noctis-Relay") != "1" ||
                !publicServerCredential())
                return;
            this->banStatusRefresh_ = QDeadlineTimer(30000);
            this->update(false);
        });
        QObject::connect(caller, &QObject::destroyed, reply, &QNetworkReply::abort);
        QTimer::singleShot(PublicStatusTimeoutMs, reply, [reply] {
            if (!reply->isFinished())
                reply->abort();
        });
        QObject::connect(reply, &QNetworkReply::readyRead, reply, [reply, maxReplyBytes] {
            if (reply->bytesAvailable() > maxReplyBytes)
                reply->abort();
        });
        return reply;
    }

    QJsonObject banDataReply(QNetworkReply &reply, int maxReplyBytes)
    {
        if (reply.error() != QNetworkReply::NoError ||
            reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200 ||
            reply.rawHeader("X-Noctis-Relay") != "1" ||
            reply.bytesAvailable() > maxReplyBytes)
        {
            return {};
        }
        return QJsonDocument::fromJson(reply.readAll()).object();
    }

    QNetworkReply *send(const QString &path, const PublicServerCredential &credential, int route,
                        bool automatic = false)
    {
        QNetworkRequest request(publicServerUrl(route, path));
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
        request.setTransferTimeout(PublicStatusTimeoutMs);
        request.setRawHeader("X-Noctis-Client", credential.id);
        request.setRawHeader("X-Noctis-Key", credential.key);
        request.setRawHeader("X-Noctis-Twitch", credential.twitchId);
        request.setRawHeader("X-Noctis-Version", MIST1X_VERSION);
        if (path == QStringLiteral("/client/status"))
            request.setRawHeader("X-Noctis-Notice", "1");
        if (path == QStringLiteral("/client/status") ||
            path == QStringLiteral("/client/start"))
        {
            const auto profile = modsaccess::installationId().toLatin1();
            request.setRawHeader("X-Noctis-Installation",
                                 profile.isEmpty() ? QByteArrayLiteral("invalid") : profile);
        }
        if (path == QStringLiteral("/client/start"))
            request.setRawHeader("X-Noctis-Login", this->login_);
        if (automatic)
            request.setRawHeader("X-Noctis-Automatic", "1");
        auto *reply = this->manager_.post(request, QByteArray{});
        // Qt's transfer timeout measures inactivity, not the whole operation.
        // The startup gate needs a known upper bound for both sequential routes.
        QTimer::singleShot(PublicStatusTimeoutMs, reply, [reply] {
            if (!reply->isFinished())
                reply->abort();
        });
        QObject::connect(reply, &QNetworkReply::readyRead, reply, [reply] {
            if (reply->bytesAvailable() > 8192)
                reply->abort();
        });
        return reply;
    }

    void query(bool interactive, bool application, int route, bool automatic = false)
    {
        if (!this->credential_)
            return;
        {
            QMutexLocker guard(&leaseMutex);
            // A previously registered installation may still be obtaining its
            // first lease when the tabs start requesting history.
            leasePending = (!lease || leaseExpiry.hasExpired()) &&
                (this->status_ == QStringLiteral("request") ||
                 this->status_ == QStringLiteral("approved") ||
                 this->status_ == QStringLiteral("reconnecting") ||
                 this->status_ == QStringLiteral("unavailable"));
        }
        const auto generation = this->generation_;
        auto *reply = this->send(application ? QStringLiteral("/client/start") : QStringLiteral("/client/status"),
                                 *this->credential_, route, automatic);
        this->reply_ = reply;
        QObject::connect(reply, &QNetworkReply::finished, this, [this, reply, generation, interactive, application, route, automatic] {
            reply->deleteLater();
            if (this->reply_ == reply)
                this->reply_ = nullptr;
            if (generation != this->generation_)
                return;
            const bool recognized = reply->rawHeader("X-Noctis-Relay") == "1";
            const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const auto result = QJsonDocument::fromJson(reply->readAll()).object();
            QString status = recognized ? result["status"].toString() : QString{};
            if (recognized && code == 429 && status.isEmpty())
                status = QStringLiteral("busy");
            if (recognized && (code == 401 || code == 403) && status.isEmpty())
                status = QStringLiteral("denied");
            if ((status == QStringLiteral("approved") || status == QStringLiteral("pending")) &&
                (code != 200 || reply->error() != QNetworkReply::NoError))
                status.clear();
            if (recognized && (code == 401 || code == 403))
            {
                this->setNotice(std::nullopt);
            }
            else if (recognized && code == 200 && reply->error() == QNetworkReply::NoError &&
                     (!application || status != QStringLiteral("approved")))
            {
                this->setNotice(noticeAfterStatus(this->notice_, status, result,
                                                  QDateTime::currentMSecsSinceEpoch()));
            }
            if (transientPublicStatus(status) && route == 0 &&
                (!automatic || autoApplicationEnabled()))
            {
                this->query(interactive, application, 1, automatic);
                return;
            }
            const bool clicked = interactive || this->requestClicked_;
            this->requestClicked_ = false;
            if (recognized && applicationAlreadyProcessed(status))
                rememberApplied(*this->credential_);
            if (!status.isEmpty())
                this->lastRoute_ = route;
            if (!application && clicked &&
                (status == QStringLiteral("request") || status == QStringLiteral("not_listed") ||
                 transientPublicStatus(status)))
            {
                this->query(false, true, route);
                return;
            }
            if (!application && !clicked &&
                shouldAutoApply(autoApplicationEnabled(),
                                getSettings()->mist1xShareId,
                                !this->uid_.isEmpty(),
                                QFileInfo::exists(appliedMarker(*this->credential_)),
                                status, this->status_))
            {
                this->applicationRetries_ = 0;
                this->query(false, true, route, true);
                return;
            }
            // A successful login and the directory write are independent
            // network operations. Retain the user's explicit consent while
            // the Worker/KV catches up; never create a request in background
            // without explicit consent. /client/start is idempotent for this credential.
            if (application && (status == QStringLiteral("not_listed") ||
                                transientPublicStatus(status)) &&
                (!automatic || autoApplicationEnabled()) &&
                this->applicationRetries_ < 12)
            {
                const int delay = 1000 * (1 << qMin(this->applicationRetries_, 4));
                ++this->applicationRetries_;
                this->applicationRetryQueued_ = true;
                this->status_ = QStringLiteral("registering");
                {
                    QMutexLocker guard(&leaseMutex);
                    leasePending = false;
                    if (!transientPublicStatus(status) || leaseExpiry.hasExpired())
                        lease.reset();
                }
                QTimer::singleShot(delay, this, [this, generation, automatic] {
                    if (generation != this->generation_ || !this->applicationRetryQueued_)
                        return;
                    this->applicationRetryQueued_ = false;
                    if (this->credential_ && getSettings()->mist1xShareId &&
                        (!automatic || autoApplicationEnabled()))
                        this->query(false, true, 0, automatic); // retry primary, then the ordinary backup
                    else
                        this->update(false);
                });
                return;
            }
            if (application && status == QStringLiteral("approved"))
            {
                // A repeated request for an already-approved installation must
                // still obtain a current session through the status endpoint.
                this->query(false, false, route);
                return;
            }
            if (status == QStringLiteral("approved") && publicLeaseSeconds(result) == 0)
                status = QStringLiteral("verify");
            bool stillAuthorized = false;
            {
                QMutexLocker guard(&leaseMutex);
                leasePending = false;
                if (status == QStringLiteral("approved"))
                {
                    lease = this->credential_;
                    leaseExpiry = QDeadlineTimer(1000 * publicLeaseSeconds(result));
                }
                else if (!transientPublicStatus(status) || leaseExpiry.hasExpired())
                    lease.reset();
                stillAuthorized = lease.has_value() && !leaseExpiry.hasExpired();
            }
            this->timer_.setInterval(transientPublicStatus(status) ? 5000 :
                status == QStringLiteral("approved")
                    ? std::clamp(publicLeaseSeconds(result) * 500, 1000, 25000)
                    : 25000);
            // Until the user explicitly tries again, distinguish a full
            // installation quota from an ordinary unregistered client.
            if (!application && !clicked && status == QStringLiteral("request") &&
                this->status_ == QStringLiteral("installation_limit"))
                return;
            // A temporary network error does not cancel an already submitted
            // application, or invalidate the code the user can give the owner.
            if (!application && !clicked && transientPublicStatus(status) &&
                (this->status_ == QStringLiteral("pending") ||
                 this->status_ == QStringLiteral("installation_limit")))
                return;
            this->status_ = transientPublicStatus(status) && stillAuthorized
                ? QStringLiteral("reconnecting")
                : status.isEmpty() || status == QStringLiteral("verify") ? QStringLiteral("unavailable") : status;
            this->requestCode_.clear();
            if (status == QStringLiteral("pending"))
            {
                const auto requestCode = result["code"].toString();
                static const QRegularExpression codePattern(QStringLiteral("\\A[0-9A-F]{8}\\z"));
                if (codePattern.match(requestCode).hasMatch())
                    this->requestCode_ = requestCode;
            }
        });
    }

    QNetworkAccessManager manager_;
    QTimer timer_;
    QTimer noticeTimer_;
    QDeadlineTimer banStatusRefresh_;
    std::optional<PublicServerNotice> notice_;
    QByteArray noticeBinding_;
    QPointer<QNetworkReply> reply_;
    boost::signals2::scoped_connection connection_;
    std::optional<PublicServerCredential> credential_;
    QByteArray uid_;
    QByteArray login_;
    quint64 generation_ = 0;
    int lastRoute_ = 0;
    bool requestClicked_ = false;
    bool applicationRetryQueued_ = false;
    int applicationRetries_ = 0;
    QString status_ = QStringLiteral("request");
    bool manualStatusRequested_ = false;
    QString requestCode_;
};

PublicAccess *controller = nullptr;

}  // namespace

void startPublicServerAccess()
{
    if (!controller)
        controller = new PublicAccess(QCoreApplication::instance());
}

bool shouldShowPublicServerPrompt()
{
    return !controller || controller->shouldShowPrompt();
}

void requestPublicServerAccess()
{
    startPublicServerAccess();
    controller->update(true);
}

bool hasPublicServerRequest()
{
    for (const auto &account : *getApp()->getAccounts()->twitch.accounts.readOnly())
    {
        if (!account || account->isAnon() ||
            !hasPublicServerRequestState(getApp()->getPaths().miscDirectory, {account->getUserId()}))
            continue;
        // A copied or corrupted DPAPI blob cannot provide access on this
        // computer. Only a usable existing credential suppresses the intro.
        CredentialState state = CredentialState::Missing;
        if (loadCredential(account->getUserId().toLatin1(), false, false, state))
            return true;
    }
    return false;
}

QString publicServerStatus()
{
    const auto status = controller ? controller->status() : QStringLiteral("request");
    if (status == QStringLiteral("approved") && publicServerCredential())
        return uiText("Noctis Server connected");
    if (status == QStringLiteral("reconnecting") && publicServerCredential())
        return uiText("Noctis Server connected. Rechecking access.");
    if (status == QStringLiteral("sign_in"))
        return uiText("Sign in to Twitch in Chatterino first.");
    if (status == QStringLiteral("participation"))
        return uiText("Noctis Server requires participation in the Noctis users list.");
    if (status == QStringLiteral("not_listed"))
        return uiText("Your account is not in the Noctis users list yet. Try again later.");
    if (status == QStringLiteral("registering"))
        return uiText("Registering your Noctis account. The application will be sent automatically.");
    if (status == QStringLiteral("credential_unreadable"))
        return uiText("The local Noctis access key cannot be read. Request access again to keep a backup and create a new application.");
    if (status == QStringLiteral("installation_limit"))
        return uiText("The limit of registered Noctis installations has been reached. Contact the server administrator.");
    if (status == QStringLiteral("pending"))
    {
        const auto code = controller->requestCode();
        return code.isEmpty() ? uiText("Waiting for Noctis Server to approve access.")
                              : uiText("Waiting for Noctis Server to approve access. Application code: %1").arg(code);
    }
    if (status == QStringLiteral("rejected") || status == QStringLiteral("blocked") || status == QStringLiteral("denied"))
        return uiText("Noctis Server access is unavailable for this account.");
    if (status == QStringLiteral("unavailable") || status == QStringLiteral("busy") ||
        status == QStringLiteral("reconnecting") || status == QStringLiteral("approved"))
    {
        if (controller && !controller->shouldShowOutage())
            return {};
        return uiText("Noctis Server is temporarily unavailable.");
    }
    return uiText("Request access to Noctis Server to connect.");
}

std::optional<PublicServerCredential> publicServerCredential()
{
    QMutexLocker guard(&leaseMutex);
    return leaseExpiry.hasExpired() ? std::nullopt : lease;
}

std::optional<PublicServerCredential> publicServerPolicyCredential()
{
    QMutexLocker guard(&leaseMutex);
    return policyCredential;
}

bool publicServerLeasePending()
{
    QMutexLocker guard(&leaseMutex);
    return leasePending && (!lease || leaseExpiry.hasExpired());
}

void rejectPublicServerLease(quint64 generation)
{
    {
        QMutexLocker guard(&leaseMutex);
        if (!lease || lease->generation != generation)
            return;
        lease.reset();
        leasePending = false;
    }
    postToThread([generation] {
        if (controller)
            controller->refreshAfterLeaseRejection(generation);
    });
}

std::optional<PublicServerNotice> publicServerNotice()
{
    return controller ? controller->notice() : std::nullopt;
}

void watchPublicServerNotice(QObject *lifetime, std::function<void()> changed)
{
    if (!lifetime || !changed)
        return;
    auto subscription = std::make_shared<boost::signals2::scoped_connection>(
        publicNoticeChanged.connect(std::move(changed)));
    QObject::connect(lifetime, &QObject::destroyed,
                     [subscription] { subscription->disconnect(); });
}

void requestPublicLastMessage(const QString &userId, QObject *lifetime,
                              LastMessageCallback done)
{
    if (!lifetime || !done)
        return;
    if (!controller)
        return done(std::nullopt);
    controller->requestLastMessage(userId, lifetime, std::move(done));
}

void requestPublicBanSummary(const QString &userId, QObject *caller,
                             PublicBanSummaryCallback callback)
{
    if (!caller || !callback)
    {
        return;
    }
    if (!controller)
    {
        callback(std::nullopt);
        return;
    }
    controller->requestBanSummary(userId, caller, std::move(callback));
}

void requestPublicBanHistory(const QString &userId, QString cursor, QObject *caller,
                             PublicBanHistoryCallback callback, const QString &channel)
{
    if (!caller || !callback)
        return;
    if (!controller)
    {
        callback(std::nullopt);
        return;
    }
    controller->requestBanHistory(userId, std::move(cursor), caller, std::move(callback), channel);
}

void requestPublicBanCounts(const QStringList &userIds, QObject *caller,
                            PublicBanCountsCallback callback)
{
    if (!caller || !callback)
    {
        return;
    }
    if (!controller)
    {
        callback(std::nullopt);
        return;
    }
    controller->requestBanCounts(userIds, caller, std::move(callback));
}

}  // namespace chatterino::noctis
