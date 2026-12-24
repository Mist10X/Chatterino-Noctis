#pragma once

#include <QRegularExpression>
#include <QUrl>

namespace chatterino::noctis {

inline QString seventvMediaRelayPath(const QUrl &url)
{
    if (url.scheme() != u"https" || url.hasQuery() || url.hasFragment() ||
        !url.userInfo().isEmpty() || (url.port() != -1 && url.port() != 443) ||
        (url.host() != u"cdn.7tv.app" && url.host() != u"cdn.7tv.io"))
        return {};
    static const QRegularExpression media(QStringLiteral(
        "\\A/(?:(?:emote|badge|paint)/(?:[0-9a-fA-F]{24}|[0-9A-HJKMNP-TV-Z]{26})/[1-4]x(?:_static)?"
        "|user/(?:[0-9a-fA-F]{24}|[0-9A-HJKMNP-TV-Z]{26})/profile-picture/"
        "(?:[0-9a-fA-F]{24}|[0-9A-HJKMNP-TV-Z]{26})/[1-4]x)\\.(?:webp|avif|png|gif)\\z"));
    const auto path = url.path();
    return media.match(path).hasMatch() ? QStringLiteral("/media") + path : QString{};
}

// A successful HTTP transfer can still contain unreadable or partial
// image data. Only the supported 7TV CDN files get a fresh download.
inline bool retrySevenTVDecode(const QUrl &url, int status)
{
    return status == 200 && !seventvMediaRelayPath(url).isEmpty();
}

// A gateway error can come from the direct network path. Try the approved
// 7TV relay for these public files while honoring explicit Retry-After.
inline bool seventvMediaGatewayUnavailable(const QUrl &url, int status,
                                           bool retryAfter)
{
    return !retryAfter &&
           (status == 408 || status == 502 || status == 503 || status == 504) &&
           !seventvMediaRelayPath(url).isEmpty();
}

}  // namespace chatterino::noctis
