// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include "messages/Emote.hpp"

#include <QColor>
#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QList>
#include <QMap>
#include <QSet>
#include <QString>
#include <QStringList>

#include <memory>

namespace chatterino {

class Channel;
class TwitchChannel;

/// Statistics of one channel's current or recently finished stream. If the
/// stream interval is unknown, counts start with the local chat. Public logs
/// fill intervals missed by the client within a known stream.
struct ChannelStatsData {
    struct Chatter {
        QString name;
        QColor color;
        int messages = 0;
    };
    struct EmoteUse {
        EmotePtr emote;
        int uses = 0;
    };
    struct Category {
        QString id;
        QString name;
        qint64 seconds = 0;
    };
    /// Reading the beginning of the stream from the public logs.
    enum class History {
        NotNeeded,
        Available,
        Loading,
        Done,
        /// some stretches could not be read
        Partial,
        /// the channel is not in the logs (or opted out of them)
        Unavailable,
    };

    QDateTime since;
    QDateTime streamStarted;
    QDateTime streamEnded;
    QString streamId;
    QList<Category> categories;
    bool endWasObserved = false;
    bool endNoticeDismissed = false;
    bool countLimitReached = false;
    bool sinceStreamStart = false;
    bool live = false;
    int messages = 0;
    int subscriptions = 0;
    int moderation = 0;
    QHash<QString, Chatter> chatters;  // login -> chatter
    QHash<QString, EmoteUse> emotes;   // emote name -> uses
    int firstMessages = 0;             // first messages in the channel
    QStringList newChatters;           // their logins (the first 500)
    QMap<qint64, int> perMinute;       // minute since epoch -> messages
    QSet<qint64> incompleteMinutes;   // no messages recovered for these minutes

    History history = History::NotNeeded;
    /// The logs fill [since, historyUntil); read up to historyRead so far.
    QDateTime historyUntil;
    QDateTime historyRead;
};

class ChannelStats
{
public:
    /// Starts counting this channel (once per channel object); the messages
    /// already in it are counted too.
    static void attach(const std::shared_ptr<Channel> &channel);
    /// Called only on a successful Twitch live-status response.
    static bool observeStreamStatus(const TwitchChannel &channel);
    static bool hasEndNotice(const TwitchChannel &channel);
    static bool dismissEndNotice(TwitchChannel &channel);
    /// A copy of the numbers so far (empty if the channel is not counted).
    static ChannelStatsData get(const QString &channelName, bool anonymous = false);
    static void requestHistory(const QString &channelName, bool anonymous = false);
    /// Resolve missing titles for the visible statistics in one Helix batch.
    static void requestCategoryNames(const QString &channelName, bool anonymous);
    /// Offline deterministic checks (only available in the test application).
    static QJsonArray fixtureChecks();
};

}  // namespace chatterino
