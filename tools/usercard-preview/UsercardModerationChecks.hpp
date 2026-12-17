// SPDX-License-Identifier: MIT
#pragma once

#include "OwnTimeoutChecks.hpp"
#include "common/UiLanguage.hpp"
#include "providers/twitch/api/Helix.hpp"
#include "providers/twitch/TwitchBadge.hpp"
#include "util/FormatTime.hpp"
#include "widgets/dialogs/UserInfoPopup.hpp"

#include <QApplication>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QMouseEvent>
#include <QScrollArea>
#include <QSplitter>
#include <QTabWidget>
#include <QToolButton>

#include <algorithm>

namespace chatterino {

class UserInfoPopupTestAccess
{
public:
    static void setLive(UserInfoPopup &card, int viewers)
    {
        card.isUserLive_ = viewers > 0;
        card.liveViewerCount_ = viewers;
        card.updateLiveIndicatorDisplay();
    }

    static void enableBanNavigation(UserInfoPopup &card, int page)
    {
        card.ui_.contentTabs->setTabEnabled(page, true);
        card.updateMessagesHeader();
    }

#ifdef NOCTIS_PUBLIC_RELAY
    static bool canPreview(UserInfoPopup &card, bool moderator)
    {
        auto channel = std::make_shared<TwitchChannel>(QStringLiteral("fixture_ban_room"));
        if (moderator)
            TwitchChannelTestAccess::setFixtureModRole(*channel);
        card.underlyingChannel_ = channel;
        return card.canPreviewPublicBans();
    }

    static void placeHistory(UserInfoPopup &card, bool compact)
    {
        card.placePublicBanHistory(compact);
    }

    static void setBanCount(UserInfoPopup &card, std::optional<qint64> count)
    {
        card.setPublicBanCount(count);
    }
#endif

    static void checkTargetRoles(QJsonArray &checks)
    {
        UserInfoPopup card(false, nullptr, true);
        auto channel = std::make_shared<TwitchChannel>(QStringLiteral("fixture_moderated_room"));
        TwitchChannelTestAccess::setFixtureModRole(*channel);
        card.underlyingChannel_ = channel;
        card.userName_ = QStringLiteral("fixture_viewer");
        card.userId_ = QStringLiteral("42");
        const auto preferProtection = getSettings()->hideModActionsOnModUsercards.getValue();
        getSettings()->hideModActionsOnModUsercards = true;
        const auto add = [&](const char *badge) {
            auto message = std::make_shared<Message>();
            message->userID = card.userId_;
            message->loginName = card.userName_;
            if (badge)
                message->twitchBadges.emplace_back(QString::fromLatin1(badge), QStringLiteral("1"));
            channel->addMessage(message, MessageContext::Repost);
            card.refreshTargetModerationStatus();
        };
        add("moderator");
        checks.append(QJsonObject{{"name", "Protected moderator card keeps its panel but cannot punish"},
                                 {"ok", card.showLocalModerationPanel() && !card.shouldShowModerationActions()}});
        add("vip");
        checks.append(QJsonObject{{"name", "Current VIP actions are enabled even after an older moderator badge"},
                                 {"ok", card.showLocalModerationPanel() && card.shouldShowModerationActions()}});
        card.userName_ = channel->getName();
        card.userId_ = QStringLiteral("43");
        card.refreshTargetModerationStatus();
        checks.append(QJsonObject{{"name", "Broadcaster card keeps its panel with restricted controls"},
                                 {"ok", card.showLocalModerationPanel() && !card.shouldShowModerationActions()}});
        card.underlyingChannel_ = std::make_shared<TwitchChannel>(QStringLiteral("fixture_plain_room"));
        checks.append(QJsonObject{{"name", "Viewer without moderator permissions gets no moderation panel"},
                                 {"ok", !card.showLocalModerationPanel()}});
        getSettings()->hideModActionsOnModUsercards = preferProtection;
    }

    static void checkCrossActionsFollowMode(QJsonArray &checks)
    {
        const auto saved = getSettings()->moltorinoAuthAccounts.getValue();
        getSettings()->moltorinoAuthAccounts = QStringLiteral(
            R"([{"userId":"900901","login":"fixture_mod","token":"offline-test-token","valid":true,)"
            R"("moderatedChannels":[{"id":"900902","login":"fixture_cross_room"}]}])");
        Split split(nullptr);
        UserInfoPopup card(false, &split, true);
        card.setAttribute(Qt::WA_DeleteOnClose, false);
        card.setAttribute(Qt::WA_DontShowOnScreen);
        const auto channel = std::make_shared<TwitchChannel>(QStringLiteral("fixture_cross_room"));
        TwitchChannelTestAccess::setFixtureRoomId(*channel, QStringLiteral("900902"));
        TwitchChannelTestAccess::setFixtureModRole(*channel);
        card.underlyingChannel_ = channel;
        card.userName_ = QStringLiteral("fixture_viewer");
        card.userId_ = QStringLiteral("42");
        card.show();
        card.userStateChanged_.invoke();

        auto *cross = card.findChild<QWidget *>("UsercardCrossModerationActions");
        const auto buttons = cross ? cross->findChildren<QWidget *>(QString{}, Qt::FindDirectChildrenOnly)
                                   : QList<QWidget *>{};
        const auto visible = [&](bool show) {
            return cross && cross->isVisibleTo(&card) == show && buttons.size() == 2 &&
                std::ranges::all_of(buttons, [&](const auto *button) {
                    return button->isVisibleTo(&card) == show;
                });
        };
        split.setModerationMode(true);
        const bool available = card.crossActionAvailable() && visible(true);
        split.setModerationMode(false);
        const bool disabled = !card.crossActionAvailable() && visible(false);
        split.setModerationMode(true);
        const bool restored = card.crossActionAvailable() && visible(true);
        checks.append(QJsonObject{{"name", "Both cross-channel actions follow moderation mode on the same Public card"},
                                 {"ok", available && disabled && restored}});
        getSettings()->moltorinoAuthAccounts = saved;
    }

    static void checkResolvedIdentity(QJsonArray &checks)
    {
        UserInfoPopup card(false, nullptr, true);
        card.userName_ = QStringLiteral("fixture_viewer");
        int notifications = 0;
        const pajlada::Signals::ScopedConnection connection(
            card.userStateChanged_.connect([&] { ++notifications; }));
        const auto resolve = [&](const QString &id) {
            return card.applyResolvedTwitchIdentity(
                HelixUser(QJsonObject{{"id", id}, {"login", card.userName_}}));
        };

        // This is the same signal the signed Mods history button observes.
        const bool sameLogin = resolve("42") && card.userId_ == u"42" &&
                               notifications == 1;
        checks.append(QJsonObject{
            {"name", "Card re-evaluates actions when Twitch confirms the same login's ID"},
            {"ok", sameLogin}});
        const bool mismatchedId = !resolve("43") && card.userId_ == u"42" &&
                                  notifications == 1;
        checks.append(QJsonObject{
            {"name", "A different Twitch ID cannot replace a known card target"},
            {"ok", mismatchedId}});
    }
};

}  // namespace chatterino

namespace chatterino::usercardmoderation {

inline QJsonArray checkCountdown(UserInfoPopup &popup, const QString &screenshot)
{
    QJsonArray checks;
    const auto check = [&](const char *name, bool ok) {
        checks.append(QJsonObject{{"name", name}, {"ok", ok}});
    };
    const auto *label = popup.findChild<QLabel *>("UsercardPunishmentStatus");
    popup.previewModerationStrip(false);
    const auto countdown = [](int seconds) {
        return uiText("Timeout · %1").arg(formatUiTime(seconds));
    };
    const auto expires = QDateTime::currentDateTimeUtc().addMSecs(3300);
    popup.previewModerationTimeout(expires);
    const auto initial = label ? label->text() : QString{};
    check("confirmed timeout starts at its remaining time upon opening",
          label && label->isVisible() && (initial == countdown(4) || initial == countdown(3)));
    if (!screenshot.isEmpty())
        popup.grab().save(screenshot);
    owntimeout::pump(1130);
    const auto updated = label ? label->text() : QString{};
    check("remaining duration ticks while the pointer is stationary",
          updated != initial && (updated == countdown(3) || updated == countdown(2) || updated == countdown(1)));
    const auto wait = std::clamp<qint64>(
        QDateTime::currentDateTimeUtc().msecsTo(expires) + 60, 60, 3400);
    owntimeout::pump(int(wait));
    check("expiry automatically replaces the countdown without showing zero",
          label && label->text() == uiText("Not banned"));

    popup.previewModerationTimeout(QDateTime::currentDateTimeUtc().addSecs(-2));
    check("already expired timeout never displays a stale restriction",
          label && label->text() == uiText("Not banned"));
    const auto previousBanned = qgetenv("NOCTIS_PREVIEW_BANNED");
    popup.previewModerationTimeout(QDateTime::currentDateTimeUtc().addMSecs(250));
    qputenv("NOCTIS_PREVIEW_BANNED", "1");
    popup.previewModerationStrip();
    if (previousBanned.isNull())
        qunsetenv("NOCTIS_PREVIEW_BANNED");
    else
        qputenv("NOCTIS_PREVIEW_BANNED", previousBanned);
    owntimeout::pump(400);
    check("a confirmed permanent ban supersedes any previous timeout",
          label && label->text() == uiText("Banned"));
    return checks;
}

inline QJsonArray checkQuickActionsFit(UserInfoPopup &popup, const QString &screenshot)
{
    // Let the fixture's queued startup resize settle before simulating user input.
    owntimeout::pump(200);
    QJsonArray checks;
    auto *columns = popup.findChild<QSplitter *>("UsercardColumns");
    const auto *scroll = popup.findChild<QScrollArea *>("UsercardProfileScroll");
    const auto *profile = popup.findChild<QToolButton *>("UsercardQuickProfile");
    const auto *actions = popup.findChild<QWidget *>("UsercardQuickActions");
    const auto checkGeometry = [&](const char *name, int expectedWidth) {
        const bool labelFits = profile && profile->isVisible() &&
            profile->toolButtonStyle() != Qt::ToolButtonIconOnly &&
            profile->text() == uiText("Profile") &&
            profile->width() >= profile->sizeHint().width();
        const bool rowFits = actions && std::ranges::all_of(
            actions->findChildren<QToolButton *>(), [&](const auto *button) {
                return button->isHidden() ||
                    (actions->rect().contains(button->geometry()) &&
                     button->width() >= button->sizeHint().width() &&
                     (button->toolButtonStyle() == Qt::ToolButtonIconOnly
                          ? !button->toolTip().isEmpty() : button->toolTip().isEmpty()));
            });
        const bool ok = labelFits && rowFits && popup.width() == expectedWidth;
        checks.append(QJsonObject{{"name", name}, {"ok", ok},
            {"labelFits", labelFits}, {"rowFits", rowFits},
            {"windowWidth", popup.width()}, {"expectedWidth", expectedWidth},
            {"columnWidth", scroll ? scroll->viewport()->width() : 0},
            {"profileWidth", profile ? profile->width() : 0},
            {"profileNaturalWidth", profile ? profile->sizeHint().width() : 0}});
    };
    if (columns && columns->orientation() == Qt::Horizontal)
    {
        const int narrow = qRound(255 * popup.scale());
        const int total = columns->width() - columns->handleWidth();
        columns->setSizes({narrow, std::max(1, total - narrow)});
        Q_EMIT columns->splitterMoved(narrow, 1);
    }
    const int narrowWidth = popup.width();
    owntimeout::pump(80);
    checkGeometry("profile label fits the available card column", narrowWidth);
    if (auto *grip = popup.findChild<QWidget *>("UsercardResizeGrip"))
    {
        const QPoint local(grip->width() - 3, grip->height() / 2);
        const auto global = grip->mapToGlobal(local);
        const auto end = global - QPoint(popup.width() - popup.minimumWidth(), 0);
        QMouseEvent press(QEvent::MouseButtonPress, local, global,
                          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(grip, &press);
        QMouseEvent move(QEvent::MouseMove, grip->mapFromGlobal(end), end,
                         Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(grip, &move);
        QMouseEvent release(QEvent::MouseButtonRelease, grip->mapFromGlobal(end), end,
                            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(grip, &release);
    }
    owntimeout::pump(80);
    checkGeometry("full profile label and quick actions fit the production minimum width",
                  popup.minimumWidth());
    if (!screenshot.isEmpty())
        popup.grab().save(screenshot);
    UserInfoPopupTestAccess::checkResolvedIdentity(checks);
    UserInfoPopupTestAccess::checkTargetRoles(checks);
    UserInfoPopupTestAccess::checkCrossActionsFollowMode(checks);
    return checks;
}

}  // namespace chatterino::usercardmoderation
