#include "providers/seventv/SeventvPersonalLookup.hpp"

#include "Application.hpp"
#include "common/network/NetworkResult.hpp"
#include "common/QLogging.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "providers/seventv/SeventvCacheWriter.hpp"
#include "providers/seventv/eventapi/Dispatch.hpp"
#include "providers/seventv/SeventvAPI.hpp"
#include "providers/seventv/SeventvEmotes.hpp"
#include "providers/seventv/SeventvEventAPI.hpp"
#include "providers/seventv/SeventvPersonalEmotes.hpp"
#include "singletons/Paths.hpp"
#include "singletons/Settings.hpp"
#include "util/PostToThread.hpp"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>

#include <algorithm>
#include <array>

namespace chatterino {

namespace {

/// a remembered set is trusted this long, then asked again
constexpr qint64 SET_DAYS = 7;
/// "no personal set" is trusted this long
constexpr qint64 NONE_HOURS = 24;
/// one lookup this often; a busy chat makes the queue wait, not 7TV
constexpr int PACE_MS = 350;
/// chatters waiting longer than this are dropped (asked when they speak again)
constexpr size_t QUEUE_LIMIT = 300;
constexpr qsizetype MAX_IN_FLIGHT = 4;
constexpr qint64 REFRESH_MS = 60000;
constexpr qint64 NEGATIVE_REFRESH_MS = 5 * REFRESH_MS;
constexpr qint64 SUPERSEDED_RETRY_MS = 5000;

qint64 nowMs()
{
    return QDateTime::currentMSecsSinceEpoch();
}

bool fresh(const QString &emoteSetID, qint64 at)
{
    const auto age = nowMs() - at;
    return emoteSetID.isEmpty() ? age < NONE_HOURS * 3600 * 1000
                                : age < SET_DAYS * 24 * 3600 * 1000;
}

}  // namespace

SeventvPersonalLookup &SeventvPersonalLookup::instance()
{
    static auto *lookup = new SeventvPersonalLookup;
    return *lookup;
}

SeventvPersonalLookup::SeventvPersonalLookup()
    : pace_(new QTimer(this))
    , saveTimer_(new QTimer(this))
{
    this->pace_->setInterval(PACE_MS);
    QObject::connect(this->pace_, &QTimer::timeout, this, [this] {
        this->lookUpNext();
    });
    this->saveTimer_->setSingleShot(true);
    this->saveTimer_->setInterval(30 * 1000);
    QObject::connect(this->saveTimer_, &QTimer::timeout, this, [this] {
        this->save();
    });
    QObject::connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {
        ++this->generation_;
        this->pace_->stop();
        if (this->saveTimer_->isActive())
        {
            this->save();
        }
        seventv::CacheWriter::instance().drain();
    });
}

void SeventvPersonalLookup::setStorePath(const QString &path)
{
    this->pace_->stop();
    this->saveTimer_->stop();
    seventv::CacheWriter::instance().drain();
    this->path_ = path;
    this->loaded_ = false;
    this->known_.clear();
    ++this->generation_;
    this->pending_.clear();
    this->inFlight_.clear();
    this->cosmeticAbsent_.clear();
    this->nextRefresh_.clear();
    this->currentOwnID_.clear();
    this->backoffUntil_=0;
    this->queue_.clear();
    this->load();
}

QString SeventvPersonalLookup::rememberedSet(const QString &userID) const
{
    return this->known_.value(userID).emoteSetID;
}

int SeventvPersonalLookup::queued() const
{
    return int(this->queue_.size());
}

qint64 SeventvPersonalLookup::clockMs() const
{
#ifdef CHATTERINO_WITH_TESTS
    if (this->fixtureClock_) return this->fixtureClock_();
#endif
    return nowMs();
}

#ifdef CHATTERINO_WITH_TESTS
void SeventvPersonalLookup::setRefreshFixtureForTest(FixtureFetch user,FixtureFetch set,std::function<qint64()> clock)
{
    if (!getApp()->isTest()) return;
    this->fixtureUser_=std::move(user);this->fixtureSet_=std::move(set);this->fixtureClock_=std::move(clock);
}
#endif

void SeventvPersonalLookup::load()
{
    if (this->loaded_)
    {
        return;
    }
    this->loaded_ = true;
    if (this->path_.isEmpty())
    {
        auto *app = tryGetApp();
        if (!app)
        {
            return;
        }
        this->path_ = QDir(app->getPaths().cacheDirectory())
                          .filePath(QStringLiteral("seventv-personal.json"));
    }
    QFile file(this->path_);
    if (!file.open(QIODevice::ReadOnly))
    {
        return;
    }
    const auto users = QJsonDocument::fromJson(file.readAll()).object();
    for (auto it = users.begin(); it != users.end(); ++it)
    {
        const auto entry = it.value().toObject();
        Known known{entry["set"].toString(),
                    qint64(entry["at"].toDouble())};
        if (fresh(known.emoteSetID, known.at))
        {
            this->known_.insert(it.key(), known);
        }
    }
}

void SeventvPersonalLookup::scheduleSave()
{
    if (!this->saveTimer_->isActive())
    {
        this->saveTimer_->start();
    }
}

void SeventvPersonalLookup::save()
{
    if (this->path_.isEmpty())
    {
        return;
    }
    // QHash is implicitly shared. The next update detaches from this snapshot.
    seventv::CacheWriter::instance().save(this->path_, [snapshot = this->known_] {
        // QJsonObject keeps keys sorted. Appending in that order avoids shifting
        // the existing entries on every insertion from the hash table.
        auto userIDs = snapshot.keys();
        std::sort(userIDs.begin(), userIDs.end());
        QJsonObject users;
        for (const auto &userID : userIDs)
        {
            const auto &known = *snapshot.constFind(userID);
            if (fresh(known.emoteSetID, known.at))
            {
                users.insert(userID, QJsonObject{{"set", known.emoteSetID},
                                                {"at", double(known.at)}});
            }
        }
        return users;
    });
}

void SeventvPersonalLookup::store(const QString &userID,
                                  const QString &emoteSetID)
{
    this->load();
    this->cosmeticAbsent_.remove(userID);
    this->known_.insert(userID, Known{emoteSetID, nowMs()});
    this->scheduleSave();
}

void SeventvPersonalLookup::remember(const QString &userID,
                                     const QString &emoteSetID)
{
    postToThread(
        [this, userID, emoteSetID] {
            if (isAppAboutToQuit()) return;
            this->load();
            const auto known=this->known_.value(userID);
            if (known.emoteSetID!=emoteSetID || nowMs()-known.at>3600000)
                this->store(userID, emoteSetID);
            // Duplicate entitlement announcements must not postpone REST
            // reconciliation indefinitely. The selected account is special.
            if (!this->nextRefresh_.contains(userID))
            {
                auto *app=tryGetApp();
                auto *accounts=app ? app->getAccounts() : nullptr;
                auto account=accounts ? accounts->twitch.getCurrent() : nullptr;
                const auto *personal=app ? app->getSeventvPersonalEmotes() : nullptr;
                const auto set=personal ? personal->getEmoteSetByID(emoteSetID) : std::nullopt;
                if ((!account || account->getUserId()!=userID) && set && !(*set)->empty())
                    this->nextRefresh_.insert(userID,this->clockMs()+REFRESH_MS);
            }
        },
        this);
}

void SeventvPersonalLookup::finish(const QString &userID,qint64 delayMs)
{
    this->pending_.remove(userID);
    this->inFlight_.remove(userID);
    this->nextRefresh_.insert(userID, this->clockMs()+delayMs);
}

void SeventvPersonalLookup::noteChatter(const QString &userID,
                                        const QString &login)
{
    if (userID.isEmpty() || isAppAboutToQuit() ||
        !getSettings()->enableSevenTVPersonalEmotes)
    {
        return;
    }
    auto *app = tryGetApp();
    if (!app) return;
    auto *accounts=app->getAccounts();
    const auto account=accounts ? accounts->twitch.getCurrent() : nullptr;
    if (account && !account->isAnon() && account->getUserId()==userID)
    {
        this->refreshOwn();
        return;
    }
    this->load();
    const auto now=this->clockMs();
    if (this->pending_.contains(userID) || this->nextRefresh_.value(userID)>now) return;
    // A known negative cache entry only delays other chatters, never your own.
    if (!this->nextRefresh_.contains(userID))
        if (const auto known=this->known_.constFind(userID);known!=this->known_.cend() &&
            known->emoteSetID.isEmpty() && now-known->at<NEGATIVE_REFRESH_MS)
        {this->nextRefresh_.insert(userID,known->at+NEGATIVE_REFRESH_MS);return;}

    this->pending_.insert(userID);
    this->queue_.emplace_back(userID, login);
    while (this->queue_.size() > QUEUE_LIMIT)
    {
        this->pending_.remove(this->queue_.front().first);
        this->queue_.pop_front();
    }
    if (!this->pace_->isActive())
    {
        this->lookUpNext();
        this->pace_->start();
    }
}

void SeventvPersonalLookup::noteCosmeticAccount(const QString &userID, const QString &login, bool present)
{
    if (userID.isEmpty() || isAppAboutToQuit() || !getSettings()->enableSevenTVPersonalEmotes)
        return;
    auto *app = tryGetApp();
    auto *accounts = app ? app->getAccounts() : nullptr;
    const auto account = accounts ? accounts->twitch.getCurrent() : nullptr;
    if (!app || (account && !account->isAnon() && account->getUserId() == userID))
        return;  // never suppress the selected account's minute refresh
    this->load();
    if (this->inFlight_.contains(userID) || !this->known_.value(userID).emoteSetID.isEmpty())
        return;  // REST or a known personal entitlement is authoritative
    if (present)
    {
        if (this->cosmeticAbsent_.remove(userID))
        {
            this->known_.remove(userID);
            this->nextRefresh_.remove(userID);
            this->noteChatter(userID, login);
        }
        return;
    }
    // A clean null from userByConnection confirms that this live chatter has
    // no linked 7TV account. Cancel only a not-yet-started discovery lookup.
    if (this->cosmeticAbsent_.contains(userID) && this->nextRefresh_.value(userID) > this->clockMs())
        return;
    this->store(userID, {});
    this->cosmeticAbsent_.insert(userID);
    std::erase_if(this->queue_, [&userID](const auto &entry) { return entry.first == userID; });
    this->finish(userID, NEGATIVE_REFRESH_MS);
}

void SeventvPersonalLookup::refreshOwn()
{
    if (isAppAboutToQuit() || !getSettings()->enableSevenTVPersonalEmotes) return;
    auto *app=tryGetApp();
    if (!app) return;
    auto *accounts=app->getAccounts();
    const auto account=accounts ? accounts->twitch.getCurrent() : nullptr;
    if (!account || account->isAnon()) {this->currentOwnID_.clear();return;}
    const auto id=account->getUserId();
    this->load();
    if (this->currentOwnID_!=id)
    {
        this->currentOwnID_=id;
        this->nextRefresh_.remove(id);
    }
    if (id.isEmpty() || this->inFlight_.contains(id) || this->nextRefresh_.value(id)>this->clockMs() ||
        this->backoffUntil_>this->clockMs()) return;
    // Promote your own lookup out of the busy-chat queue.
    std::erase_if(this->queue_,[&id](const auto &entry){return entry.first==id;});
    this->pending_.insert(id);
    this->refreshUser(id,account->getUserName(),true);
}

void SeventvPersonalLookup::lookUpNext()
{
    if (this->queue_.empty())
    {
        this->pace_->stop();
        return;
    }
    if (this->inFlight_.size()>=MAX_IN_FLIGHT || this->backoffUntil_>this->clockMs()) return;
    const auto [userID, login] = this->queue_.front();
    this->queue_.pop_front();
    this->refreshUser(userID,login,false);
}

void SeventvPersonalLookup::refreshUser(const QString &userID,const QString &login,bool own)
{
    auto *app = tryGetApp();
    auto *api = app ? app->getSeventvAPI() : nullptr;
    bool fixture=false;
#ifdef CHATTERINO_WITH_TESTS
    fixture=app && app->isTest() && this->fixtureUser_ && this->fixtureSet_;
#endif
    if ((!api && !fixture) || isAppAboutToQuit() || !getSettings()->enableSevenTVPersonalEmotes)
    {
        this->finish(userID,REFRESH_MS);
        return;
    }
    this->inFlight_.insert(userID);
    const auto started=this->clockMs();
    const auto generation=this->generation_;
    auto *personal=app->getSeventvPersonalEmotes();
    const auto revision=personal->beginTwitchSnapshot(userID);
    const auto valid=[this,generation]{return this->generation_==generation && !isAppAboutToQuit() && tryGetApp();};
    const auto fail=[this,userID,valid](int status=0){
        if(!valid())return;
        if(status==429)this->backoffUntil_=std::max(this->backoffUntil_,this->clockMs()+REFRESH_MS);
        this->finish(userID,REFRESH_MS);
    };
    const auto complete=[this,userID,login,revision,own,valid,started,fixture](const QString &setID,uint64_t setRevision,EmoteMap map) {
        if(!valid())return;
        auto *app=tryGetApp();
        auto result=app->getSeventvPersonalEmotes()->applyTwitchSnapshot(userID,revision,setID,setRevision,std::move(map));
        if (!result.applied) {this->finish(userID,SUPERSEDED_RETRY_MS);return;}
        this->store(userID,setID);
        const auto period=!own && this->currentOwnID_!=userID && setID.isEmpty()?NEGATIVE_REFRESH_MS:REFRESH_MS;
        this->finish(userID,std::max<qint64>(1000,period-(this->clockMs()-started)));
        if (!result.changed || !result.emotes || result.emotes->empty() || fixture) return;
        if (auto *events=app->getSeventvEventAPI())
        {
            const std::array<seventv::eventapi::User,1> users{
                seventv::eventapi::TwitchUser(QJsonObject{{"id",userID},{"username",login.toLower()}})};
            events->signals_.personalEmoteSetAdded.invoke({.connections=users,.emoteSet=result.emotes});
        }
    };
    auto userSuccess=[this,valid,fail,complete,fixture](const QJsonObject &json) {
            if (!valid()) return;
            QString emoteSetID;
            const auto user = json["user"].toObject();
            if (user["id"].toString().isEmpty() || !user["emote_sets"].isArray()) {fail();return;}
            for (const auto &setJson : user["emote_sets"].toArray())
            {
                const auto set = setJson.toObject();
                if (SeventvEmoteSetFlags(
                        SeventvEmoteSetFlag(set["flags"].toInt()))
                        .has(SeventvEmoteSetFlag::Personal))
                {
                    emoteSetID = set["id"].toString();
                    break;
                }
            }
            if (emoteSetID.isEmpty()) {complete({},0,{});return;}
            auto *app=tryGetApp();
            const auto setRevision=app->getSeventvPersonalEmotes()->beginSetSnapshot(emoteSetID);
            auto setSuccess=[valid,fail,complete,emoteSetID,setRevision](const QJsonObject &set) {
                    if(!valid())return;
                    if (!set["emotes"].isArray() || set["id"].toString()!=emoteSetID ||
                        !SeventvEmoteSetFlags(SeventvEmoteSetFlag(set["flags"].toInt())).has(SeventvEmoteSetFlag::Personal))
                    {fail();return;}
                    complete(emoteSetID,setRevision,seventv::detail::parseEmotes(set["emotes"].toArray(),SeventvEmoteSetKind::Personal));
                };
#ifdef CHATTERINO_WITH_TESTS
            if (fixture) {this->fixtureSet_(emoteSetID,std::move(setSuccess),fail);return;}
#endif
            app->getSeventvAPI()->getEmoteSet(emoteSetID,
                [setSuccess](const QJsonObject &set,const QByteArray &){setSuccess(set);},[fail](const NetworkResult &r){fail(r.status().value_or(0));});
        };
    auto userError=[valid,fail,complete](int status) {
            if (!valid())return;
            // 404: not a 7TV user at all
            if (status==404)
            {
                complete({},0,{});
            }
            else
            {
                fail(status);
            }
        };
#ifdef CHATTERINO_WITH_TESTS
    if (fixture) {this->fixtureUser_(userID,std::move(userSuccess),std::move(userError));return;}
#endif
    api->getUserByTwitchID(userID,
        [userSuccess](const QJsonObject &json,const QByteArray &){userSuccess(json);},
        [userError](const NetworkResult &result){userError(result.status().value_or(0));},
        !own && this->currentOwnID_ != userID);
}

}  // namespace chatterino
