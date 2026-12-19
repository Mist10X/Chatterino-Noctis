// SPDX-FileCopyrightText: 2025 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include "messages/Message.hpp"
#include "providers/moltorino/MoltorinoFeatureFlags.hpp"
#include "providers/twitch/api/TwitchGql.hpp"
#include "widgets/DraggablePopup.hpp"

#include <memory>
#include <QPointer>
#include <QString>
#include <QTimer>
#include <QVector>

#include <optional>

class QLabel;
class QLineEdit;
class QPushButton;
class QScrollArea;
class QResizeEvent;
class QShowEvent;
class QVBoxLayout;

namespace chatterino {

class MessageView;
class TooltipWidget;
class SvgButton;
class Button;
class TwitchAccount;
class TwitchChannel;
class UsercardResizeGrip;
class UsercardInventory;

class TwitchBadgePickerDialog : public DraggablePopup
{
public:
    TwitchBadgePickerDialog(TwitchChannel *channel, QWidget *parent = nullptr);

    static void showDialog(TwitchChannel *channel, QWidget *parent = nullptr);

protected:
    void paintEvent(QPaintEvent *) override;
    void themeChangedEvent() override;
    void scaleChangedEvent(float scale) override;
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;

private:
    friend struct BadgePickerPreviewCheck;
    enum class View {
        GlobalBadges,
        ChannelBadges,
        SevenTV,
        Color,
    };

    void loadBadges(bool force = false);
    void switchView(View view);
    void animateBadgeApplied(const GqlBadge &badge, View view);
    void rebuildContent();
    class BadgeGrid;
    void buildBadgeGrid();
    void refreshBadgeLayout();
    void rebuildChannelBadges();
    void rebuildColors();
    void clearContent();
    void deselectGlobal();
    void deselectChannel();
    void setFlairHidden(bool hidden);
    void refreshStyle();
    void setStatus(const QString &text, bool error = false);
    void selectGlobal(const GqlBadge &badge);
    void selectChannel(const GqlBadge &badge);
    void selectRole(const GqlBadge &badge);
    void selectColor(const QString &color);
    QString authTokenOrMessage();
    void applySizeConstraints();
    void updateSearchVisibility();
    void updatePreview();
    [[nodiscard]] QString resolveSelfDisplayName(const TwitchAccount &user) const;
    [[nodiscard]] MessagePtr buildPreviewMessage() const;
    void resizePreview();
    [[nodiscard]] int badgeGridColumns() const;

    std::shared_ptr<TwitchChannel> channel_;
    TooltipWidget *badgePreview_{};

    QVBoxLayout *mainLayout_{};
    QWidget *headerWidget_{};
    QLabel *headerTitleLabel_{};
    QPushButton *globalTabButton_{};
    QPushButton *channelTabButton_{};
    QPushButton *colorTabButton_{};
    QPushButton *sevenTabButton_{};
    UsercardInventory *inventory_{};
    QWidget *searchRowWidget_{};
    QLineEdit *searchInput_{};
    Button *pinButton_{};
    SvgButton *closeButton_{};
    QScrollArea *scrollArea_{};
    QWidget *contentWidget_{};
    QVBoxLayout *contentLayout_{};
    QLabel *statusLabel_{};
    QWidget *previewWidget_{};
    MessageView *previewView_{};
    UsercardResizeGrip *resizeGrip_{};
    int previewContentWidth_ = 0;
    bool manuallyResized_ = false;

    View view_ = View::GlobalBadges;
    GqlChatSettingsBadges badges_;
    bool badgesLoaded_ = false;
    bool badgesLoading_ = false;
    bool actionInFlight_ = false;
    bool initialFetchDone_ = false;
    QString statusText_;
    bool statusIsError_ = false;
    QString searchQuery_;
    int lastBadgeGridColumns_ = -1;
    BadgeGrid *badgeGrid_ = nullptr;

    static std::vector<QPointer<TwitchBadgePickerDialog>> activeDialogs_;
};

}  // namespace chatterino
