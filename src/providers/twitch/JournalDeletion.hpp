// SPDX-License-Identifier: MIT
#pragma once

#include <QDateTime>
#include <QList>
#include <QString>

#include <utility>

namespace chatterino::journalDeletion {

// Channel Moderate v2 delivers the deleted text and its message ID. The
// GraphQL action ID is NOT that ID. Do not equate messages by time alone.
struct Event {
    QString actor, room, uid, moderator, messageId, body;
    qint64 time;
};

inline QList<Event> &recent()
{
    static QList<Event> events; // GUI thread only
    return events;
}

inline void remember(const QString &actor, const QString &room, const QString &uid,
                     const QString &moderator, const QString &messageId, const QString &body,
                     const QDateTime &stamp)
{
    if (actor.isEmpty() || room.isEmpty() || uid.isEmpty() || moderator.isEmpty() ||
        messageId.isEmpty() || body.isEmpty() || !stamp.isValid())
        return;
    auto &events = recent();
    while (events.size() >= 512)
        events.removeFirst();
    events.append(Event{actor, room, uid, moderator, messageId, body, stamp.toMSecsSinceEpoch()});
}

inline QString confirmedBody(const QString &actor, const QString &room, const QString &uid,
                             const QString &moderator, qint64 actionTime,
                             const QString &detail, const QString &text)
{
    QString found;
    for (const auto &event : std::as_const(recent()))
    {
        if (event.actor != actor || event.room != room || event.uid != uid ||
            event.moderator != moderator || qAbs(event.time - actionTime) > 5000)
            continue;
        // Exact ID or full text overlap, never an approximate timestamp match.
        const auto separator = text.indexOf(u'\n');
        const auto matchesBody = separator >= 0 &&
            QStringView(text).sliced(separator + 1) == event.body;
        if (detail != event.body && text != event.body && !matchesBody &&
            !text.contains(event.messageId) && !detail.contains(event.messageId))
            continue;
        if (!found.isEmpty() && event.body != found)
            return {};
        found = event.body;
    }
    return found;
}

}  // namespace chatterino::journalDeletion
