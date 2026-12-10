// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include <algorithm>
#include <cstddef>

namespace chatterino::detail {

// On a miss, visit a few hash buckets near the incoming key. A workload
// introducing new IDs therefore reclaims expired keys without a full scan.
// Callers hold the same lock used for lookup and insertion.
template <typename Map, typename Key>
void pruneExpiredEmoteIds(Map &cache, const Key &incoming)
{
    if (cache.empty()) return;
    const auto buckets = cache.bucket_count();
    auto bucket = cache.bucket(incoming);
    const auto limit = std::min<std::size_t>(8, buckets);
    for (std::size_t visited = 0; visited < limit; ++visited)
    {
        auto it = cache.begin(bucket);
        const auto end = cache.end(bucket);
        while (it != end)
        {
            auto entry = it++;
            if (entry->second.expired())
            {
                cache.erase(entry->first);
            }
        }
        if (++bucket == buckets) bucket = 0;
    }
}

}  // namespace chatterino::detail
