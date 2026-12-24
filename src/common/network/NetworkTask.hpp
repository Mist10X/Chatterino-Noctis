// SPDX-FileCopyrightText: 2024 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include <QObject>
#include <QElapsedTimer>
#include <QTimer>

#include <memory>

class QNetworkReply;

namespace chatterino {

class NetworkData;

}

namespace chatterino::network::detail {

class NetworkTask : public QObject
{
    Q_OBJECT

public:
    NetworkTask(std::shared_ptr<NetworkData> &&data);
    ~NetworkTask() override;

    NetworkTask(const NetworkTask &) = delete;
    NetworkTask(NetworkTask &&) = delete;
    NetworkTask &operator=(const NetworkTask &) = delete;
    NetworkTask &operator=(NetworkTask &&) = delete;

public Q_SLOTS:
    void run();

private:
    QNetworkReply *createReply();
    QNetworkReply *createPublicRelayReply();
    void attachReply();

    void logReply();
    void writeToCache(const QByteArray &bytes) const;

    std::shared_ptr<NetworkData> data_;
    QNetworkReply *reply_{};
    QTimer *timer_{};
    bool completed_ = false;
    int publicRelayRoute_ = 0;
    quint64 publicRelayGeneration_ = 0;
    bool publicRelayActive_ = false;
    bool publicDirectAttempt_ = false;
    bool publicDirectTried_ = false;
    bool startupReadScheduled_ = false;
    bool publicDirectProbeTimeout_ = false;
    quint64 publicDirectGeneration_ = 0;
    QString publicDirectKey_;
    bool publicContentActive_ = false;
    QElapsedTimer publicRelayWait_;
    qint64 publicRelayWaitRemaining_ = 0;

private Q_SLOTS:
    void timeout();
    void finished();
};

}  // namespace chatterino::network::detail
