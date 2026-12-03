#include "common/network/PublicContentPath.hpp"
#include "common/network/PublicServerAccessPolicy.hpp"
#include "common/network/SeventvRelayMedia.hpp"
#include "providers/recentmessages/RetryPolicy.hpp"
#include "providers/links/ImagePreview.hpp"
#include "Test.hpp"

using namespace chatterino::noctis;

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

TEST(PublicContentPath, ServerOutageDoesNotRestoreAnUnconfirmedOrHiddenPrompt)
{
    std::optional<bool> allowed;
    updatePublicServerPrompt(allowed, {});
    EXPECT_FALSE(allowed.has_value());
    EXPECT_FALSE(showPublicServerOutage(allowed.value_or(false), false));

    updatePublicServerPrompt(allowed, "1");
    updatePublicServerPrompt(allowed, {});
    EXPECT_EQ(allowed, std::optional<bool>(false));
    EXPECT_FALSE(showPublicServerOutage(allowed.value_or(false), false));
    EXPECT_TRUE(showPublicServerOutage(allowed.value_or(false), true));

    updatePublicServerPrompt(allowed, "0");
    EXPECT_EQ(allowed, std::optional<bool>(true));
    EXPECT_TRUE(showPublicServerOutage(allowed.value_or(false), false));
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
