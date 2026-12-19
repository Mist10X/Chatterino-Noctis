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
        this->pending_.clear();
        this->waiting_.clear();
    }

    void enqueue(QString channel)
    {
        if (std::ranges::find(this->pending_, channel) == this->pending_.end())
        {
            // A deliberate rejoin supersedes the old attempt.
            this->answered(channel);
            this->pending_.push_back(std::move(channel));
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
        return !this->waiting_.empty();
    }

    // Only the read connection may supply evidence. A channel-specific
    // denial cancels the retry, but is never a successful JOIN.
    void observeReply(const Communi::IrcMessage &message, const QString &nick);

    std::optional<Attempt> takeNext(TimePoint now)
    {
        const auto delay = this->nextDelay(now);
        if (!delay || delay->count() != 0)
        {
            return std::nullopt;
        }
        this->spent_[*this->identity_].push_back(now);
        if (!this->hasPending())
        {
            // Retry just once, without PART or another socket. Fresh joins
            // always go first and both attempts spend the same account budget.
            auto channel = std::move(this->waiting_.front().channel);
            this->waiting_.pop_front();
            return Attempt{std::move(channel), true};
        }
        auto channel = std::move(this->pending_.front());
        this->pending_.pop_front();
        this->waiting_.push_back({channel, now + this->cooldown_});
        return Attempt{std::move(channel)};
    }

    std::optional<std::chrono::milliseconds> nextDelay(TimePoint now)
    {
        if (!this->identity_ || this->capacity_ == 0 ||
            (!this->hasPending() && !this->hasUnanswered()))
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

    void answered(const QString &channel)
    {
        const auto it =
            std::ranges::find(this->waiting_, channel, &Waiting::channel);
        if (it != this->waiting_.end())
        {
            this->waiting_.erase(it);
        }
    }

    size_t capacity_;
    std::chrono::milliseconds cooldown_;
    std::optional<QString> identity_;
    std::map<QString, std::deque<TimePoint>> spent_;
    std::deque<QString> pending_;
    std::deque<Waiting> waiting_;
};

}  // namespace chatterino
