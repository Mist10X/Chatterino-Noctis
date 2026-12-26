// SPDX-License-Identifier: MIT
#pragma once

#include "ForwardDecl.hpp"
#include "messages/Message.hpp"
#include "messages/MessageThread.hpp"

#include <QSet>
#include <algorithm>
#include <set>

namespace chatterino {

// One index per open popup, shared by the snapshot and the live subscription.
class ReplyThreadHistory
{
public:
    explicit ReplyThreadHistory(const MessageThread &thread)
        : root_(thread.root())
    {
    }

    std::vector<MessagePtr> initial(const MessageThread &thread,
                                    const std::vector<MessagePtr> &channel)
    {
        std::vector<MessagePtr> rows{root_};
        this->remember(root_);
        // Prefer current channel copies over stale references after enrichment.
        for (const auto &msg : channel)
            if (this->belongs(msg) && this->remember(msg))
                rows.push_back(msg);
        for (const auto &ref : thread.replies())
            if (auto msg = ref.lock(); msg && this->remember(msg))
                rows.push_back(msg);

        std::vector<MessagePtr> result;
        for (const auto &row : rows)
        {
            this->appendParents(row, result);
            result.push_back(row);
        }
        // Older replies may only survive via a child or the thread index.
        if (std::all_of(result.begin() + 1, result.end(), [](const auto &msg) {
                return msg->serverReceivedTime.isValid();
            }))
            std::stable_sort(result.begin() + 1, result.end(), [](const auto &a, const auto &b) {
                return a->serverReceivedTime < b->serverReceivedTime;
            });
        return result;
    }

    std::vector<MessagePtr> incoming(const MessagePtr &msg)
    {
        if (!this->belongs(msg) || !this->remember(msg))
            return {};
        std::vector<MessagePtr> result;
        this->appendParents(msg, result);
        result.push_back(msg);
        return result;
    }

private:
    bool belongs(const MessagePtr &msg) const
    {
        if (!msg)
            return false;
        const auto &thread = msg->replyThread;
        const auto &parent = msg->replyParent;
        return (thread && (thread->root() == root_ ||
                (!root_->id.isEmpty() && thread->rootId() == root_->id))) ||
               (parent && (parent == root_ ||
                (!parent->id.isEmpty() && ids_.contains(parent->id))));
    }

    bool remember(const MessagePtr &msg)
    {
        if (msg->id.isEmpty())
            return anonymous_.insert(msg).second;
        if (ids_.contains(msg->id))
            return false;
        ids_.insert(msg->id);
        return true;
    }

    void appendParents(const MessagePtr &msg, std::vector<MessagePtr> &out)
    {
        const auto start = out.size();
        for (auto parent = msg->replyParent; parent && this->remember(parent);
             parent = parent->replyParent)
            out.push_back(parent);
        std::reverse(out.begin() + start, out.end());
    }

    MessagePtr root_;
    QSet<QString> ids_;
    std::set<std::weak_ptr<const Message>, std::owner_less<>> anonymous_;
};

}  // namespace chatterino
