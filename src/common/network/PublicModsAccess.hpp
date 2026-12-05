// SPDX-License-Identifier: MIT
#pragma once

#include <QByteArray>
#include <QSet>
#include <QString>

#include <functional>
#include <optional>

class QNetworkAccessManager;
class QObject;

namespace chatterino::noctis {
struct PublicServerCredential;
}

namespace chatterino::noctis::modsaccess {

struct Decision {
    bool installationBlocked = false;
    QSet<QString> revokedTwitchIds;

    bool allows(const QString &accountId) const;
    bool operator==(const Decision &) const = default;
};

struct Reply {
    std::optional<Decision> decision;
    QByteArray envelope;
};

struct CachedAccess {
    std::optional<Decision> last;
    // Keep the last signed decision on disk across disconnects and restarts.
    bool usable = false;

    bool allows(const QString &accountId) const;
    void apply(Reply reply, const QString &settingsDirectory);
};

// One UUID per settings directory, shared across Twitch accounts.
QString loadInstallationId(const QString &settingsDirectory);
QString installationId();

std::optional<Decision> verifyDecision(const QByteArray &envelope,
                                       const QByteArray &publicKey,
                                       const QString &installation,
                                       const QString &nonce);
bool writeDecisionCache(const QString &settingsDirectory,
                        const QByteArray &envelope);
CachedAccess readDecisionCache(const QString &settingsDirectory,
                               const QByteArray &publicKey,
                               const QString &installation);
CachedAccess cachedAccess(const QString &installation);
QByteArray requestProof(const PublicServerCredential &credential,
                        const QString &installation, const QString &nonce);

void requestDecision(QNetworkAccessManager &network, const QString &installation,
                     const PublicServerCredential &credential,
                     QObject *caller,
                     std::function<void(Reply)> callback);

}  // namespace chatterino::noctis::modsaccess
