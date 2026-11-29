#pragma once

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStringList>

namespace chatterino::noctis {

inline bool hasPublicServerRequestState(const QString &directory,
                                        const QStringList &accountIds)
{
    static const QRegularExpression uidPattern(QStringLiteral("\\A[1-9][0-9]{0,19}\\z"));
    for (const auto &uid : accountIds)
    {
        if (!uidPattern.match(uid).hasMatch())
            continue;
        // This file is created only when the user explicitly requests access.
        // Merely detecting it does not decrypt or validate the credential,
        // grant access, or make a network request. A pending applicant already
        // knows about the server as well.
        const QFileInfo file(QDir(directory).filePath(
            QStringLiteral("noctis-relay-%1.dpapi").arg(uid)));
        if (file.isFile() && file.size() > 0 && file.size() <= 4096)
            return true;
    }
    return false;
}

}  // namespace chatterino::noctis
