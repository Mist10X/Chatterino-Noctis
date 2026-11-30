#include "providers/twitch/AutoModerationRules.hpp"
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
TEST(AutoModeration, HeldMessageSkipsInapplicableChatRules)
{
    const Config c{"111",true,false,{},{
        {Kind::Words,"test",{},60,"",true},
        {Kind::Words,"test word",{},60,"",true,WordDeleteAction,{}},
        {Kind::Words,"word",{},60,"",true,WordBanAction,{},MatchMode::WholeWord}
    }};
    const auto result=match(c,"test word",{},nullptr,"held");
    ASSERT_TRUE(result);
    EXPECT_TRUE(isWordBan(*result));
    EXPECT_FALSE(isWordBan(*match(c,"test word",{})));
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
TEST(AutoModeration, RewardTargetUsesOnlyFirstNickname)
{
    EXPECT_EQ(rewardTargetLogin("  @ExAmPlE_1 спасибо"), "example_1");
    EXPECT_EQ(rewardTargetLogin("example, second"), "example");
    EXPECT_EQ(rewardTargetLogin("@example @second"), "example");
    EXPECT_EQ(rewardTargetLogin("@example,@second"), "example");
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
