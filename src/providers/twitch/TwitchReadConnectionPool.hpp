#pragma once

#include <IrcMessage>
#include <pajlada/signals/signal.hpp>
#include <QObject>

namespace chatterino {

class Channel;
class TwitchChannel;
class TwitchIrcServer;

class TwitchReadConnectionPool : public QObject
{
public:
    TwitchReadConnectionPool(TwitchIrcServer *parent);

    virtual void onChannelCreated(TwitchChannel &channel) = 0;
    virtual void reconnect() = 0;
    virtual void close() = 0;
    /// Leave and join one channel again (after a ban of the account is lifted).
    virtual void rejoin(const QString &channelName) = 0;

    pajlada::Signals::Signal<Communi::IrcMessage *> messageReceived;
    pajlada::Signals::Signal<Communi::IrcPrivateMessage *>
        privateMessageReceived;
};

/// Start or update the current read outage. A new outage must appear at the
/// end of chat, even if an earlier outage notice is still in the scrollback.
void noteTwitchReadDisconnected(Channel &channel, const QString &reason = {});
/// Complete the current outage in-place. False if this is an initial JOIN.
bool noteTwitchReadConnected(Channel &channel);
/// True while this particular channel instance's connection trouble is recent;
/// the "joined channel" line is skipped then.
bool connectionTroubleRecent(const Channel &channel);

class TwitchReadConnectionPoolSingle;
class TwitchReadConnectionPoolMulti;

TwitchReadConnectionPool *createTwitchConnectionPool(TwitchIrcServer *parent,
                                                     bool multi);

}  // namespace chatterino
