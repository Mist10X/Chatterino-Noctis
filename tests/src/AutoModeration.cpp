#include "providers/twitch/BulkModeration.hpp"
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

TEST(AutoModeration, SpamRetainsCompatibleSeriesAndIsolatesRooms)
{
    AntiSpamConfig cfg;
    cfg.warn = true;
    cfg.windowSeconds = 120;
    SpamDetector d;
    SpamProgress info;
    const auto hit = [&](QString actor, QString id, qint64 at, QString text = "same") {
        return d.observe(cfg, actor, id, text, at, &info);
    };
    hit("5/1", "a", 100);
    hit("viewer/5/2", "b", 101);
    hit("51/1", "c", 102);
    hit("51/1", "d", 103);
    d.clearRoom("5");
    hit("5/1", "a", 105);
    EXPECT_EQ(info.step, SpamStep::Duplicate);
    hit("viewer/5/2", "e", 106);
    EXPECT_EQ(info.count, 1);
    auto previous = cfg;
    cfg.windowSeconds = 180;
    cfg.warning = "new";
    EXPECT_TRUE(previous.compatibleWith(cfg));
    EXPECT_EQ(hit("51/1", "f", 150000), SpamResult::Warn);
    info.acceptWarning();
    EXPECT_EQ(info.count, 3);
    EXPECT_EQ(hit("51/1", "g", 150001), SpamResult::None);
    EXPECT_EQ(info.step, SpamStep::AlreadyWarned);
    cfg.windowSeconds = 1;
    hit("51/1", "h", 151002);
    EXPECT_EQ(info.count, 1);
    EXPECT_EQ(info.step, SpamStep::Expired);
    hit("51/1", "i", 151003, "different");
    EXPECT_EQ(info.step, SpamStep::Changed);
    hit("51/1", "j", 151001);
    EXPECT_EQ(info.step, SpamStep::Late);
    cfg.ignoreCase = false;
    EXPECT_FALSE(previous.compatibleWith(cfg));
    cfg = previous;
    cfg.punish = true;
    EXPECT_FALSE(previous.compatibleWith(cfg));
}

TEST(AutoModeration, SpamConfigIsOptInAndRoundTrips)
{
    Config cfg{"1100", true, true};
    EXPECT_FALSE(encode(cfg).contains("antiSpam"));
    auto restored = decode(encode(cfg));
    ASSERT_TRUE(restored);
    EXPECT_FALSE(restored->spam.warn || restored->spam.punish);
    EXPECT_TRUE(restored->spam.ignoreSevenTVOnly);
    auto &spam = cfg.spam;
    spam.warn = spam.punish = true;
    spam.warning = "@{user} {count} in {seconds}";
    spam.reason = "reason";
    auto legacy = spam.encode();
    legacy.remove("ignoreSevenTVOnly");
    const auto migrated = AntiSpamConfig::decode(legacy);
    ASSERT_TRUE(migrated);
    EXPECT_TRUE(migrated->ignoreSevenTVOnly && migrated->warn && migrated->punish);
    legacy.insert("ignoreSevenTVOnly", "false");
    EXPECT_FALSE(AntiSpamConfig::decode(legacy));
    spam.ignoreSevenTVOnly = false;
    spam.ignoreInvisible = spam.ignoreSpaces = spam.ignoreCase = spam.consecutive = false;
    spam.warnAt = 4;
    spam.punishAt = 8;
    spam.windowSeconds = 12;
    spam.timeoutSeconds = 120;
    for (auto action : {SpamAction::Timeout, SpamAction::Delete, SpamAction::Ban})
    {
        spam.action = action;
        auto roundtrip = decode(encode(cfg));
        ASSERT_TRUE(roundtrip);
        EXPECT_TRUE(roundtrip->spam == spam);
    }
    EXPECT_EQ(spam.renderWarning("ViEwEr"), "@ViEwEr 4 in 12");
    spam.warning = "one\ntwo";
    EXPECT_TRUE(QStringList({"one", "two"}).contains(spam.renderWarning("x")));
    spam.punishAt = spam.warnAt;
    EXPECT_FALSE(validate(cfg));
    spam.punish = false;
    EXPECT_TRUE(validate(cfg));
    spam.warning = "ok\n /ban somebody";
    EXPECT_FALSE(validate(cfg));
    spam.warning.clear();
    EXPECT_FALSE(validate(cfg));
    spam.warn = false;
    spam.punish = true;
    EXPECT_TRUE(validate(cfg));
    auto invalid = spam.encode();
    invalid.remove("action");
    EXPECT_FALSE(AntiSpamConfig::decode(invalid));
    invalid.insert("action", 77);
    EXPECT_FALSE(AntiSpamConfig::decode(invalid));
}

TEST(AutoModeration, SpamIgnoresOnlyLaughterAndKeepsConsecutiveSemantics)
{
    for (const bool consecutive : {true, false})
    {
        SpamDetector detector;
        AntiSpamConfig cfg;
        cfg.consecutive = consecutive;
        cfg.ignoreCase = cfg.ignoreSpaces = false;
        cfg.warn = cfg.punish = true;
        cfg.warnAt = 2;
        cfg.punishAt = 3;
        SpamProgress progress;
        int serial = 0;
        const auto hit = [&](const QString &text) {
            ++serial;
            return detector.observe(cfg, "1/2", QString::number(serial), text, serial, &progress);
        };
        EXPECT_EQ(hit("haha 67"), SpamResult::None);
        for (const auto &laugh : {QStringLiteral("ХАХАХАХАХА"), QStringLiteral("АхаХАХ!!!"),
                                  QStringLiteral("ха ха-ха))"), QStringLiteral("ха\u200Bха"),
                                  QStringLiteral("hAhAhA"), QStringLiteral("XAXA")})
        {
            for (int i = 0; i < 6; ++i)
            {
                EXPECT_EQ(hit(laugh), SpamResult::None);
                EXPECT_EQ(progress.step, SpamStep::Laughter);
                EXPECT_EQ(progress.count, 0);
            }
        }
        if (consecutive)
            EXPECT_EQ(hit("haha 67"), SpamResult::None);
        EXPECT_EQ(hit("haha 67"), SpamResult::Warn);
        progress.acceptWarning();
        EXPECT_EQ(hit("haha 67"), SpamResult::Punish);
        EXPECT_EQ(hit(QStringLiteral("ахаха, текст")), SpamResult::None);
        EXPECT_EQ(hit(QStringLiteral("ахаха, текст")), SpamResult::Warn);
        EXPECT_EQ(hit("@hahaha"), SpamResult::None);
        EXPECT_EQ(hit("@hahaha"), SpamResult::Warn);
    }

    Config c{"111", true, true, {}, {{Kind::Words, "haha"}}};
    EXPECT_TRUE(match(c, "HAHA", {})); // An explicit moderation rule still takes priority.
}

TEST(AutoModeration, SpamWarningRequiresAcceptedSendForSameSeries)
{
    SpamDetector detector;
    AntiSpamConfig cfg;
    cfg.warn = cfg.punish = true;
    cfg.warnAt = 2;
    cfg.punishAt = 3;
    SpamProgress first, second;
    EXPECT_EQ(detector.observe(cfg, "1/2", "a", "echo", 1, &first), SpamResult::None);
    EXPECT_EQ(detector.observe(cfg, "1/3", "b", "echo", 1, &second), SpamResult::None);
    EXPECT_EQ(detector.observe(cfg, "1/2", "c", "echo", 2, &first), SpamResult::Warn);
    EXPECT_EQ(detector.observe(cfg, "1/3", "d", "echo", 2, &second), SpamResult::Warn);
    first.acceptWarning(); // the other warning hit the channel cooldown
    EXPECT_EQ(detector.observe(cfg, "1/2", "e", "echo", 3), SpamResult::Punish);
    EXPECT_EQ(detector.observe(cfg, "1/3", "f", "echo", 3, &second), SpamResult::Warn);
    EXPECT_EQ(detector.observe(cfg, "1/3", "g", "different", 4), SpamResult::None);
    second.acceptWarning(); // late acknowledgment must not arm a new series
    EXPECT_EQ(detector.observe(cfg, "1/3", "h", "different", 5, &second), SpamResult::Warn);
    EXPECT_EQ(detector.observe(cfg, "1/3", "i", "different", 6, &second), SpamResult::Warn);
    second.acceptWarning();
    EXPECT_EQ(detector.observe(cfg, "1/3", "j", "different", 7), SpamResult::Punish);
}

TEST(AutoModeration, SpamWindowsCountFreshUniqueMessagesPerAuthorAndRoom)
{
    SpamDetector detector;
    AntiSpamConfig cfg;
    cfg.warn = cfg.punish = true;
    auto hit = [&](const QString &event, const QString &text, qint64 at,
                   const QString &key = "1/2") {
        SpamProgress progress;
        const auto result = detector.observe(cfg, key, event, text, at, &progress);
        if (result == SpamResult::Warn)
            progress.acceptWarning();
        return result;
    };
    EXPECT_EQ(hit("a", "One  TWO", 1), SpamResult::None);
    EXPECT_EQ(hit("a", "one two", 1), SpamResult::None);
    EXPECT_EQ(hit("b", "one two", 1, "1/3"), SpamResult::None);
    EXPECT_EQ(hit("c", "one two", 1, "3/2"), SpamResult::None);
    EXPECT_EQ(hit("d", " one two ", 2), SpamResult::None);
    EXPECT_EQ(hit("e", QStringLiteral("one t\u200Bwo"), 3), SpamResult::Warn);
    EXPECT_EQ(hit("d", "one two", 2), SpamResult::None);
    EXPECT_EQ(hit("f", "one two", 4), SpamResult::None);
    EXPECT_EQ(hit("g", "one two", 5), SpamResult::Punish);
    EXPECT_EQ(hit("h", "one two", 6), SpamResult::None);
    EXPECT_EQ(hit("i", "one two", 7), SpamResult::None);
    EXPECT_EQ(hit("j", "another", 8), SpamResult::None);
    EXPECT_EQ(hit("k", "one two", 9), SpamResult::None);
    EXPECT_EQ(hit("l", "one two", 30010), SpamResult::None);
    EXPECT_EQ(hit("m", "one two", 30011), SpamResult::None);
    EXPECT_EQ(hit("n", "one two", 30012), SpamResult::Warn);
    detector.clear();
    cfg.warnAt = 2;
    cfg.punish = false;
    cfg.consecutive = false;
    cfg.ignoreCase = cfg.ignoreSpaces = cfg.ignoreInvisible = false;
    EXPECT_EQ(hit("a", "X", 1), SpamResult::None);
    EXPECT_EQ(hit("b", "x", 2), SpamResult::None);
    EXPECT_EQ(hit("c", "X ", 3), SpamResult::None);
    EXPECT_EQ(hit("d", QStringLiteral("X\u2063"), 4), SpamResult::None);
    EXPECT_EQ(hit("e", "X", 5), SpamResult::Warn);
    EXPECT_EQ(hit("f", "X", 6), SpamResult::None);
    EXPECT_EQ(hit("g", "X", 30007), SpamResult::None);
    EXPECT_EQ(hit("h", "X", 30008), SpamResult::Warn);
}

TEST(AutoModeration, WordRulesIgnoreMentionsUnlessExplicitlyTargeted)
{
    Config c{"111", true, false, {}, {{Kind::Words, "67", {}, 600, "", true, WordDeleteAction, {}}}};
    for (const auto &source : {QStringLiteral("message"), QStringLiteral("held")})
    {
        EXPECT_FALSE(match(c, "@Viewer67 hi", {}, nullptr, source));
        EXPECT_FALSE(match(c, "hi @67user, (@name_67)!", {}, nullptr, source));
        EXPECT_TRUE(match(c, "@viewer67 hi 67!", {}, nullptr, source));
        EXPECT_TRUE(match(c, "hello 1670", {}, nullptr, source));
        EXPECT_TRUE(match(c, "mail@site67.org", {}, nullptr, source));
        EXPECT_TRUE(match(c, "https://example.org/@name67", {}, nullptr, source));
    }
    c.rules[0].matchMode = MatchMode::AllWords;
    c.rules[0].trigger = "67 hello";
    EXPECT_FALSE(match(c, "hello @67", {}));
    EXPECT_TRUE(match(c, "hello @67 67", {}));
    c.rules[0].matchMode = MatchMode::Substring;
    c.rules[0].trigger = "@viewer67";
    EXPECT_TRUE(match(c, "@Viewer67 hi", {}));
    c.rules[0].matchMode = MatchMode::Exact;
    EXPECT_TRUE(match(c, "@Viewer67", {}));
    EXPECT_FALSE(match(c, "Viewer67", {}));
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

TEST(AutoModeration, CachedWordsRespectUnicodeBoundaries)
{
    EXPECT_FALSE(containsWholePhrase(QStringLiteral("a𐐀x"), "x"));
    EXPECT_FALSE(containsWholePhrase(QStringLiteral("x\u0301"), "x"));
    EXPECT_FALSE(containsWholePhrase("a_x", "x"));
    EXPECT_TRUE(containsWholePhrase("x_ x", "x"));
    EXPECT_TRUE(containsWholePhrase(QStringLiteral("🤖x!"), "x"));
}

TEST(AutoModeration, BatchReservationAndCompletionSurviveRestartInOrder)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const auto path = directory.filePath("account.json");
    ActionHistory history;
    ActionLog file(path);
    ASSERT_TRUE(file.load({}, history));
    QJsonObject a{{"id", "1"}, {"at", 1000000}, {"status", "Pending action"}};
    QJsonObject b{{"id", "2"}, {"at", 1000010}, {"status", "Pending action"}};
    ASSERT_TRUE(file.writeBatch({a, b}));
    a.insert("status", "Action confirmed");
    b.insert("status", "Skipped");
    ASSERT_TRUE(file.writeBatch({b, a}));
    ActionLog restart(path);
    ASSERT_TRUE(restart.load({}, history));
    EXPECT_EQ(history.entries.value("1"), a);
    EXPECT_EQ(history.entries.value("2"), b);
    ASSERT_TRUE(QFile::remove(path + ".events"));
    EXPECT_FALSE(restart.writeBatch({a, b}));
    EXPECT_FALSE(restart.write(a));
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


namespace {
using namespace chatterino;
class BulkModeration : public ::testing::Test
{
protected:
    QDateTime now = QDateTime::currentDateTimeUtc();
    std::vector<MessagePtr> log;
    auto msg(QString user, QString text, int age, QString badge = {})
    {
        auto m = std::make_shared<Message>();
        m->userID = user;
        m->loginName = "person67_" + user;
        m->channelName = "example";
        m->id = QString::number(log.size() + 1);
        m->messageText = text;
        m->serverReceivedTime = now.addSecs(-age);
        if (!badge.isEmpty()) m->twitchBadges.emplace_back(badge, "1");
        log.push_back(m);
        return m;
    }
    auto hits(const QString &q, int count = 10, bool whole = true)
    {
        return bulkmoderation::select(log, "example", "100", "99", q, whole, 5, count, now);
    }
};
TEST_F(BulkModeration, MostRecentUniqueAuthorsEvenWithOutOfOrderEvents)
{
    msg("1", "spoiler", 100);
    msg("2", "spoiler", 30);
    auto newest = msg("1", "SPOILER!", 5);
    msg("3", "spoiler", 92);
    log.push_back(newest);
    auto rows = hits("spoiler", 2);
    ASSERT_EQ(rows.size(), 2);
    EXPECT_EQ(rows[0].message, newest->id);
    EXPECT_EQ(rows[1].user, "2");
    EXPECT_EQ(hits("spoiler").size(), 3);
}
TEST_F(BulkModeration, OnlyBodyLiteralMatchingWithoutMentionsOrQuotedText)
{
    auto m = msg("1", "@test67 @67 спойлеры 167", 6);
    m->searchText = "67";
    m->replyParent = msg("2", "67", 700);
    EXPECT_TRUE(hits("67").empty());
    EXPECT_TRUE(hits("test67", 10, false).empty());
    EXPECT_TRUE(hits("спойлер").empty());
    EXPECT_EQ(hits("СпОйЛеР", 10, false).size(), 1);
    EXPECT_TRUE(hits(".*").empty());
    msg("3", "а, СПОЙЛЕР! 67", 2);
    EXPECT_EQ(hits("спойлер").size(), 1);
    EXPECT_EQ(hits("67").size(), 1);
}
TEST_F(BulkModeration, SkipsOtherChannelsOldDisabledReplayedAndProtected)
{
    for (auto flag : {MessageFlag::SharedMessage, MessageFlag::RecentMessage, MessageFlag::Disabled,
                      MessageFlag::System, MessageFlag::AutoMod, MessageFlag::Whisper, MessageFlag::Subscription})
        msg("2", "word", 21)->flags.set(flag);
    msg("3", "word", 15)->channelName = "different";
    msg("4", "word", 301);
    msg("5", "word", 1)->id.clear();
    msg("99", "word", 7);
    msg("100", "word", 8);
    for (auto badge : {"broadcaster", "moderator", "vip", "admin", "staff", "lead_moderator"})
    {
        msg(badge, "word", 7, badge);
    }
    msg("6", "word", 10);
    msg("6", "unrelated", 5, "vip");
    EXPECT_TRUE(hits("word").empty());
    auto m = msg("7", "word", 3);
    const auto rows = hits("word");
    ASSERT_EQ(rows.size(), 1);
    EXPECT_TRUE(bulkmoderation::unchanged(rows[0], m, "example", "100", "99"));
    m->flags.set(MessageFlag::Disabled);
    EXPECT_FALSE(bulkmoderation::unchanged(rows[0], m, "example", "100", "99"));
}
TEST_F(BulkModeration, InvalidInputNeverBroadensTheSearchOrTurnsTimeoutIntoBan)
{
    msg("1", "test", 0);
    EXPECT_TRUE(hits(" ").empty());
    EXPECT_TRUE(hits("test", 0).empty());
    EXPECT_TRUE(hits("test", 51).empty());
    EXPECT_EQ(bulkmoderation::seconds(10, 60), 600);
    EXPECT_EQ(bulkmoderation::seconds(14, 86400), 1209600);
    EXPECT_FALSE(bulkmoderation::seconds(15, 86400));
    EXPECT_FALSE(bulkmoderation::seconds(0, 60));
    EXPECT_FALSE(bulkmoderation::seconds(3, 0));
}
} // namespace
