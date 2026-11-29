#pragma once

#include <QRegularExpression>
#include <QString>
#include <QUrl>

#include <array>

namespace chatterino::noctis {

// This policy mirrors the fixed server-side allowlist. In particular, a URL
// extracted from an emote list never becomes an arbitrary upstream request.
inline QString providerRelayPath(const QUrl &url)
{
    if (url.scheme() != QStringLiteral("https") || url.hasQuery() ||
        url.hasFragment() || !url.userInfo().isEmpty() ||
        (url.port() != -1 && url.port() != 443))
        return {};

    struct Route {
        QString host;
        QString name;
        QRegularExpression path;
    };
    static const std::array<Route, 8> routes{{
        {QStringLiteral("api.frankerfacez.com"), QStringLiteral("ffz-api"),
         QRegularExpression(QStringLiteral(R"(\A/v1/(?:set/global|badges/ids|multi_room/(?:id/[1-9][0-9]{0,19}(?:,[1-9][0-9]{0,19}){0,7}|[a-zA-Z0-9_]{1,25}(?:,[a-zA-Z0-9_]{1,25}){0,7}))\z)"))},
        {QStringLiteral("cdn.frankerfacez.com"), QStringLiteral("ffz-cdn"),
         QRegularExpression(QStringLiteral(R"(\A/(?:((?:emote|badge)/[1-9][0-9]{0,19}/(?:animated/)?(?:1|2|4)(?:/animated)?)|room/[1-9][0-9]{0,19}/(?:mod|vip)/(?:1|2|4))\z)"))},
        {QStringLiteral("api.ffzap.com"), QStringLiteral("ffzap"),
         QRegularExpression(QStringLiteral(R"(\A/v1/(?:supporters|user/badge/[1-9][0-9]{0,19}/[123])\z)"))},
        {QStringLiteral("api.betterttv.net"), QStringLiteral("bttv-api"),
         QRegularExpression(QStringLiteral(R"(\A/3/cached/(?:emotes/global|users/twitch/[1-9][0-9]{0,19}|badges/twitch)\z)"))},
        {QStringLiteral("cdn.betterttv.net"), QStringLiteral("bttv-cdn"),
         QRegularExpression(QStringLiteral(R"(\A/(?:emote/[0-9a-fA-F]{24}/[123]x(?:\.(?:webp|png|gif))?|badges/(?:developer|emote_approver|support_volunteer|translator)\.svg)\z)"))},
        {QStringLiteral("chatterinohomies.com"), QStringLiteral("homies-api"),
         QRegularExpression(QStringLiteral(R"(\A/api/badges/list\z)"))},
        {QStringLiteral("cdn.chatterinohomies.com"), QStringLiteral("homies-cdn"),
         QRegularExpression(QStringLiteral(R"(\A/badges/[0-9a-fA-F]{8}(?:-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}/(?:18|36|72)\.(?:webp|png|gif)\z)"))},
        {QStringLiteral("itzalex.github.io"), QStringLiteral("homies-legacy"),
         QRegularExpression(QStringLiteral(R"(\A/(?:badges2?|badgesusers/[A-Za-z0-9_-]{1,64}/badge(?:[23]x)?\.png)\z)"))},
    }};
    const auto path = url.path();
    for (const auto &route : routes)
    {
        if (url.host() == route.host && route.path.match(path).hasMatch())
            return QStringLiteral("/providers/") + route.name + path;
    }
    return {};
}

inline bool providerRelayMedia(const QUrl &url)
{
    const auto path = providerRelayPath(url);
    return path.startsWith(QStringLiteral("/providers/ffz-cdn/")) ||
           path.startsWith(QStringLiteral("/providers/bttv-cdn/")) ||
           path.startsWith(QStringLiteral("/providers/homies-cdn/")) ||
           path.startsWith(QStringLiteral("/providers/ffzap/v1/user/badge/")) ||
           path.startsWith(QStringLiteral("/providers/homies-legacy/badgesusers/"));
}

}  // namespace chatterino::noctis
