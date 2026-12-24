#pragma once

#include <QRegularExpression>
#include <QScopedValueRollback>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <chrono>
#include <deque>
#include <functional>
#include <optional>
#include <utility>

namespace chatterino {
class TwitchChannel;
}

namespace chatterino::repeatcommand {

enum class InputResult { Unmatched, Handled, InvalidCount, Unavailable, Busy };

// Only Unmatched may continue through the ordinary chat send path.
InputResult dispatchInput(TwitchChannel &channel, const QString &text,
                          const std::function<bool()> &stillOpen);

inline constexpr int MaxMessages = 20;
// Faster spacing for confirmed privileged senders is still subject to the
// shared account rolling-window budget. Leave a small scheduling margin.
inline constexpr int PrivilegedSendSpacingMs = 30;
inline constexpr int IntervalMs = PrivilegedSendSpacingMs + 5;
inline constexpr int CommandSpacingMs = 12;
inline constexpr int CommandIntervalMs = CommandSpacingMs + 3;

// Only the synchronous, authorized command send gets the short interval.
// Independent tabs, queued events and ordinary messages keep their pacing.
inline thread_local const TwitchChannel *sendingCommand = nullptr;

inline int privilegedSpacing(const TwitchChannel *channel)
{
    return channel && channel == sendingCommand ? CommandSpacingMs
                                               : PrivilegedSendSpacingMs;
}

struct Invocation;
} // namespace chatterino::repeatcommand
