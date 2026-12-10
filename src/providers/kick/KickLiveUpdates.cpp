#include "providers/kick/KickLiveUpdates.hpp"

#include "common/FlagsEnum.hpp"
#include "common/network/NetworkRequest.hpp"
#include "common/network/NetworkResult.hpp"
#include "common/QLogging.hpp"
#include "debug/AssertInGuiThread.hpp"
#include "providers/kick/ws/KickCentrifugoManager.hpp"
#include "providers/kick/ws/KickPusherManager.hpp"
#include "providers/kick/ws/KickWebSocketManager.hpp"
#include "singletons/Settings.hpp"

#include <algorithm>
#include <boost/unordered/unordered_flat_set.hpp>
#include <QJsonArray>
#include <QTimer>
#include <QUrl>

using namespace Qt::Literals;

namespace chatterino {

namespace {

constexpr int NEGOTIATION_TIMEOUT_MS = 10000;
constexpr int INITIAL_RETRY_DELAY_MS = 2000;
constexpr int MAX_RETRY_DELAY_MS = 30000;

FlagsEnum<KickConnectionPreference> requestedTransports()
{
    const auto preference = getSettings()->kickConnectionPreference.getEnum();
    if (preference == KickConnectionPreference::Default)
    {
        return KickConnectionPreference::Any;
    }
    return preference;
}

bool isPusherCredential(QStringView credential)
{
    return !credential.isEmpty() &&
           std::ranges::all_of(credential, [](QChar c) {
               return c == u'_' || c == u'-' || c == u'+' ||
                      c.isLetterOrNumber();
           });
}

std::unique_ptr<KickWebSocketManager> makeNegotiatedManager(
    const QJsonObject &connection, FlagsEnum<KickConnectionPreference> requested,
    const QString &clientID)
{
    const auto provider = connection["provider"_L1].toString();
    const auto credentials = connection["credentials"_L1].toObject();
    if (provider == u"pusher" && requested.has(KickConnectionPreference::Pusher))
    {
        const auto appKey = credentials["app_key"_L1].toString();
        const auto cluster = credentials["cluster"_L1].toString();
        if (isPusherCredential(appKey) && isPusherCredential(cluster))
        {
            return std::make_unique<KickPusherManager>(appKey, cluster);
        }
    }

    if (provider == u"centrifugo" &&
        requested.has(KickConnectionPreference::Centrifugo))
    {
        const auto endpoint = credentials["url"_L1].toString();
        const QUrl url(endpoint, QUrl::StrictMode);
        if (url.isValid() && url.scheme() == u"wss" &&
            url.host().endsWith(".kick.com"_L1, Qt::CaseInsensitive) &&
            url.userInfo().isEmpty())
        {
            return std::make_unique<KickCentrifugoManager>(endpoint, clientID);
        }
    }

    return nullptr;
}

}  // namespace

class KickLiveUpdatesPrivate
    : public std::enable_shared_from_this<KickLiveUpdatesPrivate>
{
public:
    KickLiveUpdatesPrivate();

    std::unique_ptr<KickWebSocketManager> manager;
    boost::unordered_flat_set<std::pair<uint64_t, uint64_t>> backlog;
    bool requestInProgress = false;
    int retryDelayMs = INITIAL_RETRY_DELAY_MS;

    QString clientID;

    bool hasManagerOrFetch();

    void flushBacklog();
    void negotiationFailed();

    void joinImpl(uint64_t roomID, uint64_t channelID);
    void partImpl(uint64_t roomID, uint64_t channelID);

private:
    friend KickLiveUpdates;
};

KickLiveUpdatesPrivate::KickLiveUpdatesPrivate()
    : clientID(QUuid::createUuid().toString(QUuid::WithoutBraces))
{
}

bool KickLiveUpdatesPrivate::hasManagerOrFetch()
{
    assertInGuiThread();

    if (this->manager)
    {
        return true;
    }
    if (!this->requestInProgress)
    {
        this->requestInProgress = true;

        const auto pref = requestedTransports();
        QJsonArray accepted;
        if (pref.has(KickConnectionPreference::Pusher))
        {
            accepted.append(QJsonObject{{"provider"_L1, "pusher"_L1}});
        }
        if (pref.has(KickConnectionPreference::Centrifugo))
        {
            accepted.append(QJsonObject{{"provider"_L1, "centrifugo"_L1}});
        }

        // FIXME: Is it okay to just pass `1` here? It doesn't really depend on
        // the channel, but maybe Kick does some load balancing based on it.
        NetworkRequest(
            u"https://web.kick.com/api/v1/realtime/channels/1/chat/connection"_s,
            NetworkRequestType::Post)
            .json(QJsonObject{
                {
                    "client"_L1,
                    QJsonObject{
                        {"id"_L1, this->clientID},
                        {"type"_L1, "web"_L1},
                    },
                },
                {
                    "capabilities"_L1,
                    QJsonObject{{"accepted_providers"_L1, accepted}},
                },
            })
            .timeout(NEGOTIATION_TIMEOUT_MS)
            .onSuccess([weak = this->weak_from_this(),
                        pref](const NetworkResult &res) {
                auto self = weak.lock();
                if (!self)
                {
                    return;
                }

                const auto json = res.parseJson();
                const auto connections =
                    json["data"_L1]["connections"_L1].toArray();
                for (const auto candidate : connections)
                {
                    self->manager = makeNegotiatedManager(candidate.toObject(),
                                                           pref, self->clientID);
                    if (self->manager)
                    {
                        qCDebug(chatterinoKick)
                            << "Using Kick transport"
                            << candidate.toObject()["provider"_L1].toString();
                        self->flushBacklog();
                        return;
                    }
                }

                qCWarning(chatterinoKick)
                    << "Kick did not return valid credentials for a requested transport";
                self->negotiationFailed();
            })
            .onError([weak = this->weak_from_this()](const NetworkResult &res) {
                auto self = weak.lock();
                if (!self)
                {
                    return;
                }
                qCWarning(chatterinoKick)
                    << "Failed to request Kick connection"
                    << res.formatError();
                self->negotiationFailed();
            })
            .execute();
    }

    return false;
}

void KickLiveUpdatesPrivate::negotiationFailed()
{
    if (this->backlog.empty())
    {
        this->requestInProgress = false;
        this->retryDelayMs = INITIAL_RETRY_DELAY_MS;
        return;
    }

    // One retry for all pending room joins. A disconnected route should not
    // pin the client to a transport whose credentials were never negotiated.
    const auto delay = this->retryDelayMs;
    this->retryDelayMs = std::min(delay * 2, MAX_RETRY_DELAY_MS);
    QTimer::singleShot(delay, [weak = this->weak_from_this()] {
        if (auto self = weak.lock())
        {
            self->requestInProgress = false;
            if (self->backlog.empty())
            {
                self->retryDelayMs = INITIAL_RETRY_DELAY_MS;
                return;
            }
            self->hasManagerOrFetch();
        }
    });
}

void KickLiveUpdatesPrivate::flushBacklog()
{
    assertInGuiThread();
    this->requestInProgress = false;
    this->retryDelayMs = INITIAL_RETRY_DELAY_MS;
    if (!this->manager)
    {
        assert(false);
        return;
    }
    auto backlog = std::exchange(this->backlog, {});
    for (const auto [roomID, channelID] : backlog)
    {
        this->joinImpl(roomID, channelID);
    }
    assert(this->backlog.empty());
}

void KickLiveUpdatesPrivate::joinImpl(uint64_t roomID, uint64_t channelID)
{
    if (!this->hasManagerOrFetch())
    {
        this->backlog.insert({roomID, channelID});
        return;
    }
    this->manager->joinChannel(u"chatroom_" % QString::number(roomID));
    this->manager->joinChannel(u"chatrooms." % QString::number(roomID));
    this->manager->joinChannel(u"chatrooms." % QString::number(roomID) %
                               u".v2");
    this->manager->joinChannel(u"channel." % QString::number(channelID));
    this->manager->joinChannel(u"channel_" % QString::number(channelID));
    this->manager->joinChannel(u"predictions-channel-" %
                               QString::number(channelID));
}

void KickLiveUpdatesPrivate::partImpl(uint64_t roomID, uint64_t channelID)
{
    if (!this->manager)
    {
        this->backlog.erase({roomID, channelID});
        return;
    }
    this->manager->partChannel(u"chatroom_" % QString::number(roomID));
    this->manager->partChannel(u"chatrooms." % QString::number(roomID));
    this->manager->partChannel(u"chatrooms." % QString::number(roomID) %
                               u".v2");
    this->manager->partChannel(u"channel." % QString::number(channelID));
    this->manager->partChannel(u"channel_" % QString::number(channelID));
    this->manager->partChannel(u"predictions-channel-" %
                               QString::number(channelID));
}

KickLiveUpdates::KickLiveUpdates()
    : private_(std::make_shared<KickLiveUpdatesPrivate>())
{
}
KickLiveUpdates::~KickLiveUpdates() = default;

void KickLiveUpdates::joinRoom(uint64_t roomID, uint64_t channelID)
{
    this->private_->joinImpl(roomID, channelID);
}

void KickLiveUpdates::leaveRoom(uint64_t roomID, uint64_t channelID)
{
    this->private_->partImpl(roomID, channelID);
}

}  // namespace chatterino
