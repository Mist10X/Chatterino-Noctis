// SPDX-FileCopyrightText: 2022 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "providers/seventv/SeventvEventAPI.hpp"
#include "providers/seventv/SeventvEmotes.hpp"
#include "providers/seventv/SeventvRecent.hpp"
#include "providers/seventv/SeventvPaintLookupQueue.hpp"
#include "providers/seventv/SeventvPersonalEmotes.hpp"

#include "common/network/DirectFirstPolicy.hpp"
#include "common/network/RetryAfterDelay.hpp"
#include "common/network/SeventvRelayMedia.hpp"
#include "mocks/BaseApplication.hpp"
#include "messages/Emote.hpp"
#include "messages/Image.hpp"
#include "providers/liveupdates/Diag.hpp"
#include "providers/seventv/eventapi/Client.hpp"
#include "providers/seventv/SeventvCacheWriter.hpp"
#include "providers/seventv/eventapi/Dispatch.hpp"
#include "providers/seventv/eventapi/Message.hpp"
#include "Test.hpp"

#include <QFile>
#include <QString>
#include <QTemporaryDir>
#include <QThread>
#include <QtCore/qtestsupport_core.h>

#include <optional>

using namespace chatterino;
using namespace chatterino::seventv::eventapi;
using namespace std::chrono_literals;

TEST(SeventvReadPolicy, OneLostPaintDoesNotRouteOtherReadsThroughTheServer)
{
    noctis::DirectRouteCooldown routes;
    const auto paint = routes.key(QUrl("https://7tv.io/v3/gql"));
    const auto url = QUrl("https://7tv.io/v3/users/twitch/10");
    const auto set = routes.key(QUrl("https://7tv.io/v3/emote-sets/global"));
    const auto channel = routes.key(url);
    const auto chatter = routes.key(url, true);
    EXPECT_NE(paint, channel);
    EXPECT_NE(channel, chatter);
    EXPECT_NE(channel, set);
    EXPECT_EQ(channel, routes.key(QUrl("https://7tv.io/v3/users/twitch/2222")));
    ASSERT_TRUE(routes.shouldTry(paint, 100, 1));
    routes.failed(paint, 100, 1);
    EXPECT_TRUE(routes.shouldTry(paint, 101, 1));
    routes.failed(paint, 200, 1);
    EXPECT_FALSE(routes.shouldTry(paint, 201, 1));
    EXPECT_TRUE(routes.shouldTry(channel, 201, 1));
    EXPECT_TRUE(routes.shouldTry(chatter, 201, 1));
    EXPECT_TRUE(routes.shouldTry(set, 201, 1));
    routes.failed(paint, 5000, 1);  // late completion must not extend cooldown
    EXPECT_TRUE(routes.shouldTry(paint, 10200, 1));
    EXPECT_FALSE(routes.shouldTry(paint, 10200, 1));
    routes.reached(paint, 1);
    EXPECT_TRUE(routes.shouldTry(paint, 10201, 1));
}

TEST(SeventvReadPolicy, WorkingCdnAndNetworkChangesResetIsolatedFailures)
{
    noctis::DirectRouteCooldown routes;
    const auto emote = routes.key(QUrl("https://cdn.7tv.app/emote/abc/2x.webp"));
    const auto badge = routes.key(QUrl("https://cdn.7tv.app/badge/xyz/3x.webp"));
    EXPECT_NE(emote, badge);
    ASSERT_TRUE(routes.shouldTry(emote, 1, 1));
    routes.failed(emote, 10, 1);
    routes.failed(emote, 8500, 1);
    EXPECT_TRUE(routes.shouldTry(emote, 8501, 1));
    for (int i = 0; i < 50; ++i)
    {
        routes.reached(emote, 1);
        routes.failed(emote, 8600 + i, 1);
        EXPECT_TRUE(routes.shouldTry(emote, 8600 + i, 1));
    }
    routes.failed(emote, 8750, 1);
    EXPECT_FALSE(routes.shouldTry(emote, 8751, 1));
    EXPECT_TRUE(routes.shouldTry(badge, 8751, 1));
    EXPECT_TRUE(routes.shouldTry(emote, 8751, 2));
    routes.failed(emote, 8752, 1);
    routes.failed(emote, 8753, 2);
    EXPECT_TRUE(routes.shouldTry(emote, 8754, 2));
}

TEST(SeventvReadPolicy, InterruptedImageAndBackoff)
{
    using E = QNetworkReply;
    EXPECT_TRUE(noctis::interruptedDownload(200, E::RemoteHostClosedError));
    EXPECT_TRUE(noctis::interruptedDownload(200, E::ProtocolFailure));
    EXPECT_FALSE(noctis::interruptedDownload(200, E::NoError));
    EXPECT_FALSE(noctis::interruptedDownload(200, E::OperationCanceledError));
    for (int code : {401, 403, 404, 429})
    {
        EXPECT_FALSE(noctis::interruptedDownload(code, E::RemoteHostClosedError));
        EXPECT_FALSE(noctis::directTransportUnavailable(code, E::RemoteHostClosedError));
    }
    const QUrl cdn("https://cdn.7tv.app/emote/0123456789abcdef01234567/2x.webp");
    EXPECT_TRUE(noctis::retrySevenTVDecode(cdn, 200));
    EXPECT_FALSE(noctis::retrySevenTVDecode(cdn, 404));
    EXPECT_FALSE(noctis::retrySevenTVDecode(QUrl("https://example.test/invalid.webp"), 200));
    EXPECT_EQ(noctis::channelEmoteRetryMs(""), 2000);
    EXPECT_EQ(noctis::channelEmoteRetryMs("60"), 60000);
    EXPECT_EQ(noctis::channelEmoteRetryMs("1"), 2000);
    EXPECT_EQ(noctis::channelEmoteRetryMs("121"), -1);
    EXPECT_EQ(noctis::channelEmoteRetryMs("Wed, 21 Oct 2099 07:28:00 GMT"), -1);
}

TEST(SeventvCacheWriter, SerializesSnapshotsOffGuiAndDrainsLastWrite)
{
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const auto path = dir.filePath("seven.json");
    auto &writer = seventv::CacheWriter::instance();
    const auto caller = QThread::currentThreadId();
    QJsonObject snapshot{{"version", 1}};
    writer.save(path, [snapshot] { return snapshot; });
    snapshot["version"] = 2;
    writer.save(path, [snapshot, caller] {
        auto result = snapshot;
        result["worker"] = QThread::currentThreadId() != caller;
        return result;
    });
    snapshot["version"] = 3;
    writer.drain();
    QFile file(path);
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    const auto saved = QJsonDocument::fromJson(file.readAll()).object();
    EXPECT_EQ(saved.value("version").toInt(), 2);
    EXPECT_TRUE(saved.value("worker").toBool());
}

TEST(SeventvEventAPI, CachedChannelIdentityRestoresExactSubscription)
{
    const QJsonObject json{
        {"user", QJsonObject{{"id","seven-user"},{"connections",QJsonArray{
            QJsonObject{{"platform","KICK"},{"id","888"}},
            QJsonObject{{"platform","TWITCH"},{"id","123"}},
            QJsonObject{{"platform","TWITCH"},{"id","456"}}}}}},
        {"emote_set", QJsonObject{{"id","seven-set"},{"emotes",QJsonArray{}}}}
    };
    const auto info = SeventvEmotes::twitchChannelInfo(json, "456");
    EXPECT_EQ(info.userID, QStringLiteral("seven-user"));
    EXPECT_EQ(info.emoteSetID, QStringLiteral("seven-set"));
    EXPECT_EQ(info.twitchConnectionIndex, 2u);
}

TEST(SeventvEventAPI, IncompleteLiveUpdateRequestsSnapshot)
{
    SeventvEventAPI api(QStringLiteral("wss://127.0.0.1:9050"));
    Client client(api, 25s);
    QString requested;
    int adds = 0;
    auto refresh = api.signals_.emoteSetNeedsRefresh.connect([&](const QString &id) {
        requested = id;
    });
    auto add = api.signals_.emoteAdded.connect([&](const auto &) { ++adds; });
    client.onMessage(R"({"op":0,"d":{"type":"emote_set.update","body":{"id":"set-that-changed","pushed":[{"key":"emotes","value":{"id":"new-id","name":"hero"}}]}}})");
    EXPECT_EQ(requested, QStringLiteral("set-that-changed"));
    EXPECT_EQ(adds, 0);
}

TEST(SeventvEventAPI, MissingCreatorDoesNotDelayNewEmote)
{
    mock::BaseApplication app;
    SeventvEventAPI api(QStringLiteral("wss://127.0.0.1:9050"));
    Client client(api, 25s);
    Atomic<std::shared_ptr<const EmoteMap>> map(std::make_shared<EmoteMap>());
    int refreshes = 0;
    auto refresh = api.signals_.emoteSetNeedsRefresh.connect([&](const QString &) { ++refreshes; });
    auto add = api.signals_.emoteAdded.connect([&](const auto &dispatch) {
        EXPECT_TRUE(SeventvEmotes::addEmote(map, dispatch).has_value());
    });
    client.onMessage(R"({"op":0,"d":{"type":"emote_set.update","body":{"id":"fixture","pushed":[{"key":"emotes","value":{"id":"123","name":"shy","data":{"name":"original","listed":true,"host":{"url":"//cdn.7tv.app/emote/123","files":[{"format":"WEBP","name":"1x.webp","width":32,"height":32}]}}}}]}}})");
    EXPECT_EQ(refreshes, 0);
    const auto current = map.get();
    ASSERT_EQ(current->size(), 1u);
    EXPECT_EQ(current->begin()->second->name.string, "shy");
    chatterino::Message line;
    line.serverReceivedTime = QDateTime::currentDateTimeUtc();
    line.id = "kept";
    line.userID = "7";
    line.messageText = "shy";
    line.elements.emplace_back(std::make_unique<TextElement>("shy", MessageElementFlag::Text));
    const auto resolve = [&](int seconds) {
        return seventv::detail::resolveLateEmotes(line, *current,
                                                 line.serverReceivedTime.addSecs(seconds), 20000);
    };
    auto fixed = resolve(3);
    ASSERT_TRUE(fixed);
    EXPECT_EQ(fixed->id, line.id);
    EXPECT_EQ(fixed->messageText, line.messageText);
    EXPECT_EQ(fixed->elements.front()->type(), EmoteElement::TYPE);
    EXPECT_EQ(line.elements.front()->type(), TextElement::TYPE);
    EXPECT_FALSE(resolve(21));
    chatterino::Message mixed;
    mixed.id = "same-message";
    mixed.userID = "7";
    mixed.serverReceivedTime = line.serverReceivedTime;
    mixed.messageText = "well shy shy ok notshy";
    auto plain = std::make_unique<TextElement>(mixed.messageText, MessageElementFlag::Text);
    plain->setTrailingSpace(false);
    mixed.elements.emplace_back(std::move(plain));
    const auto late = mixed.serverReceivedTime.addSecs(45);
    auto repaired = seventv::detail::resolveLateEmotes(mixed, *current, late);
    ASSERT_TRUE(repaired);
    EXPECT_EQ(repaired->id, mixed.id);
    EXPECT_EQ(repaired->messageText, mixed.messageText);
    ASSERT_EQ(repaired->elements.size(), 4u);
    EXPECT_EQ(repaired->elements[0]->type(), TextElement::TYPE);
    EXPECT_EQ(repaired->elements[1]->type(), EmoteElement::TYPE);
    EXPECT_EQ(repaired->elements[2]->type(), EmoteElement::TYPE);
    EXPECT_EQ(repaired->elements[3]->type(), TextElement::TYPE);
    EXPECT_FALSE(repaired->elements[3]->hasTrailingSpace());
    EXPECT_FALSE(seventv::detail::resolveLateEmotes(*repaired, *current, late));
    EXPECT_FALSE(seventv::detail::resolveLateEmotes(mixed, *current, late.addSecs(46)));
    mixed.flags.set(MessageFlag::Disabled);
    EXPECT_FALSE(seventv::detail::resolveLateEmotes(mixed, *current, late));
    mixed.flags.unset(MessageFlag::Disabled);
    mixed.elements[0]->setLink({Link::UserInfo, "shy"});
    EXPECT_FALSE(seventv::detail::resolveLateEmotes(mixed, *current, late));
    line.messageText = "notshy"; // a suffix is not a stand-alone code
    EXPECT_FALSE(resolve(3));
    line.messageText = "shy";
    line.flags.set(MessageFlag::RecentMessage);
    EXPECT_FALSE(resolve(3));
    line.flags.unset(MessageFlag::RecentMessage);
    line.elements.front()->setLink({Link::UserInfo, "shy"});
    EXPECT_FALSE(resolve(3));

    client.onMessage(R"({"op":0,"d":{"type":"emote_set.update","body":{"id":"fixture","pushed":[{"key":"emotes","value":{"id":"124","name":"missing","data":{"name":"missing","owner":{},"host":{"files":[]}}}}]}}})");
    EXPECT_EQ(refreshes, 1);
    EXPECT_EQ(map.get()->size(), 1u);
}

TEST(SeventvEventAPI, SnapshotDetectsOnlyActualMapChanges)
{
    auto emote = [](const QString &name, const QString &id) {
        auto value = std::make_shared<Emote>();
        value->name = EmoteName{name}; value->id = EmoteId{id};
        return value;
    };
    EmoteMap previous, current;
    previous[EmoteName{"old"}] = emote("old","1");
    previous[EmoteName{"unchanged"}] = emote("unchanged","2");
    current[EmoteName{"hero"}] = emote("hero","3");
    current[EmoteName{"unchanged"}] = emote("unchanged","2");
    const auto changes = seventv::detail::diffEmotes(previous,current);
    ASSERT_EQ(changes.added.size(),1u);
    ASSERT_EQ(changes.removed.size(),1u);
    EXPECT_EQ(changes.added.front()->name.string,QStringLiteral("hero"));
    EXPECT_EQ(changes.removed.front()->name.string,QStringLiteral("old"));
    EXPECT_EQ(changes.removed.front(), previous.at(EmoteName{"old"}));
    const auto none = seventv::detail::diffEmotes(current,current);
    EXPECT_TRUE(none.added.empty());
    EXPECT_TRUE(none.removed.empty());
}

TEST(SeventvEventAPI, FailedImageDoesNotRemoveEmoteFromSnapshot)
{
    mock::BaseApplication app;
    const QJsonObject file{{"name", "1x.webp"}, {"format", "WEBP"},
                           {"width", 32}, {"height", 24}};
    const QJsonObject host{{"url", "//cdn.7tv.app/emote/fixture-id"},
                           {"files", QJsonArray{file}}};
    const QJsonObject data{{"name", "scared"}, {"listed", true}, {"host", host}};
    const QJsonArray rows{QJsonObject{{"name", "scared"}, {"id", "fixture-id"}, {"data", data}}};
    constexpr auto kind = SeventvEmoteSetKind::Channel;
    const auto previous = seventv::detail::parseEmotes(rows, kind);
    ASSERT_EQ(previous.size(), 1u);
    const auto image = previous.begin()->second->images.getImage1();
    // Simulate an empty decode result on the shared image without fetching a CDN file.
    chatterino::detail::assignFrames(image, {});
    ASSERT_TRUE(QTest::qWaitFor([&] { return image->isEmpty(); }, 5000));

    const auto refreshed = seventv::detail::parseEmotes(rows, kind);
    ASSERT_EQ(refreshed.size(), 1u);
    const auto changes = seventv::detail::diffEmotes(previous, refreshed);
    EXPECT_TRUE(changes.added.empty());
    EXPECT_TRUE(changes.removed.empty());
    const auto removed = seventv::detail::diffEmotes(previous, {});
    ASSERT_EQ(removed.removed.size(), 1u);
}

TEST(SeventvEventAPI, OnlyUnthrottledCdnGatewayErrorsCanUseMediaRelay)
{
    using noctis::seventvMediaGatewayUnavailable;
    const QUrl cdn("https://cdn.7tv.app/emote/0123456789abcdef01234567/1x.webp");
    for (const int status : {408, 502, 503, 504})
    {
        EXPECT_TRUE(seventvMediaGatewayUnavailable(cdn, status, false));
        EXPECT_FALSE(seventvMediaGatewayUnavailable(cdn, status, true));
    }
    for (const int status : {200, 400, 401, 403, 404, 429})
    {
        EXPECT_FALSE(seventvMediaGatewayUnavailable(cdn, status, false));
    }
    EXPECT_FALSE(seventvMediaGatewayUnavailable(QUrl("https://7tv.io/v3/emote-sets/global"), 503, false));
}

TEST(SeventvPersonalSnapshot, ReloadsExistingSetAndRemovesOldEmotes)
{
    mock::BaseApplication app;
    app.settings.enableSevenTVPersonalEmotes=true;
    SeventvPersonalEmotes personal;
    const auto make=[](QString name){
        auto emote=std::make_shared<Emote>();
        emote->name=EmoteName{name}; emote->id=EmoteId{name};
        EmoteMap map;map.emplace(emote->name,emote);return map;
    };
    const auto snapshot=[&](const QString &id,EmoteMap emotes){
        const auto userRevision=personal.beginTwitchSnapshot("42");
        const auto setRevision=id.isEmpty()?0:personal.beginSetSnapshot(id);
        return personal.applyTwitchSnapshot("42",userRevision,id,setRevision,std::move(emotes));
    };
    ASSERT_TRUE(snapshot("set",make("old")).applied);
    EXPECT_TRUE(personal.getEmoteForTwitchUser("42",EmoteName{"old"}));
    auto changed=snapshot("set",make("200"));
    ASSERT_TRUE(changed.applied && changed.changed);
    EXPECT_TRUE(personal.getEmoteForTwitchUser("42",EmoteName{"200"}));
    EXPECT_FALSE(personal.getEmoteForTwitchUser("42",EmoteName{"old"}));
    EXPECT_EQ(personal.getEmoteSetsForTwitchUser("42").size(),1);
    auto same=snapshot("set",*changed.emotes);
    EXPECT_TRUE(same.applied);EXPECT_FALSE(same.changed);
    EXPECT_TRUE(snapshot("replacement",make("new")).changed);
    EXPECT_FALSE(personal.getEmoteForTwitchUser("42",EmoteName{"200"}));
    EXPECT_TRUE(personal.getEmoteForTwitchUser("42",EmoteName{"new"}));
    EXPECT_TRUE(snapshot("replacement",{}).changed);
    EXPECT_FALSE(personal.getEmoteForTwitchUser("42",EmoteName{"new"}));
    EXPECT_TRUE(snapshot({},{}).changed);
    EXPECT_TRUE(personal.getEmoteSetsForTwitchUser("42").isEmpty());
}

TEST(SeventvPersonalSnapshot, StaleSetAndEntitlementResponsesCannotOverwriteLiveEvents)
{
    mock::BaseApplication app;
    app.settings.enableSevenTVPersonalEmotes=true;
    SeventvPersonalEmotes personal;
    auto rev=personal.beginTwitchSnapshot("42");
    auto setRev=personal.beginSetSnapshot("set");
    auto emote=std::make_shared<Emote>();emote->name=EmoteName{"200"};emote->id=EmoteId{"emote-id"};
    EmoteMap map;map.emplace(emote->name,emote);
    ASSERT_TRUE(personal.applyTwitchSnapshot("42",rev,"set",setRev,std::move(map)).applied);
    rev=personal.beginTwitchSnapshot("42");setRev=personal.beginSetSnapshot("set");
    const Dispatch dispatch(QJsonObject{{"type","emote_set.update"},{"body",QJsonObject{{"id","set"}}}});
    const EmoteRemoveDispatch removed(dispatch,QJsonObject{{"id","emote-id"},{"name","200"}});
    personal.updateEmoteSet("set",removed);
    EmoteMap outdated;outdated.emplace(emote->name,emote);
    EXPECT_FALSE(personal.applyTwitchSnapshot("42",rev,"set",setRev,std::move(outdated)).applied);
    EXPECT_FALSE(personal.getEmoteForTwitchUser("42",EmoteName{"200"}));
    rev=personal.beginTwitchSnapshot("42");setRev=personal.beginSetSnapshot("set");
    const std::array<User,1> users{seventv::eventapi::TwitchUser(QJsonObject{{"id","42"},{"username","fixture"}})};
    personal.unassignUsersFromEmoteSet("set",users);
    EmoteMap stale;stale.emplace(emote->name,emote);
    EXPECT_FALSE(personal.applyTwitchSnapshot("42",rev,"set",setRev,std::move(stale)).applied);
    EXPECT_TRUE(personal.getEmoteSetsForTwitchUser("42").isEmpty());
}

TEST(SeventvPaintLookup, LivePromotesHistoryAndOwnComesFirst)
{
    using namespace chatterino::seventv;
    PaintLookupQueue queue;
    for (int i = 0; i < 30; ++i)
    {
        ASSERT_TRUE(queue.enqueue(QString::number(i), QString::number(i),
                                  PaintLookupPriority::History));
    }
    ASSERT_TRUE(queue.enqueue("29", "29", PaintLookupPriority::Live));
    ASSERT_FALSE(queue.enqueue("29", "29", PaintLookupPriority::Live));
    ASSERT_TRUE(queue.enqueue("own", "100", PaintLookupPriority::Own));
    auto batch = queue.takeBatch();
    ASSERT_EQ(batch.size(), PaintLookupQueue::batchSize);
    EXPECT_EQ(batch[0].login, "own");
    EXPECT_EQ(batch[1].login, "29");
    EXPECT_FALSE(queue.enqueue("29", "29", PaintLookupPriority::Live));
    EXPECT_FALSE(queue.enqueue("own", "100", PaintLookupPriority::Own));
    queue.finish(batch);
    EXPECT_TRUE(queue.enqueue("29", "29", PaintLookupPriority::Live));
}

TEST(SeventvPaintLookup, FullHistoryDoesNotBlockLive)
{
    using namespace chatterino::seventv;
    PaintLookupQueue queue;
    for (size_t i = 0; i < PaintLookupQueue::capacity; ++i)
    {
        const auto login = QString::number(i);
        ASSERT_TRUE(queue.enqueue(login, login, PaintLookupPriority::History));
    }
    ASSERT_FALSE(queue.enqueue("overflow", "9", PaintLookupPriority::History));
    ASSERT_TRUE(queue.enqueue("live", "999", PaintLookupPriority::Live));
    EXPECT_FALSE(queue.contains(QString::number(PaintLookupQueue::capacity - 1)));
    ASSERT_TRUE(queue.enqueue("owner", "9999", PaintLookupPriority::Own));
    auto batch = queue.takeBatch();
    ASSERT_EQ(batch.size(), PaintLookupQueue::batchSize);
    EXPECT_EQ(batch[0].login, "owner");
    EXPECT_EQ(batch[1].login, "live");
}

TEST(SeventvPaintLookup, HistoryStillProgressesDuringLiveTraffic)
{
    using namespace chatterino::seventv;
    PaintLookupQueue queue;
    for (size_t i = 0; i < 30; ++i)
    {
        const auto id = QString::number(i);
        ASSERT_TRUE(queue.enqueue("h" + id, id, PaintLookupPriority::History));
        ASSERT_TRUE(queue.enqueue("l" + id, id, PaintLookupPriority::Live));
    }
    for (size_t i = 0; i < 3; ++i)
    {
        const auto batch = queue.takeBatch();
        ASSERT_EQ(batch.size(), PaintLookupQueue::batchSize);
        EXPECT_EQ(batch.at(0).priority, PaintLookupPriority::Live);
        EXPECT_EQ(batch.at(8).priority, PaintLookupPriority::History);
        EXPECT_EQ(batch.at(9).priority, PaintLookupPriority::History);
        queue.finish(batch);
    }
}

TEST(SeventvPaintLookup, FreshnessDependsOnActivityAndPaint)
{
    using namespace chatterino::seventv;
    EXPECT_EQ(PaintLookupQueue::refreshAfter(PaintLookupPriority::Own, true), 20);
    EXPECT_EQ(PaintLookupQueue::refreshAfter(PaintLookupPriority::Live, true), 30);
    EXPECT_EQ(PaintLookupQueue::refreshAfter(PaintLookupPriority::Live, false), 60);
    EXPECT_EQ(PaintLookupQueue::refreshAfter(PaintLookupPriority::History, true), 300);
    EXPECT_EQ(PaintLookupQueue::refreshAfter(PaintLookupPriority::History, false), 300);
}

TEST(SeventvPaintLookup, NewLiveEventWinsOverDelayedReply)
{
    using namespace chatterino::seventv;
    PaintLookupQueue queue;
    queue.enqueue("wearer", "42", PaintLookupPriority::Live);
    queue.enqueue("other", "43", PaintLookupPriority::Live);
    const auto batch = queue.takeBatch();
    PaintLookupEvents events;
    events.begin(batch);
    ASSERT_TRUE(events.accept("wearer", false)); // actual new assignment/deletion
    EXPECT_FALSE(events.accept("wearer", true)); // old response must not undo it
    EXPECT_TRUE(events.accept("other", true));
    EXPECT_TRUE(events.accept("wearer", false)); // another newer event
    events.finish();
    events.begin(batch);
    EXPECT_TRUE(events.accept("wearer", true)); // subsequent fresh lookup
}

const QString EMOTE_SET_A = "60b39e943e203cc169dfc106";
const QString EMOTE_SET_B = "60bca831e7ecd2f892c9b9ab";
const QString TARGET_USER_ID = "60b39e943e203cc169dfc106";

TEST(SeventvEventAPI, AllEvents)
{
    mock::BaseApplication app;
    const QString host("wss://127.0.0.1:9050/liveupdates/seventv/all-events");
    SeventvEventAPI eventAPI(host, std::chrono::milliseconds(1000));

    std::optional<EmoteAddDispatch> addDispatch;
    std::optional<EmoteUpdateDispatch> updateDispatch;
    std::optional<EmoteRemoveDispatch> removeDispatch;
    std::optional<UserConnectionUpdateDispatch> userDispatch;

    std::ignore = eventAPI.signals_.emoteAdded.connect([&](const auto &d) {
        addDispatch = d;
    });
    std::ignore = eventAPI.signals_.emoteUpdated.connect([&](const auto &d) {
        updateDispatch = d;
    });
    std::ignore = eventAPI.signals_.emoteRemoved.connect([&](const auto &d) {
        removeDispatch = d;
    });
    std::ignore = eventAPI.signals_.userUpdated.connect([&](const auto &d) {
        userDispatch = d;
    });

    eventAPI.subscribeUser("", EMOTE_SET_A);
    QTest::qWait(500);

    ASSERT_EQ(eventAPI.diag().connectionsOpened, 1);
    ASSERT_EQ(eventAPI.diag().connectionsClosed, 0);
    ASSERT_EQ(eventAPI.diag().connectionsFailed, 0);

    auto add = *addDispatch;
    ASSERT_EQ(add.emoteSetID, EMOTE_SET_A);
    ASSERT_EQ(add.actorName, QString("nerixyz"));
    ASSERT_EQ(add.emoteID, QString("621d13967cc2d4e1953838ed"));

    auto upd = *updateDispatch;
    ASSERT_EQ(upd.emoteSetID, EMOTE_SET_A);
    ASSERT_EQ(upd.actorName, QString("nerixyz"));
    ASSERT_EQ(upd.emoteID, QString("621d13967cc2d4e1953838ed"));
    ASSERT_EQ(upd.oldEmoteName, QString("Chatterinoge"));
    ASSERT_EQ(upd.emoteName, QString("Chatterino"));

    auto rem = *removeDispatch;
    ASSERT_EQ(rem.emoteSetID, EMOTE_SET_A);
    ASSERT_EQ(rem.actorName, QString("nerixyz"));
    ASSERT_EQ(rem.emoteName, QString("Chatterino"));
    ASSERT_EQ(rem.emoteID, QString("621d13967cc2d4e1953838ed"));

    ASSERT_EQ(userDispatch.has_value(), false);
    addDispatch = std::nullopt;
    updateDispatch = std::nullopt;
    removeDispatch = std::nullopt;

    eventAPI.subscribeUser(TARGET_USER_ID, "");
    QTest::qWait(50);

    ASSERT_EQ(addDispatch.has_value(), false);
    ASSERT_EQ(updateDispatch.has_value(), false);
    ASSERT_EQ(removeDispatch.has_value(), false);

    auto user = *userDispatch;
    ASSERT_EQ(user.userID, TARGET_USER_ID);
    ASSERT_EQ(user.actorName, QString("nerixyz"));
    ASSERT_EQ(user.oldEmoteSetID, EMOTE_SET_A);
    ASSERT_EQ(user.emoteSetID, EMOTE_SET_B);
    ASSERT_EQ(user.connectionIndex, 0);

    eventAPI.stop();
    // after exactly one event loop iteration, we should see updated counters
    QCoreApplication::processEvents(QEventLoop::AllEvents);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

    ASSERT_EQ(eventAPI.diag().connectionsOpened, 1);
    ASSERT_EQ(eventAPI.diag().connectionsClosed, 1);
    ASSERT_EQ(eventAPI.diag().connectionsFailed, 0);
}

TEST(SeventvEventAPI, NoHeartbeat)
{
    mock::BaseApplication app;
    const QString host("wss://127.0.0.1:9050/liveupdates/seventv/no-heartbeat");
    SeventvEventAPI eventApi(host, std::chrono::milliseconds(1000));

    eventApi.subscribeUser("", EMOTE_SET_A);
    QTest::qWait(1250);
    ASSERT_EQ(eventApi.diag().connectionsOpened, 2);
    ASSERT_EQ(eventApi.diag().connectionsClosed, 1);
    ASSERT_EQ(eventApi.diag().connectionsFailed, 0);

    eventApi.stop();
}
