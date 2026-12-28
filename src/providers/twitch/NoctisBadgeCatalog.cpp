// SPDX-License-Identifier: MIT
#include "providers/twitch/NoctisBadgeCatalog.hpp"

#include "Application.hpp"
#include "messages/Emote.hpp"
#include "messages/Image.hpp"
#include "messages/Message.hpp"
#include "messages/layouts/MessageLayoutContainer.hpp"
#include "messages/layouts/MessageLayoutContext.hpp"
#include "messages/layouts/MessageLayoutElement.hpp"
#include "singletons/Paths.hpp"
#include "singletons/Settings.hpp"
#include "singletons/WindowManager.hpp"

#include <QBuffer>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFutureWatcher>
#include <QImageReader>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QPointer>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTimer>
#include <QtConcurrent>
#include <QSet>

namespace chatterino::personal_badges {
namespace {

constexpr int MAX_CATALOG = 448 * 1024;
constexpr int MAX_WEBP = 1536 * 1024;
constexpr qint64 OFFLINE_TTL = 24 * 60 * 60;
struct Assignment {
    QByteArray key;
    QString title;
    bool operator==(const Assignment &) const = default;
};
using Index = QHash<QByteArray, Assignment>;
using Result = std::function<void(QByteArray)>;

QByteArray sha(const QByteArray &data)
{
    return QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex();
}

bool validKey(const QByteArray &s)
{
    return s.size() == 64 && s.indexOf('\0') < 0 &&
           QByteArray::fromHex(s).toHex() == s;
}

std::optional<Index> parse(const QByteArray &raw)
{
    if (raw.size() > MAX_CATALOG)
        return {};
    auto root = QJsonDocument::fromJson(raw).object();
    if (root.value("v").toInt() != 1 || !root.value("badges").isObject())
        return {};
    const auto badges = root.value("badges").toObject();
    const auto titles = root.value("titles").toObject();
    static const QRegularExpression validTitle(
        QStringLiteral(R"(\A[^\p{C}\p{Zl}\p{Zp}<>]{1,48}\z)"));
    if (badges.size() > 1024)
        return {};
    Index result;
    for (auto it = badges.begin(); it != badges.end(); ++it)
    {
        const auto id = it.key().toLatin1();
        const auto key = it.value().toString().toLatin1();
        if (!validKey(id) || !validKey(key))
            return {};
        auto title = titles.value(it.key()).toString().trimmed();
        if (!validTitle.match(title).hasMatch())
            title = QStringLiteral("Chatterino Noctis");
        result.insert(id, Assignment{key, title});
    }
    return result;
}

QByteArray readBounded(const QString &path, int limit)
{
    QFile file(path);
    if (!file.open(QFile::ReadOnly) || file.size() > limit)
        return {};
    return file.read(limit + 1);
}

void save(const QString &path, const QByteArray &data)
{
    QSaveFile out(path);
    if (QDir().mkpath(QFileInfo(path).absolutePath()) &&
        out.open(QFile::WriteOnly) && out.write(data) == data.size())
        out.commit();
}

bool verified(const QByteArray &data, const QByteArray &key)
{
    if (data.isEmpty() || data.size() > MAX_WEBP || sha(data) != key)
        return false;
    QBuffer input;
    input.setData(data);
    input.open(QIODevice::ReadOnly);
    QImageReader reader(&input, "webp");
    reader.setAutoDetectImageFormat(false);
    return reader.canRead() && reader.size() == QSize(72, 72) &&
           reader.imageCount() > 0 && reader.imageCount() <= 300;
}

// Only the public catalog and content-addressed, owner-published artwork.
// No Twitch token, cookies, user lookup or channel data accompany these GETs.
class Catalog final : public QObject
{
public:
    Catalog(QList<QUrl> bases, QString path, bool test)
        : QObject(QCoreApplication::instance())
        , routes(std::move(bases))
        , dir(std::move(path))
        , fixture(test)
    {
        net.setProxy(QNetworkProxy::NoProxy);
        timer.setSingleShot(true);
        connect(&timer, &QTimer::timeout, this, [this] { refresh(); });
    }

    void init()
    {
        const auto path = dir.filePath("catalog.json");
        busy = true;
        background([path] {
            auto age = QFileInfo(path).lastModified().secsTo(QDateTime::currentDateTime());
            return age >= 0 && age < OFFLINE_TTL ? readBounded(path, MAX_CATALOG) : QByteArray{};
        }, [this](QByteArray raw) {
            if (auto parsed = parse(raw))
                apply(*parsed, sha(raw));
            busy = false;
            refresh();
        });
    }

    template <typename Work, typename Done>
    void background(Work work, Done done)
    {
        auto *watch = new QFutureWatcher<QByteArray>(this);
        connect(watch, &QFutureWatcher<QByteArray>::finished, this, [watch, done] {
            watch->deleteLater();
            if (!isAppAboutToQuit())
                done(watch->result());
        });
        watch->setFuture(QtConcurrent::run(std::move(work)));
    }

    bool enabled() const
    {
        return !isAppAboutToQuit() && getSettings()->mist1xShowBadge &&
               getSettings()->showBadgesChatterino;
    }

    void apply(const Index &next, const QByteArray &tag)
    {
        etag = tag;
        lastValid = QDateTime::currentSecsSinceEpoch();
        if (next == assignments)
            return;
        // Titles belong to recipients. Different people can share one WebP.
        for (auto it = artwork.begin(); it != artwork.end(); )
        {
            if (next.contains(it.key()) && assignments.value(it.key()) == next.value(it.key()))
                ++it;
            else
                it = artwork.erase(it);
        }
        assignments = next;
        keysByUser.clear();
        active.clear();
        for (const auto &badge : assignments)
            active.insert(badge.key);
        if (!fixture && !isAppAboutToQuit() && tryGetApp())
            getApp()->getWindows()->forceLayoutChannelViews();
    }

    bool refresh()
    {
        if (busy || !enabled() || routes.isEmpty())
            return false;
        timer.stop();
        busy = true;
        request({}, 0);
        return true;
    }

    void schedule(bool ok)
    {
        busy = false;
        if (!ok && lastValid && QDateTime::currentSecsSinceEpoch() - lastValid >= OFFLINE_TTL)
            apply({}, {});
        if (!fixture && enabled())
            timer.start((ok ? 60 : 90) * 1000 + QRandomGenerator::global()->bounded(8000));
    }

    void request(QByteArray key, int attempt)
    {
        const bool manifest = key.isEmpty();
        if (!enabled() || attempt >= routes.size() ||
            (!manifest && !active.contains(key)))
        {
            if (manifest)
                schedule(false);
            else
                finish(key, {});
            return;
        }
        auto url = routes[(preferred + attempt) % routes.size()];
        if (!manifest)
            url.setPath(url.path() + "/" + QString::fromLatin1(key) + ".webp");
        QNetworkRequest req(url);
        req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        req.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
        req.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
        req.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
        if (manifest && !etag.isEmpty())
            req.setRawHeader("If-None-Match", "\"" + etag + "\"");
        req.setTransferTimeout(12000);
        auto *reply = net.get(req);
        int limit = manifest ? MAX_CATALOG : MAX_WEBP;
        reply->setReadBufferSize(limit + 1);
        connect(reply, &QNetworkReply::readyRead, reply, [reply, limit] {
            if (reply->bytesAvailable() > limit)
                reply->abort();
        });
        QTimer::singleShot(18000, reply, [reply] {
            if (reply->isRunning())
                reply->abort();
        });
        connect(reply, &QNetworkReply::finished, this, [this, key, reply, attempt, limit, manifest] {
            reply->deleteLater();
            if (isAppAboutToQuit())
                return;
            int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (reply->error() != QNetworkReply::NoError)
                code = 0;
            if (manifest && code == 304 && !etag.isEmpty())
            {
                lastValid = QDateTime::currentSecsSinceEpoch();
                schedule(true);
                return;
            }
            auto body = code == 200 ? reply->read(limit + 1) : QByteArray{};
            if (body.isEmpty() || body.size() > limit)
            {
                request(key, attempt + 1);
                return;
            }
            if (manifest)
            {
                auto parsed = parse(body);
                if (!parsed)
                    return request(key, attempt + 1);
                preferred = (preferred + attempt) % routes.size();
                const auto digest = sha(body);
                if (digest != etag)
                {
                    apply(*parsed, digest);
                    const auto cache = dir;
                    const auto current = active;
                    std::ignore = QtConcurrent::run([cache, body, current] {
                        save(cache.filePath("catalog.json"), body);
                        for (const auto &name : cache.entryList({"*.webp"}, QDir::Files | QDir::NoSymLinks))
                        {
                            const auto k = name.chopped(5).toLatin1();
                            if (validKey(k) && !current.contains(k))
                                QFile::remove(cache.filePath(name));
                        }
                    });
                }
                else
                    lastValid = QDateTime::currentSecsSinceEpoch();
                schedule(true);
                return;
            }
            const auto path = dir.filePath(QString::fromLatin1(key) + ".webp");
            background([key, path, body] {
                if (!verified(body, key))
                    return QByteArray{};
                save(path, body);
                return body;
            }, [this, key, attempt](QByteArray bytes) {
                if (bytes.isEmpty())
                    request(key, attempt + 1);
                else
                    finish(key, bytes);
            });
        });
    }

    void finish(const QByteArray &key, const QByteArray &data)
    {
        const auto callbacks = requests.take(key);
        for (const auto &fn : callbacks)
            fn(data);
    }

    void load(const QByteArray &key, Result done)
    {
        if (!enabled() || !validKey(key) || !active.contains(key))
            return done({});
        auto &pending = requests[key];
        pending.append(std::move(done));
        if (pending.size() > 1)
            return;
        const auto path = dir.filePath(QString::fromLatin1(key) + ".webp");
        background([path, key] {
            auto bytes = readBounded(path, MAX_WEBP);
            return verified(bytes, key) ? bytes : QByteArray{};
        }, [this, key](QByteArray bytes) {
            if (bytes.isEmpty())
                request(key, 0);
            else
                finish(key, bytes);
        });
    }

    EmotePtr lookup(const QString &id)
    {
        if (assignments.isEmpty() || id.isEmpty() || !enabled())
            return {};
        auto it = keysByUser.constFind(id);
        if (it == keysByUser.cend())
        {
            if (keysByUser.size() >= 8192)
                keysByUser.clear();
            const auto user = sha(id.toLatin1());
            it = keysByUser.insert(id, assignments.contains(user) ? user : QByteArray{});
        }
        const auto &user = it.value();
        if (user.isEmpty())
            return {};
        auto &entry = artwork[user];
        if (!entry)
        {
            const auto badge = assignments.value(user);
            const Url url{QStringLiteral("noctisbadge:") + QString::fromLatin1(badge.key)};
            entry = std::make_shared<const Emote>(Emote{
                .name = {QStringLiteral("Chatterino Noctis")},
                .images = ImageSet{Image::fromUrl(url, 1, {18, 18}),
                                   Image::fromUrl(url, 0.5, {36, 36}),
                                   Image::fromUrl(url, 0.25, {72, 72})},
                .tooltip = {badge.title},
                .homePage = {QStringLiteral("https://mist10x.github.io/Chatterino-Noctis/")},
            });
        }
        return entry;
    }

    QList<QUrl> routes;
    QDir dir;
    bool fixture;
    bool busy = false;
    int preferred = 0;
    qint64 lastValid = 0;
    QTimer timer;
    QNetworkAccessManager net;
    QByteArray etag;
    Index assignments;
    QSet<QByteArray> active;
    QHash<QString, QByteArray> keysByUser;
    QHash<QByteArray, EmotePtr> artwork;
    QHash<QByteArray, QList<Result>> requests;
};

QPointer<Catalog> catalog;

// The layout owns the creator. A catalog change can retire an image while
// older, off-screen layouts still refer to its tooltip and copy metadata.
class LiveBadge final : public ImageLayoutElement
{
public:
    LiveBadge(const EmotePtr &emote, const ImagePtr &image, QSizeF size)
        : LiveBadge(std::make_unique<BadgeElement>(emote, MessageElementFlag::BadgeChatterino),
                    image, size)
    {
    }

private:
    LiveBadge(std::unique_ptr<BadgeElement> badge, const ImagePtr &image, QSizeF size)
        : ImageLayoutElement(*badge, image, size)
        , badge_(std::move(badge))
    {
    }

    std::unique_ptr<BadgeElement> badge_;
};

}  // namespace

void start(const QList<QUrl> &routes)
{
    auto *app = tryGetApp();
    if (!app || app->isTest() || catalog || routes.isEmpty())
        return;
    auto path = QDir(app->getPaths().cacheDirectory()).filePath("noctis-badges-v1");
    catalog = new Catalog(routes, path, false);
    auto changed = [](bool) {
        if (catalog && catalog->enabled())
            catalog->refresh();
    };
    getSettings()->mist1xShowBadge.connect(changed, false);
    getSettings()->showBadgesChatterino.connect(changed, false);
    catalog->init();
}

void load(const QString &url, Result done)
{
    if (!catalog)
        return done({});
    catalog->load(url.mid(QStringLiteral("noctisbadge:").size()).toLatin1(), std::move(done));
}

EmotePtr find(const QString &userId)
{
    return catalog ? catalog->lookup(userId) : EmotePtr{};
}

bool Slot::handle(MessageElement &element, MessageLayoutContainer &container,
                  const MessageLayoutContext &ctx)
{
    if (used_ || !catalog || !ctx.flags.has(MessageElementFlag::BadgeChatterino) ||
        ctx.message.platform != MessagePlatform::AnyOrTwitch || ctx.message.userID.isEmpty())
        return false;
    const auto flags = element.getFlags();
    bool replace = false;
    if (flags.has(MessageElementFlag::BadgeChatterino))
    {
        const auto *badge = dynamic_cast<const BadgeElement *>(&element);
        if (!badge || badge->getEmote()->name.string != u"Chatterino Noctis")
            return false;
        replace = true;
    }
    else if (!flags.has(MessageElementFlag::Username) ||
             flags.has(MessageElementFlag::RepliedMessage) ||
             element.getLink().type != Link::UserInfo ||
             element.getLink().value.compare(ctx.message.loginName, Qt::CaseInsensitive) != 0)
        return false;
    used_ = true;
    if (auto emote = find(ctx.message.userID))
    {
        auto image = emote->images.getImageOrLoaded(container.getImageScale());
        if (!image->isEmpty() && image->loaded())
        {
            container.addElement(new LiveBadge(emote, image, image->size() * container.getScale()));
            return replace;
        }
    }
    return false;
}

namespace testing {
void begin(const QList<QUrl> &routes, const QString &cache)
{
    if (!getApp()->isTest() || catalog)
        return;
    catalog = new Catalog(routes, cache, true);
    catalog->init();
}
bool refresh()
{
    return catalog && catalog->fixture && catalog->refresh();
}
bool busy()
{
    return catalog && catalog->fixture && (catalog->busy || !catalog->requests.isEmpty());
}
void end()
{
    if (catalog && catalog->fixture)
        delete catalog.data();
}
}  // namespace testing

}  // namespace chatterino::personal_badges
