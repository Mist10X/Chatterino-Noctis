// SPDX-FileCopyrightText: 2025 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "providers/twitch/TwitchChannel.hpp"
#include "common/ProfileDiskQueue.hpp"

#include <QSemaphore>
#include "providers/twitch/PredictionStake.hpp"

#include "controllers/accounts/AccountController.hpp"
#include "controllers/highlights/HighlightController.hpp"
#include "messages/Message.hpp"
#include "mocks/BaseApplication.hpp"
#include "mocks/Logging.hpp"
#include "mocks/TwitchIrcServer.hpp"
#include "providers/twitch/CategoryTracker.hpp"
#include "providers/twitch/ChannelPointReward.hpp"
#include "providers/twitch/PubSubManager.hpp"
#include "providers/twitch/TwitchReadConnectionPool.hpp"
#include "Test.hpp"
#include "TwitchChannelTestAccess.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QThread>

#include <memory>
#include <vector>

namespace chatterino {

namespace {

class LiveUpdateApplication : public mock::BaseApplication
{
public:
    AccountController *getAccounts() override
    {
        return &this->accounts;
    }

    ITwitchIrcServer *getTwitch() override
    {
        return &this->twitch;
    }

    ILogging *getChatLogger() override
    {
        return &this->logging;
    }

    AccountController accounts;
    mock::MockTwitchIrcServer twitch;
    mock::EmptyLogging logging;
};

}  // namespace

TEST(TwitchChannel, LiveUpdateGrouping)
{
    LiveUpdateApplication app;
    auto channel = std::make_shared<TwitchChannel>("testchannel");
    const auto addEmote = [&](const QString &name, const QDateTime &time) {
        channel->addOrReplaceLiveUpdatesAddRemove(true, "BTTV", {}, name, time);
    };
    const auto time =
        QDateTime::fromString("1984-04-20T21:37:00Z", Qt::ISODate);

    addEmote("FirstEmote", time);
    ASSERT_EQ(channel->countMessages(), 1);
    auto first = channel->getLastMessage();
    EXPECT_EQ(first->serverReceivedTime, time);

    // Grouping considers the date, not only the time.
    const auto nextDay = time.addDays(1);
    addEmote("SecondEmote", nextDay);
    ASSERT_EQ(channel->countMessages(), 2);
    EXPECT_EQ(channel->getMessageSnapshot().at(0), first);
    EXPECT_FALSE(first->messageText.contains("SecondEmote"));

    // An update less than 5 seconds later joins the group.
    addEmote("ThirdEmote", nextDay.addSecs(4));
    ASSERT_EQ(channel->countMessages(), 2);
    auto grouped = channel->getLastMessage();
    EXPECT_TRUE(grouped->messageText.contains("SecondEmote"));
    EXPECT_TRUE(grouped->messageText.contains("ThirdEmote"));
    EXPECT_EQ(grouped->serverReceivedTime, nextDay.addSecs(4));

    // Updates more than five seconds apart start a new group.
    addEmote("FourthEmote", nextDay.addSecs(10));
    EXPECT_EQ(channel->countMessages(), 3);
}

TEST(TwitchCategoryTracker, LoadsDiskHistoryAsynchronouslyAndKeepsNewObservationsVisible)
{
    class CategoryApplication : public mock::BaseApplication
    {
    public:
        bool isTest() const override
        {
            // Exercise the real disk path in BaseApplication's QTemporaryDir.
            return false;
        }
    } app;

    using namespace categorytracker;
    const QString uid = "902110123";
    const auto now = QDateTime::currentSecsSinceEpoch();
    const QDir dir(app.getPaths().settingsDirectory + "/category-tracker");
    states().remove(uid);
    const auto path = dir.filePath(uid + ".json");
    ASSERT_EQ(updateFile(dir, uid, "stream", "game1", "First game", now - 60,
                         now - 50, true).category, "game1");

    const auto waitFor = [](auto predicate) {
        QElapsedTimer timer;
        timer.start();
        while (!predicate() && timer.elapsed() < 2000)
        {
            QCoreApplication::processEvents();
            QThread::msleep(5);
        }
        return predicate();
    };

    // The disk result can be applied only after the method returns and Qt
    // dispatches the worker's callback on the GUI thread.
    EXPECT_TRUE(latest(uid).category.isEmpty());
    ASSERT_TRUE(waitFor([&] { return latest(uid).category == "game1"; }));

    observe(uid, "stream", "game2", "Second game",
            QDateTime::fromSecsSinceEpoch(now - 60));
    EXPECT_EQ(latest(uid).category, "game2");
    ASSERT_TRUE(waitFor([&] { return readObject(path).value("category") == "game2"; }));
    const auto persisted = State::decode(readObject(path));
    EXPECT_EQ(persisted.stream, "stream");
    EXPECT_EQ(persisted.completed.value("game1"), 10);
    QCoreApplication::processEvents();
    states().remove(uid);
}

TEST(TwitchConnectionNotice, NewOutageAppearsAtEndAndRetriesAreCoalesced)
{
    LiveUpdateApplication app;
    auto channel = std::make_shared<Channel>("connection-status", Channel::Type::Twitch);
    EXPECT_FALSE(noteTwitchReadConnected(*channel));

    noteTwitchReadDisconnected(*channel, "first error");
    ASSERT_EQ(channel->countMessages(), 1);
    EXPECT_TRUE(channel->getLastMessage()->flags.has(MessageFlag::DisconnectedMessage));
    EXPECT_TRUE(noteTwitchReadConnected(*channel));
    auto previousRecovery = channel->getLastMessage();
    EXPECT_TRUE(previousRecovery->flags.has(MessageFlag::ConnectedMessage));

    // A previous outage notice remains in the scrollback. A new outage must
    // not modify it while leaving the user looking at old chat messages.
    channel->addSystemMessage("intervening chat");
    const auto intervening = channel->getLastMessage();
    noteTwitchReadDisconnected(*channel, "second error");
    ASSERT_EQ(channel->countMessages(), 3);
    EXPECT_EQ(channel->getMessageSnapshot().at(0), previousRecovery);
    EXPECT_EQ(channel->getMessageSnapshot().at(1), intervening);
    EXPECT_TRUE(channel->getLastMessage()->flags.has(MessageFlag::DisconnectedMessage));
    EXPECT_TRUE(channel->getLastMessage()->messageText.contains("second error"));
    EXPECT_FALSE(channel->getLastMessage()->messageText.contains("first error"));
    const auto disconnected = channel->getLastMessage();
    noteTwitchReadDisconnected(*channel, "second error");
    EXPECT_EQ(channel->getLastMessage(), disconnected);
    noteTwitchReadDisconnected(*channel, "retry error");
    ASSERT_EQ(channel->countMessages(), 3);
    EXPECT_TRUE(channel->getLastMessage()->messageText.contains("retry error"));
    EXPECT_TRUE(noteTwitchReadConnected(*channel));
    ASSERT_EQ(channel->countMessages(), 3);
    EXPECT_TRUE(channel->getLastMessage()->flags.has(MessageFlag::ConnectedMessage));
    EXPECT_FALSE(noteTwitchReadConnected(*channel));
}

TEST(TwitchConnectionNotice, RepeatedOutagesAtTailAndSameNameAreIndependent)
{
    LiveUpdateApplication app;
    auto channel = std::make_shared<Channel>("same-name", Channel::Type::Twitch);
    auto anonymous = std::make_shared<Channel>("same-name", Channel::Type::Twitch);
    noteTwitchReadDisconnected(*channel, "old error");
    EXPECT_TRUE(connectionTroubleRecent(*channel));
    EXPECT_FALSE(connectionTroubleRecent(*anonymous));
    EXPECT_FALSE(noteTwitchReadConnected(*anonymous));
    noteTwitchReadDisconnected(*anonymous);
    EXPECT_TRUE(connectionTroubleRecent(*anonymous));
    EXPECT_TRUE(noteTwitchReadConnected(*channel));

    // No new chat: maintain one row for a very fast repeated drop.
    noteTwitchReadDisconnected(*channel);
    ASSERT_EQ(channel->countMessages(), 1);
    EXPECT_TRUE(channel->getLastMessage()->flags.has(MessageFlag::DisconnectedMessage));
    EXPECT_FALSE(channel->getLastMessage()->messageText.contains("old error"));
    EXPECT_TRUE(noteTwitchReadConnected(*channel));
    ASSERT_EQ(anonymous->countMessages(), 1);
    EXPECT_TRUE(anonymous->getLastMessage()->flags.has(MessageFlag::DisconnectedMessage));
    EXPECT_TRUE(noteTwitchReadConnected(*anonymous));

    auto reopened = std::make_shared<Channel>("same-name", Channel::Type::Twitch);
    channel.reset();
    EXPECT_FALSE(connectionTroubleRecent(*reopened));
    EXPECT_FALSE(noteTwitchReadConnected(*reopened));
}

}  // namespace chatterino

namespace chatterino::detail {

TEST(TwitchChannelDetail_isUnknownCommand, good)
{
    // clang-format off
    std::vector<QString> cases{
        "/me hello",
        ".me hello",
        "/ hello",
        ". hello",
        "/ /hello",
        ". .hello",
        "/ .hello",
        ". /hello",
        ".", // this results in an empty message but not in an error (twitchdev/issues#1019)
        "/me",
        ".me",
        "..",
        "...",
        "....",
        "",
        "foo",
        "a",
        "!",
        ". .",
        ". ..",
        ".. ..",
        ".. .",
        "/ /",
        "/ .",
        ". /",
        ". ./",
        ".. /",
        ".. me",
        ". me",
    };
    // clang-format on

    for (const auto &input : cases)
    {
        ASSERT_FALSE(isUnknownCommand(input))
            << input << " should not be considered an unknown command";
    }
}

TEST(TwitchChannelDetail_isUnknownCommand, bad)
{
    // clang-format off
    std::vector<QString> cases{
        "/badcommand",
        ".badcommand",
        "/badcommand hello",
        ".badcommand hello",
        "/@badcommand hello",
        ".@badcommand hello",
        "/bann username ban reason",
        "/bann username",
        "//",
        "./",
        "./me",
        "./w",
        "/.",
        "/.me",
        "/.w",
        "/,me",
    };
    // clang-format on

    for (const auto &input : cases)
    {
        ASSERT_TRUE(isUnknownCommand(input))
            << input << " should be considered an unknown command";
    }
}

}  // namespace chatterino::detail

namespace chatterino {


namespace {

class MockApplication : public mock::BaseApplication
{
public:
    MockApplication()
        : highlights(this->settings, &this->accounts)
        , pubSub("wss://127.0.0.1:9050")
    {
    }

    ILogging *getChatLogger() override
    {
        return &this->logging;
    }

    ITwitchIrcServer *getTwitch() override
    {
        return &this->twitch;
    }

    AccountController *getAccounts() override
    {
        return &this->accounts;
    }

    HighlightController *getHighlights() override
    {
        return &this->highlights;
    }

    PubSub *getTwitchPubSub() override
    {
        return &this->pubSub;
    }

    mock::EmptyLogging logging;
    mock::MockTwitchIrcServer twitch;
    AccountController accounts;
    HighlightController highlights;
    PubSub pubSub;
};

QJsonObject makeChannelPointRedemption(QString redemptionId,
                                       QString cursor = "cursor-1")
{
    QJsonObject redemption{
        {"channel_id", "11148817"},
        {"cursor", cursor},
        {"redeemed_at", "2026-05-28T12:00:00Z"},
        {"user",
         QJsonObject{
             {"id", "129546453"},
             {"login", "nerixyz"},
             {"display_name", "nerixyz"},
         }},
        {"reward",
         QJsonObject{
             {"channel_id", "11148817"},
             {"cost", 1},
             {"id", "31a2344e-0fce-4229-9453-fb2e8b6dd02c"},
             {"is_user_input_required", false},
             {"title", "my reward"},
         }},
    };

    if (!redemptionId.isEmpty())
    {
        redemption.insert("id", redemptionId);
    }

    return redemption;
}

QJsonObject makePollChoice(const QString &id, const QString &title,
                           int votes = 0)
{
    return QJsonObject{
        {"id", id},
        {"title", title},
        {"votes", QJsonObject{{"total", votes}, {"base", votes}}},
    };
}

QJsonObject makePollObject(const QString &id, const QString &title,
                           const QString &status,
                           const QJsonObject &createdBy = {},
                           const QJsonObject &endedBy = {},
                           const QJsonArray &choices = {})
{
    QJsonObject poll{
        {"poll_id", id},
        {"title", title},
        {"status", status},
        {"choices", choices},
    };
    if (!createdBy.isEmpty())
    {
        poll.insert("created_by", createdBy);
    }
    if (!endedBy.isEmpty())
    {
        poll.insert("ended_by", endedBy);
    }
    return poll;
}

QJsonObject makePollUpdatePayload(const QString &type, const QJsonObject &poll)
{
    return QJsonObject{
        {"type", type},
        {"data", QJsonObject{{"poll", poll}}},
    };
}

QJsonArray defaultPollChoices()
{
    return QJsonArray{
        makePollChoice("choice-1", "Red", 3),
        makePollChoice("choice-2", "Blue", 1),
    };
}

QJsonObject makePinnedChatUnpinPayload(const QString &pinId)
{
    return QJsonObject{
        {"type", "unpin-message"},
        {"data",
         QJsonObject{
             {"id", pinId},
             {"unpinned_by",
              QJsonObject{
                  {"display_name", "Moderator"},
                  {"login", "moderator"},
              }},
         }},
    };
}

QJsonObject makePinnedChatPinPayload(const QString &pinId,
                                     const QString &messageId,
                                     const QString &messageText,
                                     const QString &pinnerDisplayName)
{
    return QJsonObject{
        {"type", "pin-message"},
        {"data",
         QJsonObject{
             {"id", pinId},
             {"pinned_by",
              QJsonObject{
                  {"display_name", pinnerDisplayName},
                  {"login", pinnerDisplayName.toLower()},
              }},
             {"message",
              QJsonObject{
                  {"id", messageId},
                  {"content", QJsonObject{{"text", messageText}}},
              }},
         }},
    };
}

QJsonObject makePinnedChatUpdatePayload(const QString &pinId)
{
    return QJsonObject{
        {"type", "update-message"},
        {"data", QJsonObject{{"id", pinId}}},
    };
}

TEST(TwitchChannel, ChannelPointsDefaultToUnknown)
{
    MockApplication app;
    TwitchChannel channel("pajlada");

    EXPECT_EQ(channel.channelPointBalance(), -1);
}

TEST(TwitchChannel, ChannelPointsSignalOnlyOnBalanceChange)
{
    MockApplication app;
    TwitchChannel channel("pajlada");
    int signalCount = 0;
    auto connection = channel.channelPointsChanged.connect([&signalCount] {
        signalCount++;
    });

    channel.setChannelPointBalance(100);
    EXPECT_EQ(channel.channelPointBalance(), 100);
    EXPECT_EQ(signalCount, 1);

    channel.setChannelPointBalance(100);
    EXPECT_EQ(channel.channelPointBalance(), 100);
    EXPECT_EQ(signalCount, 1);

    channel.setChannelPointBalance(125);
    EXPECT_EQ(channel.channelPointBalance(), 125);
    EXPECT_EQ(signalCount, 2);
}

TEST(TwitchChannel, DuplicateChannelPointRewardPubSubMessageIgnored)
{
    MockApplication app;
    TwitchChannel channel("pajlada");

    const auto redemption =
        makeChannelPointRedemption("fd8af65d-3532-4e91-b30e-3995cefe576b");

    channel.addChannelPointReward(ChannelPointReward(redemption));
    channel.addChannelPointReward(ChannelPointReward(redemption));

    EXPECT_EQ(channel.countMessages(), 1);
}

TEST(TwitchChannel, DuplicateChannelPointRewardPubSubMessageIgnoredWithoutId)
{
    MockApplication app;
    TwitchChannel channel("pajlada");

    const auto redemption = makeChannelPointRedemption({}, "cursor-1");

    channel.addChannelPointReward(ChannelPointReward(redemption));
    channel.addChannelPointReward(ChannelPointReward(redemption));

    EXPECT_EQ(channel.countMessages(), 1);
}

TEST(TwitchChannel, ChannelPointsPubSubUpdateRequiresMatchingChannel)
{
    MockApplication app;
    TwitchChannel channel("pajlada");
    TwitchChannelTestAccess::setRoomId(channel, "111");
    channel.setChannelPointBalance(100);

    channel.handleUserPointsUpdate(QJsonObject{
        {"type", "points-spent"},
        {"data", QJsonObject{{"balance", QJsonObject{{"channel_id", "222"},
                                                     {"balance", 90}}}}},
    });

    EXPECT_EQ(channel.channelPointBalance(), 100);
}

TEST(TwitchChannel, ChannelPointsPubSubUpdateIgnoresMalformedPayload)
{
    MockApplication app;
    TwitchChannel channel("pajlada");
    TwitchChannelTestAccess::setRoomId(channel, "111");
    channel.setChannelPointBalance(100);

    channel.handleUserPointsUpdate(QJsonObject{
        {"type", "points-spent"},
        {"data", QJsonObject{{"channel_id", "111"}}},
    });

    EXPECT_EQ(channel.channelPointBalance(), 100);
}

TEST(TwitchChannel, ChannelPointsPubSubUpdateAppliesMatchingBalance)
{
    MockApplication app;
    TwitchChannel channel("pajlada");
    TwitchChannelTestAccess::setRoomId(channel, "111");
    channel.setChannelPointBalance(100);

    channel.handleUserPointsUpdate(QJsonObject{
        {"type", "points-spent"},
        {"data", QJsonObject{{"balance", QJsonObject{{"channel_id", "111"},
                                                     {"balance", 90}}}}},
    });

    EXPECT_EQ(channel.channelPointBalance(), 90);
}

TEST(TwitchChannel, PredictionPubSubUpdateSetsActivePrediction)
{
    MockApplication app;
    TwitchChannel channel("pajlada");

    int signalCount = 0;
    auto connection = channel.predictionChanged.connect([&signalCount] {
        signalCount++;
    });

    channel.handlePredictionUpdate(QJsonObject{
        {"type", "event-created"},
        {"data",
         QJsonObject{
             {"event",
              QJsonObject{
                  {"id", "prediction-1"},
                  {"title", "Will it work?"},
                  {"status", "ACTIVE"},
                  {"prediction_window_seconds", 120},
                  {"created_at", "2026-03-08T12:00:00Z"},
                  {"created_by", QJsonObject{{"display_name", "Moderator"}}},
                  {"locked_by", QJsonObject{}},
                  {"ended_by", QJsonObject{}},
                  {"outcomes",
                   QJsonArray{
                       QJsonObject{{"id", "outcome-1"},
                                   {"title", "Yes"},
                                   {"total_points", 400},
                                   {"total_users", 4}},
                       QJsonObject{{"id", "outcome-2"},
                                   {"title", "No"},
                                   {"total_points", 100},
                                   {"total_users", 1}},
                   }},
              }},
         }},
    });

    auto prediction = *channel.accessPrediction();
    ASSERT_TRUE(prediction.has_value());
    EXPECT_EQ(prediction->id, "prediction-1");
    EXPECT_EQ(prediction->title, "Will it work?");
    EXPECT_EQ(prediction->status, "ACTIVE");
    ASSERT_EQ(prediction->outcomes.size(), 2);
    EXPECT_EQ(prediction->outcomes[0].title, "Yes");
    EXPECT_EQ(prediction->outcomes[1].title, "No");
    EXPECT_EQ(signalCount, 1);
}

TEST(TwitchChannel, PredictionRefreshRestoresViewerTotalWithoutAddingIt)
{
    rapidjson::Document node;
    node.Parse(R"({"self":{"prediction":{"user":{"id":"222"},"points":1500,"outcome":{"id":"yes"}}}})");
    TwitchChannel::PredictionEvent fresh;
    fresh.id = "evt";
    fresh.outcomes.push_back({.id = "yes"});
    predictionStake::readSelf(node, "333", fresh);
    EXPECT_EQ(fresh.selfPoints, 0);
    predictionStake::readSelf(node, "222", fresh);
    EXPECT_EQ(fresh.selfPoints, 1500);
    EXPECT_EQ(fresh.selfOutcomeId, "yes");
    auto local = fresh;
    local.selfPoints = 1000;
    EXPECT_TRUE(predictionStake::merge(fresh, local));
    EXPECT_EQ(fresh.selfPoints, 1500);
    local.selfPoints = 2000;
    EXPECT_FALSE(predictionStake::merge(fresh, local));
    EXPECT_EQ(fresh.selfPoints, 2000);
    fresh.selfPoints = 2500;
    fresh.selfOutcomeId = "other";
    EXPECT_FALSE(predictionStake::merge(fresh, local));
    EXPECT_EQ(fresh.selfOutcomeId, "yes");
    EXPECT_EQ(fresh.selfPoints, 2000);
}

TEST(TwitchChannel, ConfirmedPredictionStakeSurvivesRecreatingChannel)
{
    MockApplication app;
    TwitchChannel::PredictionEvent prediction;
    prediction.id = "prediction-1";
    prediction.status = "ACTIVE";
    prediction.outcomes.push_back({.id = "outcome-1"});

    {
        TwitchChannel channel("example");
        TwitchChannelTestAccess::setRoomId(channel, "111");
        TwitchChannelTestAccess::setPredictionAccount(channel, "222");
        channel.setActivePrediction(prediction);
        channel.confirmPredictionBet(prediction.id, "outcome-1", 1000);
        ASSERT_EQ((*channel.accessPrediction())->selfPoints, 1000);
    }

    TwitchChannel reopened("example");
    TwitchChannelTestAccess::setRoomId(reopened, "111");
    TwitchChannelTestAccess::setPredictionAccount(reopened, "222");
    reopened.setActivePrediction(prediction);
    ASSERT_EQ((*reopened.accessPrediction())->selfPoints, 1000);
    EXPECT_EQ((*reopened.accessPrediction())->selfOutcomeId, "outcome-1");

    reopened.confirmPredictionBet(prediction.id, "outcome-1", 1500);
    const QJsonObject bet{{"event_id", prediction.id},
                          {"outcome_id", "outcome-1"}, {"points", 500}};
    reopened.handlePredictionUserEvent(QJsonObject{
        {"type", "prediction-made"}, {"topic", "predictions-user-v1.222"},
        {"data", QJsonObject{{"prediction", bet}}},
    });
    EXPECT_EQ((*reopened.accessPrediction())->selfPoints, 1500);

    TwitchChannelTestAccess::setPredictionAccount(reopened, "333");
    EXPECT_EQ((*reopened.accessPrediction())->selfPoints, 0);
    reopened.handlePredictionUserEvent(QJsonObject{
        {"type", "prediction-made"}, {"topic", "predictions-user-v1.222"},
        {"data", QJsonObject{{"prediction", bet}}},
    });
    EXPECT_EQ((*reopened.accessPrediction())->selfPoints, 0);
    TwitchChannelTestAccess::setPredictionAccount(reopened, "222");
    EXPECT_EQ((*reopened.accessPrediction())->selfPoints, 1500);

    prediction.id = "prediction-2";
    reopened.setActivePrediction(prediction);
    EXPECT_EQ((*reopened.accessPrediction())->selfPoints, 0);
}

TEST(TwitchChannel, PredictionCanceledClearsActivePrediction)
{
    MockApplication app;
    TwitchChannel channel("pajlada");

    TwitchChannel::PredictionEvent prediction;
    prediction.id = "prediction-1";
    prediction.title = "Will it work?";
    prediction.status = "ACTIVE";
    channel.setActivePrediction(prediction);

    channel.handlePredictionUpdate(QJsonObject{
        {"type", "event-canceled"},
        {"data", QJsonObject{}},
    });

    EXPECT_FALSE((*channel.accessPrediction()).has_value());
}

TEST(TwitchChannel, PollPubSubCreateSetsCreatedByName)
{
    MockApplication app;
    TwitchChannel channel("pajlada");

    int signalCount = 0;
    auto connection = channel.pollChanged.connect([&signalCount] {
        signalCount++;
    });

    channel.handlePollUpdate(makePollUpdatePayload(
        "POLL_CREATE",
        makePollObject("poll-1", "Favorite color?", "ACTIVE",
                       QJsonObject{{"display_name", "Moderator"}}, {},
                       defaultPollChoices())));

    const auto poll = *channel.accessPoll();
    ASSERT_TRUE(poll.has_value());
    EXPECT_EQ(poll->id, "poll-1");
    EXPECT_EQ(poll->title, "Favorite color?");
    EXPECT_EQ(poll->status, "ACTIVE");
    EXPECT_EQ(poll->createdByName, "Moderator");
    EXPECT_EQ(signalCount, 1);
}

TEST(TwitchChannel, PollPubSubEndTerminatedSetsEndedByName)
{
    MockApplication app;
    TwitchChannel channel("pajlada");

    TwitchChannel::PollEvent activePoll;
    activePoll.id = "poll-1";
    activePoll.title = "Favorite color?";
    activePoll.status = "ACTIVE";
    activePoll.createdByName = "Moderator";
    activePoll.choices = {
        {.id = "choice-1", .title = "Red", .totalVotes = 3},
        {.id = "choice-2", .title = "Blue", .totalVotes = 1},
    };
    activePoll.totalVotes = 4;
    channel.setActivePoll(activePoll);

    channel.handlePollUpdate(makePollUpdatePayload(
        "POLL_END", makePollObject("poll-1", "Favorite color?", "TERMINATED",
                                   {}, QJsonObject{{"display_name", "Editor"}},
                                   defaultPollChoices())));

    const auto poll = *channel.accessPoll();
    ASSERT_TRUE(poll.has_value());
    EXPECT_EQ(poll->status, "TERMINATED");
    EXPECT_EQ(poll->endedByName, "Editor");
}

TEST(TwitchChannel, PollSystemMessageDedup)
{
    MockApplication app;
    TwitchChannel channel("pajlada");

    const auto payload = makePollUpdatePayload(
        "POLL_CREATE",
        makePollObject("poll-1", "Favorite color?", "ACTIVE",
                       QJsonObject{{"display_name", "Moderator"}}, {},
                       defaultPollChoices()));

    const auto messageCountBefore = channel.getMessageSnapshot().size();

    channel.handlePollUpdate(payload);
    channel.handlePollUpdate(payload);

    const auto messages = channel.getMessageSnapshot();
    ASSERT_EQ(messages.size(), messageCountBefore + 1);
    EXPECT_EQ(messages.back()->messageText,
              "Moderator created a poll: \"Favorite color?\"");
}

TEST(TwitchChannel, PollMergePreservesEndedByName)
{
    MockApplication app;
    TwitchChannel channel("pajlada");

    TwitchChannel::PollEvent poll;
    poll.id = "poll-1";
    poll.title = "Favorite color?";
    poll.status = "TERMINATED";
    poll.createdByName = "Moderator";
    poll.endedByName = "Editor";
    poll.choices = {
        {.id = "choice-1", .title = "Red", .totalVotes = 3},
        {.id = "choice-2", .title = "Blue", .totalVotes = 1},
    };
    poll.totalVotes = 4;
    channel.setActivePoll(poll);

    TwitchChannel::PollEvent update = poll;
    update.endedByName.clear();
    update.choices[0].totalVotes = 5;
    update.totalVotes = 6;
    channel.setActivePoll(update);

    const auto activePoll = *channel.accessPoll();
    ASSERT_TRUE(activePoll.has_value());
    EXPECT_EQ(activePoll->endedByName, "Editor");
    EXPECT_EQ(activePoll->choices[0].totalVotes, 5);
}

TEST(TwitchChannel, PollCreateDefersSystemMessageUntilCreatorKnown)
{
    MockApplication app;
    TwitchChannel channel("pajlada");

    const auto messageCountBefore = channel.getMessageSnapshot().size();

    channel.handlePollUpdate(makePollUpdatePayload(
        "POLL_CREATE", makePollObject("poll-1", "sad", "ACTIVE", {}, {},
                                      defaultPollChoices())));

    EXPECT_EQ(channel.getMessageSnapshot().size(), messageCountBefore);

    TwitchChannel::PollEvent poll;
    poll.id = "poll-1";
    poll.title = "sad";
    poll.status = "ACTIVE";
    poll.createdByName = "Leafyzito";
    poll.choices = {
        {.id = "choice-1", .title = "Red", .totalVotes = 0},
        {.id = "choice-2", .title = "Blue", .totalVotes = 0},
    };
    channel.setActivePoll(poll);

    const auto messages = channel.getMessageSnapshot();
    ASSERT_EQ(messages.size(), messageCountBefore + 1);
    EXPECT_EQ(messages.back()->messageText,
              "Leafyzito created a poll: \"sad\"");
}

TEST(TwitchChannel, PollCompletedUsesTwitchWhenEndedByMissing)
{
    MockApplication app;
    TwitchChannel channel("pajlada");

    channel.handlePollUpdate(makePollUpdatePayload(
        "POLL_END", makePollObject("poll-1", "Favorite color?", "COMPLETED", {},
                                   {}, defaultPollChoices())));

    const auto messages = channel.getMessageSnapshot();
    ASSERT_FALSE(messages.empty());
    EXPECT_EQ(messages.back()->messageText,
              "Twitch ended the poll: \"Red\" won");
}

TEST(TwitchChannel, PollUpdateCompletedEmitsSystemMessage)
{
    MockApplication app;
    TwitchChannel channel("pajlada");

    channel.handlePollUpdate(makePollUpdatePayload(
        "POLL_UPDATE", makePollObject("poll-1", "Favorite color?", "COMPLETED",
                                      {}, {}, defaultPollChoices())));

    const auto messages = channel.getMessageSnapshot();
    ASSERT_FALSE(messages.empty());
    EXPECT_EQ(messages.back()->messageText,
              "Twitch ended the poll: \"Red\" won");
}

TEST(TwitchChannel, PinnedChatPinAddsSystemMessage)
{
    MockApplication app;
    TwitchChannel channel("pajlada");

    const auto messageCountBefore = channel.getMessageSnapshot().size();
    const auto payload =
        makePinnedChatPinPayload("pin-1", "msg-1", "hello chat", "Moderator");

    channel.handlePinnedChatUpdate(payload);

    const auto messages = channel.getMessageSnapshot();
    ASSERT_EQ(messages.size(), messageCountBefore + 1);
    EXPECT_EQ(messages.back()->messageText, "Moderator pinned: \"hello chat\"");
}

TEST(TwitchChannel, DuplicatePinnedChatPinOnlyAddsOneSystemMessage)
{
    MockApplication app;
    TwitchChannel channel("pajlada");

    const auto messageCountBefore = channel.getMessageSnapshot().size();
    const auto payload =
        makePinnedChatPinPayload("pin-1", "msg-1", "hello chat", "Moderator");

    channel.handlePinnedChatUpdate(payload);
    channel.handlePinnedChatUpdate(payload);

    const auto messages = channel.getMessageSnapshot();
    ASSERT_EQ(messages.size(), messageCountBefore + 1);
    EXPECT_EQ(messages.back()->messageText, "Moderator pinned: \"hello chat\"");
}

TEST(TwitchChannel, PinnedChatUpdateDoesNotAddSystemMessage)
{
    MockApplication app;
    TwitchChannel channel("pajlada");

    const auto messageCountBefore = channel.getMessageSnapshot().size();

    channel.handlePinnedChatUpdate(makePinnedChatUpdatePayload("pin-1"));

    EXPECT_EQ(channel.getMessageSnapshot().size(), messageCountBefore);
}

TEST(TwitchChannel, DuplicatePinnedChatUnpinOnlyAddsOneSystemMessage)
{
    MockApplication app;
    TwitchChannel channel("pajlada");

    TwitchChannel::PinnedMessage pin;
    pin.pinId = "pin-1";
    channel.setPinnedMessage(pin);

    int signalCount = 0;
    auto connection = channel.pinnedMessageChanged.connect([&signalCount] {
        signalCount++;
    });

    const auto messageCountBefore = channel.getMessageSnapshot().size();
    const auto payload = makePinnedChatUnpinPayload("pin-1");

    channel.handlePinnedChatUpdate(payload);
    channel.handlePinnedChatUpdate(payload);

    const auto messages = channel.getMessageSnapshot();
    ASSERT_EQ(messages.size(), messageCountBefore + 1);
    EXPECT_EQ(messages.back()->messageText, "Moderator unpinned the message.");
    EXPECT_FALSE((*channel.accessPinnedMessage()).has_value());
    EXPECT_EQ(signalCount, 1);
}

TEST(TwitchChannel, StalePinnedChatUnpinDoesNotClearNewerPin)
{
    MockApplication app;
    TwitchChannel channel("pajlada");

    TwitchChannel::PinnedMessage pin;
    pin.pinId = "pin-new";
    channel.setPinnedMessage(pin);

    const auto messageCountBefore = channel.getMessageSnapshot().size();

    channel.handlePinnedChatUpdate(makePinnedChatUnpinPayload("pin-old"));

    const auto currentPin = *channel.accessPinnedMessage();
    ASSERT_TRUE(currentPin.has_value());
    EXPECT_EQ(currentPin->pinId, "pin-new");
    EXPECT_EQ(channel.getMessageSnapshot().size(), messageCountBefore);
}

}  // namespace

}  // namespace chatterino

TEST(ProfileDiskQueue, PreservesDeltasCoalescesSnapshotsAndFlushes)
{
    QSemaphore started, resume;
    std::vector<int> written;
    auto *caller = QThread::currentThread();
    bool background = false;
    chatterino::ProfileDiskQueue queue;
    queue.enqueue([&] {
        background = caller != QThread::currentThread();
        started.release();
        resume.acquire();
        written.push_back(1);
    });
    const auto running = started.tryAcquire(1, 5000);
    queue.replacePending([&] { written.push_back(2); });
    queue.replacePending([&] { written.push_back(3); });
    resume.release();
    queue.flush();
    ASSERT_TRUE(running);
    EXPECT_TRUE(background);
    EXPECT_EQ(written, (std::vector<int>{1, 3}));
    queue.enqueue([&] { written.push_back(4); });
    queue.enqueue([&] { written.push_back(5); });
    queue.flush();
    EXPECT_EQ(written, (std::vector<int>{1, 3, 4, 5}));
}
