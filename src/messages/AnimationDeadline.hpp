// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

namespace chatterino {

// Collect the nearest deadline while drawing the actual images of a widget.
// Read on gifRepaintRequested, after all frames have advanced. Leave a due
// update pending until the next paint, even if Qt coalesces updates.
class AnimationDeadline
{
public:
    void reset()
    {
        this->ticks_ = 0;
    }

    void include(unsigned ticks)
    {
        if (this->ticks_ == 0 || ticks < this->ticks_)
        {
            this->ticks_ = ticks;
        }
    }

    bool advance()
    {
        if (this->ticks_ > 1)
        {
            --this->ticks_;
            return false;
        }
        return this->ticks_ == 1;
    }

private:
    unsigned ticks_ = 0;
};

}  // namespace chatterino
