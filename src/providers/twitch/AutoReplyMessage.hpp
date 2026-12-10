// SPDX-License-Identifier: MIT
#pragma once

#include <QRegularExpression>
#include <QString>

namespace chatterino::autoreply {

inline QString withAuthorMention(const QString &login, const QString &text)
{
    static const QRegularExpression loginPattern(
        QStringLiteral("\\A[a-zA-Z0-9_]{1,25}\\z"));
    if (text.isEmpty() || login.size() + 2 + text.size() > 500 ||
        !loginPattern.match(login).hasMatch())
    {
        return {};
    }
    return u'@' + login + u' ' + text;
}

}  // namespace chatterino::autoreply
