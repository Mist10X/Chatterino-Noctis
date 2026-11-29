// SPDX-FileCopyrightText: 2017 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "common/UiLanguage.hpp"
#include "widgets/splits/SplitHeader.hpp"
#include "widgets/dialogs/StreamStatsDialog.hpp"
#include "widgets/helper/MenuStyle.hpp"

#include "Application.hpp"
#include "common/network/NetworkCommon.hpp"
#include "common/network/NetworkRequest.hpp"
#include "common/network/NetworkResult.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "controllers/commands/builtin/Misc.hpp"
#include "controllers/commands/CommandContext.hpp"
#include "controllers/commands/CommandController.hpp"
#include "controllers/hotkeys/Hotkey.hpp"
#include "controllers/hotkeys/HotkeyCategory.hpp"
#include "controllers/hotkeys/HotkeyController.hpp"
#include "controllers/notifications/NotificationController.hpp"
#include "providers/kick/KickChannel.hpp"
#include "providers/moltorino/MoltorinoAuth.hpp"
#include "providers/seventv/SeventvEventAPI.hpp"
#include "providers/twitch/api/Helix.hpp"
#include "providers/twitch/ChannelManagement.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "providers/twitch/TwitchChannel.hpp"
#include "providers/twitch/WhisperHistory.hpp"
#include "providers/twitch/TwitchIrcServer.hpp"
#include "providers/youtube/YouTubeChannel.hpp"
#include "singletons/Settings.hpp"
#include "singletons/StreamerMode.hpp"
#include "singletons/Theme.hpp"
#include "singletons/WindowManager.hpp"
#include "util/FormatTime.hpp"
#include "util/Helpers.hpp"
#include "util/LayoutHelper.hpp"
#include "util/MultiChannel.hpp"
#include "widgets/buttons/DrawnButton.hpp"
#include "widgets/buttons/LabelButton.hpp"
#include "widgets/buttons/SvgButton.hpp"
#include "widgets/dialogs/ChannelManagementDialog.hpp"
#include "widgets/dialogs/PredictionDialog.hpp"
#include "widgets/dialogs/SettingsDialog.hpp"
#include "widgets/dialogs/MoltorinoDialogTheme.hpp"
#include "widgets/helper/CommonTexts.hpp"
#include "widgets/helper/ChannelAvatarLabel.hpp"
#include "widgets/Label.hpp"
#include "widgets/splits/Split.hpp"
#include "widgets/splits/SplitContainer.hpp"
#include "widgets/TooltipWidget.hpp"

#include <QDrag>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QPointer>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <cmath>
#include <ranges>

using namespace Qt::StringLiterals;

namespace {

using namespace chatterino;

/// The width of the standard button.
constexpr const int BUTTON_WIDTH = 28;

/// The width of the "Add split" button.
///
/// This matches the scrollbar's full width.

// 5 minutes
constexpr const qint64 THUMBNAIL_MAX_AGE_MS = 5LL * 60 * 1000;

class RoomModesButton final : public LabelButton
{
public:
    using LabelButton::LabelButton;

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        auto background = this->theme->splits.header.background;
        background = this->theme->isLightTheme() ? background.darker(104) : background.lighter(112);
        auto border = this->theme->splits.header.border;
        if (this->enabled() && (this->mouseOver() || this->menuVisible()))
            border = this->theme->splits.header.focusedBorder;
        painter.setPen(QPen(border, 1));
        painter.setBrush(background);
        const qreal radius = 5 * this->scale();
        painter.drawRoundedRect(QRectF(this->rect()).adjusted(.5, 2.5, -.5, -2.5), radius, radius);
    }
};

QString formatRoomModeDuration(std::chrono::seconds duration)
{
    const auto exact = formatDurationExact(duration);
    const auto value = exact.chopped(1);
    switch (exact.back().unicode())
    {
        case u'd': return uiText("%1 d").arg(value);
        case u'h': return uiText("%1 h").arg(value);
        case u'm': return uiText("%1 min").arg(value);
        default: return uiText("%1 s").arg(value);
    }
}

class ChatModesDialog final : public QDialog
{
public:
    ChatModesDialog(std::shared_ptr<TwitchChannel> channel, Split *split)
        : QDialog(split, Qt::Window)
        , channel_(std::move(channel))
        , split_(split)
        , actor_(getApp()->getAccounts()->twitch.getCurrent()->getUserId())
        , room_(this->channel_->roomId())
    {
        this->setObjectName("NoctisChatModesDialog");
        this->setAttribute(Qt::WA_DeleteOnClose);
        this->setWindowTitle(uiText("Chat modes"));
        this->setFont(getApp()->getFonts()->getFont(
            FontStyle::UiTabs, std::max(1.F, getSettings()->getClampedUiScale())));
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(14, 14, 14, 14);
        layout->setSpacing(12);

        auto *identity = new QHBoxLayout;
        auto *name = new QLabel(this->channel_->getName(), this);
        name->setTextFormat(Qt::PlainText);
        name->setFont(getApp()->getFonts()->getFont(
            FontStyle::UiMediumBold, std::max(1.F, getSettings()->getClampedUiScale())));
        auto *avatar = new ChannelAvatarLabel(name, this);
        avatar->setChannel(this->channel_->getName());
        identity->addWidget(avatar);
        identity->addWidget(name);
        identity->addStretch(1);
        layout->addLayout(identity);

        this->controls_ = new QWidget(this);
        this->controls_->setObjectName("ChatModeControls");
        auto *form = new QFormLayout(this->controls_);
        form->setContentsMargins(12, 10, 12, 10);
        form->setHorizontalSpacing(18);
        form->setVerticalSpacing(12);
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        this->sub_ = new QCheckBox(uiText("Subscriber only"), this->controls_);
        this->emote_ = new QCheckBox(uiText("Emote only"), this->controls_);
        this->unique_ = new QCheckBox(uiText("Unique chat (R9K)"), this->controls_);
        form->addRow(this->sub_);
        form->addRow(this->emote_);
        form->addRow(this->unique_);
        this->slow_ = new QComboBox(this->controls_);
        this->followers_ = new QComboBox(this->controls_);
        this->slow_->setObjectName("ChatModeSlow");
        this->followers_->setObjectName("ChatModeFollowers");
        this->slow_->addItem(uiText("Off"), 0);
        for (const auto seconds : {3, 5, 10, 15, 20, 30, 45, 60, 90, 120})
            this->slow_->addItem(formatRoomModeDuration(std::chrono::seconds{seconds}), seconds);
        this->followers_->addItem(uiText("Off"), -1);
        this->followers_->addItem(uiText("No minimum follow time"), 0);
        for (const auto minutes : {1, 5, 10, 15, 30, 60, 120, 360, 720, 1440,
                                   10080, 43200, 129600})
            this->followers_->addItem(formatRoomModeDuration(std::chrono::minutes{minutes}), minutes);
        form->addRow(uiText("Slow mode"), this->slow_);
        form->addRow(uiText("Followers only"), this->followers_);
        layout->addWidget(this->controls_);
        this->status_ = new QLabel(this);
        this->status_->setObjectName("SecondaryText");
        this->status_->setMinimumHeight(this->fontMetrics().height() * 2 + 4);
        this->status_->setWordWrap(true);
        layout->addWidget(this->status_);
        this->status_->setText(uiText("Changes take effect immediately."));
        installMoltorinoDialogTheme(this, [this] {
            this->setStyleSheet(moltorinoDialogStyleSheet() + QStringLiteral(R"(
                QWidget#ChatModeControls {
                    background: palette(base);
                    border: 1px solid palette(mid);
                    border-radius: 8px;
                }
                QComboBox {
                    background: palette(window);
                    border: 1px solid palette(mid);
                    border-radius: 5px;
                    padding: 5px 24px 5px 9px;
                }
                QComboBox:hover, QComboBox:focus { border-color: palette(link); }
                QComboBox::drop-down { border: none; width: 24px; }
                QComboBox::down-arrow {
                    image: url(:/buttons/settings-chevron.svg);
                    width: 12px; height: 12px;
                }
                QCheckBox { spacing: 9px; }
                QCheckBox::indicator {
                    width: 15px; height: 15px;
                    background: palette(window);
                    border: 1px solid palette(placeholder-text);
                    border-radius: 4px;
                }
                QCheckBox::indicator:hover { border-color: palette(link); }
                QCheckBox::indicator:checked {
                    background: palette(highlight);
                    border-color: palette(link);
                    image: url(:/buttons/menu-check-%1.svg);
                }
                QComboBox QAbstractItemView {
                    background: palette(base);
                    border: 1px solid palette(mid);
                    padding: 3px;
                }
            )").arg(getTheme()->isLightTheme() ? "light" : "dark"));
        });
        this->refresh();
        this->connections_.managedConnect(this->channel_->roomModesChanged, [this] {
            ++this->revision_;
            this->refresh();
        });
        QObject::connect(this->sub_, &QCheckBox::clicked, this,
                         [this](bool on) { this->change(Mode::Sub, on); });
        QObject::connect(this->emote_, &QCheckBox::clicked, this,
                         [this](bool on) { this->change(Mode::Emote, on); });
        QObject::connect(this->unique_, &QCheckBox::clicked, this,
                         [this](bool on) { this->change(Mode::Unique, on); });
        QObject::connect(this->slow_, qOverload<int>(&QComboBox::activated), this,
                         [this](int) { this->change(Mode::Slow, this->slow_->currentData().toInt()); });
        QObject::connect(this->followers_, qOverload<int>(&QComboBox::activated), this,
                         [this](int) { this->change(Mode::Followers, this->followers_->currentData().toInt()); });
        this->setMinimumWidth(this->sizeHint().width());
        this->adjustSize();
    }

    bool validContext() const
    {
        const auto actor = getApp()->getAccounts()->twitch.getCurrent();
        return this->split_ && this->split_->getModerationMode() &&
               this->split_->getSelectedChannel() == this->channel_ &&
               !this->room_.isEmpty() && this->room_ == this->channel_->roomId() &&
               this->channel_->hasModRights() && !actor->isAnon() &&
               actor->getUserId() == this->actor_;
    }

private:
    enum class Mode { Sub, Emote, Unique, Slow, Followers };

    void apply(bool sub, bool emote, bool unique, int slow, int followers)
    {
        this->sub_->setChecked(sub);
        this->emote_->setChecked(emote);
        this->unique_->setChecked(unique);
        auto setDuration = [](QComboBox *combo, int value, bool minutes) {
            auto index = combo->findData(value);
            if (index < 0)
            {
                combo->addItem(formatRoomModeDuration(
                    minutes ? std::chrono::seconds(std::chrono::minutes{value})
                            : std::chrono::seconds{value}), value);
                index = combo->count() - 1;
            }
            combo->setCurrentIndex(index);
        };
        setDuration(this->slow_, slow, false);
        setDuration(this->followers_, followers, true);
    }

    void refresh()
    {
        auto modes = this->channel_->accessRoomModes();
        this->apply(modes->submode, modes->emoteOnly, modes->r9k,
                    modes->slowMode, modes->followerOnly);
    }

    void change(Mode mode, int value)
    {
        if (!this->validContext())
        {
            this->close();
            return;
        }
        this->controls_->setEnabled(false);
        this->status_->setText(uiText("Updating chat modes…"));
        const QPointer<ChatModesDialog> self(this);
        const auto revision = this->revision_;
        auto success = [self, revision](HelixChatSettings settings) {
            if (!self)
                return;
            if (!self->validContext())
            {
                self->close();
                return;
            }
            if (settings.broadcasterId == self->room_ && revision == self->revision_)
                self->apply(settings.subscriberMode, settings.emoteMode,
                            settings.uniqueChatMode, settings.slowModeWaitTime.value_or(0),
                            settings.followerModeDuration.value_or(-1));
            else
                self->refresh();
            self->controls_->setEnabled(true);
            self->status_->setText(uiText("Chat modes updated."));
        };
        auto failure = [self](HelixUpdateChatSettingsError, QString) {
            if (!self)
                return;
            if (!self->validContext())
            {
                self->close();
                return;
            }
            self->refresh();
            self->controls_->setEnabled(true);
            self->status_->setText(uiText("Failed to update chat modes."));
        };
        switch (mode)
        {
            case Mode::Sub:
                getHelix()->updateSubscriberMode(room_, actor_, value != 0, success, failure);
                break;
            case Mode::Emote:
                getHelix()->updateEmoteMode(room_, actor_, value != 0, success, failure);
                break;
            case Mode::Unique:
                getHelix()->updateUniqueChatMode(room_, actor_, value != 0, success, failure);
                break;
            case Mode::Slow:
                getHelix()->updateSlowMode(room_, actor_, value > 0 ? std::optional<int>{value} : std::nullopt,
                                          success, failure);
                break;
            case Mode::Followers:
                getHelix()->updateFollowerMode(room_, actor_, value >= 0 ? std::optional<int>{value} : std::nullopt,
                                              success, failure);
                break;
        }
    }

    std::shared_ptr<TwitchChannel> channel_;
    QPointer<Split> split_;
    QString actor_;
    QString room_;
    QWidget *controls_{};
    QCheckBox *sub_{};
    QCheckBox *emote_{};
    QCheckBox *unique_{};
    QComboBox *slow_{};
    QComboBox *followers_{};
    QLabel *status_{};
    unsigned revision_{};
    pajlada::Signals::SignalHolder connections_;
};

auto formatRoomModeUnclean(const TwitchChannel::RoomModes &modes) -> QString
{
    // One short line: "unique · slow 3 s · followers".
    QStringList parts;

    if (modes.r9k)
    {
        parts << uiText("unique");
    }
    if (modes.slowMode > 0)
    {
        parts << uiText("slow %1 s").arg(localizeNumbers(modes.slowMode));
    }
    if (modes.emoteOnly)
    {
        parts << uiText("emote only");
    }
    if (modes.submode)
    {
        parts << uiText("subscribers");
    }
    if (modes.followerOnly != -1)
    {
        if (modes.followerOnly != 0)
        {
            parts << uiText("followers %1")
                         .arg(formatRoomModeDuration(
                             std::chrono::minutes{modes.followerOnly}));
        }
        else
        {
            parts << uiText("followers");
        }
    }

    return parts.join(QStringLiteral(" · "));
}

QString formatRoomModeUnclean(const KickChannel::RoomModes &modes)
{
    TwitchChannel::RoomModes twitch{
        .submode = modes.subscribersMode,
        .r9k = false,
        .emoteOnly = modes.emotesMode,
        .followerOnly = -1,
        .slowMode = 0,
    };
    if (modes.followersModeDuration)
    {
        twitch.followerOnly =
            static_cast<int>(modes.followersModeDuration->count());
    }
    if (modes.slowModeDuration)
    {
        twitch.slowMode = static_cast<int>(modes.slowModeDuration->count());
    }
    return formatRoomModeUnclean(twitch);
}

bool canShowChatterList(const ChannelPtr &rootChannel)
{
    const auto canUseTwitchChannel = [](const ChannelPtr &channel) {
        const auto twitch = std::dynamic_pointer_cast<TwitchChannel>(channel);
        return twitch && (twitch->hasModRights() ||
                          getSettings()->showChatterListInAllTwitchChannels);
    };

    if (const auto multi = std::dynamic_pointer_cast<MultiChannel>(rootChannel))
    {
        return std::ranges::any_of(multi->channels(), [&](const auto &child) {
            return child.platform == MultiChannel::Platform::Twitch &&
                   canUseTwitchChannel(child.channel);
        });
    }
    return canUseTwitchChannel(rootChannel);
}

bool canShowChannelManagementButton(const TwitchChannel &channel)
{
    if (channel.isEmpty())
    {
        return false;
    }

    const auto current = getApp()->getAccounts()->twitch.getCurrent();
    if (current && !current->isAnon())
    {
        const auto roomId = channel.roomId();
        if ((!roomId.isEmpty() && current->getUserId() == roomId) ||
            (roomId.isEmpty() &&
             current->getUserName().compare(channel.getName(),
                                            Qt::CaseInsensitive) == 0))
        {
            return true;
        }
    }

    if (ChannelManagement::hasVerifiedEditorAccess(channel.roomId()))
    {
        return true;
    }

    const auto matchesChannel = [&channel](const QString &userId,
                                           const QString &login) {
        if (!channel.roomId().isEmpty() && !userId.isEmpty())
        {
            return userId == channel.roomId();
        }
        return !login.isEmpty() &&
               login.compare(channel.getName(), Qt::CaseInsensitive) == 0;
    };

    for (const auto &account : MoltorinoAuth::accounts())
    {
        if (!account.valid || account.token.isEmpty())
        {
            continue;
        }
        if (matchesChannel(account.userId, account.login))
        {
            return true;
        }
    }
    return false;
}

void cleanRoomModeText(QString &text, bool hasModRights)
{
    // Already one line (formatRoomModeUnclean); a moderator sees the button
    // even without modes, to open the menu.
    if (text.isEmpty() && hasModRights)
    {
        text = uiText("no modes");
    }
}

auto formatTooltip(const TwitchChannel::StreamStatus &s, QString thumbnail,
                   bool limitSize = false)
{
    auto title = [&s]() -> QString {
        if (s.title.isEmpty())
        {
            return QStringLiteral("");
        }

        return s.title.toHtmlEscaped() + "<br><br>";
    }();

    auto tooltip = [&]() -> QString {
        if (getSettings()->thumbnailSizeStream.getValue() == 0)
        {
            return QStringLiteral("");
        }

        if (thumbnail.isEmpty())
        {
            return uiText(QStringLiteral("Couldn't fetch thumbnail<br>"));
        }

        QString sizeStr;
        if (limitSize)
        {
            auto height =
                std::min(getSettings()->thumbnailSizeStream.getValue(), 4) * 80;
            sizeStr =
                QStringLiteral(" height=\"") % QString::number(height) % '"';
        }

        return u"<img " % sizeStr % u" src=\"data:image/jpg;base64, " %
               thumbnail % u"\"><br>";
    }();

    auto game = [&s]() -> QString {
        if (s.game.isEmpty())
        {
            return QStringLiteral("");
        }

        return s.game.toHtmlEscaped() + "<br>";
    }();

    auto extraStreamData = [&s]() -> QString {
        if (getApp()->getStreamerMode()->isEnabled() &&
            getSettings()->streamerModeHideViewerCountAndDuration)
        {
            return QStringLiteral(
                "<span style=\"color: #808892;\">&lt;Streamer "
                "Mode&gt;</span>");
        }

        return uiText(QString("%1 for %2 with %3 viewers"))
            .arg(s.rerun ? "Vod-casting" : "Live")
            .arg(s.uptime)
            .arg(localizeNumbers(s.viewerCount));
    }();

    return QString("<p style=\"text-align: center;\">" +  //
                   title +                                //
                   tooltip +                              //
                   game +                                 //
                   extraStreamData +                      //
                   "</p>"                                 //
    );
}

auto formatOfflineTooltip(const TwitchChannel::StreamStatus &s)
{
    return uiText(QString("<p style=\"text-align: center;\">Offline<br>%1</p>"))
        .arg(s.title.toHtmlEscaped());
}

QString youtubeHeaderName(const YouTubeChannel::StreamData &s)
{
    if (getSettings()->youtubeSplitHeaderUseHandle && !s.handle.isEmpty())
    {
        return s.handle;
    }
    if (!s.displayName.isEmpty())
    {
        return s.displayName;
    }
    return s.handle;
}

QString formatYouTubeTooltip(const YouTubeChannel::StreamData &s,
                             QString thumbnail)
{
    auto preview = [&]() -> QString {
        if (getSettings()->thumbnailSizeStream.getValue() == 0)
        {
            return QStringLiteral("");
        }
        if (thumbnail.isEmpty())
        {
            return uiText(QStringLiteral("Couldn't fetch thumbnail<br>"));
        }
        auto height =
            std::min(getSettings()->thumbnailSizeStream.getValue(), 4) * 80;
        QString sizeStr =
            QStringLiteral(" height=\"") % QString::number(height) % '"';
        return u"<img " % sizeStr % u" src=\"data:image/jpg;base64, " %
               thumbnail % u"\"><br>";
    }();

    auto username = [&]() -> QString {
        auto name = s.handle.isEmpty() ? s.displayName : s.handle;
        if (name.isEmpty())
        {
            return QStringLiteral("");
        }
        return name.toHtmlEscaped() + "<br>";
    }();

    auto title = [&]() -> QString {
        if (s.title.isEmpty())
        {
            return QStringLiteral("");
        }
        return s.title.toHtmlEscaped() + "<br>";
    }();

    auto viewers = [&]() -> QString {
        if (getApp()->getStreamerMode()->isEnabled() &&
            getSettings()->streamerModeHideViewerCountAndDuration)
        {
            return QStringLiteral(
                "<span style=\"color: #808892;\">&lt;Streamer "
                "Mode&gt;</span>");
        }
        if (s.viewerCount < 0)
        {
            return QStringLiteral("");
        }
        return uiText(QString("%1 viewers")).arg(localizeNumbers(s.viewerCount));
    }();

    return QString("<p style=\"text-align: center;\">" % preview % username %
                   title % viewers % "</p>");
}

QString formatYouTubeOfflineTooltip(const YouTubeChannel::StreamData &s)
{
    return uiText(QString("<p style=\"text-align: center;\">Offline<br>%1</p>"))
        .arg(youtubeHeaderName(s).toHtmlEscaped());
}

/// "2h 14m" -> "2 ч 14 мин" (and the same in English: "2 h 14 min").
QString niceUptime(const QString &uptime)
{
    static const QRegularExpression parts(R"((\d+)\s*([hm]))");
    QStringList out;
    auto it = parts.globalMatch(uptime);
    while (it.hasNext())
    {
        const auto m = it.next();
        out << (m.captured(2) == u"h" ? uiText("%1 h") : uiText("%1 min"))
                   .arg(m.captured(1));
    }
    return out.isEmpty() ? uptime : out.join(u' ');
}

/// 22326 -> "22 326 зрителей" (Russian plural forms), "22,326 viewers".
QString niceViewers(unsigned count)
{
    auto number = localizeNumbers(count);
    if (activeUiLanguage() == u"ru")
    {
        number.replace(QChar(','), QChar(0x202F));
        const auto n100 = count % 100;
        const auto n10 = count % 10;
        const char *word = (n100 >= 11 && n100 <= 14) ? "зрителей"
                           : n10 == 1                 ? "зритель"
                           : (n10 >= 2 && n10 <= 4)   ? "зрителя"
                                                      : "зрителей";
        return number + QChar(' ') + QString::fromUtf8(word);
    }
    return number + (count == 1 ? QStringLiteral(" viewer")
                                : QStringLiteral(" viewers"));
}

/// The muted part after a live channel's name: "2 ч 14 мин · 22 326 зрителей · IRL".
QString formatStreamDetails(
    const TwitchChannel::StreamStatus &s, Settings &settings,
    const std::vector<HelixMinimalUser> &sharedChatParticipants)
{
    QStringList parts;
    if (s.rerun)
    {
        parts << uiText("rerun");
    }
    if (!sharedChatParticipants.empty())
    {
        const auto mode = getSettings()->usernameDisplayMode.getEnum();
        QStringList names;
        for (const auto &p : sharedChatParticipants)
        {
            names.push_back(p.formatted(mode));
        }
        parts << uiText("shared chat with %1").arg(names.join(", "));
    }
    if (settings.headerUptime && !s.uptime.isEmpty())
    {
        parts << niceUptime(s.uptime);
    }
    if (settings.headerViewerCount)
    {
        parts << niceViewers(s.viewerCount);
    }
    if (settings.headerGame && !s.game.isEmpty())
    {
        parts << s.game;
    }
    if (settings.headerStreamTitle && !s.title.isEmpty())
    {
        parts << s.title.simplified();
    }
    return parts.join(QStringLiteral(" · "));
}

TwitchChannel::StreamStatus toTwitchStreamStatus(
    const KickChannel::StreamData &data)
{
    return {
        .live = data.isLive,
        .viewerCount = static_cast<unsigned>(data.viewerCount),
        .title = data.title,
        .game = data.category,
        .uptime = data.uptime,
        .streamType = QStringLiteral("live"),
    };
}

struct MultiViewerSum {
    qint64 sum = 0;
    bool anyLive = false;
};

MultiViewerSum sumMultichannelViewers(const MultiChannel &mc)
{
    MultiViewerSum result;
    for (const auto &child : mc.channels())
    {
        auto *chan = child.channel.get();
        if (auto *tc = dynamic_cast<TwitchChannel *>(chan))
        {
            const auto status = tc->accessStreamStatus();
            if (status->live)
            {
                result.anyLive = true;
                result.sum += status->viewerCount;
            }
        }
        else if (auto *kc = dynamic_cast<KickChannel *>(chan))
        {
            const auto &stream = kc->streamData();
            if (stream.isLive)
            {
                result.anyLive = true;
                result.sum += static_cast<qint64>(stream.viewerCount);
            }
        }
        else if (auto *yt = dynamic_cast<YouTubeChannel *>(chan))
        {
            const auto &stream = yt->streamData();
            if (stream.isLive)
            {
                result.anyLive = true;
                if (stream.viewerCount > 0)
                {
                    result.sum += stream.viewerCount;
                }
            }
        }
    }
    return result;
}

constexpr int MULTI_TOOLTIP_MAX_LINES = 12;

bool multiTooltipHidesCounts()
{
    return getApp()->getStreamerMode()->isEnabled() &&
           getSettings()->streamerModeHideViewerCountAndDuration;
}

QString multiTooltipPlatformLabel(MultiChannel::Platform platform)
{
    switch (platform)
    {
        case MultiChannel::Platform::Twitch:
            return u"Twitch"_s;
        case MultiChannel::Platform::Kick:
            return u"Kick"_s;
        case MultiChannel::Platform::YouTube:
            return u"YouTube"_s;
    }
    return {};
}

struct MultiTooltipRow {
    QString html;
    bool live = false;
    bool active = false;
};

QString multiTooltipName(const Channel &channel, bool mixed,
                         MultiChannel::Platform platform)
{
    auto name = channel.getLocalizedName();
    if (name.isEmpty())
    {
        name = channel.getName();
    }

    auto html = name.toHtmlEscaped();
    if (mixed)
    {
        html =
            multiTooltipPlatformLabel(platform).toHtmlEscaped() % u" · " % html;
    }
    return html;
}

void appendMultiTooltipCounts(QStringList &parts, qint64 viewers,
                              const QString &uptime, bool hideCounts)
{
    if (hideCounts)
    {
        return;
    }

    parts.push_back(formatCompactNumber(viewers));
    if (!uptime.isEmpty())
    {
        parts.push_back(uptime.toHtmlEscaped());
    }
}

QString multiTooltipDetail(const QString &category, bool rerun)
{
    if (rerun)
    {
        return uiText(u"Vod-casting"_s);
    }
    if (category.isEmpty())
    {
        return u"live"_s;
    }
    return shortenString(category).toHtmlEscaped();
}

MultiTooltipRow makeMultiTooltipRow(const MultiChannel::ChildChannel &child,
                                    bool mixed, bool active, bool hideCounts)
{
    MultiTooltipRow row;
    row.active = active;
    const auto name = multiTooltipName(*child.channel, mixed, child.platform);

    auto finish = [&](QString html) {
        if (active)
        {
            html = u"→ " % html;
        }
        row.html = std::move(html);
        return row;
    };
    auto offline = [&] {
        return finish(name % u" - offline");
    };

    auto *chan = child.channel.get();
    if (auto *twitch = dynamic_cast<TwitchChannel *>(chan))
    {
        const auto status = twitch->accessStreamStatus();
        row.live = status->live;
        if (!row.live)
        {
            return offline();
        }

        QStringList parts{multiTooltipDetail(status->game, status->rerun)};
        appendMultiTooltipCounts(parts,
                                 static_cast<qint64>(status->viewerCount),
                                 status->uptime, hideCounts);
        return finish(name % u" - " % parts.join(u" · "));
    }

    if (auto *kick = dynamic_cast<KickChannel *>(chan))
    {
        const auto &stream = kick->streamData();
        row.live = stream.isLive;
        if (!row.live)
        {
            return offline();
        }

        QStringList parts{multiTooltipDetail(stream.category, false)};
        appendMultiTooltipCounts(parts, static_cast<qint64>(stream.viewerCount),
                                 stream.uptime, hideCounts);
        return finish(name % u" - " % parts.join(u" · "));
    }

    if (auto *youtube = dynamic_cast<YouTubeChannel *>(chan))
    {
        const auto &stream = youtube->streamData();
        row.live = stream.isLive;
        if (!row.live)
        {
            return offline();
        }

        QStringList parts{u"live"_s};
        if (!hideCounts && stream.viewerCount >= 0)
        {
            parts.push_back(formatCompactNumber(stream.viewerCount));
        }
        return finish(name % u" - " % parts.join(u" · "));
    }

    return offline();
}

QString multiTooltipSummary(int liveCount, int total, qint64 viewers,
                            bool hideCounts)
{
    auto text = uiText(QString("%1 of %2 live")).arg(liveCount).arg(total);
    if (liveCount > 0 && !hideCounts)
    {
        text += u" · " % formatCompactNumber(viewers) % u" viewers";
    }
    return text;
}

QString formatMultiChannelTooltip(const MultiChannel &mc)
{
    const auto children = mc.channels();
    if (children.empty())
    {
        return {};
    }

    const bool hideCounts = multiTooltipHidesCounts();
    const auto firstPlatform = children.front().platform;
    const bool mixed = std::ranges::any_of(children, [&](const auto &child) {
        return child.platform != firstPlatform;
    });

    const auto *active = mc.activeChannel();
    const Channel *activeChannel = nullptr;
    if (active != nullptr)
    {
        activeChannel = active->channel.get();
    }

    std::vector<MultiTooltipRow> rows;
    rows.reserve(children.size());
    int liveCount = 0;
    for (const auto &child : children)
    {
        auto row = makeMultiTooltipRow(
            child, mixed, child.channel.get() == activeChannel, hideCounts);
        if (row.live)
        {
            ++liveCount;
        }
        rows.push_back(std::move(row));
    }

    const auto viewers = sumMultichannelViewers(mc);
    const int total = static_cast<int>(rows.size());
    QStringList lines{
        multiTooltipSummary(liveCount, total, viewers.sum, hideCounts),
    };

    if (1 + total <= MULTI_TOOLTIP_MAX_LINES)
    {
        for (const auto &row : rows)
        {
            lines.push_back(row.html);
        }
    }
    else
    {
        const int offlineCount = total - liveCount;
        const int footerLines = offlineCount > 0 ? 1 : 0;
        int liveSlots = MULTI_TOOLTIP_MAX_LINES - 1 - footerLines;
        bool liveCut = false;
        if (liveCount > liveSlots)
        {
            liveCut = true;
            --liveSlots;
            if (liveSlots < 0)
            {
                liveSlots = 0;
            }
        }

        std::vector<const MultiTooltipRow *> visible;
        visible.reserve(static_cast<size_t>(liveSlots));
        const MultiTooltipRow *activeLive = nullptr;
        for (const auto &row : rows)
        {
            if (!row.live)
            {
                continue;
            }
            if (row.active)
            {
                activeLive = &row;
            }
            if (static_cast<int>(visible.size()) < liveSlots)
            {
                visible.push_back(&row);
            }
        }
        if (liveCut && activeLive != nullptr && !visible.empty())
        {
            bool activeShown = false;
            for (const auto *row : visible)
            {
                if (row == activeLive)
                {
                    activeShown = true;
                    break;
                }
            }
            if (!activeShown)
            {
                visible.back() = activeLive;
            }
        }

        for (const auto *row : visible)
        {
            lines.push_back(row->html);
        }
        if (liveCut)
        {
            const int hiddenLive = liveCount - static_cast<int>(visible.size());
            lines.push_back(uiText(QString("and %1 more live")).arg(hiddenLive));
        }
        if (offlineCount > 0)
        {
            lines.push_back(uiText(QString("%1 offline")).arg(offlineCount));
        }
    }

    return u"<p style=\"text-align: left;\">" % lines.join(u"<br>") % u"</p>";
}

auto distance(QPoint a, QPoint b)
{
    auto x = std::abs(a.x() - b.x());
    auto y = std::abs(a.y() - b.y());

    return std::sqrt(x * x + y * y);
}

}  // namespace

namespace chatterino {

SplitHeader::SplitHeader(Split *split)
    : BaseWidget(split)
    , split_(split)
    , tooltipWidget_(new TooltipWidget(this))
{
    this->initializeLayout();

    this->setMouseTracking(true);
    this->updateChannelText();
    this->handleChannelChanged();
    this->updateIcons();

    // The lifetime of these signals are tied to the lifetime of the Split.
    // Since the SplitHeader is owned by the Split, they will always be destroyed
    // at the same time.
    std::ignore = this->split_->focused.connect([this]() {
        this->themeChangedEvent();
    });
    std::ignore = this->split_->focusLost.connect([this]() {
        this->themeChangedEvent();
    });
    std::ignore = this->split_->channelChanged.connect([this]() {
        this->handleChannelChanged();
    });

    this->bSignals_.emplace_back(
        getApp()->getAccounts()->twitch.currentUserChanged.connect([this] {
            this->updateIcons();
        }));

    auto _ = [this](const auto &, const auto &) {
        this->updateChannelText();
    };
    getSettings()->headerViewerCount.connect(_, this->managedConnections_);
    getSettings()->headerStreamTitle.connect(_, this->managedConnections_);
    getSettings()->headerGame.connect(_, this->managedConnections_);
    getSettings()->headerUptime.connect(_, this->managedConnections_);
    getSettings()->showEditStreamInfoButtonInSplitHeader.connect(
        [this](bool, auto) {
            this->updateIcons();
        },
        this->managedConnections_);
    getSettings()->moltorinoAuthAccounts.connect(
        [this](const QString &, auto) {
            this->updateIcons();
        },
        this->managedConnections_);
    getSettings()->showChatterListInAllTwitchChannels.connect(
        [this](bool, auto) {
            this->updateIcons();
        },
        this->managedConnections_);

    auto *window = dynamic_cast<BaseWindow *>(this->window());
    if (window)
    {
        // Hack: In some cases Qt doesn't send the leaveEvent the "actual" last mouse receiver.
        // This can happen when quickly moving the mouse out of the window and right clicking.
        // To prevent the tooltip from getting stuck, we use the window's leaveEvent.
        this->managedConnections_.managedConnect(window->leaving, [this] {
            if (this->tooltipWidget_->isVisible())
            {
                this->tooltipWidget_->hide();
            }
        });
    }

    this->scaleChangedEvent(this->scale());
}

void SplitHeader::initializeLayout()
{
    assert(this->layout() == nullptr);

    this->moderationButton_ = new SvgButton(
        {
            .dark = ":/buttons/moderationDisabled-darkMode.svg",
            .light = ":/buttons/moderationDisabled-lightMode.svg",
        },
        this, {3, 3});

    this->chatModesButton_ = new SvgButton(
        {.dark = ":/buttons/chatModes.svg", .light = ":/buttons/chatModes.svg"},
        this, {5, 5});
    this->chatModesButton_->setObjectName("NoctisChatModesButton");
    this->chatModesButton_->setToolTip(uiText("Chat modes"));
    this->chatModesButton_->setAccessibleName(uiText("Chat modes"));
    this->chatModesButton_->hide();
    QObject::connect(this->chatModesButton_, &Button::leftClicked, this, [this] {
        auto channel = std::dynamic_pointer_cast<TwitchChannel>(
            this->split_->getSelectedChannel());
        if (!channel || !channel->hasModRights() || channel->roomId().isEmpty() ||
            !this->split_->getModerationMode() ||
            getApp()->getAccounts()->twitch.getCurrent()->isAnon())
            return;
        if (!this->chatModesDialog_)
            this->chatModesDialog_ = new ChatModesDialog(channel, this->split_);
        this->chatModesDialog_->show();
        this->chatModesDialog_->raise();
        this->chatModesDialog_->activateWindow();
    });

    this->chattersButton_ = new SvgButton(
        {
            .dark = ":/buttons/chatters-darkMode.svg",
            .light = ":/buttons/chatters-lightMode.svg",
        },
        this, {4, 4});

    this->statsButton_ = new SvgButton(
        {
            .dark = ":/buttons/stats-darkMode.svg",
            .light = ":/buttons/stats-lightMode.svg",
        },
        this, {5, 5});
    this->statsButton_->setToolTip(uiText("Chat statistics"));

    this->youtubeRefreshButton_ = new SvgButton(
        {
            .dark = ":/buttons/reloadLight.svg",
            .light = ":/buttons/reloadDark.svg",
        },
        this, {4, 4});
    this->youtubeRefreshButton_->setToolTip(
        uiText("Refresh YouTube live chat (find the channel's latest stream)"));
    this->youtubeRefreshButton_->hide();

    this->sendTargetButton_ = new LabelButton({}, this);
    this->sendTargetButton_->setSizePolicy(QSizePolicy::Minimum,
                                           QSizePolicy::Minimum);
    this->sendTargetButton_->hide();

    this->manageChannelButton_ = new SvgButton(
        {
            .dark = ":/buttons/editStreamInfo-darkMode.svg",
            .light = ":/buttons/editStreamInfo-lightMode.svg",
        },
        this, {6, 6});
    this->manageChannelButton_->setToolTip(uiText("Edit stream info"));
    this->manageChannelButton_->setAccessibleName(uiText("Edit stream info"));

    this->dropdownButton_ =
        new DrawnButton(DrawnButton::Symbol::Kebab, {}, this);

    /// XXX: this never gets disconnected
    QObject::connect(this->dropdownButton_, &Button::leftMousePress, this,
                     [this] {
                         this->dropdownButton_->setMenu(this->createMainMenu());
                     });

    auto *layout = makeLayout<QHBoxLayout>({
        // title
        this->titleLabel_ = makeWidget<Label>([](auto w) {
            w->setFontStyle(FontStyle::UiMediumBold);
            w->setSizePolicy(QSizePolicy::MinimumExpanding,
                             QSizePolicy::Preferred);
            w->setCentered(true);
            w->setPadding(QMargins{});
        }),
        // space
        makeWidget<BaseWidget>([](auto w) {
            w->setScaleIndependentSize(8, 4);
        }),
        // mode
        this->modeButton_ = makeWidget<RoomModesButton>([&](auto w) {
            w->setObjectName("RoomModesButton");
            w->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Minimum);
            w->hide();
            w->setEnabled(false);
        }),
        this->manageChannelButton_,
        // moderator
        this->moderationButton_,
        this->chatModesButton_,
        // chat statistics
        this->statsButton_,
        // chatter list
        this->chattersButton_,
        this->sendTargetButton_,
        this->youtubeRefreshButton_,
        // dropdown
        this->dropdownButton_,
    });

    QObject::connect(
        this->manageChannelButton_, &Button::leftClicked, this, [this] {
            auto channel = std::dynamic_pointer_cast<TwitchChannel>(
                this->split_->getSelectedChannel());
            if (!channel || channel->isEmpty())
            {
                return;
            }

            this->manageChannelButton_->setEnabled(false);
            const QPointer<SplitHeader> self(this);
            ChannelManagement::verifyAccess(
                channel, true,
                [self, channel](ChannelManagementAccess) {
                    if (!self)
                    {
                        return;
                    }
                    self->manageChannelButton_->setEnabled(true);
                    const auto selected =
                        std::dynamic_pointer_cast<TwitchChannel>(
                            self->split_->getSelectedChannel());
                    if (selected != channel)
                    {
                        self->updateIcons();
                        return;
                    }
                    ChannelManagementDialog::showForChannel(channel,
                                                            self->split_);
                },
                [self, channel](const QString &error) {
                    channel->addSystemMessage(error);
                    if (!self)
                    {
                        return;
                    }
                    self->manageChannelButton_->setEnabled(true);
                    self->updateIcons();
                });
        });

    QObject::connect(
        this->moderationButton_, &Button::clicked, this,
        [this](Qt::MouseButton button) mutable {
            switch (button)
            {
                case Qt::LeftButton:
                    if (getSettings()->moderationActions.empty())
                    {
                        getApp()->getWindows()->showSettingsDialog(
                            this, SettingsDialogPreference::ModerationActions);
                        this->split_->setModerationMode(true);
                    }
                    else
                    {
                        auto moderationMode = this->split_->getModerationMode();

                        this->split_->setModerationMode(!moderationMode);
                        // w->setDim(moderationMode ? DimButton::Dim::Some
                        //                          : DimButton::Dim::None);
                    }
                    break;

                case Qt::RightButton:
                case Qt::MiddleButton:
                    getApp()->getWindows()->showSettingsDialog(
                        this, SettingsDialogPreference::ModerationActions);
                    break;

                default:
                    break;
            }
        });

    QObject::connect(this->chattersButton_, &Button::leftClicked, this,
                     [this]() {
                         this->split_->openChatterList();
                     });

    QObject::connect(this->statsButton_, &Button::leftClicked, this, [this]() {
        const auto channel = this->split_->getSelectedChannel();
        if (dynamic_cast<TwitchChannel *>(channel.get()) != nullptr &&
            !channel->isEmpty())
        {
            showStreamStatsDialog(this->window(), channel->getName(),
                                  static_cast<TwitchChannel *>(channel.get())->isAnonymous());
        }
    });

    QObject::connect(
        this->youtubeRefreshButton_, &Button::leftClicked, this, [this]() {
            auto channel = this->split_->getChannel();
            if (auto *yt = dynamic_cast<YouTubeChannel *>(channel.get()))
            {
                yt->refreshLiveStream();
            }
            else if (auto *mc = dynamic_cast<MultiChannel *>(channel.get()))
            {
                for (const auto &child : mc->channels())
                {
                    if (auto *ytc =
                            dynamic_cast<YouTubeChannel *>(child.channel.get()))
                    {
                        ytc->refreshLiveStream();
                    }
                }
            }
        });

    QObject::connect(this->sendTargetButton_, &Button::leftClicked, this,
                     [this]() {
                         this->cycleSendTarget();
                     });

    getSettings()->customURIScheme.connect(
        [this] {
            if (auto *const drop = this->dropdownButton_)
            {
                drop->setMenu(this->createMainMenu());
            }
        },
        this->managedConnections_);

    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    this->setLayout(layout);

}

std::unique_ptr<QMenu> SplitHeader::createMainMenu()
{
    // top level menu
    const auto &h = getApp()->getHotkeys();
    auto menu = std::make_unique<QMenu>();
    auto *moreMenu = new QMenu(uiText("Mor&e"), menu.get());
    menu->setToolTipsVisible(true);
    styleMenu(menu.get());

    auto selected = this->split_->getSelectedChannel();
    auto *twitchChannel = dynamic_cast<TwitchChannel *>(selected.get());
    auto *kickChannel = dynamic_cast<KickChannel *>(selected.get());
    auto *youtubeChannel = dynamic_cast<YouTubeChannel *>(selected.get());

    menu->addAction(
        uiText("Change channel"),
        h->getDisplaySequence(HotkeyCategory::Split, "changeChannel"),
        this->split_, &Split::changeChannel);
    menu->addAction(uiText("Close"),
                    h->getDisplaySequence(HotkeyCategory::Split, "delete"),
                    this->split_, &Split::deleteFromContainer);
    menu->addSeparator();
    menu->addAction(
        uiText("Popup"),
        h->getDisplaySequence(HotkeyCategory::Window, "popup", {{"split"}}),
        this->split_, &Split::popup);
    moreMenu->addAction(
        uiText("Popup overlay"),
        h->getDisplaySequence(HotkeyCategory::Split, "popupOverlay"),
        this->split_, &Split::showOverlayWindow);
    menu->addAction(uiText(u"Search…"_s),
                    h->getDisplaySequence(HotkeyCategory::Split, "showSearch"),
                    this->split_, [this] {
                        this->split_->showSearch(true);
                    });
    moreMenu->addAction(
        uiText("Search all open tabs"),
        h->getDisplaySequence(HotkeyCategory::Split, "showGlobalSearch"),
        this->split_, [this] {
            this->split_->showSearch(false);
        });
    moreMenu->addAction(uiText(u"Set filters…"_s),
                    h->getDisplaySequence(HotkeyCategory::Split, "pickFilters"),
                    this->split_, &Split::setFiltersDialog);

    if (twitchChannel)
    {
        menu->addSeparator();

        if (getSettings()->enablePredictions &&
            twitchChannel->accessPrediction()->has_value())
        {
            menu->addAction(uiText("Open prediction"), this->split_, [this] {
                if (auto *channel = dynamic_cast<TwitchChannel *>(
                        this->split_->getSelectedChannel().get()))
                {
                    PredictionDialog::showDialog(channel, this->split_);
                }
            });
        }
        auto *bannersMenu =
            menu->addMenu(uiText(QStringLiteral("Banners in this split")));
        const bool hideAll = this->split_->perSplitHidePinnedMessage() &&
                             this->split_->perSplitHidePrediction() &&
                             this->split_->perSplitHidePoll();
        auto *hideAllBannersAction =
            bannersMenu->addAction(uiText(QStringLiteral("Hide all")));
        hideAllBannersAction->setCheckable(true);
        hideAllBannersAction->setChecked(hideAll);
        QObject::connect(hideAllBannersAction, &QAction::toggled, this->split_,
                         &Split::setPerSplitHideAllBanners);
        bannersMenu->addSeparator();
        auto *hidePinnedAction =
            bannersMenu->addAction(uiText(QStringLiteral("Hide pinned message")));
        hidePinnedAction->setCheckable(true);
        hidePinnedAction->setChecked(this->split_->perSplitHidePinnedMessage());
        QObject::connect(hidePinnedAction, &QAction::toggled, this->split_,
                         &Split::setPerSplitHidePinnedMessage);
        auto *hidePredictionAction =
            bannersMenu->addAction(uiText(QStringLiteral("Hide prediction")));
        hidePredictionAction->setCheckable(true);
        hidePredictionAction->setChecked(
            this->split_->perSplitHidePrediction());
        QObject::connect(hidePredictionAction, &QAction::toggled, this->split_,
                         &Split::setPerSplitHidePrediction);
        auto *hidePollAction =
            bannersMenu->addAction(uiText(QStringLiteral("Hide poll")));
        hidePollAction->setCheckable(true);
        hidePollAction->setChecked(this->split_->perSplitHidePoll());
        QObject::connect(hidePollAction, &QAction::toggled, this->split_,
                         &Split::setPerSplitHidePoll);

        bannersMenu->addAction(uiText(QStringLiteral("Restore dismissed banners")),
                        this->split_, &Split::recoverDismissedBanners);
        menu->addSeparator();
    }
    else if (kickChannel || youtubeChannel)
    {
        menu->addSeparator();
    }

    if (twitchChannel || kickChannel || youtubeChannel)
    {
        menu->addAction(
            uiText(OPEN_IN_BROWSER),
            h->getDisplaySequence(HotkeyCategory::Split, "openInBrowser"),
            this->split_, &Split::openInBrowser);
        if (twitchChannel)
        {
            moreMenu->addAction(uiText(OPEN_PLAYER_IN_BROWSER),
                            h->getDisplaySequence(HotkeyCategory::Split,
                                                  "openPlayerInBrowser"),
                            this->split_, &Split::openBrowserPlayer);
        }
        if (!getSettings()->customURIScheme.getValue().isEmpty())
        {
            moreMenu->addAction(uiText("Open in custom player"),
                            h->getDisplaySequence(HotkeyCategory::Split,
                                                  "openInCustomPlayer"),
                            this->split_, &Split::openWithCustomScheme);
        }

        if ((twitchChannel || kickChannel) &&
            this->split_->getChannel()->hasModRights())
        {
            menu->addAction(
                uiText(OPEN_MOD_VIEW_IN_BROWSER),
                h->getDisplaySequence(HotkeyCategory::Split, "openModView"),
                this->split_, &Split::openModViewInBrowser);
        }

        if (twitchChannel && twitchChannel->hasModRights())
        {
            menu->addAction(
                uiText("Open &reward queue"),
                h->getDisplaySequence(HotkeyCategory::Split, "openRewardQueue"),
                this->split_, &Split::openRewardQueue);
        }

        if (twitchChannel && !twitchChannel->isEmpty() &&
            canShowChannelManagementButton(*twitchChannel))
        {
            auto managedChannel =
                std::dynamic_pointer_cast<TwitchChannel>(selected);
            auto *manageAction =
                menu->addAction(uiText("Manage channel..."), this->split_,
                                [managedChannel, parent = this->split_] {
                                    ChannelManagementDialog::showForChannel(
                                        managedChannel, parent);
                                });
            manageAction->setToolTip(
                uiText("Edit stream information or run a commercial as the "
                "broadcaster or a verified channel editor."));
        }

        if (twitchChannel)
        {
            menu->addAction(
                    uiText("Create a clip"),
                    h->getDisplaySequence(HotkeyCategory::Split, "createClip"),
                    this->split_,
                    [twitchChannel] {
                        twitchChannel->createClip({}, {});
                    })
                ->setVisible(twitchChannel->isLive());
        }

        if (this->split_->getIndirectChannel().getType() ==
            Channel::Type::TwitchWatching)
        {
            menu->addAction(uiText("Reset /watching"), this->split_, [] {
                if (!getApp()
                         ->getTwitch()
                         ->getWatchingChannel()
                         .get()
                         ->isEmpty())
                {
                    getApp()->getTwitch()->setWatchingChannel(
                        Channel::getEmpty());
                }
            });
        }

        menu->addSeparator();
    }

    if (this->split_->getSelectedChannel()->getType() ==
        Channel::Type::TwitchWhispers)
    {
        const auto uid = getApp()->getAccounts()->twitch.getCurrent()->getUserId();
        if (whisperhistory::hasOlder(uid))
            menu->addAction(uiText("Load older whispers"), this, [uid, selected] {
                whisperhistory::loadPage(uid, selected, false);
            });
        menu->addAction(
            uiText(OPEN_WHISPERS_IN_BROWSER),
            h->getDisplaySequence(HotkeyCategory::Split, "openInBrowser"),
            this->split_, &Split::openWhispersInBrowser);
        menu->addSeparator();
    }

    // reload / reconnect
    if (this->split_->getChannel()->canReconnect())
    {
        menu->addAction(
            uiText("Reconnect"),
            h->getDisplaySequence(HotkeyCategory::Split, "reconnect"), this,
            &SplitHeader::reconnect);
    }

    if (twitchChannel || kickChannel)
    {
        auto bothSeq = h->getDisplaySequence(
            HotkeyCategory::Split, "reloadEmotes", {std::vector<QString>()});
        auto channelSeq = h->getDisplaySequence(HotkeyCategory::Split,
                                                "reloadEmotes", {{"channel"}});
        auto subSeq = h->getDisplaySequence(HotkeyCategory::Split,
                                            "reloadEmotes", {{"subscriber"}});
        moreMenu->addAction(uiText("Reload channel emotes"),
                        channelSeq.isEmpty() ? bothSeq : channelSeq, this,
                        &SplitHeader::reloadChannelEmotes);
        if (twitchChannel)
        {
            moreMenu->addAction(uiText("Reload subscriber emotes"),
                            subSeq.isEmpty() ? bothSeq : subSeq, this,
                            &SplitHeader::reloadSubscriberEmotes);
        }
    }

    if (twitchChannel)
    {
        menu->addAction(uiText("Chat statistics"), this,
                        [this, name = twitchChannel->getName(), anonymous = twitchChannel->isAnonymous()] {
                            showStreamStatsDialog(this->window(), name, anonymous);
                        });
    }

    menu->addSeparator();

    menu->addMenu(moreMenu);

    auto modModeSeq = h->getDisplaySequence(HotkeyCategory::Split,
                                            "setModerationMode", {{"toggle"}});
    if (modModeSeq.isEmpty())
    {
        modModeSeq =
            h->getDisplaySequence(HotkeyCategory::Split, "setModerationMode",
                                  {std::vector<QString>()});
        // this makes a full std::optional<> with an empty vector inside
    }
    moreMenu->addAction(
        uiText("&Toggle moderation mode"), modModeSeq, this->split_, [this]() {
            this->split_->setModerationMode(!this->split_->getModerationMode());
        });

    if (this->split_->getChannel()->getType() == Channel::Type::TwitchMentions)
    {
        auto *action = new QAction(moreMenu);
        action->setText(uiText("Enable /mention tab highlights"));
        action->setCheckable(true);

        QObject::connect(moreMenu, &QMenu::aboutToShow, this, [action]() {
            action->setChecked(getSettings()->highlightMentions);
        });
        QObject::connect(action, &QAction::triggered, this, []() {
            getSettings()->highlightMentions =
                !getSettings()->highlightMentions;
        });

        moreMenu->addAction(action);
    }

    if (canShowChatterList(this->split_->getChannel()))
    {
        moreMenu->addAction(
            uiText("Show chatter &list"),
            h->getDisplaySequence(HotkeyCategory::Split, "openViewerList"),
            this->split_, &Split::openChatterList);
    }

    if (twitchChannel)
    {
        moreMenu->addAction(uiText("&Subscribe"),
                            h->getDisplaySequence(HotkeyCategory::Split,
                                                  "openSubscriptionPage"),
                            this->split_, &Split::openSubPage);

        {
            auto *action = new QAction(moreMenu);
            action->setText(uiText("&Notify when live"));
            action->setCheckable(true);

            auto notifySeq = h->getDisplaySequence(
                HotkeyCategory::Split, "setChannelNotification", {{"toggle"}});
            if (notifySeq.isEmpty())
            {
                notifySeq = h->getDisplaySequence(HotkeyCategory::Split,
                                                  "setChannelNotification",
                                                  {std::vector<QString>()});
                // this makes a full std::optional<> with an empty vector inside
            }
            action->setShortcut(notifySeq);

            QObject::connect(
                moreMenu, &QMenu::aboutToShow, this, [action, this]() {
                    action->setChecked(
                        getApp()->getNotifications()->isChannelNotified(
                            this->split_->getSelectedChannel()->getName(),
                            Platform::Twitch));
                });
            QObject::connect(action, &QAction::triggered, this, [this]() {
                getApp()->getNotifications()->updateChannelNotification(
                    this->split_->getSelectedChannel()->getName(),
                    Platform::Twitch);
            });

            moreMenu->addAction(action);
        }

        {
            auto *action = new QAction(moreMenu);
            action->setText(uiText("&Mute highlight sounds"));
            action->setCheckable(true);

            auto notifySeq = h->getDisplaySequence(
                HotkeyCategory::Split, "setHighlightSounds", {{"toggle"}});
            if (notifySeq.isEmpty())
            {
                notifySeq = h->getDisplaySequence(HotkeyCategory::Split,
                                                  "setHighlightSounds",
                                                  {std::vector<QString>()});
            }
            action->setShortcut(notifySeq);

            QObject::connect(
                moreMenu, &QMenu::aboutToShow, this, [action, this]() {
                    action->setChecked(getSettings()->isMutedChannel(
                        this->split_->getSelectedChannel()->getName()));
                });
            QObject::connect(action, &QAction::triggered, this, [this]() {
                getSettings()->toggleMutedChannel(
                    this->split_->getSelectedChannel()->getName());
            });

            moreMenu->addAction(action);
        }
    }

    moreMenu->addSeparator();
    moreMenu->addAction(
        uiText("&Clear messages"),
        h->getDisplaySequence(HotkeyCategory::Split, "clearMessages"),
        this->split_, &Split::clear);
    moreMenu->addSeparator();
    auto *helpMenu = moreMenu->addMenu(uiText("How to..."));
    helpMenu->addAction(uiText("move split"), this->split_, &Split::explainMoving);
    helpMenu->addAction(uiText("add/split"), this->split_,
                        &Split::explainSplitting);

    return menu;
}

void SplitHeader::updateRoomModes()
{
    assert(this->modeButton_ != nullptr);
    auto chan = this->split_->getSelectedChannel();

    // Update the mode button
    if (auto *twitchChannel = dynamic_cast<TwitchChannel *>(chan.get()))
    {
        this->modeButton_->setEnabled(false);

        QString text;
        {
            auto roomModes = twitchChannel->accessRoomModes();
            text = formatRoomModeUnclean(*roomModes);

        }
        cleanRoomModeText(text, twitchChannel->hasModRights());

        // set the label text

        if (!text.isEmpty())
        {
            this->modeButton_->setText(text);
            this->modeButton_->show();
        }
        else
        {
            this->modeButton_->hide();
        }

    }
    else if (auto *kc = dynamic_cast<KickChannel *>(chan.get()))
    {
        this->modeButton_->setEnabled(false);

        QString text = formatRoomModeUnclean(kc->roomModes());
        cleanRoomModeText(text, false);

        if (!text.isEmpty())
        {
            this->modeButton_->setText(text);
            this->modeButton_->show();
        }
        else
        {
            this->modeButton_->hide();
        }
    }
    else
    {
        this->modeButton_->hide();
    }
}

void SplitHeader::resetThumbnail()
{
    this->lastThumbnail_.invalidate();
    this->thumbnail_.clear();
}

void SplitHeader::handleChannelChanged()
{
    if (this->chatModesDialog_)
    {
        this->chatModesDialog_->close();
        this->chatModesDialog_.clear();
    }
    this->resetThumbnail();

    this->updateChannelText();

    this->channelConnections_.clear();
    auto channel = this->split_->getChannel();
    if (auto *multiChannel = dynamic_cast<MultiChannel *>(channel.get()))
    {
        this->channelConnections_.managedConnect(
            multiChannel->activeChannelChanged, [this] {
                this->handleChannelChanged();
                this->updateIcons();
                this->updateRoomModes();
            });
        for (const auto &child : multiChannel->channels())
        {
            auto *chan = child.channel.get();
            if (auto *tc = dynamic_cast<TwitchChannel *>(chan))
            {
                this->channelConnections_.managedConnect(
                    tc->streamStatusChanged, [this]() {
                        this->updateChannelText();
                    });
            }
            else if (auto *kc = dynamic_cast<KickChannel *>(chan))
            {
                this->channelConnections_.managedConnect(
                    kc->streamDataChanged, [this]() {
                        this->updateChannelText();
                    });
            }
            else if (auto *yt = dynamic_cast<YouTubeChannel *>(chan))
            {
                this->channelConnections_.managedConnect(
                    yt->streamDataChanged, [this]() {
                        this->updateChannelText();
                    });
            }
        }
        if (const auto *active = multiChannel->activeChannel())
        {
            channel = active->channel;
        }
    }
    else if (auto *kickChannel = dynamic_cast<KickChannel *>(channel.get()))
    {
        this->channelConnections_.managedConnect(kickChannel->streamDataChanged,
                                                 [this]() {
                                                     this->updateChannelText();
                                                 });
    }
    else if (auto *youtubeChannel =
                 dynamic_cast<YouTubeChannel *>(channel.get()))
    {
        this->channelConnections_.managedConnect(
            youtubeChannel->streamDataChanged, [this]() {
                this->updateChannelText();
            });
    }

    if (auto *twitchChannel = dynamic_cast<TwitchChannel *>(channel.get()))
    {
        this->channelConnections_.managedConnect(
            twitchChannel->streamStatusChanged, [this]() {
                this->updateChannelText();
            });
        this->channelConnections_.managedConnect(
            twitchChannel->roomIdAssigned, [this]() {
                this->updateIcons();
            });
    }

    auto splitChannel = this->split_->getChannel();
    bool hasYouTube =
        dynamic_cast<YouTubeChannel *>(splitChannel.get()) != nullptr;
    if (!hasYouTube)
    {
        if (auto *mc = dynamic_cast<MultiChannel *>(splitChannel.get()))
        {
            for (const auto &child : mc->channels())
            {
                if (dynamic_cast<YouTubeChannel *>(child.channel.get()))
                {
                    hasYouTube = true;
                    break;
                }
            }
        }
    }
    if (this->youtubeRefreshButton_)
    {
        this->youtubeRefreshButton_->setVisible(hasYouTube);
    }

    this->updateSendTargetButton();
}

namespace {

QString multiPlatformName(MultiChannel::Platform platform)
{
    switch (platform)
    {
        case MultiChannel::Platform::Twitch:
            return u"Twitch"_s;
        case MultiChannel::Platform::Kick:
            return u"Kick"_s;
        case MultiChannel::Platform::YouTube:
            return u"YouTube"_s;
    }
    return {};
}

}  // namespace

void SplitHeader::updateSendTargetButton()
{
    if (!this->sendTargetButton_)
    {
        return;
    }

    auto channel = this->split_->getChannel();
    auto *mc = dynamic_cast<MultiChannel *>(channel.get());
    if (!mc)
    {
        this->sendTargetButton_->hide();
        return;
    }

    auto channels = mc->channels();
    int writable = 0;
    for (const auto &child : channels)
    {
        if (child.channel->isWritable())
        {
            writable++;
        }
    }
    if (writable < 2)
    {
        this->sendTargetButton_->hide();
        return;
    }

    const auto *active = mc->activeChannel();
    if (!active)
    {
        this->sendTargetButton_->hide();
        return;
    }

    const auto name = active->channel->getName();
    const auto platform = multiPlatformName(active->platform);
    this->sendTargetButton_->setText(name);
    this->sendTargetButton_->setToolTip(uiText(u"Sending to: ") % name % u" (" %
                                        platform % uiText(u"). Click to change."));
    this->sendTargetButton_->show();
}

void SplitHeader::cycleSendTarget()
{
    auto channel = this->split_->getChannel();
    auto *mc = dynamic_cast<MultiChannel *>(channel.get());
    if (!mc)
    {
        return;
    }

    auto channels = mc->channels();
    const size_t count = channels.size();
    if (count == 0)
    {
        return;
    }

    const size_t current = mc->activeChannelIndex();
    for (size_t step = 1; step <= count; step++)
    {
        const size_t index = (current + step) % count;
        if (channels[index].channel->isWritable())
        {
            mc->setActiveChannelIndex(index);
            getApp()->getWindows()->forceLayoutChannelViews();
            break;
        }
    }
}

void SplitHeader::scaleChangedEvent(float scale)
{
    int w = int(BUTTON_WIDTH * scale);
    this->modeButton_->setFont(
        getApp()->getFonts()->getFont(FontStyle::ChatMediumSmall, scale));
    this->modeButton_->setPadding(QSize(qRound(8 * scale), 0));

    this->setFixedHeight(std::max(this->fontMetrics().height() + 2, int(24 * scale)));
    this->dropdownButton_->setFixedWidth(w);
    this->manageChannelButton_->setFixedWidth(w);
    this->moderationButton_->setFixedWidth(w);
    this->chatModesButton_->setFixedWidth(w);
    this->chattersButton_->setFixedWidth(w);
    this->statsButton_->setFixedWidth(w);
    this->youtubeRefreshButton_->setFixedWidth(w);

}

void SplitHeader::updateChannelText()
{
    auto indirectChannel = this->split_->getIndirectChannel();
    this->isLive_ = false;
    this->tooltipText_ = QString();

    if (auto *mc =
            dynamic_cast<MultiChannel *>(this->split_->getChannel().get()))
    {
        QString mainText;
        bool first = true;
        for (const auto &child : mc->channels())
        {
            if (!first)
            {
                mainText += ", ";
            }
            first = false;
            mainText += child.channel->getLocalizedName();
        }

        auto viewers = sumMultichannelViewers(*mc);
        this->isLive_ = viewers.anyLive;

        QString suffix;
        if (viewers.anyLive)
        {
            suffix += " (live)";
            if (mc->combinedViewerCount())
            {
                suffix += " - " + localizeNumbers(viewers.sum);
            }
        }
        if (!mainText.isEmpty() && !this->split_->getFilters().empty())
        {
            suffix += " - filtered";
        }

        this->titleLabel_->setDetails(QString());
        this->titleLabel_->setLeadingDot(QColor());
        this->titleLabel_->setShouldElide(true);
        this->titleLabel_->setElideSuffix(suffix);
        this->titleLabel_->setText(mainText.isEmpty() ? uiText("<empty>") : mainText);
        this->tooltipText_ = formatMultiChannelTooltip(*mc);
        return;
    }

    this->titleLabel_->setShouldElide(false);
    this->titleLabel_->setElideSuffix(QString());
    this->titleLabel_->setDetails(QString());
    this->titleLabel_->setLeadingDot(QColor());

    auto selectedChannel = this->split_->getSelectedChannel();

    auto title = selectedChannel->getLocalizedName();

    if (indirectChannel.getType() == Channel::Type::TwitchWatching)
    {
        title = "watching: " + (title.isEmpty() ? "none" : title);
    }

    if (auto *twitchChannel =
            dynamic_cast<TwitchChannel *>(selectedChannel.get()))
    {
        if (twitchChannel->isAnonymous() && !title.isEmpty())
        {
            title += " (anonymous)";
        }

        const auto streamStatus = twitchChannel->accessStreamStatus();

        if (streamStatus->live)
        {
            this->isLive_ = true;
            // XXX: This URL format can be figured out from the Helix Get Streams API which we parse in TwitchChannel::parseLiveStatus
            QString url = "https://static-cdn.jtvnw.net/"
                          "previews-ttv/live_user_" +
                          selectedChannel->getName().toLower();
            switch (getSettings()->thumbnailSizeStream.getValue())
            {
                case 1:
                    url.append("-80x45.jpg");
                    break;
                case 2:
                    url.append("-160x90.jpg");
                    break;
                case 3:
                    url.append("-360x203.jpg");
                    break;
                default:
                    url = "";
            }
            if (!url.isEmpty() &&
                (!this->lastThumbnail_.isValid() ||
                 this->lastThumbnail_.elapsed() > THUMBNAIL_MAX_AGE_MS))
            {
                NetworkRequest(url, NetworkRequestType::Get)
                    .caller(this)
                    .onSuccess([this](auto result) {
                        assert(!isAppAboutToQuit());

                        // NOTE: We do not follow the redirects, so we need to make sure we only treat code 200 as a valid image
                        if (result.status() == 200)
                        {
                            this->thumbnail_ = QString::fromLatin1(
                                result.getData().toBase64());
                        }
                        else
                        {
                            this->thumbnail_.clear();
                        }
                        this->updateChannelText();
                    })
                    .execute();
                this->lastThumbnail_.restart();
            }
            this->tooltipText_ = formatTooltip(*streamStatus, this->thumbnail_);

            // A dot instead of "(live)", the details muted after the name.
            this->titleLabel_->setLeadingDot(
                streamStatus->rerun ? this->theme->tabs.rerunIndicator
                                    : QColor(0xff, 0x4f, 0x5e));
            this->titleLabel_->setDetails(formatStreamDetails(
                *streamStatus, *getSettings(),
                twitchChannel->getSharedChatSessionParticipants()));
        }
        else
        {
            this->tooltipText_ = formatOfflineTooltip(*streamStatus);
        }
    }
    else if (auto *kickChannel =
                 dynamic_cast<KickChannel *>(selectedChannel.get()))
    {
        const auto &stream = kickChannel->streamData();
        auto twitch = toTwitchStreamStatus(stream);
        if (stream.isLive)
        {
            this->isLive_ = true;
            if (!stream.thumbnailUrl.isEmpty() &&
                (!this->lastThumbnail_.isValid() ||
                 this->lastThumbnail_.elapsed() > THUMBNAIL_MAX_AGE_MS))
            {
                NetworkRequest(stream.thumbnailUrl, NetworkRequestType::Get)
                    .caller(this)
                    .followRedirects(true)
                    .onSuccess([this](const auto &result) {
                        assert(!isAppAboutToQuit());

                        this->thumbnail_ =
                            QString::fromLatin1(result.getData().toBase64());
                        this->updateChannelText();
                    })
                    .execute();
                this->lastThumbnail_.restart();
            }
            this->tooltipText_ = formatTooltip(twitch, this->thumbnail_, true);
            this->titleLabel_->setLeadingDot(QColor(0xff, 0x4f, 0x5e));
            this->titleLabel_->setDetails(
                formatStreamDetails(twitch, *getSettings(), {}));
        }
        else
        {
            this->tooltipText_ = formatOfflineTooltip(twitch);
        }
    }
    else if (auto *youtubeChannel =
                 dynamic_cast<YouTubeChannel *>(selectedChannel.get()))
    {
        const auto &stream = youtubeChannel->streamData();
        auto name = youtubeHeaderName(stream);
        if (!name.isEmpty())
        {
            title = name;
        }
        if (stream.isLive)
        {
            this->isLive_ = true;
            if (!stream.thumbnailUrl.isEmpty() &&
                (!this->lastThumbnail_.isValid() ||
                 this->lastThumbnail_.elapsed() > THUMBNAIL_MAX_AGE_MS))
            {
                NetworkRequest(stream.thumbnailUrl, NetworkRequestType::Get)
                    .caller(this)
                    .followRedirects(true)
                    .onSuccess([this](const auto &result) {
                        assert(!isAppAboutToQuit());

                        this->thumbnail_ =
                            QString::fromLatin1(result.getData().toBase64());
                        this->updateChannelText();
                    })
                    .execute();
                this->lastThumbnail_.restart();
            }
            this->tooltipText_ = formatYouTubeTooltip(stream, this->thumbnail_);

            title += " (live)";
            if (getSettings()->headerViewerCount && stream.viewerCount >= 0)
            {
                title += " - " + localizeNumbers(stream.viewerCount);
            }
        }
        else
        {
            this->tooltipText_ = formatYouTubeOfflineTooltip(stream);
        }
    }

    if (!title.isEmpty() && !this->split_->getFilters().empty())
    {
        title += " - filtered";
    }

    this->titleLabel_->setText(title.isEmpty() ? uiText("<empty>") : title);
}

void SplitHeader::updateIcons()
{
    auto channel = this->split_->getSelectedChannel();
    const auto *twitch = dynamic_cast<TwitchChannel *>(channel.get());
    const bool canChangeModes = twitch && !twitch->roomId().isEmpty() &&
        twitch->hasModRights() && this->split_->getModerationMode() &&
        !getApp()->getAccounts()->twitch.getCurrent()->isAnon();
    this->chatModesButton_->setVisible(canChangeModes);
    this->chatModesButton_->setColor(this->theme->window.text);
    if (this->chatModesDialog_ &&
        (!canChangeModes || !static_cast<ChatModesDialog *>(this->chatModesDialog_.data())->validContext()))
    {
        this->chatModesDialog_->close();
        this->chatModesDialog_.clear();
    }

    if (channel->isTwitchOrKickChannel())
    {
        if (auto *twitchChannel = dynamic_cast<TwitchChannel *>(channel.get());
            twitchChannel != nullptr && !twitchChannel->isEmpty())
        {
            this->manageChannelButton_->setVisible(
                getSettings()->showEditStreamInfoButtonInSplitHeader &&
                canShowChannelManagementButton(*twitchChannel));

        }
        else
        {
            this->manageChannelButton_->hide();
        }

        auto moderationMode = this->split_->getModerationMode() &&
                              !getSettings()->moderationActions.empty();

        if (moderationMode)
        {
            this->moderationButton_->setSource({
                .dark = ":/buttons/moderationEnabled-darkMode.svg",
                .light = ":/buttons/moderationEnabled-lightMode.svg",
            });
            this->moderationButton_->setToolTip(uiText("Disable moderation mode"));
            this->moderationButton_->setAccessibleName(uiText("Disable moderation mode"));
        }
        else
        {
            this->moderationButton_->setSource({
                .dark = ":/buttons/moderationDisabled-darkMode.svg",
                .light = ":/buttons/moderationDisabled-lightMode.svg",
            });
            this->moderationButton_->setToolTip(uiText("Enable moderation mode"));
            this->moderationButton_->setAccessibleName(uiText("Enable moderation mode"));
        }

        if (channel->hasModRights() || moderationMode)
        {
            this->moderationButton_->show();
        }
        else
        {
            this->moderationButton_->hide();
        }
    }
    else
    {
        this->manageChannelButton_->hide();
        this->moderationButton_->hide();
    }

    if (canShowChatterList(this->split_->getChannel()))
    {
        this->chattersButton_->show();
    }
    else
    {
        this->chattersButton_->hide();
    }

    this->statsButton_->setVisible(
        dynamic_cast<TwitchChannel *>(channel.get()) != nullptr &&
        !channel->isEmpty());
}

void SplitHeader::paintEvent(QPaintEvent * /*event*/)
{
    QPainter painter(this);

    QColor background = this->theme->splits.header.background;
    QColor border = this->theme->splits.header.border;

    if (this->split_->hasFocus())
    {
        background = this->theme->splits.header.focusedBackground;
        border = this->theme->splits.header.focusedBorder;
    }

    painter.fillRect(this->rect(), background);
    painter.setPen(border);
    painter.drawRect(0, 0, this->width() - 1, this->height() - 2);
    painter.fillRect(0, this->height() - 1, this->width(), 1, background);
}

void SplitHeader::mousePressEvent(QMouseEvent *event)
{
    switch (event->button())
    {
        case Qt::LeftButton: {
            this->split_->setFocus(Qt::MouseFocusReason);

            this->dragging_ = true;

            this->dragStart_ = event->pos();
        }
        break;

        case Qt::RightButton: {
            auto *menu = this->createMainMenu().release();
            menu->setAttribute(Qt::WA_DeleteOnClose);
            menu->popup(this->mapToGlobal(event->pos() + QPoint(0, 4)));
        }
        break;

        case Qt::MiddleButton: {
            this->split_->openInBrowser();
        }
        break;

        default: {
        }
        break;
    }

    this->doubleClicked_ = false;
}

void SplitHeader::mouseReleaseEvent(QMouseEvent * /*event*/)
{
    this->dragging_ = false;
}

void SplitHeader::mouseMoveEvent(QMouseEvent *event)
{
    if (this->dragging_)
    {
        if (distance(this->dragStart_, event->pos()) > 15 * this->scale())
        {
            this->split_->drag();
            this->dragging_ = false;
        }
    }
}

void SplitHeader::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton)
    {
        this->split_->changeChannel();
    }
    this->doubleClicked_ = true;
}

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
void SplitHeader::enterEvent(QEnterEvent *event)
#else
void SplitHeader::enterEvent(QEvent *event)
#endif
{
    if (!this->tooltipText_.isEmpty())
    {
        this->tooltipWidget_->setOne({nullptr, this->tooltipText_});
        const bool isMulti = dynamic_cast<MultiChannel *>(
                                 this->split_->getChannel().get()) != nullptr;
        // A wrapping label sizes to a break in the text, which drops the
        // status of a long channel name onto the next line. Multi rows are
        // already one line each, so size the tooltip to the longest row.
        this->tooltipWidget_->setWordWrap(!isMulti);
        this->tooltipWidget_->adjustSize();

        // On Windows, a lot of the resizing/activating happens when calling
        // show() and calling it doesn't synchronously create a visible window,
        // so moving the window won't cause the visible window to jump.
        //
        // On other platforms, this isn't the case, hence we call show() after
        // moving.
#ifdef Q_OS_WIN
        this->tooltipWidget_->show();
#endif

        auto pos =
            this->mapToGlobal(this->rect().bottomLeft()) +
            QPoint((this->width() - this->tooltipWidget_->width()) / 2, 1);

        this->tooltipWidget_->moveTo(pos,
                                     widgets::BoundsChecking::CursorPosition);

#ifndef Q_OS_WIN
        this->tooltipWidget_->show();
#endif
    }

    BaseWidget::enterEvent(event);
}

void SplitHeader::leaveEvent(QEvent *event)
{
    this->tooltipWidget_->hide();

    BaseWidget::leaveEvent(event);
}

void SplitHeader::themeChangedEvent()
{
    this->chatModesButton_->setColor(this->theme->window.text);
    auto palette = QPalette();

    if (this->split_->hasFocus())
    {
        palette.setColor(QPalette::WindowText,
                         this->theme->splits.header.focusedText);
    }
    else
    {
        // The channel name is the main thing in the header: bright, not the
        // dim header grey (the modes next to it are the quiet part).
        palette.setColor(QPalette::WindowText,
                         this->theme->messages.textColors.regular);
    }
    this->titleLabel_->setPalette(palette);

    QPalette modes;
    auto modeColor = this->theme->messages.textColors.regular;
    modeColor.setAlphaF(modeColor.alphaF() * .85);
    modes.setColor(QPalette::WindowText, modeColor);
    this->modeButton_->setPalette(modes);
    this->modeButton_->setFont(
        getApp()->getFonts()->getFont(FontStyle::ChatMediumSmall, this->scale()));

    this->update();
}

void SplitHeader::reloadChannelEmotes()
{
    using namespace std::chrono_literals;

    auto now = std::chrono::steady_clock::now();
    if (this->lastReloadedChannelEmotes_ + 1s > now)
    {
        return;
    }
    this->lastReloadedChannelEmotes_ = now;

    auto channel = this->split_->getSelectedChannel();

    if (auto *twitchChannel = dynamic_cast<TwitchChannel *>(channel.get()))
    {
        twitchChannel->refreshFFZChannelEmotes(true);
        twitchChannel->refreshBTTVChannelEmotes(true);
        twitchChannel->refreshSevenTVChannelEmotes(true);
        twitchChannel->refreshBadgesProviders();
        // New paints and personal emotes that the live updates missed.
        if (auto *eventApi = getApp()->getSeventvEventAPI())
        {
            eventApi->resubscribeTwitchChannel(twitchChannel->roomId());
        }
    }
    else if (auto *kc = dynamic_cast<KickChannel *>(channel.get()))
    {
        kc->reloadSeventvEmotes(true);
    }
}

void SplitHeader::reloadSubscriberEmotes()
{
    using namespace std::chrono_literals;

    auto now = std::chrono::steady_clock::now();
    if (this->lastReloadedSubEmotes_ + 1s > now)
    {
        return;
    }
    this->lastReloadedSubEmotes_ = now;

    auto channel = this->split_->getSelectedChannel();
    if (auto *twitchChannel = dynamic_cast<TwitchChannel *>(channel.get()))
    {
        twitchChannel->refreshTwitchChannelEmotes(true);
    }
}

void SplitHeader::reconnect()
{
    this->split_->getChannel()->reconnect();
}

}  // namespace chatterino
