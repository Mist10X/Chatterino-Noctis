// SPDX-License-Identifier: MIT
#pragma once

#include "providers/twitch/UsercardBadges.hpp"

namespace chatterino::usercardbadges {

// A card can show IRC tags before Twitch returns the inventory. An actual
// inventory of zero or two items is valid and must never trigger retries.
inline QString countText(int count)
{
    if (count < 0)
        return count == -1 ? QStringLiteral("…") : QStringLiteral("–");
    return QString::number(count);
}

inline bool retryable(const QString &error)
{
    return !error.contains(QStringLiteral("identity no longer matches")) &&
           !error.startsWith(QStringLiteral("Не удалось определить")) &&
           !error.startsWith(QStringLiteral("Twitch API Error:"));
}

constexpr int transientCacheMs = 1000;

struct Request {
    using Success = std::function<void(QVector<GqlBadge>)>;
    using Failure = std::function<void(const QString &)>;
    std::function<bool()> current;
    std::function<void(Success, Failure)> fetch;
    std::function<void(int, std::function<void()>)> later;
    Success success;
    Failure failure;

    void start(int attempt = 0) const
    {
        if (!this->current())
            return;
        this->fetch(
            [check = this->current, done = this->success](QVector<GqlBadge> items) {
                if (check())
                    done(std::move(items));
            },
            [request = *this, attempt](const QString &error) {
                if (!request.current())
                    return;
                if (attempt < 2 && retryable(error))
                {
                    request.later(attempt == 0 ? 1600 : 4500,
                                  [request, attempt] { request.start(attempt + 1); });
                    return;
                }
                request.failure(error);
            });
    }
};

}  // namespace chatterino::usercardbadges
