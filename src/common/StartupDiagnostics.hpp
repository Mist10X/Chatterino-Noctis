// SPDX-License-Identifier: MIT
#pragma once

#include <QHash>
#include <QMutex>
#include <QMutexLocker>
#include <QString>
#include <QStringList>

#include <array>
#include <chrono>
#include <utility>

namespace chatterino::startupdiag {

// Per-process counters only. Never keep chat text, account IDs, room names,
// network addresses or a copy of the user's server status (it can carry a code).
struct Session {
    qint64 first = 0;
    qint64 firstLine = -1;
    qint64 firstJoin = -1;
    qint64 firstPage = -1;
    quint64 joins = 0;
    quint64 loginTimeouts = 0;
    quint64 joinTimeouts = 0;
    quint64 denials = 0;
    QString stage;
    quint64 received = 0;
    quint64 accepted = 0;
    quint64 muted = 0;
    quint64 filtered = 0;
    quint64 shown = 0;
    quint64 failures = 0;
    std::array<quint64, 3> pages{};
    quint64 incoming = 0;
    quint64 delivered = 0;
    int index = 0;
};

struct Store {
    QMutex mutex;
    QHash<size_t, Session> rooms;
    const std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();

    qint64 now() const
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - this->started).count();
    }
};

inline Store &store()
{
    static Store state;
    return state;
}

template <typename F>
inline void update(const QString &name, F action)
{
    if (name.isEmpty())
        return;
    auto &data = store();
    QMutexLocker lock(&data.mutex);
    auto hash = qHash(name.toLower(), QHashSeed::globalSeed());
    auto it = data.rooms.find(hash);
    if (it == data.rooms.end())
    {
        if (data.rooms.size() >= 128)
            return;
        Session initial;
        initial.index = int(data.rooms.size()) + 1;
        initial.first = data.now();
        it = data.rooms.insert(hash, initial);
    }
    action(it.value(), data);
}

inline void liveReceived(const QString &name)
{
    update(name, [](Session &s, const Store &data) {
        ++s.received;
        if (s.firstLine < 0)
            s.firstLine = data.now() - s.first;
    });
}

inline void liveAccepted(const QString &name)
{
    update(name, [](Session &s, const Store &) { ++s.accepted; });
}

enum class View { Shown, Muted, Filtered };

inline void view(const QString &name, View what)
{
    update(name, [what](Session &s, const Store &) {
        if (what == View::Muted)
            ++s.muted;
        else if (what == View::Filtered)
            ++s.filtered;
        else
            ++s.shown;
    });
}

inline void stage(const QString &name, const QString &value)
{
    update(name, [&](Session &s, const Store &data) {
        s.stage = value;
        if (value == u"irc_joined" && s.firstJoin < 0)
            s.firstJoin = data.now() - s.first;
        else if (value == u"irc_join" || value == u"irc_join_retry")
            ++s.joins;
        else if (value == u"irc_login_timeout")
            ++s.loginTimeouts;
        else if (value == u"irc_join_timeout")
            ++s.joinTimeouts;
        else if (value == u"irc_join_denied")
            ++s.denials;
    });
}

inline void historyPage(const QString &name, int source, qsizetype received,
                        qsizetype delivered)
{
    if (source < 0 || source >= 3)
        return;
    update(name, [&](Session &s, const Store &data) {
        if (s.firstPage < 0)
            s.firstPage = data.now() - s.first;
        ++s.pages[size_t(source)];
        if (received > 0) s.incoming += quint64(received);
        if (delivered > 0) s.delivered += quint64(delivered);
    });
}

inline void historyError(const QString &name)
{
    update(name, [](Session &s, const Store &) { ++s.failures; });
}

inline QString report()
{
    auto &data = store();
    QMutexLocker lock(&data.mutex);
    QStringList lines;
    lines << QStringLiteral("room stage joined_ms firstIRC_ms history_ms attempts loginTimeouts joinTimeouts denied received accepted views muted filtered historyIn historyOut main backup raw errors");
    for (const auto &s : std::as_const(data.rooms))
    {
        QStringList row{QString::number(s.index), s.stage.isEmpty() ? QStringLiteral("-") : s.stage,
                        QString::number(s.firstJoin), QString::number(s.firstLine),
                        QString::number(s.firstPage)};
        for (auto v : {s.joins, s.loginTimeouts, s.joinTimeouts, s.denials,
                       s.received, s.accepted, s.shown, s.muted, s.filtered, s.incoming,
                       s.delivered, s.pages[0], s.pages[1], s.pages[2], s.failures})
            row << QString::number(v);
        lines << row.join(u' ');
    }
    return lines.join(u'\n');
}
}  // namespace chatterino::startupdiag
