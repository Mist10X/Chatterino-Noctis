// SPDX-License-Identifier: MIT
#pragma once

#include <IrcMessage>
#include <QString>

#include <algorithm>
#include <chrono>
#include <deque>
#include <map>
#include <optional>

namespace chatterino {

// Twitch's authenticated JOIN limit belongs to the account, not the socket.
// Keep spent capacity across a reconnect or a quick switch back, but never
// retain pending JOINs from a retired login/connection.
class TwitchReadJoinLimiter
{
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;

    struct Attempt {
        QString channel;
        bool retry = false;

        bool operator==(const Attempt &) const = default;
    };

    TwitchReadJoinLimiter(size_t capacity, std::chrono::milliseconds cooldown)
        : capacity_(capacity)
        , cooldown_(cooldown)
    {
    }

    struct JoinStats {
        int queued = 0;
        int sent = 0;
        int denied = 0;
        int refused = 0;
    };

    const JoinStats &stats() const { return this->stats_; }
    void noteSend(bool accepted)
    {
        if (accepted) ++this->stats_.sent;
        else ++this->stats_.refused;
    }

    // Re-evaluate the selection only when another burst can actually run.
    // Previously known inaccessible rooms are checked after readable ones.
    template <class Priority>
    void prioritize(Priority priority)
    {
        std::stable_sort(this->pending_.begin(), this->pending_.end(),
                         [&](const auto &a, const auto &b) {
            return priority(a) < priority(b);
        });
    }

    void bind(QString identity)
    {
        this->clearPending();
        this->identity_ = std::move(identity);
    }

    bool belongsTo(const QString &identity) const
    {
        return this->identity_ && *this->identity_ == identity;
    }

    void clearPending()
    {
        this->stats_ = {};
        this->pending_.clear();
        this->waiting_.clear();
        this->finalChecks_.clear();
    }

    void enqueue(QString channel)
    {
        if (std::ranges::find(this->pending_, channel) == this->pending_.end())
        {
            // A deliberate rejoin supersedes the old attempt.
            this->answered(channel);
            this->pending_.push_back(std::move(channel));
            ++this->stats_.queued;
        }
    }

    void remove(const QString &channel)
    {
        std::erase(this->pending_, channel);
        this->answered(channel);
    }

    bool hasPending() const
    {
        return !this->pending_.empty();
    }

    bool hasUnanswered() const
    {
        return !this->waiting_.empty() || !this->finalChecks_.empty();
    }

    // A retry is still awaiting a reply. Track its deadline independently
    // of the account budget, without scheduling any further JOIN.
    std::optional<QString> takeUnconfirmed(TimePoint now)
    {
        if (this->finalChecks_.empty() || this->finalChecks_.front().retryAt > now)
            return std::nullopt;
        auto channel = this->finalChecks_.front().channel;
        this->finalChecks_.pop_front();
        return channel;
    }

    std::optional<std::chrono::milliseconds> nextWake(TimePoint now)
    {
        auto delay = this->nextDelay(now);
        if (this->finalChecks_.empty())
            return delay;
        const auto finalDelay = std::chrono::ceil<std::chrono::milliseconds>(
            std::max(now, this->finalChecks_.front().retryAt) - now);
        return delay ? std::min(*delay, finalDelay) : finalDelay;
    }

    // Only the read connection may supply evidence. A channel-specific
    // denial cancels the retry, but is never a successful JOIN.
    // Return a room only for an unambiguous refusal of a pending JOIN.
    QString observeReply(const Communi::IrcMessage &message, const QString &nick,
                         QString *confirmed = nullptr);

    std::optional<Attempt> takeNext(TimePoint now)
    {
        return this->takeNext(now, [](const Attempt &) { return true; });
    }

    template <typename Eligible>
    std::optional<Attempt> takeNext(TimePoint now, Eligible eligible)
    {
        // Only pre-dispatch cancellations are free. A failed socket write
        // can be ambiguous and must continue to consume the shared budget.
        while (true)
        {
            const auto delay = this->nextDelay(now);
            if (!delay || delay->count() != 0) return std::nullopt;
            const bool retry = this->pending_.empty();
            Attempt next{retry ? this->waiting_.front().channel : this->pending_.front(), retry};
            if (retry) this->waiting_.pop_front();
            else this->pending_.pop_front();
            if (!eligible(next)) continue;
            this->spent_[*this->identity_].push_back(now);
            if (!retry)
                this->waiting_.push_back({next.channel, now + this->cooldown_});
            else
                this->finalChecks_.push_back({next.channel, now + this->cooldown_});
            return next;
        }
    }

    std::optional<std::chrono::milliseconds> nextDelay(TimePoint now)
    {
        if (!this->identity_ || this->capacity_ == 0 ||
            (!this->hasPending() && this->waiting_.empty()))
        {
            return std::nullopt;
        }
        // Also retire expired windows of previously used accounts.
        for (auto it = this->spent_.begin(); it != this->spent_.end();)
        {
            auto &times = it->second;
            while (!times.empty() && times.front() + this->cooldown_ <= now)
            {
                times.pop_front();
            }
            if (times.empty())
            {
                it = this->spent_.erase(it);
            }
            else
            {
                ++it;
            }
        }
        auto ready = now;
        if (!this->hasPending())
        {
            ready = std::max(ready, this->waiting_.front().retryAt);
        }
        const auto it = this->spent_.find(*this->identity_);
        if (it != this->spent_.end() && it->second.size() >= this->capacity_)
        {
            ready = std::max(ready, it->second.front() + this->cooldown_);
        }
        return std::chrono::ceil<std::chrono::milliseconds>(ready - now);
    }

private:
    struct Waiting {
        QString channel;
        TimePoint retryAt;
    };

    bool answered(const QString &channel)
    {
        const auto it =
            std::ranges::find(this->waiting_, channel, &Waiting::channel);
        if (it != this->waiting_.end())
        {
            this->waiting_.erase(it);
            return true;
        }
        const auto final = std::ranges::find(this->finalChecks_, channel, &Waiting::channel);
        if (final != this->finalChecks_.end())
        {
            this->finalChecks_.erase(final);
            return true;
        }
        return false;
    }

    JoinStats stats_;

    size_t capacity_;
    std::chrono::milliseconds cooldown_;
    std::optional<QString> identity_;
    std::map<QString, std::deque<TimePoint>> spent_;
    std::deque<QString> pending_;
    std::deque<Waiting> waiting_;
    std::deque<Waiting> finalChecks_;
};

}  // namespace chatterino
