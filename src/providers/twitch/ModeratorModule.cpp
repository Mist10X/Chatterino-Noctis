#include "providers/twitch/ModeratorModule.hpp"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <openssl/evp.h>
#include <cstdlib>
#include <algorithm>

namespace chatterino::moderator {
namespace {
constexpr int MAX_ENVELOPE = 96 * 1024;
constexpr int MAX_SOURCE = 16 * 1024;
constexpr int MAX_ACCESS_IDS = 500;
constexpr qint64 MAX_AGE = 91LL * 24 * 60 * 60;

bool verifySignature(const QByteArray &key, const QByteArray &data,
                     const QByteArray &signature)
{
    if (key.size() != 32 || signature.size() != 64)
        return false;
    using Key = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;
    using Context = std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)>;
    Key pkey(EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr,
                 reinterpret_cast<const unsigned char *>(key.constData()), key.size()),
             EVP_PKEY_free);
    Context ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    return pkey && ctx &&
        EVP_DigestVerifyInit(ctx.get(), nullptr, nullptr, nullptr, pkey.get()) == 1 &&
        EVP_DigestVerify(ctx.get(),
            reinterpret_cast<const unsigned char *>(signature.constData()), signature.size(),
            reinterpret_cast<const unsigned char *>(data.constData()), data.size()) == 1;
}
}

QByteArray ownerPublicKey()
{
    return QByteArray::fromBase64("3GB9OcyrH3zdcuR5xZAkeoyhQgO1AhhHpsJmWnU8owM=");
}

bool validUserId(const QString &id)
{
    static const QRegularExpression re(QStringLiteral("\\A[1-9][0-9]{0,19}\\z"));
    return re.match(id).hasMatch();
}

bool Policy::allowsAccount(const QString &id) const
{
    return validUserId(id) && !revoked.contains(id) &&
           (openAccess || allowed.contains(id));
}

bool validChannel(const QString &login)
{
    static const QRegularExpression re(QStringLiteral("\\A[a-z0-9_]{1,25}\\z"));
    return re.match(login).hasMatch();
}

bool validReply(const QString &text)
{
    static const QRegularExpression controls(QStringLiteral("[\\x00-\\x1f\\x7f]"));
    const auto trimmed = text.trimmed();
    return !trimmed.isEmpty() && trimmed.size() <= 500 &&
        !trimmed.startsWith(u'/') && !trimmed.startsWith(u'.') &&
        !trimmed.contains(controls);
}

std::optional<Policy> verifyPolicy(const QByteArray &envelope,
                                   const QByteArray &publicKey, const QDateTime &now)
{
    if (envelope.isEmpty() || envelope.size() > MAX_ENVELOPE)
        return {};
    const auto outer = QJsonDocument::fromJson(envelope).object();
    const auto data = QByteArray::fromBase64(outer.value("payload").toString().toLatin1(),
                                            QByteArray::AbortOnBase64DecodingErrors);
    const auto signature = QByteArray::fromBase64(outer.value("signature").toString().toLatin1(),
                                                 QByteArray::AbortOnBase64DecodingErrors);
    if (data.isEmpty() || !verifySignature(publicKey, data, signature))
        return {};
    const auto payload = QJsonDocument::fromJson(data).object();
    const auto issued = QDateTime::fromString(payload.value("issued_at").toString(), Qt::ISODate);
    const auto expires = QDateTime::fromString(payload.value("expires_at").toString(), Qt::ISODate);
    const auto revision = payload.value("revision").toInteger(0);
    if (payload.value("schema").toInt() != 1 || revision <= 0 ||
        !issued.isValid() || !expires.isValid() || issued > now.addSecs(300) ||
        expires <= now || issued.secsTo(expires) <= 0 ||
        issued.secsTo(expires) > MAX_AGE)
        return {};
    Policy p;
    p.revision = revision;
    p.expires = expires;
    p.version = payload.value("module_version").toString();
    const auto legacyCooldown = payload.value("min_cooldown_seconds").toInt(-1);
    // Keep the legacy floor for v2.0.4 clients; the signed optional field
    // authorizes a separate per-channel floor for newer clients.
    p.minimumCooldown = payload.contains("min_channel_cooldown_seconds")
        ? payload.value("min_channel_cooldown_seconds").toInt(-1)
        : legacyCooldown;
    p.maximumRules = payload.value("max_rules").toInt();
    // Keep the legacy signed endpoint working without evaluating or
    // retaining scripts. Only the exact published engine is recognized.
    const auto engine = payload.value("engine").toString().toUtf8();
    if (engine.isEmpty() || engine.size() > MAX_SOURCE)
        return std::nullopt;
    if (engine != "noctis-native-v1" &&
        QCryptographicHash::hash(engine, QCryptographicHash::Sha256).toHex() !=
            "840f48481d27b38adfad7358c521fc49300177bcc6d9b432fa11e565f6be5f7f")
        return std::nullopt;
    p.source = "noctis-native-v1";
    p.digest = QCryptographicHash::hash(data, QCryptographicHash::Sha256);
    static const QRegularExpression versionRe(QStringLiteral("\\A[0-9]{1,4}\\.[0-9]{1,4}\\.[0-9]{1,4}\\z"));
    if (!versionRe.match(p.version).hasMatch() ||
        legacyCooldown < 3 || legacyCooldown > 300 ||
        p.minimumCooldown < 0 || p.minimumCooldown > 300 ||
        p.maximumRules < 1 || p.maximumRules > 200 ||
        !payload.value("allowed_twitch_ids").isArray())
        return {};
    const auto ids = payload.value("allowed_twitch_ids").toArray();
    if (ids.size() > MAX_ACCESS_IDS)
        return {};
    for (const auto &id : ids)
    {
        if (!id.isString() || !validUserId(id.toString()))
            return {};
        p.allowed.insert(id.toString());
    }
    const auto accessMode = payload.value("access_mode");
    const auto revoked = payload.value("revoked_twitch_ids");
    if (!accessMode.isUndefined() || !revoked.isUndefined())
    {
        if (accessMode.toString() != u"open" || !revoked.isArray())
            return {};
        const auto revokedIds = revoked.toArray();
        if (revokedIds.size() > MAX_ACCESS_IDS)
            return {};
        for (const auto &id : revokedIds)
        {
            const auto uid = id.toString();
            // The older host uses the allowed list alone. A contradictory
            // manifest could revoke an account only on updated clients.
            if (!validUserId(uid) || p.allowed.contains(uid) ||
                p.revoked.contains(uid))
                return {};
            p.revoked.insert(uid);
        }
        p.openAccess = true;
    }
    return p;
}

bool permitted(const Policy *policy, const QString &account, const QString &roleAccount,
               const QSet<QString> &moderated, const QString &channel,
               bool fresh, bool currentModerator)
{
    return policy && fresh && policy->expires > QDateTime::currentDateTimeUtc() &&
        account == roleAccount && policy->allowsAccount(account) && currentModerator &&
        validChannel(channel) && moderated.contains(channel);
}

} // namespace chatterino::moderator
