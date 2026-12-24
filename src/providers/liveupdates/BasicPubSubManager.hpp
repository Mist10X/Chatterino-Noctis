// SPDX-FileCopyrightText: 2022 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include "common/QLogging.hpp"
#include "common/websockets/WebSocketPool.hpp"
#include "providers/liveupdates/BasicPubSubListener.hpp"
#include "providers/liveupdates/Diag.hpp"
#include "providers/liveupdates/RelayRouting.hpp"
#include "util/DebugCount.hpp"
#include "util/ExponentialBackoff.hpp"

#include <QPointer>
#include <QTimer>

#include <algorithm>
#include <chrono>
#include <memory>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace chatterino {

namespace liveupdates {

template <typename Manager, typename Client>
concept IsManager = requires(Manager &manager) {
    { manager.makeClient() } -> std::same_as<std::shared_ptr<Client>>;
};

template <typename Client>
concept IsClient = requires(Client &client, const QByteArray &msg) {
    { client.onOpen() } -> std::same_as<void>;
    { client.onMessage(msg) } -> std::same_as<void>;
    { client.close() } -> std::same_as<void>;
};

}  // namespace liveupdates

template <typename Derived, typename ClientT>
class BasicPubSubManager : public QObject
{
public:
    using Subscription = ClientT::Subscription;
    using Client = ClientT;

    BasicPubSubManager(QString host, QString shortName,
                       LiveUpdateRelayFactory relayFactory = {})
        : pool_(std::make_optional<WebSocketPool>(shortName))
        , host_(std::move(host))
        , relayRouting_(std::move(relayFactory))
    {
        static_assert(liveupdates::IsManager<Derived, Client>);
        static_assert(liveupdates::IsClient<Client>);
        if (this->relayRouting_.enabled())
        {
            QObject::connect(&this->routeTimer_, &QTimer::timeout, this,
                             [this] { this->checkRelayRoutes(); });
            this->routeTimer_.start(2000);
        }
    }

    ~BasicPubSubManager() override
    {
        assert(this->stopping_);
    }

    BasicPubSubManager(const BasicPubSubManager &) = delete;
    BasicPubSubManager(const BasicPubSubManager &&) = delete;
    BasicPubSubManager &operator=(const BasicPubSubManager &) = delete;
    BasicPubSubManager &operator=(const BasicPubSubManager &&) = delete;

    liveupdates::Diag diag;

    void stop()
    {
        if (this->stopping_)
        {
            return;
        }

        this->stopping_ = true;
        this->routeTimer_.stop();
        this->pool_.reset();
    }

protected:
    void unsubscribe(const Subscription &subscription)
    {
        assertInGuiThread();

        const auto removed = std::erase(this->pendingSubscriptions_, subscription);
        if (removed)
        {
            DebugCount::decrease(DebugObject::LiveUpdatesSubscriptionBacklog,
                                 static_cast<int64_t>(removed));
        }
        for (auto &client : this->clients_)
        {
            if (client.second->unsubscribe(subscription))
            {
                return;
            }
        }
    }

    void subscribe(const Subscription &subscription)
    {
        assertInGuiThread();

        if (this->isSubscribed(subscription) || this->trySubscribe(subscription))
        {
            return;
        }

        if (std::ranges::find(this->pendingSubscriptions_, subscription) !=
            this->pendingSubscriptions_.end())
        {
            return;
        }
        this->pendingSubscriptions_.emplace_back(subscription);
        DebugCount::increase(DebugObject::LiveUpdatesSubscriptionBacklog);
        this->addClient();
    }

    const std::unordered_map<size_t, std::shared_ptr<Client>> &clients() const
    {
        return this->clients_;
    }

private:
    Derived *derived()
    {
        return static_cast<Derived *>(this);
    }

    void onConnectionOpen(size_t id)
    {
        assertInGuiThread();

        auto *client = this->resolve(id);
        if (client == nullptr)
        {
            qCWarning(chatterinoLiveupdates)
                << "Ignoring open event for unknown client:" << id;
            return;
        }

        DebugCount::increase(DebugObject::LiveUpdatesConnection);
        if (this->addingClient_ == id)
        {
            this->addingClient_.reset();
        }
        this->diag.connectionsOpened.fetch_add(1, std::memory_order_acq_rel);

        this->connectBackoff_.reset();

        client->onOpen();
        if (this->isClosing(id))
        {
            return;
        }
        // Open the direct connection first. Subscriptions stay on the
        // working relay until its close callback migrates them exactly once.
        if (auto route = this->socketRoutes_.find(id);
            route != this->socketRoutes_.end() && route->second.replaces)
        {
            const auto previous = *route->second.replaces;
            route->second.replaces.reset();
            auto old = this->socketRoutes_.find(previous);
            if (old != this->socketRoutes_.end() && !old->second.closing &&
                old->second.route >= 0)
            {
                old->second.intentional = true;
                old->second.closing = true;
                this->resolve(previous)->close();
            }
            this->nextRecovery_ = LiveUpdateRelayRouting::Clock::now() +
                                  std::chrono::seconds(30);
        }
        auto pendingSubsToTake = std::min(this->pendingSubscriptions_.size(),
                                          client->maxSubscriptions);

        qCDebug(chatterinoLiveupdates)
            << "LiveUpdate connection opened, subscribing to"
            << pendingSubsToTake << "subscriptions!";

        while (pendingSubsToTake > 0 && !this->pendingSubscriptions_.empty())
        {
            const auto last = std::move(this->pendingSubscriptions_.back());
            this->pendingSubscriptions_.pop_back();
            if (this->isSubscribed(last))
            {
                DebugCount::decrease(DebugObject::LiveUpdatesSubscriptionBacklog);
                continue;
            }

            if (!client->subscribe(last))
            {
                qCDebug(chatterinoLiveupdates)
                    << "Failed to subscribe to" << last << "on new client.";
                this->pendingSubscriptions_.emplace_back(std::move(last));
                break;
            }
            DebugCount::decrease(DebugObject::LiveUpdatesSubscriptionBacklog);
            pendingSubsToTake--;
        }

        if (!this->pendingSubscriptions_.empty())
        {
            qCDebug(chatterinoLiveupdates)
                << "Adding another client for "
                << this->pendingSubscriptions_.size() << "subs";
            this->addClient();
        }
    }

    void onConnectionClose(size_t id)
    {
        assertInGuiThread();

        auto it = this->clients_.find(id);
        if (it == this->clients_.end())
        {
            qCWarning(chatterinoLiveupdates) << "Unknown client:" << id;
            return;
        }

        if (this->addingClient_ == id)
        {
            this->addingClient_.reset();
        }

        DebugCount::decrease(DebugObject::LiveUpdatesConnection);
        qCDebug(chatterinoLiveupdates) << "Connection" << id << "closed";

        auto subs = std::exchange(it->second->subscriptions_, {});
        bool wasOpen = it->second->isOpen();
        if (auto state = this->socketRoutes_.find(id); state != this->socketRoutes_.end())
        {
            if (!state->second.intentional && (!wasOpen || state->second.route >= 0))
            {
                this->relayRouting_.failed(state->second.route,
                                           state->second.generation);
            }
            this->socketRoutes_.erase(state);
        }

        if (wasOpen)
        {
            this->diag.connectionsClosed.fetch_add(1,
                                                   std::memory_order::relaxed);
        }
        else
        {
            this->diag.connectionsFailed.fetch_add(1,
                                                   std::memory_order::relaxed);
        }

        this->clients_.erase(it);
        if (this->stopping_)
        {
            return;
        }

        if (!wasOpen)
        {
            qCWarning(chatterinoLiveupdates)
                << "Retrying after" << id << "failed";
            auto nSubs = subs.size();
            DebugCount::increase(DebugObject::LiveUpdatesSubscriptionBacklog,
                                 static_cast<int64_t>(nSubs));
            this->pendingSubscriptions_.insert(
                this->pendingSubscriptions_.end(),
                std::make_move_iterator(subs.begin()),
                std::make_move_iterator(subs.end()));

            QTimer::singleShot(this->connectBackoff_.next(), this, [this] {
                this->addClient();
            });
            return;
        }

        for (const auto &sub : subs)
        {
            this->subscribe(sub);
        }
        this->addClient();
    }

    void addClient(std::optional<size_t> replaces = std::nullopt)
    {
        assertInGuiThread();

        if (this->addingClient_ || !this->pool_ ||
            (!replaces && this->pendingSubscriptions_.empty()))
        {
            return;
        }

        qCDebug(chatterinoLiveupdates) << "Adding an additional client";

        auto choice = this->relayRouting_.choose(this->host_);
        if (replaces && choice.route >= 0) return;
        auto id = this->nextId_++;
        this->addingClient_ = id;
        auto client = this->derived()->makeClient();
        if (this->relayRouting_.enabled())
        {
            this->socketRoutes_.emplace(id, SocketRoute{
                choice.route, choice.generation,
                LiveUpdateRelayRouting::Clock::now(), replaces});
        }
        auto hdl = this->pool_->createSocket(
            std::move(choice.options),
            std::make_unique<BasicPubSubListener<Derived>>(
                std::weak_ptr{client}, this->derived(), id));
        client->ws_ = std::move(hdl);
        this->clients_.emplace(id, std::move(client));
    }

    void checkRelayRoutes()
    {
        if (this->stopping_)
        {
            return;
        }
        const auto now = LiveUpdateRelayRouting::Clock::now();
        auto desired = this->relayRouting_.choose(this->host_, now);
        std::optional<size_t> recover;
        for (auto &[id, state] : this->socketRoutes_)
        {
            auto *client = this->resolve(id);
            if (!client || state.closing)
            {
                continue;
            }
            const bool generationChanged = state.route >= 0 &&
                                           state.generation != desired.generation;
            if (generationChanged)
            {
                state.intentional = true;
                state.closing = true;
                client->close();
                continue;
            }
            if (state.route >= 0 && desired.route < 0 && client->isOpen() &&
                !this->addingClient_ && now >= this->nextRecovery_)
            {
                recover = id;
            }
            // Bound handshakes when a fallback is available.
            if ((state.route >= 0 || desired.generation) && !client->isOpen() &&
                LiveUpdateRelayRouting::Clock::now() - state.startedAt >
                    std::chrono::seconds(12))
            {
                state.closing = true;
                client->close();
            }
        }
        if (recover)
        {
            // A blocked provider should not cause periodic loss of the relay.
            this->nextRecovery_ = now + std::chrono::minutes(5);
            this->addClient(recover);
        }
    }

    bool trySubscribe(const Subscription &subscription)
    {
        for (auto &client : this->clients_)
        {
            const auto route = this->socketRoutes_.find(client.first);
            if (route != this->socketRoutes_.end() && route->second.replaces)
                continue;
            if (!this->isClosing(client.first) &&
                client.second->subscribe(subscription))
            {
                return true;
            }
        }
        return false;
    }

    bool isClosing(size_t id) const
    {
        const auto it = this->socketRoutes_.find(id);
        return it != this->socketRoutes_.end() && it->second.closing;
    }

    bool isSubscribed(const Subscription &subscription) const
    {
        return std::ranges::any_of(this->clients_, [&](const auto &c) {
            return c.second->isSubscribed(subscription);
        });
    }

    Client *resolve(size_t id)
    {
        auto it = this->clients_.find(id);
        if (it == this->clients_.end())
        {
            return nullptr;
        }
        return it->second.get();
    }

    std::vector<Subscription> pendingSubscriptions_;
    ExponentialBackoff<5> connectBackoff_{std::chrono::milliseconds(1000)};

    std::optional<WebSocketPool> pool_;
    std::unordered_map<size_t, std::shared_ptr<Client>> clients_;

    const QString host_;
    struct SocketRoute {
        int route;
        std::optional<quint64> generation;
        LiveUpdateRelayRouting::Clock::time_point startedAt;
        std::optional<size_t> replaces;
        bool intentional = false;
        bool closing = false;
    };
    LiveUpdateRelayRouting relayRouting_;
    std::unordered_map<size_t, SocketRoute> socketRoutes_;
    QTimer routeTimer_;
    LiveUpdateRelayRouting::Clock::time_point nextRecovery_{};

    size_t nextId_ = 0;

    bool stopping_ = false;
    std::optional<size_t> addingClient_;

    friend BasicPubSubListener<Derived>;
    friend struct BasicPubSubRouteTestAccess;
};

}  // namespace chatterino
