#pragma once

#include "messages/Image.hpp"

#include <QScopedValueRollback>

#include <algorithm>
#include <memory>
#include <optional>
#include <vector>

namespace chatterino {

// GUI thread only. Watch requests made by a row, not every image in the
// application. Neither an obsolete row nor an image is kept alive by the other.
class PendingLayoutImages
{
public:
    using Slot = std::shared_ptr<PendingLayoutImages>;
    enum class Change { None, Pixels, Layout };

    static auto collect(Slot &slot)
    {
        return QScopedValueRollback<Slot *>(current_, &slot);
    }

    static void watch(const Image &image,
                      std::optional<QSizeF> measured = std::nullopt)
    {
        if (!current_ || image.isEmpty())
        {
            return;
        }
        auto &slot = *current_;
        if (!slot)
        {
            slot = std::make_shared<PendingLayoutImages>();
        }
        for (auto &item : slot->items_)
        {
            if (item.image.lock().get() == &image)
            {
                if (measured)
                {
                    item.size = measured;
                }
                return;
            }
        }
        slot->items_.push_back({image.weak_from_this(), measured});
    }

    // One notification per frame. Offscreen rows check on their next layout.
    static void advance()
    {
        ++generation_;
    }

    static Change take(Slot &slot)
    {
        if (!slot || slot->checked_ == generation_)
        {
            return Change::None;
        }
        slot->checked_ = generation_;
        const QScopedValueRollback<Slot *> pause(current_, nullptr);
        auto result = Change::None;
        std::erase_if(slot->items_, [&](const Item &item) {
            const auto image = item.image.lock();
            if (image && !image->isEmpty() && !image->loaded())
            {
                return false;
            }
            // Unmeasured requests may have selected a fallback ImageSet
            // variant. Empty/animated results can change element selection.
            if (!image || image->isEmpty() || !item.size ||
                image->animated() || image->size() != *item.size)
            {
                result = Change::Layout;
            }
            else if (result == Change::None)
            {
                result = Change::Pixels;
            }
            return true;
        });
        if (slot->items_.empty())
        {
            slot.reset();
        }
        return result;
    }

private:
    struct Item {
        std::weak_ptr<const Image> image;
        std::optional<QSizeF> size;
    };
    inline static thread_local Slot *current_ = nullptr;
    inline static unsigned generation_ = 0;
    unsigned checked_ = generation_;
    std::vector<Item> items_;
};

}  // namespace chatterino
