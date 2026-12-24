// SPDX-License-Identifier: MIT
#pragma once

#include "Application.hpp"
#include "common/Channel.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "messages/Message.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "providers/twitch/TwitchChannel.hpp"
#include "singletons/Paths.hpp"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <pajlada/signals/signal.hpp>

#include <memory>
#include <utility>

namespace chatterino::localchatmute {

struct Interval {
    qint64 from = 0;
    qint64 until = 0;

    // A stream mute has no guessed wall-clock deadline. Restored entries
    // are dormant until Twitch confirms the same broadcast is still live.
    QString streamId{};

    bool active(qint64 now, QStringView currentStream = {}) const
    {
        return streamId.isEmpty() ? now < until : currentStream == streamId;
    }

    bool covers(qint64 sentAt, qint64 now, QStringView currentStream = {}) const
    {
        return this->active(now, currentStream) && (sentAt <= 0 || sentAt >= from);
    }
};

inline bool twitchId(QStringView id)
{
    if (id.isEmpty() || id.size() > 20 || id.front() == u'0')
        return false;
    for (const auto digit : id)
        if (digit < u'0' || digit > u'9') return false;
    return true;
}

// Accessed from the chat and card UI on the GUI thread. Persist only when
// changing settings, and keep IDs rather than logins so renames follow users.
class Store {
public:
    explicit Store(QString file) : file_(std::move(file))
    {
        QFile input(this->file_);
        if (!input.exists())
            return;
        if (!input.open(QIODevice::ReadOnly))
        {
            this->readable_ = false;
            return;
        }
        const auto doc = QJsonDocument::fromJson(input.readAll());
        this->readable_ = doc.isArray() && input.error() == QFileDevice::NoError;
        if (!this->readable_)
            return;
        const auto now = QDateTime::currentMSecsSinceEpoch();
        for (const auto &value : doc.array())
        {
            const auto row = value.toObject();
            const auto viewer = row.value("viewer").toString();
            const auto target = row.value("target").toString();
            const auto room = row.value("room").toString();
            const Interval interval{row.value("from").toInteger(), row.value("until").toInteger(),
                                    row.value("streamId").toString()};
            // Empty rooms are legacy timed mutes only. Preserve and allow
            // removing those entries, but never create new global mutes.
            if (!valid(viewer, target, room) || interval.from <= 0)
                continue;
            if (interval.streamId.isEmpty())
            {
                if (interval.from >= interval.until || !interval.active(now))
                    continue;
            }
            else if (!twitchId(room) || !twitchId(interval.streamId) || interval.until != 0)
                continue;
            this->entries_.insert(key(viewer, target, room), interval);
        }
    }

    bool empty() const
    {
        return this->entries_.isEmpty();
    }

    Interval interval(const QString &viewer, const QString &target, const QString &room) const
    {
        return this->entries_.value(key(viewer, target, room));
    }

    bool hides(const QString &viewer, const QString &target, const QString &room,
               qint64 sentAt, qint64 now, QStringView currentStream = {}) const
    {
        return this->interval(viewer, target, {}).covers(sentAt, now) ||
               (!room.isEmpty() && this->interval(viewer, target, room).covers(sentAt, now, currentStream));
    }

    bool mute(const QString &viewer, const QString &target, const QString &room, int minutes,
              qint64 now = QDateTime::currentMSecsSinceEpoch())
    {
        if (room.isEmpty() || !valid(viewer, target, room) || (minutes != 5 && minutes != 15 && minutes != 60))
            return false;
        auto next = this->entries_;
        const auto entry = key(viewer, target, room);
        const auto old = next.value(entry);
        next.insert(entry, {old.active(now) ? old.from : now, now + minutes * 60'000LL});
        return this->save(std::move(next), now);
    }

    bool muteUntilStreamEnd(const QString &viewer, const QString &target, const QString &room,
                            const QString &streamId, qint64 now = QDateTime::currentMSecsSinceEpoch())
    {
        if (room.isEmpty() || !valid(viewer, target, room) || !twitchId(streamId))
            return false;
        auto next = this->entries_;
        const auto entry = key(viewer, target, room);
        const auto old = next.value(entry);
        next.insert(entry, {old.active(now, streamId) ? old.from : now, 0, streamId});
        return this->save(std::move(next), now);
    }

    // Only successful stream lookups call this. A failed request must
    // never be interpreted as the end of a broadcast.
    void observeStream(const QString &room, const QString &streamId, bool initial = false)
    {
        if (this->entries_.isEmpty() || !twitchId(room) || (!streamId.isEmpty() && !twitchId(streamId)))
            return;
        const auto suffix = u'/' + room;
        bool restored = false;
        auto next = this->entries_;
        const auto removed = next.removeIf([&](const auto &entry) {
            if (entry.value().streamId.isEmpty() || !entry.key().endsWith(suffix))
                return false;
            restored = true;
            return entry.value().streamId != streamId;
        });
        if (removed)
        {
            // Even a read-only profile must stop hiding messages when a
            // stream ends. A restored record still requires a matching ID.
            if (!this->save(next, QDateTime::currentMSecsSinceEpoch()))
            {
                this->entries_ = std::move(next);
                this->changed.invoke();
            }
        }
        else if (initial && restored)
            this->changed.invoke();
    }

    bool unmute(const QString &viewer, const QString &target, const QString &room)
    {
        auto next = this->entries_;
        next.remove(key(viewer, target, {}));
        if (!room.isEmpty())
            next.remove(key(viewer, target, room));
        return this->save(std::move(next), QDateTime::currentMSecsSinceEpoch());
    }

    pajlada::Signals::NoArgSignal changed;

private:
    static bool valid(const QString &viewer, const QString &target, const QString &room)
    {
        return (viewer == u"anonymous" || twitchId(viewer)) && twitchId(target) &&
               (room.isEmpty() || twitchId(room)) && viewer != target;
    }

    static QString key(const QString &viewer, const QString &target, const QString &room)
    {
        return viewer + u'/' + target + u'/' + room;
    }

    bool save(QHash<QString, Interval> next, qint64 now)
    {
        if (!this->readable_)
            return false;
        next.removeIf([now](const auto &entry) {
            return entry.value().streamId.isEmpty() && !entry.value().active(now);
        });
        QJsonArray rows;
        for (auto it = next.cbegin(); it != next.cend(); ++it)
        {
            const auto parts = it.key().split(u'/');
            QJsonObject row{{"viewer", parts.at(0)}, {"target", parts.at(1)},
                            {"room", parts.at(2)}, {"from", it->from}, {"until", it->until}};
            if (!it->streamId.isEmpty())
                row.insert("streamId", it->streamId);
            rows.append(row);
        }
        QSaveFile file(this->file_);
        const auto bytes = QJsonDocument(rows).toJson(QJsonDocument::Compact);
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
            return false;
        this->entries_ = std::move(next);
        this->changed.invoke();
        return true;
    }

    QString file_;
    QHash<QString, Interval> entries_;
    bool readable_ = true;
};

inline Store &store()
{
    // Application paths don't change. A different mock application can use
    // this same entry point with its own disposable profile.
    static QString profile;
    static std::unique_ptr<Store> instance;
    const auto &directory = getApp()->getPaths().settingsDirectory;
    if (!instance || profile != directory)
    {
        profile = directory;
        instance = std::make_unique<Store>(QDir(profile).filePath("local-chat-mutes.json"));
    }
    return *instance;
}

inline bool showCardAction(bool moderationMode, QStringView viewer, QStringView target)
{
    return !moderationMode && twitchId(target) && viewer != target;
}

inline QString viewerId()
{
    const auto account = getApp()->getAccounts()->twitch.getCurrent();
    return !account || account->isAnon() ? QStringLiteral("anonymous") : account->getUserId();
}

inline bool hides(const TwitchChannel &channel, const Message &message)
{
    if (message.userID.isEmpty() ||
        message.flags.hasAny(MessageFlag::System, MessageFlag::Whisper,
                             MessageFlag::Subscription, MessageFlag::AutoMod,
                             MessageFlag::AutoModOffendingMessage))
        return false;
    const auto &mutes = store();
    if (mutes.empty())
        return false;
    const auto viewer = viewerId();
    const auto now = QDateTime::currentMSecsSinceEpoch();
    const auto sent = message.serverReceivedTime.toMSecsSinceEpoch();
    if (mutes.interval(viewer, message.userID, {}).covers(sent, now))
        return true;
    const auto mute = mutes.interval(viewer, message.userID, channel.roomId());
    // Avoid acquiring the stream-status lock for ordinary chat traffic.
    return mute.streamId.isEmpty() ? mute.covers(sent, now)
                                   : mute.covers(sent, now, channel.getCurrentStreamID());
}

}  // namespace chatterino::localchatmute
