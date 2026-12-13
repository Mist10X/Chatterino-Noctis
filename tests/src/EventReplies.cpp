// SPDX-License-Identifier: MIT
#include "providers/twitch/EventReplies.hpp"

#include "mocks/BaseApplication.hpp"
#include "providers/twitch/EventReplyPage.hpp"
#include "providers/twitch/RepeatCommand.hpp"
#include "providers/twitch/ReplyVariants.hpp"
#include "singletons/Paths.hpp"
#include "Test.hpp"

#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QTimer>
#include <QSet>

namespace chatterino::eventreply {
namespace {

const QString rewardId = "e8c47943-0004-44d8-9d4c-58845b380829";

TEST(EventReplies, ScopesRulesByRoomTypeRewardAndGiftThreshold)
{
    const Rules rules{
        {"100", Kind::PaidSubscription, {}, "Спасибо, @{ник}!", 1, 5, true},
        {"100", Kind::GiftBatch, {}, "@{user}, спасибо за {количество} сабок!", 3, 5, true},
        {"100", Kind::Raid, {}, "@{рейдер}, спасибо за рейд! {viewers}", 3, 5, true},
        {"100", Kind::Reward, rewardId, "Оценка ника @{ник}", 3, 5, true},
        {"200", Kind::PaidSubscription, {}, "Другая комната", 1, 5, false},
    };
    const Event sub{Kind::PaidSubscription, "sub", "100", "test_sub"};
    const auto subscription = match(rules, sub);
    ASSERT_TRUE(subscription);
    EXPECT_EQ(subscription->repeats, 1);
    EXPECT_EQ(render(subscription->text, sub), "Спасибо, @test_sub!");
    EXPECT_FALSE(match(rules, {Kind::PaidSubscription, "sub", "200", "test_sub"}));
    EXPECT_FALSE(match(rules, {Kind::GiftBatch, "gift", "100", "gifter", 4}));

    const Event gift{Kind::GiftBatch, "gift", "100", "gifter", 7};
    const auto gifts = match(rules, gift);
    ASSERT_TRUE(gifts);
    EXPECT_EQ(gifts->repeats, 3);
    EXPECT_EQ(render(gifts->text, gift), "@gifter, спасибо за 7 сабок!");

    const Event raid{Kind::Raid, "raid", "100", "raider", 42};
    const auto raided = match(rules, raid);
    ASSERT_TRUE(raided);
    EXPECT_EQ(render(raided->text, raid), "@raider, спасибо за рейд! 42");

    EXPECT_FALSE(match(rules, {Kind::Reward, "redeem", "100", "viewer"}));
    EXPECT_TRUE(match(rules, {Kind::Reward, "redeem", "100", "viewer", 0, rewardId}));
    EXPECT_FALSE(match(rules, {Kind::Reward, "redeem", "101", "viewer", 0, rewardId}));
    EXPECT_TRUE(render(" !тг 20", gift).isEmpty());
    EXPECT_TRUE(render(QString(501, u'a'), gift).isEmpty());
}

TEST(EventReplies, SavesSeparateAccountsAndRejectsDuplicateRules)
{
    mock::BaseApplication app;
    const Rule gift{"100", Kind::GiftBatch, {}, "Thanks, {user}!", 3, 5, true};
    const Rule raid{"100", Kind::Raid, {}, "Thanks, {raider}!", 20, 5, true};
    EXPECT_TRUE(loadRules("701").isEmpty());
    ASSERT_TRUE(saveRules("701", {gift, raid}).isEmpty());
    EXPECT_EQ(loadRules("701"), (Rules{gift, raid}));
    EXPECT_TRUE(loadRules("702").isEmpty());
    EXPECT_FALSE(saveRules("701", {gift, gift}).isEmpty());
    auto invalid = raid;
    invalid.repeats = repeatcommand::MaxMessages + 1;
    EXPECT_FALSE(saveRules("701", {invalid}).isEmpty());
    EXPECT_EQ(loadRules("701"), (Rules{gift, raid}));
    EXPECT_TRUE(QFile::exists(QDir(app.getPaths().settingsDirectory)
                                  .filePath("noctis-event-replies-701.json")));
    EXPECT_FALSE(QFile::exists(QDir(app.getPaths().settingsDirectory)
                                   .filePath("twitch-auto-replies.json")));
    EXPECT_FALSE(saveRules("../701", {raid}).isEmpty());
}

TEST(EventReplies, ReadsLegacyVariablesAndSavesTheirEnglishNames)
{
    mock::BaseApplication app;
    const auto path = QDir(app.getPaths().settingsDirectory)
                          .filePath("noctis-event-replies-703.json");
    const auto legacy = QStringLiteral(R"({"schema":1,"rules":[{
        "roomId":"100","kind":"raid","rewardId":"","text":"@{рейдер} · {зрителей} · {custom}",
        "repeats":1,"minimumGifts":5,"enabled":true}]})").toUtf8();
    QFile file(path);
    ASSERT_TRUE(file.open(QIODevice::WriteOnly));
    ASSERT_EQ(file.write(legacy), legacy.size());
    file.close();

    const auto rules = loadRules("703");
    ASSERT_EQ(rules.size(), 1);
    EXPECT_EQ(rules[0].text, QStringLiteral("@{raider} · {viewers} · {custom}"));
    EXPECT_EQ(render(rules[0].text, {Kind::Raid, "raid", "100", "test_raider", 42}),
              QStringLiteral("@test_raider · 42 · {custom}"));
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    EXPECT_EQ(file.readAll(), legacy);
    file.close();
    ASSERT_TRUE(saveRules("703", rules).isEmpty());
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    EXPECT_TRUE(file.readAll().contains("@{raider}"));
}

#if MOLTORINO_ENABLE_CHANNEL_POINT_REWARDS
TEST(EventReplyPage, ConfiguresTwoVerifiedChannelsAndRejectsRemovedRole)
{
    mock::BaseApplication app;
    const QString account = "704";
    const QString login = "firstchannel";
    const QString secondLogin = "secondchannel";
    const QString firstRoom = "1401";
    const QString secondRoom = "1402";
    QHash<QString, QString> verified{{login, firstRoom}, {secondLogin, secondRoom}};
    int catalogRequests = 0;
    EventReplyPage page(nullptr, account, "moderator",
        [&](const QString &name, const QString &room) {
            return !room.isEmpty() && verified.value(name) == room;
        },
        [&](const QString &name, auto success, auto) {
            EXPECT_EQ(name, login);
            ++catalogRequests;
            GqlChannelPointRewards result;
            result.channelId = firstRoom;
            result.rewards.append({.id = rewardId, .title = "Plain custom reward"});
            success(std::move(result));
        });
    page.setRooms(verified);
    auto *picker = page.findChild<QComboBox *>("EventReplyChannel");
    auto *add = page.findChild<QPushButton *>("EventReplyAdd");
    auto *save = page.findChild<QPushButton *>("EventReplySave");
    auto *reward = page.findChild<QComboBox *>("EventReplyReward");
    auto *kind = page.findChild<QComboBox *>("EventReplyKind");
    auto *repeats = page.findChild<QSpinBox *>("EventReplyRepeats");
    auto *delay = page.findChild<QSpinBox *>("EventReplyDelay");
    ASSERT_NE(delay, nullptr);
    EXPECT_EQ(delay->value(), 0);
    auto *text = page.findChild<QPlainTextEdit *>("EventReplyText");
    ASSERT_TRUE(picker && add && save && reward && kind && repeats && text);
    ASSERT_EQ(picker->count(), 2);
    picker->setCurrentIndex(picker->findData(firstRoom));
    page.setOpen(true);
    add->click();
    ASSERT_EQ(catalogRequests, 1);
    ASSERT_GE(reward->findData(rewardId), 0);
    reward->setCurrentIndex(reward->findData(rewardId));
    text->setPlainText(QStringLiteral("Reward for @{ник}\nCheers @{ник}"));
    repeats->setValue(20);
    delay->setValue(2);
    save->click();
    const auto firstSaved = loadRules(account);
    ASSERT_EQ(firstSaved.size(), 1);
    EXPECT_EQ(firstSaved[0].roomId, firstRoom);
    EXPECT_EQ(firstSaved[0].rewardId, rewardId);
    EXPECT_EQ(firstSaved[0].text, "Reward for @{user}");
    EXPECT_EQ(firstSaved[0].replyVariants, QStringList{"Cheers @{user}"});
    EXPECT_EQ(text->toPlainText(), "Reward for @{user}\nCheers @{user}");
    EXPECT_EQ(firstSaved[0].repeats, 20);
    EXPECT_EQ(firstSaved[0].delaySeconds, 2);

    page.setOpen(false);
    picker->setCurrentIndex(picker->findData(secondRoom));
    add->click();
    kind->setCurrentIndex(kind->findData(static_cast<int>(Kind::Raid)));
    text->setPlainText(QStringLiteral("@{рейдер} brought {зрителей}"));
    verified.remove(secondLogin);
    save->click();
    EXPECT_EQ(loadRules(account), firstSaved);

    verified.insert(secondLogin, secondRoom);
    save->click();
    const auto saved = loadRules(account);
    ASSERT_EQ(saved.size(), 2);
    EXPECT_EQ(saved[1].roomId, secondRoom);
    EXPECT_EQ(saved[1].kind, Kind::Raid);
    EXPECT_EQ(saved[1].text, "@{raider} brought {viewers}");
}
#endif

TEST(EventReplies, SelectsVariantsAndPersistsThemWithLegacyFirstText)
{
    mock::BaseApplication app;
    Rule raid{"100", Kind::Raid, {}, {}, 3, 5, true};
    replyvariants::readEditor(QStringLiteral(" Thanks, {raider}! \n\n Welcome, {viewers} viewers! "),
                              raid.text, raid.replyVariants);
    ASSERT_EQ(raid.text, "Thanks, {raider}!");
    ASSERT_EQ(raid.replyVariants, QStringList{"Welcome, {viewers} viewers!"});
    EXPECT_EQ(replyvariants::editorText(raid.text, raid.replyVariants),
              "Thanks, {raider}!\nWelcome, {viewers} viewers!");

    const Event event{Kind::Raid, "raid", "100", "guest", 42};
    QRandomGenerator random(42);
    QSet<QString> outputs;
    const auto expand = [&](const QString &text) { return render(text, event); };
    for (int i = 0; i < 16; ++i)
        outputs.insert(replyvariants::choose(raid.text, raid.replyVariants, expand, random));
    EXPECT_EQ(outputs, (QSet<QString>{"Thanks, guest!", "Welcome, 42 viewers!"}));
    EXPECT_EQ(replyvariants::choose(QString{}, raid.replyVariants, expand, random),
              "Welcome, 42 viewers!");

    ASSERT_TRUE(saveRules("704", {raid}).isEmpty());
    const QDir settings(app.getPaths().settingsDirectory);
    QFile saved(settings.filePath("noctis-event-replies-704.json"));
    ASSERT_TRUE(saved.copy(settings.filePath("noctis-event-replies-705.json")));
    const auto reopened = loadRules("705");
    ASSERT_EQ(reopened, Rules{raid});
    EXPECT_TRUE(outputs.contains(renderReply(reopened.front(), event)));

    raid.replyVariants.append("/ban guest");
    EXPECT_FALSE(saveRules("705", {raid}).isEmpty());
    EXPECT_EQ(loadRules("705"), reopened);
}

TEST(EventReplies, QueuesEventSeriesBehindCommandsAndCancelsOnSwitch)
{
    repeatcommand::Batch queue;
    QString order;
    QEventLoop loop;
    QTimer::singleShot(3000, &loop, &QEventLoop::quit);
    ASSERT_TRUE(queue.start(2, [&] {
        order += u'c';
        return true;
    }));
    ASSERT_TRUE(queue.enqueue(3, [&] {
        order += u'g';
        return true;
    }));
    ASSERT_TRUE(queue.enqueue(1, [&] {
        order += u'r';
        loop.quit();
        return true;
    }));
    EXPECT_FALSE(queue.start(1, [] { return true; }));
    loop.exec();
    EXPECT_EQ(order, "ccgggr");
    EXPECT_FALSE(queue.active());

    ASSERT_TRUE(queue.enqueue(2, [&] {
        order += u'g';
        return true;
    }));
    ASSERT_TRUE(queue.enqueue(2, [&] {
        order += u'r';
        return true;
    }));
    queue.cancel();
    QEventLoop stopped;
    QTimer::singleShot(4 * repeatcommand::IntervalMs, &stopped, &QEventLoop::quit);
    stopped.exec();
    EXPECT_EQ(order, "ccgggr");
    EXPECT_FALSE(queue.active());
}

}  // namespace
}  // namespace chatterino::eventreply
