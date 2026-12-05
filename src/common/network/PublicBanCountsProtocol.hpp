// SPDX-License-Identifier: MIT
#pragma once

#include "common/network/PublicBanSummaryProtocol.hpp"

namespace chatterino::noctis::ban_counts {

inline constexpr int MaxReplyBytes = 8192;

inline bool validUserIds(const QStringList &userIds)
{
    if (userIds.isEmpty() || userIds.size() > PUBLIC_BAN_COUNTS_LIMIT)
    {
        return false;
    }
    for (qsizetype i = 0; i < userIds.size(); ++i)
    {
        if (!ban_summary::validUserId(userIds[i]) ||
            (i > 0 && userIds[i - 1].compare(userIds[i]) >= 0))
        {
            return false;
        }
    }
    return true;
}

inline QJsonObject targetBody(QByteArrayView clientId,
                              const QStringList &userIds)
{
    return {{"client_id", QString::fromLatin1(clientId)},
            {"user_ids", QJsonArray::fromStringList(userIds)}};
}

inline QByteArray proof(QByteArrayView keyHash, QByteArrayView clientId,
                        const QStringList &userIds, QByteArrayView nonce)
{
    QByteArray message("noctis-ban-counts-v1\n");
    message.append(clientId);
    for (const auto &userId : userIds)
    {
        message.append('\n').append(userId.toUtf8());
    }
    message.append('\n').append(nonce);
    return QMessageAuthenticationCode::hash(message, keyHash,
                                            QCryptographicHash::Sha256)
        .toHex();
}

inline QJsonObject proofBody(QByteArrayView keyHash, QByteArrayView clientId,
                             const QStringList &userIds, QByteArrayView nonce)
{
    auto body = targetBody(clientId, userIds);
    body.insert("nonce", QString::fromLatin1(nonce));
    body.insert("proof", QString::fromLatin1(
        proof(keyHash, clientId, userIds, nonce)));
    return body;
}

inline std::optional<PublicBanCounts> readCounts(const QJsonObject &response,
                                                const QStringList &userIds,
                                                qint64 nowMs)
{
    if (!validUserIds(userIds) || response.size() != 2 ||
        response.value("status") != "ok")
    {
        return std::nullopt;
    }
    const auto batch = response.value("batch").toObject();
    const auto ids = batch.value("user_ids");
    const auto counts = batch.value("ban_counts");
    const auto unresolved = batch.value("unresolved_channel_counts");
    const auto timestamp = batch.value("snapshot_at_ms").toInteger(-1);
    if (batch.size() != 4 || !ids.isArray() || !counts.isArray() ||
        !unresolved.isArray() ||
        timestamp <= 0 || timestamp > nowMs + 60000)
    {
        return std::nullopt;
    }
    const auto idRows = ids.toArray();
    const auto countRows = counts.toArray();
    const auto unresolvedRows = unresolved.toArray();
    if (idRows.size() != userIds.size() || countRows.size() != userIds.size() ||
        unresolvedRows.size() != userIds.size())
    {
        return std::nullopt;
    }
    PublicBanCounts result{{}, {}, timestamp};
    result.counts.reserve(userIds.size());
    result.unresolvedChannelCounts.reserve(userIds.size());
    for (qsizetype i = 0; i < userIds.size(); ++i)
    {
        const auto count = countRows[i].toInteger(-1);
        const auto unresolvedCount = unresolvedRows[i].toInteger(-1);
        if (!idRows[i].isString() || idRows[i].toString() != userIds[i] ||
            count < 0 || unresolvedCount < 0 || unresolvedCount > count)
        {
            return std::nullopt;
        }
        result.counts.insert(userIds[i], count);
        result.unresolvedChannelCounts.insert(userIds[i], unresolvedCount);
    }
    return result;
}

}  // namespace chatterino::noctis::ban_counts
