#include "providers/twitch/ModeratorModule.hpp"
#include "providers/twitch/ModeratorReplyFeatures.hpp"
#include "Test.hpp"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <openssl/evp.h>

using namespace chatterino::moderator;

TEST(ModeratorReplyFeatures, SenderRolesRespectIrcFlagsAndLegacyDefault)
{
    Communi::TagsRef::MapType tags{{"user-id", "2000"}, {"room-id", "3000"}, {"badges", ""}};
    auto classify = [&] { return senderRole(Communi::TagsRef(tags)); };
    EXPECT_EQ(classify(), SenderRole::Viewer);
    tags["badges"] = "subscriber/12,vip/1";
    EXPECT_EQ(classify(), SenderRole::Vip);
    tags["mod"] = "1";
    EXPECT_EQ(classify(), SenderRole::Moderator);
    tags["badges"] = "broadcaster/1";
    EXPECT_EQ(classify(), SenderRole::Broadcaster);
    tags["badges"] = "lead_moderator/1";
    tags.remove("mod");
    EXPECT_EQ(classify(), SenderRole::Moderator);
    tags["user-id"] = "3000";
    EXPECT_EQ(classify(), SenderRole::Broadcaster);
    tags["user-id"] = "2000";
    tags["badges"] = "staff/1";
    EXPECT_EQ(classify(), SenderRole::Unknown);
    tags.remove("badges");
    EXPECT_EQ(classify(), SenderRole::Unknown);
    EXPECT_EQ(decodeRoles(QJsonValue(QJsonValue::Undefined)), DEFAULT_SENDER_ROLES);
    EXPECT_EQ(decodeRoles(QJsonArray{}), 0U);
    EXPECT_EQ(decodeRoles(encodeRoles(14)), 14U);
    EXPECT_FALSE(acceptsRole(14, SenderRole::Viewer));
    EXPECT_TRUE(acceptsRole(14, SenderRole::Moderator));
}

TEST(ModeratorReplyFeatures, TimerStartIsPersistedAndBounded)
{
    const auto now = qint64(200000);
    QHash<QString, qint64> timers{{"example", now - 1200}, {"another", now - 60}, {"*", now - 20}};
    auto stored = QJsonDocument(encodeTimers(timers)).toJson();
    auto restored = decodeTimers(QJsonDocument::fromJson(stored).object(), now + 30);
    EXPECT_EQ(restored.value("example"), now - 1200);
    EXPECT_EQ(restored.value("another"), now - 60);
    EXPECT_FALSE(restored.contains("*"));
    EXPECT_TRUE(decodeTimers(QJsonObject{{"example", now + 1}}, now).isEmpty());
    auto reply = expandReply("Watching {timer}", true, "100", "509658", "Just Chatting", {}, restored.value("example"), now + 30);
    ASSERT_TRUE(reply);
    EXPECT_EQ(*reply, "Watching " + duration(1230));
    EXPECT_FALSE(expandReply("{timer}", false, "", "", "", {}, restored.value("example"), now));
    EXPECT_FALSE(expandReply("{timer}", true, "100", "509658", "Just Chatting", {}, 0, now));
}

TEST(ModeratorReplyFeatures, CategorySegmentsSurviveRelaunchAndAccountIsolation)
{
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    QDir accountA(tmp.filePath("1000"));
    QDir accountB(tmp.filePath("2000"));
    const qint64 streamStart = 10000;
    auto first = observeCategoryFile(accountA, "3000", "100", "10", "Game A", streamStart, streamStart + 15);
    ASSERT_EQ(first.since, streamStart);
    // New calls read their state from disk, just as after a process restart.
    auto resumed = observeCategoryFile(accountA, "3000", "100", "10", "Game A", streamStart, streamStart + 55);
    EXPECT_EQ(resumed.since, streamStart);
    EXPECT_FALSE(resumed.uncertainSegment);
    auto changed = observeCategoryFile(accountA, "3000", "100", "20", "Game B", streamStart, streamStart + 85);
    EXPECT_EQ(changed.since, streamStart + 85);
    EXPECT_EQ(changed.completed.value("10"), 55);
    auto back = observeCategoryFile(accountA, "3000", "100", "10", "Game A", streamStart, streamStart + 115);
    EXPECT_EQ(back.completed.value("10"), 55);
    auto reply = expandReply("{game} | {game_time} | {game_total} | {game_since}", true, "100", "10", "Game A", asRoomObservation(back), 0, streamStart + 155);
    ASSERT_TRUE(reply);
    EXPECT_EQ(*reply, "Game A | " + chatterino::uiText("%1 s").arg(40) +
        " | " + duration(95) + " | " +
        QDateTime::fromSecsSinceEpoch(streamStart + 115).toLocalTime().toString("HH:mm"));
    auto otherAccount = observeCategoryFile(accountB, "3000", "100", "10", "Game A", streamStart, streamStart + 115);
    EXPECT_TRUE(otherAccount.uncertainSegment);
    EXPECT_TRUE(otherAccount.completed.isEmpty());
    auto gap = observeCategoryFile(accountA, "3000", "100", "10", "Game A", streamStart, streamStart + 300);
    EXPECT_TRUE(gap.uncertainSegment);
    EXPECT_TRUE(gap.uncertainTotal);
    auto resumedAfterGap = observeCategoryFile(accountA, "3000", "100", "10", "Game A",
                                               streamStart, streamStart + 360);
    auto afterGap = expandReply("{game_time} | {game_since} | {game_total}", true, "100",
                                "10", "Game A", asRoomObservation(resumedAfterGap), 0, streamStart + 370);
    ASSERT_TRUE(afterGap);
    EXPECT_EQ(*afterGap, duration(125) + " | " +
        QDateTime::fromSecsSinceEpoch(streamStart + 300).toLocalTime().toString("HH:mm") +
        " | " + duration(125));
    auto newStream = observeCategoryFile(accountA, "3000", "101", "10", "Game A", streamStart + 400, streamStart + 405);
    EXPECT_EQ(newStream.since, streamStart + 400);
    EXPECT_TRUE(newStream.completed.isEmpty());
    EXPECT_FALSE(newStream.uncertainTotal);
    EXPECT_TRUE(observeCategoryFile(accountA, "../bad", "101", "10", "Game A", streamStart + 400, streamStart + 405).stream.isEmpty());
}

TEST(ModeratorReplyFeatures, LiveRoomObservationRecoversTimeBeforeGrant)
{
    const qint64 start = 10000;
    chatterino::categorytracker::State shared;
    shared.observe("100", "10", "Game A", start, start + 10);
    shared.observe("100", "10", "Game A", start, start + 70);

    CategoryState afterGrant;
    ASSERT_TRUE(afterGrant.observe("100", "10", "Game A", start, start + 70));
    ASSERT_TRUE(afterGrant.uncertainSegment);
    const auto chosen = categoryForReply(afterGrant, shared, "100", "10", start + 80);
    EXPECT_EQ(chosen.since, start);
    EXPECT_FALSE(chosen.lowerBound);
    EXPECT_EQ(expandReply("{game_time}", true, "100", "10", "Game A", chosen, 0,
                          start + 80), duration(80));

    const auto wrongStream = categoryForReply(afterGrant, shared, "200", "10", start + 80);
    EXPECT_FALSE(wrongStream.matches("200", "10", start + 80));
    auto stale = expandReply("{game} | {game_time}", true, "100", "10", "Game A",
                             chosen, 0, start + 170);
    ASSERT_TRUE(stale);
    EXPECT_EQ(*stale, "Game A | " + duration(70));

    const auto firstReading = expandReply("{game} | {game_time} | {game_since} | {game_total}",
        true, "200", "10", "Game A", chosen, 0, start + 180);
    ASSERT_TRUE(firstReading);
    EXPECT_EQ(*firstReading, "Game A | " + categoryDuration(0) + " | " +
        QDateTime::fromSecsSinceEpoch(start + 180).toLocalTime().toString("HH:mm") +
        " | " + categoryDuration(0));
}

TEST(ModeratorReplyFeatures, StatsRecoverPreUpdateHistoryWithoutOverlapOrGuessing)
{
    using chatterino::categorytracker::State;
    using chatterino::categorytracker::recoverLegacyHistory;
    constexpr qint64 start = 10000;
    CategoryState saved;
    ASSERT_TRUE(saved.observe("100", "10", "Game A", start, start));
    for (qint64 t = start + 60; t <= start + 3 * 3600; t += 60)
        ASSERT_TRUE(saved.observe("100", "10", "Game A", start, t));

    State afterUpdate;
    const auto firstNew = start + 3 * 3600 + 300;
    afterUpdate.observe("100", "10", "Game A", start, firstNew);
    for (qint64 t = firstNew + 60; t <= firstNew + 18 * 60; t += 60)
        afterUpdate.observe("100", "10", "Game A", start, t);

    const auto beforeUpdate = asRoomObservation(CategoryState::decode(saved.encode()));
    const auto recovered = recoverLegacyHistory(afterUpdate, beforeUpdate);
    EXPECT_EQ(recovered.completed.value("10"), 3 * 3600);
    EXPECT_EQ(recovered.seen - recovered.since, 18 * 60);
    EXPECT_TRUE(recovered.uncertain);
    EXPECT_EQ(recovered.names.value("10"), "Game A");

    // If Mods is also running, the histories overlap after the new version
    // starts. Select the longer history rather than adding the same 18 min.
    ASSERT_TRUE(saved.observe("100", "10", "Game A", start, firstNew));
    for (qint64 t = firstNew + 60; t <= afterUpdate.seen; t += 60)
        ASSERT_TRUE(saved.observe("100", "10", "Game A", start, t));
    const auto overlapping = recoverLegacyHistory(afterUpdate, asRoomObservation(saved));
    EXPECT_EQ(overlapping.completed.value("10"), 3 * 3600);
    EXPECT_EQ(overlapping.seen - overlapping.since, 18 * 60);
    auto anotherStream = beforeUpdate;
    anotherStream.stream = "200";
    EXPECT_EQ(recoverLegacyHistory(afterUpdate, anotherStream).encode(), afterUpdate.encode());

    State shortRestart;
    const auto resumed = start + 3 * 3600 + 60;
    shortRestart.observe("100", "10", "Game A", start, resumed);
    const auto continuous = recoverLegacyHistory(shortRestart, beforeUpdate);
    EXPECT_FALSE(continuous.lowerBound);
    EXPECT_EQ(continuous.since, start);
    EXPECT_EQ(continuous.seen, resumed);
}

TEST(ModeratorReplyFeatures, RecoveredHistoryStaysOnDiskAfterNextPollAndCategoryChange)
{
    using namespace chatterino::categorytracker;
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    QDir dir(tmp.path());
    const qint64 start = 10000;
    State old;
    old.observe("100", "10", "Game A", start, start);
    old.observe("100", "10", "Game A", start, start + 60);
    old.observe("100", "10", "Game A", start, start + 120);
    // A previous 2.1.5 run already created a partial room file.
    updateFile(dir, "3000", "100", "10", "Game A", start, start + 420);
    updateFile(dir, "3000", "100", "10", "Game A", start, start + 480);
    updateFile(dir, "3000", "100", "10", "Game A", start, start + 540, false, old);
    // The next process has no access to the old per-account file.
    const auto changed = updateFile(dir, "3000", "100", "20", "Game B", start, start + 570);
    EXPECT_EQ(changed.completed.value("10"), 240);
    EXPECT_EQ(changed.names.value("10"), "Game A");
    EXPECT_EQ(changed.names.value("20"), "Game B");
    updateFile(dir, "3000", "100", "20", "Game B", start, start + 630, false, old);
    const auto saved = State::decode(readObject(dir.filePath("3000.json")));
    EXPECT_EQ(saved.completed.value("10"), 240);
    EXPECT_EQ(saved.seen - saved.since, 60);
    const auto next = updateFile(dir, "3000", "101", "10", "Game A",
                                 start + 1000, start + 1005, false, old);
    EXPECT_TRUE(next.completed.isEmpty());
    EXPECT_EQ(next.since, start + 1000);
}

TEST(ModeratorReplyFeatures, ReturningToGameIncludesTimeObservedBeforeLateGrant)
{
    const qint64 start = 10000;
    chatterino::categorytracker::State shared;
    shared.observe("100", "10", "Game A", start, start + 300);
    shared.observe("100", "10", "Game A", start, start + 360);
    shared.observe("100", "20", "Game B", start, start + 390);
    CategoryState afterGrant;
    ASSERT_TRUE(afterGrant.observe("100", "20", "Game B", start, start + 390));
    for (auto t : {420, 480})
    {
        shared.observe("100", "10", "Game A", start, start + t);
        ASSERT_TRUE(afterGrant.observe("100", "10", "Game A", start, start + t));
    }
    const auto chosen = categoryForReply(afterGrant, shared, "100", "10", start + 480);
    EXPECT_EQ(chosen.completed.value("10"), 60);
    EXPECT_EQ(expandReply("{game_total}", true, "100", "10", "Game A", chosen, 0,
                          start + 480), duration(120));
}

TEST(ModeratorReplyFeatures, SharedCategoryTimeSurvivesGapAndShorterLegacyRecord)
{
    using namespace chatterino::categorytracker;
    constexpr qint64 start = 10000;
    constexpr qint64 resumed = start + (67 + 9) * 60;
    constexpr qint64 now = resumed + 48 * 60;
    QTemporaryDir tmp;
    ASSERT_TRUE(tmp.isValid());
    QDir dir(tmp.path());
    State shared;
    shared.observe("100", "10", "Game A", start, start);
    for (qint64 t = start + 60; t <= start + 67 * 60; t += 60)
        shared.observe("100", "10", "Game A", start, t);
    shared.observe("100", "10", "Game A", start, resumed);
    for (qint64 t = resumed + 60; t <= now; t += 60)
        shared.observe("100", "10", "Game A", start, t);
    ASSERT_TRUE(writeObject(dir.filePath("3000.json"), shared.encode()));

    CategoryState legacy;
    ASSERT_TRUE(legacy.observe("100", "20", "Game B", start, resumed - 60));
    for (qint64 t = resumed; t <= now; t += 60)
        ASSERT_TRUE(legacy.observe("100", "10", "Game A", start, t + 1));

    const auto recovered = updateFile(dir, "3000", "100", "10", "Game A", start,
                                      now + 1, false, asRoomObservation(legacy));
    EXPECT_EQ(recovered.visitStarted, start);
    EXPECT_EQ(recovered.categorySeconds(now + 1), 115 * 60 + 1);
    const auto chosen = categoryForReply(legacy, recovered, "100", "10", now + 1);
    EXPECT_EQ(expandReply("{game_time} | {game_total}", true, "100", "10", "Game A",
                          chosen, 0, now + 1),
              duration(115 * 60) + " | " + duration(115 * 60));

    // The old room format also recovers the duration from before the gap.
    auto old = shared.encode();
    old.remove("visitStarted");
    old.remove("previousVisitsSeconds");
    auto restored = State::decode(old);
    EXPECT_EQ(restored.currentVisitSeconds(now), 115 * 60);

    // A real category switch ends the visit, including when polls resume later.
    restored.observe("100", "20", "Game B", start, now + 300);
    restored.observe("100", "10", "Game A", start, now + 360);
    restored = State::decode(restored.encode());
    EXPECT_EQ(restored.currentVisitSeconds(now + 420), 60);
    EXPECT_EQ(restored.categorySeconds(now + 420), 116 * 60);
    EXPECT_EQ(restored.visitStarted, now + 360);
}

TEST(ModeratorReplyFeatures, VariablesNeverSendOfflineJustChattingOrUnsafeExpansion)
{
    CategoryState state;
    ASSERT_TRUE(state.observe("100", "10", "Game A", 1000, 1020));
    for (const auto &token : {"{game}", "{game_time}", "{game_since}", "{game_total}"})
    {
        EXPECT_FALSE(expandReply(token, false, "100", "10", "Game A", asRoomObservation(state), 0, 1030));
        EXPECT_FALSE(expandReply(token, true, "100", "509658", "Just Chatting", asRoomObservation(state), 0, 1030));
    }
    state.name = "/ban example";
    EXPECT_FALSE(expandReply("{game}", true, "100", "10", state.name, asRoomObservation(state), 0, 1030));
    state.name = QString(501, 'a');
    EXPECT_FALSE(expandReply("{game}", true, "100", "10", state.name, asRoomObservation(state), 0, 1030));
    state.name = "{timer}";
    const auto literal = expandReply("{game}", true, "100", "10", state.name, asRoomObservation(state), 1000, 1030);
    ASSERT_TRUE(literal);
    EXPECT_EQ(*literal, "{timer}");
    const auto staticReply = expandReply("ordinary reply", false, "", "", "", {}, 0, 0);
    ASSERT_TRUE(staticReply);
    EXPECT_EQ(*staticReply, "ordinary reply");
}

namespace {
struct FixtureKey {
    std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key{nullptr, EVP_PKEY_free};
    QByteArray publicKey;
    FixtureKey()
    {
        // Disposable key, never the owner's signing key.
        auto *p = EVP_PKEY_Q_keygen(nullptr, nullptr, "ED25519");
        key.reset(p);
        if (!key) return;
        publicKey.resize(32);
        size_t size = 32;
        EVP_PKEY_get_raw_public_key(key.get(),
            reinterpret_cast<unsigned char *>(publicKey.data()), &size);
    }
    QByteArray envelope(const QJsonObject &payload) const
    {
        auto raw = QJsonDocument(payload).toJson(QJsonDocument::Compact);
        QByteArray signature(64, '\0');
        size_t len = 64;
        std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
        if (!key || EVP_DigestSignInit(ctx.get(), nullptr, nullptr, nullptr, key.get()) != 1 ||
            EVP_DigestSign(ctx.get(), reinterpret_cast<unsigned char *>(signature.data()), &len,
                          reinterpret_cast<const unsigned char *>(raw.constData()), raw.size()) != 1)
            return {};
        return QJsonDocument(QJsonObject{{"payload", QString::fromLatin1(raw.toBase64())},
            {"signature", QString::fromLatin1(signature.toBase64())}}).toJson();
    }
};
QJsonObject payload(const QDateTime &now)
{
    return {{"schema", 1}, {"revision", 1}, {"module_version", "1.0.0"},
            {"issued_at", now.toString(Qt::ISODate)}, {"expires_at", now.addDays(1).toString(Qt::ISODate)},
            {"allowed_twitch_ids", QJsonArray{"1000"}}, {"engine", "return function(t,r) return 1 end"},
            {"min_cooldown_seconds", 5}, {"max_rules", 100}};
}
}

TEST(ModeratorModule, SignedGrantAndFailClosedRoleCheck)
{
    FixtureKey fixture;
    const auto now = QDateTime::currentDateTimeUtc();
    auto body = payload(now);
    auto policy = verifyPolicy(fixture.envelope(body), fixture.publicKey, now);
    ASSERT_TRUE(policy);
    const QSet<QString> channels{"example", "another"};
    EXPECT_TRUE(permitted(&*policy, "1000", "1000", channels, "example", true, true));
    EXPECT_FALSE(permitted(&*policy, "2000", "2000", channels, "example", true, true));
    EXPECT_FALSE(permitted(&*policy, "1000", "2000", channels, "example", true, true));
    EXPECT_FALSE(permitted(&*policy, "1000", "1000", channels, "own_channel", true, true));
    EXPECT_FALSE(permitted(&*policy, "1000", "1000", channels, "*", true, true));
    EXPECT_FALSE(permitted(&*policy, "1000", "1000", channels, "example", false, true));
    EXPECT_FALSE(permitted(&*policy, "1000", "1000", channels, "example", true, false));
    EXPECT_FALSE(permitted(nullptr, "1000", "1000", channels, "example", true, true));
    body["allowed_twitch_ids"] = QJsonArray{};
    body["revision"] = 2;
    auto revoked = verifyPolicy(fixture.envelope(body), fixture.publicKey, now);
    ASSERT_TRUE(revoked);
    EXPECT_FALSE(permitted(&*revoked, "1000", "1000", channels, "example", true, true));
}

TEST(ModeratorModule, SignedOpenAccessStillRequiresCurrentConfirmedChannelRole)
{
    FixtureKey fixture;
    const auto now = QDateTime::currentDateTimeUtc();
    auto body = payload(now);
    body["access_mode"] = "open";
    body["revoked_twitch_ids"] = QJsonArray{};
    const auto policy = verifyPolicy(fixture.envelope(body), fixture.publicKey, now);
    ASSERT_TRUE(policy);
    EXPECT_TRUE(policy->openAccess);
    EXPECT_TRUE(policy->allowsAccount("1000"));
    EXPECT_TRUE(policy->allowsAccount("2000"));
    EXPECT_FALSE(policy->allowsAccount({}));

    const QSet<QString> channels{"example"};
    EXPECT_TRUE(permitted(&*policy, "2000", "2000", channels, "example", true, true));
    EXPECT_FALSE(permitted(&*policy, "2000", "1000", channels, "example", true, true));
    EXPECT_FALSE(permitted(&*policy, "2000", "2000", channels, "example", false, true));
    EXPECT_FALSE(permitted(&*policy, "2000", "2000", channels, "example", true, false));
    EXPECT_FALSE(permitted(&*policy, "2000", "2000", channels, "another", true, true));

    body["revision"] = 2;
    body["revoked_twitch_ids"] = QJsonArray{"2000"};
    const auto revoked = verifyPolicy(fixture.envelope(body), fixture.publicKey, now);
    ASSERT_TRUE(revoked);
    EXPECT_FALSE(permitted(&*revoked, "2000", "2000", channels, "example", true, true));
    EXPECT_TRUE(permitted(&*revoked, "1000", "1000", channels, "example", true, true));

    body["revision"] = 3;
    body["revoked_twitch_ids"] = QJsonArray{};
    const auto restored = verifyPolicy(fixture.envelope(body), fixture.publicKey, now);
    ASSERT_TRUE(restored);
    EXPECT_TRUE(permitted(&*restored, "2000", "2000", channels, "example", true, true));
}

TEST(ModeratorModule, OpenAccessManifestMustBeExplicitValidAndCompatibleWithLegacy)
{
    FixtureKey fixture;
    const auto now = QDateTime::currentDateTimeUtc();
    auto body = payload(now);
    const auto valid = [&] { return verifyPolicy(fixture.envelope(body), fixture.publicKey, now).has_value(); };
    body["access_mode"] = "open";
    EXPECT_FALSE(valid());
    body.remove("access_mode");
    body["revoked_twitch_ids"] = QJsonArray{};
    EXPECT_FALSE(valid());
    for (const auto &badMode : QList<QJsonValue>{"closed", "Open", true, QJsonValue::Null})
    {
        body["access_mode"] = badMode;
        EXPECT_FALSE(valid());
    }
    body["access_mode"] = "open";
    for (const auto &badIds : QList<QJsonValue>{
             "2000", QJsonArray{2000}, QJsonArray{"02000"},
             QJsonArray{"2000", "2000"}, QJsonArray{"1000"}, QJsonValue::Null})
    {
        body["revoked_twitch_ids"] = badIds;
        EXPECT_FALSE(valid());
    }
    QJsonArray tooMany;
    for (int id = 2000; id <= 2500; ++id)
        tooMany.append(QString::number(id));
    body["revoked_twitch_ids"] = tooMany;
    EXPECT_FALSE(valid());

    body["revoked_twitch_ids"] = QJsonArray{"2000"};
    auto signedBody = QJsonDocument::fromJson(fixture.envelope(body)).object();
    body["revoked_twitch_ids"] = QJsonArray{};
    signedBody["payload"] = QString::fromLatin1(QJsonDocument(body).toJson().toBase64());
    EXPECT_FALSE(verifyPolicy(QJsonDocument(signedBody).toJson(), fixture.publicKey, now));
}

TEST(ModeratorModule, SignatureExpirySchemaAndTampering)
{
    FixtureKey fixture, other;
    const auto now = QDateTime::currentDateTimeUtc();
    auto body = payload(now);
    auto signedBody = fixture.envelope(body);
    EXPECT_FALSE(verifyPolicy(signedBody, other.publicKey, now));
    auto outer = QJsonDocument::fromJson(signedBody).object();
    body["allowed_twitch_ids"] = QJsonArray{"2000"};
    outer["payload"] = QString::fromLatin1(QJsonDocument(body).toJson().toBase64());
    EXPECT_FALSE(verifyPolicy(QJsonDocument(outer).toJson(), fixture.publicKey, now));
    body["expires_at"] = now.addSecs(-1).toString(Qt::ISODate);
    EXPECT_FALSE(verifyPolicy(fixture.envelope(body), fixture.publicKey, now));
    body = payload(now);
    body["min_cooldown_seconds"] = 0;
    EXPECT_FALSE(verifyPolicy(fixture.envelope(body), fixture.publicKey, now));
    body = payload(now);
    body["schema"] = 2;
    EXPECT_FALSE(verifyPolicy(fixture.envelope(body), fixture.publicKey, now));
}

TEST(ModeratorModule, SignedChannelCooldownIsBackwardCompatible)
{
    FixtureKey fixture;
    const auto now = QDateTime::currentDateTimeUtc();
    auto body = payload(now);
    auto oldPolicy = verifyPolicy(fixture.envelope(body), fixture.publicKey, now);
    ASSERT_TRUE(oldPolicy);
    EXPECT_EQ(oldPolicy->minimumCooldown, 5);
    body["min_channel_cooldown_seconds"] = 0;
    auto policy = verifyPolicy(fixture.envelope(body), fixture.publicKey, now);
    ASSERT_TRUE(policy);
    EXPECT_EQ(policy->minimumCooldown, 0);
    EXPECT_EQ(policy->allowed, oldPolicy->allowed);
    EXPECT_EQ(policy->source, oldPolicy->source);
    for (const auto &bad : QList<QJsonValue>{-1, 301, 0.5, "0", QJsonValue::Null})
    {
        body["min_channel_cooldown_seconds"] = bad;
        EXPECT_FALSE(verifyPolicy(fixture.envelope(body), fixture.publicKey, now));
    }
    body["min_channel_cooldown_seconds"] = 0;
    body["min_cooldown_seconds"] = 0;
    EXPECT_FALSE(verifyPolicy(fixture.envelope(body), fixture.publicKey, now));
}

#ifdef CHATTERINO_HAVE_PLUGINS
TEST(ModeratorModule, DownloadedMatcherIsBoundedAndCannotRunHostActions)
{
    Matcher matcher(R"(return function(text, rules)
        local best, n
        for i=1,#rules do
            local r=rules[i]
            for j=1,#r.triggers do
                local t=r.triggers[j]
                if r.exact and text==t then return i end
                if not r.exact and string.find(text,t,1,true) and (not n or #t<n) then best,n=i,#t end
            end
        end
        return best
    end)");
    ASSERT_TRUE(matcher.valid());
    const std::vector<MatchRule> rules{{{"что за игра"}, false},
                                       {{"игра"}, false},
                                       {{"ИГРА"}, true}};
    EXPECT_EQ(matcher.match("  ЧТО ЗА игра  ", rules), 1U);
    EXPECT_EQ(matcher.match("игра", rules), 2U);
    EXPECT_FALSE(matcher.match("unknown", rules));
    Matcher outOfBounds("return function() return 10000 end");
    ASSERT_TRUE(outOfBounds.valid());
    EXPECT_FALSE(outOfBounds.match("test", rules));
    Matcher scriptWithIO("return function() return io.open('anything') end");
    ASSERT_TRUE(scriptWithIO.valid());
    EXPECT_FALSE(scriptWithIO.match("test", rules));
    Matcher looping("return function() while true do end end");
    ASSERT_TRUE(looping.valid());
    EXPECT_FALSE(looping.match("test", rules));
    Matcher badInitialization("while true do end");
    EXPECT_FALSE(badInitialization.valid());
    EXPECT_FALSE(validReply("/ban viewer"));
    EXPECT_FALSE(validReply("  .timeout viewer 30"));
    EXPECT_FALSE(validReply(QStringLiteral("hello\nworld")));
    EXPECT_TRUE(validReply("обычный ответ"));
}

TEST(ModeratorModule, WordSetsUseSignedSelectionAndPreserveLegacyPriority)
{
    Matcher matcher(R"(return function(text, rules)
        local best, n
        for i=1,#rules do
            local r=rules[i]
            for j=1,#r.triggers do
                local t=r.triggers[j]
                if r.exact and text==t then return i end
                if not r.exact and string.find(text,t,1,true) and (not n or #t<n) then best,n=i,#t end
            end
        end
        return best
    end)");
    ASSERT_TRUE(matcher.valid());
    const std::vector<MatchRule> rules{
        {{QStringLiteral("давно пузатую смотрите"), QStringLiteral("когда начал фильм")}, true, true},
        {{QStringLiteral("давно пузатую")}, true, true},
        {{QStringLiteral("давно пузатую смотрите уже")}, true, true},
        {{QStringLiteral("команда")}, false},
        {{QStringLiteral("пузатую давно смотрите")}, true},
        {{"?!"}, true, true},
    };
    EXPECT_EQ(matcher.match(QStringLiteral("СМОТРИТЕ, давно вы пузатую?"), rules), 0U);
    EXPECT_EQ(matcher.match(QStringLiteral("Пузатую уже давно смотрите?"), rules), 2U);
    EXPECT_EQ(matcher.match(QStringLiteral("когда фильм начал"), rules), 0U);
    EXPECT_EQ(matcher.match(QStringLiteral("давно пузатую"), rules), 1U);
    EXPECT_EQ(matcher.match(QStringLiteral("пузатую давно смотрите"), rules), 4U);
    EXPECT_EQ(matcher.match(QStringLiteral("команда пузатую давно смотрите"), rules), 3U);
    EXPECT_FALSE(matcher.match(QStringLiteral("недавно пузатую смотрите"), rules));
    EXPECT_FALSE(matcher.match(QStringLiteral("давно пузатуюшка смотрите"), rules));
    EXPECT_FALSE(matcher.match(QStringLiteral("пузатую смотрите"), rules));
    EXPECT_FALSE(matcher.match("?!", rules));
    const std::vector<MatchRule> onlyWords{rules[0]};
    Matcher veto("return function() return nil end");
    Matcher invalid("return function() return 999 end");
    Matcher always("return function() return 1 end");
    EXPECT_FALSE(veto.match(QStringLiteral("давно пузатую смотрите"), onlyWords));
    EXPECT_FALSE(invalid.match(QStringLiteral("давно пузатую смотрите"), onlyWords));
    EXPECT_FALSE(always.match(QStringLiteral("давно смотрите"), onlyWords));
}
#endif
