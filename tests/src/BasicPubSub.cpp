// SPDX-FileCopyrightText: 2022 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "mocks/BaseApplication.hpp"
#include "providers/liveupdates/BasicPubSubClient.hpp"
#include "providers/liveupdates/BasicPubSubManager.hpp"
#include "Test.hpp"

#include <QByteArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QtCore/qtestsupport_core.h>

#include <deque>
#include <mutex>
#include <optional>

using namespace chatterino;
using namespace std::chrono_literals;

namespace {

struct DummySubscription {
    int type;
    QString condition;

    bool operator==(const DummySubscription &rhs) const
    {
        return std::tie(this->condition, this->type) ==
               std::tie(rhs.condition, rhs.type);
    }
    bool operator!=(const DummySubscription &rhs) const
    {
        return !(rhs == *this);
    }

    QByteArray encodeSubscribe() const
    {
        QJsonObject root;
        root["op"] = "sub";
        root["type"] = this->type;
        root["condition"] = this->condition;
        return QJsonDocument(root).toJson();
    }
    QByteArray encodeUnsubscribe() const
    {
        QJsonObject root;
        root["op"] = "unsub";
        root["type"] = this->type;
        root["condition"] = this->condition;
        return QJsonDocument(root).toJson();
    }

    friend QDebug &operator<<(QDebug &dbg,
                              const DummySubscription &subscription)
    {
        dbg << "DummySubscription{ condition:" << subscription.condition
            << "type:" << (int)subscription.type << '}';
        return dbg;
    }
};

}  // namespace

namespace std {
template <>
struct hash<DummySubscription> {
    size_t operator()(const DummySubscription &sub) const
    {
        return (size_t)qHash(sub.condition, qHash(sub.type));
    }
};
}  // namespace std

namespace {

class MyManager;
class MyClient : public BasicPubSubClient<DummySubscription, MyClient>
{
public:
    MyClient(MyManager &manager, size_t limit)
        : BasicPubSubClient(limit)
        , manager(manager)
    {
    }

    void onMessage(const QByteArray &msg) /* override */;

private:
    MyManager &manager;
};

class MyManager : public BasicPubSubManager<MyManager, MyClient>
{
public:
    MyManager(QString host, size_t limit = 100,
              LiveUpdateRelayFactory relayFactory = {})
        : BasicPubSubManager(std::move(host), "Test", std::move(relayFactory))
        , limit_(limit)
    {
    }

    std::atomic<int32_t> messagesReceived{0};

    std::optional<QString> popMessage()
    {
        std::lock_guard<std::mutex> guard(this->messageMtx_);
        if (this->messageQueue_.empty())
        {
            return std::nullopt;
        }
        QString front = this->messageQueue_.front();
        this->messageQueue_.pop_front();
        return front;
    }

    void sub(const DummySubscription &sub)
    {
        // We don't track subscriptions in this test
        this->subscribe(sub);
    }

    void unsub(const DummySubscription &sub)
    {
        this->unsubscribe(sub);
    }

    void inspectRoutes()
    {
        for (const auto &entry : this->clients())
        {
            entry.second->sendText("/URL");
            entry.second->sendText("/HEADER x-noctis-key");
        }
    }

    std::shared_ptr<MyClient> makeClient()
    {
        return std::make_shared<MyClient>(*this, this->limit_);
    }

private:
    std::mutex messageMtx_;
    std::deque<QString> messageQueue_;
    size_t limit_;

    friend MyClient;
};

void MyClient::onMessage(const QByteArray &msg)
{
    std::lock_guard<std::mutex> guard(this->manager.messageMtx_);
    this->manager.messagesReceived.fetch_add(1, std::memory_order_acq_rel);
    this->manager.messageQueue_.emplace_back(QString::fromUtf8(msg));
}

}  // namespace

namespace chatterino {
struct BasicPubSubRouteTestAccess {
    static void directUnavailable(MyManager &manager, std::chrono::seconds ago)
    {
        auto &routing = manager.relayRouting_;
        const auto now = LiveUpdateRelayRouting::Clock::now();
        routing.failed(-1, routing.choose(manager.host_, now).generation, now - ago);
    }
    static void recheck(MyManager &manager)
    {
        manager.checkRelayRoutes();
    }
};
}  // namespace chatterino

TEST(BasicPubSub, RelayReturnsToDirectOnlyAfterSuccessfulConnection)
{
    mock::BaseApplication app;
    for (const bool available : {false, true})
    {
        const auto direct = available ? "wss://127.0.0.1:9050/echo?route=direct"
                                      : "wss://127.0.0.1:1/echo?route=direct";
        MyManager manager(direct, 1, [](int) -> std::optional<LiveUpdateRelayDestination> {
            return LiveUpdateRelayDestination{
                {.url = QUrl("wss://127.0.0.1:9050/echo?route=relay"),
                 .headers = {{"X-Noctis-Key", "fixture"}}}, 11};
        });
        BasicPubSubRouteTestAccess::directUnavailable(manager, 0s);
        const DummySubscription sub{1, "keep-me"};
        manager.sub(sub);
        QTest::qWait(450);
        EXPECT_EQ(manager.diag.connectionsOpened, 1);
        EXPECT_EQ(manager.popMessage(), QString::fromUtf8(sub.encodeSubscribe()));
        BasicPubSubRouteTestAccess::directUnavailable(manager, 31s);
        BasicPubSubRouteTestAccess::recheck(manager);
        QTest::qWait(850);
        EXPECT_EQ(manager.diag.connectionsOpened, available ? 2 : 1);
        EXPECT_EQ(manager.diag.connectionsClosed, available ? 1 : 0);
        if (available)
            EXPECT_EQ(manager.popMessage(), QString::fromUtf8(sub.encodeSubscribe()));
        manager.inspectRoutes();
        QTest::qWait(250);
        EXPECT_EQ(manager.popMessage(), available ? QString("/echo?route=direct")
                                                  : QString("/echo?route=relay"));
        EXPECT_EQ(manager.popMessage(), available ? QString() : QString("fixture"));
        EXPECT_FALSE(manager.popMessage());
        manager.stop();
        QCoreApplication::processEvents(QEventLoop::AllEvents);
    }
}

TEST(BasicPubSub, RelayRouteSelection)
{
    const QUrl direct(QStringLiteral("wss://provider.example/events"));
    std::optional<quint64> generation = 11;
    LiveUpdateRelayRouting routing([&](int route) -> std::optional<LiveUpdateRelayDestination> {
        if (!generation)
        {
            return std::nullopt;
        }
        return LiveUpdateRelayDestination{
            {.url = QUrl(QStringLiteral("wss://relay%1.example/events").arg(route)),
             .headers = {{"X-Noctis-Key", "fixture"}},
             .requireHostnameVerification = true},
            *generation};
    });
    const auto now = LiveUpdateRelayRouting::Clock::now();
    const auto initial = routing.choose(direct, now);
    EXPECT_EQ(initial.route, -1);
    EXPECT_TRUE(initial.options.headers.empty());
    routing.failed(-1, initial.generation, now);
    const auto primary = routing.choose(direct, now);
    EXPECT_EQ(primary.route, 0);
    EXPECT_TRUE(primary.options.requireHostnameVerification);
    routing.failed(0, generation, now);
    EXPECT_EQ(routing.choose(direct, now).route, 1);
    routing.failed(1, generation, now);
    const auto ordinary = routing.choose(direct, now);
    EXPECT_EQ(ordinary.route, -1);
    EXPECT_EQ(ordinary.options.url, direct);
    EXPECT_TRUE(ordinary.options.headers.empty());
    EXPECT_EQ(routing.choose(direct, now + 31s).route, -1);
    generation = 12;
    EXPECT_EQ(routing.choose(direct, now).route, 0);
    routing.failed(0, 11, now);  // a stale socket from a previous account
    EXPECT_EQ(routing.choose(direct, now).route, 0);
    generation.reset();
    const auto loggedOut = routing.choose(direct, now);
    EXPECT_EQ(loggedOut.route, -1);
    EXPECT_FALSE(loggedOut.generation.has_value());
    EXPECT_TRUE(loggedOut.options.headers.empty());
}

TEST(BasicPubSub, RelayAccessKeepsHealthyDirectSubscriptions)
{
    mock::BaseApplication app;
    // The sub/unsub fixture has a fixed one-second lifetime. The echo
    // fixture remains open and lets us verify both subscriptions and route
    // headers after each migration.
    const QString host("wss://127.0.0.1:9050/echo?route=direct");
    const QUrl relay("wss://127.0.0.1:9050/echo?route=relay");
    std::optional<quint64> generation;
    MyManager manager(host, 1, [&](int) -> std::optional<LiveUpdateRelayDestination> {
        if (!generation)
        {
            return std::nullopt;
        }
        return LiveUpdateRelayDestination{
            {.url = relay, .headers = {{"X-Noctis-Key", "fixture"}}}, *generation};
    });
    const DummySubscription first{1, "migration-first"};
    const DummySubscription second{2, "migration-second"};
    const auto verify = [&](int opened, bool relayed) {
        EXPECT_EQ(manager.diag.connectionsOpened, opened);
        EXPECT_EQ(manager.diag.connectionsClosed, opened - 2);
        EXPECT_EQ(manager.diag.connectionsFailed, 0);
        manager.inspectRoutes();
        QTest::qWait(250);
        std::vector<QString> messages;
        while (auto msg = manager.popMessage())
        {
            messages.push_back(std::move(*msg));
        }
        EXPECT_EQ(std::ranges::count(messages, QString::fromUtf8(first.encodeSubscribe())), 1);
        EXPECT_EQ(std::ranges::count(messages, QString::fromUtf8(second.encodeSubscribe())), 1);
        EXPECT_EQ(std::ranges::count(messages, relayed ? QStringLiteral("/echo?route=relay")
                                                       : QStringLiteral("/echo?route=direct")), 2);
        EXPECT_EQ(std::ranges::count(messages, relayed ? QString("fixture") : QString()), 2);
        EXPECT_EQ(messages.size(), 6);
    };
    manager.sub(first);
    manager.sub(second);
    QTest::qWait(700);
    verify(2, false);
    generation = 11;
    QTest::qWait(2800);
    EXPECT_EQ(manager.diag.connectionsOpened, 2);
    EXPECT_EQ(manager.diag.connectionsClosed, 0);
    generation.reset();
    QTest::qWait(2800);
    EXPECT_EQ(manager.diag.connectionsOpened, 2);
    EXPECT_EQ(manager.diag.connectionsClosed, 0);
    manager.stop();
    QCoreApplication::processEvents(QEventLoop::AllEvents);
}

TEST(BasicPubSub, SubscriptionCycle)
{
    mock::BaseApplication app;
    const QString host("wss://127.0.0.1:9050/liveupdates/sub-unsub");
    MyManager manager(host);
    manager.sub({1, "foo"});
    QTest::qWait(500);
    ASSERT_EQ(manager.diag.connectionsClosed, 0);
    ASSERT_EQ(manager.diag.connectionsFailed, 0);
    ASSERT_EQ(manager.messagesReceived, 1);

    ASSERT_EQ(manager.popMessage(), QString("ack-sub-1-foo"));

    manager.unsub({1, "foo"});
    QTest::qWait(50);

    ASSERT_EQ(manager.diag.connectionsOpened, 1);
    ASSERT_EQ(manager.diag.connectionsClosed, 0);
    ASSERT_EQ(manager.diag.connectionsFailed, 0);
    ASSERT_EQ(manager.messagesReceived, 2);
    ASSERT_EQ(manager.popMessage(), QString("ack-unsub-1-foo"));

    manager.stop();
    // after exactly one event loop iteration, we should see updated counters
    QCoreApplication::processEvents(QEventLoop::AllEvents);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

    ASSERT_EQ(manager.diag.connectionsOpened, 1);
    ASSERT_EQ(manager.diag.connectionsClosed, 1);
    ASSERT_EQ(manager.diag.connectionsFailed, 0);
    ASSERT_EQ(manager.messagesReceived, 2);
}

TEST(BasicPubSub, SubLimits)
{
    mock::BaseApplication app;
    const QString host("wss://127.0.0.1:9050/liveupdates/sub-unsub");
    MyManager manager(host, 1);
    manager.sub({.type = 1, .condition = "foo"});
    manager.sub({.type = 2, .condition = "foo"});
    manager.sub({.type = 3, .condition = "foo"});
    manager.sub({.type = 4, .condition = "foo"});
    manager.sub({.type = 5, .condition = "foo"});
    QTest::qWait(500);
    ASSERT_EQ(manager.diag.connectionsOpened, 5);
    ASSERT_EQ(manager.diag.connectionsClosed, 0);
    ASSERT_EQ(manager.diag.connectionsFailed, 0);
    ASSERT_EQ(manager.messagesReceived, 5);

    // The messages come from multiple connections, so they're not necessarily
    // in order.
    std::vector<QString> messages;
    for (size_t i = 0; i < 5; i++)
    {
        auto msg = manager.popMessage();
        ASSERT_TRUE(msg.has_value());
        messages.push_back(*std::move(msg));
    }
    std::ranges::sort(messages);
    ASSERT_EQ(messages[0], QString("ack-sub-1-foo"));
    ASSERT_EQ(messages[1], QString("ack-sub-2-foo"));
    ASSERT_EQ(messages[2], QString("ack-sub-3-foo"));
    ASSERT_EQ(messages[3], QString("ack-sub-4-foo"));
    ASSERT_EQ(messages[4], QString("ack-sub-5-foo"));

    manager.stop();
    // after exactly one event loop iteration, we should see updated counters
    QCoreApplication::processEvents(QEventLoop::AllEvents);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

    ASSERT_EQ(manager.diag.connectionsOpened, 5);
    ASSERT_EQ(manager.diag.connectionsClosed, 5);
    ASSERT_EQ(manager.diag.connectionsFailed, 0);
    ASSERT_EQ(manager.messagesReceived, 5);
}
