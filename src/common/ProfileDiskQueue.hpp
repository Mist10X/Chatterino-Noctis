// SPDX-License-Identifier: MIT

#pragma once

#include <QThreadPool>

#include <utility>

namespace chatterino {

// Single producer (UI), serial disk operations. Workers never wait for the UI.
class ProfileDiskQueue
{
public:
    ProfileDiskQueue()
    {
        this->pool_.setMaxThreadCount(1);
    }

    void enqueue(auto job)
    {
        this->pool_.start(std::move(job));
    }

    // Only complete snapshots are replaceable. Catalog deltas must all run.
    void replacePending(auto snapshot)
    {
        this->pool_.clear();
        this->enqueue(std::move(snapshot));
    }

    void flush()
    {
        this->pool_.waitForDone();
    }

    static ProfileDiskQueue &layouts()
    {
        static ProfileDiskQueue queue;
        return queue;
    }

    static ProfileDiskQueue &badges()
    {
        static ProfileDiskQueue queue;
        return queue;
    }

private:
    QThreadPool pool_;
};

}  // namespace chatterino
