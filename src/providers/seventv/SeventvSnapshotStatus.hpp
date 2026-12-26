// SPDX-License-Identifier: MIT

#pragma once

#include <QJsonObject>
#include <QNetworkRequest>

namespace chatterino::seventv {

enum class ChannelSnapshot { Complete, NoSet, Incomplete };

inline ChannelSnapshot classifySnapshot(const QJsonObject &data, const QString &room)
{
    const auto id = data.value("id").toString();
    if (!id.isEmpty() && id != room)
        return ChannelSnapshot::Incomplete;
    const auto set = data.value("emote_set");
    if (set.isNull() && !id.isEmpty())
        return ChannelSnapshot::NoSet;
    if (set.toObject().value("emotes").isArray())
        return ChannelSnapshot::Complete;
    return ChannelSnapshot::Incomplete;
}

// Internal routing hint for one failed read, never sent as an HTTP header.
inline constexpr auto IncompleteSnapshotRetry =
    static_cast<QNetworkRequest::Attribute>(QNetworkRequest::User + 53);

}  // namespace chatterino::seventv
