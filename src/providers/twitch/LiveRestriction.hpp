// SPDX-License-Identifier: MIT
#pragma once

#include <QCache>
#include <QDateTime>
#include <QString>

#include <optional>

namespace chatterino::liveRestriction {

// GUI thread only. Short-lived evidence for the card while Twitch's query
// catches up. Never restore it from disk, or use it to authorize an action.
enum class Kind { Ban, Timeout, Lift };

struct Fact {
    Kind kind;
    QDateTime at;
    QDateTime until;
};

inline QCache<QString, Fact> recent(1024);

inline QString key(const QString &account, const QString &room, const QString &target)
{
    return room + u'/' + account + u'/' + target;
}

inline void observe(const QString &account, const QString &room, const QString &target,
                    Fact fact, const QDateTime &now = QDateTime::currentDateTimeUtc())
{
    if (account.isEmpty() || room.isEmpty() || target.isEmpty() || !fact.at.isValid() ||
        fact.at < now.addSecs(-60) || fact.at > now.addSecs(5) ||
        (fact.kind == Kind::Timeout && (!fact.until.isValid() || fact.until <= fact.at ||
                                      fact.until > fact.at.addDays(14).addSecs(1))))
        return;
    const auto id = key(account, room, target);
    if (const auto *last = recent.object(id);
        last && (last->at > fact.at ||
                 (last->at == fact.at && last->kind == Kind::Lift)))
        return;
    recent.insert(id, new Fact(fact));
}

inline std::optional<Fact> lookup(const QString &account, const QString &room,
                                  const QString &target,
                                  const QDateTime &now = QDateTime::currentDateTimeUtc())
{
    const auto *fact = recent.object(key(account, room, target));
    if (!fact || fact->at < now.addSecs(-60) || fact->at > now.addSecs(5) ||
        (fact->kind == Kind::Timeout && fact->until <= now))
        return std::nullopt;
    return *fact;
}

inline void disconnectRoom(const QString &room)
{
    for (const auto &id : recent.keys())
        if (id.startsWith(room + u'/'))
            recent.remove(id);
}

}  // namespace chatterino::liveRestriction
