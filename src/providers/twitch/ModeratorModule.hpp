#pragma once

// Owner-authorized Noctis Moderator module. Do not remove or bypass the
// permission checks or substitute unsigned updates. See tools/moderator/AUTHOR-NOTICE.md.

#include <QByteArray>
#include <QDateTime>
#include <QSet>
#include <QStringList>
#include <memory>
#include <optional>
#include <vector>

namespace chatterino::moderator {

struct Policy {
    qint64 revision = 0;
    QString version;
    QDateTime expires;
    QSet<QString> allowed;
    QSet<QString> revoked;
    bool openAccess = false;
    QByteArray source;
    QByteArray digest;
    int minimumCooldown = 5;
    int maximumRules = 100;

    bool allowsAccount(const QString &id) const;
};

QByteArray ownerPublicKey();
std::optional<Policy> verifyPolicy(const QByteArray &envelope,
                                   const QByteArray &publicKey,
                                   const QDateTime &now);
bool validUserId(const QString &id);
bool validChannel(const QString &login);
bool validReply(const QString &text);

// Checks the current account and the separately verified moderator role.
bool permitted(const Policy *policy, const QString &account,
               const QString &roleAccount, const QSet<QString> &moderated,
               const QString &channel, bool fresh, bool currentModerator);

} // namespace chatterino::moderator
