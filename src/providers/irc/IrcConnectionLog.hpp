// SPDX-License-Identifier: MIT
#pragma once

#include <QFile>
#include <QMutex>
#include <QThreadPool>

#include <deque>
#include <functional>
#include <utility>

namespace chatterino::irc {

// A single ordered worker per process. Capturing the path with each batch
// also keeps diagnostics isolated when a test or profile changes directories.
class ConnectionLog
{
public:
    using Sink = std::function<void(const QString &, const QByteArray &)>;
    explicit ConnectionLog(Sink sink = write)
        : sink_(std::move(sink))
    {
        this->pool_.setMaxThreadCount(1);
    }
    ~ConnectionLog()
    {
        this->pool_.waitForDone();
    }

    bool append(const QString &path, const QByteArray &line)
    {
        if (path.isEmpty() || line.isEmpty()) return false;
        QMutexLocker lock(&this->mutex_);
        if (line.size() > 256 * 1024 - this->bytes_ || this->queue_.size() >= 128)
        {
            ++this->dropped_;
            return false;
        }
        if (this->queue_.empty() || this->queue_.back().first != path)
            this->queue_.emplace_back(path, QByteArray{});
        this->queue_.back().second += line;
        this->bytes_ += line.size();
        if (!this->running_)
        {
            this->running_ = true;
            this->pool_.start([this] { this->drain(); });
        }
        return true;
    }

private:
    void drain()
    {
        QMutexLocker lock(&this->mutex_);
        while (!this->queue_.empty())
        {
            auto [path, data] = std::move(this->queue_.front());
            this->queue_.pop_front();
            this->bytes_ -= data.size();
            const auto overflow = std::exchange(this->dropped_, 0);
            lock.unlock();
            if (overflow)
                data += "[irc] diagnostic lines dropped=" + QByteArray::number(overflow) + '\n';
            this->sink_(path, data);
            lock.relock();
        }
        this->running_ = false;
    }

    static void write(const QString &path, const QByteArray &data)
    {
        QFile file(path);
        if (file.size() + data.size() > 1024 * 1024)
        {
            const auto old = path + ".old";
            if ((QFile::exists(old) && !QFile::remove(old)) ||
                !QFile::rename(path, old)) return;
        }
        if (file.open(QIODevice::Append | QIODevice::Text))
            file.write(data);
    }

    Sink sink_;
    QMutex mutex_;
    std::deque<std::pair<QString, QByteArray>> queue_;
    qsizetype bytes_ = 0;
    quint64 dropped_ = 0;
    bool running_ = false;
    QThreadPool pool_;
};

} // namespace chatterino::irc
