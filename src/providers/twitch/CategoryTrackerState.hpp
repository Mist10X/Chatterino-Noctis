#pragma once

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QSaveFile>
#include <algorithm>
#include <utility>

namespace chatterino::categorytracker {

struct State {
    QString stream;
    QString category;
    QString name;
    qint64 since = 0;
    qint64 seen = 0;
    qint64 workerSeen = 0;
    bool lowerBound = false;
    bool uncertain = false;
    QHash<QString, qint64> completed;
    QHash<QString, QString> names;
    qint64 visitStarted = 0;
    qint64 previousVisitsSeconds = 0;

    bool matches(const QString &streamId, const QString &categoryId, qint64 now) const
    {
        return stream == streamId && category == categoryId && since > 0 &&
            seen >= since && now >= seen;
    }

    qint64 categorySeconds(qint64 cutoff) const
    {
        return completed.value(category) + std::max<qint64>(0, cutoff - since);
    }

    qint64 currentVisitSeconds(qint64 cutoff) const
    {
        return std::max<qint64>(0, categorySeconds(cutoff) - previousVisitsSeconds);
    }

    void observe(const QString &streamId, const QString &id, const QString &title,
                 qint64 streamStart, qint64 now)
    {
        if (streamId.isEmpty() || id.isEmpty() || streamStart <= 0 || now < streamStart || now < seen)
            return;
        if (stream != streamId || since < streamStart)
        {
            *this = {};
            stream = streamId;
            category = id;
            name = title;
            lowerBound = now - streamStart > 45;
            uncertain = lowerBound;
            since = lowerBound ? now : streamStart;
            visitStarted = since;
        }
        else if (category != id || now - seen > 90)
        {
            completed[category] += std::max<qint64>(0, seen - since);
            lowerBound = now - seen > 90;
            uncertain = uncertain || lowerBound;
            if (category != id)
            {
                visitStarted = now;
                previousVisitsSeconds = completed.value(id);
            }
            category = id;
            since = now;
        }
        name = title;
        if (!title.isEmpty())
            names.insert(id, title);
        seen = now;
    }

    QJsonObject encode() const
    {
        QJsonObject totals;
        for (auto it = completed.cbegin(); it != completed.cend(); ++it)
            totals.insert(it.key(), it.value());
        QJsonObject titles;
        for (auto it = names.cbegin(); it != names.cend(); ++it)
            titles.insert(it.key(), it.value());
        return {{"stream", stream}, {"category", category}, {"name", name},
                {"segmentVersion", 2}, {"since", since}, {"seen", seen}, {"workerSeen", workerSeen}, {"lower", lowerBound},
                {"uncertain", uncertain}, {"completed", totals}, {"names", titles},
                {"visitStarted", visitStarted}, {"previousVisitsSeconds", previousVisitsSeconds}};
    }

    static State decode(const QJsonObject &obj)
    {
        State state;
        state.stream = obj.value("stream").toString();
        state.category = obj.value("category").toString();
        state.name = obj.value("name").toString();
        state.since = obj.value("since").toInteger();
        state.seen = obj.value("seen").toInteger();
        state.workerSeen = obj.value("workerSeen").toInteger();
        state.lowerBound = obj.value("lower").toBool();
        state.uncertain = obj.value("uncertain").toBool();
        const auto totals = obj.value("completed").toObject();
        for (auto it = totals.begin(); it != totals.end(); ++it)
            state.completed.insert(it.key(), std::max<qint64>(0, it.value().toInteger()));
        const auto titles = obj.value("names").toObject();
        for (auto it = titles.begin(); it != titles.end(); ++it)
            state.names.insert(it.key(), it.value().toString());
        if (!state.name.isEmpty())
            state.names.insert(state.category, state.name);
        if (state.since <= 0 || state.seen < state.since || state.category.isEmpty())
            return {};
        if (obj.value("segmentVersion").toInt() < 2 && (state.uncertain || state.lowerBound))
        {
            state.since = state.seen;
            state.uncertain = true;
            state.lowerBound = true;
            state.completed.clear();
        }
        // Older files saved only the most recent slice. After a gap they
        // could not separate prior visits from slices of the current visit.
        const auto start = obj.value("visitStarted").toInteger();
        state.visitStarted = start > 0 && start <= state.since ? start : state.since;
        const auto prior = state.completed.value(state.category);
        state.previousVisitsSeconds = std::clamp(
            obj.value("previousVisitsSeconds").toInteger(state.lowerBound ? 0 : prior),
            qint64{0}, prior);
        return state;
    }
};

// Within a category keep the larger confirmed total for overlapping
// histories. Add the current segment separately when the other history
// predates it.
inline State recoverLegacyHistory(State observed, State legacy)
{
    if (legacy.stream.isEmpty())
        return observed;
    if (observed.stream.isEmpty())
        return legacy;
    if (observed.stream != legacy.stream)
        return observed;
    if (legacy.seen > observed.seen)
    {
        if (legacy.category != observed.category || legacy.since > observed.seen)
            return observed;
        legacy.seen = observed.seen;
    }
    for (auto it = legacy.names.cbegin(); it != legacy.names.cend(); ++it)
        if (!observed.names.contains(it.key()))
            observed.names.insert(it.key(), it.value());
    if (!observed.uncertain)
        return observed;

    const bool overlaps = legacy.seen > observed.since;
    const bool continuous = legacy.category == observed.category &&
        observed.since - legacy.seen <= 90 &&
        (legacy.since >= observed.since || observed.lowerBound);
    if (overlaps && !continuous)
        return observed;  // Conflicting category transitions cannot be aligned.

    auto prefix = legacy.completed;
    if (continuous)
    {
        const auto previousStart = observed.since;
        const auto start = std::min(previousStart, legacy.since);
        // Keep only confirmed time outside the extended active segment.
        const auto &id = observed.category;
        const auto completed = std::max(observed.completed.value(id) - (previousStart - start),
                                        prefix.take(id) - (legacy.since - start));
        if (completed > 0)
            observed.completed.insert(id, completed);
        else
            observed.completed.remove(id);
        if (legacy.since <= previousStart)
        {
            observed.lowerBound = legacy.lowerBound &&
                (legacy.since < previousStart || observed.lowerBound);
            observed.uncertain = observed.uncertain && legacy.uncertain;
        }
        observed.since = start;
    }
    else
    {
        prefix[legacy.category] += legacy.seen - legacy.since;
    }
    for (auto it = prefix.cbegin(); it != prefix.cend(); ++it)
        if (it.value() > observed.completed.value(it.key()))
            observed.completed.insert(it.key(), it.value());
    // A resumed observation in the same game can extend that visit, even
    // when the gap remains excluded from the recorded duration.
    if (legacy.category == observed.category && (continuous || observed.lowerBound))
    {
        if (legacy.visitStarted > 0 && legacy.visitStarted < observed.visitStarted)
        {
            observed.visitStarted = legacy.visitStarted;
            observed.previousVisitsSeconds = legacy.previousVisitsSeconds;
        }
        else if (legacy.visitStarted == observed.visitStarted)
            observed.previousVisitsSeconds = std::max(observed.previousVisitsSeconds,
                                                    legacy.previousVisitsSeconds);
    }
    observed.previousVisitsSeconds = std::min(observed.previousVisitsSeconds,
                                             observed.completed.value(observed.category));
    return observed;
}

inline bool validUid(const QString &uid)
{
    return !uid.isEmpty() && uid.size() <= 24 && std::all_of(uid.begin(), uid.end(), [](QChar c) { return c >= u'0' && c <= u'9'; });
}

inline QJsonObject readObject(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 1024 * 1024)
        return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}

inline bool writeObject(const QString &path, const QJsonObject &object)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    const auto bytes = QJsonDocument(object).toJson(QJsonDocument::Compact);
    return file.write(bytes) == bytes.size() && file.commit();
}

// Short per-UID lock + read/modify/write prevents either process discarding
// the other's already observed category segments. The GUI never waits for it.
inline State updateFile(const QDir &dir, const QString &uid, const QString &stream,
                        const QString &id, const QString &name, qint64 start, qint64 now,
                        bool fromWorker = false, const State &legacy = {})
{
    if (!validUid(uid) || !QDir().mkpath(dir.absolutePath()))
        return {};
    const auto path = dir.filePath(uid + ".json");
    QLockFile lock(path + ".lock");
    if (!lock.tryLock(0))
        return State::decode(readObject(path));
    auto state = State::decode(readObject(path));
    // The worker is authoritative while it has fresh data for this stream.
    // Foreground Helix is the fallback, not a competing category transition.
    if (!fromWorker && state.stream == stream && state.workerSeen > 0 &&
        now >= state.workerSeen && now - state.workerSeen <= 45)
        return state;
    if (now < state.seen)
        return state;
    if (legacy.stream == stream && legacy.since >= start && legacy.seen <= now)
    {
        if (state.stream == stream)
            state = recoverLegacyHistory(std::move(state), legacy);
        else
            state = legacy;
    }
    state.observe(stream, id, name, start, now);
    if (fromWorker && state.stream == stream && state.category == id && state.seen == now)
        state.workerSeen = now;
    if (!state.stream.isEmpty())
        writeObject(path, state.encode());
    return state;
}

}  // namespace chatterino::categorytracker
