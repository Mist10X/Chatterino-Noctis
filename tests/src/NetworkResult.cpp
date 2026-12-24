// SPDX-FileCopyrightText: 2023 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "common/network/DirectFirstPolicy.hpp"
#include "common/network/NetworkResult.hpp"

#include "Test.hpp"

using namespace chatterino;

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
