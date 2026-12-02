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
        }
        else if (category != id || now - seen > 90)
        {
            completed[category] += std::max<qint64>(0, seen - since);
            lowerBound = now - seen > 90;
            uncertain = uncertain || lowerBound;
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
                {"uncertain", uncertain}, {"completed", totals}, {"names", titles}};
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
        return state;
    }
};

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
                        bool fromWorker = false)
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
    state.observe(stream, id, name, start, now);
    if (fromWorker && state.stream == stream && state.category == id && state.seen == now)
        state.workerSeen = now;
    if (!state.stream.isEmpty())
        writeObject(path, state.encode());
    return state;
}

}  // namespace chatterino::categorytracker
