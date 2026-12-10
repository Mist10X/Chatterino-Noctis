// SPDX-FileCopyrightText: 2018 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include "util/QStringHash.hpp"
#include "util/ThreadGuard.hpp"

#include <QString>
#include <QtContainerFwd>

#include <map>
#include <memory>
#include <unordered_set>

QT_FORWARD_DECLARE_CLASS(QThreadPool)

namespace chatterino {

class Settings;
struct Message;
using MessagePtr = std::shared_ptr<const Message>;
class LoggingChannel;

class ILogging
{
public:
    virtual ~ILogging() = default;

    virtual void addMessage(const QString &channelName, MessagePtr message,
                            const QString &platformName,
                            const QString &streamID) = 0;

    virtual void closeChannel(const QString &channelName,
                              const QString &platformName) = 0;
};

class Logging : public ILogging
{
public:
    explicit Logging(Settings &settings);
    ~Logging() override;

    void addMessage(const QString &channelName, MessagePtr message,
                    const QString &platformName,
                    const QString &streamID) override;

    void closeChannel(const QString &channelName,
                      const QString &platformName) override;

private:
    std::unique_ptr<QThreadPool> writer_;
    using PlatformName = QString;
    using ChannelName = QString;
    std::map<PlatformName,
             std::map<ChannelName, std::unique_ptr<LoggingChannel>>>
        loggingChannels_;

    std::unordered_set<ChannelName> onlyLogListedChannels;
    ThreadGuard threadGuard;
};

}  // namespace chatterino
