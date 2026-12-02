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

inline State latest(const QString &uid)
{
    const auto cached = states().value(uid);
    if (!validUid(uid) || getApp()->isTest())
        return cached;
    const auto file = getApp()->getPaths().settingsDirectory + "/category-tracker/" + uid + ".json";
    const auto saved = State::decode(readObject(file));
    return saved.seen >= cached.seen ? saved : cached;
}

inline void observe(const QString &uid, const QString &stream, const QString &id,
                    const QString &title, QDateTime streamStart)
{
    if (uid.isEmpty() || stream.isEmpty() || id.isEmpty() || !streamStart.isValid())
        return;
    for (auto c : uid)
        if (c < u'0' || c > u'9')
            return;
    auto &entries = states();
    const QDir dir(getApp()->getPaths().settingsDirectory + "/category-tracker");
    if (getApp()->isTest())
        entries[uid].observe(stream, id, title, streamStart.toSecsSinceEpoch(), QDateTime::currentSecsSinceEpoch());
    else
        entries[uid] = updateFile(dir, uid, stream, id, title,
            streamStart.toSecsSinceEpoch(), QDateTime::currentSecsSinceEpoch());
}

}  // namespace chatterino::categorytracker
