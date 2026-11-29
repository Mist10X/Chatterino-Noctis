#include "providers/seventv/SeventvPersonalEmotes.hpp"

#include "providers/seventv/eventapi/Dispatch.hpp"
#include "providers/seventv/SeventvEmotes.hpp"
#include "singletons/Settings.hpp"
#include "util/DebugCount.hpp"
#include "util/Variant.hpp"

#include <memory>
#include <mutex>
#include <optional>
#include <algorithm>

namespace chatterino {

using namespace Qt::Literals::StringLiterals;

SeventvPersonalEmotes::SeventvPersonalEmotes()
{
    getSettings()->enableSevenTVPersonalEmotes.connect(
        [this]() {
            std::unique_lock<std::shared_mutex> lock(this->mutex_);
            this->enabled_ = getSettings()->enableSevenTVPersonalEmotes;
        },
        this->signalHolder_);
}

void SeventvPersonalEmotes::createEmoteSet(const QString &id)
{
    std::unique_lock<std::shared_mutex> lock(this->mutex_);
    if (!this->emoteSets_.contains(id))
    {
        DebugCount::increase(DebugObject::SeventvPersonalEmoteSets);
        this->emoteSets_.emplace(id, std::make_shared<const EmoteMap>());
    }
}

std::optional<std::shared_ptr<const EmoteMap>>
    SeventvPersonalEmotes::assignUsersToEmoteSet(
        const QString &emoteSetID,
        std::span<const seventv::eventapi::User> users)
{
    std::unique_lock<std::shared_mutex> lock(this->mutex_);

    int64_t additions = 0;
    auto tryAssign = [&](auto &list) {
        if (list.contains(emoteSetID))
        {
            return false;
        }
        list.append(emoteSetID);
        additions++;
        return true;
    };
    for (const auto &user : users)
    {
        bool changed =
            std::visit(variant::Overloaded{
                           [&](const seventv::eventapi::TwitchUser &u) {
                               const auto changed=tryAssign(this->twitchEmoteSets_[u.id]);
                               if (changed) ++this->twitchRevisions_[u.id];
                               return changed;
                           },
                           [&](const seventv::eventapi::KickUser &u) {
                               return tryAssign(this->kickEmoteSets_[u.id]);
                           }},
                       user);
        Q_UNUSED(changed);
    }

    DebugCount::increase(DebugObject::SeventvPersonalEmoteAssignments,
                         additions);
    if (!additions) return std::nullopt;

    auto set = this->emoteSets_.find(emoteSetID);
    if (set == this->emoteSets_.end())
    {
        return std::nullopt;
    }
    return set->second.get();
}

void SeventvPersonalEmotes::updateEmoteSet(
    const QString &id, const seventv::eventapi::EmoteAddDispatch &dispatch)
{
    std::unique_lock<std::shared_mutex> lock(this->mutex_);
    auto emoteSet = this->emoteSets_.find(id);
    if (emoteSet != this->emoteSets_.end())
    {
        ++this->setRevisions_[id];
        if (emoteSet->second.get()->contains(
                EmoteName{dispatch.emoteJson["name"].toString()}))
        {
            return;
        }
        SeventvEmotes::addEmote(emoteSet->second, dispatch,
                                SeventvEmoteSetKind::Personal);
    }
}
void SeventvPersonalEmotes::updateEmoteSet(
    const QString &id, const seventv::eventapi::EmoteUpdateDispatch &dispatch)
{
    std::unique_lock<std::shared_mutex> lock(this->mutex_);
    auto emoteSet = this->emoteSets_.find(id);
    if (emoteSet != this->emoteSets_.end())
    {
        ++this->setRevisions_[id];
        SeventvEmotes::updateEmote(emoteSet->second, dispatch,
                                   SeventvEmoteSetKind::Personal);
    }
}
void SeventvPersonalEmotes::updateEmoteSet(
    const QString &id, const seventv::eventapi::EmoteRemoveDispatch &dispatch)
{
    std::unique_lock<std::shared_mutex> lock(this->mutex_);
    auto emoteSet = this->emoteSets_.find(id);
    if (emoteSet != this->emoteSets_.end())
    {
        ++this->setRevisions_[id];
        SeventvEmotes::removeEmote(emoteSet->second, dispatch);
    }
}

void SeventvPersonalEmotes::addEmoteSetForTwitchUser(
    const QString &emoteSetID, EmoteMap &&map, const QString &userTwitchID)
{
    std::unique_lock<std::shared_mutex> lock(this->mutex_);
    bool added = this->emoteSets_
                     .emplace(emoteSetID,
                              std::make_shared<const EmoteMap>(std::move(map)))
                     .second;
    if (added)
    {
        DebugCount::increase(DebugObject::SeventvPersonalEmoteSets);
    }
    auto &sets=this->twitchEmoteSets_[userTwitchID];
    if (!sets.contains(emoteSetID))
    {
        sets.append(emoteSetID);
        ++this->twitchRevisions_[userTwitchID];
        DebugCount::increase(DebugObject::SeventvPersonalEmoteAssignments);
    }
    this->restPersonalSets_[userTwitchID]=emoteSetID;
}

uint64_t SeventvPersonalEmotes::beginTwitchSnapshot(const QString &userID)
{
    std::unique_lock lock(this->mutex_);
    return ++this->twitchRevisions_[userID];
}

uint64_t SeventvPersonalEmotes::beginSetSnapshot(const QString &setID)
{
    std::unique_lock lock(this->mutex_);
    if (this->emoteSets_.try_emplace(setID, std::shared_ptr<const EmoteMap>(EMPTY_EMOTE_MAP)).second)
        DebugCount::increase(DebugObject::SeventvPersonalEmoteSets);
    return this->setRevisions_[setID];
}

SeventvPersonalEmotes::SnapshotResult SeventvPersonalEmotes::applyTwitchSnapshot(
    const QString &userID,uint64_t userRevision,const QString &setID,
    uint64_t setRevision,EmoteMap &&map)
{
    std::unique_lock lock(this->mutex_);
    if (!this->enabled_ || this->twitchRevisions_[userID]!=userRevision ||
        (!setID.isEmpty() && this->setRevisions_[setID]!=setRevision)) return {};
    auto &sets=this->twitchEmoteSets_[userID];
    bool changed=false;
    if (const auto old=this->restPersonalSets_.find(userID);
        old!=this->restPersonalSets_.end() && old->second!=setID)
    {
        if (const auto removed=sets.removeAll(old->second);removed>0)
        {
            changed=true;
            DebugCount::decrease(DebugObject::SeventvPersonalEmoteAssignments,removed);
        }
        this->restPersonalSets_.erase(old);
    }
    if (setID.isEmpty()) return {true,changed,EMPTY_EMOTE_MAP};
    this->restPersonalSets_[userID]=setID;
    if (!sets.contains(setID))
    {
        sets.append(setID);
        changed=true;
        DebugCount::increase(DebugObject::SeventvPersonalEmoteAssignments);
    }
    auto &set=this->emoteSets_.at(setID);
    const auto previous=set.get();
    const bool different=previous->size()!=map.size() || std::any_of(map.begin(),map.end(),[&](const auto &entry){
        const auto it=previous->find(entry.first);
        return it==previous->end() || it->second!=entry.second;
    });
    if (different)
    {
        set.set(std::make_shared<const EmoteMap>(std::move(map)));
        ++this->setRevisions_[setID];
        changed=true;
    }
    return {true,changed,set.get()};
}

void SeventvPersonalEmotes::unassignUsersFromEmoteSet(const QString &id,
    std::span<const seventv::eventapi::User> users)
{
    std::unique_lock lock(this->mutex_);
    qsizetype removed=0;
    for (const auto &user:users)
        std::visit(variant::Overloaded{
            [&](const seventv::eventapi::TwitchUser &u){
                ++this->twitchRevisions_[u.id];
                if (const auto it=this->twitchEmoteSets_.find(u.id);it!=this->twitchEmoteSets_.end())
                    removed+=it->second.removeAll(id);
                if (const auto it=this->restPersonalSets_.find(u.id);it!=this->restPersonalSets_.end() && it->second==id)
                    this->restPersonalSets_.erase(it);
            },
            [&](const seventv::eventapi::KickUser &u){
                if (const auto it=this->kickEmoteSets_.find(u.id);it!=this->kickEmoteSets_.end())
                    removed+=it->second.removeAll(id);
            }}, user);
    DebugCount::decrease(DebugObject::SeventvPersonalEmoteAssignments,removed);
}

void SeventvPersonalEmotes::addEmoteSetForKickUser(const QString &emoteSetID,
                                                   EmoteMap &&map,
                                                   uint64_t kickUserID)
{
    std::unique_lock<std::shared_mutex> lock(this->mutex_);
    bool added = this->emoteSets_
                     .emplace(emoteSetID,
                              std::make_shared<const EmoteMap>(std::move(map)))
                     .second;
    if (added)
    {
        DebugCount::increase(DebugObject::SeventvPersonalEmoteSets);
    }
    this->kickEmoteSets_[kickUserID].append(emoteSetID);
    DebugCount::increase(DebugObject::SeventvPersonalEmoteAssignments);
}

bool SeventvPersonalEmotes::hasEmoteSet(const QString &id) const
{
    std::shared_lock<std::shared_mutex> lock(this->mutex_);
    return this->emoteSets_.contains(id);
}

QList<std::shared_ptr<const EmoteMap>>
    SeventvPersonalEmotes::getEmoteSetsForTwitchUser(
        const QString &userID) const
{
    std::shared_lock<std::shared_mutex> lock(this->mutex_);
    if (!this->enabled_)
    {
        return {};
    }

    auto ids = this->twitchEmoteSets_.find(userID);
    if (ids == this->twitchEmoteSets_.end())
    {
        return {};
    }

    return this->collectEmoteSets(ids->second);
}

QList<std::shared_ptr<const EmoteMap>>
    SeventvPersonalEmotes::getEmoteSetsForKickUser(uint64_t userID) const
{
    std::shared_lock<std::shared_mutex> lock(this->mutex_);
    if (!this->enabled_)
    {
        return {};
    }

    auto ids = this->kickEmoteSets_.find(userID);
    if (ids == this->kickEmoteSets_.end())
    {
        return {};
    }

    return this->collectEmoteSets(ids->second);
}

EmotePtr SeventvPersonalEmotes::getEmoteForTwitchUser(
    const QString &userID, EmoteNameView emoteName) const
{
    std::shared_lock<std::shared_mutex> lock(this->mutex_);
    if (!this->enabled_)
    {
        return {};
    }

    auto ids = this->twitchEmoteSets_.find(userID);
    if (ids == this->twitchEmoteSets_.end())
    {
        return {};
    }

    return this->findInEmoteSets(ids->second, emoteName);
}

EmotePtr SeventvPersonalEmotes::getEmoteForKickUser(
    uint64_t userID, EmoteNameView emoteName) const
{
    std::shared_lock<std::shared_mutex> lock(this->mutex_);
    if (!this->enabled_)
    {
        return {};
    }

    auto ids = this->kickEmoteSets_.find(userID);
    if (ids == this->kickEmoteSets_.end())
    {
        return {};
    }

    return this->findInEmoteSets(ids->second, emoteName);
}

std::optional<std::shared_ptr<const EmoteMap>>
    SeventvPersonalEmotes::getEmoteSetByID(const QString &emoteSetID) const
{
    std::shared_lock<std::shared_mutex> lock(this->mutex_);
    if (!this->enabled_)
    {
        return std::nullopt;
    }

    auto id = this->emoteSets_.find(emoteSetID);
    if (id == this->emoteSets_.end())
    {
        return std::nullopt;
    }
    return id->second.get();
}

QList<std::shared_ptr<const EmoteMap>> SeventvPersonalEmotes::collectEmoteSets(
    std::span<const QString> emoteSetIDs) const
{
    QList<std::shared_ptr<const EmoteMap>> sets;
    sets.reserve(static_cast<qsizetype>(emoteSetIDs.size()));
    for (const auto &id : emoteSetIDs)
    {
        auto set = this->emoteSets_.find(id);
        if (set == this->emoteSets_.end())
        {
            continue;
        }
        sets.append(set->second.get());
    }
    return sets;
}

EmotePtr SeventvPersonalEmotes::findInEmoteSets(
    std::span<const QString> emoteSetIDs, EmoteNameView name) const
{
    for (const auto &id : emoteSetIDs)
    {
        auto setIt = this->emoteSets_.find(id);
        if (setIt == this->emoteSets_.end())
        {
            continue;
        }

        const auto &set = setIt->second.get();
        auto it = set->find(name);
        if (it == set->end())
        {
            continue;
        }
        return it->second;
    }

    return {};
}

}  // namespace chatterino
