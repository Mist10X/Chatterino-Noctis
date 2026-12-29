#pragma once

#include <QJsonObject>
#include <QString>

#include <algorithm>

namespace chatterino::noctis {

inline constexpr int PublicStatusTimeoutMs = 4500;
inline constexpr int PublicStatusStartupWaitMs = 2 * PublicStatusTimeoutMs + 1000;
// Directory lookup alone can take 5 s. Keep the separate tab startup
// budget and ordinary content RPCs independent of registration latency.
inline constexpr int PublicAccessTimeoutMs = 8000;
inline constexpr int PublicApplicationWindowMs = 15 * 60 * 1000;

inline int publicApplicationRetryDelay(int failures, bool busy)
{
    const int delay = 1000 << std::clamp(failures, 0, 5);
    return busy ? std::max(delay, 5000) : delay;
}

inline int publicPendingPollDelay(int polls)
{
    return std::min(25000, 2000 << std::clamp(polls, 0, 4));
}

inline bool transientPublicStatus(const QString &status)
{
    return status.isEmpty() || status == QStringLiteral("unavailable") ||
           status == QStringLiteral("busy");
}

inline bool applicationAlreadyProcessed(const QString &status)
{
    return status == QStringLiteral("pending") || status == QStringLiteral("approved") ||
           status == QStringLiteral("rejected") || status == QStringLiteral("blocked") ||
           status == QStringLiteral("denied");
}

inline bool shouldAutoApply(bool consent, bool participating, bool signedIn,
                            bool alreadyApplied, const QString &remoteStatus,
                            const QString &previousStatus)
{
    return consent && participating && signedIn && !alreadyApplied &&
           remoteStatus == QStringLiteral("request") &&
           !applicationAlreadyProcessed(previousStatus) &&
           previousStatus != QStringLiteral("stopped") &&
           previousStatus != QStringLiteral("resume") &&
           previousStatus != QStringLiteral("installation_limit") &&
           previousStatus != QStringLiteral("credential_unreadable");
}

inline int publicLeaseSeconds(const QJsonObject &result)
{
    // Older servers omitted the expiry and granted 75 seconds.
    if (!result.contains("lease_seconds"))
        return 65;
    const auto seconds = result.value("lease_seconds").toInt(-1);
    return std::clamp(seconds, 0, 65);
}

}  // namespace chatterino::noctis
