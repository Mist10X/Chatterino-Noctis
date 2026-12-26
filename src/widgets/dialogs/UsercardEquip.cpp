// SPDX-License-Identifier: MIT
#include "widgets/dialogs/UsercardEquip.hpp"

#include "Application.hpp"
#include "common/UiLanguage.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "providers/twitch/TwitchAccount.hpp"

#include <algorithm>
#include <utility>
#include <QDialog>
#include <QDir>
#include <QJsonDocument>
#include <QLabel>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrlQuery>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#ifdef NOCTIS_WEBVIEW_EQUIP
#    include <Windows.h>
#    include <wrl.h>
#    include <WebView2.h>
#endif

namespace chatterino::equip7tv {

QString currentID()
{
    auto account = getApp()->getAccounts()->twitch.getCurrent();
    return account && !account->isAnon() ? account->getUserId() : QString{};
}

#ifdef NOCTIS_WEBVIEW_EQUIP
namespace {
using namespace Microsoft::WRL;

constexpr auto endpoint = "https://api.7tv.app/v4/gql";
constexpr auto login = L"https://api.7tv.app/v3/auth?platform=twitch";

QString tr7(const char *ru, const char *en)
{
    return QString::fromUtf8(activeUiLanguage() == u"ru" ? ru : en);
}

// Only accept the result of our own interactive 7TV login. The 7TV API
// rejects cookie auth on native POSTs. Keep a verified bearer in this
// process only, scoped to one linked pair, never in the settings or logs.
struct Login {
    QString twitchID;
    QString profileID;
    QByteArray bearer;
};
Login verified;

class Session final : public QDialog
{
public:
    Session(QWidget *parent, Change change, Pin pin, Done done)
        : QDialog(parent->window())
        , change_(std::move(change))
        , pin_(std::move(pin))
        , done_(std::move(done))
    {
        setWindowTitle(tr7("Вход в 7TV · Chatterino Noctis", "Sign in to 7TV · Chatterino Noctis"));
        setWindowModality(Qt::WindowModal);
        setFont(parent->font());
        setAttribute(Qt::WA_QuitOnClose, false);
        auto *layout = new QVBoxLayout(this);
        label_ = new QLabel(this);
        label_->setWordWrap(true);
        label_->setTextFormat(Qt::PlainText);
        layout->addWidget(label_);
        host_ = new QWidget(this);
        host_->setAttribute(Qt::WA_NativeWindow);
        host_->installEventFilter(this);
        layout->addWidget(host_, 1);
        switchUser_ = new QPushButton(tr7("Войти в другой аккаунт", "Sign in with another account"), this);
        switchUser_->setCursor(Qt::PointingHandCursor);
        switchUser_->hide();
        layout->addWidget(switchUser_);
        connect(switchUser_, &QPushButton::clicked, this, [this] {
            if (phase_ != Phase::Mismatch || !sameAccount())
                return;
            ComPtr<ICoreWebView2CookieManager> cookies;
            if (FAILED(web_->get_CookieManager(&cookies)) ||
                FAILED(cookies->DeleteAllCookies()))
                return finish(Result::Unavailable);
            bearer_.clear();
            signIn();
        });
        timer_.setSingleShot(true);
        connect(&timer_, &QTimer::timeout, this, [this] {
            finish(phase_ == Phase::Write ? Result::Unconfirmed : Result::Unavailable);
        });
        connect(this, &QDialog::rejected, this, [this] {
            finish(phase_ == Phase::Write ? Result::Unconfirmed : Result::Cancelled);
        });
        holder_.managedConnect(getApp()->getAccounts()->twitch.currentUserAboutToChange,
            [this](const auto &oldAccount, const auto &newAccount) {
                if (oldAccount != newAccount)
                    finish(phase_ == Phase::Write ? Result::Unconfirmed : Result::Cancelled);
            });
    }

    ~Session() override
    {
        if (controller_)
            controller_->Close();
    }

    void start()
    {
        if (!sameAccount())
            return;
        if (verified.twitchID == change_.twitchID &&
            verified.profileID == change_.profileID && !verified.bearer.isEmpty())
        {
            bearer_ = verified.bearer;
            return post(false);
        }
        beginLogin();
    }

private:
    void beginLogin()
    {
        if (!sameAccount())
            return;
        if (web_)
            return signIn();
        phase_ = Phase::Start;
        timer_.start(20000);
        const auto root = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
        if (root.isEmpty() || !change_.twitchID.toULongLong())
            return finish(Result::Unavailable);
        const auto folder = QDir::toNativeSeparators(root + "/Noctis/7TV/" + change_.twitchID);
        const auto hwnd = reinterpret_cast<HWND>(host_->winId());
        const auto hr = CreateCoreWebView2EnvironmentWithOptions(nullptr,
            folder.toStdWString().c_str(), nullptr,
            Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
                [self = QPointer<Session>(this), hwnd](HRESULT result, ICoreWebView2Environment *env) -> HRESULT {
                    if (!self || !self->done_)
                        return S_OK;
                    if (FAILED(result) || !env ||
                        FAILED(env->CreateCoreWebView2Controller(hwnd,
                            Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                            [self](HRESULT status, ICoreWebView2Controller *controller) -> HRESULT {
                                if (self && self->done_)
                                {
                                    if (FAILED(status) || !controller)
                                        self->finish(Result::Unavailable);
                                    else
                                        self->init(controller);
                                }
                                return S_OK;
                            }).Get())))
                        self->finish(Result::Unavailable);
                    return S_OK;
                }).Get());
        if (FAILED(hr))
            finish(Result::Unavailable);
    }

    enum class Phase { Start, Check, Login, Mismatch, Write, End };
    Phase phase_ = Phase::Start;
    Change change_;
    Pin pin_;
    Done done_;
    QWidget *host_;
    QLabel *label_;
    QPushButton *switchUser_;
    QTimer timer_;
    pajlada::Signals::SignalHolder holder_;
    bool pinned_ = false;
    bool loginAttempted_ = false;
    QByteArray bearer_;
    QNetworkAccessManager *api_ = nullptr;
    bool awaitingRedirect_ = false;
    ComPtr<ICoreWebView2Controller> controller_;
    ComPtr<ICoreWebView2_2> web_;

    bool sameAccount()
    {
        if (!done_)
            return false;
        if (currentID() == change_.twitchID)
            return true;
        finish(Result::WrongAccount);
        return false;
    }

    void finish(Result result)
    {
        if (!done_)
            return;
        timer_.stop();
        phase_ = Phase::End;
        auto callback = std::exchange(done_, Done{});
        // Never destroy the WebView inside one of its COM callbacks.
        QTimer::singleShot(0, this, [this, callback = std::move(callback), result] {
            hide();
            if (pinned_)
                pin_(false);
            deleteLater();
            callback(result);
        });
    }

    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched == host_ && event->type() == QEvent::Resize)
            fit();
        return QDialog::eventFilter(watched, event);
    }
    void fit()
    {
        if (controller_)
        {
            RECT rect{};
            GetClientRect(reinterpret_cast<HWND>(host_->winId()), &rect);
            controller_->put_Bounds(rect);
        }
    }

    void init(ICoreWebView2Controller *controller)
    {
        controller_ = controller;
        controller_->put_IsVisible(FALSE);
        ComPtr<ICoreWebView2> core;
        if (FAILED(controller->get_CoreWebView2(&core)) || !core || FAILED(core.As(&web_)))
            return finish(Result::Unavailable);
        ComPtr<ICoreWebView2Settings> settings;
        if (SUCCEEDED(web_->get_Settings(&settings)))
        {
            settings->put_AreDevToolsEnabled(FALSE);
            settings->put_AreDefaultContextMenusEnabled(FALSE);
            settings->put_IsStatusBarEnabled(FALSE);
            ComPtr<ICoreWebView2Settings4> privacy;
            if (SUCCEEDED(settings.As(&privacy)))
            {
                privacy->put_IsPasswordAutosaveEnabled(FALSE);
                privacy->put_IsGeneralAutofillEnabled(FALSE);
            }
        }
        EventRegistrationToken token{};
        const auto self = QPointer<Session>(this);
        web_->add_NewWindowRequested(Callback<ICoreWebView2NewWindowRequestedEventHandler>(
            [](ICoreWebView2 *, ICoreWebView2NewWindowRequestedEventArgs *args) -> HRESULT {
                return args->put_Handled(TRUE);
            }).Get(), &token);
        if (FAILED(web_->add_NavigationStarting(Callback<ICoreWebView2NavigationStartingEventHandler>(
            [self](ICoreWebView2 *, ICoreWebView2NavigationStartingEventArgs *args) -> HRESULT {
                LPWSTR uri = nullptr;
                if (FAILED(args->get_Uri(&uri)) || !uri)
                    return args->put_Cancel(TRUE);
                const auto url = QUrl(QString::fromWCharArray(uri));
                CoTaskMemFree(uri);
                if (!self || !self->sameAccount() || url.scheme() != u"https" || url.port(443) != 443)
                    return args->put_Cancel(TRUE);
                if (self->phase_ == Phase::Login)
                {
                    if (self->awaitingRedirect_ && url.path() == u"/auth/callback" &&
                        (url.host() == u"old.7tv.app" || url.host() == u"7tv.app" ||
                         url.host() == u"old.7tv.io" || url.host() == u"7tv.io"))
                    {
                        args->put_Cancel(TRUE);
                        BOOL redirected = FALSE;
                        args->get_IsRedirected(&redirected);
                        const QUrlQuery result(url.fragment(QUrl::FullyEncoded));
                        const auto token = result.queryItemValue("token", QUrl::FullyDecoded).toLatin1();
                        if (!redirected || result.queryItemValue("platform") != u"twitch" ||
                            token.isEmpty() || token.size() > 8192 ||
                            !std::all_of(token.begin(), token.end(), [](unsigned char ch) {
                                return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
                                       (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' || ch == '.';
                            }))
                        {
                            self->finish(Result::LoginFailed);
                            return S_OK;
                        }
                        self->awaitingRedirect_ = false;
                        self->bearer_ = token;
                        self->controller_->put_IsVisible(FALSE);
                        self->label_->setText(tr7("Проверяем профиль 7TV…", "Checking 7TV profile…"));
                        QTimer::singleShot(0, self, [self] { self->post(false); });
                        return S_OK;
                    }
                    self->awaitingRedirect_ = false;
                    if (url.host() == u"api.7tv.app" && url.path() == u"/v3/auth")
                    {
                        const QUrlQuery auth(url);
                        self->awaitingRedirect_ = auth.queryItemValue("callback") == u"true" &&
                                                  auth.queryItemValue("platform") == u"twitch";
                        return S_OK;
                    }
                    if (url.host() == u"twitch.tv" || url.host().endsWith(".twitch.tv"))
                        return S_OK;
                    self->finish(Result::LoginFailed);
                    return args->put_Cancel(TRUE);
                }
                return args->put_Cancel(TRUE);
            }).Get(), &token)))
            return finish(Result::Unavailable);
        if (FAILED(web_->add_NavigationCompleted(Callback<ICoreWebView2NavigationCompletedEventHandler>(
            [self](ICoreWebView2 *, ICoreWebView2NavigationCompletedEventArgs *args) -> HRESULT {
                // A successful callback is intercepted before its page loads.
                if (!self || self->phase_ != Phase::Login || !self->bearer_.isEmpty())
                    return S_OK;
                BOOL ok = FALSE;
                COREWEBVIEW2_WEB_ERROR_STATUS error = COREWEBVIEW2_WEB_ERROR_STATUS_UNKNOWN;
                args->get_IsSuccess(&ok);
                args->get_WebErrorStatus(&error);
                if (error == COREWEBVIEW2_WEB_ERROR_STATUS_OPERATION_CANCELED)
                    return S_OK;
                ComPtr<ICoreWebView2NavigationCompletedEventArgs2> details;
                int status = 0;
                if (SUCCEEDED(args->QueryInterface(IID_PPV_ARGS(&details))))
                    details->get_HttpStatusCode(&status);
                if (status == 401 || status == 403)
                    self->finish(Result::LoginFailed);
                else if (!ok || status >= 400)
                    self->finish(Result::Unavailable);
                return S_OK;
            }).Get(), &token)))
            return finish(Result::Unavailable);
        signIn();
    }

    void post(bool write)
    {
        if (!sameAccount())
            return;
        if (bearer_.isEmpty())
            return finish(Result::LoginFailed);
        phase_ = write ? Phase::Write : Phase::Check;
        timer_.start(18000);
        if (!api_)
            api_ = new QNetworkAccessManager(this);
        // Keep this request entirely separate from shared cache, logging,
        // gateway and retry middleware. Never forward a bearer on redirect.
        QNetworkRequest req{QUrl(QString::fromLatin1(endpoint))};
        req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        req.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
        req.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
        req.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
        req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        req.setRawHeader("Accept", "application/json");
        req.setRawHeader("Authorization", "Bearer " + bearer_);
        const auto body = QJsonDocument(write ? change_.mutation() : change_.check()).toJson(QJsonDocument::Compact);
        auto *reply = api_->post(req, body);
        connect(reply, &QNetworkReply::finished, this, [this, reply, phase = phase_] {
            reply->deleteLater();
            if (phase != phase_ || !sameAccount())
                return;
            const auto code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            received(code, QJsonDocument::fromJson(reply->read(65536)).object());
        });
    }

    void signIn()
    {
        if (!sameAccount())
            return;
        loginAttempted_ = true;
        awaitingRedirect_ = false;
        timer_.start(5 * 60 * 1000);
        phase_ = Phase::Login;
        switchUser_->hide();
        label_->setText(tr7("Войдите через Twitch в 7TV. После проверки профиля выбранное изменение применится автоматически.",
                            "Sign in to 7TV with Twitch. After verification your selection will be applied automatically."));
        // An existing Twitch session often returns without any input.
        QTimer::singleShot(650, this, [this] {
            if (phase_ == Phase::Login && bearer_.isEmpty())
            {
                display();
                controller_->put_IsVisible(TRUE);
                fit();
            }
        });
        if (FAILED(web_->Navigate(login)))
            finish(Result::LoginFailed);
    }

    void display()
    {
        if (!pinned_ && pin_)
        {
            pin_(true);
            pinned_ = true;
        }
        auto *anchor = parentWidget();
        const auto area = anchor->screen()->availableGeometry();
        resize(QSize(580, 740).boundedTo(area.size()));
        move(anchor->geometry().center() - rect().center());
        move(std::clamp(x(), area.x(), area.right() - width() + 1),
             std::clamp(y(), area.y(), area.bottom() - height() + 1));
        show();
        raise();
    }

    void received(int status, const QJsonObject &root)
    {
        const auto users = root.value("data").toObject().value("users").toObject();
        const auto me = users.value("me");
        const bool errors = !root.value("errors").toArray().isEmpty();
        const bool ok = status == 200 && !errors;
        if (status == 401 || status == 403)
            verified = {};
        if (phase_ == Phase::Write)
        {
            const auto result = users.value("user").toObject().value("changed").toObject();
            if (ok && change_.confirmed(result))
                finish(Result::Success);
            else if (status == 403 || status == 401 || errors)
                finish(Result::Denied);
            else
                finish(Result::Unconfirmed);
            return;
        }
        if (status == 401 || status == 403 || (ok && me.isNull()))
        {
            verified = {};
            bearer_.clear();
            if (loginAttempted_)
                return finish(Result::LoginFailed);
            return beginLogin();
        }
        if (errors)
            return finish(Result::Denied);
        if (!ok || !me.isObject())
            return finish(Result::Unavailable);
        if (!change_.matches(me.toObject()))
        {
            verified = {};
            bearer_.clear();
            if (!controller_)
                return beginLogin();
            phase_ = Phase::Mismatch;
            timer_.stop();
            controller_->put_IsVisible(FALSE);
            label_->setText(tr7("В 7TV открыт другой профиль. Изменений нет. Можно заново войти в этом окне.",
                                "This 7TV profile does not match your Twitch account. Nothing changed."));
            switchUser_->show();
            display();
            return;
        }
        verified = {change_.twitchID, change_.profileID, bearer_};
        if (change_.confirmed(me.toObject()))
            return finish(Result::Success);
        const auto current = me.toObject().value("style").toObject().value(change_.field());
        if (change_.remove && current.toString() != change_.itemID)
            return finish(Result::Changed);
        post(true);
    }
};
}  // namespace
#endif

void apply(QWidget *parent, Change change, Pin pin, Done done)
{
#ifdef NOCTIS_WEBVIEW_EQUIP
    static QPointer<Session> active;
    if (active)
        return done(Result::Busy);
    if (!parent || change.twitchID.isEmpty() || change.twitchID != currentID() ||
        change.profileID.isEmpty() || change.itemID.isEmpty())
        return done(Result::WrongAccount);
    auto completed = [done = std::move(done)](Result result) {
        active.clear();
        done(result);
    };
    active = new Session(parent, std::move(change), std::move(pin),
                         std::move(completed));
    active->start();
#else
    done(Result::Unavailable);
#endif
}
}  // namespace chatterino::equip7tv
