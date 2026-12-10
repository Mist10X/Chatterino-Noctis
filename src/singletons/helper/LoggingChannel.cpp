// SPDX-FileCopyrightText: 2017 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "singletons/helper/LoggingChannel.hpp"

#include "Application.hpp"
#include "common/QLogging.hpp"
#include "messages/Message.hpp"
#include "messages/MessageThread.hpp"
#include "singletons/Paths.hpp"
#include "singletons/Settings.hpp"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QMutex>
#include <QMutexLocker>
#include <QThreadPool>

#include <utility>
#include <vector>

namespace {

const QByteArray ENDLINE("\n");

void appendLine(QFile &fileHandle, const QString &line)
{
    assert(fileHandle.isOpen());
    assert(fileHandle.isWritable());

    fileHandle.write(line.toUtf8());
}

QString generateOpeningString(
    const QDateTime &now = QDateTime::currentDateTime())
{
    QString ret("# Start logging at ");

    ret.append(now.toString("yyyy-MM-dd HH:mm:ss "));
    ret.append(now.timeZoneAbbreviation());
    ret.append(ENDLINE);

    return ret;
}

QString generateClosingString(
    const QDateTime &now = QDateTime::currentDateTime())
{
    QString ret("# Stop logging at ");

    ret.append(now.toString("yyyy-MM-dd HH:mm:ss "));
    ret.append(now.timeZoneAbbreviation());
    ret.append(ENDLINE);

    return ret;
}

QString generateDateString(const QDateTime &now)
{
    return now.toString("yyyy-MM-dd");
}

}  // namespace

namespace chatterino {

struct LoggingChannel::Writer : std::enable_shared_from_this<Writer> {
    struct Record {
        QString directory;
        QString date;
        QString streamId;
        QByteArray line;
    };

    Writer(QString channelName, QString platform, QThreadPool &pool)
        : pool(pool)
        , channelName(std::move(channelName))
    {
        if (this->channelName.startsWith("/whispers"))
            this->subDirectory = "Whispers";
        else if (this->channelName.startsWith("/mentions"))
            this->subDirectory = "Mentions";
        else if (this->channelName.startsWith("/live"))
            this->subDirectory = "Live";
        else if (this->channelName.startsWith("/automod"))
            this->subDirectory = "AutoMod";
        else
            this->subDirectory = QStringLiteral("Channels/") + this->channelName;
        this->subDirectory.prepend(platform[0].toUpper() + platform.mid(1).toLower() + u'/');
    }

    void submit(Record record)
    {
        const QMutexLocker lock(&this->mutex);
        this->pending.push_back(std::move(record));
        if (!this->scheduled)
        {
            this->scheduled = true;
            this->pool.start([self = this->shared_from_this()] { self->drain(); });
        }
    }

    void drain()
    {
        for (;;)
        {
            std::vector<Record> batch;
            {
                const QMutexLocker lock(&this->mutex);
                if (this->pending.empty())
                {
                    this->scheduled = false;
                    return;
                }
                batch.swap(this->pending);
            }
            for (const auto &record : batch)
            {
                this->write(record);
            }
            if (this->daily.isOpen())
                this->daily.flush();
            if (this->stream.isOpen())
                this->stream.flush();
        }
    }

    void write(const Record &record)
    {
        if (record.directory.isEmpty() || record.directory != this->directory)
        {
            if (this->daily.isOpen())
                appendLine(this->daily, generateClosingString());
            this->daily.close();
            this->stream.close();
            this->directory = record.directory;
            this->date.clear();
            this->streamId.clear();
        }
        if (record.directory.isEmpty())
            return;

        if (record.date != this->date || !this->daily.isOpen())
        {
            this->date = record.date;
            this->open(this->daily, record.date);
        }
        if (this->daily.isOpen())
            this->daily.write(record.line);

        if (!record.streamId.isEmpty())
        {
            if (record.streamId != this->streamId || !this->stream.isOpen())
            {
                this->streamId = record.streamId;
                this->open(this->stream, record.streamId);
            }
            if (this->stream.isOpen())
                this->stream.write(record.line);
        }
    }

    void open(QFile &file, const QString &suffix)
    {
        file.close();
        const auto dir = this->directory + u'/' + this->subDirectory;
        if (!QDir().mkpath(dir))
        {
            qCDebug(chatterinoHelper) << "Unable to create logging path";
            return;
        }
        file.setFileName(dir + u'/' + this->channelName + u'-' + suffix + QStringLiteral(".log"));
        if (!file.open(QIODevice::Append))
        {
            qCDebug(chatterinoHelper) << "Failed to open chat log" << file.errorString();
            return;
        }
        appendLine(file, generateOpeningString());
    }

    QThreadPool &pool;
    QMutex mutex;
    std::vector<Record> pending;
    bool scheduled = false;
    const QString channelName;
    QString subDirectory;
    QString directory;
    QString date;
    QString streamId;
    QFile daily;
    QFile stream;
};

LoggingChannel::LoggingChannel(QString channelName, QString platform,
                               QThreadPool &pool)
    : channelName_(std::move(channelName))
    , writer_(std::make_shared<Writer>(this->channelName_, std::move(platform), pool))
{
}

LoggingChannel::~LoggingChannel()
{
    this->writer_->submit({});
}

void LoggingChannel::addMessage(const MessagePtr &message,
                                const QString &streamID)
{
    QDateTime messageTimestamp;
    if (getSettings()->tryUseTwitchTimestamps &&
        !message->serverReceivedTime.isNull())
    {
        messageTimestamp = message->serverReceivedTime;
    }
    else
    {
        messageTimestamp = QDateTime::currentDateTime();
    }

    QString str;
    if (this->channelName_.startsWith("/mentions") ||
        this->channelName_.startsWith("/automod"))
    {
        str.append("#" + message->channelName + " ");
    }

    QString logTimestampFormat = getSettings()->logTimestampFormat;
    if (logTimestampFormat != "Disable")
    {
        str.append('[');
        str.append(messageTimestamp.toString(logTimestampFormat));
        str.append("] ");
    }

    QString messageText;
    if (message->loginName.isEmpty())
    {
        messageText = message->messageText;
    }
    else
    {
        if (message->localizedName.isEmpty())
        {
            messageText = message->loginName + ": " + message->messageText;
        }
        else
        {
            messageText = message->localizedName + " " + message->loginName +
                          ": " + message->messageText;
        }
    }

    if ((message->flags.has(MessageFlag::ReplyMessage) &&
         getSettings()->stripReplyMention) &&
        !getSettings()->hideReplyContext)
    {
        qsizetype colonIndex = messageText.indexOf(':');
        if (colonIndex != -1)
        {
            QString rootMessageChatter;
            if (message->replyParent)
            {
                rootMessageChatter = message->replyParent->loginName;
            }
            else if (message->replyThread)
            {
                rootMessageChatter = message->replyThread->root()->loginName;
            }
            if (!rootMessageChatter.isEmpty())
                messageText.insert(colonIndex + 1, " @" + rootMessageChatter);
        }
    }
    str.append(messageText);
    str.append(ENDLINE);

    this->writer_->submit({
        getApp()->getPaths().messageLogsIn(getSettings()->logPath.getValue()),
        generateDateString(messageTimestamp),
        getSettings()->separatelyStoreStreamLogs ? streamID : QString{},
        str.toUtf8(),
    });
}

}  // namespace chatterino
