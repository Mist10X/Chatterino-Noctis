// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include <QRegion>

#include <algorithm>
#include <utility>
#include <vector>

namespace chatterino {

// One tick means "repaint on every GIFTimer pulse", including continuous
// effects such as spin or bounce that do not use the image frame clock.
struct PaintedAnimation {
    QRegion region;
    unsigned ticks = 1;
};

// One schedule per *view*: a message can be shown at different offsets in
// several widgets, with different parts of its contents exposed in each.
class AnimationRegions
{
public:
    void beginPaint(const QRegion &damage, const QRect &bounds)
    {
        this->damage_ = bounds.contains(damage.boundingRect())
                            ? damage
                            : damage.intersected(bounds);
        if ((this->damage_.rectCount() == 1 &&
             this->damage_.boundingRect() == bounds) ||
            (this->groups_.size() == 1 &&
             this->groups_.front().region == this->damage_))
        {
            this->groups_.clear();
            return;
        }

        // Only replace the area Qt actually repainted. Other rows and even
        // the untouched part of the same emote keep their own deadlines.
        for (auto &group : this->groups_)
        {
            group.region = group.region.intersected(bounds).subtracted(damage);
        }
        std::erase_if(this->groups_, [](const PaintedAnimation &group) {
            return group.region.isEmpty();
        });
    }

    void add(PaintedAnimation animation)
    {
        if (animation.region.isEmpty())
        {
            return;
        }
        // The usual full repaint already contains each visible emote.
        if (this->damage_.rectCount() != 1 ||
            !this->damage_.boundingRect().contains(
                animation.region.boundingRect()))
        {
            animation.region &= this->damage_;
            if (animation.region.isEmpty())
            {
                return;
            }
        }

        for (auto &group : this->groups_)
        {
            if (group.ticks == animation.ticks)
            {
                group.region += animation.region;
                return;
            }
        }
        this->groups_.push_back(std::move(animation));
    }

    QRegion advance()
    {
        QRegion due;
        for (auto &group : this->groups_)
        {
            // Keep requesting due pixels until Qt delivers their paint. It
            // may coalesce multiple updates or defer them while minimized.
            if (group.ticks > 1)
            {
                --group.ticks;
            }
            else
            {
                due += group.region;
            }
        }
        return due;
    }

private:
    QRegion damage_;
    std::vector<PaintedAnimation> groups_;
};

}  // namespace chatterino
