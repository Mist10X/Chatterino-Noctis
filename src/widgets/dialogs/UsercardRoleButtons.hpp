// SPDX-License-Identifier: MIT
#pragma once

#include "Application.hpp"
#include "common/UiLanguage.hpp"
#include "common/network/NetworkRequest.hpp"
#include "common/network/NetworkResult.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "providers/moltorino/MoltorinoAuth.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "widgets/helper/ModerationChrome.hpp"
#include "providers/twitch/UsercardRoleAccess.hpp"
#include "providers/twitch/api/Helix.hpp"
#include "providers/twitch/api/TwitchGql.hpp"
#include "providers/twitch/api/UsercardChannelRoles.hpp"
#include "singletons/Fonts.hpp"
#include "singletons/Theme.hpp"
#include "widgets/BaseWidget.hpp"
#include "widgets/helper/UsercardChrome.hpp"

#include <QHBoxLayout>
#include <QLabel>
#include <QPointer>
#include <QTimer>
#include <QToolButton>
#include <QUrlQuery>

namespace chatterino::cardroles {

inline QString roleText(const char *en, const char *ru)
{
    return QString::fromUtf8(activeUiLanguage() == u"ru" ? ru : en);
}

inline void readBroadcasterRoles(const Target &key, const QObject *caller, Result done)
{
    const auto account = getApp()->getAccounts()->twitch.getCurrent();
    if (!account || account != broadcasterAccess.lock() || key.actor != key.room ||
        key.actor != account->getUserId() || account->getOAuthToken().isEmpty())
        return done(std::nullopt);
    struct State {
        std::optional<bool> mod, vip;
        int remaining = 2;
    };
    auto state = std::make_shared<State>();
    const auto accept = [state, done](Role role, std::optional<bool> value) {
        (role == Role::Moderator ? state->mod : state->vip) = value;
        if (--state->remaining) return;
        if (!state->mod || !state->vip || (*state->mod && *state->vip))
            return done(std::nullopt);
        done(*state->mod ? Role::Moderator : *state->vip ? Role::Vip : Role::None);
    };
    for (auto role : {Role::Moderator, Role::Vip})
    {
        QUrl url(role == Role::Moderator ? "https://api.twitch.tv/helix/moderation/moderators"
                                         : "https://api.twitch.tv/helix/channels/vips");
        QUrlQuery args;
        args.addQueryItem("broadcaster_id", key.room);
        args.addQueryItem("user_id", key.user);
        url.setQuery(args);
        NetworkRequest(url)
            .caller(caller)
            .timeout(5000)
            .header("Client-ID", account->getOAuthClient())
            .header("Authorization", "Bearer " + account->getOAuthToken())
            .onSuccess([accept, role, uid = key.user](const NetworkResult &r) {
                accept(role, r.status() == 200 ? membership(r.parseJson(), uid) : std::nullopt);
            })
            .onError([accept, role](const NetworkResult &) { accept(role, std::nullopt); })
            .execute();
    }
}

// Render directly at the display scale, using the adjacent punishment buttons'
// palette and geometry. No badge network request or extra title is needed.
class RoleButton final : public QToolButton
{
public:
    RoleButton(QWidget *parent, moderationchrome::Kind kind)
        : QToolButton(parent)
        , kind_(kind)
    {
        setAttribute(Qt::WA_Hover);
        setToolButtonStyle(Qt::ToolButtonIconOnly);
        setCursor(Qt::PointingHandCursor);
    }

    void updateStyle(bool light, float scale, bool assigned)
    {
        light_ = light;
        scale_ = scale;
        assigned_ = assigned;
        setIconSize(QSize(qRound(16 * scale), qRound(16 * scale)));
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        if (!isEnabled()) p.setOpacity(.40);
        moderationchrome::paintPill(p, QRectF(rect()), kind_, {}, font(), scale_, light_,
                                    isEnabled() && (underMouse() || hasFocus()),
                                    isDown(), assigned_);
    }

private:
    moderationchrome::Kind kind_;
    bool assigned_ = false;
    bool light_ = false;
    float scale_ = 1;
};

class Buttons final : public BaseWidget
{
public:
    Buttons(QWidget *parent, QLabel *notice, std::function<void()> relayout,
            std::function<Target()> resolve)
        : BaseWidget(parent)
        , resolve_(std::move(resolve))
        , relayout_(std::move(relayout))
        , notice_(notice)
    {
        setObjectName("UsercardRoleActions");
        auto *row = new QHBoxLayout(this);
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(6);
        for (auto *button : {mod_, vip_})
        {
            button->setMouseTracking(true);
            row->addWidget(button);
            connect(button, &QToolButton::clicked, this, [this,button] {
                change(button == mod_ ? Role::Moderator : Role::Vip);
            });
        }
        notice_->setWordWrap(true);
        notice_->setAlignment(Qt::AlignCenter);
        notice_->hide();
        hide();
        signalHolder_.managedConnect(accessChanged, [this] { refresh(); });
    }

    void refresh(bool force = false)
    {
        const auto key = resolve_();
        if (!force && key == key_) return;
        key_ = key;
        const auto serial = ++serial_;
        busy_ = false;
        notice_->hide();
        if (!isHidden())
        {
            hide();
            relayout_();
        }
        if (key.access == Access::None) return;
        auto receive = [self = QPointer<Buttons>(this), serial](std::optional<Role> role) {
            if (!self || !self->valid(serial) || !role) return;
            self->present(*role);
        };
        if (key.access == Access::Broadcaster)
            return readBroadcasterRoles(key, this, receive);
        const auto auth = MoltorinoAuth::resolveCurrentUserToken();
        if (auth.hasToken() && auth.userId == key.actor)
            readLeadRoles(key, auth.token, this, receive);
    }

    void present(Role role)
    {
        role_ = role;
        render();
        show();
        relayout_();
    }

private:
    bool valid(quint64 serial) const
    {
        return serial == serial_ && key_.access != Access::None && key_ == resolve_();
    }

    void change(Role requested)
    {
        if (busy_ || !isVisible() || !allowed(role_, requested)) return;
        if (!valid(serial_)) return refresh(true);
        busy_ = true;
        mod_->setEnabled(false);
        vip_->setEnabled(false);
        notice_->hide();
        const auto next = role_ == requested ? Role::None : requested;
        const auto done = [self = QPointer<Buttons>(this), serial = ++serial_, next](bool ok) {
            if (!self || !self->valid(serial)) return;
            if (ok)
                self->role_ = next;
            else
            {
                self->notice_->setText(roleText("Twitch did not confirm the change. Reopen this card.",
                    "Twitch не подтвердил изменение. Открой карточку заново."));
                self->notice_->show();
            }
            // Keep a second click from immediately undoing the first.
            QTimer::singleShot(450, self, [self, serial, ok] {
                if (!self || !self->valid(serial)) return;
                self->busy_ = !ok;
                self->render();
            });
            self->render();
        };
        const auto success = [done] { done(true); };
        const bool remove = next == Role::None;
        const bool mod = requested == Role::Moderator;
        if (key_.access == Access::Lead)
        {
            const auto auth = MoltorinoAuth::resolveCurrentUserToken();
            if (!auth.hasToken() || auth.userId != key_.actor) return refresh(true);
            const auto action = mod ? (remove ? TwitchGql::unmodUser : TwitchGql::modUser)
                                    : (remove ? TwitchGql::revokeVIP : TwitchGql::grantVIP);
            action(key_.room, key_.login, auth.token, success, [done](const QString &) { done(false); });
            return;
        }
        const auto fail = [done](auto, const QString &) { done(false); };
        if (mod && remove) getHelix()->removeChannelModerator(key_.room, key_.user, success, fail);
        else if (mod) getHelix()->addChannelModerator(key_.room, key_.user, success, fail);
        else if (remove) getHelix()->removeChannelVIP(key_.room, key_.user, success, fail);
        else getHelix()->addChannelVIP(key_.room, key_.user, success, fail);
    }

    void render()
    {
        const auto light = theme->isLightTheme();
        const auto colors = usercardChrome::palette(light);
        const auto s = std::max(0.75F, scale());
        const auto font = getApp()->getFonts()->getFont(FontStyle::ChatMedium, s);
        const int edge = qRound(26 * s);
        setFixedSize(2 * edge + layout()->spacing(), edge);
        notice_->setFont(font);
        notice_->setStyleSheet("color:" + colors.muted + "; background:transparent;");
        for (auto *button : {mod_, vip_})
        {
            const bool mod = button == mod_;
            const auto kind = mod ? Role::Moderator : Role::Vip;
            const auto remove = role_ == kind;
            const bool available = allowed(role_,kind);
            button->setFixedSize(edge, edge);
            button->updateStyle(light, s, remove);
            const auto action = mod
                ? (remove ? roleText("Remove moderator", "Снять модератора")
                          : roleText("Make moderator", "Назначить модератором"))
                : (remove ? roleText("Remove VIP", "Снять VIP") : roleText("Grant VIP", "Выдать VIP"));
            button->setAccessibleName(action);
            button->setEnabled(!busy_ && available);
            button->setToolTip(available ? action : mod ? roleText("Remove VIP first","Сначала сними VIP")
                                                        : roleText("Remove moderator first","Сначала сними модерку"));
        }
    }

    void scaleChangedEvent(float) override { render(); }
    void themeChangedEvent() override { render(); }

    std::function<Target()> resolve_;
    std::function<void()> relayout_;
    Target key_;
    Role role_ = Role::None;
    quint64 serial_ = 0;
    bool busy_ = false;
    RoleButton *mod_ = new RoleButton(this, moderationchrome::Kind::Moderator);
    RoleButton *vip_ = new RoleButton(this, moderationchrome::Kind::Vip);
    QLabel *notice_;
};
}  // namespace chatterino::cardroles
