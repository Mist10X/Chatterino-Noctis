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

}  // namespace chatterino::noctis
