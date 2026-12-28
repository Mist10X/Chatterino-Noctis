// SPDX-FileCopyrightText: 2018 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include "messages/AnimationDeadline.hpp"
#include "providers/twitch/api/TwitchGql.hpp"
#include "providers/twitch/PublicChatLogs.hpp"
#include "providers/twitch/TwitchNameHistory.hpp"
#include "singletons/Paths.hpp"
#include "widgets/BaseWindow.hpp"
#include "widgets/DraggablePopup.hpp"
#include "widgets/dialogs/UsercardHistoryWalk.hpp"

#include <boost/signals2/connection.hpp>
#include <pajlada/signals/scoped-connection.hpp>
#include <pajlada/signals/signal.hpp>
#include <pajlada/signals/signalholder.hpp>
#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QMovie>
#include <QPixmap>
#include <QPointer>
#include <QString>

#include <atomic>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

class QCheckBox;
class QKeyEvent;
class QLabel;
class QMenu;
class QMovie;
class QResizeEvent;
class QScrollArea;
class QSplitter;
class QTabWidget;
class QTimer;
class QToolButton;
class QWidget;

namespace chatterino {

class Channel;
class Button;
using ChannelPtr = std::shared_ptr<Channel>;
struct Message;
struct Emote;
using MessagePtr = std::shared_ptr<const Message>;
enum class MessagePlatform : uint8_t;
class Label;
class MarkdownLabel;
class EditUserNotesDialog;
class ChannelView;
class Split;
struct HelixUser;
struct IvrSubage;
struct IvrUserProfile;
class LabelButton;
class LiveIndicator;
class PublicBanHistoryWidget;
class UsercardResizeGrip;
class UsercardMotionViewport;
class ChannelAvatarLabel;
class Paint;
class PixmapButton;
class SvgButton;
class UsercardRolesPage;

/// Synthetic, already-resolved data used by the standalone offline UI preview.
struct UserInfoPreviewData {
    QString login;
    QString userId;
    QString displayName;
    QString createdText;
    QString followersText;
    QString pronouns;
    /// The chat colour Twitch reports for the person (#RRGGBB), if any.
    QString chatColor;
    ChannelPtr messages;
    /// Optional unfiltered buffer for exercising the real identity filter.
    ChannelPtr sourceMessages;
    QPixmap avatar;
    QPixmap banner;
    std::vector<std::shared_ptr<const Emote>> earnedBadges;
    bool allowPublicHistory = false;
    bool autoFillHistory = false;
};

class UserInfoPopup final : public DraggablePopup
{
    Q_OBJECT

public:
    /**
     * @param closeAutomatically Decides whether the popup should close when it loses focus
     * @param split Will be used as the popup's parent. Must not be null
     */
    UserInfoPopup(bool closeAutomatically, Split *split,
                  bool offlinePreview = false);
    ~UserInfoPopup() override;

    void setData(const QString &name, const ChannelPtr &channel);
    void setData(const QString &name, const ChannelPtr &contextChannel,
                 const ChannelPtr &openingChannel,
                 const QString &expectedUserId = {});

    void setYouTubeContext();

    void setOfflinePreviewData(const UserInfoPreviewData &data);
    void showPublicBanHistory();
    /// Offline preview only: show the moderation strip as for a moderator.
    void previewModerationStrip(bool countsLoaded = true);
    void previewModerationTimeout(const QDateTime &expiresAt);

public:
    static void openUserChannelAction(const QString &userName,
                                      MessagePlatform platform,
                                      const QString &channelName,
                                      const QString &channelId);

    static void notifyFollowMutation(const QString &targetId,
                                     const QString &requestUserId,
                                     const QString &requestLogin,
                                     bool unfollow);

protected:
    void themeChangedEvent() override;
    void scaleChangedEvent(float scale) override;
    void windowDeactivationEvent() override;
    void keyPressEvent(QKeyEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
#ifdef Q_OS_WIN
    bool nativeEvent(const QByteArray &eventType, void *message, qintptr *result) override;
#endif
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void drawOutline(QPainter &painter) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    friend class UserInfoPopupTestAccess;

    void registerMnemonicButton(LabelButton *button, int key,
                                std::function<void()> action);

    void installEvents();
    void updateUserData();
    void updateLocalChatMute();
    bool applyResolvedTwitchIdentity(const HelixUser &user);
    void updateLatestMessages();
    void updateUsercardMessagesVisibility();
    void beginBadgeFit(bool expanded, int expandedBadgeHeight);
    void applyAutoFitGeometry(const QRect &geometry);
    QRect availableContentGeometry() const;
    void updateCardSizeLimit();
    void finishCardDrag();
    void applyBadgeFit(qreal fraction);
    void finishBadgeFit(bool expanded);
    void setBadgeScrollbarSuppressed(bool suppressed);
    void scheduleExpandedBadgeFit();
    void ensureExpandedBadgeFit();
    int profileHeightWithoutBadges() const;
    void fitBadgeViewport();
    void fitVerticalProfile();
    void resetUsercardMessageLoader();
    bool canLoadMoreUsercardMessages() const;
    void maybeStartUsercardMessageAutoLoad();
    void requestMoreUsercardMessages(bool manual);
    void maybeLoadMoreUsercardMessagesFromScroll();
    void indexUsercardHistory();
    void fetchMoreUsercardMessages(int emptyPageSkipsLeft, QString recheckCursor = {});
    void updateNotes();
    void refreshSevenTVUserButtonVisibility();
    void refreshSeventvPaint();
    /// Show / hide the moderation strip; the card grows / shrinks by it.
    void setModerationStripVisible(bool visible);
    void updateSeventvPaintPixmap();
    void resetNameHistory();
    bool applyCachedNameHistory();
    void updateNameHistoryButton();
    void updateBadgesButton();
    void toggleInlineBadges();
    void updateQuickActions();
    void updateQuickActionLayout();
    void updateUsercardCorners();
    void openWhisperConversation();
    void showNameHistoryMenu();
    void openNameHistoryMenu(const QString &statusText = {});
    void requestNameHistory();
    void updateUsercardStatusIcons();
    void setUsercardFollowage(const std::optional<QDateTime> &followedAt,
                             const QString &emptyText = {});
    void updateUsercardSubGiftRow(const IvrSubage &subageInfo);
    void hideUsercardSubGiftRow();
    void resetUsercardInfoRows();
    void applyIvrUserProfile(const IvrUserProfile &profile);
    bool canPreviewPublicBans() const;
    void placePublicBanHistory(bool preview);
    void clearPublicBanSummary();
    void refreshPublicBanSummary();
    void clearPublicBanCount();
    void refreshPublicBanCount();
    void setPublicBanCount(std::optional<qint64> count);
    void requestMorePublicBanHistory();
    bool isCurrentPublicBanHistory(size_t generation, const QString &accountId) const;
    void updateLiveIndicatorDisplay();
    void updateResponsiveLayout();
    /// Header line above messages/roles: "Сообщения в чате #channel",
    /// page switch and history on one line.
    void updateMessagesHeader();
    void updateMessagesHeadingLayout();
    void setMessagesHeading(const QString &channel);
    void showActionsMenu();
    void loadProfileBanner(const QString &url);
    void updateProfileBanner();
    void updateObservedBadges();
    void requestEarnedBadges();
    void updateNamePresentation();
    void showProfileDetails(QMenu *menu);
    bool canUsePublicHistory() const;
    void resetPublicHistory();
    enum class HistoryRequest { Manual, ManualContinuation, FillViewport, Recheck };
    void requestPublicHistory(HistoryRequest reason);
    void refreshLogMessageCount();
    void refreshTwitchLogMessageCount();
    void maybeRequestPublicLogCount();
    void finishHistoryRecheck(bool added, bool failed);
    void scheduleHistoryViewportFill();
    void applyPublicHistory(const QJsonObject &data);
    void requestUsercardHistoryDecorations(QHash<QString, GqlUsercardMessage> rows);
    void applyUsercardHistoryDecorations(const QJsonObject &page,
                                          const QHash<QString, GqlUsercardMessage> &rows);
    void rebuildPublicHistoryView(bool preserveAnchor);
    /// The person's chat colour: the card's own (from Twitch), else the one
    /// seen in this channel's chat; empty if unknown.
    QString knownChatColor() const;
    /// Recolour history rows that came without a colour once it is known.
    void refreshPublicHistoryColors();
    void updatePublicHistoryButton();
    bool hasCachedOlderHistory() const;

    bool isFollowing() const;
    bool isFollowingStatusKnown() const;
    void setFollowingStatus(bool following,
                            std::optional<QDateTime> followedAt = std::nullopt);
    void refreshFollowingStatus(bool force = false);
    void resetFollowingStatus();
    void updateUsercardFollowButton();
    void toggleUsercardFollow();

    void loadAvatar(const QString &userID, const QString &pictureURL,
                    bool isKick);
    void loadCurrentAvatar();

    void loadSevenTVAvatar(const QString &userID, bool isKick,
                           bool allowAvatarDownload = true);
    bool setSevenTVAvatar(const QByteArray &data, const QByteArray &format);

    void updateAvatarUrl();

    void updateKickUserData();
    void updateYouTubeUserData();
    void updateYouTubeLatestMessages();
    void loadYouTubeAvatar(const QString &url);
    void onKickProfilePictureClick(Qt::MouseButton button);
    bool canShowRoleManagementMenu() const;
    void showRoleManagementMenu();
    void runRoleManagementCommand(const QString &command,
                                  const QString &actionText);

    /// Shows the profile picture context menu (avatar right-click menu).
    /// Returns an error message if the menu could not be shown, empty on success.
    QString showProfilePictureContextMenu();

    QStringView platformName() const;

    void appendCommonProfileActions(QMenu *menu);
    void refreshTargetModerationStatus();
    bool updateTargetModerationStatusFromMessage(const MessagePtr &message);
    bool shouldShowModerationActions(bool requireResolvedLogin = true) const;
    bool showLocalModerationPanel() const;
    void refreshUsercardModerationCounts();
    void scheduleModerationCountsRefresh();
    bool crossActionAvailable(bool requireResolvedLogin = true) const;
    void runCrossAction(const QString &command);

    enum class UsercardModerationAction { Ban, Unban, Timeout };

    struct UsercardModerationRequest {
        UsercardModerationAction action{};
        int durationSeconds = -1;
        QString reason;
        bool promptForReason = false;
    };

    void executeUsercardModerationAction(
        const UsercardModerationRequest &request);
    void showUsercardModerationReasonPopup(
        const UsercardModerationRequest &request);

    bool isMod_{};
    bool isBroadcaster_{};

    Split *split_;

    QString userName_;
    QString historyProfileDisplayName_;
    QString userId_;
    QString loginHint_;
    uint64_t userDataRequestGeneration_ = 0;
    QString avatarUrl_;
    QString helixAvatarUrl_;
    QString seventvAvatarUrl_;
    QString seventvUserID_;
    int seventvUserRequestGeneration_ = 0;
    bool seventvUserLookupInFlight_ = false;
    bool seventvPaintAsked_ = false;
    bool seventvUserLookupFinished_ = false;
    QString nameHistoryLogin_;
    std::vector<TwitchNameHistoryEntry> nameHistoryEntries_;
    QPointer<QMenu> nameHistoryMenu_;
    uint64_t nameHistoryRequestGeneration_ = 0;
    bool nameHistoryLoading_ = false;
    bool nameHistoryLoaded_ = false;
    ChannelPtr usercardMessagesChannel_;
    UsercardHistoryWalk historyWalk_;
    QString usercardMessagesCursor_;
    QString usercardMessagesError_;
    uint64_t usercardMessagesRequestGeneration_ = 0;
    bool usercardMessagesLoading_ = false;
    bool usercardMessagesHasNextPage_ = true;
    bool usercardTwitchHistoryStarted_ = false;
    QString usercardTwitchHistoryAuthId_;
    bool historyRechecking_ = false;
    bool historyRecheckAdded_ = false;
    bool historyRecheckFailed_ = false;
    bool historyRecheckPublicPending_ = false;
    QJsonObject publicHistoryCursor_;
    publiclogs::MessageCount logMessageCount_;
    QString twitchLogCountKey_;
    size_t twitchLogCountGeneration_ = 0;
    bool twitchLogCountPending_ = false;
    bool publicLogCountRequested_ = false;
    std::vector<MessagePtr> publicHistoryMessages_;
    // History rows can omit display name or color. Retain their source by ID
    // and the colour they were given (Chatterino would pick one by user ID).
    QHash<QString, std::pair<GqlUsercardMessage, QJsonObject>> publicHistoryIncomplete_;
    QString publicHistoryColor_;
    QString publicHistoryDisplayName_;
    QHash<QString, QString> publicHistoryTimestamps_;
    QString publicHistoryStatus_;
    bool publicHistoryStarted_ = false;
    bool publicHistoryLoading_ = false;
    bool publicHistoryComplete_ = false;
    /// A partial public page (a mirror answered late or not at all) is asked
    /// once more before going further back, so its range is not skipped.
    bool publicHistoryPartialRetried_ = false;
    bool publicHistoryPreserveAnchor_ = false;
    bool offlinePublicHistoryAllowed_ = false;
    bool offlineHistoryAutoFill_ = false;
    bool historyViewportFillQueued_ = false;
    bool historyViewportFillBlocked_ = false;
    bool publicHistoryWindowLimited_ = false;

    QString kickUserSlug_;
    QTimer *banSummaryTimer_ = nullptr;
    std::optional<quint64> banSummaryLease_;
    QString banSummaryUserId_;
    size_t banSummaryGeneration_ = 0;
    std::optional<qint64> publicBanCount_;
    std::optional<qint64> publicBanHistoryCount_;
    QString banHistoryCursor_;
    bool banHistoryLoaded_ = false;
    bool banHistoryUnresolved_ = false;
    bool banHistoryLoading_ = false;
    bool banHistoryRestart_ = false;
    QPointer<QWidget> moderationReasonPopup_;

    // The channel the popup was opened from (e.g. /mentions or #forsen). Can be a special channel.
    ChannelPtr channel_;

    // The channel the messages are rendered from (e.g. #forsen). Can be a special channel, but will try to not be where possible.
    ChannelPtr underlyingChannel_;

    pajlada::Signals::NoArgSignal userStateChanged_;
    pajlada::Signals::NoArgSignal followingStatusChanged_;

    bool following_ = false;
    bool followingStatusKnown_ = false;
    std::optional<QDateTime> followedAt_;
    QString followingStatusUserId_;
    QDateTime lastFollowingStatusRefreshAt_;
    std::atomic<bool> followingStatusFetchInFlight_{false};
    std::unique_ptr<pajlada::Signals::ScopedConnection>
        followingStatusChangedConnection_;

    std::unique_ptr<pajlada::Signals::ScopedConnection> refreshConnection_;
    std::unique_ptr<pajlada::Signals::ScopedConnection> refreshReplacedConnection_;
    QString moderationCountsKey_;
    size_t moderationCountsGeneration_ = 0;
    bool moderationRefreshQueued_ = false;
    bool moderationCountsIncomplete_ = false;
    std::unique_ptr<pajlada::Signals::ScopedConnection>
        twitchUserStateConnection_;
    std::unique_ptr<pajlada::Signals::ScopedConnection>
        userDataUpdatedConnection_;
    std::unique_ptr<pajlada::Signals::ScopedConnection>
        usercardScrollConnection_;
    boost::signals2::scoped_connection currentUserChangedConnection_;

    // If we should close the dialog automatically if the user clicks out
    // Set based on the "Automatically close usercard when it loses focus" setting
    // Pinned status is tracked in DraggablePopup::isPinned_.
    const bool closeAutomatically_;
    const bool offlinePreview_;

    QTimer *badgeFitTimer_ = nullptr;
    std::optional<QRect> badgeFitBase_;
    std::optional<QSize> badgeFitExpectedSize_;
    int badgeFitTargetHeight_ = 0;
    int badgeFitBaseProfileHeight_ = 0;
    int badgeFitTargetProfileHeight_ = 0;
    bool badgeFitApplying_ = false;
    bool badgeFitInProgress_ = false;
    bool userMovedCard_ = false;
    std::optional<QPoint> cardDragOffset_;
    bool badgeScrollbarSuppressed_ = false;
    bool manualProfileSize_ = false;

    pajlada::Signals::SignalHolder signalHolder_;

    class TimeoutWidget;
    struct {
        QSplitter *columns = nullptr;
        QWidget *moderationStrip = nullptr;
        QScrollArea *profileScroll = nullptr;
        QWidget *profile = nullptr;
        QWidget *profileDetails = nullptr;
        QWidget *profileHeader = nullptr;
        QWidget *identityHeader = nullptr;
        QWidget *profileFacts = nullptr;
        QLabel *banner = nullptr;
        QScrollArea *badgeScroll = nullptr;
        QWidget *badgeStrip = nullptr;
        QWidget *quickActions = nullptr;
        QWidget *localModerationHost = nullptr;
        UsercardResizeGrip *resizeGrip = nullptr;
        QToolButton *quickWhisper = nullptr;
        QToolButton *localChatMute = nullptr;
        QTimer *localChatMuteExpiry = nullptr;
        QToolButton *quickProfile = nullptr;
        QToolButton *punishmentHistory = nullptr;
        QToolButton *quickCopyId = nullptr;
        QToolButton *actions = nullptr;
        QWidget *actionControls = nullptr;
        QWidget *rightColumn = nullptr;
        UsercardMotionViewport *rightMotionViewport = nullptr;
        LabelButton *rolesToggle = nullptr;
        LabelButton *messagesToggle = nullptr;
        QTabWidget *contentTabs = nullptr;
        QWidget *messagesPage = nullptr;
        UsercardRolesPage *rolesPage = nullptr;
        QWidget *banTab = nullptr;
        PublicBanHistoryWidget *banSummaryPage = nullptr;
        LabelButton *bansToggle = nullptr;
        QLabel *messagesHeading = nullptr;
        QWidget *messagesHeader = nullptr;
        QWidget *headingGroup = nullptr;
        QWidget *headingActions = nullptr;
        ChannelAvatarLabel *headingAvatar = nullptr;
        QLabel *headingChannelName = nullptr;
        LabelButton *historyButton = nullptr;
        PixmapButton *avatarButton = nullptr;
        PixmapButton *localizedNameCopyButton = nullptr;

        Label *nameLabel = nullptr;
        SvgButton *followButton = nullptr;
        LabelButton *nameHistoryButton = nullptr;
        Label *localizedNameLabel = nullptr;
        Label *pronounsLabel = nullptr;
        Label *followerCountLabel = nullptr;
        Label *logMessageCountLabel = nullptr;
        Label *createdDateLabel = nullptr;
        Label *lastLiveLabel = nullptr;
        Label *userIDLabel = nullptr;
        QLabel *bannedAvatarLabel = nullptr;
        QWidget *followageRow = nullptr;
        QLabel *followageIcon = nullptr;
        Label *followageLabel = nullptr;
        QWidget *subageRow = nullptr;
        QLabel *subageIcon = nullptr;
        Label *subageLabel = nullptr;
        QWidget *subGiftRow = nullptr;
        QLabel *subGiftIcon = nullptr;
        Label *subGiftLabel = nullptr;
        Label *chatterCountLabel = nullptr;
        QWidget *userColorRow = nullptr;
        QWidget *userColorSwatch = nullptr;
        Label *userColorLabel = nullptr;
        Label *statusLabel = nullptr;

        LiveIndicator *liveIndicator = nullptr;

        QCheckBox *block = nullptr;
        QCheckBox *ignoreHighlights = nullptr;
        MarkdownLabel *notesPreview = nullptr;
        LabelButton *notesAdd = nullptr;

        Label *noMessagesLabel = nullptr;
        ChannelView *latestMessages = nullptr;

        LabelButton *usercardLabel = nullptr;
        LabelButton *userlogsLabel = nullptr;
        LabelButton *badgesLabel = nullptr;
        LabelButton *sevenTVUserLabel = nullptr;
        QLabel *seventvPaintPixmapLabel = nullptr;
        QWidget *seventvPaintRow = nullptr;
        LabelButton *rolesLabel = nullptr;
        LabelButton *switchAvatars = nullptr;

        TimeoutWidget *timeoutWidget = nullptr;
    } ui_;

    QMovie *seventvAvatar_ = nullptr;
    std::shared_ptr<Paint> seventvPaint_;
    AnimationDeadline paintDeadline_;
    bool isTwitchAvatarShown_ = true;
    bool columnsBalanced_ = false;
    QString headingChannel_;
    QPixmap avatarPixmap_;
    QPixmap bannerPixmap_;
    QString bannerUrl_;
    std::vector<std::shared_ptr<const Emote>> earnedBadges_;
    bool earnedBadgesReady_ = false;
    QString earnedBadgesError_;
    std::vector<std::pair<QString, QPointer<Button>>> actionMenuButtons_;
    QPointer<EditUserNotesDialog> editUserNotesDialog_;

    bool isKick_ = false;
    bool isYouTube_ = false;
    bool forceYouTube_ = false;
    QString youtubeChannelId_;
    uint64_t kickUserID_ = 0;
    bool isUserLive_ = false;
    int liveViewerCount_ = 0;

    std::map<int, std::pair<std::function<void()>, std::function<bool()>>>
        mnemonicActions_;

    class TimeoutWidget : public BaseWidget
    {
    public:
        TimeoutWidget(QWidget *localHost, UserInfoPopup *card);

        pajlada::Signals::Signal<UsercardModerationRequest> buttonClicked;
        pajlada::Signals::Signal<bool> crossActionClicked;

        void setMinTimeout(int minSecs);
        void setModerationVisible(bool visible);
        void setCrossVisible(bool visible);
        void setActionsEnabled(bool localEnabled, bool crossEnabled);
        void setPunishmentCounts(const QString &text);
        void setPunishmentStatus(const QString &text, bool banned = false);
        void startPunishmentCountdown(const QDateTime &expiresAt,
                                      std::function<void()> expired);

    protected:
        void paintEvent(QPaintEvent *event) override;

    private:
        void applyModerationVisibility();
        void updatePunishmentCountdown();
        void displayPunishmentStatus(const QString &text, bool restricted);

        QWidget *unbanButton_ = nullptr;
        QWidget *banButton_ = nullptr;
        QWidget *timeoutsColumn_ = nullptr;
        QWidget *crossUnbanButton_ = nullptr;
        QWidget *crossBanButton_ = nullptr;
        QWidget *localHost_ = nullptr;
        QWidget *localActionsGroup_ = nullptr;
        QWidget *roleButtons_ = nullptr;
        QWidget *crossActionsGroup_ = nullptr;
        QLabel *punishmentCounts_ = nullptr;
        QLabel *punishmentStatus_ = nullptr;
        QTimer *punishmentCountdownTimer_ = nullptr;
        QDateTime punishmentExpiresAt_;
        std::function<void()> punishmentExpired_;
        bool moderationVisible_ = true;
        int minTimeoutSecs_ = 0;
        std::vector<std::pair<QWidget *, int>> timeoutButtons;
    };
};

}  // namespace chatterino
