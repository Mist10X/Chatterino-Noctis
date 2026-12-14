// SPDX-License-Identifier: MIT
#pragma once

#include "providers/twitch/ChatDeliveryEvidence.hpp"

#include <QSet>
#include <QStringList>

#include <atomic>
#include <functional>
#include <memory>
#include <utility>

namespace chatterino {

enum class ChatSendTransport { Local, Irc, Helix, Backup, Bot, Automatic };

// Lives on the channel's GUI thread. Stores no outgoing body. The input may
// supply a one-shot recovery action, never invoked on an ambiguous result.
class ChatSendTracker
{
public:
    using Clock = ChatDeliveryEvidence::Clock;
    using Time = Clock::time_point;
    using Action = std::function<void()>;
    using Transport = ChatSendTransport;
    struct Input {
        Time at;
        Action restore;
        bool attempted = false;
    };
    struct Timing {
        quint64 ticket;
        Transport transport;
        Time input;
        Time dispatched;
        std::optional<Time> confirmed, received, processed, painted;
        bool filtered = false;
    };
    using Trace = void (*)(const Timing &, const char *);
    explicit ChatSendTracker(Trace trace = nullptr)
        : trace_(trace)
    {
    }

    Input *input = nullptr;  // Scoped to the synchronous dispatch signal.
    void localFailure(Time at, Time now)
    {
        if (this->trace_)
            this->trace_({++next_, Transport::Local, at, now, {}, {}, {}, {}},
                         "local_reject");
    }

    quint64 begin(const QString &sender, Transport transport, const QString &nonce,
                  Time now)
    {
        this->prune(now);
        this->evidence_.watch(sender, now);
        this->senders_.insert(sender);
        auto &attempt = this->sends_.emplace_back();
        attempt.sender = sender;
        attempt.nonce = nonce;
        attempt.timing = {++next_, transport, now, now, {}, {}, {}, {}};
        if (this->input && !this->input->attempted && transport != Transport::Automatic)
        {
            this->input->attempted = true;
            attempt.timing.input = this->input->at;
            attempt.restore = std::move(this->input->restore);
        }
        if (this->sends_.size() > 256)
            this->sends_.pop_front();
        this->record(attempt, "dispatch");
        return attempt.timing.ticket;
    }

    void observe(const QString &sender, const QString &id, const QString &nonce,
                 Time now)
    {
        if (id.isEmpty() || !this->senders_.contains(sender))
            return;
        this->evidence_.observe(sender, id, now);
        auto *echo = this->evidence_.lookup(sender, id);
        if (!echo)
            return;
        auto *candidate = this->byNonce(nonce);
        auto *acknowledged = this->byId(sender, id);
        if (candidate && candidate->sender == sender)
        {
            // USERSTATE without a nonce may have been provisionally bound
            // to a different write. Match the exact live nonce first.
            if (acknowledged && acknowledged != candidate)
            {
                std::swap(acknowledged->id, candidate->id);
                std::swap(acknowledged->timing.confirmed, candidate->timing.confirmed);
                // An accepted-but-unseen warning belongs to Twitch's ID,
                // whereas an unconfirmed batch belongs to the socket nonce.
                std::swap(acknowledged->resolveById, candidate->resolveById);
                this->record(*acknowledged, "reassigned");
            }
            candidate->id = id;
        }
        else
            candidate = acknowledged;
        if (candidate)
            this->receive(*candidate, *echo);
    }

    // Return true only if this exact acknowledgement still needs a timer.
    bool confirm(const QString &sender, const QString &id, const QString &nonce,
                 quint64 ticket, Time now)
    {
        if (id.isEmpty())
            return false;
        this->prune(now);
        auto *attempt = ticket ? this->byTicket(ticket) : this->byNonce(nonce);
        if (!attempt)
            attempt = this->byId(sender, id);
        if (!attempt || attempt->sender != sender ||
            (attempt->timing.received && attempt->id != id) ||
            attempt->timing.confirmed)
            return false;
        attempt->id = id;
        attempt->timing.confirmed = now;
        this->record(*attempt, "ack");
        if (auto *echo = this->evidence_.lookup(sender, id))
            this->receive(*attempt, *echo);
        return !attempt->timing.received && !attempt->resolve && !attempt->resolveById;
    }

    bool awaiting(const QString &sender, const QString &id, Time now)
    {
        this->prune(now);
        const auto *attempt = this->byId(sender, id);
        return attempt && attempt->timing.confirmed && !attempt->timing.received &&
               !attempt->resolve && !attempt->resolveById;
    }

    void warned(const QString &sender, const QString &id, Action resolve)
    {
        if (auto *attempt = this->byId(sender, id))
        {
            attempt->resolveById = std::move(resolve);
            this->record(*attempt, "awaiting_echo");
        }
    }

    void unknown(const QStringList &nonces, Action resolve)
    {
        // One warning per channel. A batch warning is only retired once
        // every write in that batch has been seen on the read connection.
        auto count = std::make_shared<qsizetype>(nonces.size());
        for (const auto &nonce : nonces)
        {
            auto *attempt = this->byNonce(nonce);
            if (!attempt || attempt->resolve || attempt->timing.received)
                continue;
            attempt->resolve = [count, resolve] {
                if (--*count == 0 && resolve)
                    resolve();
            };
            this->record(*attempt, "unconfirmed");
        }
    }

    void fail(quint64 ticket, bool rejected)
    {
        this->finishFailed(this->byTicket(ticket), rejected, rejected);
    }

    void reject(const QString &nonce, bool unique)
    {
        this->finishFailed(this->byNonce(nonce), true, unique);
    }

    void processed(const QString &sender, const QString &id, bool shown, Time now)
    {
        if (!this->trace_ || !this->senders_.contains(sender))
            return;
        auto *echo = this->evidence_.lookup(sender, id);
        if (!echo || echo->processed)
            return;
        echo->processed = now;
        echo->filtered = !shown;
        if (auto *attempt = this->byId(sender, id))
            this->receive(*attempt, *echo);
    }

    void painted(const QString &sender, const QString &id, Time now)
    {
        if (!this->trace_ || !this->senders_.contains(sender))
            return;
        auto *echo = this->evidence_.lookup(sender, id);
        if (!echo || echo->painted || echo->filtered)
            return;
        echo->painted = now;
        if (auto *attempt = this->byId(sender, id))
            this->receive(*attempt, *echo);
    }

    bool prune(Time now)
    {
        const auto size = this->sends_.size();
        while (!this->sends_.empty() &&
               now - this->sends_.front().timing.dispatched >= ChatDeliveryEvidence::RETENTION)
            this->sends_.pop_front();
        if (size != this->sends_.size() || this->senders_.size() > 256)
        {
            this->senders_.clear();
            for (const auto &attempt : this->sends_)
                this->senders_.insert(attempt.sender);
        }
        return this->sends_.empty();
    }

private:
    struct Attempt {
        Timing timing{};
        QString sender, nonce, id;
        Action restore, resolve, resolveById;
    };

    void receive(Attempt &attempt, const ChatDeliveryEvidence::Echo &echo)
    {
        auto &timing = attempt.timing;
        if (!timing.received)
        {
            attempt.restore = {};
            timing.received = echo.at;
            this->record(attempt, "echo");
        }
        if (echo.processed && !timing.processed)
        {
            timing.processed = echo.processed;
            timing.filtered = echo.filtered;
            this->record(attempt, echo.filtered ? "filtered" : "appended");
        }
        if (echo.painted && !timing.painted)
        {
            timing.painted = echo.painted;
            this->record(attempt, "paint");
        }
        auto byId = std::exchange(attempt.resolveById, {});
        auto byNonce = std::exchange(attempt.resolve, {});
        if (byId)
            byId();
        if (byNonce)
            byNonce();
    }

    void finishFailed(Attempt *attempt, bool rejected, bool restore)
    {
        if (!attempt || attempt->timing.received || attempt->timing.confirmed)
            return;
        this->record(*attempt, rejected ? "rejected" : "unknown");
        auto action = std::exchange(attempt->restore, {});
        if (restore && action)
            action();
    }

    Attempt *byNonce(const QString &nonce)
    {
        if (!nonce.isEmpty())
            for (auto &s : this->sends_)
                if (s.nonce == nonce)
                    return &s;
        return nullptr;
    }
    Attempt *byTicket(quint64 ticket)
    {
        for (auto &s : this->sends_)
            if (s.timing.ticket == ticket)
                return &s;
        return nullptr;
    }
    Attempt *byId(const QString &sender, const QString &id)
    {
        if (!id.isEmpty())
            for (auto &s : this->sends_)
                if (s.id == id && s.sender == sender)
                    return &s;
        return nullptr;
    }
    void record(const Attempt &attempt, const char *event)
    {
        if (this->trace_)
            this->trace_(attempt.timing, event);
    }

    inline static std::atomic<quint64> next_{0};
    Trace trace_;
    ChatDeliveryEvidence evidence_;
    std::deque<Attempt> sends_;
    QSet<QString> senders_;
};
}  // namespace chatterino
