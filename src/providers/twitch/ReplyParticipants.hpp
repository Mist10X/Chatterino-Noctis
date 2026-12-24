// SPDX-License-Identifier: MIT
#pragma once
#include <QStringList>
#include <functional>
namespace chatterino {
class TwitchChannel;
namespace autoreply {
// Shares the participant panel's sources. An empty snapshot never falls back
// to the chat completion list (which includes stale and recent speakers).
using ParticipantCallback = std::function<void(const QStringList &)>;
void requestParticipants(TwitchChannel &channel, ParticipantCallback ready);

} // namespace autoreply
} // namespace chatterino
