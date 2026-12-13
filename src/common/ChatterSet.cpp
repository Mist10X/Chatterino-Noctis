// SPDX-FileCopyrightText: 2021 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "common/ChatterSet.hpp"

#include "debug/Benchmark.hpp"

namespace chatterino {

ChatterSet::ChatterSet()
    : items(ChatterSet::CHATTER_LIMIT)
{
}

void ChatterSet::addRecentChatter(const QString &userName)
{
    this->items.put(userName.toLower(), userName);
}

void ChatterSet::updateOnlineChatters(
    const std::unordered_set<QString> &usernames)
{
    BenchmarkGuard bench("update online chatters");

    cache::lru_cache<QString, QString> tmp(ChatterSet::CHATTER_LIMIT);

    for (auto &&chatter : usernames)
    {
        const auto key = chatter.toLower();
        if (this->items.exists(key))
        {
            tmp.put(key, chatter == key ? this->items.get(key) : chatter);
        }
        else if (usernames.size() < ChatterSet::CHATTER_LIMIT)
        {
            tmp.put(key, chatter);
        }
    }

    this->items = std::move(tmp);
}

bool ChatterSet::contains(const QString &userName) const
{
    return this->items.exists(userName.toLower());
}

std::vector<QString> ChatterSet::filterByPrefix(const QString &prefix) const
{
    QString lowerPrefix = prefix.toLower();
    std::vector<QString> result;

    for (auto &&item : this->items)
    {
        if (item.first.startsWith(lowerPrefix))
        {
            result.push_back(item.second);
        }
    }

    return result;
}

std::vector<std::pair<QString, QString>> ChatterSet::all() const
{
    return {this->items.begin(), this->items.end()};
}

}  // namespace chatterino
