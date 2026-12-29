// SPDX-FileCopyrightText: 2018 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include "util/ExponentialBackoff.hpp"

#include <IrcConnection>
#include <pajlada/signals/signal.hpp>
#include <QTimer>

#include <chrono>

namespace chatterino {

class IrcConnection : public Communi::IrcConnection
{
public:
    IrcConnection(QObject *parent = nullptr);
    ~IrcConnection() override;

    pajlada::Signals::Signal<bool> connectionLost;

    pajlada::Signals::NoArgSignal heartbeat;

    /// Schedules a reconnect; returns its delay, or 0 if one is already queued.
    std::chrono::milliseconds smartReconnect();
    [[nodiscard]] bool hasDelayedPing() const;
    void setReadLoginDeadline(bool enabled)
    {
        this->watchReadLogin_ = enabled;
    }
    bool readLoginTimedOut() const
    {
        return this->readLoginTimedOut_;
    }

    /// Name used in Logs/connection.log ("read", "write", ...).
    void setDiagnosticsLabel(const QString &label);
    /// Readable reason of the last failure ("" while none).
    QString lastError() const;
    /// Record a transport/recovery diagnostic (never chat content or tokens).
    void logEvent(const QString &text) const;

    virtual void open();
    virtual void close();

private:
    QString label_ = QStringLiteral("irc");
    QString lastError_;
    QTimer pingTimer_;
    QTimer reconnectTimer_;
    QTimer readLoginTimer_;
    bool watchReadLogin_ = false;
    bool readLoginTimedOut_ = false;
    std::atomic<bool> recentlyReceivedMessage_{true};
    std::chrono::steady_clock::time_point lastPing_;
    std::chrono::steady_clock::time_point pingSentAt_;
    std::chrono::steady_clock::time_point connectingAt_;
    std::chrono::steady_clock::time_point tcpConnectedAt_;

    ExponentialBackoff<5> reconnectBackoff_{std::chrono::milliseconds{1000}};

    std::atomic<bool> expectConnectionLoss_{false};

    std::atomic<bool> waitingForPong_{false};
};

}  // namespace chatterino
