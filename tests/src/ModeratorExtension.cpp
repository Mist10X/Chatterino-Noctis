#include "providers/twitch/ModeratorExtension.hpp"
#include "providers/twitch/AutoModerationRules.hpp"
#include "Test.hpp"
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <openssl/evp.h>

using namespace chatterino::moderatorextension;
namespace {
struct FixtureSigner {
    std::unique_ptr<EVP_PKEY,decltype(&EVP_PKEY_free)> key{nullptr,EVP_PKEY_free};
    QByteArray pub;
    FixtureSigner()
    {
        std::unique_ptr<EVP_PKEY_CTX,decltype(&EVP_PKEY_CTX_free)> ctx(
            EVP_PKEY_CTX_new_id(EVP_PKEY_ED25519,nullptr),EVP_PKEY_CTX_free);
        EVP_PKEY *tmp=nullptr;
        if(!ctx || EVP_PKEY_keygen_init(ctx.get())!=1 || EVP_PKEY_keygen(ctx.get(),&tmp)!=1)return;
        key.reset(tmp);
        size_t len=32;pub.resize(32);
        if(EVP_PKEY_get_raw_public_key(key.get(),reinterpret_cast<unsigned char *>(pub.data()),&len)!=1)pub.clear();
    }
    QByteArray envelope(QJsonObject payload)
    {
        const auto raw=QJsonDocument(payload).toJson(QJsonDocument::Compact);
        std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)> c(EVP_MD_CTX_new(),EVP_MD_CTX_free);
        QByteArray sig(64,0);size_t size=64;
        if(!c || EVP_DigestSignInit(c.get(),nullptr,nullptr,nullptr,key.get())!=1 ||
           EVP_DigestSign(c.get(),reinterpret_cast<unsigned char *>(sig.data()),&size,
             reinterpret_cast<const unsigned char *>(raw.constData()),raw.size())!=1)return {};
        return QJsonDocument(QJsonObject{{"payload",QString::fromLatin1(raw.toBase64())},
            {"signature",QString::fromLatin1(sig.toBase64())}}).toJson();
    }
};
QJsonObject fixture(int revision)
{
    return {{"type","noctis-moderator-extension"},{"schema",1},{"host_api",1},{"revision",revision},
        {"version",QString("1.%1.0").arg(revision-1)},
        {"labels",QJsonObject{{"rewards",QJsonObject{{"en","Reward rules"},{"ru","Правила наград"}}}}},
        {"pages",QJsonArray{QJsonObject{{"title",QJsonObject{{"en","Guide"},{"ru","Справка"}}},
            {"body",QJsonObject{{"en","Test"},{"ru","Тест"}}}}}},
        {"reward_actions",revision==1?QJsonArray{}:QJsonArray{QJsonObject{{"id","random-timeout"},
            {"title",QJsonObject{{"en","Random timeout"},{"ru","Случайный мут"}}},
            {"minimum_seconds",60},{"maximum_seconds",180}}}}};
}
}
TEST(ModeratorExtension, SignedAtomicUpdateDeferredAndPersistent)
{
    FixtureSigner signer;
    ASSERT_EQ(signer.pub.size(),32);
    QTemporaryDir profile;
    ASSERT_TRUE(profile.isValid());
    const auto path=profile.filePath("module.json");
    const auto v1=signer.envelope(fixture(1)),v2=signer.envelope(fixture(2));
    Store store(path,signer.pub);
    EXPECT_EQ(store.active().revision,0);
    EXPECT_EQ(store.offer(v1),Store::Result::Activated);
    EXPECT_EQ(store.active().revision,1);
    store.beginUi();store.beginUi();
    EXPECT_EQ(store.offer(v2),Store::Result::Deferred);
    EXPECT_EQ(store.active().revision,1);
    EXPECT_TRUE(store.pending());
    EXPECT_EQ(store.offer(v1),Store::Result::Rejected);
    store.endUi();EXPECT_EQ(store.active().revision,1);
    store.endUi();EXPECT_EQ(store.active().revision,2);
    EXPECT_FALSE(store.pending());
    const auto action=store.active().rewardAction("random-timeout");
    ASSERT_TRUE(action);
    EXPECT_EQ(action->minimumSeconds,60);
    EXPECT_EQ(action->maximumSeconds,180);
    EXPECT_EQ(store.offer(v2),Store::Result::Unchanged);
    Store restarted(path,signer.pub);
    EXPECT_EQ(restarted.active().revision,2);
    EXPECT_EQ(restarted.active().rewardActions.size(),1);
    EXPECT_EQ(restarted.offer(v1),Store::Result::Rejected);
}
TEST(ModeratorExtension, RejectsUntrustedAndIncompatiblePackages)
{
    FixtureSigner signer,other;
    Store store({},signer.pub);
    EXPECT_EQ(store.offer(other.envelope(fixture(1))),Store::Result::Rejected);
    auto bad=fixture(1);bad["host_api"]=4;
    EXPECT_EQ(store.offer(signer.envelope(bad)),Store::Result::Rejected);
    bad=fixture(2);bad["allowed_twitch_ids"]=QJsonArray{"999"};
    EXPECT_EQ(store.offer(signer.envelope(bad)),Store::Result::Rejected);
    bad=fixture(2);
    auto actions=bad["reward_actions"].toArray();
    auto action=actions[0].toObject();action["minimum_seconds"]=0;actions[0]=action;
    bad["reward_actions"]=actions;
    EXPECT_EQ(store.offer(signer.envelope(bad)),Store::Result::Rejected);
    EXPECT_EQ(store.active().revision,0);
}
TEST(ModeratorExtension, PreservesOldRulesAndDisablesPresetOnOlderHosts)
{
    using namespace chatterino::automoderation;
    Config c{"100",true,true,{},{Rule{Kind::RewardTimeout,
        "313969fe-cc9f-4a0a-83c6-172acbd96957","Mute",600,"reason",true}}};
    const auto original=encode(c);
    EXPECT_FALSE(original["rules"].toArray()[0].toObject().contains("moduleAction"));
    ASSERT_TRUE(decode(original));
    EXPECT_EQ(encode(*decode(original)),original);
    c.rules[0].moduleAction="random-timeout";
    const auto encoded=encode(c);
    EXPECT_FALSE(encoded["rules"].toArray()[0].toObject()["enabled"].toBool(true));
    ASSERT_TRUE(decode(encoded));
    EXPECT_TRUE(decode(encoded)->rules[0].enabled);
    EXPECT_EQ(decode(encoded)->rules[0].moduleAction,"random-timeout");
}
TEST(ModeratorExtension, V2LayoutAndTypedWorkflowCanAddActions)
{
    auto spec=fixture(3);
    spec["host_api"]=2;
    spec["layout"]=QJsonObject{{"reply_tabs",QJsonArray{"timer","rules","options"}},
        {"moderation_tabs",QJsonArray{"rewards","history","words"}}};
    const auto action=QJsonDocument::fromJson(R"({
      "id":"choose-action","title":{"en":"Choose","ru":"Выбор"},"sources":["message","reward"],
      "fields":[
        {"id":"mode","type":"choice","title":{"en":"Mode","ru":"Режим"},"default":"timeout",
         "choices":[{"id":"timeout","title":{"en":"Timeout","ru":"Мут"}},
                    {"id":"reply","title":{"en":"Reply","ru":"Ответ"}}]},
        {"id":"seconds","type":"integer","title":{"en":"Seconds","ru":"Секунды"},"default":90,"minimum":1,"maximum":600},
        {"id":"enabled","type":"boolean","title":{"en":"Active","ru":"Активно"},"default":true},
        {"id":"message","type":"text","title":{"en":"Reply","ru":"Ответ"},"default":"Welcome","maximum":100}],
      "program":{"operation":{"if":[{"param":"enabled"},{"param":"mode"},"skip"]},
        "seconds":{"param":"seconds"},"text":{"concat":[{"param":"message"}," ",{"event":"target"}]}}
    })").object();
    spec["reward_actions"]=QJsonArray{action};
    FixtureSigner signer;
    const auto bundle=verify(signer.envelope(spec),signer.pub);
    ASSERT_TRUE(bundle);
    EXPECT_EQ(bundle->replyOrder.front(),"timer");
    EXPECT_EQ(bundle->moderationOrder.front(),"rewards");
    const auto profile=bundle->rewardAction("choose-action");
    ASSERT_TRUE(profile);
    const QJsonObject event{{"source","reward"},{"target","alice"}};
    auto result=decide(*profile,{},event);
    ASSERT_TRUE(result);
    EXPECT_EQ(result->operation,Operation::Timeout);
    EXPECT_EQ(result->seconds,90);
    result=decide(*profile,{{"mode","reply"}},event);
    ASSERT_TRUE(result);
    EXPECT_EQ(result->operation,Operation::Reply);
    EXPECT_EQ(result->reply,"Welcome alice");
    result=decide(*profile,{{"enabled",false}},event);
    ASSERT_TRUE(result);
    EXPECT_EQ(result->operation,Operation::Skip);
    EXPECT_FALSE(decide(*profile,{{"seconds",0}},event));
    EXPECT_FALSE(decide(*profile,{{"mode","reply"},{"message","/ban"}},event));
    EXPECT_FALSE(decide(*profile,{},{{"source","unsupported"}}));
    // Parameters and acknowledgement survive encoding without altering legacy rules.
    using namespace chatterino::automoderation;
    Config config{"100",true,true,{},{Rule{Kind::Words,"phrase",{},600,{},true,
        "choose-action",{{"seconds",120},{"mode","timeout"}}}}};
    ASSERT_TRUE(decode(encode(config)));
    EXPECT_EQ(decode(encode(config))->rules[0].moduleParameters,config.rules[0].moduleParameters);
}
TEST(ModeratorExtension, V2RejectsUnknownExpressionsAndDuplicateLayout)
{
    auto spec=fixture(3);spec["host_api"]=2;
    spec["layout"]=QJsonObject{{"reply_tabs",QJsonArray{"rules","rules","timer"}}};
    FixtureSigner signer;
    EXPECT_FALSE(verify(signer.envelope(spec),signer.pub));
    spec.remove("layout");
    spec["reward_actions"]=QJsonArray{QJsonObject{{"id","bad"},{"title",QJsonObject{{"en","Bad"},{"ru","Ошибка"}}},
        {"sources",QJsonArray{"message"}},{"fields",QJsonArray{}},
        {"program",QJsonObject{{"operation",QJsonObject{{"os",QJsonArray{"anything"}}}}}}}};
    EXPECT_FALSE(verify(signer.envelope(spec),signer.pub));
    EXPECT_TRUE(claimReplyEvent("fixture-room","fixture-id"));
    EXPECT_FALSE(claimReplyEvent("fixture-room","fixture-id"));
    EXPECT_TRUE(claimReplyEvent("another-room","fixture-id"));
}

TEST(ModeratorExtension, V3SignedModesAndEventActionsUpdateWithoutChangingRules)
{
    using namespace chatterino::automoderation;
    FixtureSigner signer;
    auto first=fixture(5);
    first["host_api"]=3;
    const auto exact=QJsonDocument::fromJson(R"({
        "id":"exact-case","title":{"en":"Exact case","ru":"Точный регистр"},
        "condition":{"eq":[{"trim":[{"event":"message"}]},{"trim":[{"event":"trigger"}]}]}
    })").object();
    first["word_matchers"]=QJsonArray{exact};
    const auto held=QJsonDocument::fromJson(R"({
        "id":"held-ban","title":{"en":"Held ban","ru":"Бан за AutoMod"},
        "sources":["held"],"fields":[],"program":{"operation":"ban"}
    })").object();
    first["reward_actions"]=QJsonArray{held};
    auto next=first;
    next["revision"]=6;
    const auto any=QJsonDocument::fromJson(R"({
        "id":"any-word","title":{"en":"Any word","ru":"Любое слово"},
        "condition":{"any-word":[{"event":"message"},{"event":"trigger"}]}
    })").object();
    const auto del=QJsonDocument::fromJson(R"({
        "id":"delete-rule","title":{"en":"Delete","ru":"Удалить"},
        "sources":["message"],"fields":[],"program":{"operation":"delete"}
    })").object();
    next["word_matchers"]=QJsonArray{exact,any};
    next["reward_actions"]=QJsonArray{held,del};
    QTemporaryDir folder;
    ASSERT_TRUE(folder.isValid());
    Store store(folder.filePath("extension.json"),signer.pub);
    ASSERT_EQ(store.offer(signer.envelope(first)),Store::Result::Activated);
    ASSERT_TRUE(store.active().wordMatcher("exact-case"));
    EXPECT_FALSE(store.active().wordMatcher("any-word"));
    Config c{"100",true,true,{},{{Kind::Words,"p",{},600,{},true,
        "held-ban",{},MatchMode::Substring,"exact-case"}}};
    const auto saved=encode(c);
    const auto row=saved["rules"].toArray().first().toObject();
    EXPECT_FALSE(row["enabled"].toBool(true));
    EXPECT_FALSE(row["moduleEnabled"].toBool(true));
    EXPECT_TRUE(row["matcherEnabled"].toBool());
    ASSERT_TRUE(decode(saved));
    EXPECT_EQ(encode(*decode(saved)),saved);
    EXPECT_FALSE(match(c," p ",{},&store.active(),"held"));
    auto builtIn = c;
    builtIn.rules[0].moduleAction = WordBanAction;
    EXPECT_TRUE(match(builtIn," p ",{},&store.active(),"held"));
    EXPECT_FALSE(match(builtIn,"P",{},&store.active(),"held"));
    EXPECT_TRUE(match(builtIn,"p",{},&store.active(),"message"));
    EXPECT_FALSE(match(c,"p",{})); // missing bundle never falls back
    const auto heldAction=store.active().rewardAction("held-ban");
    ASSERT_TRUE(heldAction);
    const auto decision=decide(*heldAction,{},{{"source","held"}});
    ASSERT_TRUE(decision);
    EXPECT_EQ(decision->operation,Operation::Ban);
    EXPECT_FALSE(decide(*heldAction,{},{{"source","reward"}}));
    store.beginUi();
    EXPECT_EQ(store.offer(signer.envelope(next)),Store::Result::Deferred);
    EXPECT_FALSE(store.active().wordMatcher("any-word"));
    store.endUi();
    ASSERT_EQ(store.active().revision,6);
    EXPECT_EQ(store.active().hostApi,3);
    auto legacyTrack=fixture(9);
    legacyTrack["host_api"]=2;
    EXPECT_EQ(store.offer(signer.envelope(legacyTrack)),Store::Result::Rejected);
    EXPECT_EQ(store.active().revision,6);
    EXPECT_TRUE(store.active().wordMatcher("any-word"));
    EXPECT_EQ(encode(c),saved);
    const auto newAction=store.active().rewardAction("delete-rule");
    ASSERT_TRUE(newAction);
    const auto deletion=decide(*newAction,{},{{"source","message"}});
    ASSERT_TRUE(deletion);
    EXPECT_EQ(deletion->operation,Operation::DeleteMessage);
    EXPECT_FALSE(decide(*newAction,{},{{"source","held"}}));
    c.rules[0].moduleMatcher="any-word";
    c.rules[0].moduleAction=WordDeleteAction;
    c.rules[0].trigger="p ping";
    EXPECT_TRUE(match(c,"hello p!",{},&store.active()));
    EXPECT_FALSE(match(c,"apple apples",{},&store.active()));
    auto removed=next;
    removed["revision"]=7;
    removed["word_matchers"]=QJsonArray{exact};
    EXPECT_EQ(store.offer(signer.envelope(removed)),Store::Result::Activated);
    EXPECT_FALSE(match(c,"p",{},&store.active()));
    EXPECT_EQ(decode(encode(c))->rules[0].moduleMatcher,"any-word");
    Store reopened(folder.filePath("extension.json"),signer.pub);
    EXPECT_EQ(reopened.active().revision,7);
    EXPECT_EQ(reopened.offer(signer.envelope(next)),Store::Result::Rejected);
}

TEST(ModeratorExtension, V3RejectsUnsafeOrUnboundedMatcherAndActionDefinitions)
{
    FixtureSigner signer;
    auto spec=fixture(5);
    spec["host_api"]=3;
    auto matcher=QJsonObject{{"id","bad"},{"title",QJsonObject{{"en","Bad"},{"ru","Ошибка"}}},
                            {"condition",true}};
    spec["word_matchers"]=QJsonArray{matcher};
    EXPECT_FALSE(verify(signer.envelope(spec),signer.pub));
    matcher["condition"]=QJsonObject{{"open-file",QJsonArray{QJsonObject{{"event","message"}},QJsonObject{{"event","trigger"}}}}};
    spec["word_matchers"]=QJsonArray{matcher};
    EXPECT_FALSE(verify(signer.envelope(spec),signer.pub));
    matcher["condition"]=QJsonObject{{"eq",QJsonArray{QJsonObject{{"event","message"}},QJsonObject{{"event","trigger"}}}}};
    spec["word_matchers"]=QJsonArray{matcher,matcher};
    EXPECT_FALSE(verify(signer.envelope(spec),signer.pub));
    spec["word_matchers"]=QJsonArray{matcher};
    spec["host_api"]=2;
    EXPECT_FALSE(verify(signer.envelope(spec),signer.pub));
    spec["host_api"]=3;
    auto action=QJsonDocument::fromJson(R"({
        "id":"bad-source","title":{"en":"Bad","ru":"Ошибка"},
        "sources":["held","reward","message"],"fields":[],"program":{"operation":"delete"}
    })").object();
    spec["reward_actions"]=QJsonArray{action};
    const auto bundle=verify(signer.envelope(spec),signer.pub);
    ASSERT_TRUE(bundle);
    const auto safeAction=bundle->rewardAction("bad-source");
    ASSERT_TRUE(safeAction);
    EXPECT_FALSE(decide(*safeAction,{},{{"source","held"}}));
    EXPECT_FALSE(decide(*safeAction,{},{{"source","reward"}}));
    action["program"]=QJsonObject{{"operation","ban"}};
    spec["reward_actions"]=QJsonArray{action};
    const auto ban=verify(signer.envelope(spec),signer.pub);
    ASSERT_TRUE(ban);
    EXPECT_FALSE(decide(*ban->rewardAction("bad-source"),{},{{"source","reward"}}));
}

TEST(ModeratorExtension, V3ModerationPackageUsesExistingModesAndHeldAction)
{
    using namespace chatterino::automoderation;
    const auto path=qEnvironmentVariable("NOCTIS_MODERATION_PACKAGE");
    if(path.isEmpty())GTEST_SKIP()<<"Local signed moderation package not provided";
    QFile file(path);
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    const auto envelope=file.readAll();
    QTemporaryDir profile;
    ASSERT_TRUE(profile.isValid());
    Store store(profile.filePath("extension.json"),ownerKey());
    ASSERT_EQ(store.offer(envelope),Store::Result::Activated);
    const auto &bundle=store.active();
    EXPECT_EQ(bundle.hostApi,3);
    EXPECT_EQ(bundle.revision,7);
    EXPECT_EQ(bundle.version,"3.2.0");
    EXPECT_TRUE(bundle.wordMatchers.isEmpty()); // avoid duplicate built-in modes
    for(const auto key:{"word_substring","word_whole","word_exact","word_all","word_ban","word_hint"})
        EXPECT_TRUE(bundle.labels.contains(key));
    EXPECT_TRUE(bundle.rewardAction("random-timeout-1-3-min"));
    EXPECT_TRUE(bundle.rewardAction("adaptive-reward"));
    const auto action=bundle.rewardAction("held-only-ban");
    ASSERT_TRUE(action);
    const auto outcome=decide(*action,{},{{"source","held"}});
    ASSERT_TRUE(outcome);
    EXPECT_EQ(outcome->operation,Operation::Ban);
    EXPECT_FALSE(decide(*action,{},{{"source","message"}}));
    EXPECT_FALSE(decide(*action,{},{{"source","reward"}}));
    const auto check=[&](MatchMode mode,QString trigger,QString yes,QString no){
        const Config config{"42",true,true,{},{
            {Kind::Words,trigger,{},600,{},true,"held-only-ban",{},mode}
        }};
        const auto encoded=encode(config);
        EXPECT_FALSE(match(config,yes,{},&bundle,"held"));
        auto builtIn = config;
        builtIn.rules[0].moduleAction = WordBanAction;
        EXPECT_TRUE(match(builtIn,yes,{},&bundle,"held"));
        EXPECT_FALSE(match(builtIn,no,{},&bundle,"held"));
        EXPECT_TRUE(match(builtIn,yes,{},&bundle,"message"));
        EXPECT_FALSE(match(config,yes,"some-reward",&bundle,"held"));
        EXPECT_EQ(encode(config),encoded);
        const auto saved=decode(encoded);
        ASSERT_TRUE(saved);
        EXPECT_EQ(encode(*saved),encoded);
    };
    check(MatchMode::Substring,"abc","x ABC y","ab");
    check(MatchMode::WholeWord,"p","hello P!","apple");
    check(MatchMode::Exact,"hello","HELLO","hello world");
    check(MatchMode::AllWords,"давно пузатую смотрите","смотрите ли пузатую давно?","давно смотрите");
    const Store restarted(profile.filePath("extension.json"),ownerKey());
    EXPECT_EQ(restarted.active().digest,bundle.digest);
}
