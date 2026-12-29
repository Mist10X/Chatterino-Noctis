// SPDX-License-Identifier: MIT
#pragma once
#include "Application.hpp"
#include "common/UiLanguage.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "providers/twitch/TwitchChannel.hpp"
#include "singletons/Fonts.hpp"
#include "singletons/Settings.hpp"
#include "widgets/dialogs/MoltorinoDialogTheme.hpp"
#include "widgets/dialogs/NoctisDialogHeader.hpp"
#include "widgets/dialogs/FollowTransfer.hpp"
#include <QCheckBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QTimer>
#include <QUrlQuery>
#include <QVBoxLayout>
#include <boost/signals2.hpp>
#include <functional>
#include <memory>
#include <utility>
#include "common/network/PublicServerAccess.hpp"
#include <QSet>
#include <QElapsedTimer>
namespace chatterino::snapshot {

inline QString text(const char *en, const char *ru)
{
    return QString::fromUtf8(activeUiLanguage() == u"ru" ? ru : en);
}

inline QNetworkRequest request(const QUrl &url)
{
    QNetworkRequest req(url);
    req.setTransferTimeout(15000);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
    req.setAttribute(QNetworkRequest::CookieLoadControlAttribute,QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CookieSaveControlAttribute,QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CacheSaveControlAttribute,false);
    req.setAttribute(QNetworkRequest::AuthenticationReuseAttribute,QNetworkRequest::Manual);
    return req;
}

inline QString title()
{
    return text("Follower snapshot", "Снимок фолловеров");
}

// The channel and the current account are pinned only during a transfer or
// while the form is open. No OAuth token or invitation is saved to disk.
struct Source {
    QString room;
    QString user;
    QString client;
    std::function<bool(bool)> allowed;
    std::function<QString()> token;
};

class Panel : public QDialog
{
protected:
    QVBoxLayout *box = new QVBoxLayout(this);
    QLineEdit *code = new QLineEdit(this);
    QLabel *status = new QLabel(this);
    QLabel *label(const QString &value)
    {
        auto *l = new QLabel(value,this);
        l->setTextFormat(Qt::PlainText);
        l->setWordWrap(true);
        box->addWidget(l);
        return l;
    }
    QPushButton *button(const QString &value)
    {
        auto *b = new QPushButton(value,this);
        b->setAutoDefault(false);
        box->addWidget(b);
        return b;
    }
    void finishLayout()
    {
        status->setTextFormat(Qt::PlainText);
        status->setWordWrap(true);
        status->setFont(getApp()->getFonts()->getFont(
            FontStyle::UiMediumBold, std::max(1.F, getSettings()->getClampedUiScale())));
        installMoltorinoDialogTheme(this,[this] { setStyleSheet(moltorinoDialogStyleSheet()); });
        widgets::installDialogHeader(*this);
        adjustSize();
    }
public:
    Panel(QWidget *parent, const QString &name)
        : QDialog(parent, Qt::Window | Qt::CustomizeWindowHint)
    {
        setAttribute(Qt::WA_DeleteOnClose);
        setFont(getApp()->getFonts()->getFont(FontStyle::UiTabs,
            std::max(1.F,getSettings()->getClampedUiScale())));
        setWindowTitle(title()+" · "+name);
        box->setContentsMargins(16,16,16,16);
        box->setSpacing(10);
        setMinimumWidth(std::min(680,std::max(440, fontMetrics().averageCharWidth()*58)));
        code->setMaxLength(32);
    }
};
// One application-owned transfer. The window is a disposable observer:
// neither queued work nor replies reference a QWidget.
class Session final : public QObject
{
    std::unique_ptr<QNetworkAccessManager> net;
    std::function<std::optional<noctis::PublicServerCredential>()> credential;
    Source source;
    QString invitation;
    QString message;
    QSet<QNetworkReply *> active;
    QElapsedTimer sinceRequest;
    int recommendedMs = minPageMs;
    QElapsedTimer sinceUpload;
    QTimer deadline;
    QTimer permissionCheck;
    Transfer transfer;
    bool busy = false, deleting = false;
    bool pageQueued = false, uploadQueued = false;
    int generation = 0;
    boost::signals2::scoped_connection accountChanged;
    using Callback = std::function<void(QJsonObject)>;

    void update(QString value)
    {
        message = std::move(value);
        changed();
    }

    void interrupt()
    {
        ++generation;
        busy = deleting = pageQueued = uploadQueued = false;
        deadline.stop();
        permissionCheck.stop();
        transfer = Transfer{};
        invitation.clear();
        source.allowed = {};
        source.token = {};
        const auto replies = std::exchange(active, QSet<QNetworkReply *>{});
        for (auto *r : replies) r->abort();
    }

    void stop(QString value)
    {
        interrupt();
        update(std::move(value));
    }

    void checkPermissions()
    {
        if (busy && !source.allowed(deleting))
            stop(text("Account or rights changed. Transfer stopped.",
                      "Аккаунт или права изменились. Передача остановлена."));
    }

    void retry(const QUrl &url, const QByteArray &body, const Callback &next,
               int attempt, qint64 wait = 0)
    {
        wait = std::max<qint64>(wait, std::min(60, 1 << std::min(attempt, 6)));
        wait = std::min<qint64>(wait, maxDurationSeconds);
        update(text("Saved %1 · retrying in %2 s","Сохранено %1 · повтор через %2 с")
                        .arg(transfer.count()).arg(wait));
        QTimer::singleShot(int(wait * 1000), Qt::PreciseTimer, this,
            [this,url,body,next,attempt,g=generation] {
                if (g != generation) return;
                const auto target = body.isEmpty() ? url :
                    noctis::publicServerUrl((attempt+1)%2, url.path());
                send(target, body, next, attempt+1);
            });
    }

    void send(const QUrl &url, const QByteArray &body, const Callback &next, int attempt = 0)
    {
        checkPermissions();
        if (!busy) return;
        const bool twitch = body.isEmpty();
        const bool helix = twitch && url.host() == "api.twitch.tv";
        auto req = request(url);
        if (!twitch)
        {
            const auto cred = credential();
            if (!cred) return retry(url,body,next,attempt);
            if (cred->twitchId != source.user.toLatin1())
                return stop(text("Connect this account to Noctis Server.",
                                 "Подключи этот аккаунт к Noctis Server."));
            req.setRawHeader("X-Noctis-Client",cred->id);
            req.setRawHeader("X-Noctis-Key",cred->key);
            req.setRawHeader("X-Noctis-Twitch",cred->twitchId);
            req.setHeader(QNetworkRequest::ContentTypeHeader,"application/json");
        }
        else
        {
            req.setRawHeader("Authorization",(helix ? QByteArray("Bearer ") : QByteArray("OAuth ")) +
                             source.token().toUtf8());
            if (helix)
            {
                req.setRawHeader("Client-Id",source.client.toUtf8());
                sinceRequest.start();
            }
        }
        auto *r = twitch ? net->get(req) : net->post(req,body);
        active.insert(r);
        connect(r,&QNetworkReply::finished,this,[this,r,body,url,next,attempt,twitch,helix]{
            r->deleteLater();
            if (!active.remove(r) || !busy) return;
            checkPermissions();
            if (!busy) return;
            const auto http = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const auto doc = QJsonDocument::fromJson(r->read(1024*256));
            const auto reset = r->rawHeader("Ratelimit-Reset").toLongLong() -
                               QDateTime::currentSecsSinceEpoch();
            if (!http || http == 408 || http == 429 || http >= 500 ||
                (http == 200 && (r->error()!=QNetworkReply::NoError || !doc.isObject())) ||
                (!twitch && http == 403 && !doc.isObject() && !deleting))
            {
                const auto wait = std::max<qint64>(r->rawHeader("Retry-After").toLongLong(),
                                                   http == 429 ? reset+1 : 0);
                return retry(url,body,next,attempt,wait);
            }
            if (http == 409 && doc.object().value("error").toString() == "incomplete")
            {
                const auto check = doc.object().value("comparison").toObject();
                const auto reason = check.value("reason").toString();
                if (reason == "short" || reason == "excess")
                    return stop(text("Large difference · counted %1, Twitch %2. Retry with the same code.",
                                     "Большое расхождение · насчитано %1, у Twitch %2. Повтори с тем же кодом.")
                                    .arg(check.value("expected").toInteger()).arg(check.value("observed").toInteger()));
                if (reason == "conflict")
                    return stop(text("Follow dates disagree. Retry with the same code.",
                                     "Даты фоллова расходятся. Повтори с тем же кодом."));
                if (reason == "correction" || reason == "count")
                    return stop(text("Server records could not be verified. Contact the owner.",
                                     "Не удалось проверить записи на сервере. Сообщи владельцу."));
                return stop(text("Verification failed. The snapshot was not published. Retry with the same code.",
                                 "Сверка не прошла. Снимок не открыт для чтения. Повтори с тем же кодом."));
            }
            if (http != 200)
                return stop((twitch ? text("Twitch · check permissions and sign-in",
                                           "Twitch · проверь права и авторизацию")
                                    : text("Noctis · check code, channel and time limit",
                                           "Noctis · проверь код, канал и срок выгрузки")) +
                            " ("+QString::number(http)+")");
            if (helix)
            {
                bool ok = false;
                const int left = r->rawHeader("Ratelimit-Remaining").toInt(&ok);
                recommendedMs = pageDelayMs(ok ? left : -1, reset);
            }
            next(doc.object());
        });
    }

    void post(QJsonObject obj, const Callback &next)
    {
        obj.insert("room",source.room);
        if (!deleting) obj.insert("code",invitation);
        const auto body = QJsonDocument(obj).toJson(QJsonDocument::Compact);
        if (body.size() >= 16384)
            return stop(text("Packet too large. Transfer paused.","Пакет слишком большой. Передача приостановлена."));
        send(noctis::publicServerUrl(0,"/client/follow-snapshot"),body,next);
    }

    void onState(const QJsonObject &s, bool opening)
    {
        if (!(opening ? transfer.open(s) : transfer.acknowledge(s)))
            return stop(text("Invalid acknowledgement. Resume with the same code.",
                             "Подтверждение некорректно. Продолжи с тем же кодом."));
        if (transfer.review())
            return stop(text("Saved for recheck · %1 IDs, Twitch %2. Resume with this code or request a new one after expiry.",
                             "Сохранено для досверки · %1 ID, у Twitch %2. Продолжи с тем же кодом. Если срок истёк, запроси новый.")
                            .arg(transfer.count()).arg(transfer.total()));
        if (transfer.done())
        {
            return stop(text("Complete · %1 unique followers · Twitch total %2",
                             "Готово · уникальных фолловеров %1 · у Twitch %2")
                            .arg(transfer.count()).arg(transfer.total()));
        }
        const int remaining = s.value("remaining").toInt(-1);
        if (remaining <= 0 || remaining > maxDurationSeconds)
            return stop(text("Check the transfer deadline with the owner.",
                             "Уточни срок выгрузки у владельца."));
        if (remaining*1000 < deadline.remainingTime())
            deadline.start(remaining*1000);
        const auto progress = transfer.scanning()
            ? text("Saved %1 of %2", "Сохранено %1 из %2").arg(transfer.count())
                .arg(transfer.total() < 0 ? QStringLiteral("…") : QString::number(transfer.total()))
            : text("Verifying · saved %1", "Сверяем данные · сохранено %1").arg(transfer.count());
        update(progress + text(" · %1 min until deadline"," · до конца срока %1 мин").arg((remaining+59)/60));
        pump();
    }

    // The upload retains its exact serialized bytes for retries. Only the server
    // acknowledgement advances the committed cursor. Prefetch stays bounded.
    void pump()
    {
        if (!busy) return;
        if (transfer.canSend() && !uploadQueued)
        {
            uploadQueued = true;
            const auto delay = sinceUpload.isValid() ? std::max<qint64>(0, minBatchMs-sinceUpload.elapsed()) : 0;
            QTimer::singleShot(int(delay),Qt::PreciseTimer,this,[this,g=generation]{
                if (g != generation) return;
                uploadQueued = false;
                sinceUpload.start();
                post(transfer.beginPacket(),[this](QJsonObject state){ onState(state,false); });
            });
        }
        if (transfer.canRead() && !pageQueued)
        {
            pageQueued = true;
            const auto delay = sinceRequest.isValid() ?
                std::max<qint64>(0, recommendedMs-sinceRequest.elapsed()) : 0;
            QTimer::singleShot(int(delay),Qt::PreciseTimer,this,[this,g=generation]{
                if (g != generation) return;
                pageQueued = false;
                QUrl url("https://api.twitch.tv/helix/channels/followers");
                url.setQuery(transfer.beginRead(source.room));
                send(url,{},[this](QJsonObject obj){
                    if (!transfer.consume(obj))
                        return stop(text("Invalid Twitch page. Resume with the same code.",
                                         "Не удалось проверить страницу Twitch. Продолжи с тем же кодом."));
                    pump();
                });
            });
        }
    }

public:
    boost::signals2::signal<void()> changed;

    Session(QObject *parent, std::unique_ptr<QNetworkAccessManager> network,
            std::function<std::optional<noctis::PublicServerCredential>()> credentials)
        : QObject(parent)
        , net(std::move(network))
        , credential(std::move(credentials))
    {
        net->setProxy(QNetworkProxy::NoProxy);
        deadline.setSingleShot(true);
        deadline.setTimerType(Qt::PreciseTimer);
        connect(&deadline,&QTimer::timeout,this,[this]{
            stop(deleting ? text("Deletion not confirmed.","Удаление не подтверждено.") :
                text("Time limit reached. Check the status with the owner.",
                     "Время вышло. Уточни статус у владельца."));
        });
        // Also check during network backoff when there are no replies.
        permissionCheck.setInterval(1000);
        connect(&permissionCheck, &QTimer::timeout, this, &Session::checkPermissions);
        connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit,
                this, &Session::interrupt);
    }

    ~Session() override
    {
        interrupt();
    }

    static Session &shared()
    {
        static auto *session = [] {
            auto *job = new Session(QCoreApplication::instance(),
                std::make_unique<QNetworkAccessManager>(), noctis::publicServerCredential);
            job->accountChanged = getApp()->getAccounts()->twitch.currentUserChanged.connect(
                [job] { job->checkPermissions(); });
            return job;
        }();
        return *session;
    }

    bool activeFor(const QString &room, const QString &user) const
    {
        return busy && source.room == room && source.user == user;
    }

    bool running() const { return busy; }
    bool revoking() const { return deleting; }

    std::pair<int, int> progressFor(const Source &target) const
    {
        if (!activeFor(target.room, target.user) || !transfer.scanning() || transfer.total() <= 0)
            return {};
        return {transfer.count(), transfer.total()};
    }

    QString statusFor(const Source &target) const
    {
        if (source.room == target.room && source.user == target.user)
            return message;
        if (busy)
            return text("Another transfer is in progress.", "Уже идёт другая выгрузка.");
        return {};
    }

    bool begin(const Source &target, const QString &code, bool consented)
    {
        if (busy || !consented || code.size()!=32 || !target.allowed(false))
            return false;
        source = target;
        invitation = code;
        busy = true;
        permissionCheck.start();
        deadline.start(maxDurationSeconds*1000);
        update(text("Checking Twitch permissions…","Проверяем права Twitch…"));
        send(QUrl("https://id.twitch.tv/oauth2/validate"),{},[this](QJsonObject obj){
            if (obj.value("user_id").toString()!=source.user ||
                obj.value("client_id").toString()!=source.client ||
                !obj.value("scopes").toArray().contains("moderator:read:followers"))
                return stop(text("Sign in again with follower access.","Войди заново с правом просмотра фолловеров."));
            post({{"op","open2"},{"consent","owner-private-v1"}},
                 [this](QJsonObject state){ onState(state,true); });
        });
        return true;
    }

    void pause(const Source &target)
    {
        if (!deleting && activeFor(target.room, target.user))
            stop(text("Paused · saved %1. Use the same code and confirm consent to resume.",
                      "Пауза · сохранено %1. Для продолжения нужен тот же код и согласие.")
                     .arg(transfer.count()));
    }

    void revoke(const Source &target)
    {
        if (busy || !target.allowed(true)) return;
        source = target;
        deleting = busy = true;
        permissionCheck.start();
        deadline.start(60000);
        update(text("Deleting…","Удаляем…"));
        post({{"op","revoke"}},[this](QJsonObject){
            stop(text("Snapshot deleted.","Снимок удалён."));
        });
    }
};

class Dialog final : public Panel
{
    Session &session;
    Source target;
    QLabel *details;
    QLabel *terms;
    QLabel *backgroundHint;
    QProgressBar *progress;
    QCheckBox *consent;
    QPushButton *start;
    QPushButton *cancel;
    bool confirming = false;
    bool wasRunning = false;
    boost::signals2::scoped_connection observer;
    boost::signals2::scoped_connection accountChanged;

    void refresh()
    {
        const bool mine = session.activeFor(target.room, target.user);
        const bool uploading = mine && !session.revoking();
        const bool busy = session.running();
        const auto [saved, total] = session.progressFor(target);
        const bool showProgress = total > 0;
        const bool changedLayout = wasRunning != busy || progress->isHidden() != !showProgress;
        status->setText(session.statusFor(target));
        status->setVisible(!status->text().isEmpty());
        progress->setVisible(showProgress);
        if (showProgress)
        {
            progress->setRange(0, total);
            progress->setValue(std::min(saved, total));
        }
        details->setVisible(!mine);
        terms->setVisible(!mine);
        backgroundHint->setVisible(uploading);
        if (wasRunning && !busy)
            consent->setChecked(false);
        wasRunning = busy;
        confirming = false;
        code->setVisible(!mine);
        code->setEnabled(!busy);
        consent->setVisible(!mine);
        consent->setEnabled(!busy);
        cancel->setVisible(!mine);
        cancel->setEnabled(!busy);
        cancel->setText(text("Delete my snapshot","Удалить мой снимок"));
        start->setEnabled(!busy || uploading);
        start->setText(uploading ? text("Pause","Приостановить")
                                   : text("Start or resume","Начать или продолжить"));
        if (isVisible() && changedLayout)
            adjustSize();
    }

public:
    Dialog(QWidget *parent, const QString &name, Source source, Session &job)
        : Panel(parent,name)
        , session(job)
        , target(std::move(source))
    {
        details = label(text("One-time export of ALL current followers of %1. Noctis Server receives the channel ID, follower IDs and follow dates. Mist1X_X can view dates privately in Owner until deletion, even without moderator rights. No Twitch token is sent to Noctis.",
                   "Разовая передача ВСЕХ текущих фолловеров канала %1. Noctis Server получит ID канала, ID фолловеров и даты фоллова. До удаления даты доступны Mist1X_X в Owner даже без прав модератора. Токен Twitch на сервер Noctis не отправляется.").arg(name));
        terms = label(text("Closing this panel keeps the transfer running. Resume with the same account and code within 3 hours of starting. Incomplete uploads expire. With a small difference, the snapshot stays until deletion for rechecking. Only verified dates are available to Owner.",
                   "При закрытии окна выгрузка продолжится. На неё есть 3 часа с запуска. Для продолжения нужны тот же аккаунт и код. Незавершённые данные удалятся по истечении срока. При малом расхождении снимок сохранится до удаления для досверки. Owner получит доступ только после сверки."));
        code->setPlaceholderText(text("Transfer code from Mist1X_X","Код выгрузки от Mist1X_X"));
        box->addWidget(code);
        consent=new QCheckBox(text("I authorize this one-time transfer","Согласен на эту разовую передачу"),this);
        box->addWidget(consent);
        status->setObjectName("SnapshotProgress");
        box->addWidget(status);
        progress = new QProgressBar(this);
        progress->setTextVisible(false);
        progress->setFixedHeight(6);
        progress->setStyleSheet(QStringLiteral(
            "QProgressBar {border:none; border-radius:3px; background:palette(mid);}"
            "QProgressBar::chunk {border-radius:3px; background:palette(link);}"));
        box->addWidget(progress);
        backgroundHint = label(text(
            "You can close this panel. Keep Noctis running and reopen the panel to check progress. Connection retries are automatic.",
            "Окно можно закрыть. Пока Noctis запущен, выгрузка идёт в фоне. При обрыве связи повторим запрос автоматически."));
        start=button(text("Start or resume","Начать или продолжить"));
        start->setMinimumHeight(std::max(28, fontMetrics().height()+12));
        start->setObjectName("SnapshotStart");
        cancel=button(text("Delete my snapshot","Удалить мой снимок"));
        cancel->setMinimumHeight(start->minimumHeight());
        cancel->setObjectName("SnapshotDelete");
        connect(start,&QPushButton::clicked,this,[this]{
            if (session.running())
                return session.pause(target);
            if (!consent->isChecked() || code->text().trimmed().size()!=32)
            {
                status->show();
                return status->setText(text("Enter a code and confirm consent.","Введи код и подтверди согласие."));
            }
            if (!session.begin(target, code->text().trimmed(), consent->isChecked()))
            {
                status->show();
                status->setText(text("Check account and permissions.","Проверь аккаунт и права."));
            }
        });
        connect(cancel,&QPushButton::clicked,this,[this]{
            if (!confirming)
            {
                confirming = true;
                cancel->setText(text("Confirm deletion","Подтвердить удаление"));
                return;
            }
            session.revoke(target);
        });
        observer = session.changed.connect([this]{ refresh(); });
        refresh();
        finishLayout();
    }

    static void openFor(QWidget *parent, const std::shared_ptr<TwitchChannel> &channel)
    {
        auto &accounts = getApp()->getAccounts()->twitch;
        const auto actor = accounts.getCurrent();
        if (!actor || actor->isAnon() || channel->roomId().isEmpty() ||
            !channel->hasModRights() || getApp()->isTest() || isAppAboutToQuit())
            return;
        auto &job = Session::shared();
        const auto room = channel->roomId();
        if (!job.activeFor(room, actor->getUserId()) && !noctis::publicServerCredential())
            return;
        Source source{
            room, actor->getUserId(), actor->getOAuthClient(),
            [channel, actor, room](bool deleting) {
                return !isAppAboutToQuit() && !actor->isAnon() &&
                    actor == getApp()->getAccounts()->twitch.getCurrent() &&
                    channel->roomId() == room && (deleting || channel->hasModRights());
            },
            [actor] { return actor->getOAuthToken(); },
        };
        auto *panel = new Dialog(parent, channel->getName(), std::move(source), job);
        panel->accountChanged = accounts.currentUserChanged.connect([panel,actor] {
            if (actor != getApp()->getAccounts()->twitch.getCurrent())
                panel->reject();
        });
        panel->show();
    }
};
} // namespace chatterino::snapshot
