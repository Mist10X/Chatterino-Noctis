// SPDX-License-Identifier: MIT
#pragma once

#include <QByteArray>
#include <QDateTime>
#include <algorithm>
#include <chrono>

namespace chatterino::noctis {

inline std::chrono::milliseconds retryAfterDelay(const QByteArray &header)
{
    const auto value = header.trimmed();
    bool numeric = false;
    auto seconds = value.toLongLong(&numeric);
    if (!numeric)
    {
        auto date = QString::fromLatin1(value);
        if (date.endsWith(u" GMT"))
            date.replace(date.size() - 3, 3, QStringLiteral("+0000"));
        const auto time = QDateTime::fromString(date, Qt::RFC2822Date);
        if (!time.isValid()) return {};
        seconds = (QDateTime::currentDateTimeUtc().msecsTo(time) + 999) / 1000;
    }
    // A longer Retry-After needs no periodic timer. Demand checks the deadline.
    return std::chrono::seconds(std::clamp<qint64>(seconds, 0, 315360000));
}

// Keep short throttles out of the immediate retry loop. For a long
// backoff, leave recovery to the next regular snapshot.
inline int channelEmoteRetryMs(const QByteArray &header)
{
    const auto ms = retryAfterDelay(header).count();
    return ms > 120000 ? -1 : std::max(2000, static_cast<int>(ms));
}

}  // namespace chatterino::noctis
