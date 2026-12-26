#pragma once

#include <QDateTime>
#include <QSet>
#include <QString>

namespace chatterino {

// A single user gesture may need to walk many already-cached pages. Keep
// independent source cursors in the card, never infer one from a live timestamp.
struct UsercardHistoryWalk {
    static constexpr int LOG_PAGE_LIMIT = 64;
    static constexpr int TWITCH_PAGE_LIMIT = 96;

    QSet<QString> knownIds;
    QSet<QString> twitchCursors;
    int logPagesLeft = 0;
    bool explicitRequest = false;

    int beginTwitch(const QString &cursor, bool manual, bool recheck)
    {
        *this = {};
        this->explicitRequest = manual && !recheck;
        this->twitchCursors.insert(cursor);
        // Keep background opening cheap even on an extremely active channel.
        return recheck ? 7 : manual ? TWITCH_PAGE_LIMIT - 1 : 2;
    }

    bool advanceTwitch(const QString &next)
    {
        if (next.isEmpty() || this->twitchCursors.contains(next))
        {
            return false;
        }
        this->twitchCursors.insert(next);
        return true;
    }

    void beginLogs(bool manual)
    {
        *this = {};
        this->explicitRequest = manual;
        this->logPagesLeft = manual ? LOG_PAGE_LIMIT - 1 : 0;
    }

    bool continueLogs(bool added, bool canAdvance)
    {
        if (!this->explicitRequest || added || !canAdvance ||
            this->logPagesLeft <= 0)
        {
            return false;
        }
        --this->logPagesLeft;
        return true;
    }

    static bool isOlder(const QDateTime &before, const QString &beforeId,
                        const QDateTime &next, const QString &nextId, bool first)
    {
        return next.isValid() && !nextId.isEmpty() &&
               (first || (before.isValid() &&
                          (next < before || (next == before && nextId < beforeId))));
    }
};

}  // namespace chatterino
