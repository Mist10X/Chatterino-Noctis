#pragma once

#include "common/websockets/WebSocketPool.hpp"

#include <array>
#include <chrono>
#include <functional>
#include <optional>
#include <utility>

namespace chatterino {

// Each provider can opt into relay routing. The ordinary route carries no
// relay headers, and established sockets never switch because another fails.
struct LiveUpdateRelayDestination {
    WebSocketOptions options;
    quint64 generation;
};

using LiveUpdateRelayFactory =
    std::function<std::optional<LiveUpdateRelayDestination>(int)>;

class LiveUpdateRelayRouting
{
public:
    using Clock = std::chrono::steady_clock;

    struct Choice {
        WebSocketOptions options;
        int route = -1;  // -1 is the ordinary provider connection
        std::optional<quint64> generation;
    };

    explicit LiveUpdateRelayRouting(LiveUpdateRelayFactory factory = {})
        : factory_(std::move(factory))
    {
    }

    bool enabled() const
    {
        return bool(this->factory_);
    }

    Choice choose(const QUrl &direct, Clock::time_point now = Clock::now())
    {
        Choice fallback{{.url = direct, .headers = {}}, -1, std::nullopt};
        if (!this->factory_)
        {
            return fallback;
        }
        auto primary = this->factory_(0);
        const auto generation = primary
                                    ? std::optional(primary->generation)
                                    : std::nullopt;
        if (generation != this->generation_)
        {
            this->generation_ = generation;
            this->retryAt_ = {};
        }
        fallback.generation = generation;
        if (!primary || this->directRetryAt_ <= now)
        {
            return fallback;
        }
        if (this->retryAt_[0] <= now)
        {
            return {std::move(primary->options), 0, generation};
        }
        if (this->retryAt_[1] <= now)
        {
            auto backup = this->factory_(1);
            if (backup && backup->generation == generation)
            {
                return {std::move(backup->options), 1, generation};
            }
        }
        return fallback;
    }

    void failed(int route, std::optional<quint64> generation,
                Clock::time_point now = Clock::now())
    {
        if (route == -1)
        {
            this->directRetryAt_ = now + std::chrono::seconds(30);
        }
        else if (route >= 0 && route < int(this->retryAt_.size()) &&
                 generation == this->generation_)
        {
            this->retryAt_[size_t(route)] = now + std::chrono::seconds(30);
        }
    }

private:
    LiveUpdateRelayFactory factory_;
    Clock::time_point directRetryAt_{};
    std::array<Clock::time_point, 2> retryAt_{};
    std::optional<quint64> generation_;
};

}  // namespace chatterino
