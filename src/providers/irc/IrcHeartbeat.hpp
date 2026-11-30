#pragma once

#include <chrono>

namespace chatterino::irc {

// Keep the regular five-second sampling, but allow a delayed pong to
// arrive before declaring a live TCP connection broken.
constexpr auto PingResponseTimeout = std::chrono::seconds(15);

constexpr bool pingExpired(std::chrono::steady_clock::duration elapsed)
{
    return elapsed >= PingResponseTimeout;
}

}  // namespace chatterino::irc
