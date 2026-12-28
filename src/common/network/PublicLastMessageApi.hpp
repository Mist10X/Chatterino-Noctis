// SPDX-License-Identifier: MIT
#pragma once

#include <QJsonObject>
#include <QRegularExpression>
#include <QString>

#include <functional>
#include <optional>

class QObject;

namespace chatterino::noctis {

struct PublicLastMessageResult {
    QString channel;
    qint64 atMs = 0;
};

using LastMessageCallback = std::function<void(std::optional<PublicLastMessageResult>)>;

inline bool validLastMessageUser(const QString &id)
{
    static const QRegularExpression digits(QStringLiteral(R"(\A[1-9][0-9]{0,19}\z)"));
    return digits.match(id).hasMatch();
}

// Empty result = the server has no recent public message, nullopt = request failed.
inline std::optional<PublicLastMessageResult> parseLastMessage(
    const QJsonObject &obj, const QString &id, qint64 now)
{
    if (!validLastMessageUser(id) || obj.size() != 2 || obj.value("user").toString() != id)
        return std::nullopt;
    const auto value = obj.value("last");
    if (value.isNull())
        return PublicLastMessageResult{};
    const auto last = value.toObject();
    const auto channel = last.value("channel").toString();
    const auto at = last.value("at_ms").toInteger();
    static const QRegularExpression login(QStringLiteral(R"(\A[a-z0-9_]{1,25}\z)"));
    if (last.size() != 2 || !login.match(channel).hasMatch() ||
        at <= 0 || at > now + 60000 || at <= now - 86400000)
        return std::nullopt;
    return PublicLastMessageResult{channel, at};
}

void requestPublicLastMessage(const QString &userId, QObject *lifetime,
                              LastMessageCallback done);

}  // namespace chatterino::noctis
