// SPDX-FileCopyrightText: 2022 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "util/IrcHelpers.hpp"
#include "providers/irc/IrcHeartbeat.hpp"
#include "providers/twitch/IrcWriteRecovery.hpp"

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
