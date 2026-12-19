// SPDX-FileCopyrightText: 2017 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "common/UiLanguage.hpp"
#include "widgets/splits/SplitInput.hpp"
#include "messages/Image.hpp"

#include "Application.hpp"
#include "common/enums/MessageOverflow.hpp"
#include "common/QLogging.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "controllers/commands/builtin/twitch/Nuke.hpp"
#include "controllers/commands/CommandController.hpp"
#include "controllers/completion/sources/CommandSource.hpp"
#include "controllers/completion/strategies/CommandStrategy.hpp"
#include "controllers/hotkeys/HotkeyController.hpp"
#include "controllers/spellcheck/SpellChecker.hpp"
#include "messages/Link.hpp"
#include "messages/Message.hpp"
#include "providers/kick/KickAccount.hpp"
#include "providers/kick/KickChannel.hpp"
#include "providers/potat/PotatCommands.hpp"
#include "providers/supibot/SupibotCommands.hpp"
#include "providers/translation/Translator.hpp"
#include "providers/twitch/api/Helix.hpp"
#include "providers/twitch/RepeatCommand.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "providers/twitch/TwitchChannel.hpp"
#include "providers/twitch/TwitchCommon.hpp"
#include "providers/twitch/TwitchIrcServer.hpp"
#include "singletons/Fonts.hpp"
#include "singletons/ImageUploader.hpp"
#include "singletons/Settings.hpp"
#include "singletons/Theme.hpp"
#include "singletons/WindowManager.hpp"
#include "util/Helpers.hpp"
#include "util/LayoutCreator.hpp"
#include "util/MultiChannel.hpp"
#include "util/PostToThread.hpp"
#include "widgets/buttons/LabelButton.hpp"
#include "widgets/buttons/SvgButton.hpp"
#include "widgets/dialogs/EmotePopup.hpp"
#include "widgets/dialogs/PollDialog.hpp"
#include "widgets/dialogs/PredictionDialog.hpp"
#include "widgets/splits/SplitHeader.hpp"
#include "widgets/dialogs/TwitchBadgePickerDialog.hpp"
#include "widgets/dialogs/UserInfoPopup.hpp"
#if MOLTORINO_ENABLE_CHANNEL_POINT_REWARDS
#    include "widgets/dialogs/ChannelPointsChartDialog.hpp"
#    include "widgets/dialogs/ChannelPointsDialog.hpp"
#endif
#include "widgets/helper/ChannelView.hpp"
#include "widgets/helper/CmdDeleteKeyFilter.hpp"
#include "widgets/helper/MessageView.hpp"
#include "widgets/helper/ChannelPointsLabel.hpp"
#include "widgets/helper/ResizingTextEdit.hpp"
#include "widgets/helper/RoundAvatar.hpp"
#include "widgets/helper/UploadPreview.hpp"
#include "widgets/Notebook.hpp"
#include "widgets/Scrollbar.hpp"
#include "widgets/splits/InputCompletionPopup.hpp"
#include "widgets/splits/InputHighlighter.hpp"
#include "controllers/emotes/EmoteController.hpp"
#include "widgets/splits/Split.hpp"
#include "widgets/splits/SplitContainer.hpp"

#include <QActionGroup>
#include <QCompleter>
#include <QContextMenuEvent>
#include <QDateTime>
#include <QKeyEvent>
#include <QMenu>
#include <QLabel>
#include <QHBoxLayout>
#include <QHash>
#include <QLocale>
#include <QFileInfo>
#include <QFontMetrics>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QProgressBar>
#include <QPushButton>
#include <QScreen>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QWheelEvent>
#include <qwindow.h>

#include <algorithm>
#include <functional>
#include <limits>
#include <ranges>
#include <utility>

using namespace Qt::Literals::StringLiterals;

namespace chatterino {

class CommandCompletionRow : public QLabel
{
public:
    using QLabel::QLabel;

    void setEntry(const QString &command, const QString &usage, bool selected)
    {
        this->command_ = command;
        this->usage_ = usage;
        this->selected_ = selected;

        // Keep the full syntax available to accessibility and mouse selection.
        this->setText(command.isEmpty() ? usage
                      : usage.isEmpty() ? command
                                        : command + u' ' + usage);
        this->update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        const auto colors = this->palette();
        if (this->selected_)
        {
            const QRectF highlight = QRectF(this->rect()).adjusted(0, 1, 0, -1);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(Qt::NoPen);
            painter.setBrush(colors.highlight());
            painter.drawRoundedRect(highlight, 4, 4);

            painter.setBrush(colors.link());
            painter.drawRoundedRect(QRectF(2, 4, 2, this->height() - 8), 1, 1);
        }

        const QRectF area = this->contentsRect();
        const QFontMetricsF usageMetrics(this->font());
        const auto baseline = area.center().y() +
                              (usageMetrics.ascent() - usageMetrics.descent()) / 2;
        auto x = area.left();
        if (!this->command_.isEmpty())
        {
            QFont commandFont(this->font());
            commandFont.setWeight(std::max(commandFont.weight(), QFont::DemiBold));
            const QFontMetricsF commandMetrics(commandFont);
            const auto command = commandMetrics.elidedText(
                this->command_, Qt::ElideRight, area.width());
            painter.setFont(commandFont);
            painter.setPen(colors.windowText().color());
            painter.drawText(QPointF(x, baseline), command);
            x += commandMetrics.horizontalAdvance(command) + 6;
        }
        if (!this->usage_.isEmpty() && x < area.right())
        {
            painter.setFont(this->font());
            painter.setPen(colors.placeholderText().color());
            painter.drawText(
                QPointF(x, baseline),
                usageMetrics.elidedText(this->usage_, Qt::ElideRight,
                                        area.right() - x));
        }
    }

private:
    QString command_;
    QString usage_;
    bool selected_ = false;
};

namespace {

// showEvent refreshes a split's theme on every tab switch. Setting an
// unchanged style sheet still sends StyleChange to the whole subtree.
void setStyleIfChanged(QWidget *widget, const QString &style)
{
    if (widget->styleSheet() != style)
    {
        widget->setStyleSheet(style);
    }
}

// The input toolbar has its own visual treatment: quiet glyphs, generous
// click targets and a rounded surface only while the pointer is over them.
class InputActionButton final : public SvgButton
{
public:
    explicit InputActionButton(const QString &path)
        : SvgButton({.dark = path, .light = path}, nullptr, QSize{3, 3})
    {
        this->setCursor(Qt::PointingHandCursor);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        if (this->enabled() && (this->mouseOver() || this->leftMouseButtonDown()))
        {
            QColor accent = this->theme->splits.input.text;
            accent.setAlphaF(this->leftMouseButtonDown() ? 0.19F : 0.09F);
            painter.setPen(Qt::NoPen);
            painter.setBrush(accent);
            const auto radius = 5.F * this->scale();
            painter.drawRoundedRect(QRectF(this->rect()).adjusted(1, 1, -1, -1),
                                    radius, radius);
        }

        // SVG tinting uses SourceIn, so render it in a transparent surface
        // independently of the toolbar and the hover background.
        const qreal dpr = this->devicePixelRatioF();
        QPixmap icon(this->size() * dpr);
        icon.setDevicePixelRatio(dpr);
        icon.fill(Qt::transparent);
        {
            QPainter layer(&icon);
            this->paintContent(layer);
        }
        painter.setOpacity(this->enabled() ? 1.0 : 0.45);
        painter.drawPixmap(0, 0, icon);
    }
};

constexpr int RAID_STATUS_PROGRESS_RANGE = 100'000;
constexpr int RAID_STATUS_PROGRESS_TICK_MS = 1000;
constexpr qint64 CHANNEL_POINTS_MANUAL_REFRESH_COOLDOWN_MS = 10'000;
constexpr int OUTGOING_TRANSLATION_DEBOUNCE_MS = 450;
constexpr auto WARNING_MESSAGE_TARGET_LOGIN = "msg";
constexpr auto OUTGOING_TRANSLATION_OFF = "off";
constexpr auto OUTGOING_TRANSLATION_PREVIEW = "preview";
constexpr auto OUTGOING_TRANSLATION_SEND = "send";

// Current function: https://www.desmos.com/calculator/vdyamchjwh
qreal highlightEasingFunction(qreal progress)
{
    if (progress <= 0.1)
    {
        return 1.0 - pow(10.0 * progress, 3.0);
    }
    return 1.0 + pow((20.0 / 9.0) * (0.5 * progress - 0.5), 3.0);
}

int compactWidgetWidth(QWidget *widget)
{
    if (widget == nullptr)
    {
        return 0;
    }

    auto hint = widget->sizeHint();
    if (!hint.isValid())
    {
        hint = widget->minimumSizeHint();
    }

    return std::max(0, hint.width());
}

void makeInputActionLabelCompressible(QLabel *label)
{
    label->setMinimumWidth(0);
    label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
}

void makeInputActionLabelSticky(QLabel *label)
{
    label->setMinimumWidth(0);
    label->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
}

void updateInputActionLabelMinimumWidth(QLabel *label)
{
    if (label == nullptr)
    {
        return;
    }

    label->setMinimumWidth(label->text().isEmpty() ? 0
                                                   : compactWidgetWidth(label));
}

QString formatChannelPointsToolTip(qint64 balance)
{
    const auto action =
#if MOLTORINO_ENABLE_CHANNEL_POINT_REWARDS
        getSettings()->openRewardsWithChannelPointsClick
            ? uiText(QStringLiteral("Click to open rewards"))
            : uiText(QStringLiteral("Click to refresh"));
#else
        uiText(QStringLiteral("Click to refresh"));
#endif

    if (balance >= 0)
    {
        return action;
    }

    return uiText(QStringLiteral("Channel Points: loading...\n%1")).arg(action);
}

QString channelPointsIdleToolTip()
{
#if MOLTORINO_ENABLE_CHANNEL_POINT_REWARDS
    if (getSettings()->openRewardsWithChannelPointsClick)
    {
        return uiText(QStringLiteral("Channel Points (click to open rewards)"));
    }
#endif
    return uiText(QStringLiteral("Channel Points (click to refresh)"));
}

QString normalizedOutgoingTranslationMode(QString mode)
{
    mode = mode.trimmed().toLower();
    if (mode == QLatin1String(OUTGOING_TRANSLATION_PREVIEW) ||
        mode == QLatin1String(OUTGOING_TRANSLATION_SEND))
    {
        return mode;
    }
    return QStringLiteral("off");
}

QString outgoingTranslationModeLabel(const QString &mode)
{
    const auto normalized = normalizedOutgoingTranslationMode(mode);
    if (normalized == QLatin1String(OUTGOING_TRANSLATION_PREVIEW))
    {
        return uiText(QStringLiteral("Preview only"));
    }
    if (normalized == QLatin1String(OUTGOING_TRANSLATION_SEND))
    {
        return uiText(QStringLiteral("Translate on send"));
    }
    return QStringLiteral("Off");
}

QString formatRaidCountdown(int seconds)
{
    seconds = std::max(0, seconds);
    const auto minutes = seconds / 60;
    const auto secs = seconds % 60;
    return QStringLiteral("%1:%2").arg(minutes).arg(secs, 2, 10,
                                                    QLatin1Char('0'));
}

qint64 remainingRaidMilliseconds(const TwitchChannel::RaidEvent &raid)
{
    const auto totalSeconds = std::max(1, raid.forceRaidNowSeconds);
    auto startedAt =
        raid.raidCreatedAt.isValid() ? raid.raidCreatedAt : raid.receivedAt;
    if (!startedAt.isValid())
    {
        startedAt = QDateTime::currentDateTimeUtc();
    }

    const auto deadline = startedAt.addSecs(totalSeconds);
    return QDateTime::currentDateTimeUtc().msecsTo(deadline);
}

QString raidViewerText(int viewerCount)
{
    const auto count = std::max(0, viewerCount);
    const auto number = QLocale().toString(count);
    if (activeUiLanguage().startsWith(u"ru"))
    {
        const auto tens = count % 100;
        const auto ones = count % 10;
        const auto *word = (tens >= 11 && tens <= 14) ? "зрителей"
                           : ones == 1                 ? "зритель"
                           : (ones >= 2 && ones <= 4)  ? "зрителя"
                                                       : "зрителей";
        return number + u' ' + QString::fromUtf8(word);
    }
    return number + (count == 1 ? QStringLiteral(" viewer")
                                : QStringLiteral(" viewers"));
}

/// The raid target's avatar (round), once it has loaded; the URL comes with
/// the raid or, without one, from Twitch by the target's ID.
std::optional<QPixmap> raidAvatar(const TwitchChannel::RaidEvent &raid,
                                  int size, qreal ratio)
{
    static QHash<QString, QString> urls;  // target ID -> avatar URL
    static QHash<QString, ImagePtr> images;
    auto url = raid.targetProfileImage;
    if (url.isEmpty())
    {
        url = urls.value(raid.targetId);
    }
    if (url.isEmpty())
    {
        auto *helix = getHelix();
        if (helix != nullptr && !urls.contains(raid.targetId) &&
            !raid.targetId.isEmpty())
        {
            urls.insert(raid.targetId, {});
            helix->getUserById(
                raid.targetId,
                [id = raid.targetId](const HelixUser &user) {
                    urls.insert(id, user.profileImageUrl);
                },
                [] {});
        }
        return std::nullopt;
    }
    auto &image = images[url];
    if (!image)
    {
        image = Image::fromUrl(Url{url});
    }
    auto pixmap = image->pixmapOrLoad();
    if (!pixmap)
    {
        return std::nullopt;
    }
    auto round = roundAvatarPixmap(*pixmap, avatarPixelSize(size, ratio));
    if (round.isNull())
    {
        return std::nullopt;
    }
    round.setDevicePixelRatio(ratio);
    return round;
}

int raidProgressValue(qint64 elapsedMs, qint64 totalMs)
{
    if (totalMs <= 0)
    {
        return RAID_STATUS_PROGRESS_RANGE;
    }

    return std::clamp(int((std::clamp(elapsedMs, qint64(0), totalMs) *
                           RAID_STATUS_PROGRESS_RANGE) /
                          totalMs),
                      0, RAID_STATUS_PROGRESS_RANGE);
}

QString warningMessageError(HelixWarnUserError error, const QString &message,
                            const QString &displayName)
{
    using Error = HelixWarnUserError;

    switch (error)
    {
        case Error::ConflictingOperation:
            return uiText(QStringLiteral("There was a conflicting warn operation on "
                                  "this user. Please try again."));

        case Error::Forwarded:
            return message;

        case Error::Ratelimited:
            return uiText(QStringLiteral("You are being ratelimited by Twitch. Try "
                                  "again in a few seconds."));

        case Error::CannotWarnUser:
            return uiText(QStringLiteral("You cannot warn %1.")).arg(displayName);

        case Error::UserMissingScope:
            return uiText(QStringLiteral("Missing required scope. Re-login with your "
                                  "account and try again."));

        case Error::UserNotAuthorized:
            return uiText(QStringLiteral(
                "You don't have permission to perform that action."));

        case Error::Unknown:
            return uiText(QStringLiteral("An unknown error has occurred."));
    }

    return uiText(QStringLiteral("An unknown error has occurred."));
}

void sendWarningMessageToTarget(const ChannelPtr &channel,
                                const QString &broadcasterID,
                                const QString &moderatorID,
                                const QString &reason)
{
    static QString targetUserID;
    static QString targetDisplayName;

    auto warnTarget = [channel, broadcasterID, moderatorID, reason](
                          const QString &targetID, const QString &displayName) {
        getHelix()->warnUser(
            broadcasterID, moderatorID, targetID, reason,
            [] {
                // Twitch emits the visible moderation line separately.
            },
            [channel, displayName](auto error, auto message) {
                if (channel == nullptr)
                {
                    return;
                }

                channel->addSystemMessage(
                    uiText(QStringLiteral("Failed to send message as warning - %1"))
                        .arg(warningMessageError(error, message, displayName)));
            });
    };

    if (!targetUserID.isEmpty())
    {
        warnTarget(targetUserID, targetDisplayName);
        return;
    }

    getHelix()->fetchUsers(
        {}, {QString::fromLatin1(WARNING_MESSAGE_TARGET_LOGIN)},
        [channel, warnTarget](const auto &users) {
            auto it = std::find_if(
                users.begin(), users.end(), [](const HelixUser &user) {
                    return user.login.compare(QString::fromLatin1(
                                                  WARNING_MESSAGE_TARGET_LOGIN),
                                              Qt::CaseInsensitive) == 0;
                });

            if (it == users.end())
            {
                if (channel != nullptr)
                {
                    channel->addSystemMessage(
                        uiText(QStringLiteral("Failed to send message as warning - "
                                       "bad target username: %1"))
                            .arg(QString::fromLatin1(
                                WARNING_MESSAGE_TARGET_LOGIN)));
                }
                return;
            }

            targetUserID = it->id;
            targetDisplayName =
                it->displayName.isEmpty() ? it->login : it->displayName;
            warnTarget(targetUserID, targetDisplayName);
        },
        [channel] {
            if (channel != nullptr)
            {
                channel->addSystemMessage(
                    uiText(QStringLiteral("Failed to send message as warning - "
                                   "could not look up %1."))
                        .arg(
                            QString::fromLatin1(WARNING_MESSAGE_TARGET_LOGIN)));
            }
        });
}

class BackwardsSearchLineEdit : public QLineEdit
{
    Q_OBJECT

public:
    BackwardsSearchLineEdit(QWidget *parent = nullptr)
        : QLineEdit(parent)
    {
    }

Q_SIGNALS:
    void onFocusOut();

protected:
    void focusOutEvent(QFocusEvent * /* event */) override
    {
        this->onFocusOut();
    }

    void keyPressEvent(QKeyEvent *event) override
    {
        auto key = event->key();
        bool isEndKey = key == Qt::Key_Escape || key == Qt::Key_Enter ||
                        key == Qt::Key_Tab || key == Qt::Key_Backtab;
        if (!event->modifiers().testFlag(Qt::ControlModifier) && isEndKey)
        {
            this->clearFocus();
            return;
        }
        QLineEdit::keyPressEvent(event);
    }
};

}  // namespace

SplitInput::SplitInput(Split *_chatWidget, bool enableInlineReplying)
    : SplitInput(_chatWidget, _chatWidget, _chatWidget->view_,
                 enableInlineReplying)
{
}

SplitInput::SplitInput(QWidget *parent, Split *_chatWidget,
                       ChannelView *_channelView, bool enableInlineReplying)
    : BaseWidget(parent)
    , split_(_chatWidget)
    , channelView_(_channelView)
    , enableInlineReplying_(enableInlineReplying)
    , raidStatusProgressAnimation_(this)
    , backgroundColorAnimation(this, "backgroundColor"_ba)
{
    this->installEventFilter(this);
    this->initLayout();
    this->raidStatusProgressAnimation_.setTargetObject(
        this->ui_.raidStatusProgress);
    this->raidStatusProgressAnimation_.setPropertyName("value"_ba);
    this->raidStatusProgressAnimation_.setEasingCurve(QEasingCurve::Linear);
    this->raidStatusProgressAnimation_.setDuration(
        RAID_STATUS_PROGRESS_TICK_MS);
    this->nukePreviewTimer_.setSingleShot(true);
    this->nukePreviewTimer_.setInterval(80);
    QObject::connect(&this->nukePreviewTimer_, &QTimer::timeout, this,
                     &SplitInput::applyNukePreview);
    this->outgoingTranslationPreviewTimer_.setSingleShot(true);
    this->outgoingTranslationPreviewTimer_.setInterval(
        OUTGOING_TRANSLATION_DEBOUNCE_MS);
    QObject::connect(&this->outgoingTranslationPreviewTimer_, &QTimer::timeout,
                     this, &SplitInput::applyOutgoingTranslationPreview);
    this->raidStatusTimer_.setSingleShot(false);
    this->raidStatusTimer_.setInterval(RAID_STATUS_PROGRESS_TICK_MS);
    QObject::connect(&this->raidStatusTimer_, &QTimer::timeout, this,
                     &SplitInput::updateRaidStatus);
    this->ownRestrictionTimer_.setInterval(1000);
    QObject::connect(&this->ownRestrictionTimer_, &QTimer::timeout, this,
                     &SplitInput::updateOwnRestriction);

    // The textEdit's signal will be destroyed before this SplitInput is
    // destroyed, so we can safely ignore this signal's connection.
    std::ignore = this->ui_.textEdit->imagePasted.connect(
        [this](const QMimeData *source) {
            this->handleImagePaste(source);
        });

    // NOLINTNEXTLINE(cppcoreguidelines-prefer-member-initializer)
    auto *spellChecker = getApp()->getSpellChecker();
    this->inputHighlighter = new InputHighlighter(*spellChecker, this);
    // A click on the slow mode countdown takes the queued message back.
    this->signalHolder_.managedConnect(this->ui_.textEdit->sideBadgeClicked,
                                       [this] {
                                           this->cancelQueuedMessage();
                                       });
    this->ui_.textEdit->paintOverlay = [this](QPainter &painter) {
        this->inputHighlighter->paintEmotes(painter, *this->ui_.textEdit);
        this->inputHighlighter->paintWhisperChip(painter, *this->ui_.textEdit);
    };
    // Emote images arrive later than the text: lay the line out again then.
    this->signalHolder_.managedConnect(
        getApp()->getWindows()->layoutRequested, [this](Channel *) {
            if (this->inputHighlighter->takePendingSizes())
            {
                this->inputHighlighter->rehighlight();
            }
            if (this->inputHighlighter->showsEmotes())
            {
                this->ui_.textEdit->viewport()->update();
            }
        });
    this->signalHolder_.managedConnect(
        getApp()->getWindows()->gifRepaintRequested, [this] {
            if (this->ui_.textEdit->isVisible() &&
                this->inputHighlighter->advanceEmoteAnimation())
            {
                this->ui_.textEdit->viewport()->update();
            }
        });
    getSettings()->showEmotesInInput.connect(
        [this](const auto &, auto) {
            this->checkSpellingChanged();
        },
        this->managedConnections_, false);
    this->updateChannel();

    this->signalHolder_.managedConnect(this->split_->channelChanged, [this] {
        this->updateChannel();
    });

    getSettings()->enablePredictions.connect(
        [this](const auto &, auto) {
            this->bindChannelPoints(dynamic_cast<TwitchChannel *>(
                this->split_->getSelectedChannel().get()));
        },
        this->managedConnections_);
    getSettings()->showPredictionButton.connect(
        [this](const auto &, auto) {
            this->bindChannelPoints(dynamic_cast<TwitchChannel *>(
                this->split_->getSelectedChannel().get()));
        },
        this->managedConnections_);
    getSettings()->enablePolls.connect(
        [this](const auto &, auto) {
            this->bindChannelPoints(dynamic_cast<TwitchChannel *>(
                this->split_->getSelectedChannel().get()));
        },
        this->managedConnections_);
    getSettings()->showPollButton.connect(
        [this](const auto &, auto) {
            this->bindChannelPoints(dynamic_cast<TwitchChannel *>(
                this->split_->getSelectedChannel().get()));
        },
        this->managedConnections_);
    getSettings()->showSelectBadgeButton.connect(
        [this](const auto &, auto) {
            this->bindChannelPoints(dynamic_cast<TwitchChannel *>(
                this->split_->getSelectedChannel().get()));
        },
        this->managedConnections_);
    getSettings()->enableChannelPointsDisplay.connect(
        [this](const auto &, auto) {
            this->bindChannelPoints(dynamic_cast<TwitchChannel *>(
                this->split_->getSelectedChannel().get()));
        },
        this->managedConnections_);
    getSettings()->openRewardsWithChannelPointsClick.connect(
        [this](const auto &, auto) {
            this->bindChannelPoints(dynamic_cast<TwitchChannel *>(
                this->split_->getSelectedChannel().get()));
        },
        this->managedConnections_);
    getSettings()->customPinAuthToken.connect(
        [this](const QString &token, auto) {
            if (token.trimmed().isEmpty())
            {
                return;
            }

            if (dynamic_cast<TwitchChannel *>(
                    this->split_->getSelectedChannel().get()) != nullptr)
            {
                this->split_->scheduleDeferredTwitchRefresh(true);
            }
        },
        this->managedConnections_);
    getSettings()->moltorinoAuthAccounts.connect(
        [this](const QString &, auto) {
            if (dynamic_cast<TwitchChannel *>(
                    this->split_->getSelectedChannel().get()) != nullptr)
            {
                this->split_->scheduleDeferredTwitchRefresh(true);
            }
        },
        this->managedConnections_);
    getSettings()->hideEmojiButton.connect(
        [this](const auto &, auto) {
            this->updateEmoteButton();
        },
        this->managedConnections_);
    getSettings()->nukePreviewEnabled.connect(
        [this](const auto &, auto) {
            this->updateNukePreview(this->ui_.textEdit->toPlainText());
        },
        this->managedConnections_);
    getSettings()->showRaidStatusAboveInput.connect(
        [this](const auto &, auto) {
            this->updateRaidStatus();
        },
        this->managedConnections_);
    getSettings()->showCommandSuggestions.connect(
        [this](const bool enabled, auto) {
            if (enabled)
            {
                this->updateCompletionPopup();
            }
            else
            {
                this->resetCommandCompletionSession();
                this->ui_.textEdit->setGhostText({});
            }
        },
        this->managedConnections_);
    const auto refreshCommandHints = [this] {
        this->commandHintKey_.clear();
        this->resolvedCommandHint_.reset();
        this->resolvedSupibotDescription_.clear();
        this->updateCompletionPopup();
    };
    getSettings()->includePotatCommands.connect(refreshCommandHints,
                                                this->managedConnections_);
    getSettings()->showPotatCommandAliases.connect(refreshCommandHints,
                                                   this->managedConnections_);
    getSettings()->showPotatUnprefixedCommands.connect(
        refreshCommandHints, this->managedConnections_);
    getSettings()->includeSupibotCommands.connect(refreshCommandHints,
                                                  this->managedConnections_);
    getSettings()->showSupibotCommandAliases.connect(refreshCommandHints,
                                                     this->managedConnections_);
    if (auto *potat = getApp()->getPotatCommands())
    {
        this->managedConnections_.managedConnect(potat->commandsUpdated,
                                                 refreshCommandHints);
    }
    if (auto *supibot = getApp()->getSupibotCommands())
    {
        this->managedConnections_.managedConnect(supibot->commandsUpdated,
                                                 refreshCommandHints);
    }
    getSettings()->showOutgoingTranslationButton.connect(
        [this](const bool &, auto) {
            this->updateOutgoingTranslationButton();
            this->updateActionRowCompactness();
        },
        this->managedConnections_);
    getSettings()->outgoingTranslationMode.connect(
        [this](const QString &, auto) {
            this->updateOutgoingTranslationButton();
            this->updateOutgoingTranslationPreview();
        },
        this->managedConnections_);
    getSettings()->outgoingTranslationTargetLanguage.connect(
        [this](const QString &, auto) {
            this->outgoingTranslationPreviewSource_.clear();
            this->updateOutgoingTranslationButton();
            this->updateOutgoingTranslationPreview();
        },
        this->managedConnections_);

    getSettings()->enableSpellChecking.connect(
        [this] {
            this->checkSpellingChanged();
        },
        this->signalHolder_);

    // the pasted picture, its link and a delete button, over the chat's bottom
    if (auto *uploader = getApp()->getImageUploader();
        uploader != nullptr && this->channelView_ != nullptr)
    {
        auto *uploadPreview = new UploadPreview(
            this->channelView_, this->ui_.textEdit,
            [this](const QString &text) {
                this->split_->getChannel()->addSystemMessage(text);
            });
        this->signalHolder_.managedConnect(
            uploader->updated,
            [this, uploadPreview](const ImageUploadUpdate &update) {
                if (update.textEdit == this->ui_.textEdit)
                {
                    uploadPreview->apply(update);
                }
            });
    }

    // misc
    this->installTextEditEvents();
    this->addShortcuts();
    // The textEdit's signal will be destroyed before this SplitInput is
    // destroyed, so we can safely ignore this signal's connection.
    std::ignore = this->ui_.textEdit->focusLost.connect([this] {
        this->hideCompletionPopup();
        this->resetCommandCompletionSession();
    });
    this->scaleChangedEvent(this->scale());
    this->signalHolder_.managedConnect(getApp()->getHotkeys()->onItemsUpdated,
                                       [this]() {
                                           this->clearShortcuts();
                                           this->addShortcuts();
                                       });

    QEasingCurve curve;
    curve.setCustomType(highlightEasingFunction);
    this->backgroundColorAnimation.setDuration(500);
    this->backgroundColorAnimation.setEasingCurve(curve);
}

void SplitInput::handleImagePaste(const QMimeData *source)
{
    auto channel = this->split_->getChannel();
    if (!getSettings()->imageUploaderEnabled)
    {
        return;
    }

    QPointer<ResizingTextEdit> edit = this->ui_.textEdit;
    auto confirm = [edit](const std::queue<RawImageData> &images) {
        if (!getSettings()->askOnImageUpload.getValue())
            return true;
        QStringList names;
        for (auto pending = images; !pending.empty(); pending.pop())
        {
            const auto &image = pending.front();
            names.append(image.filePath.isEmpty()
                             ? uiText("Clipboard image (%1)").arg(image.format)
                             : QFileInfo(image.filePath).fileName());
        }
        QMessageBox msgBox(edit->window());
        msgBox.setWindowTitle(uiText("Chatterino Noctis"));
        msgBox.setTextFormat(Qt::PlainText);
        msgBox.setText(uiText("Image upload"));
        msgBox.setInformativeText(
            uiText("Upload %1 image(s) to the external service?").arg(names.size()) +
            QStringLiteral("\n") + names.join(u'\n'));
        auto *cancel = msgBox.addButton(QMessageBox::Cancel);
        auto *yes = msgBox.addButton(QMessageBox::Yes);
        auto *yesDontAskAgain =
            msgBox.addButton(uiText("Yes, don't ask again"), QMessageBox::YesRole);

        msgBox.setDefaultButton(QMessageBox::Yes);

        msgBox.exec();

        auto *clickedButton = msgBox.clickedButton();
        if (clickedButton == yesDontAskAgain)
        {
            getSettings()->askOnImageUpload.setValue(false);
        }
        else if (clickedButton == yes)
        {
            // Continue with image upload
        }
        else if (clickedButton == cancel)
        {
            // Not continuing with image upload
            return false;
        }
        else
        {
            // An unknown "button" was pressed - handle it as if cancel was pressed
            // cancel is already handled as the "escape" option, so this should never happen
            qCWarning(chatterinoImageuploader)
                << "Unhandled button pressed:" << clickedButton;
            return false;
        }
        return true;
    };
    getApp()->getImageUploader()->paste(source, channel, edit, std::move(confirm));
}

void SplitInput::initLayout()
{
    auto *app = getApp();
    LayoutCreator<SplitInput> layoutCreator(this);

    auto layout =
        layoutCreator.setLayoutType<QVBoxLayout>().withoutMargin().assign(
            &this->ui_.vbox);
    layout->setSpacing(0);
    this->applyOuterMargin();

    // backwards ui
    {
        auto wrap =
            layout.emplace<QWidget>().assign(&this->ui_.historySearchWrap);
        wrap->setVisible(false);
        wrap->setAutoFillBackground(true);
        auto palette = wrap->palette();
        palette.setColor(QPalette::Base, Qt::transparent);
        palette.setColor(QPalette::Window, getTheme()->splits.input.background);
        wrap->setPalette(palette);

        auto backLayout = wrap.setLayoutType<QHBoxLayout>().withoutMargin();

        backLayout->addSpacing(5);
        auto input = backLayout.emplace<BackwardsSearchLineEdit>().assign(
            &this->ui_.historySearchInput);
        input->setFrame(false);
        input->setPlaceholderText(uiText("Search input history..."));
        input->setFocusPolicy(Qt::ClickFocus);
        QObject::connect(input.getElement(), &QLineEdit::textChanged, this,
                         [this](const QString &text) {
                             if (this->inHistorySearch)
                             {
                                 this->historySearchQuery = text;
                                 this->refreshHistorySearch(
                                     this->lastHistorySearchBackwards,
                                     this->lastHistorySearchLoop);
                             }
                         });
        QObject::connect(input.getElement(),
                         &BackwardsSearchLineEdit::onFocusOut, this,
                         &SplitInput::stopHistorySearchIfNecessary);
        backLayout->setStretch(0, 1);
        backLayout->addSpacing(5);

        auto label =
            backLayout.emplace<QLabel>().assign(&this->ui_.historySearchLabel);
        label->setFrameStyle(QFrame::NoFrame);
        backLayout->addSpacing(5);
    }

    // reply label stuff
    auto replyWrapper =
        layout.emplace<QWidget>().assign(&this->ui_.replyWrapper);
    replyWrapper->setContentsMargins(0, 0, 1, 1);

    auto replyVbox =
        replyWrapper.setLayoutType<QVBoxLayout>().withoutMargin().assign(
            &this->ui_.replyVbox);
    replyVbox->setSpacing(1);

    auto replyHbox =
        replyVbox.emplace<QHBoxLayout>().assign(&this->ui_.replyHbox);

    auto *messageVbox = new QVBoxLayout;
    this->ui_.replyMessage = new MessageView();
    messageVbox->addWidget(this->ui_.replyMessage, 0, Qt::AlignLeft);
    messageVbox->setContentsMargins(10, 0, 0, 0);
    replyVbox->addLayout(messageVbox, 0);

    auto replyLabel = replyHbox.emplace<QLabel>().assign(&this->ui_.replyLabel);
    replyLabel->setAlignment(Qt::AlignLeft);
    replyLabel->setFont(
        app->getFonts()->getFont(FontStyle::ChatMedium, this->scale()));

    replyHbox->addStretch(1);

    auto replyCancelButton = replyHbox
                                 .emplace<SvgButton>(
                                     SvgButton::Src{
                                         .dark = ":/buttons/cancel.svg",
                                         .light = ":/buttons/cancelDark.svg",
                                     },
                                     nullptr, QSize{4, 0})
                                 .assign(&this->ui_.cancelReplyButton);

    replyCancelButton->hide();
    replyLabel->hide();

    auto raidStatusWidget =
        layout.emplace<QWidget>().assign(&this->ui_.raidStatusWidget);
    raidStatusWidget->setObjectName("raidStatusWidget");
    raidStatusWidget->setAttribute(Qt::WA_StyledBackground, true);
    raidStatusWidget->setContentsMargins(0, 0, 0, 0);
    auto raidStatusLayout =
        raidStatusWidget.setLayoutType<QVBoxLayout>().withoutMargin().assign(
            &this->ui_.raidStatusLayout);
    raidStatusLayout->setSpacing(0);
    // avatar · "Raid to <name> · N viewers" · countdown
    {
        auto *row = new QWidget;
        auto *rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(8, 3, 8, 3);
        rowLayout->setSpacing(7);
        auto *avatar = new QLabel;
        avatar->setObjectName("raidStatusAvatar");
        avatar->setFixedSize(20, 20);
        rowLayout->addWidget(avatar);
        this->ui_.raidStatusLabel = new QLabel;
        this->ui_.raidStatusLabel->setObjectName("raidStatusLabel");
        this->ui_.raidStatusLabel->setTextFormat(Qt::RichText);
        this->ui_.raidStatusLabel->setAlignment(Qt::AlignLeft |
                                                Qt::AlignVCenter);
        rowLayout->addWidget(this->ui_.raidStatusLabel, 1);
        auto *time = new QLabel;
        time->setObjectName("raidStatusTime");
        rowLayout->addWidget(time);
        raidStatusLayout->addWidget(row);
    }
    auto raidProgress = raidStatusLayout.emplace<QProgressBar>().assign(
        &this->ui_.raidStatusProgress);
    raidProgress->setObjectName("raidStatusProgress");
    raidProgress->setRange(0, RAID_STATUS_PROGRESS_RANGE);
    raidProgress->setTextVisible(false);
    raidProgress->setFixedHeight(std::max(2, int(2 * this->scale())));
    raidStatusWidget->hide();

    auto nukePreviewLabel =
        layout.emplace<QLabel>().assign(&this->ui_.nukePreviewLabel);
    nukePreviewLabel->setContentsMargins(6, 1, 6, 1);
    nukePreviewLabel->setStyleSheet(
        "color: #ffb3b3; background: rgba(90, 20, 20, 0.32);");
    nukePreviewLabel->hide();

    auto commandCompletionWidget =
        layout.emplace<QWidget>().assign(&this->ui_.commandCompletionWidget);
    commandCompletionWidget->setObjectName("commandCompletionWidget");
    commandCompletionWidget->setAttribute(Qt::WA_StyledBackground, true);
    commandCompletionWidget->setContentsMargins(0, 0, 0, 0);
    commandCompletionWidget->installEventFilter(this);
    auto commandCompletionLayout =
        commandCompletionWidget.setLayoutType<QVBoxLayout>()
            .withoutMargin()
            .assign(&this->ui_.commandCompletionLayout);
    commandCompletionLayout->setSpacing(0);
    commandCompletionLayout->setContentsMargins(2, 1, 2, 1);
    for (size_t i = 0; i < this->ui_.commandCompletionRows.size(); ++i)
    {
        auto row = commandCompletionLayout.emplace<CommandCompletionRow>().assign(
            &this->ui_.commandCompletionRows[i]);
        row->setObjectName("commandCompletionRow");
        row->setTextFormat(Qt::PlainText);
        row->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        row->setContentsMargins(7, 0, 7, 0);
        row->setCursor(Qt::PointingHandCursor);
        row->setProperty("commandCompletionRow", int(i));
        row->installEventFilter(this);
    }
    commandCompletionWidget->hide();

    auto translationPreviewWidget =
        layout.emplace<QWidget>().assign(&this->ui_.translationPreviewWidget);
    translationPreviewWidget->setObjectName("translationPreviewWidget");
    translationPreviewWidget->setAttribute(Qt::WA_StyledBackground, true);
    translationPreviewWidget->setContentsMargins(0, 0, 0, 0);
    auto translationPreviewLayout =
        translationPreviewWidget.setLayoutType<QHBoxLayout>().withoutMargin();
    translationPreviewLayout->setContentsMargins(6, 1, 6, 1);
    translationPreviewLayout.emplace<QLabel>().assign(
        &this->ui_.translationPreviewLabel);
    this->ui_.translationPreviewLabel->setObjectName("translationPreviewLabel");
    this->ui_.translationPreviewLabel->setTextFormat(Qt::PlainText);
    this->ui_.translationPreviewLabel->setAlignment(Qt::AlignLeft |
                                                    Qt::AlignVCenter);
    this->ui_.translationPreviewLabel->setWordWrap(false);
    this->ui_.translationPreviewLabel->setMinimumWidth(0);
    this->ui_.translationPreviewLabel->setSizePolicy(QSizePolicy::Ignored,
                                                     QSizePolicy::Fixed);
    translationPreviewWidget->hide();

#if MOLTORINO_ENABLE_CHANNEL_POINT_REWARDS
    auto rewardPromptWidget = layout.emplace<QWidget>().assign(
        &this->ui_.channelPointRewardPromptWidget);
    rewardPromptWidget->setObjectName("channelPointRewardPromptWidget");
    rewardPromptWidget->setAttribute(Qt::WA_StyledBackground, true);
    auto rewardPromptLayout =
        rewardPromptWidget.setLayoutType<QHBoxLayout>().withoutMargin();
    rewardPromptLayout->setContentsMargins(10, 5, 8, 5);
    rewardPromptLayout->setSpacing(8);
    rewardPromptLayout.emplace<QLabel>().assign(
        &this->ui_.channelPointRewardPromptIcon);
    this->ui_.channelPointRewardPromptIcon->setObjectName("channelPointRewardPromptIcon");
    this->ui_.channelPointRewardPromptIcon->setText(QStringLiteral("◆"));
    this->ui_.channelPointRewardPromptIcon->setAlignment(Qt::AlignCenter);
    rewardPromptLayout.emplace<QLabel>().assign(
        &this->ui_.channelPointRewardPromptTitle);
    this->ui_.channelPointRewardPromptTitle->setObjectName(
        "channelPointRewardPromptTitle");
    this->ui_.channelPointRewardPromptTitle->setTextFormat(Qt::PlainText);
    this->ui_.channelPointRewardPromptTitle->setAlignment(Qt::AlignLeft |
                                                          Qt::AlignVCenter);
    this->ui_.channelPointRewardPromptTitle->setWordWrap(true);
    this->ui_.channelPointRewardPromptTitle->setMinimumWidth(0);
    this->ui_.channelPointRewardPromptTitle->setSizePolicy(
        QSizePolicy::Expanding, QSizePolicy::Preferred);
    rewardPromptLayout->setStretch(1, 1);
    rewardPromptLayout.emplace<QPushButton>().assign(
        &this->ui_.channelPointRewardPromptCancel);
    auto *cancelReward = this->ui_.channelPointRewardPromptCancel;
    cancelReward->setObjectName("channelPointRewardPromptCancel");
    cancelReward->setText(QStringLiteral("×"));
    cancelReward->setToolTip(uiText("Cancel reward (Esc)"));
    cancelReward->setAccessibleName(uiText("Cancel reward (Esc)"));
    cancelReward->setCursor(Qt::PointingHandCursor);
    cancelReward->setFocusPolicy(Qt::NoFocus);
    QObject::connect(cancelReward, &QPushButton::clicked, this, [this] {
        this->hideChannelPointRewardPrompt();
    });
    rewardPromptWidget->hide();
#endif

    auto inputWrapper =
        layout.emplace<QWidget>().assign(&this->ui_.inputWrapper);
    inputWrapper->setContentsMargins(1, 1, 1, 1);

    auto hboxLayout =
        inputWrapper.setLayoutType<QHBoxLayout>().withoutMargin().assign(
            &this->ui_.inputHbox);

    auto textEdit =
        hboxLayout.emplace<ResizingTextEdit>().assign(&this->ui_.textEdit);
    connect(textEdit.getElement(), &ResizingTextEdit::textChanged, this,
            &SplitInput::editTextChanged);
    textEdit->setFrameStyle(QFrame::NoFrame);
    // a little taller than the text, like Chatterino+'s input
    textEdit->setVerticalPadding(0.15);
    this->ui_.inputHbox->setStretch(0, 1);

    auto *shortcutFilter = new CmdDeleteKeyFilter(this);
    textEdit->installEventFilter(shortcutFilter);
    textEdit->installEventFilter(this);
    textEdit->viewport()->installEventFilter(this);

    hboxLayout.emplace<LabelButton>("SEND").assign(&this->ui_.sendButton);
    this->ui_.sendButton->setObjectName("chatSendButton");
    this->ui_.sendButton->hide();

    QObject::connect(this->ui_.sendButton, &Button::leftClicked, [this] {
        std::vector<QString> arguments;
        this->handleSendMessage(arguments);
    });

    getSettings()->showSendButton.connect(
        [this](const bool value, auto) {
            if (value)
            {
                this->ui_.sendButton->show();
            }
            else
            {
                this->ui_.sendButton->hide();
            }
        },
        this->managedConnections_);

    auto box = hboxLayout.emplace<QVBoxLayout>().withoutMargin();
    box->setSpacing(0);
    {
        this->ui_.textEditLength = new QLabel();
        this->ui_.textEditLength->setObjectName(QStringLiteral("chatMessageLength"));
        this->ui_.textEditLength->setAlignment(Qt::AlignRight);
        makeInputActionLabelCompressible(this->ui_.textEditLength);
        this->ui_.textEditLength->hide();

        this->ui_.sendWaitStatus = new QLabel();
        this->ui_.sendWaitStatus->setAlignment(Qt::AlignRight |
                                               Qt::AlignBottom);
        makeInputActionLabelCompressible(this->ui_.sendWaitStatus);
        this->ui_.sendWaitStatus->setHidden(true);

        this->ui_.channelPointsLabel = new ChannelPointsLabel();
        this->ui_.channelPointsLabel->setObjectName("NoctisChannelPointsBalance");
        this->ui_.channelPointsLabel->setAlignment(Qt::AlignRight |
                                                   Qt::AlignBottom);
        makeInputActionLabelSticky(this->ui_.channelPointsLabel);
        this->ui_.channelPointsLabel->setToolTip(channelPointsIdleToolTip());
        this->ui_.channelPointsLabel->setCursor(Qt::PointingHandCursor);
        this->ui_.channelPointsLabel->installEventFilter(this);
        this->ui_.channelPointsLabel->hide();

        this->ui_.chatModesButton = new InputActionButton(":/buttons/chatModes.svg");
        this->ui_.chatModesButton->setObjectName("NoctisChatModesButton");
        this->ui_.chatModesButton->setToolTip(uiText("Chat modes"));
        this->ui_.chatModesButton->setAccessibleName(uiText("Chat modes"));
        this->ui_.chatModesButton->hide();

        this->ui_.predictionButton = new InputActionButton(":/buttons/noctis-prediction.svg");
        this->ui_.predictionButton->setObjectName("NoctisPredictionButton");
        this->ui_.predictionButton->setToolTip(uiText("Create prediction"));
        this->ui_.predictionButton->hide();

        this->ui_.pollButton = new InputActionButton(":/buttons/noctis-poll.svg");
        this->ui_.pollButton->setToolTip(uiText("Open poll"));
        this->ui_.pollButton->hide();

        this->ui_.badgeButton = new InputActionButton(":/buttons/noctis-badge.svg");
        this->ui_.badgeButton->setToolTip(uiText("Select badge"));
        this->ui_.badgeButton->hide();

        this->ui_.outgoingTranslateButton = new SvgButton(
            {
                .dark = ":/buttons/translate-darkMode.svg",
                .light = ":/buttons/translate-lightMode.svg",
            },
            nullptr, QSize{2, 1});
        this->ui_.outgoingTranslateButton->setToolTip(uiText("Outgoing translation"));
        this->ui_.outgoingTranslateButton->hide();

        this->ui_.emoteButton = new InputActionButton(":/buttons/noctis-emote.svg");

        box->addStretch(1);

        auto *buttonsRow = new QHBoxLayout();
        this->ui_.buttonsRow = buttonsRow;
        buttonsRow->setContentsMargins(0, 0, 0, 0);
        buttonsRow->setSpacing(0);
        // Keep the optional character count in the action row. Typing the
        // first character must not add a new row above the controls.
        buttonsRow->addWidget(this->ui_.textEditLength, 0, Qt::AlignBottom);
        buttonsRow->addWidget(this->ui_.sendWaitStatus, 0, Qt::AlignBottom);
        buttonsRow->addWidget(this->ui_.channelPointsLabel, 0, Qt::AlignBottom);
        buttonsRow->addWidget(this->ui_.chatModesButton, 0, Qt::AlignBottom);
        buttonsRow->addWidget(this->ui_.predictionButton, 0, Qt::AlignBottom);
        buttonsRow->addWidget(this->ui_.pollButton, 0, Qt::AlignBottom);
        buttonsRow->addWidget(this->ui_.badgeButton, 0, Qt::AlignBottom);
        buttonsRow->addWidget(this->ui_.outgoingTranslateButton, 0,
                              Qt::AlignBottom);
        buttonsRow->addWidget(this->ui_.emoteButton, 0, Qt::AlignBottom);
        box->addLayout(buttonsRow);
    }

    // ---- misc

    // set edit font
    this->ui_.textEdit->setFont(
        app->getFonts()->getFont(FontStyle::ChatMedium, this->scale()));
    QObject::connect(this->ui_.textEdit, &QTextEdit::cursorPositionChanged,
                     this, &SplitInput::onCursorPositionChanged);
    QObject::connect(this->ui_.textEdit, &QTextEdit::textChanged, this,
                     &SplitInput::onTextChanged);

    this->managedConnections_.managedConnect(app->getFonts()->fontChanged,
                                             [this] {
                                                 this->updateFonts();
                                             });

    // open emote popup
    QObject::connect(this->ui_.emoteButton, &Button::leftClicked, [this] {
        this->openEmotePopup();
    });
    QObject::connect(this->ui_.outgoingTranslateButton, &Button::leftClicked,
                     [this] {
                         this->openOutgoingTranslationMenu();
                     });

    QObject::connect(this->ui_.chatModesButton, &Button::leftClicked, this, [this] {
        this->split_->header_->showChatModesDialog();
    });

    // open prediction dialog (mod/broadcaster only)
    QObject::connect(this->ui_.predictionButton, &Button::leftClicked, [this] {
        auto *channel = dynamic_cast<TwitchChannel *>(
            this->split_->getSelectedChannel().get());
        if (!channel)
        {
            return;
        }
        PredictionDialog::showDialog(channel, this->split_);
    });
    QObject::connect(this->ui_.pollButton, &Button::leftClicked, [this] {
        auto *channel = dynamic_cast<TwitchChannel *>(
            this->split_->getSelectedChannel().get());
        if (!channel)
        {
            return;
        }
        PollDialog::showDialog(channel, this->split_);
    });

    QObject::connect(this->ui_.badgeButton, &Button::leftClicked, [this] {
        auto *channel = dynamic_cast<TwitchChannel *>(
            this->split_->getSelectedChannel().get());
        if (!channel)
            return;
        TwitchBadgePickerDialog::showDialog(channel, this->split_);
    });

    // clear input and remove reply thread
    QObject::connect(this->ui_.cancelReplyButton, &Button::leftClicked, [this] {
        this->setReply(nullptr, {});
    });

    // Forward selection change signal
    QObject::connect(this->ui_.textEdit, &QTextEdit::copyAvailable,
                     [this](bool available) {
                         if (available)
                         {
                             this->selectionChanged.invoke();
                         }
                     });

    // textEditLength visibility
    getSettings()->showMessageLength.connect(
        [this](const bool &value, auto) {
            // this->ui_.textEditLength->setHidden(!value);
            this->editTextChanged();
        },
        this->managedConnections_);

    // sendWaitStatus visibility
    getSettings()->showSendWaitTimer.connect(
        [this](bool value, const auto &) {
            this->sendWaitStatusWanted_ =
                value && !this->ui_.sendWaitStatus->text().isEmpty();
            this->updateActionRowCompactness();
        },
        this->managedConnections_);
}

void SplitInput::triggerSelfMessageReceived()
{
    if (this->backgroundColorAnimation.state() != QPropertyAnimation::Stopped)
    {
        this->backgroundColorAnimation.stop();
    }
    this->backgroundColorAnimation.setDirection(QPropertyAnimation::Forward);
    this->backgroundColorAnimation.start();
}

QSize SplitInput::minimumSizeHint() const
{
    auto hint = QWidget::minimumSizeHint();
    if (this->ui_.textEdit == nullptr || this->ui_.inputWrapper == nullptr)
    {
        return hint;
    }

    const auto wrapperMargins = this->ui_.inputWrapper->contentsMargins();
    const auto outerMargins = this->ui_.vbox != nullptr
                                  ? this->ui_.vbox->contentsMargins()
                                  : QMargins{};
    const int textWidth = std::max(36, int(std::round(44 * this->scale())));
    const int emoteWidth = getSettings()->hideEmojiButton
                               ? 0
                               : compactWidgetWidth(this->ui_.emoteButton);
    const int translateWidth = 0;
    const int sendWidth =
        this->ui_.sendButton != nullptr && this->ui_.sendButton->isVisible()
            ? compactWidgetWidth(this->ui_.sendButton)
            : 0;
    const int compactWidth = textWidth + emoteWidth + translateWidth +
                             sendWidth + wrapperMargins.left() +
                             wrapperMargins.right() + outerMargins.left() +
                             outerMargins.right() + 2;

    hint.setWidth(compactWidth);
    return hint;
}

void SplitInput::scaleChangedEvent(float scale)
{
    // update the icon size of the buttons
    this->updateEmoteButton();
    this->updateCancelReplyButton();

    // set maximum height
    if (!this->hidden)
    {
        this->setMaximumHeight(this->scaledMaxHeight());
        if (this->replyTarget_ != nullptr)
        {
            this->ui_.vbox->setSpacing(this->marginForTheme());
        }
    }
    this->applyOuterMargin();
    this->updateFonts();
    this->relayoutParentWidgets();
}

void SplitInput::relayoutParentWidgets()
{
    if (auto *layout = this->layout())
    {
        layout->invalidate();
        layout->activate();
    }

    this->updateGeometry();

    if (auto *parent = this->parentWidget())
    {
        if (auto *lay = parent->layout())
        {
            lay->invalidate();
        }
        parent->updateGeometry();
    }
}

void SplitInput::themeChangedEvent()
{
    const auto blend = [](QColor from, QColor to, qreal weight) {
        return QColor::fromRgbF(from.redF() + (to.redF() - from.redF()) * weight,
                                from.greenF() + (to.greenF() - from.greenF()) * weight,
                                from.blueF() + (to.blueF() - from.blueF()) * weight);
    };

    auto iconColor = this->theme->splits.input.text;
    iconColor.setAlphaF(0.64F);
    for (auto *button : {this->ui_.chatModesButton, this->ui_.predictionButton, this->ui_.pollButton,
                         this->ui_.badgeButton, this->ui_.emoteButton})
    {
        button->setColor(iconColor);
    }
    {
        QPalette palette;
        palette.setColor(QPalette::WindowText, this->theme->splits.input.text);
        this->ui_.textEditLength->setPalette(palette);

        QPalette pointsPalette = palette;
        auto channelPointsColor = this->theme->splits.input.text;
        channelPointsColor.setAlphaF(0.72F);
        pointsPalette.setColor(QPalette::WindowText, channelPointsColor);
        this->ui_.sendWaitStatus->setPalette(pointsPalette);
        const auto base = this->theme->splits.input.background;
        const auto accent = this->theme->accent;
        pointsPalette.setColor(QPalette::Window, blend(base, accent, .10));
        pointsPalette.setColor(QPalette::Mid, blend(base, accent, .24));
        pointsPalette.setColor(QPalette::Highlight, blend(base, accent, .17));
        pointsPalette.setColor(QPalette::WindowText,
                               blend(this->theme->splits.input.text, accent, .36));
        this->ui_.channelPointsLabel->setPalette(pointsPalette);
    }

    {
        QPalette palette = this->ui_.historySearchWrap->palette();
        palette.setColor(QPalette::Window, getTheme()->splits.input.background);
        if (!this->historySearchFailed)
        {
            palette.setColor(QPalette::Text, getTheme()->splits.input.text);
            palette.setColor(QPalette::WindowText,
                             getTheme()->splits.input.text);
        }
        this->ui_.historySearchWrap->setPalette(palette);
    }

    // Theme changed, reset current background color
    this->setBackgroundColor(this->theme->splits.input.background);
    this->backgroundColorAnimation.setStartValue(
        this->theme->splits.input.backgroundPulse);
    this->backgroundColorAnimation.setEndValue(
        this->theme->splits.input.background);
    this->backgroundColorAnimation.stop();
    this->updateTextEditPalette();

    if (this->theme->isLightTheme())
    {
        setStyleIfChanged(this->ui_.replyLabel, "color: #333");
        setStyleIfChanged(
            this->ui_.raidStatusWidget,
            QStringLiteral(
                "QWidget#raidStatusWidget { background: #f1edf8; border: 0; "
                "border-left: 3px solid %1; }"
                "QLabel { color: #2b2340; background: transparent; }"
                "QLabel#raidStatusTime { color: #6b6478; }"
                "QProgressBar#raidStatusProgress { border: 0; background: "
                "transparent; margin: 0; padding: 0; }"
                "QProgressBar#raidStatusProgress::chunk { background-color: "
                "%1; border: 0; }")
                .arg(this->theme->accent.name()));
        setStyleIfChanged(this->ui_.nukePreviewLabel,
            "color: #7a1111; background: rgba(255, 70, 70, 0.20);");
        if (this->ui_.translationPreviewWidget != nullptr)
        {
            setStyleIfChanged(this->ui_.translationPreviewWidget,
                "QWidget#translationPreviewWidget { background: rgba(255, "
                "138, 0, 0.13); border-top: 1px solid rgba(255, 138, 0, "
                "0.35); }"
                "QLabel#translationPreviewLabel { color: #6b3300; "
                "background: transparent; }");
        }
    }
    else
    {
        setStyleIfChanged(this->ui_.replyLabel, "color: #ccc");
        // the look of the "While you were away" card
        setStyleIfChanged(this->ui_.raidStatusWidget,
            QStringLiteral(
                "QWidget#raidStatusWidget { background: #221f2b; border: 0; "
                "border-left: 3px solid %1; }"
                "QLabel { color: #e6e3ee; background: transparent; }"
                "QLabel#raidStatusTime { color: #9a96a6; }"
                "QProgressBar#raidStatusProgress { border: 0; background: "
                "transparent; margin: 0; padding: 0; }"
                "QProgressBar#raidStatusProgress::chunk { background-color: "
                "%1; border: 0; }")
                .arg(this->theme->accent.name()));
        setStyleIfChanged(this->ui_.nukePreviewLabel,
            "color: #ffb3b3; background: rgba(90, 20, 20, 0.32);");
        if (this->ui_.translationPreviewWidget != nullptr)
        {
            setStyleIfChanged(this->ui_.translationPreviewWidget,
                "QWidget#translationPreviewWidget { background: rgba(120, "
                "68, 0, 0.78); border-top: 1px solid #ff8a00; }"
                "QLabel#translationPreviewLabel { color: #ffe7c2; "
                "background: transparent; }");
        }
    }

#if MOLTORINO_ENABLE_CHANNEL_POINT_REWARDS
    this->updateRewardPromptStyle();
#endif
    // update vbox
    this->applyOuterMargin();
    if (this->replyTarget_ != nullptr)
    {
        this->ui_.vbox->setSpacing(this->marginForTheme());
    }
    if (auto *suggestions = this->ui_.commandCompletionWidget)
    {
        const auto base = this->theme->splits.input.background;
        const auto accent = this->theme->accent;
        const auto text = this->theme->splits.input.text;
        const auto surface = blend(base, accent, .06);
        setStyleIfChanged(suggestions,
            QStringLiteral("QWidget#commandCompletionWidget { background: %1; "
                           "border: 1px solid %2; border-radius: 6px; }")
                .arg(surface.name(), blend(surface, text, .15).name()));

        auto palette = suggestions->palette();
        palette.setColor(QPalette::WindowText, text);
        palette.setColor(QPalette::PlaceholderText, blend(surface, text, .76));
        palette.setColor(QPalette::Highlight, blend(surface, accent, .24));
        palette.setColor(QPalette::Link, accent);
        suggestions->setPalette(palette);
    }
}

void SplitInput::updateEmoteButton()
{
    auto scale = this->scale();
    auto buttonSize = int(std::round(22 * scale));
    auto labelBottomInset = int(std::round(1 * scale));

    this->ui_.emoteButton->setFixedSize(buttonSize, buttonSize);

    if (this->ui_.buttonsRow)
    {
        this->ui_.buttonsRow->setSpacing(0);
        this->ui_.buttonsRow->setContentsMargins(0, 0,
                                                 int(std::round(2 * scale)), 0);
    }

    if (this->ui_.sendWaitStatus)
    {
        this->ui_.sendWaitStatus->setContentsMargins(
            0, 0, int(std::round(3 * scale)), labelBottomInset);
    }
    if (this->ui_.textEditLength)
    {
        this->ui_.textEditLength->setContentsMargins(
            0, 0, int(std::round(4 * scale)), labelBottomInset);
    }

    if (this->ui_.channelPointsLabel)
    {
        this->ui_.channelPointsLabel->setContentsMargins(
            0, 0, int(std::round(2 * scale)), labelBottomInset);
    }

    if (this->ui_.chatModesButton)
    {
        this->ui_.chatModesButton->setFixedSize(buttonSize, buttonSize);
    }
    if (this->ui_.predictionButton)
    {
        this->ui_.predictionButton->setFixedSize(buttonSize, buttonSize);
    }
    if (this->ui_.pollButton)
    {
        this->ui_.pollButton->setFixedSize(buttonSize, buttonSize);
    }
    if (this->ui_.badgeButton)
    {
        this->ui_.badgeButton->setFixedSize(buttonSize, buttonSize);
    }
    if (this->ui_.outgoingTranslateButton)
    {
        this->ui_.outgoingTranslateButton->setFixedSize(buttonSize, buttonSize);
    }

    this->updateActionRowCompactness();
}

void SplitInput::updateCancelReplyButton()
{
    float scale = this->scale();

    this->ui_.cancelReplyButton->setFixedHeight(int(12 * scale));
    this->ui_.cancelReplyButton->setFixedWidth(int(20 * scale));
}

void SplitInput::updateActionRowCompactness()
{
    if (this->ui_.buttonsRow == nullptr || this->ui_.inputWrapper == nullptr)
    {
        return;
    }

    updateInputActionLabelMinimumWidth(this->ui_.textEditLength);
    updateInputActionLabelMinimumWidth(this->ui_.sendWaitStatus);

    const auto inputWidth = this->ui_.inputWrapper->width();
    const bool hasRealWidth = inputWidth > 0;
    int budget =
        hasRealWidth
            ? inputWidth - std::max(56, int(std::round(92 * this->scale())))
            : std::numeric_limits<int>::max();

    auto tryFit = [&](QWidget *widget, bool wanted) {
        if (!wanted || widget == nullptr)
        {
            return false;
        }
        if (!hasRealWidth)
        {
            return true;
        }

        const auto width = compactWidgetWidth(widget);
        if (width > budget)
        {
            return false;
        }
        budget -= width;
        return true;
    };

    auto setExplicitVisible = [](QWidget *widget, bool visible) {
        if (widget == nullptr || widget->isHidden() == !visible)
        {
            return false;
        }
        widget->setVisible(visible);
        return true;
    };

    const bool showEmoteButton = !getSettings()->hideEmojiButton;
    const bool showTranslateButton = false;
    if (hasRealWidth && this->ui_.sendButton != nullptr &&
        this->ui_.sendButton->isVisible())
    {
        budget -= compactWidgetWidth(this->ui_.sendButton);
    }
    if (hasRealWidth && showEmoteButton)
    {
        budget -= compactWidgetWidth(this->ui_.emoteButton);
    }
    if (hasRealWidth && showTranslateButton)
    {
        budget -= compactWidgetWidth(this->ui_.outgoingTranslateButton);
    }

    auto reserveEvenIfTight = [&](QWidget *widget, bool wanted) {
        if (!wanted || widget == nullptr)
        {
            return false;
        }
        if (hasRealWidth)
        {
            budget -= compactWidgetWidth(widget);
        }
        return true;
    };

    const bool showChannelPoints = reserveEvenIfTight(
        this->ui_.channelPointsLabel, this->channelPointsLabelWanted_);
    const bool showChatModes = tryFit(this->ui_.chatModesButton,
        this->parentWidget() == this->split_ && this->split_ &&
            this->split_->header_->canChangeChatModes());
    const bool showTextLength = tryFit(this->ui_.textEditLength,
        !this->ui_.textEditLength->text().isEmpty());
    const bool showPredictionButton =
        tryFit(this->ui_.predictionButton, this->predictionButtonWanted_);
    const bool showPollButton =
        tryFit(this->ui_.pollButton, this->pollButtonWanted_);
    const bool showBadgeButton =
        tryFit(this->ui_.badgeButton, this->badgeButtonWanted_);
    const bool showSendWaitStatus =
        tryFit(this->ui_.sendWaitStatus, this->sendWaitStatusWanted_);

    bool changed = false;
    changed |= setExplicitVisible(this->ui_.emoteButton, showEmoteButton);
    changed |= setExplicitVisible(this->ui_.outgoingTranslateButton,
                                  showTranslateButton);
    changed |= setExplicitVisible(this->ui_.chatModesButton, showChatModes);
    changed |=
        setExplicitVisible(this->ui_.predictionButton, showPredictionButton);
    changed |= setExplicitVisible(this->ui_.pollButton, showPollButton);
    changed |= setExplicitVisible(this->ui_.badgeButton, showBadgeButton);
    changed |= setExplicitVisible(this->ui_.textEditLength, showTextLength);
    changed |= setExplicitVisible(this->ui_.sendWaitStatus, showSendWaitStatus);
    changed |=
        setExplicitVisible(this->ui_.channelPointsLabel, showChannelPoints);

    if (changed)
    {
        if (auto *layout = this->ui_.inputWrapper->layout())
        {
            layout->invalidate();
        }
        this->ui_.inputWrapper->updateGeometry();
        this->updateGeometry();
    }
}

void SplitInput::openEmotePopup()
{
    if (!this->emotePopup_)
    {
        this->emotePopup_ = new EmotePopup(this);
        this->emotePopup_->setAttribute(Qt::WA_DeleteOnClose);

        // The EmotePopup is closed & destroyed when this is destroyed, meaning it's safe to ignore this connection
        std::ignore =
            this->emotePopup_->linkClicked.connect([this](const Link &link) {
                if (link.type == Link::InsertText)
                {
                    QTextCursor cursor = this->ui_.textEdit->textCursor();
                    QString textToInsert(link.value + " ");

                    // If symbol before cursor isn't space or empty
                    // Then insert space before emote.
                    if (cursor.position() > 0 &&
                        !this->getInputText()[cursor.position() - 1].isSpace())
                    {
                        textToInsert = " " + textToInsert;
                    }
                    this->insertText(textToInsert);
                    this->ui_.textEdit->activateWindow();
                }
            });
    }

    this->emotePopup_->loadChannel(this->split_->getSelectedChannel());
    this->emotePopup_->show();
    this->emotePopup_->raise();
    this->emotePopup_->activateWindow();
}

std::function<void()> SplitInput::rejectedDraft(const ChannelPtr &channel)
{
    const auto sender = getApp()->getAccounts()->twitch.getCurrent()->getUserId();
    // Never hold the window/channel open or replace a new draft. The normal
    // Up history remains available after changing account, channel or reply.
    return [self = QPointer(this), target = std::weak_ptr<Channel>(channel),
            revision = this->inputRevision_, sender, text = this->getInputText(),
            reply = std::weak_ptr<const Message>(this->replyTarget_),
            wasReply = bool(this->replyTarget_)] {
        if (!self || !self->split_ || self->inputRevision_ != revision ||
            !self->getInputText().isEmpty() || self->replyTarget_ ||
            sender != getApp()->getAccounts()->twitch.getCurrent()->getUserId())
            return;
#if MOLTORINO_ENABLE_CHANNEL_POINT_REWARDS
        if (self->channelPointRewardPromptSubmit_)
            return;
#endif
        const auto current = target.lock();
        const auto original = reply.lock();
        if (!current || current != self->split_->getSelectedChannel() ||
            (wasReply && !original))
            return;
        if (original)
            self->setReply(original, current);
        self->setInputText(text);
        self->ui_.textEdit->moveCursor(QTextCursor::End);
    };
}

QString SplitInput::handleSendMessage(const std::vector<QString> &arguments)
{
    const auto inputAt = std::chrono::steady_clock::now();
    ++this->inputRevision_;
#if MOLTORINO_ENABLE_CHANNEL_POINT_REWARDS
    // Reward activation has its own one-shot submit action. Never let its
    // input fall through to the ordinary chat/reply/slow-mode send paths.
    if (this->submitChannelPointRewardPrompt())
    {
        return "";
    }
#endif
    ChannelPtr c;
    if (this->replyTarget_)
    {
        c = this->replyChannel_.lock();
    }
    if (!c)
    {
        c = this->split_->getSelectedChannel();
    }
    if (c == nullptr)
    {
        return "";
    }

    QString message = this->currentOutgoingMessageBody();
    // Consume manual repeat commands before translation, slow mode or IRC.
    if (const auto input = message.trimmed(); input.startsWith(u'!'))
    {
        if (auto *channel = dynamic_cast<TwitchChannel *>(c.get()))
        {
            using Result = repeatcommand::InputResult;
            const auto result = repeatcommand::dispatchInput(
                *channel, input, [split = QPointer<Split>(this->split_),
                                  initial = this->split_->getSelectedChannel().get()] {
                    return split && split->getSelectedChannel().get() == initial;
                });
            switch (result)
            {
                case Result::Unmatched:
                    break;
                case Result::InvalidCount:
                    channel->addSystemMessage(uiText("Enter a repeat count from 1 to %1.").arg(repeatcommand::MaxMessages));
                    return "";
                case Result::Unavailable:
                    channel->addSystemMessage(uiText("Cannot run this command. Check your account, moderator permissions and command settings."));
                    return "";
                case Result::Busy:
                    channel->addSystemMessage(uiText("Wait for the current batch to finish."));
                    return "";
                case Result::Handled:
                    // Keep input history without reporting a chat send or lifting a restriction.
                    if (this->prevMsg_.isEmpty() || !this->prevMsg_.endsWith(message))
                        this->prevMsg_.append(message);
                    this->postMessageSend({}, arguments);
                    return "";
            }
        }
    }
    if (c->getType() == Channel::Type::TwitchWhispers &&
        !this->split_->whisperPeer().isEmpty() &&
        !message.trimmed().isEmpty() && !message.startsWith('/') &&
        (!message.startsWith('.') ||
         getApp()->getCommands()->commandTriggerLen(message) == 0))
    {
        message = "/w " + this->split_->whisperPeer() + " " + message;
    }
    auto openPollDialogCommand = [this, &arguments,
                                  &c](const QString &message) {
        const auto trimmed = message.trimmed();
        if (trimmed.compare("/poll", Qt::CaseInsensitive) != 0 &&
            !trimmed.startsWith("/poll ", Qt::CaseInsensitive))
        {
            return false;
        }
        if (!getSettings()->enablePolls)
        {
            return false;
        }

        auto *channel = dynamic_cast<TwitchChannel *>(c.get());
        if (channel == nullptr)
        {
            c->addSystemMessage(
                "The /poll command only works in Twitch channels");
            this->postMessageSend(message, arguments);
            return true;
        }

        PollDialog::showDialog(channel, this->split_);
        this->postMessageSend(message, arguments);
        return true;
    };

    if (openPollDialogCommand(message))
    {
        return "";
    }

    if (this->maybeSendTranslatedMessage(message, arguments, c, inputAt))
    {
        return "";
    }

    if (this->maybeSendMessageAsWarning(message, arguments, c))
    {
        return "";
    }

    // Slow mode: a plain chat message sent too early waits for its turn.
    auto *slowChannel = dynamic_cast<TwitchChannel *>(c.get());
    const auto trimmed = message.trimmed();
    const bool plainChat = slowChannel != nullptr && !trimmed.isEmpty() &&
                           !trimmed.startsWith('/') && !trimmed.startsWith('.');
    if (plainChat &&
        slowChannel->queueWhileSlow(
            message, this->replyTarget_ ? this->replyTarget_->id : QString(),
            inputAt, this->rejectedDraft(c)))
    {
        this->postMessageSend(message, arguments);
        return "";
    }

    if (!c->isTwitchOrKickChannel() || this->replyTarget_ == nullptr)
    {
        QString sendMessage =
            getApp()->getCommands()->execCommand(message, c, false);
        if (!slowChannel)
            c->sendMessage(sendMessage);
        else if (!sendMessage.isEmpty() &&
                 !slowChannel->sendFromInput(sendMessage, {}, inputAt, this->rejectedDraft(c)))
            return "";

        this->postMessageSend(message, arguments);
        return "";
    }

    // Reply to message
    auto *tc = dynamic_cast<TwitchChannel *>(c.get());
    auto *kc = dynamic_cast<KickChannel *>(c.get());
    if (!tc && !kc)
    {
        // this should not fail
        return "";
    }

    QString sendMessage =
        getApp()->getCommands()->execCommand(message, c, false);

    // Reply within TwitchChannel
    if (tc)
    {
        if (!sendMessage.isEmpty() &&
            !tc->sendFromInput(sendMessage, this->replyTarget_->id, inputAt,
                               this->rejectedDraft(c)))
            return "";
    }
    else if (kc)
    {
        kc->sendReply(sendMessage, this->replyTarget_->id);
    }

    this->postMessageSend(message, arguments);
    return "";
}

void SplitInput::postMessageSend(const QString &message,
                                 const std::vector<QString> &arguments)
{
    this->noteOwnRestrictionSend(message);

    // don't add duplicate messages and empty message to message history
    if ((this->prevMsg_.isEmpty() || !this->prevMsg_.endsWith(message)) &&
        !message.trimmed().isEmpty())
    {
        this->prevMsg_.append(message);
    }

    if (arguments.empty() || arguments.at(0) != "keepInput")
    {
        this->clearInput();
    }
    this->prevIndex_ = this->prevMsg_.size();
}

void SplitInput::postTranslatedMessageSend(
    const QString &message, const std::vector<QString> &arguments)
{
    this->noteOwnRestrictionSend(message);

    if ((this->prevMsg_.isEmpty() || !this->prevMsg_.endsWith(message)) &&
        !message.trimmed().isEmpty())
    {
        this->prevMsg_.append(message);
    }

    if ((arguments.empty() || arguments.at(0) != "keepInput") &&
        this->currentOutgoingMessageBody().trimmed() == message.trimmed())
    {
        this->clearInput();
    }
    this->prevIndex_ = this->prevMsg_.size();
}

bool SplitInput::maybeSendTranslatedMessage(
    const QString &message, const std::vector<QString> &arguments,
    const ChannelPtr &channel, std::chrono::steady_clock::time_point inputAt)
{
    const auto mode =
        normalizedOutgoingTranslationMode(this->outgoingTranslationMode());
    if (mode != QLatin1String(OUTGOING_TRANSLATION_SEND) ||
        !this->shouldTranslateOutgoingMessage(message))
    {
        return false;
    }

    if (this->outgoingTranslationSendInFlight_)
    {
        if (this->ui_.translationPreviewWidget != nullptr)
        {
            this->ui_.translationPreviewLabel->setText(
                uiText(QStringLiteral("Translating before send...")));
            this->ui_.translationPreviewWidget->show();
        }
        return true;
    }

    if (channel == nullptr)
    {
        return false;
    }

    const auto targetLanguage = normalizedTranslationTargetLanguage(
        this->outgoingTranslationTargetLanguage());
    const auto targetName = translationLanguageName(targetLanguage);
    const auto sourceMessage = message.trimmed();
    const auto replyMessageID =
        this->replyTarget_ == nullptr ? QString{} : this->replyTarget_->id;
    this->outgoingTranslationSendInFlight_ = true;

    if (this->ui_.translationPreviewWidget != nullptr)
    {
        this->ui_.translationPreviewLabel->setText(
            uiText(QStringLiteral("Translating to %1 before send...")).arg(targetName));
        this->ui_.translationPreviewWidget->show();
    }

    auto *accounts = getApp()->getAccounts();
    const auto senderId = [accounts, kick = channel->isKickChannel()] {
        if (kick)
        {
            return QString::number(accounts->kick.current()->userID());
        }
        return accounts->twitch.getCurrent()->getUserId();
    };
    const auto originalSender = senderId();
    auto sendTranslated = [this, channel, sourceMessage, replyMessageID,
                           arguments, senderId, originalSender, inputAt,
                           restore = this->rejectedDraft(channel)](QString translatedText) {
        if (senderId() != originalSender)
        {
            channel->addSystemMessage(uiText("The account changed before the translation was ready. Send the message again."));
            return;
        }
        translatedText = translatedText.trimmed();
        translatedText.replace('\n', ' ');
        if (translatedText.isEmpty())
        {
            channel->addSystemMessage(uiText(QStringLiteral(
                "Translation failed, so nothing was sent. Try switching "
                "providers in Settings.")));
            return;
        }
        if (translatedText.size() > TWITCH_MESSAGE_LIMIT)
        {
            channel->addSystemMessage(uiText(QStringLiteral(
                "The translated message is too long for Twitch.")));
            return;
        }

        if (this->trySendMessageAsWarning(translatedText, channel))
        {
            this->postTranslatedMessageSend(sourceMessage, arguments);
            return;
        }

        if (auto *tc = dynamic_cast<TwitchChannel *>(channel.get()))
        {
            if (!tc->sendFromInput(translatedText, replyMessageID, inputAt, restore))
                return;
        }
        else if (!replyMessageID.isEmpty())
        {
            if (auto *kc = dynamic_cast<KickChannel *>(channel.get()))
            {
                kc->sendReply(translatedText, replyMessageID);
            }
            else
            {
                channel->sendMessage(translatedText);
            }
        }
        else
        {
            channel->sendMessage(translatedText);
        }

        this->postTranslatedMessageSend(sourceMessage, arguments);
    };

    if (this->outgoingTranslationPreviewSource_ == sourceMessage &&
        this->outgoingTranslationPreviewTarget_ == targetLanguage &&
        !this->outgoingTranslationPreviewText_.isEmpty())
    {
        sendTranslated(this->outgoingTranslationPreviewText_);
        this->outgoingTranslationSendInFlight_ = false;
        return true;
    }

    requestTextTranslation(
        sourceMessage, targetLanguage, this,
        [this, sendTranslated = std::move(sendTranslated)](
            const TranslationResult &result) mutable {
            sendTranslated(result.translatedText);
        },
        [channel](const QString &) {
            channel->addSystemMessage(uiText(QStringLiteral(
                "Translation failed, so nothing was sent. Try switching "
                "providers in Settings.")));
        },
        [this] {
            this->outgoingTranslationSendInFlight_ = false;
        });

    return true;
}

bool SplitInput::trySendMessageAsWarning(const QString &message,
                                         const ChannelPtr &channel)
{
    if (!getSettings()->sendMessageAsWarnings)
    {
        return false;
    }

    const auto trimmed = message.trimmed();
    if (trimmed.isEmpty() || trimmed.startsWith('/'))
    {
        return false;
    }

    auto *twitchChannel = dynamic_cast<TwitchChannel *>(channel.get());
    if (twitchChannel == nullptr ||
        (!twitchChannel->isMod() && !twitchChannel->isBroadcaster()))
    {
        return false;
    }

    auto currentUser = getApp()->getAccounts()->twitch.getCurrent();
    if (currentUser->isAnon())
    {
        channel->addSystemMessage(
            uiText(QStringLiteral("You must be logged in to send warnings.")));
        return true;
    }

    const auto broadcasterID = twitchChannel->roomId();
    if (broadcasterID.isEmpty())
    {
        channel->addSystemMessage(
            uiText(QStringLiteral("Cannot send warning: channel ID not available.")));
        return true;
    }

    sendWarningMessageToTarget(channel, broadcasterID, currentUser->getUserId(),
                               trimmed);
    return true;
}

bool SplitInput::maybeSendMessageAsWarning(
    const QString &message, const std::vector<QString> &arguments,
    const ChannelPtr &channel)
{
    if (!this->trySendMessageAsWarning(message, channel))
    {
        return false;
    }

    this->postMessageSend(message, arguments);
    return true;
}

int SplitInput::scaledMaxHeight() const
{
    if (this->replyTarget_ != nullptr)
    {
        // give more space for showing the message being replied to
        return int(250 * this->scale());
    }
    else
    {
        return int(150 * this->scale());
    }
}

void SplitInput::addShortcuts()
{
    HotkeyController::HotkeyMap actions{
        {"cursorToStart",
         [this](const std::vector<QString> &arguments) -> QString {
             this->stopHistorySearchIfNecessary();

             if (arguments.size() != 1)
             {
                 qCWarning(chatterinoHotkeys)
                     << "Invalid cursorToStart arguments. Argument 0: select "
                        "(\"withSelection\" or \"withoutSelection\")";
                 return "Invalid cursorToStart arguments. Argument 0: select "
                        "(\"withSelection\" or \"withoutSelection\")";
             }
             QTextCursor cursor = this->ui_.textEdit->textCursor();
             auto place = QTextCursor::Start;
             const auto &stringTakeSelection = arguments.at(0);
             bool select{};
             if (stringTakeSelection == "withSelection")
             {
                 select = true;
             }
             else if (stringTakeSelection == "withoutSelection")
             {
                 select = false;
             }
             else
             {
                 qCWarning(chatterinoHotkeys)
                     << "Invalid cursorToStart select argument (0)!";
                 return "Invalid cursorToStart select argument (0)!";
             }

             cursor.movePosition(place,
                                 select ? QTextCursor::MoveMode::KeepAnchor
                                        : QTextCursor::MoveMode::MoveAnchor);
             this->ui_.textEdit->setTextCursor(cursor);
             return "";
         }},
        {"cursorToEnd",
         [this](const std::vector<QString> &arguments) -> QString {
             this->stopHistorySearchIfNecessary();

             if (arguments.size() != 1)
             {
                 qCWarning(chatterinoHotkeys)
                     << "Invalid cursorToEnd arguments. Argument 0: select "
                        "(\"withSelection\" or \"withoutSelection\")";
                 return "Invalid cursorToEnd arguments. Argument 0: select "
                        "(\"withSelection\" or \"withoutSelection\")";
             }
             QTextCursor cursor = this->ui_.textEdit->textCursor();
             auto place = QTextCursor::End;
             const auto &stringTakeSelection = arguments.at(0);
             bool select{};
             if (stringTakeSelection == "withSelection")
             {
                 select = true;
             }
             else if (stringTakeSelection == "withoutSelection")
             {
                 select = false;
             }
             else
             {
                 qCWarning(chatterinoHotkeys)
                     << "Invalid cursorToEnd select argument (0)!";
                 return "Invalid cursorToEnd select argument (0)!";
             }

             cursor.movePosition(place,
                                 select ? QTextCursor::MoveMode::KeepAnchor
                                        : QTextCursor::MoveMode::MoveAnchor);
             this->ui_.textEdit->setTextCursor(cursor);
             return "";
         }},
        {"openEmotesPopup",
         [this](const std::vector<QString> &arguments) -> QString {
             (void)arguments;

             this->openEmotePopup();
             return "";
         }},
        {"sendMessage",
         [this](const std::vector<QString> &arguments) -> QString {
             this->stopHistorySearchIfNecessary();
             return this->handleSendMessage(arguments);
         }},
        {"previousMessage",
         [this](const std::vector<QString> &arguments) -> QString {
             (void)arguments;

             this->stopHistorySearchIfNecessary();

             if (this->prevMsg_.isEmpty() || this->prevIndex_ == 0)
             {
                 return "";
             }

             if (this->prevIndex_ == (this->prevMsg_.size()))
             {
                 this->currMsg_ = this->ui_.textEdit->toPlainText();
             }

             this->prevIndex_--;
             this->ui_.textEdit->setPlainText(
                 this->prevMsg_.at(this->prevIndex_));
             this->ui_.textEdit->resetCompletion();

             QTextCursor cursor = this->ui_.textEdit->textCursor();
             cursor.movePosition(QTextCursor::End);
             this->ui_.textEdit->setTextCursor(cursor);
             this->hideCompletionPopup();

             return "";
         }},
        {"nextMessage",
         [this](const std::vector<QString> &arguments) -> QString {
             (void)arguments;
             this->stopHistorySearchIfNecessary();

             // If user did not write anything before then just do nothing.
             if (this->prevMsg_.isEmpty())
             {
                 return "";
             }
             bool cursorToEnd = true;
             QString message = this->ui_.textEdit->toPlainText();

             if (this->prevIndex_ != (this->prevMsg_.size() - 1) &&
                 this->prevIndex_ != this->prevMsg_.size())
             {
                 this->prevIndex_++;
                 this->ui_.textEdit->setPlainText(
                     this->prevMsg_.at(this->prevIndex_));
                 this->ui_.textEdit->resetCompletion();
             }
             else
             {
                 this->prevIndex_ = this->prevMsg_.size();
                 if (message == this->prevMsg_.at(this->prevIndex_ - 1))
                 {
                     // If user has just come from a message history
                     // Then simply get currMsg_.
                     this->ui_.textEdit->setPlainText(this->currMsg_);
                     this->ui_.textEdit->resetCompletion();
                 }
                 else if (message != this->currMsg_)
                 {
                     // If user are already in current message
                     // And type something new
                     // Then replace currMsg_ with new one.
                     this->currMsg_ = message;
                 }
                 // If user is already in current message
                 // Then don't touch cursos.
                 cursorToEnd =
                     (message == this->prevMsg_.at(this->prevIndex_ - 1));
             }

             if (cursorToEnd)
             {
                 QTextCursor cursor = this->ui_.textEdit->textCursor();
                 cursor.movePosition(QTextCursor::End);
                 this->ui_.textEdit->setTextCursor(cursor);
                 this->hideCompletionPopup();
             }
             return "";
         }},
        {"undo",
         [this](const std::vector<QString> &arguments) -> QString {
             (void)arguments;
             this->stopHistorySearchIfNecessary();

             this->ui_.textEdit->undo();
             return "";
         }},
        {"redo",
         [this](const std::vector<QString> &arguments) -> QString {
             (void)arguments;
             this->stopHistorySearchIfNecessary();

             this->ui_.textEdit->redo();
             return "";
         }},
        {"copy",
         [this](const std::vector<QString> &arguments) -> QString {
             // XXX: this action is unused at the moment, a qt standard shortcut is used instead
             if (arguments.empty())
             {
                 return "copy action takes only one argument: the source "
                        "of the copy \"split\", \"input\" or "
                        "\"auto\". If the source is \"split\", only text "
                        "from the chat will be copied. If it is "
                        "\"splitInput\", text from the input box will be "
                        "copied. Automatic will pick whichever has a "
                        "selection";
             }

             bool copyFromSplit = false;
             const auto &mode = arguments.at(0);
             if (mode == "split")
             {
                 copyFromSplit = true;
             }
             else if (mode == "splitInput")
             {
                 copyFromSplit = false;
             }
             else if (mode == "auto")
             {
                 const auto &cursor = this->ui_.textEdit->textCursor();
                 copyFromSplit = !cursor.hasSelection();
             }

             if (copyFromSplit)
             {
                 if (auto *pinnedView =
                         this->split_->pinnedExpandedMessageView();
                     pinnedView != nullptr && pinnedView->hasSelection())
                 {
                     pinnedView->copySelectedText();
                 }
                 else
                 {
                     this->channelView_->copySelectedText();
                 }
             }
             else
             {
                 this->ui_.textEdit->copy();
             }
             return "";
         }},
        {"paste",
         [this](const std::vector<QString> &arguments) -> QString {
             (void)arguments;
             this->stopHistorySearchIfNecessary();

             this->ui_.textEdit->paste();
             return "";
         }},
        {"clear",
         [this](const std::vector<QString> &arguments) -> QString {
             (void)arguments;

             this->clearInput();
             return "";
         }},
        {"selectAll",
         [this](const std::vector<QString> &arguments) -> QString {
             (void)arguments;

             this->ui_.textEdit->selectAll();
             return "";
         }},
        {"selectWord",
         [this](const std::vector<QString> &arguments) -> QString {
             (void)arguments;

             auto cursor = this->ui_.textEdit->textCursor();
             cursor.select(QTextCursor::WordUnderCursor);
             this->ui_.textEdit->setTextCursor(cursor);
             return "";
         }},
        {"toggleTranslateOnSend",
         [this](const std::vector<QString> &arguments) -> QString {
             (void)arguments;

             const auto newMode =
                 normalizedOutgoingTranslationMode(
                     this->outgoingTranslationMode()) ==
                         QLatin1String(OUTGOING_TRANSLATION_SEND)
                     ? QStringLiteral("off")
                     : QStringLiteral("send");

             getSettings()->setOutgoingTranslationModeForChannel(
                 this->outgoingTranslationChannelName(), newMode);
             this->updateOutgoingTranslationButton();
             this->updateOutgoingTranslationPreview();

             if (this->split_ != nullptr)
             {
                 if (auto channel = this->split_->getSelectedChannel())
                 {
                     channel->addSystemMessage(
                         uiText(QStringLiteral("Outgoing translation: %1"))
                             .arg(outgoingTranslationModeLabel(newMode)));
                 }
             }

             return "";
         }},
        {"incremental-search-history",
         [this](const auto &args) -> QString {
             bool backwards = false;
             bool loop = false;
             if (args.size() >= 2)
             {
                 backwards = args[0] == u"backward"_s;
                 loop = args[1] == u"loop"_s;
             }
             this->startHistorySearch(backwards, loop);
             return {};
         }},
    };

    this->shortcuts_ = getApp()->getHotkeys()->shortcutsForCategory(
        HotkeyCategory::SplitInput, actions, this->parentWidget());
}

bool SplitInput::eventFilter(QObject *obj, QEvent *event)
{
    const auto isTextEditObject =
        obj == this->ui_.textEdit || (this->ui_.textEdit != nullptr &&
                                      obj == this->ui_.textEdit->viewport());
    if (isTextEditObject && event->type() == QEvent::KeyPress)
    {
        auto *keyEvent = static_cast<QKeyEvent *>(event);
        const auto key = keyEvent->key();
        if (key == Qt::Key_Up || key == Qt::Key_Down || key == Qt::Key_Tab ||
            key == Qt::Key_Backtab || key == Qt::Key_Escape)
        {
            if (this->handleCommandCompletionKey(keyEvent))
            {
                keyEvent->accept();
                return true;
            }
        }
    }

    if (isTextEditObject && event->type() == QEvent::ShortcutOverride &&
        this->commandCompletionSession_.active &&
        !this->commandCompletionSuggestions_.empty() &&
        this->ui_.commandCompletionWidget != nullptr &&
        this->ui_.commandCompletionWidget->isVisible())
    {
        auto *keyEvent = static_cast<QKeyEvent *>(event);
        const auto key = keyEvent->key();
        if ((key == Qt::Key_Up || key == Qt::Key_Down) &&
            keyEvent->modifiers() == Qt::NoModifier)
        {
            event->accept();
            return true;
        }
    }

    if (event->type() == QEvent::ShortcutOverride ||
        event->type() == QEvent::Shortcut)
    {
        if (auto *popup = this->inputCompletionPopup_.data())
        {
            if (popup->isVisible())
            {
                // Stop shortcut from triggering by saying we will handle it ourselves
                event->accept();

                // Return false means the underlying event isn't stopped, it will continue to propagate
                return false;
            }
        }
    }

    if (obj == this->ui_.channelPointsLabel &&
        event->type() == QEvent::ContextMenu)
    {
        auto *tc = dynamic_cast<TwitchChannel *>(
            this->split_->getSelectedChannel().get());
        if (!tc || !tc->shouldShowChannelPoints() ||
            !this->channelPointsLabelWanted_)
        {
            return true;
        }

#if MOLTORINO_ENABLE_CHANNEL_POINT_REWARDS
        auto *contextEvent = static_cast<QContextMenuEvent *>(event);
        QMenu menu(this);
        menu.addAction(uiText(QStringLiteral("View points chart")), this, [tc, this] {
            ChannelPointsChartDialog::showDialog(tc, this);
        });
        menu.exec(contextEvent->globalPos());
#endif
        return true;
    }

    if (obj == this->ui_.channelPointsLabel &&
        event->type() == QEvent::MouseButtonPress)
    {
        auto *me = static_cast<QMouseEvent *>(event);
        if (me->button() == Qt::LeftButton)
        {
            auto *tc = dynamic_cast<TwitchChannel *>(
                this->split_->getSelectedChannel().get());
            if (!tc || !tc->shouldShowChannelPoints() ||
                !this->channelPointsLabelWanted_)
            {
                return true;
            }

#if MOLTORINO_ENABLE_CHANNEL_POINT_REWARDS
            if (getSettings()->openRewardsWithChannelPointsClick)
            {
                ChannelPointsDialog::showDialog(tc, this, this->split_);
                return true;
            }
#endif
            const auto now = QDateTime::currentMSecsSinceEpoch();
            if (tc->isChannelPointsFetchInFlight())
            {
                this->channelPointsManualRefreshLoading_ = true;
            }
            else if (this->lastManualChannelPointsRefreshMs_ > 0 &&
                     now - this->lastManualChannelPointsRefreshMs_ <
                         CHANNEL_POINTS_MANUAL_REFRESH_COOLDOWN_MS)
            {
                return true;
            }
            else
            {
                this->lastManualChannelPointsRefreshMs_ = now;
                this->channelPointsManualRefreshLoading_ = true;
                tc->refreshChannelPointsIfStale(true);
            }

            this->ui_.channelPointsLabel->setStatusText("...");
            this->ui_.channelPointsLabel->setToolTip(
                uiText("Channel Points: refreshing..."));
            this->updateActionRowCompactness();

            if (!tc->isChannelPointsFetchInFlight())
            {
                this->channelPointsManualRefreshLoading_ = false;
                this->updateChannelPointsDisplay(tc);
            }
            return true;
        }
    }

    if (event->type() == QEvent::Wheel &&
        (obj == this->ui_.commandCompletionWidget ||
         std::ranges::find(this->ui_.commandCompletionRows, obj) !=
             this->ui_.commandCompletionRows.end()))
    {
        auto *wheelEvent = static_cast<QWheelEvent *>(event);
        const auto delta = !wheelEvent->angleDelta().isNull()
                               ? wheelEvent->angleDelta().y()
                               : wheelEvent->pixelDelta().y();
        if (delta != 0 &&
            this->moveCommandCompletionSelection(delta < 0 ? 1 : -1))
        {
            return true;
        }
    }

    if (event->type() == QEvent::MouseButtonPress)
    {
        for (auto *row : this->ui_.commandCompletionRows)
        {
            if (obj != row)
            {
                continue;
            }

            auto *me = static_cast<QMouseEvent *>(event);
            if (me->button() != Qt::LeftButton)
            {
                return false;
            }

            const auto actualIndex =
                row->property("commandCompletionIndex").toInt();
            if (actualIndex >= 0 &&
                actualIndex < int(this->commandCompletionSuggestions_.size()))
            {
                this->commandCompletionSelectedIndex_ = actualIndex;
                this->insertCommandCompletionText(
                    this->commandCompletionSuggestions_[actualIndex].completion,
                    true);
                return true;
            }
        }
    }
    return BaseWidget::eventFilter(obj, event);
}

void SplitInput::installTextEditEvents()
{
    // We can safely ignore this signal's connection because SplitInput owns
    // the textEdit object, so it will always be deleted before SplitInput
    std::ignore =
        this->ui_.textEdit->keyPressed.connect([this](QKeyEvent *event) {
#if MOLTORINO_ENABLE_CHANNEL_POINT_REWARDS
            if (this->channelPointRewardPromptSubmit_ &&
                event->key() == Qt::Key_Escape &&
                event->modifiers() == Qt::NoModifier)
            {
                this->hideChannelPointRewardPrompt();
                event->accept();
                return;
            }
#endif
            if (this->handleCommandCompletionKey(event))
            {
                event->accept();
                return;
            }

            // Esc on a whisper: the same text as a normal chat message
            if (event->key() == Qt::Key_Escape &&
                event->modifiers() == Qt::NoModifier &&
                this->inputHighlighter->whisperPrefix() > 0 &&
                !(this->inputCompletionPopup_ &&
                  this->inputCompletionPopup_->isVisible()))
            {
                auto cursor = this->ui_.textEdit->textCursor();
                cursor.setPosition(0);
                cursor.setPosition(this->inputHighlighter->whisperPrefix(),
                                   QTextCursor::KeepAnchor);
                cursor.removeSelectedText();
                event->accept();
                return;
            }

            if (auto *popup = this->inputCompletionPopup_.data())
            {
                if (popup->isVisible())
                {
                    if (popup->eventFilter(nullptr, event))
                    {
                        event->accept();
                        return;
                    }
                }
            }

            // One of the last remaining of it's kind, the copy shortcut.
            // For some bizarre reason Qt doesn't want this key be rebound.
            // TODO(Mm2PL): Revisit in Qt6, maybe something changed?
            if ((event->key() == Qt::Key_C || event->key() == Qt::Key_Insert) &&
                event->modifiers() == Qt::ControlModifier)
            {
                if (this->channelView_->hasSelection())
                {
                    this->channelView_->copySelectedText();
                    event->accept();
                }
            }
        });

    std::ignore = this->ui_.textEdit->contextMenuRequested.connect(
        [this](QMenu *menu, QPoint pos) {
            auto channel = this->split_->getChannel();
            if (auto *mc = dynamic_cast<MultiChannel *>(channel.get()))
            {
                auto channels = mc->channels();
                auto currentIdx = mc->activeChannelIndex();
                if (!channels.empty())
                {
                    auto *submenu = menu->addMenu(uiText("Set Context"));
                    auto *group = new QActionGroup(submenu);

                    for (size_t i = 0; i < channels.size(); i++)
                    {
                        QString name = channels[i].channel->getName() % u" (";
                        name +=
                            qmagicenum::enumNameString(channels[i].platform);
                        name += ')';
                        auto *action = new QAction(name, submenu);
                        action->setActionGroup(group);
                        action->setCheckable(true);
                        action->setChecked(i == currentIdx);
                        QObject::connect(
                            action, &QAction::toggled, this,
                            [this, i](bool checked) {
                                if (!checked)
                                {
                                    return;
                                }
                                auto *mc = dynamic_cast<MultiChannel *>(
                                    this->split_->getChannel().get());
                                if (mc == nullptr || i >= mc->channels().size())
                                {
                                    return;
                                }
                                mc->setActiveChannelIndex(i);
                                getApp()
                                    ->getWindows()
                                    ->forceLayoutChannelViews();
                            });
                        submenu->addAction(action);
                    }
                }
            }

#ifdef CHATTERINO_WITH_SPELLCHECK
            menu->addSeparator();
            auto *spellcheckAction = new QAction(uiText("Check spelling"), menu);
            spellcheckAction->setCheckable(true);
            spellcheckAction->setChecked(this->shouldCheckSpelling());
            QObject::connect(spellcheckAction, &QAction::toggled, this,
                             [this](bool enabled) {
                                 this->checkSpellingOverride_ = enabled;
                                 this->checkSpellingChanged();
                             });
            menu->addAction(spellcheckAction);

            int nSuggestions = getSettings()->nSpellCheckingSuggestions;
            if (nSuggestions < 0)
            {
                nSuggestions = std::numeric_limits<int>::max();
            }

            if (!this->inputHighlighter || nSuggestions == 0)
            {
                return;
            }

            auto cursorAtPos = this->ui_.textEdit->cursorForPosition(pos);
            QString text = this->ui_.textEdit->toPlainText();
            QStringView word =
                this->inputHighlighter->getWordAt(text, cursorAtPos.position());
            if (!word.isEmpty())
            {
                auto cursor = this->ui_.textEdit->textCursor();
                // Select `word`. `word` is a view into `text`, so we can use
                // the offsets of `word` from the start of `text`.
                cursor.setPosition(
                    static_cast<int>(word.begin() - text.begin()));
                cursor.setPosition(static_cast<int>(word.end() - text.begin()),
                                   QTextCursor::KeepAnchor);

                auto suggestions =
                    getApp()->getSpellChecker()->suggestions(word.toString());
                for (const auto &sugg :
                     suggestions | std::views::take(nSuggestions))
                {
                    auto qSugg = QString::fromStdString(sugg);
                    menu->addAction(qSugg, [this, qSugg, cursor]() mutable {
                        cursor.insertText(qSugg);
                        this->ui_.textEdit->setTextCursor(cursor);
                    });
                }
            }
#else
            (void)menu;
            (void)pos;
            (void)this;
#endif
        });
}

void SplitInput::mousePressEvent(QMouseEvent *event)
{
    this->giveFocus(Qt::MouseFocusReason);

    if (this->hidden)
    {
        BaseWidget::mousePressEvent(event);
    }
    // else, don't call QWidget::mousePressEvent,
    // which will call event->ignore()
}

void SplitInput::onTextChanged()
{
    this->updateCompletionPopup();
}

void SplitInput::bindNukePreviewChannel()
{
    this->nukePreviewMessageConnection_ = pajlada::Signals::ScopedConnection();
    this->nukePreviewReplaceConnection_ = pajlada::Signals::ScopedConnection();
    this->nukePreviewClearConnection_ = pajlada::Signals::ScopedConnection();

    auto channel = this->split_->getSelectedChannel();
    if (channel == nullptr)
    {
        return;
    }

    this->nukePreviewMessageConnection_ = channel->messageAppended.connect(
        [this](MessagePtr &, std::optional<MessageFlags>) {
            this->scheduleNukePreviewRefresh();
        });
    this->nukePreviewReplaceConnection_ = channel->messageReplaced.connect(
        [this](size_t, const MessagePtr &, const MessagePtr &) {
            this->scheduleNukePreviewRefresh();
        });
    this->nukePreviewClearConnection_ =
        channel->messagesCleared.connect([this] {
            this->scheduleNukePreviewRefresh();
        });
}

void SplitInput::scheduleNukePreviewRefresh()
{
    if (!this->nukePreviewCommandActive_ || !getSettings()->nukePreviewEnabled)
    {
        return;
    }

    if (!this->nukePreviewTimer_.isActive())
    {
        this->nukePreviewTimer_.start();
    }
}

void SplitInput::updateNukePreview(const QString &text)
{
    this->pendingNukePreviewText_ = text;
    const auto trimmed = text.trimmed();
    const bool isNukeCommand =
        trimmed.compare(QStringLiteral("/nuke"), Qt::CaseInsensitive) == 0 ||
        trimmed.startsWith(QStringLiteral("/nuke "), Qt::CaseInsensitive);
    this->nukePreviewCommandActive_ =
        getSettings()->nukePreviewEnabled && isNukeCommand;
    if (!getSettings()->nukePreviewEnabled || !isNukeCommand)
    {
        this->nukePreviewTimer_.stop();
        this->applyNukePreview();
        return;
    }

    this->nukePreviewTimer_.start();
}

void SplitInput::applyNukePreview()
{
    if (this->channelView_ == nullptr)
    {
        return;
    }

    const auto preview = commands::buildNukePreview(
        this->pendingNukePreviewText_, this->split_->getSelectedChannel());
    if (!preview.active)
    {
        this->nukePreviewCommandActive_ = false;
        this->channelView_->clearNukePreview();
        this->ui_.nukePreviewLabel->hide();
        this->ui_.nukePreviewLabel->clear();
        return;
    }

    this->nukePreviewCommandActive_ = true;
    this->channelView_->setNukePreviewMessageIds(preview.messageIDs);
    this->ui_.nukePreviewLabel->setText(preview.statusText);
    this->ui_.nukePreviewLabel->setVisible(!preview.statusText.isEmpty());
}

void SplitInput::bindOwnRestrictionChannel()
{
    this->ownRestrictionConnection_ = pajlada::Signals::ScopedConnection();

    auto *channel =
        dynamic_cast<TwitchChannel *>(this->split_->getSelectedChannel().get());
    if (channel == nullptr)
    {
        return;
    }

    this->ownRestrictionConnection_ =
        channel->ownRestrictionChanged.connect([this] {
            this->updateOwnRestriction();
        });
}

void SplitInput::updateOwnRestriction()
{
    using Kind = TwitchChannel::OwnRestriction::Kind;

    auto *channel =
        dynamic_cast<TwitchChannel *>(this->split_->getSelectedChannel().get());
    auto kind = Kind::None;
    if (channel != nullptr && getSettings()->showOwnTimeoutInInput)
    {
        const auto &own = channel->ownRestriction();
        if (own.kind == Kind::TimedOut &&
            own.until <= QDateTime::currentDateTimeUtc())
        {
            channel->liftOwnRestriction();  // signals back into this function
            return;
        }
        kind = own.kind;
    }

    const bool blocked = kind == Kind::TimedOut || kind == Kind::Banned;
    if (blocked && !this->ownRestrictionBlocked_)
    {
        // Like Chatterino+: the countdown replaces the input; a draft waits.
        this->ownRestrictionDraft_ = this->ui_.textEdit->toPlainText();
        this->ui_.textEdit->clear();
    }
    else if (!blocked && this->ownRestrictionBlocked_)
    {
        this->ui_.textEdit->setReadOnly(false);
        if (!this->ownRestrictionDraft_.isEmpty() &&
            this->ui_.textEdit->toPlainText().isEmpty())
        {
            this->ui_.textEdit->setPlainText(this->ownRestrictionDraft_);
            this->ui_.textEdit->moveCursor(QTextCursor::End);
        }
        this->ownRestrictionDraft_.clear();
    }
    this->ownRestrictionBlocked_ = blocked;

    if (kind == Kind::TimedOut)
    {
        if (!this->ownRestrictionTimer_.isActive())
        {
            this->ownRestrictionTimer_.start();
        }
    }
    else
    {
        this->ownRestrictionTimer_.stop();
    }

    this->updateSlowModeBadge();
    const int tint = blocked ? 1 : kind == Kind::Lifted ? 2 : 0;
    const bool wasShowing = this->ownRestrictionShowing_;
    this->ownRestrictionShowing_ = kind != Kind::None;
    if (tint != this->ownRestrictionTint_)
    {
        this->ownRestrictionTint_ = tint;
        this->updateTextEditPalette();
        this->update();
    }
    // Nothing to show and nothing shown before: leave the placeholder alone.
    // (This also runs from the constructor, before the Split owns this input.)
    if (this->ownRestrictionShowing_ || wasShowing)
    {
        this->split_->updateInputPlaceholder();
    }
}

bool SplitInput::applyOwnRestrictionPlaceholder()
{
    using Kind = TwitchChannel::OwnRestriction::Kind;

    auto *channel =
        dynamic_cast<TwitchChannel *>(this->split_->getSelectedChannel().get());
    if (channel == nullptr || !getSettings()->showOwnTimeoutInInput)
    {
        return false;
    }
    const auto &own = channel->ownRestriction();
    QString text;
    switch (own.kind)
    {
        case Kind::TimedOut: {
            const auto left = std::max<qint64>(
                1, QDateTime::currentDateTimeUtc().secsTo(own.until));
            const auto days = left / 86400;
            const auto clock =
                QStringLiteral("%1:%2:%3")
                    .arg((left / 3600) % 24)
                    .arg((left / 60) % 60, 2, 10, QChar('0'))
                    .arg(left % 60, 2, 10, QChar('0'));
            QString countdown =
                left < 3600 ? QStringLiteral("%1:%2")
                                  .arg(left / 60)
                                  .arg(left % 60, 2, 10, QChar('0'))
                            : clock;
            if (days > 0)
            {
                countdown = uiText("%1d %2").arg(days).arg(clock);
            }
            text = uiText("You are timed out · %1 left").arg(countdown);
            break;
        }
        case Kind::Banned:
            text = uiText("You are banned in this channel");
            break;
        case Kind::Lifted:
            text = own.liftedBan
                       ? uiText("You have been unbanned — you can chat again")
                       : uiText("Your timeout has ended — you can chat again");
            break;
        case Kind::None:
        default:
            return false;
    }
    this->ui_.textEdit->setPlaceholderText(text);
    return true;
}

void SplitInput::updateSlowModeBadge()
{
    using Kind = TwitchChannel::OwnRestriction::Kind;
    // Also runs from the constructor, before the input box exists.
    if (this->ui_.textEdit == nullptr || this->split_ == nullptr)
    {
        return;
    }
    auto *channel =
        dynamic_cast<TwitchChannel *>(this->split_->getSelectedChannel().get());
    QString text;
    if (channel != nullptr && getSettings()->showSlowModeInInput)
    {
        const auto kind = channel->ownRestriction().kind;
        const auto seconds = channel->sendWaitSeconds();
        const auto queued = channel->slowQueueSize();
        // A timeout has its own countdown in the input.
        if (kind != Kind::TimedOut && kind != Kind::Banned &&
            (seconds > 0 || queued > 0))
        {
            const auto left =
                seconds >= 60 ? QStringLiteral("%1:%2")
                                    .arg(seconds / 60)
                                    .arg(seconds % 60, 2, 10, QChar('0'))
                              : uiText("%1 s").arg(seconds);
            text = queued > 0
                       ? uiText("Slow mode · %1 · queued: %2")
                             .arg(left)
                             .arg(queued)
                       : uiText("Slow mode · %1").arg(left);
        }
    }
    this->ui_.textEdit->setSideBadge(text);
    const bool queued = channel != nullptr && channel->slowQueueSize() > 0 &&
                        !text.isEmpty();
    this->ui_.textEdit->setSideBadgeAction(
        queued ? uiText("Click to cancel the queued message and get it back")
               : QString());
}

void SplitInput::cancelQueuedMessage()
{
    auto *channel =
        dynamic_cast<TwitchChannel *>(this->split_->getSelectedChannel().get());
    if (channel == nullptr)
    {
        return;
    }
    const auto text = channel->takeLastQueued();
    if (text.isEmpty())
    {
        return;
    }
    // Back into the input; something typed meanwhile stays after it.
    const auto current = this->ui_.textEdit->toPlainText();
    this->ui_.textEdit->setPlainText(
        current.trimmed().isEmpty() ? text : text + QChar(' ') + current);
    this->ui_.textEdit->moveCursor(QTextCursor::End);
    this->ui_.textEdit->setFocus();
    this->updateSlowModeBadge();
}

QColor SplitInput::inputBackground() const
{
    const auto base = this->backgroundColor();
    if (this->ownRestrictionTint_ == 0)
    {
        return base;
    }
    const QColor tint = this->ownRestrictionTint_ == 1 ? QColor(214, 48, 49)
                                                       : QColor(46, 160, 67);
    const qreal amount = this->theme->isLightTheme() ? 0.18 : 0.30;
    return QColor::fromRgbF(
        base.redF() * (1 - amount) + tint.redF() * amount,
        base.greenF() * (1 - amount) + tint.greenF() * amount,
        base.blueF() * (1 - amount) + tint.blueF() * amount, base.alphaF());
}

void SplitInput::noteOwnRestrictionSend(const QString &message)
{
    auto *channel =
        dynamic_cast<TwitchChannel *>(this->split_->getSelectedChannel().get());
    const auto trimmed = message.trimmed();
    // Commands are not chat messages (and some never reach Twitch).
    if (channel == nullptr || trimmed.isEmpty() || trimmed.startsWith('/') ||
        trimmed.startsWith('.'))
    {
        return;
    }
    channel->noteSendWhileRestricted();
    channel->acknowledgeOwnRestrictionLifted();
}

void SplitInput::bindRaidStatusChannel()
{
    this->raidStatusConnection_ = pajlada::Signals::ScopedConnection();

    auto *channel =
        dynamic_cast<TwitchChannel *>(this->split_->getSelectedChannel().get());
    if (channel == nullptr)
    {
        return;
    }

    this->raidStatusConnection_ = channel->raidChanged.connect([this] {
        this->updateRaidStatus();
    });
}

void SplitInput::updateRaidStatus()
{
    auto *channel =
        dynamic_cast<TwitchChannel *>(this->split_->getSelectedChannel().get());
    if (channel == nullptr || !getSettings()->showRaidStatusAboveInput)
    {
        this->raidStatusTimer_.stop();
        this->raidStatusProgressAnimation_.stop();
        this->ui_.raidStatusWidget->hide();
        return;
    }

    std::optional<TwitchChannel::RaidEvent> raid;
    {
        auto locked = channel->accessRaid();
        if (locked->has_value())
        {
            raid = **locked;
        }
    }

    if (!raid)
    {
        this->raidStatusTimer_.stop();
        this->raidStatusProgressAnimation_.stop();
        this->ui_.raidStatusWidget->hide();
        return;
    }

    // The bar ends when Twitch says the raid went (or was called off): the
    // countdown is only an estimate, the streamer may raid earlier. Past it,
    // the bar waits a little for that word before giving up.
    const auto remainingMs = remainingRaidMilliseconds(*raid);
    if (remainingMs <= -60'000)
    {
        this->raidStatusTimer_.stop();
        this->raidStatusProgressAnimation_.stop();
        this->ui_.raidStatusWidget->hide();
        channel->setActiveRaid(std::nullopt);
        return;
    }

    const auto totalSeconds = std::max(1, raid->forceRaidNowSeconds);
    const auto totalMs = qint64(totalSeconds) * 1000;
    const auto remainingSeconds = int((remainingMs + 999) / 1000);
    const auto elapsedMs =
        std::clamp(totalMs - remainingMs, qint64(0), totalMs);
    const auto nextElapsedMs = std::clamp(
        elapsedMs + RAID_STATUS_PROGRESS_TICK_MS, qint64(0), totalMs);
    const auto elapsedSeconds =
        std::clamp(int(elapsedMs / 1000), 0, totalSeconds);

    auto target = raid->targetDisplayName.isEmpty() ? raid->targetLogin
                                                    : raid->targetDisplayName;
    if (target.isEmpty())
    {
        target = QStringLiteral("target");
    }
    std::ignore = elapsedSeconds;
    const auto text =
        uiText("Raid to %1").arg(QStringLiteral("<b>%1</b>")
                                     .arg(target.toHtmlEscaped())) +
        QStringLiteral(" · ") + raidViewerText(raid->viewerCount);
    if (this->ui_.raidStatusLabel->text() != text)
    {
        this->ui_.raidStatusLabel->setText(text);
    }
    const auto font = getApp()->getFonts()->getFont(
        FontStyle::ChatMediumSmall, getSettings()->getClampedUiScale());
    this->ui_.raidStatusLabel->setFont(font);
    if (auto *time =
            this->ui_.raidStatusWidget->findChild<QLabel *>("raidStatusTime"))
    {
        time->setFont(font);
        time->setText(remainingMs > 0 ? formatRaidCountdown(remainingSeconds)
                                      : uiText("any moment"));
    }
    if (auto *avatar = this->ui_.raidStatusWidget->findChild<QLabel *>(
            "raidStatusAvatar"))
    {
        const auto ratio = avatar->devicePixelRatioF();
        const auto key = raid->targetId + raid->targetProfileImage +
                         u'@' + QString::number(ratio);
        if (avatar->property("raidAvatar").toString() != key)
        {
            if (auto pixmap = raidAvatar(*raid, avatar->width(), ratio))
            {
                avatar->setPixmap(*pixmap);
                avatar->setProperty("raidAvatar", key);
            }
            else
            {
                avatar->clear();
            }
        }
        avatar->setVisible(!avatar->pixmap().isNull());
    }
    const auto currentProgress = raidProgressValue(elapsedMs, totalMs);
    const auto nextProgress = raidProgressValue(nextElapsedMs, totalMs);
    const bool wasVisible = this->ui_.raidStatusWidget->isVisible();
    if (!wasVisible)
    {
        this->ui_.raidStatusProgress->setValue(currentProgress);
    }
    this->ui_.raidStatusWidget->show();

    const auto animationMs = int(std::clamp(
        remainingMs, qint64(1), qint64(RAID_STATUS_PROGRESS_TICK_MS)));
    this->raidStatusProgressAnimation_.stop();
    this->raidStatusProgressAnimation_.setDuration(animationMs);
    this->raidStatusProgressAnimation_.setStartValue(
        this->ui_.raidStatusProgress->value());
    this->raidStatusProgressAnimation_.setEndValue(nextProgress);
    this->raidStatusProgressAnimation_.start();

    if (!this->raidStatusTimer_.isActive())
    {
        this->raidStatusTimer_.start();
    }
}

void SplitInput::onCursorPositionChanged()
{
    // The caret stays out of the whisper chip (Home goes to the message).
    if (const int prefix = this->inputHighlighter->whisperPrefix(); prefix > 0)
    {
        auto cursor = this->ui_.textEdit->textCursor();
        if (!cursor.hasSelection() && cursor.position() < prefix &&
            cursor.position() > 0)
        {
            cursor.setPosition(prefix);
            this->ui_.textEdit->setTextCursor(cursor);
            return;
        }
    }
    this->updateCompletionPopup();
}

QString SplitInput::currentOutgoingMessageBody() const
{
    auto message = this->ui_.textEdit->toPlainText();

    if (this->enableInlineReplying_ && this->replyTarget_ != nullptr)
    {
        message.remove(0, this->replyTarget_->displayName.length() + 1);
        if (!message.isEmpty() && message.at(0) == ' ')
        {
            message.remove(0, 1);
        }
    }

    return message.replace('\n', ' ');
}

QString SplitInput::outgoingTranslationChannelName() const
{
    if (this->split_ == nullptr)
    {
        return {};
    }

    const auto channel = this->split_->getSelectedChannel();
    return channel == nullptr ? QString{} : channel->getName();
}

QString SplitInput::outgoingTranslationMode() const
{
    return getSettings()->outgoingTranslationModeForChannel(
        this->outgoingTranslationChannelName());
}

QString SplitInput::outgoingTranslationTargetLanguage() const
{
    return getSettings()->outgoingTranslationTargetLanguageForChannel(
        this->outgoingTranslationChannelName());
}

bool SplitInput::shouldTranslateOutgoingMessage(const QString &message) const
{
    const auto trimmed = message.trimmed();
    if (trimmed.isEmpty() || trimmed.startsWith('/'))
    {
        return false;
    }

    auto channel = this->split_->getSelectedChannel();
    return channel != nullptr && channel->isTwitchOrKickChannel();
}

void SplitInput::clearOutgoingTranslationPreview()
{
    this->outgoingTranslationPreviewTimer_.stop();
    this->pendingOutgoingTranslationText_.clear();
    this->outgoingTranslationPreviewSource_.clear();
    this->outgoingTranslationPreviewTarget_.clear();
    this->outgoingTranslationPreviewText_.clear();
    ++this->outgoingTranslationGeneration_;

    if (this->ui_.translationPreviewWidget != nullptr)
    {
        this->ui_.translationPreviewWidget->hide();
    }
    if (this->ui_.translationPreviewLabel != nullptr)
    {
        this->ui_.translationPreviewLabel->clear();
    }
}

void SplitInput::scheduleOutgoingTranslationPreview(const QString &text)
{
    this->pendingOutgoingTranslationText_ = text;
    this->outgoingTranslationPreviewTimer_.start();
}

void SplitInput::updateOutgoingTranslationPreview()
{
    const auto mode =
        normalizedOutgoingTranslationMode(this->outgoingTranslationMode());
    if (mode == QLatin1String(OUTGOING_TRANSLATION_OFF) ||
        this->ui_.translationPreviewWidget == nullptr)
    {
        this->clearOutgoingTranslationPreview();
        return;
    }

    const auto body = this->currentOutgoingMessageBody().trimmed();
    if (!this->shouldTranslateOutgoingMessage(body))
    {
        this->clearOutgoingTranslationPreview();
        return;
    }

    const auto targetLanguage = normalizedTranslationTargetLanguage(
        this->outgoingTranslationTargetLanguage());
    const auto targetName = translationLanguageName(targetLanguage);

    if (this->outgoingTranslationPreviewSource_ == body &&
        this->outgoingTranslationPreviewTarget_ == targetLanguage &&
        !this->outgoingTranslationPreviewText_.isEmpty())
    {
        this->ui_.translationPreviewLabel->setText(QStringLiteral("%1: %2").arg(
            targetName, this->outgoingTranslationPreviewText_));
        this->ui_.translationPreviewWidget->show();
        return;
    }

    this->ui_.translationPreviewLabel->setText(
        uiText(QStringLiteral("Translating to %1...")).arg(targetName));
    this->ui_.translationPreviewWidget->show();
    this->scheduleOutgoingTranslationPreview(body);
}

void SplitInput::applyOutgoingTranslationPreview()
{
    const auto body = this->pendingOutgoingTranslationText_.trimmed();
    if (!this->shouldTranslateOutgoingMessage(body))
    {
        this->clearOutgoingTranslationPreview();
        return;
    }

    const auto targetLanguage = normalizedTranslationTargetLanguage(
        this->outgoingTranslationTargetLanguage());
    const auto targetName = translationLanguageName(targetLanguage);
    const auto generation = ++this->outgoingTranslationGeneration_;
    requestTextTranslation(
        body, targetLanguage, this,
        [this, generation, body, targetLanguage,
         targetName](const TranslationResult &result) {
            if (generation != this->outgoingTranslationGeneration_ ||
                body != this->currentOutgoingMessageBody().trimmed() ||
                targetLanguage !=
                    normalizedTranslationTargetLanguage(
                        this->outgoingTranslationTargetLanguage()))
            {
                return;
            }

            this->outgoingTranslationPreviewSource_ = body;
            this->outgoingTranslationPreviewTarget_ = targetLanguage;
            this->outgoingTranslationPreviewText_ =
                result.translatedText.trimmed();
            this->ui_.translationPreviewLabel->setText(
                QStringLiteral("%1: %2").arg(
                    targetName, this->outgoingTranslationPreviewText_));
            this->ui_.translationPreviewWidget->show();
        },
        [this, generation](const QString &) {
            if (generation != this->outgoingTranslationGeneration_)
            {
                return;
            }
            this->ui_.translationPreviewLabel->setText(
                uiText(QStringLiteral("Could not translate this draft.")));
            this->ui_.translationPreviewWidget->show();
        },
        [] {});
}

void SplitInput::updateOutgoingTranslationButton()
{
    if (this->ui_.outgoingTranslateButton == nullptr)
    {
        return;
    }

    const auto mode =
        normalizedOutgoingTranslationMode(this->outgoingTranslationMode());
    const auto targetLanguage = normalizedTranslationTargetLanguage(
        this->outgoingTranslationTargetLanguage());
    const auto targetName = translationLanguageName(targetLanguage);

    std::optional<QColor> buttonColor;
    if (mode != QLatin1String(OUTGOING_TRANSLATION_OFF))
    {
        buttonColor = QColor(255, 138, 0);
    }
    this->ui_.outgoingTranslateButton->setColor(buttonColor);
    this->ui_.outgoingTranslateButton->setToolTip(
        uiText(QStringLiteral("Outgoing translation: %1\nTarget: %2"))
            .arg(outgoingTranslationModeLabel(mode), targetName));
}

void SplitInput::openOutgoingTranslationMenu()
{
    auto *menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);

    auto *modeGroup = new QActionGroup(menu);
    modeGroup->setExclusive(true);
    auto addMode = [&](const QString &label, const QString &value) {
        auto *action = menu->addAction(label);
        action->setCheckable(true);
        action->setChecked(normalizedOutgoingTranslationMode(
                               this->outgoingTranslationMode()) == value);
        modeGroup->addAction(action);
        QObject::connect(action, &QAction::triggered, this, [this, value] {
            getSettings()->setOutgoingTranslationModeForChannel(
                this->outgoingTranslationChannelName(), value);
            this->updateOutgoingTranslationButton();
            this->updateOutgoingTranslationPreview();
        });
    };

    addMode("Off", QStringLiteral("off"));
    addMode("Preview only", QStringLiteral("preview"));
    addMode("Translate on send", QStringLiteral("send"));
    menu->addSeparator();

    auto *targetMenu = menu->addMenu(uiText("Target language"));
    auto *languageGroup = new QActionGroup(targetMenu);
    languageGroup->setExclusive(true);
    const auto currentTarget = normalizedTranslationTargetLanguage(
        this->outgoingTranslationTargetLanguage());

    auto addLanguageAction = [&](QMenu *parent,
                                 const TranslationLanguage &language) {
        auto *action = parent->addAction(language.name);
        action->setCheckable(true);
        action->setChecked(language.code == currentTarget);
        languageGroup->addAction(action);
        QObject::connect(
            action, &QAction::triggered, this, [this, code = language.code] {
                getSettings()->setOutgoingTranslationTargetLanguageForChannel(
                    this->outgoingTranslationChannelName(), code);
                this->outgoingTranslationPreviewSource_.clear();
                this->updateOutgoingTranslationButton();
                this->updateOutgoingTranslationPreview();
            });
    };

    static const std::vector<QString> commonLanguages{
        QStringLiteral("en"),    QStringLiteral("es"),    QStringLiteral("pt"),
        QStringLiteral("fr"),    QStringLiteral("de"),    QStringLiteral("it"),
        QStringLiteral("nl"),    QStringLiteral("pl"),    QStringLiteral("tr"),
        QStringLiteral("ru"),    QStringLiteral("ja"),    QStringLiteral("ko"),
        QStringLiteral("zh-cn"), QStringLiteral("zh-tw"), QStringLiteral("ar"),
    };
    const auto isCommonLanguage = [](const QString &code) {
        return std::ranges::find(commonLanguages, code) !=
               commonLanguages.end();
    };

    const auto &languages = supportedTranslationLanguages();
    for (const auto &code : commonLanguages)
    {
        const auto it =
            std::ranges::find_if(languages, [&](const auto &language) {
                return language.code == code;
            });
        if (it != languages.end())
        {
            addLanguageAction(targetMenu, *it);
        }
    }

    targetMenu->addSeparator();
    auto *moreMenu = targetMenu->addMenu(uiText("More languages"));
    auto *aToFMenu = moreMenu->addMenu("A - F");
    auto *gToMMenu = moreMenu->addMenu("G - M");
    auto *nToZMenu = moreMenu->addMenu("N - Z");
    for (const auto &language : languages)
    {
        if (isCommonLanguage(language.code))
        {
            continue;
        }

        const auto first = language.name.isEmpty()
                               ? QChar('N')
                               : language.name.front().toUpper();
        if (first <= QChar('F'))
        {
            addLanguageAction(aToFMenu, language);
        }
        else if (first <= QChar('M'))
        {
            addLanguageAction(gToMMenu, language);
        }
        else
        {
            addLanguageAction(nToZMenu, language);
        }
    }

    menu->popup(this->ui_.outgoingTranslateButton->mapToGlobal(
        QPoint(0, this->ui_.outgoingTranslateButton->height())));
}

void SplitInput::updateCompletionPopup()
{
    if (this->updatingCommandCompletionText_)
    {
        return;
    }

    auto *channel = this->split_->getSelectedChannel().get();
    auto *tc = dynamic_cast<TwitchChannel *>(channel);
    bool showEmoteCompletion = getSettings()->emoteCompletionWithColon;
    bool showUsernameCompletion =
        tc != nullptr && getSettings()->showUsernameCompletionMenu;
    bool showCommandCompletion =
        channel != nullptr && getSettings()->showCommandSuggestions;
    auto &edit = *this->ui_.textEdit;
    const auto text = edit.toPlainText();
    const auto cursorPosition = edit.textCursor().position();
    this->updateCommandArgumentHint(text, cursorPosition);
    if (!showEmoteCompletion && !showUsernameCompletion &&
        !showCommandCompletion)
    {
        this->resetCommandCompletionSession();
        this->hideCompletionPopup();
        return;
    }

    // check if in completion prefix
    auto position = cursorPosition - 1;

    if (text.length() == 0 || position == -1)
    {
        this->resetCommandCompletionSession();
        this->hideCompletionPopup();
        return;
    }

    if (this->commandCompletionSession_.active &&
        this->commandCompletionSession_.inserted)
    {
        const auto start = this->commandCompletionSession_.start;
        const auto end = this->commandCompletionSession_.end;
        if (start >= 0 && end <= text.size() && start < end &&
            cursorPosition == end)
        {
            const auto currentCompletion = text.mid(start, end - start);
            const auto stillCycling = std::any_of(
                this->commandCompletionSuggestions_.begin(),
                this->commandCompletionSuggestions_.end(),
                [&](const auto &suggestion) {
                    return currentCompletion == suggestion.completion + ' ';
                });
            if (stillCycling)
            {
                this->hideCompletionPopup();
                this->renderCommandCompletion();
                return;
            }
        }
    }

    if (showCommandCompletion && cursorPosition > 0)
    {
        const auto beforeCursor = text.left(cursorPosition);
        qsizetype commandStart = 0;
        while (commandStart < beforeCursor.size() &&
               beforeCursor.at(commandStart).isSpace())
        {
            ++commandStart;
        }

        if (commandStart < beforeCursor.size())
        {
            const auto prefix = beforeCursor.at(commandStart);
            const auto isSlash = prefix == '/' || prefix == '.';
            const auto queryPreview = beforeCursor.mid(commandStart);
            const auto selectedChannel = this->split_->getSelectedChannel();
            const bool potatChannel =
                getSettings()->includePotatCommands &&
                selectedChannel != nullptr &&
                selectedChannel->getType() == Channel::Type::Twitch;
            auto *potat = potatChannel ? getApp()->getPotatCommands() : nullptr;
            if (potat != nullptr)
            {
                potat->ensureChannel(selectedChannel->getName());
            }
            const auto isBot =
                queryPreview.startsWith('$') ||
                (potatChannel &&
                 (queryPreview.startsWith('#') ||
                  (potat != nullptr &&
                   potat->suggestionQuery(selectedChannel->getName(),
                                          queryPreview))));
            const auto commandLength = beforeCursor.size() - commandStart;
            if ((isSlash || isBot) &&
                !beforeCursor.mid(commandStart).contains(QChar(' ')) &&
                !beforeCursor.mid(commandStart).contains(QChar('\n')) &&
                (isBot || commandLength >= 2))
            {
                const auto query = beforeCursor.mid(commandStart);
                auto commandEnd = cursorPosition;
                if (isBot)
                {
                    while (commandEnd < text.size() &&
                           !text.at(commandEnd).isSpace())
                    {
                        ++commandEnd;
                    }
                }
                if (this->updateCommandCompletion(query, int(commandStart),
                                                  int(commandEnd)))
                {
                    return;
                }
            }
        }
    }

    this->resetCommandCompletionSession();

    for (int i = std::clamp(position, 0, (int)text.length() - 1); i >= 0; i--)
    {
        if (text[i] == ' ')
        {
            this->hideCompletionPopup();
            return;
        }

        if (text[i] == ':' && showEmoteCompletion)
        {
            if (i == 0 || text[i - 1].isSpace())
            {
                this->showCompletionPopup(text.mid(i, position - i + 1),
                                          CompletionKind::Emote);
            }
            else
            {
                this->hideCompletionPopup();
            }
            return;
        }

        if (text[i] == '@' && showUsernameCompletion)
        {
            if (i == 0 || text[i - 1].isSpace())
            {
                this->showCompletionPopup(text.mid(i, position - i + 1),
                                          CompletionKind::User);
            }
            else
            {
                this->hideCompletionPopup();
            }
            return;
        }
    }

    this->hideCompletionPopup();
}

bool SplitInput::updateCommandCompletion(const QString &query, int start,
                                         int end)
{
    if (this->ui_.commandCompletionWidget == nullptr)
    {
        return false;
    }

    const bool catalogQuery =
        query.startsWith(QChar('#')) || query.startsWith(QChar('$'));
    const Channel *completionChannel =
        catalogQuery ? this->split_->getSelectedChannel().get()
                     : this->split_->getChannel().get();
    completion::CommandSource source(
        std::make_unique<completion::CommandStrategy>(false), nullptr,
        completionChannel);
    source.update(query);

    this->commandCompletionSuggestions_.clear();
    for (const auto &command : source.output())
    {
        const auto prefix =
            command.prefix.isEmpty() ? QStringLiteral("/") : command.prefix;
        this->commandCompletionSuggestions_.push_back({
            .completion = prefix + command.name,
            .usage = command.usage,
        });
    }

    if (this->commandCompletionSuggestions_.empty())
    {
        const auto selectedChannel = this->split_->getSelectedChannel();
        if ((query.startsWith(QChar('#')) ||
             (getApp()->getPotatCommands() != nullptr &&
              getApp()->getPotatCommands()->suggestionQuery(
                  selectedChannel == nullptr ? QString{}
                                             : selectedChannel->getName(),
                  query))) &&
            getSettings()->includePotatCommands && selectedChannel != nullptr &&
            selectedChannel->getType() == Channel::Type::Twitch)
        {
            if (auto *potat = getApp()->getPotatCommands(); potat != nullptr)
            {
                const auto login = selectedChannel->getName();
                const bool waitingForChannel = !potat->channelReady(login) &&
                                               potat->isChannelLoading(login) &&
                                               query.startsWith('#');
                const bool waitingForCatalog = potat->isJoined(login) &&
                                               potat->commands().empty() &&
                                               potat->isLoading();
                if (waitingForChannel || waitingForCatalog)
                {
                    this->showCommandCompletionStatus(
                        uiText(QStringLiteral("Loading Potat commands…")));
                    return true;
                }
            }
        }
        if (query.startsWith(QChar('$')) &&
            getSettings()->includeSupibotCommands &&
            selectedChannel != nullptr &&
            selectedChannel->getType() == Channel::Type::Twitch)
        {
            if (auto *supibot = getApp()->getSupibotCommands();
                supibot != nullptr && supibot->isLoading() &&
                (supibot->commands().empty() || !supibot->channelListReady()))
            {
                this->showCommandCompletionStatus(
                    uiText(QStringLiteral("Loading Supibot commands…")));
                return true;
            }
        }
        this->resetCommandCompletionSession();
        return false;
    }

    this->commandCompletionSelectedIndex_ = 0;
    this->commandCompletionSession_ = {
        .active = true,
        .inserted = false,
        .selectionChanged = false,
        .query = query,
        .start = start,
        .end = end,
    };
    this->hideCompletionPopup();
    this->renderCommandCompletion();
    return true;
}

void SplitInput::renderCommandCompletion()
{
    if (this->ui_.commandCompletionWidget == nullptr)
    {
        return;
    }

    const auto count = int(this->commandCompletionSuggestions_.size());
    if (count <= 0)
    {
        this->hideCommandCompletion();
        return;
    }

    this->commandCompletionSelectedIndex_ =
        std::clamp(this->commandCompletionSelectedIndex_, 0, count - 1);
    auto first = this->commandCompletionSelectedIndex_ - 1;
    first = std::clamp(
        first, 0,
        std::max(0, count - int(this->ui_.commandCompletionRows.size())));

    for (size_t rowIndex = 0; rowIndex < this->ui_.commandCompletionRows.size();
         ++rowIndex)
    {
        auto *row = this->ui_.commandCompletionRows[rowIndex];
        if (row == nullptr)
        {
            continue;
        }

        const auto actualIndex = first + int(rowIndex);
        if (actualIndex >= count)
        {
            row->hide();
            row->setProperty("commandCompletionIndex", -1);
            continue;
        }

        const auto &suggestion =
            this->commandCompletionSuggestions_[actualIndex];
        const auto selected =
            actualIndex == this->commandCompletionSelectedIndex_;
        row->setProperty("commandCompletionIndex", actualIndex);
        row->setEntry(suggestion.completion, suggestion.usage, selected);
        row->setCursor(Qt::PointingHandCursor);
        row->show();
    }

    this->ui_.commandCompletionWidget->show();
}

void SplitInput::hideCommandCompletion()
{
    if (this->ui_.commandCompletionWidget != nullptr)
    {
        this->ui_.commandCompletionWidget->hide();
    }
    for (auto *row : this->ui_.commandCompletionRows)
    {
        if (row != nullptr)
        {
            row->setProperty("commandCompletionIndex", -1);
            row->hide();
        }
    }
}

bool SplitInput::moveCommandCompletionSelection(int offset)
{
    const auto count = int(this->commandCompletionSuggestions_.size());
    if (!this->commandCompletionSession_.active || count <= 0 ||
        this->ui_.commandCompletionWidget == nullptr ||
        !this->ui_.commandCompletionWidget->isVisible())
    {
        return false;
    }

    this->commandCompletionSelectedIndex_ =
        (this->commandCompletionSelectedIndex_ + offset) % count;
    if (this->commandCompletionSelectedIndex_ < 0)
    {
        this->commandCompletionSelectedIndex_ += count;
    }
    this->commandCompletionSession_.selectionChanged = true;
    this->renderCommandCompletion();
    return true;
}

void SplitInput::showCompletionPopup(const QString &text, CompletionKind kind)
{
    if (this->inputCompletionPopup_.isNull())
    {
        this->inputCompletionPopup_ = new InputCompletionPopup(this);
        this->inputCompletionPopup_->setInputAction(
            [that = QPointer(this)](const QString &text) mutable {
                if (auto *this2 = that.data())
                {
                    this2->insertCompletionText(text);
                    this2->hideCompletionPopup();
                    this2->resetCommandCompletionSession();
                }
            });
    }

    auto *popup = this->inputCompletionPopup_.data();
    assert(popup);

    popup->updateCompletion(text, kind, this->split_->getSelectedChannel());
    if (!popup->hasResults())
    {
        return;
    }

    auto pos = this->mapToGlobal(QPoint{0, 0}) - QPoint(0, popup->height()) +
               QPoint((this->width() - popup->width()) / 2, 0);

    if (const auto *screen = this->screen())
    {
        const auto bounds = screen->availableGeometry();
        pos.setX(std::clamp(pos.x(), bounds.left(),
                            std::max(bounds.left(), bounds.right() - popup->width() + 1)));
        pos.setY(std::clamp(pos.y(), bounds.top(),
                            std::max(bounds.top(), bounds.bottom() - popup->height() + 1)));
    }

    popup->move(pos);
    popup->show();
}

void SplitInput::hideCompletionPopup()
{
    if (auto *popup = this->inputCompletionPopup_.data())
    {
        popup->hide();
    }
}

void SplitInput::insertCompletionText(const QString &input_)
{
    auto &edit = *this->ui_.textEdit;
    auto input = input_ + ' ';

    auto text = edit.toPlainText();
    auto position = edit.textCursor().position() - 1;

    for (int i = std::clamp(position, 0, (int)text.length() - 1); i >= 0; i--)
    {
        bool done = false;
        if (text[i] == ':')
        {
            done = true;
        }
        else if (text[i] == '@')
        {
            const auto userMention =
                formatUserMention(input_, edit.isFirstWord(),
                                  getSettings()->mentionUsersWithComma);
            input = "@" + userMention + " ";
            done = true;
        }

        if (done)
        {
            auto cursor = edit.textCursor();
            cursor.setPosition(i);
            cursor.setPosition(position + 1, QTextCursor::KeepAnchor);
            cursor.insertText(input);

            edit.setTextCursor(cursor);
            break;
        }
    }
}

bool SplitInput::handleCommandCompletionKey(QKeyEvent *event)
{
    if (!this->commandCompletionSession_.active ||
        this->commandCompletionSuggestions_.empty() ||
        this->ui_.commandCompletionWidget == nullptr ||
        !this->ui_.commandCompletionWidget->isVisible())
    {
        return false;
    }

    const auto key = event->key();
    if (key == Qt::Key_Enter || key == Qt::Key_Return)
    {
        this->resetCommandCompletionSession();
        return false;
    }

    if (key == Qt::Key_Escape)
    {
        this->resetCommandCompletionSession();
        return true;
    }

    if (key == Qt::Key_Down)
    {
        return this->moveCommandCompletionSelection(1);
    }

    if (key == Qt::Key_Up)
    {
        return this->moveCommandCompletionSelection(-1);
    }

    const auto isBacktab =
        key == Qt::Key_Backtab ||
        (key == Qt::Key_Tab && (event->modifiers() & Qt::ShiftModifier));
    if (key != Qt::Key_Tab && key != Qt::Key_Backtab)
    {
        return false;
    }

    if (!this->commandCompletionSession_.selectionChanged)
    {
        if (isBacktab)
        {
            this->moveCommandCompletionSelection(-1);
        }
        else if (this->commandCompletionSession_.inserted)
        {
            this->moveCommandCompletionSelection(1);
        }
    }

    this->commandCompletionSelectedIndex_ =
        std::clamp(this->commandCompletionSelectedIndex_, 0,
                   int(this->commandCompletionSuggestions_.size()) - 1);
    const auto completion = this->commandCompletionSuggestions_
                                [this->commandCompletionSelectedIndex_]
                                    .completion;
    if (completion.isEmpty())
    {
        return true;
    }

    this->insertCommandCompletionText(completion, true);
    return true;
}

void SplitInput::insertCommandCompletionText(const QString &completion,
                                             bool keepPopup)
{
    auto &edit = *this->ui_.textEdit;
    auto text = edit.toPlainText();
    auto start = this->commandCompletionSession_.start;
    auto end = this->commandCompletionSession_.end;

    if (!this->commandCompletionSession_.active)
    {
        const auto cursorPosition = edit.textCursor().position();
        const auto beforeCursor = text.left(cursorPosition);
        start = 0;
        while (start < beforeCursor.size() && beforeCursor.at(start).isSpace())
        {
            ++start;
        }
        end = cursorPosition;
    }

    const auto textSize = int(text.size());
    start = std::clamp(start, 0, textSize);
    end = std::clamp(end, start, textSize);

    const auto input = completion + ' ';
    auto cursor = edit.textCursor();
    this->updatingCommandCompletionText_ = true;
    edit.setPlainText(text.remove(start, end - start).insert(start, input));
    cursor.setPosition(start + input.size());
    edit.setTextCursor(cursor);
    this->updatingCommandCompletionText_ = false;

    if (keepPopup)
    {
        this->commandCompletionSession_.active = true;
        this->commandCompletionSession_.inserted = true;
        this->commandCompletionSession_.selectionChanged = false;
        this->commandCompletionSession_.start = start;
        this->commandCompletionSession_.end = start + int(input.size());
        this->renderCommandCompletion();
    }
    else
    {
        this->resetCommandCompletionSession();
    }
    this->updateCommandArgumentHint(edit.toPlainText(),
                                    edit.textCursor().position());
}

void SplitInput::resetCommandCompletionSession()
{
    this->commandCompletionSession_ = {};
    this->commandCompletionSuggestions_.clear();
    this->commandCompletionSelectedIndex_ = 0;
    this->hideCommandCompletion();
}

void SplitInput::showCommandCompletionStatus(const QString &text)
{
    this->commandCompletionSession_ = {};
    this->commandCompletionSuggestions_.clear();
    this->commandCompletionSelectedIndex_ = 0;
    for (size_t index = 0; index < this->ui_.commandCompletionRows.size();
         ++index)
    {
        auto *row = this->ui_.commandCompletionRows[index];
        if (row == nullptr)
        {
            continue;
        }
        row->setProperty("commandCompletionIndex", -1);
        if (index == 0)
        {
            row->setEntry({}, text, false);
            row->setToolTip({});
            row->setCursor(Qt::ArrowCursor);
            row->show();
        }
        else
        {
            row->hide();
        }
    }
    this->ui_.commandCompletionWidget->show();
}

void SplitInput::updateCommandArgumentHint(const QString &text,
                                           int cursorPosition)
{
    auto clear = [this] {
        this->ui_.textEdit->setGhostText({});
    };
    if (!getSettings()->showCommandSuggestions || cursorPosition < 0 ||
        cursorPosition != text.size() ||
        this->ui_.textEdit->textCursor().hasSelection())
    {
        clear();
        return;
    }

    auto start = 0;
    while (start < text.size() && text.at(start).isSpace() &&
           text.at(start) != QChar('\n'))
    {
        ++start;
    }
    if (start >= text.size())
    {
        clear();
        return;
    }
    const auto channel = this->split_->getSelectedChannel();
    auto commandEnd = start;
    while (commandEnd < text.size() && !text.at(commandEnd).isSpace())
    {
        ++commandEnd;
    }
    const auto command = text.mid(start, commandEnd - start);
    const bool supibot = command.startsWith(QChar('$'));
    auto *potatCommands = getApp()->getPotatCommands();
    const bool potat =
        channel != nullptr && channel->getType() == Channel::Type::Twitch &&
        potatCommands != nullptr &&
        (command.startsWith(QChar('#')) ||
         potatCommands->suggestionQuery(channel->getName(), command));
    if ((potat && !getSettings()->includePotatCommands) ||
        (supibot && !getSettings()->includeSupibotCommands) ||
        (!potat && !supibot))
    {
        clear();
        return;
    }

    if (command.size() < 2 || text.mid(commandEnd).contains(QChar('\n')))
    {
        clear();
        return;
    }

    if (this->commandHintKey_.compare(command, Qt::CaseInsensitive) != 0 ||
        this->commandHintChannel_.lock() != channel)
    {
        this->commandHintKey_ = command;
        this->commandHintChannel_ = channel;
        this->resolvedCommandHint_.reset();
        this->resolvedSupibotDescription_.clear();

        completion::CommandSource source(
            std::make_unique<completion::CommandStrategy>(false), nullptr,
            channel.get());
        source.update(command);
        const auto exact =
            std::ranges::find_if(source.output(), [&](const auto &item) {
                return (item.prefix + item.name)
                           .compare(command, Qt::CaseInsensitive) == 0;
            });
        if (exact != source.output().end())
        {
            if (potat && exact->argumentHint)
            {
                this->resolvedCommandHint_ = exact->argumentHint;
            }
            else
            {
                this->resolvedSupibotDescription_ = exact->usage;
            }
        }
    }

    if (potat && this->resolvedCommandHint_)
    {
        const auto arguments = text.mid(commandEnd);
        bool appendDirectly = false;
        const auto remaining = completion::remainingCommandUsage(
            *this->resolvedCommandHint_, arguments, &appendDirectly);
        if (remaining.isEmpty())
        {
            clear();
            return;
        }
        const auto separator =
            appendDirectly || (!text.isEmpty() && text.back().isSpace())
                ? QString{}
                : QStringLiteral(" ");
        this->ui_.textEdit->setGhostText(separator + remaining);
        return;
    }

    if (!potat && !supibot)
    {
        clear();
        return;
    }
    if (this->resolvedSupibotDescription_.isEmpty() ||
        !text.mid(commandEnd).trimmed().isEmpty())
    {
        clear();
        return;
    }
    const auto separator = !text.isEmpty() && text.back().isSpace()
                               ? QString{}
                               : QStringLiteral(" ");
    this->ui_.textEdit->setGhostText(separator +
                                     this->resolvedSupibotDescription_);
}

bool SplitInput::hasSelection() const
{
    return this->ui_.textEdit->textCursor().hasSelection();
}

void SplitInput::clearSelection() const
{
    auto cursor = this->ui_.textEdit->textCursor();
    cursor.clearSelection();
    this->ui_.textEdit->setTextCursor(cursor);
}

bool SplitInput::isEditFirstWord() const
{
    return this->ui_.textEdit->isFirstWord();
}

QString SplitInput::getInputText() const
{
    return this->ui_.textEdit->toPlainText();
}

void SplitInput::insertText(const QString &text)
{
    this->ui_.textEdit->insertPlainText(text);
}

void SplitInput::hide()
{
    if (this->isHidden())
    {
        return;
    }

    this->hidden = true;
    this->setMaximumHeight(0);
    this->relayoutParentWidgets();
}

void SplitInput::show()
{
    if (!this->isHidden())
    {
        return;
    }

    this->hidden = false;
    this->setMaximumHeight(this->scaledMaxHeight());
    this->relayoutParentWidgets();

    if (dynamic_cast<TwitchChannel *>(
            this->split_->getSelectedChannel().get()) != nullptr &&
        getSettings()->enableChannelPointsDisplay)
    {
        this->split_->scheduleDeferredTwitchRefresh(true);
    }
}

bool SplitInput::isHidden() const
{
    return this->hidden;
}

bool SplitInput::isInHistorySearch() const
{
    return this->inHistorySearch;
}

void SplitInput::setInputText(const QString &newInputText)
{
    this->ui_.textEdit->setPlainText(newInputText);
}

void SplitInput::editTextChanged()
{
    if (!this->ui_.textEdit->document()->isEmpty())
        ++this->inputRevision_;
    auto *app = getApp();

    // set textLengthLabel value
    QString text = this->ui_.textEdit->toPlainText();

    if (this->shouldPreventInput(text))
    {
        this->ui_.textEdit->setPlainText(
            codepointSlice(text, 0, TWITCH_MESSAGE_LIMIT).toString());
        this->ui_.textEdit->moveCursor(QTextCursor::EndOfBlock);
        return;
    }

    if (text.startsWith("/r ", Qt::CaseInsensitive) &&
        this->split_->getSelectedChannel()->isTwitchChannel())
    {
        auto lastUser = app->getTwitch()->getLastUserThatWhisperedMe();
        if (!lastUser.isEmpty())
        {
            this->ui_.textEdit->setPlainText("/w " + lastUser + text.mid(2));
            this->ui_.textEdit->moveCursor(QTextCursor::EndOfBlock);
        }
    }
    else
    {
        this->textChanged.invoke(text);
        this->updateNukePreview(text);

        text = text.trimmed();
        const auto channel = this->split_->getChannel();
        text = app->getCommands()->execCommand(text, channel, true);
    }

    this->updateOutgoingTranslationPreview();
    const auto textLength = codepointLength(text);

    QList<QTextEdit::ExtraSelection> selections;
    if (this->enableInlineReplying_ && this->replyTarget_ != nullptr)
    {
        const auto prefix = "@" + this->replyTarget_->displayName;
        const auto input = this->ui_.textEdit->toPlainText();
        if (input == prefix || input.startsWith(prefix + ' '))
        {
            QTextCursor cursor(this->ui_.textEdit->document());
            cursor.setPosition(
                static_cast<int>(qMin(input.size(), prefix.size() + 1)),
                QTextCursor::KeepAnchor);
            QTextCharFormat format;
            format.setForeground(
                this->theme->messages.textColors.chatPlaceholder);
            selections.append({.cursor = cursor, .format = format});
        }
    }
    if (textLength > 0 &&
        getSettings()->messageOverflow.getValue() == MessageOverflow::Highlight)
    {
        QTextCursor cursor = this->ui_.textEdit->textCursor();
        QTextCharFormat format;

        const auto limitPosition = static_cast<int>(
            textLength > TWITCH_MESSAGE_LIMIT
                ? codepointSlice(text, 0, TWITCH_MESSAGE_LIMIT).size()
                : text.length());

        cursor.setPosition(limitPosition, QTextCursor::MoveAnchor);
        cursor.movePosition(QTextCursor::Start, QTextCursor::KeepAnchor);
        selections.append({cursor, format});

        if (textLength > TWITCH_MESSAGE_LIMIT)
        {
            cursor.setPosition(limitPosition, QTextCursor::MoveAnchor);
            cursor.movePosition(QTextCursor::End, QTextCursor::KeepAnchor);
            format.setForeground(Qt::red);
            selections.append({cursor, format});
        }
    }

    if (!text.isEmpty() && this->inHistorySearch &&
        !this->historySearchFailed && !this->historySearchQuery.isEmpty())
    {
        auto matchIdx =
            text.indexOf(this->historySearchQuery, 0, Qt::CaseInsensitive);
        if (matchIdx >= 0)
        {
            QTextCursor cursor = this->ui_.textEdit->textCursor();
            QTextCharFormat format;
            format.setBackground(
                getTheme()->splits.input.searchHighlightBackground);
            format.setUnderlineStyle(QTextCharFormat::SingleUnderline);

            cursor.setPosition(static_cast<int>(matchIdx),
                               QTextCursor::MoveAnchor);
            cursor.setPosition(
                static_cast<int>(matchIdx + this->historySearchQuery.size()),
                QTextCursor::KeepAnchor);
            selections.append({.cursor = cursor, .format = format});
        }
    }

    // block reemit of QTextEdit::textChanged()
    {
        const QSignalBlocker b(this->ui_.textEdit);
        this->ui_.textEdit->setExtraSelections(selections);
    }

    QString labelText;

    if (textLength > 0 && getSettings()->showMessageLength)
    {
        labelText = QString::number(textLength);
        if (textLength > TWITCH_MESSAGE_LIMIT)
        {
            this->ui_.textEditLength->setStyleSheet("color: red");
        }
        else
        {
            this->ui_.textEditLength->setStyleSheet("");
        }
    }
    else
    {
        labelText = "";
    }

    this->ui_.textEditLength->setText(labelText);
    this->updateActionRowCompactness();

    bool hasReply = false;
    if (this->enableInlineReplying_)
    {
        if (this->replyTarget_ != nullptr)
        {
            // Check if the input still starts with @username. If not, don't reply.
            //
            // We need to verify that
            // 1. the @username prefix exists and
            // 2. if a character exists after the @username, it is a space
            QString replyPrefix = "@" + this->replyTarget_->displayName;
            if (!text.startsWith(replyPrefix) ||
                (text.length() > replyPrefix.length() &&
                 text.at(replyPrefix.length()) != ' '))
            {
                this->clearReplyTarget();
            }
        }

        // Show/hide reply label if inline replies are possible
        hasReply = this->replyTarget_ != nullptr;
    }

    this->ui_.replyWrapper->setVisible(hasReply);
    this->ui_.replyLabel->setVisible(hasReply);
    this->ui_.cancelReplyButton->setVisible(hasReply);
}

void SplitInput::paintEvent(QPaintEvent * /*event*/)
{
    QPainter painter(this);

    const auto borderColor =
        this->theme->isLightTheme() ? QColor(0xcccccc) : QColor(0x333333);

    const auto drawBorder = [&painter, &borderColor](QRect rect) {
        if (rect.isEmpty())
        {
            return;
        }

        painter.fillRect(rect.left(), rect.top(), rect.width(), 1, borderColor);
        painter.fillRect(rect.left(), rect.bottom(), rect.width(), 1,
                         borderColor);
        painter.fillRect(rect.left(), rect.top(), 1, rect.height(),
                         borderColor);
        painter.fillRect(rect.right(), rect.top(), 1, rect.height(),
                         borderColor);
    };

    const auto inputBoxRect = this->ui_.inputWrapper->geometry();
    painter.fillRect(inputBoxRect, this->inputBackground());
    drawBorder(inputBoxRect);

    if (this->enableInlineReplying_ && this->replyTarget_ != nullptr)
    {
        const auto replyRect = this->ui_.replyWrapper->geometry();
        painter.fillRect(replyRect, this->theme->splits.input.background);
        drawBorder(replyRect);

        painter.setPen(borderColor);
        QPoint replyLabelBorderStart(
            replyRect.x(),
            replyRect.y() + this->ui_.replyHbox->geometry().height());
        QPoint replyLabelBorderEnd(replyRect.right() - 1,
                                   replyLabelBorderStart.y());
        painter.drawLine(replyLabelBorderStart, replyLabelBorderEnd);
    }
}

void SplitInput::resizeEvent(QResizeEvent *event)
{
    (void)event;

    if (this->height() == this->maximumHeight())
    {
        this->ui_.textEdit->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    }
    else
    {
        this->ui_.textEdit->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    }

    this->ui_.replyMessage->setWidth(this->replyMessageWidth());
    this->updateActionRowCompactness();
}

void SplitInput::giveFocus(Qt::FocusReason reason)
{
    this->ui_.textEdit->setFocus(reason);
}

void SplitInput::setReply(MessagePtr target, std::weak_ptr<Channel> channel)
{
#if MOLTORINO_ENABLE_CHANNEL_POINT_REWARDS
    if (target && this->channelPointRewardPromptSubmit_)
    {
        this->hideChannelPointRewardPrompt();
    }
#endif
    auto oldParent = this->replyTarget_;
    if (this->enableInlineReplying_ && oldParent)
    {
        // Remove old reply prefix
        auto replyPrefix = "@" + oldParent->displayName;
        auto plainText = this->ui_.textEdit->toPlainText().trimmed();
        if (plainText.startsWith(replyPrefix))
        {
            plainText.remove(0, replyPrefix.length());
        }
        this->ui_.textEdit->setPlainText(plainText.trimmed());
        this->ui_.textEdit->moveCursor(QTextCursor::EndOfBlock);
        this->ui_.textEdit->resetCompletion();
    }

    if (target != nullptr)
    {
        this->replyTarget_ = std::move(target);
        this->replyChannel_ = std::move(channel);

        if (this->enableInlineReplying_)
        {
            this->ui_.replyMessage->setWidth(this->replyMessageWidth());
            this->ui_.replyMessage->setMessage(this->replyTarget_);

            // add spacing between reply box and input box
            this->ui_.vbox->setSpacing(this->marginForTheme());
            if (!this->isHidden())
            {
                // update maximum height to give space for message
                this->setMaximumHeight(this->scaledMaxHeight());
            }

            // Only enable reply label if inline replying
            auto replyPrefix = "@" + this->replyTarget_->displayName;
            this->ui_.textEdit->setIgnoredCompletionPrefix(replyPrefix + ' ');
            auto plainText = this->ui_.textEdit->toPlainText().trimmed();

            // This makes it so if plainText contains "@StreamerFan" and
            // we are replying to "@Streamer" we don't just leave "Fan"
            // in the text box
            if (plainText.startsWith(replyPrefix))
            {
                if (plainText.length() > replyPrefix.length())
                {
                    if (plainText.at(replyPrefix.length()) == ',' ||
                        plainText.at(replyPrefix.length()) == ' ')
                    {
                        plainText.remove(0, replyPrefix.length() + 1);
                    }
                }
                else
                {
                    plainText.remove(0, replyPrefix.length());
                }
            }
            if (!plainText.isEmpty() && !plainText.startsWith(' '))
            {
                replyPrefix.append(' ');
            }
            this->ui_.textEdit->setPlainText(replyPrefix + plainText + " ");
            this->ui_.textEdit->moveCursor(QTextCursor::EndOfBlock);
            this->ui_.textEdit->resetCompletion();
            this->ui_.replyLabel->setText(uiText("Replying to @") +
                                          this->replyTarget_->displayName);
            this->relayoutParentWidgets();
        }
    }
    else
    {
        this->replyTarget_.reset();
        this->replyChannel_.reset();

        if (this->enableInlineReplying_)
        {
            this->clearReplyTarget();
        }
    }
}

void SplitInput::setPlaceholderText(const QString &text)
{
    this->ui_.textEdit->setPlaceholderText(text);
}

void SplitInput::clearInput()
{
    this->currMsg_ = "";
    this->stopHistorySearchIfNecessary();
    this->ui_.textEdit->setText("");
    this->ui_.textEdit->moveCursor(QTextCursor::Start);
    if (this->enableInlineReplying_)
    {
        this->clearReplyTarget();
    }
}

void SplitInput::clearReplyTarget()
{
    this->ui_.textEdit->setIgnoredCompletionPrefix({});
    this->replyTarget_.reset();
    this->ui_.replyMessage->clearMessage();
    this->ui_.vbox->setSpacing(0);
    if (!this->isHidden())
    {
        this->setMaximumHeight(this->scaledMaxHeight());
    }
    this->relayoutParentWidgets();
}

bool SplitInput::shouldPreventInput(const QString &text) const
{
    if (getSettings()->messageOverflow.getValue() != MessageOverflow::Prevent)
    {
        return false;
    }

    auto channel = this->split_->getSelectedChannel();

    if (channel == nullptr)
    {
        return false;
    }

    if (!channel->isTwitchChannel())
    {
        // Don't respect this setting for IRC channels as the limits might be server-specific
        return false;
    }

    return codepointLength(text) > TWITCH_MESSAGE_LIMIT;
}

int SplitInput::marginForTheme() const
{
    if (this->theme->isLightTheme())
    {
        return int(3 * this->scale());
    }
    else
    {
        return int(1 * this->scale());
    }
}

void SplitInput::applyOuterMargin()
{
    auto margin = std::max(this->marginForTheme() - 1, 0);
    this->ui_.vbox->setContentsMargins(margin, margin, margin, margin);
}

int SplitInput::replyMessageWidth() const
{
    return this->ui_.inputWrapper->width() - 1 - 10;
}

void SplitInput::updateTextEditPalette()
{
    QPalette p;

    // Placeholder text color (red / green while the own user is restricted)
    const bool light = this->theme->isLightTheme();
    auto normalPlaceholder = this->theme->messages.textColors.chatPlaceholder;
#if MOLTORINO_ENABLE_CHANNEL_POINT_REWARDS
    if (this->channelPointRewardPromptSubmit_)
    {
        normalPlaceholder = light ? QColor("#695580") : QColor("#aba1bf");
    }
#endif
    p.setColor(QPalette::PlaceholderText,
               this->ownRestrictionTint_ == 1
                   ? (light ? QColor(0xb42323) : QColor(0xff9d9d))
               : this->ownRestrictionTint_ == 2
                   ? (light ? QColor(0x1f7a35) : QColor(0x93e3a6))
                   : normalPlaceholder);

    // Text color
    p.setColor(QPalette::Text, this->theme->messages.textColors.regular);

    // Selection background color
    // An opaque chat selection (Mist-Dark) is used here too, with dark text
    const auto chatSelection = this->theme->messages.selection;
    if (chatSelection.alpha() == 255)
    {
        p.setBrush(QPalette::Highlight, chatSelection);
        auto dark = this->theme->messages.backgrounds.regular;
        dark.setAlpha(255);
        p.setColor(QPalette::HighlightedText, dark);
    }
    else
    {
        p.setBrush(QPalette::Highlight,
                   this->theme->isLightTheme()
                       ? QColor(u"#68B1FF"_s)
                       : this->theme->tabs.selected.backgrounds.regular);
    }

    // Background color
    p.setBrush(QPalette::Base, this->inputBackground());

    this->ui_.textEdit->setPalette(p);
}

QColor SplitInput::backgroundColor() const
{
    return this->backgroundColor_;
}

void SplitInput::setBackgroundColor(QColor newColor)
{
    this->backgroundColor_ = newColor;

    this->updateTextEditPalette();
    this->update();
}

std::optional<bool> SplitInput::checkSpellingOverride() const
{
    return this->checkSpellingOverride_;
}

void SplitInput::setCheckSpellingOverride(std::optional<bool> override)
{
    this->checkSpellingOverride_ = override;
    this->checkSpellingChanged();
}

bool SplitInput::shouldCheckSpelling() const
{
    if (this->checkSpellingOverride_)
    {
        return *this->checkSpellingOverride_;
    }
    return getSettings()->enableSpellChecking;
}

void SplitInput::checkSpellingChanged()
{
    this->inputHighlighter->setSpellCheckEnabled(this->shouldCheckSpelling());
    this->inputHighlighter->setEmotePreviewEnabled(
        getSettings()->showEmotesInInput);

    QTextDocument *target = nullptr;
    if (this->inputHighlighter->needsDocument())
    {
        target = this->ui_.textEdit->document();
    }

    if (this->inputHighlighter->document() != target)
    {
        this->inputHighlighter->setDocument(target);
    }
    else if (target)
    {
        this->inputHighlighter->rehighlight();
    }
}

#if MOLTORINO_ENABLE_CHANNEL_POINT_REWARDS
void SplitInput::updateRewardPromptStyle()
{
    const auto accent = this->rewardPromptColor_.isValid() ? this->rewardPromptColor_ : this->theme->accent;
    const auto base = this->theme->splits.input.background;
    const auto tint = [&](qreal weight) {
        return QColor::fromRgbF(base.redF() + (accent.redF() - base.redF()) * weight,
                                base.greenF() + (accent.greenF() - base.greenF()) * weight,
                                base.blueF() + (accent.blueF() - base.blueF()) * weight).name();
    };
    setStyleIfChanged(this->ui_.channelPointRewardPromptWidget, QStringLiteral(
        "QWidget#channelPointRewardPromptWidget { background: %1; border: 1px solid %2; border-radius: 7px; }"
        "QLabel, QPushButton { color: %3; background: transparent; border: 0; }"
        "QLabel#channelPointRewardPromptIcon { color: %4; }"
        "QPushButton:hover { background: %2; border-radius: 4px; }")
        .arg(tint(.12), tint(.32), this->theme->window.text.name(), tint(.70)));
}

bool SplitInput::acceptsRewardPromptFor(const TwitchChannel *channel) const
{
    return channel && this->split_->getSelectedChannel().get() == channel;
}

void SplitInput::showChannelPointRewardPrompt(
    const QString &title, const QColor &color, const QString &placeholder, bool requireText,
    std::function<void(const QString &)> submitCallback)
{
    if (this->channelPointRewardPromptSubmit_)
    {
        this->hideChannelPointRewardPrompt();
    }
    this->stopHistorySearchIfNecessary();
    this->rewardPromptChannel_ = this->split_->getSelectedChannel();
    this->rewardPromptAccount_ =
        getApp()->getAccounts()->twitch.getCurrent()->getUserId();
    this->rewardPromptDraft_ = this->ui_.textEdit->toPlainText();
    this->rewardPromptDraftReply_ = this->replyTarget_;
    this->rewardPromptDraftReplyChannel_ = this->replyChannel_;
    this->setReply(nullptr, {});
    this->clearInput();
    this->ui_.replyWrapper->hide();
    this->rewardPromptPlaceholder_ = requireText
        ? uiText("Enter a message · Esc to cancel")
        : uiText("Enter to redeem · Esc to cancel");
    this->channelPointRewardPromptSubmit_ = std::move(submitCallback);
    this->channelPointRewardPromptRequiresText_ = requireText;
    this->ui_.channelPointRewardPromptTitle->setText(
        uiText("Reward: %1").arg(title));
    this->rewardPromptColor_ = color;
    this->updateRewardPromptStyle();
    this->ui_.channelPointRewardPromptTitle->setToolTip(placeholder);
    this->ui_.channelPointRewardPromptWidget->show();
    this->applyRewardPromptPlaceholder();
    this->ui_.textEdit->setFocus(Qt::OtherFocusReason);
    this->relayoutParentWidgets();
}

void SplitInput::hideChannelPointRewardPrompt()
{
    if (this->ui_.channelPointRewardPromptWidget->isHidden())
        return;
    const bool sameContext = this->rewardPromptContextMatches();
    auto draft = std::exchange(this->rewardPromptDraft_, QString{});
    auto draftReply = std::exchange(this->rewardPromptDraftReply_, MessagePtr{});
    auto draftReplyChannel = std::exchange(this->rewardPromptDraftReplyChannel_,
                                             std::weak_ptr<Channel>{});
    this->channelPointRewardPromptSubmit_ = nullptr;
    this->channelPointRewardPromptRequiresText_ = false;
    this->rewardPromptChannel_.reset();
    this->rewardPromptAccount_.clear();
    this->rewardPromptPlaceholder_.clear();
    this->ui_.channelPointRewardPromptTitle->clear();
    this->ui_.channelPointRewardPromptTitle->setToolTip({});
    this->ui_.channelPointRewardPromptWidget->hide();
    // A cancelled reward's text must not become an ordinary chat message.
    this->clearInput();
    if (sameContext)
    {
        if (draftReply)
            this->setReply(std::move(draftReply), std::move(draftReplyChannel));
        this->ui_.textEdit->setPlainText(draft);
        this->ui_.textEdit->moveCursor(QTextCursor::EndOfBlock);
    }
    this->split_->updateInputPlaceholder();
    this->updateTextEditPalette();
    this->relayoutParentWidgets();
}

bool SplitInput::rewardPromptContextMatches() const
{
    const auto channel = this->rewardPromptChannel_.lock();
    return channel && channel == this->split_->getSelectedChannel() &&
           this->rewardPromptAccount_ ==
               getApp()->getAccounts()->twitch.getCurrent()->getUserId();
}

bool SplitInput::applyRewardPromptPlaceholder()
{
    if (!this->channelPointRewardPromptSubmit_)
        return false;
    if (!this->rewardPromptContextMatches())
    {
        this->hideChannelPointRewardPrompt();
        return false;
    }
    this->ui_.textEdit->setPlaceholderText(this->rewardPromptPlaceholder_);
    this->updateTextEditPalette();
    return true;
}

bool SplitInput::submitChannelPointRewardPrompt()
{
    if (!this->channelPointRewardPromptSubmit_)
    {
        return false;
    }
    if (!this->rewardPromptContextMatches())
    {
        this->hideChannelPointRewardPrompt();
        return true;
    }

    auto text = this->ui_.textEdit->toPlainText();
    text = text.replace('\n', ' ').trimmed();
    if (this->channelPointRewardPromptRequiresText_ && text.isEmpty())
    {
        return true;
    }

    auto callback = std::move(this->channelPointRewardPromptSubmit_);
    this->hideChannelPointRewardPrompt();
    if (callback)
    {
        callback(text);
    }
    return true;
}
#endif

void SplitInput::bindChannelPoints(TwitchChannel *channel)
{
    this->channelPointSignal_ = pajlada::Signals::ScopedConnection();
    this->modStateSignal_ = pajlada::Signals::ScopedConnection();
    this->pollStateSignal_ = pajlada::Signals::ScopedConnection();
    this->predictionStateSignal_ = pajlada::Signals::ScopedConnection();
    this->focusedPointsConnection_ = pajlada::Signals::ScopedConnection();
    this->focusLostPointsConnection_ = pajlada::Signals::ScopedConnection();

    auto updateActionButtons = [this, channel]() {
        const bool canModerate = channel != nullptr &&
                                 (channel->isMod() || channel->isBroadcaster());
        const bool hasActivePoll = channel != nullptr && [&] {
            const auto poll = channel->accessPoll();
            return poll->has_value() &&
                   (*poll)->status.compare("ACTIVE", Qt::CaseInsensitive) == 0;
        }();
        const bool hasPrediction = channel != nullptr &&
                                   channel->accessPrediction()->has_value();
        this->predictionButtonWanted_ = getSettings()->enablePredictions &&
                                        getSettings()->showPredictionButton &&
                                        (canModerate || hasPrediction);
        this->ui_.predictionButton->setToolTip(
            hasPrediction ? uiText("Open prediction") : uiText("Create prediction"));
        this->pollButtonWanted_ = getSettings()->enablePolls &&
                                  getSettings()->showPollButton &&
                                  (canModerate || hasActivePoll);
        this->ui_.pollButton->setToolTip(hasActivePoll ? uiText("Open poll")
                                                       : uiText("Create poll"));
        this->badgeButtonWanted_ =
            getSettings()->showSelectBadgeButton && channel != nullptr;
        this->updateActionRowCompactness();
    };

    if (!channel)
    {
        this->clearChannelPointsDisplay();
        this->predictionButtonWanted_ = false;
        this->pollButtonWanted_ = false;
        this->badgeButtonWanted_ = false;
        this->updateActionRowCompactness();
        return;
    }

    updateActionButtons();
    this->modStateSignal_ =
        channel->userStateChanged.connect(updateActionButtons);
    this->pollStateSignal_ = channel->pollChanged.connect(updateActionButtons);
    this->predictionStateSignal_ = channel->predictionChanged.connect(updateActionButtons);

    if (!getSettings()->enableChannelPointsDisplay)
    {
        this->clearChannelPointsDisplay();
        return;
    }

    if (!(channel && getSettings()->enableChannelPointsDisplay))
    {
        this->clearChannelPointsDisplay();
        this->predictionButtonWanted_ = false;
        this->updateActionRowCompactness();
        return;
    }

    if (!channel->shouldShowChannelPoints())
    {
        this->clearChannelPointsDisplay();
        return;
    }

    this->channelPointsLabelWanted_ = true;
    if (this->ui_.channelPointsLabel->text().isEmpty())
    {
        this->ui_.channelPointsLabel->setStatusText("...");
    }
    this->updateChannelPointsDisplay(channel);
    auto connectPoints = [this, channel]() {
        this->channelPointSignal_ =
            channel->channelPointsChanged.connect([this, channel]() {
                this->updateChannelPointsDisplay(channel);
            });
    };
    auto disconnectPoints = [this]() {
        this->channelPointSignal_ = pajlada::Signals::ScopedConnection();
    };

    connectPoints();

    this->focusLostPointsConnection_ =
        this->split_->focusLost.connect(disconnectPoints);
    this->focusedPointsConnection_ =
        this->split_->focused.connect([this, channel, connectPoints] {
            connectPoints();
            this->updateChannelPointsDisplay(channel);
            this->split_->scheduleDeferredTwitchRefresh(true);
        });

    updateActionButtons();
    QTimer::singleShot(0, this, [this] {
        this->updateActionRowCompactness();
    });
}

void SplitInput::clearChannelPointsDisplay()
{
    this->ui_.channelPointsLabel->setStatusText({});
    this->ui_.channelPointsLabel->setIconUrl({});
    this->ui_.channelPointsLabel->setToolTip(channelPointsIdleToolTip());
    this->channelPointsLabelWanted_ = false;
    this->channelPointsManualRefreshLoading_ = false;
    this->updateActionRowCompactness();
}

void SplitInput::updateChannelPointsDisplay(TwitchChannel *channel)
{
    if (!channel || !channel->shouldShowChannelPoints())
    {
        this->clearChannelPointsDisplay();
        return;
    }

    auto *label = this->ui_.channelPointsLabel;
    const auto identity = channel->getName() + u':' +
                          getApp()->getAccounts()->twitch.getCurrent()->getUserId();
    label->setIconUrl(channel->channelPointsIconUrl());
    const auto previousText = label->text();
    if (channel->isChannelPointsFetchInFlight())
    {
        if (this->channelPointsManualRefreshLoading_)
        {
            label->setStatusText("...");
        }
        else
        {
            label->setBalance(channel->channelPointBalance(), identity);
        }
        if (previousText != label->text())
        {
            this->updateActionRowCompactness();
        }

        const auto tooltip = uiText("Channel Points: refreshing...");
        if (this->ui_.channelPointsLabel->toolTip() != tooltip)
        {
            this->ui_.channelPointsLabel->setToolTip(tooltip);
        }
        return;
    }

    this->channelPointsManualRefreshLoading_ = false;

    const auto balance = channel->channelPointBalance();
    const auto &error = channel->lastChannelPointsError();
    auto tooltip = (balance < 0 && !error.isEmpty())
                       ? uiText(QStringLiteral("Channel Points unavailable"))
                       : formatChannelPointsToolTip(balance);
    if (!error.isEmpty())
    {
        tooltip += "\nError: " + error;
    }

    if (balance < 0 && !error.isEmpty())
    {
        label->setStatusText("--");
    }
    else
    {
        label->setBalance(balance, identity);
    }
    if (previousText != label->text())
    {
        this->updateActionRowCompactness();
    }

    if (this->ui_.channelPointsLabel->toolTip() != tooltip)
    {
        this->ui_.channelPointsLabel->setToolTip(tooltip);
    }
}

void SplitInput::updateFonts()
{
    auto *app = getApp();
    this->ui_.textEdit->setFont(
        app->getFonts()->getFont(FontStyle::ChatMedium, this->scale()));

    auto channelPointsFont =
        app->getFonts()->getFont(FontStyle::UiMedium, this->scale());
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
    channelPointsFont.setFeature(QFont::Tag("tnum"), 1);
#endif
    this->ui_.textEditLength->setFont(channelPointsFont);
    auto pointsFont = app->getFonts()->getFont(FontStyle::ChatMediumBold, this->scale() * .90F);
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
    pointsFont.setFeature(QFont::Tag("tnum"), 1);
#endif
    this->ui_.channelPointsLabel->setFont(pointsFont);
    this->ui_.sendWaitStatus->setFont(channelPointsFont);
#if MOLTORINO_ENABLE_CHANNEL_POINT_REWARDS
    this->ui_.channelPointRewardPromptTitle->setFont(
        app->getFonts()->getFont(FontStyle::ChatMedium, this->scale()));
    this->ui_.channelPointRewardPromptIcon->setFont(channelPointsFont);
    this->ui_.channelPointRewardPromptCancel->setFont(
        app->getFonts()->getFont(FontStyle::ChatMedium, this->scale()));
    this->ui_.channelPointRewardPromptCancel->setFixedSize(
        int(23 * this->scale()), int(23 * this->scale()));
    this->ui_.channelPointRewardPromptWidget->layout()->setContentsMargins(
        int(10 * this->scale()), int(4 * this->scale()),
        int(8 * this->scale()), int(4 * this->scale()));
#endif

    this->ui_.replyLabel->setFont(
        app->getFonts()->getFont(FontStyle::ChatMediumBold, this->scale()));
    this->ui_.raidStatusLabel->setContentsMargins(
        int(std::round(6 * this->scale())), int(std::round(1 * this->scale())),
        int(std::round(6 * this->scale())),
        std::max(3, int(std::round(3 * this->scale()))));
    this->ui_.raidStatusLabel->setFont(
        app->getFonts()->getFont(FontStyle::UiMedium, this->scale()));
    this->ui_.raidStatusProgress->setFixedHeight(
        std::max(2, int(2 * this->scale())));
    this->ui_.nukePreviewLabel->setFont(
        app->getFonts()->getFont(FontStyle::UiMedium, this->scale()));
    if (this->ui_.translationPreviewLabel != nullptr)
    {
        this->ui_.translationPreviewLabel->setFont(
            app->getFonts()->getFont(FontStyle::UiMedium, this->scale()));
        this->ui_.translationPreviewLabel->setContentsMargins(
            int(std::round(6 * this->scale())), 0,
            int(std::round(6 * this->scale())), 0);
    }
    const auto commandCompletionFont =
        app->getFonts()->getFont(FontStyle::ChatReply, this->scale());
    const auto commandRowHeight =
        std::max({18, qRound(20 * this->scale()),
                  QFontMetrics(commandCompletionFont).height() + 2});
    for (auto *row : this->ui_.commandCompletionRows)
    {
        if (row == nullptr)
        {
            continue;
        }

        row->setFont(commandCompletionFont);
        row->setFixedHeight(commandRowHeight);
        const auto margin = std::max(7, qRound(7 * this->scale()));
        row->setContentsMargins(margin, 0, margin, 0);
    }
    this->updateActionRowCompactness();

    this->ui_.historySearchWrap->setFont(getApp()->getFonts()->getFont(
        FontStyle::ChatMediumSmall, this->scale()));
}

void SplitInput::stopHistorySearchIfNecessary()
{
    if (!this->inHistorySearch || isAppAboutToQuit())
    {
        return;
    }
    this->inHistorySearch = false;
    this->historySearchStateChanged.invoke();
    this->ui_.historySearchWrap->hide();
    this->split_->setFocusProxy(this->ui_.textEdit);
    this->ui_.textEdit->setFocus();
    this->ui_.textEdit->moveCursor(QTextCursor::End);
    this->editTextChanged();
}

void SplitInput::startHistorySearch(bool backwards, bool loop)
{
    this->lastHistorySearchBackwards = backwards;
    this->lastHistorySearchLoop = loop;
    if (this->inHistorySearch)
    {
        this->cycleHistorySearch(backwards, loop);
        return;
    }
    this->ui_.historySearchInput->clear();
    this->ui_.historySearchWrap->setVisible(true);
    this->split_->setFocusProxy(this->ui_.historySearchInput);
    this->ui_.historySearchInput->setFocus(Qt::MouseFocusReason);
    this->historySearchQuery = {};
    this->inHistorySearch = true;
    this->historySearchStateChanged.invoke();
    this->prevIndexBeforeSearch = this->prevIndex_;
    this->refreshHistorySearch(backwards, loop);
}

void SplitInput::refreshHistorySearch(bool backwards, bool loop)
{
    if (!this->inHistorySearch)
    {
        return;
    }
    this->historySearchResults.clear();
    if (this->historySearchQuery.isEmpty())
    {
        this->ui_.historySearchLabel->clear();
        this->editTextChanged();
        return;
    }
    // `prevIndex_` might've changed because the user cycled through the results.
    // However, the initial position should be used as the anchor.
    this->prevIndex_ = this->prevIndexBeforeSearch;

    qsizetype closestMatch = -1;  // initial result
    for (qsizetype i = 0; i < this->prevMsg_.size(); i++)
    {
        auto message = this->prevMsg_.at(i);
        auto matchIdx =
            message.indexOf(this->historySearchQuery, 0, Qt::CaseInsensitive);
        if (matchIdx >= 0)
        {
            this->historySearchResults.emplace_back(
                HistorySearchResult{.messageIdx = i, .message = message});
        }

        if (i == this->prevIndex_)
        {
            closestMatch =
                static_cast<qsizetype>(this->historySearchResults.size()) - 1;
        }
    }
    if (this->prevIndex_ >= this->prevMsg_.size())
    {
        closestMatch =
            static_cast<qsizetype>(this->historySearchResults.size()) - 1;
    }

    // `closestMatch` points at the last message that's before or at `prevIndex_`.
    // For forwards search, we want it to be the first message not before `prevIndex_`.
    if (!backwards && closestMatch >= 0 &&
        static_cast<size_t>(closestMatch) < this->historySearchResults.size() &&
        this->historySearchResults[closestMatch].messageIdx != this->prevIndex_)
    {
        closestMatch++;
    }

    this->historySearchResultIndex = closestMatch;

    if (loop)
    {
        this->loopHistorySearchIfNeeded(backwards);
    }

    this->updateSelectedHistorySearchMatch();
}

void SplitInput::cycleHistorySearch(bool backwards, bool loop)
{
    if (backwards)
    {
        this->historySearchResultIndex--;
    }
    else
    {
        this->historySearchResultIndex++;
    }

    if (loop)
    {
        this->loopHistorySearchIfNeeded(backwards);
    }

    this->historySearchResultIndex =
        std::clamp(this->historySearchResultIndex, -1LL,
                   static_cast<qsizetype>(this->historySearchResults.size()));

    this->updateSelectedHistorySearchMatch();
}

void SplitInput::loopHistorySearchIfNeeded(bool backwards)
{
    if (backwards && this->historySearchResultIndex < 0)
    {
        this->historySearchResultIndex =
            static_cast<qsizetype>(this->historySearchResults.size()) - 1;
    }
    else if (!backwards &&
             std::cmp_greater_equal(this->historySearchResultIndex,
                                    this->historySearchResults.size()))
    {
        this->historySearchResultIndex = 0;
    }
}

void SplitInput::updateSelectedHistorySearchMatch()
{
    if (this->historySearchResultIndex < 0 ||
        std::cmp_greater_equal(this->historySearchResultIndex,
                               this->historySearchResults.size()))
    {
        this->updateHistorySearchStatus(true, "no match");
        return;
    }

    const auto &current = this->historySearchResults[static_cast<size_t>(
        this->historySearchResultIndex)];

    this->prevIndex_ = static_cast<int>(current.messageIdx);
    this->ui_.textEdit->setPlainText(current.message);

    this->updateHistorySearchStatus(
        false, QString::number(this->historySearchResults.size() -
                               this->historySearchResultIndex) %
                   '/' % QString::number(this->historySearchResults.size()));

    this->editTextChanged();
}

void SplitInput::updateHistorySearchStatus(bool failed, const QString &message)
{
    if (failed && !this->historySearchFailed)
    {
        QPalette palette = this->ui_.historySearchWrap->palette();
        auto failColor = getTheme()->splits.input.searchFailText;
        palette.setColor(QPalette::Text, failColor);
        palette.setColor(QPalette::WindowText, failColor);
        this->ui_.historySearchWrap->setPalette(palette);
    }
    else if (!failed && this->historySearchFailed)
    {
        QPalette palette = this->ui_.historySearchWrap->palette();
        palette.setColor(QPalette::Text, getTheme()->splits.input.text);
        palette.setColor(QPalette::WindowText, getTheme()->splits.input.text);
        this->ui_.historySearchWrap->setPalette(palette);
    }
    this->historySearchFailed = failed;

    this->ui_.historySearchLabel->setText(message);
}

void SplitInput::setSendWaitStatus(const QString &text)
{
    this->updateSlowModeBadge();
    this->ui_.sendWaitStatus->setText(text);
    this->sendWaitStatusWanted_ =
        !text.isEmpty() && getSettings()->showSendWaitTimer;
    this->updateActionRowCompactness();
}

void SplitInput::updateChannel()
{
    this->channelConnections_.clear();

    auto refreshSelectedChannelState = [this] {
        auto selected = this->split_->getSelectedChannel();
        if (selected == nullptr)
        {
            return;
        }

        this->ui_.textEdit->setCompleter(
            new QCompleter(selected->completionModel));
        this->inputHighlighter->setChannel(selected);
        this->checkSpellingChanged();
        this->bindNukePreviewChannel();
        this->updateNukePreview(this->ui_.textEdit->toPlainText());
        this->bindRaidStatusChannel();
        this->updateRaidStatus();
        this->bindOwnRestrictionChannel();
        this->updateOwnRestriction();
        this->updateSlowModeBadge();
        this->resetCommandCompletionSession();
        this->commandHintKey_.clear();
        this->commandHintChannel_.reset();
        this->resolvedCommandHint_.reset();
        this->resolvedSupibotDescription_.clear();
        if (selected->getType() == Channel::Type::Twitch)
        {
            if (auto *potat = getApp()->getPotatCommands())
            {
                potat->ensureChannel(selected->getName());
            }
        }
        this->updateCommandArgumentHint(
            this->ui_.textEdit->toPlainText(),
            this->ui_.textEdit->textCursor().position());
        this->clearOutgoingTranslationPreview();
        this->updateOutgoingTranslationButton();
        this->bindChannelPoints(dynamic_cast<TwitchChannel *>(selected.get()));
    };

    auto channel = this->split_->getChannel();
    if (auto *multiChannel = dynamic_cast<MultiChannel *>(channel.get()))
    {
        this->channelConnections_.managedConnect(
            multiChannel->activeChannelChanged, [this] {
                this->updateChannel();
            });
    }

    const bool readOnlyInput =
        channel && channel->getType() == Channel::Type::YouTube;
    if (this->ui_.emoteButton)
    {
        this->ui_.emoteButton->setEnabled(!readOnlyInput);
    }
    if (this->ui_.badgeButton)
    {
        this->ui_.badgeButton->setEnabled(!readOnlyInput);
    }

    refreshSelectedChannelState();
}

}  // namespace chatterino

#include "SplitInput.moc"
