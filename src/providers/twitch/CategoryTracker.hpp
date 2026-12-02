#pragma once

#include "Application.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "providers/twitch/CategoryTrackerState.hpp"
#include "providers/twitch/ModeratorReplyFeatures.hpp"
#include "providers/twitch/TwitchAccount.hpp"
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

inline State legacyObservation(const QString &uid)
{
    const auto account = getApp()->getAccounts()->twitch.getCurrent();
    if (!account || account->isAnon() || !moderator::validUserId(account->getUserId()))
        return {};
    const auto dir = moderator::categoryDirectory(getApp()->getPaths().settingsDirectory,
                                                 account->getUserId());
    const auto saved = moderator::readCategory(dir.filePath(uid + ".json"));
    return saved.seen <= QDateTime::currentSecsSinceEpoch()
               ? moderator::asRoomObservation(saved)
               : State{};
}

inline State latest(const QString &uid)
{
    const auto cached = states().value(uid);
    if (!validUid(uid) || getApp()->isTest())
        return cached;
    const auto file = getApp()->getPaths().settingsDirectory + "/category-tracker/" + uid + ".json";
    const auto saved = State::decode(readObject(file));
    auto observed = saved.seen >= cached.seen ? saved : cached;
    if (!observed.stream.isEmpty() && (!observed.uncertain || cached.stream == observed.stream))
        return observed;
    return recoverLegacyHistory(std::move(observed), legacyObservation(uid));
}

inline void observe(const QString &uid, const QString &stream, const QString &id,
                    const QString &title, QDateTime streamStart)
{
    if (!validUid(uid) || stream.isEmpty() || id.isEmpty() || !streamStart.isValid())
        return;
    auto &entries = states();
    const QDir dir(getApp()->getPaths().settingsDirectory + "/category-tracker");
    if (getApp()->isTest())
        entries[uid].observe(stream, id, title, streamStart.toSecsSinceEpoch(), QDateTime::currentSecsSinceEpoch());
    else
    {
        const auto &cached = entries[uid];
        const auto legacy = cached.stream != stream || cached.uncertain
                                ? legacyObservation(uid)
                                : State{};
        entries[uid] = updateFile(dir, uid, stream, id, title, streamStart.toSecsSinceEpoch(),
                                  QDateTime::currentSecsSinceEpoch(), false, legacy);
    }
}

}  // namespace chatterino::categorytracker
