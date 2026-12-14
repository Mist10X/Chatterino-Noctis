#pragma once

#include "providers/twitch/TwitchChannel.hpp"
#include "providers/twitch/api/Helix.hpp"

namespace chatterino {

class TwitchChannelTestAccess
{
public:
    static void setLiveFlag(TwitchChannel &channel, bool value)
    {
        channel.setLive(value);
    }
    static void setRoomId(TwitchChannel &channel, const QString &roomId)
    {
        channel.setRoomId(roomId);
    }
    static void setMod(TwitchChannel &channel, bool value)
    {
        channel.setMod(value);
    }
    static void setLiveStream(TwitchChannel &channel, const HelixStream &stream)
    {
        channel.setLive(true);
        channel.updateStreamStatus(stream, true);
    }
    static void setPredictionAccount(TwitchChannel &channel, const QString &id)
    {
        channel.setPredictionStakeAccount(id);
    }
};

}  // namespace chatterino
