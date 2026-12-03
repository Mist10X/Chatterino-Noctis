// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include <QHash>
#include <QString>

namespace chatterino {

// Names seen in live streams, saved statistics, clips and Helix. GUI thread.
inline QString twitchCategoryName(const QString &id, const QString &name = {})
{
    static QHash<QString, QString> names{
        {QStringLiteral("509658"), QStringLiteral("Just Chatting")}};
    if (!name.isEmpty() && !id.isEmpty())
    {
        names.insert(id, name);
        return name;
    }
    return names.value(id);
}

}  // namespace chatterino
