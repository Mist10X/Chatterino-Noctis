#pragma once

#include <QByteArrayView>
#include <QJsonObject>
#include <QString>

#include <algorithm>
#include <optional>

namespace chatterino::noctis {

inline constexpr int PublicStatusTimeoutMs = 4500;
inline constexpr int PublicStatusStartupWaitMs = 2 * PublicStatusTimeoutMs + 1000;

inline bool transientPublicStatus(const QString &status)
{
    return status.isEmpty() || status == QStringLiteral("unavailable") ||
           status == QStringLiteral("busy");
}

inline void updatePublicServerPrompt(std::optional<bool> &allowed,
                                     QByteArrayView suppressHeader)
{
    if (suppressHeader == "1")
        allowed = false;
    else if (suppressHeader == "0")
        allowed = true;
}

inline bool showPublicServerOutage(bool promptAllowed, bool manualRequest)
{
    return promptAllowed || manualRequest;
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
