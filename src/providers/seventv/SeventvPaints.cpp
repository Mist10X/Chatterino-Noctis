#include "providers/seventv/SeventvPaints.hpp"
#include "common/network/DirectFirstPolicy.hpp"

#include "Application.hpp"
#include "common/network/NetworkRequest.hpp"
#include "common/network/NetworkResult.hpp"
#include "common/QLogging.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "providers/seventv/SeventvBadges.hpp"
#include "providers/seventv/SeventvPersonalLookup.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "providers/twitch/TwitchChannel.hpp"
#include "providers/twitch/api/Helix.hpp"
#include "messages/Image.hpp"
#include "providers/seventv/SeventvCacheWriter.hpp"
#include "providers/seventv/eventapi/Dispatch.hpp"
#include "providers/seventv/paints/LinearGradientPaint.hpp"
#include "providers/seventv/paints/PaintDropShadow.hpp"
#include "providers/seventv/paints/RadialGradientPaint.hpp"
#include "providers/seventv/paints/UrlPaint.hpp"
#include "singletons/Paths.hpp"
#include "singletons/Settings.hpp"
#include "singletons/WindowManager.hpp"
#include "util/DebugCount.hpp"
#include "util/Variant.hpp"

#include <QDateTime>
#include <QDir>
#include <QRegularExpression>
#include <QSet>
#include <QFile>
#include <QJsonDocument>
#include <QTimer>
#include <QThread>
#include <QThread>
#include <QPointer>
#include <QUrlQuery>

#include <chrono>
#include <utility>

namespace {
using namespace chatterino;
using namespace Qt::Literals::StringLiterals;

void queuePaintRedraw(SeventvPaints *owner)
{
    if (QThread::currentThread() != owner->thread())
    {
        QMetaObject::invokeMethod(owner, [owner] { queuePaintRedraw(owner); },
                                  Qt::QueuedConnection);
        return;
    }
    static QPointer<SeventvPaints> queued;
    if (queued == owner)
    {
        return;
    }
    queued = owner;
    QTimer::singleShot(16, Qt::PreciseTimer, owner, [owner] {
        if (queued == owner)
        {
            queued.clear();
        }
        if (auto *app = tryGetApp())
        {
            app->getWindows()->invalidateChannelViewBuffers();
        }
    });
}

constexpr std::chrono::minutes SEVENTV_PAINT_FRAME_CACHE_LIFETIME{4};
/// A saved assignment 7TV hasn't confirmed for this long is dropped.
constexpr qint64 SAVED_ASSIGNMENT_LIFETIME_S = 14 * 24 * 3600;
constexpr int SAVE_DELAY_MS = 30 * 1000;
/// A paint 7TV confirmed this recently isn't looked up again. 7TV pushes a
/// change only to channels where the wearer's client reported presence, so
/// the lookup is what catches a paint changed on the site.
constexpr qint64 LOOKUP_AFTER_S = 5 * 60;
/// Your own paint: asked again this soon (on your messages and by the timer).
constexpr std::chrono::seconds OWN_REFRESH_INTERVAL{15};
constexpr qint64 ACTIVE_CHATTER_LIFETIME_S = 120;
constexpr size_t ACTIVE_CHATTER_LIMIT = 512;
constexpr int LOOKUP_INTERVAL_MS = 1000;
// Only touched on the owning GUI thread, and erased when that provider is
// destroyed. Keep this auxiliary queue independent of the paint cache.
struct MentionLookupState {
    QStringList logins;
    std::unordered_map<QString, qint64> requestedAt;
    bool armed = false;
};
std::unordered_map<const SeventvPaints *, MentionLookupState> mentionLookups;

const QString LOOKUP_URL = QStringLiteral("https://7tv.io/v3/gql");
const QString LOOKUP_FIELDS = QStringLiteral(
    "{style{paint_id paint{id name color function angle shape image_url "
    "repeat stops{at color} shadows{x_offset y_offset radius color}} "
    "badge_id badge{id name tooltip tag host{url files{name format width "
    "height}}}}}");

qint64 nowSeconds()
{
    return QDateTime::currentSecsSinceEpoch();
}

QColor rgbaToQColor(const uint32_t color)
{
    auto red = (int)((color >> 24) & 0xFF);
    auto green = (int)((color >> 16) & 0xFF);
    auto blue = (int)((color >> 8) & 0xFF);
    auto alpha = (int)(color & 0xFF);

    return {red, green, blue, alpha};
}

std::optional<QColor> parsePaintColor(const QJsonValue &color)
{
    if (color.isNull())
    {
        return std::nullopt;
    }

    return rgbaToQColor(color.toInt());
}

QGradientStops parsePaintStops(const QJsonArray &stops)
{
    QGradientStops parsedStops;
    double lastStop = -1;

    for (const auto stop : stops)
    {
        const auto stopObject = stop.toObject();

        const auto rgbaColor = stopObject["color"].toInt();
        auto position = stopObject["at"].toDouble();

        if (position <= lastStop)
        {
            position = lastStop + 0.0000001;
        }

        lastStop = position;
        parsedStops.append(QGradientStop(position, rgbaToQColor(rgbaColor)));
    }

    return parsedStops;
}

std::vector<PaintDropShadow> parseDropShadows(const QJsonArray &dropShadows)
{
    std::vector<PaintDropShadow> parsedDropShadows;

    for (const auto shadow : dropShadows)
    {
        const auto shadowObject = shadow.toObject();

        const auto xOffset = shadowObject["x_offset"].toDouble();
        const auto yOffset = shadowObject["y_offset"].toDouble();
        const auto radius = shadowObject["radius"].toDouble();
        const auto rgbaColor = shadowObject["color"].toInt();

        parsedDropShadows.emplace_back(xOffset, yOffset, radius,
                                       rgbaToQColor(rgbaColor));
    }

    return parsedDropShadows;
}

std::optional<std::shared_ptr<Paint>> parsePaint(const QJsonObject &paintJson)
{
    const QString name = paintJson["name"].toString();
    const QString id = paintJson["id"].toString();

    const auto color = parsePaintColor(paintJson["color"]);
    const bool repeat = paintJson["repeat"].toBool();
    const float angle = (float)paintJson["angle"].toDouble();

    const QGradientStops stops = parsePaintStops(paintJson["stops"].toArray());

    const auto shadows = parseDropShadows(paintJson["shadows"].toArray());

    const QString function = paintJson["function"].toString();
    if (function == "LINEAR_GRADIENT" || function == "linear-gradient")
    {
        return std::make_shared<LinearGradientPaint>(name, id, color, stops,
                                                     repeat, angle, shadows);
    }

    if (function == "RADIAL_GRADIENT" || function == "radial-gradient")
    {
        return std::make_shared<RadialGradientPaint>(name, id, stops, repeat,
                                                     shadows);
    }

    if (function == "URL" || function == "url")
    {
        const QString url = paintJson["image_url"].toString();
        const ImagePtr image = Image::fromUrl({url}, 1);
        if (image == nullptr)
        {
            return std::nullopt;
        }
        image->setFrameCacheLifetime(SEVENTV_PAINT_FRAME_CACHE_LIFETIME);

        return std::make_shared<UrlPaint>(name, id, image, shadows);
    }

    return std::nullopt;
}

}  // namespace

namespace chatterino {

SeventvPaints::SeventvPaints() = default;

SeventvPaints::~SeventvPaints()
{
    mentionLookups.erase(this);
    if (this->dirty_)
    {
        this->save();
    }
    seventv::CacheWriter::instance().drain();
}

void SeventvPaints::ensureLoaded() const
{
    std::call_once(this->loaded_, [this] {
        auto *self = const_cast<SeventvPaints *>(this);
        self->load();
        // Your own paint and badge first, before you write anything.
        self->refreshOwn();
        QMetaObject::invokeMethod(self, [self] {
            self->ownTimer_ = std::make_unique<QTimer>();
            QObject::connect(self->ownTimer_.get(), &QTimer::timeout,
                             [self] {
                                 self->refreshOwn();
                                 self->refreshActive();
                             });
            self->ownTimer_->start(OWN_REFRESH_INTERVAL);
        });
    });
}

void SeventvPaints::refreshOwn()
{
    auto account = getApp()->getAccounts()->twitch.getCurrent();
    if (account && !account->isAnon())
    {
        this->queueLookup(account->getUserName(), account->getUserId());
    }
}

void SeventvPaints::refreshEquipped()
{
    const auto account = getApp()->getAccounts()->twitch.getCurrent();
    if (!account || account->isAnon())
        return;
    // Do not wait for the usual own-account cache window. The existing
    // batch queue still deduplicates reads and enforces its backoff.
    auto request = [this, id = account->getUserId()] {
        const auto current = getApp()->getAccounts()->twitch.getCurrent();
        if (!current || current->isAnon() || current->getUserId() != id)
            return;
        {
            std::unique_lock lock(this->mutex_);
            this->lookupTimes_.erase(current->getUserName().toLower());
        }
        this->refreshOwn();
    };
    request();
    QTimer::singleShot(3000, this, request);
}

void SeventvPaints::refreshActive()
{
    if (!getSettings()->displaySevenTVPaints && !getSettings()->showBadgesSevenTV)
    {
        return;
    }
    const auto now = nowSeconds();
    {
        std::unique_lock lock(this->mutex_);
        std::erase_if(this->lookupTimes_, [now](const auto &entry) {
            return now - entry.second >= LOOKUP_AFTER_S;
        });
    }
    std::vector<std::pair<QString, QString>> active;
    {
        std::unique_lock lock(this->lookupMutex_);
        std::erase_if(this->activeChatters_, [now](const auto &entry) {
            return now - entry.second.second >= ACTIVE_CHATTER_LIFETIME_S;
        });
        for (const auto &[login, entry] : this->activeChatters_)
        {
            active.emplace_back(login, entry.first);
        }
    }
    // Refresh recent chatters, including people who just enabled a paint.
    // The per-user freshness, bounded batch queue and active lifetime limit
    // preserve the network rate; inactive users are never polled forever.
    for (const auto &[login, userID] : active)
    {
        this->queueLookup(login, userID);
    }
}

void SeventvPaints::load()
{
    this->file_ = QDir(getApp()->getPaths().miscDirectory)
                      .absoluteFilePath(QStringLiteral("seventv-paints.json"));

    QFile file(this->file_);
    if (!file.open(QFile::ReadOnly))
    {
        return;
    }
    const auto root = QJsonDocument::fromJson(file.readAll()).object();

    std::unique_lock lock(this->mutex_);

    const auto paints = root["paints"].toObject();
    for (auto it = paints.begin(); it != paints.end(); ++it)
    {
        const auto json = it.value().toObject();
        if (auto paint = parsePaint(json))
        {
            this->knownPaints_[it.key()] = *paint;
            this->paintJson_[it.key()] = json;
        }
    }

    const auto oldest = nowSeconds() - SAVED_ASSIGNMENT_LIFETIME_S;
    auto restore = [&](const QJsonObject &users, auto &map, auto &confirmed) {
        for (auto it = users.begin(); it != users.end(); ++it)
        {
            const auto user = it.value().toObject();
            const auto when =
                static_cast<qint64>(user["lastConfirmed"].toDouble());
            const auto paint =
                this->knownPaints_.find(user["paintId"].toString());
            if (when < oldest || paint == this->knownPaints_.end())
            {
                continue;
            }
            map[it.key().toLower()] = paint->second;
            confirmed[it.key().toLower()] = when;
        }
    };
    restore(root["twitch"].toObject(), this->twitchPaintMap_,
            this->twitchConfirmed_);
    restore(root["kick"].toObject(), this->kickPaintMap_,
            this->kickConfirmed_);

    const auto badges = root["badges"].toObject();
    for (auto it = badges.begin(); it != badges.end(); ++it)
    {
        this->badgeJson_[it.key()] = it.value().toObject();
    }
    auto *registry = getApp()->getSeventvBadges();
    const auto userBadges = root["twitchBadges"].toObject();
    for (auto it = userBadges.begin(); it != userBadges.end(); ++it)
    {
        const auto entry = it.value().toObject();
        const auto badgeID = entry["badgeId"].toString();
        const auto when = static_cast<qint64>(entry["lastConfirmed"].toDouble());
        const auto json = this->badgeJson_.find(badgeID);
        if (when < oldest || json == this->badgeJson_.end())
        {
            continue;
        }
        registry->registerBadge(json->second);
        registry->assignBadgeToUser(badgeID, UserId{it.key()});
        this->twitchBadges_[it.key()] = {badgeID, when};
    }

    const auto fresh = nowSeconds() - LOOKUP_AFTER_S;
    const auto lookups = root["lookups"].toObject();
    for (auto it = lookups.begin(); it != lookups.end(); ++it)
    {
        const auto when = static_cast<qint64>(it.value().toDouble());
        if (when >= fresh)
        {
            this->lookupTimes_[it.key().toLower()] = when;
        }
    }

    qCDebug(chatterinoSeventv)
        << "Restored" << this->knownPaints_.size() << "7TV paints and"
        << this->twitchPaintMap_.size() + this->kickPaintMap_.size()
        << "assignments from disk";
    const bool restoredBadges = !this->twitchBadges_.empty();
    lock.unlock();
    if (restoredBadges)
    {
        notifyGlobalChatBadgesChanged();
    }
}

void SeventvPaints::queueSave()
{
    this->dirty_ = true;
    if (this->saveQueued_.exchange(true))
    {
        return;
    }
    QTimer::singleShot(SAVE_DELAY_MS, this, [this] {
        this->saveQueued_ = false;
        this->save();
    });
}

void SeventvPaints::save()
{
    if (this->file_.isEmpty())
    {
        return;
    }

    // Copy only the serializable values while locked. In particular, never
    // release the last Paint (which may own a pixmap) on the writer thread.
    struct Assignment {
        QString user;
        QString id;
        qint64 at;
        QJsonObject definition;
    };
    struct Snapshot {
        std::vector<Assignment> twitch, kick, badges;
        std::vector<std::pair<QString, qint64>> lookups;
    } snapshot;
    const auto now = nowSeconds();
    {
        std::shared_lock lock(this->mutex_);
        this->dirty_ = false;
        auto collect = [&](const auto &map, const auto &confirmed, auto &out) {
            out.reserve(map.size());
            for (const auto &[name, paint] : map)
            {
                auto json = this->paintJson_.find(paint->id);
                auto when = confirmed.find(name);
                if (json != this->paintJson_.end() && when != confirmed.end())
                    out.push_back({name, paint->id, when->second, json->second});
            }
        };
        collect(this->twitchPaintMap_, this->twitchConfirmed_, snapshot.twitch);
        collect(this->kickPaintMap_, this->kickConfirmed_, snapshot.kick);
        snapshot.badges.reserve(this->twitchBadges_.size());
        for (const auto &[userID, entry] : this->twitchBadges_)
        {
            auto json = this->badgeJson_.find(entry.first);
            if (json != this->badgeJson_.end())
                snapshot.badges.push_back({userID, entry.first, entry.second, json->second});
        }
        for (const auto &[login, when] : this->lookupTimes_)
        {
            if (when >= now - LOOKUP_AFTER_S)
                snapshot.lookups.emplace_back(login, when);
        }
    }

    seventv::CacheWriter::instance().save(this->file_, [data = std::move(snapshot), now] {
        QJsonObject paints, badges, lookups;
        auto users = [](const auto &rows, QJsonObject &definitions, const QString &key) {
            QJsonObject assignments;
            for (const auto &row : rows)
            {
                definitions[row.id] = row.definition;
                assignments[row.user] = QJsonObject{
                    {key, row.id},
                    {QStringLiteral("lastConfirmed"), static_cast<double>(row.at)},
                };
            }
            return assignments;
        };
        const auto twitch = users(data.twitch, paints, QStringLiteral("paintId"));
        const auto kick = users(data.kick, paints, QStringLiteral("paintId"));
        const auto userBadges = users(data.badges, badges, QStringLiteral("badgeId"));
        for (const auto &[login, when] : data.lookups)
            lookups[login] = static_cast<double>(when);
        return QJsonObject{{"twitch", twitch}, {"kick", kick}, {"paints", paints},
                           {"badges", badges}, {"twitchBadges", userBadges},
                           {"lookups", lookups}, {"version", 1},
                           {"savedAt", static_cast<double>(now)}};
    });
}

void SeventvPaints::noteTwitchChatter(const QString &login,
                                      const QString &userID, bool live)
{
    if (login.isEmpty() || userID.isEmpty() ||
        (!getSettings()->displaySevenTVPaints &&
         !getSettings()->showBadgesSevenTV))
    {
        return;
    }
    this->ensureLoaded();
    if (live)
    {
        std::unique_lock lock(this->lookupMutex_);
        const auto key = login.toLower();
        if (this->activeChatters_.contains(key) ||
            this->activeChatters_.size() < ACTIVE_CHATTER_LIMIT)
        {
            this->activeChatters_[key] = {userID, nowSeconds()};
        }
    }
    this->queueLookup(login, userID, live);
}

void SeventvPaints::noteTwitchMention(const QString &login)
{
    if (!getSettings()->displaySevenTVPaints || getApp()->isTest() ||
        QThread::currentThread() != this->thread() ||
        getApp()->getAccounts()->twitch.getCurrent()->isAnon())
    {
        return;
    }
    const auto key = login.toLower();
    this->ensureLoaded();
    {
        std::shared_lock lock(this->mutex_);
        const auto it = this->lookupTimes_.find(key);
        if (this->twitchPaintMap_.contains(key) ||
            (it != this->lookupTimes_.end() && nowSeconds() - it->second < LOOKUP_AFTER_S))
        {
            return;
        }
    }
    {
        std::unique_lock lock(this->lookupMutex_);
        if (this->lookupQueue_.contains(key))
        {
            return;
        }
    }
    const auto now = nowSeconds();
    auto &pending = mentionLookups[this];
    if (const auto it = pending.requestedAt.find(key);
        it != pending.requestedAt.end() && now - it->second < LOOKUP_AFTER_S)
    {
        return;
    }
    if (pending.logins.size() >= 100)
    {
        return;
    }
    if (pending.requestedAt.size() >= 4096)
    {
        std::erase_if(pending.requestedAt, [now](const auto &pair) {
            return now - pair.second >= LOOKUP_AFTER_S;
        });
        if (pending.requestedAt.size() >= 4096)
        {
            return;
        }
    }
    pending.requestedAt[key] = now;
    pending.logins.push_back(key);
    if (!pending.armed)
    {
        pending.armed = true;
        QTimer::singleShot(1000, this, &SeventvPaints::resolveMentionLogins);
    }
}

void SeventvPaints::resolveMentionLogins()
{
    auto &pending = mentionLookups[this];
    pending.armed = false;
    auto logins = std::exchange(pending.logins, QStringList{});
    if (logins.isEmpty() || isAppAboutToQuit() ||
        getApp()->getAccounts()->twitch.getCurrent()->isAnon())
    {
        return;
    }
    QPointer<SeventvPaints> guard(this);
    getHelix()->fetchUsers({}, std::move(logins),
        [guard](const std::vector<HelixUser> &users) {
            if (!guard || isAppAboutToQuit())
            {
                return;
            }
            for (const auto &user : users)
            {
                guard->noteTwitchChatter(user.login, user.id);
            }
        }, [] {});
}

void SeventvPaints::queueLookup(const QString &login, const QString &userID,
                                bool live)
{
    const auto key = login.toLower();
    if (key.isEmpty() || userID.isEmpty())
    {
        return;
    }

    auto account = getApp()->getAccounts()->twitch.getCurrent();
    const bool own =
        account && !account->isAnon() &&
        account->getUserName().compare(key, Qt::CaseInsensitive) == 0;
    const auto priority = own ? seventv::PaintLookupPriority::Own
                              : live ? seventv::PaintLookupPriority::Live
                                     : seventv::PaintLookupPriority::History;
    {
        std::shared_lock lock(this->mutex_);
        const auto after = seventv::PaintLookupQueue::refreshAfter(
            priority, this->twitchPaintMap_.contains(key));
        auto it = this->lookupTimes_.find(key);
        if (it != this->lookupTimes_.end() &&
            nowSeconds() - it->second < after)
        {
            return;
        }
    }

    std::unique_lock lock(this->lookupMutex_);
    if (!this->lookupQueue_.enqueue(key, userID, priority))
    {
        return;
    }
    lock.unlock();
    this->armLookup();
}

void SeventvPaints::armLookup()
{
    int delay;
    {
        std::unique_lock lock(this->lookupMutex_);
        if (this->lookupArmed_ || this->lookupQueue_.empty())
        {
            return;
        }
        this->lookupArmed_ = true;
        delay = this->lookupDelayMs_;
    }
    QTimer::singleShot(delay, this, [this] {
        this->lookUpChatters();
    });
}

void SeventvPaints::lookUpChatters()
{
    std::vector<seventv::PaintLookupQueue::Entry> batch;
    {
        std::unique_lock lock(this->lookupMutex_);
        batch = this->lookupQueue_.takeBatch();
    }

    {
        std::unique_lock lock(this->mutex_);
        this->paintLookupEvents_.begin(batch);
    }
    if (batch.empty())
    {
        std::unique_lock lock(this->lookupMutex_);
        this->lookupArmed_ = false;
        return;
    }

    QString query = QStringLiteral("query{");
    for (size_t i = 0; i < batch.size(); i++)
    {
        // Twitch user IDs are digits only
        auto id = batch[i].userID;
        id.remove(QRegularExpression(QStringLiteral("[^0-9]")));
        query += QStringLiteral("u%1:userByConnection(platform:TWITCH,id:\"%2\")")
                     .arg(i)
                     .arg(id) +
                 LOOKUP_FIELDS + ' ';
    }
    query += '}';

    NetworkRequest(QUrl(LOOKUP_URL), NetworkRequestType::Post)
        .attribute(noctis::DirectReadAttribute, true)
        .caller(this)
        .json(QJsonObject{{QStringLiteral("query"), query}})
        // 7TV's GQL doesn't answer POSTs over HTTP/2 from Qt
        .attribute(QNetworkRequest::Http2AllowedAttribute, false)
        .timeout(15000)
        .onSuccess([this, batch](const NetworkResult &result) {
            const auto root = result.parseJson();
            if (root.contains("errors"))
            {
                qCWarning(chatterinoSeventv)
                    << "7TV paint lookup refused:" << root["errors"];
            }
            {
                std::unique_lock lock(this->lookupMutex_);
                this->lookupDelayMs_ = root["data"].toObject().isEmpty()
                    ? std::min(this->lookupDelayMs_ * 2, 30000)
                    : LOOKUP_INTERVAL_MS;
            }
            this->applyLookup(batch, root["data"].toObject(), root.contains("errors"));
        })
        .onError([this](const NetworkResult &result) {
            qCWarning(chatterinoSeventv)
                << "7TV paint lookup failed:" << result.formatError();
            std::unique_lock lock(this->lookupMutex_);
            this->lookupDelayMs_ = result.status() == 429
                ? 30000 : std::min(this->lookupDelayMs_ * 2, 30000);
        })
        .finally([this, batch] {
            {
                std::unique_lock lock(this->mutex_);
                this->paintLookupEvents_.finish();
            }
            {
                std::unique_lock lock(this->lookupMutex_);
                this->lookupArmed_ = false;
                this->lookupQueue_.finish(batch);
            }
            this->armLookup();
        })
        .execute();
}

void SeventvPaints::applyLookup(
    const std::vector<seventv::PaintLookupQueue::Entry> &batch,
    const QJsonObject &data, bool partial)
{
    auto *badges = getApp()->getSeventvBadges();
    QSet<QString> changedUsers;
    for (size_t i = 0; i < batch.size(); i++)
    {
        const auto &[login, userID, priority] = batch[i];
        const auto value = data[QStringLiteral("u%1").arg(i)];
        const auto user = value.toObject();
        if (!partial && priority == seventv::PaintLookupPriority::Live &&
            (value.isNull() || !user.isEmpty()))
        {
            SeventvPersonalLookup::instance().noteCosmeticAccount(userID, login, !user.isEmpty());
        }
        if (user.isEmpty())
        {
            // Explicit absence is a successful negative lookup. Missing or
            // failed data can be retried, without clearing a remembered paint.
            if (value.isNull() && !partial)
            {
                std::unique_lock lock(this->mutex_);
                this->lookupTimes_[login] = nowSeconds();
            }
            continue;  // 7TV didn't answer for this one
        }
        const std::vector<seventv::eventapi::User> users{
            seventv::eventapi::TwitchUser(QJsonObject{
                {QStringLiteral("id"), userID},
                {QStringLiteral("username"), login},
            }),
        };

        const auto style = user["style"].toObject();
        if (style.isEmpty())
        {
            continue; // a partial or failed response cannot clear cosmetics
        }
        {
            std::unique_lock lock(this->mutex_);
            this->lookupTimes_[login] = nowSeconds();
        }
        if (style.contains("badge") && (!partial || style["badge"].isObject()))
        {
            const auto previousBadge = badges->getBadge(UserId{userID});
            this->applyBadge(userID, style["badge"].toObject());
            if (previousBadge != badges->getBadge(UserId{userID}))
            {
                changedUsers.insert(userID);
            }
        }

        if (!style.contains("paint"))
        {
            continue;
        }
        const auto paint = style["paint"].toObject();
        const auto paintID = paint["id"].toString();
        if (paintID.isEmpty())
        {
            // no paint (any more): drop a remembered one
            if (!partial && style["paint"].isNull())
            {
                if (auto old = this->getPaint(login, false))
                {
                    this->clearPaintFromUsers(old->id, users, true);
                }
            }
        }
        else
        {
            this->addPaint(paint);
            this->assignPaintToUsers(paintID, users, true);
        }
    }
    this->queueSave();
    if (!changedUsers.isEmpty())
    {
        notifyChatBadgesChangedForUsers(std::move(changedUsers));
    }
}

void SeventvPaints::applyBadge(const QString &userID, const QJsonObject &badge)
{
    auto *registry = getApp()->getSeventvBadges();
    const auto badgeID = badge["id"].toString();
    std::unique_lock lock(this->mutex_);
    if (badgeID.isEmpty())
    {
        // no badge (any more): drop one this lookup gave earlier
        auto it = this->twitchBadges_.find(userID);
        if (it != this->twitchBadges_.end())
        {
            registry->clearBadgeFromUser(it->second.first, UserId{userID});
            this->twitchBadges_.erase(it);
        }
        return;
    }
    registry->registerBadge(badge);
    registry->assignBadgeToUser(badgeID, UserId{userID});
    this->badgeJson_[badgeID] = badge;
    this->twitchBadges_[userID] = {badgeID, nowSeconds()};
}

std::shared_ptr<Paint> SeventvPaints::getPaint(const QString &userName,
                                               bool kick) const
{
    this->ensureLoaded();
    std::shared_lock lock(this->mutex_);

    if (kick)
    {
        const auto it = this->kickPaintMap_.find(userName);
        if (it != this->kickPaintMap_.end())
        {
            return it->second;
        }
    }
    else
    {
        const auto it = this->twitchPaintMap_.find(userName.toLower());
        if (it != this->twitchPaintMap_.end())
        {
            return it->second;
        }
    }
    return nullptr;
}

void SeventvPaints::addPaint(const QJsonObject &paintJson)
{
    this->ensureLoaded();
    const auto paintID = paintJson["id"].toString();

    std::unique_lock lock(this->mutex_);

    if (this->knownPaints_.contains(paintID))
    {
        return;
    }

    std::optional<std::shared_ptr<Paint>> paint = parsePaint(paintJson);
    if (!paint)
    {
        return;
    }

    DebugCount::increase(DebugObject::SeventvPaints);
    this->knownPaints_[paintID] = *paint;
    this->paintJson_[paintID] = paintJson;
}

void SeventvPaints::assignPaintToUsers(
    const QString &paintID, std::span<const seventv::eventapi::User> users,
    bool fromLookup)
{
    this->ensureLoaded();
    std::unique_lock lock(this->mutex_);

    const auto paintIt = this->knownPaints_.find(paintID);
    bool changed = false;
    int64_t nAdded = 0;
    const auto now = nowSeconds();
    auto addToMap = [&](auto &map, const QString &username) {
        if (paintIt == this->knownPaints_.end())
        {
            return;
        }
        auto it = map.find(username);
        if (it == map.end())
        {
            map.emplace(username, paintIt->second);
            changed = true;
            nAdded++;
        }
        else if (it->second != paintIt->second)
        {
            it->second = paintIt->second;
            changed = true;
        }
    };
    for (const auto &user : users)
    {
        std::visit(variant::Overloaded{
                       [&](const seventv::eventapi::TwitchUser &u) {
                           const auto login = u.userName.toLower();
                           if (!this->paintLookupEvents_.accept(login, fromLookup) || paintIt == this->knownPaints_.end())
                           {
                               return;
                           }
                           addToMap(this->twitchPaintMap_, login);
                           this->twitchConfirmed_[login] = now;
                       },
                       [&](const seventv::eventapi::KickUser &u) {
                           if (paintIt == this->knownPaints_.end())
                           {
                               return;
                           }
                           addToMap(this->kickPaintMap_, u.userName);
                           this->kickConfirmed_[u.userName] = now;
                       },
                   },
                   user);
    }

    if (nAdded > 0)
    {
        DebugCount::increase(DebugObject::SeventvPaintAssignments, nAdded);
    }

    lock.unlock();
    if (changed)
    {
        queuePaintRedraw(this);
    }
    this->queueSave();
}

void SeventvPaints::clearPaintFromUsers(
    const QString &paintID, std::span<const seventv::eventapi::User> users,
    bool fromLookup)
{
    this->ensureLoaded();
    std::unique_lock lock(this->mutex_);

    int64_t nRemoved = 0;
    auto removeFromMap = [&](auto &map, auto &confirmed,
                             const QString &username) {
        const auto it = map.find(username);
        if (it != map.end() && it->second->id == paintID)
        {
            map.erase(it);
            confirmed.erase(username);
            nRemoved++;
        }
    };
    for (const auto &user : users)
    {
        std::visit(variant::Overloaded{
                       [&](const seventv::eventapi::TwitchUser &u) {
                           const auto login = u.userName.toLower();
                           if (!this->paintLookupEvents_.accept(login, fromLookup))
                           {
                               return;
                           }
                           removeFromMap(this->twitchPaintMap_,
                                         this->twitchConfirmed_, login);
                       },
                       [&](const seventv::eventapi::KickUser &u) {
                           removeFromMap(this->kickPaintMap_,
                                         this->kickConfirmed_, u.userName);
                       },
                   },
                   user);
    }

    if (nRemoved > 0)
    {
        DebugCount::decrease(DebugObject::SeventvPaintAssignments, nRemoved);
        lock.unlock();
        queuePaintRedraw(this);
        this->queueSave();
    }
}


}  // namespace chatterino
