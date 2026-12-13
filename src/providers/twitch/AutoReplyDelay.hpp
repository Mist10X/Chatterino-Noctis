// SPDX-License-Identifier: MIT
#pragma once

#include <QTimer>

#include <functional>
#include <memory>
#include <utility>

namespace chatterino::autoreply {

inline constexpr int MaxDelaySeconds = 300;

// Automatic replies use this queue only when a delay was configured.
class DelayQueue
{
public:
    void schedule(int seconds, std::function<void()> send)
    {
        if (seconds == 0)
        {
            send();
            return;
        }
        // Keep a burst of chat messages from accumulating unbounded work.
        if (this->timers_.children().size() >= 32)
            return;

        auto *timer = new QTimer(&this->timers_);
        timer->setSingleShot(true);
        timer->setTimerType(Qt::PreciseTimer);
        QObject::connect(timer, &QTimer::timeout, timer,
                         [timer, send = std::move(send)] {
                             timer->setParent(nullptr);
                             timer->deleteLater();
                             send();
                         });
        timer->start(seconds * 1000);
    }

    // A settings/account change or destruction must also cancel replies
    // awaiting the participant list, including callbacks outside this queue.
    std::weak_ptr<int> guard()
    {
        if (!this->lifetime_)
            this->lifetime_ = std::make_shared<int>(0);
        return this->lifetime_;
    }

    void cancel()
    {
        this->lifetime_.reset();
        const auto pending = this->timers_.children();
        for (auto *timer : pending)
            delete timer;
    }

private:
    QObject timers_;
    std::shared_ptr<int> lifetime_;
};

}  // namespace chatterino::autoreply
