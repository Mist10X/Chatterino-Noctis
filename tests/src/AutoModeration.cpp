#include "providers/twitch/AutoModerationRules.hpp"
#include "providers/twitch/AutoModerationJournal.hpp"
#include <QTemporaryDir>
#include "providers/twitch/RaidOriginTracker.hpp"
#include "Test.hpp"

using namespace chatterino::automoderation;

TEST(RaidOriginTracker, RequiresExplicitMarkerAndUniqueSource)
{
    chatterino::RaidOriginTracker tracker;
    tracker.remember("source", "Source", 10000);
    EXPECT_FALSE(tracker.resolve({}, {}, 10001));
    EXPECT_FALSE(tracker.resolve("0", {}, 10001));
    EXPECT_FALSE(tracker.resolve("1", "false", 10001));
    ASSERT_TRUE(tracker.resolve("1", {}, 10001));
    EXPECT_EQ(tracker.resolve("1", {}, 10001)->login, "source");
    EXPECT_EQ(tracker.resolve({}, "true", 10001)->displayName, "Source");
    EXPECT_TRUE(tracker.resolve("1", {}, 9999)->login.isEmpty());
    tracker.remember("other", "Other", 20000);
    EXPECT_TRUE(tracker.resolve("1", {}, 20001)->login.isEmpty());
    EXPECT_EQ(tracker.resolve("1", {}, 20000 + chatterino::RaidOriginTracker::WindowMs)->login,
              "other");
    EXPECT_TRUE(tracker.resolve("1", {}, 20001 + chatterino::RaidOriginTracker::WindowMs)->login.isEmpty());
}

TEST(RaidOriginTracker, IdentifiedInitiatorWithoutViewerMarker)
{
    chatterino::RaidOriginTracker tracker;
    tracker.remember("source", "Source", 10000, "12345");
    tracker.remember("other", "Other", 20000, "67890");
    // Replayed raid notices cannot consume capacity or erase their UID.
    for (int i = 0; i < 100; ++i)
        tracker.remember("source", "Source", 10000);
    ASSERT_TRUE(tracker.resolve({}, {}, 20001, "12345"));
    EXPECT_EQ(tracker.resolve({}, {}, 20001, "12345")->login, "source");
    EXPECT_EQ(tracker.resolve("1", {}, 20001, "67890")->login, "other");
    EXPECT_FALSE(tracker.resolve({}, {}, 20001, "unrelated"));
    EXPECT_FALSE(tracker.resolve("0", {}, 20001, "12345"));
    EXPECT_FALSE(tracker.resolve({}, {}, 9999, "12345"));
    EXPECT_FALSE(tracker.resolve({}, {}, 10001 + chatterino::RaidOriginTracker::WindowMs, "12345"));
    EXPECT_TRUE(tracker.resolve("1", {}, 20001, "unrelated")->login.isEmpty());
}

TEST(AutoModeration, LiteralWordsAndRewardRouting)
{
    const QString reward = "313969fe-cc9f-4a0a-83c6-172acbd96957";
    const QString other = "313969fe-cc9f-4a0a-83c6-172acbd96958";
    Config c{"111",true,true,{},{
        {Kind::Words,QStringLiteral("плохая фраза"),{},600,"reason",true},
        {Kind::RewardTimeout,reward,"Mute",600,"reward",true},
        {Kind::RewardUntimeout,other,"Unmute",1,"reward",true}
    }};
    ASSERT_TRUE(validate(c));
    EXPECT_EQ(match(c,QStringLiteral("Это ПЛОХАЯ ФРАЗА!"),{})->kind,Kind::Words);
    EXPECT_FALSE(match(c,QStringLiteral("фраза плохая"),{}));
    EXPECT_EQ(match(c,QStringLiteral("плохая фраза"),reward)->kind,Kind::RewardTimeout);
    EXPECT_EQ(match(c,"@example",other)->kind,Kind::RewardUntimeout);
    EXPECT_FALSE(match(c,QStringLiteral("плохая фраза"),"unrelated-reward"));
    c.enabled=false;
    EXPECT_FALSE(match(c,"@example",other));
}
TEST(AutoModeration, WordModesRespectUnicodeBoundariesAndLegacyEncoding)
{
    Config c{"111",true,false,{},{{Kind::Words,"p",{},600,"",true,WordDeleteAction,{}}}};
    EXPECT_TRUE(match(c,"apple",{})); // unchanged legacy substring behavior
    c.rules[0].matchMode=MatchMode::WholeWord;
    for (const auto &text : {"p","P","hello p!","(p)","p?"})
        EXPECT_TRUE(match(c,QString::fromLatin1(text),{})) << text;
    for (const auto &text : {"apple","pp","p2","_p","p_name","p2p"})
        EXPECT_FALSE(match(c,QString::fromLatin1(text),{})) << text;
    EXPECT_FALSE(match(c,QStringLiteral("pривет"),{}));
    EXPECT_FALSE(match(c,QStringLiteral("p\u0301"),{}));
    auto encoded=encode(c);
    const auto rule=encoded["rules"].toArray().first().toObject();
    EXPECT_FALSE(rule["enabled"].toBool(true));
    EXPECT_FALSE(rule["moduleEnabled"].toBool(true));
    EXPECT_TRUE(rule["matchEnabled"].toBool());
    const auto decoded=decode(encoded);
    ASSERT_TRUE(decoded);
    EXPECT_EQ(decoded->rules[0].matchMode,MatchMode::WholeWord);
    EXPECT_TRUE(decoded->rules[0].enabled);
    EXPECT_FALSE(match(*decoded,"apple",{}));
    c.rules[0].matchMode=MatchMode::Exact;
    EXPECT_TRUE(match(c," P ",{}));
    EXPECT_FALSE(match(c,"p!",{}));
    EXPECT_FALSE(match(c,"say p",{}));
    c.rules[0].matchMode=MatchMode::AllWords;
    c.rules[0].trigger="p test";
    EXPECT_TRUE(match(c,"TEST, then p!",{}));
    EXPECT_FALSE(match(c,"test apple",{}));
    EXPECT_FALSE(match(c,"testing p",{}));
    EXPECT_FALSE(match(c,"p",{}));
    EXPECT_FALSE(match(c,"p test","313969fe-cc9f-4a0a-83c6-172acbd96957"));
    c.rules[0].enabled=false;
    EXPECT_FALSE(decode(encode(c))->rules[0].enabled);
}
TEST(AutoModeration, HeldTimestampPreservesMillisecondPrecision)
{
    const auto held=heldTimestamp("2025-02-28T16:15:15.008668809Z");
    EXPECT_TRUE(held.isValid());
    EXPECT_EQ(held.time().msec(),8);
    EXPECT_EQ(heldTimestamp("2025-02-28T16:15:15Z").time().msec(),0);
    EXPECT_FALSE(heldTimestamp("2025-02-28T16:15:15").isValid());
    EXPECT_FALSE(heldTimestamp("invalid").isValid());
}
TEST(AutoModeration, BuiltInWordActionsUseTheSameMatchingForChatAndAutoMod)
{
    Rule timeout{Kind::Words,"word",{},60,"",true,{}, {}, MatchMode::WholeWord};
    Rule ban = timeout;
    ban.moduleAction = WordBanAction;
    Rule deletion = timeout;
    deletion.moduleAction = WordDeleteAction;
    Rule legacy = timeout;
    legacy.moduleAction = "held-only-ban";
    for (const auto &selected : {timeout, ban, deletion})
    {
        const Config config{"111", true, true, {}, {legacy, selected}};
        for (const auto *source : {"message", "held"})
        {
            EXPECT_FALSE(match(config, "keyword", {}, nullptr, QString::fromLatin1(source)));
            const auto result = match(config, "this word!", {}, nullptr, QString::fromLatin1(source));
            ASSERT_TRUE(result);
            EXPECT_EQ(result->moduleAction, selected.moduleAction);
            EXPECT_EQ(result->seconds, 60);
        }
    }
}

TEST(AutoModeration, ValidatesNicknameRolesAndFiniteTimeout)
{
    EXPECT_EQ(login("  @ExAmPlE_1 "), "example_1");
    EXPECT_TRUE(login("example, second").isEmpty());
    EXPECT_TRUE(login("@example 10m").isEmpty());
    EXPECT_TRUE(login("/timeout example").isEmpty());
    EXPECT_TRUE(protectedBadges("subscriber/1,moderator/1"));
    EXPECT_TRUE(protectedBadges("vip/1"));
    EXPECT_TRUE(protectedBadges("broadcaster/1"));
    EXPECT_FALSE(protectedBadges("subscriber/1"));
    EXPECT_FALSE(canRemoveTimeout(0,1000));
    EXPECT_FALSE(canRemoveTimeout(1500,1000));
    EXPECT_TRUE(canRemoveTimeout(3000,1000));
    EXPECT_FALSE(freshEvent(1000,32000));
    EXPECT_TRUE(freshEvent(1000,1001));
    EXPECT_FALSE(freshEvent(8000,1000));
}
TEST(AutoModeration, RewardTargetRejectsConflictingMentions)
{
    EXPECT_EQ(rewardTargetLogin("  @ExAmPlE_1 спасибо"), "example_1");
    EXPECT_EQ(rewardTargetLogin("example, second"), "example");
    EXPECT_TRUE(rewardTargetLogin("@example @second").isEmpty());
    EXPECT_TRUE(rewardTargetLogin("@example,@second").isEmpty());
    EXPECT_TRUE(rewardTargetLogin("mute @example").isEmpty());
    EXPECT_TRUE(rewardTargetLogin("please mute @example").isEmpty());
    EXPECT_EQ(rewardTargetLogin("@example please"), "example");
    EXPECT_EQ(rewardTargetLogin("example,second"), "example");
    EXPECT_EQ(rewardTargetLogin("example second"), "example");
    EXPECT_EQ(rewardTargetLogin(QStringLiteral("замуть @example, пожалуйста")), "example");
    EXPECT_TRUE(rewardTargetLogin("@invalid-name @second").isEmpty());
    EXPECT_TRUE(rewardTargetLogin("https://example.com").isEmpty());
    EXPECT_TRUE(rewardTargetLogin("email@example.com").isEmpty());
    EXPECT_TRUE(rewardTargetLogin("@abcdefghijklmnopqrstuvwxyz @second").isEmpty());
    EXPECT_TRUE(rewardTargetLogin(QStringLiteral("просто текст")).isEmpty());
}
TEST(AutoModeration, ProfileRoundTripAndDuplicateRules)
{
    Config c{"111",true,true,{"protected"},{
        {Kind::Words,"phrase",{},60,"test",true},
        {Kind::RewardTimeout,"313969fe-cc9f-4a0a-83c6-172acbd96957","Reward",600,"",true}
    }};
    const auto loaded=decode(encode(c));
    ASSERT_TRUE(loaded);
    EXPECT_EQ(encode(*loaded),encode(c));
    EXPECT_TRUE(loaded->dryRun);
    c.rules.append({Kind::Words,"PHRASE",{},60,"",true});
    EXPECT_FALSE(validate(c));
    c.rules.removeLast();
    c.rules.append({Kind::RewardUntimeout,c.rules.last().trigger,"Duplicate",1,"",true});
    EXPECT_FALSE(validate(c));
    c.rules.removeLast();
    c.rules[0].seconds=0;
    EXPECT_FALSE(validate(c));
}

TEST(AutoModeration, ManyGroupedWordRulesRoundTripWithoutChangingMatchOrder)
{
    const auto firstGroup = QStringLiteral("Смайлики");
    const auto secondGroup = QStringLiteral("Фразы");
    Config config{"111", true, false, {}, {}, {firstGroup, secondGroup}};
    config.rules.append(Rule{.kind = Kind::Words, .trigger = "p",
                             .moduleAction = WordDeleteAction,
                             .matchMode = MatchMode::WholeWord, .group = firstGroup});
    config.rules.append(Rule{.kind = Kind::Words, .trigger = "test p",
                             .moduleAction = WordBanAction, .group = secondGroup});
    for (int i = 0; i < 180; ++i)
    {
        config.rules.append(Rule{.kind = Kind::Words,
                                 .trigger = QStringLiteral("word%1 end").arg(i),
                                 .group = i % 2 == 0 ? firstGroup : secondGroup});
    }

    ASSERT_TRUE(validate(config));
    const auto loaded = decode(encode(config));
    ASSERT_TRUE(loaded);
    EXPECT_EQ(loaded->groups, config.groups);
    ASSERT_EQ(loaded->rules.size(), 182);
    EXPECT_EQ(loaded->rules.back().trigger, "word179 end");
    EXPECT_EQ(loaded->rules.back().group, secondGroup);
    EXPECT_EQ(encode(*loaded), encode(config));

    const auto emote = match(*loaded, "test P!", {});
    ASSERT_TRUE(emote);
    EXPECT_TRUE(isWordDelete(*emote));
    EXPECT_EQ(emote->group, firstGroup);
    EXPECT_FALSE(match(*loaded, "apple", {}));
    EXPECT_TRUE(match(*loaded, "word179 end", {}));

    auto other = config.rules.front();
    other.trigger = "P";
    other.group = secondGroup;
    config.rules.append(other);
    EXPECT_FALSE(validate(config));
}

TEST(AutoModeration, GroupsAreOptionalTrimmedAndCaseInsensitive)
{
    const Config config{"111", true, true, {}, {{Kind::Words, "phrase"}}};
    const auto legacy = encode(config);
    EXPECT_FALSE(legacy.contains("groups"));
    EXPECT_FALSE(legacy.value("rules").toArray().first().toObject().contains("group"));
    const auto unchanged = decode(legacy);
    ASSERT_TRUE(unchanged);
    EXPECT_TRUE(unchanged->groups.isEmpty());
    EXPECT_TRUE(unchanged->rules[0].group.isEmpty());
    EXPECT_EQ(encode(*unchanged), legacy);

    auto rule = legacy.value("rules").toArray().first().toObject();
    rule["group"] = QStringLiteral("  фразы ");
    auto stored = legacy;
    stored["groups"] = QJsonArray{QStringLiteral("  Фразы  "), QStringLiteral("Смайлики")};
    stored["rules"] = QJsonArray{rule};
    const auto grouped = decode(stored);
    ASSERT_TRUE(grouped);
    EXPECT_EQ(grouped->groups.front(), QStringLiteral("Фразы"));
    EXPECT_EQ(grouped->rules[0].group, grouped->groups.front());

    stored["groups"] = QJsonArray{QStringLiteral(" Фразы "), QStringLiteral("ФРАЗЫ")};
    EXPECT_FALSE(decode(stored));
    stored["groups"] = QJsonArray{QStringLiteral("Смайлики")};
    EXPECT_FALSE(decode(stored));
    stored["groups"] = QJsonArray{42};
    EXPECT_FALSE(decode(stored));
    stored["groups"] = "Groups must be an array";
    EXPECT_FALSE(decode(stored));

    EXPECT_FALSE(validGroupName(""));
    EXPECT_FALSE(validGroupName(" untrimmed "));
    EXPECT_FALSE(validGroupName("two\nlines"));
    EXPECT_FALSE(validGroupName(QStringLiteral("two\u2028lines")));
    EXPECT_FALSE(validGroupName(QString(65, u'a')));
    EXPECT_TRUE(validGroupName(QString(64, u'a')));

    auto invalid = *grouped;
    invalid.rules[0].kind = Kind::RewardUntimeout;
    invalid.rules[0].trigger = "313969fe-cc9f-4a0a-83c6-172acbd96957";
    EXPECT_FALSE(validate(invalid));
    EXPECT_FALSE(decode(encode(invalid)));
    invalid.rules[0].group.clear();
    EXPECT_TRUE(validate(invalid));
}

TEST(AutoModeration, PermanentWordBanAndOldRewardPresetsAreSafe)
{
    Rule word{Kind::Words,"fixture phrase",{},600,"reason",true,WordBanAction,{}};
    Rule reward{Kind::RewardTimeout,"313969fe-cc9f-4a0a-83c6-172acbd96957","Old",60,"",true,
                "adaptive-reward",{{"min-seconds",90}}};
    Config c{"111",true,true,{}, {word,reward}};
    ASSERT_TRUE(validate(c));
    const auto encoded=encode(c);
    EXPECT_FALSE(encoded["rules"].toArray().first().toObject()["enabled"].toBool(true));
    const auto decoded=decode(encoded);
    ASSERT_TRUE(decoded);
    EXPECT_EQ(encode(*decoded),encoded);
    ASSERT_TRUE(match(*decoded,"FIXTURE PHRASE",{}));
    EXPECT_TRUE(isWordBan(*match(*decoded,"FIXTURE PHRASE",{})));
    EXPECT_FALSE(match(*decoded,"target",reward.trigger));
    c.rules[1].moduleAction=WordBanAction;
    EXPECT_FALSE(validate(c));
    c.rules[1].moduleAction=WordDeleteAction;
    EXPECT_FALSE(validate(c));
    c.rules={Rule{Kind::Words,"delete",{},600,"",true,WordDeleteAction,{}}};
    const auto deletion=decode(encode(c));
    ASSERT_TRUE(deletion);
    ASSERT_TRUE(match(*deletion,"DELETE",{}));
    EXPECT_TRUE(isWordDelete(*match(*deletion,"DELETE",{})));
}

TEST(AutoModeration, RoleRosterMustBeCompleteAndAgreeWithCurrentModerator)
{
    const QJsonArray mods{QJsonObject{{"id","100"},{"login","moderator"}}};
    const QJsonArray vips{QJsonObject{{"id","300"},{"login","vip_person"}}};
    EXPECT_EQ(checkRoleSnapshot(mods,vips,"100","200","400","ordinary"),RoleSnapshot::Ordinary);
    EXPECT_EQ(checkRoleSnapshot(mods,vips,"100","200","300","vip_person"),RoleSnapshot::Protected);
    EXPECT_EQ(checkRoleSnapshot(mods,vips,"100","200","100","moderator"),RoleSnapshot::Protected);
    EXPECT_EQ(checkRoleSnapshot({},vips,"100","200","400","ordinary"),RoleSnapshot::Unknown);
    EXPECT_EQ(checkRoleSnapshot(mods,vips,"100","200","400","vip_person"),RoleSnapshot::Unknown);
    EXPECT_EQ(checkRoleSnapshot(mods,QJsonArray{QJsonObject{{"login","missing_id"}}},
                               "100","200","400","ordinary"),RoleSnapshot::Unknown);
    EXPECT_EQ(checkRoleSnapshot(mods,mods,"100","200","400","ordinary"),RoleSnapshot::Unknown);
}

TEST(AutoModeration, FullLegacyJournalRollsAndNeverReplaysReservations)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const auto path = directory.filePath("account.json");
    const auto row = [](int id) {
        return QJsonObject{{"id", QString::number(id)}, {"at", 1000000LL + id * 1000LL},
                           {"status", "Pending action"}};
    };
    QJsonArray legacy;
    for (int id = 1; id <= 4096; ++id)
        legacy.append(row(id));

    ActionHistory history;
    ActionLog file(path);
    ASSERT_TRUE(file.load(legacy, history));
    ASSERT_TRUE(file.write(row(4097)));
    auto updated = row(4097);
    updated.insert("status", "Action confirmed");
    ASSERT_TRUE(file.write(updated));
    ASSERT_TRUE(file.write(row(4098)));

    QFile tail(path + ".events");
    ASSERT_TRUE(tail.open(QIODevice::Append));
    ASSERT_EQ(tail.write("{"), 1);
    tail.close();
    ActionLog restart(path);
    ASSERT_TRUE(restart.load(legacy, history));
    EXPECT_EQ(history.entries.size(), 4096);
    EXPECT_FALSE(history.entries.contains("1"));
    EXPECT_EQ(history.entries.value("4097").value("status").toString(), "Action confirmed");
    EXPECT_EQ(history.entries.value("4098").value("status").toString(),
              "Action failed or unconfirmed; not retried");
    EXPECT_FALSE(history.put(row(4098), false));
    ASSERT_TRUE(restart.write(row(4099)));
    ASSERT_TRUE(tail.remove());
    EXPECT_FALSE(restart.write(row(4100)));
    EXPECT_FALSE(restart.write(row(4101)));
}

TEST(AutoModeration, BurstRetainsRecentKeysAndRateLimitIsPerRoom)
{
    ActionHistory history;
    for (int id = 1; id <= 4097; ++id)
    {
        const QJsonObject row{{"id", QString::number(id)}, {"at", 1000000}};
        ASSERT_TRUE(history.put(row, false));
    }
    EXPECT_TRUE(history.entries.contains("1"));
    history.entries["1"].insert("status", "Pending action");
    history.trim(1200000);
    EXPECT_TRUE(history.entries.contains("1"));
    EXPECT_FALSE(history.entries.contains("2"));
    EXPECT_EQ(history.order.size(), ActionHistory::limit);
    ActionGate gate;
    EXPECT_TRUE(gate.take("room1"));
    EXPECT_TRUE(gate.take("room2"));
    EXPECT_FALSE(gate.take("room1"));
}
