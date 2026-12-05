#pragma once

#include "Application.hpp"
#include "providers/twitch/CategoryTrackerState.hpp"
#include "singletons/Paths.hpp"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <algorithm>

namespace chatterino::categorytracker {

inline QHash<QString, State> &states()
{
    static QHash<QString, State> entries;
    return entries;
}

State latest(const QString &uid);
void observe(const QString &uid, const QString &stream, const QString &id,
             const QString &title, QDateTime streamStart);

}  // namespace chatterino::categorytracker
