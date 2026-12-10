// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "providers/twitch/ChannelStats.hpp"

#include "Application.hpp"
#include "common/Channel.hpp"
#include "common/network/NetworkRequest.hpp"
#include "common/network/NetworkResult.hpp"
#include "controllers/emotes/EmoteController.hpp"
#include "messages/Emote.hpp"
#include "messages/Message.hpp"
#include "messages/MessageElement.hpp"
#include "providers/bttv/BttvEmotes.hpp"
#include "providers/ffz/FfzEmotes.hpp"
#include "providers/seventv/SeventvEmotes.hpp"
#include "providers/twitch/CategoryTracker.hpp"
#include "providers/twitch/TwitchCategoryNames.hpp"
#include "providers/twitch/api/Helix.hpp"
#include "providers/twitch/TwitchChannel.hpp"
#include "providers/twitch/TwitchEmotes.hpp"
#include "singletons/Paths.hpp"
#include "util/PostToThread.hpp"
#include "util/Twitch.hpp"

#include <pajlada/signals/scoped-connection.hpp>
#include <QSet>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QSaveFile>
#include <QThreadPool>
#include <QTimer>
#include <QTemporaryDir>
#include <QTimeZone>

#include <algorithm>
#include <atomic>
#include <deque>
#include <functional>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace chatterino {

namespace {

/// Keeps the per-minute counts and the new chatters list bounded; a stream
/// longer than this is counted for its last day.
constexpr qint64 KEEP_MINUTES = 24 * 60;
constexpr int KEEP_NEW_CHATTERS = 500;
constexpr int MAX_EVENTS = 500000;
/// A shorter stretch before the first message in the chat is not worth
/// asking the logs for.
constexpr qint64 MIN_GAP_MS = 60 * 1000;
/// The logs are read in pieces of this length (a busy chat writes ~10 MB/h).
constexpr qint64 WINDOW_MS = 5 * 60 * 1000;
constexpr int LOG_TIMEOUT_MS = 60000;
constexpr int BACKGROUND_READS = 2;
constexpr int BACKGROUND_READ_INTERVAL_MS = 300;
constexpr int RETAIN_STREAM_SECS = 48 * 60 * 60;


/// rustlog mirrors, fastest first (the same ones the usercard reads)
const QStringList LOG_MIRRORS{
    QStringLiteral("https://logs.twitchmetrics.xyz"),
    QStringLiteral("https://logs.zonian.dev"),
    QStringLiteral("https://logs.spanix.team"),
};

/// The USERNOTICE kinds the chat marks as subscriptions (as MessageBuilder).
const QSet<QByteArray> SUB_NOTICES{"sub", "resub", "subgift", "anonsubgift"};

/// One counted thing, from the chat or from the logs.
struct Item {
    enum class Kind {
        Chat,
        Subscription,
        Moderation,
    } kind = Kind::Chat;
    QString id;
    QString login;
    QString name;
    QColor color;
    qint64 ms = 0;
    bool first = false;
    std::vector<EmotePtr> emotes;
    /// from the logs: Twitch emotes (id, name), made into emotes in the GUI
    /// thread
    std::vector<std::pair<QString, QString>> twitchEmotes;
    QStringList cachedEmotes;
};

struct Tracked {
    std::weak_ptr<Channel> channel;
    std::unique_ptr<pajlada::Signals::ScopedConnection> appended;
    std::unique_ptr<pajlada::Signals::ScopedConnection> prepended;
    std::unique_ptr<pajlada::Signals::ScopedConnection> filled;
    /// the stream the numbers are for (empty while offline)
    QString streamId;
    /// ids of the messages already counted: the logs repeat the chat
    QSet<QString> seen;
    /// bumped when the counting starts anew; older log answers are dropped
    int generation = 0;
    /// some mirror had this channel's messages
    bool logsAnswered = false;
    bool historyIncomplete = false;
    qint64 moderationLogUntil = 0;
    QString cachePath;
    QByteArray cacheHeader;
    QByteArray cachePending;
    // Live and backfilled IDs may already appear later in the journal being
    // replayed. Keep their order until we've checked the existing records.
    QStringList pendingJournalOrder;
    QHash<QString, QByteArray> pendingJournalRows;
    bool cacheLoading = false;
    bool checkedSavedStream = false;
    QDateTime lastSeenLive;
    ChannelStatsData data;
};

std::unordered_map<QString, Tracked> &tracked()
{
    // Never destroyed: at exit the channels (and their signals) are gone
    // before static objects, so dropping the connections then would touch
    // freed memory.
    static auto *map = new std::unordered_map<QString, Tracked>;
    return *map;
}

QString statsKey(const QString &login, bool anonymous)
{
    return anonymous ? login.toLower() + u":anonymous" : login.toLower();
}

Tracked *pendingEndNotice(const TwitchChannel &channel)
{
    const auto status = channel.accessStreamStatus();
    if (status->live)
    {
        return nullptr;
    }
    const auto it = tracked().find(statsKey(channel.getName(), channel.isAnonymous()));
    if (it == tracked().end() || it->second.channel.lock().get() != &channel)
    {
        return nullptr;
    }
    auto &entry = it->second;
    if (!entry.data.streamEnded.isValid() || entry.data.endNoticeDismissed ||
        (!status->streamId.isEmpty() && status->streamId != entry.streamId))
    {
        return nullptr;
    }
    return &entry;
}

QString streamFile(const QString &name, const QString &suffix)
{
    static const QRegularExpression safeKey(QStringLiteral("^[a-z0-9_]+(?::anonymous)?$"));
    if (!safeKey.match(name).hasMatch())
    {
        return {};
    }
    const QDir dir(getApp()->getPaths().settingsDirectory + "/stream-stats");
    auto stem = name;
    return dir.filePath(stem.replace(u':', u'-') + suffix);
}

struct SavedStream {
    QString id;
    QDateTime start;
    QDateTime lastLive;
    QDateTime end;
    bool endWasObserved = false;
    bool dismissed = false;
    QList<ChannelStatsData::Category> categories;
};

SavedStream decodeStream(const QByteArray &bytes)
{
    const auto json = QJsonDocument::fromJson(bytes).object();
    SavedStream stream{json.value("stream").toString(),
            QDateTime::fromString(json.value("start").toString(), Qt::ISODateWithMs),
            QDateTime::fromString(json.value("lastLive").toString(), Qt::ISODateWithMs),
            QDateTime::fromString(json.value("end").toString(), Qt::ISODateWithMs),
            json.value("endWasObserved").toBool(), json.value("dismissed").toBool()};
    for (const auto value : json.value("categories").toArray())
    {
        const auto row = value.toObject();
        const auto id = row.value("id").toString();
        if (!id.isEmpty())
        {
            stream.categories.push_back({id, twitchCategoryName(id, row.value("name").toString()),
                                         std::max<qint64>(0, row.value("seconds").toInteger())});
        }
    }
    return stream;
}

QByteArray encodeStream(const SavedStream &stream)
{
    QJsonArray categories;
    for (const auto &row : stream.categories)
    {
        categories.append(QJsonObject{{"id", row.id}, {"name", row.name}, {"seconds", row.seconds}});
    }
    return QJsonDocument(QJsonObject{
        {"stream", stream.id}, {"start", stream.start.toUTC().toString(Qt::ISODateWithMs)},
        {"lastLive", stream.lastLive.toUTC().toString(Qt::ISODateWithMs)},
        {"end", stream.end.toUTC().toString(Qt::ISODateWithMs)},
        {"endWasObserved", stream.endWasObserved}, {"dismissed", stream.dismissed},
        {"categories", categories},
    }).toJson(QJsonDocument::Compact);
}

SavedStream readSavedStream(const QString &name)
{
    QFile file(streamFile(name, QStringLiteral(".stream.json")));
    return file.open(QIODevice::ReadOnly) && file.size() <= 1024 * 1024
        ? decodeStream(file.readAll()) : SavedStream{};
}

// Replacements of one metadata file are ordered. While the disk is busy,
// retain only the latest pending snapshot per stream instead of enqueueing
// every periodic refresh. No filesystem call holds the queue lock.
class StreamSnapshotWriter
{
public:
    StreamSnapshotWriter()
    {
        this->pool_.setMaxThreadCount(1);
        this->pool_.setObjectName(QStringLiteral("Twitch stream snapshot IO"));
    }

    void submit(QString path, QByteArray bytes)
    {
        const QMutexLocker lock(&this->mutex_);
        this->pending_.insert(std::move(path), std::move(bytes));
        if (!this->running_)
        {
            this->running_ = true;
            this->pool_.start([this] { this->drain(); });
        }
    }

private:
    void drain()
    {
        while (true)
        {
            QString path;
            QByteArray bytes;
            {
                const QMutexLocker lock(&this->mutex_);
                if (this->pending_.isEmpty())
                {
                    this->running_ = false;
                    return;
                }
                const auto pending = this->pending_.begin();
                path = pending.key();
                bytes = std::move(pending.value());
                this->pending_.erase(pending);
            }
            if (!QDir().mkpath(QFileInfo(path).absolutePath()))
            {
                continue;
            }
            QSaveFile file(path);
            if (file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size())
            {
                file.commit();
            }
        }
    }

    QMutex mutex_;
    QHash<QString, QByteArray> pending_;
    bool running_ = false;
    // Destroy the pool first, while in-flight operations still own valid state.
    QThreadPool pool_;
};

void saveStream(const QString &name, const Tracked &entry)
{
    if (getApp()->isTest())
    {
        return;
    }
    const auto path = streamFile(name, QStringLiteral(".stream.json"));
    if (path.isEmpty())
    {
        return;
    }
    static StreamSnapshotWriter writer;
    writer.submit(path, encodeStream({entry.streamId, entry.data.streamStarted,
        entry.lastSeenLive, entry.data.streamEnded, entry.data.endWasObserved,
        entry.data.endNoticeDismissed, entry.data.categories}));
}

QList<ChannelStatsData::Category> categoryTotals(const categorytracker::State &state,
                                               const QString &streamId,
                                               const QDateTime &start,
                                               const QDateTime &cutoff)
{
    const auto first = start.toSecsSinceEpoch();
    const auto last = cutoff.toSecsSinceEpoch();
    if (streamId.isEmpty() || state.stream != streamId || !start.isValid() ||
        !cutoff.isValid() || state.category.isEmpty() || state.since < first ||
        state.seen > last)
    {
        return {};
    }
    auto seconds = state.completed;
    seconds[state.category] = state.categorySeconds(state.seen);
    QList<ChannelStatsData::Category> result;
    for (auto it = seconds.cbegin(); it != seconds.cend(); ++it)
    {
        result.push_back({it.key(), twitchCategoryName(it.key(), state.names.value(it.key())), it.value()});
    }
    std::ranges::sort(result, [](const auto &left, const auto &right) {
        return left.seconds == right.seconds ? left.id < right.id : left.seconds > right.seconds;
    });
    return result;
}

int nextGeneration()
{
    static int next = 0;
    return ++next;
}

Tracked *find(const QString &name, int generation)
{
    auto it = tracked().find(name);
    if (it == tracked().end() || it->second.generation != generation || it->second.channel.expired())
    {
        return nullptr;
    }
    return &it->second;
}

// Only deduplicable chat records go into the local stream journal. It contains
// statistics (not message bodies) and survives restarts independently of mirrors.
QByteArray encodeItem(const Item &item)
{
    QJsonArray emotes;
    for (const auto &emote : item.emotes)
        emotes.append(emote->name.string);
    for (const auto &name : item.cachedEmotes)
        emotes.append(name);
    return QJsonDocument(QJsonArray{item.id, item.login, item.name,
        item.color.isValid() ? item.color.name() : QString(), item.ms,
        item.first, emotes}).toJson(QJsonDocument::Compact) + '\n';
}

std::optional<Item> decodeItem(const QByteArray &line)
{
    const auto values = QJsonDocument::fromJson(line).array();
    if (values.size() != 7 || values[0].toString().isEmpty() ||
        values[1].toString().isEmpty())
        return std::nullopt;
    Item item;
    item.id = values[0].toString();
    item.login = values[1].toString();
    item.name = values[2].toString();
    item.color = QColor(values[3].toString());
    item.ms = values[4].toInteger();
    item.first = values[5].toBool();
    for (const auto &value : values[6].toArray())
        item.cachedEmotes.append(value.toString());
    return item;
}

// One ordered queue owns journal I/O. Preparing an incoming stream and
// appending its rows are serialized with the departing stream's final write.
class JournalWriter
{
public:
    JournalWriter()
    {
        this->pool_.setMaxThreadCount(1);
    }

    void append(QString path, QByteArray header, QByteArray rows)
    {
        const QMutexLocker lock(&this->mutex_);
        auto &pending = this->incoming_[path];
        if (pending.header != header)
            pending = {std::move(header), {}};
        pending.rows.append(rows);
        if (!this->scheduled_)
        {
            this->scheduled_ = true;
            this->pool_.start([this] { this->drain(); });
        }
    }

    void retryFailed()
    {
        if (this->retryNeeded_.exchange(false))
            this->pool_.start([this] { this->writePending(); });
    }

    void wait()
    {
        this->pool_.waitForDone();
    }

    void prepare(QString path, QByteArray header, std::function<void(qint64)> done)
    {
        // Queue the preparation behind the previous append commands. drain()
        // takes one snapshot at a time and queues the next one after prepare.
        this->pool_.start([this, path = std::move(path), header = std::move(header),
                           done = std::move(done)]() mutable {
            this->writePending();
            const auto size = prepareFile(path, header);
            if (size < 0)
                this->needsHeader_.insert(path, header);
            else
                this->needsHeader_.remove(path);
            done(size);
        });
    }

    static qint64 prepareFile(const QString &path, const QByteArray &header)
    {
        if (!QDir().mkpath(QFileInfo(path).absolutePath()))
            return -1;
        {
            QFile file(path);
            if (file.open(QIODevice::ReadOnly) && file.readLine() == header)
                return file.size();
        }
        QSaveFile file(path);
        if (file.open(QIODevice::WriteOnly) && file.write(header) == header.size() &&
            file.commit())
            return header.size();
        return -1;
    }

private:
    struct Batch {
        QByteArray header;
        QByteArray rows;
    };

    void drain()
    {
        QHash<QString, Batch> incoming;
        {
            const QMutexLocker lock(&this->mutex_);
            incoming.swap(this->incoming_);
            this->scheduled_ = false;
        }
        for (auto it = incoming.begin(); it != incoming.end(); ++it)
        {
            auto &pending = this->waiting_[it.key()];
            if (pending.header != it->header)
                pending = std::move(it.value());
            else
                pending.rows.append(it->rows);
        }
        this->writePending();
    }

    void writePending()
    {
        for (auto it = this->waiting_.begin(); it != this->waiting_.end();)
        {
            if (auto need = this->needsHeader_.find(it.key());
                need != this->needsHeader_.end() && need.value() == it->header)
            {
                if (prepareFile(it.key(), it->header) < 0)
                {
                    ++it;
                    continue;
                }
                this->needsHeader_.erase(need);
            }
            QFile file(it.key());
            if (!file.open(QIODevice::ReadWrite | QIODevice::Unbuffered))
            {
                ++it;
                continue;
            }
            if (file.read(it->header.size()) != it->header)
            {
                // A different stream may already own the file. Never append
                // rows to a journal with a different header.
                it = this->waiting_.erase(it);
                continue;
            }
            const auto written = file.seek(file.size()) ? file.write(it->rows) : -1;
            if (written > 0)
                it->rows.remove(0, written);
            if (it->rows.isEmpty())
                it = this->waiting_.erase(it);
            else
                ++it;
        }
        this->retryNeeded_ = !this->waiting_.isEmpty();
    }

    QMutex mutex_;
    QHash<QString, Batch> incoming_;
    bool scheduled_ = false;
    // Accessed only by the single worker. File errors retain the unwritten
    // suffix and retry on the next flush or timer without reordering it.
    QHash<QString, Batch> waiting_;
    QHash<QString, QByteArray> needsHeader_;
    std::atomic_bool retryNeeded_{false};
    QThreadPool pool_;
};

JournalWriter &journalWriter()
{
    static JournalWriter writer;
    return writer;
}

void flushCache(Tracked &entry)
{
    if (entry.cachePath.isEmpty() || entry.cacheLoading)
        return;
    for (const auto &id : std::as_const(entry.pendingJournalOrder))
    {
        const auto row = entry.pendingJournalRows.constFind(id);
        if (row != entry.pendingJournalRows.cend())
            entry.cachePending.append(row.value());
    }
    entry.pendingJournalOrder.clear();
    entry.pendingJournalRows.clear();
    if (entry.cachePending.isEmpty())
        return;
    journalWriter().append(entry.cachePath, entry.cacheHeader,
                           std::exchange(entry.cachePending, {}));
}

void add(Tracked &entry, const Item &item, bool persist = true)
{
    auto &data = entry.data;
    if (data.sinceStreamStart && item.ms < data.since.toMSecsSinceEpoch())
        return;
    if (data.streamEnded.isValid() && item.ms >= data.streamEnded.toMSecsSinceEpoch())
        return;
    if (entry.seen.size() >= MAX_EVENTS || data.messages >= MAX_EVENTS)
    {
        data.countLimitReached = true;
        return;
    }
    if (!item.id.isEmpty())
    {
        if (entry.seen.contains(item.id))
        {
            // Cached names can initially have no image. A matching live/log
            // copy may provide its image without recounting the message.
            for (const auto &emote : item.emotes)
            {
                if (auto it = data.emotes.find(emote->name.string);
                    it != data.emotes.end() && !it->emote)
                    it->emote = emote;
            }
            return;
        }
        entry.seen.insert(item.id);
    }
    if (item.kind == Item::Kind::Subscription)
    {
        ++data.subscriptions;
        return;
    }
    if (item.kind == Item::Kind::Moderation)
    {
        ++data.moderation;
        return;
    }

    ++data.messages;
    if (persist && !entry.cachePath.isEmpty() && !item.id.isEmpty())
    {
        if (entry.cacheLoading)
        {
            entry.pendingJournalOrder.append(item.id);
            entry.pendingJournalRows.insert(item.id, encodeItem(item));
        }
        else
            entry.cachePending.append(encodeItem(item));
    }
    auto &chatter = data.chatters[item.login];
    if (chatter.name.isEmpty() || !item.name.isEmpty())
    {
        chatter.name = twitchNameForList(item.login, item.name);
    }
    if (item.color.isValid())
    {
        chatter.color = item.color;
    }
    ++chatter.messages;
    if (item.first && !data.newChatters.contains(item.login))
    {
        ++data.firstMessages;
        if (data.newChatters.size() < KEEP_NEW_CHATTERS)
        {
            data.newChatters.append(item.login);
        }
    }

    const auto minute = item.ms / 60000;
    ++data.perMinute[minute];
    data.incompleteMinutes.remove(minute);
    while (!data.perMinute.isEmpty() &&
           data.perMinute.lastKey() - data.perMinute.firstKey() > KEEP_MINUTES)
    {
        data.perMinute.erase(data.perMinute.begin());
    }

    for (const auto &emote : item.emotes)
    {
        auto &use = data.emotes[emote->name.string];
        if (!use.emote)
        {
            use.emote = emote;
        }
        ++use.uses;
    }
    for (const auto &name : item.cachedEmotes)
        ++data.emotes[name].uses;
}

std::optional<Item> itemFrom(const Message &message)
{
    Item item;
    item.id = message.id;
    item.ms = message.serverReceivedTime.isValid()
                  ? message.serverReceivedTime.toMSecsSinceEpoch()
                  : QDateTime::currentMSecsSinceEpoch();
    const auto flags = message.flags;
    if (flags.has(MessageFlag::Subscription))
    {
        item.kind = Item::Kind::Subscription;
        return item;
    }
    if (flags.hasAny({MessageFlag::Timeout, MessageFlag::ModerationAction,
                      MessageFlag::ClearChat}))
    {
        item.kind = Item::Kind::Moderation;
        return item;
    }
    if (flags.hasAny({MessageFlag::System, MessageFlag::Whisper}) ||
        message.loginName.isEmpty())
    {
        return std::nullopt;
    }

    item.login = message.loginName.toLower();
    item.name =
        message.displayName.isEmpty() ? message.loginName : message.displayName;
    item.color = message.usernameColor;
    item.first = flags.has(MessageFlag::FirstMessage);
    for (const auto &element : message.elements)
    {
        if (const auto *emote =
                dynamic_cast<const EmoteElement *>(element.get()))
        {
            if (auto ptr = emote->getEmote())
            {
                item.emotes.push_back(std::move(ptr));
            }
        }
        else if (const auto *layered =
                     dynamic_cast<const LayeredEmoteElement *>(element.get()))
        {
            if (!layered->getEmotes().empty() &&
                layered->getEmotes().front().ptr)
            {
                item.emotes.push_back(layered->getEmotes().front().ptr);
            }
        }
    }
    return item;
}

// ---- the public logs ------------------------------------------------------

/// The emote maps a log line's words are looked up in (snapshots: the maps
/// themselves are never changed, only replaced).
using EmoteMaps = std::vector<std::shared_ptr<const EmoteMap>>;

EmoteMaps emoteMapsOf(const std::shared_ptr<Channel> &channel)
{
    EmoteMaps maps;
    if (auto *twitch = dynamic_cast<TwitchChannel *>(channel.get()))
    {
        maps.push_back(twitch->seventvEmotes());
        maps.push_back(twitch->bttvEmotes());
        maps.push_back(twitch->ffzEmotes());
    }
    auto *app = getApp();
    maps.push_back(app->getSeventvEmotes()->globalEmotes());
    maps.push_back(app->getBttvEmotes()->emotes());
    maps.push_back(app->getFfzEmotes()->emotes());
    std::erase(maps, nullptr);
    return maps;
}

constexpr int JOURNAL_BATCH_LINES = 1500;

struct JournalCursor {
    QString path;
    QByteArray header;
    qint64 sinceMs;
    qint64 offset;
    qint64 end;
    int remaining;
};

void applyJournalBatch(Tracked &entry, std::vector<Item> &items)
{
    if (items.empty())
        return;
    const auto maps = emoteMapsOf(entry.channel.lock());
    for (auto &item : items)
    {
        entry.pendingJournalRows.remove(item.id);
        QStringList unresolved;
        for (const auto &emoteName : item.cachedEmotes)
        {
            EmotePtr emote;
            for (const auto &map : maps)
            {
                if (auto it = map->find(EmoteName{emoteName}); it != map->end())
                {
                    emote = it->second;
                    break;
                }
            }
            if (emote)
                item.emotes.push_back(std::move(emote));
            else
                unresolved.append(emoteName);
        }
        item.cachedEmotes = std::move(unresolved);
        add(entry, item, false);
    }
}

void readJournalBatch(const QString &name, int generation, JournalCursor cursor)
{
    QThreadPool::globalInstance()->start([name, generation, cursor = std::move(cursor)]() mutable {
        std::vector<Item> items;
        QFile file(cursor.path);
        bool more = false;
        if (file.open(QIODevice::ReadOnly) && file.readLine() == cursor.header &&
            file.seek(cursor.offset))
        {
            items.reserve(std::min(cursor.remaining, JOURNAL_BATCH_LINES));
            for (int i = 0; i < JOURNAL_BATCH_LINES && cursor.offset < cursor.end && cursor.remaining > 0; ++i)
            {
                auto line = file.readLine();
                if (line.isEmpty())
                    break;
                if (line.size() > cursor.end - cursor.offset)
                    line.truncate(cursor.end - cursor.offset);
                cursor.offset += line.size();
                if (auto item = decodeItem(line); item && item->ms >= cursor.sinceMs)
                {
                    items.push_back(std::move(*item));
                    --cursor.remaining;
                }
            }
            more = cursor.offset < cursor.end && cursor.remaining > 0 && !file.atEnd() &&
                   file.error() == QFileDevice::NoError;
        }
        // Only the GUI consumer schedules the next read. Overlap decoding
        // with aggregation, with at most one batch waiting for the GUI.
        postToThread([name, generation, cursor = std::move(cursor), items = std::move(items), more]() mutable {
            auto *entry = find(name, generation);
            if (!entry || isAppAboutToQuit())
                return;
            if (more)
                readJournalBatch(name, generation, std::move(cursor));
            applyJournalBatch(*entry, items);
            if (!more)
            {
                entry->cacheLoading = false;
                flushCache(*entry);
            }
        });
    });
}

void startCache(const QString &name, Tracked &entry)
{
    const auto path = streamFile(name, QStringLiteral(".jsonl"));
    if (path.isEmpty() || entry.streamId.isEmpty())
        return;

    const auto header = QJsonDocument(QJsonArray{QStringLiteral("noctis-stats-v1"), entry.streamId})
                            .toJson(QJsonDocument::Compact) + '\n';
    entry.cachePath = path;
    entry.cacheHeader = header;
    entry.cacheLoading = true;
    const auto sinceMs = entry.data.since.toMSecsSinceEpoch();
    const auto generation = entry.generation;
    auto complete = [name, path, header, sinceMs, generation](Tracked &current, qint64 size) {
        if (size <= header.size())
        {
            current.cacheLoading = false;
            return;
        }
        // Include the extra record which marks the capped snapshot as incomplete.
        readJournalBatch(name, generation,
                         {path, header, sinceMs, header.size(), size, MAX_EVENTS + 1});
    };
    if (getApp()->isTest())
    {
        journalWriter().wait();
        complete(entry, JournalWriter::prepareFile(path, header));
        return;
    }
    journalWriter().prepare(path, header, [name, generation, complete = std::move(complete)](qint64 size) mutable {
        postToThread([name, generation, complete = std::move(complete), size] {
            auto *current = find(name, generation);
            if (current && !isAppAboutToQuit())
                complete(*current, size);
        });
    });
}

void ensureCacheTimer()
{
    static bool started = false;
    if (started)
        return;
    started = true;
    auto *timer = new QTimer(QCoreApplication::instance());
    QObject::connect(timer, &QTimer::timeout, [] {
        journalWriter().retryFailed();
        for (auto it = tracked().begin(); it != tracked().end();)
        {
            auto &entry = it->second;
            const bool closed = entry.channel.expired();
            if (closed)
                entry.cacheLoading = false;
            flushCache(entry);
            if (closed)
                it = tracked().erase(it);
            else
                ++it;
        }
    });
    QObject::connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, [] {
        for (auto &[name, entry] : tracked())
        {
            entry.cacheLoading = false;
            flushCache(entry);
        }
        journalWriter().retryFailed();
        journalWriter().wait();
    });
    timer->start(2000);
}

std::vector<QByteArrayView> split(QByteArrayView text, char separator)
{
    std::vector<QByteArrayView> parts;
    qsizetype from = 0;
    while (from <= text.size())
    {
        auto end = text.indexOf(separator, from);
        if (end < 0)
        {
            end = text.size();
        }
        parts.push_back(text.sliced(from, end - from));
        from = end + 1;
    }
    return parts;
}

QString unescapeTag(const QByteArray &value)
{
    if (!value.contains('\\'))
    {
        return QString::fromUtf8(value);
    }
    QByteArray out;
    out.reserve(value.size());
    for (qsizetype i = 0; i < value.size(); ++i)
    {
        if (value[i] != '\\' || i + 1 == value.size())
        {
            out.append(value[i]);
            continue;
        }
        switch (value[++i])
        {
            case 's':
                out.append(' ');
                break;
            case ':':
                out.append(';');
                break;
            case 'r':
                out.append('\r');
                break;
            case 'n':
                out.append('\n');
                break;
            default:
                out.append(value[i]);
        }
    }
    return QString::fromUtf8(out);
}

/// The chat messages, subscriptions and moderation in a mirror's raw answer
/// (IRC lines with tags), within [fromMs, toMs). Runs off the GUI thread.
std::vector<Item> parseLog(const QByteArray &body, qint64 fromMs, qint64 toMs,
                           const EmoteMaps &maps)
{
    std::vector<Item> items;
    for (const auto line : split(body, '\n'))
    {
        if (!line.startsWith('@'))
        {
            continue;
        }
        const auto tagsEnd = line.indexOf(' ');
        if (tagsEnd < 0)
        {
            continue;
        }
        QHash<QByteArray, QByteArray> tags;
        for (const auto tag : split(line.sliced(1, tagsEnd - 1), ';'))
        {
            const auto eq = tag.indexOf('=');
            if (eq > 0)
            {
                tags.insert(tag.first(eq).toByteArray(),
                            tag.sliced(eq + 1).toByteArray());
            }
        }
        auto rest = line.sliced(tagsEnd + 1);
        QByteArrayView prefix;
        if (rest.startsWith(':'))
        {
            const auto end = rest.indexOf(' ');
            if (end < 0)
            {
                continue;
            }
            prefix = rest.sliced(1, end - 1);
            rest = rest.sliced(end + 1);
        }
        const auto commandEnd = rest.indexOf(' ');
        const auto command = commandEnd < 0 ? rest : rest.first(commandEnd);
        const auto textStart = rest.indexOf(" :");
        const auto text = textStart < 0 ? QByteArrayView()
                                        : rest.sliced(textStart + 2);

        Item item;
        item.ms = tags.value("tmi-sent-ts").toLongLong();
        if (item.ms < fromMs || item.ms >= toMs)
        {
            continue;
        }
        item.id = QString::fromLatin1(tags.value("id"));

        if (command == "CLEARCHAT" || command == "CLEARMSG")
        {
            item.kind = Item::Kind::Moderation;
            item.id.clear();
            items.push_back(std::move(item));
            continue;
        }
        if (command == "USERNOTICE")
        {
            if (SUB_NOTICES.contains(tags.value("msg-id")))
            {
                item.kind = Item::Kind::Subscription;
                items.push_back(std::move(item));
            }
            continue;
        }
        if (command != "PRIVMSG")
        {
            continue;
        }

        const auto bang = prefix.indexOf('!');
        item.login =
            QString::fromUtf8(bang < 0 ? prefix : prefix.first(bang)).toLower();
        if (item.login.isEmpty())
        {
            continue;
        }
        item.name = unescapeTag(tags.value("display-name"));
        if (const auto color = tags.value("color"); !color.isEmpty())
        {
            item.color = QColor(QString::fromLatin1(color));
        }
        item.first = tags.value("first-msg") == "1";

        auto message = QString::fromUtf8(text);
        if (message.startsWith(u"\x01" "ACTION "))
        {
            message = message.mid(8);
            if (message.endsWith(u'\x01'))
            {
                message.chop(1);
            }
        }

        // Twitch emotes: "id:from-to,from-to/id:from-to" (code points)
        QSet<QString> twitchNames;
        if (const auto emotes = tags.value("emotes"); !emotes.isEmpty())
        {
            const auto codepoints = message.toUcs4();
            for (const auto emote : split(emotes, '/'))
            {
                const auto colon = emote.indexOf(':');
                if (colon <= 0)
                {
                    continue;
                }
                const auto id = QString::fromLatin1(emote.first(colon));
                for (const auto range : split(emote.sliced(colon + 1), ','))
                {
                    const auto dash = range.indexOf('-');
                    if (dash <= 0)
                    {
                        continue;
                    }
                    const auto from = range.first(dash).toInt();
                    const auto to = range.sliced(dash + 1).toInt();
                    if (from < 0 || to < from || to >= codepoints.size())
                    {
                        continue;
                    }
                    const auto name = QString::fromUcs4(
                        reinterpret_cast<const char32_t *>(
                            codepoints.constData()) +
                            from,
                        to - from + 1);
                    twitchNames.insert(name);
                    item.twitchEmotes.emplace_back(id, name);
                }
            }
        }
        // 7TV, BTTV and FFZ emotes: whole words found in the maps
        for (const auto word :
             QStringView(message).split(u' ', Qt::SkipEmptyParts))
        {
            const auto name = word.toString();
            if (twitchNames.contains(name))
            {
                continue;
            }
            for (const auto &map : maps)
            {
                auto it = map->find(EmoteName{name});
                if (it != map->end())
                {
                    item.emotes.push_back(it->second);
                    break;
                }
            }
        }
        items.push_back(std::move(item));
    }
    return items;
}

QString utcText(qint64 ms)
{
    return QDateTime::fromMSecsSinceEpoch(ms, QTimeZone::UTC)
        .toString(QStringLiteral("yyyy-MM-dd'T'HH:mm:ss.zzz'Z'"));
}

struct WindowEvidence {
    QSet<qint64> minutes;
    bool answered = false;
};

// A gap of consecutive full minutes in a response is worth checking with
// another mirror. Empty responses never establish complete coverage.
bool needsFallback(const WindowEvidence &evidence, qint64 fromMs, qint64 toMs)
{
    if (evidence.minutes.isEmpty())
        return true;
    int gap = 0;
    for (auto minute = (fromMs + 59999) / 60000; minute < toMs / 60000; ++minute)
    {
        gap = evidence.minutes.contains(minute) ? 0 : gap + 1;
        if (gap >= 2)
            return true;
    }
    return false;
}

void readWindow(const QString &name, int generation, qint64 fromMs,
                qint64 untilMs, int mirror, int tried, bool failed,
                std::shared_ptr<WindowEvidence> evidence = {});

std::deque<std::function<void()>> pendingHistory;
int activeHistoryReads = 0;
QElapsedTimer lastHistoryRead;
bool dispatchScheduled = false;

void dispatchHistory()
{
    if (isAppAboutToQuit())
    {
        pendingHistory.clear();
        return;
    }
    while (activeHistoryReads < BACKGROUND_READS && !pendingHistory.empty())
    {
        const auto delay = lastHistoryRead.isValid()
            ? BACKGROUND_READ_INTERVAL_MS - lastHistoryRead.elapsed() : 0;
        if (delay > 0)
        {
            if (!dispatchScheduled)
            {
                dispatchScheduled = true;
                QTimer::singleShot(int(delay), QCoreApplication::instance(), [] {
                    dispatchScheduled = false;
                    dispatchHistory();
                });
            }
            return;
        }
        auto task = std::move(pendingHistory.front());
        pendingHistory.pop_front();
        task();
    }
}

void enqueueWindow(const QString &name, int generation, qint64 fromMs,
                   qint64 untilMs, int mirror, int tried, bool failed,
                   std::shared_ptr<WindowEvidence> evidence = {})
{
    pendingHistory.emplace_back([=] {
        if (const auto *entry = find(name, generation);
            entry && entry->data.history == ChannelStatsData::History::Loading)
        {
            ++activeHistoryReads;
            lastHistoryRead.start();
            readWindow(name, generation, fromMs, untilMs, mirror, tried, failed, evidence);
        }
    });
    dispatchHistory();
}

void finishHistoryRequest()
{
    --activeHistoryReads;
    dispatchHistory();
}

/// The next piece of the logs, or the end of reading.
void nextWindow(const QString &name, int generation, qint64 fromMs,
                qint64 untilMs, int mirror)
{
    auto *entry = find(name, generation);
    if (entry == nullptr)
    {
        return;
    }
    untilMs = std::max(untilMs, entry->data.historyUntil.toMSecsSinceEpoch());
    entry->data.historyRead = QDateTime::fromMSecsSinceEpoch(fromMs);
    if (fromMs >= untilMs)
    {
        // no mirror had any of it: the channel is not logged
        if (entry->data.history == ChannelStatsData::History::Loading)
        {
            entry->data.history = !entry->logsAnswered
                                      ? ChannelStatsData::History::Unavailable
                                      : entry->historyIncomplete ? ChannelStatsData::History::Partial
                                                                 : ChannelStatsData::History::Done;
        }
        return;
    }
    enqueueWindow(name, generation, fromMs, untilMs, mirror, 0, false);
}

void readWindow(const QString &name, int generation, qint64 fromMs,
                qint64 untilMs, int mirror, int tried, bool failed,
                std::shared_ptr<WindowEvidence> evidence)
{
    const auto toMs = std::min(fromMs + WINDOW_MS, untilMs);
    const auto url = QStringLiteral("%1/channel/%2?raw&from=%3&to=%4")
                         .arg(LOG_MIRRORS[mirror], name.section(u':', 0, 0), utcText(fromMs),
                              utcText(toMs));
    auto *entry = find(name, generation);
    if (entry == nullptr)
    {
        return;
    }
    auto maps = emoteMapsOf(entry->channel.lock());
    if (!evidence)
        evidence = std::make_shared<WindowEvidence>();

    // a mirror that does not have this piece: the next one is asked; when
    // none has it, the piece is skipped (404 means "no messages" too)
    const auto tryNext = [name, generation, fromMs, toMs, untilMs, mirror,
                          tried, evidence](bool failure) {
        const auto count = int(LOG_MIRRORS.size());
        if (tried + 1 < count)
        {
            enqueueWindow(name, generation, fromMs, untilMs,
                       (mirror + 1) % count, tried + 1, failure, evidence);
            return;
        }
        if (failure || needsFallback(*evidence, fromMs, toMs))
        {
            if (auto *entry = find(name, generation))
            {
                entry->historyIncomplete = true;
                for (auto minute = fromMs / 60000; minute <= (toMs - 1) / 60000; ++minute)
                    if (!entry->data.perMinute.contains(minute))
                        entry->data.incompleteMinutes.insert(minute);
            }
        }
        nextWindow(name, generation, toMs, untilMs, mirror);
    };

    NetworkRequest(QUrl(url))
        .timeout(LOG_TIMEOUT_MS)
        .concurrent()
        .onSuccess([name, generation, fromMs, toMs, untilMs, mirror, evidence, tryNext,
                    maps = std::move(maps)](const NetworkResult &result) {
            auto items = parseLog(result.getData(), fromMs, toMs, maps);
            postToThread([name, generation, fromMs, toMs, untilMs, mirror, evidence, tryNext,
                          items = std::move(items)]() mutable {
                finishHistoryRequest();
                auto *entry = find(name, generation);
                if (entry == nullptr || isAppAboutToQuit())
                {
                    return;
                }
                if (!items.empty())
                    entry->logsAnswered = true;
                const bool alternate = evidence->answered;
                evidence->answered |= !items.empty();
                auto *twitchEmotes = getApp()->getEmotes()->getTwitchEmotes();
                for (auto &item : items)
                {
                    if (item.kind == Item::Kind::Chat)
                        evidence->minutes.insert(item.ms / 60000);
                    // Moderation notices lack stable message IDs; don't count
                    // the same event a second time on an overlapping mirror.
                    if (alternate && item.id.isEmpty())
                        continue;
                    // The extended range intentionally overlaps the local
                    // buffer. Preserve the former boundary for id-less
                    // moderation events, which can't be deduplicated by ID.
                    if (item.kind == Item::Kind::Moderation &&
                        item.id.isEmpty() && item.ms >= entry->moderationLogUntil)
                        continue;
                    for (const auto &[id, emoteName] : item.twitchEmotes)
                    {
                        item.emotes.push_back(twitchEmotes->getOrCreateEmote(
                            EmoteId{id}, EmoteName{emoteName}));
                    }
                    add(*entry, item);
                }
                if (needsFallback(*evidence, fromMs, toMs))
                    tryNext(false);
                else
                    nextWindow(name, generation, toMs, untilMs, mirror);
            });
        })
        .onError([name, generation, failed, tryNext](
                     const NetworkResult &result) {
            const auto status = result.status();
            postToThread([name, generation, failed, tryNext, status] {
                finishHistoryRequest();
                if (find(name, generation) == nullptr || isAppAboutToQuit())
                {
                    return;
                }
                if (status == 403)
                {
                    // the channel opted out of being logged
                    auto *entry = find(name, generation);
                    entry->data.history = entry->logsAnswered ? ChannelStatsData::History::Partial
                                                              : ChannelStatsData::History::Unavailable;
                    for (auto minute = entry->data.historyRead.toMSecsSinceEpoch() / 60000;
                         minute <= entry->data.historyUntil.toMSecsSinceEpoch() / 60000; ++minute)
                        if (!entry->data.perMinute.contains(minute))
                            entry->data.incompleteMinutes.insert(minute);
                    return;
                }
                tryNext(failed || status != 404);
            });
        })
        .execute();
}

// ---- counting ---------------------------------------------------------------

/// Counts anew: the current stream (the chat's messages since it went live,
/// the rest from the logs) or, while offline, what the chat shows.
void restart(const QString &name, Tracked &entry,
             const std::shared_ptr<Channel> &channel, const SavedStream &stream = {})
{
    entry.cacheLoading = false;
    flushCache(entry);
    entry.cachePath.clear();
    entry.cachePending.clear();
    entry.generation = nextGeneration();
    entry.seen.clear();
    entry.logsAnswered = false;
    entry.historyIncomplete = false;
    entry.data = {};
    entry.streamId = stream.id;
    entry.lastSeenLive = stream.lastLive;

    const auto now = QDateTime::currentDateTime();
    auto streamStarted = stream.start;
    // stand only: "<from>/<to>" (ISO) — a past stream of this channel, read
    // from the logs as if it were the current one
    std::optional<qint64> testUntil;
    if (const auto test = qEnvironmentVariable("MIST1X_STATS_TEST_STREAM");
        !test.isEmpty())
    {
        const auto parts = test.split(u'/');
        streamStarted = QDateTime::fromString(parts.value(0), Qt::ISODate);
        testUntil = QDateTime::fromString(parts.value(1), Qt::ISODate)
                        .toMSecsSinceEpoch();
        entry.streamId = QStringLiteral("test");
    }
    const auto windowEnd = testUntil ? QDateTime::fromMSecsSinceEpoch(*testUntil) :
        stream.end.isValid() ? stream.end : now;
    const auto start = streamStarted.isValid()
                           ? std::max(streamStarted, windowEnd.addSecs(-KEEP_MINUTES * 60))
                           : QDateTime{};
    entry.data.streamStarted = streamStarted;
    entry.data.streamEnded = stream.end;
    entry.data.streamId = entry.streamId;
    entry.data.categories = stream.categories;
    entry.data.endWasObserved = stream.endWasObserved;
    entry.data.endNoticeDismissed = stream.dismissed;
    entry.data.live = start.isValid() && !stream.end.isValid();
    entry.data.sinceStreamStart = start.isValid();
    entry.data.since = start;
    const auto startMs = start.isValid() ? start.toMSecsSinceEpoch() : 0;
    entry.moderationLogUntil = now.toMSecsSinceEpoch();
    if (start.isValid() && !testUntil)
        startCache(name, entry);

    std::optional<qint64> earliest = testUntil;
    for (const auto &message : channel->getMessageSnapshot())
    {
        if (testUntil)
        {
            break;
        }
        auto item = itemFrom(*message);
        if (!item || item->ms < startMs ||
            (stream.end.isValid() && item->ms >= stream.end.toMSecsSinceEpoch()))
        {
            continue;
        }
        if (!earliest || item->ms < *earliest)
        {
            earliest = item->ms;
        }
        add(entry, *item);
    }

    if (!start.isValid())
    {
        entry.data.since = earliest
                               ? QDateTime::fromMSecsSinceEpoch(std::min(
                                     *earliest, now.toMSecsSinceEpoch()))
                               : now;
        return;
    }
    entry.data.since = start;
    // The earliest buffered message is NOT evidence that the intervening
    // history is complete: a restored buffer can contain a hole after exit.
    const auto untilMs = windowEnd.toMSecsSinceEpoch();
    entry.moderationLogUntil = earliest.value_or(untilMs);
    if (untilMs - startMs > MIN_GAP_MS)
    {
        entry.data.history = ChannelStatsData::History::Available;
        entry.data.historyUntil = QDateTime::fromMSecsSinceEpoch(untilMs);
        entry.data.historyRead = start;
    }
}

bool canRestore(const SavedStream &stream, const QDateTime &now)
{
    const auto end = stream.end.isValid() ? stream.end : stream.lastLive;
    return !stream.id.isEmpty() && stream.start.isValid() && end.isValid() &&
           stream.start <= end && end <= now && end.secsTo(now) <= RETAIN_STREAM_SECS;
}

}  // namespace

void ChannelStats::attach(const std::shared_ptr<Channel> &channel)
{
    if (!channel || channel->getName().isEmpty())
    {
        return;
    }
    auto *twitchChannel = dynamic_cast<TwitchChannel *>(channel.get());
    if (!twitchChannel && (!getApp()->isTest() || channel->getType() != Channel::Type::None))
        return;
    const auto name = statsKey(channel->getName(), twitchChannel && twitchChannel->isAnonymous());
    ensureCacheTimer();
    auto &entry = tracked()[name];
    if (entry.channel.lock() == channel)
    {
        return;  // already counted
    }
    entry.channel = channel;
    entry.checkedSavedStream = false;
    restart(name, entry, channel);

    std::weak_ptr<Channel> weak = channel;
    entry.appended = std::make_unique<pajlada::Signals::ScopedConnection>(
        channel->messageAppended.connect(
            [name, weak](MessagePtr &message, auto) {
                auto it = tracked().find(name);
                if (it == tracked().end() || weak.lock() == nullptr ||
                    !message)
                {
                    return;
                }
                if (auto item = itemFrom(*message))
                {
                    add(it->second, *item);
                }
            }));
    // the history loaded on joining comes in front of the chat
    entry.prepended = std::make_unique<pajlada::Signals::ScopedConnection>(
        channel->messagesAddedAtStart.connect(
            [name, weak](std::vector<MessagePtr> &messages) {
                auto it = tracked().find(name);
                if (it == tracked().end() || weak.lock() == nullptr)
                {
                    return;
                }
                auto &data = it->second.data;
                const auto startMs =
                    data.sinceStreamStart ? data.since.toMSecsSinceEpoch() : 0;
                const auto logsUntil =
                    data.history == ChannelStatsData::History::NotNeeded ||
                            data.history == ChannelStatsData::History::Available
                        ? 0
                        : it->second.moderationLogUntil;
                for (const auto &message : messages)
                {
                    auto item = message ? itemFrom(*message) : std::nullopt;
                    // the logs count this stretch's subscriptions and bans
                    if (!item || item->ms < startMs ||
                        (item->kind != Item::Kind::Chat && item->id.isEmpty() &&
                         item->ms < logsUntil))
                    {
                        continue;
                    }
                    add(it->second, *item);
                    if (!data.sinceStreamStart &&
                        item->ms < data.since.toMSecsSinceEpoch())
                    {
                        data.since = QDateTime::fromMSecsSinceEpoch(item->ms);
                    }
                }
            }));
    entry.filled = std::make_unique<pajlada::Signals::ScopedConnection>(
        channel->filledInMessages.connect([name, weak](const std::vector<MessagePtr> &messages) {
            auto it = tracked().find(name);
            if (it == tracked().end() || weak.lock() == nullptr)
                return;
            for (const auto &message : messages)
                if (message)
                    if (auto item = itemFrom(*message); item && item->kind == Item::Kind::Chat)
                    {
                        add(it->second, *item);
                        auto &data = it->second.data;
                        if (!data.sinceStreamStart && item->ms < data.since.toMSecsSinceEpoch())
                            data.since = QDateTime::fromMSecsSinceEpoch(item->ms);
                    }
        }));
    if (twitchChannel != nullptr && twitchChannel->isLive())
    {
        observeStreamStatus(*twitchChannel);
    }
}

bool ChannelStats::observeStreamStatus(const TwitchChannel &twitch)
{
    const auto name = statsKey(twitch.getName(), twitch.isAnonymous());
    auto it = tracked().find(name);
    if (it == tracked().end() || it->second.streamId == u"test")
    {
        return false;
    }
    auto &entry = it->second;
    auto channel = entry.channel.lock();
    if (channel.get() != &twitch)
    {
        return false;
    }
    const auto now = QDateTime::currentDateTimeUtc();
    const auto loadInBackground = [&twitch] {
        if (!getApp()->isTest())
        {
            ChannelStats::requestHistory(twitch.getName(), twitch.isAnonymous());
        }
    };
    if (twitch.isLive())
    {
        QString id;
        QDateTime started;
        {
            const auto status = twitch.accessStreamStatus();
            id = status->streamId;
            started = status->startedAt;
        }
        if (id.isEmpty() || !started.isValid() || started > now)
        {
            return false;
        }
        const auto categories = categoryTotals(categorytracker::latest(twitch.roomId()), id, started, now);
        if (id != entry.streamId || !entry.data.live)
        {
            restart(name, entry, channel, SavedStream{.id = id, .start = started,
                .lastLive = now, .categories = categories});
            saveStream(name, entry);
            loadInBackground();
            return true;
        }
        if (!categories.isEmpty())
        {
            entry.data.categories = categories;
        }
        if (entry.lastSeenLive.secsTo(now) >= 60)
        {
            entry.lastSeenLive = now;
            saveStream(name, entry);
        }
        return false;
    }

    if (entry.data.live)
    {
        auto &data = entry.data;
        const auto categories = categoryTotals(categorytracker::latest(twitch.roomId()),
                                               data.streamId, data.streamStarted, now);
        if (!categories.isEmpty())
        {
            data.categories = categories;
        }
        data.live = false;
        data.streamEnded = now;
        data.endWasObserved = true;
        if (data.history != ChannelStatsData::History::Unavailable)
        {
            const auto from = data.historyRead.isValid() ? data.historyRead : data.since;
            if (from.msecsTo(now) >= MIN_GAP_MS)
            {
                data.historyUntil = now;
                if (data.history != ChannelStatsData::History::Loading)
                {
                    data.historyRead = from;
                    data.history = ChannelStatsData::History::Available;
                    loadInBackground();
                }
            }
        }
        saveStream(name, entry);
        return true;
    }

    if (entry.streamId.isEmpty() && !std::exchange(entry.checkedSavedStream, true) &&
        !getApp()->isTest())
    {
        auto saved = readSavedStream(name);
        const auto state = categorytracker::latest(twitch.roomId());
        if (!saved.end.isValid() && !saved.id.isEmpty() && saved.id == state.stream)
        {
            const auto checked = QDateTime::fromSecsSinceEpoch(state.seen, QTimeZone::UTC);
            if (checked <= now && checked >= saved.start && checked > saved.lastLive)
            {
                saved.lastLive = checked;
            }
        }
        if (canRestore(saved, now))
        {
            // A stream that ended during shutdown has no known end time.
            // Restore its confirmed interval without counting offline chat.
            if (!saved.end.isValid())
            {
                saved.end = saved.lastLive;
            }
            if (saved.categories.isEmpty() || !saved.endWasObserved)
            {
                const auto categories = categoryTotals(state, saved.id, saved.start, saved.end);
                if (!categories.isEmpty())
                {
                    saved.categories = categories;
                }
            }
            restart(name, entry, channel, saved);
            saveStream(name, entry);
            loadInBackground();
            return true;
        }
    }
    return false;
}

bool ChannelStats::hasEndNotice(const TwitchChannel &channel)
{
#ifdef NOCTIS_PUBLIC_RELAY
    // A restored interval can end at the last live observation, before the
    // actual stream ended. Keep these stats available on demand only for now.
    Q_UNUSED(channel);
    return false;
#else
    return pendingEndNotice(channel) != nullptr;
#endif
}

bool ChannelStats::dismissEndNotice(TwitchChannel &channel)
{
    auto *entry = pendingEndNotice(channel);
    if (!entry)
    {
        return false;
    }
    entry->data.endNoticeDismissed = true;
    saveStream(statsKey(channel.getName(), channel.isAnonymous()), *entry);
    channel.streamStatusChanged.invoke();
    return true;
}

void ChannelStats::requestHistory(const QString &channelName, bool anonymous)
{
    const auto name = statsKey(channelName, anonymous);
    auto it = tracked().find(name);
    if (it == tracked().end() || it->second.channel.expired() ||
        it->second.data.history != ChannelStatsData::History::Available)
        return;
    auto &entry = it->second;
    entry.data.history = ChannelStatsData::History::Loading;
    enqueueWindow(name, entry.generation, entry.data.historyRead.toMSecsSinceEpoch(),
                  entry.data.historyUntil.toMSecsSinceEpoch(), 0, 0, false);
}

void ChannelStats::requestCategoryNames(const QString &channelName, bool anonymous)
{
    auto it = tracked().find(statsKey(channelName, anonymous));
    if (it == tracked().end())
        return;
    auto &entry = it->second;
    QStringList missing;
    static QHash<QString, qint64> retryAfter;
    const auto now = QDateTime::currentSecsSinceEpoch();
    bool changed = false;
    for (auto &row : entry.data.categories)
    {
        if (!row.name.isEmpty())
            continue;
        row.name = twitchCategoryName(row.id);
        if (!row.name.isEmpty())
            changed = true;
        else if (!getApp()->isTest() && categorytracker::validUid(row.id) &&
                 missing.size() < 100 && retryAfter.value(row.id) <= now)
        {
            missing.append(row.id);
            retryAfter.insert(row.id, now + 5 * 60);
        }
    }
    if (changed)
        saveStream(it->first, entry);
    if (!missing.isEmpty())
    {
        getHelix()->fetchGames(missing, {}, [](const std::vector<HelixGame> &games) {
            for (const auto &game : games)
            {
                if (!game.name.isEmpty())
                {
                    twitchCategoryName(game.id, game.name);
                    retryAfter.remove(game.id);
                }
            }
        }, [] {});
    }
}

ChannelStatsData ChannelStats::get(const QString &channelName, bool anonymous)
{
    auto it = tracked().find(statsKey(channelName, anonymous));
    if (it == tracked().end())
    {
        return {};
    }
    return it->second.data;
}

QJsonArray ChannelStats::fixtureChecks()
{
    QJsonArray checks;
    if (!getApp()->isTest())
        return checks;
    auto check = [&checks](QString name, bool ok) {
        checks.append(QJsonObject{{"name", name}, {"ok", ok}});
    };
    const auto oldInterval = qgetenv("MIST1X_STATS_TEST_STREAM");
    const auto streamStart = QDateTime::fromString("2026-01-01T00:00:00Z", Qt::ISODate);
    const auto windowEnd = streamStart.addDays(3);
    qputenv("MIST1X_STATS_TEST_STREAM",
            (streamStart.toString(Qt::ISODate) + u'/' + windowEnd.toString(Qt::ISODate)).toUtf8());
    auto group = std::make_shared<Channel>("stats_fixture_platform", Channel::Type::None);
    Tracked longStream;
    restart(group->getName(), longStream, group);
    if (oldInterval.isNull())
        qunsetenv("MIST1X_STATS_TEST_STREAM");
    else
        qputenv("MIST1X_STATS_TEST_STREAM", oldInterval);
    check("three-day stream retains real start and counts the newest day",
          longStream.data.streamStarted == streamStart && longStream.data.since == windowEnd.addDays(-1));
    check("fixture can stage its public history without a network request",
          longStream.data.history == ChannelStatsData::History::Available);
    const auto now = QDateTime::currentDateTimeUtc();
    SavedStream ended{.id = "stats-fixture-previous", .start = now.addSecs(-3600),
        .lastLive = now.addSecs(-180), .end = now.addSecs(-120),
        .endWasObserved = true, .dismissed = true};
    categorytracker::State categories;
    const auto first = ended.start.toSecsSinceEpoch();
    categories.observe(ended.id, "1", "First game", first, first);
    categories.observe(ended.id, "1", "First game", first, first + 60);
    categories.observe(ended.id, "2", "Second game", first, first + 90);
    categories.observe(ended.id, "2", "Second game", first, first + 120);
    categories = categorytracker::State::decode(categories.encode());
    // The resumed stream must leave the downtime unassigned.
    categories.observe(ended.id, "1", "First game", first, first + 900);
    categories.observe(ended.id, "1", "First game", first, first + 960);
    ended.categories = categoryTotals(categories, ended.id, ended.start, ended.end);
    check("category totals reopen with labels, merge repeated categories and exclude unobserved gaps",
          ended.categories.size() == 2 && ended.categories.first().name == "First game" &&
          ended.categories.first().seconds == 120 && ended.categories.last().name == "Second game" &&
          ended.categories.last().seconds == 30);
    check("old category state is ignored for a different Twitch stream",
          categoryTotals(categories, "new-stream", ended.start, ended.end).isEmpty());
    // Older moderator files recorded IDs and durations for previous games.
    // Only the most recent game had a name.
    const auto legacyStart = now.addSecs(-(7200 + 540 + 1080));
    categorytracker::State legacy;
    legacy.observe(ended.id, "123456789", "Trust Your Gut", legacyStart.toSecsSinceEpoch(),
                   now.addSecs(-1080).toSecsSinceEpoch());
    legacy.seen = now.toSecsSinceEpoch();
    legacy.completed.insert("509658", 7200);
    auto legacyRows = categoryTotals(legacy, ended.id, legacyStart, now);
    check("legacy category ID is named offline and nine minutes remain unobserved",
          legacyRows.size() == 2 && legacyRows[0].name == "Just Chatting" &&
          legacyRows[0].seconds == 7200 && legacyRows[1].name == "Trust Your Gut" &&
          legacyStart.secsTo(now) - legacyRows[0].seconds - legacyRows[1].seconds == 540);
    const auto lookupFixture = QStringLiteral("stats_fixture_category_names");
    auto &lookupRows = tracked()[lookupFixture].data.categories;
    lookupRows = {{"9876500123", {}, 123}};
    // The title can arrive from either a clip or the asynchronous Helix batch.
    twitchCategoryName("9876500123", "Recovered title");
    ChannelStats::requestCategoryNames(lookupFixture, false);
    check("resolving a missing title leaves the recorded duration intact",
          lookupRows.front().name == "Recovered title" && lookupRows.front().seconds == 123);
    tracked().erase(lookupFixture);
    const auto saved = decodeStream(encodeStream(ended));
    check("stream state preserves exact interval, provenance and dismissal on disk",
          canRestore(saved, now) && saved.id == ended.id && saved.start == ended.start &&
          saved.lastLive == ended.lastLive && saved.end == ended.end &&
          saved.endWasObserved && saved.dismissed);
    check("finished stream snapshot retains category totals independently of the tracker",
          saved.categories.size() == 2 && saved.categories.first().name == "First game" &&
          saved.categories.first().seconds == 120);
    auto closedWhileLive = saved;
    closedWhileLive.end = {};
    closedWhileLive.endWasObserved = false;
    check("offline startup can recover only the last confirmed live interval",
          canRestore(closedWhileLive, now) && !closedWhileLive.end.isValid() &&
          !canRestore(closedWhileLive, now.addDays(3)) && !canRestore(decodeStream("unreadable"), now));
#ifdef NOCTIS_PUBLIC_RELAY
    {
        const auto channel = std::make_shared<TwitchChannel>("stats_fixture_offline_notice");
        const auto name = channel->getName();
        auto partial = closedWhileLive;
        partial.end = partial.lastLive;
        partial.dismissed = false;
        const auto key = statsKey(name, channel->isAnonymous());
        auto &entry = tracked()[key];
        entry.channel = channel;
        restart(key, entry, channel, partial);
        check("Public keeps recovered stats without offering the stream-end notice",
              pendingEndNotice(*channel) && !hasEndNotice(*channel) &&
              get(name, channel->isAnonymous()).streamEnded == partial.end);
        tracked().erase(key);
    }
#endif
    Tracked previousStream;
    restart(group->getName(), previousStream, group, saved);
    const Item beforeEnd{.id = "before", .login = "test", .ms = ended.end.addSecs(-1).toMSecsSinceEpoch()};
    const Item offlineChat{.id = "after", .login = "test", .ms = ended.end.addSecs(1).toMSecsSinceEpoch()};
    add(previousStream, beforeEnd, false);
    add(previousStream, offlineChat, false);
    check("restored stream counts only chat before the end and can recover missing logs",
          previousStream.data.messages == 1 && !previousStream.data.live &&
          previousStream.data.streamEnded == ended.end && previousStream.data.historyUntil == ended.end &&
          previousStream.data.history == ChannelStatsData::History::Available);
    for (const auto type : {Channel::Type::Kick, Channel::Type::YouTube})
        attach(std::make_shared<Channel>(group->getName(), type));
    check("other providers cannot replace the Twitch statistics entry", !tracked().contains(group->getName()));
    const auto start = QDateTime::currentDateTime().addSecs(-600);
    const auto ms = start.toMSecsSinceEpoch();
    const auto minute = ms / 60000;
    auto item = Item{.id = "a", .login = "synthetic", .name = "Synthetic",
                     .color = QColor("#b8a7f0"), .ms = ms, .first = true};
    item.cachedEmotes = {"TestSmile"};
    Tracked capped;
    capped.data.messages = MAX_EVENTS;
    add(capped, item);
    check("count limit is visible and stops retaining more identities",
          capped.data.countLimitReached && capped.seen.empty() && capped.data.messages == MAX_EVENTS);
    const auto restored = decodeItem(encodeItem(item));
    check("journal roundtrip retains id, login, timestamp and name", restored &&
          restored->id == item.id && restored->ms == item.ms && restored->name == item.name && restored->login == item.login && restored->cachedEmotes == item.cachedEmotes);
    check("invalid journal line is ignored", !decodeItem("broken"));
    Tracked entry;
    entry.data.since = start;
    entry.data.sinceStreamStart = true;
    add(entry, item);
    add(entry, item);
    auto second = item;
    second.id = "b";
    second.ms += 120000;
    add(entry, second);
    auto earlier = item;
    earlier.id = "prestream";
    earlier.ms -= 1;
    add(entry, earlier);
    check("identity merge and stream boundary", entry.data.messages == 2 && entry.data.chatters["synthetic"].messages == 2);
    check("messages retain original minutes", entry.data.perMinute.value(minute) == 1 && entry.data.perMinute.value(minute + 2) == 1);
    check("first-message count is not duplicated", entry.data.firstMessages == 1);
    WindowEvidence evidence;
    evidence.minutes = {minute, minute + 3};
    check("gap inside a successful mirror response triggers fallback", needsFallback(evidence, minute * 60000, (minute + 4) * 60000));
    evidence.minutes.insert(minute + 1);
    evidence.minutes.insert(minute + 2);
    check("merged coverage stops further mirror requests", !needsFallback(evidence, minute * 60000, (minute + 4) * 60000));
    check("empty success is not complete", needsFallback({}, minute * 60000, (minute + 1) * 60000));
    auto name = QStringLiteral("stats_fixture_journal");
    auto journalOwner = std::make_shared<Channel>(name, Channel::Type::None);
    auto &journal = tracked()[name];
    journal.channel = journalOwner;
    check("separate normal and anonymous statistics", statsKey(name, false) != statsKey(name, true));
    journal.streamId = QString::number(ms);
    journal.data.since = start;
    journal.data.sinceStreamStart = true;
    startCache(name, journal);
    add(journal, item);
    add(journal, second);
    flushCache(journal);
    journalWriter().wait();
    const auto path = journal.cachePath;
    check("journal records written", !path.isEmpty() && QFileInfo(path).size() > 0 && journal.cachePending.isEmpty());
    // Cross multiple read boundaries, including a batch with no usable rows.
    {
        QFile extra(path);
        const bool opened = extra.open(QIODevice::WriteOnly | QIODevice::Append);
        check("journal batch fixture can append", opened);
        if (opened)
        {
            extra.write(QByteArray("bad\n").repeated(2 * JOURNAL_BATCH_LINES));
            for (int i = 0; i < JOURNAL_BATCH_LINES; ++i)
            {
                auto row = item;
                row.id = QStringLiteral("batch-%1").arg(i);
                extra.write(encodeItem(row));
            }
            extra.write(encodeItem(second));
        }
    }
    ++journal.generation;
    journal.seen.clear();
    journal.data = {};
    journal.data.since = start;
    journal.data.sinceStreamStart = true;
    const auto originalBytes = QFileInfo(path).size();
    startCache(name, journal);
    auto live = item;
    live.id = QStringLiteral("live-during-replay");
    add(journal, live);
    add(journal, second);
    QEventLoop loop;
    QTimer poll;
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
        if (!journal.cacheLoading)
            loop.quit();
    });
    poll.start(10);
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    loop.exec();
    const auto expected = JOURNAL_BATCH_LINES + 3;
    check("local cache reload restores all batches, distinct IDs and minute buckets",
          !journal.cacheLoading && journal.data.messages == expected &&
          journal.data.perMinute.value(minute) == expected - 1 &&
          journal.data.perMinute.value(minute + 2) == 1 &&
          journal.data.chatters.value(item.login).messages == expected &&
          journal.data.emotes.value(QStringLiteral("TestSmile")).uses == expected &&
          journal.data.firstMessages == 1 && journal.cachePending.isEmpty());
    add(journal, second);
    check("live/log overlap after restart is deduplicated", journal.data.messages == expected);
    journalWriter().wait();
    check("replay appends only the new live row even when an existing ID arrived during loading",
          QFileInfo(path).size() == originalBytes + encodeItem(live).size());
    startCache(name, journal);
    auto nextStream = QString::number(ms + 1);
    journal.streamId = nextStream;
    ++journal.generation;
    journal.cacheLoading = false;
    journal.seen.clear();
    journal.data = {};
    startCache(name, journal);
    QThreadPool::globalInstance()->waitForDone();
    QCoreApplication::sendPostedEvents(QCoreApplication::instance(), QEvent::MetaCall);
    check("new stream does not reuse previous stream stats", !journal.cacheLoading && journal.data.messages == 0);
    journalOwner.reset();
    check("closed channel rejects old log callbacks", find(name, journal.generation) == nullptr);

    // An unavailable directory forces a write to fail without depending on
    // platform file-lock behavior. Restore access and check ordered retry.
    QTemporaryDir retryDir;
    if (retryDir.isValid())
    {
        const auto retryPath = retryDir.filePath(QStringLiteral("missing/journal.jsonl"));
        const QByteArray firstHeader("[\"noctis-stats-v1\",\"first\"]\n");
        journalWriter().append(retryPath, firstHeader, QByteArray("first\n"));
        journalWriter().wait();
        JournalWriter::prepareFile(retryPath, firstHeader);
        journalWriter().append(retryPath, firstHeader, QByteArray("second\n"));
        journalWriter().wait();
        auto read = [&retryPath] {
            QFile file(retryPath);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
        };
        check("failed journal append is retried in order",
              read() == firstHeader + "first\nsecond\n");

        const QByteArray nextHeader("[\"noctis-stats-v1\",\"second\"]\n");
        qint64 prepared = -1;
        journalWriter().prepare(retryPath, nextHeader, [&](qint64 size) { prepared = size; });
        journalWriter().wait();
        check("background preparation writes the next stream header", prepared == nextHeader.size());
        journalWriter().append(retryPath, firstHeader, QByteArray("stale\n"));
        journalWriter().wait();
        journalWriter().append(retryPath, nextHeader, QByteArray("new\n"));
        journalWriter().wait();
        check("writer never appends stale rows to another stream",
              read() == nextHeader + "new\n");
    }
    else
    {
        check("journal writer retry fixture has a writable temporary directory", false);
    }
    return checks;
}

}  // namespace chatterino
