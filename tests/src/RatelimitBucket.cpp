// SPDX-FileCopyrightText: 2021 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "util/RatelimitBucket.hpp"
#include "providers/twitch/TwitchReadJoinLimiter.hpp"

#include "Test.hpp"

#include <QApplication>
#include <QDebug>
#include <QtConcurrent>

#include <chrono>
#include <thread>

using namespace chatterino;

TEST(RatelimitBucket, BatchTwoParts)
{
    const int cooldown = 100;
    int n = 0;
    auto cb = [&n](QString msg) {
        qDebug() << msg;
        ++n;
    };
    auto bucket = std::make_unique<RatelimitBucket>(5, cooldown, cb, nullptr);
    bucket->send("1");
    EXPECT_EQ(n, 1);

    bucket->send("2");
    EXPECT_EQ(n, 2);

    bucket->send("3");
    EXPECT_EQ(n, 3);

    bucket->send("4");
    EXPECT_EQ(n, 4);

    bucket->send("5");
    EXPECT_EQ(n, 5);

    bucket->send("6");
    // Rate limit reached, n will not have changed yet. If we wait for the cooldown to run, n should have changed
    EXPECT_EQ(n, 5);

    QCoreApplication::processEvents();
    std::this_thread::sleep_for(std::chrono::milliseconds{cooldown});
    QCoreApplication::processEvents();

    EXPECT_EQ(n, 6);
}

TEST(TwitchReadJoinLimiter, NewAccountDoesNotWaitForPreviousAccount)
{
    using namespace std::chrono_literals;
    TwitchReadJoinLimiter limiter(18, 12500ms);
    const TwitchReadJoinLimiter::TimePoint start{};
    limiter.bind("uid:a");
    for (int i = 0; i < 18; ++i)
    {
        const auto name = QString::number(i);
        limiter.enqueue(name);
        EXPECT_EQ(limiter.takeNext(start),
                  TwitchReadJoinLimiter::Attempt{name});
    }
    limiter.enqueue("stale-a");
    EXPECT_EQ(limiter.nextDelay(start + 2s), 10500ms);
    EXPECT_FALSE(limiter.takeNext(start + 2s));

    limiter.bind("uid:b");
    EXPECT_FALSE(limiter.belongsTo("uid:a"));
    EXPECT_TRUE(limiter.belongsTo("uid:b"));
    EXPECT_FALSE(limiter.nextDelay(start + 2s));
    for (int i = 0; i < 18; ++i)
    {
        limiter.enqueue(QString::number(i));
        EXPECT_EQ(limiter.takeNext(start + 2s),
                  TwitchReadJoinLimiter::Attempt{QString::number(i)});
    }
    limiter.enqueue("stale-b");
    EXPECT_FALSE(limiter.takeNext(start + 2s));

    // Rapidly switching back cannot reset Twitch's genuine per-user limit.
    limiter.bind("uid:a");
    limiter.enqueue("visible");
    limiter.enqueue("background");
    EXPECT_FALSE(limiter.takeNext(start + 3s));
    EXPECT_EQ(limiter.nextDelay(start + 3s), 9500ms);
    EXPECT_EQ(limiter.takeNext(start + 12500ms),
              TwitchReadJoinLimiter::Attempt{QStringLiteral("visible")});
    EXPECT_EQ(limiter.takeNext(start + 12500ms),
              TwitchReadJoinLimiter::Attempt{QStringLiteral("background")});
    EXPECT_FALSE(limiter.takeNext(start + 12500ms));
}

TEST(TwitchReadJoinLimiter, ReconnectClearsQueueWithoutResettingSpentBudget)
{
    using namespace std::chrono_literals;
    TwitchReadJoinLimiter limiter(2, 12500ms);
    const TwitchReadJoinLimiter::TimePoint start{};
    limiter.bind("uid:a");
    limiter.enqueue("first");
    EXPECT_EQ(limiter.takeNext(start),
              TwitchReadJoinLimiter::Attempt{QStringLiteral("first")});
    limiter.enqueue("second");
    EXPECT_EQ(limiter.takeNext(start + 100ms),
              TwitchReadJoinLimiter::Attempt{QStringLiteral("second")});
    limiter.enqueue("old pending channel");
    limiter.clearPending();
    limiter.bind("uid:a");
    EXPECT_FALSE(limiter.nextDelay(start + 1s));
    limiter.enqueue("visible");
    limiter.enqueue("visible"); // repeated JOIN request is coalesced
    limiter.enqueue("closed");
    limiter.remove("closed");
    limiter.enqueue("next");
    EXPECT_FALSE(limiter.takeNext(start + 12499ms));
    EXPECT_EQ(limiter.nextDelay(start + 12499ms), 1ms);
    EXPECT_EQ(limiter.takeNext(start + 12500ms),
              TwitchReadJoinLimiter::Attempt{QStringLiteral("visible")});
    EXPECT_FALSE(limiter.takeNext(start + 12500ms));
    EXPECT_EQ(limiter.nextDelay(start + 12500ms), 100ms);
    EXPECT_EQ(limiter.takeNext(start + 12600ms),
              TwitchReadJoinLimiter::Attempt{QStringLiteral("next")});
    EXPECT_FALSE(limiter.hasPending());
    EXPECT_EQ(limiter.nextDelay(start + 12600ms), 12400ms);
}

namespace {

void observeJoinReply(TwitchReadJoinLimiter &limiter, const QByteArray &line)
{
    std::unique_ptr<Communi::IrcMessage> message(
        Communi::IrcMessage::fromData(line, nullptr));
    ASSERT_NE(message, nullptr);
    limiter.observeReply(*message, QStringLiteral("Me"));
}

}  // namespace

TEST(TwitchReadJoinLimiter, LostRepliesRetryOnceAfterFreshChannels)
{
    using namespace std::chrono_literals;
    TwitchReadJoinLimiter limiter(18, 12500ms);
    const TwitchReadJoinLimiter::TimePoint start{};
    limiter.bind("uid:a");
    for (int i = 0; i < 19; ++i)
    {
        limiter.enqueue(QString::number(i));
    }
    for (int i = 0; i < 18; ++i)
    {
        EXPECT_EQ(limiter.takeNext(start),
                  TwitchReadJoinLimiter::Attempt{QString::number(i)});
    }
    for (int i = 0; i < 13; ++i)
    {
        observeJoinReply(limiter, ":me!me@me.tmi.twitch.tv JOIN #" +
                                      QByteArray::number(i));
    }
    observeJoinReply(limiter,
                     "@msg-id=msg_banned :tmi.twitch.tv NOTICE #13 :denied");
    observeJoinReply(limiter, "@msg-id=msg_channel_suspended :tmi.twitch.tv "
                              "NOTICE #14 :unavailable");
    EXPECT_FALSE(limiter.takeNext(start + 12499ms));
    EXPECT_EQ(limiter.nextDelay(start + 12499ms), 1ms);
    EXPECT_EQ(limiter.takeNext(start + 12500ms),
              TwitchReadJoinLimiter::Attempt{"18"});
    for (int i = 15; i < 18; ++i)
    {
        const TwitchReadJoinLimiter::Attempt retry{QString::number(i), true};
        EXPECT_EQ(limiter.takeNext(start + 12500ms), retry);
    }
    EXPECT_FALSE(limiter.takeNext(start + 12500ms));
    observeJoinReply(limiter, ":me!me@me.tmi.twitch.tv JOIN #18");
    EXPECT_FALSE(limiter.hasUnanswered());
    EXPECT_FALSE(limiter.nextDelay(start + 1h));
    EXPECT_FALSE(limiter.takeNext(start + 1h));
}

TEST(TwitchReadJoinLimiter, ExplicitAndIndirectRepliesSuppressDuplicateJoin)
{
    using namespace std::chrono_literals;
    const TwitchReadJoinLimiter::TimePoint start{};
    for (const auto *line : {
             ":me!me@me.tmi.twitch.tv JOIN #ChAn",
             ":me.tmi.twitch.tv 353 me = #chan :me",
             ":me.tmi.twitch.tv 366 me #chan :End of /NAMES list",
             ":tmi.twitch.tv ROOMSTATE #chan",
             ":tmi.twitch.tv USERSTATE #chan",
             ":other!other@other.tmi.twitch.tv PRIVMSG #chan :text",
             ":tmi.twitch.tv NOTICE #chan :banned",
             ":tmi.twitch.tv 403 me #chan :No such channel",
             ":tmi.twitch.tv 519 me #chan :denied",
         })
    {
        SCOPED_TRACE(line);
        TwitchReadJoinLimiter limiter(18, 12500ms);
        limiter.bind("uid:a");
        limiter.enqueue("chan");
        ASSERT_TRUE(limiter.takeNext(start));
        observeJoinReply(limiter, line);
        EXPECT_FALSE(limiter.hasUnanswered());
        EXPECT_FALSE(limiter.nextDelay(start));
        EXPECT_FALSE(limiter.takeNext(start + 1min));
    }
}

TEST(TwitchReadJoinLimiter, OtherUsersAndOtherRoomsDoNotCancelRecovery)
{
    using namespace std::chrono_literals;
    TwitchReadJoinLimiter limiter(18, 12500ms);
    const TwitchReadJoinLimiter::TimePoint start{};
    limiter.bind("uid:a");
    limiter.enqueue("chan");
    ASSERT_TRUE(limiter.takeNext(start));
    observeJoinReply(limiter, ":other!other@other.tmi.twitch.tv JOIN #chan");
    observeJoinReply(limiter, ":other.tmi.twitch.tv 366 other #chan :end");
    observeJoinReply(limiter, ":tmi.twitch.tv NOTICE * :#chan");
    observeJoinReply(limiter, ":me!me@me.tmi.twitch.tv PART #chan");
    observeJoinReply(limiter, ":tmi.twitch.tv ROOMSTATE #else");
    observeJoinReply(limiter, "PING :tmi.twitch.tv");
    EXPECT_EQ(limiter.nextDelay(start + 3s), 9500ms);
    const TwitchReadJoinLimiter::Attempt retry{"chan", true};
    EXPECT_EQ(limiter.takeNext(start + 12500ms), retry);
    EXPECT_FALSE(limiter.nextDelay(start + 12500ms));
}

TEST(TwitchReadJoinLimiter, LateReplyDuringRateWaitCancelsOnlyItsRetry)
{
    using namespace std::chrono_literals;
    TwitchReadJoinLimiter limiter(2, 12500ms);
    const TwitchReadJoinLimiter::TimePoint start{};
    limiter.bind("uid:a");
    for (const auto *name : {"silent", "late", "new1", "new2"})
    {
        limiter.enqueue(name);
    }
    ASSERT_TRUE(limiter.takeNext(start));
    ASSERT_TRUE(limiter.takeNext(start));
    EXPECT_EQ(limiter.takeNext(start + 12500ms),
              TwitchReadJoinLimiter::Attempt{"new1"});
    EXPECT_EQ(limiter.takeNext(start + 12500ms),
              TwitchReadJoinLimiter::Attempt{"new2"});
    observeJoinReply(limiter, ":tmi.twitch.tv ROOMSTATE #new1");
    observeJoinReply(limiter, ":tmi.twitch.tv ROOMSTATE #new2");
    EXPECT_EQ(limiter.nextDelay(start + 14s), 11s);
    observeJoinReply(limiter, ":me!me@me.tmi.twitch.tv JOIN #late");
    const TwitchReadJoinLimiter::Attempt retry{"silent", true};
    EXPECT_EQ(limiter.takeNext(start + 25s), retry);
    EXPECT_FALSE(limiter.takeNext(start + 25s));
    // The retry consumed one of the two account slots.
    limiter.enqueue("new3");
    limiter.enqueue("new4");
    ASSERT_TRUE(limiter.takeNext(start + 25s));
    EXPECT_EQ(limiter.nextDelay(start + 25s), 12500ms);
}

TEST(TwitchReadJoinLimiter, PendingRecoveryRetiresWithChannelOrIdentity)
{
    using namespace std::chrono_literals;
    TwitchReadJoinLimiter limiter(18, 12500ms);
    const TwitchReadJoinLimiter::TimePoint start{};
    limiter.bind("uid:a");
    limiter.enqueue("closed");
    ASSERT_TRUE(limiter.takeNext(start));
    limiter.remove("closed");
    EXPECT_FALSE(limiter.hasUnanswered());
    limiter.enqueue("reopened");
    ASSERT_TRUE(limiter.takeNext(start));
    limiter.enqueue("reopened");
    EXPECT_EQ(limiter.takeNext(start + 10s),
              TwitchReadJoinLimiter::Attempt{"reopened"});
    EXPECT_EQ(limiter.nextDelay(start + 12500ms), 10s);
    limiter.clearPending();
    EXPECT_FALSE(limiter.hasUnanswered());
    limiter.enqueue("old");
    ASSERT_TRUE(limiter.takeNext(start + 12s));
    limiter.bind("uid:b");
    EXPECT_FALSE(limiter.takeNext(start + 60s));
    EXPECT_FALSE(limiter.hasUnanswered());
}
