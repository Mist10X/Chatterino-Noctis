// SPDX-FileCopyrightText: 2022 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "common/network/ServiceHealth.hpp"
#include "common/UiLanguage.hpp"
#include "providers/seventv/SeventvEmotes.hpp"
#include "util/ProviderEmoteCache.hpp"

#include "Application.hpp"
#include "common/Literals.hpp"
#include "common/network/DirectFirstPolicy.hpp"
#include "common/network/NetworkResult.hpp"
#include "common/network/RetryAfterDelay.hpp"
#include <QRandomGenerator>
#include "common/QLogging.hpp"
#include "messages/Emote.hpp"
#include "messages/Image.hpp"
#include "messages/ImageSet.hpp"
#include "messages/MessageBuilder.hpp"
#include "providers/kick/KickChannel.hpp"
#include "providers/seventv/eventapi/Dispatch.hpp"
#include "providers/seventv/SeventvAPI.hpp"
#include "providers/seventv/SeventvSnapshotStatus.hpp"
#include "providers/twitch/TwitchChannel.hpp"
#include "singletons/Settings.hpp"
#include "util/Helpers.hpp"

#include "util/PostToThread.hpp"

#include <QCryptographicHash>
#include <QThreadPool>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QScopeGuard>
#include <QStringView>
#include <QThread>
#include <QTimer>

#include <array>
#include <chrono>
#include <map>
#include <utility>

/**
 * # References
 *
 * - EmoteSet: https://github.com/SevenTV/API/blob/a84e884b5590dbb5d91a5c6b3548afabb228f385/data/model/emote-set.model.go#L8-L18
 * - ActiveEmote: https://github.com/SevenTV/API/blob/a84e884b5590dbb5d91a5c6b3548afabb228f385/data/model/emote-set.model.go#L20-L27
 * - EmotePartial (emoteData): https://github.com/SevenTV/API/blob/a84e884b5590dbb5d91a5c6b3548afabb228f385/data/model/emote.model.go#L24-L34
 * - ImageHost: https://github.com/SevenTV/API/blob/a84e884b5590dbb5d91a5c6b3548afabb228f385/data/model/model.go#L36-L39
 * - ImageFile: https://github.com/SevenTV/API/blob/a84e884b5590dbb5d91a5c6b3548afabb228f385/data/model/model.go#L41-L48
 */
namespace {

using namespace chatterino;
using namespace seventv::eventapi;

// These declarations won't throw an exception.
const QString CHANNEL_HAS_NO_EMOTES("This channel has no 7TV channel emotes.");
const QString EMOTE_LINK_FORMAT("https://7tv.app/emotes/%1");
constexpr int CHANNEL_EMOTE_TIMEOUT_MAX_ATTEMPTS = 3;
constexpr std::chrono::minutes SEVENTV_DECODED_FRAME_CACHE_LIFETIME{4};

// This is non-const, but only used on the GUI thread
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
auto ALLOW_AVIF_IMAGES = []() {
    static bool allow = true;
    static bool registered = false;
    if (!registered)
    {
        // We can't register this in the SeventvEmotes constructor,
        // so we register the handler on demand.
        getSettings()->allowAvifImages.connect([](bool setting) {
            allow = setting && QImageReader::supportedImageFormats().contains(
                                   QByteArrayLiteral("avif"));
        });
        registered = true;
    }
    return allow;
};

struct CreateEmoteResult {
    Emote emote;
    EmoteId id;
    EmoteName name;
    bool hasImages{};
};

EmotePtr cachedOrMake(Emote &&emote, const EmoteId &id)
{
    static std::unordered_map<EmoteId, std::weak_ptr<const Emote>> cache;
    static std::mutex mutex;

    return cachedOrMakeEmotePtr(std::move(emote), cache, mutex, id);
}

/**
  * This decides whether an emote should be displayed
  * as zero-width
  */
bool isZeroWidthActive(const QJsonObject &activeEmote)
{
    auto flags = SeventvActiveEmoteFlags(
        SeventvActiveEmoteFlag(activeEmote.value("flags").toInt()));
    return flags.has(SeventvActiveEmoteFlag::ZeroWidth);
}

QString kindToString(SeventvEmoteSetKind kind)
{
    switch (kind)
    {
        case SeventvEmoteSetKind::Global:
            return QStringLiteral("Global");
        case SeventvEmoteSetKind::Personal:
            return QStringLiteral("Personal");
        case SeventvEmoteSetKind::Channel:
            return QStringLiteral("Channel");
        default:
            return QStringLiteral("");
    }
}

Tooltip createTooltip(const QString &name, const QString &author,
                      SeventvEmoteSetKind kind)
{
    return Tooltip{QString("%1<br>%2 7TV Emote<br>By: %3")
                       .arg(name.toHtmlEscaped(), kindToString(kind),
                            author.isEmpty() ? "&lt;deleted&gt;"
                                             : author.toHtmlEscaped())};
}

Tooltip createAliasedTooltip(const QString &name, const QString &baseName,
                             const QString &author, SeventvEmoteSetKind kind)
{
    return Tooltip{QString("%1<br>Alias of %2<br>%3 7TV Emote<br>By: %4")
                       .arg(name.toHtmlEscaped(), baseName.toHtmlEscaped(),
                            kindToString(kind),
                            author.isEmpty() ? "&lt;deleted&gt;"
                                             : author.toHtmlEscaped())};
}

CreateEmoteResult createEmote(const QJsonObject &activeEmote,
                              const QJsonObject &emoteData,
                              SeventvEmoteSetKind kind)
{
    auto emoteId = EmoteId{activeEmote["id"].toString()};
    auto emoteName = EmoteName{activeEmote["name"].toString()};
    auto author =
        EmoteAuthor{emoteData["owner"].toObject()["display_name"].toString()};
    auto baseEmoteName = EmoteName{emoteData["name"].toString()};
    bool zeroWidth = isZeroWidthActive(activeEmote);
    bool aliasedName = emoteName != baseEmoteName;
    auto tooltip =
        aliasedName
            ? createAliasedTooltip(emoteName.string, baseEmoteName.string,
                                   author.string, kind)
            : createTooltip(emoteName.string, author.string, kind);
    auto imageSet = SeventvEmotes::createImageSet(emoteData, false);

    const auto tagsArray = emoteData["tags"].toArray();
    QStringList tags;
    tags.reserve(tagsArray.size());
    for (const auto tag : tagsArray)
    {
        tags.append(tag.toString());
    }

    auto emote = Emote({
        .name = emoteName,
        .images = imageSet,
        .tooltip = tooltip,
        .homePage = Url{EMOTE_LINK_FORMAT.arg(emoteId.string)},
        .zeroWidth = zeroWidth,
        .id = emoteId,
        .author = author,
        .baseName = makeConditionedOptional(aliasedName, baseEmoteName),
        .tags = tags,
    });

    // A cached image can become empty after a download or decoding failure.
    // Membership in the emote set only depends on the image metadata.
    return {emote, emoteId, emoteName,
            !emote.images.getImage1()->url().string.isEmpty()};
}

bool checkEmoteVisibility(const QJsonObject &emoteData,
                          SeventvEmoteSetKind kind)
{
    if (!emoteData["listed"].toBool() &&
        !getSettings()->showUnlistedSevenTVEmotes)
    {
        return false;
    }

    // Only add allowed emotes
    if (kind == SeventvEmoteSetKind::Personal &&
        !emoteData["state"].toArray().contains("PERSONAL"))
    {
        return false;
    }

    auto flags =
        SeventvEmoteFlags(SeventvEmoteFlag(emoteData["flags"].toInt()));
    return !flags.has(SeventvEmoteFlag::ContentTwitchDisallowed);
}

EmotePtr createUpdatedEmote(const EmotePtr &oldEmote,
                            const EmoteUpdateDispatch &dispatch,
                            SeventvEmoteSetKind kind)
{
    bool toNonAliased = oldEmote->baseName.has_value() &&
                        dispatch.emoteName == oldEmote->baseName->string;

    auto baseName = oldEmote->baseName.value_or(oldEmote->name);
    auto emote = std::make_shared<const Emote>(Emote({
        .name = EmoteName{dispatch.emoteName},
        .images = oldEmote->images,
        .tooltip = toNonAliased ? createTooltip(dispatch.emoteName,
                                                oldEmote->author.string, kind)
                                : createAliasedTooltip(
                                      dispatch.emoteName, baseName.string,
                                      oldEmote->author.string, kind),
        .homePage = oldEmote->homePage,
        .zeroWidth = oldEmote->zeroWidth,
        .id = oldEmote->id,
        .author = oldEmote->author,
        .baseName = makeConditionedOptional(!toNonAliased, baseName),
        .tags = oldEmote->tags,
    }));
    return emote;
}

template <typename ChannelT, typename RetryFn, typename ErrorFn>
void maybeRetryTimeoutRequest(const QString &channelId,
                              const std::weak_ptr<ChannelT> &channel,
                              const NetworkResult &result, int attempt,
                              RetryFn &&retry, ErrorFn &&finalError)
{
    (void)channel;

    const auto status = result.status().value_or(0);
    const bool temporaryFailure =
        noctis::interruptedDownload(status, result.error()) ||
        status == 408 || status == 429 || status >= 500 ||
        (status == 0 &&
         (result.error() == QNetworkReply::TimeoutError ||
          result.error() == QNetworkReply::HostNotFoundError ||
          result.error() == QNetworkReply::RemoteHostClosedError ||
          result.error() == QNetworkReply::TemporaryNetworkFailureError ||
          result.error() == QNetworkReply::ConnectionRefusedError));
    const int delay = noctis::channelEmoteRetryMs(result.retryAfter());
    if (temporaryFailure && delay >= 0 &&
        attempt < CHANNEL_EMOTE_TIMEOUT_MAX_ATTEMPTS)
    {
        qCWarning(chatterinoSeventv)
            << "Temporary failure fetching 7TV channel emotes for" << channelId
            << "- retrying attempt" << (attempt + 1);
        QTimer::singleShot(delay + QRandomGenerator::global()->bounded(750),
                           [retry = std::forward<RetryFn>(retry)]() mutable {
                               retry();
                           });
        return;
    }

    finalError();
}

}  // namespace

namespace chatterino {

using namespace seventv::eventapi;
using namespace seventv::detail;
using namespace literals;

namespace {

void appendEmote(EmoteMap &emotes, const QJsonValue &activeEmoteJson,
                 SeventvEmoteSetKind kind)
{
    auto activeEmote = activeEmoteJson.toObject();
    auto emoteData = activeEmote["data"].toObject();

    if (emoteData.empty() || !checkEmoteVisibility(emoteData, kind))
    {
        return;
    }

    auto result = createEmote(activeEmote, emoteData, kind);
    if (!result.hasImages)
    {
        // This entry has no image files supported by the client.
        qCDebug(chatterinoSeventv)
            << "Emote without images:" << activeEmote;
        return;
    }
    auto ptr = cachedOrMake(std::move(result.emote), result.id);
    emotes[result.name] = ptr;
}

struct SnapshotBuilder : std::enable_shared_from_this<SnapshotBuilder> {
    QJsonArray rows;
    EmoteMap result;
    qsizetype next{};
    SeventvEmoteSetKind kind{};
    std::function<bool()> current;
    std::function<void(EmoteMap &&)> ready;

    void step()
    {
        if (isAppAboutToQuit() || !tryGetApp() || (current && !current())) return;
        QElapsedTimer timer;
        timer.start();
        while (next < rows.size())
        {
            appendEmote(result, rows.at(next++), kind);
            if (next < rows.size() && timer.nsecsElapsed() >= 1500000)
            {
                QTimer::singleShot(0, qApp, [self = shared_from_this()] { self->step(); });
                return;
            }
        }
        ready(std::move(result));
    }
};

}  // namespace

EmoteMap seventv::detail::parseEmotes(const QJsonArray &emotes, SeventvEmoteSetKind kind)
{
    EmoteMap result;
    result.reserve(emotes.size());
    for (const auto &row : emotes) appendEmote(result, row, kind);
    return result;
}

void seventv::detail::buildEmoteSnapshot(QJsonArray emotes, SeventvEmoteSetKind kind,
                                        std::function<bool()> current,
                                        std::function<void(EmoteMap &&)> ready)
{
    auto builder = std::make_shared<SnapshotBuilder>();
    builder->rows = std::move(emotes);
    builder->result.reserve(builder->rows.size());
    builder->kind = kind;
    builder->current = std::move(current);
    builder->ready = std::move(ready);
    builder->step();
}

namespace {

struct AcceptedSnapshot {
    QByteArray digest;
    bool unlisted;
    bool avif;
};

// Entries follow the immutable published map: a live event that changes it
// automatically invalidates the association, even if the server reply is older.
using SnapshotMap = std::shared_ptr<const EmoteMap>;
using AcceptedSnapshots = std::map<std::weak_ptr<const EmoteMap>, AcceptedSnapshot, std::owner_less<>>;

void applyNetworkSnapshot(QByteArray raw, QJsonArray rows, SeventvEmoteSetKind kind,
                          std::function<bool()> current,
                          std::function<SnapshotMap()> published,
                          bool allowSkip, std::function<void()> unchanged,
                          std::function<void(EmoteMap &&)> ready)
{
    QThreadPool::globalInstance()->start([raw = std::move(raw), rows = std::move(rows),
        kind, current = std::move(current), published = std::move(published), allowSkip,
        unchanged = std::move(unchanged), ready = std::move(ready)]() mutable {
        auto digest = QCryptographicHash::hash(raw, QCryptographicHash::Sha256);
        if (isAppAboutToQuit()) return;
        postToThread([digest = std::move(digest), rows = std::move(rows), kind,
            current = std::move(current), published = std::move(published), allowSkip,
            unchanged = std::move(unchanged), ready = std::move(ready)]() mutable {
            if (isAppAboutToQuit() || !tryGetApp() || !current()) return;
            static AcceptedSnapshots accepted;
            std::erase_if(accepted, [](const auto &entry) { return entry.first.expired(); });
            const AcceptedSnapshot signature{std::move(digest),
                getSettings()->showUnlistedSevenTVEmotes.getValue(), ALLOW_AVIF_IMAGES()};
            const auto prior = accepted.find(published());
            if (allowSkip && prior != accepted.end() && prior->second.digest == signature.digest &&
                prior->second.unlisted == signature.unlisted && prior->second.avif == signature.avif)
            {
                if (unchanged) unchanged();
                return;
            }
            buildEmoteSnapshot(std::move(rows), kind, std::move(current),
                [published = std::move(published), signature, ready = std::move(ready)](auto &&map) {
                    ready(std::move(map));
                    if (auto result = published(); result && result != EMPTY_EMOTE_MAP &&
                        signature.unlisted == getSettings()->showUnlistedSevenTVEmotes.getValue() &&
                        signature.avif == ALLOW_AVIF_IMAGES())
                    {
                        accepted.insert_or_assign(result, signature);
                    }
                });
        });
    });
}

}  // namespace

SeventvEmotes::SeventvEmotes()
    : global_(std::make_shared<EmoteMap>())
{
    getSettings()->enableSevenTVGlobalEmotes.connect(
        [this] {
            this->loadGlobalEmotes();
        },
        this->managedConnections, false);
}

seventv::detail::SetChanges seventv::detail::diffEmotes(
    const EmoteMap &previous, const EmoteMap &current)
{
    SetChanges changes;
    for (const auto &[name, emote] : current)
    {
        const auto old = previous.find(name);
        if (old == previous.end() || old->second->id != emote->id)
            changes.added.push_back(emote);
    }
    for (const auto &[name, emote] : previous)
    {
        const auto next = current.find(name);
        if (next == current.end() || next->second->id != emote->id)
            changes.removed.push_back(emote);
    }
    return changes;
}

std::shared_ptr<const EmoteMap> SeventvEmotes::globalEmotes() const
{
    return this->global_.get();
}

std::optional<EmotePtr> SeventvEmotes::globalEmote(EmoteNameView name) const
{
    auto emotes = this->global_.get();
    auto it = emotes->find(name);

    if (it == emotes->end())
    {
        return std::nullopt;
    }
    return it->second;
}

void SeventvEmotes::loadGlobalEmotes()
{
    if (!Settings::instance().enableSevenTVGlobalEmotes)
    {
        ++this->globalRequest_;
        this->globalInFlight_=false;
        this->globalCacheLoaded_=false;
        this->globalAttempt_.invalidate();
        this->setGlobalEmotes(EMPTY_EMOTE_MAP);
        return;
    }
    if (this->globalInFlight_ || isAppAboutToQuit()) return;
    this->globalAttempt_.start();
    this->globalInFlight_ = true;
    const auto request = ++this->globalRequest_;
    const auto current = [this, request] {
        return tryGetApp()->getSeventvEmotes() == this && this->globalRequest_ == request &&
               getSettings()->enableSevenTVGlobalEmotes;
    };
    auto networkReady = std::make_shared<bool>(false);
    if (!this->globalCacheLoaded_)
    {
        this->globalCacheLoaded_ = true;
        readProviderEmotesCacheAsync("global", "seventv", [this, current, networkReady](const auto &doc) {
            const QJsonValue rows = doc.object()["emotes"];
            if (!rows.isArray()) return;
            buildEmoteSnapshot(rows.toArray(), SeventvEmoteSetKind::Global,
                [current, networkReady] { return current() && !*networkReady; },
                [this](auto &&map) { this->setGlobalEmotes(std::make_shared<EmoteMap>(std::move(map))); });
        });
    }

    qCDebug(chatterinoSeventv) << "Loading 7TV Global Emotes";

    getApp()->getSeventvAPI()->getEmoteSet(
        u"global"_s,
        [this, current, networkReady](const auto &json, const auto &raw) {
            if (!current()) return;
            if (!json["emotes"].isArray())
            {
                this->globalInFlight_ = false;
                return;
            }
            applyNetworkSnapshot(raw, json["emotes"].toArray(), SeventvEmoteSetKind::Global,
                current, [this] { return this->globalEmotes(); }, true,
                [this, networkReady] { *networkReady = true; this->globalInFlight_ = false; },
                [this, raw, networkReady](auto &&map) {
                    *networkReady = true;
                    this->globalInFlight_ = false;
                    writeProviderEmotesCache("global", "seventv", raw);
                    this->setGlobalEmotes(std::make_shared<EmoteMap>(std::move(map)));
                });
        },
        [this,request](const auto &result) {
            if (isAppAboutToQuit() || this->globalRequest_!=request) return;
            this->globalInFlight_=false;
            qCWarning(chatterinoSeventv)
                << "Couldn't load 7TV global emotes" << result.getData();
        });
}

void SeventvEmotes::refreshGlobalEmotesIfDue()
{
    if (getSettings()->enableSevenTVGlobalEmotes && !this->globalInFlight_ &&
        (!this->globalAttempt_.isValid() || this->globalAttempt_.elapsed()>=60000))
        this->loadGlobalEmotes();
}

void SeventvEmotes::setGlobalEmotes(std::shared_ptr<const EmoteMap> emotes)
{
    this->global_.set(std::move(emotes));
}

SeventvEmotes::ChannelInfo SeventvEmotes::twitchChannelInfo(
    const QJsonObject &json, const QString &channelID)
{
    const auto user = json["user"].toObject();
    const auto set = json["emote_set"].toObject();
    const auto connections = user["connections"].toArray();
    size_t index = 0;
    size_t firstTwitch = static_cast<size_t>(connections.size());
    for (const auto &value : connections)
    {
        const auto connection = value.toObject();
        if (connection["platform"].toString() == "TWITCH")
        {
            if (firstTwitch == static_cast<size_t>(connections.size()))
                firstTwitch = index;
            if (connection["id"].toString() == channelID)
                return {user["id"].toString(), set["id"].toString(), index};
        }
        ++index;
    }
    return {user["id"].toString(), set["id"].toString(), firstTwitch};
}

void SeventvEmotes::loadChannelEmotes(
    const std::weak_ptr<Channel> &channel, const QString &channelId,
    std::function<void(EmoteMap &&, ChannelInfo)> callback, bool manualRefresh,
    bool cacheHit, bool backgroundRefresh, std::function<bool()> current)
{
    auto loadAttempt = std::make_shared<std::function<void(int, bool)>>();
    *loadAttempt = [channel, channelId, callback = std::move(callback),
                    manualRefresh, cacheHit, backgroundRefresh, current,
                    weakAttempt = std::weak_ptr(loadAttempt)](int attempt, bool retryIncomplete) mutable {
        auto loadAttempt = weakAttempt.lock();
        if (!loadAttempt || isAppAboutToQuit() || !current()) return;
        qCDebug(chatterinoSeventv)
            << "Reloading 7TV Channel Emotes" << channelId << manualRefresh
            << "attempt" << attempt;

        const auto incomplete = [loadAttempt, attempt, current, channel, manualRefresh] {
            if (isAppAboutToQuit() || !current() || channel.expired())
                return;
            qCWarning(chatterinoSeventv) << "Incomplete 7TV channel snapshot, attempt" << attempt;
            if (attempt == 1)
            {
                QTimer::singleShot(450 + QRandomGenerator::global()->bounded(550),
                                   [loadAttempt] {
                    if (*loadAttempt)
                        (*loadAttempt)(2, true);
                });
                return;
            }
            // Keep the accepted snapshot, including a cache loaded during the request.
            if (auto room = channel.lock(); manualRefresh && room)
                room->addSystemMessage(activeUiLanguage() == u"ru"
                    ? QStringLiteral("7TV вернул неполные данные. Текущие смайлики сохранены.")
                    : QStringLiteral("7TV returned incomplete data. Kept existing emotes."));
        };
        getApp()->getSeventvAPI()->getUserByTwitchID(
            channelId,
            [callback, channel, channelId, manualRefresh, backgroundRefresh, current, incomplete](
                const auto &json, const auto &raw) {
                if (!current()) return;
                const auto status = seventv::classifySnapshot(json, channelId);
                if (status == seventv::ChannelSnapshot::Incomplete)
                {
                    incomplete();
                    return;
                }
                servicehealth::success(servicehealth::SevenTV);
                const auto emoteSet = json["emote_set"].toObject();
                applyNetworkSnapshot(raw, emoteSet["emotes"].toArray(), SeventvEmoteSetKind::Channel,
                    current, [channel]() -> SnapshotMap {
                        auto room = std::dynamic_pointer_cast<TwitchChannel>(channel.lock());
                        return room ? room->seventvEmotes() : nullptr;
                    }, backgroundRefresh, {}, [callback, channel, manualRefresh, channelId, json, raw](EmoteMap &&emoteMap) {
                        writeProviderEmotesCache(channelId, "seventv", raw);
                        bool hasEmotes = !emoteMap.empty();

                        qCDebug(chatterinoSeventv)
                            << "Loaded" << emoteMap.size() << "7TV Channel Emotes for"
                            << channelId << "manual refresh:" << manualRefresh;

                        if (callback)
                        {
                            callback(std::move(emoteMap), twitchChannelInfo(json, channelId));
                        }

                        auto shared = channel.lock();
                        if (!shared)
                        {
                            return;
                        }

                        if (manualRefresh)
                        {
                            if (hasEmotes)
                            {
                                shared->addSystemMessage(
                                    "7TV channel emotes reloaded.");
                            }
                            else
                            {
                                shared->addSystemMessage(CHANNEL_HAS_NO_EMOTES);
                            }
                        }
                    });
            },
            [channelId, channel, manualRefresh, cacheHit, backgroundRefresh, attempt,
             loadAttempt, current, incomplete, retryIncomplete](const auto &result) mutable {
                if (!current()) return;
                if (result.status() == 200 && result.error() == QNetworkReply::NoError)
                {
                    incomplete();
                    return;
                }
                if (backgroundRefresh)
                {
                    *loadAttempt = {};
                    if (result.status() == 404)
                        servicehealth::success(servicehealth::SevenTV);
                    else
                        servicehealth::failed(servicehealth::SevenTV,
                            QUrl(QStringLiteral("https://7tv.io/v3/users/twitch/") + channelId), result);
                    return; // background retry is handled by the staggered scheduler
                }
                maybeRetryTimeoutRequest(
                    channelId, channel, result,
                    retryIncomplete ? CHANNEL_EMOTE_TIMEOUT_MAX_ATTEMPTS : attempt,
                    [channel, loadAttempt, attempt]() mutable {
                        if (channel.expired())
                        {
                            *loadAttempt = {};
                            return;
                        }
                        if (*loadAttempt)
                        {
                            (*loadAttempt)(attempt + 1, false);
                        }
                    },
                    [channelId, channel, manualRefresh, cacheHit, backgroundRefresh, result,
                     loadAttempt]() {
                        auto cleanup = qScopeGuard([loadAttempt] {
                            *loadAttempt = {};
                        });
                        auto shared = channel.lock();
                        if (!shared)
                        {
                            return;
                        }
                        servicehealth::failed(servicehealth::SevenTV,
                            QUrl(QStringLiteral("https://7tv.io/v3/users/twitch/") + channelId), result);
                        if (result.status() == 404)
                        {
                            servicehealth::success(servicehealth::SevenTV);
                            qCWarning(chatterinoSeventv)
                                << "Error occurred fetching 7TV emotes: "
                                << result.parseJson();
                            if (manualRefresh)
                            {
                                shared->addSystemMessage(CHANNEL_HAS_NO_EMOTES);
                            }
                        }
                        else
                        {
                            auto errorString = result.formatError();
                            qCWarning(chatterinoSeventv)
                                << "Error fetching 7TV emotes for channel"
                                << channelId << ", error" << errorString;
                            if (backgroundRefresh || (!manualRefresh && servicehealth::relevant(result))) return;
                            shared->addSystemMessage(
                                QStringLiteral("Failed to fetch 7TV channel "
                                               "emotes. (Error: %1)")
                                    .arg(errorString));
                            const auto room = std::dynamic_pointer_cast<TwitchChannel>(shared);
                            const auto live = room ? room->seventvEmotes() : nullptr;
                            if (cacheHit || (live && !live->empty()))
                            {
                                shared->addSystemMessage(
                                    "Using cached 7TV emotes as fallback.");
                            }
                        }
                    });
            }, false, backgroundRefresh, retryIncomplete);
    };

    (*loadAttempt)(1, false);
}

// FIXME: This is mostly a duplicate of the Twitch loading. However, there's an
// emote refactoring soon (hopefully) after which this can be fixed.
void SeventvEmotes::loadKickChannelEmotes(
    const std::weak_ptr<KickChannel> &channel, uint64_t userID,
    std::function<void(EmoteMap &&, ChannelInfo)> callback, bool manualRefresh,
    bool cacheHit, std::function<bool()> current)
{
    auto loadAttempt = std::make_shared<std::function<void(int)>>();
    *loadAttempt = [channel, userID, callback = std::move(callback),
                    manualRefresh, cacheHit, current,
                    weakAttempt = std::weak_ptr(loadAttempt)](int attempt) mutable {
        auto loadAttempt = weakAttempt.lock();
        if (!loadAttempt || isAppAboutToQuit() || !current()) return;
        qCDebug(chatterinoSeventv)
            << "Reloading Kick 7TV Channel Emotes" << userID << manualRefresh
            << "attempt" << attempt;

        getApp()->getSeventvAPI()->getUserByKickID(
            userID,
            [callback, channel, manualRefresh, userID, current, loadAttempt](
                const auto &json, const auto &raw) {
                auto cleanup = qScopeGuard([loadAttempt] {
                    *loadAttempt = {};
                });
                const auto emoteSet = json["emote_set"].toObject();
                if (!emoteSet["emotes"].isArray())
                {
                    qCWarning(chatterinoSeventv) << "Invalid channel emote set response";
                    return;
                }
                buildEmoteSnapshot(emoteSet["emotes"].toArray(), SeventvEmoteSetKind::Channel, current,
                    [callback, channel, manualRefresh, userID, json, emoteSet, raw](EmoteMap &&emoteMap) {
                        writeProviderEmotesCache(u"kick." % QString::number(userID),
                                                 "seventv", raw);
                        bool hasEmotes = !emoteMap.empty();

                        qCDebug(chatterinoSeventv)
                            << "Loaded" << emoteMap.size() << "7TV Channel Emotes for"
                            << userID << "manual refresh:" << manualRefresh;

                        if (callback)
                        {
                            auto user = json["user"].toObject();

                            size_t connectionIdx = 0;
                            for (const auto &conn : user["connections"].toArray())
                            {
                                if (conn.toObject()["platform"].toString() == "KICK")
                                {
                                    break;
                                }
                                connectionIdx++;
                            }

                            callback(std::move(emoteMap),
                                     {user["id"].toString(),
                                      emoteSet["id"].toString(), connectionIdx});
                        }

                        auto shared = channel.lock();
                        if (!shared)
                        {
                            return;
                        }

                        if (manualRefresh)
                        {
                            if (hasEmotes)
                            {
                                shared->addSystemMessage(
                                    "7TV channel emotes reloaded.");
                            }
                            else
                            {
                                shared->addSystemMessage(CHANNEL_HAS_NO_EMOTES);
                            }
                        }
                    });
            },
            [userID, channel, manualRefresh, cacheHit, attempt,
             loadAttempt](const auto &result) mutable {
                maybeRetryTimeoutRequest(
                    QString::number(userID), channel, result, attempt,
                    [channel, loadAttempt, attempt]() mutable {
                        if (channel.expired())
                        {
                            *loadAttempt = {};
                            return;
                        }
                        if (*loadAttempt)
                        {
                            (*loadAttempt)(attempt + 1);
                        }
                    },
                    [userID, channel, manualRefresh, cacheHit, result,
                     loadAttempt]() {
                        auto cleanup = qScopeGuard([loadAttempt] {
                            *loadAttempt = {};
                        });
                        auto shared = channel.lock();
                        if (!shared)
                        {
                            return;
                        }
                        if (result.status() == 404)
                        {
                            qCWarning(chatterinoSeventv)
                                << "Error occurred fetching 7TV emotes: "
                                << result.parseJson();
                            if (manualRefresh)
                            {
                                shared->addSystemMessage(CHANNEL_HAS_NO_EMOTES);
                            }
                        }
                        else
                        {
                            auto errorString = result.formatError();
                            qCWarning(chatterinoSeventv)
                                << "Error fetching 7TV emotes for channel"
                                << userID << ", error" << errorString;
                            shared->addSystemMessage(
                                QStringLiteral("Failed to fetch 7TV channel "
                                               "emotes. (Error: %1)")
                                    .arg(errorString));
                            if (cacheHit)
                            {
                                shared->addSystemMessage(
                                    "Using cached 7TV emotes as fallback.");
                            }
                        }
                    });
            });
    };

    (*loadAttempt)(1);
}

std::optional<EmotePtr> SeventvEmotes::addEmote(
    Atomic<std::shared_ptr<const EmoteMap>> &map,
    const EmoteAddDispatch &dispatch, SeventvEmoteSetKind kind)
{
    // Check for visibility first, so we don't copy the map.
    auto emoteData = dispatch.emoteJson["data"].toObject();
    if (emoteData.empty() || !checkEmoteVisibility(emoteData, kind))
    {
        return std::nullopt;
    }

    // This copies the map.
    EmoteMap updatedMap = *map.get();
    auto result = createEmote(dispatch.emoteJson, emoteData, kind);
    if (!result.hasImages)
    {
        // Incoming emote didn't contain any images, abort
        qCDebug(chatterinoSeventv)
            << "Emote without images:" << dispatch.emoteJson;
        return std::nullopt;
    }
    auto emote = std::make_shared<const Emote>(std::move(result.emote));
    updatedMap[result.name] = emote;
    map.set(std::make_shared<EmoteMap>(std::move(updatedMap)));

    return emote;
}

std::optional<EmotePtr> SeventvEmotes::updateEmote(
    Atomic<std::shared_ptr<const EmoteMap>> &map,
    const EmoteUpdateDispatch &dispatch, SeventvEmoteSetKind kind)
{
    auto oldMap = map.get();
    auto oldEmote = oldMap->findEmote(dispatch.emoteName, dispatch.emoteID);
    if (oldEmote == oldMap->end())
    {
        return std::nullopt;
    }

    // This copies the map.
    EmoteMap updatedMap = *map.get();
    updatedMap.erase(oldEmote->second->name);

    auto emote = createUpdatedEmote(oldEmote->second, dispatch, kind);
    updatedMap[emote->name] = emote;
    map.set(std::make_shared<EmoteMap>(std::move(updatedMap)));

    return emote;
}

std::optional<EmotePtr> SeventvEmotes::removeEmote(
    Atomic<std::shared_ptr<const EmoteMap>> &map,
    const EmoteRemoveDispatch &dispatch)
{
    // This copies the map.
    EmoteMap updatedMap = *map.get();
    auto it = updatedMap.findEmote(dispatch.emoteName, dispatch.emoteID);
    if (it == updatedMap.end())
    {
        // We already copied the map at this point and are now discarding the copy.
        // This is fine, because this case should be really rare.
        return std::nullopt;
    }
    auto emote = it->second;
    updatedMap.erase(it);
    map.set(std::make_shared<EmoteMap>(std::move(updatedMap)));

    return emote;
}

void SeventvEmotes::getEmoteSet(
    const QString &emoteSetId,
    std::function<void(EmoteMap &&, QString)> successCallback,
    std::function<void(QString)> errorCallback)
{
    qCDebug(chatterinoSeventv) << "Loading 7TV Emote Set" << emoteSetId;

    getApp()->getSeventvAPI()->getEmoteSet(
        emoteSetId,
        [callback = std::move(successCallback), emoteSetId](
            const auto &json, const auto & /*raw*/) {
            assert(!isAppAboutToQuit());

            auto parsedEmotes = json["emotes"].toArray();

            auto kind = SeventvEmoteSetKind::Channel;
            if (SeventvEmoteSetFlags(SeventvEmoteSetFlag(json["flags"].toInt()))
                    .has(SeventvEmoteSetFlag::Personal))
            {
                kind = SeventvEmoteSetKind::Personal;
            }

            if (!json["emotes"].isArray())
            {
                return;
            }
            buildEmoteSnapshot(std::move(parsedEmotes), kind, {},
                [callback, emoteSetId, name = json["name"].toString()](auto &&emoteMap) {
                    qCDebug(chatterinoSeventv) << "Loaded" << emoteMap.size()
                                               << "7TV Emotes from" << emoteSetId;
                    callback(std::move(emoteMap), name);
                });
        },
        [emoteSetId, callback = std::move(errorCallback)](const auto &result) {
            callback(result.formatError());
        });
}

ImageSet SeventvEmotes::createImageSet(const QJsonObject &emoteData,
                                       bool useStatic)
{
    const auto host = emoteData["host"].toObject();
    // "//cdn.7tv[...]"
    auto baseUrl = host["url"].toString();
    const auto files = host["files"].toArray();

    std::array<ImagePtr, 4> sizes;
    double baseWidth = 0.0;
    size_t nextSize = 0;

    auto targetFormat = [&] {
        if (!ALLOW_AVIF_IMAGES() || files.empty())
        {
            return u"WEBP"_s;
        }

        // The fifth image is usually AVIF
        if (files.size() >= 5 && files[4]["format"_L1].toString() == u"AVIF"_s)
        {
            return u"AVIF"_s;
        }
        for (auto f : files)
        {
            if (f["format"_L1].toString() == u"AVIF"_s)
            {
                return u"AVIF"_s;
            }
        }
        // fallback
        return u"WEBP"_s;
    }();

    for (auto fileItem : files)
    {
        if (nextSize >= sizes.size())
        {
            break;
        }

        auto file = fileItem.toObject();
        if (file["format"].toString() != targetFormat)
        {
            continue;  // TODO: support fallbacks
        }

        double width = file["width"].toDouble();
        double scale = 1.0;  // in relation to first image
        if (baseWidth > 0.0)
        {
            scale = baseWidth / width;
        }
        else
        {
            // => this is the first image
            baseWidth = width;
        }

        auto name = [&] {
            if (useStatic)
            {
                auto staticName = file["static_name"].toString();
                if (!staticName.isEmpty())
                {
                    return staticName;
                }
            }
            return file["name"].toString();
        }();

        auto image =
            Image::fromUrl({QString("https:%1/%2").arg(baseUrl, name)}, scale,
                           {static_cast<int>(width), file["height"].toInt(16)});
        image->setFrameCacheLifetime(SEVENTV_DECODED_FRAME_CACHE_LIFETIME);

        sizes.at(nextSize) = image;
        nextSize++;
    }

    if (nextSize < sizes.size())
    {
        // this should be really rare
        // this means we didn't get all sizes of an emote
        if (nextSize == 0)
        {
            qCDebug(chatterinoSeventv)
                << "Got file list without any eligible files";
            // When this emote is typed, chatterino will crash.
            return ImageSet{};
        }
        for (; nextSize < sizes.size(); nextSize++)
        {
            sizes.at(nextSize) = Image::getEmpty();
        }
    }

    // Typically, 7TV provides four versions (1x, 2x, 3x, and 4x). The 3x
    // version has a scale factor of 1/3, which is a size other providers don't
    // provide - they only provide the 4x version (0.25). To be in line with
    // other providers, we prefer the 4x version but fall back to the 3x one if
    // it doesn't exist.
    auto largest = std::move(sizes[3]);
    if (!largest || largest->isEmpty())
    {
        largest = std::move(sizes[2]);
    }

    return ImageSet{sizes[0], sizes[1], largest};
}

}  // namespace chatterino
