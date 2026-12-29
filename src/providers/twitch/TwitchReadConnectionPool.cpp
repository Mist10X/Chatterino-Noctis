#include "common/UiLanguage.hpp"
#ifdef NOCTIS_PUBLIC_RELAY
#    include "common/StartupDiagnostics.hpp"
#endif
#include "providers/twitch/TwitchReadConnectionPool.hpp"

#include "Application.hpp"
#include "common/Common.hpp"
#include "common/QLogging.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "messages/Message.hpp"
#include "messages/MessageBuilder.hpp"
#include "providers/irc/IrcConnection2.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "providers/twitch/TwitchChannel.hpp"
#include "providers/twitch/TwitchIrcServer.hpp"
#include "providers/twitch/TwitchReadJoinLimiter.hpp"
#include "providers/twitch/RecentJoinRefusals.hpp"
#include "singletons/Settings.hpp"
#include "singletons/WindowManager.hpp"
#include "util/QStringHash.hpp"  // IWYU pragma: keep

#include <boost/unordered/unordered_flat_map.hpp>
#include <QDateTime>
#include <QHash>
#include <QSet>
#include <QTimer>

#include <algorithm>
#include <array>
#include <span>

namespace {

using namespace chatterino;

// Ratelimits for joinBucket_
constexpr int JOIN_RATELIMIT_BUDGET = 18;
constexpr int BOT_JOIN_RATELIMIT_BUDGET = 2000;
constexpr int JOIN_RATELIMIT_COOLDOWN = 12500;

constexpr size_t CHANNELS_PER_CONNECTION = 18;

/// One status line for the current trouble; group the count of drops over
/// recent incidents without overwriting a notice above intervening chat.
struct Trouble {
    std::weak_ptr<Channel> channel;
    MessagePtr line;
    QDateTime first;
    QDateTime last;
    QDateTime downSince;
    int drops = 0;
    bool down = false;
    QString reason;
};

constexpr qint64 TROUBLE_QUIET_SECS = 15 * 60;

QHash<const Channel *, Trouble> &troubles()
{
    static QHash<const Channel *, Trouble> value;
    return value;
}

QString hhmm(const QDateTime &time)
{
    return time.toLocalTime().toString(QStringLiteral("HH:mm"));
}

MessagePtr makeTroubleLine(const Trouble &t)
{
    QString text;
    if (t.down)
    {
        text = t.drops <= 1
                   ? QStringLiteral("Нет связи с чатом Twitch с %1")
                         .arg(hhmm(t.downSince))
                   : QStringLiteral("Связь с чатом нестабильна: %1 обрывов с "
                                    "%2, сейчас нет связи")
                         .arg(t.drops)
                         .arg(hhmm(t.first));
        if (!t.reason.isEmpty())
        {
            text += QStringLiteral(" (") + t.reason + QStringLiteral(")");
        }
        text += QStringLiteral(". Переподключаемся, /reconnect — сразу.");
    }
    else
    {
        text = t.drops <= 1
                   ? QStringLiteral("Связь с чатом пропадала: %1–%2")
                         .arg(hhmm(t.downSince), hhmm(t.last))
                   : QStringLiteral("Связь с чатом нестабильна: %1 обрывов с "
                                    "%2, восстановлена в %3")
                         .arg(t.drops)
                         .arg(hhmm(t.first), hhmm(t.last));
    }
    MessageBuilder b(systemMessage, text);
    b->flags.set(t.down ? MessageFlag::DisconnectedMessage
                        : MessageFlag::ConnectedMessage);
    return b.release();
}

bool recentlyContains(Channel &chan, const MessagePtr &message)
{
    const auto snapshot = chan.getMessageSnapshot(2000);
    return std::find(snapshot.rbegin(), snapshot.rend(), message) !=
           snapshot.rend();
}

void showTrouble(Channel &chan, Trouble &t, bool newOutage = false)
{
    auto next = makeTroubleLine(t);
    // A previous incident may now be thousands of lines above the viewport.
    // For a new drop, reuse its notice only if chat has not advanced. Once a
    // drop is visible, however, retry reasons and recovery update that same
    // row rather than adding a status message on each retry.
    if (t.line && (newOutage ? chan.getLastMessage() == t.line
                            : recentlyContains(chan, t.line)))
    {
        chan.replaceMessage(t.line, next);
    }
    else
    {
        chan.addMessage(next, MessageContext::Original);
    }
    t.line = next;
}

void appendConnectedMessage(std::span<const ChannelPtr> channels)
{
    // connected/disconnected message
    auto connectedMsg = makeSystemMessage(uiText("connected"));
    connectedMsg->flags.set(MessageFlag::ConnectedMessage);
    auto reconnected = makeSystemMessage(uiText("reconnected"));
    reconnected->flags.set(MessageFlag::ConnectedMessage);

    for (const auto &chan : channels)
    {
        if (noteTwitchReadConnected(*chan))
        {
            continue;  // the trouble line now says the connection is back
        }
        MessagePtr last = chan->getLastMessage();

        bool replaceMessage =
            last && last->flags.has(MessageFlag::DisconnectedMessage);

        if (replaceMessage)
        {
            chan->replaceMessage(last, reconnected);
        }
        else
        {
            chan->addMessage(connectedMsg, MessageContext::Original);
        }
    }
}

}  // namespace

namespace chatterino {

void noteTwitchReadDisconnected(Channel &chan, const QString &reason)
{
    const auto now = QDateTime::currentDateTime();
    auto &all = troubles();
    // A normal channel and an anonymous tab can have the same name. Do not
    // share status for their independently connected channel instances.
    for (auto it = all.begin(); it != all.end();)
    {
        if (it->channel.expired())
        {
            it = all.erase(it);
        }
        else
        {
            ++it;
        }
    }
    auto &t = all[&chan];
    if (!t.line || (!t.down && t.last.secsTo(now) > TROUBLE_QUIET_SECS))
    {
        t = {};
        t.channel = chan.weak_from_this();
        t.first = now;
    }
    const bool newOutage = !t.down;
    const bool changed =
        newOutage || (!reason.isEmpty() && reason != t.reason);
    if (newOutage)
    {
        t.down = true;
        t.downSince = now;
        t.reason.clear();  // do not carry an earlier incident's error forward
        ++t.drops;
    }
    if (!reason.isEmpty())
    {
        t.reason = reason;
    }
    t.last = now;
    if (changed)
    {
        showTrouble(chan, t, newOutage);
    }
}

bool noteTwitchReadConnected(Channel &chan)
{
    auto it = troubles().find(&chan);
    if (it == troubles().end() || it->channel.expired() || !it->down)
    {
        return false;
    }
    it->down = false;
    it->last = QDateTime::currentDateTime();
    showTrouble(chan, *it);
    return true;
}

bool connectionTroubleRecent(const Channel &channel)
{
    const auto it = troubles().constFind(&channel);
    return it != troubles().constEnd() && !it->channel.expired() &&
           (it->down ||
            it->last.secsTo(QDateTime::currentDateTime()) <= TROUBLE_QUIET_SECS);
}

TwitchReadConnectionPool::TwitchReadConnectionPool(TwitchIrcServer *parent)
    : QObject(parent)
{
}

// MARK: Single

/// Manages a single read connection.
///
/// When too many channels are joined, the IRC `JOIN`s are delayed.
class TwitchReadConnectionPoolSingle final : public TwitchReadConnectionPool
{
public:
    TwitchReadConnectionPoolSingle(TwitchIrcServer *parent);

    void onChannelCreated(TwitchChannel &channel) override;
    void reconnect() override;
    void close() override;
    void rejoin(const QString &channelName) override;

private:
    void onMessageReceived(Communi::IrcMessage *msg);
    void onConnected();
    void onDisconnected();

    void markChannelsConnected();
    QString currentReadIdentity() const;
    bool isCurrentReadIdentity() const;
    void drainJoins();
    void logJoinProgress();
    void confirmJoin(const QString &name, bool indirect = false);

    QObjectPtr<IrcConnection> connection = nullptr;

    // Our rate limiting bucket for the Twitch join rate limits
    // https://dev.twitch.tv/docs/irc/guide#rate-limits
    TwitchReadJoinLimiter joinLimiter;
    QStringSetting joinRefusalCache{"/twitch/irc/recentJoinOrder", ""};
    RecentJoinRefusals joinRefusals;
    QTimer joinTimer;
    bool authenticatedRead = false;
    QSet<QString> joinedChannels;

    pajlada::Signals::SignalHolder signalHolder;
    boost::unordered_flat_map<QString, std::weak_ptr<TwitchChannel>> channels;

    TwitchIrcServer *server;
};

TwitchReadConnectionPoolSingle::TwitchReadConnectionPoolSingle(
    TwitchIrcServer *parent)
    : TwitchReadConnectionPool(parent)
    , connection(new IrcConnection)
    , joinLimiter(getSettings()->useBotLimitsJoin ? BOT_JOIN_RATELIMIT_BUDGET
                                                : JOIN_RATELIMIT_BUDGET,
                  std::chrono::milliseconds(JOIN_RATELIMIT_COOLDOWN))
    , server(parent)
{
    assert(this->server);
    this->connection->setDiagnosticsLabel(QStringLiteral("read"));

    this->joinTimer.setSingleShot(true);
    this->joinTimer.setTimerType(Qt::PreciseTimer);
    QObject::connect(&this->joinTimer, &QTimer::timeout, this,
                     &TwitchReadConnectionPoolSingle::drainJoins);

    // Listen to read connection message signals
    this->connection->moveToThread(QCoreApplication::instance()->thread());

    QObject::connect(this->connection.get(), &IrcConnection::messageReceived,
                     this, &TwitchReadConnectionPoolSingle::onMessageReceived);
    QObject::connect(this->connection.get(),
                     &Communi::IrcConnection::privateMessageReceived, this,
                     [this](auto *msg) {
                         if (this->isCurrentReadIdentity())
                         {
                             this->privateMessageReceived.invoke(msg);
                         }
                     });
    QObject::connect(this->connection.get(), &Communi::IrcConnection::connected,
                     this, &TwitchReadConnectionPoolSingle::onConnected);
    QObject::connect(this->connection.get(),
                     &Communi::IrcConnection::disconnected, this,
                     &TwitchReadConnectionPoolSingle::onDisconnected);
    this->signalHolder.managedConnect(
        this->connection->connectionLost, [this](bool timeout) {
            qCDebug(chatterinoIrc)
                << "Read connection reconnect requested. Timeout:" << timeout;
            const auto delay = this->connection->smartReconnect();
            const auto reason = this->connection->readLoginTimedOut()
                ? QStringLiteral("таймаут входа в чат Twitch")
                : timeout ? QStringLiteral("сервер не отвечает")
                          : this->connection->lastError();
            (void)delay;
            // One status line per channel, updated in place (no stream of
            // "timed out" / "disconnected" lines on a flaky network).
            for (const auto &[name, weak] : this->channels)
            {
                if (auto chan = weak.lock())
                {
#ifdef NOCTIS_PUBLIC_RELAY
                    if (this->connection->readLoginTimedOut())
                        startupdiag::stage(name, QStringLiteral("irc_login_timeout"));
#endif
                    noteTwitchReadDisconnected(*chan, reason);
                }
            }
        });
    this->signalHolder.managedConnect(this->connection->heartbeat, [this] {
        this->markChannelsConnected();
    });
}

QString TwitchReadConnectionPoolSingle::currentReadIdentity() const
{
    const auto account = getApp()->getAccounts()->twitch.getCurrent();
    if (!this->authenticatedRead || account->isAnon())
    {
        return QStringLiteral("anonymous");
    }
    const auto uid = account->getUserId();
    return uid.isEmpty() ? QStringLiteral("login:") + account->getUserName()
                         : QStringLiteral("uid:") + uid;
}

bool TwitchReadConnectionPoolSingle::isCurrentReadIdentity() const
{
    return this->joinLimiter.belongsTo(this->currentReadIdentity());
}

QString TwitchReadJoinLimiter::observeReply(const Communi::IrcMessage &message,
                                           const QString &nick, QString *confirmed)
{
    if (confirmed)
        confirmed->clear();
    const auto command = message.command();
    QString target;
    if (command == "JOIN")
    {
        if (message.nick().compare(nick, Qt::CaseInsensitive) != 0)
        {
            return {};
        }
        target = message.parameter(0);
    }
    else if (command == "ROOMSTATE" || command == "USERSTATE" ||
             command == "PRIVMSG" || command == "NOTICE")
    {
        target = message.parameter(0);
    }
    else if (command == "353" || command == "366" ||
             (command.size() == 3 && (command[0] == u'4' || command[0] == u'5')))
    {
        if (message.parameter(0).compare(nick, Qt::CaseInsensitive) != 0)
        {
            return {};
        }
        target = message.parameter(command == "353" ? 2 : 1);
    }
    if (!target.startsWith(u'#'))
        return {};
    const auto name = target.mid(1).toLower();
    const bool numericError = command.startsWith(u'4') || command.startsWith(u'5');
    if (command == "NOTICE")
    {
        // A service notice may be unrelated to JOIN. Only explicit room
        // refusals are conclusive. A transient notice keeps the same timer.
        const auto id = message.tag("msg-id").toString();
        if (id != "msg_banned" && id != "msg_channel_suspended" &&
            !(id.isEmpty() && message.parameter(1).compare(
                QStringLiteral("banned"), Qt::CaseInsensitive) == 0))
            return {};
    }
    if (command == "437" || command == "439" || command == "471")
        return {}; // temporarily unavailable, throttled or full
    if (!this->answered(name))
        return {};
    if (command == "NOTICE" || numericError)
    {
        ++this->stats_.denied;
        if (command == "NOTICE" || command == "403" || command == "474")
            return name;
        return {};
    }
    if (confirmed)
        *confirmed = name;
    return {};
}

void TwitchReadConnectionPoolSingle::logJoinProgress()
{
    const auto &s = this->joinLimiter.stats();
    this->connection->logEvent(
        QStringLiteral("joins queued=%1 sent=%2 denied=%3 confirmed=%4 refused=%5")
            .arg(s.queued).arg(s.sent).arg(s.denied)
            .arg(this->joinedChannels.size()).arg(s.refused));
}

void TwitchReadConnectionPoolSingle::drainJoins()
{
    this->joinTimer.stop();
    if (!this->connection->isConnected() || !this->isCurrentReadIdentity())
    {
        return;
    }
    const auto start = TwitchReadJoinLimiter::Clock::now();
    while (const auto name = this->joinLimiter.takeUnconfirmed(start))
    {
        const auto it = this->channels.find(*name);
        if (it == this->channels.end() || this->joinedChannels.contains(*name))
            continue;
        if (auto channel = it->second.lock())
        {
            this->connection->logEvent(
                QStringLiteral("channel join unconfirmed after retry: ") + *name);
#ifdef NOCTIS_PUBLIC_RELAY
            startupdiag::stage(*name, QStringLiteral("irc_join_timeout"));
#endif
            channel->addSystemMessage(uiText(
                "Twitch did not confirm the channel connection. Use /reconnect to retry."));
        }
    }
    if (this->joinLimiter.hasPending() &&
        this->joinLimiter.nextDelay(start) == std::chrono::milliseconds(0))
    {
        const auto visible = getApp()->getWindows()->getVisibleChannelNames();
        const auto now = QDateTime::currentSecsSinceEpoch();
        const auto identity = this->currentReadIdentity();
        this->joinLimiter.prioritize([&](const QString &name) {
            const auto it = this->channels.find(name);
            const auto channel = it == this->channels.end() ? nullptr : it->second.lock();
            if (!channel || (this->authenticatedRead && channel->ownRestriction().kind ==
                             TwitchChannel::OwnRestriction::Kind::Banned)) return 2;
            return this->joinRefusals.priority(identity, name, visible.contains(name), now);
        });
    }
    const auto eligible = [this](const TwitchReadJoinLimiter::Attempt &attempt) {
        const auto it = this->channels.find(attempt.channel);
        if (it == this->channels.end()) return false;
        const auto channel = it->second.lock();
        return channel && (!attempt.retry ||
            (!this->joinedChannels.contains(attempt.channel) &&
             channel->ownRestriction().kind != TwitchChannel::OwnRestriction::Kind::Banned));
    };
    while (this->connection->isConnected() && this->isCurrentReadIdentity())
    {
        auto attempt = this->joinLimiter.takeNext(TwitchReadJoinLimiter::Clock::now(), eligible);
        if (!attempt) break;
        if (attempt->retry)
            this->connection->logEvent(QStringLiteral("retrying unanswered channel join once"));
#ifdef NOCTIS_PUBLIC_RELAY
        startupdiag::stage(attempt->channel, attempt->retry
            ? QStringLiteral("irc_join_retry") : QStringLiteral("irc_join"));
#endif
        const bool sent = this->connection->sendRaw("JOIN #" + attempt->channel);
        this->joinLimiter.noteSend(sent);
        if (!sent) this->logJoinProgress();
    }
    if (!this->connection->isConnected() || !this->isCurrentReadIdentity())
    {
        return;
    }
    if (const auto delay = this->joinLimiter.nextWake(TwitchReadJoinLimiter::Clock::now()))
    {
        if (this->joinLimiter.hasPending())
        {
            this->logJoinProgress();
            this->connection->logEvent(
                QStringLiteral("channel join pending; account limit, wait %1 ms")
                    .arg(delay->count()));
        }
        this->joinTimer.start(*delay);
    }
}

void TwitchReadConnectionPoolSingle::onChannelCreated(TwitchChannel &channel)
{
    this->channels.emplace(channel.getName(), channel.weakFromThis());
#ifdef NOCTIS_PUBLIC_RELAY
    startupdiag::stage(channel.getName(), QStringLiteral("irc_registering"));
#endif
    if (this->connection->isConnected())
    {
        this->joinLimiter.enqueue(channel.getName());
        this->drainJoins();
    }
    this->signalHolder.managedConnect(
        channel.destroyed, [this, name = channel.getName()] {
            this->channels.erase(name);
            this->joinLimiter.remove(name);
            this->joinedChannels.remove(name);
            qCDebug(chatterinoIrc) << "[read] parting" << name;
            if (this->connection->isConnected() && this->isCurrentReadIdentity())
            {
                this->connection->sendRaw("PART #" + name);
            }
        });
}

void TwitchReadConnectionPoolSingle::reconnect()
{
    this->close();
    this->authenticatedRead = getSettings()->twitchReadConnectionMode ==
                              TwitchReadConnectionMode::Authenticated;
    this->joinLimiter.bind(this->currentReadIdentity());
    this->joinRefusals.load(this->joinRefusalCache.getValue(), QDateTime::currentSecsSinceEpoch());
#ifdef NOCTIS_PUBLIC_RELAY
    for (const auto &[name, weak] : this->channels)
        if (!weak.expired())
            startupdiag::stage(name, QStringLiteral("irc_registering"));
#endif
    TwitchIrcServer::initializeConnection(
        this->connection.get(), TwitchIrcServer::ConnectionType::Read);
}

void TwitchReadConnectionPoolSingle::close()
{
    this->joinTimer.stop();
    this->joinLimiter.clearPending();
    this->connection->close();
}

void TwitchReadConnectionPoolSingle::rejoin(const QString &channelName)
{
    if (!this->channels.contains(channelName) ||
        !this->connection->isConnected() || !this->isCurrentReadIdentity())
    {
        return;
    }
    this->joinedChannels.remove(channelName);
    this->connection->sendRaw("PART #" + channelName);
    this->joinLimiter.enqueue(channelName);
    this->drainJoins();
}

void TwitchReadConnectionPoolSingle::onMessageReceived(Communi::IrcMessage *msg)
{
    if (!this->isCurrentReadIdentity())
    {
        return;
    }
    if (this->joinLimiter.hasUnanswered())
    {
        QString confirmed;
        const auto denied = this->joinLimiter.observeReply(
            *msg, this->connection->nickName(), &confirmed);
        if (!confirmed.isEmpty() && msg->command() != "JOIN")
        {
            // ROOMSTATE, USERSTATE, NAMES or live traffic may be the only
            // confirmation. Account for the outage before the next heartbeat.
            this->confirmJoin(confirmed, true);
        }
#ifdef NOCTIS_PUBLIC_RELAY
        if (!denied.isEmpty())
            startupdiag::stage(denied, QStringLiteral("irc_join_denied"));
#endif
        if (!denied.isEmpty() && this->authenticatedRead &&
            this->joinRefusals.record(this->currentReadIdentity(), denied,
                                      QDateTime::currentSecsSinceEpoch()))
        {
            this->joinRefusalCache.setValue(this->joinRefusals.save());
        }
        if (!this->joinLimiter.hasUnanswered() && !this->joinLimiter.hasPending())
        {
            this->joinTimer.stop();
            if (msg->command() != "JOIN") this->logJoinProgress();
        }
    }
    if (msg->type() == Communi::IrcMessage::Type::Private)
    {
        // We already have a handler for private messages
        return;
    }

    const QString &command = msg->command();

    if (command == "RECONNECT")
    {
        this->server->addGlobalSystemMessage(
            uiText("Twitch Servers requested us to reconnect, reconnecting"));
        this->markChannelsConnected();
        this->reconnect();
        return;
    }

    // A connected IRC socket has not joined the channel until Twitch
    // acknowledges that particular JOIN. Do not clear its outage early.
    if (command == "JOIN" &&
        msg->nick().compare(this->connection->nickName(), Qt::CaseInsensitive) == 0)
    {
        const auto name = msg->parameter(0).mid(1).toLower();
        if (this->joinedChannels.contains(name))
            return; // the earlier indirect confirmation already emitted joined
        this->confirmJoin(name);
    }
    this->messageReceived.invoke(msg);
}

void TwitchReadConnectionPoolSingle::confirmJoin(const QString &name, bool indirect)
{
    if (this->joinedChannels.contains(name))
    {
        return;
    }
    const auto it = this->channels.find(name);
    if (it != this->channels.end())
    {
        if (auto channel = it->second.lock())
        {
            this->joinedChannels.insert(name);
#ifdef NOCTIS_PUBLIC_RELAY
            startupdiag::stage(name, QStringLiteral("irc_joined"));
#endif
            if (this->authenticatedRead && this->joinRefusals.clear(this->currentReadIdentity(), name))
                this->joinRefusalCache.setValue(this->joinRefusals.save());
            if (!this->joinLimiter.hasUnanswered() && !this->joinLimiter.hasPending())
                this->logJoinProgress();
            this->connection->logEvent(QStringLiteral("channel joined: ") + name);
            const std::array<ChannelPtr, 1> confirmed{channel};
            appendConnectedMessage(confirmed);
            if (indirect)
                channel->joined.invoke();
        }
    }
}

void TwitchReadConnectionPoolSingle::onConnected()
{
    if (!this->isCurrentReadIdentity())
    {
        return;
    }
    // Visibility is sampled per batch in drainJoins, including after a long wait.
    for (const auto &[name, weak] : this->channels)
        if (!weak.expired()) this->joinLimiter.enqueue(name);
    this->drainJoins();
}

void TwitchReadConnectionPoolSingle::onDisconnected()
{
    this->joinTimer.stop();
    this->joinLimiter.clearPending();
    this->joinedChannels.clear();
    for (const auto &[name, weak] : this->channels)
    {
        auto chan = weak.lock();
        if (!chan)
        {
            continue;
        }

#ifdef NOCTIS_PUBLIC_RELAY
        startupdiag::stage(name, QStringLiteral("irc_disconnected"));
#endif
        noteTwitchReadDisconnected(*chan);
        chan->markDisconnected();
    }
}

void TwitchReadConnectionPoolSingle::markChannelsConnected()
{
    for (const auto &[name, weak] : this->channels)
    {
        if (auto c = weak.lock(); c && this->joinedChannels.contains(name))
        {
            c->markConnected();
        }
    }
}

// MARK: Multi

/// Join channels on multiple connections at once.
///
/// Twitch imposes a limit of 20 joins per 10s per authenticated user or
/// connection if anonymous. By using multiple connections, we can join channels
/// faster. This significantly speeds up the launch.
///
/// The join rate limits on Twitch are based on the user. Because of that,
/// usins multiple connections requires them to use the anonymous user.
class TwitchReadConnectionPoolMulti final : public TwitchReadConnectionPool
{
public:
    TwitchReadConnectionPoolMulti(TwitchIrcServer *parent);

    void onChannelCreated(TwitchChannel &channel) override;
    void reconnect() override;
    void close() override;
    void rejoin(const QString & /*channelName*/) override
    {
        // Anonymous connections: a ban of the account does not hide anything.
    }

private:
    struct Connection {
        Connection(size_t id, TwitchReadConnectionPoolMulti *parent);

        void reconnect();
        void close();

        void onMessageReceived(Communi::IrcMessage *msg);
        void onConnected();
        void onDisconnected();
        void markChannelsConnected();
        void confirmJoin(const QString &name);

        size_t id = 0;
        IrcConnection connection;
        /// Channel name -> Channel
        boost::unordered_flat_map<QString, std::weak_ptr<TwitchChannel>>
            channels;
        QSet<QString> joinedChannels;
        pajlada::Signals::ScopedConnection heartbeatConnection;
        pajlada::Signals::ScopedConnection connectionLostConnection;
        TwitchReadConnectionPoolMulti *parent = nullptr;
    };

    /// Connection ID -> Connection
    boost::unordered_flat_map<size_t, std::unique_ptr<Connection>> connections;
    size_t nextID = 1;
    std::pair<Connection *, bool> getOrCreate();

    /// Channel name -> Connection ID
    boost::unordered_flat_map<QString, size_t> channels;

    pajlada::Signals::SignalHolder signalHolder;

    /// Have we ever been asked to connect? If not, we shouldn't open
    /// connections on our own.
    bool everConnected = false;

    friend Connection;
};

TwitchReadConnectionPoolMulti::TwitchReadConnectionPoolMulti(
    TwitchIrcServer *parent)
    : TwitchReadConnectionPool(parent)
{
}

void TwitchReadConnectionPoolMulti::onChannelCreated(TwitchChannel &channel)
{
    auto [conn, created] = this->getOrCreate();
    this->channels.emplace(channel.getName(), conn->id);
    conn->channels.emplace(channel.getName(), channel.weakFromThis());
    if (conn->connection.isConnected())
    {
        qCDebug(chatterinoIrc) << "[read] joining" << channel.getName();
        conn->connection.sendRaw("JOIN #" + channel.getName());
    }
    this->signalHolder.managedConnect(
        channel.destroyed, [this, id = conn->id, name = channel.getName()] {
            this->channels.erase(name);
            auto it = this->connections.find(id);
            if (it == this->connections.end())
            {
                return;
            }
            qCDebug(chatterinoIrc) << "[read] parting" << name;
            it->second->connection.sendRaw("PART #" + name);
            it->second->channels.erase(name);
            it->second->joinedChannels.remove(name);
            if (it->second->channels.empty())
            {
                qCDebug(chatterinoIrc)
                    << "Connection" << id << "has no more channels, removing";
                this->connections.erase(it);
            }
        });

    if (created && this->everConnected)
    {
        conn->reconnect();
    }
}

void TwitchReadConnectionPoolMulti::reconnect()
{
    for (const auto &[id, conn] : this->connections)
    {
        conn->reconnect();
    }
    this->everConnected = true;
}

void TwitchReadConnectionPoolMulti::close()
{
    for (const auto &[id, conn] : this->connections)
    {
        conn->close();
    }
}

std::pair<TwitchReadConnectionPoolMulti::Connection *, bool>
    TwitchReadConnectionPoolMulti::getOrCreate()
{
    // This is slow if we have many connections, but realistically, users have <5.
    for (const auto &[id, conn] : this->connections)
    {
        if (conn->channels.size() < CHANNELS_PER_CONNECTION)
        {
            return {conn.get(), false};
        }
    }

    size_t id = this->nextID++;
    qCDebug(chatterinoIrc) << "Creating new connection" << id;
    auto [it, inserted] =
        this->connections.emplace(id, new Connection(id, this));
    assert(inserted);
    return {it->second.get(), true};
}

TwitchReadConnectionPoolMulti::Connection::Connection(
    size_t id, TwitchReadConnectionPoolMulti *parent)
    : id(id)
    , parent(parent)
{
    this->connectionLostConnection =
        this->connection.connectionLost.connect([this](bool timeout) {
            qCDebug(chatterinoIrc)
                << "Read connection" << this->id
                << "reconnect requested. Timeout:" << timeout;
            const auto reason = timeout ? QStringLiteral("сервер не отвечает")
                                        : this->connection.lastError();
            for (const auto &[name, weak] : this->channels)
            {
                if (auto chan = weak.lock())
                {
                    noteTwitchReadDisconnected(*chan, reason);
                }
            }
            this->connection.smartReconnect();
        });
    this->heartbeatConnection = this->connection.heartbeat.connect([this] {
        this->markChannelsConnected();
    });

    // Listen to read connection message signals
    this->connection.moveToThread(QCoreApplication::instance()->thread());

    QObject::connect(&this->connection, &IrcConnection::messageReceived,
                     &this->connection, [this](auto *msg) {
                         this->onMessageReceived(msg);
                     });
    QObject::connect(&this->connection,
                     &Communi::IrcConnection::privateMessageReceived,
                     &this->connection, [this](auto *msg) {
                         this->parent->privateMessageReceived.invoke(msg);
                     });
    QObject::connect(&this->connection, &Communi::IrcConnection::connected,
                     &this->connection, [this] {
                         this->onConnected();
                     });
    QObject::connect(&this->connection, &Communi::IrcConnection::disconnected,
                     &this->connection, [this] {
                         this->onDisconnected();
                     });
}

void TwitchReadConnectionPoolMulti::Connection::onMessageReceived(
    Communi::IrcMessage *msg)
{
    if (msg->type() == Communi::IrcMessage::Type::Private)
    {
        // We already have a handler for private messages
        return;
    }

    const QString &command = msg->command();

    if (command == "RECONNECT")
    {
        for (const auto &[name, weak] : this->channels)
        {
            if (auto chan = weak.lock())
            {
                chan->addSystemMessage(
                    uiText("Twitch Servers requested us to reconnect, reconnecting"));
            }
        }
        this->markChannelsConnected();
        this->reconnect();
        return;
    }

    // An IRC login is not a successful channel JOIN. Anonymous multi-read
    // connections must preserve their outage until each channel acknowledges.
    if (command == "JOIN" && msg->nick().compare(this->connection.nickName(),
                                                 Qt::CaseInsensitive) == 0)
    {
        this->confirmJoin(msg->parameter(0).mid(1).toLower());
    }

    this->parent->messageReceived.invoke(msg);
}

void TwitchReadConnectionPoolMulti::Connection::confirmJoin(
    const QString &name)
{
    if (this->joinedChannels.contains(name))
    {
        return;
    }
    const auto it = this->channels.find(name);
    if (it != this->channels.end())
    {
        if (auto channel = it->second.lock())
        {
            this->joinedChannels.insert(name);
            this->connection.logEvent(QStringLiteral("channel joined: ") + name);
            const std::array<ChannelPtr, 1> confirmed{channel};
            appendConnectedMessage(confirmed);
        }
    }
}

void TwitchReadConnectionPoolMulti::Connection::reconnect()
{
    this->connection.close();
    TwitchIrcServer::initializeConnection(
        &this->connection, TwitchIrcServer::ConnectionType::Read);
}

void TwitchReadConnectionPoolMulti::Connection::close()
{
    this->connection.close();
}

void TwitchReadConnectionPoolMulti::Connection::onConnected()
{
    std::vector<ChannelPtr> activeChannels;
    activeChannels.reserve(this->channels.size());
    for (const auto &[name, weak] : this->channels)
    {
        if (auto channel = weak.lock())
        {
            activeChannels.push_back(channel);
        }
    }

    // join channels
    for (const auto &channel : activeChannels)
    {
        qCDebug(chatterinoIrc) << "[read] joining" << channel->getName();
        this->connection.sendRaw("JOIN #" + channel->getName());
    }
}

void TwitchReadConnectionPoolMulti::Connection::onDisconnected()
{
    this->joinedChannels.clear();
    for (const auto &[name, weak] : this->channels)
    {
        auto chan = weak.lock();
        if (!chan)
        {
            continue;
        }

        noteTwitchReadDisconnected(*chan);
        chan->markDisconnected();
    }
}

void TwitchReadConnectionPoolMulti::Connection::markChannelsConnected()
{
    for (const auto &[name, weak] : this->channels)
    {
        if (auto chan = weak.lock(); chan && this->joinedChannels.contains(name))
        {
            chan->markConnected();
        }
    }
}

// MARK: Selection

TwitchReadConnectionPool *createTwitchConnectionPool(TwitchIrcServer *parent,
                                                     bool multi)
{
    if (multi)
    {
        return new TwitchReadConnectionPoolMulti(parent);
    }
    return new TwitchReadConnectionPoolSingle(parent);
}

}  // namespace chatterino
