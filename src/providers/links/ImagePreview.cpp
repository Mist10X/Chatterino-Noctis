// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "providers/links/ImagePreview.hpp"

#include "Application.hpp"
#include "common/network/PublicContentPath.hpp"
#include "providers/links/LinkInfo.hpp"
#include "providers/links/LinkResolver.hpp"
#include "messages/Image.hpp"
#include "singletons/Settings.hpp"
#include "singletons/WindowManager.hpp"

#include <QCoreApplication>
#include <QCache>
#include <QHostAddress>
#include <QRegularExpression>
#include <QSet>
#include <QTimer>
#include <QUrl>

#include <algorithm>

namespace chatterino::imagepreview {

namespace {

// Only locally prepared upload thumbnails need an extra cache. The resolver
// already caches remote metadata; each message retains its own result.
QCache<QString, ImagePtr> &uploads()
{
    // Units of one MiB, with a minimum cost of one per thumbnail.
    static QCache<QString, ImagePtr> value(32);
    return value;
}

QCache<QString, ImagePtr> &originals()
{
    static QCache<QString, ImagePtr> value(64);  // MiB, on-demand viewer only
    return value;
}

bool loadsOriginalOnHover(const QString &host)
{
    return host == noctis::ImageClubHost || host == noctis::SnowrsImageHost;
}

QCache<QString, std::weak_ptr<Image>> &originalRequests()
{
    static QCache<QString, std::weak_ptr<Image>> value(96);
    return value;
}

QSet<QString> &deleted()
{
    static QSet<QString> value;
    return value;
}

void scheduleRelayout()
{
    // Several pictures arrive together: one relayout of the chats.
    static bool queued = false;
    if (queued || tryGetApp() == nullptr)
    {
        return;
    }
    queued = true;
    QTimer::singleShot(150, QCoreApplication::instance(), [] {
        queued = false;
        if (auto *app = tryGetApp(); app && app->getWindows())
        {
            app->getWindows()->forceLayoutChannelViews();
        }
    });
}

QUrl parse(const QString &url)
{
    return QUrl(url.contains(QStringLiteral("://"))
                    ? url
                    : QStringLiteral("https://") + url);
}

QString bareHost(const QUrl &url)
{
    auto host = url.host().toLower();
    if (host.startsWith(QStringLiteral("www.")))
    {
        host = host.mid(4);
    }
    return host;
}

bool isPublicHost(const QString &host)
{
    if (host.isEmpty() || !host.contains('.') ||
        host.endsWith(QStringLiteral(".local")) ||
        host.endsWith(QStringLiteral(".localhost")) ||
        host.endsWith(QStringLiteral(".lan")) ||
        host.endsWith(QStringLiteral(".internal")))
    {
        return false;
    }
    QHostAddress address;
    return !address.setAddress(host) ||
           !(address.isLoopback() || address.isPrivateUse() ||
             address.isLinkLocal() || address.isSiteLocal() ||
             address.isUniqueLocalUnicast());
}

}  // namespace

QStringList sites(const QString &setting)
{
    static const QRegularExpression separators(QStringLiteral("[\\s,;]+"));
    QStringList result;
    for (auto site : setting.split(separators, Qt::SkipEmptyParts))
    {
        // "https://www.kappa.lol/" -> "kappa.lol"
        site = bareHost(parse(site.trimmed()));
        if (!site.isEmpty() && !result.contains(site))
        {
            result.append(site);
        }
    }
    return result;
}

bool isImageLink(const QString &url, const QStringList &sites)
{
    const auto parsed = parse(url);
    const auto scheme = parsed.scheme().toLower();
    if (!parsed.isValid() ||
        (scheme != QStringLiteral("https") && scheme != QStringLiteral("http")) ||
        !parsed.userInfo().isEmpty())
    {
        return false;
    }
    const auto host = bareHost(parsed);
    if (!isPublicHost(host))
    {
        return false;
    }

    static const QRegularExpression imageFile(
        QStringLiteral("\\.(png|jpe?g|jfif|gif|webp|avif|bmp)$"),
        QRegularExpression::CaseInsensitiveOption);
    const auto path = parsed.path();
    if (imageFile.match(path).hasMatch())
    {
        return true;
    }

    const auto parts = path.split('/', Qt::SkipEmptyParts);
    if (parts.isEmpty())
    {
        return false;  // the site's main page
    }
    // image-club shares screenshots as /i/<hex id>, not a direct .png URL.
    // Recognize the exact public host and post shape for existing profiles too.
    if (host == QStringLiteral("image-club.abrdns.com") &&
        parts.size() == 2 && parts.front() == QStringLiteral("i"))
    {
        static const QRegularExpression imageClubId(
            QStringLiteral("^[0-9a-fA-F]{10,64}$"));
        return imageClubId.match(parts.back()).hasMatch();
    }
    for (const auto &site : sites)
    {
        if (host == site || host.endsWith(u'.' + site))
        {
            // A post: kappa.lol/vCECFg, eblo.id/hH0WwpT, kappalol.fun/Y8zpTA
            // (or an album there, kappalol.fun/group/<id>). The sites' own
            // pages (eblo.id/videos, kappa.lol/uploaders) only have a logo.
            static const QRegularExpression postId(
                QStringLiteral("^[A-Za-z0-9_-]{4,64}$"));
            static const QSet<QString> sitePages{
                "delete", "uploaders", "upload", "videos", "board", "about",
                "profile", "group", "text", "login", "register", "settings",
                "terms", "privacy", "albums", "images", "contact", "help",
                "api", "docs", "account", "dashboard", "random", "rules",
                "stats", "recent",
            };
            if (parts.size() == 1)
            {
                return postId.match(parts.front()).hasMatch() &&
                       !sitePages.contains(parts.front().toLower());
            }
            return parts.size() == 2 &&
                   (parts.front() == QStringLiteral("group") ||
                    (host == QStringLiteral("olrite.lol") && parts.front() == QStringLiteral("i"))) &&
                   postId.match(parts.back()).hasMatch();
        }
    }
    return false;
}

bool isImageLink(const QString &url)
{
    auto hosts = sites(getSettings()->imagePreviewSites);
    if (getSettings()->imageUploaderKappaFallback && !hosts.contains("olrite.lol"))
    {
        hosts.append("olrite.lol");
    }
    return uploads().contains(key(url)) ||
           isImageLink(url, hosts);
}

QString key(const QString &url)
{
    const auto parsed = parse(url);
    auto path = parsed.path(QUrl::FullyEncoded);
    while (path.endsWith('/'))
    {
        path.chop(1);
    }
    auto result = bareHost(parsed);
    const int port = parsed.port();
    if (port != -1 && port != (parsed.scheme() == QStringLiteral("http") ? 80 : 443))
    {
        result += u':' + QString::number(port);
    }
    result += path;
    if (parsed.hasQuery())
    {
        result += u'?' + parsed.query(QUrl::FullyEncoded);
    }
    return result;
}

ImagePtr cachedUpload(const QString &url)
{
    const auto *uploaded = uploads().object(key(url));
    return uploaded ? *uploaded : nullptr;
}

ImagePtr cachedOriginal(const QString &url)
{
    const auto *image = originals().object(key(url));
    return image ? *image : nullptr;
}

QString originalImageUrl(const QString &link, const QString &thumbnail)
{
    const QUrl proxy(thumbnail, QUrl::StrictMode);
    const QString prefix = QStringLiteral("/chatterino/thumbnail/");
    QString target;
    if (proxy.scheme() == u"https" && proxy.host() == u"braize.pajlada.com" &&
        proxy.userInfo().isEmpty() && !proxy.hasQuery() && !proxy.hasFragment() &&
        (proxy.port() == -1 || proxy.port() == 443))
    {
        const auto encoded = proxy.path(QUrl::FullyEncoded);
        if (encoded.startsWith(prefix))
            target = QUrl::fromPercentEncoding(encoded.sliced(prefix.size()).toUtf8());
    }
    const QUrl postUrl(link, QUrl::StrictMode);
    if (loadsOriginalOnHover(postUrl.host()))
    {
        const QUrl media(target.isEmpty() ? thumbnail : target, QUrl::StrictMode);
        if (!postUrl.isValid() || postUrl.scheme() != u"https" || !postUrl.userInfo().isEmpty() ||
            postUrl.hasQuery() || postUrl.hasFragment() || (postUrl.port() != -1 && postUrl.port() != 443) ||
            postUrl.host() != media.host() ||
            noctis::publicContentPath(media, noctis::PublicContentKind::Original).isEmpty())
            return {};
        const auto mediaPath = media.path(QUrl::FullyEncoded);
        const auto postPath = postUrl.path(QUrl::FullyEncoded);
        auto expectedPost = QStringLiteral("/v") + mediaPath;
        if (postUrl.host() == noctis::ImageClubHost)
        {
            // The media path above has already been checked as /media/<id>.<ext>.
            const auto id = QStringView(mediaPath).sliced(7, mediaPath.indexOf(u'.', 7) - 7);
            expectedPost = QStringLiteral("/i/") + id;
        }
        if (postPath != mediaPath && postPath != expectedPost &&
            !(postUrl.host() == noctis::ImageClubHost && postPath == expectedPost + u'/'))
            return {};
        const auto original = QStringLiteral("https://") + media.host() + mediaPath;
        return original == thumbnail ? QString{} : original;
    }
    for (const auto &candidate : {target, link})
    {
        const QUrl url(candidate, QUrl::StrictMode);
        if (!url.isValid() || url.scheme() != u"https" || url.host() != u"olrite.lol" ||
            url.hasQuery() || url.hasFragment() || !url.userInfo().isEmpty() ||
            (url.port() != -1 && url.port() != 443))
            continue;
        static const QRegularExpression post(QStringLiteral(R"(\A/(?:i/|api/files/)?([A-Fa-f0-9]{8,64})\z)"));
        static const QRegularExpression thumb(QStringLiteral(R"(\A/thumb/([A-Fa-f0-9]{8,64})/[0-9]{1,5}\.webp\z)"));
        auto match = post.match(url.path(QUrl::FullyEncoded));
        if (!match.hasMatch()) match = thumb.match(url.path(QUrl::FullyEncoded));
        if (match.hasMatch())
        {
            const auto original = QStringLiteral("https://olrite.lol/api/files/") + match.captured(1);
            if (original != thumbnail)
                return original;
        }
    }
    return {};
}

ImagePtr viewerOriginal(const QString &link, const ImagePtr &thumbnail)
{
    if (wasDeleted(link))
        return {};
    if (auto local = cachedOriginal(link))
        return local;
    if (!thumbnail)
        return {};
    const auto url = originalImageUrl(link, thumbnail->url().string);
    if (url.isEmpty())
        return {};
    if (!loadsOriginalOnHover(QUrl(link, QUrl::StrictMode).host()))
        return Image::fromLinkOriginal({url});

    auto &requests = originalRequests();
    if (const auto *request = requests.object(url))
    {
        if (auto image = request->lock())
            return image;
    }
    auto image = Image::fromLinkOriginal({url});
    requests.insert(url, new std::weak_ptr<Image>(image));
    return image;
}

ImagePtr hoverOriginal(const QString &link, const ImagePtr &thumbnail)
{
    return loadsOriginalOnHover(QUrl(link, QUrl::StrictMode).host())
        ? viewerOriginal(link, thumbnail) : nullptr;
}

ImagePtr getOrRequest(LinkInfo &info)
{
    const auto k = key(info.originalUrl());
    if (deleted().contains(k))
    {
        return nullptr;
    }
    if (auto *uploaded = uploads().object(k))
    {
        return *uploaded;
    }
    if (info.canResolve() && tryGetApp())
    {
        LinkResolver::resolveThumbnail(&info);
    }
    auto thumbnail = info.thumbnail();
    return thumbnail && thumbnail->url().string.startsWith(
                            QStringLiteral("https://"), Qt::CaseInsensitive)
               ? thumbnail
               : nullptr;
}

void forget(const QString &url)
{
    const auto k = key(url);
    deleted().insert(k);
    uploads().remove(k);
    originals().remove(k);
    scheduleRelayout();
}

bool wasDeleted(const QString &url)
{
    return !deleted().isEmpty() && deleted().contains(key(url));
}

void rememberUpload(const QString &url, ImagePtr thumbnail, ImagePtr original)
{
    const auto k = key(url);
    if (!thumbnail)
    {
        return;
    }
    deleted().remove(k);  // A host may reuse a URL for a new successful upload.
    const auto bytes = qint64(thumbnail->width()) * thumbnail->height() * 4;
    constexpr qint64 mib = 1024 * 1024;
    const auto cost = std::max<qint64>(1, (bytes + mib - 1) / mib);
    uploads().insert(k, new ImagePtr(std::move(thumbnail)), cost);
    originals().remove(k);
    if (original)
    {
        const auto originalBytes = qint64(original->width()) * original->height() * 4;
        const auto originalCost = std::max<qint64>(1, (originalBytes + mib - 1) / mib);
        if (originalCost <= originals().maxCost())
            originals().insert(k, new ImagePtr(std::move(original)), originalCost);
    }
    scheduleRelayout();
}

}  // namespace chatterino::imagepreview
