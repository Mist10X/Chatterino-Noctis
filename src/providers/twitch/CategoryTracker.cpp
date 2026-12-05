// SPDX-License-Identifier: MIT

#include "providers/twitch/CategoryTracker.hpp"

#include "controllers/accounts/AccountController.hpp"
#include "providers/twitch/ModeratorReplyFeatures.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "util/PostToThread.hpp"

#include <QThreadPool>

#include <utility>
#include <vector>

namespace chatterino::categorytracker {
namespace {

struct Observation {
    QString stream;
    QString category;
    QString name;
    qint64 started;
    qint64 at;
};

struct CategoryJob {
    bool running = false;
    qint64 requestedAt = 0;
    std::vector<Observation> pending;
};

QThreadPool &pool()
{
    static QThreadPool ioPool;
    static const auto configured = [] {
        ioPool.setMaxThreadCount(1);
        ioPool.setObjectName(QStringLiteral("Twitch category disk IO"));
        return true;
    }();
    (void)configured;
    return ioPool;
}

QHash<QString, CategoryJob> &jobs()
{
    static QHash<QString, CategoryJob> categoryJobs;
    return categoryJobs;
}

QDir stateDirectory()
{
    return QDir(getApp()->getPaths().settingsDirectory + "/category-tracker");
}

CategoryJob &categoryJob(const QDir &dir, const QString &uid)
{
    return jobs()[dir.filePath(uid)];
}

bool freshWorker(const State &state, const Observation &observation)
{
    return state.stream == observation.stream && state.workerSeen > 0 &&
           observation.at >= state.workerSeen &&
           observation.at - state.workerSeen <= 45;
}

void observeInMemory(State &state, const Observation &observation)
{
    if (observation.at >= state.seen && !freshWorker(state, observation))
    {
        state.observe(observation.stream, observation.category, observation.name,
                      observation.started, observation.at);
    }
}

bool sameCategory(const Observation &left, const Observation &right)
{
    return left.stream == right.stream && left.category == right.category;
}

void queueObservation(CategoryJob &job, Observation observation)
{
    auto &pending = job.pending;
    // Keep the first observation of each visit and the end of continuous
    // slices. Repeated polls must not hide a change or an unobserved gap.
    if (pending.size() >= 2 && sameCategory(pending.back(), observation) &&
        sameCategory(pending[pending.size() - 2], observation) &&
        observation.at - pending[pending.size() - 2].at <= 90)
    {
        pending.back() = std::move(observation);
        return;
    }
    // Over an extended disk outage prefer recent observations to an
    // unbounded queue. Already displayed totals remain in the GUI state.
    constexpr size_t MAX_PENDING = 128;
    if (pending.size() == MAX_PENDING)
    {
        pending.erase(pending.begin());
    }
    pending.push_back(std::move(observation));
}

QString legacyPath(const QString &uid)
{
    auto *accounts = getApp()->getAccounts();
    if (!accounts)
        return {};
    const auto account = accounts->twitch.getCurrent();
    if (!account || account->isAnon() || !moderator::validUserId(account->getUserId()))
        return {};
    return moderator::categoryDirectory(getApp()->getPaths().settingsDirectory,
                                         account->getUserId()).filePath(uid + ".json");
}

State legacyObservation(const QString &path)
{
    if (path.isEmpty())
        return {};
    const auto saved = moderator::readCategory(path);
    return saved.seen <= QDateTime::currentSecsSinceEpoch()
               ? moderator::asRoomObservation(saved)
               : State{};
}

void startCategoryJob(const QDir &dir, const QString &uid, CategoryJob &job)
{
    job.running = true;
    job.requestedAt = QDateTime::currentSecsSinceEpoch();
    auto pending = std::exchange(job.pending, {});
    const auto savedLegacy = legacyPath(uid);
    pool().start([dir, uid, savedLegacy, pending = std::move(pending)] {
        const auto legacy = legacyObservation(savedLegacy);
        State saved;
        if (pending.empty())
        {
            saved = State::decode(readObject(dir.filePath(uid + ".json")));
            if (saved.stream.isEmpty() || saved.uncertain)
                saved = recoverLegacyHistory(std::move(saved), legacy);
        }
        for (const auto &observation : pending)
        {
            saved = updateFile(dir, uid, observation.stream, observation.category,
                               observation.name, observation.started, observation.at,
                               false, legacy);
        }
        if (isAppAboutToQuit())
        {
            return;
        }
        postToThread([dir, uid, saved = std::move(saved)]() mutable {
            if (isAppAboutToQuit() || !tryGetApp() || dir != stateDirectory())
            {
                return;
            }
            auto &job = categoryJob(dir, uid);
            job.running = false;
            auto &cached = states()[uid];
            for (const auto &observation : job.pending)
            {
                observeInMemory(saved, observation);
            }
            const bool newerWorker = saved.stream == cached.stream &&
                                     saved.workerSeen > 0 &&
                                     saved.workerSeen >= cached.workerSeen &&
                                     cached.seen - saved.workerSeen <= 45;
            if (saved.seen >= cached.seen || newerWorker)
            {
                cached = std::move(saved);
            }
            if (!job.pending.empty())
            {
                startCategoryJob(dir, uid, job);
            }
        });
    });
}

}  // namespace

State latest(const QString &uid)
{
    if (validUid(uid) && !getApp()->isTest())
    {
        const auto dir = stateDirectory();
        auto &job = categoryJob(dir, uid);
        if (!job.running && QDateTime::currentSecsSinceEpoch() - job.requestedAt >= 10)
        {
            startCategoryJob(dir, uid, job);
        }
    }
    return states().value(uid);
}

void observe(const QString &uid, const QString &stream, const QString &id,
             const QString &title, QDateTime streamStart)
{
    if (!validUid(uid) || stream.isEmpty() || id.isEmpty() || !streamStart.isValid())
    {
        return;
    }
    Observation observation{stream, id, title, streamStart.toSecsSinceEpoch(),
                            QDateTime::currentSecsSinceEpoch()};
    observeInMemory(states()[uid], observation);
    if (getApp()->isTest())
    {
        return;
    }
    const auto dir = stateDirectory();
    auto &job = categoryJob(dir, uid);
    queueObservation(job, std::move(observation));
    if (!job.running)
    {
        startCategoryJob(dir, uid, job);
    }
}

}  // namespace chatterino::categorytracker
