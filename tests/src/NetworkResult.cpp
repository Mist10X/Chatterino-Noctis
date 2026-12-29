// SPDX-FileCopyrightText: 2023 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "common/network/DirectFirstPolicy.hpp"
#include "common/network/NetworkResult.hpp"
#include "common/network/PublicLastMessageApi.hpp"
#include "common/network/PublicServerAccessPolicy.hpp"

#include "Test.hpp"
#include "providers/seventv/SeventvSnapshotStatus.hpp"
#include <QJsonArray>
#include "widgets/helper/PublicBanBatchQueue.hpp"

using namespace chatterino;

TEST(PublicApplication, WaitsForDirectoryWithoutBlockingOrdinaryReads)
{
    using namespace noctis;
    EXPECT_GT(PublicAccessTimeoutMs, 5000);
    EXPECT_LT(PublicStatusTimeoutMs, PublicAccessTimeoutMs);
    EXPECT_EQ(publicApplicationRetryDelay(0, false), 1000);
    EXPECT_GE(publicApplicationRetryDelay(0, true), 5000);
    EXPECT_EQ(publicApplicationRetryDelay(100, false), 32000);
    EXPECT_EQ(publicPendingPollDelay(0), 2000);
    EXPECT_EQ(publicPendingPollDelay(100), 25000);
}

TEST(PublicApplication, LocalStopAndManualResumeDoNotTriggerAutomaticRequests)
{
    using namespace noctis;
    for (const auto *status : {"stopped", "resume", "blocked", "installation_limit"})
        EXPECT_FALSE(shouldAutoApply(true, true, true, false,
                                     QStringLiteral("request"), QString::fromLatin1(status)));
}

TEST(PublicLastMessageApi, ChecksIdentityFreshnessAndShape)
{
    using namespace noctis;
    constexpr qint64 now = 1800000000000;
    QJsonObject last{{"channel", "morphe_ya"}, {"at_ms", now - 1000}};
    const auto parse = [&last](const QString &uid = "42") {
        return parseLastMessage({{"user", "42"}, {"last", last}}, uid, now);
    };
    auto result = parse();
    ASSERT_TRUE(result);
    EXPECT_EQ(result->channel, "morphe_ya");
    EXPECT_EQ(result->atMs, now - 1000);
    EXPECT_FALSE(parse("43"));
    EXPECT_FALSE(validLastMessageUser("0"));
    EXPECT_FALSE(validLastMessageUser("042"));
    EXPECT_FALSE(validLastMessageUser("42\n"));
    EXPECT_FALSE(parseLastMessage({{"user","42"}}, "42", now));
    const auto empty = parseLastMessage({{"user","42"}, {"last", QJsonValue::Null}}, "42", now);
    ASSERT_TRUE(empty);
    EXPECT_TRUE(empty->channel.isEmpty());
    last.insert("channel", "../other");
    EXPECT_FALSE(parse());
    last.insert("channel", "kopsteep");
    last.insert("at_ms", now + 60001);
    EXPECT_FALSE(parse());
    last.insert("at_ms", now - 86400000);
    EXPECT_FALSE(parse());
    last.insert("at_ms", "1800000000000");
    EXPECT_FALSE(parse());
    last.insert("at_ms", now);
    last.insert("text", "unexpected");
    EXPECT_FALSE(parse());
}

TEST(SeventvSnapshot, DistinguishesEmptyMissingAndMisdirectedData)
{
    using namespace seventv;
    QJsonObject json{{"id", "31"}};
    EXPECT_EQ(classifySnapshot({}, "31"), ChannelSnapshot::Incomplete);
    EXPECT_EQ(classifySnapshot(json, "31"), ChannelSnapshot::Incomplete);
    json.insert("emote_set", QJsonValue::Null);
    EXPECT_EQ(classifySnapshot(json, "31"), ChannelSnapshot::NoSet);
    EXPECT_EQ(classifySnapshot(json, "32"), ChannelSnapshot::Incomplete);
    json.insert("emote_set", QJsonObject{{"id", "4"}});
    EXPECT_EQ(classifySnapshot(json, "31"), ChannelSnapshot::Incomplete);
    json.insert("emote_set", QJsonObject{{"emotes", "broken"}});
    EXPECT_EQ(classifySnapshot(json, "31"), ChannelSnapshot::Incomplete);
    json.insert("emote_set", QJsonObject{{"emotes", QJsonArray{}}});
    EXPECT_EQ(classifySnapshot(json, "31"), ChannelSnapshot::Complete);
    EXPECT_EQ(classifySnapshot(json, "32"), ChannelSnapshot::Incomplete);
}

TEST(PublicBanBatchQueue, RecoverPerAuthorWithoutBlockingOtherTabs)
{
    PublicBanBatchQueue queue;
    const QList<VisibleBanAuthor> rows{{"12", 8}, {"13", 7}, {"12", 5}};
    queue.defer("12", 0);
    EXPECT_EQ(queue.take(rows, 1, 1), QStringList{"13"});
    EXPECT_EQ(queue.take(rows, 4000, 1), QStringList{"12"});
    queue.defer("12", 4000);
    EXPECT_EQ(queue.take(rows, 11999, 1), QStringList{"13"});
    queue.resolved("12");
    EXPECT_EQ(queue.take(rows, 11999, 1), QStringList{"12"});
    queue.defer("12", 12000);
    queue.resetRetries();
    EXPECT_EQ(queue.take(rows, 12001, 1), QStringList{"12"});
}

TEST(PublicBanBatchQueue, NoChargeForDeferredAuthorsAndNoQuotaReset)
{
    PublicBanBatchQueue queue;
    queue.defer("1", 0);
    for (int i = 0; i < 50; ++i)
        EXPECT_TRUE(queue.take({{"1", 5}}, 0, 1).empty());
    for (int i = 0; i < 32; ++i)
        EXPECT_EQ(queue.take({{"2", 5}}, 0, 1), QStringList{"2"});
    queue.resetRetries();
    EXPECT_TRUE(queue.take({{"1", 5}}, 0, 1).empty());
    EXPECT_EQ(queue.take({{"1", 5}}, 1670, 1), QStringList{"1"});
}

using Error = NetworkResult::NetworkError;

namespace {

void checkResult(const NetworkResult &res, Error error,
                 std::optional<int> status, const QString &formatted)
{
    ASSERT_EQ(res.error(), error);
    ASSERT_EQ(res.status(), status);
    ASSERT_EQ(res.formatError(), formatted);
}

}  // namespace

TEST(NetworkResult, NoError)
{
    checkResult({Error::NoError, 200, {}}, Error::NoError, 200, "200");
    checkResult({Error::NoError, 202, {}}, Error::NoError, 202, "202");

    // no status code
    checkResult({Error::NoError, {}, {}}, Error::NoError, std::nullopt,
                "NoError");
}

TEST(NetworkResult, Errors)
{
    checkResult({Error::TimeoutError, {}, {}}, Error::TimeoutError,
                std::nullopt, "TimeoutError");
    checkResult({Error::RemoteHostClosedError, {}, {}},
                Error::RemoteHostClosedError, std::nullopt,
                "RemoteHostClosedError");

    // status code takes precedence
    checkResult({Error::InternalServerError, 400, {}},
                Error::InternalServerError, 400, "400");

    // error takes precedence (1..=99)
    checkResult({Error::BackgroundRequestNotAllowedError, 400, {}},
                Error::BackgroundRequestNotAllowedError, 400,
                "BackgroundRequestNotAllowedError");
    checkResult({Error::UnknownNetworkError, 400, {}},
                Error::UnknownNetworkError, 400, "UnknownNetworkError");
}

TEST(NetworkResult, SuccessfulHeadersDoNotMaskAnInterruptedDownload)
{
    checkResult({Error::ProtocolFailure, 200, "partial"}, Error::ProtocolFailure,
                200, "ProtocolFailure");
    using noctis::interruptedDownload;
    EXPECT_TRUE(interruptedDownload(200, Error::ProtocolFailure));
    EXPECT_TRUE(interruptedDownload(200, Error::RemoteHostClosedError));
    EXPECT_TRUE(interruptedDownload(200, Error::TimeoutError));
    for (auto error : {Error::NoError, Error::OperationCanceledError,
                       Error::SslHandshakeFailedError, Error::AuthenticationRequiredError})
        EXPECT_FALSE(interruptedDownload(200, error));
    for (int status : {0, 204, 301, 401, 403, 404, 429, 503})
        EXPECT_FALSE(interruptedDownload(status, Error::ProtocolFailure));
    EXPECT_FALSE(noctis::directBeforeWrite(200, Error::ProtocolFailure));
}

TEST(NetworkResult, TabReadBurstsAreSeparatedAndDoNotDelayTheFirstHistory)
{
    using namespace std::chrono_literals;
    noctis::TabReadPacer pacer;
    const auto now = noctis::TabReadPacer::Clock::time_point{} + 10s;
    EXPECT_EQ(pacer.reserve(false, now), 0ms);
    EXPECT_EQ(pacer.reserve(false, now), 0ms);
    EXPECT_GT(pacer.reserve(false, now), 0ms);
    EXPECT_EQ(pacer.reserve(true, now), 0ms);
    EXPECT_EQ(pacer.reserve(true, now), 0ms);
    EXPECT_EQ(pacer.reserve(true, now), 250ms);
    for (int i = 0; i < 80; ++i)
        EXPECT_LE(pacer.reserve(true, now), 2400ms);
    EXPECT_EQ(pacer.reserve(true, now + 5s), 0ms);
}

TEST(NetworkResult, InvalidError)
{
    checkResult({static_cast<Error>(1000000), {}, {}},
                static_cast<Error>(1000000), std::nullopt,
                "unknown error (1000000)");
    checkResult({static_cast<Error>(-1), 42, {}}, static_cast<Error>(-1), 42,
                "unknown error (status: 42, error: -1)");
}
