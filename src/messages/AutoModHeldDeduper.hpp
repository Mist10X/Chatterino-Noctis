// SPDX-License-Identifier: MIT
#pragma once

#include <QString>

#include <algorithm>
#include <chrono>
#include <deque>

namespace chatterino {

// IRC has no target message ID in its hold notice. Match only opposite
// sources, one for one, in a small window; different EventSub IDs are not
// duplicates just because several messages were held in quick succession.
class AutoModHeldDeduper
{
public:
    using Clock = std::chrono::steady_clock;

    bool shouldDisplay(const QString &eventId, Clock::time_point now = Clock::now())
    {
        using namespace std::chrono_literals;
        std::erase_if(this->pending_, [&](const auto &entry) {
            return now - entry.time > 3s;
        });
        std::erase_if(this->seen_, [&](const auto &entry) {
            return now - entry.time > 30s;
        });
        if (!eventId.isEmpty())
        {
            if (std::ranges::any_of(this->seen_, [&](const auto &entry) {
                    return entry.id == eventId;
                }))
                return false;
            if (this->seen_.size() == 64)
                this->seen_.pop_front();
            this->seen_.push_back({eventId, now});
        }
        const auto match = std::ranges::find_if(this->pending_, [&](const auto &entry) {
            return entry.id.isEmpty() != eventId.isEmpty();
        });
        if (match != this->pending_.end())
        {
            this->pending_.erase(match);
            return false;
        }
        if (this->pending_.size() == 64)
            this->pending_.pop_front();
        this->pending_.push_back({eventId, now});
        return true;
    }

private:
    struct Entry {
        QString id;
        Clock::time_point time;
    };
    std::deque<Entry> pending_;
    std::deque<Entry> seen_;
};

}  // namespace chatterino
