// SPDX-FileCopyrightText: 2017 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include <QString>

#include <memory>

QT_FORWARD_DECLARE_CLASS(QThreadPool)

namespace chatterino {

class Logging;
struct Message;
using MessagePtr = std::shared_ptr<const Message>;

class LoggingChannel
{
    LoggingChannel(QString channelName, QString platform, QThreadPool &pool);

public:
    ~LoggingChannel();

    LoggingChannel(const LoggingChannel &) = delete;
    LoggingChannel &operator=(const LoggingChannel &) = delete;

    LoggingChannel(LoggingChannel &&) = delete;
    LoggingChannel &operator=(LoggingChannel &&) = delete;

    void addMessage(const MessagePtr &message, const QString &streamID);

private:
    struct Writer;
    const QString channelName_;
    std::shared_ptr<Writer> writer_;

    friend class Logging;
};

}  // namespace chatterino
