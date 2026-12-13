#pragma once

#include "common/network/PublicServerAccess.hpp"
#include "common/network/PublicServerAccessPolicy.hpp"

#include <QJsonDocument>
#include <QJsonObject>
#include <QUuid>

namespace chatterino::noctis {

inline std::optional<PublicServerNotice> readPublicServerNotice(
    const QJsonValue &value, qint64 nowMs)
{
    if (!value.isObject())
        return std::nullopt;

    const auto object = value.toObject();
    const auto id = object.value("id").toString();
    const auto uuid = QUuid(id);
    const auto type = object.value("type").toString();
    const auto text = object.value("text").toString();
    const auto expiry = object.value("expires_at_ms").toInteger();
    constexpr int maxCodepoints = 280;
    if (object.size() != 4 || uuid.isNull() ||
        uuid.toString(QUuid::WithoutBraces) != id ||
        (type != QStringLiteral("maintenance") && type != QStringLiteral("info")) ||
        expiry <= 0 || expiry <= nowMs || text.size() > 2 * maxCodepoints ||
        text.trimmed().isEmpty() || !text.isValidUtf16() ||
        text.toUcs4().size() > maxCodepoints)
    {
        return std::nullopt;
    }

    for (const auto character : text)
    {
        if (character.category() == QChar::Other_Control && character != u'\n')
        {
            return std::nullopt;
        }
    }
    return PublicServerNotice{id, type, text, expiry};
}

// A banner is informational. Its lifetime is independent of the short-lived
// relay lease. Only an authoritative status update can withdraw or replace it.
inline std::optional<PublicServerNotice> noticeAfterStatus(
    std::optional<PublicServerNotice> current, const QString &status,
    const QJsonObject &result, qint64 nowMs)
{
    if (current && current->expiresAtMs <= nowMs)
        current.reset();
    if (transientPublicStatus(status))
        return current;
    if (status != QStringLiteral("approved"))
        return std::nullopt;
    if (publicLeaseSeconds(result) == 0)
        return current;
    const auto value = result.value("notice");
    if (value.isNull())
        return std::nullopt;
    if (auto notice = readPublicServerNotice(value, nowMs))
        return notice;
    // Missing or malformed data is not the server's explicit "notice": null.
    return current;
}

inline QByteArray noticeCacheBinding(const PublicServerCredential &credential,
                                     const QString &installation)
{
    if (credential.twitchId.isEmpty() || credential.id.isEmpty() || installation.isEmpty())
        return {};
    return QByteArrayLiteral("noctis-notice-v1:") + credential.twitchId + ':' +
           credential.id + ':' + installation.toLatin1();
}

inline QByteArray serializePublicNotice(const PublicServerNotice &notice)
{
    return QJsonDocument(QJsonObject{
        {"id", notice.id},
        {"type", notice.type},
        {"text", notice.text},
        {"expires_at_ms", notice.expiresAtMs},
    }).toJson(QJsonDocument::Compact);
}

}  // namespace chatterino::noctis
