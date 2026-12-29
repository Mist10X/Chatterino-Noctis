#include "widgets/helper/PublicBanMarkers.hpp"

#include <utility>

#include "Application.hpp"
#include "common/network/PublicServerAccess.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "singletons/Paths.hpp"
#include "singletons/Settings.hpp"
#include "singletons/StreamerMode.hpp"
#include "singletons/WindowManager.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QWidget>

#include <algorithm>
#include <limits>

namespace chatterino {
namespace {

constexpr int MAX_ON_DEMAND = 8;
constexpr int MAX_REVIEWED = 4096;
constexpr qint64 POSITIVE_TTL = 20 * 60 * 1000;
constexpr qint64 NEGATIVE_TTL = 10 * 60 * 1000;
constexpr qint64 RETRY_TTL = 60000;
constexpr qint64 LIVE_DELAY = 4000;
constexpr qint64 REPLICA_RETRY = 12000;

QByteArray stateToken(const QString &uid, qint64 count, qint64 unresolved)
{
    const auto value = uid.toLatin1() + ':' + QByteArray::number(count) + ':' +
                       QByteArray::number(unresolved);
    return QCryptographicHash::hash(value, QCryptographicHash::Sha256).left(12).toHex();
}

bool twitchId(QStringView id)
{
    return !id.isEmpty() && id.size() <= 25 && id.front() != u'0' &&
           std::all_of(id.begin(), id.end(), [](QChar c) {
               return c >= u'0' && c <= u'9';
           });
}

}  // namespace

PublicBanMarkers::PublicBanMarkers(QObject *parent) : QObject(parent)
{
    this->clock_.start();
    this->relayout_.setSingleShot(true);
    this->relayout_.setInterval(120);
    connect(&this->relayout_, &QTimer::timeout, this, [] {
        getApp()->getWindows()->layoutChannelViews(nullptr);
    });
    this->dispatch_.setInterval(160);
    this->dispatch_.setSingleShot(true);
    connect(&this->dispatch_, &QTimer::timeout, this, &PublicBanMarkers::pump);
    connect(&this->timer_, &QTimer::timeout, this, &PublicBanMarkers::pump);
    this->timer_.start(1000);
}

QString PublicBanMarkers::reviewsPath() const
{
    return QDir(getApp()->getPaths().miscDirectory)
        .filePath("public-reviewed-bans-" + this->account_ + ".json");
}

bool PublicBanMarkers::updateSession()
{
    const auto account = getApp()->getAccounts()->twitch.getCurrent();
    const auto lease = noctis::publicServerCredential();
    const auto accountId = account && !account->isAnon() ? account->getUserId()
                                                        : QString{};
    const bool authorized = getSettings()->mist1xShareId && lease &&
                            twitchId(accountId) && lease->twitchId == accountId.toLatin1();
    const auto generation = authorized ? std::optional(lease->generation) : std::nullopt;
    const auto installation = authorized ? lease->id : QByteArray{};
    if (this->generation_ != generation || this->installation_ != installation ||
        this->account_ != accountId)
    {
        if (this->account_ != accountId)
        {
            this->account_ = accountId;
            this->reviewed_.clear();
            if (twitchId(accountId))
            {
                QFile file(this->reviewsPath());
                if (file.open(QIODevice::ReadOnly) && file.size() <= 256 * 1024)
                {
                    const auto ids = QJsonDocument::fromJson(file.readAll()).array();
                    for (const auto &id : ids)
                    {
                        if (this->reviewed_.size() == MAX_REVIEWED)
                            break;
                        if (twitchId(id.toString()))
                            this->reviewed_.append(id.toString());
                    }
                }
            }
        }
        this->generation_ = generation;
        this->installation_ = installation;
        ++this->scope_;
        this->viewports_.clear();
        this->onDemand_.clear();
        this->manualRetry_.clear();
        this->manualInFlight_.clear();
        this->batchInFlight_.clear();
        this->superseded_.clear();
        this->refresh_.clear();
        this->nextExpiry_ = 0;
        this->visibleQueue_.resetRetries();
        if (authorized || !this->results_.isEmpty())
        {
            this->results_.clear();
            this->queueRelayout();
        }
    }
    return authorized;
}

void PublicBanMarkers::observeChange(const QString &uid)
{
    if (!twitchId(uid) || !this->updateSession())
        return;
    // Keep an existing badge visible until the authoritative reply. Coalesce
    // IRC + EventSub and retain the original deadline during a burst.
    const auto now = this->clock_.elapsed();
    const auto *pending = this->refresh_.object(uid);
    if (pending && pending->retry && pending->due > now)
        return;
    this->refresh_.insert(uid, new Refresh{now + LIVE_DELAY, true});
    this->manualRetry_.remove(uid);
    this->visibleQueue_.resolved(uid);
    if (this->manualInFlight_ == uid || this->batchInFlight_.contains(uid))
        this->superseded_.insert(uid);
}

void PublicBanMarkers::receiveChanges(const QByteArray &tokens)
{
    if (tokens.isEmpty() || tokens.size() > 64 * 25 || !this->updateSession())
        return;
    const auto parts = tokens.split(',');
    if (parts.size() > 64)
        return;
    const QSet<QByteArray> changed(parts.begin(), parts.end());
    const auto now = this->clock_.elapsed();
    for (const auto &uid : this->results_.keys())
    {
        const auto *row = this->results_.object(uid);
        if (!row || !changed.contains(row->token))
            continue;
        // The relay already saw the change. Ignore any earlier in-flight
        // lookup and let only visible authors consume the regular ID budget.
        if (!this->refresh_.contains(uid) &&
            (this->manualInFlight_ == uid || this->batchInFlight_.contains(uid)))
            this->superseded_.insert(uid);
        this->refresh_.insert(uid, new Refresh{now, false});
    }
    if (!this->dispatch_.isActive())
        this->dispatch_.start();
}

std::optional<qint64> PublicBanMarkers::cachedCount(const QString &uid) const
{
    const auto *old = this->results_.object(uid);
    return old && old->expires > this->clock_.elapsed() ? std::optional(old->count) : std::nullopt;
}

qint64 PublicBanMarkers::markerCount(const QString &uid) const
{
    const auto *result = this->results_.object(uid);
    return result && result->expires > this->clock_.elapsed() &&
                   result->unresolvedChannelCount > 0 ? result->count : 0;
}

std::optional<qint64> PublicBanMarkers::requestCount(const QString &uid)
{
    if (!this->generation_ || !twitchId(uid))
        return {};
    const auto *old = this->results_.object(uid);
    if (old && old->expires > this->clock_.elapsed())
        return old->count;
    const auto *retryAt = this->manualRetry_.object(uid);
    if ((!retryAt || *retryAt <= this->clock_.elapsed()) &&
        uid != this->manualInFlight_ && !this->onDemand_.contains(uid) &&
        !this->batchInFlight_.contains(uid))
    {
        if (this->onDemand_.size() == MAX_ON_DEMAND)
            this->onDemand_.removeFirst();
        this->onDemand_.append(uid);
        if (!this->dispatch_.isActive())
            this->dispatch_.start();
    }
    return {};
}

void PublicBanMarkers::setVisibleAuthors(QWidget *view, QList<VisibleBanAuthor> authors)
{
    if (!this->generation_ || authors.isEmpty())
    {
        this->viewports_.remove(view);
        return;
    }
    const auto prior = this->viewports_.constFind(view);
    if (prior != this->viewports_.cend() && prior->view && prior->authors == authors)
        return;
    this->viewports_.insert(view, {view, std::move(authors)});
    if (!this->dispatch_.isActive())
        this->dispatch_.start();
}

bool PublicBanMarkers::reviewed(const QString &uid) const
{
    return this->reviewed_.contains(uid);
}

void PublicBanMarkers::markReviewed(const QString &uid)
{
    if (!this->updateSession() || !twitchId(uid) || this->reviewed(uid))
        return;
    if (this->reviewed_.size() >= MAX_REVIEWED)
        this->reviewed_.removeFirst();
    this->reviewed_.append(uid);
    this->queueRelayout();

    QSaveFile file(this->reviewsPath());
    if (file.open(QIODevice::WriteOnly))
    {
        file.write(QJsonDocument(QJsonArray::fromStringList(this->reviewed_))
                       .toJson(QJsonDocument::Compact));
        file.commit();
    }
}

void PublicBanMarkers::pump()
{
    if (!this->updateSession())
        return;
    this->expireMarkers();
    this->pumpOnDemand();
    this->pumpVisible();
}

void PublicBanMarkers::pumpOnDemand()
{
    if (!this->manualInFlight_.isEmpty() || this->onDemand_.isEmpty())
        return;
    const auto uid = this->onDemand_.takeLast();
    if (this->batchInFlight_.contains(uid))
        return;
    this->manualInFlight_ = uid;
    const auto scope = this->scope_;
    noctis::requestPublicBanSummary(uid, this, [this, uid, scope](auto summary) {
        if (!this->updateSession() || this->scope_ != scope)
            return;
        this->manualInFlight_.clear();
        if (this->superseded_.remove(uid))
            return;
        if (summary && summary->userId == uid)
        {
            this->saveCount(uid, summary->banCount, summary->unresolvedChannelCount);
        }
        else
        {
            this->manualRetry_.insert(uid, new qint64(this->clock_.elapsed() + RETRY_TTL));
        }
    });
}

void PublicBanMarkers::pumpVisible()
{
    const auto now = this->clock_.elapsed();
    if (!this->batchInFlight_.isEmpty() ||
        getApp()->getStreamerMode()->shouldHideModActions())
        return;

    QList<VisibleBanAuthor> visible;
    for (auto it = this->viewports_.begin(); it != this->viewports_.end();)
    {
        if (!it->view || !it->view->isVisible())
        {
            it = this->viewports_.erase(it);
            continue;
        }
        // On equal timestamps, prefer the row closer to the live edge.
        for (auto author = it->authors.crbegin(); author != it->authors.crend(); ++author)
        {
            const auto &uid = author->id;
            if (uid == this->manualInFlight_ || this->onDemand_.contains(uid) || !twitchId(uid))
                continue;
            const auto *old = this->results_.object(uid);
            const auto *pending = this->refresh_.object(uid);
            if (pending && pending->due <= now)
                visible.append({uid, std::numeric_limits<qint64>::max()});
            else if (!old || old->expires <= now)
                visible.append(*author);
        }
        ++it;
    }
    this->batchInFlight_ = this->visibleQueue_.take(std::move(visible), now, noctis::PUBLIC_BAN_COUNTS_LIMIT);
    if (this->batchInFlight_.isEmpty())
        return;

    const auto scope = this->scope_;
    noctis::requestPublicBanCounts(this->batchInFlight_, this, [this, scope](auto result) {
        if (!this->updateSession() || this->scope_ != scope)
            return;
        const auto batch = std::exchange(this->batchInFlight_, QStringList{});
        if (result)
        {
            for (auto it = result->counts.cbegin(); it != result->counts.cend(); ++it)
            {
                if (!this->superseded_.contains(it.key()))
                    this->saveCount(it.key(), it.value(),
                                    result->unresolvedChannelCounts.value(it.key()));
            }
        }
        const auto finished = this->clock_.elapsed();
        for (const auto &uid : batch)
        {
            if (!this->superseded_.remove(uid) &&
                (!result || !result->counts.contains(uid)))
                this->visibleQueue_.defer(uid, finished);
        }
        if (!this->dispatch_.isActive())
            this->dispatch_.start();
    });
}

void PublicBanMarkers::reconcileHistory(const QString &uid, std::optional<qint64> total,
                                        bool complete, bool unresolved)
{
    const auto *old = this->results_.object(uid);
    const bool resolved = (complete && !unresolved) || total == 0;
    const bool conflict = old && ((total && old->count != *total) ||
                                  (unresolved && old->unresolvedChannelCount == 0));
    if (!resolved && !conflict)
        return;

    // A dossier can disprove a marker. Only the marker endpoint can enable it.
    if (this->manualInFlight_ == uid || this->batchInFlight_.contains(uid))
        this->superseded_.insert(uid);
    if (resolved && total)
    {
        this->onDemand_.removeAll(uid);
        this->saveCount(uid, *total, 0);
    }
    else if (this->results_.remove(uid))
        this->queueRelayout();
}

void PublicBanMarkers::expireMarkers()
{
    const auto now = this->clock_.elapsed();
    if (!this->nextExpiry_ || now < this->nextExpiry_)
        return;
    this->nextExpiry_ = 0;
    // Scan only when a positive entry expires, even if requests are in backoff.
    for (const auto &uid : this->results_.keys())
    {
        const auto *row = this->results_.object(uid);
        if (!row || !row->unresolvedChannelCount)
            continue;
        if (row->expires <= now)
        {
            this->results_.remove(uid);
            this->queueRelayout();
        }
        else if (!this->nextExpiry_ || row->expires < this->nextExpiry_)
            this->nextExpiry_ = row->expires;
    }
}

void PublicBanMarkers::saveCount(const QString &uid, qint64 count,
                                qint64 unresolvedChannelCount)
{
    this->visibleQueue_.resolved(uid);
    const auto now = this->clock_.elapsed();
    if (auto *pending = this->refresh_.object(uid); pending && pending->due <= now)
    {
        // An early read can still precede the archive's ten-second cycle.
        const auto *old = this->results_.object(uid);
        if (pending->retry && (!old || (old->count == count &&
                                        old->unresolvedChannelCount == unresolvedChannelCount)))
            *pending = {now + REPLICA_RETRY, false};
        else
            this->refresh_.remove(uid);
    }
    const auto visibleCount = unresolvedChannelCount > 0 ? count : 0;
    if (this->markerCount(uid) != visibleCount)
        this->queueRelayout();
    const auto expires = this->clock_.elapsed() + (count ? POSITIVE_TTL : NEGATIVE_TTL);
    if (visibleCount && (!this->nextExpiry_ || expires < this->nextExpiry_))
        this->nextExpiry_ = expires;
    this->results_.insert(uid, new Result{count, unresolvedChannelCount, expires,
                                         stateToken(uid, count, unresolvedChannelCount)});
}

void PublicBanMarkers::queueRelayout()
{
    if (!this->relayout_.isActive())
        this->relayout_.start();
}

PublicBanMarkers &publicBanMarkers()
{
    static auto *markers = new PublicBanMarkers(QCoreApplication::instance());
    return *markers;
}

}  // namespace chatterino
