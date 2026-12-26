// SPDX-License-Identifier: MIT
#pragma once

#include <algorithm>
#include <QtGlobal>

namespace chatterino {

// Keep the original burst size and sustained operation rate. Background
// batches wait for a full refill. A selected row can use the next slot.
class JournalReadBudget
{
public:
    static constexpr int CAPACITY = 3;

    int delay(qint64 now, int interval, bool selected) const
    {
        const auto credit = selected ? (CAPACITY - 1) * interval : 0;
        return int(std::max<qint64>(0, fullAt_ - now - credit));
    }

    int available(qint64 now, int interval) const
    {
        const auto debt = delay(now, interval, false);
        return std::max(0, CAPACITY - (debt + interval - 1) / interval);
    }

    void consume(qint64 now, int interval, int count)
    {
        Q_ASSERT(count > 0 && count <= available(now, interval));
        fullAt_ = std::max(now, fullAt_) + count * interval;
    }

private:
    qint64 fullAt_ = 0;
};

}  // namespace chatterino
