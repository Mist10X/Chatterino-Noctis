// SPDX-FileCopyrightText: 2022 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "util/IrcHelpers.hpp"
#include "providers/irc/IrcConnectionLog.hpp"
#include <QElapsedTimer>
#include <QSemaphore>
#include <QTemporaryDir>
#include <algorithm>
#include <vector>
#include "providers/irc/IrcHeartbeat.hpp"
#include "providers/twitch/IrcWriteRecovery.hpp"
#include "providers/twitch/ChatSendTracker.hpp"

#include "Test.hpp"

#include <QApplication>
#include <QDebug>
#include <QtConcurrent>

#include <chrono>
#include <thread>

using namespace chatterino;

TEST(IrcHelpers, SlowPingBeforeDisconnect)
{
    using namespace std::chrono_literals;
    EXPECT_FALSE(irc::pingDelayed(true, false, 4999ms));
    EXPECT_TRUE(irc::pingDelayed(true, false, 5s));
    EXPECT_FALSE(irc::pingExpired(5s));
    EXPECT_FALSE(irc::pingDelayed(false, false, 10s));
    EXPECT_FALSE(irc::pingDelayed(true, true, 10s));
}

TEST(IrcHelpers, HelixBackupRequiresBoundScopedSenderAndPlainChat)
{
    IrcWriteRecovery recovery;
    EXPECT_FALSE(recovery.allowsHelixBackup("42", true, u"text"));
    recovery.bindAccount("42");
    EXPECT_TRUE(recovery.allowsHelixBackup("42", true, u"hello"));
    EXPECT_FALSE(recovery.allowsHelixBackup("42", false, u"text"));
    EXPECT_FALSE(recovery.allowsHelixBackup("43", true, u"text"));
    EXPECT_FALSE(recovery.allowsHelixBackup("42", true, u"  /command arg"));
    EXPECT_FALSE(recovery.allowsHelixBackup("42", true, u".command"));
    EXPECT_FALSE(recovery.allowsHelixBackup("42", true, u"\001ACTION hi\001"));
    EXPECT_FALSE(recovery.allowsHelixBackup("42", true, u"  "));
    recovery.unbindAccount();
    EXPECT_FALSE(recovery.allowsHelixBackup("42", true, u"text"));
}

TEST(IrcHelpers, DelayedHeartbeat)
{
    using namespace std::chrono_literals;
    EXPECT_FALSE(irc::pingExpired(5s));
    EXPECT_FALSE(irc::pingExpired(14999ms));
    EXPECT_TRUE(irc::pingExpired(15s));
}

TEST(IrcHelpers, ConnectionLogBoundedWhileSinkBlockedAndDrainsAtShutdown)
{
    QSemaphore entered, release;
    QByteArray output;
    std::vector<qint64> times;
    times.reserve(1000);
    {
        irc::ConnectionLog log([&](const QString &, const QByteArray &data) {
            if (output.isEmpty())
            {
                entered.release();
                release.tryAcquire(1, 3000);
            }
            output += data;
        });
        ASSERT_TRUE(log.append("x", "first\n"));
        ASSERT_TRUE(entered.tryAcquire(1, 3000));
        QElapsedTimer timer;
        for (int i = 0; i < 1000; ++i)
        {
            timer.start();
            const auto ok = log.append("x", "line\n");
            times.push_back(timer.nsecsElapsed());
            EXPECT_TRUE(ok);
        }
        EXPECT_FALSE(log.append("x", QByteArray(256 * 1024, 'x')));
        release.release();
    }
    std::sort(times.begin(), times.end());
    qInfo() << "ConnectionLog blocked-sink enqueue p99 ns" << times.at(989);
    EXPECT_EQ(output, "first\n" + QByteArray("line\n").repeated(1000) +
                          "[irc] diagnostic lines dropped=1\n");
}

TEST(IrcHelpers, ConnectionLogRotatesAndKeepsPathsSeparate)
{
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    QFile first(tmp.filePath("one.log"));
    QFile second(tmp.filePath("two.log"));
    ASSERT_TRUE(first.open(QIODevice::WriteOnly));
    ASSERT_TRUE(first.resize(1024 * 1024));
    first.close();
    {
        irc::ConnectionLog log;
        ASSERT_TRUE(log.append(first.fileName(), "one\n"));
        ASSERT_TRUE(log.append(second.fileName(), "other\n"));
        ASSERT_TRUE(log.append(first.fileName(), "two\n"));
    }
    EXPECT_EQ(QFile(first.fileName() + ".old").size(), 1024 * 1024);
    ASSERT_TRUE(first.open(QIODevice::ReadOnly | QIODevice::Text));
    ASSERT_TRUE(second.open(QIODevice::ReadOnly | QIODevice::Text));
    EXPECT_EQ(first.readAll(), "one\ntwo\n");
    EXPECT_EQ(second.readAll(), "other\n");
}

TEST(IrcHelpers, ParseTagString)
{
    struct TestCase {
        QString input;
        QString expected;
    };

    std::vector<TestCase> tests{
        {
            // No space escapes (normal string)
            R"(DefectiveCloak gifted a Tier 1 sub to aliiscrying!)",
            "DefectiveCloak gifted a Tier 1 sub to aliiscrying!",
        },
        {
            // space at end
            R"(DefectiveCloak\s\sgifted\sa\sTier\s1\ssub\sto\s)",
            "DefectiveCloak  gifted a Tier 1 sub to ",
        },
        {
            // consecutive spaces
            R"(DefectiveCloak\s\sgifted\sa\sTier\s1\ssub\sto\saliiscrying!)",
            "DefectiveCloak  gifted a Tier 1 sub to aliiscrying!",
        },
        {
            // non-consecutive spaces
            R"(DefectiveCloak\sgifted\sa\sTier\s1\ssub\sto\saliiscrying!)",
            "DefectiveCloak gifted a Tier 1 sub to aliiscrying!",
        },
        {
            // colon to semicolon
            R"(foo\:bar)",
            "foo;bar",
        },
        {
            // backslash
            R"(foo\\bar)",
            R"(foo\bar)",
        },
    };

    for (const auto &[input, expected] : tests)
    {
        const auto actual = parseTagString(input);

        EXPECT_EQ(actual, expected)
            << actual << " (" << input << ") did not match expected value "
            << expected;
    }
}

TEST(IrcHelpers, DeliveryTracksEarlyEchoFilterAndFirstPaint)
{
    using namespace std::chrono_literals;
    static ChatSendTracker::Timing result;
    ChatSendTracker tracker([](const auto &sample, const char *) { result = sample; });
    const auto at = ChatSendTracker::Clock::now();
    bool restored = false;
    ChatSendTracker::Input input{at, [&] { restored = true; }};
    tracker.input = &input;
    const auto ticket = tracker.begin("1", ChatSendTransport::Helix, {}, at + 20ms);
    tracker.input = nullptr;
    ASSERT_TRUE(input.attempted);
    tracker.observe("1", "m", {}, at + 25ms);
    tracker.processed("1", "m", true, at + 30ms);
    tracker.painted("1", "m", at + 33ms);
    tracker.painted("1", "m", at + 34ms);
    EXPECT_FALSE(tracker.confirm("1", "m", {}, ticket, at + 55ms));
    EXPECT_EQ(result.ticket, ticket);
    EXPECT_EQ(result.input, at);
    EXPECT_EQ(result.dispatched, at + 20ms);
    EXPECT_EQ(result.confirmed, at + 55ms);
    EXPECT_EQ(result.received, at + 25ms);
    EXPECT_EQ(result.processed, at + 30ms);
    EXPECT_EQ(result.painted, at + 33ms);
    tracker.fail(ticket, true);
    EXPECT_FALSE(restored);

    tracker.begin("2", ChatSendTransport::Irc, "b", at + 56ms);
    tracker.observe("2", "n", "b", at + 75ms);
    tracker.processed("2", "n", false, at + 76ms);
    tracker.painted("2", "n", at + 78ms);
    EXPECT_FALSE(tracker.confirm("2", "n", "b", 0, at + 85ms));
    EXPECT_TRUE(result.filtered);
    EXPECT_FALSE(result.painted);
}

TEST(IrcHelpers, DeliveryRestoresOnlyExactRejection)
{
    const auto now = ChatSendTracker::Clock::now();
    ChatSendTracker tracker;
    int restored = 0;
    for (int i = 0; i < 4; ++i)
    {
        const auto nonce = QString::number(i);
        ChatSendTracker::Input input{now, [&] { ++restored; }};
        tracker.input = &input;
        auto ticket = tracker.begin("1", ChatSendTransport::Irc, nonce, now);
        tracker.input = nullptr;
        if (i == 0) tracker.reject(nonce, false);
        if (i == 1) tracker.fail(ticket, false);
        if (i == 2) tracker.reject(nonce, true);
        if (i == 3) tracker.fail(ticket, true);
        tracker.fail(ticket, true);
    }
    EXPECT_EQ(restored, 2);
}

TEST(IrcHelpers, LateDeliveryRetiresOnlyMatchingWarning)
{
    using namespace std::chrono_literals;
    const auto now = ChatSendTracker::Clock::now();
    ChatSendTracker tracker;
    int resolved = 0;
    tracker.begin("1", ChatSendTransport::Irc, "a", now);
    EXPECT_TRUE(tracker.confirm("1", "x", "a", 0, now + 5ms));
    EXPECT_TRUE(tracker.awaiting("1", "x", now + 12s));
    tracker.warned("1", "x", [&] { ++resolved; });
    tracker.observe("2", "x", "a", now + 13s);
    tracker.observe("1", "y", "b", now + 14s);
    EXPECT_EQ(resolved, 0);
    tracker.observe("1", "x", "a", now + 15s);
    tracker.observe("1", "x", "a", now + 16s);
    EXPECT_EQ(resolved, 1);
    EXPECT_FALSE(tracker.awaiting("1", "x", now + 17s));
    EXPECT_TRUE(tracker.prune(now + 61s));
}

TEST(IrcHelpers, LateDeliveryNoncesAndGroupedWarnings)
{
    using namespace std::chrono_literals;
    const auto now = ChatSendTracker::Clock::now();
    IrcWriteRecovery pending;
    pending.bindAccount("1");
    ChatSendTracker tracker;
    for (const auto &nonce : QStringList{"a", "b"})
    {
        tracker.begin("1", ChatSendTransport::Irc, nonce, now);
        pending.noteWrite("First", now, nonce);
    }
    bool resolved = false;
    IrcWriteRecovery::Nonces slotsByChannel;
    EXPECT_EQ(pending.takeExpiredUnconfirmedChannels(now + 13s, &slotsByChannel),
              QStringList{"First"});
    EXPECT_EQ(slotsByChannel.value("first"), (QStringList{"a", "b"}));
    tracker.unknown(slotsByChannel.value("first"), [&] { resolved = true; });
    QString nonce;
    EXPECT_FALSE(pending.noteResponse("first", "id1", &nonce));
    EXPECT_EQ(nonce, "a");
    EXPECT_FALSE(tracker.confirm("1", "id1", nonce, 0, now + 14s));
    tracker.observe("1", "id1", "b", now + 15s);
    pending.noteEcho("first", "1", "b", "id1");
    EXPECT_FALSE(resolved);
    EXPECT_FALSE(pending.noteResponse("first", "id2", &nonce));
    EXPECT_EQ(nonce, "a");
    tracker.confirm("1", "id2", nonce, 0, now + 15s);
    tracker.observe("1", "id2", "a", now + 16s);
    EXPECT_TRUE(resolved);
    EXPECT_FALSE(pending.noteResponse("first", "id2", &nonce));
    EXPECT_TRUE(nonce.isEmpty());
}

TEST(IrcHelpers, NoticeCannotRestoreOneOfTwoPendingDrafts)
{
    const auto now = ChatSendTracker::Clock::now();
    IrcWriteRecovery pending;
    pending.noteWrite("First", now, "old");
    pending.noteWrite("first", now, "new");
    bool unique = true;
    QString nonce;
    EXPECT_TRUE(pending.noteResponse("first", {}, &nonce, &unique));
    EXPECT_FALSE(unique);
    EXPECT_EQ(nonce, "old");
    EXPECT_TRUE(pending.noteResponse("first", {}, &nonce, &unique));
    EXPECT_TRUE(unique);
    EXPECT_EQ(nonce, "new");
}

TEST(IrcHelpers, DelayedEchoMovesOnlyTheIdWarning)
{
    using namespace std::chrono_literals;
    const auto now = ChatSendTracker::Clock::now();
    ChatSendTracker tracker;
    int resolved = 0;
    tracker.begin("1", ChatSendTransport::Irc, "a", now);
    tracker.begin("1", ChatSendTransport::Irc, "b", now);
    ASSERT_TRUE(tracker.confirm("1", "later", "a", 0, now + 5ms));
    tracker.warned("1", "later", [&] { ++resolved; });
    tracker.observe("1", "later", "b", now + 13s);
    EXPECT_EQ(resolved, 1);
    EXPECT_TRUE(tracker.confirm("1", "earlier", "a", 0, now + 14s));
    tracker.observe("1", "earlier", "a", now + 15s);
    EXPECT_EQ(resolved, 1);
}
