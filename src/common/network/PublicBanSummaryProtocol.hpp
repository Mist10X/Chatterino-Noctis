// SPDX-License-Identifier: MIT
#pragma once

#include "common/network/PublicServerAccess.hpp"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QMessageAuthenticationCode>
#include <QNetworkRequest>
#include <QRegularExpression>

#include <algorithm>
#include <utility>

namespace chatterino::noctis::ban_summary {

inline constexpr int MaxReplyBytes = 8192;

inline bool validUserId(QStringView userId)
{
    static const QRegularExpression pattern(
        QStringLiteral(R"(\A[1-9][0-9]{0,24}\z)"));
    return pattern.matchView(userId).hasMatch();
}

inline QNetworkRequest makeRequest(const QUrl &url, int timeoutMs)
{
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader,
                      QStringLiteral("application/json"));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute,
                         QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute,
                         QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute,
                         QNetworkRequest::Manual);
    request.setTransferTimeout(timeoutMs);
    return request;
}

inline QJsonObject targetBody(QByteArrayView clientId, const QString &userId)
{
    return {{"client_id", QString::fromLatin1(clientId)}, {"user_id", userId}};
}

inline QByteArray challengeNonce(const QJsonObject &response)
{
    static const QRegularExpression pattern(
        QStringLiteral(R"(\A[A-Za-z0-9_-]{43}\z)"));
    const auto nonce = response.value("nonce").toString();
    if (response.size() != 3 || response.value("status") != "challenge" ||
        response.value("expires_in").toInteger() != 30 ||
        !pattern.match(nonce).hasMatch())
    {
        return {};
    }
    return nonce.toLatin1();
}

inline QByteArray proof(QByteArrayView keyHash, QByteArrayView clientId,
                        QByteArrayView userId, QByteArrayView nonce)
{
    QByteArray message("noctis-ban-summary-v1\n");
    message.append(clientId).append('\n').append(userId).append('\n').append(nonce);
    return QMessageAuthenticationCode::hash(message, keyHash,
                                            QCryptographicHash::Sha256)
        .toHex();
}

inline QJsonObject proofBody(QByteArrayView keyHash, QByteArrayView clientId,
                             const QString &userId, QByteArrayView nonce)
{
    auto body = targetBody(clientId, userId);
    body.insert("nonce", QString::fromLatin1(nonce));
    body.insert("proof", QString::fromLatin1(proof(keyHash, clientId,
                                                  userId.toLatin1(), nonce)));
    return body;
}

inline std::optional<PublicBanSummary>
readSummary(const QJsonObject &response, const QString &userId, qint64 nowMs)
{
    if (response.size() != 2 || response.value("status") != "ok")
    {
        return std::nullopt;
    }
    const auto value = response.value("summary").toObject();
    const auto count = value.value("ban_count").toInteger(-1);
    const auto unresolved = value.value("unresolved_channel_count").toInteger(-1);
    const auto timestamp = value.value("snapshot_at_ms").toInteger(-1);
    const auto channels = value.value("channels");
    if (value.size() != 6 || value.value("user_id") != userId ||
        value.value("coverage") != "observed_only" || unresolved < 0 ||
        count < unresolved || timestamp <= 0 ||
        timestamp > nowMs + 60000 || !channels.isArray())
    {
        return std::nullopt;
    }
    const auto rows = channels.toArray();
    if (rows.size() != std::min<qint64>(unresolved, 100))
    {
        return std::nullopt;
    }

    static const QRegularExpression channelPattern(
        QStringLiteral(R"(\A[a-z0-9_]{1,25}\z)"));
    QStringList names;
    names.reserve(rows.size());
    for (const auto &row : rows)
    {
        const auto name = row.toString();
        if (!channelPattern.match(name).hasMatch() ||
            (!names.isEmpty() && names.back().compare(name) >= 0))
        {
            return std::nullopt;
        }
        names.append(name);
    }
    return PublicBanSummary{userId, count, unresolved, std::move(names),
                            timestamp};
}

}  // namespace chatterino::noctis::ban_summary
