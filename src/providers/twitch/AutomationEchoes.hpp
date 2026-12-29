// SPDX-License-Identifier: MIT
#pragma once

#include "providers/twitch/AutomationOrigin.hpp"

#include <QCache>
#include <QDeadlineTimer>
#include <QList>

namespace chatterino::automationorigin {

// Last-resort protection for an echo stripped of BOTH wire markers. Only
// accepted local sends are eligible. Consume the pending slot on marked echoes
// too, so a later identical manual question is independent of the bot's text.
class Echoes
{
public:
    void sent(const QString &room, const QString &uid, const QString &parent,
              const QString &wire)
    {
        if (room.isEmpty() || uid.isEmpty() || !hasMark(wire))
            return;
        auto *rows = this->pending_.object(uid);
        if (!rows)
        {
            rows = new QList<Pending>;
            this->pending_.insert(uid, rows);
        }
        prune(*rows);
        if (rows->size() >= 128)
            rows->removeFirst();
        rows->append({room, parent, normalize(wire), QDeadlineTimer(15000)});
    }

    bool observe(const QString &room, const QString &uid, const QString &parent,
                 const QString &id, const QString &wire, const QString &nonce)
    {
        const bool automatic = isAutomatic(wire, nonce);
        if (this->matched(id))
            return true;
        auto *rows = this->pending_.object(uid);
        if (!rows || id.isEmpty())
            return automatic;
        prune(*rows);
        if (rows->isEmpty())
        {
            this->pending_.remove(uid);
            return automatic;
        }
        if (!automatic && !nonce.isEmpty())
            return false; // a different, explicitly identified manual write
        const auto plain = normalize(wire);
        auto body = plain;
        if (!parent.isEmpty() && body.startsWith(u'@') && body.contains(u' '))
            body = body.mid(body.indexOf(u' ') + 1);
        for (auto it = rows->begin(); it != rows->end(); ++it)
        {
            if (it->room != room || it->parent != parent ||
                (it->body != body && it->body != plain))
                continue;
            rows->erase(it);
            this->matched_.insert(id, new bool(true));
            return true;
        }
        return automatic;
    }

    bool matched(const QString &id) const
    {
        return !id.isEmpty() && this->matched_.contains(id);
    }

private:
    struct Pending {
        QString room, parent, body;
        QDeadlineTimer deadline;
    };
    static void prune(QList<Pending> &rows)
    {
        while (!rows.isEmpty() && rows.first().deadline.hasExpired())
            rows.removeFirst();
    }
    static QString normalize(const QString &wire)
    {
        auto body = clean(wire).simplified();
        if (body.endsWith(u" \u034f"))
            body.chop(2);
        return body;
    }
    QCache<QString, QList<Pending>> pending_{16};
    QCache<QString, bool> matched_{1024};
};

// IRC dispatch and Twitch sends run on the GUI thread.
inline Echoes &echoes()
{
    static Echoes state;
    return state;
}

}  // namespace chatterino::automationorigin
