#include "common/network/PublicBanCountsProtocol.hpp"
#include "common/network/PublicBanSummaryProtocol.hpp"
#include "common/network/PublicBanHistoryProtocol.hpp"
#include "common/network/PublicContentPath.hpp"
#include "common/network/PublicServerAccessPolicy.hpp"
#include "common/network/PublicServerNoticeProtocol.hpp"
#include "common/network/SeventvRelayMedia.hpp"
#include "providers/recentmessages/RetryPolicy.hpp"
#include "providers/links/ImagePreview.hpp"
#include "Test.hpp"

using namespace chatterino::noctis;

namespace {

QJsonObject noticePayload(const QString &text)
{
    return QJsonObject{
        {"id", QStringLiteral("c39040fe-c93e-4e31-b785-e584cf35f826")},
        {"type", QStringLiteral("maintenance")},
        {"text", text},
        {"expires_at_ms", 1860001800000LL},
    };
}

}  // namespace

TEST(PublicServerNotice, ParsesCanonicalPayloadAndPreservesPlainText)
{
    const auto text = QStringLiteral("<b>Перезапуск</b>\nРаботы через 5 минут.");
    auto payload = noticePayload(text);
    const auto notice = readPublicServerNotice(payload, 1860000000000LL);
    ASSERT_TRUE(notice);
    EXPECT_EQ(notice->id, payload["id"].toString());
    EXPECT_EQ(notice->type, QStringLiteral("maintenance"));
    EXPECT_EQ(notice->text, text);
    EXPECT_EQ(notice->expiresAtMs, 1860001800000LL);
    payload["type"] = QStringLiteral("info");
    EXPECT_TRUE(readPublicServerNotice(payload, 1860000000000LL));
}

TEST(PublicServerNotice, RejectsInvalidIdsTypesExpiriesAndUnexpectedFields)
{
    constexpr qint64 now = 1860000000000LL;
    const auto valid = noticePayload(QStringLiteral("Maintenance"));
    for (const auto &id : {QStringLiteral("c39040fe-c93e-4e31-B785-e584cf35f826"),
                           QStringLiteral("{c39040fe-c93e-4e31-b785-e584cf35f826}"),
                           QStringLiteral("00000000-0000-0000-0000-000000000000")})
    {
        auto payload = valid;
        payload["id"] = id;
        EXPECT_FALSE(readPublicServerNotice(payload, now));
    }

    auto payload = valid;
    payload["expires_at_ms"] = now;
    EXPECT_FALSE(readPublicServerNotice(payload, now));
    payload["expires_at_ms"] = now + 0.5;
    EXPECT_FALSE(readPublicServerNotice(payload, now));
    payload["expires_at_ms"] = QStringLiteral("1860001800000");
    EXPECT_FALSE(readPublicServerNotice(payload, now));
    payload = valid;
    payload["type"] = QStringLiteral("dialog");
    EXPECT_FALSE(readPublicServerNotice(payload, now));
    payload = valid;
    payload["url"] = QStringLiteral("https://example.test");
    EXPECT_FALSE(readPublicServerNotice(payload, now));
    EXPECT_FALSE(readPublicServerNotice(QJsonValue(QJsonValue::Null), now));
    EXPECT_FALSE(readPublicServerNotice(QJsonValue(QJsonValue::Undefined), now));
}

TEST(PublicServerNotice, UsesTheUnicodeCodepointLimitAndRejectsControls)
{
    constexpr qint64 now = 1860000000000LL;
    const auto emoji = QStringLiteral("\U0001F642");
    EXPECT_TRUE(readPublicServerNotice(noticePayload(emoji.repeated(280)), now));
    for (const auto &invalid : {emoji.repeated(281), QStringLiteral(" \n "),
                                QStringLiteral("control\x01"), QString(QChar(0xD800))})
        EXPECT_FALSE(readPublicServerNotice(noticePayload(invalid), now));
}

TEST(PublicServerNotice, OutageAndLeaseExpiryDoNotClearOrExtendNotice)
{
    constexpr qint64 now = 1860000000000LL;
    const auto active = readPublicServerNotice(noticePayload("Maintenance"), now);
    ASSERT_TRUE(active);
    for (const auto &status : QStringList{"", "busy", "unavailable", "approved"})
    {
        EXPECT_EQ(noticeAfterStatus(active, status, {}, now + 90000), active);
        EXPECT_FALSE(noticeAfterStatus(active, status, {}, active->expiresAtMs));
    }
    const QJsonObject expiredLease{{"lease_seconds", 0}, {"notice", QJsonValue::Null}};
    EXPECT_EQ(noticeAfterStatus(active, "approved", expiredLease, now), active);
    EXPECT_EQ(noticeAfterStatus(active, "approved", {{"notice", QJsonObject{}}}, now),
              active);
    EXPECT_FALSE(noticeAfterStatus({}, "approved",
        {{"lease_seconds", 0}, {"notice", noticePayload("New")}}, now));
}

TEST(PublicServerNotice, ExplicitWithdrawalDenialAndReplacementAreAuthoritative)
{
    constexpr qint64 now = 1860000000000LL;
    const auto active = readPublicServerNotice(noticePayload("Maintenance"), now);
    ASSERT_TRUE(active);
    for (const auto &status : QStringList{"blocked", "denied", "pending", "request", "verify"})
        EXPECT_FALSE(noticeAfterStatus(active, status, {}, now));
    const QJsonObject revoked{{"lease_seconds", 60}, {"notice", QJsonValue::Null}};
    EXPECT_FALSE(noticeAfterStatus(active, "approved", revoked, now));
    auto other = noticePayload("New");
    other["id"] = QStringLiteral("c39040fe-c93e-4e31-b785-e584cf35f827");
    EXPECT_EQ(noticeAfterStatus(active, "approved", {{"notice", other}}, now),
              readPublicServerNotice(other, now));
}

TEST(PublicServerNotice, CachePreservesDeadlineAndIsBoundToRecipient)
{
    constexpr qint64 now = 1860000000000LL;
    const auto active = readPublicServerNotice(noticePayload("Перезагрузка"), now);
    ASSERT_TRUE(active);
    const auto json = QJsonDocument::fromJson(serializePublicNotice(*active)).object();
    EXPECT_EQ(readPublicServerNotice(json, now + 91000), active);
    EXPECT_FALSE(readPublicServerNotice(json, active->expiresAtMs));

    PublicServerCredential account{"client-a", "private-key", "101", 1};
    const auto binding = noticeCacheBinding(account, "installation-a");
    ASSERT_FALSE(binding.isEmpty());
    EXPECT_FALSE(binding.contains(account.key));
    EXPECT_TRUE(noticeCacheBinding(account, {}).isEmpty());
    EXPECT_NE(binding, noticeCacheBinding(account, "installation-b"));
    account.generation++;
    EXPECT_EQ(binding, noticeCacheBinding(account, "installation-a"));
    account.twitchId = "102";
    EXPECT_NE(binding, noticeCacheBinding(account, "installation-a"));
    account.twitchId = "101";
    account.id = "client-b";
    EXPECT_NE(binding, noticeCacheBinding(account, "installation-a"));
}

TEST(PublicBanCounts, RequestIdsMustBeCanonicalDistinctAndLexicographicallySorted)
{
    EXPECT_TRUE(ban_counts::validUserIds({"42"}));
    EXPECT_TRUE(ban_counts::validUserIds({"1", "10", "2"}));
    EXPECT_FALSE(ban_counts::validUserIds({}));
    EXPECT_FALSE(ban_counts::validUserIds({"2", "10"}));
    EXPECT_FALSE(ban_counts::validUserIds({"42", "42"}));
    for (const auto &invalid : QStringList{"", "0", "0042", "-1", "+42",
                                          "42 ", "42\n", "42,43", "4e2",
                                          QStringLiteral("\uFF14\uFF12"),
                                          QString(26, u'1')})
    {
        EXPECT_FALSE(ban_counts::validUserIds({invalid})) << invalid.toStdString();
    }
    EXPECT_TRUE(ban_counts::validUserIds({QString(25, u'9')}));
    QStringList maximum;
    for (int i = 0; i < PUBLIC_BAN_COUNTS_LIMIT; ++i)
    {
        maximum.append(QString::number(100 + i));
    }
    EXPECT_TRUE(ban_counts::validUserIds(maximum));
    maximum.append("116");
    EXPECT_FALSE(ban_counts::validUserIds(maximum));
}

TEST(PublicBanCounts, ChallengeBodyAndProofMatchTheBatchWireDomain)
{
    const QByteArray client("12345678-1234-4234-8123-123456789abc");
    const QByteArray key(43, 'A');
    const QByteArray nonce = QByteArray(42, 'B') + 'A';
    const QStringList ids{"1", "10", "2"};
    const auto keyHash = QCryptographicHash::hash(key, QCryptographicHash::Sha256);
    const auto target = ban_counts::targetBody(client, ids);
    EXPECT_EQ(target.keys(), (QStringList{"client_id", "user_ids"}));
    EXPECT_EQ(target.value("client_id"), QString::fromLatin1(client));
    EXPECT_EQ(target.value("user_ids").toArray(), (QJsonArray{"1", "10", "2"}));
    const auto body = ban_counts::proofBody(keyHash, client, ids, nonce);
    EXPECT_EQ(body.keys(), (QStringList{"client_id", "nonce", "proof", "user_ids"}));
    EXPECT_EQ(body.value("user_ids"), target.value("user_ids"));
    EXPECT_EQ(body.value("nonce"), QString::fromLatin1(nonce));
    EXPECT_EQ(body.value("proof").toString(),
              "de485914eb29c51545130312e5846586606f5c82be3dae04d50ece49c4e558e4");
    EXPECT_NE(body.value("proof"),
              ban_counts::proofBody(keyHash, client, {"1", "10", "3"}, nonce).value("proof"));
    EXPECT_NE(body.value("proof"),
              ban_counts::proofBody(keyHash, client, {"1", "2", "10"}, nonce).value("proof"));
    EXPECT_NE(body.value("proof"),
              ban_counts::proofBody(keyHash, client, {"1", "10"}, nonce).value("proof"));
    EXPECT_NE(ban_counts::proofBody(keyHash, client, {"42"}, nonce).value("proof"),
              ban_summary::proofBody(keyHash, client, "42", nonce).value("proof"));
    EXPECT_NE(body.value("proof"),
              ban_counts::proofBody(keyHash, client, ids, nonce + 'A').value("proof"));
}

TEST(PublicBanCounts, ResponseBindsExactOrderedIdsAndNonnegativeIntegerCounts)
{
    const qint64 now = 1760000000000;
    const QStringList ids{"1", "10", "2"};
    const auto response = [now](const QJsonArray &userIds, const QJsonArray &counts,
                                const QJsonArray &unresolved = QJsonArray{0, 2, 1}) {
        return QJsonObject{{"status", "ok"},
                           {"batch", QJsonObject{{"user_ids", userIds},
                                                {"ban_counts", counts},
                                                {"unresolved_channel_counts", unresolved},
                                                {"snapshot_at_ms", now}}}};
    };
    const auto decode = [&ids, now](const QJsonObject &value) {
        return ban_counts::readCounts(value, ids, now);
    };
    const auto valid = response({"1", "10", "2"}, {0, 3, 9007199254740991LL});
    const auto result = decode(valid);
    ASSERT_TRUE(result);
    EXPECT_EQ(result->snapshotAtMs, now);
    EXPECT_EQ(result->counts.size(), 3);
    EXPECT_EQ(result->counts.value("1"), 0);
    EXPECT_EQ(result->counts.value("10"), 3);
    EXPECT_EQ(result->counts.value("2"), 9007199254740991LL);
    EXPECT_EQ(result->unresolvedChannelCounts.size(), 3);
    EXPECT_EQ(result->unresolvedChannelCounts.value("1"), 0);
    EXPECT_EQ(result->unresolvedChannelCounts.value("10"), 2);
    EXPECT_EQ(result->unresolvedChannelCounts.value("2"), 1);
    const auto resolved = decode(response({"1", "10", "2"}, {0, 3, 8}, {0, 0, 0}));
    ASSERT_TRUE(resolved);
    EXPECT_EQ(resolved->counts.value("10"), 3);
    EXPECT_EQ(resolved->unresolvedChannelCounts.value("10"), 0);
    EXPECT_FALSE(decode(response({"1", "2", "10"}, {0, 3, 8})));
    EXPECT_FALSE(decode(response({"1", "10", "10"}, {0, 3, 8})));
    EXPECT_FALSE(decode(response({"1", "10", "3"}, {0, 3, 8})));
    EXPECT_FALSE(decode(response({"1", "10"}, {0, 3})));
    EXPECT_FALSE(decode(response({"1", "10", "2", "3"}, {0, 3, 8, 1})));
    EXPECT_FALSE(decode(response({"1", "10", 2}, {0, 3, 8})));
    EXPECT_FALSE(decode(response({"1", "10", "2"}, {0, 3})));
    EXPECT_FALSE(decode(response({"1", "10", "2"}, {0, 3, 8, 1})));
    for (const auto &count : QJsonArray{-1, 1.5, "3", true, QJsonValue::Null,
                                       QJsonObject{}, QJsonArray{}, 1e30})
    {
        EXPECT_FALSE(decode(response({"1", "10", "2"}, {0, count, 8})));
    }
    EXPECT_FALSE(decode(response({"1", "10", "2"}, {0, 3, 8}, {0, 2})));
    EXPECT_FALSE(decode(response({"1", "10", "2"}, {0, 3, 8}, {0, 2, 1, 0})));
    EXPECT_FALSE(decode(response({"1", "10", "2"}, {0, 3, 8}, {1, 2, 1})));
    EXPECT_FALSE(decode(response({"1", "10", "2"}, {0, 3, 8}, {0, 4, 1})));
    for (const auto &count : QJsonArray{-1, 1.5, "2", true, QJsonValue::Null,
                                       QJsonObject{}, QJsonArray{}, 1e30})
    {
        EXPECT_FALSE(decode(response({"1", "10", "2"}, {0, 3, 8}, {0, count, 1})));
    }
    EXPECT_FALSE(ban_counts::readCounts(valid, {"1", "2", "10"}, now));
    EXPECT_FALSE(ban_counts::readCounts(valid, {}, now));
}

TEST(PublicBanCounts, ResponseRejectsExtraMissingOrMistypedFieldsAndBadSnapshot)
{
    const qint64 now = 1760000000000;
    const QJsonObject batch{{"user_ids", QJsonArray{"42"}},
                            {"ban_counts", QJsonArray{2}},
                            {"unresolved_channel_counts", QJsonArray{1}},
                            {"snapshot_at_ms", now}};
    const auto decode = [now](const QJsonObject &value) {
        return ban_counts::readCounts(value, {"42"}, now);
    };
    const auto wrap = [](const QJsonObject &value) {
        return QJsonObject{{"status", "ok"}, {"batch", value}};
    };
    ASSERT_TRUE(decode(wrap(batch)));
    const auto reject = [&](const char *key, QJsonValue value) {
        auto invalid = batch;
        invalid.insert(QString::fromLatin1(key), value);
        EXPECT_FALSE(decode(wrap(invalid))) << key;
    };
    reject("user_ids", "42");
    reject("ban_counts", 2);
    reject("unresolved_channel_counts", 1);
    reject("snapshot_at_ms", 0);
    reject("snapshot_at_ms", -1);
    reject("snapshot_at_ms", now + 60001);
    reject("snapshot_at_ms", 100.5);
    reject("snapshot_at_ms", QString::number(now));
    reject("snapshot_at_ms", true);
    reject("snapshot_at_ms", QJsonValue::Null);
    reject("channels", QJsonArray{});
    for (const auto *key : {"user_ids", "ban_counts", "unresolved_channel_counts",
                            "snapshot_at_ms"})
    {
        auto missing = batch;
        missing.remove(QString::fromLatin1(key));
        EXPECT_FALSE(decode(wrap(missing)));
    }
    EXPECT_FALSE(decode({{"status", "denied"}, {"batch", batch}}));
    EXPECT_FALSE(decode({{"batch", batch}}));
    EXPECT_FALSE(decode({{"status", "ok"}, {"batch", batch}, {"extra", true}}));
    EXPECT_FALSE(decode({{"status", "ok"}, {"batch", QJsonArray{batch}}}));
    auto old = batch;
    old["snapshot_at_ms"] = now - 9000000;
    EXPECT_TRUE(decode(wrap(old)));
    old["snapshot_at_ms"] = now + 60000;
    EXPECT_TRUE(decode(wrap(old)));
}

TEST(PublicBanSummary, ChallengeAndProofMatchServer)
{
    const QByteArray key("AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA");
    const QByteArray nonce("BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBA");
    const QByteArray clientId("12345678-1234-4234-8123-123456789abc");
    const QString targetId = QStringLiteral("42");
    const auto request = ban_summary::makeRequest(
        QUrl("https://example.test/client/ban-summary"), 4500);
    const auto headers = request.rawHeaderList();
    ASSERT_EQ(headers.size(), 1);
    EXPECT_EQ(headers.front().toLower(), QByteArray("content-type"));
    EXPECT_EQ(request.rawHeader("Content-Type"), QByteArray("application/json"));
    EXPECT_EQ(request.attribute(QNetworkRequest::RedirectPolicyAttribute).toInt(),
              int(QNetworkRequest::ManualRedirectPolicy));
    for (const auto attr : {QNetworkRequest::CookieLoadControlAttribute,
                            QNetworkRequest::CookieSaveControlAttribute,
                            QNetworkRequest::AuthenticationReuseAttribute})
    {
        EXPECT_EQ(request.attribute(attr).toInt(), int(QNetworkRequest::Manual));
    }

    const auto initial = ban_summary::targetBody(clientId, targetId);
    ASSERT_EQ(initial.keys(), (QStringList{"client_id", "user_id"}));
    EXPECT_EQ(initial.value("client_id").toString(), QString::fromLatin1(clientId));
    EXPECT_EQ(initial.value("user_id").toString(), targetId);
    const QJsonObject challenge{
        {"status", "challenge"}, {"nonce", QString::fromLatin1(nonce)},
        {"expires_in", 30}};
    EXPECT_EQ(ban_summary::challengeNonce(challenge), nonce);
    const auto signedBody = ban_summary::proofBody(
        QCryptographicHash::hash(key, QCryptographicHash::Sha256), clientId,
        targetId, nonce);
    ASSERT_EQ(signedBody.keys(), (QStringList{"client_id", "nonce", "proof", "user_id"}));
    EXPECT_EQ(signedBody.value("client_id"), initial.value("client_id"));
    EXPECT_EQ(signedBody.value("user_id"), initial.value("user_id"));
    EXPECT_EQ(signedBody.value("nonce").toString(), QString::fromLatin1(nonce));
    EXPECT_EQ(signedBody.value("proof").toString(),
              QStringLiteral("870a597166bf0bf531332db33b64959393ad355cdf8b7f51b97a0891d53047a7"));

    auto invalid = challenge;
    invalid.insert("nonce", QString::fromLatin1(nonce) + u'=');
    EXPECT_TRUE(ban_summary::challengeNonce(invalid).isEmpty());
    invalid = challenge;
    invalid.insert("expires_in", 31);
    EXPECT_TRUE(ban_summary::challengeNonce(invalid).isEmpty());
    EXPECT_TRUE(ban_summary::challengeNonce({{"status", "denied"}}).isEmpty());
    EXPECT_FALSE(ban_summary::validUserId(u"0042"));
    EXPECT_FALSE(ban_summary::validUserId(u"42,43"));
    EXPECT_TRUE(ban_summary::validUserId(u"42"));
}

TEST(PublicBanSummary, ResponseMustBeExactAggregateForRequestedUser)
{
    const qint64 now = 1760000000000;
    const auto decode = [now](const QJsonObject &summary) {
        return ban_summary::readSummary({{"status", "ok"}, {"summary", summary}},
                                        QStringLiteral("42"), now);
    };
    const QJsonObject summary{{"user_id", "42"}, {"ban_count", 3},
                              {"unresolved_channel_count", 2},
                              {"channels", QJsonArray{"one", "two"}},
                              {"snapshot_at_ms", now}, {"coverage", "observed_only"}};
    const auto result = decode(summary);
    ASSERT_TRUE(result);
    EXPECT_EQ(result->banCount, 3);
    EXPECT_EQ(result->unresolvedChannelCount, 2);
    EXPECT_EQ(result->channels, (QStringList{"one", "two"}));

    const auto reject = [&](const char *key, QJsonValue value) {
        auto invalid = summary;
        invalid.insert(QString::fromLatin1(key), value);
        EXPECT_FALSE(decode(invalid)) << key;
    };
    reject("user_id", "43");
    reject("ban_count", 1.5);
    reject("ban_count", "3");
    reject("coverage", "complete");
    reject("unresolved_channel_count", 4);
    reject("channels", QJsonArray{"two", "one"});
    reject("channels", QJsonArray{"one", "one"});
    reject("channels", QJsonArray{"https://example.com", "two"});
    reject("snapshot_at_ms", 0);
    reject("snapshot_at_ms", now + 60001);
    reject("bans", QJsonArray());
    EXPECT_FALSE(ban_summary::readSummary({{"status", "denied"}}, "42", now));

    auto zero = summary;
    zero["ban_count"] = 0;
    zero["unresolved_channel_count"] = 0;
    zero["channels"] = QJsonArray();
    ASSERT_TRUE(decode(zero));
    EXPECT_EQ(decode(zero)->banCount, 0);
    auto old = summary;
    old["snapshot_at_ms"] = 1700000000000LL;
    EXPECT_TRUE(decode(old));
}

TEST(PublicBanHistory, ProofBindsTheUserAndCursorIncludingAnEmptyFirstPage)
{
    const QByteArray key(43, 'A');
    const QByteArray nonce = QByteArray(42, 'B') + 'A';
    const QByteArray client("12345678-1234-4234-8123-123456789abc");
    const auto keyHash = QCryptographicHash::hash(key, QCryptographicHash::Sha256);
    const auto first = ban_history::targetBody(client, "42", "");
    EXPECT_EQ(first.keys(), (QStringList{"client_id", "cursor", "user_id"}));
    EXPECT_EQ(first.value("cursor"), QJsonValue(QStringLiteral("")));

    const auto firstProof = ban_history::proofBody(keyHash, client, "42", "", nonce);
    const auto proof = ban_history::proofBody(keyHash, client, "42", "Pg_2-z", nonce);
    EXPECT_EQ(proof.keys(), (QStringList{"client_id", "cursor", "nonce", "proof", "user_id"}));
    EXPECT_EQ(proof.value("cursor").toString(), "Pg_2-z");
    EXPECT_EQ(firstProof.value("proof").toString(),
              "cc52334e013ee1be29d28dfe85beb5a1f6ce9f91f97d9035acc70673a43a0efa");
    EXPECT_EQ(proof.value("proof").toString(),
              "213c0f123752f8c646b18fbfcee7073e36f40cf6d8fd03c362a401899764ff14");
    EXPECT_NE(proof.value("proof"),
              ban_summary::proofBody(keyHash, client, "42", nonce).value("proof"));
    EXPECT_TRUE(ban_history::validCursor(u""));
    EXPECT_TRUE(ban_history::validCursor(QString(128, u'_')));
    EXPECT_FALSE(ban_history::validCursor(QString(129, u'_')));
    EXPECT_FALSE(ban_history::validCursor(u"Pg_2-z="));
    EXPECT_FALSE(ban_history::validCursor(u"Pg_2-z\n"));
}

TEST(PublicBanHistory, AcceptsOnlyBoundedChronologicalRowsForTheRequestedUser)
{
    const qint64 now = 1760000000000;
    const QJsonObject current{{"at_ms", now}, {"channel", "one"},
                              {"status", "unresolved"}, {"last_message", ""},
                              {"automod", true}};
    const QJsonObject previous{{"at_ms", now - 9000}, {"channel", "two"},
                               {"status", "unbanned"}, {"lifted_at_ms", now - 5000},
                               {"last_message", "Last chat message"}, {"automod", false}};
    const auto response = [](QJsonArray rows, const QString &userId = "42",
                             const QString &next = "Pg_2-z") {
        return QJsonObject{{"status", "ok"},
                           {"history", QJsonObject{{"user_id", userId},
                                                   {"rows", rows}, {"next_cursor", next}}}};
    };
    const auto decode = [now](const QJsonObject &obj) {
        return ban_history::readPage(obj, "42", u"Pg_1", now);
    };
    const auto page = decode(response({current, previous}));
    ASSERT_TRUE(page);
    ASSERT_EQ(page->rows.size(), 2);
    EXPECT_EQ(page->nextCursor, "Pg_2-z");
    EXPECT_EQ(page->rows[0].status, PublicBanHistoryStatus::Unresolved);
    EXPECT_TRUE(page->rows[0].automod);
    EXPECT_TRUE(page->rows[0].lastMessage.isEmpty());
    EXPECT_EQ(page->rows[1].status, PublicBanHistoryStatus::Unbanned);
    EXPECT_EQ(page->rows[1].liftedAtMs, now - 5000);
    EXPECT_EQ(page->rows[1].lastMessage, "Last chat message");
    auto pair = previous;
    pair.insert("previous_message", "Earlier");
    const auto both = decode(response({pair}));
    ASSERT_TRUE(both);
    EXPECT_EQ(both->rows[0].lastMessage, QStringLiteral("• Earlier\n• Last chat message"));
    auto triple = pair;
    triple.insert("third_message", "Oldest");
    const auto all = decode(response({triple}));
    ASSERT_TRUE(all);
    EXPECT_EQ(all->rows[0].lastMessage, QStringLiteral("• Oldest\n• Earlier\n• Last chat message"));
    triple.insert("third_message", QString(501, u'a'));
    EXPECT_FALSE(decode(response({triple})));
    triple.remove("previous_message");
    triple.insert("third_message", "Orphan");
    EXPECT_FALSE(decode(response({triple})));
    auto held = current;
    held.insert("previous_message", "hidden");
    EXPECT_FALSE(decode(response({held})));
    EXPECT_TRUE(decode(response({previous, previous})));  // Tied timestamps are valid.
    EXPECT_TRUE(decode(response({}, "42", "")));
    EXPECT_FALSE(decode(response({}, "42")));
    EXPECT_FALSE(decode(response({previous}, "43")));
    EXPECT_FALSE(decode(response({previous}, "42", "Pg_1")));
    EXPECT_FALSE(decode(response({previous}, "42", "../2")));
    EXPECT_FALSE(decode(response({previous, current})));

    const auto reject = [&](const char *key, QJsonValue value) {
        auto invalid = previous;
        invalid.insert(QString::fromLatin1(key), value);
        EXPECT_FALSE(decode(response({invalid}))) << key;
    };
    reject("at_ms", 100.5);
    reject("at_ms", now + 60001);
    reject("channel", "https://example.test/two");
    reject("status", "permanent");
    reject("status", "unresolved");
    reject("lifted_at_ms", now - 9001);
    reject("lifted_at_ms", QJsonValue::Null);
    reject("last_message", 123);
    reject("previous_message", 123);
    reject("previous_message", QString(501, u'a'));
    reject("automod", true);
    reject("automod", 0);
    reject("other", "private context");
    reject("last_message", QString(501, u'a'));

    auto unicode = previous;
    unicode["last_message"] = QStringLiteral("\U0001F642").repeated(500);
    EXPECT_TRUE(decode(response({unicode})));
    reject("last_message", QStringLiteral("\U0001F642").repeated(501));

    QJsonArray tooMany;
    for (int i = 0; i <= ban_history::MaxRows; ++i)
        tooMany.append(previous);
    EXPECT_FALSE(decode(response(tooMany)));
}

TEST(PublicBanHistory, VersionTwoOptInKeepsTheLegacyBodyAndUsesTheExistingTransportPolicy)
{
    const auto request = ban_history::makeRequest(
        QUrl("https://fixture.invalid/client/ban-history"), 12000);
    EXPECT_EQ(request.rawHeader("X-Noctis-Ban-History"), "2");
    EXPECT_EQ(request.rawHeader("X-Noctis-Ban-Context"), "2");
    EXPECT_EQ(request.rawHeader("X-Noctis-Ban-Third"), "1");
    EXPECT_EQ(request.header(QNetworkRequest::ContentTypeHeader).toString(), "application/json");
    EXPECT_EQ(request.attribute(QNetworkRequest::RedirectPolicyAttribute).toInt(),
              QNetworkRequest::ManualRedirectPolicy);
    EXPECT_EQ(request.attribute(QNetworkRequest::CookieLoadControlAttribute).toInt(),
              QNetworkRequest::Manual);
    EXPECT_FALSE(ban_summary::makeRequest(request.url(), 12000)
                     .hasRawHeader("X-Noctis-Ban-History"));
    EXPECT_EQ(ban_history::targetBody("fixture-client", "42", "").keys(),
              (QStringList{"client_id", "cursor", "user_id"}));
}

TEST(PublicBanHistory, ExactChannelCountsIncludeResolvedBansWithoutCountingCards)
{
    const qint64 now = 1760000000000;
    const auto makeRow = [now](const char *name, int count, int age, const char *status) {
        return QJsonObject{{"at_ms", now - age}, {"channel", name}, {"status", status},
                           {"last_message", ""}, {"automod", false}, {"ban_count", count}};
    };
    const QJsonArray rows{makeRow("one", 45, 0, "unresolved"),
                          makeRow("two", 7, 1000, "unbanned"),
                          makeRow("three", 5, 2000, "returned"),
                          makeRow("four", 3, 3000, "superseded")};
    QJsonObject history{{"user_id", "42"}, {"rows", rows}, {"next_cursor", ""},
                         {"total_bans", 60}};
    const auto decode = [now](const QJsonObject &value, QStringView cursor = u"") {
        return ban_history::readPage({{"status", "ok"}, {"history", value}}, "42", cursor, now);
    };
    auto page = decode(history);
    ASSERT_TRUE(page);
    EXPECT_EQ(page->totalBans, 60);
    ASSERT_EQ(page->rows.size(), 4);
    EXPECT_EQ(page->rows[0].banCount, 45);
    EXPECT_EQ(page->rows[1].banCount, 7);
    EXPECT_EQ(page->rows[2].banCount, 5);
    EXPECT_EQ(page->rows[3].banCount, 3);

    // Each later page still carries the exact total and full channel counts,
    // not totals obtained by scanning/loading every representative card.
    history["rows"] = QJsonArray{rows[2], rows[3]};
    page = decode(history, u"Pg_2-z");
    ASSERT_TRUE(page);
    EXPECT_EQ(page->totalBans, 60);
    EXPECT_EQ(page->rows[0].banCount, 5);

    // An old server/snapshot remains readable, with unknown counts omitted.
    history.remove("total_bans");
    auto legacy = rows[0].toObject();
    legacy.remove("ban_count");
    history["rows"] = QJsonArray{legacy};
    page = decode(history);
    ASSERT_TRUE(page);
    EXPECT_FALSE(page->totalBans);
    EXPECT_FALSE(page->rows[0].banCount);
}

TEST(PublicBanHistory, VersionTwoRejectsPartialOrInconsistentCounts)
{
    const qint64 now = 1760000000000;
    const QJsonObject first{{"at_ms", now}, {"channel", "one"}, {"status", "unresolved"},
                            {"last_message", ""}, {"automod", false}, {"ban_count", 3}};
    QJsonObject second = first;
    second["channel"] = "two";
    second["status"] = "unbanned";
    const QJsonObject valid{{"user_id", "42"}, {"rows", QJsonArray{first, second}},
                            {"next_cursor", "Pg_2-z"}, {"total_bans", 60}};
    const auto decode = [now](QJsonObject history) {
        return ban_history::readPage({{"status", "ok"}, {"history", history}}, "42", u"", now);
    };
    ASSERT_TRUE(decode(valid));
    for (const auto &bad : {QJsonValue(-1), QJsonValue(1.5), QJsonValue("60"),
                            QJsonValue(0), QJsonValue(5)})
    {
        auto value = valid;
        value["total_bans"] = bad;
        EXPECT_FALSE(decode(value));
    }
    for (const auto &bad : {QJsonValue(0), QJsonValue(-1), QJsonValue(61),
                            QJsonValue(1.5), QJsonValue("3"), QJsonValue(QJsonValue::Null)})
    {
        auto row = first;
        row["ban_count"] = bad;
        auto value = valid;
        value["rows"] = QJsonArray{row, second};
        EXPECT_FALSE(decode(value));
    }
    auto missingRow = first;
    missingRow.remove("ban_count");
    auto value = valid;
    value["rows"] = QJsonArray{missingRow, second};
    EXPECT_FALSE(decode(value));
    value = valid;
    value.remove("total_bans");
    EXPECT_FALSE(decode(value));
    value = valid;
    value["rows"] = QJsonArray{first, first};
    EXPECT_FALSE(decode(value));
    value = valid;
    value["unexpected"] = true;
    EXPECT_FALSE(decode(value));
}

TEST(PublicContentPath, OriginalsOnlyAllowExactFilePaths)
{
    EXPECT_EQ(publicContentPath(QUrl("https://olrite.lol/api/files/abcdef012345"),PublicContentKind::Original),
              "/public/content/preview/read/olrite.lol/api/files/abcdef012345");
    EXPECT_EQ(publicContentPath(QUrl("https://image-club.abrdns.com/media/0123456789.png"), PublicContentKind::Original),
              "/public/content/preview/read/image-club.abrdns.com/media/0123456789.png");
    EXPECT_EQ(publicContentPath(QUrl("https://image.snowrs.com/FixtureAbC_.png"), PublicContentKind::Original),
              "/public/content/preview/read/image.snowrs.com/FixtureAbC_.png");
    for (const auto *url : {"https://olrite.lol/api/delete/abcdef012345",
                           "https://olrite.lol/api/files/abcdef012345?token=x",
                           "https://olrite.lol/api/files/abcdef012345/extra",
                           "https://example.com/api/files/abcdef012345",
                           "https://image-club.abrdns.com/media/0123456789.png#file",
                           "https://image-club.abrdns.com/i/0123456789",
                           "https://image.snowrs.com/v/FixtureAbC_.png",
                           "https://image.snowrs.com/FixtureAbC_.png?key=fixture",
                           "https://image.snowrs.com:84/FixtureAbC_.png",
                           "https://image.snowrs.com.example.org/FixtureAbC_.png"})
        EXPECT_TRUE(publicContentPath(QUrl(QString::fromLatin1(url)), PublicContentKind::Original).isEmpty());
}

TEST(PublicContentPath, OriginalImageUsesOlriteFileInsteadOfThumbnail)
{
    using chatterino::imagepreview::originalImageUrl;
    EXPECT_EQ(originalImageUrl("https://olrite.lol/abcdef012345",
                               "https://olrite.lol/thumb/abcdef012345/400.webp"),
              "https://olrite.lol/api/files/abcdef012345");
    EXPECT_TRUE(originalImageUrl("https://olrite.lol/api/delete/abcdef012345", "").isEmpty());
    EXPECT_TRUE(originalImageUrl("https://olrite.lol/abcdef012345?token=x", "").isEmpty());
    EXPECT_TRUE(originalImageUrl("https://example.com/abcdef012345", "").isEmpty());
}

TEST(PublicContentPath, SevenTVRelayMediaSupportsProfilePictures)
{
    EXPECT_EQ(seventvMediaRelayPath(QUrl("https://cdn.7tv.app/user/0123456789abcdef01234567/profile-picture/89abcdef0123456789abcdef/4x.gif")),
              "/media/user/0123456789abcdef01234567/profile-picture/89abcdef0123456789abcdef/4x.gif");
    EXPECT_EQ(seventvMediaRelayPath(QUrl("https://cdn.7tv.io/emote/0123456789abcdef01234567/2x_static.webp")),
              "/media/emote/0123456789abcdef01234567/2x_static.webp");
    for (const auto *url : {
             "https://cdn.7tv.app/user/0123456789abcdef01234567/profile-picture/89abcdef0123456789abcdef/5x.gif",
             "https://cdn.7tv.app/user/0123456789abcdef01234567/profile-picture/89abcdef0123456789abcdef/4x.gif?size=3",
             "https://example.com/user/0123456789abcdef01234567/profile-picture/89abcdef0123456789abcdef/4x.gif"})
        EXPECT_TRUE(seventvMediaRelayPath(QUrl(QString::fromLatin1(url))).isEmpty());
}

TEST(PublicContentPath, TransientStatusCannotRenewOrExtendTheConfirmedLease)
{
    EXPECT_TRUE(transientPublicStatus(QString()));
    EXPECT_TRUE(transientPublicStatus("busy"));
    EXPECT_TRUE(transientPublicStatus("unavailable"));
    for (const auto *status : {"blocked", "denied", "rejected", "pending", "not_listed", "installation_limit"})
        EXPECT_FALSE(transientPublicStatus(QString::fromLatin1(status))) << status;
    EXPECT_EQ(publicLeaseSeconds({}), 65);
    EXPECT_EQ(publicLeaseSeconds({{"lease_seconds", 75}}), 65);
    EXPECT_EQ(publicLeaseSeconds({{"lease_seconds", 18}}), 18);
    EXPECT_EQ(publicLeaseSeconds({{"lease_seconds", 0}}), 0);
    EXPECT_EQ(publicLeaseSeconds({{"lease_seconds", -4}}), 0);
    EXPECT_EQ(publicLeaseSeconds({{"lease_seconds", "75"}}), 0);
    EXPECT_GE(PublicStatusStartupWaitMs, 2 * PublicStatusTimeoutMs);
}

TEST(PublicContentPath, AutomaticServerApplicationRequiresConsentAndNewAccount)
{
    const auto request = QStringLiteral("request");
    EXPECT_TRUE(shouldAutoApply(true, true, true, false, request, request));
    EXPECT_FALSE(shouldAutoApply(false, true, true, false, request, request));
    EXPECT_FALSE(shouldAutoApply(true, false, true, false, request, request));
    EXPECT_FALSE(shouldAutoApply(true, true, false, false, request, request));
    EXPECT_FALSE(shouldAutoApply(true, true, true, true, request, request));
    for (const auto *status : {"pending", "approved", "denied", "blocked",
                               "rejected", "unavailable", "busy", "not_listed"})
    {
        EXPECT_FALSE(shouldAutoApply(true, true, true, false, QString::fromLatin1(status), request));
    }
    EXPECT_FALSE(shouldAutoApply(true, true, true, false, request, QStringLiteral("installation_limit")));
    EXPECT_FALSE(shouldAutoApply(true, true, true, false, request, QStringLiteral("credential_unreadable")));
    EXPECT_FALSE(shouldAutoApply(true, true, true, false, request, QStringLiteral("pending")));
    EXPECT_FALSE(shouldAutoApply(true, true, true, false, request, QStringLiteral("blocked")));
}

TEST(PublicContentPath, HistoryRetriesRateLimitsWithinBoundedDelay)
{
    using chatterino::NetworkResult;
    using chatterino::recentmessages::detail::historyRetryDelayMs;
    const auto now = QDateTime::fromString(QStringLiteral("2026-11-30T12:00:00Z"), Qt::ISODate);
    const auto retry = [&](int status, const QByteArray &hint, int attempts) {
        return historyRetryDelayMs(
            NetworkResult(QNetworkReply::UnknownContentError, status, {}, {}, {}, hint),
            attempts, now);
    };
    EXPECT_EQ(retry(429, "2", 0), 2000);
    EXPECT_EQ(retry(503, "60", 1), 60000);
    EXPECT_EQ(retry(429, {}, 2), 4000);
    EXPECT_EQ(retry(429, "Mon, 30 Nov 2026 12:00:05 GMT", 0), 5000);
    EXPECT_FALSE(retry(429, "61", 0));
    EXPECT_FALSE(retry(429, "2", 3));
    EXPECT_FALSE(retry(429, "-1", 0));
    EXPECT_FALSE(retry(503, {}, 0));
    EXPECT_FALSE(retry(403, "2", 0));
    EXPECT_FALSE(retry(401, "2", 0));
}

TEST(PublicContentPath, KnownHistorySourcesPreserveBoundsAndLimit)
{
    for (const auto &[origin,name] : std::array<std::pair<QString,QString>,4>{{
        {"https://recent-messages.robotty.de/api/v2/recent-messages/", "robotty"},
        {"https://recent-messages.zneix.eu/api/v2/recent-messages/", "zneix"},
        {"https://rm.lilb.dev/api/v2/recent-messages/", "lilb"},
        {"https://logs.zonian.dev/rm/", "zonian"}}})
    {
        EXPECT_EQ(publicContentPath(QUrl(origin+"Fixture_1?limit=3000&before=1795992000000&after=1795989000000"),PublicContentKind::History),
                  "/public/content/history/"+name+"/fixture_1/3000/1795989000000/1795992000000");
    }
    const QUrl raw("https://logs.zonian.dev/channel/fixture?raw&reverse=true&limit=1000&from=2026-11-30T00:00:00.000Z&to=2026-11-30T00:30:00.000Z");
    EXPECT_EQ(publicContentPath(raw,PublicContentKind::History),
              QString("/public/content/history/raw/fixture/1000/%1/%2").arg(
                QDateTime::fromString("2026-11-30T00:00:00.000Z",Qt::ISODateWithMs).toMSecsSinceEpoch()).arg(
                QDateTime::fromString("2026-11-30T00:30:00.000Z",Qt::ISODateWithMs).toMSecsSinceEpoch()));
    EXPECT_EQ(publicHistoryPath(QUrl("https://recent-messages.robotty.de/api/v2/recent-messages/fixture?limit=1")),
              "/public/content/history/robotty/fixture/1/0/0");
}

TEST(PublicContentPath, HistoryRejectsCustomDestinationsAndUnexpectedParameters)
{
    for(const auto *url:{
        "https://example.com/api/v2/recent-messages/fixture?limit=1",
        "https://recent-messages.robotty.de/api/v2/recent-messages/fixture?limit=10001",
        "https://recent-messages.robotty.de/api/v2/recent-messages/fixture?limit=1&limit=2",
        "https://recent-messages.robotty.de/api/v2/recent-messages/fixture?limit=1&token=x",
        "https://recent-messages.robotty.de/api/v2/recent-messages/fixture?limit=1&after=2&before=1",
        "https://recent-messages.robotty.de/api/v2/recent-messages/fixture/extra?limit=1",
        "https://logs.zonian.dev/channel/fixture?raw&reverse=true&limit=1&from=2026-11-01T00:00:00Z&to=2026-11-30T00:00:00Z"})
        EXPECT_TRUE(publicHistoryPath(QUrl(QString::fromLatin1(url))).isEmpty()) << url;
}

TEST(PublicContentPath, ResolverAndThumbnailsAreReadOnlyAndFixedDestination)
{
    const QString target("https://www.youtube.com/watch?v=abcdefghijk");
    QUrl resolver("https://braize.pajlada.com/chatterino/link_resolver/"+QString::fromUtf8(QUrl::toPercentEncoding(target,{}, "/:")));
    EXPECT_EQ(publicContentPath(resolver,PublicContentKind::Resolve),encodePublicPreview(target,"resolve"));
    EXPECT_EQ(publicContentPath(QUrl("https://olrite.lol/Test123.png"),PublicContentKind::Thumbnail),
              "/public/content/preview/read/olrite.lol/Test123.png");
    EXPECT_EQ(publicContentPath(QUrl("https://i.ytimg.com/vi/abcdefghijk/hqdefault.jpg"),PublicContentKind::Thumbnail),
              "/public/content/preview/read/i.ytimg.com/vi/abcdefghijk/hqdefault.jpg");
    EXPECT_EQ(publicContentPath(QUrl("https://images.example.net/screen.png"),PublicContentKind::Thumbnail),
              encodePublicPreview("https://images.example.net/screen.png","thumbnail"));
    for(const auto *url:{"http://localhost/a.png","https://192.0.2.1/pic.png","https://internal.local/a.png",
        "https://olrite.lol/api/delete/key","https://example.net/image.png?token=fake","https://user@example.net/image.png"})
        EXPECT_TRUE(publicContentPath(QUrl(QString::fromLatin1(url)),PublicContentKind::Thumbnail).isEmpty()) << url;
    EXPECT_TRUE(publicContentPath(QUrl("https://example.net/chatterino/link_resolver/https://example.net"),PublicContentKind::Resolve).isEmpty());
}

TEST(PublicBanHistory, ScopedHistoryBindsChannelAndAcceptsMultipleEvents)
{
    constexpr qint64 now = 30'000;
    const auto request = ban_history::makeRequest(QUrl("https://example.test/"), 100, true);
    EXPECT_EQ(request.rawHeader("X-Noctis-Ban-History"), "3");
    const auto proof = ban_history::proofBody(
        "fixture-hash", "fixture-client", "42", "", "nonce", "room");
    EXPECT_EQ(proof.value("channel"), QString("room"));
    EXPECT_NE(proof.value("proof"), ban_history::proofBody(
        "fixture-hash", "fixture-client", "42", "", "nonce", "another_room").value("proof"));

    const QJsonObject row{{"at_ms", 10'000}, {"channel", "room"}, {"status", "unbanned"},
                          {"last_message", ""}, {"automod", false}, {"lifted_at_ms", 12'000}};
    QJsonObject history{{"user_id", "42"}, {"channel", "room"}, {"total_bans", 23},
                        {"next_cursor", "older"}, {"rows", QJsonArray{row, row}}};
    const auto read = [&history](const QString &scope) {
        return ban_history::readPage({{"status", "ok"}, {"history", history}}, "42", u"", now, scope);
    };
    const auto page = read("room");
    ASSERT_TRUE(page);
    EXPECT_EQ(page->rows.size(), 2);
    EXPECT_EQ(page->totalBans, 23);
    EXPECT_FALSE(read("elsewhere"));
    EXPECT_FALSE(read(""));
    auto different = row;
    different["channel"] = "elsewhere";
    history["rows"] = QJsonArray{row, different};
    EXPECT_FALSE(read("room"));
}
