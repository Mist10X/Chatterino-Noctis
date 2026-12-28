#include "Test.hpp"
#include "common/UiLanguage.hpp"
#include "messages/Message.hpp"
#include "providers/twitch/TwitchBadge.hpp"
#include "widgets/helper/PublicLastMessage.hpp"
#include "../../tools/usercard-preview/PublicLogsChecks.hpp"

using namespace chatterino;
using namespace publiclogchecks;

namespace {
void add(FakeMirrors &server, size_t mirror, int from, int to)
{
    for (int i = from; i < to; ++i)
    {
        const auto at = BASE_MS + i * 1000;
        server.lines[mirror].push_back({at,
            line(QString::number(i), at, "1001", "viewer", "fixture")});
    }
}

std::optional<QJsonObject> countedPage()
{
    QObject holder;
    std::optional<QJsonObject> result;
    publiclogs::prefetch("1001", "viewer", "chan");
    publiclogs::requestPage("1001", "viewer", "chan", {}, &holder,
        [&](const QJsonObject &page) { result = page; }, true);
    waitUntil([&] { return result.has_value(); }, 5000);
    return result;
}
}

TEST(PublicLastMessage, IgnoresNonPublicDeletedSharedAndOtherUsers)
{
    auto msg = std::make_shared<Message>();
    msg->id = "msg";
    msg->userID = "10";
    msg->loginName = "viewer";
    msg->channelName = "home";
    msg->serverReceivedTime = QDateTime::currentDateTimeUtc().addSecs(-30);
    const auto visible = [&] { return publiclast::local("10", "home", msg).atMs > 0; };
    ASSERT_TRUE(visible());
    EXPECT_EQ(publiclast::local("11", "home", msg).atMs, 0);
    EXPECT_EQ(publiclast::local("10", "elsewhere", msg).atMs, 0);
    for (auto flag : {MessageFlag::Disabled, MessageFlag::InvalidReplyTarget, MessageFlag::SharedMessage,
                      MessageFlag::Whisper, MessageFlag::AutoMod, MessageFlag::AutoModOffendingMessage,
                      MessageFlag::RestrictedMessage, MessageFlag::System, MessageFlag::Subscription,
                      MessageFlag::WatchStreak, MessageFlag::Raid, MessageFlag::ModerationAction})
    {
        msg->flags.set(flag);
        EXPECT_FALSE(visible());
        msg->flags.unset(flag);
    }
    msg->flags.set(MessageFlag::RecentMessage);
    EXPECT_TRUE(visible());
    msg->id.clear();
    EXPECT_FALSE(visible());
}

TEST(PublicLastMessage, FreshestWinsWithoutAddingAPlaceholder)
{
    const auto now = QDateTime::currentMSecsSinceEpoch();
    publiclast::Stamp shown;
    EXPECT_TRUE(shown.text().isEmpty());
    shown.merge({"local", now - 20000});
    shown.merge(publiclast::remote("old", now - 30000, now));
    shown.merge(publiclast::remote("tie", now - 20000, now));
    EXPECT_EQ(shown.channel, "local");
    shown.merge(publiclast::remote("server", now - 5000, now));
    EXPECT_EQ(shown.channel, "server");
    shown.merge({"newroom", now - 500});
    EXPECT_EQ(shown.channel, "newroom");
    EXPECT_TRUE(publiclast::remote("invalid/#", now, now).text().isEmpty());
    EXPECT_TRUE(publiclast::remote("room", now - 86400000, now).text().isEmpty());
    EXPECT_TRUE(publiclast::remote("room", now + 60001, now).text().isEmpty());
    EXPECT_TRUE(publiclast::remote({}, 0, now).text().isEmpty());
}

TEST(PublicLogCount, RecentTagsBelongToOneExactMessage)
{
    Message row;
    row.id = "live-1";
    row.userID = "1001";
    row.channelName = "chan";
    row.twitchBadges.emplace_back("subscriber", "18");
    row.twitchBadges.emplace_back("campaign-example", "1");
    row.twitchBadgeInfos.emplace("subscriber", "23");
    publiclogs::rememberChatBadges(row, "chan");
    const auto hit = publiclogs::cachedChatBadges("1001", "CHAN", "live-1");
    EXPECT_EQ(hit.value("badges").toString(), "subscriber/18,campaign-example/1");
    EXPECT_EQ(hit.value("badge_info").toString(), "subscriber/23");
    EXPECT_TRUE(publiclogs::cachedChatBadges("1002", "chan", "live-1").isEmpty());
    EXPECT_TRUE(publiclogs::cachedChatBadges("1001", "other", "live-1").isEmpty());
    EXPECT_TRUE(publiclogs::cachedChatBadges("1001", "chan", "live-2").isEmpty());
    row.id = "live-2";
    row.flags.set(MessageFlag::SharedMessage);
    publiclogs::rememberChatBadges(row, "chan");
    EXPECT_TRUE(publiclogs::cachedChatBadges("1001", "chan", "live-2").isEmpty());
}

TEST(PublicLogCount, StaleMirrorDoesNotSuppressLateExactTags)
{
    FakeMirrors server;
    ASSERT_TRUE(server.listen(QHostAddress::LocalHost));
    publiclogs::setMirrorsForTesting(server.bases(), 0);
    add(server, 0, 0, 102);
    add(server, 1, 200, 211);
    add(server, 2, 200, 201);
    server.lines[2].front().raw.replace("badges=subscriber/12", "badges=");
    server.delayMs[1] = 1200;
    QObject holder;
    QSet<QString> wanted;
    for (int i = 200; i < 211; ++i)
        wanted.insert(QString::number(i));
    int received = 0;
    QSet<QString> seen;
    publiclogs::requestDecorations("1001", "viewer", "chan", {}, wanted, &holder,
        [&](const QJsonObject &page) {
            for (const auto &value : page.value("rows").toArray())
            {
                if (!value.toObject().value("badges").toString().isEmpty())
                {
                    ++received;
                    seen.insert(value.toObject().value("id").toString());
                }
            }
        });
    waitUntil([&] { return received >= 11; }, 3500);
    EXPECT_EQ(received, 11);
    EXPECT_EQ(seen, wanted);
    EXPECT_EQ(server.requests(), 3);
}

// Explicit integration check: uses the real 30 second per-host cooldown.
TEST(PublicLogCount, DISABLED_BadgesAfterRealMirrorCooldown)
{
    FakeMirrors server;
    ASSERT_TRUE(server.listen(QHostAddress::LocalHost));
    publiclogs::setMirrorsForTesting(server.bases(), 0);
    add(server, 0, 0, 102);
    add(server, 1, 200, 201);
    server.status[1] = 429;
    ASSERT_TRUE(countedPage().has_value());
    server.status[1] = 0;
    QObject holder;
    QJsonArray rows;
    publiclogs::requestDecorations("1001", "viewer", "chan", {}, {"200"}, &holder,
        [&](const QJsonObject &page) { rows = page.value("rows").toArray(); });
    waitUntil([&] { return !rows.isEmpty(); }, 35000);
    ASSERT_EQ(rows.size(), 1);
    EXPECT_EQ(rows.first().toObject().value("badges").toString(), "subscriber/12");
    ASSERT_EQ(server.arrivals[1].size(), 2);
    EXPECT_GE(server.arrivals[1].back() - server.arrivals[1].front(), 29900);
}

TEST(PublicLogCount, BadgesAvailableBeforeOlderCountProbe)
{
    FakeMirrors server;
    ASSERT_TRUE(server.listen(QHostAddress::LocalHost));
    publiclogs::setMirrorsForTesting(server.bases(), 250);
    add(server, 0, 0, 998);
    QObject holder;
    publiclogs::prefetch("1001", "viewer", "chan");
    bool counted = false;
    bool gotTags = false;
    publiclogs::requestPage("1001", "viewer", "chan", {}, &holder,
        [&](const QJsonObject &) { counted = true; }, true);
    publiclogs::requestDecorations("1001", "viewer", "chan", {}, {"997"}, &holder,
        [&](const QJsonObject &page) {
            EXPECT_FALSE(counted);
            gotTags = page.value("rows").toArray().size() == 1;
        });
    waitUntil([&] { return counted; }, 5000);
    EXPECT_TRUE(counted);
    EXPECT_TRUE(gotTags);
    EXPECT_EQ(server.requests(), 6);
}

TEST(PublicLogCount, DisplaysTheExactBoundaryAndUnknownStates)
{
    EXPECT_EQ(publiclogs::countDisplay(998), "998");
    EXPECT_EQ(publiclogs::countDisplay(999), "999+");
    EXPECT_EQ(publiclogs::countDisplay(1000), "999+");
    EXPECT_EQ(publiclogs::countDisplay(12), "12");
    EXPECT_EQ(publiclogs::countDisplay(0), "0");
    EXPECT_EQ(publiclogs::countDisplay(-1), QStringLiteral("—"));
    const auto previousLanguage = activeUiLanguage();
    initializeUiLanguage("ru");
    EXPECT_EQ(uiText("Messages found in channel: %1").arg(publiclogs::countDisplay(999)),
              QStringLiteral("Найдено сообщений на канале: 999+"));
    initializeUiLanguage(previousLanguage);
}

TEST(PublicLogCount, HistoryBadgeLookupSharesCountAndHonorsRoomAndLifetime)
{
    FakeMirrors server;
    ASSERT_TRUE(server.listen(QHostAddress::LocalHost));
    publiclogs::setMirrorsForTesting(server.bases(), 0);
    add(server, 0, 0, 140);
    QObject holder;
    publiclogs::prefetch("1001", "viewer", "chan");
    QJsonArray rows;
    auto lookup = [&](const QString &room, QObject *context) {
        publiclogs::requestDecorations("1001", "viewer", room, {}, {"0", "139"}, context,
            [&](const QJsonObject &page) { rows = page.value("rows").toArray(); });
    };
    lookup("chan", &holder);
    waitUntil([&] { return rows.size() == 2; }, 5000);
    ASSERT_EQ(rows.size(), 2);
    EXPECT_EQ(server.requests(), 3);
    for (const auto &row : rows)
        EXPECT_EQ(row.toObject().value("badges").toString(), "subscriber/12");
    rows = {};
    lookup("chan", &holder);
    waitUntil([&] { return rows.size() == 2; }, 500);
    EXPECT_EQ(rows.size(), 2);
    EXPECT_EQ(server.requests(), 3);
    rows = {};
    {
        QObject closed;
        lookup("chan", &closed);
    }
    QCoreApplication::processEvents();
    EXPECT_TRUE(rows.isEmpty());
    lookup("other", &holder);
    waitUntil([&] { return server.requests() >= 6; }, 2500);
    EXPECT_EQ(server.requests(), 6);
    EXPECT_TRUE(rows.isEmpty());
}

TEST(PublicLogCount, UnionAcrossMirrorsIsCappedAndReusesHistoryPrefetch)
{
    FakeMirrors server;
    ASSERT_TRUE(server.listen(QHostAddress::LocalHost));
    publiclogs::setMirrorsForTesting(server.bases(), 0);
    add(server, 0, 0, 700);
    add(server, 1, 400, 1100);
    const auto result = countedPage();
    ASSERT_TRUE(result);
    EXPECT_EQ(result->value("known_count").toInt(), publiclogs::COUNT_LIMIT);
    EXPECT_EQ(result->value("rows").toArray().size(), publiclogs::PAGE_SIZE);
    EXPECT_TRUE(result->value("more").toBool());
    const auto requests = server.requests();
    ASSERT_EQ(requests, 3);
    const auto cached = countedPage();
    ASSERT_TRUE(cached);
    EXPECT_EQ(cached->value("known_count").toInt(), publiclogs::COUNT_LIMIT);
    EXPECT_EQ(server.requests(), requests);
}

TEST(PublicLogCount, LateMirrorCanExtendCountWithoutReplayingHistory)
{
    FakeMirrors server;
    ASSERT_TRUE(server.listen(QHostAddress::LocalHost));
    publiclogs::setMirrorsForTesting(server.bases(), 0);
    add(server, 0, 90, 100);
    add(server, 1, 0, 100);
    server.delayMs[1] = 1250;
    publiclogs::MessageCount count;
    count.setTwitchCount(5);
    QObject holder;
    int historyCalls = 0;
    int countCalls = 0;
    publiclogs::prefetch("1001", "viewer", "chan");
    publiclogs::requestPage("1001", "viewer", "chan", {}, &holder,
        [&](const QJsonObject &page) {
            ++countCalls;
            count.observePage(page, "1001", "chan", publiclogs::MessageCount::Source::Public);
        }, true);
    publiclogs::requestPage("1001", "viewer", "chan", {}, &holder,
        [&](const QJsonObject &) { ++historyCalls; });
    ASSERT_TRUE(waitUntil([&] { return count.total() == 100; }, 4000));
    EXPECT_EQ(historyCalls, 1);
    EXPECT_EQ(countCalls, 2);
    const auto cached = countedPage();
    ASSERT_TRUE(cached);
    EXPECT_EQ(cached->value("known_count").toInt(), 100);
    EXPECT_EQ(server.requests(), 3);
}

TEST(PublicLogCount, LateOptOutRevokesOnlyMirrorIds)
{
    FakeMirrors server;
    ASSERT_TRUE(server.listen(QHostAddress::LocalHost));
    publiclogs::setMirrorsForTesting(server.bases(), 0);
    add(server, 0, 0, 60);
    server.status[1] = 403;
    server.statusBody[1] = "User has opted out of being logged: requested user";
    server.delayMs[1] = 1250;
    QObject holder;
    publiclogs::MessageCount count;
    count.setTwitchCount(3);
    bool refused = false;
    publiclogs::prefetch("1001", "viewer", "chan");
    publiclogs::requestPage("1001", "viewer", "chan", {}, &holder,
        [&](const QJsonObject &page) {
            count.observePage(page, "1001", "chan", publiclogs::MessageCount::Source::Public);
            refused = page.value("status").toString() == "refused";
        }, true);
    ASSERT_TRUE(waitUntil([&] { return refused; }, 4000));
    EXPECT_EQ(count.total(), 3);
}

TEST(PublicLogCount, CountsUniqueVerifiedMessagesBelowCap)
{
    FakeMirrors server;
    ASSERT_TRUE(server.listen(QHostAddress::LocalHost));
    publiclogs::setMirrorsForTesting(server.bases(), 0);
    add(server, 0, 0, 80);
    add(server, 1, 40, 120);
    server.lines[2].push_back({BASE_MS, line("foreign", BASE_MS,
        "2002", "other", "not counted")});
    const auto result = countedPage();
    ASSERT_TRUE(result);
    EXPECT_EQ(result->value("known_count").toInt(), 120);
    EXPECT_FALSE(result->value("count_partial").toBool());
    EXPECT_EQ(result->value("rows").toArray().size(), publiclogs::PAGE_SIZE);
}

TEST(PublicLogCount, CountsFoundRowsAndHonorsRefusals)
{
    FakeMirrors server;
    ASSERT_TRUE(server.listen(QHostAddress::LocalHost));
    publiclogs::setMirrorsForTesting(server.bases(), 0);
    add(server, 0, 0, 20);
    server.status[1] = 500;
    const auto partial = countedPage();
    ASSERT_TRUE(partial);
    EXPECT_EQ(partial->value("known_count").toInt(), 20);
    EXPECT_TRUE(partial->value("count_partial").toBool());
    publiclogs::MessageCount count;
    count.observePage(*partial, "1001", "chan", publiclogs::MessageCount::Source::Public);
    EXPECT_EQ(count.display(), "20");
    publiclogs::setMirrorsForTesting(server.bases(), 0);
    server.status[1] = 403;
    server.statusBody[1] = "User has opted out of being logged: requested user";
    const auto refused = countedPage();
    ASSERT_TRUE(refused);
    EXPECT_EQ(refused->value("status"), "refused");
    EXPECT_FALSE(refused->contains("known_count"));
    EXPECT_FALSE(refused->contains("count_ids"));
    count.observePage(*refused, "1001", "chan", publiclogs::MessageCount::Source::Public);
    EXPECT_EQ(count.display(), QStringLiteral("—"));
    const auto requests = server.requests();
    const auto again = countedPage();
    ASSERT_TRUE(again);
    EXPECT_EQ(again->value("status"), "refused");
    EXPECT_EQ(server.requests(), requests);
}

TEST(PublicLogCount, Upstream998RowCapTriggersOneOlderBoundaryProbe)
{
    FakeMirrors server;
    ASSERT_TRUE(server.listen(QHostAddress::LocalHost));
    publiclogs::setMirrorsForTesting(server.bases(), 0);
    server.maxRows[0] = 998;
    add(server, 0, 0, 1002);
    const auto result = countedPage();
    ASSERT_TRUE(result);
    EXPECT_EQ(result->value("known_count").toInt(), 999);
    EXPECT_EQ(result->value("rows").toArray().size(), publiclogs::PAGE_SIZE);
    EXPECT_EQ(result->value("next_cursor").toObject().value("id"), "902");
    EXPECT_EQ(server.requests(), 6);
    const auto cached = countedPage();
    ASSERT_TRUE(cached);
    EXPECT_EQ(cached->value("known_count").toInt(), 999);
    EXPECT_EQ(server.requests(), 6);
}

TEST(PublicLogCount, Truly998MessagesStay998AfterOlderProbe)
{
    FakeMirrors server;
    ASSERT_TRUE(server.listen(QHostAddress::LocalHost));
    publiclogs::setMirrorsForTesting(server.bases(), 0);
    server.maxRows[0] = 998;
    add(server, 0, 0, 998);
    const auto result = countedPage();
    ASSERT_TRUE(result);
    EXPECT_EQ(result->value("known_count").toInt(), 998);
    publiclogs::MessageCount count;
    count.observePage(*result, "1001", "chan", publiclogs::MessageCount::Source::Public);
    EXPECT_EQ(count.display(), "998");
    EXPECT_EQ(server.requests(), 6);
}

TEST(PublicLogCount, HistoryPagesAndModerationRowsExtendCountWithoutDuplicates)
{
    publiclogs::MessageCount count;
    using Source = publiclogs::MessageCount::Source;
    auto first = QJsonObject{{"identity", QJsonObject{{"user_id", "1001"}}},
        {"channel", "chan"}, {"source", "public_logs"}, {"status", "found"},
        {"count_ids", QJsonArray{"a", "b", "c"}}, {"known_count", 3},
        {"count_partial", true}};
    count.observePage(first, "1001", "chan", Source::Public);
    EXPECT_EQ(count.display(), "3");
    auto later = first;
    later.insert("count_ids", QJsonArray{"b", "c", "d"});
    count.observePage(later, "1001", "chan", Source::Public);
    EXPECT_EQ(count.display(), "4");
    auto local = first;
    local.insert("source", "twitch_moderation");
    local.remove("count_ids");
    const auto row = [](QString id, QString uid, QString channel) {
        return QJsonObject{{"id", id}, {"user_id", uid}, {"channel", channel},
            {"user", "viewer"}, {"time_utc", "2026-01-01T00:00:00.000Z"}};
    };
    local.insert("rows", QJsonArray{row("d", "1001", "chan"),
        row("e", "1001", "chan"), row("foreign", "1002", "chan"),
        row("elsewhere", "1001", "other")});
    count.observePage(local, "1001", "chan", Source::Other);
    EXPECT_EQ(count.display(), "5");
    local.insert("channel", "other");
    count.observePage(local, "1001", "chan", Source::Other);
    EXPECT_EQ(count.display(), "5");
    count.observePage(first, "1001", "chan", Source::Public);
    EXPECT_EQ(count.display(), "5"); // reloading or rewinding cannot inflate
    later.insert("status", "refused");
    count.observePage(later, "1001", "chan", Source::Public);
    EXPECT_EQ(count.display(), "2"); // only the two moderation IDs
}

TEST(PublicLogCount, ExistingHistoryCursorAndRateLimitRegression)
{
    QJsonArray checks;
    EXPECT_EQ(runPublicLogChecks(checks, false), 0);
    for (const auto &value : checks)
    {
        const auto check = value.toObject();
        EXPECT_TRUE(check.value("ok").toBool())
            << check.value("name").toString().toStdString();
    }
}

TEST(PublicLogCount, LoadedChatKeepsCountWhenPublicLogsAreEmpty)
{
    using Source = publiclogs::MessageCount::Source;
    publiclogs::MessageCount count;
    Message row;
    row.id = "local-1";
    row.userID = "1001";
    row.loginName = "viewer";
    row.channelName = "chan";
    ASSERT_TRUE(count.observeChatMessage(row, "1001", "chan"));
    EXPECT_EQ(count.display(), "1");
    const QJsonObject empty{{"identity", QJsonObject{{"user_id", "1001"}}},
        {"channel", "chan"}, {"source", "public_logs"}, {"status", "empty"}};
    count.observePage(empty, "1001", "chan", Source::Public);
    EXPECT_EQ(count.display(), "1");
    count.observeMessage(row.id, Source::Public);
    EXPECT_EQ(count.display(), "1");
    row.id = "local-2";
    row.flags.set(MessageFlag::Disabled); // deleted original is still a chat message
    EXPECT_TRUE(count.observeChatMessage(row, "1001", "chan"));
    EXPECT_EQ(count.display(), "2");
    row.id = "other";
    EXPECT_FALSE(count.observeChatMessage(row, "1002", "chan"));
    EXPECT_FALSE(count.observeChatMessage(row, "1001", "elsewhere"));
    row.flags.set(MessageFlag::System);
    EXPECT_FALSE(count.observeChatMessage(row, "1001", "chan"));
    row.flags = {MessageFlag::Whisper};
    EXPECT_FALSE(count.observeChatMessage(row, "1001", "chan"));
    row.flags = {MessageFlag::AutoModOffendingMessage};
    EXPECT_FALSE(count.observeChatMessage(row, "1001", "chan"));
    row.flags = {MessageFlag::SharedMessage};
    row.channelName.clear();
    EXPECT_FALSE(count.observeChatMessage(row, "1001", "chan"));
    auto refused = empty;
    refused.insert("status", "refused");
    count.observePage(refused, "1001", "chan", Source::Public);
    EXPECT_EQ(count.display(), "2");
}

TEST(PublicLogCount, TwitchAggregateDoesNotDoubleCountOtherSources)
{
    publiclogs::MessageCount count;
    using Source = publiclogs::MessageCount::Source;
    count.setTwitchCount(0);
    EXPECT_EQ(count.display(), "0");
    count.observeMessage("same", Source::Other);
    count.observeMessage("same", Source::Twitch);
    EXPECT_EQ(count.display(), "1");
    count.observeMessage("new", Source::Twitch);
    EXPECT_EQ(count.display(), "2");
    count.setTwitchCount(660);
    EXPECT_EQ(count.display(), "660");
    count.observeMessage("older", Source::Other);
    EXPECT_EQ(count.display(), "660");
    count.setTwitchCount(999);
    EXPECT_EQ(count.display(), "999+");
    count.clearTwitch();
    EXPECT_EQ(count.display(), "2");
}

#include "widgets/dialogs/UsercardHistoryWalk.hpp"

TEST(PublicLogCount, UsercardWalkSkipsKnownPagesAndStopsAtNewRows)
{
    UsercardHistoryWalk walk;
    walk.beginLogs(true);
    for (int page = 0; page < 40; ++page)
    {
        ASSERT_TRUE(walk.continueLogs(false, true));
    }
    EXPECT_FALSE(walk.continueLogs(true, true));
    EXPECT_FALSE(walk.continueLogs(false, false));
    walk.beginLogs(false);
    EXPECT_FALSE(walk.continueLogs(false, true));
    walk.beginLogs(true);
    for (int page = 1; page < UsercardHistoryWalk::LOG_PAGE_LIMIT; ++page)
    {
        EXPECT_TRUE(walk.continueLogs(false, true));
    }
    EXPECT_FALSE(walk.continueLogs(false, true));
}

TEST(PublicLogCount, UsercardWalkRejectsCyclesAndWrongDirection)
{
    UsercardHistoryWalk walk;
    EXPECT_GT(walk.beginTwitch("first", true, false), 20);
    ASSERT_TRUE(walk.advanceTwitch("second"));
    EXPECT_FALSE(walk.advanceTwitch("first"));
    EXPECT_FALSE(walk.advanceTwitch("second"));
    EXPECT_FALSE(walk.advanceTwitch({}));
    walk.knownIds.insert("seen");
    EXPECT_EQ(walk.beginTwitch({}, false, false), 2);
    EXPECT_TRUE(walk.knownIds.isEmpty());
    EXPECT_TRUE(walk.advanceTwitch("first"));

    const auto at = QDateTime::fromMSecsSinceEpoch(100000);
    EXPECT_TRUE(UsercardHistoryWalk::isOlder(at, "b", at, "a", false));
    EXPECT_TRUE(UsercardHistoryWalk::isOlder(at, "b", at.addSecs(-1), "x", false));
    EXPECT_FALSE(UsercardHistoryWalk::isOlder(at, "b", at, "b", false));
    EXPECT_FALSE(UsercardHistoryWalk::isOlder(at, "b", at.addSecs(1), "a", false));
    EXPECT_FALSE(UsercardHistoryWalk::isOlder({}, {}, {}, "a", true));
    EXPECT_FALSE(UsercardHistoryWalk::isOlder({}, {}, at, {}, true));
}
