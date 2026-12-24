// SPDX-License-Identifier: MIT
#pragma once

#include "common/UiLanguage.hpp"
#include "providers/twitch/CategoryTrackerState.hpp"
#include "providers/twitch/ModeratorModule.hpp"

#include <IrcTagsRef>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QSaveFile>
#include <algorithm>
#include <array>
#include <optional>

namespace chatterino::moderator {

struct CategoryState {
    QString stream, category, name;
    qint64 since = 0, seen = 0;
    bool uncertainSegment = false, uncertainTotal = false;
    QHash<QString, qint64> completed;

    bool observe(const QString &streamId, const QString &categoryId,
                 const QString &title, qint64 streamStart, qint64 now)
    {
        if (!validUserId(streamId) || !validUserId(categoryId) || streamStart <= 0 || now < streamStart || now < seen)
            return false;
        if (stream != streamId || since < streamStart)
        {
            *this = {};
            stream = streamId;
            category = categoryId;
            uncertainSegment = now - streamStart > 45;
            uncertainTotal = uncertainSegment;
            since = uncertainSegment ? now : streamStart;
        }
        else if (category != categoryId || now - seen > 90)
        {
            completed[category] += std::max<qint64>(0, seen - since);
            uncertainSegment = now - seen > 90;
            uncertainTotal = uncertainTotal || uncertainSegment;
            category = categoryId;
            since = now;
        }
        name = title;
        seen = now;
        return true;
    }

    QJsonObject encode() const
    {
        QJsonObject totals;
        for (auto it = completed.cbegin(); it != completed.cend(); ++it) totals.insert(it.key(), it.value());
        return {{"stream", stream}, {"category", category}, {"name", name}, {"since", since}, {"seen", seen},
                {"uncertainSegment", uncertainSegment}, {"uncertainTotal", uncertainTotal}, {"completed", totals}};
    }
    static CategoryState decode(const QJsonObject &data)
    {
        CategoryState s;
        s.stream = data.value("stream").toString();
        s.category = data.value("category").toString();
        s.name = data.value("name").toString();
        s.since = data.value("since").toInteger();
        s.seen = data.value("seen").toInteger();
        s.uncertainSegment = data.value("uncertainSegment").toBool(true);
        s.uncertainTotal = data.value("uncertainTotal").toBool(true);
        if (!validUserId(s.stream) || !validUserId(s.category) || s.since <= 0 || s.seen < s.since)
            return {};
        const auto totals = data.value("completed").toObject();
        for (auto it = totals.begin(); it != totals.end() && s.completed.size() < 1000; ++it)
        {
            const auto value = it.value().toInteger(-1);
            if (validUserId(it.key()) && value >= 0 && value <= s.seen) s.completed.insert(it.key(), value);
        }
        return s;
    }
};

inline QDir categoryDirectory(const QString &settingsDirectory, const QString &account)
{
    return QDir(QDir(settingsDirectory).filePath("moderator-categories-" + account));
}

inline CategoryState readCategory(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 1024 * 1024) return {};
    return CategoryState::decode(QJsonDocument::fromJson(file.readAll()).object());
}

inline CategoryState observeCategoryFile(const QDir &dir, const QString &channelId,
    const QString &streamId, const QString &categoryId, const QString &name, qint64 start, qint64 now)
{
    if (!validUserId(channelId) || !QDir().mkpath(dir.absolutePath())) return {};
    const auto path = dir.filePath(channelId + ".json");
    QLockFile lock(path + ".lock");
    if (!lock.tryLock(0)) return readCategory(path);
    const auto previous = readCategory(path);
    auto next = previous;
    if (!next.observe(streamId, categoryId, name, start, now)) return previous;
    if (next.encode() == previous.encode()) return previous;
    const auto bytes = QJsonDocument(next.encode()).toJson(QJsonDocument::Compact);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) return previous;
    return next;
}

inline categorytracker::State asRoomObservation(const CategoryState &saved)
{
    categorytracker::State state{
        .stream = saved.stream, .category = saved.category,
        .name = saved.name, .since = saved.since, .seen = saved.seen,
        .lowerBound = saved.uncertainSegment, .uncertain = saved.uncertainTotal,
        .completed = saved.completed,
        .visitStarted = saved.since,
        .previousVisitsSeconds = saved.uncertainSegment ? 0 : saved.completed.value(saved.category)};
    if (!saved.name.isEmpty())
        state.names.insert(saved.category, saved.name);
    return state;
}

// Channel statistics and replies use the same recovered room history. The
// old per-account record is only a fallback before the room has been observed.
} // namespace chatterino::moderator
