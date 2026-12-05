// SPDX-License-Identifier: MIT
#include "common/network/PublicModsAccess.hpp"

#include "Application.hpp"
#include "common/Args.hpp"
#include "common/network/PublicServerAccess.hpp"
#include "common/network/PublicServerEndpoints.hpp"
#include "providers/twitch/ModeratorModule.hpp"
#include "singletons/Paths.hpp"

#include <QDir>
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QMessageAuthenticationCode>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QSaveFile>
#include <QTimer>
#include <QUuid>
#include <openssl/evp.h>

#include <memory>

namespace chatterino::noctis::modsaccess {
namespace {

constexpr auto ID_FILE = "noctis-mods-installation-id";
constexpr auto CACHE_FILE = "noctis-mods-last-decision.json";
constexpr auto CACHE_MARKER = "noctis-mods-last-decision.seen";
constexpr int ID_BYTES = 36;
constexpr int MAX_REVOCATIONS = 1024;
constexpr int MAX_REPLY_BYTES = 40 * 1024;
constexpr int TIMEOUT_MS = 6000;

const QByteArray &decisionKey()
{
#ifdef NOCTIS_MODS_ACCESS_PUBLIC_KEY_HEX
    static const auto key = QByteArray::fromHex(NOCTIS_MODS_ACCESS_PUBLIC_KEY_HEX);
#else
    static const QByteArray key;
#endif
    return key;
}

QString cachePath(const QString &directory)
{
    return QDir(directory).filePath(QString::fromLatin1(CACHE_FILE));
}

bool validUUID(const QString &id)
{
    const QUuid uuid(id);
    return id.size() == ID_BYTES && !uuid.isNull() &&
           uuid.toString(QUuid::WithoutBraces) == id;
}

QByteArray decodeBase64(const QJsonValue &value)
{
    if (!value.isString())
        return {};
    const auto encoded = value.toString().toLatin1();
    const auto decoded = QByteArray::fromBase64(
        encoded, QByteArray::AbortOnBase64DecodingErrors);
    return decoded.toBase64() == encoded ? decoded : QByteArray{};
}

bool verifySignature(const QByteArray &key, const QByteArray &data,
                     const QByteArray &signature)
{
    if (key.size() != 32 || data.isEmpty() || signature.size() != 64)
        return false;
    using Key = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;
    using Context = std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)>;
    const Key pkey(EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr,
                       reinterpret_cast<const unsigned char *>(key.constData()),
                       key.size()), EVP_PKEY_free);
    const Context context(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    return pkey && context &&
           EVP_DigestVerifyInit(context.get(), nullptr, nullptr, nullptr,
                                pkey.get()) == 1 &&
           EVP_DigestVerify(context.get(),
               reinterpret_cast<const unsigned char *>(signature.constData()),
               signature.size(),
               reinterpret_cast<const unsigned char *>(data.constData()),
               data.size()) == 1;
}

using Callback = std::function<void(Reply)>;

void send(QNetworkAccessManager &network, const QString &installation,
          const PublicServerCredential &credential,
          const QByteArray &key, int route, QObject *caller, Callback callback)
{
    const auto nonce = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const auto proof = requestProof(credential, installation, nonce);
    if (proof.isEmpty())
    {
        callback({});
        return;
    }
    QNetworkRequest request(publicServerUrl(route, QStringLiteral("/client/mods-access")));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute,
                         QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute,
                         QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute,
                         QNetworkRequest::Manual);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader("Cache-Control", "no-store");
    request.setRawHeader("X-Noctis-Client", credential.id);
    request.setRawHeader("X-Noctis-Mods-Proof", proof);
    request.setTransferTimeout(TIMEOUT_MS);
    const QJsonObject body{{"installation_id", installation}, {"nonce", nonce}};
    auto *reply = network.post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
    QObject::connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
    QObject::connect(caller, &QObject::destroyed, reply, &QNetworkReply::abort);
    QObject::connect(reply, &QNetworkReply::readyRead, reply, [reply] {
        if (reply->bytesAvailable() > MAX_REPLY_BYTES)
            reply->abort();
    });
    QTimer::singleShot(TIMEOUT_MS, reply, [reply] {
        if (!reply->isFinished())
            reply->abort();
    });
    QObject::connect(reply, &QNetworkReply::finished, caller,
        [&network, installation, credential, key, route, caller, nonce, reply,
         callback = std::move(callback)]() mutable {
            const auto code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const auto error = reply->error();
            const bool transportError = error == QNetworkReply::ConnectionRefusedError ||
                error == QNetworkReply::RemoteHostClosedError ||
                error == QNetworkReply::HostNotFoundError || error == QNetworkReply::TimeoutError ||
                error == QNetworkReply::OperationCanceledError ||
                error == QNetworkReply::TemporaryNetworkFailureError ||
                error == QNetworkReply::NetworkSessionFailedError ||
                error == QNetworkReply::ProxyConnectionRefusedError ||
                error == QNetworkReply::ProxyConnectionClosedError ||
                error == QNetworkReply::ProxyNotFoundError ||
                error == QNetworkReply::ProxyTimeoutError;
            const bool tunnelUnavailable = (code >= 500 && code <= 599) ||
                (code == 0 && transportError && reply->bytesAvailable() <= MAX_REPLY_BYTES);
            if (route == 0 && tunnelUnavailable)
            {
                send(network, installation, credential, key, 1, caller,
                     std::move(callback));
                return;
            }
            if (code != 200 || error != QNetworkReply::NoError ||
                reply->rawHeader("X-Noctis-Relay") != "1" ||
                reply->bytesAvailable() > MAX_REPLY_BYTES)
            {
                callback({});
                return;
            }
            auto envelope = reply->readAll();
            auto decision = verifyDecision(envelope, key, installation, nonce);
            callback(Reply{std::move(decision), std::move(envelope)});
        });
}

}  // namespace

bool Decision::allows(const QString &accountId) const
{
    return !this->installationBlocked && moderator::validUserId(accountId) &&
           !this->revokedTwitchIds.contains(accountId);
}

bool CachedAccess::allows(const QString &accountId) const
{
    return this->usable && this->last && this->last->allows(accountId);
}

void CachedAccess::apply(Reply reply, const QString &settingsDirectory)
{
    if (!reply.decision)
        return;
    const QFileInfo cache(cachePath(settingsDirectory));
    if (this->usable && this->last == reply.decision && cache.isFile() &&
        !cache.isSymLink())
        return;
    this->usable = writeDecisionCache(settingsDirectory, reply.envelope);
    this->last = std::move(reply.decision);
}

QString loadInstallationId(const QString &settingsDirectory)
{
    if (settingsDirectory.isEmpty() || !QDir(settingsDirectory).exists())
        return {};
    const auto path = QDir(settingsDirectory).filePath(QString::fromLatin1(ID_FILE));
    const auto read = [&path]() -> QString {
        const QFileInfo info(path);
        QFile file(path);
        if (info.isSymLink() || !info.isFile() || !file.open(QIODevice::ReadOnly) ||
            file.size() != ID_BYTES)
            return {};
        const auto id = QString::fromLatin1(file.read(ID_BYTES + 1));
        return validUUID(id) ? id : QString{};
    };
    if (const QFileInfo info(path); info.exists() || info.isSymLink())
        return read();

    QLockFile lock(path + QStringLiteral(".lock"));
    if (!lock.tryLock(0))
        return {};
    // Another Chatterino process may have created the ID before we got the lock.
    if (const QFileInfo info(path); info.exists() || info.isSymLink())
        return read();

    const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(id.toLatin1()) != ID_BYTES ||
        !file.commit())
        return {};
    return read();
}

QString installationId()
{
    if (getApp()->isTest())
        return {};
    const auto &args = getApp()->getArgs();
    if (args.safeMode || args.uiSnapshot || args.dontSaveSettings || args.isolationReport)
        return {};
    return loadInstallationId(getApp()->getPaths().settingsDirectory);
}

std::optional<Decision> verifyDecision(const QByteArray &envelope,
                                       const QByteArray &publicKey,
                                       const QString &installation,
                                       const QString &nonce)
{
    if (envelope.isEmpty() || envelope.size() > MAX_REPLY_BYTES ||
        !validUUID(installation) || (!nonce.isEmpty() && !validUUID(nonce)))
        return {};
    const auto outer = QJsonDocument::fromJson(envelope).object();
    if (outer.size() != 2)
        return {};
    const auto bytes = decodeBase64(outer.value("payload"));
    const auto signature = decodeBase64(outer.value("signature"));
    if (!verifySignature(publicKey, bytes, signature))
        return {};
    const auto payload = QJsonDocument::fromJson(bytes).object();
    const auto signedNonce = payload.value("nonce").toString();
    if (payload.size() != 5 || payload.value("version").toDouble() != 1 ||
        payload.value("installation_id").toString() != installation ||
        !validUUID(signedNonce) || (!nonce.isEmpty() && signedNonce != nonce) ||
        !payload.value("installation_blocked").isBool() ||
        !payload.value("revoked_twitch_ids").isArray())
        return {};

    const auto revoked = payload.value("revoked_twitch_ids").toArray();
    if (revoked.size() > MAX_REVOCATIONS)
        return {};
    Decision decision;
    decision.installationBlocked = payload.value("installation_blocked").toBool();
    QString previous;
    for (const auto &value : revoked)
    {
        const auto id = value.toString();
        if (!moderator::validUserId(id) || id <= previous)
            return {};
        decision.revokedTwitchIds.insert(id);
        previous = id;
    }
    return decision;
}

bool writeDecisionCache(const QString &settingsDirectory,
                        const QByteArray &envelope)
{
    if (settingsDirectory.isEmpty() || envelope.isEmpty() ||
        envelope.size() > MAX_REPLY_BYTES)
        return false;
    const auto path = cachePath(settingsDirectory);
    const auto marker = QDir(settingsDirectory).filePath(QString::fromLatin1(CACHE_MARKER));
    if (QFileInfo(path).isSymLink() || QFileInfo(marker).isSymLink())
        return false;
    if (!QFileInfo(marker).isFile())
    {
        // The marker is committed first: a broken cache after a previously
        // synced response must never be treated like a brand-new install.
        QFile seen(marker);
        if (!seen.open(QIODevice::WriteOnly | QIODevice::NewOnly))
            return false;
        seen.close();
    }
    QSaveFile file(path);
    if (file.open(QIODevice::WriteOnly) && file.write(envelope) == envelope.size() &&
        file.commit())
        return true;
    file.cancelWriting();
    // If a valid new decision could not be saved, discard the older cache
    // where possible. The marker keeps it fail-closed on next startup.
    QFile::remove(path);
    return false;
}

CachedAccess readDecisionCache(const QString &settingsDirectory,
                               const QByteArray &publicKey,
                               const QString &installation)
{
    if (settingsDirectory.isEmpty() || !validUUID(installation) ||
        publicKey.size() != 32 || publicKey == moderator::ownerPublicKey())
        return {};
    const QFileInfo info(cachePath(settingsDirectory));
    if (!info.exists() && !info.isSymLink())
    {
        const QFileInfo seen(QDir(settingsDirectory).filePath(QString::fromLatin1(CACHE_MARKER)));
        return {.usable = !seen.exists() && !seen.isSymLink()};
    }
    QFile file(info.filePath());
    if (info.isSymLink() || !info.isFile() || !file.open(QIODevice::ReadOnly) ||
        file.size() <= 0 || file.size() > MAX_REPLY_BYTES)
        return {};
    // The full envelope carries its original nonce inside the signed payload.
    // Unlike a new online response it is not bound to a new request.
    auto decision = verifyDecision(file.read(MAX_REPLY_BYTES + 1),
                                   publicKey, installation, {});
    return {decision, decision.has_value()};
}

QByteArray requestProof(const PublicServerCredential &credential,
                        const QString &installation, const QString &nonce)
{
    if (!validUUID(QString::fromLatin1(credential.id)) ||
        credential.key.size() != 43 || !validUUID(installation) || !validUUID(nonce))
        return {};
    const auto key = QCryptographicHash::hash(credential.key, QCryptographicHash::Sha256);
    const QByteArray message = "noctis-mods-access-v1\n" + credential.id + '\n' +
        installation.toLatin1() + '\n' + nonce.toLatin1();
    return QMessageAuthenticationCode::hash(message, key, QCryptographicHash::Sha256).toHex();
}

CachedAccess cachedAccess(const QString &installation)
{
    return readDecisionCache(getApp()->getPaths().settingsDirectory,
                             decisionKey(), installation);
}

void requestDecision(QNetworkAccessManager &network, const QString &installation,
                     const PublicServerCredential &credential,
                     QObject *caller, Callback callback)
{
    const auto &key = decisionKey();
    if (key.size() == 32 && key != moderator::ownerPublicKey() && validUUID(installation))
    {
        send(network, installation, credential, key, 0, caller, std::move(callback));
        return;
    }
    callback({});
}

}  // namespace chatterino::noctis::modsaccess
