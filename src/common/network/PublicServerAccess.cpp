#include "common/network/PublicServerAccess.hpp"
#include "common/network/PublicServerIntro.hpp"

#include "Application.hpp"
#include "common/Mist1XVersion.hpp"
#include "common/UiLanguage.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "singletons/Paths.hpp"
#include "singletons/Settings.hpp"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QMutex>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QPointer>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTimer>
#include <QUuid>

#include <windows.h>
#include <wincrypt.h>

#include <array>

namespace chatterino::noctis {
namespace {

QMutex leaseMutex;
std::optional<PublicServerCredential> lease;
QDeadlineTimer leaseExpiry;

std::optional<PublicServerCredential> loadCredential(const QByteArray &uid, bool create)
{
    const auto directory = getApp()->getPaths().miscDirectory;
    const auto path = QDir(directory).filePath(QStringLiteral("noctis-relay-%1.dpapi")
                                                  .arg(QString::fromLatin1(uid)));
    QLockFile lock(path + QStringLiteral(".lock"));
    if (!lock.tryLock())
        return {};
    QFile file(path);
    if (!file.exists() && create)
    {
        QByteArray random(32, '\0');
        for (auto &byte : random)
            byte = char(QRandomGenerator::system()->generate());
        auto plain = QJsonDocument(QJsonObject{
            {"id", QUuid::createUuid().toString(QUuid::WithoutBraces)},
            {"key", QString::fromLatin1(random.toBase64(QByteArray::Base64UrlEncoding |
                                                      QByteArray::OmitTrailingEquals))},
        }).toJson(QJsonDocument::Compact);
        random.fill('\0');
        DATA_BLOB input{DWORD(plain.size()), reinterpret_cast<BYTE *>(plain.data())};
        DATA_BLOB output{};
        const bool encrypted = CryptProtectData(&input, nullptr, nullptr, nullptr,
                                                nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output);
        plain.fill('\0');
        if (!encrypted)
            return {};
        QSaveFile saved(path);
        const bool written = saved.open(QIODevice::WriteOnly) &&
            saved.write(reinterpret_cast<const char *>(output.pbData), output.cbData) == output.cbData &&
            saved.commit();
        LocalFree(output.pbData);
        if (!written)
            return {};
    }
    if (!file.open(QIODevice::ReadOnly) || file.size() < 1 || file.size() > 4096)
        return {};
    auto encrypted = file.readAll();
    DATA_BLOB input{DWORD(encrypted.size()), reinterpret_cast<BYTE *>(encrypted.data())};
    DATA_BLOB output{};
    if (!CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr,
                            CRYPTPROTECT_UI_FORBIDDEN, &output))
        return {};
    QByteArray plain(reinterpret_cast<const char *>(output.pbData), output.cbData);
    SecureZeroMemory(output.pbData, output.cbData);
    LocalFree(output.pbData);
    const auto json = QJsonDocument::fromJson(plain).object();
    plain.fill('\0');
    const auto id = json.value("id").toString();
    const auto key = json.value("key").toString();
    static const QRegularExpression keyPattern(QStringLiteral("\\A[A-Za-z0-9_-]{43}\\z"));
    if (QUuid(id).isNull() || QUuid(id).toString(QUuid::WithoutBraces) != id ||
        !keyPattern.match(key).hasMatch())
        return {};
    return PublicServerCredential{id.toLatin1(), key.toLatin1(), uid, 0};
}

class PublicAccess : public QObject
{
public:
    explicit PublicAccess(QObject *parent)
        : QObject(parent)
    {
        this->manager_.setProxy(QNetworkProxy::NoProxy);
        this->timer_.setInterval(25000);
        QObject::connect(&this->timer_, &QTimer::timeout, this, [this] {
            this->update(false);
        });
        this->connection_ = getApp()->getAccounts()->twitch.currentUserChanged.connect([this] {
            this->update(false);
        });
        getSettings()->mist1xShareId.connect([guard = QPointer<PublicAccess>(this)](bool) {
            if (guard)
                guard->update(false);
        }, false);
        this->timer_.start();
        this->update(false);
    }

    void update(bool interactive)
    {
        const auto account = getApp()->getAccounts()->twitch.getCurrent();
        auto uid = getSettings()->mist1xShareId && account && !account->isAnon()
                       ? account->getUserId().toLatin1() : QByteArray{};
        static const QRegularExpression uidPattern(QStringLiteral("\\A[1-9][0-9]{0,19}\\z"));
        if (!uidPattern.match(QString::fromLatin1(uid)).hasMatch())
            uid.clear();
        if (uid != this->uid_)
        {
            ++this->generation_;
            {
                QMutexLocker guard(&leaseMutex);
                lease.reset();
            }
            if (auto oldReply = this->reply_)
            {
                this->reply_.clear();
                oldReply->abort();
            }
            if (this->credential_)
            {
                auto *logout = this->send(QStringLiteral("/client/logout"), *this->credential_, this->lastRoute_);
                QObject::connect(logout, &QNetworkReply::finished, logout, &QObject::deleteLater);
            }
            this->uid_ = uid;
            this->credential_.reset();
            this->status_ = QStringLiteral("request");
            this->requestCode_.clear();
            this->requestClicked_ = false;
        }
        if (uid.isEmpty())
        {
            this->status_ = getSettings()->mist1xShareId ? QStringLiteral("sign_in")
                                                        : QStringLiteral("participation");
            return;
        }
        this->login_ = account->getUserName().toLatin1();
        if (this->reply_)
        {
            this->requestClicked_ |= interactive;
            return;
        }
        if (!this->credential_)
            this->credential_ = loadCredential(uid, interactive);
        if (!this->credential_)
        {
            this->status_ = interactive ? QStringLiteral("unavailable") : QStringLiteral("request");
            return;
        }
        this->credential_->generation = this->generation_;
        this->query(interactive, false, 0);
    }

    QString status() const
    {
        return this->status_;
    }

    QString requestCode() const
    {
        return this->requestCode_;
    }

private:
    QNetworkReply *send(const QString &path, const PublicServerCredential &credential, int route)
    {
        QNetworkRequest request(publicServerUrl(route, path));
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
        request.setTransferTimeout(4500);
        request.setRawHeader("X-Noctis-Client", credential.id);
        request.setRawHeader("X-Noctis-Key", credential.key);
        request.setRawHeader("X-Noctis-Twitch", credential.twitchId);
        request.setRawHeader("X-Noctis-Version", MIST1X_VERSION);
        if (path == QStringLiteral("/client/start"))
            request.setRawHeader("X-Noctis-Login", this->login_);
        auto *reply = this->manager_.post(request, QByteArray{});
        QObject::connect(reply, &QNetworkReply::readyRead, reply, [reply] {
            if (reply->bytesAvailable() > 8192)
                reply->abort();
        });
        return reply;
    }

    void query(bool interactive, bool application, int route)
    {
        const auto generation = this->generation_;
        auto *reply = this->send(application ? QStringLiteral("/client/start") : QStringLiteral("/client/status"),
                                 *this->credential_, route);
        this->reply_ = reply;
        QObject::connect(reply, &QNetworkReply::finished, this, [this, reply, generation, interactive, application, route] {
            reply->deleteLater();
            if (this->reply_ == reply)
                this->reply_ = nullptr;
            if (generation != this->generation_)
                return;
            const bool recognized = reply->rawHeader("X-Noctis-Relay") == "1";
            const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const auto result = QJsonDocument::fromJson(reply->readAll()).object();
            QString status = recognized ? result["status"].toString() : QString{};
            if (recognized && code == 429 && status.isEmpty())
                status = QStringLiteral("busy");
            if ((status == QStringLiteral("approved") || status == QStringLiteral("pending")) &&
                (code != 200 || reply->error() != QNetworkReply::NoError))
                status.clear();
            if (status.isEmpty() && route == 0)
            {
                this->query(interactive, application, 1);
                return;
            }
            const bool clicked = interactive || this->requestClicked_;
            this->requestClicked_ = false;
            if (!status.isEmpty())
                this->lastRoute_ = route;
            if (!application && status == QStringLiteral("request") && clicked)
            {
                this->query(false, true, route);
                return;
            }
            if (application && status == QStringLiteral("approved"))
            {
                // A repeated request for an already-approved installation must
                // still obtain a current session through the status endpoint.
                this->query(false, false, route);
                return;
            }
            {
                QMutexLocker guard(&leaseMutex);
                if (status == QStringLiteral("approved"))
                {
                    lease = this->credential_;
                    leaseExpiry = QDeadlineTimer(65000);
                }
                else
                    lease.reset();
            }
            this->status_ = status.isEmpty() || status == QStringLiteral("verify") ? QStringLiteral("unavailable") : status;
            this->requestCode_.clear();
            if (status == QStringLiteral("pending"))
            {
                const auto requestCode = result["code"].toString();
                static const QRegularExpression codePattern(QStringLiteral("\\A[0-9A-F]{8}\\z"));
                if (codePattern.match(requestCode).hasMatch())
                    this->requestCode_ = requestCode;
            }
        });
    }

    QNetworkAccessManager manager_;
    QTimer timer_;
    QPointer<QNetworkReply> reply_;
    boost::signals2::scoped_connection connection_;
    std::optional<PublicServerCredential> credential_;
    QByteArray uid_;
    QByteArray login_;
    quint64 generation_ = 0;
    int lastRoute_ = 0;
    bool requestClicked_ = false;
    QString status_ = QStringLiteral("request");
    QString requestCode_;
};

PublicAccess *controller = nullptr;

}  // namespace

void startPublicServerAccess()
{
    if (!controller)
        controller = new PublicAccess(QCoreApplication::instance());
}

void requestPublicServerAccess()
{
    startPublicServerAccess();
    controller->update(true);
}

bool hasPublicServerRequest()
{
    QStringList uids;
    for (const auto &account : *getApp()->getAccounts()->twitch.accounts.readOnly())
    {
        if (account && !account->isAnon())
            uids.append(account->getUserId());
    }
    return hasPublicServerRequestState(getApp()->getPaths().miscDirectory, uids);
}

QString publicServerStatus()
{
    const auto status = controller ? controller->status() : QStringLiteral("request");
    if (status == QStringLiteral("approved"))
        return uiText("Noctis Server connected");
    if (status == QStringLiteral("sign_in"))
        return uiText("Sign in to Twitch in Chatterino first.");
    if (status == QStringLiteral("participation"))
        return uiText("Noctis Server requires participation in the Noctis users list.");
    if (status == QStringLiteral("not_listed"))
        return uiText("Your account is not in the Noctis users list yet. Try again later.");
    if (status == QStringLiteral("pending"))
    {
        const auto code = controller->requestCode();
        return code.isEmpty() ? uiText("Waiting for the server administrator to approve access.")
                              : uiText("Waiting for the server administrator to approve access. Application code: %1").arg(code);
    }
    if (status == QStringLiteral("rejected") || status == QStringLiteral("blocked") || status == QStringLiteral("denied"))
        return uiText("Noctis Server access is unavailable for this account.");
    if (status == QStringLiteral("unavailable") || status == QStringLiteral("busy"))
        return uiText("Noctis Server is temporarily unavailable.");
    return uiText("Request access to Noctis Server. Approval is manual.");
}

std::optional<PublicServerCredential> publicServerCredential()
{
    QMutexLocker guard(&leaseMutex);
    return leaseExpiry.hasExpired() ? std::nullopt : lease;
}

QUrl publicServerUrl(int route, const QString &path)
{
    static const std::array hosts{QStringLiteral("fast-yak-7698.a.tuna.free"),
                                  QStringLiteral("womanly-calm-fossa.cloudpub.ru")};
    QUrl url;
    url.setScheme(QStringLiteral("https"));
    url.setHost(hosts.at(route));
    url.setPath(path);
    return url;
}

}  // namespace chatterino::noctis
