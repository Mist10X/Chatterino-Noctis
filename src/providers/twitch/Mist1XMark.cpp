// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "providers/twitch/Mist1XMark.hpp"
#include "providers/twitch/AutomationOrigin.hpp"
#include "providers/twitch/NoctisBadgeCatalog.hpp"
#include "common/network/PublicServerEndpoints.hpp"

#include "Application.hpp"
#include "common/Mist1XVersion.hpp"
#include "common/UiLanguage.hpp"
#include "common/network/NetworkRequest.hpp"
#include "common/network/NetworkResult.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "messages/Emote.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "messages/Image.hpp"
#include "singletons/Paths.hpp"
#include "singletons/Settings.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QMutex>
#include <QPainter>
#include <QPixmap>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QThread>
#include <QTimer>

namespace chatterino::mist1xmark {

namespace {

constexpr qint64 KEEP_SECS = 60LL * 24 * 60 * 60;

QString signature(QStringView head)
{
    // Not a secret: a fixed word keeps random web nonces from matching.
    const auto digest = QCryptographicHash::hash(
        QStringLiteral("chatterino-by-mist1x:%1").arg(head).toUtf8(),
        QCryptographicHash::Sha256);
    return QString::fromLatin1(digest.toHex().left(8));
}

constexpr int IDS_EVERY_MS = 30 * 60 * 1000;
constexpr int HELLO_EVERY_MS = 24 * 60 * 60 * 1000;

struct Known {
    QMutex mutex;
    QHash<QString, qint64> lastSeen;  // user ID -> seconds since epoch
    QSet<QString> online;             // from the service's list
    bool loaded = false;
    bool saveQueued = false;
    bool disk = true;
};

Known &known()
{
    static Known value;
    return value;
}

QString filePath()
{
    auto *app = tryGetApp();
    if (app == nullptr)
    {
        return {};
    }
    return QDir(app->getPaths().miscDirectory)
        .filePath(QStringLiteral("mist1x-users.json"));
}

// with the mutex held
void loadLocked(Known &k)
{
    if (k.loaded)
    {
        return;
    }
    k.loaded = true;
    const auto path = k.disk ? filePath() : QString();
    if (path.isEmpty())
    {
        return;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
    {
        return;
    }
    const auto now = QDateTime::currentSecsSinceEpoch();
    const auto root = QJsonDocument::fromJson(file.readAll()).object();
    for (auto it = root.begin(); it != root.end(); ++it)
    {
        const auto seen = qint64(it.value().toDouble());
        if (now - seen < KEEP_SECS)
        {
            k.lastSeen.insert(it.key(), seen);
        }
    }
}

void save()
{
    auto &k = known();
    QJsonObject root;
    {
        QMutexLocker lock(&k.mutex);
        k.saveQueued = false;
        for (auto it = k.lastSeen.begin(); it != k.lastSeen.end(); ++it)
        {
            root.insert(it.key(), double(it.value()));
        }
    }
    const auto path = filePath();
    if (path.isEmpty())
    {
        return;
    }
    QSaveFile file(path);
    if (file.open(QIODevice::WriteOnly))
    {
        file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
        file.commit();
    }
}

// QPixmap is made on the GUI thread only (messages are also built elsewhere).
EmotePtr makeBadge()
{
    QPixmap icon(QStringLiteral(":/icon.png"));
    auto sized = [&](int side) {
        if (icon.isNull())
        {
            return QPixmap();
        }
        // Keep the standard 18px badge slot, but optically align the rounded
        // Noctis icon a logical pixel lower alongside the other chat badges.
        // Apply the same margins to all three image resolutions.
        const int unit = side / 18;
        const int artwork = side - 2 * unit;
        QPixmap result(side, side);
        result.fill(Qt::transparent);
        QPainter painter(&result);
        painter.drawPixmap(unit, 2 * unit,
                           icon.scaled(artwork, artwork, Qt::KeepAspectRatio,
                                       Qt::SmoothTransformation));
        painter.end();
        return result;
    };
    Emote emote;
    emote.name = EmoteName{QStringLiteral("Chatterino Noctis")};
    emote.images = ImageSet(Image::fromResourcePixmap(sized(18), 1),
                            Image::fromResourcePixmap(sized(36), 0.5),
                            Image::fromResourcePixmap(sized(72), 0.25));
    emote.tooltip = Tooltip{QStringLiteral("Chatterino Noctis")};
    emote.homePage =
        Url{QStringLiteral("https://github.com/Mist10X/chatterino-noctis")};
    return std::make_shared<const Emote>(std::move(emote));
}

QMutex &badgeMutex()
{
    static QMutex value;
    return value;
}

EmotePtr &badgeSlot()
{
    static EmotePtr value;
    return value;
}

/// The badge, or nullptr until it is made on the GUI thread.
EmotePtr badge()
{
    {
        QMutexLocker lock(&badgeMutex());
        if (badgeSlot())
        {
            return badgeSlot();
        }
    }
    auto *app = QCoreApplication::instance();
    if (app == nullptr)
    {
        return nullptr;
    }
    auto make = [] {
        auto made = makeBadge();
        QMutexLocker lock(&badgeMutex());
        if (!badgeSlot())
        {
            badgeSlot() = std::move(made);
        }
        return badgeSlot();
    };
    if (QThread::currentThread() == app->thread())
    {
        return make();
    }
    QMetaObject::invokeMethod(app, make, Qt::QueuedConnection);
    return nullptr;
}

}  // namespace

QString makeNonce(bool automatic)
{
    QString head;
    head.reserve(24);
    auto *random = QRandomGenerator::global();
    for (int i = 0; i < 3; ++i)
    {
        head += QStringLiteral("%1").arg(random->generate(), 8, 16,
                                         QLatin1Char('0'));
    }
    head = head.toLower();
    if (automatic)
        head.replace(0, automationorigin::noncePrefix.size(), automationorigin::noncePrefix.toString());
    return head + signature(head);
}

bool isMarked(QStringView nonce)
{
    if (nonce.size() != 32)
    {
        return false;
    }
    for (auto c : nonce)
    {
        if (!((c >= u'0' && c <= u'9') || (c >= u'a' && c <= u'f')))
        {
            return false;
        }
    }
    return nonce.sliced(24) == signature(nonce.first(24));
}

void remember(const QString &userID)
{
    Q_UNUSED(userID);
}

bool isKnown(const QString &userID)
{
    if (userID.isEmpty())
    {
        return false;
    }
    auto &k = known();
    QMutexLocker lock(&k.mutex);
    loadLocked(k);
    return k.lastSeen.contains(userID) || k.online.contains(userID);
}

QString serviceUrl()
{
    return QStringLiteral("https://mist1x-users.mist1x-users-worker.workers.dev");
}

namespace {

void fetchIds()
{
    NetworkRequest(serviceUrl() + QStringLiteral("/v1/ids"))
        .timeout(15000)
        .onSuccess([](const NetworkResult &result) {
            QSet<QString> ids;
            for (const auto &value : result.parseJson().value("ids").toArray())
            {
                const auto id = value.toString();
                if (!id.isEmpty())
                {
                    ids.insert(id);
                }
            }
            auto &k = known();
            QMutexLocker lock(&k.mutex);
            k.online = std::move(ids);
        })
        .execute();
}

// All state belongs to the GUI thread. Ignore completions and timers from
// an earlier account (including opting out while a request is in flight).
struct HelloState {
    QString uid;
    quint64 generation = 0;
    int failures = 0;
    bool inFlight = false;
    bool retryQueued = false;
    bool confirmed = false;
};

HelloState helloState;

void sayHello();

void finishHello(quint64 generation, bool success)
{
    auto &state = helloState;
    if (generation != state.generation)
        return;
    state.inFlight = false;
    if (success)
    {
        state.failures = 0;
        state.confirmed = true;
        return;
    }
    if (state.retryQueued || !QCoreApplication::instance())
        return;
    const int delay = 1000 * (1 << qMin(state.failures, 5));
    state.failures = qMin(state.failures + 1, 5);
    state.retryQueued = true;
    QTimer::singleShot(delay, QCoreApplication::instance(), [generation] {
        if (generation != helloState.generation)
            return;
        helloState.retryQueued = false;
        sayHello();
    });
}

void sendHello(quint64 generation, const QJsonObject &body, int route)
{
    const auto &state = helloState;
    if (generation != state.generation || !state.inFlight)
        return;
    // Alternate transport to the very same directory. It does not create a
    // server access application or transmit any Twitch credentials.
    const auto url = route == 0 ? serviceUrl() + QStringLiteral("/v1/hello")
        : route == 1 ? QStringLiteral("https://fast-yak-7698.a.tuna.free/client/directory")
                     : QStringLiteral("https://womanly-calm-fossa.cloudpub.ru/client/directory");
    const auto complete = [generation, body, route](bool success) {
        if (generation != helloState.generation)
            return;
        if (!success && route < 2)
            sendHello(generation, body, route + 1);
        else
            finishHello(generation, success);
    };
    NetworkRequest(url, NetworkRequestType::Post)
        .json(body)
        .hideRequestBody()
        .attribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual)
        .attribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual)
        .attribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual)
        .followRedirects(false)
        .timeout(route == 0 ? 5000 : 8000)
        .onSuccess([complete](const NetworkResult &result) {
            complete(result.parseJson().value("ok").toBool());
        })
        .onError([complete](const NetworkResult &) {
            complete(false);
        })
        .execute();
}

void sayHello()
{
    auto *app = tryGetApp();
    const auto account = app && getSettings()->mist1xShareId
                             ? app->getAccounts()->twitch.getCurrent() : nullptr;
    const auto uid = account && !account->isAnon() ? account->getUserId() : QString{};
    auto &state = helloState;
    if (state.uid != uid)
    {
        state = HelloState{uid, state.generation + 1};
    }
    if (uid.isEmpty() || state.inFlight || state.retryQueued)
        return;
    state.inFlight = true;
    // only the Twitch ID, login and version: no token
    sendHello(state.generation, QJsonObject{
        {"id", account->getUserId()},
        {"login", account->getUserName().toLower()},
        {"version", QStringLiteral(MIST1X_VERSION)},
    }, 0);
    // you have the badge yourself right away
    remember(account->getUserId());
}

}  // namespace

QString registrationStatus()
{
    if (!getSettings()->mist1xShareId)
        return uiText("Noctis directory: sharing disabled");
    if (helloState.uid.isEmpty())
        return uiText("Noctis directory: sign in to Twitch");
    if (helloState.confirmed)
        return uiText("Noctis directory: registration confirmed");
    if (helloState.failures)
        return uiText("Noctis directory: waiting for connection, retrying");
    return uiText("Noctis directory: registering");
}

void startOnline()
{
    static bool started = false;
    auto *app = tryGetApp();
    if (started || app == nullptr || QCoreApplication::instance() == nullptr)
    {
        return;
    }
    started = true;
    const auto path = QStringLiteral("/v1/badges/noctis");
    personal_badges::start({noctis::publicServerUrl(0, path), noctis::publicServerUrl(1, path)});
    sayHello();
    auto *hello = new QTimer(QCoreApplication::instance());
    QObject::connect(hello, &QTimer::timeout, [] {
        sayHello();
    });
    hello->start(HELLO_EVERY_MS);
    getSettings()->mist1xShareId.connect([](bool) { sayHello(); }, false);
    std::ignore = app->getAccounts()->twitch.currentUserChanged.connect([] {
        sayHello();
    });
}

std::optional<EmotePtr> badgeFor(const QString &userID)
{
    Q_UNUSED(userID);
    return std::nullopt;
}

void resetForTesting()
{
    auto &k = known();
    QMutexLocker lock(&k.mutex);
    k.lastSeen.clear();
    k.loaded = true;
    k.disk = false;
}

}  // namespace chatterino::mist1xmark
