#pragma once

#include "common/network/PublicServerAccess.hpp"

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

}  // namespace chatterino::noctis
