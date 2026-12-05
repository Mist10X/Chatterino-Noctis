// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "controllers/channelpoints/ChannelPointsChartStore.hpp"

#include "Application.hpp"
#include "common/Literals.hpp"
#include "common/QLogging.hpp"
#include "providers/moltorino/MoltorinoAuth.hpp"
#include "singletons/Paths.hpp"
#include "util/CombinePath.hpp"
#include "util/PostToThread.hpp"

#include <QDateTime>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <QSaveFile>
#include <QThreadPool>

#include <algorithm>
#include <optional>
#include <utility>

namespace {

using namespace chatterino;
using namespace literals;

const auto CHART_FILE_NAME = u"channel-points-chart.json"_s;
const auto ACCOUNT_DATA_KEY = u"accountSamples"_s;
const auto UNKNOWN_DATA_KEY = u"unattributedSamples"_s;

constexpr qint64 SAME_BALANCE_INTERVAL_MS = 15 * 60 * 1000;
constexpr qint64 MAX_OBSERVATION_GAP_MS = 30 * 60 * 1000;

struct ChartDataCache {
    QMutex writer;
    QMutex mutex;
    QJsonObject data;
    QString path;
    // Last confirmed observation for each independent balance owner on each
    // channel. Another account's events neither bridge nor interrupt it.
    QHash<QString, QHash<QString, QDateTime>> observations;
    bool loaded = false;
};

ChartDataCache &chartCache()
{
    static ChartDataCache cache;
    return cache;
}

QString chartFilePath()
{
    return combinePath(getApp()->getPaths().miscDirectory, CHART_FILE_NAME);
}

std::optional<QJsonObject> readChartData(const QString &path)
{
    QFile file(path);
    if (!file.exists())
    {
        return QJsonObject{};
    }
    if (!file.open(QIODevice::ReadOnly))
    {
        return std::nullopt;
    }

    const auto document = QJsonDocument::fromJson(file.readAll());
    if (document.isObject())
    {
        return document.object();
    }
    // Do not overwrite an existing unreadable/corrupt history with a new
    // empty store. Keeping the file makes recovery possible.
    return std::nullopt;
}

// Writers serialize their read/modify/commit cycle. Readers take a copy of
// the last committed snapshot without waiting for disk or serialization.
bool ensureChartDataLoaded(ChartDataCache &cache, const QString &path)
{
    {
        const QMutexLocker lock(&cache.mutex);
        if (cache.loaded && cache.path == path)
        {
            return true;
        }
    }

    auto data = readChartData(path);
    if (!data)
    {
        return false;
    }
    const QMutexLocker lock(&cache.mutex);
    cache.path = path;
    cache.data = std::move(*data);
    cache.observations.clear();
    cache.loaded = true;
    return true;
}

QJsonObject chartDataSnapshot()
{
    const auto path = chartFilePath();
    auto &cache = chartCache();
    {
        const QMutexLocker lock(&cache.mutex);
        if (cache.loaded && cache.path == path)
        {
            return cache.data;
        }
    }
    return readChartData(path).value_or(QJsonObject{});
}

QJsonArray storedSamples(const QJsonObject &data, const QString &channelId,
                         const QString &accountId)
{
    if (accountId.isEmpty())
    {
        return data.value(UNKNOWN_DATA_KEY).toObject().value(channelId).toArray();
    }
    return data.value(ACCOUNT_DATA_KEY).toObject().value(accountId).toObject()
        .value(channelId).toArray();
}

void setStoredSamples(QJsonObject &data, const QString &channelId,
                      const QString &accountId, const QJsonArray &samples)
{
    if (accountId.isEmpty())
    {
        auto unknown = data.value(UNKNOWN_DATA_KEY).toObject();
        unknown.insert(channelId, samples);
        data.insert(UNKNOWN_DATA_KEY, unknown);
        return;
    }
    auto accounts = data.value(ACCOUNT_DATA_KEY).toObject();
    auto channels = accounts.value(accountId).toObject();
    channels.insert(channelId, samples);
    accounts.insert(accountId, channels);
    data.insert(ACCOUNT_DATA_KEY, accounts);
}

QVector<ChannelPointsChartSample> parseSamples(const QJsonArray &samples)
{
    QVector<ChannelPointsChartSample> result;
    result.reserve(samples.size());

    for (const auto &value : samples)
    {
        if (!value.isObject())
        {
            continue;
        }

        const auto object = value.toObject();
        const auto time = QDateTime::fromString(object.value("t"_L1).toString(),
                                                Qt::ISODateWithMs);
        if (!time.isValid())
        {
            continue;
        }

        const auto balance = object.value("balance"_L1).toInteger(-1);
        if (balance < 0)
        {
            continue;
        }

        result.append({time.toUTC(), balance,
                       object.value("startsSegment"_L1).toBool()});
    }

    std::stable_sort(result.begin(), result.end(),
              [](const auto &left, const auto &right) {
                  return left.time < right.time;
              });

    return result;
}

bool recordSampleAtPath(const QString &path, const QString &channelId,
                        const QString &accountId, qint64 balance,
                        QDateTime observedAt)
{
    if (channelId.isEmpty() || balance < 0 || !observedAt.isValid())
    {
        return false;
    }

    auto &cache = chartCache();
    const QMutexLocker writer(&cache.writer);

    if (!ensureChartDataLoaded(cache, path))
    {
        qCWarning(chatterinoTwitch)
            << "[Points] Existing chart history could not be read; preserving it";
        return false;
    }

    observedAt = observedAt.toUTC();
    const auto previousObservation =
        cache.observations.value(channelId).value(accountId);
    const auto elapsed = previousObservation.msecsTo(observedAt);
    const bool startsSegment = !previousObservation.isValid() ||
                               elapsed < 0 || elapsed > MAX_OBSERVATION_GAP_MS;

    auto samples = storedSamples(cache.data, channelId, accountId);
    if (!startsSegment && !samples.isEmpty())
    {
        const auto last = samples.last().toObject();
        const auto lastTime = QDateTime::fromString(last.value("t"_L1).toString(),
                                                   Qt::ISODateWithMs);
        if (lastTime.isValid() && lastTime <= observedAt &&
            lastTime.msecsTo(observedAt) < SAME_BALANCE_INTERVAL_MS &&
            last.value("balance"_L1).toInteger(-1) == balance)
        {
            cache.observations[channelId].insert(accountId, observedAt);
            return false;
        }
    }

    samples.append(QJsonObject{
        {"t"_L1, observedAt.toString(Qt::ISODateWithMs)},
        {"balance"_L1, balance},
        {"startsSegment"_L1, startsSegment || samples.isEmpty()},
    });
    // Keep legacy rows untouched; even a historic zero may have been real.
    // Commit before replacing the cache, so a disk error cannot make the
    // deduplication logic believe an unsaved sample was persisted.
    auto nextData = cache.data;
    setStoredSamples(nextData, channelId, accountId, samples);

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
    {
        qCWarning(chatterinoTwitch)
            << "[Points] Failed to open channel points chart file for writing:"
            << file.errorString();
        return false;
    }

    const auto data = QJsonDocument(nextData).toJson(QJsonDocument::Compact);
    if (file.write(data) != data.size() || !file.commit())
    {
        qCWarning(chatterinoTwitch)
            << "[Points] Failed to save channel points chart file:"
            << file.errorString();
        return false;
    }
    {
        const QMutexLocker lock(&cache.mutex);
        cache.data = std::move(nextData);
    }
    cache.observations[channelId].insert(accountId, observedAt);
    return true;
}

}  // namespace

namespace chatterino {

bool ChannelPointsChartStore::recordSample(const QString &channelId,
                                           const QString &accountId,
                                           qint64 balance,
                                           QDateTime observedAt)
{
    return recordSampleAtPath(chartFilePath(), channelId, accountId, balance,
                              observedAt);
}

void ChannelPointsChartStore::enqueueSample(const QString &channelId,
                                            const QString &accountId,
                                            qint64 balance,
                                            QDateTime observedAt,
                                            std::function<void()> onRecorded)
{
    // Construct the cache before the pool so shutdown drains the queue while
    // the cache is still alive. Capture the profile path on the GUI thread.
    (void)chartCache();
    static QThreadPool pool;
    static const auto configured = [] {
        pool.setMaxThreadCount(1);
        pool.setObjectName(QStringLiteral("Twitch points history IO"));
        return true;
    }();
    (void)configured;
    pool.start([path = chartFilePath(), channelId, accountId, balance,
                observedAt = std::move(observedAt),
                onRecorded = std::move(onRecorded)]() mutable {
        if (recordSampleAtPath(path, channelId, accountId, balance, observedAt) &&
            onRecorded && !isAppAboutToQuit())
        {
            postToThread(std::move(onRecorded));
        }
    });
}

void ChannelPointsChartStore::markGap(const QString &channelId)
{
    if (channelId.isEmpty())
    {
        return;
    }
    auto &cache = chartCache();
    const QMutexLocker lock(&cache.writer);
    ensureChartDataLoaded(cache, chartFilePath());
    cache.observations.remove(channelId);
}

QVector<ChannelPointsChartSample> ChannelPointsChartStore::samplesForChannel(
    const QString &channelId)
{
    const auto auth = MoltorinoAuth::resolveCurrentUserToken();
    return samplesForAccount(channelId, auth.userId);
}

QVector<ChannelPointsChartSample> ChannelPointsChartStore::samplesForAccount(
    const QString &channelId, const QString &accountId)
{
    if (channelId.isEmpty() || accountId.isEmpty())
    {
        return {};
    }

    return parseSamples(storedSamples(chartDataSnapshot(), channelId, accountId));
}

QVector<ChannelPointsChartSample> ChannelPointsChartStore::legacySamplesForChannel(
    const QString &channelId)
{
    if (channelId.isEmpty())
    {
        return {};
    }
    const auto data = chartDataSnapshot();
    auto history = parseSamples(data.value(channelId).toArray());
    const auto unattributed = parseSamples(storedSamples(data, channelId, {}));
    history += unattributed;
    std::stable_sort(history.begin(), history.end(), [](const auto &left, const auto &right) {
        return left.time < right.time;
    });
    return history;
}

}  // namespace chatterino
