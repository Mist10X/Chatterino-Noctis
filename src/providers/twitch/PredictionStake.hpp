// SPDX-License-Identifier: MIT
#pragma once

#include "providers/twitch/TwitchChannel.hpp"

#include <algorithm>
#include <rapidjson/document.h>

namespace chatterino::predictionStake {

inline void readSelf(const rapidjson::Value &event, const QString &viewerId,
                     TwitchChannel::PredictionEvent &prediction)
{
    if (viewerId.isEmpty() || !event.IsObject() || !event.HasMember("self") ||
        !event["self"].IsObject() || !event["self"].HasMember("prediction"))
        return;
    const auto &stake = event["self"]["prediction"];
    if (!stake.IsObject() || !stake.HasMember("points") || !stake["points"].IsInt() ||
        stake["points"].GetInt() <= 0)
        return;

    const auto id = [&](const char *name) -> QString {
        if (!stake.HasMember(name) || !stake[name].IsObject() ||
            !stake[name].HasMember("id") || !stake[name]["id"].IsString())
            return {};
        return QString::fromUtf8(stake[name]["id"].GetString());
    };
    const auto outcome = id("outcome");
    if (outcome.isEmpty() || id("user") != viewerId ||
        !std::ranges::any_of(prediction.outcomes, [&](const auto &item) {
            return item.id == outcome;
        }))
        return;
    prediction.selfPoints = stake["points"].GetInt();
    prediction.selfOutcomeId = outcome;
}

// Both sources report a running total. A slow refresh must never add it twice
// or roll back a newer confirmation from the private event stream.
inline bool merge(TwitchChannel::PredictionEvent &fresh,
                  const std::optional<TwitchChannel::PredictionEvent> &current)
{
    if (!current || current->id != fresh.id || current->selfPoints <= 0)
        return fresh.selfPoints > 0;
    fresh.selfResult = current->selfResult;
    fresh.selfPointsWon = current->selfPointsWon;
    if (fresh.selfOutcomeId == current->selfOutcomeId &&
        fresh.selfPoints > current->selfPoints)
        return true;
    fresh.selfPoints = current->selfPoints;
    fresh.selfOutcomeId = current->selfOutcomeId;
    return false;
}

}  // namespace chatterino::predictionStake
