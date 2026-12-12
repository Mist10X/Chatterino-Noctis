// SPDX-License-Identifier: MIT
#pragma once

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QThreadPool>

#include <memory>
#include <utility>

#ifdef Q_OS_WIN
#    include <io.h>
#else
#    include <unistd.h>
#endif

namespace chatterino::automoderation {

// One per account. Test matches, invalid targets and excluded roles never
// consume a real moderation slot. No action waits for a slot to become free.
struct ActionGate {
    QHash<QString, QElapsedTimer> sent;
    bool take(const QString &room)
    {
        auto &clock = this->sent[room];
        if (clock.isValid() && !clock.hasExpired(1000))
            return false;
        clock.start();
        return true;
    }
};

struct ActionHistory {
    static constexpr int limit = 4096;
    static constexpr qint64 lifetime = 7LL * 86400000;
    QList<QString> order;
    QHash<QString, QJsonObject> entries;

    // Keep at least twice the live event acceptance window even during
    // bursts. A completed entry rolling out must not permit a second action.
    void trim(qint64 now)
    {
        qsizetype index = 0;
        while (index < this->order.size())
        {
            const auto row = this->entries.constFind(this->order.at(index));
            const auto at = row->value("at").toInteger();
            if (at >= now - lifetime && (this->order.size() <= limit || at >= now - 60000))
                return;
            if (row->value("status") == "Pending action")
            {
                // In-flight callbacks still need this entry to record their
                // result. A busy room must not remove it or block rotation.
                ++index;
                continue;
            }
            this->entries.erase(row);
            this->order.removeAt(index);
        }
    }

    bool put(const QJsonObject &item, bool update)
    {
        const auto key = item.value("id").toString();
        if (key.isEmpty() || key.size() > 160)
            return false;
        auto found = this->entries.find(key);
        if (found != this->entries.end())
        {
            if (!update || found->value("at") != item.value("at"))
                return false;
            *found = item;
            return true;
        }
        this->entries.insert(key, item);
        this->order.append(key);
        this->trim(item.value("at").toInteger());
        return true;
    }
};

// The UI and the single writer each have their own history. After load()
// only the writer touches this object. Old schema-1 settings are read once.
// The journal then lives beside them, so adding a match never rewrites rules.
class ActionLog
{
public:
    explicit ActionLog(QString settings)
        : path_(std::move(settings) + ".events")
    {
    }

    bool load(const QJsonArray &legacy, ActionHistory &initial)
    {
        QFile file(this->path_);
        if (!file.exists())
        {
            for (const auto &value : legacy)
                if (!this->restore(value.toObject(), false))
                    return false;
        }
        else
        {
            if (!file.open(QIODevice::ReadOnly) || file.readLine(64) != "Noctis actions 1\n")
                return false;
            this->length_ = file.size();
            this->checkpoint_ = true;  // bound growth across short runs
            while (!file.atEnd())
            {
                const auto line = file.readLine(16384);
                if (line.isEmpty() || file.error() != QFileDevice::NoError)
                    return false;
                if (!line.endsWith('\n'))
                {
                    // Interrupted append. A partial reservation never
                    // authorized dispatch. Keep the prior complete records.
                    if (!file.atEnd())
                        return false;
                    this->checkpoint_ = true;
                    break;
                }
                const auto row = QJsonDocument::fromJson(line).object();
                if (!this->restore(row, true))
                    return false;
            }
        }
        if (file.error() != QFileDevice::NoError)
            return false;
        initial = this->disk_;
        return true;
    }

    bool write(const QJsonObject &entry)
    {
        if (this->failed_)
            return false;
        // A failed append may have left a partial tail. Never send the next
        // operation until a fresh load has reconciled the on-disk state.
        this->failed_ = !this->append(entry);
        return !this->failed_;
    }

private:
    bool restore(QJsonObject entry, bool update)
    {
        // The previous process cannot confirm delivery now. Retain the
        // reservation as deduplication evidence and never replay the action.
        if (entry.value("status") == "Pending action")
            entry.insert("status", "Action failed or unconfirmed; not retried");
        return this->disk_.put(entry, update);
    }

    static bool sync(QFileDevice &file)
    {
        if (!file.flush())
            return false;
#ifdef Q_OS_WIN
        return _commit(file.handle()) == 0;
#else
        return ::fsync(file.handle()) == 0;
#endif
    }

    static QByteArray line(const QJsonObject &entry)
    {
        return QJsonDocument(entry).toJson(QJsonDocument::Compact) + '\n';
    }

    bool append(const QJsonObject &entry)
    {
        QFile file(this->path_);
        if ((this->length_ < 0 && file.exists()) ||
            (this->length_ >= 0 && (!file.exists() || file.size() != this->length_)))
            return false;
        if (!this->disk_.put(entry, true))
            return false;
        if (this->checkpoint_ || this->length_ < 0 || this->updates_ >= ActionHistory::limit)
        {
            QByteArray bytes("Noctis actions 1\n");
            for (const auto &key : std::as_const(this->disk_.order))
                bytes += line(this->disk_.entries.value(key));
            QSaveFile snapshot(this->path_);
            if (!snapshot.open(QIODevice::WriteOnly) ||
                snapshot.write(bytes) != bytes.size() || !sync(snapshot) || !snapshot.commit())
                return false;
            this->length_ = bytes.size();
            this->updates_ = 0;
            this->checkpoint_ = false;
            return true;
        }
        const auto bytes = line(entry);
        if (!file.open(QIODevice::Append | QIODevice::ExistingOnly) ||
            file.write(bytes) != bytes.size() || !sync(file))
            return false;
        this->length_ += bytes.size();
        ++this->updates_;
        return true;
    }

    QString path_;
    ActionHistory disk_;
    qint64 length_ = -1;
    int updates_ = 0;
    bool checkpoint_ = false;
    bool failed_ = false;
};

// One FIFO worker for reservations and completions, drained before the
// callback receiver is destroyed. No Twitch operation runs on the worker.
struct ActionIo {
    QObject receiver;
    QThreadPool pool;

    ActionIo()
    {
        this->pool.setMaxThreadCount(1);
        this->pool.setObjectName(QStringLiteral("Noctis moderation journal"));
    }

    static ActionIo &instance()
    {
        static ActionIo io;
        return io;
    }

    template <class Callback>
    void queue(std::shared_ptr<ActionLog> log, QJsonObject row, Callback callback)
    {
        this->pool.start([this, log = std::move(log), row = std::move(row),
                          callback = std::move(callback)] {
            const bool ok = log->write(row);
            QMetaObject::invokeMethod(&this->receiver,
                [ok, callback] { callback(ok); }, Qt::QueuedConnection);
        });
    }
};

}  // namespace chatterino::automoderation
