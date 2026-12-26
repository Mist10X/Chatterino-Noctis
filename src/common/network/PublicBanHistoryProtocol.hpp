// SPDX-License-Identifier: MIT
#pragma once

#include "common/network/PublicBanSummaryProtocol.hpp"

namespace chatterino::noctis::ban_history {

inline constexpr int MaxReplyBytes = 64 * 1024;
inline constexpr int MaxRows = 20;

inline QNetworkRequest makeRequest(const QUrl &url, int timeoutMs, bool channelDetail = false)
{
    auto request = ban_summary::makeRequest(url, timeoutMs);
    // Both challenge and proof opt in. Legacy servers can still return v1.
    request.setRawHeader("X-Noctis-Ban-History", channelDetail ? "3" : "2");
    request.setRawHeader("X-Noctis-Ban-Context", "2");
    // Older servers continue to return a pair when they ignore this extension.
    request.setRawHeader("X-Noctis-Ban-Third", "1");
    return request;
}

inline bool validCursor(QStringView cursor)
{
    static const QRegularExpression pattern(
        QStringLiteral(R"(\A[A-Za-z0-9_-]{0,128}\z)"));
    return pattern.matchView(cursor).hasMatch();
}

inline bool validChannel(QStringView channel)
{
    static const QRegularExpression pattern(
        QStringLiteral(R"(\A[a-z0-9_]{1,25}\z)"));
    return pattern.matchView(channel).hasMatch();
}

inline QJsonObject targetBody(QByteArrayView clientId, const QString &userId,
                              const QString &cursor, const QString &channel = {})
{
    auto body = ban_summary::targetBody(clientId, userId);
    body.insert("cursor", cursor);
    if (!channel.isEmpty())
        body.insert("channel", channel);
    return body;
}

inline QJsonObject proofBody(QByteArrayView keyHash, QByteArrayView clientId,
                             const QString &userId, const QString &cursor,
                             QByteArrayView nonce, const QString &channel = {})
{
    QByteArray message("noctis-ban-history-v1\n");
    message.append(clientId)
        .append('\n')
        .append(userId.toLatin1())
        .append('\n');
    if (!channel.isEmpty())
        message.append(channel.toLatin1()).append('\n');
    message.append(cursor.toLatin1())
        .append('\n')
        .append(nonce);
    auto body = targetBody(clientId, userId, cursor, channel);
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
                                                   qint64 nowMs,
                                                   const QString &requestedChannel = {})
{
    if (response.size() != 2 || response.value("status") != "ok")
        return std::nullopt;
    const auto history = response.value("history").toObject();
    const auto rows = history.value("rows");
    const auto next = history.value("next_cursor");
    const bool scoped = !requestedChannel.isEmpty();
    const bool counted = history.contains("total_bans") && !scoped;
    const auto total = history.value("total_bans").toInteger(-1);
    if (history.size() != (scoped ? 5 : counted ? 4 : 3) ||
        (scoped && (history.value("channel") != requestedChannel || !validChannel(requestedChannel))) ||
        ((counted || scoped) && total < 0) || history.value("user_id") != userId ||
        !rows.isArray() || !next.isString())
        return std::nullopt;

    const auto data = rows.toArray();
    auto nextCursor = next.toString();
    if (data.size() > MaxRows || (scoped && data.size() > total) || !validCursor(nextCursor) ||
        (!nextCursor.isEmpty() && (nextCursor == cursor || data.isEmpty())))
        return std::nullopt;

    PublicBanHistoryPage page{userId, {}, std::move(nextCursor)};
    if (counted || scoped)
        page.totalBans = total;
    page.rows.reserve(data.size());
    qint64 pageCount = 0;
    QStringList seenChannels;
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
        const auto previous = row.value("previous_message");
        const auto third = row.value("third_message");
        const auto automod = row.value("automod");
        const auto count = row.value("ban_count").toInteger(-1);
        if (row.size() != (hasLift ? 6 : 5) + int(counted) + int(!previous.isUndefined()) + int(!third.isUndefined()) ||
            (!counted && row.contains("ban_count")) ||
            (counted && (count < 1 || count > total - pageCount ||
                         seenChannels.contains(channel))) ||
            at <= 0 || at > latest ||
            !validChannel(channel) || (scoped && channel != requestedChannel) || !status ||
            (hasLift && (liftedAt < at || liftedAt > nowMs + 60000 ||
                         *status == PublicBanHistoryStatus::Unresolved)) ||
            !message.isString() || !automod.isBool())
            return std::nullopt;

        auto lastMessage = message.toString();
        if ((automod.toBool() && !lastMessage.isEmpty()) ||
            lastMessage.size() > 1000 || lastMessage.toUcs4().size() > 500)
            return std::nullopt;
        if (!previous.isUndefined())
        {
            const auto earlier = previous.toString();
            if (lastMessage.isEmpty() || earlier.trimmed().isEmpty() ||
                earlier.size() > 1000 || earlier.toUcs4().size() > 500)
                return std::nullopt;
            lastMessage = QStringLiteral("• ") + earlier + QStringLiteral("\n• ") + lastMessage;
        }
        if (!third.isUndefined())
        {
            const auto oldest = third.toString();
            if (previous.isUndefined() || oldest.trimmed().isEmpty() ||
                oldest.size() > 1000 || oldest.toUcs4().size() > 500)
                return std::nullopt;
            lastMessage.prepend(QStringLiteral("• ") + oldest + u'\n');
        }

        latest = at;
        if (counted)
        {
            pageCount += count;
            seenChannels.append(channel);
        }
        page.rows.append({at, std::move(channel), *status,
                          hasLift ? std::optional<qint64>(liftedAt) : std::nullopt,
                          std::move(lastMessage), automod.toBool(),
                          counted ? std::optional<qint64>(count) : std::nullopt});
    }
    return page;
}

}  // namespace chatterino::noctis::ban_history
