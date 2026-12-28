// SPDX-License-Identifier: MIT
// This executable is an offline UI fixture, never the normal application.

#include "common/Channel.hpp"
#include "providers/twitch/ChannelStats.hpp"
#include "widgets/dialogs/StreamStatsDialog.hpp"
#include "common/UiLanguage.hpp"
#include "common/network/NetworkManager.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "controllers/commands/Command.hpp"
#include "controllers/commands/CommandController.hpp"
#include "controllers/hotkeys/HotkeyController.hpp"
#include "controllers/highlights/HighlightController.hpp"
#include "controllers/sound/NullBackend.hpp"
#include "controllers/spellcheck/SpellChecker.hpp"
#include "messages/Emote.hpp"
#include "messages/Image.hpp"
#include "messages/Message.hpp"
#include "messages/MessageBuilder.hpp"
#include "common/LinkParser.hpp"
#include "providers/twitch/ClipPreview.hpp"
#include "messages/MessageElement.hpp"
#include "messages/MessageThread.hpp"
#include "providers/twitch/IrcMessageHandler.hpp"
#include "providers/twitch/TwitchBadges.hpp"
#include "widgets/helper/HighlightToast.hpp"
#include "providers/twitch/PubSubManager.hpp"
#include "OwnTimeoutChecks.hpp"
#ifndef LEAFYRINO_BASELINE_USERCARD_PREVIEW
#    include "CommandCompletionChecks.hpp"
#    ifdef NOCTIS_PUBLIC_RELAY
#        include "FeedbackChecks.hpp"
#    endif
#endif
#ifndef LEAFYRINO_BASELINE_USERCARD_PREVIEW
#    include "EmotePickerSizingChecks.hpp"
#    include "UsercardModerationChecks.hpp"
#endif
#include "PredictionDemo.hpp"
#include "LinkPreviewChecks.hpp"
#include "PublicLogsChecks.hpp"
#include "providers/twitch/api/TwitchGql.hpp"
#include "mocks/BaseApplication.hpp"
#include "mocks/ChatterinoBadges.hpp"
#include "mocks/EmoteController.hpp"
#include "mocks/TwitchIrcServer.hpp"
#include "mocks/UserData.hpp"
#include "providers/bttv/BttvEmotes.hpp"
#include "providers/bttv/BttvBadges.hpp"
#include "providers/ffz/FfzEmotes.hpp"
#include "providers/ffz/FfzBadges.hpp"
#include "providers/folhinha/FolhinhaBadges.hpp"
#include "providers/seventv/SeventvEmotes.hpp"
#include "providers/seventv/SeventvBadges.hpp"
#include "providers/seventv/SeventvPaints.hpp"
#include "providers/seventv/SeventvAPI.hpp"
#include "providers/seventv/SeventvPersonalEmotes.hpp"
#include "providers/seventv/SeventvPersonalLookup.hpp"
#include "singletons/Logging.hpp"
#include "singletons/ImageUploader.hpp"
#include "singletons/Resources.hpp"
#include "singletons/WindowManager.hpp"
#ifdef LEAFYRINO_BASELINE_USERCARD_PREVIEW
#    include "BaselineUserInfoPopup.hpp"
#else
#    include "providers/twitch/TwitchAccount.hpp"
#    include "widgets/dialogs/TwitchBadgePickerDialog.hpp"
#    include "widgets/dialogs/UsercardEquip.hpp"
#    ifdef NOCTIS_EQUIP_FIXTURE
#        include "mocks/Helix.hpp"
#    endif
#    include "widgets/dialogs/EmotePopup.hpp"
#    include "widgets/dialogs/SelectChannelDialog.hpp"
#    include "widgets/helper/ResizingTextEdit.hpp"
#    include "widgets/buttons/LabelButton.hpp"
#    include "widgets/helper/ChannelAvatarLabel.hpp"
#    include "widgets/Notebook.hpp"
#    include "messages/layouts/MessageLayoutElement.hpp"
#    include "messages/layouts/MessageLayout.hpp"
#    include "messages/layouts/BanHistoryMarker.hpp"
#    include "widgets/helper/PublicBanBatchQueue.hpp"
#    include "widgets/helper/PublicBanMarkers.hpp"
#    ifdef NOCTIS_PUBLIC_RELAY
#        include "common/network/PublicServerNoticeProtocol.hpp"
#        include "widgets/helper/PublicServerNoticeBanner.hpp"
#    endif
#    include "widgets/TooltipWidget.hpp"
#    include <QHoverEvent>
#    include <QGraphicsOpacityEffect>
#    include "NoctisTooltipChecks.hpp"
#    include "widgets/helper/MenuStyle.hpp"
#    include "UploadRoutingChecks.hpp"
#    include "UploadDraftChecks.hpp"
#    include "StartupHistoryChecks.hpp"
#    include "HistoryBadgeChecks.hpp"
#    include "widgets/helper/ServiceHealthCard.hpp"
#    include "HistoryChecks.hpp"
#    include "RolesChecks.hpp"
#    include "widgets/dialogs/UserInfoPopup.hpp"
#    include "widgets/dialogs/UsercardRoleButtons.hpp"
#    include "widgets/dialogs/UsercardInventory.hpp"
#    include "widgets/helper/UsercardResizeGrip.hpp"
#    include "widgets/helper/UsercardChrome.hpp"
#    include "widgets/helper/RoundAvatar.hpp"
#    include "providers/seventv/paints/LinearGradientPaint.hpp"
#    include "singletons/Settings.hpp"
#endif
#include "widgets/helper/ChannelView.hpp"
#include "widgets/helper/PinnedMessageBanner.hpp"
#include "widgets/helper/CornerBanners.hpp"
#ifdef NOCTIS_PUBLIC_RELAY
#    include "widgets/helper/PublicBanHistoryWidget.hpp"
#endif
#include "widgets/Label.hpp"
#include "widgets/splits/Split.hpp"
#include "singletons/helper/GifTimer.hpp"

#include <IrcMessage>
#include <QApplication>
#include <QAbstractButton>
#include <QThread>
#include <QCommandLineParser>
#include <QComboBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include "singletons/Paths.hpp"
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFontInfo>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include "util/WidgetHelpers.hpp"
#include "widgets/dialogs/WhatsNewDialog.hpp"
#include <QDialog>
#include "widgets/dialogs/ModerationWorkspaceDialog.hpp"

#include <QHeaderView>
#include <QItemSelectionModel>
#include <QPlainTextEdit>
#include <QResizeEvent>
#include <QTableWidget>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QCursor>
#include <QHelpEvent>
#include <QToolTip>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QVBoxLayout>
#include <QSaveFile>
#include <QScreen>
#include <QScopedValueRollback>
#include <QScrollArea>
#include <QScrollBar>
#include <QSplitter>
#include <QStyleFactory>
#include <QTabBar>
#include <QTabWidget>
#include <QTextBrowser>
#include <QTextEdit>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <array>
#include <cstdio>

#ifdef Q_OS_WIN
#    ifndef NOMINMAX
#        define NOMINMAX
#    endif
#    include <Windows.h>
#endif

#ifndef LEAFYRINO_BASELINE_USERCARD_PREVIEW
namespace chatterino {
#ifdef NOCTIS_PUBLIC_RELAY
class BanTimelineMotionTrace final : public QObject
{
public:
    BanTimelineMotionTrace(QWidget &popup, ChannelBanTimelineViewport &panel, QWidget &chip,
                           QScrollArea &scroll)
        : popup_(popup)
        , panel_(panel)
        , chip_(chip)
        , viewport_(*scroll.viewport())
        , scrollbar_(*scroll.verticalScrollBar())
        , initialGeometry_(popup.geometry())
        , initialFrame_(popup.frameGeometry())
        , initialChipY_(chip.mapTo(&this->viewport_, QPoint()).y())
        , minimumChipY_(this->initialChipY_)
        , maximumChipY_(this->initialChipY_)
        , paintedMinimumY_(this->initialChipY_)
        , paintedMaximumY_(this->initialChipY_)
    {
        this->popup_.installEventFilter(this);
        this->panel_.installEventFilter(this);
        this->viewport_.installEventFilter(this);
        this->chip_.installEventFilter(this);
        scroll.widget()->installEventFilter(this);
        connect(&this->scrollbar_, &QScrollBar::valueChanged, this, [this] {
            this->checkChipPosition();
        });
        this->startPhase(QStringLiteral("loading"));
    }

    void startPhase(QString name, bool opening = false)
    {
        if (!this->phaseName_.isEmpty())
            this->phases_.append(this->phaseMetrics());
        this->phaseName_ = std::move(name);
        this->phaseStartY_ = this->chipY();
        this->phaseMinimumY_ = this->phaseStartY_;
        this->phaseMaximumY_ = this->phaseStartY_;
        this->phaseStartScroll_ = this->scrollbar_.value();
        this->phaseStartRange_ = this->scrollbar_.maximum();
        this->phasePaintCount_ = 0;
        this->phasePaintedMinY_ = this->phaseStartY_;
        this->phasePaintedMaxY_ = this->phaseStartY_;
        this->heights_ = {this->shownHeight()};
        this->lastRawHeight_ = this->panel_.height();
        this->largestStep_ = 0;
        this->committedHiddenExtent_ = false;
        this->opening_ = opening;
        this->overlay_.clear();
        this->openingPaintTimes_.clear();
        this->timerTicks_.clear();
        this->overlayPaints_.clear();
        this->stableOpeningGeometry_ = true;
        this->openingClock_.start();
    }

    int shownHeight() const
    {
        return this->clipHeight(this->panel_.displayedHeight());
    }

    bool observeOpeningOverlay()
    {
        const auto overlays = this->viewport_.findChildren<QWidget *>(
            QStringLiteral("ChannelBanOpeningOverlay"), Qt::FindDirectChildrenOnly);
        const auto visible = std::find_if(overlays.begin(), overlays.end(), [](const auto *overlay) {
            return overlay->isVisible();
        });
        if (visible == overlays.end())
            return false;
        this->overlay_ = *visible;
        this->openingGeometry_ = this->panel_.geometry();
        this->openingRange_ = this->scrollbar_.maximum();
        this->overlay_->installEventFilter(this);
        if (auto *timer = this->overlay_->findChild<QTimer *>(Qt::FindDirectChildrenOnly))
            timer->installEventFilter(this);
#ifdef Q_OS_WIN
        if (auto *notifier = this->overlay_->findChild<QWinEventNotifier *>(Qt::FindDirectChildrenOnly))
            notifier->installEventFilter(this);
#endif
        return true;
    }

    void sampleSettledHeight()
    {
        this->sampleHeight(this->shownHeight());
    }

    QPixmap grabPresentation()
    {
        const QScopedValueRollback guard(this->grabbing_, true);
        return this->popup_.grab();
    }

    bool atStartHeight() const
    {
        return this->heights_.size() == 1 && this->shownHeight() == this->heights_.front();
    }

    bool grewSmoothly() const
    {
        return this->heights_.size() >= 4 && this->largestStep_ <= MaxVisibleStep &&
               std::is_sorted(this->heights_.begin(), this->heights_.end());
    }

    bool shrankSmoothly() const
    {
        return this->heights_.size() >= 4 && this->largestStep_ <= MaxVisibleStep &&
               std::is_sorted(this->heights_.rbegin(), this->heights_.rend());
    }

    int largestVisibleStep() const
    {
        return this->largestStep_;
    }

    bool committedHiddenExtent() const
    {
        return this->committedHiddenExtent_;
    }

    bool openingWithoutReflow() const
    {
        return this->openingPaintTimes_.size() >= 4 && this->stableOpeningGeometry_;
    }

    bool pacedOpening() const
    {
        return this->openingPaintTimes_.size() >= 14 &&
               this->medianOpeningGapMs() < 25 && this->maxOpeningGapMs() < 100;
    }

    QJsonObject openingMetrics() const
    {
        return {{"paintedFrames", this->openingPaintTimes_.size()},
                {"medianPaintGapMs", this->medianOpeningGapMs()},
                {"maxPaintGapMs", this->maxOpeningGapMs()},
                {"constantLayout", this->stableOpeningGeometry_},
                {"timerTicks", this->timerTicks_.size()},
                {"rawOverlayPaints", this->overlayPaints_.size()},
                {"medianTimerMs", medianGapMs(this->timerTicks_)},
                {"medianRawPaintMs", medianGapMs(this->overlayPaints_)}};
    }

    bool stationaryChip() const
    {
        return this->paintCount_ > 0 && this->paintedMinimumY_ == this->initialChipY_ &&
               this->paintedMaximumY_ == this->initialChipY_ && this->chipY() == this->initialChipY_;
    }

    QJsonObject anchorMetrics() const
    {
        auto phases = this->phases_;
        phases.append(this->phaseMetrics());
        const int endY = this->chipY();
        return {{"initialY", this->initialChipY_}, {"finalY", endY},
                {"minY", std::min(this->minimumChipY_, endY)},
                {"maxY", std::max(this->maximumChipY_, endY)},
                {"paintedMinY", this->paintedMinimumY_}, {"paintedMaxY", this->paintedMaximumY_},
                {"paints", this->paintCount_},
                {"viewportHeight", this->viewport_.height()}, {"phases", std::move(phases)}};
    }

    bool stationaryPopup() const
    {
        return !this->popupChanged_ && this->popup_.geometry() == this->initialGeometry_ &&
               this->popup_.frameGeometry() == this->initialFrame_;
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (this->opening_ && this->overlay_ && watched->parent() == this->overlay_.data() &&
            (event->type() == QEvent::Timer || event->type() == QEvent::WinEventAct))
            this->timerTicks_.append(this->openingClock_.nsecsElapsed());
        if (event->type() == QEvent::Paint && !this->grabbing_ && watched != &this->popup_ &&
            (!this->opening_ || watched == this->overlay_.data()))
        {
            const int y = this->chipY();
            this->paintedMinimumY_ = this->paintCount_ ? std::min(this->paintedMinimumY_, y) : y;
            this->paintedMaximumY_ = this->paintCount_ ? std::max(this->paintedMaximumY_, y) : y;
            this->phasePaintedMinY_ = this->phasePaintCount_ ? std::min(this->phasePaintedMinY_, y) : y;
            this->phasePaintedMaxY_ = this->phasePaintCount_ ? std::max(this->phasePaintedMaxY_, y) : y;
            ++this->paintCount_;
            ++this->phasePaintCount_;
            if (this->opening_)
            {
                this->overlayPaints_.append(this->openingClock_.nsecsElapsed());
                this->stableOpeningGeometry_ &= this->panel_.geometry() == this->openingGeometry_ &&
                                                this->scrollbar_.maximum() == this->openingRange_;
                // This event precedes the overlay's paintEvent; displayedHeight
                // reports the preceding completed presentation, not a timer tick.
                if (this->sampleHeight(this->shownHeight()))
                    this->openingPaintTimes_.append(this->openingClock_.nsecsElapsed());
            }
        }
        else if (watched == &this->popup_ &&
            (event->type() == QEvent::Move || event->type() == QEvent::Resize))
        {
            this->popupChanged_ = true;
        }
        else if (watched == &this->panel_ && event->type() == QEvent::Resize)
        {
            this->checkChipPosition();
            const int rawHeight = static_cast<QResizeEvent *>(event)->size().height();
            // Opening prepares the live geometry before painting the
            // transition. The overlay, not this resize, is the next frame.
            if (!this->opening_)
            {
                const int height = this->shownHeight();
                if (std::abs(rawHeight - this->lastRawHeight_) > this->viewport_.height() &&
                    std::abs(height - this->heights_.back()) <= 1)
                {
                    this->committedHiddenExtent_ = true;
                }
                this->sampleHeight(height);
            }
            this->lastRawHeight_ = rawHeight;
        }
        return QObject::eventFilter(watched, event);
    }

private:
    static constexpr int MaxVisibleStep = 65;

    int clipHeight(int extent) const
    {
        const int top = this->panel_.mapTo(&this->viewport_, QPoint()).y();
        const int bottom = std::min(this->viewport_.height(), top + extent);
        return std::max(0, bottom - std::max(0, top));
    }

    bool sampleHeight(int height)
    {
        const int step = std::abs(height - this->heights_.back());
        this->largestStep_ = std::max(this->largestStep_, step);
        if (step == 0)
            return false;
        this->heights_.append(height);
        return true;
    }

    QList<qint64> openingGaps() const
    {
        QList<qint64> gaps;
        for (qsizetype i = 1; i < this->openingPaintTimes_.size(); ++i)
            gaps.append(this->openingPaintTimes_[i] - this->openingPaintTimes_[i - 1]);
        return gaps;
    }

    static qreal medianGapMs(const QList<qint64> &samples)
    {
        QList<qint64> gaps;
        for (qsizetype i = 1; i < samples.size(); ++i)
            gaps.append(samples[i] - samples[i - 1]);
        if (gaps.isEmpty())
            return 0;
        std::sort(gaps.begin(), gaps.end());
        return gaps[gaps.size() / 2] / 1e6;
    }

    qreal medianOpeningGapMs() const
    {
        return medianGapMs(this->openingPaintTimes_);
    }

    qreal maxOpeningGapMs() const
    {
        const auto gaps = this->openingGaps();
        return gaps.isEmpty() ? 0 : *std::max_element(gaps.begin(), gaps.end()) / 1e6;
    }

    void checkChipPosition()
    {
        const int y = this->chipY();
        this->minimumChipY_ = std::min(this->minimumChipY_, y);
        this->maximumChipY_ = std::max(this->maximumChipY_, y);
        this->phaseMinimumY_ = std::min(this->phaseMinimumY_, y);
        this->phaseMaximumY_ = std::max(this->phaseMaximumY_, y);
    }

    int chipY() const
    {
        return this->chip_.mapTo(&this->viewport_, QPoint()).y();
    }

    QJsonObject phaseMetrics() const
    {
        const int endY = this->chipY();
        return {{"phase", this->phaseName_},
                {"startY", this->phaseStartY_}, {"endY", endY},
                {"minY", std::min(this->phaseMinimumY_, endY)},
                {"maxY", std::max(this->phaseMaximumY_, endY)},
                {"paintedMinY", this->phasePaintedMinY_}, {"paintedMaxY", this->phasePaintedMaxY_},
                {"paints", this->phasePaintCount_},
                {"opening", this->openingMetrics()},
                {"scrollStart", this->phaseStartScroll_}, {"scrollEnd", this->scrollbar_.value()},
                {"rangeStart", this->phaseStartRange_}, {"rangeEnd", this->scrollbar_.maximum()}};
    }

    QWidget &popup_;
    ChannelBanTimelineViewport &panel_;
    QWidget &chip_;
    QWidget &viewport_;
    QScrollBar &scrollbar_;
    QRect initialGeometry_;
    QRect initialFrame_;
    int initialChipY_;
    int minimumChipY_;
    int maximumChipY_;
    int paintedMinimumY_;
    int paintedMaximumY_;
    int paintCount_ = 0;
    QString phaseName_;
    QJsonArray phases_;
    int phaseStartY_ = 0;
    int phaseMinimumY_ = 0;
    int phaseMaximumY_ = 0;
    int phaseStartScroll_ = 0;
    int phaseStartRange_ = 0;
    int phasePaintCount_ = 0;
    int phasePaintedMinY_ = 0;
    int phasePaintedMaxY_ = 0;
    QList<int> heights_;
    int lastRawHeight_ = 0;
    int largestStep_ = 0;
    bool committedHiddenExtent_ = false;
    bool opening_ = false;
    QPointer<QWidget> overlay_;
    QElapsedTimer openingClock_;
    QList<qint64> openingPaintTimes_;
    QList<qint64> timerTicks_;
    QList<qint64> overlayPaints_;
    QRect openingGeometry_;
    int openingRange_ = 0;
    bool stableOpeningGeometry_ = true;
    bool grabbing_ = false;
    bool popupChanged_ = false;
};

struct PublicBanMarkersTestAccess {
    static bool resolvedHistoryHidesBadge()
    {
        PublicBanMarkers markers(nullptr);
        const QString uid = QStringLiteral("121212");
        markers.saveCount(uid, 3, 0);
        if (markers.markerCount(uid) != 0 || markers.cachedCount(uid) != 3 ||
            markers.relayout_.isActive())
            return false;
        markers.saveCount(uid, 3, 1);
        if (markers.markerCount(uid) != 3 || !markers.relayout_.isActive())
            return false;
        markers.relayout_.stop();
        markers.reconcileHistory(uid, 3, false, false);
        if (markers.markerCount(uid) != 3)
            return false;
        markers.batchInFlight_.append(uid);
        markers.reconcileHistory(uid, 3, true, false);
        if (markers.markerCount(uid) || markers.cachedCount(uid) != 3 ||
            !markers.relayout_.isActive() || !markers.superseded_.contains(uid))
            return false;
        markers.reconcileHistory(uid, 4, true, true);
        if (markers.markerCount(uid) || markers.cachedCount(uid))
            return false;
        markers.saveCount(uid, 4, 2);
        markers.relayout_.stop();
        markers.results_.object(uid)->expires = -1;
        markers.nextExpiry_ = -1;
        if (markers.markerCount(uid) || markers.cachedCount(uid))
            return false;
        markers.expireMarkers();
        return markers.relayout_.isActive() && !markers.results_.contains(uid);
    }
};
#endif
struct EmotePickerPreviewCheck {
    static bool run(const QString &path)
    {
        if (qEnvironmentVariableIsSet("NOCTIS_PICKER_UI_SCALE"))
            getSettings()->uiScale.setValue(qEnvironmentVariable("NOCTIS_PICKER_UI_SCALE").toFloat());
        EmotePopup popup;
        popup.setAttribute(Qt::WA_DontShowOnScreen);
        popup.loadChannel(std::make_shared<Channel>("dangerlyoha", Channel::Type::None));
        popup.resize(460, 600);
        popup.show();
        owntimeout::pump(120);
        const auto favourites = popup.favouritesView_->underlyingChannel()->getMessageSnapshot();
        const auto *hint = favourites.empty() || favourites.front()->elements.empty() ? nullptr :
            dynamic_cast<const TextElement *>(favourites.front()->elements.front().get());
        const bool favouritesLocalized = hint && hint->words().join(' ') ==
            uiText("No favourites. You can add them by Ctrl+clicking on an Emote or marking it as favourite in the context menu");
        const auto emojiRows = popup.viewEmojis_->underlyingChannel()->getMessageSnapshot();
        bool componentLocalized = false;
        for (const auto &row : emojiRows)
            if (!row->elements.empty())
                if (const auto *label = dynamic_cast<const TextElement *>(row->elements.front().get()))
                    componentLocalized |= label->words().join(' ') == uiText("Component");
        if (activeUiLanguage() == "ru")
            for (const auto *category : {"Activities", "Animals & Nature", "Component", "Flags", "Food & Drink",
                                          "Objects", "People & Body", "Smileys & Emotion", "Symbols", "Travel & Places"})
                componentLocalized &= uiText(category) != QString::fromLatin1(category);
        const bool title = !popup.windowTitle().contains('#') &&
            popup.titleChannel_->text() == "dangerlyoha" &&
            popup.titleAvatar_->isVisible() && !popup.titleAvatar_->pixmap().isNull() &&
            popup.titleAvatar_->geometry().right() < popup.titleChannel_->geometry().left();
        const bool searchStyle = popup.search_->styleSheet().contains("border-radius") &&
            popup.search_->font() == getApp()->getFonts()->getFont(FontStyle::ChatMedium, popup.scale());
        const bool compact = popup.searchRow_->height() <= popup.search_->height() + 12 &&
            popup.notebook_->height() >= popup.getLayoutContainer()->height() - popup.searchRow_->height() - 24
                - (popup.hasCustomWindowFrame() ? 0 : popup.titleRow_->height());
        popup.notebook_->select(popup.channelEmotesView_);
        const bool animated = popup.channelEmotesView_->findChild<QWidget *>("NotebookTabTransition") != nullptr;
        owntimeout::pump(150);
        const bool finished = !popup.channelEmotesView_->findChild<QWidget *>("NotebookTabTransition");
        TextElement creator("TestEmote", MessageElementFlag::AlwaysShow);
        ImageLayoutElement element(creator, getEmptyImagePtr(), QSizeF(20, 20));
        element.setLink(Link(Link::InsertText, "TestEmote"));
        QString inserted;
        auto connection = popup.linkClicked.connect([&](const Link &link) { inserted = link.value; });
        popup.channelEmotesView_->elementClicked.invoke(&element, Qt::NoModifier);
        const bool selection = inserted == "TestEmote" &&
            popup.channelEmotesView_->findChild<QWidget *>("EmotePickerSelectionFeedback");
        owntimeout::pump(240);
        const bool selectionFinished = !popup.channelEmotesView_->findChild<QWidget *>("EmotePickerSelectionFeedback");
        popup.search_->setText("TestEmote");
        const bool search = popup.searchView_->isVisible() && !popup.notebook_->isVisible();
        popup.search_->clear();
        const bool restored = popup.notebook_->isVisible() && !popup.searchView_->isVisible();
        popup.notebook_->select(popup.subEmotesView_);
        owntimeout::pump(150);
        static const QPixmap fixtureImage = [] {
            QPixmap pixmap(36, 36);
            pixmap.fill(Qt::transparent);
            QPainter painter(&pixmap);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor("#7765b0"));
            painter.drawEllipse(QRect(2, 2, 32, 32));
            painter.setBrush(QColor("#ebd4a7"));
            painter.drawEllipse(QRect(9, 10, 6, 6));
            painter.drawEllipse(QRect(21, 10, 6, 6));
            painter.drawRoundedRect(10, 23, 16, 4, 2, 2);
            return pixmap;
        }();
        const auto image = Image::fromResourcePixmap(fixtureImage, 1);
        const auto emote = std::make_shared<Emote>(Emote{
            .name = EmoteName{"TestEmote"},
            .images = ImageSet{image, image, image},
            .tooltip = Tooltip{"TestEmote"}});
        const auto previousCatalog = getApp()->getBttvEmotes()->emotes();
        auto freshCatalog = std::make_shared<EmoteMap>();
        for (int i = 0; i < 121; ++i)
        {
            auto item = std::make_shared<Emote>(*emote);
            item->name = EmoteName{QStringLiteral("Fixture_%1").arg(i)};
            freshCatalog->emplace(item->name, item);
        }
        getApp()->getBttvEmotes()->setEmotes(freshCatalog);
        owntimeout::pump(420);
        size_t catalogCount = 0;
        size_t largestBatch = 0;
        for (const auto &row : popup.globalEmotesView_->underlyingChannel()->getMessageSnapshot())
        {
            size_t batch = 0;
            for (const auto &element : row->elements)
            {
                const auto *item = dynamic_cast<const EmoteElement *>(element.get());
                if (item && item->getEmote()->name.string.startsWith("Fixture_"))
                    ++batch;
            }
            catalogCount += batch;
            largestBatch = std::max(largestBatch, batch);
        }
        const bool lateCatalog = catalogCount == 121 && largestBatch <= 48;
        // Deliver real Tab key events to a visible chat editor with a
        // focusable neighbour: an ignored key would escape to its parent.
        popup.hide();
        QWidget focusHost;
        auto *focusLayout = new QVBoxLayout(&focusHost);
        auto *editor = new ResizingTextEdit;
        auto *nextControl = new QPushButton("Next", &focusHost);
        focusLayout->addWidget(editor);
        focusLayout->addWidget(nextControl);
        auto tabRoom = std::make_shared<TwitchChannel>("tab_completion_fixture");
        editor->setCompleter(new QCompleter(tabRoom->completionModel));
        focusHost.show();
        focusHost.activateWindow();
        QApplication::setActiveWindow(&focusHost);
        editor->setFocus(Qt::OtherFocusReason);
        owntimeout::pump(100);
        const bool initiallyFocused = editor->hasFocus();
        editor->setPlainText("Fixture_12");
        editor->moveCursor(QTextCursor::End);
        QKeyEvent tabKey(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier);
        QApplication::sendEvent(editor, &tabKey);
        owntimeout::pump(50);
        std::fprintf(stderr, "Tab event: initially-focused=%d accepted=%d focused=%d text=%s\n",
                     initiallyFocused, tabKey.isAccepted(), editor->hasFocus(),
                     qPrintable(editor->toPlainText()));
        const bool completedAndFocused = tabKey.isAccepted() && editor->hasFocus() &&
            editor->toPlainText().startsWith("Fixture_12") &&
            editor->toPlainText().endsWith(' ') &&
            editor->toPlainText() != "Fixture_12";
        QKeyEvent typedKey(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier, "a");
        if (auto *focused = QApplication::focusWidget())
        {
            QApplication::sendEvent(focused, &typedKey);
        }
        const bool continuedTyping = editor->hasFocus() && editor->toPlainText().endsWith(" a");
        editor->setPlainText("zqNoctisUnknownEmote");
        editor->moveCursor(QTextCursor::End);
        QKeyEvent backTabKey(QEvent::KeyPress, Qt::Key_Backtab, Qt::ShiftModifier);
        QApplication::sendEvent(editor, &backTabKey);
        const bool noMatchFocused = backTabKey.isAccepted() && editor->hasFocus();
        const bool tabFocus = completedAndFocused && continuedTyping && noMatchFocused;
        focusHost.close();
        popup.show();
        std::fprintf(stderr, "Tab focus: completed=%d typing=%d no-match=%d\n",
                     completedAndFocused, continuedTyping, noMatchFocused);
        getApp()->getBttvEmotes()->setEmotes(previousCatalog);
        owntimeout::pump(420);
        auto sub = popup.subEmotesView_->underlyingChannel();
        sub->clearMessages();
        for (const auto &name : {"dangerlyoha", "morphe_ya", "kopsteep"})
        {
            MessageBuilder header;
            header->flags.set(MessageFlag::Centered);
            header.emplace<TextElement>(name, MessageElementFlag::Text);
            sub->addMessage(header.release(), MessageContext::Original);
            MessageBuilder row;
            row->flags.set(MessageFlag::Centered);
            row->flags.set(MessageFlag::DisableCompactEmotes);
            for (int i = 0; i < 19; ++i)
                row.emplace<EmoteElement>(emote, MessageElementFlags{MessageElementFlag::AlwaysShow, MessageElementFlag::Emote})
                    ->setLink(Link(Link::InsertText, "TestEmote"));
            sub->addMessage(row.release(), MessageContext::Original);
        }
        owntimeout::pump(120);
        popup.grab().save(path);
        const bool paused = activeUiLanguage() == "ru"
            ? uiText("Paused") == QString::fromUtf8("Пауза") : uiText("Paused") == "Paused";
        Split split(nullptr);
        split.setAttribute(Qt::WA_DontShowOnScreen);
        auto channel = std::make_shared<TwitchChannel>("room_modes_fixture");
        split.setChannel(IndirectChannel(std::static_pointer_cast<Channel>(channel)));
        TwitchChannelTestAccess::setSlowAndFollowerMode(*channel, 3, 60);
        split.resize(620, 280);
        split.show();
        owntimeout::pump(120);
        const auto *modes = dynamic_cast<LabelButton *>(split.findChild<QWidget *>("RoomModesButton"));
        const auto expected = activeUiLanguage() == "ru"
            ? QString::fromUtf8("Слоу-мод 3 с · Фолловеры 1 ч") : QStringLiteral("slow 3 s · followers 1 h");
        const bool roomModes = modes && modes->text() == expected && modes->isVisible();
        getSettings()->alwaysExpandPinnedMessages.setValue(false);
        MessageBuilder pinned;
        pinned->id = "alignment-fixture-message";
        pinned.emplace<TextElement>(QString("Pinned message with enough words to wrap. ").repeated(10),
                                   MessageElementFlag::Text);
        channel->addMessage(pinned.release(), MessageContext::Original);
        channel->setPinnedMessage(TwitchChannel::PinnedMessage{
            .pinId = "alignment-fixture",
            .messageId = "alignment-fixture-message",
            .text = QString("Pinned message with enough words to wrap. ").repeated(10),
            .authorLogin = "fixture_author",
            .pinnerName = "fixture_mod"});
        owntimeout::pump(150);
        const auto *pinner = split.findChild<QWidget *>("PinnedMessageAuthor");
        const auto *more = split.findChild<QLabel *>("PinnedMessageMore");
        const bool pinAligned = pinner && more && more->isVisible() &&
            std::abs(pinner->geometry().center().y() - more->geometry().center().y()) <= 1;
        auto *pinBanner = split.findChild<PinnedMessageBanner *>();
        const auto *pinView = pinBanner ? pinBanner->findChild<ChannelView *>() : nullptr;
        const bool pinBadgePolicy = pinView && !pinView->showsBanHistoryMarkers() &&
                                    split.getChannelView().showsBanHistoryMarkers();
        std::fprintf(stderr, "pinned preview ban markers suppressed=%d\n", pinBadgePolicy);
        split.grab().save(path + ".pin.png");
        split.getChannelView().pause(PauseReason::Mouse);
        split.grab().save(path + ".modes.png");
        getSettings()->bannerStackMode.setValue(0);
        getSettings()->pollBannerContentScale.setValue(1.25F);
        getSettings()->predictionBannerContentScale.setValue(1.25F);
        const auto now = QDateTime::currentDateTimeUtc();
        channel->setActivePoll(TwitchChannel::PollEvent{
            .id = "banner-font-poll", .title = "One < two", .status = "ACTIVE",
            .choices = {{.id = "a", .title = "A"}, {.id = "b", .title = "B"}},
            .durationSeconds = 90, .createdAt = now, .endsAt = now.addSecs(90)});
        channel->setActivePrediction(TwitchChannel::PredictionEvent{
            .id = "banner-font-prediction", .title = "Three > two", .status = "LOCKED",
            .outcomes = {{.id = "a", .title = "A"}, {.id = "b", .title = "B"}},
            .createdAt = now});
        owntimeout::pump(120);
        auto *pollTitle = split.findChild<QLabel *>("PollTitle");
        auto *predictionTitle = split.findChild<QLabel *>("PredictionTitle");
        const auto titleMatches = [&] {
            const auto expectedFont = getApp()->getFonts()->getFont(
                FontStyle::ChatMediumBold, split.scale() * 1.25F);
            for (const auto *label : {pollTitle, predictionTitle})
            {
                if (!label || !label->isVisible() || label->textFormat() != Qt::PlainText ||
                    label->font().family() != expectedFont.family() ||
                    label->font().pointSizeF() != expectedFont.pointSizeF() ||
                    label->height() < label->fontMetrics().height())
                    return false;
            }
            return true;
        };
        const bool bannerTitles = titleMatches();
        getSettings()->chatFontSize.setValue(getSettings()->chatFontSize.getValue() + 4);
        owntimeout::pump(200);
        const bool resizedBanners = titleMatches() && pinner && more &&
            pinner->font().pointSizeF() == more->font().pointSizeF();
        std::fprintf(stderr, "banner typography: initial=%d after-font-change=%d\n",
                     bannerTitles, resizedBanners);
        split.grab().save(path + ".banners.png");
        split.setChannel(IndirectChannel(Channel::getEmpty()));
        // Exercise the real compact selector with a light chat preference,
        // rather than the enlarged font used for the banner test above.
        const auto previousChatWeight = getSettings()->chatFontWeight.getValue();
        const auto previousChatSize = getSettings()->chatFontSize.getValue();
        getSettings()->chatFontWeight.setValue(QFont::Normal);
        getSettings()->chatFontSize.setValue(previousChatSize - 4);
        SelectChannelDialog selector;
        selector.setSelectedChannel({});
        selector.setAttribute(Qt::WA_DontShowOnScreen);
        selector.show();
        owntimeout::pump(100);
        bool controlsReadable = true;
        int visibleControls = 0;
        for (auto *widget : selector.getLayoutContainer()->findChildren<QWidget *>())
        {
            if (widget->isVisible() &&
                (qobject_cast<QRadioButton *>(widget) ||
                 qobject_cast<QCheckBox *>(widget) ||
                 qobject_cast<QLineEdit *>(widget) ||
                 qobject_cast<QPushButton *>(widget) ||
                 qobject_cast<QLabel *>(widget)))
            {
                ++visibleControls;
                controlsReadable &= widget->font().weight() >= QFont::DemiBold;
            }
        }
        const bool selectorStyled =
            selector.getLayoutContainer()->styleSheet().contains("border-radius") &&
            selector.getLayoutContainer()->font().family() ==
                getApp()->getFonts()->getFont(FontStyle::ChatMedium, 1).family() &&
            selector.getLayoutContainer()->font().weight() >= QFont::DemiBold &&
            visibleControls >= 10 && controlsReadable &&
            selector.width() <= 650 && selector.height() <= 750;
        selector.grab().save(path + ".channel-selector.png");
        selector.close();
        getSettings()->chatFontSize.setValue(previousChatSize);
        getSettings()->chatFontWeight.setValue(previousChatWeight);
        std::fprintf(stderr, "selector typography: visible=%d readable=%d\n",
                     visibleControls, controlsReadable);
        std::fprintf(stderr, "late emote catalog=%d count=%zu batch=%zu; selector styled=%d\n",
                     lateCatalog, catalogCount, largestBatch, selectorStyled);
        std::fprintf(stderr, "emote picker title=%d search-style=%d compact=%d tab=%d/%d insertion=%d/%d search=%d/%d pause=%d room-modes=%d\n",
                     title, searchStyle, compact, animated, finished, selection, selectionFinished, search, restored, paused, roomModes);
        return title && searchStyle && compact && animated && finished && selection && selectionFinished && search && restored && paused && roomModes &&
            favouritesLocalized && componentLocalized && pinAligned && pinBadgePolicy && bannerTitles && resizedBanners &&
            lateCatalog && selectorStyled && tabFocus;
    }
};
struct BadgePickerPreviewCheck {
    static TwitchBadgePickerDialog *offlinePicker()
    {
        auto *picker = new TwitchBadgePickerDialog(nullptr);
        picker->initialFetchDone_ = true;
        picker->setAttribute(Qt::WA_DontShowOnScreen);
        return picker;
    }

    static bool checkGridReuse(const GqlBadge &sample)
    {
        auto channel = std::make_shared<TwitchChannel>("grid_fixture");
        TwitchBadgePickerDialog dialog(channel.get());
        dialog.initialFetchDone_ = true;
        dialog.badges_.useCustomChannelBadge = true;
        for (int i = 0; i < 350; ++i)
        {
            auto item = sample;
            item.title = QStringLiteral("Owned %1").arg(i);
            item.setID = QStringLiteral("test-set-%1").arg(i);
            dialog.badges_.availableGlobal.append(item);
            dialog.badges_.availableChannel.append(item);
        }
        dialog.rebuildContent();
        dialog.show();
        const auto countVisible = [&] {
            int count = 0;
            for (auto *button :
                 dialog.contentWidget_->findChildren<QPushButton *>())
            {
                if (button->accessibleName().startsWith("Owned ") &&
                    button->isVisible())
                {
                    ++count;
                }
            }
            return count;
        };
        using View = TwitchBadgePickerDialog::View;
        for (auto view : {View::GlobalBadges, View::ChannelBadges})
        {
            if (dialog.view_ != view)
            {
                dialog.switchView(view);
            }
            owntimeout::pump(200);
            QPointer<QPushButton> last;
            for (auto *button :
                 dialog.contentWidget_->findChildren<QPushButton *>())
            {
                if (button->accessibleName() == "Owned 349")
                {
                    last = button;
                }
            }
            const auto children =
                dialog.contentWidget_->findChildren<QWidget *>().size();
            if (!last || !last->isEnabled() || countVisible() != 350)
            {
                return false;
            }
            dialog.searchInput_->setText("OWNED 349");
            owntimeout::pump(20);
            if (!last || !last->isVisible() || countVisible() != 1)
            {
                return false;
            }
            for (int i = 0; i < 8; ++i)
            {
                dialog.searchInput_->setText(QStringLiteral("absent%1").arg(i));
            }
            owntimeout::pump(20);
            auto *empty = dialog.findChild<QLabel *>("TwitchBadgePickerEmpty");
            if (!last || last->isVisible() || !empty || !empty->isVisible() ||
                countVisible() != 0 ||
                children !=
                    dialog.contentWidget_->findChildren<QWidget *>().size())
            {
                return false;
            }
            dialog.searchInput_->setText("TEST-set-349");
            owntimeout::pump(20);
            if (!last || !last->isVisible() || countVisible() != 1)
            {
                return false;
            }
            dialog.searchInput_->clear();
            dialog.resize(
                dialog.width() + (view == View::GlobalBadges ? 100 : -100),
                dialog.height());
            owntimeout::pump(80);
            if (!last || !last->isVisible() || countVisible() != 350 ||
                dialog.scrollArea_->horizontalScrollBar()->maximum() > 0 ||
                !dialog.scrollArea_->verticalScrollBar()->maximum())
            {
                return false;
            }
        }
        return true;
    }

    static bool checkAccountNames()
    {
        auto channel = std::make_shared<TwitchChannel>("badge_names_fixture");
        TwitchBadgePickerDialog dialog(channel.get());
        const auto addHistoryName = [&](const QString &id, const QString &login,
                                        const QString &name) {
            MessageBuilder builder;
            builder->userID = id;
            builder->loginName = login;
            builder->displayName = name;
            channel->addMessage(builder.release(), MessageContext::Repost);
        };

        TwitchAccount account("case_fixture", {}, {}, "900020");
        const bool loginFallback = dialog.resolveSelfDisplayName(account) ==
                                   "case_fixture";
        addHistoryName("900020", "case_fixture", "CASE_Fixture");
        addHistoryName("900020", "old_login", "Old_Login");
        addHistoryName("900021", "case_fixture", "Case_FIXTURE");
        const bool historyFallback = dialog.resolveSelfDisplayName(account) ==
                                     "CASE_Fixture";
        account.setDisplayName("900020", "case_fixture", "Case_Fixture");
        const bool verified = dialog.resolveSelfDisplayName(account) ==
                              "Case_Fixture" &&
                              account.getUserName() == "case_fixture";
        account.setDisplayName("900020", "case_fixture", "case_fixture");
        const bool lowercase = dialog.resolveSelfDisplayName(account) ==
                               "case_fixture";

        // The fixture's TwitchUsers returns a lowercase `forsen` for every ID.
        TwitchAccount cached("forsen", {}, {}, "900022");
        const bool cacheFallback = dialog.resolveSelfDisplayName(cached) ==
                                   "forsen";
        cached.setDisplayName("900022", "forsen", "Forsen");
        const bool cachePrecedence = dialog.resolveSelfDisplayName(cached) ==
                                     "Forsen";
        std::fprintf(stderr, "picker account names: login=%d history=%d verified=%d lowercase=%d cache=%d cache-precedence=%d\n",
                     loginFallback, historyFallback, verified, lowercase,
                     cacheFallback, cachePrecedence);
        return loginFallback && historyFallback && verified && lowercase &&
               cacheFallback && cachePrecedence;
    }

    static bool run(const QString &path)
    {
        if (qEnvironmentVariableIsSet("NOCTIS_PICKER_UI_SCALE"))
            getSettings()->uiScale.setValue(qEnvironmentVariable("NOCTIS_PICKER_UI_SCALE").toFloat());
        if (qEnvironmentVariableIsSet("NOCTIS_PICKER_FONT_SIZE"))
            getSettings()->chatFontSize.setValue(qEnvironmentVariableIntValue("NOCTIS_PICKER_FONT_SIZE"));
        if (!checkAccountNames())
            return false;
        QPointer<TwitchBadgePickerDialog> dialog(new TwitchBadgePickerDialog(nullptr));
        dialog->initialFetchDone_ = true;
        GqlBadge badge;
        badge.setID = "fixture-owned";
        badge.version = "1";
        badge.title = "Fixture badge";
        badge.image4x = QUrl::fromLocalFile(path + ".asset.png").toString();
        QImage asset(72, 72, QImage::Format_ARGB32);
        asset.fill(QColor("#529bea"));
        if (!asset.save(path + ".asset.png"))
            return false;
        if (!checkGridReuse(badge))
        {
            std::fprintf(stderr, "badge picker grid reuse failed\n");
            return false;
        }
        dialog->badges_.availableGlobal.append(badge);
        dialog->rebuildContent();
        dialog->show();
        owntimeout::pump(120);
        const auto surface = dialog->grab().toImage();
        surface.save(path);
        const bool rounded = surface.pixelColor(0, 0).alpha() == 0 &&
            surface.pixelColor(surface.width()/2, surface.height()/2).alpha() == 255;
        for (auto *tile : dialog->findChildren<QPushButton *>())
        {
            if (!tile->isVisible() || tile->accessibleName() != badge.title)
                continue;
            QHoverEvent enter(QEvent::HoverEnter, QPointF(5,5), tile->mapToGlobal(QPoint(5,5)), QPointF(-1,-1));
            QApplication::sendEvent(tile, &enter);
            owntimeout::pump(250);
            if (!dialog) return false;
            const auto preview = dialog->badgePreview_->grab().toImage();
            preview.save(path + ".preview.png");
            bool imageShown = false;
            for (int y = 0; y < preview.height() && !imageShown; ++y)
                for (int x = 0; x < preview.width() && !imageShown; ++x)
                    imageShown = preview.pixelColor(x, y) == QColor("#529bea");
            const bool shown = dialog->badgePreview_->isVisible() && imageShown;
            QEvent leave(QEvent::HoverLeave);
            QApplication::sendEvent(tile, &leave);
            const bool previewClosed = !dialog->badgePreview_->isVisible();
            dialog->badges_.selectedGlobalBadge = badge;
            dialog->animateBadgeApplied(badge, TwitchBadgePickerDialog::View::GlobalBadges);
            const bool applying = tile->graphicsEffect() && tile->graphicsEffect()->isEnabled();
            owntimeout::pump(260);
            const bool applied = !tile->graphicsEffect();
            dialog->switchView(TwitchBadgePickerDialog::View::ChannelBadges);
            const bool tabAnimation = dialog->contentWidget_->graphicsEffect() != nullptr;
            const auto *setting = dialog->findChild<QLabel *>("TwitchBadgePickerSettingLabel");
            const bool translated = setting && setting->text() == uiText("Use Custom Badge for This Channel");
            const bool fontMatches = setting && setting->font().family() ==
                getApp()->getFonts()->getFont(FontStyle::ChatMedium, dialog->scale()).family() &&
                dialog->globalTabButton_->font().family() == setting->font().family();
            owntimeout::pump(240);
            const bool finished = !dialog->contentWidget_->graphicsEffect();
            const auto seven = dialog->sevenTabButton_;
            const bool tabs = seven->isVisible() && seven->text() == "7TV" &&
                seven->mapTo(dialog, QPoint{}).y() == dialog->colorTabButton_->mapTo(dialog, QPoint{}).y() &&
                seven->mapTo(dialog, QPoint{}).x() > dialog->colorTabButton_->mapTo(dialog, QPoint{}).x() &&
                !seven->isEnabled();
            dialog->grab().save(path + ".tabs.png");
            std::fprintf(stderr, "picker: rounded=%d hover=%d closed=%d animation=%d/%d translated=%d font=%d tabs=%d/%d/%d columns=%d\n",
                         rounded, shown, previewClosed, applying, applied, translated, fontMatches, tabs, tabAnimation, finished, dialog->badgeGridColumns());
            const auto drag = [&](QPoint edge, QPoint delta) {
                auto *grip = dialog->childAt(edge);
                if (grip != dialog->resizeGrip_)
                    return false;
                const auto global = grip->mapToGlobal(edge);
                QMouseEvent press(QEvent::MouseButtonPress, edge, global,
                                  Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                QApplication::sendEvent(grip, &press);
                QMouseEvent move(QEvent::MouseMove, edge + delta, global + delta,
                                 Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
                QApplication::sendEvent(grip, &move);
                QMouseEvent release(QEvent::MouseButtonRelease, edge + delta, global + delta,
                                    Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(grip, &release);
                owntimeout::pump(70);
                return true;
            };
            const auto initial = dialog->geometry();
            const auto initialViewport = dialog->scrollArea_->viewport()->size();
            const auto columns = dialog->badgeGridColumns();
            const bool grabbed = drag(dialog->rect().bottomRight(), QPoint(155, 95));
            const auto enlarged = dialog->geometry();
            const auto enlargedViewport = dialog->scrollArea_->viewport()->size();
            const bool expanded = grabbed && enlarged.topLeft() == initial.topLeft() &&
                enlarged.width() > initial.width() && enlarged.height() > initial.height() &&
                enlargedViewport.width() > initialViewport.width() &&
                enlargedViewport.height() > initialViewport.height();
            const bool reflowed = dialog->badgeGridColumns() > columns &&
                dialog->lastBadgeGridColumns_ == dialog->badgeGridColumns();
            if (expanded)
                dialog->grab().save(path + ".expanded.png");
            const bool grabbedTopLeft = drag(QPoint(2, 2), QPoint(300, 240));
            const auto shrunk = dialog->geometry();
            const auto closePoint = dialog->closeButton_->mapTo(dialog, dialog->closeButton_->rect().center());
            const bool reduced = grabbedTopLeft && shrunk.bottomRight() == enlarged.bottomRight() &&
                shrunk.width() < initial.width() && shrunk.height() < initial.height() &&
                dialog->childAt(closePoint) == dialog->closeButton_;
            dialog->switchView(TwitchBadgePickerDialog::View::GlobalBadges);
            owntimeout::pump(200);
            const bool keptSize = dialog->geometry() == shrunk && dialog->manuallyResized_;
            std::fprintf(stderr, "picker resize: expanded=%d reflow=%d reduced=%d retained=%d\n",
                         expanded, reflowed, reduced, keptSize);
            const bool ok = rounded && shown && previewClosed && applying && applied &&
                translated && fontMatches && tabs && tabAnimation && finished &&
                expanded && reflowed && reduced && keptSize;
            delete dialog.data();
            return ok;
        }
        return false;
    }
};
}  // namespace chatterino
#endif

namespace {

using namespace chatterino;

#ifdef LEAFYRINO_BASELINE_USERCARD_PREVIEW
using PreviewPopup = BaselineUserInfoPopup;
using PreviewData = BaselineUserInfoPreviewData;
#else
using PreviewPopup = UserInfoPopup;
using PreviewData = UserInfoPreviewData;
#endif

struct GuiLifecycleGuard {
    ~GuiLifecycleGuard()
    {
        // Also covers argument validation failures before exec() was entered.
        markAppAboutToQuit();
    }
};

bool clipDemo = false;  // --clip-demo: last message carries a clip link

class OfflineApplication final : public mock::BaseApplication
{
public:
    OfflineApplication()
        : windows(this->args, this->paths_, this->settings, this->theme,
                  this->fonts)
        , commands(this->paths_)
    {
        // No AccountController::load(), provider initialize(), NetworkManager,
        // credential store, Twitch IRC, EventSub, or PLUS connection is started.
        this->settings.disableSave();
        this->settings.alwaysLoadMoreUsercardMessages = false;
        this->settings.scrollbackSplitLimit = 6000;
        this->settings.scrollbackUsercardLimit = 6000;
        this->settings.showUsercardSevenTVPaint = false;
        this->settings.showFollowButtonInUsercard = false;
        this->settings.showPronouns = true;
    }

    WindowManager *getWindows() override
    {
        return &this->windows;
    }
    AccountController *getAccounts() override
    {
        return &this->accounts;
    }
    HotkeyController *getHotkeys() override
    {
        return &this->hotkeys;
    }
    CommandController *getCommands() override
    {
        return &this->commands;
    }
    EmoteController *getEmotes() override
    {
        return &this->emotes;
    }
    ITwitchIrcServer *getTwitch() override
    {
        return &this->twitch;
    }
    TwitchBadges *getTwitchBadges() override
    {
        return &this->twitchBadges;
    }
    IChatterinoBadges *getChatterinoBadges() override
    {
        return &this->chatterinoBadges;
    }
    FfzBadges *getFfzBadges() override
    {
        return &this->ffzBadges;
    }
    BttvBadges *getBttvBadges() override
    {
        return &this->bttvBadges;
    }
    SeventvBadges *getSeventvBadges() override
    {
        return &this->seventvBadges;
    }
    HomiesBadges *getHomiesBadges() override
    {
        // Optional; constructing it would start a real service timer.
        return nullptr;
    }
    FolhinhaBadges *getFolhinhaBadges() override
    {
        return &this->folhinhaBadges;
    }
    HighlightController *getHighlights() override
    {
        return &this->highlights;
    }
    ISoundController *getSound() override
    {
        return &this->sound;
    }
    IUserDataController *getUserData() override
    {
        return &this->userData;
    }
    SeventvPaints *getSeventvPaints() override
    {
        return &this->paints;
    }
    BttvEmotes *getBttvEmotes() override
    {
        return &this->bttv;
    }
    FfzEmotes *getFfzEmotes() override
    {
        return &this->ffz;
    }
    SeventvEmotes *getSeventvEmotes() override
    {
        return &this->seventv;
    }
    SeventvPersonalEmotes *getSeventvPersonalEmotes() override
    {
        return &this->personalEmotes;
    }
    SeventvAPI *getSeventvAPI() override
    {
        return &this->seventvApi;
    }
    ILogging *getChatLogger() override
    {
        return &this->chatLog;
    }
    SpellChecker *getSpellChecker() override
    {
        return &this->spellChecker;
    }
    ILinkResolver *getLinkResolver() override
    {
        return &this->linkResolver;
    }
    PubSub *getTwitchPubSub() override
    {
        // Never connected: nothing in this fixture asks it to listen.
        return &this->pubSub;
    }
    ImageUploader *getImageUploader() override
    {
        // Upload checks send synthetic images to a loopback fixture.
        return &this->imageUploader;
    }

    WindowManager windows;
    AccountController accounts;
    HotkeyController hotkeys;
    CommandController commands;
    mock::EmoteController emotes;
    mock::MockTwitchIrcServer twitch;
    TwitchBadges twitchBadges;
    mock::ChatterinoBadges chatterinoBadges;
    FfzBadges ffzBadges;
    BttvBadges bttvBadges;
    SeventvBadges seventvBadges;
    FolhinhaBadges folhinhaBadges;
    HighlightController highlights{this->settings, &this->accounts};
    NullBackend sound;
    mock::UserDataController userData;
    SeventvPaints paints;
    BttvEmotes bttv;
    FfzEmotes ffz;
    SeventvEmotes seventv;
    SeventvPersonalEmotes personalEmotes;
    SeventvAPI seventvApi;
    /// system messages on a synthetic channel are written nowhere
    struct NoChatLog final : ILogging {
        void addMessage(const QString &, MessagePtr, const QString &,
                        const QString &) override
        {
        }
        void closeChannel(const QString &, const QString &) override
        {
        }
    } chatLog;
    SpellChecker spellChecker;
    PubSub pubSub{QStringLiteral("wss://127.0.0.1:9")};
    LinkResolver linkResolver;
    ImageUploader imageUploader;
};

#ifndef LEAFYRINO_BASELINE_USERCARD_PREVIEW
std::vector<EmotePtr> fixtureBadgeCollection(int count)
{
    // Image::fromResourcePixmap caches by the address of the source pixmap.
    // Keep distinct, process-owned sample icons for all entries.
    static const std::array<QPixmap, 96> pixmaps = [] {
        std::array<QPixmap, 96> icons;
        for (size_t i = 0; i < icons.size(); ++i)
        {
            auto &icon = icons[i];
            icon = QPixmap(36, 36);
            icon.fill(Qt::transparent);
            QPainter painter(&icon);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor::fromHsv(int(i * 43 % 360), 155, 245));
            painter.drawRoundedRect(3, 3, 30, 30, 7, 7);
            painter.setPen(Qt::white);
            auto font = painter.font();
            font.setPixelSize(i < 9 ? 22 : 16);
            font.setBold(true);
            painter.setFont(font);
            painter.drawText(icon.rect(), Qt::AlignCenter,
                             QString::number(i + 1));
        }
        return icons;
    }();
    static const std::array<QPixmap, 96> largePixmaps = [] {
        std::array<QPixmap, 96> icons;
        for (size_t i = 0; i < icons.size(); ++i)
        {
            auto &icon = icons[i];
            icon = QPixmap(72,72);
            icon.fill(Qt::transparent);
            QPainter painter(&icon);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(Qt::NoPen);
            painter.setBrush(i == 0 ? QColor("#12b9e6") : QColor::fromHsv(int(i*43%360),155,245));
            painter.drawRoundedRect(6,6,60,60,14,14);
            painter.setPen(Qt::white);
            auto font = painter.font();
            font.setPixelSize(i < 9 ? 44 : 32);
            font.setBold(true);
            painter.setFont(font);
            painter.drawText(icon.rect(), Qt::AlignCenter, QString::number(i+1));
        }
        return icons;
    }();
    std::vector<EmotePtr> badges;
    for (int i = 0; i < count; ++i)
    {
        const auto icon = size_t(i) % pixmaps.size();
        badges.push_back(std::make_shared<Emote>(Emote{
            .name = EmoteName{QStringLiteral("Synthetic badge %1").arg(i + 1)},
            .images = ImageSet{Image::fromResourcePixmap(pixmaps[icon], .5),
                Image::fromResourcePixmap(pixmaps[icon], .5),
                Image::fromResourcePixmap(largePixmaps[icon], .25)},
            .tooltip = Tooltip{QStringLiteral("Synthetic badge %1<br>ACQUISITION SENTINEL").arg(i + 1)},
            .id = EmoteId{QStringLiteral("fixture-earned-%1").arg(i + 1)},
        }));
    }
    return badges;
}

void clickBadgeChip(QWidget *strip, float scale)
{
    if (!strip)
        return;
    const auto x = strip->property("firstRowBadgeCount").toInt() *
                   std::max(1, int(24 * scale)) + 5;
    const QPoint point(x, std::max(1, int(12 * scale)));
    const auto global = strip->mapToGlobal(point);
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(point),
                      QPointF(global), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, QPointF(point),
                        QPointF(global), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(strip, &press);
    QApplication::sendEvent(strip, &release);
}

#endif

PreviewData fixture(const QString &scenario)
{
    const bool secondIdentity = scenario == QStringLiteral("b");
    const bool empty = scenario == QStringLiteral("empty");
    const bool longHistory = scenario == QStringLiteral("long");
    PreviewData data;
    data.login = QStringLiteral("fixture_viewer");
    data.userId = secondIdentity ? QStringLiteral("910000002")
                  : empty        ? QStringLiteral("910000003")
                                 : QStringLiteral("910000001");
    data.displayName = secondIdentity ? QStringLiteral("Fixture_Viewer B")
                                      : QStringLiteral("Fixture_Viewer A");
    if (empty)
    {
        data.displayName = QStringLiteral("Fixture_Viewer • empty");
    }
    data.createdText = QStringLiteral("Создан 2021-04-15 · тестовые данные");
    data.followersText = QStringLiteral("Фолловеров 1 234 · тестовые данные");
#ifndef LEAFYRINO_BASELINE_USERCARD_PREVIEW
    data.chatColor = QStringLiteral("#E07700");
#endif
    data.pronouns = QStringLiteral("Местоимения: they/them · тестовые данные");
    data.avatar = QPixmap(128, 128);
    data.avatar.fill(QColor(secondIdentity ? "#355b77" : "#67418b"));
    {
        QPainter painter(&data.avatar);
        painter.setPen(Qt::white);
        auto font = painter.font();
        font.setPixelSize(60);
        font.setBold(true);
        painter.setFont(font);
        painter.drawText(
            data.avatar.rect(), Qt::AlignCenter,
            secondIdentity ? QStringLiteral("B") : QStringLiteral("A"));
    }
    data.banner = QPixmap(760, 240);
    data.banner.fill(QColor(secondIdentity ? "#1d4555" : "#35264b"));
    {
        QPainter painter(&data.banner);
        painter.setPen(QColor("#a98acb"));
        for (int x = -240; x < data.banner.width(); x += 60)
        {
            painter.drawLine(x, 240, x + 240, 0);
        }
    }
#ifndef LEAFYRINO_BASELINE_USERCARD_PREVIEW
    data.earnedBadges = fixtureBadgeCollection(8);
#endif
    // Type::None has no logger or 7TV lookups. This is still the real Channel
    // queue and the real ChannelView message renderer used by UserInfoPopup.
    data.messages = std::make_shared<Channel>(QStringLiteral("fixture_room"),
                                              Channel::Type::None);
    const auto count = empty ? 0 : longHistory ? 5000 : 18;
    const QStringList texts{
        QStringLiteral("Это синтетическое сообщение для проверки карточки."),
        QStringLiteral(
            "Русский и English text stay readable in the same line."),
        QStringLiteral("Сохранённый текст является контекстом, а не доказанной "
                       "причиной наказания."),
        QStringLiteral("Очень длинная строка: ") + QString(380, QChar(0x044F)),
        QStringLiteral(
            "<b>Это обычный текст, а не HTML.</b> & quote \"example\""),
        QStringLiteral("Reply example: ответ на ранее сохранённое сообщение.")};
    const auto start = QDateTime::fromString(
        QStringLiteral("2026-10-20T12:00:00Z"), Qt::ISODate);
    QPixmap emotePixmap(28, 28);
    emotePixmap.fill(Qt::transparent);
    {
        QPainter painter(&emotePixmap);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor("#b397f4"));
        painter.drawEllipse(1, 1, 26, 26);
        painter.setBrush(QColor("#21182d"));
        painter.drawEllipse(7, 8, 4, 5);
        painter.drawEllipse(17, 8, 4, 5);
        painter.drawRoundedRect(8, 18, 12, 3, 1, 1);
    }
    const auto emote = std::make_shared<Emote>(Emote{
        .name = EmoteName{QStringLiteral("PreviewSmile")},
        .images = ImageSet{Image::fromResourcePixmap(emotePixmap)},
        .tooltip = {},
        .homePage = {},
        .id = {},
        .author = {},
        .baseName = {},
    });
    MessagePtr parent;
    std::shared_ptr<MessageThread> thread;
    for (int i = 0; i < count; ++i)
    {
        MessageBuilder builder;
        auto &message = builder.message();
        message.id = QStringLiteral("synthetic-%1-%2").arg(data.userId).arg(i);
        message.userID = data.userId;
        message.loginName = data.login;
        message.displayName = data.displayName;
        message.channelName = QStringLiteral("fixture_room");
        message.serverReceivedTime = start.addSecs(i * 17);
        message.messageText = texts.at(i % texts.size());
        if (i % 6 == 5 && parent)
        {
            message.replyParent = parent;
            message.replyThread = thread;
            builder.emplace<ReplyCurveElement>();
            builder.emplace<TextElement>(
                QStringLiteral("Replying to Fixture_Viewer"),
                MessageElementFlag::RepliedMessage, MessageColor::System);
            builder.emplace<LinebreakElement>(
                MessageElementFlag::RepliedMessage);
        }
        builder.emplace<TimestampElement>(message.serverReceivedTime.time());
        builder.emplace<TextElement>(data.displayName + QStringLiteral(": "),
                                     MessageElementFlag::Username,
                                     QColor(QStringLiteral("#b397f4")));
        builder.emplace<TextElement>(message.messageText,
                                     MessageElementFlag::Text);
        if (i % 3 == 2)
        {
            builder.emplace<EmoteElement>(emote, MessageElementFlag::Emote);
        }
        if (clipDemo && i == count - 1)
        {
            QPixmap thumb(480, 272);
            {
                QPainter painter(&thumb);
                QLinearGradient gradient(0, 0, 480, 272);
                gradient.setColorAt(0, QColor("#3b6d3a"));
                gradient.setColorAt(1, QColor("#1d2b4a"));
                painter.fillRect(thumb.rect(), gradient);
            }
            clippreview::insertForTesting({
                .slug = QStringLiteral("FakeClipDemo"),
                .url = QStringLiteral(
                    "https://clips.twitch.tv/FakeClipDemo"),
                .title = QStringLiteral("Synthetic clip title"),
                .broadcaster = QStringLiteral("morphe_ya"),
                .creator = QStringLiteral("Deux_Visages"),
                .gameName = QStringLiteral("Spore"),
                .thumbnail = Image::fromResourcePixmap(thumb),
                .views = 1,
                .durationSeconds = 6,
                .createdAt = QDateTime::currentDateTimeUtc(),
            });
            const QString link = QStringLiteral(
                "https://www.twitch.tv/morphe_ya/clip/FakeClipDemo");
            builder.addLink(*linkparser::parse(link), link);
        }
        auto built = builder.release();
        if (!parent)
        {
            parent = built;
            thread = std::make_shared<MessageThread>(parent);
        }
        else if (built->replyThread)
        {
            thread->addToThread(MessagePtr{built});
        }
        data.messages->addMessage(std::move(built), MessageContext::Repost);
    }
    return data;
}

QScreen *previewScreen()
{
    for (auto *screen : QGuiApplication::screens())
    {
        if (screen != QGuiApplication::primaryScreen())
        {
            return screen;
        }
    }
    return nullptr;
}

QJsonObject nativeHitTests(PreviewPopup &popup)
{
    QJsonObject result;
#ifdef Q_OS_WIN
    if (QGuiApplication::platformName() != QStringLiteral("windows"))
    {
        return result;
    }
    auto *tabs =
        popup.findChild<QTabWidget *>(QStringLiteral("UsercardContent"));
    auto *profile =
        popup.findChild<QScrollArea *>(QStringLiteral("UsercardProfileScroll"));
    if (!tabs || !profile)
    {
        return result;
    }
    const auto window = reinterpret_cast<HWND>(popup.winId());
    DWORD ownerProcess = 0;
    if (!IsWindow(window) ||
        GetWindowThreadProcessId(window, &ownerProcess) == 0 ||
        ownerProcess != GetCurrentProcessId())
    {
        return result;
    }
    auto checkPoint = [&](const QString &name, QWidget *widget, QPoint point) {
        const auto local = widget->mapTo(&popup, point);
        POINT nativePoint{qRound(local.x() * popup.devicePixelRatioF()),
                          qRound(local.y() * popup.devicePixelRatioF())};
        // Only this process's synthetic popup HWND is queried. No input is
        // injected and no other window or process is inspected.
        ClientToScreen(window, &nativePoint);
        const auto hit = SendMessageW(window, WM_NCHITTEST, 0,
                                      MAKELPARAM(nativePoint.x, nativePoint.y));
        result[name] = int(hit);
    };
    checkPoint(QStringLiteral("content-page"), tabs->currentWidget(),
               tabs->currentWidget()->rect().center());
    checkPoint(QStringLiteral("profile-viewport"), profile->viewport(),
               profile->viewport()->rect().center());
#ifndef LEAFYRINO_BASELINE_USERCARD_PREVIEW
    for (const auto &name : {"UsercardQuickWhisper", "UsercardQuickProfile",
                             "UsercardQuickCopyId"})
    {
        if (auto *button = popup.findChild<QWidget *>(name);
            button && button->isVisible())
            checkPoint(QString::fromLatin1(name), button, button->rect().center());
    }
    if (auto *badges = popup.findChild<QWidget *>("UsercardObservedBadges");
        badges && badges->isVisible() &&
        badges->property("firstRowBadgeCount").toInt() <
            badges->property("badgeCount").toInt())
        checkPoint("badge-count-chip", badges,
                   QPoint(badges->property("firstRowBadgeCount").toInt() *
                              int(24 * popup.scale()) + 5,
                          int(12 * popup.scale())));
    if (auto *grip = popup.findChild<QWidget *>("UsercardResizeGrip"))
    {
        checkPoint("resize-left", grip, QPoint(2, grip->height() / 2));
        checkPoint("resize-right", grip, QPoint(grip->width() - 3, grip->height() / 2));
        checkPoint("resize-top", grip, QPoint(grip->width() / 2, 2));
        checkPoint("resize-bottom", grip, QPoint(grip->width() / 2, grip->height() - 3));
    }
#endif
#else
    (void)popup;
#endif
    return result;
}

bool writeReport(const QString &path, const OfflineApplication &app,
                 const PreviewData &data, const PreviewPopup &popup,
                 const QJsonArray &checks)
{
    auto *tabs =
        popup.findChild<QTabWidget *>(QStringLiteral("UsercardContent"));
    auto *profile =
        popup.findChild<QScrollArea *>(QStringLiteral("UsercardProfileScroll"));
    QJsonObject result{
        {QStringLiteral("mode"), QStringLiteral("offline-actual-usercard")},
#ifdef LEAFYRINO_BASELINE_USERCARD_PREVIEW
        {QStringLiteral("layout"),
         QStringLiteral("baseline-source-offline-seam")},
#else
        {QStringLiteral("layout"),
         QStringLiteral("reference-usercard-stage-2")},
#endif
        {QStringLiteral("normalApplicationInitialized"), false},
        {QStringLiteral("networkManagerInitialized"),
         NetworkManager::workerThread != nullptr},
        {QStringLiteral("accountsLoaded"), false},
        {QStringLiteral("qtRuntime"), QString::fromLatin1(qVersion())},
        {QStringLiteral("autoClose"),
         popup.property("previewAutoClose").toBool()},
        {QStringLiteral("mouseTracking"),
         QJsonObject{{QStringLiteral("tabs"), tabs && tabs->hasMouseTracking()},
                     {QStringLiteral("tabBar"),
                      tabs && tabs->tabBar()->hasMouseTracking()},
                     {QStringLiteral("contentPage"),
                      tabs && tabs->currentWidget()->hasMouseTracking()},
                     {QStringLiteral("profileScroll"),
                      profile && profile->hasMouseTracking()},
                     {QStringLiteral("profileViewport"),
                      profile && profile->viewport()->hasMouseTracking()}}},
        {QStringLiteral("userId"), data.userId},
        {QStringLiteral("login"), data.login},
        {QStringLiteral("messageCount"),
         int(data.messages->getMessageSnapshot().size())},
        {QStringLiteral("width"), popup.width()},
        {QStringLiteral("height"), popup.height()},
        {QStringLiteral("devicePixelRatio"), popup.devicePixelRatioF()},
        {QStringLiteral("settings"), app.settingsDir.path()},
        {QStringLiteral("checks"), checks},
    };
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) &&
           file.write(QJsonDocument(result).toJson(QJsonDocument::Indented)) >
               0 &&
           file.commit();
}

}  // namespace

int main(int argc, char **argv)
{
    QApplication qapp(argc, argv);
    if (qEnvironmentVariable("QT_QPA_PLATFORM") == "offscreen")
        QFontDatabase::addApplicationFont("C:/Windows/Fonts/segoeui.ttf");
    GuiLifecycleGuard lifecycleGuard;
    qapp.setApplicationName(QStringLiteral("Leafyrino-usercard-preview"));
    qapp.setOrganizationName(QStringLiteral("LeafyrinoSyntheticPreview"));
    qapp.setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
    QObject::connect(&qapp, &QApplication::aboutToQuit, &qapp,
                     &markAppAboutToQuit);
    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addOptions({
        {{QStringLiteral("case")},
         QStringLiteral("a, b, empty, or long"),
         QStringLiteral("case"),
         QStringLiteral("a")},
        {{QStringLiteral("width")},
         QStringLiteral("Card width in logical pixels"),
         QStringLiteral("width"),
         QStringLiteral("860")},
        {{QStringLiteral("height")},
         QStringLiteral("Card height in logical pixels"),
         QStringLiteral("height"),
         QStringLiteral("420")},
        {{QStringLiteral("scale")},
         QStringLiteral("Widget scale override"),
         QStringLiteral("scale"),
         QStringLiteral("1.0")},
        {{QStringLiteral("report")},
         QStringLiteral("Write fixture-only diagnostics JSON"),
         QStringLiteral("path")},
        {{QStringLiteral("screenshot")},
         QStringLiteral("Save this fixture widget's own rendered PNG (not an "
                        "OS screenshot)"),
         QStringLiteral("path")},
        {{QStringLiteral("banner-demo")},
         QStringLiteral("Show a raid and a mass-gift corner banner on the "
                        "card's chat view (synthetic, no avatar download)")},
        {{QStringLiteral("show-moderation")},
         QStringLiteral("Show the moderation strip as for a moderator")},
        {{QStringLiteral("usercard-moderation-state-check")},
         QStringLiteral("Check local timeout choices and moderation states offline")},
        {{QStringLiteral("toast-demo")},
         QStringLiteral("Render two highlight cards on a plain widget")},
        {{QStringLiteral("whats-new-sizing-check")},
         QStringLiteral("Check update notes sizing and placement with a fixture release note")},
        {{QStringLiteral("moderation-workspace-check")}, QStringLiteral("Check the Mods moderation workspace without network access")},
        {{QStringLiteral("usercard-profile-links-check")}, QStringLiteral("Check Twitch name, stream link and ban database access in the usercard")},
        {{QStringLiteral("stats-demo")},
         QStringLiteral("Check stream statistics and render an offline fixture")},
#ifndef LEAFYRINO_BASELINE_USERCARD_PREVIEW
        {{QStringLiteral("command-completion-checks")},
         QStringLiteral("Check the compact command suggestion strip offline")},
#    ifdef NOCTIS_PUBLIC_RELAY
        {{QStringLiteral("feedback-checks")},
         QStringLiteral("Check feedback with a local Noctis Server stand-in")},
#    endif
#endif
        {{QStringLiteral("own-timeout-checks")},
         QStringLiteral("Drive the own-timeout input states on a synthetic "
                        "channel and exit")},
        {{QStringLiteral("prediction-demo")},
         QStringLiteral("Render the prediction banner and dialog with "
                        "synthetic predictions and exit")},
        {{QStringLiteral("clip-demo")},
         QStringLiteral("Last synthetic message carries a clip link with a "
                        "ready card (no network)")},
        {{QStringLiteral("link-preview-checks")},
         QStringLiteral("Run the link-preview checks against a local stand-in "
                        "resolver and exit")},
        {{QStringLiteral("public-logs-checks")},
         QStringLiteral("Run the public chat log checks against local stand-in "
                        "mirrors and exit")},
        {{QStringLiteral("public-logs-live")},
         QStringLiteral("One real page from the public mirrors: "
                        "user-id,login,channel (network!)"),
         QStringLiteral("who")},
        {{QStringLiteral("seventv-personal-live")},
         QStringLiteral("Look up 7TV personal sets of user-id:login,... "
                        "(network!)"),
         QStringLiteral("users")},
        {{QStringLiteral("viewer-counts-live")},
         QStringLiteral("Real viewer counts for logins a,b,c (network!)"),
         QStringLiteral("logins")},
        {{QStringLiteral("badge-demo")},
         QStringLiteral("Show a synthetic expanded badge collection inline")},
        {{QStringLiteral("menu-demo")},
         QStringLiteral("Render the compact production actions menu (offscreen only)")},
        {{QStringLiteral("activity-demo")},
         QStringLiteral("Compatibility flag: the actual activity panel is always shown")},
        {{QStringLiteral("render-hidden")},
         QStringLiteral("Render with the native platform without showing "
                        "fixture windows")},
        {{QStringLiteral("history-checks")},
         QStringLiteral("Exercise actual history widgets against a "
                        "process-owned synthetic local server")},
        {{QStringLiteral("upload-routing-checks")}, QStringLiteral("Test image uploader selection on local servers")},
        {{QStringLiteral("upload-draft-checks")}, QStringLiteral("Test screenshot pastes over a loopback upload service")},
        {{QStringLiteral("startup-history-checks")}, QStringLiteral("Verify startup history over loopback")},
        {{QStringLiteral("history-badge-checks")}, QStringLiteral("Verify late-arriving badges in historical chat rows")},
        {{QStringLiteral("noctis-tooltip-checks")}, QStringLiteral("Verify styled text and media captions offline")},
        {{QStringLiteral("service-health-checks")}, QStringLiteral("Check service indicator with a local endpoint")},
        {{QStringLiteral("badge-picker-check")}, QStringLiteral("Render and check the badge picker hover preview")},
        {{QStringLiteral("server-notice-check")}, QStringLiteral("Check the Noctis Server notice above the selected workspace")},
        {{QStringLiteral("emote-picker-check")}, QStringLiteral("Check the emote picker title, search and motion")},
        {{QStringLiteral("emote-picker-size-check")}, QStringLiteral("Check the emote picker initial and retained sizes")},
        {{QStringLiteral("usercard-timeout-countdown-check")}, QStringLiteral("Check the usercard moderation countdown")},
        {{QStringLiteral("usercard-quick-actions-fit-check")}, QStringLiteral("Check quick actions at narrow and minimum card widths")},
        {{QStringLiteral("roles-checks")},
         QStringLiteral("Exercise the actual role page and provider against a "
                        "process-owned synthetic local server")},
        {{QStringLiteral("inventory-resize")},
         QStringLiteral("Measure inventory resizing with large collections in all three tabs")},
        {{QStringLiteral("inventory-checks")},
         QStringLiteral("Check 7TV collections in the real popup with offline fixtures"),
         QStringLiteral("sample")},
        {{QStringLiteral("large-badge-checks")},
         QStringLiteral("Verify large badge collections fit and scroll in the actual user card")},
        {{QStringLiteral("scripted-checks")},
         QStringLiteral(
             "Exercise A-B-A, empty/long and responsive actual widgets")},
        {{QStringLiteral("auto-close")},
         QStringLiteral("Use the actual auto-closing frameless popup variant")},
        {{QStringLiteral("native-hit-test-checks")},
         QStringLiteral("Query only this synthetic popup's Windows hit tests")},
        {{QStringLiteral("quit-after")},
         QStringLiteral("Exit the test copy after milliseconds"),
         QStringLiteral("milliseconds")},
    });
    parser.process(qapp);
    clipDemo = parser.isSet(QStringLiteral("clip-demo"));
    const auto scenario = parser.value(QStringLiteral("case"));
    if (!QStringList{QStringLiteral("a"), QStringLiteral("b"),
                     QStringLiteral("empty"), QStringLiteral("long")}
             .contains(scenario))
    {
        return 22;
    }
    auto *screen = previewScreen();
    if (!screen &&
        qEnvironmentVariable("QT_QPA_PLATFORM") != QStringLiteral("offscreen"))
    {
        // Never fall back to the user's primary monitor for visible tests.
        return 23;
    }
    initResources();
    initializeUiLanguage(qEnvironmentVariable("LEAFYRINO_PREVIEW_LANGUAGE", "ru"));
    auto appOwner = std::make_unique<OfflineApplication>();
    auto &app = *appOwner;
#ifndef LEAFYRINO_BASELINE_USERCARD_PREVIEW
    installMenuStyle();
    noctistooltip::install();
    if (parser.isSet(QStringLiteral("usercard-moderation-state-check")))
    {
        const auto savedButtons = app.settings.timeoutButtons.getValue();
        const auto savedReasons = app.settings.timeoutButtonReasons.getValue();
        const std::vector<TimeoutButton> repeated{
            {"m", 10}, {"m", 10}, {"m", 10}, {"m", 10},
            {"m", 10}, {"h", 1}, {"h", 12}, {"h", 2}};
        QJsonArray checks;
        bool ok = true;
        const auto check = [&](const char *name, bool pass) {
            checks.append(QJsonObject{{"name", name}, {"ok", pass}});
            ok &= pass;
        };
        const auto run = [&](const std::vector<QString> &reasons) {
            auto configured = repeated;
            if (!reasons.empty())
                configured.push_back({"m", 60});  // Same duration and reason as 1h.
            app.settings.timeoutButtons.setValue(configured);
            app.settings.timeoutButtonReasons.setValue(reasons);
            Split split(nullptr);
            UserInfoPopup card(false, &split, true);
            card.setAttribute(Qt::WA_DeleteOnClose, false);
            card.setAttribute(Qt::WA_DontShowOnScreen);
            card.setOverrideScale(parser.value(QStringLiteral("scale")).toFloat());
            UserInfoPreviewData data;
            data.userId = "4242";
            data.login = "fixture_viewer";
            data.displayName = "Fixture_Viewer";
            data.messages = std::make_shared<Channel>("fixture_room", Channel::Type::None);
            card.setOfflinePreviewData(data);
            card.show();
            card.previewModerationStrip(false);
            owntimeout::pump(90);
            auto *counts = card.findChild<QLabel *>("UsercardModerationCounts");
            auto *status = card.findChild<QLabel *>("UsercardPunishmentStatus");
            const auto format = [](const QString &bans, const QString &timeouts) {
                return uiText("Bans: %1 · Timeouts: %2").arg(bans, timeouts);
            };
            check("Loading moderation history must not imply zero punishments",
                  counts && counts->isVisibleTo(&card) && counts->text() == format("—", "—") &&
                  status && status->isVisibleTo(&card) && status->text() == uiText("Checking..."));
            card.previewModerationTimeout(QDateTime::currentDateTimeUtc().addSecs(600));
            check("A confirmed timeout can appear while counts are still loading",
                  status && (status->text() == uiText("Timeout · %1").arg(formatUiTime(600)) ||
                             status->text() == uiText("Timeout · %1").arg(formatUiTime(599))) &&
                  counts && counts->text() == format("—", "—"));
            card.previewModerationStrip(true);
            owntimeout::pump(90);
            check("A confirmed unrestricted preview replaces the countdown and restores zero counts",
                  counts && counts->text() == format("0", "0") &&
                  status && status->text() == uiText("Not banned"));
            QList<int> durations;
            QStringList descriptions;
            for (const auto *button : card.findChildren<QWidget *>("UsercardTimeoutButton"))
                if (button->isVisibleTo(&card))
                {
                    durations.append(button->property("durationSeconds").toInt());
                    descriptions.append(button->accessibleName());
                }
            if (reasons.empty())
                check("Five identical ten-minute buttons collapse without reordering other durations",
                      durations == QList<int>{600, 3600, 43200, 7200});
            else
                check("Equal durations with distinct saved reasons remain separate",
                      durations == QList<int>{600, 600, 3600, 43200, 7200} &&
                      descriptions.at(0).contains("spam") && descriptions.at(1).contains("spoiler"));
            check("Opening the card leaves all original shortcuts and reasons untouched",
                  app.settings.timeoutButtons.getValue() == configured &&
                  app.settings.timeoutButtonReasons.getValue() == reasons);
            const auto path = parser.value(QStringLiteral("screenshot"));
            if (!path.isEmpty())
                card.grab().save(reasons.empty() ? path : path + QStringLiteral(".reasons.png"));
            if (reasons.empty())
            {
                auto *buttons = dynamic_cast<cardroles::Buttons *>(
                    card.findChild<QWidget *>("UsercardRoleActions"));
                check("No role controls on an unprivileged card", buttons && buttons->isHidden());
                if (buttons)
                {
                    const auto *ban = card.findChild<QWidget *>("UsercardLocalBan");
                    const auto original = ban ? ban->geometry() : QRect{};
                    for (auto role : {cardroles::Role::None, cardroles::Role::Moderator, cardroles::Role::Vip})
                    {
                        buttons->present(role);
                        owntimeout::pump(70);
                        check("Right side of local ban row, no punishment displacement", ban &&
                            ban->parentWidget() == buttons->parentWidget() &&
                            buttons->parentWidget()->objectName() == "UsercardLocalModerationActions" &&
                            ban->geometry() == original &&
                            buttons->geometry().left() > ban->geometry().right() &&
                            std::abs(buttons->geometry().center().y() - ban->geometry().center().y()) <= 1 &&
                            buttons->parentWidget()->width() - buttons->geometry().right() <= 16);
                        auto controls = buttons->findChildren<QToolButton *>();
                        const auto enabled = std::count_if(controls.begin(), controls.end(),
                            [](auto *btn) { return btn->isEnabled(); });
                        check("Only compatible actions enabled", controls.size() == 2 &&
                              enabled == (role == cardroles::Role::None ? 2 : 1));
                        for (auto *btn : controls)
                        {
                            const auto raster = btn->grab().toImage();
                            const auto inset = raster.width() / 5;
                            const auto bg = raster.pixelColor(inset, inset);
                            int ink = 0;
                            for (int y = inset; y < raster.height() - inset; ++y)
                                for (int x = inset; x < raster.width() - inset; ++x)
                                    if (std::abs(raster.pixelColor(x, y).value() - bg.value()) > 18)
                                        ++ink;
                            check("Noctis role glyph with an accessible action",
                                  btn->isVisibleTo(&card) && btn->text().isEmpty() &&
                                  btn->toolButtonStyle() == Qt::ToolButtonIconOnly &&
                                  ink > raster.width() / 2 &&
                                  !btn->accessibleName().isEmpty() &&
                                  !btn->toolTip().isEmpty() && btn->iconSize().width() + 5 <= btn->width() &&
                                  btn->width() == btn->height() &&
                                  buttons->geometry().right() <= buttons->parentWidget()->width());
                        }
                        if (!path.isEmpty())
                            card.grab().save(path + ".role-" + QString::number(int(role)) + ".png");
                    }
                    buttons->refresh(true);
                    check("Row hidden on rights loss", buttons->isHidden());
                }
#    ifdef NOCTIS_PUBLIC_RELAY
                auto *last = dynamic_cast<Label *>(card.findChild<QWidget *>("UsercardLastMessage"));
                check("No last-message placeholder without evidence",
                      last && last->parentWidget()->isHidden());
                if (last)
                {
                    const auto stamp = QDateTime::currentDateTime().addSecs(-300);
                    auto line = std::make_shared<Message>();
                    line->id = "test-live-1";
                    line->userID = data.userId;
                    line->loginName = data.login;
                    line->channelName = data.messages->getName();
                    line->serverReceivedTime = stamp;
                    data.messages->addMessage(line, MessageContext::Repost);
                    owntimeout::pump(70);
                    check("Open card receives a local Twitch message without server access",
                          last->isVisibleTo(&card) && last->getText().contains(line->channelName) &&
                          last->getText().contains(stamp.toString("dd.MM.yyyy HH:mm")) &&
                          last->getFontStyle() == FontStyle::UiTabs);
                    if (!path.isEmpty())
                        card.grab().save(path + ".last-message.png");
                    auto older = line->clone();
                    older->id = "test-late-history";
                    older->serverReceivedTime = stamp.addSecs(-600);
                    data.messages->addMessagesAtStart({older});
                    check("Delayed history cannot displace the newer local message",
                          last->getText().contains(stamp.toString("dd.MM.yyyy HH:mm")));
                    auto erased = line->clone();
                    erased->flags.set(MessageFlag::Disabled);
                    data.messages->replaceMessage(line, erased);
                    check("Deletion falls back to the preceding public message",
                          last->getText().contains(older->serverReceivedTime.toString("dd.MM.yyyy HH:mm")));
                    data.userId = "4747";
                    card.setOfflinePreviewData(data);
                    check("Reusing the card cannot expose the previous identity",
                          last->parentWidget()->isHidden() && last->getText().isEmpty());
                    data.userId = line->userID;
                    card.setOfflinePreviewData(data);
                    check("Existing history is read when a card changes target", !last->getText().isEmpty());
                    data.messages->clearMessages();
                    check("Clearing the channel removes the fact and its space",
                          last->getText().isEmpty() && last->parentWidget()->isHidden());
                }
#    endif
            }
        };
        run({});
        run({"spam", "spoiler", "spam", "spam", "spoiler"});
        app.settings.timeoutButtons.setValue(savedButtons);
        app.settings.timeoutButtonReasons.setValue(savedReasons);
        QFile output(parser.value(QStringLiteral("report")));
        if (output.open(QIODevice::WriteOnly))
            output.write(QJsonDocument(QJsonObject{{"checks", checks}, {"ok", ok}}).toJson());
        return ok ? 0 : 30;
    }
#    ifdef NOCTIS_PUBLIC_RELAY
    if (parser.isSet(QStringLiteral("feedback-checks")))
    {
        return runFeedbackChecks(parser.value(QStringLiteral("report")),
                                 parser.value(QStringLiteral("screenshot")));
    }
#    endif
    if (parser.isSet(QStringLiteral("usercard-profile-links-check")))
    {
        Split split(nullptr);
        UserInfoPopup card(false, &split, true);
        card.setAttribute(Qt::WA_DeleteOnClose, false);
        card.setAttribute(Qt::WA_DontShowOnScreen);
        card.setOverrideScale(parser.value(QStringLiteral("scale")).toFloat());
        UserInfoPreviewData data;
        data.userId = "4242";
        data.login = "PotatBotat";
        data.displayName = QStringLiteral("PotatBotat (別名)");
        data.messages = std::make_shared<Channel>("context_fixture", Channel::Type::None);
        card.setOfflinePreviewData(data);
        card.show();
        QApplication::processEvents();

        auto *name = card.findChild<QWidget *>("UsercardPrimaryName");
        auto *alias = card.findChild<QWidget *>("UsercardLocalizedName");
        auto *live = card.findChild<QToolButton *>("UsercardWatchLive");
        auto *bans = dynamic_cast<LabelButton *>(
            card.findChild<QWidget *>("UsercardBansToggle"));
        auto *tabs = card.findChild<QTabWidget *>("UsercardContent");
        auto *banPage = card.findChild<QWidget *>("UsercardBanTab");
        auto *banText = card.findChild<QLabel *>("UsercardBanAccessStatus");
        auto *header = card.findChild<QWidget *>("UsercardMessagesHeader");
        auto *headerTitle = card.findChild<QLabel *>("UsercardMessagesHeading");
        auto *headingChannel = card.findChild<QLabel *>("UsercardHeadingChannel");
        auto *roles = card.findChild<QWidget *>("UsercardRolesToggle");
        auto *messages = card.findChild<QWidget *>("UsercardMessages");
        if (!name || !alias || !live || !bans || !tabs || !banPage || !banText ||
            !header || !headerTitle || !headingChannel || !roles || !messages)
        {
            return 60;
        }

        QJsonArray checks;
        bool ok = true;
        const auto check = [&](QString label, bool passed) {
            checks.append(QJsonObject{{"name", label}, {"ok", passed}});
            ok &= passed;
        };
        check("Twitch keeps the login and shows the localized caption separately",
              name->property("copy-text").toString() == data.login &&
                  alias->isVisible() &&
                  alias->property("copy-text").toString() == QStringLiteral("別名"));
        data.displayName = QStringLiteral("potatbotat");
        card.setOfflinePreviewData(data);
        check("Case-only nickname changes do not leave a second line", alias->isHidden());
        check("The live link starts hidden", live->isHidden());
        app.settings.showUsercardLiveViewerCount = false;
        UserInfoPopupTestAccess::setLive(card, 1234);
        QApplication::processEvents();
        check("The live label fits next to the primary name",
              live->isVisible() && live->text() == uiText("Live") &&
                  live->width() >= live->sizeHint().width() &&
                  live->mapTo(&card, QPoint{}).x() > name->mapTo(&card, name->rect().topRight()).x());
        class CaptureStreamUrl final : public QTextBrowser
        {
        public:
            QUrl opened;
        private:
            void doSetSource(const QUrl &url, QTextDocument::ResourceType) override
            {
                this->opened = url;
            }
        } capture;
        app.settings.openLinksIncognito = false;
        QDesktopServices::setUrlHandler(QStringLiteral("https"), &capture, "setSource");
        live->click();
        QDesktopServices::unsetUrlHandler(QStringLiteral("https"));
        check("The live button opens the displayed user's stream",
              capture.opened == QUrl(QStringLiteral("https://www.twitch.tv/potatbotat")));
        app.settings.showUsercardLiveViewerCount = true;
        UserInfoPopupTestAccess::setLive(card, 1234);
        QApplication::processEvents();
        check("The live button shows the optional viewer count",
              live->text().startsWith(uiText("Live") + QStringLiteral(" · ")) &&
                  live->width() >= live->sizeHint().width());
        UserInfoPopupTestAccess::setLive(card, 0);
        check("The live button is removed when the user goes offline", live->isHidden());

        check("The profile name has no ban marker",
              !name->findChild<QLabel *>("UsercardBanIndicator"));
#ifdef NOCTIS_PUBLIC_RELAY
        check("Resolved histories keep the total but only an unresolved channel shows the marker",
              PublicBanMarkersTestAccess::resolvedHistoryHidesBadge());
        auto author = std::make_shared<Message>();
        author->userID = QStringLiteral("121212");
        author->loginName = QStringLiteral("badge_fixture");
        auto authorName = std::make_unique<TextElement>(author->loginName, MessageElementFlag::Username);
        authorName->setLink({Link::UserInfo, author->loginName});
        author->elements.push_back(std::move(authorName));
        author->elements.push_back(std::make_unique<TextElement>(
            QStringLiteral("wrapped chat message ").repeated(24), MessageElementFlag::Text));
        MessageLayout chatMessage(author);
        const MessageColors colors{};
        MessageLayoutContext ctx{.messageColors = colors,
            .flags = {MessageElementFlag::Username, MessageElementFlag::Text},
            .width = 320, .scale = 1.25F, .message = *author};
        const auto findBanMarker = [&]() -> const MessageLayoutElement * {
            for (int y = 0; y < chatMessage.getHeight(); ++y)
                for (int x = ctx.width - 80; x < ctx.width; ++x)
                    if (const auto *element = chatMessage.getElementAt({double(x), double(y)});
                        element && element->getLink().type == Link::BanHistory)
                        return element;
            return nullptr;
        };
        chatMessage.layout(ctx, false);
        check("Unconfirmed bans leave the chat row clear", !findBanMarker());
        chatMessage.setBanHistoryMarker(3);
        chatMessage.layout(ctx, false);
        const auto *marker = findBanMarker();
        const qreal withCount = marker ? marker->getRect().width() : 0;
        check("The warning is clickable beside the last line of a long message",
              marker && marker->getLink().value == author->userID &&
                  marker->getRect().left() > ctx.width - 60 &&
                  marker->getRect().right() < ctx.width &&
                  marker->getRect().center().y() > chatMessage.getHeight() - 24);
        chatMessage.setBanHistoryMarker(3, true);
        chatMessage.layout(ctx, false);
        marker = findBanMarker();
        check("Review leaves a smaller clickable triangle at the same edge",
              marker && marker->getRect().width() < withCount &&
                  marker->getRect().right() > ctx.width - 10 &&
                  BanHistoryMarker::label(3, true).isEmpty());
        check("Large unread totals keep the marker compact",
              BanHistoryMarker::label(1000, false) == QStringLiteral("999+"));

        PublicBanBatchQueue pendingAuthors;
        QList<VisibleBanAuthor> authors;
        QStringList latest;
        for (int id = 100; id < 135; ++id)
        {
            const auto loginId = QString::number(id);
            authors.append({loginId, id});
            if (id >= 120)
                latest.append(loginId);
        }
        // An older author has also just posted in a second viewport.
        authors.append({QStringLiteral("100"), 200});
        latest.prepend(QStringLiteral("100"));
        check("The first viewport batch prioritizes the latest message per author",
              pendingAuthors.take(authors, 0, 16) == latest);

        QList<VisibleBanAuthor> next;
        QStringList expected;
        for (int id = 200; id < 215; ++id)
        {
            const auto loginId = QString::number(id);
            next.append({loginId, id});
            expected.append(loginId);
        }
        next.append({QStringLiteral("999"), 250});
        expected.append(QStringLiteral("999"));
        check("A new viewport skips scrolled-out authors and sorts IDs for signing",
              pendingAuthors.take(next, 160, 16) == expected);
        next = {{QStringLiteral("100"), 200},
                {QStringLiteral("777"), 300},
                {QStringLiteral("888"), 250}};
        check("The exhausted burst refills at the new rate and checks the newest visible author",
              pendingAuthors.take(next, 1669, 16).isEmpty() &&
                  pendingAuthors.take(next, 1670, 16) == QStringList{QStringLiteral("777")});
#endif

        // Activate the page in an isolated signed-out profile. Application
        // state and real transport remain unchanged by the fixture.
        check("The ban page begins empty and does not have the old aggregate block",
              tabs->currentWidget() == messages && banText->text().isEmpty() &&
                  !banPage->findChild<QWidget *>("UsercardBanSummaryChannels") &&
                  !card.findChild<QWidget *>("UsercardOpenBanSummary"));
        UserInfoPopupTestAccess::enableBanNavigation(card, tabs->indexOf(banPage));
        QApplication::processEvents();
        const auto rectInHeader = [header](const QWidget *widget) {
            return QRect(widget->mapTo(header, QPoint{}), widget->size());
        };
        const auto bansRect = rectInHeader(bans);
        const auto rolesRect = rectInHeader(roles);
        const auto channelRect = rectInHeader(headingChannel);
        check("Bans sits after the channel heading and before Roles, within the header",
              bans->isVisible() && bans->text() == uiText("Bans") &&
                  headingChannel->isVisible() && header->rect().contains(bansRect) &&
                  header->rect().contains(rolesRect) && bansRect.right() < rolesRect.left() &&
                  (bansRect.left() > channelRect.right() || bansRect.top() > channelRect.bottom()));
        Q_EMIT bans->leftClicked();
        QApplication::processEvents();
        check("The test database opens on demand and signed-out users get a clear message",
              tabs->currentWidget() == banPage && !bans->isVisible() &&
                  headerTitle->text() == uiText("Bans") &&
                  banText->text() == uiText("Sign in to Twitch to view the ban database."));
        if (const auto screenshot = parser.value(QStringLiteral("screenshot")); !screenshot.isEmpty())
            card.grab().save(screenshot);
#ifdef NOCTIS_PUBLIC_RELAY
        auto *history = static_cast<PublicBanHistoryWidget *>(
            banPage->findChild<QWidget *>("UsercardBanHistory"));
        const auto now = QDateTime::currentMSecsSinceEpoch();
        using BanStatus = noctis::PublicBanHistoryStatus;
        history->setAccessStatus({});
        QStringList channelRequests;
        history->setChannelLoader([&](const QString &channel, QJsonValue cursor, QObject *,
                                       ChannelBanTimelineReply done) {
            channelRequests.append(channel);
            const bool first = cursor.isNull();
            ChannelBanTimelineEvent event{
                QStringLiteral("08.12.2026 22:08"),
                uiText(first ? "Ban" : "Ban lifted"),
                first ? QStringLiteral("Last message saved before this ban.") : QStringLiteral("Earlier message."),
                !first, false};
            done(ChannelBanTimelinePage{{std::move(event)}, first ? QJsonValue("older") : QJsonValue{}});

        });
        UserInfoPopupTestAccess::setBanCount(card, 0);
        check("A confirmed zero appears in the Bans heading",
              headerTitle->text() == uiText("Total bans: %1").arg(QStringLiteral("0")));
        UserInfoPopupTestAccess::setBanCount(card, 60);
        history->appendRows({
            {now, QStringLiteral("ban_channel"), BanStatus::Unresolved, {}, {}, false, 45},
            {now - 1000, QStringLiteral("automod_channel"), BanStatus::Unbanned,
             now, QStringLiteral("held text must stay hidden"), true, 7},
        }, false);
        history->setMore(uiText("Show more channels"), true);
        QApplication::processEvents();
        const auto rows = history->findChildren<QWidget *>("UsercardBanHistoryCard");
        check("The exact total remains sixty when only two channel cards are displayed",
              rows.size() == 2 &&
                  headerTitle->text() == uiText("Total bans: %1").arg(QStringLiteral("60")));
        const auto channelCounts = history->findChildren<QToolButton *>("UsercardBanChannelCount");
        check("Each channel shows all of its bans including a resolved channel",
              channelCounts.size() == 2 &&
                  channelCounts[0]->text() == uiText("Channel bans: %1").arg(45) &&
                  channelCounts[1]->text() == uiText("Channel bans: %1").arg(7));
        const auto messagesBefore = history->findChildren<QLabel *>("UsercardBanContext");
        const auto statuses = history->findChildren<QLabel *>("UsercardBanEnd");
        check("Ban cards show timestamps, channel avatars and distinct observed statuses",
              rows.size() == 2 && !rows[0]->property("resolvedBan").toBool() &&
                  rows[1]->property("resolvedBan").toBool() &&
                  history->findChildren<QLabel *>("UsercardBanTime").size() == 2 &&
                  history->findChildren<QLabel *>("ChannelIdentityAvatar").size() == 2 &&
                  statuses.size() == 1 && statuses.front()->text().startsWith(uiText("Unban observed")));
        const auto badges = history->findChildren<QLabel *>("BanAutoModContext");
        check("AutoMod appears as separate context and hides the held message",
              messagesBefore.size() == 1 &&
                  messagesBefore[0]->text() == uiText("Message unavailable") &&
                  badges.size() == 1 && badges.front()->text() ==
                      uiText("Ban after AutoMod"));
        const auto banTime = history->findChildren<QLabel *>("UsercardBanTime");
        const auto *banChannel = history->findChild<QLabel *>("UsercardBanChannel");
        check("Channel, context, status and timestamp share the archive-style semibold font",
              banChannel && banTime.size() == 2 && messagesBefore.size() == 1 && statuses.size() == 1 &&
                  messagesBefore.front()->font().weight() >= QFont::DemiBold &&
                  banTime.front()->font() == messagesBefore.front()->font() &&
                  statuses.front()->font() == messagesBefore.front()->font() &&
                  banChannel->font() == messagesBefore.front()->font());
        check("Additional ban pages have a dedicated action",
              history->moreButton()->isVisible() && history->moreButton()->isEnabled());
        if (const auto screenshot = parser.value(QStringLiteral("screenshot")); !screenshot.isEmpty())
            card.grab().save(screenshot + QStringLiteral(".history.png"));
        const auto longContext = QStringLiteral("A public message with context. ").repeated(17).trimmed();
        history->appendRows({
            {now - 2000, QStringLiteral("long_channel_name_12345678"), BanStatus::Returned, now,
             longContext, false, 5},
        }, false);
        QApplication::processEvents();
        const auto contexts = history->findChildren<QLabel *>("UsercardBanContext");
        check("Later pages keep previous bans and display preceding messages verbatim",
              contexts.size() == 2 && contexts.back()->text() == longContext &&
                  contexts.back()->textFormat() == Qt::PlainText);
        auto *historyScroll = history->findChild<QScrollArea *>("UsercardBanScroll");
        const auto scrollWithThreeCards =
            historyScroll ? historyScroll->verticalScrollBar()->maximum() : -1;
        // The compact type can fit three cards at 100%. Add another ordinary
        // ban to exercise scrolling separately from text wrapping.
        history->appendRows({
            {now - 3000, QStringLiteral("previous_channel"), BanStatus::Superseded,
             now, QStringLiteral("Earlier public message"), false, 3},
        }, false);
        QApplication::processEvents();
        check("Four channel cards preserve a total of sixty and later-page channel counts",
              history->findChildren<QWidget *>("UsercardBanHistoryCard").size() == 4 &&
                  history->findChildren<QToolButton *>("UsercardBanChannelCount").size() == 4 &&
                  headerTitle->text() == uiText("Total bans: %1").arg(60) &&
                  history->findChild<QLabel *>("UsercardBanChannelProgress")->text() ==
                      uiText("Channels shown: %1").arg(4));
        const auto badGeometry = [&] {
            QJsonArray bad;
            const auto allCards = history->findChildren<QWidget *>("UsercardBanHistoryCard");
            for (const auto *row : allCards)
            {
                for (const auto *label : row->findChildren<QLabel *>())
                {
                    if (!label->isVisibleTo(row) || label->text().isEmpty())
                        continue;
                    const int height = label->wordWrap()
                        ? label->heightForWidth(label->width())
                        : label->sizeHint().height();
                    const QRect actual(label->mapTo(row, QPoint{}), label->size());
                    if (actual.height() < height || !row->rect().contains(actual))
                        bad.append(QJsonObject{{"label", label->objectName()},
                                               {"width", actual.width()}, {"height", actual.height()},
                                               {"y", actual.y()}, {"requiredHeight", height},
                                               {"rowHeight", row->height()}});
                }
            }
            return bad;
        };
        // Adding a page posts another layout request to the scroll viewport.
        // Measure the resulting geometry once that request has been handled.
        const bool geometryFits = publiclogchecks::waitUntil([&] {
            return historyScroll && historyScroll->verticalScrollBar()->maximum() > 0 &&
                   history->findChildren<QWidget *>("UsercardBanHistoryCard").size() == 4 &&
                   badGeometry().isEmpty();
        }, 500);
        check("Cards keep wrapped text inside its bounds and scroll instead of clipping it",
              geometryFits);
        {
            auto metrics = checks.last().toObject();
            metrics["scrollWithThreeCards"] = scrollWithThreeCards;
            metrics["scrollWithFourCards"] =
                historyScroll ? historyScroll->verticalScrollBar()->maximum() : -1;
            if (!geometryFits)
                metrics["clippedLabels"] = badGeometry();
            checks.replace(checks.size() - 1, metrics);
        }
        if (historyScroll && contexts.size() == 2)
        {
            historyScroll->ensureWidgetVisible(contexts.back(), 0, 0);
            QApplication::processEvents();
            if (const auto screenshot = parser.value(QStringLiteral("screenshot")); !screenshot.isEmpty())
                card.grab().save(screenshot + QStringLiteral(".overflow.png"));
        }
        const auto originalSize = card.size();
        card.resize(std::max(card.minimumWidth(), qRound(580.F * card.scale())), card.height());
        const bool narrowFits = publiclogchecks::waitUntil([&] {
            if (!badGeometry().isEmpty())
                return false;
            for (const auto *row : history->findChildren<QWidget *>("UsercardBanHistoryCard"))
            {
                const auto *channel = row->findChild<QLabel *>("UsercardBanChannel");
                const auto *count = row->findChild<QToolButton *>("UsercardBanChannelCount");
                if (!channel || !count ||
                    channel->fontMetrics().horizontalAdvance(channel->text()) > channel->contentsRect().width() ||
                    count->fontMetrics().horizontalAdvance(count->text()) > count->contentsRect().width())
                    return false;
                const QRect nameRect(channel->mapTo(row, QPoint{}), channel->size());
                const QRect countRect(count->mapTo(row, QPoint{}), count->size());
                if (nameRect.intersects(countRect))
                    return false;
            }
            return true;
        }, 500);
        check("Narrow channel cards keep the full channel count and wrapped context readable",
              narrowFits && history->findChildren<QToolButton *>("UsercardBanChannelCount").size() == 4);
        if (rows.size() == 2 && channelCounts.size() == 2)
        {
            if (historyScroll)
            {
                historyScroll->verticalScrollBar()->setValue(
                    rows[0]->mapTo(historyScroll->widget(), QPoint()).y());
                QApplication::processEvents();
            }
            const auto cardSize = card.size();
            channelCounts[0]->click();
            auto *timeline = static_cast<ChannelBanTimelineViewport *>(
                rows[0]->findChild<QWidget *>("ChannelBanTimeline"));
            check("Opening starts a clipped reveal", timeline && timeline->displayedHeight() == 0);
            check("Clicking the count loads the chosen channel in the same card",
                  timeline && timeline->window() == &card &&
                  channelRequests == QStringList{"ban_channel"} &&
                  rows[1]->findChild<QWidget *>("ChannelBanTimeline")->isHidden());
            if (timeline)
            {
                check("The first page finishes opening before requesting another page",
                      publiclogchecks::waitUntil([&] { return !timeline->isAnimating(); }, 900));
                timeline->findChild<QToolButton *>("ChannelBanTimelineMore")->click();
                check("Older bans append inside the chosen channel",
                      timeline->findChildren<QWidget *>("ChannelBanTimelineEvent").size() == 2 &&
                      channelRequests == QStringList{"ban_channel", "ban_channel"});
                const auto eventStates = timeline->findChildren<QLabel *>("ChannelBanTimelineState");
                const auto eventMessages = timeline->findChildren<QLabel *>("ChannelBanTimelineMessage");
                check("Events retain the message and distinguish a lifted ban",
                      eventStates.size() == 2 && eventMessages.size() == 2 &&
                      eventMessages[0]->text() == "Last message saved before this ban." &&
                      eventMessages[1]->text() == "Earlier message." &&
                      !eventStates[0]->property("resolved").toBool() &&
                      eventStates[1]->property("resolved").toBool());
                check("Expanded events fit inside the narrow channel card",
                      publiclogchecks::waitUntil([&] {
                          return timeline->isVisible() && timeline->height() >= 90 &&
                                 !timeline->isAnimating() &&
                                 timeline->height() == timeline->findChild<QWidget *>(
                                     QString(), Qt::FindDirectChildrenOnly)->height() &&
                                 badGeometry().isEmpty();
                      }, 700));
                if (historyScroll)
                    historyScroll->ensureWidgetVisible(timeline, 0, 0);
                QApplication::processEvents();
                if (const auto screenshot = parser.value(QStringLiteral("screenshot")); !screenshot.isEmpty())
                    card.grab().save(screenshot + QStringLiteral(".timeline.png"));
                channelCounts[0]->click();
                check("The same count collapses the timeline without resizing the window",
                      publiclogchecks::waitUntil([&] {
                          return timeline->isHidden() && !timeline->isAnimating();
                      }, 700) &&
                      card.size() == cardSize);
            }
        }
        if (historyScroll)
            historyScroll->verticalScrollBar()->setValue(0);
        QApplication::processEvents();
        if (const auto screenshot = parser.value(QStringLiteral("screenshot")); !screenshot.isEmpty())
            card.grab().save(screenshot + QStringLiteral(".channels-narrow.png"));
        {
            card.resize(originalSize.width(),
                        std::min(card.maximumHeight(), std::max(originalSize.height(),
                                                                qRound(620.F * card.scale()))));
            ChannelBanTimelineReply deferredPage;
            history->setChannelLoader([&](const QString &, QJsonValue, QObject *,
                                           ChannelBanTimelineReply done) {
                deferredPage = std::move(done);
            });
            history->appendRows({
                {now - 4000, QStringLiteral("tall_history"), BanStatus::Unresolved,
                 {}, {}, false, 20},
            }, false);
            auto *tallRow = history->findChildren<QWidget *>("UsercardBanHistoryCard").back();
            QList<noctis::PublicBanHistoryRow> following;
            for (int i = 0; i < 10; ++i)
            {
                following.append({now - 5000 - i, QStringLiteral("history_tail_%1").arg(i),
                                  BanStatus::Unresolved, {}, QStringLiteral("A following channel."),
                                  false});
            }
            history->appendRows(following, false);
            auto *count = tallRow->findChild<QToolButton *>("UsercardBanChannelCount");
            auto *panel = static_cast<ChannelBanTimelineViewport *>(
                tallRow->findChild<QWidget *>("ChannelBanTimeline"));
            check("A realistic channel row has a disclosure and an inline panel", count && panel);
            if (count && panel && historyScroll)
            {
                auto *viewport = historyScroll->viewport();
                auto *scrollbar = historyScroll->verticalScrollBar();
                owntimeout::pump(100);
                scrollbar->setValue(tallRow->mapTo(historyScroll->widget(), QPoint()).y() - 8);
                owntimeout::pump(70);
                const int rowTop = tallRow->mapTo(viewport, QPoint()).y();
                const int available = viewport->height() - rowTop - tallRow->height();
                check("The tall history opens near the top of a populated viewport",
                      rowTop >= 0 && rowTop < 40 && available > 100);
                {
                    auto metrics = checks.last().toObject();
                    metrics["viewportHeight"] = viewport->height();
                    metrics["rowTop"] = rowTop;
                    metrics["rowHeight"] = tallRow->height();
                    metrics["visibleSpaceBelow"] = available;
                    metrics["scrollValue"] = scrollbar->value();
                    metrics["scrollMaximum"] = scrollbar->maximum();
                    checks.replace(checks.size() - 1, metrics);
                }
                BanTimelineMotionTrace motion(card, *panel, *count, *historyScroll);
                const auto screenshot = parser.value(QStringLiteral("screenshot"));
                QPixmap middleOfReveal;
                count->click();
                // Allow the loading state and its deferred layouts to settle
                // before delivering a long page.
                owntimeout::pump(360);
                check("The first page can arrive after the loading panel settles", bool(deferredPage));
                if (deferredPage)
                {
                    ChannelBanTimelinePage page;
                    for (int i = 0; i < 20; ++i)
                    {
                        page.events.append({QStringLiteral("08.12.2026 22:%1").arg(i, 2, 10, QChar('0')),
                                            uiText("Ban lifted"), longContext, true, false});
                    }
                    auto *content = panel->findChild<QWidget *>(QString(), Qt::FindDirectChildrenOnly);
                    const auto fullyOpen = [panel, content] {
                        return content && panel->isVisible() && panel->height() > 400 &&
                               panel->height() == content->height() && !panel->isAnimating();
                    };
                    motion.startPhase(QStringLiteral("open"), true);
                    QElapsedTimer revealTime;
                    revealTime.start();
                    deferredPage(std::move(page));
                    const bool replyDidNotJump = motion.atStartHeight();
                    const bool firstOverlay = motion.observeOpeningOverlay();
                    const bool materializedAtStart = content && panel->height() == content->height() &&
                                                     panel->height() > viewport->height();
                    const bool opened = publiclogchecks::waitUntil(fullyOpen, 1800);
                    motion.sampleSettledHeight();
                    check("A delayed tall page reveals visible rows smoothly over more than 200 ms",
                          firstOverlay && replyDidNotJump && opened && revealTime.elapsed() > 200 &&
                          motion.grewSmoothly());
                    {
                        auto metrics = checks.last().toObject();
                        metrics["largestVisibleStep"] = motion.largestVisibleStep();
                        metrics["visibleExtent"] = motion.shownHeight();
                        metrics["fullExtent"] = panel->height();
                        metrics["opening"] = motion.openingMetrics();
                        checks.replace(checks.size() - 1, metrics);
                    }
                    check("Opening commits the layout once and paints a smooth overlay",
                          firstOverlay && materializedAtStart && motion.pacedOpening() &&
                          motion.openingWithoutReflow());
                    if (opened)
                    {
                        if (!screenshot.isEmpty())
                            motion.grabPresentation().save(screenshot + QStringLiteral(".motion-open.png"));
                        owntimeout::pump(60);
                        const int shownHeight = motion.shownHeight();
                        motion.startPhase(QStringLiteral("begin closing"));
                        count->click();
                        const bool collapseDidNotJump = motion.atStartHeight();
                        const bool partlyClosed = publiclogchecks::waitUntil([&] {
                            return motion.shownHeight() < shownHeight * 3 / 4 &&
                                   motion.shownHeight() > 0;
                        }, 1400);
                        const bool smoothStartOfCollapse = motion.shrankSmoothly();
                        check("Collapsing first trims the unseen tail with a stationary visible edge",
                              collapseDidNotJump && motion.committedHiddenExtent());
                        motion.startPhase(QStringLiteral("reverse to open"), true);
                        count->click();
                        const bool reversalDidNotJump = motion.atStartHeight();
                        const bool reverseOverlay = motion.observeOpeningOverlay();
                        const bool reopened = publiclogchecks::waitUntil(fullyOpen, 1800);
                        motion.sampleSettledHeight();
                        check("Reversing a partly collapsed history continues from its visible height",
                              collapseDidNotJump && partlyClosed && smoothStartOfCollapse &&
                              reversalDidNotJump && reverseOverlay && reopened &&
                              motion.grewSmoothly() && motion.openingWithoutReflow());

                        owntimeout::pump(60);
                        motion.startPhase(QStringLiteral("close"));
                        count->click();
                        const bool restartDidNotJump = motion.atStartHeight();
                        const auto fullyClosed = [panel] {
                            return panel->isHidden() && !panel->isAnimating();
                        };
                        const bool closed = publiclogchecks::waitUntil(fullyClosed, 1800);
                        check("A settled history closes monotonically", restartDidNotJump &&
                              closed && motion.shrankSmoothly());

                        motion.startPhase(QStringLiteral("interruptible reopen"), true);
                        count->click();
                        const bool interruptedStartDidNotJump = motion.atStartHeight();
                        const bool interruptibleOverlay = motion.observeOpeningOverlay();
                        const bool partlyOpen = publiclogchecks::waitUntil([&] {
                            return panel->isAnimating() && motion.shownHeight() > shownHeight / 3 &&
                                   motion.shownHeight() < shownHeight * 3 / 4;
                        }, 1400);
                        check("A cached opening can be observed while the reveal is running",
                              interruptedStartDidNotJump && interruptibleOverlay && partlyOpen &&
                              motion.openingWithoutReflow());
                        if (partlyOpen && !screenshot.isEmpty())
                            middleOfReveal = motion.grabPresentation();
                        motion.startPhase(QStringLiteral("reverse to close"));
                        count->click();
                        const bool reverseCloseDidNotJump = motion.atStartHeight();
                        const bool reversedClosed = publiclogchecks::waitUntil(fullyClosed, 1800);
                        check("Reversing an opening overlay collapses from its visible edge",
                              reverseCloseDidNotJump && reversedClosed && motion.shrankSmoothly());

                        motion.startPhase(QStringLiteral("reopen"), true);
                        count->click();
                        const bool openDidNotJump = motion.atStartHeight();
                        const bool restoredOverlay = motion.observeOpeningOverlay();
                        const bool restored = publiclogchecks::waitUntil(fullyOpen, 1800);
                        motion.sampleSettledHeight();
                        check("Opening from the closed endpoint starts without a jump",
                              openDidNotJump && restoredOverlay && restored &&
                              motion.grewSmoothly() && motion.openingWithoutReflow());
                    }
                }
                check("The selected channel stays anchored throughout reveal and collapse",
                      motion.stationaryChip());
                {
                    auto metrics = checks.last().toObject();
                    metrics["anchor"] = motion.anchorMetrics();
                    checks.replace(checks.size() - 1, metrics);
                }
                check("The popup keeps its position and size through every animation frame",
                      motion.stationaryPopup());
                if (!middleOfReveal.isNull())
                    middleOfReveal.save(screenshot + QStringLiteral(".motion-mid.png"));
                const auto events = panel->findChildren<QWidget *>("ChannelBanTimelineEvent");
                check("All twenty events remain in the history after the reveal", events.size() == 20);
                if (events.size() == 20)
                {
                    auto *first = events.front();
                    auto *title = first->findChild<QLabel *>("ChannelBanTimelineState");
                    auto *message = first->findChild<QLabel *>("ChannelBanTimelineMessage");
                    check("A wrapped ban message keeps the status and message near the top",
                          title && message && title->mapTo(first, QPoint()).y() < 25 &&
                          message->mapTo(first, QPoint()).y() < 55 &&
                          message->height() > message->fontMetrics().height() * 2);
                    auto *last = events.back();
                    const auto previousScroll = scrollbar->value();
                    historyScroll->ensureWidgetVisible(last, 0, 0);
                    owntimeout::pump(70);
                    check("The shared scroll area can reach the twentieth event",
                          scrollbar->value() > previousScroll &&
                          viewport->rect().intersects(QRect(last->mapTo(viewport, QPoint()),
                                                            last->size())));
                }
            }
            history->setChannelLoader({});
        }
        card.resize(originalSize);
        {
            PublicBanHistoryWidget legacy(nullptr);
            legacy.appendRows({{now, QStringLiteral("legacy_channel"),
                                BanStatus::Unresolved, {}, {}, false}}, false);
            check("A legacy server does not invent one ban for each channel card",
                  legacy.findChildren<QToolButton *>("UsercardBanChannelCount").isEmpty());
        }
#endif
        auto *back = card.findChild<QWidget *>("UsercardMessagesToggle");
        check("Messages can be reopened from the ban history",
              back && QMetaObject::invokeMethod(back, "leftClicked") &&
                  tabs->currentWidget() == messages);
#ifdef NOCTIS_PUBLIC_RELAY
        check("Leaving history clears only the rows and keeps the count for the same card",
              history->findChildren<QWidget *>("UsercardBanHistoryCard").empty());
        split.setModerationMode(false);
        check("Moderator with mode off keeps the ordinary layout",
              !UserInfoPopupTestAccess::canPreview(card, true) && !history->isVisible());
        split.setModerationMode(true);
        check("A viewer cannot get the inline preview by switching mode on",
              !UserInfoPopupTestAccess::canPreview(card, false));
        check("Moderator role and moderation mode enable the preview",
              UserInfoPopupTestAccess::canPreview(card, true));
        check("Signed out profile does not mount a history panel",
              !history->isVisible());

        // The moderator controls trigger the delayed profile fit (30 ms).
        // Let it finish before measuring movement caused by a drag.
        owntimeout::pump(120);
        // Supply offline rows, keeping the real card layout, sizing and gestures.
        UserInfoPopupTestAccess::placeHistory(card, true);
        history->clear();
        history->setPageStatus(uiText("No recorded bans."));
        const auto settle = [] {
            for (int i = 0; i < 4; ++i)
                QApplication::processEvents();
        };
        settle();
        const int emptyHeight = history->height();
        check("Empty result has a compact centered status",
              history->isVisible() && emptyHeight > 10 && emptyHeight < messages->height() / 2 &&
              history->findChild<QLabel *>("UsercardBanHistoryStatus")->alignment() == Qt::AlignCenter);
        history->setPageStatus(uiText("Couldn't load ban history."));
        history->setMore(uiText("Retry"), true);
        settle();
        check("Failed query leaves retry visible", history->moreButton()->isVisible());
        history->clear();
        UserInfoPopupTestAccess::setBanCount(card, 6);
        history->setChannelLoader([](const QString &, QJsonValue, QObject *,
                                    ChannelBanTimelineReply done) {
            done(ChannelBanTimelinePage{{{QStringLiteral("10.12.2026 10:00"),
                uiText("Ban lifted"), QStringLiteral("Earlier message"), true, false}}, {}});
        });
        history->appendRows({{now, QStringLiteral("fixture_one"), BanStatus::Unresolved,
                              {}, QStringLiteral("Hello"), false, 5}}, false);
        settle();
        auto *total = history->findChild<QToolButton *>("UsercardBanTotal");
        auto *divider = history->findChild<QWidget *>("UsercardBanDivider");
        auto *scroll = history->findChild<QScrollArea *>("UsercardBanScroll");
        auto *first = history->findChild<QWidget *>("UsercardBanHistoryCard");
        check("One inline card fits above messages with total and divider",
              total && total->isVisible() && total->text() == uiText("Total bans: %1").arg(6) &&
              divider && divider->isVisible() && first && scroll &&
              first->height() <= scroll->viewport()->height() && history->height() > emptyHeight);
        history->appendRows({{now-10000, QStringLiteral("fixture_two"), BanStatus::Returned,
                              now, QStringLiteral("Earlier"), false, 1}}, false);
        settle();
        check("The first row still fits and additional channels scroll",
              first->height() <= scroll->viewport()->height() &&
              scroll->verticalScrollBar()->maximum() > 0);
        if (auto path = parser.value(QStringLiteral("screenshot")); !path.isEmpty())
            card.grab().save(path + ".inline.png");
        const auto drag = [&](int delta) {
            const QPoint position = divider->rect().center();
            const auto start = divider->mapToGlobal(position);
            for (auto type : {QEvent::MouseButtonPress, QEvent::MouseMove, QEvent::MouseButtonRelease})
            {
                const QPoint shift(0, type == QEvent::MouseButtonPress ? 0 : delta);
                QMouseEvent mouse(type, position + shift, start + shift,
                    type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                    type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton,
                    Qt::NoModifier);
                QApplication::sendEvent(divider, &mouse);
                settle();
            }
        };
        const int baseHeight = history->height();
        const auto initialGeometry = card.geometry();
        drag(38);
        check("Divider resizes without moving the popup", history->height() > baseHeight &&
              card.geometry() == initialGeometry);
        drag(-history->height());
        check("Drag to the top collapses to the total",
              total->isVisible() && !scroll->isVisible() && history->height() < baseHeight);
        drag(40);
        check("Reverse drag reopens the panel", scroll->isVisible() && history->height() >= baseHeight);
        total->click();
        settle();
        check("Clicking total can collapse", !scroll->isVisible());
        total->click();
        settle();
        check("Clicking total can restore", scroll->isVisible());
        UserInfoPopupTestAccess::placeHistory(card, false);
        check("Switching presentation preserves the original rows",
              history->parentWidget() == banPage && history->isAncestorOf(first) &&
              history->findChildren<QWidget *>("UsercardBanHistoryCard").size() == 2);
        split.setModerationMode(false);
        data.userId = QStringLiteral("4949");
        data.login = QStringLiteral("another_user");
        card.setOfflinePreviewData(data);
        check("The new card does not show the previous total",
              !headerTitle->text().startsWith(uiText("Total bans: %1").arg(QStringLiteral("60"))));
#endif
        QFile report(parser.value(QStringLiteral("report")));
        if (!report.open(QIODevice::WriteOnly))
            return 61;
        report.write(QJsonDocument(checks).toJson());
        return ok ? 0 : 62;
    }
    if (parser.isSet(QStringLiteral("whats-new-sizing-check")))
    {
        widgets::installInitialDialogSizing(qapp);
        QWidget parent;
        parent.setScreen(screen);
        const auto area = parent.screen()->availableGeometry();
        parent.setGeometry(QRect(area.topLeft() + QPoint(25, 30), area.size() / 2));
        parent.show();
        QApplication::processEvents();
        QJsonArray checks;
        const auto check = [&checks](const char *name, bool ok) {
            checks.append(QJsonObject{{"name", QString::fromLatin1(name)}, {"ok", ok}});
            return ok;
        };
        if (scenario == u"b" || scenario == u"empty")
        {
            bool continued = false;
            QElapsedTimer clock;
            clock.start();
            showNoctisServerUpgradeNotice(&parent, "2.1.7", "2.1.8",
                                          [&] { continued = true; });
            QApplication::processEvents();
            auto *notice = parent.findChild<QDialog *>("NoctisServerAccessUpgrade");
            auto *proceed = notice ? notice->findChild<QPushButton *>("NoctisContinueAfterServerNotice") : nullptr;
            auto *access = notice ? notice->findChild<QPushButton *>("NoctisOpenServerAccess") : nullptr;
            auto *toggle = notice ? notice->findChild<QPushButton *>("NoctisToggleServerData") : nullptr;
            auto *scroll = notice ? notice->findChild<QScrollArea *>() : nullptr;
            if (!notice || !proceed || !access || !toggle || !scroll)
                return 25;
            bool ok = check("the access notice is a separate modal window within the work area",
                            notice->isModal() && area.contains(notice->frameGeometry()) &&
                                !parent.findChild<QDialog *>("NoctisWhatsNew"));
            const auto disclosures = notice->findChildren<QLabel *>("NoctisServerDataDetail");
            auto *accessTitle = notice->findChild<QLabel *>("NoctisServerAccessTitle");
            const auto labels = notice->findChildren<QLabel *>();
            const auto shows = [&labels](const char *key) {
                return std::ranges::any_of(labels, [key](const auto *label) {
                    return label->isVisible() && label->text() == uiText(key);
                });
            };
            ok &= check("the notice separates the ban test, offline auto-replies and data",
                        accessTitle && accessTitle->text() == uiText("Access to Noctis Server") &&
                            shows("Ban database (test)") && shows("Auto-replies") &&
                            shows("You need server approval and Twitch moderation rights. After approval, auto-replies keep working during server outages.") &&
                            shows("Your data"));
            const int compactHeight = notice->height();
            ok &= check("the initial notice fits without scrolling",
                        scroll->verticalScrollBar()->maximum() == 0 &&
                            std::ranges::all_of(disclosures, [](const auto *label) {
                                return !label->isVisible();
                            }));
            ok &= check("both actions start disabled",
                        !proceed->isEnabled() && !access->isEnabled());
            toggle->click();
            QApplication::processEvents();
            const auto expandedFrame = notice->frameGeometry();
            ok &= check("the disclosure opens in the same window and stays on screen",
                        disclosures.size() == 4 && notice->height() > compactHeight &&
                            area.contains(expandedFrame) &&
                            shows("Access request") && shows("Lookups and updates") &&
                            shows("Link and image previews") && shows("Connection") &&
                            std::ranges::all_of(disclosures, [](const auto *label) {
                                return label->isVisible() && label->wordWrap() && !label->text().isEmpty();
                            }));
            if (!disclosures.isEmpty())
            {
                scroll->ensureWidgetVisible(disclosures.back(), 0, 0);
                auto *last = disclosures.back();
                ok &= check("the end of the disclosure and the footer are reachable",
                            scroll->viewport()->rect().contains(
                                QRect(last->mapTo(scroll->viewport(), QPoint{}), last->size())) &&
                                notice->rect().contains(QRect(proceed->mapTo(notice, QPoint{}), proceed->size())));
                notice->grab().save(parser.value(QStringLiteral("screenshot")) + ".details.png");
            }
            toggle->click();
            QApplication::processEvents();
            ok &= check("hiding the disclosure restores compact height and clears scrolling",
                        notice->height() == compactHeight &&
                            scroll->verticalScrollBar()->maximum() == 0);
            notice->reject();
            ok &= check("Escape and window close cannot dismiss the notice early",
                        !notice->close() && notice->isVisible() && !continued);
            const bool enabled = publiclogchecks::waitUntil([&] {
                return proceed->isEnabled() && access->isEnabled();
            }, 6500);
            ok &= check("the actions unlock after five seconds", enabled && clock.elapsed() >= 5000);
            notice->grab().save(parser.value(QStringLiteral("screenshot")));
            if (scenario == u"b")
            {
                access->click();
                auto *request = parent.findChild<QPushButton *>("NoctisRequestServerAccess");
                ok &= check("Open access request opens the existing access form", request && request->isVisible());
                auto *form = parent.findChild<QDialog *>("NoctisServerIntro");
                bool banDatabaseVisible = false;
                if (form)
                {
                    for (auto *label : form->findChildren<QLabel *>())
                    {
                        if (label->text().contains(uiText("Ban database (test)"), Qt::CaseInsensitive))
                        {
                            banDatabaseVisible = label->isVisible() &&
                                label->height() >= label->heightForWidth(label->width()) &&
                                form->rect().contains(QRect(label->mapTo(form, QPoint()), label->size()));
                            break;
                        }
                    }
                }
                ok &= check("Access form explains the ban database without clipping", banDatabaseVisible);
            }
            else
            {
                proceed->click();
            }
            ok &= check("closing the notice continues startup", continued);
            QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            continued = false;
            showNoctisServerUpgradeNotice(&parent, "2.1.8", "2.1.9", [&] { continued = true; });
            ok &= check("a later upgrade does not repeat the transition notice",
                        continued && !parent.findChild<QDialog *>("NoctisServerAccessUpgrade"));
            QFile report(parser.value(QStringLiteral("report")));
            if (!report.open(QIODevice::WriteOnly))
                return 26;
            report.write(QJsonDocument(QJsonObject{{"checks", checks},
                                                   {"compactHeight", compactHeight},
                                                   {"expandedHeight", expandedFrame.height()},
                                                   {"screenHeight", area.height()}}).toJson());
            return ok ? 0 : 1;
        }
        showWhatsNewDialog(&parent, QStringLiteral("2.1.6"));
        QApplication::processEvents();
        auto *dialog = parent.findChild<QDialog *>(QStringLiteral("NoctisWhatsNew"));
        auto *scroll = dialog ? dialog->findChild<QScrollArea *>() : nullptr;
        if (!dialog || !scroll)
            return 25;
        const auto frame = dialog->frameGeometry();
        const auto centeredOnParent = qAbs(frame.center().x() - parent.frameGeometry().center().x()) < 36 ||
            qAbs(frame.left() - area.left()) < 36;
        const auto bounded = check("dialog is compact and inside the work area",
                                   area.contains(frame) && frame.height() < area.height() * 0.83);
        const auto placed = check("dialog opens over the parent toward its edge of the screen",
                                  frame.intersects(parent.frameGeometry()) && centeredOnParent);
        const bool longNotes = scenario == u"long";
        const auto scrollOk = check("long release notes scroll inside the dialog",
                                   (scroll->verticalScrollBar()->maximum() > 0) == longNotes);
        const auto visible = check("all actions fit inside the dialog",
            std::ranges::all_of(dialog->findChildren<QPushButton *>(), [dialog](const auto *button) {
                return button->isVisible() && dialog->rect().contains(QRect(button->mapTo(dialog, QPoint{}), button->size()));
            }));
        dialog->grab().save(parser.value(QStringLiteral("screenshot")));
        QFile report(parser.value(QStringLiteral("report")));
        if (!report.open(QIODevice::WriteOnly))
            return 26;
        report.write(QJsonDocument(QJsonObject{{"checks", checks}, {"height", frame.height()},
                                               {"screenHeight", area.height()}}).toJson());
        return bounded && placed && scrollOk && visible ? 0 : 1;
    }
    if (parser.isSet(QStringLiteral("noctis-tooltip-checks")))
        return preview::checkNoctisTooltips(parser.value(QStringLiteral("report")),
                                            parser.value(QStringLiteral("screenshot")));
    if (parser.isSet(QStringLiteral("upload-routing-checks")))
        return preview::uploadchecks::checkRouting(parser.value(QStringLiteral("report")));
    if (parser.isSet(QStringLiteral("upload-draft-checks")))
        return preview::uploadchecks::run(parser.value(QStringLiteral("report")));
    if (parser.isSet(QStringLiteral("startup-history-checks")))
        return preview::checkStartupHistory(parser.value(QStringLiteral("report")));
    if (parser.isSet(QStringLiteral("history-badge-checks")))
        return preview::checkHistoryBadges(parser.value(QStringLiteral("report")));
    if (parser.isSet(QStringLiteral("service-health-checks")))
    {
        using namespace servicehealth;
        NetworkManager::init();
        QTcpServer server;
        if (!server.listen(QHostAddress::LocalHost, 0)) return 40;
        bool healthy = false;
        int hits = 0;
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
            auto *socket = server.nextPendingConnection();
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
                socket->readAll();
                ++hits;
                socket->write(healthy ? "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 11\r\n\r\n{\"id\":\"ok\"}"
                                      : "HTTP/1.1 503 Unavailable\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
                socket->disconnectFromHost();
            });
        });
        PixmapButton anchor;
        ServiceHealthCard card(&anchor);
        pajlada::Signals::SignalHolder holder;
        holder.managedConnect(changed, [&] { card.refresh(); });
        const QUrl url(QStringLiteral("http://127.0.0.1:%1/test").arg(server.serverPort()));
        const NetworkResult timeout(QNetworkReply::TimeoutError, {}, {});
        for (int i = 0; i < 8; ++i) failed(SevenTV, url, timeout);
        const bool quiet = anchor.isHidden() && !entries[SevenTV].url.isEmpty() && hits == 0;
        const bool visible = publiclogchecks::waitUntil([&] { return !anchor.isHidden(); }, 9000);
        const bool singleProbe = hits == 1;
        card.open();
        const bool shown = card.isVisible();
        card.grab().save(parser.value(QStringLiteral("screenshot")));
        healthy = true;
        card.findChild<QPushButton *>()->click();
        const bool recovered = publiclogchecks::waitUntil([&] { return anchor.isHidden() && !card.isVisible(); }, 5000);
        failed(History, url, timeout);
        success(History);
        QEventLoop wait;
        QTimer::singleShot(4400, &wait, &QEventLoop::quit);
        wait.exec();
        const bool cancelled = hits == 2 && !entries[History].unavailable;
        QFile report(parser.value(QStringLiteral("report")));
        if (report.open(QIODevice::WriteOnly))
            report.write(QJsonDocument(QJsonObject{{"quiet", quiet}, {"visible", visible},
                {"singleProbe", singleProbe}, {"card", shown}, {"recovered", recovered},
                {"cancelled", cancelled}, {"requests", hits}}).toJson());
        NetworkManager::deinit();
        return quiet && visible && singleProbe && shown && recovered && cancelled ? 0 : 41;
    }
    if (parser.isSet(QStringLiteral("emote-picker-check")))
        return EmotePickerPreviewCheck::run(parser.value(QStringLiteral("screenshot"))) ? 0 : 43;
    if (parser.isSet(QStringLiteral("emote-picker-size-check")))
        return emotePickerSizing::run(parser.value(QStringLiteral("scale")).toFloat(),
                                      parser.value(QStringLiteral("report")),
                                      parser.value(QStringLiteral("screenshot"))) ? 0 : 43;
#ifdef NOCTIS_PUBLIC_RELAY
    if (parser.isSet(QStringLiteral("server-notice-check")))
    {
        QTemporaryDir directory;
        if (!directory.isValid())
            return 82;
        const auto dismissal = directory.filePath(QStringLiteral("dismissed-notice"));
        Notebook notebook(nullptr);
        notebook.resize(480, 420);
        auto *first = new QWidget(&notebook);
        auto *second = new QWidget(&notebook);
        auto *input = new QLineEdit(first);
        notebook.addPage(first, QStringLiteral("kopsteep"), true);
        notebook.addPage(second, QStringLiteral("morphe_ya"), false);
        bool reopenAvailable = false;
        auto *banner = new PublicServerNoticeBanner(&notebook, dismissal, [&](bool available) {
            reopenAvailable = available;
            notebook.refresh();
        });
        notebook.setWorkspaceBanner(banner);
        notebook.show();
        notebook.activateWindow();
        input->setFocus();
        QApplication::processEvents();
        const int withoutBanner = first->y();
        const noctis::PublicServerNotice notice{
            QStringLiteral("27be6e91-3fce-4a2d-bbf1-ea68762ded5a"),
            QStringLiteral("maintenance"),
            QStringLiteral("Через 10 минут перезапустим сервер. Во время перезапуска 7TV и история чата могут быть недоступны на 1–2 минуты. <b>Текст</b>"),
            QDateTime::currentMSecsSinceEpoch() + 300000};
        banner->setNotice(notice);
        QApplication::processEvents();
        auto *body = banner->findChild<QLabel *>("NoctisServerNoticeBody");
        auto *close = banner->findChild<QPushButton *>("NoctisDismissServerNotice");
        const auto offline = noctis::noticeAfterStatus(
            notice, QStringLiteral("unavailable"), {}, notice.expiresAtMs - 1000);
        banner->setNotice(offline);
        QApplication::processEvents();
        if (!banner->isVisible() || !body || body->text() != notice.text)
            return 86;
        const bool appeared = banner->isVisible() && first->y() > withoutBanner &&
            first->y() == banner->geometry().bottom() + 1 &&
            body && body->textFormat() == Qt::PlainText && body->text() == notice.text &&
            input->hasFocus() && !reopenAvailable;
        notebook.select(second, false);
        notebook.resize(330, 420);
        QApplication::processEvents();
        const bool reflowed = banner->isVisible() && second->y() == banner->geometry().bottom() + 1 &&
            body && body->height() >= body->heightForWidth(body->width());
        banner->setNotice(notice);
        const auto path = parser.value(QStringLiteral("screenshot"));
        if (!path.isEmpty())
            notebook.grab().save(path);
        if (close)
            close->click();
        QApplication::processEvents();
        const bool dismissed = banner->isHidden() && reopenAvailable &&
            second->y() < banner->geometry().bottom();
        {
            PublicServerNoticeBanner restored(&notebook, dismissal, [](bool) {});
            restored.setNotice(notice);
            if (!restored.isHidden())
                return 83;
        }
        banner->reopen();
        const bool reopened = banner->isVisible() && !reopenAvailable;
        for (const auto location : {NotebookTabLocation::Bottom, NotebookTabLocation::Left,
                                    NotebookTabLocation::Right})
        {
            notebook.setTabLocation(location);
            if (second->y() != banner->geometry().bottom() + 1 ||
                second->x() != banner->x() || second->width() != banner->width())
                return 84;
        }
        banner->setNotice(noctis::noticeAfterStatus(
            offline, QStringLiteral("unavailable"), {}, notice.expiresAtMs));
        if (!banner->isHidden() || reopenAvailable)
            return 87;
        banner->setNotice(notice);
        banner->setNotice(noctis::noticeAfterStatus(
            notice, QStringLiteral("approved"), {{"notice", QJsonValue::Null}},
            notice.expiresAtMs - 1000));
        const bool revoked = banner->isHidden() && !reopenAvailable;
        std::fprintf(stderr, "server notice: shown=%d reflow=%d dismissed=%d reopened=%d revoked=%d\n",
                     appeared, reflowed, dismissed, reopened, revoked);
        return appeared && reflowed && dismissed && reopened && revoked ? 0 : 85;
    }
#endif
    if (parser.isSet(QStringLiteral("badge-picker-check")))
    {
        NetworkManager::init();
        const bool ok = BadgePickerPreviewCheck::run(parser.value(QStringLiteral("screenshot")));
        NetworkManager::deinit();
        return ok ? 0 : 42;
    }
#endif
    if (clipDemo)
    {
        app.settings.showLinkTitles = false;  // offline: no resolver request
    }
    if (parser.isSet(QStringLiteral("link-preview-checks")))
    {
        QJsonArray checks;
        const int failed = linkpreview::runLinkPreviewChecks(app.settings, checks);
        QFile out(parser.value(QStringLiteral("report")));
        if (out.open(QIODevice::WriteOnly))
        {
            out.write(QJsonDocument(QJsonObject{{"mode", "link-preview"},
                                                {"checks", checks}})
                          .toJson());
        }
        return failed == 0 ? 0 : 30;
    }
    if (parser.isSet(QStringLiteral("public-logs-checks")))
    {
        QJsonArray checks;
        const int failed = publiclogchecks::runPublicLogChecks(checks);
        QFile out(parser.value(QStringLiteral("report")));
        if (out.open(QIODevice::WriteOnly))
        {
            out.write(QJsonDocument(QJsonObject{{"mode", "public-logs"},
                                                {"checks", checks}})
                          .toJson());
        }
        return failed == 0 ? 0 : 32;
    }
    if (parser.isSet(QStringLiteral("viewer-counts-live")))
    {
        NetworkManager::init();
        std::optional<QHash<QString, unsigned>> counts;
        chatterino::TwitchGql::getViewerCounts(
            parser.value(QStringLiteral("viewer-counts-live")).split(','),
            [&](QHash<QString, unsigned> value) {
                counts = value;
            });
        publiclogchecks::waitUntil([&] {
            return counts.has_value();
        }, 20000);
        QJsonObject result;
        if (counts)
        {
            for (auto it = counts->begin(); it != counts->end(); ++it)
            {
                result.insert(it.key(), double(it.value()));
            }
        }
        QFile out(parser.value(QStringLiteral("report")));
        if (out.open(QIODevice::WriteOnly))
        {
            out.write(QJsonDocument(QJsonObject{{"answered", counts.has_value()},
                                                {"counts", result}})
                          .toJson());
        }
        return counts ? 0 : 35;
    }
    if (parser.isSet(QStringLiteral("seventv-personal-live")))
    {
        NetworkManager::init();
        auto &lookup = SeventvPersonalLookup::instance();
        const auto store = QDir(QDir::tempPath())
                               .filePath(QStringLiteral("seventv-personal-test.json"));
        QFile::remove(store);
        lookup.setStorePath(store);
        const auto users =
            parser.value(QStringLiteral("seventv-personal-live")).split(',');
        for (const auto &user : users)
        {
            const auto parts = user.split(':');
            lookup.noteChatter(parts.value(0), parts.value(1));
        }
        QElapsedTimer timer;
        timer.start();
        // every user answered (a set or "none") and every found set loaded
        auto done = [&] {
            for (const auto &user : users)
            {
                const auto id = user.split(':').value(0);
                const auto set = lookup.rememberedSet(id);
                if (lookup.queued() > 0 ||
                    (!set.isEmpty() &&
                     app.personalEmotes.getEmoteSetsForTwitchUser(id).isEmpty()))
                {
                    return false;
                }
            }
            return true;
        };
        publiclogchecks::waitUntil([&] {
            return timer.elapsed() > 1500 && done();
        }, 30000);
        lookup.save();
        lookup.setStorePath(store);  // read back from disk
        QJsonObject result;
        for (const auto &user : users)
        {
            const auto id = user.split(':').value(0);
            QStringList names;
            for (const auto &set :
                 app.personalEmotes.getEmoteSetsForTwitchUser(id))
            {
                for (const auto &[name, emote] : *set)
                {
                    names.append(name.string);
                }
            }
            result.insert(id, QJsonObject{
                                  {"rememberedSet", lookup.rememberedSet(id)},
                                  {"emotes", names.join(' ')},
                              });
        }
        std::fprintf(stderr, "%s\n",
                     QJsonDocument(result).toJson().constData());
        QFile::remove(store);
        return 0;
    }
    if (parser.isSet(QStringLiteral("public-logs-live")))
    {
        const auto who = parser.value(QStringLiteral("public-logs-live")).split(',');
        if (who.size() != 3)
        {
            return 33;
        }
        NetworkManager::init();
        QJsonArray pages;
        QJsonObject cursor;
        QElapsedTimer timer;
        timer.start();
        for (int i = 0; i < 2; ++i)
        {
            std::optional<QJsonObject> result;
            chatterino::publiclogs::requestPage(
                who[0], who[1], who[2], cursor, nullptr,
                [&](const QJsonObject &value) {
                    result = value;
                });
            publiclogchecks::waitUntil([&] {
                return result.has_value();
            }, 40000);
            if (!result)
            {
                break;
            }
            auto rows = result->value("rows").toArray();
            QJsonObject summary{{"status", result->value("status")},
                                {"error", result->value("error")},
                                {"more", result->value("more")},
                                {"rows", rows.size()},
                                {"ms", double(timer.elapsed())}};
            if (!rows.isEmpty())
            {
                summary.insert("newest", rows.first().toObject().value("time_utc"));
                summary.insert("oldest", rows.last().toObject().value("time_utc"));
            }
            pages.append(summary);
            cursor = result->value("next_cursor").toObject();
            if (!result->value("more").toBool())
            {
                break;
            }
        }
        QFile out(parser.value(QStringLiteral("report")));
        if (out.open(QIODevice::WriteOnly))
        {
            out.write(QJsonDocument(QJsonObject{{"mode", "public-logs-live"},
                                                {"pages", pages}})
                          .toJson());
        }
        return pages.isEmpty() ? 34 : 0;
    }
    const bool historyChecks = parser.isSet(QStringLiteral("history-checks"));
#ifdef LEAFYRINO_BASELINE_USERCARD_PREVIEW
    if (historyChecks)
    {
        return 26;
    }
#endif
    auto splitOwner = std::make_unique<Split>(nullptr);
    auto &split = *splitOwner;
#ifndef LEAFYRINO_BASELINE_USERCARD_PREVIEW
    if (parser.isSet(QStringLiteral("roles-checks")))
    {
        QJsonArray checks;
        const int failed = roleschecks::runRolesChecks(
            split, fixture(scenario),
            std::clamp(parser.value(QStringLiteral("scale")).toFloat(), 0.75F, 2.0F),
            parser.value(QStringLiteral("screenshot")), checks);
        QFile out(parser.value(QStringLiteral("report")));
        if (out.open(QIODevice::WriteOnly))
        {
            out.write(QJsonDocument(QJsonObject{{"mode", "roles"},
                                                {"checks", checks}})
                          .toJson());
        }
        splitOwner.reset();
        return failed == 0 ? 0 : 33;
    }
#endif
#ifndef LEAFYRINO_BASELINE_USERCARD_PREVIEW
    if (parser.isSet(QStringLiteral("moderation-workspace-check")))
    {
        widgets::installInitialDialogSizing(qapp);
        std::unique_ptr<QDialog> dialog(makeModerationWorkspacePreview(nullptr));
        dialog->setAttribute(Qt::WA_DeleteOnClose, false);
        dialog->setAttribute(Qt::WA_DontShowOnScreen);
        dialog->show();
        owntimeout::pump(750);
        auto *tabs = dialog->findChild<QTabWidget *>();
        bool ok = true;
        QJsonArray checks;
        const auto report = [&](QString name, bool pass) {
            checks.push_back(QJsonObject{{"name", name}, {"ok", pass}}); ok &= pass;
        };
        report("Moderation workspace has its final title and five sections",
               tabs && tabs->count() == 5 && dialog->windowTitle() == uiText("Moderation workspace"));
        report("Workspace uses one integrated caption",
               dialog->windowFlags().testFlag(Qt::FramelessWindowHint) &&
               dialog->findChildren<QWidget *>("NoctisDialogHeader").size() == 1);
#ifdef Q_OS_WIN
        if (QGuiApplication::platformName() == QStringLiteral("windows"))
        {
            const auto hwnd = reinterpret_cast<HWND>(dialog->winId());
            RECT frame{};
            POINT origin{};
            report("Windows adds no caption above the moderation workspace",
                   IsWindow(hwnd) && GetWindowRect(hwnd, &frame) &&
                   ClientToScreen(hwnd, &origin) && origin.y == frame.top &&
                   (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CAPTION) != WS_CAPTION);
        }
#endif
        report("Workspace header offers close only",
               dialog->findChild<QToolButton *>("DialogClose") &&
               !dialog->findChild<QToolButton *>("DialogMinimize") &&
               !dialog->findChild<QToolButton *>("DialogMaximize"));
        report("Journal starts compact and remains resizable",
               dialog->height() <= 580 && dialog->maximumHeight() > dialog->height());
        const auto reviewFits = [](QWidget *page) {
            auto *queue = page->findChild<QTableWidget *>("AppealQueue");
            auto *history = page->findChild<QTextEdit *>("AppealHistoryText");
            auto *reply = page->findChild<QLineEdit *>("AppealResolution");
            auto *templates = page->findChild<QComboBox *>("AppealTemplates");
            if (!queue || !history || !reply || !templates ||
                queue->mapTo(page, queue->rect().topRight()).x() >=
                    history->mapTo(page, QPoint{}).x() ||
                history->viewport()->height() < history->fontMetrics().lineSpacing())
                return false;
            QList<QWidget *> controls{queue, history, reply, templates};
            for (auto *button : page->findChildren<QPushButton *>())
                if (button->isVisible())
                    controls.append(button);
            QList<QRect> occupied;
            for (auto *widget : controls)
            {
                const QRect box(widget->mapTo(page, QPoint{}), widget->size());
                if (!widget->isVisible() || !page->rect().contains(box))
                    return false;
                for (const auto &other : occupied)
                    if (other.intersects(box))
                        return false;
                occupied.append(box);
            }
            return true;
        };
        if (tabs)
        {
            for (int i = 0; i < tabs->count(); ++i)
            {
                tabs->setCurrentIndex(i);
                owntimeout::pump(80);
                auto *table = tabs->widget(i)->findChild<QTableWidget *>();
                const auto tab = tabs->tabText(i);
                if (i == 3)
                {
                    auto *page = tabs->widget(i);
                    report("Rewards are embedded in the workspace",
                           page->objectName() == QStringLiteral("ModerationRewards") ||
                               page->findChild<QWidget *>("ModerationRewards"));
                    const auto path = parser.value(QStringLiteral("screenshot"));
                    if (!path.isEmpty()) dialog->grab().save(path + QStringLiteral(".%1.png").arg(i));
                    continue;
                }
                if (i == 2)
                {
                    auto *page = tabs->widget(i);
                    auto *status = page->findChild<QComboBox *>("UnbanRequestStatus");
                    auto *resolution = page->findChild<QLineEdit *>("AppealResolution");
                    report("Unban requests offer history and constrained reply templates",
                           status && status->count() == 5 && status->currentData().toString() == "pending" &&
                               resolution && resolution->maxLength() == 500 &&
                               page->findChild<QComboBox *>("AppealTemplates"));
                    owntimeout::pump(350);
                    auto *queue = page->findChild<QTableWidget *>("AppealQueue");
                    auto *search = page->findChild<QLineEdit *>("AppealSearch");
                    auto *name = page->findChild<QLabel *>("AppealName");
                    auto *sections = page->findChild<QTabBar *>("AppealHistoryTabs");
                    auto *history = page->findChild<QTextEdit *>("AppealHistoryText");
                    auto *earlier = page->findChild<QPushButton *>("AppealEarlier");
                    const bool ready = queue && queue->rowCount() == 3 && search && name &&
                                       sections && sections->count() == 3 && history &&
                                       history->isReadOnly() && earlier && resolution;
                    report("Appeal history, queue and reply use the same legible antialiased font",
                           ready && history->font().pointSizeF() >= 11.5 &&
                           history->font().weight() >= QFont::DemiBold &&
                           history->font().styleStrategy() == QFont::PreferAntialias &&
                           history->font().family() == dialog->font().family() &&
                           queue->font().pointSizeF() == history->font().pointSizeF() &&
                           resolution->font().pointSizeF() == history->font().pointSizeF());
                    report("Appeal review has a left queue and separate non-overlapping controls",
                           ready && reviewFits(page));
                    if (ready)
                    {
                        const auto reviewing = [&](const QString &login) {
                            return name->text().contains(login, Qt::CaseInsensitive) &&
                                   history->toPlainText().contains(login, Qt::CaseInsensitive);
                        };
                        report("First request opens with literal chat text, without enabling decisions in preview",
                               queue->currentRow() == 0 && sections->currentIndex() == 0 &&
                               reviewing("ExampleUser") && history->toPlainText().contains("<chat>") &&
                               earlier->isVisible() && earlier->isEnabled() && !resolution->isEnabled());
                        earlier->click();
                        owntimeout::pump(350);
                        report("Overlapping history pages preserve unique messages and stop at the end",
                               history->toPlainText().count("Older #1") == 1 &&
                               history->toPlainText().count("<chat>") == 1 &&
                               (!earlier->isVisible() || !earlier->isEnabled()));
                        sections->setCurrentIndex(1);
                        owntimeout::pump(350);
                        report("Past punishments are separate from chat",
                               history->toPlainText().contains("ModExample") &&
                               !history->toPlainText().contains("<chat>"));
                        const auto actionPath = parser.value(QStringLiteral("screenshot"));
                        if (!actionPath.isEmpty())
                            dialog->grab().save(actionPath + QStringLiteral(".actions.png"));
                        sections->setCurrentIndex(2);
                        owntimeout::pump(350);
                        report("Moderator notes are separate from chat and punishments",
                               history->toPlainText().contains("NoteExample") &&
                               !history->toPlainText().contains("<chat>"));
                        sections->setCurrentIndex(0);
                        queue->setCurrentCell(1, 0);
                        owntimeout::pump(350);
                        report("Switching requests replaces both the applicant and their history",
                               reviewing("ExampleSender") &&
                               !history->toPlainText().contains("ExampleUser", Qt::CaseInsensitive) &&
                               !history->toPlainText().contains("Older #1") &&
                               !history->toPlainText().contains("NoteExample"));
                        search->setText("no_such_applicant");
                        owntimeout::pump(350);
                        report("An empty queue hides the previous applicant and prevents a decision",
                               (!name->isVisible() || !name->text().contains("ExampleSender", Qt::CaseInsensitive)) &&
                               (!history->isVisible() || history->toPlainText().isEmpty()) &&
                               (!resolution->isVisible() || !resolution->isEnabled()));
                        search->setText("thirdviewer");
                        owntimeout::pump(350);
                        report("The queue selects the visible applicant when filtering by login",
                               reviewing("ThirdViewer") && !history->toPlainText().contains("ExampleSender", Qt::CaseInsensitive));
                        search->clear();
                        queue->setCurrentCell(1, 0);
                        owntimeout::pump(35);
                        queue->setCurrentCell(0, 0);
                        owntimeout::pump(350);
                        report("A late reply cannot replace the restored first applicant",
                               reviewing("ExampleUser") && !history->toPlainText().contains("ExampleSender", Qt::CaseInsensitive) &&
                               !history->toPlainText().contains("ThirdViewer", Qt::CaseInsensitive));
                    }
                }
                if (i == 4)
                {
                    report("Moderator totals contain exactly two unique bans, no role changes or untimeouts",
                        table && table->rowCount() == 1 && table->columnCount() == 7 &&
                        table->item(0, 1)->text() == "2" && table->item(0, 2)->text() == "0" &&
                        table->item(0, 6)->text() == "2");
                }
                report(tab + " fixture rows", table && table->rowCount() > 0);
                bool columnsReachable = table && table->horizontalScrollBar()->maximum() == 0;
                if (table && !columnsReachable && dialog->width() < 720)
                {
                    auto *last = table->item(0, table->columnCount() - 1);
                    table->scrollToItem(last);
                    columnsReachable = last && table->viewport()->rect().intersects(table->visualItemRect(last));
                    table->horizontalScrollBar()->setValue(0);
                }
                report(tab + " columns fit or are reachable on a narrow screen", columnsReachable);
                if (i == 0)
                {
                    report("The message context header fits its column",
                        table && table->columnWidth(4) >= table->horizontalHeader()->sectionSizeHint(4));
                    report("Action journal follows advancing and empty pages, deduplicating actions",
                        table && table->rowCount() == 4 &&
                            table->item(1, 1)->text() == uiText("Untimeout"));
                    report("Action journal shows the localized VIP role action",
                        table && table->rowCount() == 4 &&
                            table->item(2, 1)->text() == uiText("VIP granted"));
                    report("Context is limited to punishments and excludes held, foreign or mismatched chat",
                        table && table->rowCount() == 4 &&
                            table->horizontalHeaderItem(4)->text() == uiText("Message context") &&
                            table->item(0, 4)->text().contains(QStringLiteral("Earlier chat message from ExampleUser")) &&
                            table->item(1, 4)->text() == QStringLiteral("—") &&
                            table->item(2, 4)->text() == QStringLiteral("—"));
                }
                bool fit = true;
                for (auto *button : tabs->widget(i)->findChildren<QPushButton *>())
                {
                    if (button->width() < button->minimumSizeHint().width())
                        qWarning() << "Button overflow" << button->text() << button->size() << button->minimumSizeHint();
                    fit &= button->width() >= button->minimumSizeHint().width();
                    if (i > 0 && (button->text() == uiText("Allow") || button->text() == uiText("Deny") ||
                        button->text() == uiText("Approve unban") || button->text() == uiText("Deny request")))
                        report(tab + " fixture action disabled " + button->text(), !button->isEnabled());
                }
                report(tab + " button labels fit", fit);
                const auto path = parser.value(QStringLiteral("screenshot"));
                if (!path.isEmpty()) dialog->grab().save(path + QStringLiteral(".%1.png").arg(i));
            }
        }
        if (tabs)
        {
            auto *enter = dialog->findChild<QPushButton *>("OpenBulkModeration");
            auto *page = dialog->findChild<QWidget *>("BulkModerationPage");
            auto *term = dialog->findChild<QLineEdit *>("BulkQuery");
            auto *find = dialog->findChild<QPushButton *>("BulkFind");
            auto *action = dialog->findChild<QComboBox *>("BulkAction");
            auto *view = dialog->findChild<QTableWidget *>("BulkMatches");
            auto *apply = dialog->findChild<QPushButton *>("BulkApply");
            auto *typed = dialog->findChild<QLineEdit *>("BulkConfirmChannel");
            auto *cancel = dialog->findChild<QPushButton *>("BulkCancel");
            auto *back = dialog->findChild<QPushButton *>("BulkBack");
            const auto path = parser.value(QStringLiteral("screenshot"));
            report("Bulk action sits apart from the five tabs", enter && enter->isVisible() &&
                enter->width() >= enter->minimumSizeHint().width() && !enter->geometry().intersects(tabs->tabBar()->geometry()));
            if (enter && page && term && find && action && view && apply && typed && cancel && back)
            {
                enter->click();
                owntimeout::pump(60);
                report("No blank bulk search or implicit action", page->isVisible() &&
                    !find->isEnabled() && !apply->isEnabled() && !tabs->isVisible());
                term->setText(uiText("Spoiler in the next scene").section(u' ', 0, 0));
                find->click();
                owntimeout::pump(120);
                report("Bulk selection deduplicates users", view->rowCount() == 4 &&
                    view->item(0, 0)->text() == "melon" && apply->isEnabled() && !typed->isVisible());
                if (view->rowCount() == 4)
                {
                    if (!path.isEmpty()) dialog->grab().save(path + ".bulk.png");
                    term->setText("no match here");
                    report("Changing a query discards all targets", view->rowCount() == 0 && !apply->isEnabled());
                    term->setText(uiText("Spoiler in the next scene").section(u' ', 0, 0));
                    find->click();
                    action->setCurrentIndex(2);
                    apply->click();
                    owntimeout::pump(90);
                    typed->setText("wrong_room");
                    report("Permanent ban needs channel confirmation", typed->isVisible() &&
                        !apply->isEnabled() && !term->isEnabled() && !view->isEnabled());
                    typed->setText("example_channel");
                    report("Correct channel arms only the pending confirmation", apply->isEnabled());
                    cancel->click();
                    action->setCurrentIndex(0);
                    view->item(2, 0)->setCheckState(Qt::Unchecked);
                    apply->click();
                    report("Double click does not execute a bulk action", !apply->isEnabled());
                    owntimeout::pump(460);
                    apply->click();
                    owntimeout::pump(690);
                    report("Only checked unrestricted users are processed once", !apply->isVisible() &&
                        view->item(0, 3)->text() == uiText("Applied") &&
                        view->item(1, 3)->text() == uiText("Already restricted") &&
                        view->item(2, 3)->text() == uiText("Excluded") &&
                        view->item(3, 3)->text() == uiText("Applied"));
                    if (!path.isEmpty()) dialog->grab().save(path + ".results.png");
                    find->click();
                    apply->click();
                    owntimeout::pump(460);
                    apply->click();
                    cancel->click();
                    owntimeout::pump(250);
                    report("Stop cancels even a delayed status reply", view->item(0, 3)->text() == uiText("Not sent") &&
                        view->item(3, 3)->text() == uiText("Not sent") && back->isEnabled());
                }
                back->click();
                owntimeout::pump(30);
                report("Returns to the same section without stale targets", tabs->isVisible() && view->rowCount() == 0);
            }
            else report("Missing bulk controls", false);
        }

        {
            const auto previousScale = app.settings.uiScale.getValue();
            app.settings.uiScale.setValue(1.5F);
            std::unique_ptr<QDialog> compact(makeModerationWorkspacePreview(nullptr));
            compact->setAttribute(Qt::WA_DeleteOnClose, false);
            compact->setAttribute(Qt::WA_DontShowOnScreen);
            compact->show();
            compact->resize(compact->minimumSize());
            owntimeout::pump(480);
            QLabel *prompt = nullptr;
            QLabel *status = nullptr;
            for (auto *label : compact->findChildren<QLabel *>())
            {
                if (label->property("moderationJournalPrompt").toBool())
                    prompt = label;
                if (label->property("moderationJournalStatus").toBool())
                    status = label;
            }
            const auto readable = [&](const QLabel *label) {
                return label && label->isVisible() &&
                    compact->rect().contains(label->mapTo(compact.get(), label->rect().bottomRight())) &&
                    label->height() >= label->heightForWidth(label->width());
            };
            const auto aboveStatus = [&](const QWidget *widget) {
                return widget && status &&
                    widget->mapTo(compact.get(), widget->rect().bottomLeft()).y() <
                        status->mapTo(compact.get(), QPoint{}).y();
            };
            auto *tabs = compact->findChild<QTabWidget *>();
            auto *table = tabs ? tabs->widget(0)->findChild<QTableWidget *>() : nullptr;
            const auto belowTable = [&](const QWidget *widget) {
                return widget && table &&
                    widget->mapTo(compact.get(), QPoint{}).y() >
                        table->mapTo(compact.get(), table->rect().bottomLeft()).y();
            };
            const auto path = parser.value(QStringLiteral("screenshot"));
            report("At the compact size the journal hint and status are both readable",
                readable(prompt) && readable(status) && belowTable(prompt) && aboveStatus(prompt));
            bool twitchButtonFits = false;
            for (const auto *button : compact->findChildren<QPushButton *>())
                if (button->text() == uiText("Twitch Mod View"))
                    twitchButtonFits = button->isVisible() && button->width() >= button->sizeHint().width();
            report("Twitch moderation button fits at the compact size", twitchButtonFits);
            if (!path.isEmpty())
                compact->grab().save(path + QStringLiteral(".compact.png"));

            if (table && table->rowCount() != 0)
                table->setCurrentCell(0, 0, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
            owntimeout::pump(45);
            auto *detail = compact->findChild<QPlainTextEdit *>("ModerationWorkspaceJournalDetail");
            report("Selected chat text has separate space above the journal status",
                readable(status) && detail && detail->isVisible() && belowTable(detail) && aboveStatus(detail) &&
                    detail->viewport()->height() >= detail->fontMetrics().lineSpacing() &&
                    detail->toPlainText().contains(QStringLiteral("Earlier chat message from ExampleUser")) &&
                    detail->toPlainText().contains(QStringLiteral("Earlier chat recovered from page six")) &&
                    !detail->toPlainText().contains(QStringLiteral("local copy")) &&
                    !detail->toPlainText().contains(QStringLiteral("must not appear")) &&
                    prompt && !prompt->isVisible());
            if (!path.isEmpty())
                compact->grab().save(path + QStringLiteral(".compact-selected.png"));
            if (tabs && tabs->count() > 2)
            {
                tabs->setCurrentIndex(2);
                owntimeout::pump(350);
                compact->resize(compact->minimumSize());
                owntimeout::pump(80);
                report("The compact scaled appeal review keeps the queue, history and reply controls apart",
                       reviewFits(tabs->widget(2)));
                if (!path.isEmpty())
                    compact->grab().save(path + QStringLiteral(".compact-appeals.png"));
            }
            app.settings.uiScale.setValue(previousScale);
        }
        bool linkLabeled = false;
        for (auto *button : dialog->findChildren<QPushButton *>())
            linkLabeled |= button->text() == uiText("Twitch Mod View");
        report("Twitch link is labeled as an external moderation view", linkLabeled);
        const int peakBatch = dialog->property("ModerationWorkspaceFixturePeakBatch").toInt();
        const int priorOperations = dialog->property("ModerationWorkspaceFixtureContextOperations").toInt();
        report("Journal only requests history for two punishments, including six pages for the first",
               dialog->property("ModerationWorkspaceFixturePeakRequests").toInt() == 2 &&
               peakBatch >= 1 && peakBatch <= 2 && priorOperations == 7);
        if (tabs)
            tabs->setCurrentIndex(0);
        auto *journal = tabs ? tabs->widget(0)->findChild<QTableWidget *>() : nullptr;
        auto *filters = dialog->findChild<QPushButton *>("JournalFilters");
        auto *kind = dialog->findChild<QComboBox *>("JournalKind");
        report("Journal offers collapsible action filters", filters && filters->isCheckable() && kind);
        if (filters && kind && journal && journal->rowCount() == 4)
        {
            if (!filters->isChecked())
                filters->click();
            owntimeout::pump(60);
            const auto matchesFilter = [&](int index, const QString &label) {
                kind->setCurrentIndex(index);
                owntimeout::pump(100);
                if (journal->rowCount() != 4 || kind->currentIndex() != index)
                    return false;
                for (int row = 0; row < journal->rowCount(); ++row)
                {
                    const bool matches = index == 0 || journal->item(row, 1)->text() == label;
                    if (journal->isRowHidden(row) == matches)
                        return false;
                }
                return true;
            };
            report("Ban filter shows only bans", kind->isVisible() && matchesFilter(1, uiText("Ban")));
            report("Timeout filter excludes untimeouts", matchesFilter(2, uiText("Timeout")));
            report("Resetting filters restores all rows", matchesFilter(0, {}));
            filters->click();
            owntimeout::pump(60);
            report("Filters collapse without modifying the journal", !kind->isVisible());
            QLineEdit *query = nullptr;
            for (auto *line : tabs->widget(0)->findChildren<QLineEdit *>())
                if (line->placeholderText() == uiText("Search loaded actions"))
                    query = line;
            if (query)
                query->setText(QStringLiteral("recovered from page six"));
            report("Search also matches the older line in the selected action's context",
                   query && !journal->isRowHidden(0) && journal->isRowHidden(1) &&
                   !journal->item(0, 4)->text().contains(QStringLiteral("page six")));
            if (query)
                query->clear();
        }
        QPushButton *refresh = nullptr;
        if (tabs)
            for (auto *button : tabs->widget(0)->findChildren<QPushButton *>())
                if (button->text() == uiText("Refresh"))
                    refresh = button;
        if (refresh)
            refresh->click();
        owntimeout::pump(520);
        report("Refreshing reuses verified predecessors without replaying older pages",
               refresh && journal && journal->rowCount() == 4 &&
               journal->item(0, 4)->text().contains(QStringLiteral("Earlier chat message from ExampleUser")) &&
               journal->item(1, 4)->text() == QStringLiteral("—") &&
               dialog->property("ModerationWorkspaceFixtureContextOperations").toInt() == priorOperations);
        QFile output(parser.value(QStringLiteral("report")));
        if (output.open(QIODevice::WriteOnly)) output.write(QJsonDocument(QJsonObject{{"checks", checks}, {"ok", ok}}).toJson());
        return ok ? 0 : 55;
    }
#endif
    if (parser.isSet(QStringLiteral("stats-demo")))
    {
        auto checks = ChannelStats::fixtureChecks();
        const auto name = QStringLiteral("stats_fixture");
        auto channel = std::make_shared<Channel>(name, Channel::Type::None);
        const auto start = QDateTime::currentDateTime().addSecs(-1800);
        auto make = [&](int i, int offset) {
            auto message = std::make_shared<Message>();
            message->id = QString::number(i);
            message->loginName = QStringLiteral("viewer_%1").arg(i % 12);
            message->displayName = QStringLiteral("Viewer_%1").arg(i % 12);
            message->usernameColor = QColor::fromHsv((i % 12) * 27, 120, 230);
            message->messageText = QStringLiteral("Synthetic chat");
            message->serverReceivedTime = start.addSecs(offset);
            if (i < 40)
                message->flags.set(MessageFlag::FirstMessage);
            return MessagePtr(message);
        };
        std::vector<MessagePtr> messages;
        for (int i = 0; i < 1200; ++i)
            messages.push_back(make(i, (i * 19) % 1700));
        channel->addMessagesAtStart(messages);
        ChannelStats::attach(channel);
        const int before = ChannelStats::get(name).messages;
        channel->fillInMissingMessages({make(800, 400), make(1500, 550)});
        const auto data = ChannelStats::get(name);
        checks.append(QJsonObject{{"name", "reconnect signal counts newly recovered messages exactly once"},
                                  {"ok", before == 1200 && data.messages == before + 1}});
        showStreamStatsDialog(nullptr, name);
        QCoreApplication::processEvents();
        for (auto *widget : QApplication::topLevelWidgets())
            if (widget->windowTitle().contains(name))
            {
                widget->grab().save(parser.value(QStringLiteral("screenshot")), "PNG");
#ifndef LEAFYRINO_BASELINE_USERCARD_PREVIEW
                noctistooltip::install();
                const auto rows = widget->findChildren<QWidget *>("StreamStatsRankRow");
                const bool noRedundant = !rows.isEmpty() &&
                    std::ranges::all_of(rows, [](const QWidget *row) {
                        return row->toolTip().isEmpty();
                    });
                checks.append(QJsonObject{{"name", "fully visible ranking rows have no redundant tooltip"},
                                          {"ok", noRedundant}});
                auto *chart = widget->findChild<QWidget *>("StreamStatsActivityChart");
                if (chart)
                {
                    const auto point = chart->rect().center();
                    QMouseEvent move(QEvent::MouseMove, point, chart->mapToGlobal(point),
                                     Qt::NoButton, Qt::NoButton, Qt::NoModifier);
                    QApplication::sendEvent(chart, &move);
                    QCoreApplication::processEvents();
                    if (auto *tip = preview::visibleTextTooltip())
                        tip->grab().save(parser.value(QStringLiteral("screenshot")) + ".tip.png");
                    checks.append(QJsonObject{{"name", "chart hover reveals additional details in styled popup"},
                                              {"ok", preview::visibleTextTooltip() != nullptr}});
                    const auto global = chart->mapToGlobal(point);
                    preview::requestTooltip(chart, point);
                    preview::requestTooltip(widget, widget->mapFromGlobal(global));
                    checks.append(QJsonObject{{"name", "chart hover survives delayed help events"},
                                              {"ok", preview::visibleTextTooltip() != nullptr}});
                    QPointer<QWidget> originalChart(chart);
                    auto *refreshTimer = widget->findChild<QTimer *>(QString(), Qt::FindDirectChildrenOnly);
                    channel->addMessage(make(990011, 120), MessageContext::Original);
                    const bool refreshed = refreshTimer &&
                        QMetaObject::invokeMethod(refreshTimer, "timeout", Qt::DirectConnection);
                    QCoreApplication::processEvents();
                    checks.append(QJsonObject{{"name", "live data refresh preserves the chart and stationary tooltip"},
                                              {"ok", refreshed && originalChart &&
                                                   preview::visibleTextTooltip() != nullptr}});
                    chart = widget->findChild<QWidget *>("StreamStatsActivityChart");
                    QEvent leave(QEvent::Leave);
                    QApplication::sendEvent(chart, &leave);
                    checks.append(QJsonObject{{"name", "chart hover closes on leaving"},
                                              {"ok", preview::visibleTextTooltip() == nullptr}});
                    widget->showMinimized();
                    QCoreApplication::processEvents();
                    const bool paused = refreshTimer && !refreshTimer->isActive();
                    widget->showNormal();
                    QCoreApplication::processEvents();
                    checks.append(QJsonObject{{"name", "statistics stop polling while minimized and resume on restore"},
                                              {"ok", paused && refreshTimer->isActive()}});
                    noctistooltip::hideText();
                }
                else
                    checks.append(QJsonObject{{"name", "activity chart is present"}, {"ok", false}});
#endif
            }
        QFile report(parser.value(QStringLiteral("report")));
        if (report.open(QIODevice::WriteOnly))
            report.write(QJsonDocument(checks).toJson());
        for (const auto &value : checks)
            if (!value.toObject().value("ok").toBool())
                return 44;
        return checks.isEmpty() ? 45 : 0;
    }
    if (parser.isSet(QStringLiteral("toast-demo")))
    {
        QWidget host;
        host.resize(900, 300);
        host.setStyleSheet(QStringLiteral("background:#18171c;"));
        host.show();
        const QDir avatars(getApp()->getPaths().twitchProfileAvatars);
        QDir().mkpath(avatars.absolutePath());
        for (const auto &login : {QStringLiteral("morphe_ya"), QStringLiteral("dangerlyoha")})
        {
            QPixmap avatar(48, 48);
            avatar.fill(login == QStringLiteral("morphe_ya") ? QColor("#9466bd") : QColor("#486bba"));
            QPainter profile(&avatar);
            profile.setPen(Qt::white);
            profile.drawText(avatar.rect(), Qt::AlignCenter, login.left(1).toUpper());
            profile.end();
            avatar.save(avatars.filePath(login + QStringLiteral(".png")));
        }
        auto make = [](const QString &login, const QString &text, QColor color) {
            auto message = std::make_shared<Message>();
            message->loginName = login.toLower();
            message->displayName = login;
            message->messageText = text;
            message->usernameColor = color;
            QPixmap pixmap(24, 24);
            pixmap.fill(Qt::transparent);
            {
                QPainter painter(&pixmap);
                painter.setRenderHint(QPainter::Antialiasing);
                painter.setPen(Qt::NoPen);
                painter.setBrush(QColor("#ecc861"));
                painter.drawEllipse(1, 1, 22, 22);
                painter.setBrush(QColor("#342936"));
                painter.drawEllipse(6, 7, 3, 4);
                painter.drawEllipse(15, 7, 3, 4);
                painter.drawRoundedRect(7, 15, 10, 3, 1, 1);
            }
            const auto emote = std::make_shared<Emote>(Emote{
                .name = EmoteName{QStringLiteral("PreviewSmile")},
                .images = ImageSet{Image::fromResourcePixmap(pixmap)},
            });
            message->elements.push_back(std::make_unique<TextElement>(QStringLiteral("@Mist1X_X"), MessageElementFlag::Text));
            message->elements.push_back(std::make_unique<EmoteElement>(emote, MessageElementFlag::Emote));
            message->elements.push_back(std::make_unique<TextElement>(text, MessageElementFlag::Text));
            return MessagePtr(message);
        };
        showHighlightToastOn(&host, QStringLiteral("morphe_ya"),
                             make(QStringLiteral("Some_Viewer"),
                                  QStringLiteral("@Mist1X_X glad to see you here, synthetic text"),
                                  QColor("#ff7f50")));
        showHighlightToastOn(&host, QStringLiteral("dangerlyoha"),
                             make(QStringLiteral("Another_One"),
                                  QStringLiteral("mist1x what do you think about this very long synthetic message that should be cut"),
                                  QColor("#1e90ff")));
        auto whisper = std::make_shared<Message>();
        whisper->loginName = "morphe_ya";
        whisper->displayName = "Morphe_ya";
        whisper->messageText = "Привет! Это тест личного сообщения.";
        whisper->usernameColor = QColor("#70c6af");
        whisper->elements.push_back(std::make_unique<TextElement>(
            whisper->displayName + ":", MessageElementFlag::Username));
        whisper->elements.push_back(std::make_unique<TextElement>(
            whisper->messageText, MessageElementFlag::Text));
        MessageBuilder::makeWhisperCard(*whisper, uiText("Whisper"),
                                       whisper->loginName);
        showHighlightToastOn(&host, QStringLiteral("/whispers"), whisper);
        QEventLoop animation;
        QTimer::singleShot(220, &animation, &QEventLoop::quit);
        animation.exec();
        host.grab().save(parser.value(QStringLiteral("screenshot")), "PNG");
        return 0;
    }
#ifndef LEAFYRINO_BASELINE_USERCARD_PREVIEW
    if (parser.isSet(QStringLiteral("command-completion-checks")))
    {
        const int result = commandcompletionchecks::run(
            split, parser.value(QStringLiteral("report")),
            parser.value(QStringLiteral("screenshot")),
            parser.isSet(QStringLiteral("width"))
                ? parser.value(QStringLiteral("width")).toInt()
                : 620);
        splitOwner.reset();
        return result;
    }
#endif
    if (parser.isSet(QStringLiteral("own-timeout-checks")))
    {
        const int failed = owntimeout::runOwnTimeoutChecks(
            split, parser.value(QStringLiteral("report")),
            parser.value(QStringLiteral("screenshot")));
        splitOwner.reset();
        return failed == 0 ? 0 : 31;
    }
    if (parser.isSet(QStringLiteral("prediction-demo")))
    {
        const int failed = predictiondemo::runPredictionDemo(
            split, parser.value(QStringLiteral("screenshot")));
        splitOwner.reset();
        return failed;
    }
    auto controlsOwner = std::make_unique<QWidget>();
    auto &controls = *controlsOwner;
    controls.setObjectName(QStringLiteral("UsercardPreviewControls"));
    controls.setAttribute(Qt::WA_DontShowOnScreen,
                          parser.isSet(QStringLiteral("render-hidden")));
    controls.setWindowTitle(
        QStringLiteral("Leafyrino offline synthetic preview controls"));
    controls.setStyleSheet(QStringLiteral(
        "QWidget#UsercardPreviewControls {background:#17151d;color:#ddd;}"));
    auto *layout = new QVBoxLayout(&controls);
    layout->addWidget(new QLabel(QStringLiteral(
        "Actual UserInfoPopup • synthetic only • no Twitch / PLUS")));
    auto *row = new QHBoxLayout;
    layout->addLayout(row);
    const bool autoClose = parser.isSet(QStringLiteral("auto-close"));
    auto popupOwner = std::make_unique<PreviewPopup>(autoClose, &split, true);
    QPointer<PreviewPopup> popupGuard(popupOwner.get());
    auto &popup = *popupOwner;
    popup.setAttribute(Qt::WA_DontShowOnScreen,
                       parser.isSet(QStringLiteral("render-hidden")));
    popup.setProperty("previewAutoClose", autoClose);
    QObject::connect(&popup, &QObject::destroyed, &controls, [&] {
        // The actual auto-close mode self-deletes on window deactivation.
        // Keep its visible owner alive, as the normal main window would be.
        popupOwner.release();
        for (auto *button : controls.findChildren<QPushButton *>())
        {
            button->setEnabled(false);
        }
        controls.setWindowTitle(
            QStringLiteral("Leafyrino synthetic controls — popup closed"));
    });
    // Native popup ownership must follow a visible window. The hidden Split
    // still supplies the real ChannelView context, but cannot own a visible
    // transient window reliably on Windows.
    popup.setParent(&controls, popup.windowFlags());
    // The popup normally owns itself after close. This fixture owns it on the
    // stack so that the mock application always outlives all of its widgets.
    popup.setAttribute(Qt::WA_DeleteOnClose, false);
    popup.setOverrideScale(std::clamp(
        parser.value(QStringLiteral("scale")).toFloat(), 0.75F, 2.0F));
    auto current = fixture(scenario);
    auto showCase = [&](const QString &next) {
        if (!popupGuard)
        {
            return;
        }
        current = fixture(next);
#ifndef LEAFYRINO_BASELINE_USERCARD_PREVIEW
        if (parser.isSet("badge-demo"))
            current.earnedBadges = fixtureBadgeCollection(30);
#endif
        popupGuard->setOfflinePreviewData(current);
        popupGuard->show();
    };
    for (const auto &name : {QStringLiteral("a"), QStringLiteral("b"),
                             QStringLiteral("empty"), QStringLiteral("long")})
    {
        auto *button = new QPushButton(name.toUpper(), &controls);
        button->setObjectName(QStringLiteral("preview-case-") + name);
        row->addWidget(button);
        QObject::connect(button, &QPushButton::clicked, &controls, [&, name] {
            showCase(name);
        });
    }
    const auto width =
        std::clamp(parser.value(QStringLiteral("width")).toInt(), 480, 1400);
    const auto height =
        std::clamp(parser.value(QStringLiteral("height")).toInt(), 400, 1000);
    if (screen)
    {
        const auto bounds = screen->availableGeometry();
        controls.move(bounds.topLeft() + QPoint(24, 24));
        popup.move(bounds.topLeft() + QPoint(40, 130));
    }
    controls.show();
    showCase(scenario);
#ifndef LEAFYRINO_BASELINE_USERCARD_PREVIEW
    if (parser.isSet("badge-demo"))
        QTimer::singleShot(330, &popup, [&] {
            clickBadgeChip(popup.findChild<QWidget *>("UsercardObservedBadges"),
                           popup.scale());
        });
#endif
    // A queued size restores the requested test geometry after native DPI
    // notifications and the existing popup's scale/layout initialization.
    QTimer::singleShot(180, &popup, [&] {
#ifdef LEAFYRINO_BASELINE_USERCARD_PREVIEW
        // Historical comparison fixture only. Never override the actual
        // usercard's constraints: doing so concealed a fixed-size regression.
        popup.setMinimumSize(0, 0);
        popup.setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
#endif
        popup.resize(width, height);
    });
    const auto report = parser.value(QStringLiteral("report"));
    QJsonArray checks;
    bool checksPassed = true;

#ifndef LEAFYRINO_BASELINE_USERCARD_PREVIEW
    if (parser.isSet(QStringLiteral("inventory-checks")))
    {
        QTimer::singleShot(240, &popup, [&] {
            auto *strip = popup.findChild<QWidget *>("UsercardObservedBadges");
            auto *inventory = popup.findChild<QWidget *>("UsercardInventory");
            auto *facts = popup.findChild<QWidget *>("UsercardFacts");
            auto *buttons = popup.findChild<QWidget *>("UsercardQuickActions");
            auto *scroll = popup.findChild<QScrollArea *>("SevenTVScroll");
            auto tab = [&](int i) {
                return popup.findChild<QAbstractButton *>(QString("InventoryTab%1").arg(i));
            };
            auto check = [&](const char *name, bool pass) {
                checks.append(QJsonObject{{"name", name}, {"pass", pass}});
                checksPassed &= pass;
                if (!pass)
                    qWarning() << "Inventory check failed:" << name;
            };
            const QString path = parser.value("screenshot");
            auto capture = [&](QString suffix) {
                owntimeout::pump(120);
                if (!path.isEmpty())
                    check("capture", popup.grab().save(path + suffix + ".png"));
            };
            const bool found = strip && scroll && inventory && facts && buttons &&
                               tab(0) && tab(1) && tab(2) && tab(3);
            check("real inventory controls", found);
            if (found)
            {
                QJsonArray badges, paints;
                QVariantMap icons;
                // Match v4's ordering: the still and animated WebP have
                // identical dimensions. Only the latter should be displayed.
                auto animatedAsset = [&](const QString &kind, QSize size) {
                    const QString base = "https://cdn.7tv.app/" + kind + "/demo/2x";
                    QPixmap first(size), second(size);
                    first.fill(QColor("#fb778f"));
                    second.fill(QColor("#6eeacb"));
                    const auto image = Image::fromPixmap(first);
                    // Six 20 ms clock ticks must pass the frame boundary.
                    chatterino::detail::assignFrames(image, {{first, 110}, {second, 110}});
                    icons.insert(base + ".webp", QVariant::fromValue(image));
                    icons.insert(base + "_static.webp", first);
                    QJsonArray files;
                    for (const auto &suffix : {"_static.webp", ".webp"})
                        files.append(QJsonObject{{"url", base + suffix},
                            {"width", size.width()}, {"height", size.height()}});
                    return files;
                };
                const auto movingBadge = animatedAsset("badge", QSize(36, 36));
                const auto movingPaint = animatedAsset("paint", QSize(256, 64));
                const bool resizing = parser.isSet("inventory-resize");
                const int badgeCount = resizing ? 96 : 16;
                const auto badgeIcons = fixtureBadgeCollection(badgeCount);
                for (int i = 0; i < badgeCount; ++i)
                {
                    const auto id = QString::number(i);
                    const auto image = badgeIcons[i]->images.getImage1()->pixmapOrLoad();
                    if (image)
                        icons.insert(id, *image);
                    const QJsonObject badge{{"name", "Badge " + id},
                        {"images", i == 7 ? movingBadge : QJsonArray{QJsonObject{{"url", id}}}}};
                    badges.append(QJsonObject{{"accessible", i < 12},
                        {"to", QJsonObject{{"badgeId", id}, {"badge", badge}}}});
                }
                badges.append(badges.first());
                for (int i = 0; i < 120; ++i)
                {
                    const auto id = QString::number(i);
                    const auto color = QColor::fromHsv(i * 43 % 360, 180, 255);
                    const auto start = color.name() + "ff";
                    const QJsonObject gradient{{"__typename", i % 2 ? "PaintLayerTypeRadialGradient" : "PaintLayerTypeLinearGradient"},
                        {"angle", 120}, {"stops", QJsonArray{
                            QJsonObject{{"at", 0}, {"color", QJsonObject{{"hex", start}}}},
                            QJsonObject{{"at", 1}, {"color", QJsonObject{{"hex", "#fff4a8ff"}}}}}}};
                    const auto layer = i == 11 ? QJsonObject{{"__typename", "PaintLayerTypeImage"},
                                                               {"images", movingPaint}} : gradient;
                    const QJsonObject paint{{"name", "Aurora " + id},
                        {"data", QJsonObject{{"layers", QJsonArray{QJsonObject{{"ty", layer}}}}}}};
                    paints.append(QJsonObject{{"accessible", i % 4 != 0},
                        {"to", QJsonObject{{"paintId", id}, {"paint", paint}}}});
                }
                auto response = [](QJsonValue profile) {
                    const QJsonObject users{{"userByConnection", profile}};
                    return QJsonObject{{"data", QJsonObject{{"users", users}}}};
                };
                const auto bundle = response(QJsonObject{
                    {"id", "fixture-profile"},
                    {"style", QJsonObject{{"activeBadgeId", "7"}, {"activePaintId", "11"}}},
                    {"inventory", QJsonObject{{"badges", badges}, {"paints", paints}}}});
                auto open = [&](int count, QJsonObject data) {
                    popup.setProperty("inventoryFixture", data);
                    popup.setProperty("inventoryPixmaps", icons);
                    current.earnedBadges = fixtureBadgeCollection(count);
                    popup.setOfflinePreviewData(current);
                    popup.resize(width, height);
                    owntimeout::pump(160);
                    check("collapsed", !inventory->isVisible());
                    clickBadgeChip(strip, popup.scale());
                    owntimeout::pump(count > 20 ? 2030 : 1120);
                    check("switcher without a duplicate chevron", inventory->isVisible() &&
                          tab(0)->isVisible() && !tab(3)->isVisible());
                };
                current.login = "sample_name";
                current.displayName = "Sample_Name";
                if (qEnvironmentVariableIsSet("NOCTIS_CHECK_SHORT_REVEAL"))
                {
                    auto *area = popup.findChild<QScrollArea *>("UsercardBadgeScroll");
                    if (area)
                    {
                        auto *pages = popup.findChild<QTabWidget *>("UsercardContent");
                        current.messages = std::make_shared<Channel>("archive_room", Channel::Type::None);
                        for (int i = 0; i < 5; ++i)
                        {
                            MessageBuilder line;
                            auto &msg = line.message();
                            msg.id = QStringLiteral("short-%1").arg(i);
                            msg.userID = current.userId;
                            msg.loginName = current.login;
                            msg.messageText = QStringLiteral("Sample %1").arg(i);
                            line.emplace<TextElement>(msg.messageText, MessageElementFlag::Text);
                            current.messages->addMessage(line.release(), MessageContext::Repost);
                        }
                        for (const int count : {0, 3, 12, 19, 229})
                        {
                            popup.setProperty("inventoryFixture", bundle);
                            popup.setProperty("inventoryPixmaps", icons);
                            current.earnedBadges = fixtureBadgeCollection(count);
                            popup.setOfflinePreviewData(current);
                            popup.resize(width, height);
                            owntimeout::pump(160);
                            // A pending lookup has no icons yet, but Twitch
                            // remains selected until it confirms an empty set.
                            if (count == 0)
                                static_cast<UsercardInventory *>(inventory)->setMetrics(-1, popup.scale());
                            const int base = popup.height();
                            const int collapsed = area->height();
                            int previous = collapsed, frames = 0, jumps = 0, peak = 0;
                            qint64 first = -1, last = -1;
                            QElapsedTimer clock;
                            QTimer sample;
                            sample.setTimerType(Qt::PreciseTimer);
                            QObject::connect(&sample, &QTimer::timeout, &sample, [&] {
                                const int step = area->height() - previous;
                                if (!step)
                                    return;
                                if (first < 0)
                                    first = clock.elapsed();
                                last = clock.elapsed();
                                ++frames;
                                peak = std::max(peak, step);
                                jumps += step < 0;
                                previous = area->height();
                            });
                            clock.start();
                            sample.start(6);
                            clickBadgeChip(strip, popup.scale());
                            owntimeout::pump(count > 20 ? 2110 : 1320);
                            sample.stop();
                            std::fprintf(stderr, "reveal count=%d ms=%lld frames=%d peak=%d reverse=%d\n",
                                         count, static_cast<long long>(last - first), frames, peak, jumps);
                            check("inventory keeps expanding smoothly for small and large sets",
                                  last - first >= 420 && frames >= 17 && !jumps &&
                                  strip->property("badgeRevealProgress").toDouble() == 1.);
                            if (count <= 3 || count == 229)
                            {
                                const int growth = popup.height() - base;
                                if (count <= 3)
                                    check("a single line reserves only visible tabs",
                                          growth <= area->height() - collapsed + 4);
                                if (count == 0)
                                {
                                    const int compact = area->height();
                                    static_cast<UsercardInventory *>(inventory)->setMetrics(-2, popup.scale());
                                    owntimeout::pump(120);
                                    check("a failed lookup doesn't allocate empty rows", area->height() == compact);
                                    tab(2)->click();
                                    owntimeout::pump(280);
                                    check("switching to a populated page reveals items",
                                          scroll->isVisible() && area->height() > compact);
                                    tab(0)->click();
                                    owntimeout::pump(180);
                                }
                                bool anchored = true, flashed = false;
                                int samples = 0;
                                QTimer closing;
                                QObject::connect(&closing, &QTimer::timeout, &closing, [&] {
                                    const auto fraction = strip->property("badgeRevealProgress").toDouble();
                                    if (fraction <= 0 || fraction >= 1)
                                        return;
                                    ++samples;
                                    anchored &= pages && pages->y() == 0;
                                    flashed |= area->verticalScrollBar()->isVisible();
                                });
                                closing.start(10);
                                clickBadgeChip(strip, popup.scale());
                                owntimeout::pump(count <= 3 ? 1580 : 2120);
                                closing.stop();
                                std::fprintf(stderr, "closing count=%d base=%d growth=%d samples=%d top=%d bar=%d\n",
                                             count, base, growth, samples, int(anchored), int(flashed));
                                check("short history stays at the top throughout collapse",
                                      samples > 5 && anchored);
                                check("collection finishes closing", !inventory->isVisible());
                                if (count <= 3)
                                    check("no transient scrollbar for a single line", !flashed);
                            }
                        }
                    }
                    check("inventory viewport present", area != nullptr);
                    if (!report.isEmpty())
                        checksPassed &= writeReport(report, app, current, popup, checks);
                    qapp.exit(checksPassed ? 0 : 31);
                    return;
                }
#ifdef NOCTIS_EQUIP_FIXTURE
                if (qEnvironmentVariableIsSet("NOCTIS_CHECK_EQUIP"))
                {
                    testing::NiceMock<mock::Helix> helix;
                    initializeHelix(&helix);
                    auto &accounts = app.accounts.twitch;
                    accounts.accounts.append(std::make_shared<TwitchAccount>(
                        "sample_name", "", "", "900901"));
                    accounts.load();
                    accounts.currentUsername = "sample_name";
                    current.userId = "900901";
                    const equip7tv::Change remove{"900901", "fixture-profile", "11", false, true};
                    QJsonObject me{{"id", "fixture-profile"}, {"connections", QJsonArray{
                        QJsonObject{{"platform", "TWITCH"}, {"platformId", "900901"}}}}};
                    check("linked Twitch account", remove.matches(me));
                    check("missing style is not proof of removal", !remove.confirmed(me));
                    me.insert("style", QJsonObject{{"activePaintId", QJsonValue::Null}});
                    check("explicit null confirms removal", remove.confirmed(me));
                    me.insert("id", "another");
                    check("reject other 7TV profile", !remove.matches(me) && !remove.confirmed(me));
                    me.insert("id", "fixture-profile");
                    me.insert("connections", QJsonArray{QJsonObject{
                        {"platform", "TWITCH"}, {"platformId", "900902"}}});
                    check("reject other Twitch account", !remove.matches(me));
                    auto pick = [&](QWidget *window, int x, int y, double scale) {
                        auto *canvas = window->findChild<QWidget *>("SevenTVCollection");
                        window->setProperty("inventoryMutation", QVariant());
                        if (!canvas || !canvas->isVisible())
                            return QJsonObject{};
                        const auto geometry = canvas->parentWidget()->geometry();
                        const QPoint point(qRound(x * scale), qRound(y * scale));
                        for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease})
                        {
                            QMouseEvent mouse(type, QPointF(point), QPointF(canvas->mapToGlobal(point)),
                                              Qt::LeftButton, type == QEvent::MouseButtonPress
                                                  ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
                            QApplication::sendEvent(canvas, &mouse);
                        }
                        owntimeout::pump(60);
                        check("direct click never opens a toolbar or shifts the list",
                              !window->findChild<QWidget *>("SevenTVActionBar") &&
                              canvas->parentWidget()->geometry() == geometry);
                        return window->property("inventoryMutation").toJsonObject();
                    };
                    auto submitted = [](const QJsonObject &payload, bool badge, bool clear) {
                        const auto args = payload.value("variables").toObject();
                        const auto item = args.value("item");
                        return args.value("id").toString() == u"fixture-profile" &&
                               payload.value("query").toString().contains(
                                   badge ? "activeBadge(badgeId:" : "activePaint(paintId:") &&
                               (clear ? item.isNull() : !item.toString().isEmpty());
                    };
                    open(0, bundle);
                    tab(1)->click();
                    check("click active badge to remove", submitted(pick(&popup, 22, 20, popup.scale()), true, true));
                    check("click badge to equip", submitted(pick(&popup, 70, 20, popup.scale()), true, false));
                    capture("-badge");
                    tab(2)->click();
                    // Switching inventory pages schedules a deferred resize (30 ms).
                    // Establish the click baseline separately from that transition.
                    if (auto *canvas = popup.findChild<QWidget *>("SevenTVCollection"))
                    {
                        // Allow the production 90 ms row alignment and up to
                        // 210 ms of easing. Fail if geometry keeps oscillating.
                        auto last = canvas->parentWidget()->geometry();
                        int stable = 0;
                        for (int tick = 0; tick < 25; ++tick)
                        {
                            owntimeout::pump(40);
                            const auto now = canvas->parentWidget()->geometry();
                            stable = now == last ? stable + 1 : 0;
                            last = now;
                            if (tick >= 8 && stable >= 4)
                                break;
                        }
                        check("paint page geometry settles before the first click",
                              stable >= 4);
                    }
                    check("click active paint to remove", submitted(pick(&popup, 24, 15, popup.scale()), false, true));
                    check("click paint to equip", submitted(pick(&popup, 24, 50, popup.scale()), false, false));
                    capture("-paint");
                    check("locked item cannot be applied", pick(&popup, 24, 91 * 36 + 15, popup.scale()).isEmpty());
                    current.userId = "900902";
                    open(12, bundle);
                    tab(2)->click();
                    check("other profile is read-only", pick(&popup, 24, 15, popup.scale()).isEmpty());
                    auto *picker = BadgePickerPreviewCheck::offlinePicker();
                    picker->setProperty("inventoryFixture", bundle);
                    picker->setProperty("inventoryPixmaps", icons);
                    picker->show();
                    owntimeout::pump(150);
                    QAbstractButton *toggle = nullptr;
                    for (auto *b : picker->findChildren<QAbstractButton *>())
                        if (b->text() == "7TV")
                            toggle = b;
                    check("picker has 7TV switch", toggle && toggle->isVisible());
                    if (toggle)
                    {
                        toggle->click();
                        owntimeout::pump(150);
                        auto *tabPaint = picker->findChild<QAbstractButton *>("InventoryTab2");
                        auto *grid = picker->findChild<QWidget *>("SevenTVCollection");
                        check("picker lays out a grid of badges", grid && grid->height() <= qRound(6 * 47 * picker->scale()));
                        auto applyBadge = pick(picker, 22, 20, picker->scale());
                        check("capture picker badges", picker->grab().save(path + "-picker.png"));
                        check("picker can remove badge", submitted(applyBadge, true, true));
                        if (tabPaint)
                            tabPaint->click();
                        // Let the new tab lay out its scroll bar before recording click geometry.
                        owntimeout::pump(100);
                        auto applyPaint = pick(picker, 24, 50, picker->scale());
                        check("capture picker paints", picker->grab().save(path + "-pickerpaint.png"));
                        check("picker can equip paint", submitted(applyPaint, false, false));
                        check("clicking the same paint removes it",
                              submitted(pick(picker, 24, 50, picker->scale()), false, true));
                        auto *global = picker->findChild<QPushButton *>("TwitchBadgePickerTab");
                        if (global)
                            global->click();
                        check("back to Twitch", global && global != toggle && !toggle->isChecked() &&
                            global->isChecked() && grid && !grid->isVisible());
                    }
                    picker->close();
                    if (!report.isEmpty())
                        checksPassed &= writeReport(report, app, current, popup, checks);
                    qapp.exit(checksPassed ? 0 : 31);
                    return;
                }
#endif
                open(229, bundle);
                capture("-twitch");
                check("deduplication and counts", tab(1)->accessibleName().endsWith(" " + QString::number(badgeCount)) &&
                      tab(2)->accessibleName().endsWith(" 120"));
                check("compact inventory header", tab(0)->height()
                      <= qRound(25 * popup.scale()));
                auto *outer = popup.findChild<QScrollArea *>("UsercardBadgeScroll");
                auto grow = [&](int page) {
                    if (!resizing || !outer)
                        return;
                    const auto full = popup.size();
                    // Drag in small increments across whole-row thresholds. A single
                    // final-size check misses transient outer scrollbars and row jumps.
                    auto *profile = popup.findChild<QScrollArea *>("UsercardProfileScroll");
                    owntimeout::pump(120);
                    const auto top = outer->mapTo(&popup, QPoint());
                    const auto header = tab(page)->mapTo(&popup, QPoint());
                    const int profileWidth = profile->viewport()->width();
                    int y = facts->mapTo(&popup, QPoint()).y();
                    int jump = 0, reverse = 0, moved = 0, widths = 0, clipped = 0;
                    auto measure = [&] {
                        const int next = facts->mapTo(&popup, QPoint()).y();
                        jump = std::max(jump, y - next);
                        reverse = std::max(reverse, next - y);
                        y = next;
                        moved += outer->mapTo(&popup, QPoint()) != top ||
                                 tab(page)->mapTo(&popup, QPoint()) != header;
                        widths += profile->viewport()->width() != profileWidth;
                        clipped += buttons->visibleRegion().boundingRect().height() < buttons->height();
                    };
                    for (int delta = 3; delta <= 150; delta += 3)
                    {
                        popup.resize(full.width(), full.height() - delta);
                        owntimeout::pump(11);
                        measure();
                    }
                    const auto smaller = popup.size();
                    for (int n = 0; n < 36; ++n)
                    {
                        owntimeout::pump(10);
                        measure();
                    }
                    std::fprintf(stderr, "shrink page=%d jump=%d reverse=%d moved=%d widths=%d clipped=%d\n",
                                 page, jump, reverse, moved, widths, clipped);
                    check("inventory contracts without row jumps or profile jitter",
                          jump <= qRound(10 * popup.scale()) && reverse == 0 &&
                          !moved && !widths && !clipped);
                    owntimeout::pump(340);
                    check("manual resize is not undone by deferred fitting", popup.size() == smaller);
                    auto *area = page == 0 ? outer : scroll;
                    const int start = area->viewport()->height();
                    int last = start, steps = 0, up = 0, peak = 0;
                    const auto anchor = outer->mapToGlobal(QPoint());
                    QTimer sample;
                    sample.setTimerType(Qt::PreciseTimer);
                    QObject::connect(&sample, &QTimer::timeout, &popup, [&] {
                        const int current = area->viewport()->height();
                        if (current > last)
                            ++steps;
                        if (current < last)
                            ++up;
                        peak = std::max(peak, current - last);
                        last = current;
                    });
                    sample.start(6);
                    popup.resize(full);
                    owntimeout::pump(420);
                    sample.stop();
                    std::fprintf(stderr, "growth page=%d start=%d end=%d steps=%d peak=%d reverse=%d\n",
                                 page, start, last, steps, peak, up);
                    check("inventory grows in smooth steps", last > start && steps >= 4 &&
                          peak < (last - start) / 2 && up == 0 && outer->mapToGlobal(QPoint()) == anchor);
                    check("profile actions visible after resize", buttons->visibleRegion().boundingRect().height() == buttons->height());
                    if (page == 2)
                        return;
                    const int oldWidth = area->viewport()->width();
                    const int step = page == 0 ? int(24 * popup.scale()) : qRound(47 * popup.scale());
                    popup.resize(full.width() + 210, full.height());
                    owntimeout::pump(42);
                    const auto *vp = area->viewport();
                    const auto bounds = QRect(0, vp->height() - step, vp->width(), step);
                    const auto early = area->viewport()->grab(bounds).toImage();
                    owntimeout::pump(180);
                    const auto late = area->viewport()->grab(bounds).toImage();
                    std::fprintf(stderr, "columns page=%d old=%d new=%d fade=%d\n",
                                 page, oldWidth, vp->width(), early != late);
                    check("new columns fade after widening", vp->width() >= oldWidth + step &&
                          early != late && vp->width() == bounds.width() && vp->height() == bounds.bottom() + 1);
                    if (!path.isEmpty())
                    {
                        const auto base = path + "-widen-" + QString::number(page);
                        early.save(base + "-early.png");
                        late.save(base + "-late.png");
                    }
                    popup.resize(full);
                    owntimeout::pump(350);
                };
                grow(0);
                tab(1)->click();
                capture("-badges");
                grow(1);
                auto checkMotion = [&](const char *name, int w, int h) {
                    auto *canvas = scroll->widget();
                    struct Observer final : QObject {
                        bool repainted = false;
                        bool eventFilter(QObject *, QEvent *event) override
                        {
                            repainted |= event->type() == QEvent::Paint;
                            return false;
                        }
                    } probe;
                    const auto area = QRect(0, 0, qRound(w * popup.scale()), qRound(h * popup.scale()));
                    const auto before = canvas->grab(area).toImage();
                    canvas->installEventFilter(&probe);
                    auto *timer = app.getEmotes()->getGIFTimer();
                    for (int i = 0; i < 6; ++i)
                        timer->advance();
                    app.getWindows()->repaintGifEmotes();
                    owntimeout::pump(60);
                    canvas->removeEventFilter(&probe);
                    const auto after = canvas->grab(area).toImage();
                    check(name, probe.repainted && before != after);
                    if (!path.isEmpty())
                    {
                        before.save(path + "." + name + "-a.png");
                        after.save(path + "." + name + "-b.png");
                    }
                };
                check("badge grid", scroll->isVisible() && scroll->viewport()->height() > 0);
                checkMotion("moving-badge", 44, 44);
                check("badge grid has integral rows", scroll->viewport()->height() % qRound(47 * popup.scale()) == 0);
                auto *list = scroll->widget();
                const QPoint hoverPoint(15, 15);
                QMouseEvent hover(QEvent::MouseMove, QPointF(hoverPoint),
                                  QPointF(list->mapToGlobal(hoverPoint)), Qt::NoButton,
                                  Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(list, &hover);
                owntimeout::pump(60);
                QPointer<QWidget> enlarged;
                for (auto *widget : QApplication::allWidgets())
                    if (widget->objectName() == "SevenTVBadgePreview")
                        enlarged = widget;
                check("7TV badge hover", enlarged && enlarged->isVisible());
                QEvent leave(QEvent::Leave);
                QApplication::sendEvent(list, &leave);
                check("7TV badge preview closes", enlarged && !enlarged->isVisible());
                tab(2)->click();
                capture("-paints");
                grow(2);
                checkMotion("moving-name", 115, 36);
                auto *bar = scroll->verticalScrollBar();
                const auto bottom = bar->maximum();
                const auto before = facts->mapTo(&popup, QPoint());
                const int line = qRound(36 * popup.scale());
                bar->setValue(line + 11);
                owntimeout::pump(50);
                check("paint scroll uses full rows", bar->value() % line == 0 &&
                      scroll->viewport()->height() % line == 0);
                const auto *profile = popup.findChild<QScrollArea *>("UsercardProfileScroll");
                const int spare = profile->viewport()->height() -
                    buttons->mapTo(profile->viewport(), QPoint()).y() - buttons->height();
                check("paint list uses available space", spare < line + qRound(22 * popup.scale()));
                bar->setValue(bottom);
                owntimeout::pump(100);
                check("all rows reachable while facts stay put", bottom > 0 &&
                      facts->mapTo(&popup, QPoint()) == before &&
                      !buttons->visibleRegion().isEmpty() && !facts->visibleRegion().isEmpty() &&
                      scroll->widget()->mapTo(scroll->viewport(), QPoint(1, scroll->widget()->height() - 3)).y()
                          < scroll->viewport()->height());
                tab(1)->click();
                owntimeout::pump(80);
                tab(2)->click();
                owntimeout::pump(80);
                check("independent positions", bar->value() == bottom);
                if (resizing)
                {
                    const QSize restored = popup.size();
                    const auto *vp = profile->viewport();
                    const auto room = [&] {
                        return vp->height() - buttons->mapTo(vp, QPoint()).y() - buttons->height();
                    };
                    const auto inspect = [&](const char *where) {
                        std::fprintf(stderr,
                            "%s popup=%dx%d profile=%dx%d outer=%dx%d content=%dx%d offset=%d/%d slack=%d\n",
                            where, popup.width(), popup.height(), vp->width(), vp->height(),
                            outer->width(), outer->height(), strip->width(), strip->height(),
                            outer->verticalScrollBar()->value(), outer->verticalScrollBar()->maximum(), room());
                    };
                    const int stride = outer->minimumSizeHint().height();
                    auto verifyGrid = [&](const char *where) {
                        inspect(where);
                        const int extra = strip->height() - outer->viewport()->height();
                        check("Twitch fills available rows after resize and page switch",
                              extra <= 0 || room() < stride + qRound(22 * popup.scale()));
                        check("Twitch scroll extent matches content after switch",
                              outer->verticalScrollBar()->maximum() == std::max(0, extra));
                    };
                    tab(0)->click();
                    owntimeout::pump(290);
                    verifyGrid("before");
                    const int original = outer->height();
                    for (int page : {2, 1})
                    {
                        tab(page)->click();
                        owntimeout::pump(130);
                        popup.resize(restored.width() + 180, restored.height() - 166);
                        owntimeout::pump(340);
                        inspect("narrow");
                        popup.resize(restored);
                        if (page == 1)
                            owntimeout::pump(330);
                        tab(0)->click();
                        // The Twitch page must not reuse the previous tab's
                        // cached height, even before the next deferred layout.
                        inspect("switch");
                        check("Twitch uses the restored height immediately", outer->height() == original);
                        owntimeout::pump(340);
                        verifyGrid("restored");
                        check("Twitch recovers the original height", outer->height() == original);
                    }
                    tab(2)->click();
                    owntimeout::pump(180);
                    // A slow continuous drag should move the profile with the
                    // pointer, not stall then catch up once per whole row.
                    int last = facts->mapTo(&popup, QPoint()).y();
                    int step = 0, stall = 0, idle = 0, moving = 0, lag = 0;
                    for (int k = 1; k <= 120; ++k)
                    {
                        popup.resize(restored.width(), restored.height() - k);
                        owntimeout::pump(12);
                        const int next = facts->mapTo(&popup, QPoint()).y();
                        step = std::max(step, last - next);
                        if (last == next && moving)
                            stall = std::max(stall, ++idle);
                        if (last != next)
                        {
                            moving++;
                            idle = 0;
                        }
                        lag = std::max(lag, room());
                        last = next;
                    }
                    std::fprintf(stderr, "slow drag step=%d stall=%d moving=%d slack=%d\n", step, stall, moving, lag);
                    check("continuous drag tracks the edge without row pauses",
                          step <= 2 && stall <= 2 && moving >= 120 - line - qRound(8 * popup.scale()));
                    popup.resize(restored);
                    owntimeout::pump(380);
                    // Start closing while the viewport is still catching up
                    // with a drag. It must not jump to the full extent first.
                    const auto full = popup.size();
                    popup.resize(full.width(), full.height() - 150);
                    owntimeout::pump(280);
                    bar->setValue(bar->maximum());
                    const int small = scroll->viewport()->height();
                    for (int n = 4; n >= 0; --n)
                    {
                        popup.resize(full.width(), full.height() - 30 * n);
                        owntimeout::pump(38);
                    }
                    check("paint list is growing during drag", scroll->viewport()->height() > small &&
                          scroll->viewport()->height() < before.y() - scroll->viewport()->mapTo(&popup, QPoint()).y());
                }
                const auto geometry = popup.geometry();
                const auto rowAnchor = outer->mapToGlobal(QPoint());
                const auto headerAnchor = tab(2)->mapToGlobal(QPoint());
                int lastY = facts->mapToGlobal(QPoint()).y();
                int backwards = 0, largest = 0, displaced = 0, headerMoves = 0;
                int widthChanges = 0, pendingMoves = 0, endDrift = 0;
                const auto initialWidth = profile->viewport()->width();
                const auto initialHeight = outer->height();
                const int initialY = lastY;
                int closeFrames = 0, jumpChange = 0, previousStep = 0;
                QTimer closing;
                closing.setTimerType(Qt::PreciseTimer);
                QObject::connect(&closing, &QTimer::timeout, &popup, [&] {
                    const auto y = facts->mapToGlobal(QPoint()).y();
                    widthChanges += profile->viewport()->width() != initialWidth;
                    pendingMoves = std::max(pendingMoves, std::abs(y - initialY - (outer->height() - initialHeight)));
                    if (y != lastY)
                    {
                        ++closeFrames;
                        jumpChange = std::max(jumpChange, std::abs((lastY - y) - previousStep));
                        previousStep = lastY - y;
                    }
                    if (strip->property("badgeRevealProgress").toDouble() == 0)
                        endDrift = std::max(endDrift, std::abs(y - lastY));
                    if (y > lastY)
                        ++backwards;
                    largest = std::max(largest, std::abs(y - lastY));
                    lastY = y;
                    if (outer->mapToGlobal(QPoint()) != rowAnchor)
                        ++displaced;
                    if (inventory->isVisible() && tab(2)->mapToGlobal(QPoint()) != headerAnchor)
                        ++headerMoves;
                });
                closing.start(6);
                clickBadgeChip(strip, popup.scale());
                owntimeout::pump(2060);
                closing.stop();
                std::fprintf(stderr, "closing frames=%d widths=%d layoutSkew=%d tail=%d change=%d\n",
                             closeFrames, widthChanges, pendingMoves, endDrift, jumpChange);
                std::fprintf(stderr, "collapse reverse=%d peak=%d displaced=%d headerMoves=%d changed=%d\n",
                             backwards, largest, displaced, headerMoves, popup.geometry() != geometry);
                if (resizing)
                    check("inventory and facts close together without a final snap",
                          closeFrames >= 60 && !widthChanges && !pendingMoves && !endDrift);
                if (resizing)
                    check("manual card and pinned row remain stable throughout collapse",
                          popup.geometry() == geometry && !backwards && !displaced && !headerMoves &&
                          largest <= qRound(48 * popup.scale()));
                check("collapse from last paint", !inventory->isVisible() && strip->isVisible());
                current.userId = "910000005";
                open(0, response(QJsonValue::Null));
                tab(2)->click();
                capture("-no-profile");
                check("new identity clears previous items", !tab(2)->accessibleName().endsWith(" 120") &&
                      bar->maximum() == 0 && scroll->isVisible());
                current.userId = "910000008";
                open(1, response(QJsonObject{{"inventory", QJsonObject{
                    {"badges", QJsonArray{}}, {"paints", QJsonArray{}}}}}));
                tab(1)->click();
                check("empty differs from missing", tab(1)->accessibleName().endsWith(" 0") &&
                      tab(2)->accessibleName().endsWith(" 0"));
                current.userId = "910000006";
                open(2, {});
                tab(1)->click();
                capture("-retry");
                popup.setProperty("inventoryFixture", bundle);
                auto *canvas = scroll->widget();
                const auto pt = canvas->rect().center();
                QMouseEvent release(QEvent::MouseButtonRelease, QPointF(pt), QPointF(canvas->mapToGlobal(pt)),
                                    Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(canvas, &release);
                owntimeout::pump(100);
                check("recover after GraphQL failure", tab(1)->accessibleName().endsWith(" " + QString::number(badgeCount)));
                QFile sample(parser.value("inventory-checks"));
                if (sample.open(QIODevice::ReadOnly))
                {
                    const auto json = QJsonDocument::fromJson(sample.readAll()).object();
                    current.userId = "910000007";
                    open(resizing ? 50 : 8, json);
                    tab(2)->click();
                    capture("-sample");
                    check("v4 sample", tab(2)->accessibleName().endsWith(" 29"));
                    if (resizing)
                    {
                        // Match the narrow profile with 10 pinned badges,
                        // three full rows of 12 and a final row of four.
                        tab(0)->click();
                        owntimeout::pump(340);
                        auto *columns = popup.findChild<QSplitter *>("UsercardColumns");
                        if (columns && columns->orientation() == Qt::Horizontal)
                        {
                            const int row = outer->minimumSizeHint().height();
                            const int side = profile->width() - outer->contentsRect().width() +
                                             outer->verticalScrollBar()->sizeHint().width();
                            const int left = side + 12 * row + 2;
                            const int total = columns->width() - columns->handleWidth();
                            columns->setSizes({left, std::max(1, total - left)});
                            Q_EMIT columns->splitterMoved(left, 1);
                            owntimeout::pump(340);
                        }
                        // Leave four pixels below the last action button.
                        const auto *vp = profile->viewport();
                        auto visibleGap = [&] {
                            return vp->height() - buttons->mapTo(vp, QPoint()).y() -
                                   buttons->height() + buttons->layout()->contentsMargins().bottom();
                        };
                        const auto inspectCompact = [&](const char *where) {
                            std::fprintf(stderr,
                                "%s height=%d profile=%dx%d first=%d outer=%dx%d content=%dx%d gap=%d remaining=%d\n",
                                where, popup.height(), vp->width(), vp->height(),
                                strip->property("firstRowBadgeCount").toInt(), outer->width(), outer->height(),
                                strip->width(), strip->height(), visibleGap(), outer->verticalScrollBar()->maximum());
                        };
                        const auto gridClear = [&] {
                            return outer->mapTo(vp, QPoint()).y() + outer->height() <=
                                   facts->mapTo(vp, QPoint()).y();
                        };
                        inspectCompact("tall");
                        capture("-tall");
                        check("50 badges use all rows after moving the splitter",
                              strip->property("firstRowBadgeCount").toInt() == 10 &&
                              outer->verticalScrollBar()->maximum() == 0 &&
                              outer->viewport()->height() == strip->height() && gridClear());
                        const int compact = popup.height() - visibleGap() + 4;
                        const int targetWidth = popup.width();
                        tab(2)->click();
                        popup.resize(targetWidth, compact - outer->minimumSizeHint().height() * 2);
                        owntimeout::pump(350);
                        inspectCompact("reduced");
                        popup.resize(targetWidth, compact);
                        owntimeout::pump(360);
                        inspectCompact("larger");
                        tab(0)->click();
                        owntimeout::pump(360);
                        capture("-fifty");
                        std::fprintf(stderr, "fifty height=%d row=%d first=%d gap=%d remaining=%d\n",
                                     popup.height(), outer->minimumSizeHint().height(),
                                     strip->property("firstRowBadgeCount").toInt(), visibleGap(),
                                     outer->verticalScrollBar()->maximum());
                        check("compact Twitch layout has a partially filled fourth row",
                              strip->property("firstRowBadgeCount").toInt() == 10 &&
                              outer->contentsRect().width() - outer->verticalScrollBar()->sizeHint().width() >=
                                  12 * outer->minimumSizeHint().height());
                        check("50 badges use the final row above visible actions",
                              outer->verticalScrollBar()->maximum() == 0 &&
                              outer->viewport()->height() == strip->height() &&
                              profile->verticalScrollBar()->maximum() == 0 &&
                              gridClear() && visibleGap() >= 0);
                    }
                }
            }
            if (!report.isEmpty())
                checksPassed &= writeReport(report, app, current, popup, checks);
            qapp.exit(checksPassed ? 0 : 31);
        });
    }

    if (parser.isSet(QStringLiteral("large-badge-checks")))
    {
        QTimer::singleShot(240, &popup, [&] {
            auto *strip = popup.findChild<QWidget *>("UsercardObservedBadges");
            auto *profile = popup.findChild<QScrollArea *>("UsercardProfileScroll");
            auto *badgeScroll = popup.findChild<QScrollArea *>("UsercardBadgeScroll");
            auto *facts = popup.findChild<QWidget *>("UsercardFacts");
            auto *actions = popup.findChild<QWidget *>("UsercardQuickActions");
            const auto check = [&](QString name, bool pass) {
                checks.append(QJsonObject{{"name", std::move(name)}, {"pass", pass}});
                checksPassed &= pass;
            };
            const bool found = strip && profile && badgeScroll && facts && actions;
            check("production badge scroll area is separate from the profile facts and actions",
                  found && badgeScroll->widget() == strip &&
                      !badgeScroll->isAncestorOf(facts) && !badgeScroll->isAncestorOf(actions));
            if (found)
            {
                const auto screenshot = parser.value(QStringLiteral("screenshot"));
                const auto available = popup.screen()->availableGeometry();
                for (const int count : {229, 325, 1000})
                {
                    current.earnedBadges = fixtureBadgeCollection(count);
                    popup.setOfflinePreviewData(current);
                    popup.resize(width, height);
                    owntimeout::pump(200);
                    const int collapsed = strip->height();
                    const auto label = QString::number(count);
                    check(label + " badges retained while collapsed",
                          strip->property("badgeCount").toInt() == count &&
                              !strip->property("expanded").toBool());
                    const auto origin = popup.geometry();
                    auto *tabs = popup.findChild<QWidget *>("UsercardInventory");
                    QTimer sample;
                    sample.setTimerType(Qt::PreciseTimer);
                    bool opening = true;
                    int reversals = 0, jumps = 0;
                    int lastY = facts->mapTo(profile->viewport(), QPoint()).y();
                    int lastHeight = popup.height();
                    int lastList = badgeScroll->height();
                    int largestStep = 0;
                    QObject::connect(&sample, &QTimer::timeout, &popup, [&] {
                        const int y = facts->mapTo(profile->viewport(), QPoint()).y();
                        const int sign = opening ? 1 : -1;
                        if ((y - lastY) * sign < -1 || (badgeScroll->height() - lastList) * sign < -1 ||
                            (popup.height() - lastHeight) * sign < -1)
                            ++reversals;
                        largestStep = std::max(largestStep, std::abs(y - lastY));
                        if (std::abs(y - lastY) > collapsed * 2)
                            ++jumps;
                        lastY = y;
                        lastHeight = popup.height();
                        lastList = badgeScroll->height();
                    });
                    sample.start(7);
                    clickBadgeChip(strip, popup.scale());
                    if (count == 325)
                    {
                        // Reproduce a delayed GUI tick mid-reveal. The next
                        // frame must not skip several rows to catch up.
                        QTimer::singleShot(315, &popup, [] {
                            QThread::msleep(175);
                        });
                    }
                    owntimeout::pump(2260);
                    sample.stop();
                    const bool expanded = strip->property("expanded").toBool() &&
                        strip->property("badgeRevealProgress").toDouble() == 1 &&
                        strip->height() > collapsed;
                    const bool fitsScreen = available.contains(popup.frameGeometry());
                    if (!expanded || !fitsScreen)
                        qWarning() << "Badge expansion" << count << expanded
                                   << popup.frameGeometry() << available;
                    check(label + " badges expanded within the screen", expanded && fitsScreen);
                    const auto factsAt = facts->mapTo(profile->viewport(), QPoint{});
                    const auto actionsAt = actions->mapTo(profile->viewport(), QPoint{});
                    auto *bar = badgeScroll->verticalScrollBar();
                    const int spare = profile->viewport()->height() - actionsAt.y() - actions->height();
                    const auto gap = tabs ? tabs->height() : 0;
                    qWarning() << "fit" << count << origin << popup.geometry() << "viewport" << badgeScroll->viewport()->size()
                               << "row" << collapsed << "header" << gap << "spare" << spare;
                    check(label + " inventory uses available whole rows",
                          spare < collapsed + qRound(22 * popup.scale()) &&
                          (badgeScroll->viewport()->height() - gap) % collapsed == 0);
                    if (count == 229 && !screenshot.isEmpty())
                        popup.grab().save(screenshot + ".open.png");
                    bar->setValue(collapsed / 2 + 1);
                    owntimeout::pump(85);
                    check(label + " header stays fixed and both edges align on intermediate scroll",
                          tabs && tabs->y() == collapsed && bar->value() % collapsed == 0 &&
                          !popup.findChild<QWidget *>("InventoryTab3")->isVisible());
                    if (count == 229 && !screenshot.isEmpty())
                        popup.grab().save(screenshot + ".partial.png");
                    bar->setValue(bar->maximum());
                    owntimeout::pump(120);
                    const QPoint lastRow = strip->mapTo(badgeScroll->viewport(),
                        QPoint(3, strip->height() - collapsed / 2));
                    check(label + " badges can scroll to the final row",
                          bar->maximum() > 0 &&
                              badgeScroll->viewport()->rect().contains(lastRow));
                    const auto viewport = profile->viewport()->rect();
                    const bool fixed = facts->isVisible() && actions->isVisible() &&
                        factsAt == facts->mapTo(profile->viewport(), QPoint{}) &&
                        actionsAt == actions->mapTo(profile->viewport(), QPoint{}) &&
                        viewport.contains(QRect(factsAt, facts->size())) &&
                        viewport.contains(QRect(actionsAt, actions->size()));
                    if (!fixed)
                        qWarning() << "Fixed profile blocks" << count << viewport
                                   << QRect(factsAt, facts->size()) << QRect(actionsAt, actions->size())
                                   << profile->verticalScrollBar()->maximum();
                    check(label + " badges scroll without moving or clipping facts and actions", fixed);
                    if (!screenshot.isEmpty() && count == 325)
                    {
                        check("scrolled collection screenshot saved",
                              popup.grab().save(screenshot));
                    }
                    check(label + " fixed tab position even at the last badge", tabs && tabs->y() == collapsed);
                    if (count == 229)
                        bar->setValue(0);
                    owntimeout::pump(80);
                    opening = false;
                    sample.start(7);
                    // The pinned count stays at the top of the viewport
                    // even when the underlying strip is scrolled.
                    const auto pt = strip->mapFrom(badgeScroll->viewport(), QPoint(
                        strip->property("firstRowBadgeCount").toInt() * collapsed + 5, collapsed / 2));
                    const auto global = strip->mapToGlobal(pt);
                    QMouseEvent down(QEvent::MouseButtonPress, pt, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                    QMouseEvent up(QEvent::MouseButtonRelease, pt, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
                    QApplication::sendEvent(strip, &down);
                    QApplication::sendEvent(strip, &up);
                    owntimeout::pump(2050);
                    sample.stop();
                    check(label + " smooth monotone motion", reversals == 0 && jumps == 0);
                    check(label + " restores original height", popup.height() == origin.height());
                    check(label + " badges collapse back to a single row",
                          !strip->property("expanded").toBool() &&
                              strip->height() == collapsed);
                }
            }
            if (!report.isEmpty())
                checksPassed &= writeReport(report, app, current, popup, checks);
            qapp.exit(checksPassed ? 0 : 30);
        });
    }
#endif
    const bool checkCountdown = parser.isSet(QStringLiteral("usercard-timeout-countdown-check"));
    const bool checkQuickActions = parser.isSet(QStringLiteral("usercard-quick-actions-fit-check"));
#ifndef LEAFYRINO_BASELINE_USERCARD_PREVIEW
    if (checkCountdown || checkQuickActions)
    {
        QTimer::singleShot(240, &popup, [&] {
            const auto screenshot = parser.value(QStringLiteral("screenshot"));
            checks = checkCountdown ? usercardmoderation::checkCountdown(popup, screenshot)
                                    : usercardmoderation::checkQuickActionsFit(popup, screenshot);
            checksPassed = std::ranges::all_of(checks, [](const auto &row) {
                return row.toObject().value("ok").toBool();
            });
            if (!report.isEmpty())
            {
                checksPassed &= writeReport(report, app, current, popup, checks);
            }
            qapp.exit(checksPassed ? 0 : 30);
        });
    }
#endif
    if (parser.isSet(QStringLiteral("scripted-checks")) && !historyChecks)
    {
        QTimer::singleShot(400, &popup, [&] {
            auto check = [&](const QString &name, bool ok) {
                checksPassed &= ok;
                checks.append(QJsonObject{{QStringLiteral("name"), name},
                                          {QStringLiteral("ok"), ok}});
            };
            for (const auto &name :
                 {QStringLiteral("a"), QStringLiteral("b"), QStringLiteral("a"),
                  QStringLiteral("empty"), QStringLiteral("long")})
            {
                showCase(name);
                bool identityVisible = false;
                for (auto *widget : popup.findChildren<QWidget *>())
                {
                    if (auto *label = dynamic_cast<Label *>(widget))
                    {
                        identityVisible |=
                            label->getText() ==
                            QStringLiteral("ID: ") + current.userId;
                    }
                }
                check(name + QStringLiteral(": actual UID label"),
                      identityVisible);
                auto *view = popup.findChild<ChannelView *>();
                check(name + QStringLiteral(": actual ChannelView data"),
                      view && view->underlyingChannel() == current.messages &&
                          view->channel()->getMessageSnapshot().size() ==
                              size_t(name == QStringLiteral("long")    ? 5000
                                     : name == QStringLiteral("empty") ? 0
                                                                       : 18));
            }
#ifndef LEAFYRINO_BASELINE_USERCARD_PREVIEW
            // A filtered timeline includes a heading for each local date.
            const auto omitDateDividers = [](std::vector<MessagePtr> rows) {
                std::erase_if(rows, [](const auto &message) {
                    return message->id.isEmpty() && message->flags.has(MessageFlag::Centered) &&
                           message->flags.has(MessageFlag::System) && message->flags.has(MessageFlag::DoNotLog) &&
                           message->flags.has(MessageFlag::DoNotTriggerNotification);
                });
                return rows;
            };
            {
                auto mixed = fixture(QStringLiteral("a"));
                auto appendIdentityRow = [&](const QString &uid,
                                             const QString &login) {
                    MessageBuilder builder;
                    auto &message = builder.message();
                    message.id =
                        QStringLiteral("synthetic-mixed-") + uid + login;
                    message.userID = uid;
                    message.loginName = login;
                    message.displayName = login;
                    message.channelName = QStringLiteral("fixture_room");
                    message.messageText =
                        QStringLiteral("Identity filtering fixture");
                    message.serverReceivedTime =
                        QDateTime::currentDateTimeUtc();
                    builder.emplace<TextElement>(login + QStringLiteral(": "),
                                                 MessageElementFlag::Username);
                    builder.emplace<TextElement>(message.messageText,
                                                 MessageElementFlag::Text);
                    mixed.messages->addMessage(builder.release(),
                                               MessageContext::Repost);
                };
                appendIdentityRow(QStringLiteral("910000002"), mixed.login);
                appendIdentityRow(mixed.userId,
                                  QStringLiteral("fixture_old_login"));
                appendIdentityRow({}, mixed.login);
                mixed.sourceMessages = mixed.messages;
                popup.setOfflinePreviewData(mixed);
                auto *view = popup.findChild<ChannelView *>();
                const auto visible = view
                                         ? omitDateDividers(view->channel()->getMessageSnapshot())
                                         : std::vector<MessagePtr>{};
                check(QStringLiteral("normal UID filter excludes same-login "
                                     "other UID and includes old login"),
                      visible.size() == 19 &&
                          std::all_of(visible.begin(), visible.end(),
                                      [&](const auto &message) {
                                          return message->userID ==
                                                 mixed.userId;
                                      }) &&
                          std::any_of(visible.begin(), visible.end(),
                                      [](const auto &message) {
                                          return message->loginName ==
                                                 QStringLiteral(
                                                     "fixture_old_login");
                                      }));
                check("obsolete activity block is absent", !popup.findChild<QWidget *>("UsercardActivity"));
            }

            {
                // Punishments about the person: shown even with no messages,
                // tied by Twitch ID, never from another channel. The notices
                // go through the real IRC parser (CLEARCHAT / CLEARMSG).
                auto feed = [](const ChannelPtr &sink, const QString &raw) {
                    std::unique_ptr<Communi::IrcMessage> message(
                        Communi::IrcMessage::fromData(raw.toUtf8(), nullptr));
                    IrcMessageHandler::parseMessageInto(message.get(), *sink,
                                                        nullptr);
                };
                auto clearchat = [&](const ChannelPtr &sink,
                                     const QString &login, const QString &uid,
                                     const QString &duration) {
                    QStringList tags{
                        QStringLiteral("room-id=900000001"),
                        QStringLiteral("tmi-sent-ts=%1")
                            .arg(QDateTime::currentMSecsSinceEpoch())};
                    if (!uid.isEmpty())
                    {
                        tags << QStringLiteral("target-user-id=") + uid;
                    }
                    if (!duration.isEmpty())
                    {
                        tags << QStringLiteral("ban-duration=") + duration;
                    }
                    feed(sink, u'@' + tags.join(u';') +
                                   QStringLiteral(" :tmi.twitch.tv CLEARCHAT "
                                                  "#fixture_room :") +
                                   login);
                };
                auto notices = [](const std::vector<MessagePtr> &rows) {
                    return std::count_if(rows.begin(), rows.end(),
                                         [](const auto &m) {
                                             return !m->timeoutUser.isEmpty();
                                         });
                };
                auto shown = [&](const PreviewData &data) {
                    popup.setOfflinePreviewData(data);
                    auto *view = popup.findChild<ChannelView *>();
                    return view ? omitDateDividers(view->channel()->getMessageSnapshot())
                                : std::vector<MessagePtr>{};
                };
                auto person = [&](const QString &login, const QString &uid) {
                    auto data = fixture(QStringLiteral("empty"));
                    data.login = login;
                    data.displayName = login;
                    data.userId = uid;
                    data.messages = std::make_shared<Channel>(
                        QStringLiteral("fixture_room"), Channel::Type::None);
                    data.sourceMessages = data.messages;
                    return data;
                };

                // 1. messages, then a ban and one deleted message
                auto writer = fixture(QStringLiteral("a"));
                const auto own =
                    writer.messages->getMessageSnapshot().back()->id;
                feed(writer.messages,
                     QStringLiteral("@login=fixture_viewer;target-msg-id=") +
                         own +
                         QStringLiteral(" :tmi.twitch.tv CLEARMSG "
                                        "#fixture_room :deleted text"));
                clearchat(writer.messages, writer.login, writer.userId, {});
                clearchat(writer.messages, QStringLiteral("someone_else"),
                          QStringLiteral("920000001"), {});
                feed(writer.messages,
                     QStringLiteral("@room-id=900000001 :tmi.twitch.tv "
                                    "CLEARCHAT #fixture_room"));
                writer.sourceMessages = writer.messages;
                auto rows = shown(writer);
                check(QStringLiteral("messages plus own ban and deletion, "
                                     "not other people's or chat clear"),
                      notices(rows) == 2 &&
                          std::any_of(rows.begin(), rows.end(),
                                      [](const auto &m) {
                                          return m->channelNotice == Message::ChannelNotice::ModerationBan;
                                      }) &&
                          rows.size() == size_t(18 + 2));

                // 2. no messages, banned
                auto silent = person(QStringLiteral("silent_user"),
                                     QStringLiteral("910000006"));
                clearchat(silent.messages, silent.login, silent.userId, {});
                rows = shown(silent);
                check(QStringLiteral("ban shown without any messages"),
                      rows.size() == 1 && notices(rows) == 1 &&
                          rows.front()->timeoutUser == silent.login &&
                          rows.front()->channelNotice == Message::ChannelNotice::ModerationBan);

                // 6. reopening does not duplicate
                rows = shown(silent);
                check(QStringLiteral("reopening shows the ban once"),
                      rows.size() == 1);

                // 3. no messages, timed out
                auto muted = person(QStringLiteral("muted_user"),
                                    QStringLiteral("910000007"));
                clearchat(muted.messages, muted.login, muted.userId,
                          QStringLiteral("600"));
                rows = shown(muted);
                check(QStringLiteral("timeout shown without any messages"),
                      rows.size() == 1 &&
                          rows.front()->timeoutUser == muted.login &&
                          rows.front()->channelNotice == Message::ChannelNotice::ModerationTimeout);

                // 4. nothing at all
                auto nobody = person(QStringLiteral("nobody_user"),
                                     QStringLiteral("910000008"));
                clearchat(nobody.messages, QStringLiteral("someone_else"),
                          QStringLiteral("920000001"), {});
                rows = shown(nobody);
                check(QStringLiteral("no messages and no punishment stays "
                                     "empty"),
                      rows.empty());

                // 5. other channel (shared chat) and a reused login
                auto shared = person(QStringLiteral("silent_user"),
                                     QStringLiteral("910000006"));
                {
                    MessageBuilder builder;
                    builder->flags.set(MessageFlag::System,
                                       MessageFlag::Timeout,
                                       MessageFlag::ModerationAction,
                                       MessageFlag::SharedMessage);
                    builder->channelName = QStringLiteral("other_room");
                    builder->timeoutUser = QStringLiteral("silent_user");
                    builder->timeoutUserID = QStringLiteral("910000006");
                    builder->messageText = QStringLiteral(
                        "silent_user has been banned in other_room.");
                    builder.emplace<TextElement>(builder->messageText,
                                                 MessageElementFlag::Text);
                    shared.messages->addMessage(builder.release(),
                                                MessageContext::Original);
                }
                rows = shown(shared);
                check(QStringLiteral("ban in another shared-chat channel is "
                                     "not shown"),
                      rows.empty());
                auto reused = person(QStringLiteral("silent_user"),
                                     QStringLiteral("910000006"));
                clearchat(reused.messages, QStringLiteral("silent_user"),
                          QStringLiteral("930000001"), {});
                rows = shown(reused);
                check(QStringLiteral("ban of another Twitch ID with the same "
                                     "login is not shown"),
                      rows.empty());

                // 7. switching people drops the previous card's notices
                rows = shown(silent);
                const auto silentRows = rows.size();
                rows = shown(muted);
                check(QStringLiteral("switching user shows only that user's "
                                     "punishment"),
                      silentRows == 1 && rows.size() == 1 &&
                          rows.front()->timeoutUser ==
                              QStringLiteral("muted_user"));

                // 8. "chat cleared by <moderator>" is not about the moderator
                auto moderator = person(QStringLiteral("mod_user"),
                                        QStringLiteral("910000009"));
                {
                    MessageBuilder builder;
                    builder->flags.set(MessageFlag::System,
                                       MessageFlag::ClearChat,
                                       MessageFlag::ModerationAction);
                    builder->timeoutUser = QStringLiteral("mod_user");
                    builder->messageText =
                        QStringLiteral("mod_user cleared the chat.");
                    builder.emplace<TextElement>(builder->messageText,
                                                 MessageElementFlag::Text);
                    moderator.messages->addMessage(builder.release(),
                                                   MessageContext::Original);
                }
                rows = shown(moderator);
                check(QStringLiteral("chat clear by a moderator is not shown "
                                     "as their punishment"),
                      rows.empty());
            }
#endif
            showCase(scenario);
#ifndef LEAFYRINO_BASELINE_USERCARD_PREVIEW
            {
                bool storedOutsideProfile = false;
                for (auto *widget : popup.findChildren<QWidget *>())
                {
                    if (auto *label = dynamic_cast<Label *>(widget))
                    {
                        storedOutsideProfile |=
                            label->getText() ==
                                QStringLiteral("ID: ") + current.userId &&
                            !label->isVisible() &&
                            label->property("copy-text").toString() ==
                                current.userId;
                    }
                }
                check(QStringLiteral("UID remains stored and copyable without "
                                     "a technical profile row"),
                      storedOutsideProfile);
                auto *badges = popup.findChild<QWidget *>(
                    QStringLiteral("UsercardObservedBadges"));
                check(QStringLiteral("provided earned badge collection is "
                                     "visible (eight synthetic icons)"),
                      current.earnedBadges.size() == 8 && badges &&
                          badges->isVisible());
                const auto *whisper = popup.findChild<QToolButton *>("UsercardQuickWhisper");
                const auto *profile = popup.findChild<QToolButton *>("UsercardQuickProfile");
                const auto *copy = popup.findChild<QToolButton *>("UsercardQuickCopyId");
                check("quick actions are visible inside the profile",
                      whisper && profile && copy && whisper->isVisible() &&
                          profile->isVisible() && copy->isVisible());
                check("labelled quick actions have no hover tooltip but retain accessible descriptions",
                      whisper && profile && copy && whisper->toolTip().isEmpty() &&
                      profile->toolTip().isEmpty() && copy->toolTip().isEmpty() &&
                      !profile->accessibleName().isEmpty());
                check("production usercard constructor does not lock width or height",
                      popup.maximumWidth() > popup.width() && popup.maximumHeight() > popup.height());
                auto extended = fixture(scenario);
                constexpr int largeBadgeCount = 82;
                extended.earnedBadges = fixtureBadgeCollection(largeBadgeCount);
                popup.setOfflinePreviewData(extended);
                popup.resize(780, 540);
                owntimeout::pump(100);
                const auto *narrowChannel = popup.findChild<QLabel *>("UsercardHeadingChannel");
                check("narrow channel heading prioritizes complete channel login",
                      narrowChannel && narrowChannel->text() == QStringLiteral("fixture_room") &&
                      narrowChannel->width() >= QFontMetrics(narrowChannel->font()).horizontalAdvance(narrowChannel->text()));
                popup.resize(880, 315);
                owntimeout::pump(180);
                const auto *initialScroll = popup.findChild<QScrollArea *>("UsercardProfileScroll");
                const auto *quick = popup.findChild<QWidget *>("UsercardQuickActions");
                const auto fits = [initialScroll](const QWidget *part) {
                    if (!initialScroll || !part || !part->isVisible())
                        return false;
                    auto *viewport = initialScroll->viewport();
                    return viewport->rect().contains(QRect(part->mapTo(viewport, QPoint()), part->size()));
                };
                if (initialScroll)
                    std::fprintf(stderr, "profile height=%d viewport=%d scroll=%d badges=%d actions=%d\n",
                        popup.height(), initialScroll->viewport()->height(), initialScroll->verticalScrollBar()->maximum(),
                        int(fits(badges)), int(fits(quick)));
                check("unresized usercard fits collapsed profile instead of opening with scrollbar",
                      fits(badges) && fits(quick) && initialScroll->verticalScrollBar()->maximum() == 0 &&
                      !initialScroll->verticalScrollBar()->isVisible());
                const int baseHeight = badges->height();
                const int basePopupHeight = popup.height();
                const int prefix = badges->property("firstRowBadgeCount").toInt();
                check("obsolete activity count is absent", !popup.findChild<QLabel *>("UsercardActivityCount"));
                check("obsolete activity block is absent", !popup.findChild<QWidget *>("UsercardActivity"));
                const auto *headingChannel = popup.findChild<QLabel *>("UsercardHeadingChannel");
                const auto *headingAvatar = popup.findChild<QLabel *>("ChannelIdentityAvatar");
                check("channel identity shows name without hash and a round channel avatar", headingChannel && headingAvatar &&
                    headingChannel->text() == QStringLiteral("fixture_room") && headingAvatar->isVisible() && !headingAvatar->pixmap().isNull());
                bool headerType = headingChannel &&
                    QFontInfo(headingChannel->font()).weight() >= QFont::DemiBold;
                const auto *heading = popup.findChild<QLabel *>("UsercardMessagesHeading");
                headerType &= heading &&
                    QFontInfo(heading->font()).weight() >= QFont::DemiBold;
                for (const auto *name : {"UsercardRolesToggle", "UsercardMessagesToggle",
                                         "UsercardHistory"})
                {
                    const auto *button = popup.findChild<QWidget *>(name);
                    const auto *label = button ? button->findChild<QLabel *>() : nullptr;
                    headerType &= label && QFontInfo(label->font()).weight() >= QFont::DemiBold;
                }
                check("usercard history heading and navigation render the real semibold tab font", headerType);

                // Show the actual production image-tooltip on a real badge,
                // using only the fixture's loaded synthetic asset.
                const QPoint hoverPoint(10, std::max(1, int(12 * popup.scale())));
                // The hidden native fixture can be on a different monitor
                // from the physical cursor. ChannelView's CursorPosition
                // bound check deliberately chooses that cursor monitor;
                // synthesize an interior global point there, not a clamped
                // point from the fixture's other screen.
                const auto *cursorScreen = QGuiApplication::screenAt(QCursor::pos());
                const auto hoverGlobal = cursorScreen
                    ? cursorScreen->availableGeometry().center() - QPoint(150,100)
                    : badges->mapToGlobal(hoverPoint);
                QMouseEvent hover(QEvent::MouseMove, hoverPoint, hoverGlobal, Qt::NoButton, Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(badges, &hover);
                owntimeout::pump(60);
                QWidget *hoverPreview = nullptr;
                for (auto *candidate : QApplication::topLevelWidgets())
                    if (candidate->objectName() == "UsercardBadgeHoverPreview") hoverPreview = candidate;
                bool enlarged = false;
                bool highResolution = false;
                bool shortTitle = false;
                bool acquisitionText = false;
                if (hoverPreview)
                {
                    for (auto *label : hoverPreview->findChildren<QLabel *>())
                    {
                        enlarged |= label->isVisible() && !label->pixmap().isNull() &&
                                    label->pixmap().deviceIndependentSize().width() > 26;
                        if (!label->pixmap().isNull())
                        {
                            const auto pixels = label->pixmap().toImage();
                            const auto marker = pixels.pixelColor(pixels.width()/4,pixels.height()/2);
                            highResolution |= marker.blue() > 180 && marker.red() < 90 && pixels.width() >= 36;
                        }
                        shortTitle |= label->text().contains(QStringLiteral("Synthetic badge 1"));
                        acquisitionText |= label->text().contains(QStringLiteral("ACQUISITION SENTINEL"));
                    }
                }
                check("usercard badge hover uses the shared enlarged image preview", hoverPreview && hoverPreview->isVisible() && enlarged);
                check("badge preview selects actual high-resolution source and omits acquisition description",
                      highResolution && shortTitle && !acquisitionText);
                if (hoverPreview)
                {
                    const auto anchor = hoverPreview->pos();
                    const QPoint delta(3, 2);
                    QMouseEvent tinyMove(QEvent::MouseMove, hoverPoint + delta, hoverGlobal + delta, Qt::NoButton, Qt::NoButton, Qt::NoModifier);
                    QApplication::sendEvent(badges, &tinyMove);
                    QHelpEvent delayed(QEvent::ToolTip, hoverPoint + delta, hoverGlobal + delta);
                    QApplication::sendEvent(badges, &delayed);
                    owntimeout::pump(30);
                    const auto tooltipImage = hoverPreview->grab().toImage();
                    check("shared tooltip corners are translucent and preview follows cursor like chat",
                          hoverPreview->isVisible() && hoverPreview->pos() == anchor + delta && !QToolTip::isVisible() &&
                          tooltipImage.pixelColor(0,0).alpha() < 20 &&
                          tooltipImage.pixelColor(tooltipImage.width()/2,1).alpha() > 100);
                    if (!report.isEmpty())
                        hoverPreview->grab().save(QFileInfo(report).absoluteDir().filePath("badge-hover.png"));
                }
                QEvent leave(QEvent::Leave);
                QApplication::sendEvent(badges, &leave);
                check("badge preview closes on leave", hoverPreview && !hoverPreview->isVisible());

                // Force expansion against the bottom of the monitor. The
                // collapse must not move the already visible first row back
                // down to the former opening position.
                if (auto *screen = popup.screen())
                    popup.move(popup.x(), screen->availableGeometry().bottom() - popup.height() + 1);
                struct ScrollVisibilityProbe : QObject
                {
                    int shows = 0;
                    bool eventFilter(QObject *, QEvent *event) override
                    {
                        if (event->type() == QEvent::Show)
                            ++shows;
                        return false;
                    }
                } scrollProbe;
                struct MotionProbe : QObject
                {
                    QWidget *strip = nullptr;
                    QWidget *view = nullptr;
                    QElapsedTimer elapsed;
                    qint64 previous = 0;
                    int resizes = 0;
                    bool running = false;
                    std::vector<double> intervals;
                    void start()
                    {
                        intervals.clear(); previous = 0; resizes = 0;
                        elapsed.start(); running = true;
                    }
                    void stop(const char *direction)
                    {
                        running = false;
                        std::sort(intervals.begin(), intervals.end());
                        if (intervals.empty()) return;
                        const auto p95 = intervals[std::min(intervals.size()-1, size_t(intervals.size()*.95))];
                        const auto slow = std::count_if(intervals.begin(), intervals.end(), [](double dt){return dt>32.;});
                        std::fprintf(stderr, "badge-motion %s: frames=%zu p95_ms=%.2f max_ms=%.2f gaps_over_32ms=%td view_resizes=%d\n",
                            direction, intervals.size(), p95, intervals.back(), slow, resizes);
                    }
                    bool eventFilter(QObject *watched, QEvent *event) override
                    {
                        if (!running) return false;
                        if (watched == view && event->type() == QEvent::Resize) ++resizes;
                        if (watched == strip && event->type() == QEvent::DynamicPropertyChange &&
                            static_cast<QDynamicPropertyChangeEvent *>(event)->propertyName() == "badgeRevealProgress")
                        {
                            const auto now = elapsed.nsecsElapsed();
                            if (previous != 0) intervals.push_back((now-previous)/1000000.);
                            previous = now;
                        }
                        return false;
                    }
                } motionProbe;
                motionProbe.strip = badges;
                motionProbe.view = popup.findChild<ChannelView *>();
                badges->installEventFilter(&motionProbe);
                if (motionProbe.view) motionProbe.view->installEventFilter(&motionProbe);
                auto *bar = initialScroll->verticalScrollBar();
                bar->installEventFilter(&scrollProbe);
                QTimer sampleBar;
                bool flashed = false;
                bool trackCollapse = false;
                QPoint collapsedAnchor;
                bool stableRow = true;
                int lastHeight = 0;
                bool monotone = true;
                int collapseResizes = 0;
                int largestDrop = 0;
                QObject::connect(&sampleBar, &QTimer::timeout, &scrollProbe,
                                 [&] {
                    flashed |= bar->isVisible();
                    if (trackCollapse)
                    {
                        stableRow &= badges->mapToGlobal(QPoint(0,0)) == collapsedAnchor &&
                                     badges->property("firstRowBadgeCount").toInt() == prefix;
                        collapseResizes += popup.height() != lastHeight;
                        largestDrop = std::max(largestDrop, lastHeight - popup.height());
                        monotone &= popup.height() <= lastHeight;
                        lastHeight = popup.height();
                    }
                });
                sampleBar.start(8);
                motionProbe.start();
                clickBadgeChip(badges, popup.scale());
                owntimeout::pump(75);
                const double progress = badges->property("badgeRevealProgress").toDouble();
                check("badge expansion animates rather than jumping",
                      badges->property("expanded").toBool() &&
                      progress > 0 && progress < 1 && badges->property("badgeFirstExtraProgress").toDouble() == 0);
                const int duration = std::clamp(290 + 38 * (largeBadgeCount - prefix), 460, 1850);
                owntimeout::pump(int(duration * 0.46));
                check("badge icons stagger independently and first row stays fixed",
                      badges->property("badgeFirstExtraProgress").toDouble() > 0 &&
                      badges->property("badgeLastExtraProgress").toDouble() == 0 &&
                      badges->property("firstRowBadgeCount").toInt() == prefix);
                owntimeout::pump(1900);
                motionProbe.stop("expand");
                check("right chat is laid out at the motion endpoint, not every expansion frame", motionProbe.resizes <= 3);
                check("remaining badges appear below unchanged first row",
                      badges->height() > baseHeight &&
                      badges->property("firstRowBadgeCount").toInt() == prefix &&
                      badges->property("badgeCount").toInt() == largeBadgeCount &&
                      badges->property("badgeRevealProgress").toDouble() == 1);
                auto *scroll = popup.findChild<QScrollArea *>("UsercardProfileScroll");
                check("expanded card fits its profile and hides unnecessary scrollbar",
                      popup.height() > basePopupHeight && scroll &&
                      scroll->verticalScrollBar()->maximum() == 0 &&
                      !scroll->verticalScrollBar()->isVisible());
                const int expandedHeight = popup.height();
                const int expandedBadgeHeight = badges->height();
                // During collapse the inner strip can already be shorter
                // while its parent still has the previous frame's height.
                // Sample actual pixels before the queued parent layout runs.
                auto *badgeHost = badges->parentWidget();
                const QSize hostSize = badgeHost->size();
                const QRect firstIcons(badges->pos(), QSize(prefix * baseHeight, baseHeight));
                const auto firstRowPixels = badgeHost->grab(firstIcons).toImage();
                bool pixelsAnchored = !firstRowPixels.isNull() && prefix > 0;
                for (int slack : {2, 8, 13, 4, 0})
                {
                    badgeHost->resize(hostSize.width(), hostSize.height() + slack);
                    pixelsAnchored &= badgeHost->grab(firstIcons).toImage() == firstRowPixels;
                }
                check("first-row pixels stay anchored between strip and parent resize events", pixelsAnchored);
                collapsedAnchor = badges->mapToGlobal(QPoint(0,0));
                lastHeight = popup.height();
                trackCollapse = true;
                motionProbe.start();
                clickBadgeChip(badges, popup.scale());
                check("collapse configuration emits no transient endpoint resize", popup.height() == expandedHeight &&
                      badges->height() == expandedBadgeHeight && badges->property("badgeRevealProgress").toDouble() == 1.0);
                owntimeout::pump(2050);
                motionProbe.stop("collapse");
                check("right chat is not relaid out on every collapse frame", motionProbe.resizes <= 3);
                badges->removeEventFilter(&motionProbe);
                if (motionProbe.view) motionProbe.view->removeEventFilter(&motionProbe);
                check("second click smoothly collapses badges",
                      !badges->property("expanded").toBool() &&
                      badges->height() == baseHeight && popup.height() == basePopupHeight);
                check("82-badge collapse keeps first-row position and height monotone throughout", stableRow && monotone &&
                      badges->mapToGlobal(QPoint(0,0)) == collapsedAnchor);
                check("card shrinks through intermediate heights without a final snap",
                      collapseResizes >= 3 && largestDrop < (expandedHeight - basePopupHeight) / 2);
                trackCollapse = false;
                sampleBar.stop();
                bar->removeEventFilter(&scrollProbe);
                check("profile scrollbar never appears on any animation frame when both endpoints fit",
                      !flashed && scrollProbe.shows == 0 && !bar->isVisible() &&
                      initialScroll->verticalScrollBarPolicy() == Qt::ScrollBarAsNeeded);
#ifdef Q_OS_WIN
                if (QGuiApplication::platformName() == "windows")
                {
                    for (const bool opening : {true, false})
                    {
                        clickBadgeChip(badges, popup.scale());
                        owntimeout::pump(opening ? 200 : 1250);
                        const QPoint local(32, 15);
                        auto global = popup.mapToGlobal(local);
                        auto target = popup.pos();
                        QMouseEvent press(QEvent::MouseButtonPress, local, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                        QApplication::sendEvent(&popup, &press);
                        const int initialHeight = popup.height();
                        const auto initialProgress = badges->property("badgeRevealProgress").toDouble();
                        bool follows = true;
                        for (int step = 0; step < 8; ++step)
                        {
                            const QPoint delta(2, -2);
                            global += delta;
                            target += delta;
                            QMouseEvent move(QEvent::MouseMove, popup.mapFromGlobal(global), global, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
                            QApplication::sendEvent(&popup, &move);
                            owntimeout::pump(35);
                            follows &= popup.pos() == target;
                        }
                        const auto movingProgress = badges->property("badgeRevealProgress").toDouble();
                        const bool animates = opening ? movingProgress > initialProgress && popup.height() > initialHeight
                                                     : movingProgress < initialProgress && popup.height() < initialHeight;
                        owntimeout::pump(2000);
                        QMouseEvent release(QEvent::MouseButtonRelease, local, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
                        QApplication::sendEvent(&popup, &release);
                        check(opening ? "expansion continues while card follows drag" :
                                        "collapse continues while card follows drag",
                              follows && animates && popup.pos() == target &&
                              popup.height() == (opening ? expandedHeight : basePopupHeight));
                    }
                }
#endif
                clickBadgeChip(badges, popup.scale());
                owntimeout::pump(60);
                showCase("b");
                owntimeout::pump(240);
                check("changing identity cancels animation and clears old badge rows",
                      !badges->property("expanded").toBool() &&
                      badges->property("badgeCount").toInt() == 8 &&
                      badges->property("badgeRevealProgress").toDouble() == 0);
                showCase(scenario);
                if (auto *grip = popup.findChild<QWidget *>("UsercardResizeGrip"))
                {
                    const auto original = popup.geometry();
                    const QPoint p(2, grip->height() / 2);
                    const auto g = grip->mapToGlobal(p);
                    QMouseEvent press(QEvent::MouseButtonPress, p, g, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                    QApplication::sendEvent(grip, &press);
                    const bool started = static_cast<UsercardResizeGrip *>(grip)->isResizing();
                    QMouseEvent move(QEvent::MouseMove, p, g + QPoint(-25, 0), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
                    QApplication::sendEvent(grip, &move);
                    const auto moved = popup.geometry();
                    QMouseEvent release(QEvent::MouseButtonRelease, p, g + QPoint(-25, 0), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
                    QApplication::sendEvent(grip, &release);
                    check(QStringLiteral("left resize edge expands width with opposite edge fixed (%1 x %2 => %3 x %4, right %5 => %6, started %7)").arg(original.width()).arg(original.height()).arg(moved.width()).arg(moved.height()).arg(original.right()).arg(moved.right()).arg(started), moved.width() == original.width() + 25 && moved.right() == original.right());
                    popup.setGeometry(original);
                    const QPoint bottom(grip->width() / 2, grip->height() - 3);
                    const auto global = grip->mapToGlobal(bottom);
                    QMouseEvent bottomPress(QEvent::MouseButtonPress, bottom, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                    QApplication::sendEvent(grip, &bottomPress);
                    QMouseEvent bottomMove(QEvent::MouseMove, bottom, global + QPoint(0, 34), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
                    QApplication::sendEvent(grip, &bottomMove);
                    const auto taller = popup.geometry();
                    QMouseEvent bottomRelease(QEvent::MouseButtonRelease, bottom, global + QPoint(0, 34), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
                    QApplication::sendEvent(grip, &bottomRelease);
                    check("bottom edge increases real card height with top edge fixed", taller.height() == original.height() + 34 && taller.top() == original.top());
                    popup.setGeometry(original);
                    check("edge resize mask leaves central controls accessible", grip->mask().contains(p) && !grip->mask().contains(grip->rect().center()));
                    const QRect rect(20, 40, 400, 400);
                    check("corner resize anchors opposite corner and clamps minimum", UsercardResizeGrip::resizedGeometry(rect, Qt::LeftEdge | Qt::TopEdge, QPoint(350, 350), QSize(200, 200), QSize(800, 800)) == QRect(220, 240, 200, 200));
                }
                else
                    check("resize grip exists", false);
                if (autoClose)
                {
                    const auto image = popup.grab().toImage();
                    check("frameless usercard uses translucent antialiased shadow instead of binary mask",
                          popup.testAttribute(Qt::WA_TranslucentBackground) && popup.mask().isEmpty() &&
                          image.pixelColor(0, 0).alpha() < 40 && image.pixelColor(image.width()/2, image.height()/2).alpha() > 240);
                    auto *columns = popup.findChild<QSplitter *>("UsercardColumns");
                    const auto content = QRect(columns->mapTo(&popup, QPoint()), columns->size());
                    const auto inset = usercardChrome::shadowInset(popup.scale());
                    const auto radius = usercardChrome::bodyRadius(popup.scale());
                    const auto safe = int(std::ceil(radius * (1 - 1 / std::sqrt(2.0)) + 1.5 * popup.scale()));
                    check("all opaque child corners stay inside the antialiased body geometry",
                         content.left() >= inset + safe && content.top() >= inset + safe &&
                         popup.width() - content.right() - 1 >= inset + safe && popup.height() - content.bottom() - 1 >= inset + safe);
                    QPixmap rectangular(120, 60);
                    rectangular.fill(Qt::white);
                    const auto circle = roundAvatarPixmap(rectangular, avatarPixelSize(64, 1.3)).toImage();
                    int fractional = 0;
                    for (int y = 0; y < circle.height(); ++y)
                        for (int x = 0; x < circle.width(); ++x)
                        {
                            const int a = circle.pixelColor(x,y).alpha();
                            fractional += a > 0 && a < 255;
                        }
                    check("round avatar mask has fractional antialiased edge coverage at 130% DPI",
                          circle.width() == 83 && circle.height() == 83 && circle.pixelColor(0,0).alpha() == 0 &&
                          circle.pixelColor(41,41).alpha() == 255 && fractional > 32);
                    int edgeAlpha = 0;
                    for (int x = 0; x < image.width(); ++x)
                        edgeAlpha = std::max({edgeAlpha, image.pixelColor(x, 0).alpha(), image.pixelColor(x, image.height() - 1).alpha()});
                    for (int y = 0; y < image.height(); ++y)
                        edgeAlpha = std::max({edgeAlpha, image.pixelColor(0, y).alpha(), image.pixelColor(image.width() - 1, y).alpha()});
                    int shadowPeak = 0;
                    for (int y = image.height() - 1; y >= image.height() - std::max(2, int(inset * popup.devicePixelRatioF())) + 1; --y)
                        shadowPeak = std::max(shadowPeak, image.pixelColor(image.width()/2,y).alpha());
                    check("real window shadow fades to near transparency at every outside edge", edgeAlpha <= 2 && shadowPeak > 10);
                    const auto oldShadow = getSettings()->displaySevenTVPaintShadows.getValue();
                    getSettings()->displaySevenTVPaintShadows = true;
                    LinearGradientPaint paint(QStringLiteral("fixture"), QStringLiteral("fixture-paint"), std::nullopt,
                        QGradientStops{{0, Qt::white}, {1, QColor("#b59be5")}}, false, 90,
                        {PaintDropShadow(0,0,12,QColor(255,180,40,230))});
                    auto font = popup.font();
                    font.setPixelSize(24);
                    font.setBold(true);
                    const QString name = QStringLiteral("TestNick");
                    const auto metrics = QFontMetricsF(font);
                    const QSizeF paintSize(metrics.horizontalAdvance(name) + 1, metrics.height());
                    constexpr qreal ratio = 1.3;
                    qreal padding = 0;
                    const QRectF clip(0,0,paintSize.width()+10,paintSize.height());
                    const auto rendered = paint.getPixmap(name, font, Qt::white, paintSize, 1.3, ratio, true, &padding, &clip).toImage();
                    int borderAlpha = 0, glyphPixels = 0;
                    for (int y=0; y<rendered.height(); ++y)
                        for (int x=0; x<rendered.width(); ++x)
                        {
                            const int alpha = rendered.pixelColor(x,y).alpha();
                            if (x==0 || y==0 || x==rendered.width()-1 || y==rendered.height()-1)
                                borderAlpha = std::max(borderAlpha, alpha);
                            glyphPixels += alpha >= 240;
                        }
                    getSettings()->displaySevenTVPaintShadows = oldShadow;
                    check("7TV glyph glow has padded transparent borders and opaque painted letters", padding > 0 && borderAlpha == 0 && glyphPixels > 20);
                }
            }
#endif
            for (const auto &size : {QSize(960, 670), QSize(600, 760)})
            {
                popup.resize(size);
                auto *columns = popup.findChild<QSplitter *>(
                    QStringLiteral("UsercardColumns"));
                check(QStringLiteral("responsive %1x%2")
                          .arg(size.width())
                          .arg(size.height()),
                      columns && popup.width() <= size.width() &&
                          columns->orientation() ==
                              (popup.getLayoutContainer()->width() <
                                       int(520 * popup.scale())
                                   ? Qt::Vertical
                                   : Qt::Horizontal));
            }
            popup.resize(width, height);
            if (autoClose)
            {
                auto *tabs = popup.findChild<QTabWidget *>(
                    QStringLiteral("UsercardContent"));
                auto *profile = popup.findChild<QScrollArea *>(
                    QStringLiteral("UsercardProfileScroll"));
                check(
                    QStringLiteral(
                        "auto-close native containers retain mouse input"),
                    tabs && profile && tabs->hasMouseTracking() &&
                        profile->hasMouseTracking() &&
                        popup.windowFlags().testFlag(Qt::FramelessWindowHint));
                QStringList publicPages{"UsercardMessages", "UsercardRolesPage"};
#ifdef NOCTIS_PUBLIC_RELAY
                publicPages.append("UsercardBanTab");
#endif
                QStringList actualPages;
                if (tabs)
                    for (int i = 0; i < tabs->count(); ++i)
                        actualPages.append(tabs->widget(i)->objectName());
                check(QStringLiteral("public card has no private history tab"),
                      tabs && actualPages == publicPages &&
                          !popup.findChild<QWidget *>(QStringLiteral("UsercardArchiveToggle")) &&
                          !popup.findChild<QWidget *>(QStringLiteral("archiveUserCard")));
            }
            check(QStringLiteral("no external network manager thread"),
                  NetworkManager::workerThread == nullptr);
            // Animation checks pump the event loop; a fixed 650 ms report
            // timer would otherwise write only a partial set of checks.
            if (!report.isEmpty())
                checksPassed &= writeReport(report, app, current, popup, checks);
        });
    }
    if (parser.isSet(QStringLiteral("native-hit-test-checks")))
    {
        QTimer::singleShot(500, &popup, [&] {
            const auto hits = nativeHitTests(popup);
            checksPassed &= !hits.isEmpty();
            for (auto it = hits.begin(); it != hits.end(); ++it)
            {
                const bool ok = it.value().toInt() == 1;  // HTCLIENT
                checksPassed &= ok;
                checks.append(
                    QJsonObject{{QStringLiteral("name"),
                                 QStringLiteral("native HTCLIENT ") + it.key()},
                                {QStringLiteral("ok"), ok},
                                {QStringLiteral("hit"), it.value()}});
            }
        });
    }
    if (parser.isSet("menu-demo") && qEnvironmentVariable("QT_QPA_PLATFORM") == "offscreen")
    {
        QTimer::singleShot(450, &popup, [&] {
            if (auto *actions = popup.findChild<QToolButton *>("UsercardActions"))
                actions->click();
        });
    }
    const auto screenshot = parser.value(QStringLiteral("screenshot"));
    if (!screenshot.isEmpty())
    {
#ifndef LEAFYRINO_BASELINE_USERCARD_PREVIEW
        if (parser.isSet(QStringLiteral("show-moderation")))
        {
            // after the synthetic profile data (which hides the strip) is set
            QTimer::singleShot(500, &popup, [&] {
                popup.previewModerationStrip(false);
            });
            QTimer::singleShot(600, &popup, [&] {
                auto *local = popup.findChild<QWidget *>("UsercardLocalModerationActions");
                auto *cross = popup.findChild<QWidget *>("UsercardCrossModerationActions");
                const bool crossOnly = qEnvironmentVariableIsSet("NOCTIS_PREVIEW_CROSS_ONLY");
                const bool visible = local && cross && cross->isVisibleTo(&popup) &&
                    (local->isVisibleTo(&popup) != crossOnly);
                // At constrained DPI, the local panel may extend beyond the
                // scroll viewport. Compare the actual visible/clipped regions.
                const auto *viewport = popup.findChild<QWidget *>("UsercardProfileViewport");
                const auto cardRect = [&](const QWidget *widget) {
                    return QRect(widget->mapTo(&popup, QPoint()), widget->size());
                };
                const auto clippedLocal = visible && viewport && !crossOnly
                    ? cardRect(local).intersected(cardRect(viewport)) : QRect{};
                const int gap = visible && !crossOnly && viewport
                    ? cross->mapTo(&popup, QPoint()).y() -
                      clippedLocal.bottom() - 1 : 0;
                const bool separated = visible && (crossOnly ||
                    (viewport && !cardRect(viewport).intersects(cardRect(cross)) &&
                     (clippedLocal.isEmpty() || gap >= 0)));
                checksPassed &= separated;
                checks.append(QJsonObject{{"name", "cross-channel actions separated from local punishments"},
                                         {"ok", separated}, {"gap", gap}});
                const auto *counts = popup.findChild<QLabel *>("UsercardModerationCounts");
                const auto unknown = QStringLiteral("—");
                const bool countsLayout = counts && (crossOnly ? !counts->isVisibleTo(&popup) :
                    counts->isVisibleTo(&popup) && counts->text() == uiText("Bans: %1 · Timeouts: %2").arg(unknown, unknown));
                checksPassed &= countsLayout;
                checks.append(QJsonObject{{"name", "moderation counts appear only in the local panel"},
                                         {"ok", countsLayout}});
                const auto before = popup.geometry();
                const auto labelSize = counts ? counts->size() : QSize{};
                popup.previewModerationStrip(true);
                QTimer::singleShot(20, &popup, [&, counts, before, labelSize, crossOnly] {
                    const bool stable = popup.geometry() == before && counts &&
                        (crossOnly || (counts->size() == labelSize &&
                            counts->text() == uiText("Bans: %1 · Timeouts: %2").arg(0).arg(0)));
                    checksPassed &= stable;
                    checks.append(QJsonObject{{"name", "zero counts replace placeholders without moving or resizing the card"},
                                             {"ok", stable}});
                });
                auto *footer = popup.findChild<QWidget *>("UsercardModerationStrip");
                const auto raster = popup.grab().toImage();
                const auto dpr = raster.devicePixelRatio();
                const auto expected = QColor(usercardChrome::palette(getTheme()->isLightTheme()).profile);
                const auto pixel = [&](QPoint point) {
                    return raster.pixelColor(qRound(point.x() * dpr),
                                             qRound(point.y() * dpr));
                };
                bool uniform = footer && footer->isVisibleTo(&popup);
                if (uniform)
                {
                    const auto left = footer->mapTo(&popup, QPoint(2, footer->height() / 2));
                    const auto right = footer->mapTo(&popup, QPoint(footer->width() - 3, footer->height() / 2));
                    uniform = pixel(left) == expected && pixel(right) == expected;
                    if (autoClose)
                    {
                        const auto bottomLeft = footer->mapTo(&popup, QPoint(footer->width() / 4, footer->height() + 2));
                        const auto bottomRight = footer->mapTo(&popup, QPoint(footer->width() * 3 / 4, footer->height() + 2));
                        uniform &= pixel(bottomLeft) == expected && pixel(bottomRight) == expected;
                    }
                }
                checksPassed &= uniform;
                checks.append(QJsonObject{{"name", "moderation footer and lower rim use a single identical background"},
                                         {"ok", uniform}});
            });
        }
#endif
        if (parser.isSet(QStringLiteral("banner-demo")))
        {
            QTimer::singleShot(300, &popup, [&] {
                if (auto *view = popup.findChild<ChannelView *>())
                {
                    auto *stack = new CornerBannerStack(view);
                    stack->setScale(popup.scale());
                    stack->show({.kind = CornerBannerData::Kind::GiftSubs,
                                 .displayName = QStringLiteral("doctorbrinen"),
                                 .amount = 5});
                    stack->show({.kind = CornerBannerData::Kind::Raid,
                                 .displayName = QStringLiteral("ZLOYn"),
                                 .amount = 1533});
                }
            });
        }
        QTimer::singleShot(parser.isSet("badge-demo") ? 2400 : 650, &popup, [&, screenshot] {
            QWidget *target = &popup;
            if (parser.isSet("menu-demo"))
            {
                auto *menu = popup.findChild<QMenu *>("UsercardActionsMenu");
                const auto entries = menu ? menu->actions() : QList<QAction *>{};
                const auto count = std::count_if(entries.begin(), entries.end(), [](const auto *item) { return !item->isSeparator(); });
                const bool compact = menu && menu->property("mist1xStyled").toBool() && count > 0 && count <= 6 &&
                    std::none_of(entries.begin(), entries.end(), [](const auto *item) { return item->text().contains("910000001") || item->text().contains("fixture_viewer"); });
                checksPassed &= compact;
                checks.append(QJsonObject{{"name", "compact Noctis usercard menu with no exposed technical duplicates"}, {"ok", compact}});
                if (menu)
                    target = menu;
            }
            const bool saved = target->grab().save(screenshot, "PNG");
            checksPassed &= saved;
            checks.append(
                QJsonObject{{QStringLiteral("name"),
                             QStringLiteral("own fixture widget rendered PNG")},
                            {QStringLiteral("ok"), saved}});
        });
    }
#ifndef LEAFYRINO_BASELINE_USERCARD_PREVIEW
    if (historyChecks)
    {
        QTimer::singleShot(400, &popup, [&] {
            preview::runHistoryChecks(
                popup, fixture,
                [&](const QString &name, bool ok) {
                    checksPassed &= ok;
                    checks.append(QJsonObject{{QStringLiteral("name"), name},
                                              {QStringLiteral("ok"), ok}});
                });
            if (!report.isEmpty())
            {
                checksPassed &= writeReport(report, app, current, popup, checks);
            }
            qapp.exit(checksPassed ? 0 : 30);
        });
        QTimer::singleShot(20000, &qapp, [&] {
            checksPassed = false;
            checks.append(
                QJsonObject{{QStringLiteral("name"),
                             QStringLiteral("history checks watchdog")},
                            {QStringLiteral("ok"), false}});
            if (!report.isEmpty())
            {
                writeReport(report, app, current, popup, checks);
            }
            qapp.exit(31);
        });
    }
#endif
    if (!report.isEmpty() && !historyChecks && !checkCountdown && !checkQuickActions &&
        !parser.isSet(QStringLiteral("scripted-checks")))
    {
        QTimer::singleShot(650, &popup, [&] {
            writeReport(report, app, current, popup, checks);
        });
    }
    if (parser.isSet(QStringLiteral("quit-after")) && !historyChecks)
    {
        QTimer::singleShot(
            std::clamp(parser.value(QStringLiteral("quit-after")).toInt(), 1000,
                       300000),
            &qapp, [&] {
                qapp.exit(checksPassed ? 0 : 30);
            });
    }
    std::ignore = popup.closing.connect([&controls, autoClose] {
        if (!autoClose)
        {
            controls.close();
        }
    });
    QElapsedTimer shutdownTimer;
    QObject::connect(&qapp, &QApplication::aboutToQuit, &qapp,
                     [&shutdownTimer] {
                         shutdownTimer.start();
                     });
    const int result = qapp.exec();
    std::fputs("offline preview: event loop exited\n", stderr);
    popupOwner.reset();
    std::fputs("offline preview: popup released\n", stderr);
    controlsOwner.reset();
    std::fputs("offline preview: controls released\n", stderr);
    splitOwner.reset();
    std::fputs("offline preview: split released\n", stderr);
    // The real app uses the same final deferred-delete drain. Keep the mock
    // controllers alive until all of the preview widgets have been released.
    for (int i = 0; i < 16; ++i)
    {
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    }
    appOwner.reset();
    std::fprintf(
        stderr,
        "offline preview: controllers released; shutdown cleanup %lld ms\n",
        static_cast<long long>(shutdownTimer.elapsed()));
    return result;
}
