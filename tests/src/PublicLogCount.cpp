#include "Test.hpp"
#include "common/UiLanguage.hpp"
#include "messages/Message.hpp"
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
