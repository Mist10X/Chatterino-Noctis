#pragma once

#include "common/network/NetworkResult.hpp"

#include <QDateTime>
#include <algorithm>

namespace chatterino::recentmessages::detail {

inline std::optional<int> historyRetryDelayMs(const NetworkResult &result,
                                               int retries,
                                               const QDateTime &now)
{
    constexpr int maxRetries = 3;
    constexpr int maxDelaySeconds = 60;
    if (retries < 0 || retries >= maxRetries)
        return {};
    const auto status = result.status().value_or(0);
    const auto hint = result.retryAfter().trimmed();
    if (status != 429 && !(status == 503 && !hint.isEmpty()))
        return {};
    if (hint.isEmpty())
        return 1000 * (1 << retries);

    bool numeric = false;
    qint64 delay = hint.toLongLong(&numeric);
    if (!numeric)
    {
        auto dateText = QString::fromLatin1(hint);
        // HTTP-date uses the literal GMT, whereas Qt's RFC parser on
        // Windows expects a numeric offset.
        if (dateText.endsWith(QStringLiteral(" GMT")))
            dateText.replace(dateText.size() - 3, 3, QStringLiteral("+0000"));
        const auto date = QDateTime::fromString(dateText, Qt::RFC2822Date);
        if (!date.isValid() || !now.isValid())
            return {};
        delay = (std::max<qint64>(0, now.msecsTo(date)) + 999) / 1000;
    }
    // Longer server-requested pauses must not be shortened by the client.
    if (delay < 0 || delay > maxDelaySeconds)
        return {};
    return int(std::max<qint64>(1, delay)) * 1000;
}

}  // namespace chatterino::recentmessages::detail
