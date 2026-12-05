// SPDX-License-Identifier: MIT
#pragma once

#include "common/network/PublicBanSummaryProtocol.hpp"

namespace chatterino::noctis::ban_history {

inline constexpr int MaxReplyBytes = 64 * 1024;
inline constexpr int MaxRows = 20;

inline bool validCursor(QStringView cursor)
{
    static const QRegularExpression pattern(
        QStringLiteral(R"(\A[A-Za-z0-9_-]{0,128}\z)"));
    return pattern.matchView(cursor).hasMatch();
}

inline QJsonObject targetBody(QByteArrayView clientId, const QString &userId,
                              const QString &cursor)
{
    auto body = ban_summary::targetBody(clientId, userId);
    body.insert("cursor", cursor);
    return body;
}

inline QJsonObject proofBody(QByteArrayView keyHash, QByteArrayView clientId,
                             const QString &userId, const QString &cursor,
                             QByteArrayView nonce)
{
    QByteArray message("noctis-ban-history-v1\n");
    message.append(clientId)
        .append('\n')
        .append(userId.toLatin1())
        .append('\n')
        .append(cursor.toLatin1())
        .append('\n')
        .append(nonce);
    auto body = targetBody(clientId, userId, cursor);
    body.insert("nonce", QString::fromLatin1(nonce));
    body.insert("proof", QString::fromLatin1(
        QMessageAuthenticationCode::hash(message, keyHash,
                                         QCryptographicHash::Sha256).toHex()));
    return body;
}

inline std::optional<PublicBanHistoryStatus> readStatus(const QJsonValue &value)
{
    if (value == "unresolved")
        return PublicBanHistoryStatus::Unresolved;
    if (value == "unbanned")
        return PublicBanHistoryStatus::Unbanned;
    if (value == "returned")
        return PublicBanHistoryStatus::Returned;
    if (value == "superseded")
        return PublicBanHistoryStatus::Superseded;
    return std::nullopt;
}

inline std::optional<PublicBanHistoryPage> readPage(const QJsonObject &response,
                                                   const QString &userId,
                                                   QStringView cursor,
                                                   qint64 nowMs)
{
    if (response.size() != 2 || response.value("status") != "ok")
        return std::nullopt;
    const auto history = response.value("history").toObject();
    const auto rows = history.value("rows");
    const auto next = history.value("next_cursor");
    if (history.size() != 3 || history.value("user_id") != userId ||
        !rows.isArray() || !next.isString())
        return std::nullopt;

    const auto data = rows.toArray();
    auto nextCursor = next.toString();
    if (data.size() > MaxRows || !validCursor(nextCursor) ||
        (!nextCursor.isEmpty() && (nextCursor == cursor || data.isEmpty())))
        return std::nullopt;

    static const QRegularExpression channelPattern(
        QStringLiteral(R"(\A[a-z0-9_]{1,25}\z)"));
    PublicBanHistoryPage page{userId, {}, std::move(nextCursor)};
    page.rows.reserve(data.size());
    qint64 latest = nowMs + 60000;
    for (const auto &entry : data)
    {
        const auto row = entry.toObject();
        const auto at = row.value("at_ms").toInteger();
        auto channel = row.value("channel").toString();
        const auto status = readStatus(row.value("status"));
        const auto lift = row.value("lifted_at_ms");
        const auto hasLift = !lift.isUndefined();
        const auto liftedAt = lift.toInteger();
        const auto message = row.value("last_message");
        const auto automod = row.value("automod");
        if (row.size() != (hasLift ? 6 : 5) || at <= 0 || at > latest ||
            !channelPattern.match(channel).hasMatch() || !status ||
            (hasLift && (liftedAt < at || liftedAt > nowMs + 60000 ||
                         *status == PublicBanHistoryStatus::Unresolved)) ||
            !message.isString() || !automod.isBool())
            return std::nullopt;

        auto lastMessage = message.toString();
        if ((automod.toBool() && !lastMessage.isEmpty()) ||
            lastMessage.size() > 1000 || lastMessage.toUcs4().size() > 500)
            return std::nullopt;

        latest = at;
        page.rows.append({at, std::move(channel), *status,
                          hasLift ? std::optional<qint64>(liftedAt) : std::nullopt,
                          std::move(lastMessage), automod.toBool()});
    }
    return page;
}

}  // namespace chatterino::noctis::ban_history
