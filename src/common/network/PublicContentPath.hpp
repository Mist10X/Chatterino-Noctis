#pragma once

#include <QDateTime>
#include <QHash>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>
#include <QUrl>
#include <QUrlQuery>
#include <array>

namespace chatterino::noctis {

// Explicit call-site marker: unrelated requests, custom providers and
// credential-bearing URLs never become public content relay requests.
constexpr auto PublicContentAttribute = static_cast<QNetworkRequest::Attribute>(QNetworkRequest::User + 48);
enum class PublicContentKind { History=1, Resolve, Thumbnail, Original };
inline constexpr auto ImageClubHost = u"image-club.abrdns.com";
inline constexpr auto SnowrsImageHost = u"image.snowrs.com";

inline bool publicPreviewTarget(const QUrl &url)
{
    static const QRegularExpression hostPattern(QStringLiteral(
        R"(\A(?:[a-zA-Z0-9](?:[a-zA-Z0-9-]{0,61}[a-zA-Z0-9])?\.)+[a-zA-Z][a-zA-Z0-9-]{1,62}\z)"));
    const auto host=url.host().toLower();
    if(!url.isValid() || (url.scheme()!=u"https" && url.scheme()!=u"http") ||
       !url.userInfo().isEmpty() || url.hasFragment() ||
       (url.port()!=-1 && url.port()!=(url.scheme()==u"https"?443:80)) ||
       !hostPattern.match(host).hasMatch())
        return false;
    static const QStringList suffixes{".localhost",".local",".internal",".lan",".home",".test",".invalid",".example",".onion"};
    for(const auto &suffix:suffixes)if(host.endsWith(suffix))return false;
    static const QSet<QString> secretKeys{"key","token","access_token","auth","authorization","signature","sig","session","password","jwt"};
    for(const auto &item:QUrlQuery(url).queryItems(QUrl::FullyDecoded))
        if(secretKeys.contains(item.first.toLower()))return false;
    static const QSet<QString> writeSegments{"delete","upload","logout","admin"};
    for(const auto &segment:url.path().toLower().split(u'/'))
        if(writeSegments.contains(segment))return false;
    return true;
}

inline QString encodePublicPreview(const QString &raw, const QString &operation)
{
    const auto bytes=raw.toUtf8();
    if(bytes.isEmpty() || bytes.size()>2048 || raw.contains(u'\\') || !publicPreviewTarget(QUrl(raw,QUrl::StrictMode)))
        return {};
    for(const auto ch:raw)if(ch.unicode()<33)return {};
    return QStringLiteral("/public/content/preview/")+operation+u'/'+
           QString::fromLatin1(bytes.toBase64(QByteArray::Base64UrlEncoding|QByteArray::OmitTrailingEquals));
}

inline QString publicHistoryPath(const QUrl &url)
{
    if(url.scheme()!=u"https" || !url.userInfo().isEmpty() || url.hasFragment() ||
       (url.port()!=-1 && url.port()!=443))return {};
    struct Source {QString host, prefix, name;};
    static const std::array<Source,5> sources{{
        {"recent-messages.robotty.de","/api/v2/recent-messages/","robotty"},
        {"recent-messages.zneix.eu","/api/v2/recent-messages/","zneix"},
        {"rm.lilb.dev","/api/v2/recent-messages/","lilb"},
        {"logs.zonian.dev","/rm/","zonian"},
        {"logs.zonian.dev","/channel/","raw"}
    }};
    const auto path=url.path(QUrl::FullyEncoded);
    for(const auto &source:sources)
    {
        if(url.host()!=source.host || !path.startsWith(source.prefix))continue;
        const auto name=path.sliced(source.prefix.size()).toLower();
        static const QRegularExpression login(QStringLiteral(R"(\A[a-z0-9_]{1,25}\z)"));
        if(!login.match(name).hasMatch())return {};
        QHash<QString,QString> fields;
        const bool raw=source.name==u"raw";
        const QSet<QString> allowed=raw?QSet<QString>{"raw","reverse","limit","from","to"}:
                                       QSet<QString>{"limit","after","before"};
        for(const auto &item:QUrlQuery(url).queryItems(QUrl::FullyDecoded))
        {
            if(!allowed.contains(item.first) || fields.contains(item.first))return {};
            fields.insert(item.first,item.second);
        }
        static const QRegularExpression decimal(QStringLiteral(R"(\A[1-9][0-9]{0,12}\z)"));
        const auto limit=fields.value("limit");
        if(!decimal.match(limit).hasMatch() || limit.toLongLong()>10000)return {};
        qint64 after=0,before=0;
        if(raw)
        {
            if(!fields.contains("raw") || !fields.value("raw").isEmpty() || fields.value("reverse")!=u"true")
                return {};
            const auto start=QDateTime::fromString(fields.value("from"),Qt::ISODateWithMs);
            const auto end=QDateTime::fromString(fields.value("to"),Qt::ISODateWithMs);
            if(!start.isValid() || !end.isValid() ||
               !fields.value("from").endsWith(u'Z') || !fields.value("to").endsWith(u'Z'))return {};
            after=start.toMSecsSinceEpoch();before=end.toMSecsSinceEpoch();
            if(after<=0 || before<=after || before-after>86400000)return {};
        }
        else
        {
            for(const auto &key:{QStringLiteral("after"),QStringLiteral("before")})
                if(fields.contains(key) && !decimal.match(fields.value(key)).hasMatch())return {};
            after=fields.value("after").toLongLong();before=fields.value("before").toLongLong();
            if(after && before && after>=before)return {};
        }
        if(after>9999999999999LL || before>9999999999999LL)return {};
        return QStringLiteral("/public/content/history/")+source.name+u'/'+name+u'/'+limit+u'/'+
               QString::number(after)+u'/'+QString::number(before);
    }
    return {};
}

inline QString publicContentPath(const QUrl &url, PublicContentKind kind)
{
    if(kind==PublicContentKind::History)return publicHistoryPath(url);
    if(kind==PublicContentKind::Original)
    {
        if (!url.isValid() || url.scheme() != u"https" || !url.userInfo().isEmpty() ||
            url.hasFragment() || url.hasQuery() || (url.port() != -1 && url.port() != 443))
            return {};
        static const QRegularExpression olrite(QStringLiteral(R"(\A/api/files/[A-Fa-f0-9]{8,64}\z)"));
        static const QRegularExpression imageClub(QStringLiteral(R"(\A/media/[0-9A-Fa-f]{10,64}\.(?:png|jpe?g|gif|webp|avif|bmp)\z)"));
        static const QRegularExpression snowrs(
            QStringLiteral(R"(\A/[A-Za-z0-9_-]{8,64}\.(?:png|jpe?g|gif|webp|avif|bmp)\z)"),
            QRegularExpression::CaseInsensitiveOption);
        const auto host = url.host();
        const auto path = url.path(QUrl::FullyEncoded);
        if ((host == u"olrite.lol" && olrite.match(path).hasMatch()) ||
            (host == ImageClubHost && imageClub.match(path).hasMatch()) ||
            (host == SnowrsImageHost && snowrs.match(path).hasMatch()))
            return QStringLiteral("/public/content/preview/read/") + host + path;
        return {};
    }
    if(kind!=PublicContentKind::Resolve && kind!=PublicContentKind::Thumbnail)return {};
    if(!url.userInfo().isEmpty() || url.hasFragment())return {};
    const auto path=url.path(QUrl::FullyEncoded);
    static const auto resolve=QStringLiteral("/chatterino/link_resolver/");
    static const auto thumbnail=QStringLiteral("/chatterino/thumbnail/");
    if(url.scheme()==u"https" && url.host()==u"braize.pajlada.com" &&
       (url.port()==-1 || url.port()==443) && !url.hasQuery())
    {
        const auto prefix=kind==PublicContentKind::Resolve?resolve:thumbnail;
        if(path.startsWith(prefix))
            return encodePublicPreview(QUrl::fromPercentEncoding(path.sliced(prefix.size()).toUtf8()),
                kind==PublicContentKind::Resolve?QStringLiteral("resolve"):QStringLiteral("thumbnail"));
    }
    if(kind!=PublicContentKind::Thumbnail || !publicPreviewTarget(url))return {};
    // Fixed known image hosts use the original resolution. Other image URLs
    // are fetched through the existing Chatterino thumbnail provider only.
    if(url.scheme()==u"https" && !url.hasQuery())
    {
        static const QSet<QString> screenHosts{"kappa.lol","olrite.lol","kappalol.fun","segs.lol","eblo.id","image-club.abrdns.com"};
        static const QSet<QString> blocked{"api","delete","account","profile","login","settings","upload","admin","private","token","auth",
            "uploaders","videos","board","about","group","text","register","terms","privacy","albums","images","contact","help","docs","dashboard","random","rules","stats","recent"};
        bool ok=true;
        for(const auto &part:path.toLower().split(u'/'))if(blocked.contains(part))ok=false;
        static const QRegularExpression file(QStringLiteral(R"(\A/(?:[A-Za-z0-9_-]{1,80}/){0,4}[A-Za-z0-9_-]{1,128}\.(?:png|jpe?g|gif|webp|avif|bmp)\z)"),QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression shortImage(QStringLiteral(R"(\A/(?:i/|raw/|file/|files/|image/)?[A-Za-z0-9_-]{4,64}\z)"));
        static const QRegularExpression youtube(QStringLiteral(R"(\A/(?:vi|vi_webp)/[A-Za-z0-9_-]{11}/[A-Za-z0-9_-]{1,48}\.(?:jpg|webp)\z)"));
        static const QRegularExpression imgur(QStringLiteral(R"(\A/[A-Za-z0-9]{5,16}\.(?:png|jpe?g|gif|webp)\z)"),QRegularExpression::CaseInsensitiveOption);
        if((screenHosts.contains(url.host()) && ok && (file.match(path).hasMatch() || shortImage.match(path).hasMatch())) ||
           (url.host()==u"i.ytimg.com" && youtube.match(path).hasMatch()) ||
           (url.host()==u"i.imgur.com" && imgur.match(path).hasMatch()))
            return QStringLiteral("/public/content/preview/read/")+url.host()+path;
    }
    return encodePublicPreview(url.toString(QUrl::FullyEncoded),QStringLiteral("thumbnail"));
}

}  // namespace chatterino::noctis
