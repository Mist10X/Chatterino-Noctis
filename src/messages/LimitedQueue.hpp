// SPDX-FileCopyrightText: 2017 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include <boost/circular_buffer.hpp>

#include <algorithm>
#include <cassert>
#include <mutex>
#include <limits>
#include <optional>
#include <shared_mutex>
#include <utility>
#include <vector>

namespace chatterino {

// An optional stored row can keep lightweight search keys beside T. It must
// be constructible from T and readable as a const T &. Moving a row moves
// its keys too, including on replacement, wraparound and capacity changes.
template <typename T, typename Row = T>
class LimitedQueue
{
public:
    LimitedQueue(size_t limit = 1000)
        : limit_(limit == 0 ? std::numeric_limits<size_t>::max() : limit)
        , buffer_(std::min<size_t>(1000, this->limit_))
    {
    }

private:
    /// Property Accessors
    /**
     * @brief Return the amount of space left in the buffer
     *
     * This does not lock
     */
    [[nodiscard]] size_t space() const
    {
        return this->limit_ - this->buffer_.size();
    }

public:
    /**
     * @brief Return the limit of the queue
     */
    [[nodiscard]] size_t limit() const
    {
        std::shared_lock lock(this->mutex_);
        return this->limit_;
    }

    /**
     * @brief Return true if the buffer is empty
     */
    [[nodiscard]] bool empty() const
    {
        std::shared_lock lock(this->mutex_);

        return this->buffer_.empty();
    }

    /// Number of items in this container
    [[nodiscard]] size_t size() const
    {
        std::shared_lock lock(this->mutex_);

        return this->buffer_.size();
    }

    /// Value Accessors
    // Copies of values are returned so that references aren't invalidated

    /**
     * @brief Get the item at the given index safely
     *
     * @param[in] index the index of the item to fetch
     * @return the item at the index if it's populated, or none if it's not
     */
    [[nodiscard]] std::optional<T> get(size_t index) const
    {
        std::shared_lock lock(this->mutex_);

        if (index >= this->buffer_.size())
        {
            return std::nullopt;
        }

        return this->buffer_[index];
    }

    /**
     * @brief Get the first item from the queue
     *
     * @return the item at the front of the queue if it's populated, or none the queue is empty
     */
    [[nodiscard]] std::optional<T> first() const
    {
        std::shared_lock lock(this->mutex_);

        if (this->buffer_.empty())
        {
            return std::nullopt;
        }

        return this->buffer_.front();
    }

    /**
     * @brief Get the last item from the queue
     *
     * @return the item at the back of the queue if it's populated, or none the queue is empty
     */
    [[nodiscard]] std::optional<T> last() const
    {
        std::shared_lock lock(this->mutex_);

        if (this->buffer_.empty())
        {
            return std::nullopt;
        }

        return this->buffer_.back();
    }

    // Zero means grow on demand. Shrinking retains the newest entries.
    void setLimit(size_t limit)
    {
        std::unique_lock lock(this->mutex_);
        this->limit_ = limit == 0 ? std::numeric_limits<size_t>::max() : limit;
        this->buffer_.rset_capacity(std::min(
            this->limit_, std::max(size_t(1000), this->buffer_.size())));
    }

    /// Modifiers

    // Clear the buffer
    void clear()
    {
        std::unique_lock lock(this->mutex_);

        this->buffer_.clear();
    }

    /**
     * @brief Push an item to the end of the queue
     *
     * @param item the item to push
     * @param[out] deleted the item that was deleted
     * @return true if an element was deleted to make room
     */
    bool pushBack(const T &item, T &deleted)
    {
        std::unique_lock lock(this->mutex_);

        this->reserveFor(1);
        bool full = this->buffer_.full();
        if (full)
        {
            deleted = this->buffer_.front();
        }
        this->buffer_.push_back(item);
        return full;
    }

    /**
     * @brief Push an item to the end of the queue
     *
     * @param item the item to push
     * @return true if an element was deleted to make room
     */
    bool pushBack(const T &item)
    {
        std::unique_lock lock(this->mutex_);

        this->reserveFor(1);
        bool full = this->buffer_.full();
        this->buffer_.push_back(item);
        return full;
    }

    // A live append after the caller's snapshot must stay after its history.
    bool pushBackIfLast(const T &expectedLast, const std::vector<T> &items)
    {
        std::unique_lock lock(this->mutex_);
        if (this->buffer_.empty() || this->buffer_.back() != expectedLast)
        {
            return false;
        }
        this->reserveFor(items.size());
        for (const auto &item : items)
        {
            this->buffer_.push_back(item);
        }
        return true;
    }

    // Commit a merge planned without the queue lock only while its input
    // still matches. A concurrent live append stays untouched on failure.
    bool replaceIfUnchanged(const std::vector<T> &expected,
                            const std::vector<T> &replacement)
    {
        std::unique_lock lock(this->mutex_);
        if (this->buffer_.size() != expected.size() ||
            !std::equal(expected.begin(), expected.end(), this->buffer_.begin()))
        {
            return false;
        }
        if (replacement.size() > expected.size())
        {
            this->reserveFor(replacement.size() - expected.size());
        }
        const auto keep = std::min(replacement.size(), this->limit_);
        this->buffer_.clear();
        this->buffer_.insert(this->buffer_.end(), replacement.end() - keep,
                             replacement.end());
        return true;
    }

    // Plan ordered insertions against one stable sequence. The callback
    // sees const rows under the lock and must not emit signals or re-enter
    // the queue. Returning false leaves the queue untouched.
    using Insertions = std::vector<std::pair<size_t, T>>;
    bool insertBatch(auto &&plan)
    {
        std::unique_lock lock(this->mutex_);
        Insertions added;
        if (!plan(std::as_const(this->buffer_), added))
        {
            return false;
        }
        if (added.empty())
        {
            return true;
        }

        const auto n = this->buffer_.size();
        if (added.front().first == n)
        {
            this->reserveFor(added.size());
            for (const auto &item : added)
            {
                this->buffer_.push_back(item.second);
            }
            return true;
        }

        // Move retained entries once, without rehashing or copying the
        // pointed-to objects. A bounded ring keeps the newest rows.
        boost::circular_buffer<Row> merged(this->capacityFor(added.size()));
        size_t old = 0;
        for (auto &[position, item] : added)
        {
            assert(old <= position && position <= n);
            while (old < position)
            {
                merged.push_back(std::move(this->buffer_[old++]));
            }
            merged.push_back(std::move(item));
        }
        while (old < n)
        {
            merged.push_back(std::move(this->buffer_[old++]));
        }
        this->buffer_.swap(merged);
        return true;
    }

    void pushFrontWhile(auto &&next)
    {
        std::unique_lock lock(this->mutex_);

        while (this->buffer_.size() < this->limit_)
        {
            auto item = next();
            if (!item)
            {
                break;
            }
            this->reserveFor(1);
            this->buffer_.push_front(std::move(item));
        }
    }

    /**
     * @brief Push items into beginning of queue
     *
     * Items are inserted in reverse order.
     * Items will only be inserted if they fit,
     * meaning no elements can be deleted from using this function.
     *
     * @param items the vector of items to push
     * @return vector of elements that were pushed
     */
    std::vector<T> pushFront(const std::vector<T> &items)
    {
        std::unique_lock lock(this->mutex_);

        this->reserveFor(items.size());
        size_t numToPush = std::min(items.size(), this->space());
        std::vector<T> pushed;
        pushed.reserve(numToPush);

        size_t f = items.size() - numToPush;
        size_t b = items.size() - 1;
        for (; f < items.size(); ++f, --b)
        {
            this->buffer_.push_front(items[b]);
            pushed.push_back(items[f]);
        }

        return pushed;
    }

    /**
     * @brief Replace the needle with the given item
     *
     * @param[in] needle the item to search for
     * @param[in] replacement the item to replace needle with
     * @tparam Equality function object to use for comparison
     * @return the index of the replaced item, or -1 if no replacement took place
     */
    template <typename Equals = std::equal_to<T>>
    int replaceItem(const T &needle, const T &replacement)
    {
        std::unique_lock lock(this->mutex_);

        Equals eq;
        for (size_t i = 0; i < this->buffer_.size(); ++i)
        {
            if (eq(this->buffer_[i], needle))
            {
                this->buffer_[i] = replacement;
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    /**
     * @brief Replace the item at index with the given item
     *
     * @param[in] index the index of the item to replace
     * @param[in] replacement the item to put in place of the item at index
     * @param[out] prev (optional) the item located at @a index before replacing
     * @return true if a replacement took place
     */
    bool replaceItem(size_t index, const T &replacement, T *prev = nullptr)
    {
        std::unique_lock lock(this->mutex_);

        if (index >= this->buffer_.size())
        {
            return false;
        }

        if (prev)
        {
            *prev = std::exchange(this->buffer_[index], replacement);
        }
        else
        {
            this->buffer_[index] = replacement;
        }
        return true;
    }

    /**
     * @brief Replace the needle with the given item
     *
     * @param hint A hint on where the needle _might_ be
     * @param[in] needle the item to search for
     * @param[in] replacement the item to replace needle with
     * @return the index of the replaced item, or -1 if no replacement took place
     */
    int replaceItem(size_t hint, const T &needle, const T &replacement)
    {
        std::unique_lock lock(this->mutex_);

        if (hint < this->buffer_.size() && this->buffer_[hint] == needle)
        {
            this->buffer_[hint] = replacement;
            return static_cast<int>(hint);
        }

        for (size_t i = 0; i < this->buffer_.size(); ++i)
        {
            if (this->buffer_[i] == needle)
            {
                this->buffer_[i] = replacement;
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    /**
     * @brief Inserts the given item before another item
     *
     * @param[in] needle the item to use as positional reference
     * @param[in] item the item to insert before needle
     * @tparam Equality function object to use for comparison
     * @return true if an insertion took place
     */
    template <typename Equals = std::equal_to<T>>
    bool insertBefore(const T &needle, const T &item)
    {
        std::unique_lock lock(this->mutex_);

        this->reserveFor(1);
        Equals eq;
        for (auto it = this->buffer_.begin(); it != this->buffer_.end(); ++it)
        {
            if (eq(*it, needle))
            {
                this->buffer_.insert(it, item);
                return true;
            }
        }

        return false;
    }

    /**
     * @brief Inserts the given item after another item
     *
     * @param[in] needle the item to use as positional reference
     * @param[in] item the item to insert after needle
     * @tparam Equality function object to use for comparison
     * @return true if an insertion took place
     */
    template <typename Equals = std::equal_to<T>>
    bool insertAfter(const T &needle, const T &item)
    {
        std::unique_lock lock(this->mutex_);

        this->reserveFor(1);
        Equals eq;
        for (auto it = this->buffer_.begin(); it != this->buffer_.end(); ++it)
        {
            if (eq(*it, needle))
            {
                ++it;  // advance to insert after it
                this->buffer_.insert(it, item);
                return true;
            }
        }

        return false;
    }

    [[nodiscard]] std::vector<T> getSnapshot() const
    {
        std::shared_lock lock(this->mutex_);
        return {this->buffer_.begin(), this->buffer_.end()};
    }

    [[nodiscard]] std::vector<T> lastN(size_t nItems) const
    {
        std::shared_lock lock(this->mutex_);
        return {
            this->buffer_.end() - std::min(nItems, this->buffer_.size()),
            this->buffer_.end(),
        };
    }

    template <typename U>
    [[nodiscard]] std::vector<U> lastNBy(size_t nItems, auto &&cb) const
    {
        std::shared_lock lock(this->mutex_);
        std::vector<U> vec;
        std::transform(
            this->buffer_.end() - std::min(nItems, this->buffer_.size()),
            this->buffer_.end(), std::back_inserter(vec),
            std::forward<decltype(cb)>(cb));
        return vec;
    }

    [[nodiscard]] std::vector<T> firstN(size_t nItems) const
    {
        std::shared_lock lock(this->mutex_);
        return {
            this->buffer_.begin(),
            this->buffer_.begin() + std::min(nItems, this->buffer_.size()),
        };
    }

    // Inspect existing rows without copying the queue. Do not retain row
    // references or call back into this queue from the visitor.
    void visitRows(auto &&visit) const
    {
        std::shared_lock lock(this->mutex_);
        for (const auto &row : this->buffer_)
        {
            visit(row);
        }
    }

    // Include every matching older row and an unfiltered tail. The tail
    // keeps its original order, including rows that also match the filter.
    [[nodiscard]] std::vector<T> matchingAndTail(size_t tail,
                                                 auto &&matches) const
    {
        std::shared_lock lock(this->mutex_);
        std::vector<T> result;
        tail = std::min(tail, this->buffer_.size());
        result.reserve(tail);
        const auto first = this->buffer_.end() - tail;
        std::copy_if(this->buffer_.begin(), first, std::back_inserter(result),
                     std::forward<decltype(matches)>(matches));
        result.insert(result.end(), first, this->buffer_.end());
        return result;
    }

    // Actions

    /**
     * @brief Returns the first item matching a predicate
     *
     * The contents of the LimitedQueue are iterated over from front to back
     * until the first element that satisfies `pred(item)`. If no item
     * satisfies the predicate, or if the queue is empty, then std::nullopt
     * is returned.
     *
     * @param[in] pred predicate that will be applied to items
     * @return the first item found or std::nullopt
     */
    template <typename Predicate>
    [[nodiscard]] std::optional<T> find(Predicate pred) const
    {
        std::shared_lock lock(this->mutex_);

        for (const auto &item : this->buffer_)
        {
            if (pred(item))
            {
                return item;
            }
        }

        return std::nullopt;
    }

    /**
     * @brief Find an item with a hint
     *
     * @param hint A hint on where the needle _might_ be
     * @param predicate that will used to find the item
     * @return the item and its index or none if it's not found
     */
    std::optional<std::pair<size_t, T>> find(size_t hint, auto &&predicate)
    {
        std::unique_lock lock(this->mutex_);

        if (hint < this->buffer_.size() && predicate(this->buffer_[hint]))
        {
            return std::pair{hint, this->buffer_[hint]};
        };

        for (size_t i = 0; i < this->buffer_.size(); i++)
        {
            if (predicate(this->buffer_[i]))
            {
                return std::pair{i, this->buffer_[i]};
            }
        }
        return std::nullopt;
    }

    /**
     * @brief Returns the first item matching a predicate, checking in reverse
     *
     * The contents of the LimitedQueue are iterated over from back to front
     * until the first element that satisfies `pred(item)`. If no item
     * satisfies the predicate, or if the queue is empty, then std::nullopt
     * is returned.
     *
     * @param[in] pred predicate that will be applied to items
     * @return the first item found or std::nullopt
     */
    template <typename Predicate>
    [[nodiscard]] std::optional<T> rfind(Predicate pred) const
    {
        std::shared_lock lock(this->mutex_);

        for (auto it = this->buffer_.rbegin(); it != this->buffer_.rend(); ++it)
        {
            if (pred(*it))
            {
                return *it;
            }
        }

        return std::nullopt;
    }

private:
    mutable std::shared_mutex mutex_;

    size_t capacityFor(size_t count) const
    {
        const auto capacity = this->buffer_.capacity();
        const auto needed =
            std::min(this->limit_, this->buffer_.size() + count);
        return needed <= capacity
                   ? capacity
                   : std::max(needed, std::min(this->limit_, capacity * 2));
    }

    void reserveFor(size_t count)
    {
        const auto capacity = this->capacityFor(count);
        if (capacity > this->buffer_.capacity())
        {
            this->buffer_.set_capacity(capacity);
        }
    }

    size_t limit_;
    boost::circular_buffer<Row> buffer_;
};

}  // namespace chatterino
