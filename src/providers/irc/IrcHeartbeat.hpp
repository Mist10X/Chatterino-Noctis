#pragma once

#include <chrono>

namespace chatterino::irc {

// Keep the regular five-second sampling, but allow a delayed pong to
// arrive before declaring a live TCP connection broken.
constexpr auto PingResponseTimeout = std::chrono::seconds(15);

// Prefer the verified HTTP sender for new chat messages after one
// unanswered heartbeat interval. Leave the IRC connection time to recover.
constexpr bool pingDelayed(bool waiting, bool received,
                           std::chrono::steady_clock::duration elapsed)
{
    return waiting && !received && elapsed >= std::chrono::seconds(5);
}

constexpr bool pingExpired(std::chrono::steady_clock::duration elapsed)
{
    return elapsed >= PingResponseTimeout;
}

}  // namespace chatterino::irc
