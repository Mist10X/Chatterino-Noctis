// SPDX-License-Identifier: MIT
#pragma once

#include "messages/Message.hpp"

#include <pajlada/signals/signal.hpp>
#include <QHash>
#include <QList>
#include <QSet>

namespace chatterino::heldqueue {

// Accessed on the GUI thread only. Retain the actual held event rather than
// reconstructing a queue from rendered chat lines or from untrusted history.
struct Entry {
    MessagePtr message;
    QString userId, text, reason;
    QDateTime time;
};

struct Decision {
    QString id, moderatorId, moderatorLogin, status;
    QDateTime time;
};

struct Feed {
    QString holdSession, updateSession;
    QHash<QString, Entry> pending;
    QList<QString> order;
    QSet<QString> closed;
    QList<QString> closedOrder;
    QSet<QString> recorded;
    QList<Decision> history;
    bool interrupted = false;

    bool connected() const
    {
        return !holdSession.isEmpty() && !updateSession.isEmpty();
    }

    bool add(const QString &id, const Entry &entry)
    {
        if (id.isEmpty() || pending.contains(id) || closed.contains(id))
            return false;
        if (order.size() >= 500)
        {
            pending.remove(order.takeFirst());
            interrupted = true;
        }
        pending.insert(id, entry);
        order.append(id);
        return true;
    }

    bool finish(const QString &id, const Decision &decision)
    {
        if (id.isEmpty())
            return false;
        const bool removed = pending.remove(id) != 0;
        if (removed)
            order.removeOne(id);
        // An update can arrive on another connection before the hold itself.
        if (!closed.contains(id))
        {
            if (closedOrder.size() >= 2048)
                closed.remove(closedOrder.takeFirst());
            closed.insert(id);
            closedOrder.append(id);
        }
        if (decision.moderatorId.isEmpty() || recorded.contains(id) ||
            (decision.status != "approved" && decision.status != "denied"))
            return removed;
        if (history.size() >= 2048)
            recorded.remove(history.takeFirst().id);
        recorded.insert(id);
        history.append(decision);
        return true;
    }
};

inline auto &feeds()
{
    static QHash<QPair<QString, QString>, Feed> byRoomAndActor;
    return byRoomAndActor;
}

inline auto &changed()
{
    static pajlada::Signals::Signal<const QString &, const QString &> signal;
    return signal;
}

inline const Feed &snapshot(const QString &room, const QString &actor)
{
    static const Feed empty;
    const auto it = feeds().constFind({room, actor});
    return it == feeds().cend() ? empty : it.value();
}

inline int pendingCount(const QString &room, const QString &actor)
{
    return int(snapshot(room, actor).pending.size());
}

inline QList<Decision> decisions(const QString &room, const QString &actor)
{
    return snapshot(room, actor).history;
}

enum class Link { Ready, Interrupted, Unsubscribed };

inline void link(const QString &room, const QString &actor, const QString &session,
                 bool holds, Link state)
{
    if (room.isEmpty() || actor.isEmpty() || session.isEmpty())
        return;
    if (state != Link::Ready && !feeds().contains({room, actor}))
        return;
    auto &feed = feeds()[{room, actor}];
    auto &current = holds ? feed.holdSession : feed.updateSession;
    if (state == Link::Ready)
    {
        if (current == session)
            return;
        current = session;
    }
    else
    {
        if (current != session)
            return;
        current.clear();
        // Decisions might have been missed while the socket was down.
        // Old holds must never regain their action buttons after reconnect.
        feed.pending.clear();
        feed.order.clear();
        feed.interrupted = true;
        if (state == Link::Unsubscribed && feed.holdSession.isEmpty() &&
            feed.updateSession.isEmpty())
            feeds().remove({room, actor});
    }
    changed().invoke(room, actor);
}

inline bool hold(const QString &room, const QString &actor, const QString &id, const Entry &entry)
{
    if (room.isEmpty() || actor.isEmpty() || id.isEmpty())
        return false;
    auto &feed = feeds()[{room, actor}];
    if (!feed.add(id, entry))
        return false;
    changed().invoke(room, actor);
    return true;
}

inline void resolve(const QString &room, const QString &actor, const QString &id,
                    const Decision &decision = {})
{
    if (room.isEmpty() || actor.isEmpty() || id.isEmpty())
        return;
    // A real EventSub decision can race the queued subscription notification.
    // A late HTTP callback, on the other hand, must not recreate a removed feed.
    if (decision.id.isEmpty() && !feeds().contains({room, actor}))
        return;
    if (feeds()[{room, actor}].finish(id, decision))
        changed().invoke(room, actor);
}

}  // namespace chatterino::heldqueue
