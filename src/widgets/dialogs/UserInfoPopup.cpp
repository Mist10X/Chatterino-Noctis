// SPDX-FileCopyrightText: 2018 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "common/UiLanguage.hpp"
#include "widgets/dialogs/UserInfoPopup.hpp"
#include "widgets/dialogs/UsercardAutoMod.hpp"
#include "widgets/dialogs/UsercardInventory.hpp"
#include "widgets/dialogs/UsercardRoleButtons.hpp"

#ifdef Q_OS_WIN
#    include <Windows.h>
#endif

#include "Application.hpp"
#include "common/Channel.hpp"
#include "common/Literals.hpp"
#include "common/network/NetworkProxy.hpp"
#include "common/network/NetworkRequest.hpp"
#include "common/network/NetworkResult.hpp"
#ifdef NOCTIS_PUBLIC_RELAY
#    include "common/network/PublicLastMessageApi.hpp"
#    include "common/network/PublicServerAccess.hpp"
#    include "widgets/helper/ChatBanVisibility.hpp"
#    include "widgets/helper/PublicLastMessage.hpp"
#    include "widgets/helper/PublicBanHistoryWidget.hpp"
#    include "widgets/helper/PublicBanMarkers.hpp"
#endif
#include "common/QLogging.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "controllers/commands/builtin/Misc.hpp"
#include "controllers/commands/CommandContext.hpp"
#include "controllers/commands/CommandController.hpp"
#include "controllers/highlights/HighlightBlacklistUser.hpp"
#include "controllers/hotkeys/HotkeyController.hpp"
#include "controllers/userdata/UserDataController.hpp"
#include "messages/Emote.hpp"
#include "messages/Image.hpp"
#include "messages/Link.hpp"
#include "messages/Message.hpp"
#include "messages/MessageBuilder.hpp"
#include "messages/MessageElement.hpp"
#include "providers/IvrApi.hpp"
#include "providers/kick/KickAccount.hpp"
#include "providers/kick/KickApi.hpp"
#include "providers/kick/KickChatServer.hpp"
#include "providers/moltorino/MoltorinoAuth.hpp"
#include "providers/pronouns/Pronouns.hpp"
#include "providers/seventv/paints/Paint.hpp"
#include "providers/seventv/SeventvPaints.hpp"
#include "providers/twitch/api/Helix.hpp"
#include "providers/twitch/api/TwitchGql.hpp"
#include "providers/twitch/api/UsercardModeration.hpp"
#include "providers/twitch/LiveRestriction.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "providers/twitch/TwitchBadge.hpp"
#include "providers/twitch/TwitchBadges.hpp"
#include "providers/twitch/ModeratorAutoReplies.hpp"
#include "providers/twitch/TwitchChannel.hpp"
#include "providers/twitch/LocalChatMute.hpp"
#include "widgets/dialogs/ModerationWorkspaceDialog.hpp"
#include "providers/twitch/TwitchIrc.hpp"
#include "providers/twitch/TwitchIrcServer.hpp"
#include "providers/twitch/PublicChatLogs.hpp"
#include "providers/twitch/TwitchNameHistory.hpp"
#include "providers/twitch/UsercardBadges.hpp"
#include "providers/twitch/UsercardBadgeRequest.hpp"
#include "providers/youtube/YouTubeChannel.hpp"
#include "singletons/Fonts.hpp"
#include "singletons/Resources.hpp"
#include "singletons/Settings.hpp"
#include "singletons/StreamerMode.hpp"
#include "singletons/Theme.hpp"
#include "singletons/WindowManager.hpp"
#include "util/Clipboard.hpp"
#include "util/FormatTime.hpp"
#include "util/FormatTime.hpp"
#include "util/Helpers.hpp"
#include "util/IncognitoBrowser.hpp"
#include "util/LayoutCreator.hpp"
#include "widgets/layout/FlowLayout.hpp"
#include "util/PostToThread.hpp"
#include "widgets/buttons/FollowButton.hpp"
#include "widgets/buttons/LabelButton.hpp"
#include "widgets/buttons/PixmapButton.hpp"
#include "widgets/buttons/SvgButton.hpp"
#include "widgets/helper/ModerationChrome.hpp"
#include "widgets/dialogs/EditUserNotesDialog.hpp"
#include "widgets/helper/ChannelAvatarLabel.hpp"
#include "widgets/helper/RoundAvatar.hpp"
#include "widgets/helper/ChannelView.hpp"
#include "widgets/helper/MenuStyle.hpp"
#include "util/Twitch.hpp"
#include "widgets/helper/NoctisTooltip.hpp"

#include <QTextLayout>
#include <QWindow>
#include "widgets/helper/UsercardChrome.hpp"
#include "widgets/helper/UsercardRolesPage.hpp"
#include "widgets/helper/UsercardMotionViewport.hpp"
#include "widgets/helper/UsercardResizeGrip.hpp"
#include "widgets/helper/Line.hpp"
#include "widgets/helper/LiveIndicator.hpp"
#include "widgets/helper/ScalingSpacerItem.hpp"
#include "widgets/Label.hpp"
#include "widgets/MarkdownLabel.hpp"
#include "widgets/Notebook.hpp"
#include "widgets/Scrollbar.hpp"
#include "widgets/TooltipWidget.hpp"
#include "widgets/splits/Split.hpp"
#include "widgets/splits/SplitContainer.hpp"
#include "widgets/Window.hpp"

#include <IrcMessage>
#include <QApplication>
#include <QBuffer>
#include <QCheckBox>
#include <QColor>
#include <QDate>
#include <QDesktopServices>
#include <QFile>
#include <QFontMetrics>
#include <QHelpEvent>
#include <QFrame>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHash>
#include <QHBoxLayout>
#include <QImageReader>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
#include <QImage>
#include <QJsonArray>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QList>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QMetaEnum>
#include <QMouseEvent>
#include <QMovie>
#include <QMutex>
#include <QMutexLocker>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPainter>
#include <QPaintEvent>
#include <QPainterPath>
#include <QPointer>
#include <QPushButton>
#include <QResizeEvent>
#include <QRegion>
#include <QSaveFile>
#include <QScrollArea>
#include <QScrollBar>
#include <QScreen>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStringBuilder>
#include <QSvgRenderer>
#include <QTabWidget>
#include <QTimer>
#include <QElapsedTimer>
#include <QToolButton>
#include <QUrl>
#include <QUrlQuery>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QScopedValueRollback>
#include <QWidgetAction>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <utility>

namespace {

/// A click on a label with the "openUrl" property opens it in the browser
/// (the followage row when Twitch keeps the date hidden).
class OpenUrlOnClick : public QObject
{
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        // on the press: the card takes a left button's release (dragging)
        if (event->type() == QEvent::MouseButtonPress &&
            static_cast<QMouseEvent *>(event)->button() == Qt::LeftButton)
        {
            const auto url = watched->property("openUrl").toString();
            if (!url.isEmpty())
            {
                QDesktopServices::openUrl(QUrl(url));
                return true;
            }
        }
        return QObject::eventFilter(watched, event);
    }
};
constexpr QStringView TEXT_FOLLOWERS = u"Фолловеров %1";
constexpr QStringView TEXT_CREATED = u"Создан %1";
constexpr QStringView TEXT_TITLE = u"%1 — карточка в %2";
constexpr QStringView TEXT_USER_ID = u"ID: ";
constexpr QStringView TEXT_UNAVAILABLE = u"нет данных";
constexpr QStringView TEXT_PRONOUNS = u"Местоимения: %1";
constexpr QStringView TEXT_UNSPECIFIED = u"не указаны";
constexpr QStringView TEXT_LOADING = u"загрузка…";
constexpr QStringView TEXT_LAST_LIVE = u"Последний эфир: %1";
constexpr QStringView TEXT_COLOR = u"Цвет: %1";
constexpr QStringView TEXT_SEVENTV_PAINT = u"7TV Paint: ";
constexpr QStringView TEXT_CHATTERS = u"Зрителей в чате: %1";

constexpr QStringView SEVENTV_TWITCH_USER_API =
    u"https://7tv.io/v3/users/twitch/%1";
constexpr QStringView SEVENTV_KICK_USER_API =
    u"https://7tv.io/v3/users/kick/%1";
constexpr QStringView SEVENTV_USER_PAGE = u"https://7tv.app/users/";

using namespace chatterino;

class UsercardAvatarButton final : public PixmapButton
{
public:
    void setRingColor(QColor color)
    {
        this->ringColor_ = color;
        this->update();
    }

protected:
    void paintContent(QPainter &painter) override
    {
        const auto image = this->pixmap();
        if (image.isNull())
        {
            return;
        }
        painter.save();
        painter.setRenderHints(QPainter::Antialiasing |
                               QPainter::SmoothPixmapTransform);
        painter.setOpacity(this->currentContentOpacity());
        const auto bounds = QRectF(this->rect()).adjusted(2, 2, -2, -2);
        const qreal ring = this->ringColor_.isValid() ? std::max(2.0, this->width() / 29.0) : 0;
        const auto inner = bounds.adjusted(ring, ring, -ring, -ring);
        if (this->ringColor_.isValid())
        {
            painter.setPen(QPen(this->ringColor_.lighter(145), 0.8));
            painter.setBrush(this->ringColor_);
            painter.drawEllipse(bounds.adjusted(.4, .4, -.4, -.4));
        }
        const auto pixels = avatarPixelSize(inner.width(), this->devicePixelRatioF());
        if (this->roundCache_.isNull() || this->cacheKey_ != image.cacheKey() ||
            this->roundCache_.width() != pixels)
        {
            this->roundCache_ = roundAvatarPixmap(image, pixels);
            this->cacheKey_ = image.cacheKey();
        }
        painter.drawPixmap(inner, this->roundCache_, QRectF(this->roundCache_.rect()));
        painter.restore();
    }

private:
    QColor ringColor_;
    QPixmap roundCache_;
    qint64 cacheKey_ = 0;
};

// The profile cover is painted as part of the same palette, with an AA upper
// contour even when a real wide cover image is supplied by the platform.
class UsercardCoverLabel final : public QLabel
{
public:
    explicit UsercardCoverLabel(QWidget *parent) : QLabel(parent) {}

    void setCover(const QPixmap &source, float scale, const usercardChrome::Palette &colors)
    {
        const auto key = source.cacheKey();
        if (this->sourceKey_ != key || this->scale_ != scale || this->colors_.cover != colors.cover ||
            this->colors_.profile != colors.profile)
        {
            this->source_ = source;
            this->sourceKey_ = key;
            this->scale_ = scale;
            this->colors_ = colors;
            this->cache_ = {};
            this->update();
        }
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        const auto ratio = this->devicePixelRatioF();
        const QSize pixels(qRound(this->width() * ratio), qRound(this->height() * ratio));
        if (pixels.isEmpty())
            return;
        if (this->cache_.size() != pixels)
        {
            QImage result(pixels, QImage::Format_ARGB32_Premultiplied);
            result.fill(Qt::transparent);
            QPainter p(&result);
            p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
            const QRectF area(0, 0, pixels.width(), pixels.height());
            if (this->source_.isNull())
            {
                QLinearGradient gradient(area.topLeft(), area.bottomLeft());
                gradient.setColorAt(0, QColor(this->colors_.profile));
                gradient.setColorAt(.24, QColor(this->colors_.cover));
                gradient.setColorAt(1, QColor(this->colors_.profile));
                p.fillRect(area, gradient);
            }
            else
            {
                auto image = this->source_.toImage();
                image.setDevicePixelRatio(1.0);
                image = image.scaled(pixels, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
                p.drawImage(QPointF((pixels.width() - image.width()) / 2., (pixels.height() - image.height()) / 2.), image);
            }
            // Feather the inset cover into the actual profile surface. Both
            // dimensions fade to zero alpha at the outside edge, rather than
            // revealing a second, separately rounded rectangular panel.
            p.setCompositionMode(QPainter::CompositionMode_DestinationIn);
            const auto feather = usercardChrome::coverFeather(this->scale_) * ratio;
            auto fadeEdges = [&](QPointF end, qreal fraction) {
                QLinearGradient alpha(area.topLeft(), end);
                const auto edge = std::min(.33, fraction);
                alpha.setColorAt(0, QColor(0,0,0,0));
                alpha.setColorAt(edge * .35, QColor(0,0,0,72));
                alpha.setColorAt(edge, Qt::black);
                alpha.setColorAt(1 - edge, Qt::black);
                alpha.setColorAt(1 - edge * .35, QColor(0,0,0,72));
                alpha.setColorAt(1, QColor(0,0,0,0));
                p.fillRect(area, alpha);
            };
            fadeEdges(area.topRight(), feather / area.width());
            fadeEdges(area.bottomLeft(), feather / area.height());
            p.end();
            this->cache_ = QPixmap::fromImage(result);
        }
        QPainter p(this);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawPixmap(QRectF(this->rect()), this->cache_, QRectF(this->cache_.rect()));
    }

private:
    QPixmap source_, cache_;
    qint64 sourceKey_ = 0;
    float scale_ = 1.F;
    usercardChrome::Palette colors_ = usercardChrome::palette(false);
};

/// Retains Label's copy text, elision and sizing. Only the existing 7TV paint
/// renders differently; an absent paint uses the ordinary label renderer.
class UsercardNameLabel final : public Label
{
public:
    UsercardNameLabel()
    {
        this->connections_.managedConnect(
            getApp()->getWindows()->layoutRequested, [this](Channel *) {
                if (this->paint_ && this->paint_->animated())
                {
                    this->update();
                }
            });
    }

    void setPaint(std::shared_ptr<Paint> paint, QColor color)
    {
        if (this->paint_ == paint && this->color_ == color &&
            this->palette().color(QPalette::WindowText) == color)
        {
            this->update();
            return;
        }
        this->paint_ = std::move(paint);
        this->color_ = color;
        auto palette = this->palette();
        palette.setColor(QPalette::WindowText, color);
        this->setPalette(palette);
        this->update();
    }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        if (!this->paint_)
        {
            Label::paintEvent(event);
            return;
        }
        const auto bounds = this->textRect();
        const auto metrics = this->getFontMetrics();
        const auto text =
            metrics.elidedText(this->getText(), Qt::ElideRight, bounds.width());
        if (text.isEmpty())
        {
            return;
        }
        const auto font =
            getApp()->getFonts()->getFont(this->getFontStyle(), this->scale());
        const auto size =
            QSizeF(std::min(bounds.width(), metrics.horizontalAdvance(text)),
                   bounds.height());
        qreal margin = 0;
        // Name labels are deliberately compact. Keep room for the paint's
        // shadow in its own bitmap and feather any part that would otherwise
        // be cut by the widget edge, leaving the painted glyphs intact.
        const auto shadowClip = QRectF(this->rect()).translated(-bounds.topLeft());
        const auto pixmap = this->paint_->getPixmap(
            text, font, this->color_, size, this->scale(),
            this->devicePixelRatioF(), true, &margin, &shadowClip);
        QPainter painter(this);
        painter.drawPixmap(bounds.topLeft() - QPointF(margin, margin), pixmap);
    }

private:
    std::shared_ptr<Paint> paint_;
    QColor color_;
};

// Allow the card to measure a complete line without enforcing that width as
// a hard minimum. When the screen or a manual resize leaves less room, keep
// the same text and give it the height it needs to wrap.
class UsercardFactLabel final : public Label
{
public:
    explicit UsercardFactLabel(const QString &text)
        : Label(text)
    {
        this->setWordWrap(true);
        auto policy = this->sizePolicy();
        policy.setHeightForWidth(true);
        this->setSizePolicy(policy);
    }

    std::function<void()> changed;

    int heightForWidth(int width) const override
    {
        const auto natural = this->sizeHint();
        if (width >= natural.width() || this->getText().isEmpty())
        {
            return natural.height();
        }
        const auto font = getApp()->getFonts()->getFont(
            this->getFontStyle(), this->scale());
        QTextLayout text(this->getText(), font);
        QTextOption options;
        options.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        text.setTextOption(options);
        text.beginLayout();
        qreal height = 0;
        const auto contentWidth = std::max<qreal>(
            1, width - this->currentPadding_.left() -
                   this->currentPadding_.right());
        for (auto line = text.createLine(); line.isValid();
             line = text.createLine())
        {
            line.setLineWidth(contentWidth);
            height += line.height();
        }
        text.endLayout();
        return std::max(natural.height(),
                        int(std::ceil(height + this->currentPadding_.top() +
                                      this->currentPadding_.bottom())));
    }

protected:
    QSize sizeHint() const override
    {
        return Label::sizeHint() + QSize(1, 1);
    }

    QSize minimumSizeHint() const override
    {
        return {0, this->sizeHint().height()};
    }

    void updateSize() override
    {
        Label::updateSize();
        if (this->changed)
        {
            this->changed();
        }
    }
};

#ifdef NOCTIS_PUBLIC_RELAY
// One subscription per open room, scoped to the visible card. Keep weak
// references so an open card cannot hold a closed channel or its log alive.
class PublicLastMessageFeed final : public QObject
{
    struct Room {
        std::weak_ptr<Channel> channel;
        std::weak_ptr<const Message> latest;
        publiclast::Stamp stamp;
        pajlada::Signals::SignalHolder connections;
    };

public:
    using Target = std::pair<QString, ChannelPtr>;
    PublicLastMessageFeed(QWidget *card, UsercardFactLabel *label,
                          bool preview, std::function<Target()> resolve)
        : QObject(label)
        , label_(label)
        , preview_(preview)
        , resolve_(std::move(resolve))
    {
        setObjectName("UsercardLastMessageFeed");
        card->installEventFilter(this);
        timer_.setInterval(2000);
        connect(&timer_, &QTimer::timeout, this, [this] { sync(true); });
    }

    void sync(bool tick = false)
    {
        if (!open_ || isAppAboutToQuit())
            return;
        const auto [uid, current] = resolve_();
        const auto account = preview_ ? QString{}
            : getApp()->getAccounts()->twitch.getCurrent()->getUserId();
        if (!noctis::validLastMessageUser(uid))
        {
            clear();
            return;
        }
        if (uid != uid_ || account != account_ || current_.lock() != current)
        {
            clear();
            uid_ = uid;
            account_ = account;
            current_ = current;
            timer_.start();
        }
        else if (!tick)
            return;

        // forEachChannel holds a registry lock. Read the history only after
        // releasing it, and only on first attach or deletion of the winner.
        std::vector<ChannelPtr> channels;
        if (!preview_)
            if (auto *twitch = getApp()->getTwitch())
                twitch->forEachChannel([&channels](const ChannelPtr &channel) {
                    if (channel && channel->getType() == Channel::Type::Twitch)
                        channels.push_back(channel);
                });
        if (current && (preview_ || current->getType() == Channel::Type::Twitch) &&
            std::find(channels.begin(), channels.end(), current) == channels.end())
            channels.push_back(current);
        std::erase_if(rooms_, [](const auto &item) { return item.second.channel.expired(); });
        for (const auto &channel : channels)
        {
            auto [it, inserted] = rooms_.try_emplace(channel.get());
            auto &room = it->second;
            if (inserted)
                attach(room, channel);
            // Some IRC removals only set a flag, without a replacement signal.
            if (inserted || invalidated(room))
                rescan(room);
        }
        if (!preview_ && !getApp()->isTest())
            checkServer();
        render();
    }

protected:
    bool eventFilter(QObject *, QEvent *event) override
    {
        if (event->type() == QEvent::Show)
        {
            open_ = true;
            sync();
        }
        else if (event->type() == QEvent::Hide)
        {
            open_ = false;
            clear();
        }
        return false;
    }

private:
    void clear()
    {
        ++generation_;
        timer_.stop();
        requested_.invalidate();
        lease_.reset();
        rooms_.clear();
        removed_.clear();
        uid_.clear();
        account_.clear();
        current_.reset();
        server_ = {};
        render();
    }

    void checkServer()
    {
        const auto credential = noctis::publicServerCredential();
        if (!credential || credential->twitchId != account_.toLatin1() ||
            !getSettings()->mist1xShareId)
        {
            if (lease_)
            {
                ++generation_;
                lease_.reset();
                server_ = {};
            }
            return;
        }
        if (lease_ != credential->generation)
        {
            ++generation_;
            lease_ = credential->generation;
            // A reconnected card should not inherit the previous lease's wait.
            requested_.invalidate();
            server_ = {};
        }
        if (requested_.isValid() && requested_.elapsed() < 60000)
            return;
        requested_.start();
        noctis::requestPublicLastMessage(uid_, this,
            [self = QPointer<PublicLastMessageFeed>(this), generation = ++generation_](
                std::optional<noctis::PublicLastMessageResult> result) {
                if (!self || generation != self->generation_ || isAppAboutToQuit())
                    return;
                const auto credential = noctis::publicServerCredential();
                if (!credential || credential->generation != self->lease_ ||
                    credential->twitchId != self->account_.toLatin1() ||
                    !getSettings()->mist1xShareId ||
                    self->resolve_().first != self->uid_ ||
                    getApp()->getAccounts()->twitch.getCurrent()->getUserId() != self->account_)
                    return;
                self->server_ = result ? publiclast::remote(result->channel, result->atMs,
                                                           QDateTime::currentMSecsSinceEpoch())
                                       : publiclast::Stamp{};
                self->render();
            });
    }

    void attach(Room &room, const ChannelPtr &channel)
    {
        room.channel = channel;
        room.connections.managedConnect(channel->messageAppended,
            [this, &room](const MessagePtr &msg, auto) {
                if (!msg || msg->userID != uid_)
                    return;
                if (observe(room, msg))
                    render();
            });
        auto added = [this, &room](const auto &messages) {
            bool changed = false;
            for (const auto &msg : messages)
                changed |= observe(room, msg);
            if (changed)
                render();
        };
        room.connections.managedConnect(channel->messagesAddedAtStart, added);
        room.connections.managedConnect(channel->filledInMessages, added);
        room.connections.managedConnect(channel->messageReplaced,
            [this, &room](size_t, const MessagePtr &old, const MessagePtr &next) {
                if (room.latest.lock() == old)
                {
                    rescan(room);
                    render();
                }
                else if (observe(room, next))
                    render();
            });
        room.connections.managedConnect(channel->messagesCleared, [this, &room] {
            room.latest.reset();
            room.stamp = {};
            render();
        });
    }

    bool observe(Room &room, const MessagePtr &msg)
    {
        if (!msg || msg->userID != uid_)
            return false;
        const auto channel = room.channel.lock();
        if (!channel)
            return false;
        const auto &name = channel->getName();
        if (publiclast::deleted(*msg))
        {
            // A delayed server result must not bring a local deletion back.
            const auto time = msg->serverReceivedTime.toMSecsSinceEpoch();
            if (time > removed_.value(name))
                removed_.insert(name, time);
            return true;
        }
        const auto next = publiclast::local(uid_, name, msg);
        if (next.atMs <= room.stamp.atMs)
            return false;
        room.stamp = next;
        room.latest = msg;
        return true;
    }

    bool invalidated(Room &room)
    {
        if (!room.stamp.atMs)
            return false;
        const auto msg = room.latest.lock();
        if (!msg)
            return true;
        if (!publiclast::deleted(*msg))
            return false;
        observe(room, msg);
        return true;
    }

    void rescan(Room &room)
    {
        room.latest.reset();
        room.stamp = {};
        if (const auto channel = room.channel.lock())
            for (const auto &msg : channel->getUserHistory(uid_, Channel::HistorySelection::Author))
                observe(room, msg);
    }

    void render()
    {
        publiclast::Stamp newest;
        for (const auto &entry : rooms_)
            newest.merge(entry.second.stamp);
        if (server_.atMs > removed_.value(server_.channel) &&
            server_.atMs > QDateTime::currentMSecsSinceEpoch() - 86400000)
            newest.merge(server_);
        if (newest == displayed_)
            return;
        displayed_ = newest;
        label_->setText(newest.text());
        label_->setVisible(newest.atMs != 0);
    }

    UsercardFactLabel *label_;
    bool preview_;
    std::function<Target()> resolve_;
    bool open_ = false;
    QString uid_, account_;
    std::weak_ptr<Channel> current_;
    std::map<Channel *, Room> rooms_;
    QHash<QString, qint64> removed_;
    publiclast::Stamp displayed_, server_;
    QTimer timer_;
    QElapsedTimer requested_;
    quint64 generation_ = 0;
    std::optional<quint64> lease_;
};
#endif

class UsercardFactRow final : public QWidget
{
public:
    enum class Icon { Created, Followers, Messages, Clock };

    UsercardFactRow(Label *label, Icon icon, QWidget *parent)
        : QWidget(parent)
        , label_(label)
        , icon_(icon)
    {
        auto *layout = new QHBoxLayout(this);
        layout->setContentsMargins(22, 0, 0, 0);
        layout->setSpacing(0);
        label->setPadding({});
        label->setParent(this);
        this->setObjectName("UsercardFactRow");
        layout->addWidget(label, 1);
        label->installEventFilter(this);
        this->setVisible(!label->isHidden());
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched == this->label_ && (event->type() == QEvent::ShowToParent ||
                                        event->type() == QEvent::HideToParent))
        {
            this->setVisible(!this->label_->isHidden());
        }
        return QWidget::eventFilter(watched, event);
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(QColor(142, 145, 157), 1.4));
        painter.translate(0, (this->height() - 14 * this->scale_) / 2.);
        painter.scale(this->scale_, this->scale_);
        if (this->icon_ == Icon::Created)
        {
            painter.drawRoundedRect(QRectF(1.5, 3, 12, 10), 1.5, 1.5);
            painter.drawLine(QPointF(1.5, 6), QPointF(13.5, 6));
            painter.drawLine(QPointF(4.5, 1), QPointF(4.5, 4.5));
            painter.drawLine(QPointF(10.5, 1), QPointF(10.5, 4.5));
        }
        else if (this->icon_ == Icon::Clock)
        {
            painter.drawEllipse(QRectF(1, 1, 12, 12));
            painter.drawLine(QPointF(7, 3.5), QPointF(7, 7));
            painter.drawLine(QPointF(7, 7), QPointF(10, 8.5));
        }
        else if (this->icon_ == Icon::Followers)
        {
            painter.drawEllipse(QRectF(5, 1, 5, 5));
            painter.drawArc(QRectF(2, 6, 11, 13), 0, 180 * 16);
        }
        else
        {
            painter.drawRoundedRect(QRectF(1.5, 2, 12, 9), 2, 2);
            painter.drawLine(QPointF(4, 11), QPointF(4, 14));
            painter.drawLine(QPointF(4, 14), QPointF(7, 11));
            painter.drawLine(QPointF(4, 5), QPointF(11, 5));
            painter.drawLine(QPointF(4, 8), QPointF(9, 8));
        }
    }

public:
    void setScale(qreal scale)
    {
        this->scale_ = scale;
        this->layout()->setContentsMargins(int(22 * scale), 0, 0, 0);
        this->update();
    }

private:
    Label *label_;
    Icon icon_;
    qreal scale_ = 1;
};

/// Uses the normal cached badge images from messages already in this channel.
/// This is deliberately not presented as a complete earned-badge collection.
class UsercardBadgeStrip final : public QWidget
{
public:
    explicit UsercardBadgeStrip(QWidget *parent)
        : QWidget(parent)
        , motionTimer_(this)
    {
        this->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        this->setMouseTracking(true);
        // Use a precise local frame clock: the shared Qt animation timer may
        // produce ~33 ms gaps on Windows. Derive progress from elapsed time
        // so a delayed event cannot prolong the animation or jump endpoints.
        this->motionTimer_.setTimerType(Qt::PreciseTimer);
        // A 16 ms request can miss the 15.625 ms Windows timer tick and
        // regularly land on the next one. Wake slightly earlier, but only
        // produce a frame when enough monotonic time has passed.
        this->motionTimer_.setInterval(8);
        QObject::connect(&this->motionTimer_, &QTimer::timeout, this,
                         [this] { this->motionTick(); });
        this->connections_.managedConnect(
            getApp()->getWindows()->layoutRequested, [this](Channel *) {
                if (!this->motionTimer_.isActive() && this->isVisible())
                    this->update();
            });
    }

    ~UsercardBadgeStrip() override
    {
        // On Windows TooltipWidget deliberately has no QWidget parent.
        // Delete it with the strip, not only when the whole card closes.
        if (this->badgePreview_)
            delete this->badgePreview_.data();
    }

    int collectionGap() const
    {
        // Keep the content and scrollbar range stationary as the viewport
        // closes. Only the viewport clips the header and the grid.
        return this->collectionAvailable_ && this->progress_ > 0
                   ? UsercardInventory::headerHeightFor(this->scale_) : 0;
    }

    QString countText() const
    {
        if (this->collectionCount_ < 0)
            return usercardbadges::countText(this->collectionCount_);
        return this->badges_.empty() ? QStringLiteral("7TV") : QString::number(this->badges_.size());
    }

    void setCollectionAvailable(bool available, int count)
    {
        if (this->collectionAvailable_ != available || this->collectionCount_ != count)
        {
            this->collectionCount_ = count;
            this->collectionAvailable_ = available;
            this->layoutCache_.reset();
            this->updateHeight();
            this->update();
        }
    }

    void setBadges(std::vector<EmotePtr> badges, float scale)
    {
        if (this->frozenLayout_ && this->motionTimer_.isActive())
        {
            // Earned badges may arrive while the user is closing the list.
            // Keep the current layout until the transition has ended.
            this->pendingBadges_ = std::make_pair(std::move(badges), scale);
            return;
        }
        if (this->preserveOrder_ && this->badges_ != badges)
        {
            // A later fetch must not reshuffle the already visible prefix.
            // Match by the same stable identity used to deduplicate the list.
            auto key = [](const EmotePtr &badge) {
                const auto url = badge->images.getImage1()->url().string;
                return url.isEmpty() ? badge->id.string : url;
            };
            QHash<QString, qsizetype> byKey;
            for (qsizetype i = 0; i < qsizetype(badges.size()); ++i)
            {
                const auto id = key(badges[size_t(i)]);
                if (!id.isEmpty())
                    byKey.insert(id, i);
            }
            std::vector<bool> used(badges.size());
            std::vector<EmotePtr> ordered;
            ordered.reserve(badges.size());
            for (const auto &old : this->badges_)
            {
                const auto id = key(old);
                const auto it = byKey.constFind(id);
                if (it != byKey.constEnd() && !used[size_t(*it)])
                {
                    used[size_t(*it)] = true;
                    ordered.push_back(badges[size_t(*it)]);
                }
            }
            for (size_t i = 0; i < badges.size(); ++i)
                if (!used[i]) ordered.push_back(std::move(badges[i]));
            badges = std::move(ordered);
        }
        this->preserveOrder_ = true;
        this->setVisible(!badges.empty() || this->collectionAvailable_);
        if (this->badges_ == badges && this->scale_ == scale)
            return;
        this->hideBadgePreview();
        this->badges_ = std::move(badges);
        this->scale_ = scale;
        this->layoutCache_.reset();
        this->frameCache_.clear();
        this->frameCache_.resize(this->badges_.size());
        this->setProperty("badgeCount", int(this->badges_.size()));
        this->updateHeight();
        this->update();
    }

    QSize sizeHint() const override
    {
        return {int(200 * this->scale_), this->currentHeight()};
    }

    QSize minimumSizeHint() const override
    {
        return {0, this->currentHeight()};
    }

    int collapsedHeight() const
    {
        return this->badges_.empty() && !this->collectionAvailable_ ? 0 : this->stride();
    }

    void setBadgeScale(float scale)
    {
        if (this->scale_ == scale)
            return;
        this->hideBadgePreview();
        this->scale_ = scale;
        this->layoutCache_.reset();
        this->frozenLayout_.reset();
        this->frameCache_.clear();
        this->frameCache_.resize(this->badges_.size());
        this->updateHeight();
        this->update();
    }

    void resetExpansion()
    {
        this->hideBadgePreview();
        this->motionTimer_.stop();
        this->frozenLayout_.reset();
        this->layoutCache_.reset();
        this->pendingBadges_.reset();
        this->preserveOrder_ = false;
        this->expanded_ = false;
        this->progress_ = 0;
        this->chipPressed_ = false;
        this->setProperty("expanded", false);
        this->updateHeight();
        this->update();
        if (this->onFinished)
            this->onFinished(false);
    }

    std::function<void(bool)> onStarted;
    std::function<void(qreal)> onHeightChanged;
    std::function<void(bool)> onFinished;

    bool hasOverflow() const
    {
        return this->collectionAvailable_ || this->firstRowCount() < this->badges_.size();
    }

    void toggleExpansion()
    {
        if (!this->hasOverflow())
            return;
        this->hideBadgePreview();
        this->expanded_ = !this->expanded_;
        this->setProperty("expanded", this->expanded_);
        this->updateAccessibility();
        const auto destination = this->expanded_ ? 1.0 : 0.0;
        const auto from = this->progress_;
        // Reverse from the visible progress, retaining the same layout.
        this->motionTimer_.stop();
        if (!this->frozenLayout_)
            this->frozenLayout_ = this->layoutPlan();
        const int duration = this->expanded_ ? this->timelineMs() : std::max(1300, this->timelineMs());
        this->motionDuration_ = std::max(60, int(duration * std::abs(destination - from)));
        this->heightStart_ = this->heightFraction();
        this->motionStart_ = from;
        this->motionEnd_ = destination;
        if (this->onStarted)
            this->onStarted(this->expanded_);
        this->progress_ = from;
        this->lastMotionFrame_ = 0;
        this->motionPosition_ = 0;
        this->motionElapsed_.start();
        this->motionTimer_.start();
    }

    int fullGridHeight() const
    {
        return this->stride() * this->extraRows();
    }

    // The strip is the real scroll content. Paint and hit-test the first
    // row at the top of the viewport, regardless of the grid offset.
    int summaryTop() const
    {
        return std::max(0, -this->y());
    }

    QRectF chipRect() const
    {
        if (!this->hasOverflow())
            return {};
        return QRectF(int(this->firstRowCount()) * this->stride() + 0.5,
                      this->summaryTop() + (this->stride() - this->iconSize()) / 2.0 + 0.5,
                      this->chipWidth() - 1, this->iconSize() - 1);
    }

protected:
    void mousePressEvent(QMouseEvent *event) override
    {
        this->hideBadgePreview();
        this->chipPressed_ = event->button() == Qt::LeftButton &&
                             this->chipRect().contains(event->position());
        event->setAccepted(this->chipPressed_);
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton && this->chipPressed_ &&
            this->chipRect().contains(event->position()))
        {
            this->toggleExpansion();
            event->accept();
        }
        this->chipPressed_ = false;
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        this->setCursor(this->chipRect().contains(event->position())
                            ? Qt::PointingHandCursor : Qt::ArrowCursor);
        this->updateBadgePreview(event->position(), event->globalPosition().toPoint());
    }

    void leaveEvent(QEvent *event) override
    {
        this->hideBadgePreview();
        QWidget::leaveEvent(event);
    }

    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched == this->badgePreviewOwner_.data() &&
            (event->type() == QEvent::Move || event->type() == QEvent::Resize ||
             event->type() == QEvent::Hide || event->type() == QEvent::Close ||
             event->type() == QEvent::WindowDeactivate))
            this->hideBadgePreview();
        return QWidget::eventFilter(watched, event);
    }

    void keyPressEvent(QKeyEvent *event) override
    {
        if (event->key() == Qt::Key_Space || event->key() == Qt::Key_Return)
        {
            this->toggleExpansion();
            event->accept();
            return;
        }
        QWidget::keyPressEvent(event);
    }

    void resizeEvent(QResizeEvent *event) override
    {
        QWidget::resizeEvent(event);
        if (event->size() != event->oldSize())
            this->hideBadgePreview();
        if (event->size().width() != event->oldSize().width() && !this->frozenLayout_)
        {
            this->layoutCache_.reset();
            this->updateHeight();
        }
    }

    bool event(QEvent *event) override
    {
        if (event->type() == QEvent::ToolTip)
        {
            auto *help = static_cast<QHelpEvent *>(event);
            // Handle Qt's delayed tooltip event as well as ordinary mouse
            // movement. Never allow the native text-only tooltip to appear.
            this->updateBadgePreview(help->pos(), help->globalPos());
            return true;
        }
        if (event->type() == QEvent::Hide || event->type() == QEvent::Move)
            this->hideBadgePreview();
        if (event->type() == QEvent::Move)
            this->update();
        return QWidget::event(event);
    }

    void paintEvent(QPaintEvent *event) override
    {
        QPainter painter(this);
        painter.setRenderHints(QPainter::SmoothPixmapTransform |
                               QPainter::Antialiasing);
        const int size = this->iconSize();
        const int stride = this->stride();
        const auto total = this->badges_.size();
        const auto shown = this->firstRowCount();
        const auto columns = this->columns();
        auto font = this->chipFont();
        const auto countText = this->countText();
        auto drawBadge = [&](size_t i, int row, int col, qreal reveal = 1.0)
        {
            const auto &pixmap = this->badgePixmap(i);
            if (!pixmap.isNull())
            {
                const qreal eased = smoothStep(reveal);
                const qreal actualSize = size * (0.78 + 0.22 * eased);
                const qreal inset = (size - actualSize) / 2;
                painter.setOpacity(eased);
                painter.drawPixmap(QRectF(col * stride + inset,
                    row * stride + (stride - size) / 2.0 + inset +
                        (1 - eased) * 4 * this->scale_, actualSize, actualSize),
                    pixmap, QRectF(pixmap.rect()));
            }
        };
        const int pinned = this->summaryTop();
        if (this->progress_ == 1 && !this->motionTimer_.isActive())
        {
            const int rows = std::max(0, this->parentWidget()->height() -
                                             this->collectionGap() - stride);
            const int first = int(shown) + (pinned / stride) * int(columns);
            const int end = int(shown) + ((pinned + rows) / stride) * int(columns);
            this->columnsFade_.observe(int(columns), first, std::min(end, int(total)));
        }
        else
            this->columnsFade_.observe(0, 0, 0);
        painter.save();
        painter.translate(0, pinned);
        for (size_t i = 0; i < shown; ++i)
        {
            if (event->region().intersects(QRect(int(i) * stride, pinned, stride, stride)))
                drawBadge(i, 0, int(i));
        }
        painter.restore();
        // The first row never changes during the animation. The remaining
        // distinct badges reveal and fade into rows immediately below it.
        if (this->hasOverflow())
        {
            const auto chip = this->chipRect();
            const bool light = getTheme()->isLightTheme();
            painter.setPen(QColor(light ? "#bcb1ce" : "#5b516e"));
            painter.setBrush(QColor(light ? "#ece6f4" : "#2a2635"));
            painter.drawRoundedRect(chip, 5 * this->scale_, 5 * this->scale_);
            painter.setPen(QColor(light ? "#634c84" : "#c8b7eb"));
            painter.setFont(font);
            auto numberRect = chip.adjusted(4 * this->scale_, 0, -10 * this->scale_, 0);
            painter.drawText(numberRect, Qt::AlignCenter, countText);
            const auto center = QPointF(chip.right() - 6 * this->scale_, chip.center().y());
            const qreal h = (1 - 2 * smoothStep(this->progress_)) * 2 * this->scale_;
            painter.setPen(QPen(QColor(light ? "#634c84" : "#c8b7eb"), 1.25));
            painter.drawPolyline(QPolygonF{center + QPointF(-2.5 * this->scale_, -h / 2),
                                            center + QPointF(0, h / 2),
                                            center + QPointF(2.5 * this->scale_, -h / 2)});
            // Traverse only rows intersecting the repaint, even when the
            // scroll area contains several hundred badges.
            const int gap = this->collectionGap();
            const int gridTop = pinned + stride + gap;
            if (event->rect().bottom() < gridTop)
                return;
            painter.setClipRect(0, gridTop, this->width(), this->height() - gridTop);
            painter.translate(0, gap);
            const auto firstRow = (std::max(gridTop, event->rect().top()) - gap) / stride;
            const auto lastRow = std::max(0, (event->rect().bottom() - gap) / stride);
            const auto firstBadge = shown + size_t(firstRow - 1) * columns;
            const auto endBadge = std::min(total, shown + size_t(lastRow) * columns);
            for (size_t i = firstBadge; i < endBadge && this->progress_ > 0; ++i)
            {
                const auto offset = i - shown;
                const auto row = int(offset / columns);
                const auto reveal = this->badgeProgress(offset, total - shown);
                if (reveal <= 0)
                    break;
                const auto col = int(offset % columns);
                if (event->region().intersects(QRect(col * stride, (row+1) * stride + gap, stride, stride)))
                {
                    const auto exposure = InventoryScroll::rowExposure(
                        this, (row + 1) * stride + gap, stride, stride + gap);
                    drawBadge(i, row + 1, col,
                              reveal * exposure * this->columnsFade_.opacity(int(i)));
                }
            }
        }
    }

private:
    struct BadgeLayout {
        int width = 0;
        int chipWidth = 0;
        size_t columns = 1;
        size_t firstRow = 0;
        int extraRows = 0;
    };
    struct BadgeFrame {
        ImagePtr image;
        QPixmap pixmap;
        qint64 cacheKey = 0;
        int physicalSize = 0;
    };

    const QPixmap &badgePixmap(size_t index)
    {
        auto &frame = this->frameCache_[index];
        // Keep the selected source and scaled static raster throughout a
        // transition. Animated badges still receive their current frame.
        if (!frame.image || !this->frozenLayout_ || frame.pixmap.isNull())
        {
            const auto selected = this->badges_[index]->images.getImageOrLoaded(this->scale_);
            if (selected != frame.image)
            {
                frame = {};
                frame.image = selected;
            }
        }
        const auto pixels = avatarPixelSize(this->iconSize(), this->devicePixelRatioF());
        if (frame.image && (frame.pixmap.isNull() || frame.physicalSize != pixels || frame.image->animated()))
        {
            if (auto source = frame.image->pixmapOrLoad())
            {
                if (frame.cacheKey != source->cacheKey() || frame.physicalSize != pixels || frame.pixmap.isNull())
                {
                    frame.cacheKey = source->cacheKey();
                    frame.physicalSize = pixels;
                    frame.pixmap = source->scaled(pixels, pixels, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
                    frame.pixmap.setDevicePixelRatio(1.0);
                }
            }
        }
        return frame.pixmap;
    }

    void hideBadgePreview()
    {
        this->hoveredBadge_.reset();
        if (this->badgePreview_ && this->badgePreview_->isVisible())
            this->badgePreview_->hide();
    }

    void updateBadgePreview(const QPointF &position, const QPoint &globalPosition)
    {
        if (this->motionTimer_.isActive() ||
            (this->progress_ > 0 && this->progress_ < 1) ||
            !QRectF(this->rect()).contains(position) ||
            this->chipRect().contains(position))
        {
            this->hideBadgePreview();
            return;
        }

        const auto stride = this->stride();
        const auto size = this->iconSize();
        const int top = this->summaryTop();
        const bool summary = position.y() < top + stride;
        const int gap = summary ? top : this->collectionGap();
        if (!summary && position.y() < top + stride + gap)
        {
            this->hideBadgePreview();
            return;
        }
        const int row = int((position.y() - gap) / stride);
        const int col = int(position.x() / stride);
        const auto prefix = this->firstRowCount();
        if ((row == 0 && size_t(col) >= prefix) ||
            (row > 0 && (this->progress_ < 1 || size_t(col) >= this->columns())))
        {
            this->hideBadgePreview();
            return;
        }
        const auto index = row == 0 ? size_t(col) :
            prefix + size_t(row - 1) * this->columns() + size_t(col);
        const QRectF iconRect(col * stride, gap + row * stride + (stride - size) / 2., size, size);
        if (index >= this->badges_.size() || !iconRect.contains(position))
        {
            this->hideBadgePreview();
            return;
        }
        // The chat's preview explicitly selects the high-resolution source,
        // letting TooltipEntryWidget request it on demand. Do not magnify
        // the cached 1x badge that is used for painting the row.
        const auto &badge = this->badges_[index];
        const auto &image = badge->images.getImage(3.F);
        if (!image || image->isEmpty() || image->scale() <= 0)
        {
            this->hideBadgePreview();
            return;
        }
        if (!this->badgePreview_)
        {
            auto *owner = dynamic_cast<BaseWidget *>(this->window());
            if (!owner)
                return;
            this->badgePreviewOwner_ = owner;
            this->badgePreview_ = new TooltipWidget(owner);
            this->badgePreview_->setObjectName(QStringLiteral("UsercardBadgeHoverPreview"));
            // Preserve the isolated preview's invisible native-window mode.
            if (owner->testAttribute(Qt::WA_DontShowOnScreen))
                this->badgePreview_->setAttribute(Qt::WA_DontShowOnScreen);
            owner->installEventFilter(this);
        }

        if (this->hoveredBadge_ != index || !this->badgePreview_->isVisible())
        {
            float zoom = 1.F;
            switch (getSettings()->emoteTooltipScale.getEnum())
            {
                case EmoteTooltipScale::Small: zoom = .5F; break;
                case EmoteTooltipScale::Large: zoom = 1.5F; break;
                case EmoteTooltipScale::Huge: zoom = 2.F; break;
                default: break;
            }

            // Earned badges already provide a separate, concise title in
            // name; their tooltip adds the acquisition instructions after
            // <br>. Observed chat badges may have no name, so use only the
            // first line of their existing tooltip.
            auto caption = badge->name.string.trimmed();
            if (!caption.isEmpty())
            {
                const auto escaped = caption.toHtmlEscaped();
                if (escaped != caption)
                    caption = QStringLiteral("<span>") + escaped + QStringLiteral("</span>");
            }
            else
            {
                caption = badge->tooltip.string;
                const auto br = caption.indexOf(QStringLiteral("<br"), 0, Qt::CaseInsensitive);
                const auto nl = caption.indexOf(u'\n');
                const auto end = br < 0 ? nl : nl < 0 ? br : std::min(br, nl);
                if (end >= 0)
                    caption.truncate(end);
                caption = caption.trimmed();
            }
            this->badgePreview_->setOne(TooltipEntry::scaled(image, caption, zoom));
            this->badgePreview_->setWordWrap(false);
        }
        // Match ChannelView's placement. Movement within the same icon only
        // moves the window: its image, caption and layout are unchanged.
        this->hoveredBadge_ = index;
        this->badgePreview_->showNearCursor(globalPosition);
    }

    int stride() const { return std::max(1, int(24 * this->scale_)); }
    int iconSize() const { return std::max(1, int(20 * this->scale_)); }
    // Reserve the scrollbar's layout width, even when it is hidden. Its
    // appearance during a resize must never move badges into a different row.
    int stableWidth() const
    {
        int margins = 0;
        for (auto *p = this->parentWidget(); p; p = p->parentWidget())
        {
            if (auto *area = qobject_cast<QScrollArea *>(p))
            {
                const int available = area->contentsRect().width() - margins -
                    area->verticalScrollBar()->sizeHint().width();
                return std::max(1, available);
            }
            if (p->layout())
            {
                const auto m = p->layout()->contentsMargins();
                margins += m.left() + m.right();
            }
        }
        return this->width();
    }
    const BadgeLayout &layoutPlan() const
    {
        if (this->frozenLayout_)
            return *this->frozenLayout_;
        const int width = this->stableWidth();
        if (!this->layoutCache_ || this->layoutCache_->width != width)
        {
            BadgeLayout layout;
            layout.width = width;
            layout.chipWidth = QFontMetrics(this->chipFont()).horizontalAdvance(this->countText()) + int(20 * this->scale_);
            layout.columns = size_t(std::max(1, width / this->stride()));
            layout.firstRow = !this->collectionAvailable_ && layout.columns >= this->badges_.size()
                                  ? this->badges_.size()
                                  : std::min(this->badges_.size(), size_t(std::max(0, (width - layout.chipWidth) / this->stride())));
            const auto extra = this->badges_.size() - layout.firstRow;
            layout.extraRows = int((extra + layout.columns - 1) / layout.columns);
            this->layoutCache_ = layout;
        }
        return *this->layoutCache_;
    }
    size_t columns() const { return this->layoutPlan().columns; }
    QFont chipFont() const
    {
        auto font = this->font();
        font.setPixelSize(std::max(1, int(11 * this->scale_)));
        return font;
    }
    int chipWidth() const
    {
        return this->layoutPlan().chipWidth;
    }
    size_t firstRowCount() const
    {
        return this->layoutPlan().firstRow;
    }
    int extraRows() const
    {
        return this->layoutPlan().extraRows;
    }
    int currentHeight() const
    {
        if (!this->collapsedHeight())
            return 0;
        // The viewport animates, not the scroll range. A moving end of
        // range would pull rows back through the header during collapse.
        return this->stride() + this->collectionGap() +
               (this->progress_ > 0 ? this->fullGridHeight() : 0);
    }
    static int revealDuration(size_t extra)
    {
        // A short set used to finish the entire layout change in 230 ms.
        // Leave enough frames for the tabs and even a single extra row.
        return std::clamp(290 + 38 * int(extra), 920, 1850);
    }
    int timelineMs() const
    {
        return revealDuration(this->badges_.size() - this->firstRowCount());
    }
    static qreal smoothStep(qreal value)
    {
        const auto t = std::clamp(value, 0.0, 1.0);
        return t * t * t * (t * (t * 6 - 15) + 10);
    }
    qreal badgeProgress(size_t offset) const
    {
        return this->badgeProgress(offset, this->badges_.size() - this->firstRowCount());
    }
    qreal badgeProgress(size_t offset, size_t extra) const
    {
        const auto duration = revealDuration(extra);
        // Make room for the rows before the first badge becomes visible;
        // when reversing the same timeline, fade badges before closing.
        const qreal lead = duration * 0.40;
        const qreal reveal = std::min(255.0, duration * 0.35);
        const qreal stagger = extra > 1 ? (duration - lead - reveal) / (extra - 1) : 0;
        return std::clamp((this->progress_ * duration - lead - stagger * offset) / reveal, 0.0, 1.0);
    }
    qreal heightFraction() const
    {
        if (this->progress_ <= 0 || this->progress_ >= 1)
            return this->progress_;
        // Use the entire closing timeline. Reversing the opening sequence
        // used to hold the full height for half the time, then rush the grid
        // and the profile through all remaining pixels.
        if (this->motionEnd_ == 0 && this->motionStart_ > 0)
        {
            const auto t = this->progress_ / this->motionStart_;
            return this->heightStart_ * t * t * (3 - 2 * t);
        }
        // Preserve the established timing on large collections. The minimum
        // applies to a full opening, so reversing mid-motion stays responsive.
        const auto openingShare = std::max(0.5, 650.0 / this->timelineMs());
        const auto t = std::clamp((this->progress_ - this->motionStart_) /
                                     ((1 - this->motionStart_) * openingShare), 0.0, 1.0);
        return this->heightStart_ + (1 - this->heightStart_) * t * t * (3 - 2 * t);
    }
    void updateAccessibility()
    {
        this->setAccessibleName(uiText(this->expanded_ ? "Collapse badges (%1)" :
                                                         "Show all badges (%1)")
                                    .arg(this->badges_.size()));
        this->setFocusPolicy(this->hasOverflow() ? Qt::StrongFocus : Qt::NoFocus);
    }
    void motionTick()
    {
        const auto elapsed = this->motionElapsed_.nsecsElapsed();
        // A busy event loop can miss several ticks. Continue from the
        // displayed frame instead of jumping through several rows at once.
        const auto step = std::min<qint64>(elapsed - this->lastMotionFrame_, 33'000'000);
        const auto duration = this->motionDuration_ * 1e6;
        if (step < 11'000'000 && this->motionPosition_ + step < duration)
            return;
        this->lastMotionFrame_ = elapsed;
        this->motionPosition_ += step;
        const auto fraction = std::min(1.0, this->motionPosition_ / duration);
        this->progress_ = fraction >= 1.0 ? this->motionEnd_
            : this->motionStart_ + (this->motionEnd_ - this->motionStart_) * fraction;
        this->updateHeight();
        // Only repaint the moving rows and chip, not the stable first row.
        this->update(this->chipRect().toAlignedRect());
        if (this->height() > this->stride())
            this->update(this->visibleRegion());
        if (fraction < 1.0 || !this->motionTimer_.isActive())
            return;
        this->motionTimer_.stop();
        if (this->onFinished)
            this->onFinished(this->expanded_);
        this->frozenLayout_.reset();
        this->updateHeight();
        if (auto pending = std::exchange(this->pendingBadges_, std::nullopt))
            this->setBadges(std::move(pending->first), pending->second);
        this->update();
    }

    void updateHeight()
    {
        const bool wasExpanded = this->expanded_ || this->progress_ > 0;
        if (!this->hasOverflow())
        {
            this->motionTimer_.stop();
            this->progress_ = 0;
            this->expanded_ = false;
            this->setProperty("expanded", false);
        }
        this->setProperty("firstRowBadgeCount", int(this->firstRowCount()));
        this->setProperty("badgeRevealProgress", this->progress_);
        const auto extra = this->badges_.size() - this->firstRowCount();
        this->setProperty("badgeFirstExtraProgress", extra ? this->badgeProgress(0) : 0.0);
        this->setProperty("badgeLastExtraProgress", extra ? this->badgeProgress(extra - 1) : 0.0);
        const auto height = this->currentHeight();
        if (this->minimumHeight() != height || this->maximumHeight() != height)
        {
            const bool shrinking = height < this->height();
            // During collapse release the inner height before the window
            // shrinks; during expansion do the opposite. Never require a
            // one-frame overflow just because the two layouts update apart.
            if (shrinking)
                this->setFixedHeight(height);
            if (this->onHeightChanged)
                this->onHeightChanged(this->heightFraction());
            if (!shrinking)
                this->setFixedHeight(height);
        }
        else if (this->motionTimer_.isActive() && this->onHeightChanged)
        {
            // The outer window may still have an integer-pixel step even
            // when the strip's rounded height hasn't changed. Complete it
            // now, not in a catch-up resize after the animation ends.
            this->onHeightChanged(this->heightFraction());
        }
        // Only the label/focus state changes when the badge count or toggle
        // changes; avoid generating accessibility events on animation frames.
        if (this->property("badgeRevealProgress").toDouble() == 0 ||
            this->progress_ >= 1)
            this->updateAccessibility();
        if (wasExpanded && !this->hasOverflow() && this->onFinished)
            this->onFinished(false);
    }

    bool collectionAvailable_ = false;
    int collectionCount_ = 0;
    std::vector<EmotePtr> badges_;
    std::vector<BadgeFrame> frameCache_;
    mutable std::optional<BadgeLayout> layoutCache_;
    std::optional<BadgeLayout> frozenLayout_;
    std::optional<std::pair<std::vector<EmotePtr>, float>> pendingBadges_;
    bool preserveOrder_ = false;
    float scale_ = 1.F;
    qreal progress_ = 0;
    bool expanded_ = false;
    bool chipPressed_ = false;
    std::optional<size_t> hoveredBadge_;
    QPointer<BaseWidget> badgePreviewOwner_;
    QPointer<TooltipWidget> badgePreview_;
    InventoryColumnFade columnsFade_{this};
    QTimer motionTimer_;
    QElapsedTimer motionElapsed_;
    qint64 lastMotionFrame_ = 0;
    qint64 motionPosition_ = 0;
    qreal heightStart_ = 0;
    qreal motionStart_ = 0;
    qreal motionEnd_ = 0;
    int motionDuration_ = 1;
    pajlada::Signals::SignalHolder connections_;
};

class UsercardBadgeScroll final : public InventoryScroll
{
public:
    explicit UsercardBadgeScroll(QWidget *parent) : InventoryScroll(parent)
    {
        // The global animation driver can skip ticks during native resizing.
        // Keep this clock local to an active resize, like the opening motion.
        // During a drag, let the pointer set the exact clip edge. Snap to
        // whole rows only once, after it stops, instead of racing it by
        // animating to the next row on every single-pixel resize.
        this->alignRows_.setSingleShot(true);
        this->alignRows_.setInterval(90);
        QObject::connect(&this->alignRows_, &QTimer::timeout, this, [this] {
            this->growthClock_.start();
            this->growth_.start();
        });
        this->growth_.setTimerType(Qt::PreciseTimer);
        this->growth_.setInterval(8);
        QObject::connect(&this->growth_, &QTimer::timeout, this, [this] {
            const auto dt = std::min<qint64>(20, this->growthClock_.restart());
            this->growthMs_ += int(dt);
            const bool shrinking = this->growthTo_ < this->growthFrom_;
            const qreal t = std::min(1.0, this->growthMs_ / (shrinking ? 170.0 : 210.0));
            const qreal eased = shrinking ? t * t * (3 - 2 * t) : t * (1 + t - t * t);
            const int h = this->growthFrom_ +
                qRound((this->growthTo_ - this->growthFrom_) * eased);
            this->applyHeight(h);
            if (t >= 1)
                this->growth_.stop();
        });
        this->inventory = new UsercardInventory(this);
        this->inventory->setCollapseButtonVisible(false);
        this->setObjectName("UsercardBadgeScroll");
        this->viewport()->setObjectName("UsercardBadgeViewport");
        this->viewport()->setAutoFillBackground(false);
        this->setFrameShape(QFrame::NoFrame);
        this->setWidgetResizable(true);
        this->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        this->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        this->setFixedHeight(0);
    }

    QSize sizeHint() const override
    {
        return {0, this->minimumHeight()};
    }

    UsercardInventory *inventory = nullptr;

    int expansionBudget() const
    {
        const auto *strip = static_cast<UsercardBadgeStrip *>(this->widget());
        const int row = strip->collapsedHeight();
        if (!this->inventory->enabledForUser())
            return row + strip->fullGridHeight();

        // Reserve only rows on the selected page. A pending Twitch lookup
        // and a collection that fits on the first line both need just tabs.
        const int limit = row * 6;
        const int grid = this->inventory->showsSevenTV()
                             ? this->inventory->pageHeight(limit, this->width())
                             : std::min(strip->fullGridHeight(), limit);
        return row + this->inventory->headerHeight() + grid;
    }

    void beginReveal(int available)
    {
        this->motionBudget_ = available;
    }

    void startMotion(bool expanding)
    {
        this->growth_.stop();
        this->alignRows_.stop();
        this->closingHeight_.reset();
        if (!expanding && this->fraction_ == 1)
        {
            // A manual resize or a 7TV page switch may have changed the
            // actual extent since the popup was opened. Close from it.
            this->closingHeight_ = this->height();
            this->motionBudget_ = this->heightBudget_;
        }
    }

    void endReveal(bool expanded)
    {
        if (this->motionBudget_)
            this->heightBudget_ = *this->motionBudget_;
        this->motionBudget_.reset();
        this->closingHeight_.reset();
        this->growth_.stop();
        this->alignRows_.stop();
        this->reveal(expanded ? 1 : 0);
    }

    void reveal(qreal fraction)
    {
        this->fraction_ = fraction;
        this->syncHeight();
    }

    void refreshPage()
    {
        this->syncHeight();
    }

    void setHeightBudget(int available)
    {
        if (!this->motionBudget_)
        {
            const bool resized = available != this->heightBudget_;
            this->heightBudget_ = available;
            this->syncHeight(resized);
        }
        else
        {
            // A manual drag can interrupt automatic fitting before the
            // opening animation ends. Do not retain its old constraint.
            if (!this->closingHeight_)
                this->motionBudget_ = available;
            this->syncHeight();
        }
    }

    QSize minimumSizeHint() const override
    {
        auto *strip = static_cast<UsercardBadgeStrip *>(this->widget());
        return {0, strip ? strip->collapsedHeight() : 0};
    }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        // The profile can be in the middle of assigning its children's
        // geometry here. Re-entering that layout would let the old pass
        // overwrite the new position of the facts below the badge grid.
        QScopedValueRollback inResize(this->resizingViewport_, true);
        QScrollArea::resizeEvent(event);
        this->placeInventory();
    }

    void wheelEvent(QWheelEvent *event) override
    {
        if (this->inventory->showsSevenTV())
        {
            event->ignore();
            return;
        }
        InventoryScroll::wheelEvent(event);
    }

    bool eventFilter(QObject *watched, QEvent *event) override
    {
        const auto result = QScrollArea::eventFilter(watched, event);
        if (watched == this->widget() && event->type() == QEvent::Resize)
        {
            this->syncHeight();
        }
        return result;
    }

private:
    void placeInventory()
    {
        const auto *strip = static_cast<UsercardBadgeStrip *>(this->widget());
        if (!strip || !this->inventory)
            return;
        const int header = strip->collectionGap();
        const int top = strip->collapsedHeight();
        const bool seven = this->inventory->showsSevenTV();
        const int gutter = seven ? 0 : this->verticalScrollBar()->sizeHint().width();
        const int room = std::max(0, this->height() - top);
        this->inventory->setGeometry(0, top, std::max(0, this->width() - gutter),
            seven ? room : std::min(room, header));
        const bool visible = header > 0 && room > 0;
        this->inventory->setVisible(visible);
        if (visible)
            this->inventory->raise();
    }

    void applyHeight(int height)
    {
        if (this->minimumHeight() == height)
            return;
        this->setFixedHeight(height);
        // Keep both nested layouts on the same frame. Otherwise the grid
        // clips immediately, but the facts below follow one event later.
        auto *host = this->parentWidget();
        if (host && host->layout() && host->parentWidget() && host->parentWidget()->layout())
        {
            // A width change may have added or removed a row inside the
            // profile's own resize pass. Leave the layout request pending
            // in that case, so Qt applies the new height after that pass.
            if (this->resizingViewport_)
            {
                host->layout()->invalidate();
                host->parentWidget()->layout()->invalidate();
            }
            else
            {
                host->layout()->activate();
                host->parentWidget()->layout()->activate();
            }
        }
        if (!this->showingSeven_ && this->widget())
            this->widget()->update(this->widget()->visibleRegion());
    }

    void syncHeight(bool resized = false)
    {
        const auto *strip = static_cast<UsercardBadgeStrip *>(this->widget());
        if (!strip || this->syncing_)
            return;
        QScopedValueRollback guard(this->syncing_, true);
        const auto seven = this->inventory->showsSevenTV();
        const int row = strip->collapsedHeight();
        this->setRowHeight(row);
        const int header = this->inventory->enabledForUser() ? this->inventory->headerHeight() : 0;
        const int budget = this->motionBudget_.value_or(this->heightBudget_);
        const int available = std::max(0, budget - row - header);
        // Quantize only the endpoint, then interpolate in pixels. The
        // viewport, the facts below it and the window share one timeline.
        const int grid = seven ? this->inventory->pageHeight(available, this->width()) :
            row > 0 ? std::min(strip->fullGridHeight(), std::max(1, available / row) * row) : 0;
        const int endpoint = this->closingHeight_.value_or(row + header + grid);
        const int height = row + qRound(this->fraction_ * (endpoint - row));
        if (seven && !this->showingSeven_)
            this->twitchOffset_ = this->verticalScrollBar()->value();

        // A shrinking viewport must release pixels as the edge moves, but
        // dropping a whole row at once moves everything below the grid.
        // Clip to the actual room first, then ease the remaining partial
        // row away. Never let a pending frame restore the previous extent.
        const bool samePage = this->showingSeven_ == seven && !this->motionBudget_;
        const bool animate = resized && samePage && this->fraction_ == 1 && this->isVisible();
        const int from = animate ? std::min(this->height(), std::max(height, budget))
                                 : this->height();
        const bool continuing = samePage && (this->growth_.isActive() || this->alignRows_.isActive()) &&
                                this->growthTo_ == height && from == this->height() &&
                                !(animate && from > height);
        if (!continuing)
        {
            this->growth_.stop();
            this->alignRows_.stop();
            if (animate && from != height)
            {
                this->applyHeight(from);
                this->growthFrom_ = from;
                this->growthTo_ = height;
                this->growthMs_ = 0;
                if (from > height)
                    this->alignRows_.start();
                else
                {
                    this->growthClock_.start();
                    this->growth_.start();
                }
            }
            else
                this->applyHeight(height);
        }
        // The temporary animation clip is not scrollable overflow.
        const auto policy = seven || strip->fullGridHeight() <= grid
                                ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAsNeeded;
        if (this->verticalScrollBarPolicy() != policy)
            this->setVerticalScrollBarPolicy(policy);
        if (seven != this->showingSeven_)
        {
            this->showingSeven_ = seven;
            this->verticalScrollBar()->setValue(seven ? 0 : this->twitchOffset_);
            if (!seven)
                this->widget()->update(this->viewport()->rect().translated(-this->widget()->pos()));
        }
        this->placeInventory();
    }

    QTimer alignRows_;
    QTimer growth_;
    QElapsedTimer growthClock_;
    int growthFrom_ = 0;
    int growthTo_ = 0;
    int growthMs_ = 0;
    std::optional<int> closingHeight_;
    std::optional<int> motionBudget_;
    int twitchOffset_ = 0;
    bool showingSeven_ = false;
    qreal fraction_ = 0;
    bool syncing_ = false;
    bool resizingViewport_ = false;
    int heightBudget_ = 0;
};


QString chatVaultTwitchChannelUrl(const QString &login)
{
    return QStringLiteral("https://chatvau.lt/channel/twitch/%1")
        .arg(QString::fromLatin1(QUrl::toPercentEncoding(login.toLower())));
}

QString lurkologyTwitchProfileUrl(const QString &login)
{
    return QStringLiteral("https://lurkology.com/%1")
        .arg(QString::fromLatin1(QUrl::toPercentEncoding(login.toLower())));
}

QString sevenTVUserCacheKey(const QString &userID, bool isKick)
{
    return (isKick ? QStringLiteral("kick:") : QStringLiteral("twitch:")) +
           userID;
}

QHash<QString, QString> &sevenTVUserIDCache()
{
    static QHash<QString, QString> cache;
    return cache;
}

class NameHistoryMenuRow final : public QWidget
{
public:
    NameHistoryMenuRow(QString login, QString leftText, QString rightText,
                       QWidget *parent)
        : QWidget(parent)
        , login_(std::move(login))
    {
        this->setCursor(Qt::PointingHandCursor);
        this->setMouseTracking(true);
        this->setToolTip(uiText("Click to copy ") + this->login_);
        if (parent)
        {
            this->setFont(parent->font());
        }
        auto palette = this->palette();
        palette.setColor(QPalette::WindowText,
                         QColor(getTheme()->isLightTheme() ? "#1b1a22"
                                                          : "#e8e6f0"));
        this->setPalette(palette);

        const auto metrics = this->fontMetrics();
        const auto loginWidth = std::max(
            metrics.horizontalAdvance("koplayzenthraquiluxmorive") + 8, 132);
        const auto dateWidth = metrics.horizontalAdvance("Sep 30, 2026") + 8;
        const auto dashWidth = metrics.horizontalAdvance("-") + 8;

        auto *layout = new QGridLayout(this);
        layout->setContentsMargins(8, 2, 8, 2);
        layout->setHorizontalSpacing(4);
        layout->setVerticalSpacing(0);

        auto *loginLabel = new QLabel(
            metrics.elidedText(this->login_, Qt::ElideRight, loginWidth), this);
        loginLabel->setFixedWidth(loginWidth);
        loginLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
        layout->addWidget(loginLabel, 0, 0, Qt::AlignVCenter);

        auto *leftLabel = new QLabel(std::move(leftText), this);
        leftLabel->setFixedWidth(dateWidth);
        leftLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        leftLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
        layout->addWidget(leftLabel, 0, 1, Qt::AlignVCenter);

        auto *dashLabel = new QLabel("-", this);
        dashLabel->setFixedWidth(dashWidth);
        dashLabel->setAlignment(Qt::AlignCenter);
        dashLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
        layout->addWidget(dashLabel, 0, 2, Qt::AlignVCenter);

        auto *rightLabel = new QLabel(std::move(rightText), this);
        rightLabel->setFixedWidth(dateWidth);
        rightLabel->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        rightLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
        layout->addWidget(rightLabel, 0, 3, Qt::AlignVCenter);

        const auto height = std::max(metrics.height() + 6, 22);
        this->setFixedSize(loginWidth + dateWidth * 2 + dashWidth + 36, height);
    }

protected:
    bool event(QEvent *event) override
    {
        if (event->type() == QEvent::Enter)
        {
            this->hovered_ = true;
            this->update();
        }
        else if (event->type() == QEvent::Leave)
        {
            this->hovered_ = false;
            this->update();
        }

        return QWidget::event(event);
    }

    void paintEvent(QPaintEvent *event) override
    {
        if (this->hovered_)
        {
            QPainter painter(this);
            painter.setRenderHint(QPainter::Antialiasing);
            auto highlight = getTheme()->accent;
            highlight.setAlphaF(getTheme()->isLightTheme() ? 0.18F : 0.28F);
            painter.setPen(Qt::NoPen);
            painter.setBrush(highlight);
            painter.drawRoundedRect(QRectF(this->rect()).adjusted(1, 0, -1, 0),
                                    6, 6);
        }

        QWidget::paintEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (event->button() != Qt::LeftButton)
        {
            QWidget::mouseReleaseEvent(event);
            return;
        }

        crossPlatformCopy(this->login_);
        for (auto *widget = this->parentWidget(); widget != nullptr;
             widget = widget->parentWidget())
        {
            if (auto *menu = qobject_cast<QMenu *>(widget))
            {
                noctistooltip::showText(event->globalPosition().toPoint(),
                    uiText(QString("Copied %1")).arg(this->login_),
                    menu->parentWidget(), {}, 1600);
                menu->close();
                break;
            }
        }
    }

private:
    QString login_;
    bool hovered_ = false;
};

class ClickableColorRow final : public Button
{
public:
    ClickableColorRow()
        : Button(nullptr)
        , layout_(this)
    {
        this->layout_.setContentsMargins(8, 0, 8, 0);
        this->layout_.setSpacing(5);
        this->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    }

    QHBoxLayout *layout()
    {
        return &this->layout_;
    }

protected:
    void paintEvent(QPaintEvent * /*event*/) override
    {
        // Keep Button's reliable click handling without its hover/click wash.
    }

    void paintContent(QPainter & /*painter*/) override
    {
    }

private:
    QHBoxLayout layout_;
};

Label *addCopyableLabel(LayoutCreator<QHBoxLayout> box, const QString &tooltip,
                        PixmapButton **copyButton = nullptr,
                        Label *customLabel = nullptr)
{
    auto *label = customLabel ? customLabel : new Label;
    box->addWidget(label);
    auto button = box.emplace<PixmapButton>();
    if (copyButton != nullptr)
    {
        button.assign(copyButton);
    }
    button->setPixmap(getApp()->getThemes()->buttons.copy);
    button->setScaleIndependentSize(18, 18);
    button->setDim(DimButton::Dim::Lots);
    button->setToolTip(uiText(tooltip));
    QObject::connect(button.getElement(), &Button::leftClicked, [label] {
        auto copyText = label->property("copy-text").toString();

        crossPlatformCopy(copyText.isEmpty() ? label->getText() : copyText);
    });

    return label;
};

QString setTwitchUsercardName(Label &nameLabel, Label &localizedLabel,
                              PixmapButton &localizedCopy, QStringView login,
                              QStringView displayName)
{
    const auto name = twitchNameForList(login, displayName);
    auto alias = displayName.trimmed();
    const auto opening = alias.indexOf(u'(');
    if (opening > 0 && alias.endsWith(u')') &&
        alias.first(opening).trimmed().compare(name, Qt::CaseInsensitive) == 0)
    {
        alias = alias.sliced(opening + 1, alias.size() - opening - 2).trimmed();
    }
    if (name.isEmpty() || alias.compare(name, Qt::CaseInsensitive) == 0)
    {
        alias = {};
    }
    nameLabel.setText(name);
    nameLabel.setProperty("copy-text", name);
    localizedLabel.setText(alias.toString());
    localizedLabel.setProperty("copy-text", alias.toString());
    localizedLabel.setVisible(!alias.isEmpty());
    localizedCopy.setVisible(!alias.isEmpty());
    return name;
}

void createUsercardStatusRow(LayoutCreator<QVBoxLayout> &vbox, QWidget **rowOut,
                             QLabel **iconOut, Label **labelOut)
{
    auto *row = new QWidget;
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(8, 0, 8, 0);
    layout->setSpacing(4);

    auto *icon = new QLabel(row);
    icon->setVisible(false);
    layout->addWidget(icon, 0, Qt::AlignVCenter);

    auto *label = new UsercardFactLabel("");
    label->setPadding({});
    layout->addWidget(label, 1, Qt::AlignVCenter);

    row->setVisible(false);
    vbox->addWidget(row);

    *rowOut = row;
    *iconOut = icon;
    *labelOut = label;
}

void createUsercardPaintRow(LayoutCreator<QVBoxLayout> &vbox, QWidget **rowOut,
                            QLabel **pixmapOut)
{
    auto *row = new QWidget;
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(8, 0, 8, 0);
    layout->setSpacing(0);

    auto *prefixLabel = new Label(uiText(TEXT_SEVENTV_PAINT));
    prefixLabel->setPadding({});
    layout->addWidget(prefixLabel, 0, Qt::AlignVCenter);

    auto *paintName = new QLabel(row);
    paintName->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    paintName->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    layout->addWidget(paintName, 0, Qt::AlignVCenter);
    layout->addStretch(1);

    row->setVisible(false);
    vbox->addWidget(row);

    *rowOut = row;
    *pixmapOut = paintName;
}

void createUsercardColorRow(LayoutCreator<QVBoxLayout> &vbox, QWidget **rowOut,
                            QWidget **swatchOut, Label **labelOut)
{
    auto *row = new ClickableColorRow;
    auto *layout = row->layout();
    row->setCursor(Qt::PointingHandCursor);
    row->setToolTip(uiText("Click to copy color"));

    auto *swatch = new QFrame(row);
    swatch->setObjectName("UsercardColorSwatch");
    swatch->setAttribute(Qt::WA_TransparentForMouseEvents);
    layout->addWidget(swatch, 0, Qt::AlignVCenter);

    auto *label = new Label("");
    label->setPadding({});
    label->setCursor(Qt::PointingHandCursor);
    label->setAttribute(Qt::WA_TransparentForMouseEvents);
    layout->addWidget(label, 0, Qt::AlignVCenter);
    layout->addStretch(1);

    row->setVisible(false);
    vbox->addWidget(row);

    *rowOut = row;
    *swatchOut = swatch;
    *labelOut = label;
}

QPixmap renderUsercardStatusIcon(const QString &path, int size, qreal scale)
{
    static QHash<QString, QPixmap> cache;
    const auto key = QStringLiteral("%1:%2:%3").arg(path).arg(size).arg(scale);
    if (auto it = cache.find(key); it != cache.end())
    {
        return *it;
    }

    QPixmap pixmap(QSize(size, size) * scale);
    pixmap.setDevicePixelRatio(scale);
    pixmap.fill(Qt::transparent);

    QSvgRenderer renderer(path);
    QPainter painter(&pixmap);
    renderer.render(&painter, QRectF(0, 0, size, size));

    cache.insert(key, pixmap);
    return pixmap;
}

QDateTime parseIvrTimestamp(const QString &isoTimestamp)
{
    auto timestamp = QDateTime::fromString(isoTimestamp, Qt::ISODateWithMs);
    if (!timestamp.isValid())
    {
        timestamp = QDateTime::fromString(isoTimestamp, Qt::ISODate);
    }
    if (!timestamp.isValid() && isoTimestamp.contains('.'))
    {
        auto trimmed = isoTimestamp;
        const auto dotIndex = trimmed.indexOf('.');
        const auto zoneIndex = trimmed.indexOf('Z', dotIndex);
        if (zoneIndex > dotIndex + 4)
        {
            trimmed = trimmed.left(dotIndex + 4) + trimmed.mid(zoneIndex);
            timestamp = QDateTime::fromString(trimmed, Qt::ISODateWithMs);
        }
    }

    return timestamp;
}

QString formatIvrDate(const QString &isoTimestamp)
{
    const auto timestamp = parseIvrTimestamp(isoTimestamp);
    if (!timestamp.isValid())
    {
        return {};
    }

    return timestamp.toLocalTime().date().toString(Qt::ISODate);
}

int completeCalendarMonthsBetween(const QDate &from, const QDate &to)
{
    if (!from.isValid() || !to.isValid() || from > to)
    {
        return 0;
    }

    auto months = (to.year() - from.year()) * 12 + (to.month() - from.month());
    if (to.day() < from.day())
    {
        --months;
    }

    return std::max(months, 0);
}

/// "1 месяц", "3 месяца", "11 месяцев"
QString formatRussianMonths(int months)
{
    if (activeUiLanguage() != "ru")
    {
        return QStringLiteral("%1 %2").arg(months).arg(months == 1 ? "month" : "months");
    }
    const int mod10 = months % 10;
    const int mod100 = months % 100;
    const char *word = (mod10 == 1 && mod100 != 11) ? "месяц"
                       : (mod10 >= 2 && mod10 <= 4 &&
                          (mod100 < 10 || mod100 >= 20))
                           ? "месяца"
                           : "месяцев";
    return QString::number(months) + u' ' + QString::fromUtf8(word);
}

QString formatUsercardCount(int count, const QString &unit)
{
    if (activeUiLanguage() == QStringLiteral("ru"))
    {
        if (unit == QStringLiteral("month"))
        {
            return formatRussianMonths(count);
        }
        const auto mod10 = count % 10;
        const auto mod100 = count % 100;
        const bool singular = mod10 == 1 && mod100 != 11;
        const bool few = mod10 >= 2 && mod10 <= 4 &&
                         (mod100 < 10 || mod100 >= 20);
        if (unit == QStringLiteral("week"))
        {
            return QString::number(count) + u' ' +
                   (singular ? QStringLiteral("неделя")
                             : few ? QStringLiteral("недели")
                                   : QStringLiteral("недель"));
        }
        if (unit == QStringLiteral("day"))
        {
            return QString::number(count) + u' ' +
                   (singular ? QStringLiteral("день")
                             : few ? QStringLiteral("дня")
                                   : QStringLiteral("дней"));
        }
    }
    return QStringLiteral("%1 %2%3").arg(count).arg(unit).arg(
        count == 1 ? QString() : QStringLiteral("s"));
}

QString formatUsercardYearsMonths(int totalMonths)
{
    if (totalMonths < 12)
    {
        return {};
    }

    const auto years = totalMonths / 12;
    const auto months = totalMonths % 12;
    auto result = uiText(QStringLiteral("%1 г.")).arg(years);
    if (months > 0)
    {
        result += uiText(QStringLiteral(" %1 мес.")).arg(months);
    }

    return QStringLiteral(" (%1)").arg(result);
}

QString formatAccountCreated(const QDateTime &created)
{
    if (!created.isValid())
    {
        return uiText(TEXT_CREATED).arg(uiText(TEXT_UNAVAILABLE));
    }
    const auto date = created.toLocalTime().date();
    auto text = uiText(TEXT_CREATED).arg(date.toString(Qt::ISODate));
    const auto today = QDate::currentDate();
    if (date > today)
    {
        return text;
    }
    const auto months = completeCalendarMonthsBetween(date, today);
    QString age;
    if (months >= 12)
    {
        age = uiText(QStringLiteral("%1 г.")).arg(months / 12);
        if (months % 12)
        {
            age += uiText(QStringLiteral(" %1 мес.")).arg(months % 12);
        }
    }
    else if (months)
    {
        age = uiText(QStringLiteral("%1 мес.")).arg(months);
    }
    else
    {
        age = uiText(QStringLiteral("%1 дн.")).arg(date.daysTo(today));
    }
    return text + QStringLiteral(" · ") + age;
}

QString formatUsercardFollowRelativeTime(const QDate &followedDate)
{
    const auto today = QDateTime::currentDateTimeUtc().date();
    if (!followedDate.isValid() || followedDate > today)
    {
        return {};
    }

    const auto months = completeCalendarMonthsBetween(followedDate, today);
    if (months >= 12)
    {
        return formatUsercardYearsMonths(months);
    }
    if (months >= 1)
    {
        return QStringLiteral(" (%1)").arg(
            formatUsercardCount(months, QStringLiteral("month")));
    }

    const auto days = followedDate.daysTo(today);
    if (days >= 14)
    {
        return QStringLiteral(" (%1)").arg(
            formatUsercardCount(days / 7, QStringLiteral("week")));
    }
    if (days > 0)
    {
        return QStringLiteral(" (%1)").arg(
            formatUsercardCount(days, QStringLiteral("day")));
    }

    return uiText(QStringLiteral(" (today)"));
}

QString formatFollowButtonToolTip(const QString &displayName, bool following,
                                  const std::optional<QDateTime> &followedAt)
{
    if (!following)
    {
        return QString("Follow %1").arg(displayName);
    }

    QString tooltip = QString("Unfollow %1").arg(displayName);

    if (!followedAt || !followedAt->isValid())
    {
        return tooltip;
    }

    const auto followedDate = followedAt->date();
    const auto followingSince = followedDate.toString(Qt::ISODate);
    auto relativeTime = QString();
    if (getSettings()->showUsercardFollowageRelativeTime)
    {
        relativeTime = formatUsercardFollowRelativeTime(followedDate);
    }

    tooltip += u'\n' + uiText(QStringLiteral("Following since ")) + followingSince +
               relativeTime;

    return tooltip;
}

QString formatUsercardStatus(const IvrUserProfile &profile)
{
    if (profile.isStaff)
    {
        return uiText("Staff");
    }
    if (profile.isVerifiedBot)
    {
        return uiText("Verified Bot");
    }
    if (profile.isPartner)
    {
        return uiText("Partner");
    }
    if (profile.isAffiliate)
    {
        return uiText("Affiliate");
    }
    if (profile.isPreAffiliate)
    {
        return uiText("Pre Affiliate");
    }

    return uiText("Non Affiliate");
}

/// A ban / timeout / deleted-message notice about someone (not "chat cleared").
bool isModerationNoticeAbout(const Message &message)
{
    return !message.timeoutUser.isEmpty() &&
           !message.flags.has(MessageFlag::ClearChat) &&
           message.flags.hasAny(MessageFlag::Timeout, MessageFlag::Untimeout,
                                MessageFlag::ModerationAction,
                                MessageFlag::Deletion);
}

bool targetsUsercardModeration(const MessagePtr &message, const QString &userId,
                               const QString &login, const QString &channel)
{
    return message && message->flags.hasAny(MessageFlag::Timeout, MessageFlag::Untimeout) &&
        (!message->flags.has(MessageFlag::SharedMessage) ||
         message->channelName.compare(channel, Qt::CaseInsensitive) == 0) &&
        ((!userId.isEmpty() && message->timeoutUserID == userId) ||
         (message->timeoutUserID.isEmpty() && !login.isEmpty() &&
          message->timeoutUser.compare(login, Qt::CaseInsensitive) == 0));
}

MoltorinoAuthToken usercardHistoryAuth(const TwitchChannel &channel)
{
    const auto account = getApp()->getAccounts()->twitch.getCurrent();
    const bool activeMod = account && !account->isAnon() && channel.hasModRights();
    if (activeMod)
    {
        const auto saved = MoltorinoAuth::resolveSelectedUserToken();
        if (saved.hasToken() && saved.userId == account->getUserId())
            return saved;
    }

    // Keep the existing explicitly configured moderator-account support.
    // A legacy token or a cached role of the current account without live
    // moderator rights is not confirmation of access.
    const auto saved = MoltorinoAuth::resolveModerationToken(channel.roomId(), channel.getName());
    if (!saved.legacy && saved.hasToken() && !saved.userId.isEmpty() &&
        (!account || saved.userId != account->getUserId() || activeMod))
        return saved;
    if (activeMod && !account->getOAuthToken().isEmpty())
        return {account->getOAuthToken(), account->getUserId(),
                account->getUserName(), false};
    return {};
}

bool checkMessageUserName(const QString &userName, MessagePtr message,
                          const QString &userId, const Channel *channel)
{
    if (!channel || message->flags.has(MessageFlag::Whisper))
    {
        return false;
    }
    if (usercardautomod::isHold(*message))
        return usercardautomod::visibleTo(*message, userId, *channel);
    const auto &channelName = channel->getName();

    // Punishments seen in this channel are shown even when the person wrote
    // nothing here. A shared-chat notice from another channel is not one.
    if (isModerationNoticeAbout(*message))
    {
        if (message->flags.has(MessageFlag::SharedMessage) &&
            !channelName.isEmpty() &&
            message->channelName.compare(channelName, Qt::CaseInsensitive) != 0)
        {
            return false;
        }
        if (!userId.isEmpty() && !message->timeoutUserID.isEmpty())
        {
            return message->timeoutUserID == userId;
        }
        // No target ID was sent (older notices): the login in this channel's
        // buffer is the only link, and a new owner of a reused login cannot
        // have been punished here before taking it within one session.
        if (message->timeoutUser.compare(userName, Qt::CaseInsensitive) == 0)
        {
            return true;
        }
        if (!userId.isEmpty())
        {
            return false;
        }
    }

    // Once identity is known, a reused login or an ID-less legacy record must
    // never be attributed to this person.
    if (!userId.isEmpty())
    {
        return message->userID == userId;
    }

    bool isSubscription = message->flags.has(MessageFlag::Subscription) &&
                          message->loginName.isEmpty() &&
                          message->messageText.split(" ").at(0).compare(
                              userName, Qt::CaseInsensitive) == 0;

    bool isModAction =
        message->timeoutUser.compare(userName, Qt::CaseInsensitive) == 0;
    bool isSelectedUser =
        message->loginName.compare(userName, Qt::CaseInsensitive) == 0;

    return (isSubscription || isModAction || isSelectedUser);
}

bool isUsercardChatMessage(const MessagePtr &message, const QString &userId, const QString &login)
{
    return message && !message->flags.has(MessageFlag::System) &&
           (!userId.isEmpty() ? message->userID == userId
                              : message->loginName.compare(login, Qt::CaseInsensitive) == 0);
}

bool messageHasTwitchBadge(const Message &message, QStringView badge)
{
    const auto badgeName = badge.toString();
    for (const auto &twitchBadge : message.twitchBadges)
    {
        if (twitchBadge.key_.compare(badgeName, Qt::CaseInsensitive) == 0)
        {
            return true;
        }
    }

    return false;
}

MessagePtr makeUsercardDateSeparator(const QDateTime &time)
{
    const auto date = time.toLocalTime().date();
    const auto language = activeUiLanguage();
    const auto locale = language.isEmpty() ? QLocale() : QLocale(language);
    const auto text = locale.toString(date, QStringLiteral("d MMMM yyyy"));
    MessageBuilder separator;
    separator->flags.set(MessageFlag::System, MessageFlag::Centered,
                         MessageFlag::DoNotLog,
                         MessageFlag::DoNotTriggerNotification);
    separator->serverReceivedTime = time;
    separator->messageText = text;
    separator->searchText = text;
    separator.emplace<TextElement>(text, MessageElementFlag::Text,
                                   MessageColor::System, FontStyle::ChatMediumBold);
    return separator.release();
}

void appendUsercardMessage(Channel &channel, const MessagePtr &message)
{
    const auto date = message->serverReceivedTime.toLocalTime().date();
    const auto last = channel.getLastMessage();
    if (date.isValid() &&
        (!last || last->serverReceivedTime.toLocalTime().date() != date))
    {
        channel.addMessage(makeUsercardDateSeparator(message->serverReceivedTime),
                           MessageContext::Repost);
    }
    channel.addMessage(message, MessageContext::Repost);
}

ChannelPtr filterMessages(const QString &userName, const QString &userId,
                          const ChannelPtr &channel, publiclogs::MessageCount *count = nullptr)
{
    auto snapshot = channel->getUserHistory(userId, Channel::HistorySelection::UserCard);
    const auto &channelName = channel->getName();
    std::erase_if(snapshot, [&](const auto &message) {
        if (count)
            count->observeChatMessage(*message, userId, channelName);
        return !checkMessageUserName(userName, message, userId, channel.get());
    });

    ChannelPtr channelPtr;
    if (channel->isTwitchChannel())
    {
        channelPtr = std::make_shared<TwitchChannel>(channelName);
    }
    else
    {
        channelPtr = std::make_shared<Channel>(channelName, Channel::Type::None);
    }
    if (auto *twitch = dynamic_cast<TwitchChannel *>(channel.get()))
    {
        const auto moderation = twitch->cachedModerationHistoryForUser(userId);
        if (!moderation.empty())
        {
            snapshot.insert(snapshot.end(), moderation.begin(), moderation.end());
            std::ranges::stable_sort(snapshot, {}, &Message::serverReceivedTime);
        }
    }

    usercardautomod::prepare(snapshot);
    for (const auto &message : snapshot)
    {
        appendUsercardMessage(*channelPtr, message);
    }

    return channelPtr;
};

QString escapeIrcTagValue(QString value)
{
    value.replace(QChar(u'\\'), QStringLiteral("\\\\"));
    value.replace(QChar(u';'), QStringLiteral("\\:"));
    value.replace(QChar(u' '), QStringLiteral("\\s"));
    value.replace(QChar(u'\r'), QStringLiteral("\\r"));
    value.replace(QChar(u'\n'), QStringLiteral("\\n"));
    return value;
}

QString cleanIrcMessageBody(QString value)
{
    value.replace(QChar(u'\r'), QChar(u' '));
    value.replace(QChar(u'\n'), QChar(u' '));
    return value;
}

// A second source can know the tags for an already displayed message.
// Keep its original content, replies, deletion flags and moderation elements.
bool restoreUsercardBadges(MessagePtr &message, TwitchChannel *channel,
                           const QString &badges, const QString &info)
{
    if (!channel || badges.isEmpty() || !message->twitchBadges.empty() ||
        message->flags.has(MessageFlag::SharedMessage))
        return false;
    const auto raw = QStringLiteral("@badges=%1;badge-info=%2 :log!log@log PRIVMSG #log :x")
                         .arg(escapeIrcTagValue(badges), escapeIrcTagValue(info));
    std::unique_ptr<Communi::IrcMessage> irc(
        Communi::IrcMessage::fromData(raw.toUtf8(), nullptr));
    if (!irc)
        return false;
    auto parsed = parseBadgeTag(irc->tags());
    if (parsed.empty())
        return false;
    auto copy = message->clone();
    copy->twitchBadges = std::move(parsed);
    copy->twitchBadgeInfos = parseBadgeInfoTag(irc->tags());
    auto refreshed = MessageBuilder::refreshHistoryBadges(*copy, channel, {});
    message = refreshed ? std::move(refreshed) : MessagePtr(std::move(copy));
    return true;
}

MessagePtr makeUsercardModLogMessage(const GqlUsercardMessage &message,
                                     TwitchChannel *twitchChannel,
                                     const QString &channelName,
                                     const QString &fallbackUserId,
                                     const QString &profileDisplayName,
                                     const QJsonObject &irc = {})
{
    auto sentAt = parseIvrTimestamp(message.sentAt);
    if (!sentAt.isValid())
    {
        sentAt = QDateTime::currentDateTime();
    }
    else
    {
        sentAt = sentAt.toLocalTime();
    }

    const auto userId =
        message.senderId.isEmpty() ? fallbackUserId : message.senderId;
    auto displayName = message.senderDisplayName.trimmed();
    if (displayName.isEmpty() ||
        (displayName == message.senderLogin &&
         displayName == displayName.toLower()))
    {
        // Keep historical logins after a rename. A profile can only restore
        // capitalization for the same login and Twitch identity.
        displayName = userId == fallbackUserId && !userId.isEmpty() &&
                              profileDisplayName.compare(message.senderLogin,
                                                         Qt::CaseInsensitive) == 0
                          ? profileDisplayName
                          : message.senderLogin;
    }
    const auto login =
        message.senderLogin.isEmpty() ? displayName : message.senderLogin;
    const auto body = cleanIrcMessageBody(message.text);

    if (twitchChannel != nullptr && !login.isEmpty())
    {
        QStringList tags;
        if (!message.id.isEmpty())
        {
            tags << QStringLiteral("id=") + escapeIrcTagValue(message.id);
        }
        if (!userId.isEmpty())
        {
            tags << QStringLiteral("user-id=") + escapeIrcTagValue(userId);
        }
        if (!message.senderColor.isEmpty())
        {
            tags << QStringLiteral("color=") +
                        escapeIrcTagValue(message.senderColor);
        }
        auto badges = message.senderBadges;
        auto badgeInfo = irc.value("badge_info").toString();
        if (badges.isEmpty())
        {
            const auto local = publiclogs::cachedChatBadges(userId, channelName, message.id);
            badges = local.value("badges").toString();
            if (!badges.isEmpty())
                badgeInfo = local.value("badge_info").toString();
        }
        if (!badges.isEmpty())
            tags << QStringLiteral("badges=") + escapeIrcTagValue(badges);
        if (!badgeInfo.isEmpty())
            tags << QStringLiteral("badge-info=") + escapeIrcTagValue(badgeInfo);
        if (const auto emotes = irc.value("emotes").toString(); !emotes.isEmpty())
            tags << QStringLiteral("emotes=") + escapeIrcTagValue(emotes);
        if (!twitchChannel->roomId().isEmpty())
        {
            tags << QStringLiteral("room-id=") +
                        escapeIrcTagValue(twitchChannel->roomId());
        }
        if (!displayName.isEmpty())
        {
            tags << QStringLiteral("display-name=") +
                        escapeIrcTagValue(displayName);
        }
        tags << QStringLiteral("login=") + escapeIrcTagValue(login);
        if (message.isFirstMessage)
        {
            tags << QStringLiteral("first-msg=1");
        }
        if (sentAt.isValid())
        {
            tags << QStringLiteral("tmi-sent-ts=") +
                        QString::number(sentAt.toMSecsSinceEpoch());
        }

        const auto tagsText =
            tags.isEmpty() ? QString() : u"@" % tags.join(';') % u" ";
        const auto fakeIrcData =
            QStringLiteral("%1:%2!%2@%2.tmi.twitch.tv PRIVMSG #%3 :%4")
                .arg(tagsText, login, twitchChannel->getName(), body);

        auto *fakeMessage =
            Communi::IrcMessage::fromData(fakeIrcData.toUtf8(), nullptr);
        if (fakeMessage != nullptr && fakeMessage->command() == "PRIVMSG")
        {
            MessageParseArgs args;
            args.allowIgnore = false;
            auto result = MessageBuilder::makeIrcMessage(
                twitchChannel, fakeMessage, args, body, 0);
            auto builtMessage = std::move(result.first);
            fakeMessage->deleteLater();
            fakeMessage = nullptr;

            if (builtMessage)
            {
                builtMessage->flags.set(MessageFlag::DoNotLog,
                                        MessageFlag::DoNotTriggerNotification);
                if (message.isDeleted)
                {
                    builtMessage->flags.set(MessageFlag::Disabled,
                                            MessageFlag::InvalidReplyTarget);
                }
                return builtMessage;
            }
        }
        if (fakeMessage != nullptr)
        {
            fakeMessage->deleteLater();
        }
    }

    auto color = QColor(message.senderColor);
    const auto userColor = color.isValid() ? MessageColor(color)
                                           : MessageColor(MessageColor::Text);

    MessageBuilder builder;
    builder->id = message.id;
    builder->loginName = message.senderLogin;
    builder->displayName = displayName;
    builder->userID = userId;
    builder->messageText = body;
    builder->searchText = displayName + QStringLiteral(": ") + body;
    builder->channelName = channelName;
    builder->serverReceivedTime = sentAt;
    builder->usernameColor = color;
    builder->flags.set(MessageFlag::DoNotLog,
                       MessageFlag::DoNotTriggerNotification);
    if (message.isDeleted)
    {
        builder->flags.set(MessageFlag::Disabled,
                           MessageFlag::InvalidReplyTarget);
    }
    if (message.isFirstMessage)
    {
        builder->flags.set(MessageFlag::FirstMessage);
    }

    builder.emplace<TimestampElement>(sentAt.time());
    builder
        .emplace<TextElement>(displayName + QStringLiteral(":"),
                              MessageElementFlag::Username, userColor,
                              FontStyle::ChatMediumBold)
        ->setLink({Link::UserInfo, message.senderLogin});
    builder.appendOrEmplaceText(body, MessageColor::Text);

    return builder.release();
}

QDateTime oldestUsercardMessageTime(const ChannelPtr &channel)
{
    QDateTime oldest;
    if (!channel)
    {
        return oldest;
    }

    for (const auto &message : channel->getMessageSnapshot())
    {
        if (message == nullptr || !message->serverReceivedTime.isValid())
        {
            continue;
        }

        if (!oldest.isValid() || message->serverReceivedTime < oldest)
        {
            oldest = message->serverReceivedTime;
        }
    }

    return oldest;
}

qreal usercardMessagePreloadDistance(const Scrollbar &scrollbar)
{
    return std::clamp<qreal>(scrollbar.getPageSize() * 0.75, 8.0, 24.0);
}

int calculateTimeoutDuration(const TimeoutButton &timeout)
{
    static const QMap<QString, int> durations{
        {"s", 1}, {"m", 60}, {"h", 3600}, {"d", 86400}, {"w", 604800},
    };
    const auto seconds = qint64(timeout.second) * durations.value(timeout.first);
    return seconds > 0 && seconds <= 14 * 86400 ? int(seconds) : 0;
}

QString normalizeModerationReason(QString reason)
{
    reason.replace('\r', ' ');
    reason.replace('\n', ' ');
    return reason.trimmed();
}

QString appendModerationReason(QString command, const QString &reason)
{
    const auto cleanedReason = normalizeModerationReason(reason);
    if (cleanedReason.isEmpty())
    {
        return command;
    }

    return command + ' ' + cleanedReason;
}

QString timeoutButtonReason(int index)
{
    if (index < 0)
    {
        return {};
    }

    const auto reasons = getSettings()->timeoutButtonReasons.getValue();
    if (index >= static_cast<int>(reasons.size()))
    {
        return {};
    }

    return normalizeModerationReason(reasons[index]);
}

QString timeoutBanReason()
{
    return normalizeModerationReason(
        getSettings()->timeoutBanReason.getValue());
}

bool shouldPromptForModerationReason(Qt::MouseButton button)
{
    if (button == Qt::RightButton &&
        getSettings()->timeoutReasonPromptOnRightClick.getValue())
    {
        return true;
    }

    if (!getSettings()->timeoutReasonPromptOnModifier.getValue())
    {
        return false;
    }

    const auto configuredModifier =
        getSettings()->timeoutReasonPromptModifier.getValue();
    const auto modifiers = QGuiApplication::keyboardModifiers();
    if (configuredModifier == "Ctrl")
    {
        return modifiers.testFlag(Qt::ControlModifier);
    }
    if (configuredModifier == "Alt")
    {
        return modifiers.testFlag(Qt::AltModifier);
    }

    return modifiers.testFlag(Qt::ShiftModifier);
}

bool shouldHandleModerationButtonClick(Qt::MouseButton button)
{
    return button == Qt::LeftButton ||
           (button == Qt::RightButton &&
            getSettings()->timeoutReasonPromptOnRightClick.getValue());
}

class ModerationReasonPopup final : public DraggablePopup
{
public:
    ModerationReasonPopup(const QString &title, const QString &placeholder,
                          const QString &initialReason, bool showSendButton,
                          std::function<void(QString)> onSend,
                          QWidget *parent = nullptr)
        : DraggablePopup(true, parent)
        , showSendButton_(showSendButton)
        , onSend_(std::move(onSend))
    {
        this->setWindowTitle(title);
        this->setAttribute(Qt::WA_DeleteOnClose);
        this->setScaleIndependentSize(showSendButton ? QSize(360, 42)
                                                     : QSize(290, 42));

        auto layout = LayoutCreator<QWidget>(this->getLayoutContainer())
                          .setLayoutType<QHBoxLayout>();
        this->layout_ = layout.getElement();

        this->input_ = layout.emplace<QLineEdit>().getElement();
        this->input_->setPlaceholderText(placeholder);
        this->input_->setText(initialReason);
        this->input_->setMouseTracking(true);
        this->input_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

        if (this->showSendButton_)
        {
            this->sendButton_ =
                layout.emplace<QPushButton>(uiText("Send")).getElement();
            this->sendButton_->setSizePolicy(QSizePolicy::Fixed,
                                             QSizePolicy::Fixed);
            this->sendButton_->setCursor(Qt::PointingHandCursor);
            this->sendButton_->setMouseTracking(true);

            QObject::connect(this->sendButton_, &QPushButton::clicked, this,
                             [this] {
                                 this->send();
                             });
        }
        QObject::connect(this->input_, &QLineEdit::returnPressed, this, [this] {
            this->send();
        });

        this->applyScaledLayout();
    }

    void showCenteredAt(const QPoint &center)
    {
        this->show();
        this->moveTo(center - QPoint(this->width() / 2, this->height() / 2),
                     widgets::BoundsChecking::DesiredPosition);
    }

protected:
    void scaleChangedEvent(float scale) override
    {
        DraggablePopup::scaleChangedEvent(scale);
        this->applyScaledLayout();
    }

    void keyPressEvent(QKeyEvent *event) override
    {
        if (event->key() == Qt::Key_Escape)
        {
            QTimer::singleShot(0, this, &QWidget::close);
            return;
        }

        if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) &&
            (!event->modifiers() ||
             event->modifiers().testFlag(Qt::KeypadModifier)))
        {
            this->send();
            return;
        }

        DraggablePopup::keyPressEvent(event);
    }

    void showEvent(QShowEvent *event) override
    {
        DraggablePopup::showEvent(event);

        this->input_->setFocus(Qt::PopupFocusReason);
        this->input_->selectAll();
    }

private:
    void applyScaledLayout()
    {
        const auto effectiveScale = std::max(0.75F, this->scale());
        const int marginX = std::max(4, int(6 * effectiveScale));
        const int marginY = std::max(2, int(4 * effectiveScale));
        const int spacing = std::max(4, int(6 * effectiveScale));
        const int controlHeight = std::max(22, int(24 * effectiveScale));

        this->layout_->setContentsMargins(marginX, marginY, marginX, marginY);
        this->layout_->setSpacing(spacing);

        const auto uiFont =
            getApp()->getFonts()->getFont(FontStyle::UiMedium, effectiveScale);
        const auto buttonFont = getApp()->getFonts()->getFont(
            FontStyle::UiMediumBold, effectiveScale);
        this->input_->setFont(uiFont);
        this->input_->setFixedHeight(controlHeight);
        if (this->sendButton_ != nullptr)
        {
            this->sendButton_->setFont(buttonFont);
            const QFontMetrics buttonMetrics(buttonFont);
            this->sendButton_->setFixedHeight(controlHeight);
            this->sendButton_->setMinimumWidth(
                buttonMetrics.horizontalAdvance("Send") +
                std::max(22, int(24 * effectiveScale)));
        }
    }

    void send()
    {
        if (this->sent_)
        {
            return;
        }
        this->sent_ = true;

        if (this->onSend_)
        {
            this->onSend_(this->input_->text());
        }
        QTimer::singleShot(0, this, &QWidget::close);
    }

    QHBoxLayout *layout_{};
    QLineEdit *input_{};
    QPushButton *sendButton_{};
    bool showSendButton_ = false;
    std::function<void(QString)> onSend_;
    bool sent_ = false;
};

QString hashUrl(const QString &url)
{
    QByteArray bytes;

    bytes.append(url.toUtf8());
    QByteArray hashBytes(
        QCryptographicHash::hash(bytes, QCryptographicHash::Sha256));

    return hashBytes.toHex();
}

constexpr qint64 FOLLOWING_STATUS_RETRY_INTERVAL_MS = 30'000;

QMutex &activeUsercardsMutex()
{
    static QMutex mutex;
    return mutex;
}

QList<QPointer<UserInfoPopup>> &activeUsercards()
{
    static QList<QPointer<UserInfoPopup>> cards;
    return cards;
}

void registerActiveUsercard(UserInfoPopup *popup)
{
    QMutexLocker locker(&activeUsercardsMutex());
    activeUsercards().append(popup);
}

void unregisterActiveUsercard(UserInfoPopup *popup)
{
    QMutexLocker locker(&activeUsercardsMutex());
    activeUsercards().removeAll(popup);
}

}  // namespace

namespace chatterino {

using namespace literals;

UserInfoPopup::UserInfoPopup(bool closeAutomatically, Split *split,
                             bool offlinePreview)
    : DraggablePopup(closeAutomatically, split)
    , split_(split)
    , closeAutomatically_(closeAutomatically)
    , offlinePreview_(offlinePreview)
{
    if (this->closeAutomatically_)
    {
        // A translucent antialiased shell instead of a binary QRegion mask.
        // Set this before the first native show to keep Windows layered bounds
        // and the inner widgets consistent for the lifetime of the popup.
        this->setAttribute(Qt::WA_TranslucentBackground, true);
        this->setAutoFillBackground(false);
    }
    registerActiveUsercard(this);

    this->followingStatusChangedConnection_ =
        std::make_unique<pajlada::Signals::ScopedConnection>(
            this->followingStatusChanged_.connect([this] {
                this->updateUsercardFollowButton();
            }));

    assert(split != nullptr &&
           "split being nullptr causes lots of bugs down the road");
    this->setWindowTitle(uiText("Usercard"));

    HotkeyController::HotkeyMap actions{
        {"delete",
         [this](std::vector<QString>) -> QString {
             this->deleteLater();
             return "";
         }},
        {"scrollPage",
         [this](std::vector<QString> arguments) -> QString {
             if (arguments.size() == 0)
             {
                 qCWarning(chatterinoHotkeys)
                     << "scrollPage hotkey called without arguments!";
                 return "scrollPage hotkey called without arguments!";
             }
             auto direction = arguments.at(0);

             auto &scrollbar = this->ui_.latestMessages->getScrollBar();
             if (direction == "up")
             {
                 scrollbar.offset(-scrollbar.getPageSize());
             }
             else if (direction == "down")
             {
                 scrollbar.offset(scrollbar.getPageSize());
             }
             else
             {
                 qCWarning(chatterinoHotkeys) << "Unknown scroll direction";
             }
             return "";
         }},
        {"execModeratorAction",
         [this](std::vector<QString> arguments) -> QString {
             if (!this->shouldShowModerationActions())
             {
                 return "";
             }

             if (arguments.empty())
             {
                 return "execModeratorAction action needs an argument, which "
                        "moderation action to execute, see description in the "
                        "editor";
             }
             auto target = arguments.at(0);
             UsercardModerationRequest request;

             // these can't have /timeout/ buttons because they are not timeouts
             if (target == "ban")
             {
                 request.action = UsercardModerationAction::Ban;
                 request.reason = timeoutBanReason();
             }
             else if (target == "unban")
             {
                 request.action = UsercardModerationAction::Unban;
             }
             else
             {
                 // find and execute timeout button #TARGET

                 bool ok;
                 int buttonNum = target.toInt(&ok);
                 if (!ok)
                 {
                     return uiText(QString("Invalid argument for execModeratorAction: "
                                    "%1. Use "
                                    "\"ban\", \"unban\" or the number of the "
                                    "timeout "
                                    "button to execute"))
                         .arg(target);
                 }

                 const auto &timeoutButtons =
                     getSettings()->timeoutButtons.getValue();
                 if (static_cast<int>(timeoutButtons.size()) < buttonNum ||
                     0 >= buttonNum)
                 {
                     return uiText(QString("Invalid argument for execModeratorAction: "
                                    "%1. Integer out of usable range: [1, %2]"))
                         .arg(buttonNum,
                              static_cast<int>(timeoutButtons.size()));
                 }
                 const auto &button = timeoutButtons.at(buttonNum - 1);
                 request.action = UsercardModerationAction::Timeout;
                 request.durationSeconds = calculateTimeoutDuration(button);
                 request.reason = timeoutButtonReason(buttonNum - 1);
             }

             this->executeUsercardModerationAction(request);
             return "";
         }},
        {"pin",
         [this](std::vector<QString> /*arguments*/) -> QString {
             this->togglePinned();
             return "";
         }},
        {"openProfilePictureMenu",
         [this](std::vector<QString> /*arguments*/) -> QString {
             return this->showProfilePictureContextMenu();
         }},

        // these actions make no sense in the context of a usercard, so they aren't implemented
        {"reject", nullptr},
        {"accept", nullptr},
        {"openTab", nullptr},
        {"search", nullptr},
    };

    if (!this->offlinePreview_)
    {
        this->shortcuts_ = getApp()->getHotkeys()->shortcutsForCategory(
            HotkeyCategory::PopupWindow, actions, this);
    }

    auto layers = LayoutCreator<QWidget>(this->getLayoutContainer())
                      .setLayoutType<QGridLayout>()
                      .withoutMargin();
    const int shadow = this->closeAutomatically_ ? usercardChrome::shadowInset(this->scale()) : 0;
    const int edge = this->closeAutomatically_
        ? usercardChrome::contentInset(this->scale(), UsercardResizeGrip::edgeBand(this->scale()))
        : UsercardResizeGrip::edgeBand(this->scale());
    layers->setContentsMargins(edge, edge, edge, edge);
    this->ui_.columns = new QSplitter(Qt::Horizontal, this);
    this->ui_.columns->setObjectName("UsercardColumns");
    this->ui_.columns->setChildrenCollapsible(false);
    this->ui_.columns->setOpaqueResize(false);
    layers->addWidget(this->ui_.columns, 0, 0);
    QObject::connect(this->ui_.columns, &QSplitter::splitterMoved, this,
                     [this] { this->update(); this->scheduleExpandedBadgeFit(); });

    this->ui_.profileScroll = new QScrollArea(this->ui_.columns);
    this->ui_.profileScroll->setObjectName("UsercardProfileScroll");
    // FramelessDraggable treats descendants of a mouse-tracking widget as
    // client controls rather than caption drag targets.
    this->ui_.profileScroll->setMouseTracking(true);
    this->ui_.profileScroll->setWidgetResizable(true);
    this->ui_.profileScroll->viewport()->setObjectName("UsercardProfileViewport");
    this->ui_.profileScroll->viewport()->setAutoFillBackground(false);
    this->ui_.profileScroll->viewport()->installEventFilter(this);
    this->ui_.profileScroll->setFrameShape(QFrame::NoFrame);
    this->ui_.profileScroll->setHorizontalScrollBarPolicy(
        Qt::ScrollBarAlwaysOff);
    this->ui_.profileScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    this->badgeFitTimer_ = new QTimer(this);
    this->badgeFitTimer_->setSingleShot(true);
    this->badgeFitTimer_->setInterval(30);
    QObject::connect(this->badgeFitTimer_, &QTimer::timeout, this,
                     &UserInfoPopup::ensureExpandedBadgeFit);
    QObject::connect(this->ui_.profileScroll->verticalScrollBar(), &QScrollBar::rangeChanged,
                     this, [this] { this->scheduleExpandedBadgeFit(); });
    this->ui_.profile = new QWidget;
    this->ui_.profile->setObjectName("UsercardProfile");
    this->ui_.profileScroll->setWidget(this->ui_.profile);
    this->ui_.profile->setAutoFillBackground(false);
    auto layout =
        LayoutCreator<QWidget>(this->ui_.profile).setLayoutType<QVBoxLayout>();
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    // Preserve technical metadata and its original updates/copy actions in the
    // compact menu instead of letting it dominate the profile column.
    this->ui_.profileDetails = new QWidget(this->ui_.profile);
    auto details = LayoutCreator<QWidget>(this->ui_.profileDetails)
                       .setLayoutType<QVBoxLayout>()
                       .withoutMargin();
    this->ui_.profileDetails->hide();

    // Right column: one header line above the pages.
    this->ui_.rightColumn = new QWidget(this->ui_.columns);
    this->ui_.rightColumn->setObjectName("UsercardRight");
    this->ui_.rightColumn->setMouseTracking(true);
    auto *rightLayout = new QVBoxLayout(this->ui_.rightColumn);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(0);
    this->ui_.rightMotionViewport = new UsercardMotionViewport(this->ui_.rightColumn);
    this->ui_.rightMotionViewport->setMouseTracking(true);
    this->ui_.contentTabs = new QTabWidget(this->ui_.rightMotionViewport);
    this->ui_.rightMotionViewport->setContent(this->ui_.contentTabs);
    rightLayout->addWidget(this->ui_.rightMotionViewport, 1);
    this->ui_.contentTabs->setObjectName("UsercardContent");
    this->ui_.contentTabs->setMouseTracking(true);
    this->ui_.contentTabs->setDocumentMode(true);
    this->ui_.contentTabs->setElideMode(Qt::ElideRight);
    this->ui_.contentTabs->setUsesScrollButtons(true);
    this->ui_.messagesPage = new QWidget(this->ui_.contentTabs);
    this->ui_.messagesPage->setObjectName("UsercardMessages");
    this->ui_.messagesPage->installEventFilter(this);
    this->ui_.contentTabs->addTab(this->ui_.messagesPage, tr("Сообщения"));
    this->ui_.rolesPage = new UsercardRolesPage(this->ui_.contentTabs);
    this->ui_.rolesPage->setNetworkEnabled(!this->offlinePreview_);
    this->ui_.contentTabs->addTab(this->ui_.rolesPage, uiText("Roles"));
#ifdef NOCTIS_PUBLIC_RELAY
    this->ui_.banTab = new QWidget(this->ui_.contentTabs);
    this->ui_.banTab->setObjectName("UsercardBanTab");
    auto *banLayout = new QVBoxLayout(this->ui_.banTab);
    banLayout->setContentsMargins(0, 0, 0, 0);
    auto *banPage = new PublicBanHistoryWidget(this->ui_.banTab);
    banLayout->setSpacing(0);
    banLayout->addWidget(banPage, 1);
    if (!this->offlinePreview_)
        banLayout->addWidget(chatBanVisibility().createRow(this->ui_.banTab, {10, 4, 10, 8}));
    this->ui_.banSummaryPage = banPage;
    if (!this->offlinePreview_)
    {
        banPage->setChannelLoader([this](const QString &channel, QJsonValue cursor,
                                          QObject *caller, ChannelBanTimelineReply done) {
            const auto account = getApp()->getAccounts()->twitch.getCurrent();
            const auto generation = this->banSummaryGeneration_;
            if (!account || !this->isCurrentPublicBanHistory(generation, account->getUserId()))
            {
                done(std::nullopt);
                return;
            }
            noctis::requestPublicBanHistory(this->userId_, cursor.toString(), caller,
                [this, generation, accountId = account->getUserId(), done = std::move(done)](
                    std::optional<noctis::PublicBanHistoryPage> result) {
                    if (!result || !this->isCurrentPublicBanHistory(generation, accountId))
                    {
                        done(std::nullopt);
                        return;
                    }
                    using Status = noctis::PublicBanHistoryStatus;
                    ChannelBanTimelinePage page;
                    if (!result->nextCursor.isEmpty())
                        page.next = result->nextCursor;
                    for (const auto &ban : result->rows)
                    {
                        const auto date = QDateTime::fromMSecsSinceEpoch(ban.atMs)
                                              .toString(QStringLiteral("dd.MM.yyyy HH:mm"));
                        const auto status = ban.status == Status::Unresolved ? uiText("Ban")
                            : ban.status == Status::Superseded ? uiText("Ban replaced")
                                                              : uiText("Ban lifted");
                        page.events.append({date, status, ban.lastMessage,
                                               ban.status != Status::Unresolved, ban.automod});
                    }
                    done(std::move(page));
                }, channel);
        });
    }
    QObject::connect(banPage->moreButton(), &QToolButton::clicked, this,
                     &UserInfoPopup::requestMorePublicBanHistory);
    const auto banTab = this->ui_.contentTabs->addTab(this->ui_.banTab, uiText("Bans"));
    this->ui_.contentTabs->setTabEnabled(banTab, false);
    this->banSummaryTimer_ = new QTimer(this);
    this->banSummaryTimer_->setInterval(1000);
    QObject::connect(this->banSummaryTimer_, &QTimer::timeout, this, [this] {
        this->refreshPublicBanCount();
        this->refreshPublicBanSummary();
    });

#endif
    // Pages are switched from the header line, not by a tab bar.
    this->ui_.contentTabs->tabBar()->hide();
    QObject::connect(this->ui_.contentTabs, &QTabWidget::currentChanged, this,
                     [this] {
#ifdef NOCTIS_PUBLIC_RELAY
                         this->refreshPublicBanSummary();
                         if (this->ui_.columns->orientation() == Qt::Vertical)
                             this->updateResponsiveLayout();
#endif
                         // Tabs are interactive even during badge animation;
                         // a deliberate page switch immediately resumes normal layout.
                         if (this->ui_.rightMotionViewport)
                             this->ui_.rightMotionViewport->endMotion();
                         this->updateMessagesHeader();
                         this->ui_.rolesPage->setActive(
                             this->ui_.contentTabs->currentWidget() ==
                                 this->ui_.rolesPage &&
                             !this->isKick_ && !this->isYouTube_);
                     });
    this->ui_.columns->setStretchFactor(0, 1);
    this->ui_.columns->setStretchFactor(1, 1);

    this->ui_.profileHeader = new QWidget(this->ui_.profile);
    this->ui_.profileHeader->setObjectName("UsercardProfileHeader");
    auto *hero = new QGridLayout(this->ui_.profileHeader);
    hero->setContentsMargins(0, 0, 0, 0);
    hero->setSpacing(0);
    layout->addWidget(this->ui_.profileHeader);
    // A neutral cover is styling, not a claimed profile image. A real Twitch
    // offline image, when supplied, is drawn over it.
    this->ui_.banner = new UsercardCoverLabel(this->ui_.profileHeader);
    this->ui_.banner->setObjectName("UsercardBanner");
    this->ui_.banner->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    this->ui_.banner->setAttribute(Qt::WA_TransparentForMouseEvents);
    hero->addWidget(this->ui_.banner, 0, 0, Qt::AlignTop);

    // first line
    auto *identityHost = new QWidget(this->ui_.profileHeader);
    identityHost->setObjectName("UsercardIdentity");
    this->ui_.identityHeader = identityHost;
    auto head =
        LayoutCreator<QWidget>(identityHost).setLayoutType<QVBoxLayout>();
    head->setContentsMargins(12, 30, 12, 6);
    head->setSpacing(0);
    hero->addWidget(identityHost, 0, 0);
    auto identity = head.emplace<QHBoxLayout>().withoutMargin();
    identity->setSpacing(14);
    identity->setAlignment(Qt::AlignBottom);
    {
        auto avatarBox = identity.emplace<QVBoxLayout>().withoutMargin();
        avatarBox->setAlignment(Qt::AlignBottom);
        // avatar
        auto *avatarFrame = new QWidget(this);
        auto *avatarLayout = new QGridLayout(avatarFrame);
        avatarLayout->setContentsMargins(0, 0, 0, 0);
        avatarLayout->setSpacing(0);
        avatarBox->addWidget(avatarFrame);

        auto *avatar = new UsercardAvatarButton;
        this->ui_.avatarButton = avatar;
        avatar->setEnabled(!this->offlinePreview_);
        avatar->setScaleIndependentSize(64, 64);
        avatar->setMarginEnabled(false);
        avatar->setDim(DimButton::Dim::None);
        avatarLayout->addWidget(avatar, 0, 0);
        QObject::connect(
            avatar, &Button::clicked, [this](Qt::MouseButton button) {
                if (this->isKick_)
                {
                    this->onKickProfilePictureClick(button);
                    return;
                }

                if (this->isYouTube_)
                {
                    if (button == Qt::LeftButton &&
                        !this->youtubeChannelId_.isEmpty())
                    {
                        QDesktopServices::openUrl(
                            QUrl(QStringLiteral("https://www.youtube.com/"
                                                "channel/") +
                                 this->youtubeChannelId_));
                    }
                    return;
                }

                QUrl channelURL("https://www.twitch.tv/" +
                                this->userName_.toLower());

                switch (button)
                {
                    case Qt::LeftButton: {
                        QDesktopServices::openUrl(channelURL);
                    }
                    break;

                    case Qt::RightButton: {
                        if (this->avatarUrl_.isEmpty())
                        {
                            return;
                        }
                        this->showProfilePictureContextMenu();
                    }
                    break;

                    default:;
                }
            });
        auto *bannedLabel = new QLabel(uiText("BANNED"), avatarFrame);
        bannedLabel->setAlignment(Qt::AlignCenter);
        bannedLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
        bannedLabel->setStyleSheet("QLabel { background: rgba(185, 28, 28, "
                                   "220); color: white; font-weight: 700; "
                                   "padding: 2px 6px; border-radius: 3px; }");
        bannedLabel->hide();
        avatarLayout->addWidget(bannedLabel, 0, 0,
                                Qt::AlignHCenter | Qt::AlignBottom);
        this->ui_.bannedAvatarLabel = bannedLabel;

        auto switchAv =
            details.emplace<LabelButton>(QString{}, nullptr, QSize{2, 2})
                .assign(&this->ui_.switchAvatars);
        switchAv->hide();
        QObject::connect(
            switchAv.getElement(), &LabelButton::leftClicked, [this] {
                if (!this->seventvAvatar_)
                {
                    this->ui_.switchAvatars->hide();
                    return;
                }
                this->isTwitchAvatarShown_ = !this->isTwitchAvatarShown_;
                if (this->isTwitchAvatarShown_)
                {
                    this->seventvAvatar_->stop();
                    this->ui_.avatarButton->setPixmap(this->avatarPixmap_);
                    this->ui_.switchAvatars->setText(uiText("Show 7TV"));
                }
                else
                {
                    this->ui_.avatarButton->setPixmap(
                        this->seventvAvatar_->currentPixmap());
                    this->seventvAvatar_->start();
                    this->ui_.switchAvatars->setText(uiText(u"Show ") %
                                                     this->platformName());
                }
                this->updateAvatarUrl();
            });

        auto *followButton =
            new SvgButton(followButtonSource(false), this, {4, 4});
        followButton->hide();
        this->ui_.followButton = followButton;
        QObject::connect(followButton, &Button::leftClicked, this, [this] {
            this->toggleUsercardFollow();
        });

        auto vbox = identity.emplace<QVBoxLayout>().withoutMargin();
        vbox->setSpacing(3);
        vbox->setAlignment(Qt::AlignBottom);
        {
            // items on the right
            {
                auto box = vbox.emplace<QHBoxLayout>()
                               .withoutMargin()
                               .withoutSpacing();

                PixmapButton *nameCopyButton = nullptr;
                this->ui_.nameLabel =
                    addCopyableLabel(box, uiText("Копировать имя"), &nameCopyButton,
                                     new UsercardNameLabel);
                nameCopyButton->hide();
                this->ui_.nameLabel->setObjectName("UsercardPrimaryName");
                this->ui_.nameLabel->setFontStyle(FontStyle::UiMediumBold);
                this->ui_.nameLabel->setPadding(QMargins(0, 0, 1, 0));
                this->ui_.nameLabel->setShouldElide(true);
                box->setStretch(0, 1);
                this->ui_.liveIndicator = new LiveIndicator;
                this->ui_.liveIndicator->setObjectName("UsercardWatchLive");
                this->ui_.liveIndicator->hide();
                QObject::connect(this->ui_.liveIndicator, &QToolButton::clicked,
                                 this, [this] {
                    if (!this->isUserLive_ || this->isKick_ || this->isYouTube_ ||
                        this->userName_.isEmpty())
                        return;
                    const auto url = QStringLiteral("https://www.twitch.tv/") +
                                     this->userName_.toLower();
                    if (getSettings()->openLinksIncognito && supportsIncognitoLinks())
                        openLinkIncognito(url);
                    else
                        QDesktopServices::openUrl(QUrl(url));
                });
                // addCopyableLabel adds the copy button last -> add the indicator before that
                box->insertWidget(box->count() - 1, this->ui_.liveIndicator);
                box->insertItem(box->count() - 1,
                                ScalingSpacerItem::horizontal(7));
                auto identityActions = details.emplace<QHBoxLayout>()
                                           .withoutMargin()
                                           .withoutSpacing();
                auto nameHistory =
                    identityActions
                        .emplace<LabelButton>("aka", this, QSize{4, 0})
                        .assign(&this->ui_.nameHistoryButton);
                nameHistory->setToolTip(uiText("Show name history"));
                nameHistory->hide();
                QObject::connect(nameHistory.getElement(), &Button::leftClicked,
                                 [this] {
                                     this->showNameHistoryMenu();
                                 });
                auto badges =
                    identityActions
                        .emplace<LabelButton>("badges", this, QSize{4, 0})
                        .assign(&this->ui_.badgesLabel);
                badges->setAccessibleDescription(uiText("View earned Twitch badges"));
                badges->hide();
                QObject::connect(badges.getElement(), &Button::leftClicked,
                                 [this] {
                                     this->toggleInlineBadges();
                                 });
                identityActions->addStretch(1);

                auto localizedBox = vbox.emplace<QHBoxLayout>()
                                        .withoutMargin()
                                        .withoutSpacing();

                this->ui_.localizedNameLabel =
                    addCopyableLabel(localizedBox, "Copy localized name",
                                     &this->ui_.localizedNameCopyButton);
                this->ui_.localizedNameLabel->setObjectName("UsercardLocalizedName");
                this->ui_.localizedNameLabel->setFontStyle(
                    FontStyle::UiMediumBold);
                this->ui_.localizedNameLabel->setShouldElide(true);
                localizedBox->setStretch(0, 1);

                auto palette = QPalette();
                palette.setColor(QPalette::WindowText, QColor("#aaa"));
                auto idBox = details.emplace<QHBoxLayout>()
                                 .withoutMargin()
                                 .withoutSpacing();
                this->ui_.userIDLabel = addCopyableLabel(idBox, "Copy ID");
                this->ui_.userIDLabel->setShouldElide(true);
                idBox->setStretch(0, 1);
                this->ui_.userIDLabel->setPalette(palette);

                this->ui_.localizedNameLabel->setVisible(false);
                this->ui_.localizedNameCopyButton->setVisible(false);

                // button to pin the window (only if we close automatically)
                if (this->closeAutomatically_)
                {
                    auto *pinHost = new QWidget(this->ui_.profileHeader);
                    pinHost->setObjectName("UsercardPinHost");
                    auto *pinLayout = new QHBoxLayout(pinHost);
                    pinLayout->setContentsMargins(0, 10, 10, 0);
                    pinLayout->addWidget(this->createPinButton());
                    hero->addWidget(pinHost, 0, 0,
                                    Qt::AlignRight | Qt::AlignTop);
                }

                // kept for its state/tooltip logic; offered in the ⋮ menu
                details->addWidget(followButton);

                this->ui_.actions = new QToolButton(this->ui_.profile);
                this->ui_.actions->setText(QString::fromUtf8("⋮"));
                this->ui_.actions->setObjectName("UsercardActions");
                this->ui_.actions->setAccessibleName(
                    tr("Действия с пользователем"));
                this->ui_.actions->setAutoRaise(true);
                box->addWidget(this->ui_.actions);
                QObject::connect(this->ui_.actions, &QToolButton::clicked, this,
                                 &UserInfoPopup::showActionsMenu);

                QPointer<UserInfoPopup> self(this);
                if (!this->offlinePreview_)
                {
                    this->currentUserChangedConnection_ =
                        getApp()
                            ->getAccounts()
                            ->twitch.currentUserChanged.connect([self] {
                                runInGuiThread([self] {
                                    if (!self)
                                    {
                                        return;
                                    }

                                    if (!self->isKick_ &&
                                        self->underlyingChannel_)
                                    {
                                        if (auto *twitchChannel =
                                                dynamic_cast<TwitchChannel *>(
                                                    self->underlyingChannel_
                                                        .get()))
                                        {
                                            twitchChannel
                                                ->refreshLeadModStatus();
                                            self->resetUsercardMessageLoader();
                                            self->updateLatestMessages();
                                        }
                                    }

                                    if (!self->isKick_ &&
                                        (!self->userName_.isEmpty() ||
                                         !self->userId_.isEmpty()))
                                    {
                                        self->resetUsercardInfoRows();
                                        self->updateUserData();
                                    }

                                    if (!self->isKick_ &&
                                        !self->userId_.isEmpty() &&
                                        getSettings()
                                            ->showFollowButtonInUsercard)
                                    {
                                        self->refreshFollowingStatus(true);
                                    }
                                    self->updateUsercardFollowButton();
                                    self->userStateChanged_.invoke();
                                });
                            });
                }
            }

            // Metadata spans the profile column, independently of the avatar.
            auto metadata = details.emplace<QVBoxLayout>().withoutMargin();
            metadata->setSpacing(3);
            if (getSettings()->showPronouns)
            {
                metadata.emplace<Label>(uiText(TEXT_PRONOUNS).arg(uiText(TEXT_LOADING)))
                    .assign(&this->ui_.pronounsLabel);
            }
            metadata.emplace<UsercardFactLabel>(uiText(TEXT_FOLLOWERS).arg(""))
                .assign(&this->ui_.followerCountLabel);
            metadata.emplace<UsercardFactLabel>(uiText("Messages found in channel: %1").arg(u"…"))
                .assign(&this->ui_.logMessageCountLabel);
            this->ui_.logMessageCountLabel->hide();
            metadata.emplace<UsercardFactLabel>(uiText(TEXT_CREATED).arg(""))
                .assign(&this->ui_.createdDateLabel);
            metadata.emplace<Label>("").assign(&this->ui_.lastLiveLabel);
            createUsercardColorRow(metadata, &this->ui_.userColorRow,
                                   &this->ui_.userColorSwatch,
                                   &this->ui_.userColorLabel);
            if (auto *colorRow =
                    dynamic_cast<ClickableColorRow *>(this->ui_.userColorRow))
            {
                QObject::connect(colorRow, &Button::leftClicked, this, [this] {
                    const auto color =
                        this->ui_.userColorRow->property("copy-color")
                            .toString();
                    if (color.isEmpty())
                    {
                        return;
                    }

                    crossPlatformCopy(color);
                    const auto message =
                        uiText(QString("Copied user color %1")).arg(color);
                    noctistooltip::showText(QCursor::pos(), message, this, {}, 1600);
                    if (this->channel_)
                    {
                        this->channel_->addSystemMessage(message);
                    }
                });
            }
            createUsercardPaintRow(metadata, &this->ui_.seventvPaintRow,
                                   &this->ui_.seventvPaintPixmapLabel);
            metadata.emplace<Label>("").assign(&this->ui_.statusLabel);
            metadata.emplace<Label>("").assign(&this->ui_.chatterCountLabel);
            createUsercardStatusRow(metadata, &this->ui_.followageRow,
                                    &this->ui_.followageIcon,
                                    &this->ui_.followageLabel);
            this->ui_.followageLabel->installEventFilter(
                new OpenUrlOnClick(this->ui_.followageLabel));
            createUsercardStatusRow(metadata, &this->ui_.subageRow,
                                    &this->ui_.subageIcon,
                                    &this->ui_.subageLabel);
            createUsercardStatusRow(metadata, &this->ui_.subGiftRow,
                                    &this->ui_.subGiftIcon,
                                    &this->ui_.subGiftLabel);

            auto applyPopupVisibility = [this] {
                auto *settings = getSettings();
                if (this->ui_.chatterCountLabel)
                {
                    this->ui_.chatterCountLabel->setVisible(
                        settings->showUsercardChatterCount &&
                        settings->showUserinfoPopupChatters.getValue());
                }
                if (this->ui_.lastLiveLabel)
                {
                    this->ui_.lastLiveLabel->setVisible(
                        settings->showUsercardLastLive &&
                        settings->showUserinfoPopupLastLive.getValue());
                }
                if (this->ui_.userColorRow)
                {
                    this->ui_.userColorRow->setVisible(
                        settings->showUsercardColor &&
                        settings->showUserinfoPopupColor.getValue());
                }
            };

            applyPopupVisibility();
            getSettings()->showUserinfoPopupChatters.connect(
                [applyPopupVisibility](auto) {
                    applyPopupVisibility();
                },
                this->signalHolder_, false);
            getSettings()->showUserinfoPopupLastLive.connect(
                [applyPopupVisibility](auto) {
                    applyPopupVisibility();
                },
                this->signalHolder_, false);
            getSettings()->showUserinfoPopupColor.connect(
                [applyPopupVisibility](auto) {
                    applyPopupVisibility();
                },
                this->signalHolder_, false);
        }
    }

    auto *badgesHost = new QWidget(this->ui_.profile);
    this->ui_.badgeScroll = new UsercardBadgeScroll(badgesHost);
    this->ui_.badgeStrip = new UsercardBadgeStrip(this->ui_.badgeScroll);
    auto *badgeStrip = static_cast<UsercardBadgeStrip *>(this->ui_.badgeStrip);
    auto *badgeScroll = static_cast<UsercardBadgeScroll *>(this->ui_.badgeScroll);
    badgeScroll->inventory->collapse = [badgeStrip] { badgeStrip->toggleExpansion(); };
    badgeScroll->inventory->pinForLogin = [this, pinned = false](bool active) mutable {
        if (active)
            pinned = this->ensurePinned();
        else if (pinned)
            this->togglePinned();
    };
    badgeScroll->inventory->cosmeticsChanged = [this] {
        this->refreshSeventvPaint();
        this->updateObservedBadges();
    };
    badgeScroll->inventory->changed = [this, badgeScroll] {
        // A tab click can precede the deferred fit after enlarging the
        // popup. Measure the live viewport, not the last 7TV page height.
        if (!this->badgeFitInProgress_ && !this->badgeFitApplying_)
        {
            this->ui_.profile->layout()->activate();
            this->fitBadgeViewport();
            this->scheduleExpandedBadgeFit();
        }
        else
            badgeScroll->refreshPage();
    };
    badgeStrip->onStarted = [this, badgeScroll](bool expanded) {
        badgeScroll->startMotion(expanded);
        if (expanded)
            badgeScroll->inventory->open();
        this->beginBadgeFit(expanded, badgeScroll->expansionBudget());
    };
    badgeStrip->onHeightChanged = [this, badgeScroll](qreal fraction) {
        badgeScroll->reveal(fraction);
        this->applyBadgeFit(fraction);
    };
    badgeStrip->onFinished = [this, badgeScroll](bool expanded) {
        if (!expanded)
            badgeScroll->inventory->closeCollection();
        badgeScroll->endReveal(expanded);
        this->finishBadgeFit(expanded);
    };
    this->ui_.badgeStrip->setObjectName("UsercardObservedBadges");
    this->ui_.badgeScroll->setWidget(badgeStrip);
    badgeStrip->setAutoFillBackground(false);
    badgeStrip->hide();
    auto *badgesLayout = new QHBoxLayout(badgesHost);
    badgesLayout->setContentsMargins(14, 4, 14, 8);
    badgesLayout->addWidget(this->ui_.badgeScroll);
    layout->addWidget(badgesHost);
    auto *facts = new QWidget(this->ui_.profile);
    this->ui_.profileFacts = facts;
    facts->setObjectName("UsercardFacts");
    auto *factsLayout = new QVBoxLayout(facts);
    factsLayout->setContentsMargins(14, 9, 14, 9);
    factsLayout->setSpacing(5);
    this->ui_.createdDateLabel->setVisible(
        getSettings()->showUsercardCreatedDate);
    this->ui_.followerCountLabel->setVisible(
        getSettings()->showUsercardFollowerCount);
    factsLayout->addWidget(new UsercardFactRow(
        this->ui_.createdDateLabel, UsercardFactRow::Icon::Created, facts));
    for (auto *row :
         {this->ui_.followageRow, this->ui_.subageRow, this->ui_.subGiftRow})
    {
        row->layout()->setContentsMargins(0, 0, 0, 0);
        factsLayout->addWidget(row);
    }
    factsLayout->addWidget(new UsercardFactRow(
        this->ui_.followerCountLabel, UsercardFactRow::Icon::Followers, facts));
    factsLayout->addWidget(new UsercardFactRow(
        this->ui_.logMessageCountLabel, UsercardFactRow::Icon::Messages, facts));
#ifdef NOCTIS_PUBLIC_RELAY
    auto *lastMessage = new UsercardFactLabel(QString{});
    lastMessage->setObjectName("UsercardLastMessage");
    lastMessage->setFontStyle(FontStyle::UiTabs);
    // Keep the entire timestamp on narrow cards. Normal fact-row sizing
    // measures the complete text and wraps only when the screen requires it.
    lastMessage->hide();
    factsLayout->addWidget(new UsercardFactRow(
        lastMessage, UsercardFactRow::Icon::Clock, facts));
    lastMessage->changed = [this] { this->scheduleExpandedBadgeFit(); };
    auto *lastFeed = new PublicLastMessageFeed(this, lastMessage, this->offlinePreview_,
        [this]() -> PublicLastMessageFeed::Target {
            if (this->isKick_ || this->isYouTube_ || !this->underlyingChannel_ ||
                (!this->offlinePreview_ && !this->underlyingChannel_->isTwitchChannel()))
                return {};
            return {this->userId_, this->underlyingChannel_};
        });
    this->signalHolder_.managedConnect(this->userStateChanged_,
        [lastFeed] { lastFeed->sync(); });
#endif
    for (auto [label, name] : {
             std::pair{this->ui_.createdDateLabel, "UsercardCreatedDate"},
             std::pair{this->ui_.followageLabel, "UsercardFollowage"},
             std::pair{this->ui_.subageLabel, "UsercardSubage"},
             std::pair{this->ui_.subGiftLabel, "UsercardSubGift"},
             std::pair{this->ui_.followerCountLabel, "UsercardFollowerCount"},
             std::pair{this->ui_.logMessageCountLabel, "UsercardLogMessageCount"}})
    {
        label->setFontStyle(FontStyle::UiTabs);
        label->setObjectName(QString::fromLatin1(name));
        static_cast<UsercardFactLabel *>(label)->changed =
            [this] { this->scheduleExpandedBadgeFit(); };
    }
    // The facts sit in a rounded panel instead of between two lines.
    auto *factsHost = new QWidget(this->ui_.profile);
    auto *factsHostLayout = new QVBoxLayout(factsHost);
    factsHostLayout->setContentsMargins(10, 0, 10, 8);
    factsHostLayout->addWidget(facts);
    facts->setAttribute(Qt::WA_StyledBackground, true);
    layout->addWidget(factsHost);

    auto *quick = new QWidget(this->ui_.profile);
    this->ui_.quickActions = quick;
    quick->setObjectName("UsercardQuickActions");
    auto *quickLayout = new QHBoxLayout(quick);
    // The following panel owns the gap. A trailing margin on the last
    // action row used to reserve space even with moderation hidden, pushing
    // the final Twitch row into a scrollbar when it otherwise fit.
    quickLayout->setContentsMargins(10, 0, 10, 0);
    quickLayout->setSpacing(6);
    auto addQuick = [&](const QString &objectName, const QString &text,
                        const QString &tooltip) {
        auto *button = new QToolButton(quick);
        button->setObjectName(objectName);
        button->setProperty("usercardQuickAction", true);
        button->setText(text);
        button->setAccessibleName(tooltip);
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        button->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        button->setMinimumWidth(0);
        button->setMouseTracking(true);
        button->setCursor(Qt::PointingHandCursor);
        quickLayout->addWidget(button, 1);
        return button;
    };
    this->ui_.quickWhisper = addQuick("UsercardQuickWhisper", uiText("DM"),
                                     uiText("Write a private message"));
    this->ui_.quickProfile = addQuick("UsercardQuickProfile", uiText("Profile"),
                                     uiText("Open profile in browser"));
    this->ui_.quickCopyId = addQuick("UsercardQuickCopyId", QStringLiteral("ID"),
                                    uiText("Copy user ID"));
    QObject::connect(this->ui_.quickWhisper, &QToolButton::clicked, this,
                     [this] { this->openWhisperConversation(); });
    QObject::connect(this->ui_.quickProfile, &QToolButton::clicked, this, [this] {
        if (this->offlinePreview_)
            return;
        QString url;
        if (this->isYouTube_ && !this->youtubeChannelId_.isEmpty())
            url = "https://www.youtube.com/channel/" + this->youtubeChannelId_;
        else if (!this->userId_.isEmpty() && !this->userName_.isEmpty())
            url = this->isKick_ ? QStringLiteral("https://kick.com/") +
                                     KickApi::slugify(this->userName_)
                                : QStringLiteral("https://www.twitch.tv/") +
                                     this->userName_.toLower();
        if (url.isEmpty())
            return;
        if (getSettings()->openLinksIncognito && supportsIncognitoLinks())
            openLinkIncognito(url);
        else
            QDesktopServices::openUrl(QUrl(url));
    });
    QObject::connect(this->ui_.quickCopyId, &QToolButton::clicked, this, [this] {
        const auto id = this->isYouTube_ ? this->youtubeChannelId_ : this->userId_;
        if (this->offlinePreview_ || id.isEmpty())
            return;
        crossPlatformCopy(id.startsWith("kick:") ? id.mid(5) : id);
        noctistooltip::showText(this->ui_.quickCopyId->mapToGlobal(
                               QPoint(0, this->ui_.quickCopyId->height())),
                           uiText("ID copied"), this->ui_.quickCopyId, {}, 1600);
    });
    layout->addWidget(quick);
    // Hide the gap with the action when the card switches to moderator mode.
    auto *muteRow = new QWidget(this->ui_.profile);
    muteRow->hide();
    auto *muteLayout = new QHBoxLayout(muteRow);
    muteLayout->setContentsMargins(10, 8, 10, 0);
    this->ui_.localChatMute = new QToolButton(muteRow);
    this->ui_.localChatMute->setToolButtonStyle(Qt::ToolButtonTextOnly);
    this->ui_.localChatMute->setObjectName("UsercardLocalChatMute");
    this->ui_.localChatMute->setProperty("usercardQuickAction", true);
    this->ui_.localChatMute->setCursor(Qt::PointingHandCursor);
    this->ui_.localChatMute->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    muteLayout->addWidget(this->ui_.localChatMute);
    layout->addWidget(muteRow);
    this->ui_.localChatMuteExpiry = new QTimer(this);
    this->ui_.localChatMuteExpiry->setSingleShot(true);
    QObject::connect(this->ui_.localChatMuteExpiry, &QTimer::timeout, this,
                     &UserInfoPopup::updateLocalChatMute);
    QObject::connect(this->ui_.localChatMute, &QToolButton::clicked, this, [this] {
        auto *button = this->ui_.localChatMute;
        if (!button->isVisible() || (this->split_ && this->split_->getModerationMode()))
            return;
        const auto viewer = localchatmute::viewerId();
        const auto target = this->userId_;
        const auto *twitch = dynamic_cast<const TwitchChannel *>(this->underlyingChannel_.get());
        const auto room = twitch ? twitch->roomId() : QString{};
        const auto failed = [button] {
            noctistooltip::showText(button->mapToGlobal(QPoint(0, button->height())),
                                   uiText("Could not save local mute"), button, {}, 2000);
        };
        if (button->property("locallyMuted").toBool())
        {
            if (!localchatmute::store().unmute(viewer, target, room))
                failed();
            return;
        }

        if (!twitch || !localchatmute::twitchId(room))
        {
            noctistooltip::showText(button->mapToGlobal(QPoint(0, button->height())),
                                   uiText("Waiting for the Twitch channel ID"), button, {}, 2000);
            return;
        }
        auto *popup = new QMenu(button);
        popup->setObjectName("UsercardLocalMuteMenu");
        popup->setAttribute(Qt::WA_DeleteOnClose);
        popup->setFont(getApp()->getFonts()->getFont(FontStyle::UiMedium, this->scale()));
        popup->addAction(uiText("Only in this channel"))->setEnabled(false);
        const auto stream = twitch->getCurrentStreamID();
        for (const int minutes : {5, 15, 60, 0})
        {
            auto *action = popup->addAction(minutes == 5 ? uiText("5 minutes")
                                         : minutes == 15 ? uiText("15 minutes")
                                         : minutes == 60 ? uiText("1 hour")
                                                         : uiText("Until the end of the stream"));
            if (minutes == 0)
                action->setEnabled(localchatmute::twitchId(stream));
            QObject::connect(action, &QAction::triggered, this,
                [this, viewer, target, room, stream, minutes, failed] {
                    const auto *current = dynamic_cast<const TwitchChannel *>(this->underlyingChannel_.get());
                    if (this->userId_ != target || localchatmute::viewerId() != viewer ||
                        !current || current->roomId() != room ||
                        (this->split_ && this->split_->getModerationMode()))
                        return;
                    if (minutes == 0 && current->getCurrentStreamID() != stream)
                    {
                        this->updateLocalChatMute();
                        return;
                    }
                    auto &mutes = localchatmute::store();
                    const bool saved = minutes == 0
                        ? mutes.muteUntilStreamEnd(viewer, target, room, stream)
                        : mutes.mute(viewer, target, room, minutes);
                    if (!saved)
                        failed();
                });
        }
        styleMenu(popup);
        popup->popup(button->mapToGlobal(QPoint(0, button->height())));
    });
    if (!this->offlinePreview_)
        this->signalHolder_.managedConnect(localchatmute::store().changed, [this] {
            this->updateLocalChatMute();
        });
    this->ui_.localModerationHost = new QWidget(this->ui_.profile);
    auto *moderationLayout = new QVBoxLayout(this->ui_.localModerationHost);
    moderationLayout->setContentsMargins(10, 8, 10, 8);
    layout->addWidget(this->ui_.localModerationHost);
    this->ui_.localModerationHost->hide();
    QObject::connect(this->ui_.columns, &QSplitter::splitterMoved, this,
                     [this] { this->updateQuickActionLayout(); });
    std::ignore = this->userStateChanged_.connect([this] {
        this->updateQuickActions();
        this->updateLocalChatMute();
        this->refreshTwitchLogMessageCount();
        this->maybeStartUsercardMessageAutoLoad();
    });

    // second line
    // Keep the original action widgets and all their permissions/handlers.
    // The compact menu proxies them, rather than reimplementing the actions.
    this->ui_.actionControls = new QWidget(this->ui_.profile);
    auto user = LayoutCreator<QWidget>(this->ui_.actionControls)
                    .setLayoutType<QHBoxLayout>()
                    .withoutMargin();
    {
        user->addStretch(1);

        user.emplace<QCheckBox>(uiText("Block")).assign(&this->ui_.block);
        user.emplace<QCheckBox>(uiText("Ignore highlights"))
            .assign(&this->ui_.ignoreHighlights);
        // visibility of this is updated in setData

        user.emplace<LabelButton>("&Notes", this).assign(&this->ui_.notesAdd);
        auto usercard = user.emplace<LabelButton>("&Usercard", this)
                            .assign(&this->ui_.usercardLabel);
        auto userlogs = user.emplace<LabelButton>("&Logs", this)
                            .assign(&this->ui_.userlogsLabel);
        userlogs->hide();
        auto sevenTVUser = user.emplace<LabelButton>("7TV", this)
                               .assign(&this->ui_.sevenTVUserLabel);
        sevenTVUser->setToolTip(uiText("Checking 7TV profile..."));
        sevenTVUser->setEnabled(false);
        sevenTVUser->hide();
        auto roles = user.emplace<LabelButton>("Roles", this)
                         .assign(&this->ui_.rolesLabel);
        roles->setToolTip(uiText("Manage editor and lead mod roles"));
        roles->hide();
        this->actionMenuButtons_ = {
            {{}, this->ui_.usercardLabel},
            {{}, this->ui_.userlogsLabel},
            {{}, this->ui_.notesAdd},
            {{}, this->ui_.sevenTVUserLabel},
            {{}, this->ui_.rolesLabel},
        };

        user->addStretch(1);

        auto openUsercard = [this] {
            MessagePlatform platform =
                this->isYouTube_ ? MessagePlatform::YouTube
                : this->isKick_  ? MessagePlatform::Kick
                                 : MessagePlatform::AnyOrTwitch;
            QString channelName = this->underlyingChannel_
                                      ? this->underlyingChannel_->getName()
                                      : QString();
            UserInfoPopup::openUserChannelAction(this->userName_, platform,
                                                 channelName,
                                                 this->youtubeChannelId_);
        };
        QObject::connect(usercard.getElement(), &Button::leftClicked,
                         openUsercard);
        this->registerMnemonicButton(this->ui_.usercardLabel, Qt::Key_U,
                                     openUsercard);

        auto openLogs = [this] {
            if (!this->underlyingChannel_)
            {
                return;
            }

            QUrl url("https://lurkology.com/logs");
            QUrlQuery query;
            query.addQueryItem("c", this->underlyingChannel_->getName());
            query.addQueryItem("u", this->userName_);
            url.setQuery(query);
            QDesktopServices::openUrl(url);
        };
        QObject::connect(userlogs.getElement(), &Button::leftClicked, openLogs);
        this->registerMnemonicButton(this->ui_.userlogsLabel, Qt::Key_L,
                                     openLogs);

        auto openSevenTVUser = [this] {
            if (this->seventvUserID_.isEmpty())
            {
                this->refreshSevenTVUserButtonVisibility();
                return;
            }

            QDesktopServices::openUrl(
                QUrl(SEVENTV_USER_PAGE % this->seventvUserID_));
        };
        QObject::connect(sevenTVUser.getElement(), &Button::leftClicked,
                         openSevenTVUser);
        this->registerMnemonicButton(this->ui_.sevenTVUserLabel, Qt::Key_V,
                                     openSevenTVUser);

        auto openRoleMenu = [this] {
            this->showRoleManagementMenu();
        };
        QObject::connect(roles.getElement(), &Button::leftClicked,
                         openRoleMenu);
        this->registerMnemonicButton(this->ui_.rolesLabel, Qt::Key_R,
                                     openRoleMenu);

        std::ignore = this->userStateChanged_.connect([this, roles]() mutable {
            roles->setVisible(this->canShowRoleManagementMenu());
        });
    }
    this->ui_.actionControls->hide();

    auto notesPreview = layout.emplace<MarkdownLabel>(this, QString())
                            .assign(&this->ui_.notesPreview);
    notesPreview->setVisible(false);
    notesPreview->setShouldElide(true);
    notesPreview->setWordWrap(true);
    notesPreview->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);

    // Local moderation is below the quick actions; only cross-channel
    // actions occupy the physically separate footer.
    {
        auto *strip = new QWidget(this);
        strip->setObjectName("UsercardModerationStrip");
        strip->setAttribute(Qt::WA_StyledBackground, true);
        strip->setMouseTracking(true);
        auto *stripLayout = new QHBoxLayout(strip);
        stripLayout->setContentsMargins(10, 5, 10, 5);
        auto *timeout = new TimeoutWidget(this->ui_.localModerationHost, this);
        auto *punishments = new QToolButton(this->ui_.localModerationHost);
        punishments->setText(uiText("Punishment history (Twitch)"));
        punishments->setObjectName("UsercardPunishmentHistory");
        punishments->setProperty("usercardQuickAction", true);
        punishments->setCursor(Qt::PointingHandCursor);
        punishments->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        this->ui_.punishmentHistory = punishments;
        this->ui_.localModerationHost->layout()->addWidget(punishments);
        punishments->hide();

        const auto canShowHistory = [this] {
            auto *channel = dynamic_cast<TwitchChannel *>(this->underlyingChannel_.get());
            return !this->offlinePreview_ && channel && !this->userId_.isEmpty() &&
                   this->showLocalModerationPanel() && canOpenModerationWorkspace(*channel);
        };
        QObject::connect(punishments, &QToolButton::clicked, this, [this, canShowHistory] {
            if (!canShowHistory())
                return;
            auto channel = std::dynamic_pointer_cast<TwitchChannel>(this->underlyingChannel_);
            auto *parent = this->split_ ? static_cast<QWidget *>(this->split_) :
                static_cast<QWidget *>(&getApp()->getWindows()->getMainWindow());
            showModerationWorkspaceDialog(parent, std::move(channel), this->userId_, this->userName_);
        });
        const auto updateHistoryButton = [this, punishments, canShowHistory] {
            const bool show = canShowHistory();
            if (punishments->isHidden() == show)
            {
                punishments->setVisible(show);
                this->scheduleExpandedBadgeFit();
            }
        };
        std::ignore = this->userStateChanged_.connect(updateHistoryButton);
        if (auto *module = ModeratorAutoReplies::existing())
            this->signalHolder_.managedConnect(module->changed, updateHistoryButton);
        timeout->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        stripLayout->addWidget(timeout, 1, Qt::AlignVCenter);
        this->ui_.timeoutWidget = timeout;
        this->ui_.moderationStrip = strip;
        strip->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        layers->addWidget(strip, 1, 0);
        layers->setRowStretch(0, 1);
        strip->hide();

        // We can safely ignore this signal connection since this is a private signal, and
        // we only connect once
        std::ignore =
            this->userStateChanged_.connect([this, timeout]() mutable {
                const bool moderation = this->showLocalModerationPanel();
                const bool cross = this->crossActionAvailable(false);
                timeout->setModerationVisible(moderation);
                timeout->setCrossVisible(cross);
                timeout->setActionsEnabled(moderation && this->shouldShowModerationActions(),
                                           cross && !this->userName_.isEmpty());
                timeout->setVisible(cross);
                this->setModerationStripVisible(cross);
                this->refreshUsercardModerationCounts();
                this->scheduleExpandedBadgeFit();
            });
        if (this->split_)
        {
            this->signalHolder_.managedConnect(this->split_->moderationModeChanged,
                [this] { this->userStateChanged_.invoke(); });
        }
        getSettings()->showCrossActionsInUnmoderatedChannels.connect(
            [this](bool, auto) {
                this->userStateChanged_.invoke();
            },
            this->signalHolder_, false);

        // We can safely ignore this signal connection since we own the button, and
        // the button will always be destroyed before the UserInfoPopup
        std::ignore = timeout->buttonClicked.connect(
            [this](const UsercardModerationRequest &request) {
                if (request.promptForReason)
                {
                    this->showUsercardModerationReasonPopup(request);
                    return;
                }

                this->executeUsercardModerationAction(request);
            });
        std::ignore = timeout->crossActionClicked.connect([this](bool ban) {
            this->runCrossAction(ban ? QStringLiteral("/crossban")
                                     : QStringLiteral("/crossunban"));
        });
    }

    layout->addStretch(1);

    // fourth line (last messages)
    auto logs = LayoutCreator<QWidget>(this->ui_.messagesPage)
                    .setLayoutType<QVBoxLayout>()
                    .withoutMargin();
    logs->setSpacing(0);
    {
        auto *messagesHeader = new QWidget(this->ui_.rightColumn);
        this->ui_.messagesHeader = messagesHeader;
        messagesHeader->setObjectName("UsercardMessagesHeader");
        messagesHeader->setMouseTracking(true);
        messagesHeader->installEventFilter(this);
        auto *headerLayout = new QHBoxLayout(messagesHeader);
        headerLayout->setContentsMargins(10, 6, 10, 6);
        headerLayout->setSpacing(8);
        this->ui_.messagesHeading =
            new QLabel(tr("Сообщения в текущем канале"));
        this->ui_.messagesHeading->setObjectName("UsercardMessagesHeading");
        this->ui_.messagesHeading->setTextFormat(Qt::PlainText);
        this->ui_.messagesHeading->setWordWrap(false);
        this->ui_.messagesHeading->setSizePolicy(QSizePolicy::Ignored,
                                                 QSizePolicy::Preferred);
        auto *headingGroup = new QWidget(messagesHeader);
        this->ui_.headingGroup = headingGroup;
        headingGroup->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        auto *headingLayout = new QHBoxLayout(headingGroup);
        headingLayout->setContentsMargins(0, 0, 0, 0);
        headingLayout->setSpacing(5);
        this->ui_.messagesHeading->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
        headingLayout->addWidget(this->ui_.messagesHeading);
        this->ui_.headingChannelName = new QLabel(headingGroup);
        this->ui_.headingChannelName->setObjectName("UsercardHeadingChannel");
        this->ui_.headingChannelName->setTextFormat(Qt::PlainText);
        this->ui_.headingChannelName->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        this->ui_.headingAvatar = new ChannelAvatarLabel(this->ui_.headingChannelName, headingGroup);
        headingLayout->addWidget(this->ui_.headingAvatar);
        headingLayout->addWidget(this->ui_.headingChannelName, 1);
        headerLayout->addWidget(headingGroup, 1);
        this->ui_.headingActions = new QWidget(messagesHeader);
        auto *actionsLayout = new QHBoxLayout(this->ui_.headingActions);
        actionsLayout->setContentsMargins(0, 0, 0, 0);
        actionsLayout->setSpacing(8);
        actionsLayout->addStretch(1);
        this->ui_.headingActions->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        headerLayout->addWidget(this->ui_.headingActions);
#ifdef NOCTIS_PUBLIC_RELAY
        this->ui_.bansToggle = new LabelButton(uiText("Bans"), this, QSize{2, 0});
        this->ui_.bansToggle->setObjectName("UsercardBansToggle");
        this->ui_.bansToggle->hide();
        actionsLayout->addWidget(this->ui_.bansToggle);
        QObject::connect(this->ui_.bansToggle, &Button::leftClicked, this, [this] {
            this->ui_.contentTabs->setCurrentWidget(this->ui_.banTab);
        });
#endif
        this->ui_.rolesToggle =
            new LabelButton(uiText("Roles"), this, QSize{2, 0});
        this->ui_.rolesToggle->setObjectName("UsercardRolesToggle");
        actionsLayout->addWidget(this->ui_.rolesToggle);
        QObject::connect(this->ui_.rolesToggle, &Button::leftClicked, this,
                         [this] {
                             this->ui_.contentTabs->setCurrentWidget(
                                 this->ui_.rolesPage);
                         });
        this->ui_.messagesToggle =
            new LabelButton(tr("Сообщения"), this, QSize{2, 0});
        this->ui_.messagesToggle->setObjectName("UsercardMessagesToggle");
        this->ui_.messagesToggle->setAccessibleDescription(tr("Вернуться к сообщениям"));
        this->ui_.messagesToggle->hide();
        actionsLayout->addWidget(this->ui_.messagesToggle);
        QObject::connect(this->ui_.messagesToggle, &Button::leftClicked, this,
                         [this] {
                             this->ui_.contentTabs->setCurrentWidget(
                                 this->ui_.messagesPage);
                         });
        this->ui_.historyButton =
            new LabelButton(tr("История"), this, QSize{2, 0});
        this->ui_.historyButton->setObjectName("UsercardHistory");
        this->ui_.historyButton->setAccessibleDescription(
            tr("Открыть доступную историю сообщений"));
        actionsLayout->addWidget(this->ui_.historyButton);
        QObject::connect(this->ui_.historyButton, &Button::leftClicked, this,
                         [this] {
                             this->requestMoreUsercardMessages(true);
                         });
        rightLayout->insertWidget(0, messagesHeader);
        this->ui_.noMessagesLabel = new Label(tr("В буфере сообщений нет"));
        this->ui_.noMessagesLabel->setVisible(false);
        this->ui_.noMessagesLabel->setSizePolicy(QSizePolicy::Expanding,
                                                 QSizePolicy::Expanding);

        this->ui_.latestMessages =
            new ChannelView(this, this->split_, ChannelView::Context::UserCard,
                            getSettings()->scrollbackUsercardLimit);
        this->ui_.latestMessages->setMinimumSize(0, 110);
        this->ui_.latestMessages->setSizePolicy(QSizePolicy::Expanding,
                                                QSizePolicy::Expanding);
        this->ui_.latestMessages->installEventFilter(this);
        this->ui_.latestMessages->getScrollBar().installEventFilter(this);

        this->usercardScrollConnection_ =
            std::make_unique<pajlada::Signals::ScopedConnection>(
                this->ui_.latestMessages->getScrollBar()
                    .getDesiredValueChanged()
                    .connect([this] {
                        this->maybeLoadMoreUsercardMessagesFromScroll();
                    }));

        logs->addWidget(this->ui_.noMessagesLabel);
        logs->addWidget(this->ui_.latestMessages);
        logs->setAlignment(this->ui_.noMessagesLabel, Qt::AlignHCenter);
    }

    // The masked ring does not intercept any central controls or scrolling.
    this->ui_.resizeGrip = new UsercardResizeGrip(this);
    this->ui_.resizeGrip->setObjectName("UsercardResizeGrip");
    this->ui_.resizeGrip->syncGeometry(this->scale(), shadow);

    if (!this->offlinePreview_)
    {
        this->installEvents();
    }
    this->updateUsercardStatusIcons();
    std::ignore = this->userStateChanged_.connect([this] {
        this->updatePublicHistoryButton();
#ifdef NOCTIS_PUBLIC_RELAY
        this->refreshPublicBanCount();
        this->refreshPublicBanSummary();
#endif
    });
    this->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Policy::Ignored);
    // Ellipsize metadata instead of imposing the widest name/status on both
    // columns. The full stored text remains available to the existing copy actions.
    for (auto *label : {this->ui_.nameLabel, this->ui_.localizedNameLabel,
                        this->ui_.userIDLabel, this->ui_.pronounsLabel,
                        this->ui_.followerCountLabel,
                        this->ui_.logMessageCountLabel,
                        this->ui_.createdDateLabel, this->ui_.lastLiveLabel,
                        this->ui_.userColorLabel, this->ui_.statusLabel,
                        this->ui_.chatterCountLabel, this->ui_.followageLabel,
                        this->ui_.subageLabel, this->ui_.subGiftLabel})
    {
        if (label)
        {
            label->setShouldElide(true);
        }
    }
    if (this->offlinePreview_)
    {
        this->ui_.followButton->hide();
        this->ui_.timeoutWidget->hide();
        this->ui_.latestMessages->setContextMenuPolicy(Qt::NoContextMenu);
    }
    // This is an initial size, not a fixed size. BaseWidget's
    // setScaleIndependentSize() applies fixed min/max constraints on every DPI
    // change, preventing both interactive resizing and expanding badge rows.
    this->setMinimumSize(qRound(300 * this->scale()), qRound(240 * this->scale()));
    this->resize(qRound(670 * this->scale()), qRound(370 * this->scale()));
    this->ui_.nameLabel->setOverrideScale(this->scale() * 1.6F);
    this->themeChangedEvent();
    this->updateResponsiveLayout();
    this->updateObservedBadges();
    this->updateQuickActions();
    this->updateUsercardCorners();
}

void UserInfoPopup::themeChangedEvent()
{
    BaseWindow::themeChangedEvent();

    if (this->ui_.moderationStrip)
    {
        const auto colors = usercardChrome::palette(this->theme->isLightTheme());
        this->ui_.moderationStrip->setStyleSheet(
            QStringLiteral("QWidget#UsercardModerationStrip { border-top: 1px solid %1; background: %2; }")
                .arg(colors.border, colors.profile));
    }

    if (this->ui_.profileScroll && this->ui_.contentTabs)
    {
        const bool light = this->theme->isLightTheme();
        const auto colors = usercardChrome::palette(light);
        const auto &profile = colors.profile;
        const auto &messages = colors.messages;
        const auto &foreground = colors.foreground;
        const auto &border = colors.border;
        const auto &accent = colors.accent;
        this->ui_.profileScroll->setStyleSheet(
            QString("QScrollArea#UsercardProfileScroll, QWidget#UsercardProfileViewport, "
                    "QScrollArea#SevenTVScroll, QScrollArea#UsercardBadgeScroll, QWidget#UsercardBadgeViewport { background: transparent; "
                    "border: 0; }"
                    "QScrollArea#UsercardProfileScroll QScrollBar:vertical { "
                    "background: transparent; width: 7px; margin: 2px 0; border: 0; }"
                    "QScrollArea#UsercardProfileScroll QScrollBar::handle:vertical { "
                    "background: %8; min-height: 24px; border-radius: 3px; }"
                    "QScrollArea#UsercardProfileScroll QScrollBar::handle:vertical:hover { "
                    "background: %6; }"
                    "QScrollArea#UsercardProfileScroll QScrollBar::add-line:vertical, "
                    "QScrollArea#UsercardProfileScroll QScrollBar::sub-line:vertical { height: 0; }"
                    "QScrollArea#UsercardProfileScroll QScrollBar::add-page:vertical, "
                    "QScrollArea#UsercardProfileScroll QScrollBar::sub-page:vertical { background: none; }"
                    "QWidget#UsercardInventory, QWidget#UsercardProfile { background: %1; color: %2; }"
                    "QWidget#UsercardIdentity, QWidget#UsercardProfileHeader, "
                    "QWidget#UsercardPinHost { background: transparent; }"
                    "QLabel#UsercardBanner { background: transparent; }"
                    "QWidget#UsercardFacts { background: %5; "
                    "border: 1px solid %3; border-radius: 8px; }"
                    "QWidget#UsercardFacts * { color: %2; }"
                    "QWidget#UsercardLocalModerationActions { background: %5; "
                    "border: 1px solid %3; border-radius: 8px; }"
                    "QWidget#UsercardLocalModerationActions QLabel { color: %9; background: transparent; }"
                    "QWidget#UsercardLocalModerationActions QLabel#UsercardModerationTitle { color: %6; }"
                    "QToolButton#UsercardActions { color: %2; border: 0; "
                    "padding: 2px 6px; }"
                    "QToolButton#UsercardActions:hover { background: %3; "
                    "border-radius: 3px; }"
                    "QWidget#UsercardQuickActions { background: transparent; }"
                    "QToolButton[usercardQuickAction=\"true\"] { color: %2; "
                    "background: %5; border: 1px solid %3; border-radius: 7px; "
                    "padding: 3px 4px; }"
                    "QToolButton[usercardQuickAction=\"true\"]:hover { "
                    "background: %4; border-color: %6; }"
                    "QToolButton[usercardQuickAction=\"true\"]:pressed { "
                    "background: %3; }"
                    "QToolButton[usercardQuickAction=\"true\"]:disabled { "
                    "color: %7; background: transparent; border-color: %3; }")
                .arg(profile, foreground, border, colors.cover,
                     colors.panel, accent, colors.disabled, colors.scroll, colors.muted));
        // These are custom-painted Labels rather than QLabels; give them an
        // explicit foreground palette so the card does not depend on the
        // operating system's (possibly light) default palette.
        for (auto *label : {this->ui_.createdDateLabel, this->ui_.followerCountLabel,
                            this->ui_.logMessageCountLabel,
#ifdef NOCTIS_PUBLIC_RELAY
                            dynamic_cast<Label *>(this->findChild<QWidget *>("UsercardLastMessage")),
#endif
                            this->ui_.followageLabel, this->ui_.subageLabel,
                            this->ui_.subGiftLabel})
        {
            if (!label)
                continue;
            auto palette = label->palette();
            palette.setColor(QPalette::WindowText, QColor(foreground));
            palette.setColor(QPalette::Text, QColor(foreground));
            label->setPalette(palette);
        }
        if (auto *avatar =
                dynamic_cast<UsercardAvatarButton *>(this->ui_.avatarButton))
        {
            avatar->setRingColor(QColor(profile));
        }
        this->ui_.rightColumn->setStyleSheet(
            QString(
                "QWidget#UsercardRight { background: %1; }"
                "QTabWidget#UsercardContent::pane { border: 0; background: %1; "
                "}"
                "QWidget#UsercardMessages { background: %1; }"
                "QTabBar::tab { color: %2; background: %1; padding: 4px 10px;"
                " border-bottom: 1px solid %3; }"
                "QTabBar::tab:selected { color: %4; border-bottom-color: %4; }"
                "QWidget#UsercardMessagesHeader { border-bottom: 1px solid %3; "
                "}"
                "QWidget#UsercardMessagesHeader QLabel { color: %4; }"
                "QLabel#UsercardMessagesHeading { color: %2; }")
                .arg(messages, foreground, border, accent));
        const auto font =
            getApp()->getFonts()->getFont(FontStyle::UiMedium, this->scale());
        this->ui_.contentTabs->setFont(font);
#ifdef NOCTIS_PUBLIC_RELAY
        this->ui_.banSummaryPage->updateTheme(light, this->scale());
        if (auto *toggle = this->ui_.banTab->findChild<QCheckBox *>("ChatBanBadgeHidden"))
            toggle->setFont(this->ui_.banSummaryPage->font());
#endif
        if (this->ui_.localModerationHost)
        {
            for (auto *label : this->ui_.localModerationHost->findChildren<QLabel *>())
                label->setFont(getApp()->getFonts()->getFont(
                    label->objectName() == "UsercardModerationTitle" ? FontStyle::ChatMediumBold : FontStyle::ChatMedium,
                    this->scale()));
        }
        // Use the same legible semi-bold face as the navigation tabs.
        // LabelButton synchronizes its inner label on FontChange.
        const auto headerFont = getApp()->getFonts()->getFont(
            FontStyle::UiTabs, this->scale());
        static_cast<UsercardBadgeScroll *>(this->ui_.badgeScroll)->inventory->setFont(headerFont);
        this->ui_.messagesHeading->setFont(headerFont);
        this->ui_.headingChannelName->setFont(headerFont);
        for (auto *button : {this->ui_.bansToggle, this->ui_.rolesToggle, this->ui_.messagesToggle,
                             this->ui_.historyButton})
        {
            if (button)
                button->setFont(headerFont);
        }
        this->ui_.actions->setFont(font);
        if (this->ui_.liveIndicator)
        {
            this->ui_.liveIndicator->setFont(getApp()->getFonts()->getFont(
                FontStyle::UiMediumBold, this->scale()));
            this->ui_.liveIndicator->setStyleSheet(QStringLiteral(
                "QToolButton { color: %1; background: transparent; border: 1px solid transparent;"
                " border-radius: 5px; padding: 1px 3px; }"
                "QToolButton:hover { background: %2; }"
                "QToolButton:focus { border-color: %1; }")
                .arg(light ? "#B03548" : "#FF8A96", light ? "#F5DCE0" : "#35212C"));
        }
        this->ui_.rolesPage->setScale(this->scale());
        this->updateMessagesHeader();
        this->updateProfileBanner();
        this->updateQuickActionLayout();
    }

    for (auto &&child : this->findChildren<QCheckBox *>())
    {
        child->setFont(
            getApp()->getFonts()->getFont(FontStyle::UiMedium, this->scale()));
    }

    this->updateUsercardStatusIcons();
    this->updateNamePresentation();

    if (this->seventvPaint_)
    {
        this->updateSeventvPaintPixmap();
    }
}

void UserInfoPopup::scaleChangedEvent(float scale)
{
    this->themeChangedEvent();

    if (this->ui_.nameLabel)
    {
        this->ui_.nameLabel->setOverrideScale(scale * 1.6F);
    }

    if (this->ui_.followButton != nullptr)
    {
        const int buttonSize = std::max(1, int(22 * scale));
        this->ui_.followButton->setFixedSize(buttonSize, buttonSize);
    }

    this->setMinimumSize(int(300 * scale), int(240 * scale));
    this->updateCardSizeLimit();
    if (this->ui_.resizeGrip && !this->isVisible() && !this->manualProfileSize_)
        this->resize(qRound(670 * scale), qRound(370 * scale));
    if (this->ui_.resizeGrip)
    {
        const auto shadow = this->closeAutomatically_ ? usercardChrome::shadowInset(scale) : 0;
        const auto edge = this->closeAutomatically_
            ? usercardChrome::contentInset(scale, UsercardResizeGrip::edgeBand(scale))
            : UsercardResizeGrip::edgeBand(scale);
        this->getLayoutContainer()->layout()->setContentsMargins(edge, edge, edge, edge);
        this->ui_.resizeGrip->syncGeometry(scale, shadow);
    }
    if (this->ui_.latestMessages)
    {
        this->ui_.latestMessages->setMinimumHeight(int(110 * scale));
    }
    this->updateResponsiveLayout();
    if (this->ui_.badgeStrip)
    {
        static_cast<UsercardBadgeScroll *>(this->ui_.badgeScroll)->inventory->setMetrics(
            this->ui_.badgeStrip->property("inventoryCount").toInt(), scale);
        static_cast<UsercardBadgeStrip *>(this->ui_.badgeStrip)->setBadgeScale(scale);
    }
    this->updateUsercardCorners();
}

#ifdef Q_OS_WIN
bool UserInfoPopup::nativeEvent(const QByteArray &eventType, void *message, qintptr *result)
{
    const auto *event = static_cast<MSG *>(message);
    if ((event->message == WM_SYSCOMMAND &&
         (event->wParam & 0xFFF0) == SC_MAXIMIZE) ||
        (event->message == WM_NCLBUTTONDBLCLK && event->wParam == HTCAPTION))
    {
        *result = 0;
        return true;
    }
    const bool handled = DraggablePopup::nativeEvent(eventType, message, result);
    // A delayed profile fit can start after the press. Keep the entire drag
    // in Qt instead of entering a nested Windows caption-move loop.
    if (handled && event->message == WM_NCHITTEST &&
        *result == HTCAPTION)
        *result = HTCLIENT;
    return handled;
}
#endif

void UserInfoPopup::mousePressEvent(QMouseEvent *event)
{
#ifdef Q_OS_WIN
    const bool useQtDrag = true;
#else
    const bool useQtDrag = this->badgeFitInProgress_;
#endif
    if (event->button() == Qt::LeftButton && useQtDrag)
    {
        this->cardDragOffset_ = event->globalPosition().toPoint() - this->pos();
        this->grabMouse();
        event->accept();
        return;
    }
    DraggablePopup::mousePressEvent(event);
}

void UserInfoPopup::mouseMoveEvent(QMouseEvent *event)
{
    if (this->cardDragOffset_)
    {
        if (event->buttons().testFlag(Qt::LeftButton))
        {
            const auto target = event->globalPosition().toPoint() - *this->cardDragOffset_;
            if (target != this->pos())
            {
                this->userMovedCard_ = true;
                this->move(target);
            }
        }
        else
        {
            this->finishCardDrag();
        }
        event->accept();
        return;
    }
    DraggablePopup::mouseMoveEvent(event);
}

void UserInfoPopup::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && this->cardDragOffset_)
    {
        this->finishCardDrag();
        event->accept();
        return;
    }
    DraggablePopup::mouseReleaseEvent(event);
}

void UserInfoPopup::finishCardDrag()
{
    this->cardDragOffset_.reset();
    if (QWidget::mouseGrabber() == this)
    {
        this->releaseMouse();
    }
    // Keep the pointer offset while dragging, including across screens.
    // Once released the card can be fitted within the destination work area.
    this->updateCardSizeLimit();
    if (!this->badgeFitInProgress_)
    {
        this->applyAutoFitGeometry(this->geometry());
    }
    this->scheduleExpandedBadgeFit();
}

void UserInfoPopup::applyAutoFitGeometry(const QRect &geometry)
{
    // All automatic adjustments may change size, but must not compete with
    // the pointer or undo a position the user already chose.
    if (this->cardDragOffset_)
    {
        this->resize(geometry.size());
    }
    else if (this->userMovedCard_)
    {
        // Preserve a manually chosen position while it remains valid. The
        // old unconditional resize bypassed the screen-edge correction for
        // every future expansion, even long after the drag ended.
        QRect desired(this->geometry().topLeft(), geometry.size());
        const auto available = this->availableContentGeometry();
        if (available.isValid())
        {
            desired.setSize(desired.size().boundedTo(available.size()));
            desired.moveTop(std::clamp(desired.top(), available.top(),
                std::max(available.top(), available.bottom() - desired.height() + 1)));
            desired.moveLeft(std::clamp(desired.left(), available.left(),
                std::max(available.left(), available.right() - desired.width() + 1)));
        }
        this->setGeometry(desired);
    }
    else
    {
        this->setGeometry(geometry);
    }
}

QRect UserInfoPopup::availableContentGeometry() const
{
    const auto *screen = this->screen();
    if (!screen)
    {
        return {};
    }
    // setGeometry() uses the client area on a decorated pinned card.
    const auto frame = this->frameGeometry();
    const auto content = this->geometry();
    return screen->availableGeometry().adjusted(
        std::max(0, content.left() - frame.left()),
        std::max(0, content.top() - frame.top()),
        -std::max(0, frame.right() - content.right()),
        -std::max(0, frame.bottom() - content.bottom()));
}

void UserInfoPopup::updateCardSizeLimit()
{
    const auto available = this->availableContentGeometry();
    if (this->cardDragOffset_ || !available.isValid())
    {
        return;
    }
    if (const auto *monitor = this->screen())
    {
        QObject::connect(monitor, &QScreen::availableGeometryChanged,
                         this, &UserInfoPopup::updateCardSizeLimit,
                         Qt::UniqueConnection);
    }
    // Leave room around the card so resizing cannot make it a fullscreen
    // window or cross the Windows taskbar when the card moves.
    const QSize limit(qRound(available.width() * .92),
                      qRound(available.height() * .92));
    const QSize maximum = limit.expandedTo(this->minimumSize());
    if (maximum != this->maximumSize())
    {
        this->setMaximumSize(maximum);
    }
}

void UserInfoPopup::resizeEvent(QResizeEvent *event)
{
    DraggablePopup::resizeEvent(event);
    if (!this->badgeFitApplying_)
    {
        if (this->ui_.resizeGrip && this->ui_.resizeGrip->isResizing())
            this->manualProfileSize_ = true;
        if (this->badgeFitBase_ && event->oldSize().isValid() &&
            ((this->ui_.resizeGrip && this->ui_.resizeGrip->isResizing()) ||
             ((!this->badgeFitExpectedSize_ || event->size() != *this->badgeFitExpectedSize_) &&
              (!this->badgeFitInProgress_ || event->size().width() != event->oldSize().width()))))
        {
            // A native edge resize need not go through the custom grip.
            // Remember the override before a stale scrollbar range can
            // trigger a second auto-fit back to the previous height.
            this->manualProfileSize_ = true;
            this->badgeFitBase_.reset();
            this->badgeFitInProgress_ = false;
            this->badgeFitExpectedSize_.reset();
            // The profile can still fit without its own scrollbar. Keep
            // the policy until the first manual fit has measured the grid.
            if (this->ui_.rightMotionViewport)
                this->ui_.rightMotionViewport->endMotion();
        }
        this->updateResponsiveLayout();
        this->scheduleExpandedBadgeFit();
    }
    this->updateUsercardCorners();
    if (this->ui_.resizeGrip)
        this->ui_.resizeGrip->syncGeometry(this->scale(),
            this->closeAutomatically_ ? usercardChrome::shadowInset(this->scale()) : 0);
}

void UserInfoPopup::showEvent(QShowEvent *event)
{
    DraggablePopup::showEvent(event);
#ifdef NOCTIS_PUBLIC_RELAY
    if (!this->offlinePreview_ && !this->isKick_ && !this->isYouTube_)
    {
        this->refreshPublicBanSummary();
        this->refreshPublicBanCount();
        this->banSummaryTimer_->start();
    }
#endif
    this->updateCardSizeLimit();
    if (auto *window = this->windowHandle())
    {
        QObject::connect(window, &QWindow::screenChanged,
                         this, &UserInfoPopup::updateCardSizeLimit,
                         Qt::UniqueConnection);
    }
    // Fit the real profile on the first show, then repeat after Qt has
    // delivered deferred layout requests or remote profile facts.
    if (this->getLayoutContainer()->layout())
        this->getLayoutContainer()->layout()->activate();
    this->ensureExpandedBadgeFit();
    this->scheduleExpandedBadgeFit();
}

void UserInfoPopup::hideEvent(QHideEvent *event)
{
#ifdef NOCTIS_PUBLIC_RELAY
    this->banSummaryTimer_->stop();
    this->clearPublicBanCount();
#endif
    DraggablePopup::hideEvent(event);
}

int UserInfoPopup::profileHeightWithoutBadges() const
{
    const auto *layout = this->ui_.profile->layout();
    const int natural = std::max(layout->sizeHint().height(),
        layout->totalHeightForWidth(this->ui_.profileScroll->viewport()->width()));
    return natural - this->ui_.badgeScroll->sizeHint().height();
}

void UserInfoPopup::fitBadgeViewport()
{
    auto *badgeScroll = static_cast<UsercardBadgeScroll *>(this->ui_.badgeScroll);
    if (!badgeScroll || !this->ui_.profileScroll || !this->ui_.profile)
        return;

    // Reserve room for the rest of the profile before exposing more badge rows.
    const int available = this->ui_.profileScroll->viewport()->height() -
                          this->profileHeightWithoutBadges();
    badgeScroll->setHeightBudget(std::max(0, available - 2));
    if (this->manualProfileSize_ && this->isVisible())
    {
        // Qt can test the previous minimum height before the resized grid
        // has been laid out. A momentary profile scrollbar can then wrap
        // a label, changing the measured height by another line. Keep the
        // full width only while the profile and minimum grid actually fit.
        const bool fits = this->ui_.badgeStrip->property("expanded").toBool() &&
                          badgeScroll->minimumHeight() <= available;
        this->setBadgeScrollbarSuppressed(fits);
    }
}

void UserInfoPopup::beginBadgeFit(bool expanded, int expandedBadgeHeight)
{
    auto *strip = this->ui_.badgeStrip;
    auto *scroll = this->ui_.profileScroll;
    if (!strip || !scroll || !this->ui_.profile || this->badgeFitApplying_)
        return;
    if (!expanded && !this->badgeFitBase_)
    {
        // A manual resize relinquishes native window fitting, but the
        // profile must still not be remeasured midway through collapse.
        this->badgeFitInProgress_ = true;
        return;
    }
    if (!this->badgeFitBase_)
    {
        this->badgeFitBase_ = this->geometry();
        this->badgeFitBaseProfileHeight_ = scroll->height();
    }
    this->badgeFitInProgress_ = true;
    this->ui_.profile->layout()->activate();
    const int withoutBadges = this->profileHeightWithoutBadges();
    const int minimumProfile = withoutBadges + this->ui_.badgeScroll->minimumSizeHint().height() + 2;
    bool predictedFits = false;
    if (expanded)
    {
        // A wrapped activity label adds height at the actual viewport width;
        // the width-independent minimum size alone would underestimate this.
        const int required = withoutBadges + expandedBadgeHeight + 2;
        int overhead = this->height() - scroll->viewport()->height();
        if (this->ui_.columns->orientation() == Qt::Vertical)
        {
            // Keep room for the message/punishment pane, but allow the profile
            // to take all space needed for its contents when the monitor fits it.
            const int right = this->ui_.rightColumn->minimumHeight();
            overhead = this->height() - this->ui_.columns->height() +
                       this->ui_.columns->handleWidth() + right;
        }
        const auto available = this->availableContentGeometry();
        const int cap = this->manualProfileSize_ ? this->height() :
            std::min(this->maximumHeight(), available.height());
        this->badgeFitTargetHeight_ = std::clamp(required + overhead,
            this->badgeFitBase_->height(), std::max(this->badgeFitBase_->height(), cap));
        const int profileCap = std::max(0, cap - overhead);
        this->badgeFitTargetProfileHeight_ = std::max(this->badgeFitBaseProfileHeight_,
            std::min(required, profileCap));
        predictedFits = minimumProfile <= profileCap;
    }
    else
    {
        predictedFits = minimumProfile <= this->badgeFitBaseProfileHeight_ + 2;
    }
    // Never measure a partially expanded strip against the previous frame's
    // parent layout. This endpoint remains fixed even on a quick reversal.
    static_cast<UsercardBadgeScroll *>(this->ui_.badgeScroll)->beginReveal(
        std::max(0, this->badgeFitTargetProfileHeight_ - withoutBadges - 2));
    // AsNeeded can see the transient mismatch between geometry and content
    // even when both endpoints fit. Keep the policy stable until the final
    // deferred layout has settled. Do not conceal genuinely clipped cards.
    this->setBadgeScrollbarSuppressed(predictedFits &&
        (this->badgeScrollbarSuppressed_ || !scroll->verticalScrollBar()->isVisible()));
    if (this->ui_.rightMotionViewport && this->ui_.columns->orientation() == Qt::Horizontal &&
        this->badgeFitTargetHeight_ != this->badgeFitBase_->height())
    {
        // Lay out the messages/roles pane once at the largest height, then
        // clip that real, already laid-out page while the native card grows
        // or shrinks. Never walk and reflow thousands of messages per frame.
        const int delta = expanded ? std::max(0, this->badgeFitTargetHeight_ - this->height()) : 0;
        // A short history is also "at bottom" but is painted from the
        // top. Translating it with the lower edge hides the first lines.
        bool atBottom = false;
        if (auto *messages = this->ui_.latestMessages; messages && messages->isVisible())
        {
            const auto &bar = messages->getScrollBar();
            atBottom = bar.isAtBottom() && bar.getBottom() > bar.getMinimum() &&
                       bar.getCurrentValue() > bar.getMinimum();
        }
        this->ui_.rightMotionViewport->beginMotion(this->ui_.rightMotionViewport->height() + delta, atBottom);
    }
}

void UserInfoPopup::setBadgeScrollbarSuppressed(bool suppressed)
{
    if (!this->ui_.profileScroll || this->badgeScrollbarSuppressed_ == suppressed)
        return;
    this->badgeScrollbarSuppressed_ = suppressed;
    this->ui_.profileScroll->setVerticalScrollBarPolicy(suppressed ? Qt::ScrollBarAlwaysOff
                                                                  : Qt::ScrollBarAsNeeded);
}

void UserInfoPopup::applyBadgeFit(qreal fraction)
{
    if (!this->badgeFitInProgress_ || !this->badgeFitBase_ || this->badgeFitApplying_)
        return;
    this->badgeFitApplying_ = true;
    const auto base = *this->badgeFitBase_;
    const auto available = this->availableContentGeometry();
    const int interpolated = qRound(base.height() + (this->badgeFitTargetHeight_ - base.height()) * fraction);
    const bool opening = this->ui_.badgeStrip->property("expanded").toBool();
    const int h = opening ? std::max(this->height(), interpolated) : interpolated;
    const int y = std::clamp(this->geometry().top(), available.top(), std::max(available.top(), available.bottom() - h + 1));
    const int x = std::clamp(this->geometry().left(), available.left(),
        std::max(available.left(), available.right() - this->width() + 1));
    const QRect desired(x, y, this->width(), h);
    if (desired != this->geometry())
    {
        this->badgeFitExpectedSize_ = desired.size();
        this->applyAutoFitGeometry(desired);
    }
    if (this->ui_.columns->orientation() == Qt::Vertical)
    {
        const int profileHeight = qRound(this->badgeFitBaseProfileHeight_ +
            (this->badgeFitTargetProfileHeight_ - this->badgeFitBaseProfileHeight_) * fraction);
        const int total = this->ui_.columns->height() - this->ui_.columns->handleWidth();
        const int rightMin = this->ui_.rightColumn->minimumHeight();
        const int fit = std::min(profileHeight, std::max(0, total - rightMin));
        if (this->ui_.profileScroll->height() != fit)
            this->ui_.columns->setSizes({fit, total - fit});
    }
    this->badgeFitApplying_ = false;
}

void UserInfoPopup::finishBadgeFit(bool expanded)
{
    if (this->badgeFitBase_)
    {
        // On an identity reset, we may not have started a closing animation.
        if (!expanded)
        {
            this->badgeFitInProgress_ = true;
            this->applyBadgeFit(0);
        }
        else
            this->applyBadgeFit(1);
    }
    this->badgeFitInProgress_ = false;
    if (this->ui_.rightMotionViewport)
        this->ui_.rightMotionViewport->endMotion();
    if (!expanded)
    {
        this->badgeFitBase_.reset();
        this->badgeFitExpectedSize_.reset();
    }
    if (!this->isVisible())
        this->setBadgeScrollbarSuppressed(false);
    this->fitVerticalProfile();
    this->scheduleExpandedBadgeFit();
}

void UserInfoPopup::scheduleExpandedBadgeFit()
{
    if (this->badgeFitTimer_ && !this->badgeFitInProgress_ && !this->badgeFitApplying_ &&
        this->isVisible() &&
        !this->badgeFitTimer_->isActive())
        this->badgeFitTimer_->start();
}

void UserInfoPopup::ensureExpandedBadgeFit()
{
    const bool expanded = this->badgeFitBase_ && this->ui_.badgeStrip && this->ui_.badgeStrip->property("expanded").toBool();
    if (this->badgeFitInProgress_ || this->badgeFitApplying_ || !this->ui_.profileScroll || !this->ui_.profile)
        return;
    this->fitBadgeViewport();
    if (!this->isVisible())
    {
        this->setBadgeScrollbarSuppressed(false);
        return;
    }
    if (this->manualProfileSize_)
        return;
    this->fitVerticalProfile();
    auto *scroll = this->ui_.profileScroll;
    auto *profileLayout = this->ui_.profile->layout();
    profileLayout->activate();
    int desired = std::max(profileLayout->minimumSize().height(),
        profileLayout->totalHeightForWidth(scroll->viewport()->width()));
    if (expanded)
    {
        // A late response or a tab change may add rows after opening.
        // The current clipped viewport cannot measure those rows itself.
        const auto *badges = static_cast<UsercardBadgeScroll *>(this->ui_.badgeScroll);
        desired = std::max(desired, this->profileHeightWithoutBadges() + badges->expansionBudget() + 2);
    }
    const int extra = std::max(scroll->verticalScrollBar()->maximum(), desired - scroll->viewport()->height());
    const auto available = this->availableContentGeometry();
    const int cap = std::min(this->maximumHeight(), available.height());
    if (extra <= 0 || this->height() >= cap)
    {
        this->setBadgeScrollbarSuppressed(false);
        return;
    }
    const int newHeight = std::min(cap, this->height() + extra + 2);
    const int newProfileHeight = scroll->height() + extra + 2;
    if (expanded)
    {
        this->badgeFitTargetHeight_ = newHeight;
        this->badgeFitTargetProfileHeight_ = newProfileHeight;
        this->badgeFitInProgress_ = true;
        this->applyBadgeFit(1);
        this->badgeFitInProgress_ = false;
    }
    else
    {
        this->badgeFitApplying_ = true;
        const int y = std::clamp(this->y(), available.top(), std::max(available.top(), available.bottom() - newHeight + 1));
        this->applyAutoFitGeometry(QRect(this->x(), y, this->width(), newHeight));
        if (this->ui_.columns->orientation() == Qt::Vertical)
        {
            const int total = this->ui_.columns->height() - this->ui_.columns->handleWidth();
            this->ui_.columns->setSizes({newProfileHeight, std::max(1, total - newProfileHeight)});
        }
        this->badgeFitApplying_ = false;
    }
    // Layout may have been recomputed while the fit guard suppressed the
    // rangeChanged callback. Recheck only when a resize really happened.
    this->scheduleExpandedBadgeFit();
}

void UserInfoPopup::fitVerticalProfile()
{
    if (!this->ui_.columns || this->ui_.columns->orientation() != Qt::Vertical ||
        !this->ui_.profile || this->badgeFitInProgress_)
        return;
    auto *scroll = this->ui_.profileScroll;
    auto *columns = this->ui_.columns;
    this->ui_.profile->layout()->activate();
    const auto *profileLayout = this->ui_.profile->layout();
    const int desired = std::max(profileLayout->minimumSize().height(),
        profileLayout->totalHeightForWidth(scroll->viewport()->width())) + 2;
    const int total = columns->height() - columns->handleWidth();
    const auto scale = std::max(0.75F, this->scale());
    int minimum = int(145 * scale);
#ifdef NOCTIS_PUBLIC_RELAY
    // A stacked profile can otherwise leave only the heading and a few
    // pixels for the first ban. Keep both panes usable within the same window.
    if (this->ui_.banSummaryPage &&
        (this->ui_.contentTabs->currentWidget() == this->ui_.banTab ||
         this->ui_.banSummaryPage->parentWidget() == this->ui_.messagesPage))
    {
        const int room = total - scroll->minimumHeight();
        minimum = std::max(minimum, std::min(room, qRound(200 * scale) + 110));
    }
#endif
    this->ui_.rightColumn->setMinimumHeight(minimum);
    const int right = this->ui_.rightColumn->minimumHeight();
    const int fit = std::min(desired, std::max(0, total - right));
    if (scroll->height() < fit)
        columns->setSizes({fit, total - fit});
}

void UserInfoPopup::updateUsercardCorners()
{
    if (!this->closeAutomatically_ || this->width() < 2 || this->height() < 2)
        return;
    if (!this->mask().isEmpty())
        this->clearMask();
    this->update();
}

void UserInfoPopup::drawOutline(QPainter &painter)
{
    if (!this->closeAutomatically_)
    {
        BaseWindow::drawOutline(painter);
        return;
    }
    const auto orientation = this->ui_.columns ? this->ui_.columns->orientation() : Qt::Horizontal;
    qreal partition = orientation == Qt::Horizontal ? this->width() / 2. : this->height() / 2.;
    if (this->ui_.profileScroll && this->ui_.columns)
    {
        const auto origin = this->ui_.profileScroll->mapTo(this, QPoint(0, 0));
        partition = orientation == Qt::Horizontal ? origin.x() + this->ui_.profileScroll->width()
                                                     : origin.y() + this->ui_.profileScroll->height();
        partition += this->ui_.columns->handleWidth() / 2.;
    }
    const bool light = this->theme->isLightTheme();
    const auto *footer = this->ui_.moderationStrip;
    const qreal footerTop = footer && footer->isVisibleTo(this)
        ? footer->mapTo(this, QPoint(0, 0)).y() : -1.0;
    usercardChrome::paint(painter, this->rect(), this->scale(),
                          usercardChrome::palette(light), light, orientation,
                          partition, footerTop);
}

void UserInfoPopup::updateQuickActionLayout()
{
    if (!this->ui_.quickActions || !this->ui_.profileScroll)
        return;
    const auto scale = std::max(0.75F, this->scale());
    const auto font = getApp()->getFonts()->getFont(FontStyle::ChatMedium, scale);
    const int actionHeight = int(30 * scale);
    if (auto *mute = this->ui_.localChatMute)
    {
        mute->setFont(font);
        mute->setFixedHeight(actionHeight);
    }
    if (auto *history = this->ui_.punishmentHistory)
    {
        history->setFont(font);
        history->setFixedHeight(actionHeight);
    }
    const bool light = this->theme->isLightTheme();
    const QColor color(surfaces::custom ? surfaces::custom->accent
                                        : (light ? "#67557e" : "#b4a4d5"));
    const auto iconSize = std::max(12, int(15 * scale));
    const auto dpr = this->devicePixelRatioF();
    const auto key = color.name() + QString::number(iconSize) + QString::number(dpr);
    const auto buttons = std::array{this->ui_.quickWhisper, this->ui_.quickProfile,
                                    this->ui_.quickCopyId};
    for (size_t i = 0; i < buttons.size(); ++i)
    {
        auto *button = buttons[i];
        button->setFont(font);
        button->setFixedHeight(actionHeight);
        button->setIconSize(QSize(iconSize, iconSize));
        if (button->property("quickIconKey").toString() == key)
            continue;
        QPixmap pixmap(QSize(qRound(iconSize * dpr), qRound(iconSize * dpr)));
        pixmap.setDevicePixelRatio(dpr);
        pixmap.fill(Qt::transparent);
        QPainter p(&pixmap);
        p.setRenderHint(QPainter::Antialiasing);
        p.scale(iconSize / 16.0, iconSize / 16.0);
        QPen pen(color, 1.5);
        pen.setCapStyle(Qt::RoundCap);
        pen.setJoinStyle(Qt::RoundJoin);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        if (i == 0)
        {
            p.drawRoundedRect(QRectF(2, 3.5, 12, 9), 1.6, 1.6);
            p.drawPolyline(QPolygonF{{2.8, 4.5}, {8, 8.6}, {13.2, 4.5}});
        }
        else if (i == 1)
        {
            p.drawEllipse(QPointF(6.3, 4.6), 2.6, 2.6);
            p.drawArc(QRectF(1.5, 8, 9.6, 9), 0, 180 * 16);
            p.drawPolyline(QPolygonF{{10.0, 2.0}, {14.2, 2.0}, {14.2, 6.2}});
            p.drawLine(QPointF(14.2, 2.0), QPointF(10.2, 6.0));
        }
        else
        {
            p.drawRoundedRect(QRectF(5, 5, 8.5, 9.5), 1.4, 1.4);
            p.drawPolyline(QPolygonF{{3, 11}, {2, 11}, {2, 2.5},
                                     {10.5, 2.5}, {10.5, 3.5}});
        }
        p.end();
        button->setIcon(QIcon(pixmap));
        button->setProperty("quickIconKey", key);
    }

    const auto requiredWidth = [](QToolButton *button, Qt::ToolButtonStyle display) {
        button->setToolButtonStyle(display);
        return button->sizeHint().width();
    };
    const auto visible = std::ranges::count_if(buttons, [](const auto *button) {
        return !button->isHidden();
    });
    const auto *layout = this->ui_.quickActions->layout();
    const auto margins = layout->contentsMargins();
    const int available = this->ui_.profileScroll->viewport()->width() -
        margins.left() - margins.right() - layout->spacing() * std::max(0, int(visible) - 1);
    std::array display{Qt::ToolButtonTextBesideIcon, Qt::ToolButtonTextBesideIcon,
                       Qt::ToolButtonTextBesideIcon};
    std::array<int, 3> widths{};
    int total = 0;
    for (size_t i = 0; i < buttons.size(); ++i)
    {
        if (buttons[i]->isHidden())
            continue;
        widths[i] = requiredWidth(buttons[i], display[i]);
        total += widths[i];
    }

    // Keep the full profile label, even when the smaller neighboring actions
    // need to become icons to fit the user's chosen column width.
    const auto compact = [&](size_t i, Qt::ToolButtonStyle style) {
        if (total <= available || buttons[i]->isHidden())
            return;
        total -= widths[i];
        display[i] = style;
        widths[i] = requiredWidth(buttons[i], style);
        total += widths[i];
    };
    compact(2, Qt::ToolButtonIconOnly);
    compact(0, Qt::ToolButtonIconOnly);
    compact(1, Qt::ToolButtonTextOnly);
    if (total > available && !buttons[1]->isHidden())
    {
        buttons[1]->setFont(getApp()->getFonts()->getFont(FontStyle::UiTabs, scale));
        widths[1] = requiredWidth(buttons[1], display[1]);
    }
    for (size_t i = 0; i < buttons.size(); ++i)
    {
        auto *button = buttons[i];
        button->setMinimumWidth(widths[i]);
        button->setToolTip(display[i] == Qt::ToolButtonIconOnly ? button->accessibleName() : QString{});
    }
}

void UserInfoPopup::updateQuickActions()
{
    if (!this->ui_.quickActions)
        return;
    const bool twitch = !this->isYouTube_ && !this->isKick_;
    const bool verified = !this->userId_.isEmpty() && !this->userName_.isEmpty();
    const auto current = getApp()->getAccounts()->twitch.getCurrent();
    this->ui_.quickWhisper->setVisible(twitch);
    this->ui_.quickWhisper->setEnabled(this->offlinePreview_ ||
        (verified && !current->isAnon() && current->getUserId() != this->userId_));
    this->ui_.quickProfile->setEnabled(this->offlinePreview_ ||
        (this->isYouTube_ ? !this->youtubeChannelId_.isEmpty() : verified));
    this->ui_.quickCopyId->setEnabled(this->offlinePreview_ ||
        (this->isYouTube_ ? !this->youtubeChannelId_.isEmpty() : !this->userId_.isEmpty()));
    this->updateQuickActionLayout();
}

void UserInfoPopup::openWhisperConversation()
{
    if (this->offlinePreview_ || this->isKick_ || this->isYouTube_ ||
        this->userId_.isEmpty() || this->userName_.isEmpty())
        return;
    const auto account = getApp()->getAccounts()->twitch.getCurrent();
    if (account->isAnon() || account->getUserId() == this->userId_)
        return;
    auto &window = getApp()->getWindows()->getMainWindow();
    auto &notebook = window.getNotebook();
    notebook.ensureWhispersTab();
    for (int index = 0; index < notebook.getPageCount(); ++index)
    {
        auto *page = dynamic_cast<SplitContainer *>(notebook.getPageAt(index));
        if (!page || !page->isPermanentWhispersTab())
            continue;
        for (auto *split : page->getSplits())
        {
            if (split->getChannel()->getType() != Channel::Type::TwitchWhispers)
                continue;
            const auto login = this->userName_;
            // Select the existing local DM conversation; nothing is sent.
            const bool selected = split->selectWhisperPeer(login);
            notebook.select(page);
            window.raise();
            window.activateWindow();
            split->setFocus(Qt::OtherFocusReason);
            if (!selected)
                noctistooltip::showText(split->mapToGlobal(QPoint(12, split->height() - 30)),
                    uiText("Finish the existing whisper draft before changing conversations."), split, {}, 2400);
            return;
        }
    }
}

bool UserInfoPopup::eventFilter(QObject *watched, QEvent *event)
{
#ifdef NOCTIS_PUBLIC_RELAY
    if (watched == this->ui_.messagesPage && event->type() == QEvent::Resize &&
        this->ui_.banSummaryPage)
        this->ui_.banSummaryPage->updateCompactHeight();
#endif
    if ((watched == this->ui_.messagesPage || watched == this->ui_.latestMessages) &&
        (event->type() == QEvent::Resize || event->type() == QEvent::Show))
        this->scheduleHistoryViewportFill();
    if (this->ui_.rightMotionViewport && this->ui_.rightMotionViewport->motionActive() && this->ui_.latestMessages &&
        (watched == this->ui_.latestMessages || watched == &this->ui_.latestMessages->getScrollBar()) &&
        (event->type() == QEvent::Wheel || event->type() == QEvent::MouseButtonPress))
        this->ui_.rightMotionViewport->endMotion();
    if (watched == this->ui_.messagesHeader && event->type() == QEvent::Resize &&
        static_cast<QResizeEvent *>(event)->size().width() != static_cast<QResizeEvent *>(event)->oldSize().width())
        this->updateMessagesHeadingLayout();
    if (this->ui_.profileScroll &&
        watched == this->ui_.profileScroll->viewport() &&
        event->type() == QEvent::Resize)
    {
        const auto *resize = static_cast<QResizeEvent *>(event);
        if (resize->size().width() != resize->oldSize().width())
            this->updateQuickActionLayout();
        // Update the grid before QScrollArea decides whether the *profile*
        // needs a scrollbar. A delayed fit would change the column width
        // briefly at each row boundary and reflow the entire card.
        if (resize->size().height() != resize->oldSize().height() &&
            !this->badgeFitApplying_ && !this->badgeFitInProgress_ &&
            this->ui_.badgeStrip && this->ui_.badgeStrip->property("expanded").toBool())
            this->fitBadgeViewport();
        this->scheduleExpandedBadgeFit();
    }
    if (this->ui_.latestMessages &&
        (watched == this->ui_.latestMessages ||
         watched == &this->ui_.latestMessages->getScrollBar()) &&
        event->type() == QEvent::Wheel &&
        static_cast<QWheelEvent *>(event)->angleDelta().y() > 0)
    {
        // A deliberate up-scroll may request more even when the viewport is full.
        const auto generation = this->usercardMessagesRequestGeneration_;
        QTimer::singleShot(0, this, [this, generation] {
            if (generation != this->usercardMessagesRequestGeneration_)
            {
                return;
            }
            auto &scrollbar = this->ui_.latestMessages->getScrollBar();
            if (scrollbar.getDesiredValue() <=
                scrollbar.getMinimum() +
                    usercardMessagePreloadDistance(scrollbar))
            {
                this->requestPublicHistory(HistoryRequest::Manual);
            }
        });
    }
    return DraggablePopup::eventFilter(watched, event);
}

void UserInfoPopup::updateResponsiveLayout()
{
    if (!this->ui_.columns || !this->ui_.profileScroll)
    {
        return;
    }
    const auto scale = std::max(0.75F, this->scale());
    if (this->ui_.identityHeader)
    {
        this->ui_.identityHeader->layout()->setContentsMargins(
            int(12 * scale), int(30 * scale), int(12 * scale), int(6 * scale));
    }
    if (this->ui_.profileFacts)
    {
        this->ui_.profileFacts->layout()->setContentsMargins(
            int(14 * scale), int(9 * scale), int(14 * scale), int(9 * scale));
        this->ui_.profileFacts->layout()->setSpacing(int(5 * scale));
        for (auto *child : this->ui_.profileFacts->children())
        {
            if (auto *row = dynamic_cast<UsercardFactRow *>(child))
            {
                row->setScale(scale);
            }
        }
        // status icons are 15 px boxes: indent their text like the fact rows
        for (auto *row : {this->ui_.followageRow, this->ui_.subageRow,
                          this->ui_.subGiftRow})
        {
            if (row)
            {
                row->layout()->setSpacing(int(7 * scale));
            }
        }
    }
    const bool narrow = this->getLayoutContainer()->width() < int(520 * scale);
    const auto orientation = narrow ? Qt::Vertical : Qt::Horizontal;
    const bool orientationChanged =
        this->ui_.columns->orientation() != orientation;
    this->ui_.columns->setOrientation(orientation);
    this->ui_.columns->setHandleWidth(std::max(1, int(2 * scale)));
    this->ui_.profileScroll->setMinimumWidth(narrow ? 0 : int(195 * scale));
    this->ui_.profileScroll->setMinimumHeight(int(125 * scale));
    this->ui_.profileScroll->setMaximumHeight(QWIDGETSIZE_MAX);
    this->ui_.rightColumn->setMinimumWidth(narrow ? 0 : int(195 * scale));
    // Chat stays scrollable when the stacked profile needs more room.
    if (!narrow)
        this->ui_.rightColumn->setMinimumHeight(0);
    // Keep the columns equal until the user drags the handle.
    if (orientationChanged || (!narrow && !this->columnsBalanced_))
    {
        this->ui_.columns->setSizes(narrow ? QList<int>{2, 3}
                                           : QList<int>{1, 1});
        this->columnsBalanced_ = !narrow && this->ui_.columns->width() > 0;
    }
    this->updateQuickActionLayout();
    this->updateProfileBanner();
    this->fitVerticalProfile();
}

void UserInfoPopup::setMessagesHeading(const QString &channel)
{
    this->headingChannel_ = channel;
    if (this->headingChannel_.startsWith(u'#'))
        this->headingChannel_.remove(0, 1);
    this->updateMessagesHeader();
}

void UserInfoPopup::updateMessagesHeader()
{
    if (!this->ui_.messagesHeading || !this->ui_.contentTabs)
    {
        return;
    }
    const bool onRoles =
        this->ui_.contentTabs->currentWidget() == this->ui_.rolesPage;
#ifdef NOCTIS_PUBLIC_RELAY
    const bool onBans =
        this->ui_.contentTabs->currentWidget() == this->ui_.banTab;
#else
    constexpr bool onBans = false;
#endif
    const bool twitchRolesAvailable = !this->isKick_ && !this->isYouTube_;
    const bool light = this->theme && this->theme->isLightTheme();
    const QString muted = surfaces::custom ? surfaces::custom->muted
                                          : (light ? "#6b6577" : "#a19dad");
    const QString channel = surfaces::custom ? surfaces::custom->foreground
                                            : (light ? "#3d2a6b" : "#ddd3f7");
    if (onRoles || onBans)
    {
        this->ui_.messagesHeading->setText(
            onBans ? uiText("Bans") : uiText("Roles on Twitch"));
        this->ui_.headingAvatar->setChannel({});
        this->ui_.headingChannelName->hide();
    }
    else
    {
        this->ui_.messagesHeading->setText(tr("Сообщения в чате"));
        this->ui_.headingChannelName->setText(this->headingChannel_);
        this->ui_.headingChannelName->setStyleSheet(QStringLiteral("color: %1; background: transparent;").arg(channel));
        this->ui_.headingChannelName->setVisible(!this->headingChannel_.isEmpty());
        this->ui_.headingAvatar->setChannel(this->headingChannel_, !this->offlinePreview_ && !this->isYouTube_, this->isKick_);
    }
    if (this->ui_.messagesToggle)
    {
        this->ui_.messagesToggle->setVisible(onRoles || onBans);
    }
#ifdef NOCTIS_PUBLIC_RELAY
    if (this->ui_.bansToggle)
    {
        const auto banPage = this->ui_.contentTabs->indexOf(this->ui_.banTab);
        this->ui_.bansToggle->setVisible(twitchRolesAvailable && !onBans &&
                                        this->ui_.contentTabs->isTabEnabled(banPage));
    }
#endif
    if (this->ui_.rolesToggle)
    {
        this->ui_.rolesToggle->setVisible(twitchRolesAvailable && !onRoles);
    }
    if (this->ui_.historyButton)
    {
        this->ui_.historyButton->setVisible(!onRoles && !onBans);
    }
    this->ui_.messagesHeading->setStyleSheet(QStringLiteral("color: %1; background: transparent;").arg(muted));
    this->updateMessagesHeadingLayout();
}

void UserInfoPopup::updateMessagesHeadingLayout()
{
    if (!this->ui_.messagesHeader || !this->ui_.headingGroup || !this->ui_.headingActions ||
        !this->ui_.messagesHeading || !this->ui_.headingChannelName || !this->ui_.headingAvatar)
        return;
    auto *outer = static_cast<QBoxLayout *>(this->ui_.messagesHeader->layout());
    auto *heading = this->ui_.messagesHeading;
    auto *channel = this->ui_.headingChannelName;
    const bool showChannel = !channel->isHidden() && !this->headingChannel_.isEmpty();
    const auto margins = outer->contentsMargins();
    const int width = this->ui_.messagesHeader->width() - margins.left() - margins.right();
    if (width <= 0)
        return;
    const int actions = this->ui_.headingActions->layout()->sizeHint().width();
    const int gap = this->ui_.headingGroup->layout()->spacing();
    const int iconWidth = showChannel ? this->ui_.headingAvatar->width() + gap : 0;
    const auto channelMetrics = QFontMetrics(channel->font());
    const int identity = showChannel ? channelMetrics.horizontalAdvance(this->headingChannel_) + iconWidth + 3 : 0;
    const auto headingMetrics = QFontMetrics(heading->font());
    const bool roles = this->ui_.contentTabs->currentWidget() == this->ui_.rolesPage;
#ifdef NOCTIS_PUBLIC_RELAY
    const bool bans = this->ui_.contentTabs->currentWidget() == this->ui_.banTab;
#else
    constexpr bool bans = false;
#endif
    const auto full = bans
        ? (this->publicBanCount_
               ? uiText("Total bans: %1").arg(localizeNumbers(*this->publicBanCount_))
               : uiText("Bans"))
        : roles ? uiText("Roles on Twitch") : tr("Сообщения в чате");
    const auto compact = bans ? full : roles ? uiText("Roles") : tr("Чат");
    const int minimumTitle = showChannel ? identity : headingMetrics.horizontalAdvance(compact) + 3;
    const bool stack = actions > 0 && width < minimumTitle + actions + outer->spacing();
    const auto direction = stack ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight;
    if (outer->direction() != direction)
        outer->setDirection(direction);
    const int available = std::max(0, width - (stack || actions == 0 ? 0 : actions + outer->spacing()));
    const int prefixRoom = available - identity - (showChannel ? gap : 0);
    QString prefix = full;
    if (headingMetrics.horizontalAdvance(full) + 3 > prefixRoom)
        prefix = compact;
    if (showChannel && headingMetrics.horizontalAdvance(prefix) + 3 > prefixRoom)
        prefix.clear();
    if (heading->text() != prefix)
        heading->setText(prefix);
    heading->setVisible(!prefix.isEmpty());
    if (showChannel)
    {
        const int nameAvailable = std::max(0, available - iconWidth -
            (prefix.isEmpty() ? 0 : headingMetrics.horizontalAdvance(prefix) + gap + 4));
        const auto shown = channelMetrics.elidedText(this->headingChannel_, Qt::ElideRight, nameAvailable);
        if (channel->text() != shown)
            channel->setText(shown);
        channel->setAccessibleName(this->headingChannel_);
    }
}

void UserInfoPopup::updateLocalChatMute()
{
    this->ui_.localChatMuteExpiry->stop();
    const auto now = QDateTime::currentMSecsSinceEpoch();
    const auto *twitch = dynamic_cast<const TwitchChannel *>(this->underlyingChannel_.get());
    const auto room = twitch ? twitch->roomId() : QString{};
    localchatmute::Interval active;
    bool everywhere = false;
    auto *button = this->ui_.localChatMute;
    const bool available = twitch && !this->offlinePreview_ && !this->isKick_ && !this->isYouTube_ &&
        localchatmute::showCardAction(this->split_ && this->split_->getModerationMode(),
                                      localchatmute::viewerId(), this->userId_);
    auto *muteRow = button->parentWidget();
    if (muteRow->isHidden() == available)
        this->scheduleExpandedBadgeFit();
    if (!available)
    {
        if (auto *popup = button->findChild<QMenu *>("UsercardLocalMuteMenu"))
            popup->close();
        muteRow->hide();
        return;
    }
    const auto viewer = localchatmute::viewerId();
    const auto &mutes = localchatmute::store();
    active = mutes.interval(viewer, this->userId_, {});
    everywhere = active.active(now);
    if (!everywhere && !room.isEmpty())
        active = mutes.interval(viewer, this->userId_, room);
    const bool muted = active.streamId.isEmpty() ? active.active(now)
        : twitch && active.active(now, twitch->getCurrentStreamID());
    button->setProperty("locallyMuted", muted);
    if (muted && !active.streamId.isEmpty())
        button->setText(uiText("Hidden until stream ends · Show"));
    else if (muted)
    {
        const auto time = QDateTime::fromMSecsSinceEpoch(active.until).time().toString("HH:mm");
        this->ui_.localChatMute->setText(uiText(everywhere ? "Hidden everywhere until %1 · Show"
                                                         : "Hidden until %1 · Show").arg(time));
        this->ui_.localChatMuteExpiry->start(int(std::clamp<qint64>(active.until - now, 1, 3'600'000)));
    }
    else
    {
        button->setText(uiText("Temporary mute for me"));
    }
    muteRow->show();
}

void UserInfoPopup::showActionsMenu()
{
    auto *menu = new QMenu(this);
    menu->setObjectName("UsercardActionsMenu");
    menu->setAttribute(Qt::WA_DeleteOnClose);
    const auto menuFont = getApp()->getFonts()->getFont(FontStyle::UiMedium,
                                                        this->scale());
    menu->setFont(menuFont);
    const auto addButton = [this](QMenu *target, Button *button,
                                  const QString &caption) {
        // Only the hidden controls' own visibility reflects permissions.
        // The synthetic preview uses inert placeholders for visual QA.
        if (this->offlinePreview_)
        {
            target->addAction(caption)->setEnabled(false);
            return;
        }
        if (!button || button->isHidden())
        {
            return;
        }
        auto *action = target->addAction(caption);
        action->setEnabled(button->enabled());
        QObject::connect(action, &QAction::triggered, this,
                         [button = QPointer<Button>(button)] {
            if (button && button->enabled() && !button->isHidden())
            {
                Q_EMIT button->leftClicked();
                Q_EMIT button->clicked(Qt::LeftButton);
            }
        });
    };

    // The card already has the profile link, copy-ID button, copyable name,
    // badges and roles tab. No second copy of those controls in this menu.
    addButton(menu, this->ui_.nameHistoryButton, tr("История имён"));
    addButton(menu, this->ui_.userlogsLabel, uiText("Logs"));
    addButton(menu, this->ui_.notesAdd, uiText("Notes"));

    auto *management = new QMenu(tr("Действия с пользователем"), menu);
    management->setObjectName("UsercardManagementMenu");
    management->setFont(menuFont);
    if (this->offlinePreview_)
    {
        for (const auto &caption : {uiText("Block"), uiText("Ignore highlights")})
        {
            management->addAction(caption)->setEnabled(false);
        }
    }
    else
    {
        for (auto *checkbox : {this->ui_.block, this->ui_.ignoreHighlights})
        {
            if (checkbox->isHidden())
            {
                continue;
            }
            auto *action = management->addAction(checkbox->text());
            action->setCheckable(true);
            action->setChecked(checkbox->isChecked());
            action->setEnabled(checkbox->isEnabled());
            QObject::connect(action, &QAction::triggered, checkbox,
                             [checkbox](bool checked) {
                                 checkbox->setChecked(checked);
                             });
        }
        if (this->ui_.followButton && !this->ui_.followButton->isHidden())
        {
            const bool following =
                this->isFollowingStatusKnown() && this->isFollowing();
            auto *follow = management->addAction(
                following ? tr("Перестать отслеживать") : tr("Отслеживать"));
            follow->setEnabled(this->ui_.followButton->enabled());
            QObject::connect(follow, &QAction::triggered, this, [this] {
                this->toggleUsercardFollow();
            });
        }
        // Only role management entries from the old action list; do not
        // repeat ordinary profile, log, note or service actions here.
        for (const auto &[caption, button] : this->actionMenuButtons_)
        {
            if (button == this->ui_.rolesLabel)
            {
                addButton(management, button, uiText("Roles"));
            }
            else if (!caption.isEmpty())
            {
                addButton(management, button, caption);
            }
        }
    }
    if (!management->isEmpty())
    {
        if (!menu->isEmpty())
        {
            menu->addSeparator();
        }
        menu->addMenu(management);
    }
    else
        management->deleteLater();

    // Rarely used profile metadata and external services sit behind one
    // compact menu instead of competing with the usual actions.
    auto *extras = new QMenu(uiText("Advanced"), menu);
    extras->setObjectName("UsercardExtrasMenu");
    extras->setFont(menuFont);
    this->showProfileDetails(extras);
    if (this->offlinePreview_ ||
        (!this->isKick_ && !this->isYouTube_ && !this->userName_.isEmpty()))
    {
        if (!extras->isEmpty())
        {
            extras->addSeparator();
        }
        auto addLink = [this, extras](const QString &caption, const QUrl &url) {
            auto *action = extras->addAction(caption);
            action->setEnabled(!this->offlinePreview_);
            if (!this->offlinePreview_)
            {
                QObject::connect(action, &QAction::triggered, extras,
                                 [url] { QDesktopServices::openUrl(url); });
            }
        };
        addLink(QStringLiteral("ChatVault"),
                QUrl(chatVaultTwitchChannelUrl(this->userName_)));
        addLink(QStringLiteral("Lurkology"),
                QUrl(lurkologyTwitchProfileUrl(this->userName_)));
        addButton(extras, this->ui_.sevenTVUserLabel, uiText("7TV"));
    }
    else if (!this->isYouTube_)
    {
        addButton(extras, this->ui_.sevenTVUserLabel, uiText("7TV"));
    }
    if (!this->offlinePreview_ && this->ui_.switchAvatars &&
        !this->ui_.switchAvatars->isHidden())
    {
        addButton(extras, this->ui_.switchAvatars,
                  this->ui_.switchAvatars->text());
    }
    if (!extras->isEmpty())
    {
        menu->addMenu(extras);
    }
    else
        extras->deleteLater();

    styleMenu(menu);
    menu->popup(
        this->ui_.actions->mapToGlobal(QPoint(0, this->ui_.actions->height())));
}

void UserInfoPopup::showProfileDetails(QMenu *menu)
{
    auto *details = new QMenu(tr("Сведения о профиле"), menu);
    details->setFont(menu->font());
    for (auto *label : {this->ui_.pronounsLabel,
                        this->ui_.lastLiveLabel, this->ui_.statusLabel,
                        this->ui_.chatterCountLabel, this->ui_.userColorLabel})
    {
        if (!label || label->getText().isEmpty())
        {
            continue;
        }
        auto *action = details->addAction(label->getText());
        action->setEnabled(!this->offlinePreview_);
        action->setToolTip(tr("Нажмите, чтобы скопировать"));
        const auto copy = label->property("copy-text").toString();
        QObject::connect(action, &QAction::triggered, this,
                         [text = copy.isEmpty() ? label->getText() : copy] {
                             crossPlatformCopy(text);
                         });
    }
    if (this->seventvPaint_)
    {
        auto *action = details->addAction(
            tr("7TV-пейнт: %1").arg(this->seventvPaint_->name));
        action->setEnabled(!this->offlinePreview_);
        QObject::connect(action, &QAction::triggered, this,
                         [id = this->seventvPaint_->id] {
                             crossPlatformCopy(id);
                         });
    }
    if (!details->isEmpty())
    {
        menu->addMenu(details);
    }
    else
        details->deleteLater();
}

void UserInfoPopup::updateNamePresentation()
{
    auto *name = dynamic_cast<UsercardNameLabel *>(this->ui_.nameLabel);
    if (!name)
    {
        return;
    }
    auto color = this->palette().color(QPalette::WindowText);
    if (this->ui_.userColorRow)
    {
        const QColor actual(
            this->ui_.userColorRow->property("swatch-color").toString());
        if (actual.isValid())
        {
            color = actual;
        }
    }
    name->setPaint(this->seventvPaint_, color);
}

void UserInfoPopup::setOfflinePreviewData(const UserInfoPreviewData &data)
{
    // Deliberately separate from setData(): no Helix, IVR, 7TV, account lookup,
    // follow-state query or public-history request is started by this method.
    if (!this->offlinePreview_)
    {
        return;
    }
#ifdef NOCTIS_PUBLIC_RELAY
    this->clearPublicBanCount();
#endif
    ++this->userDataRequestGeneration_;
    ++this->usercardMessagesRequestGeneration_;
    this->earnedBadges_.clear();
    static_cast<UsercardBadgeStrip *>(this->ui_.badgeStrip)->resetExpansion();
    this->earnedBadgesReady_ = false;
    this->earnedBadgesError_.clear();
    this->userId_ = data.userId;
    this->userName_ = data.login;
    if (this->ui_.contentTabs->currentWidget() != this->ui_.messagesPage)
    {
        this->ui_.contentTabs->setCurrentWidget(this->ui_.messagesPage);
    }
    this->ui_.rolesPage->setTarget(data.userId, data.login);
    this->historyProfileDisplayName_ = data.displayName;
    this->loginHint_ = data.login;
    if (this->ui_.userColorRow)
    {
        this->ui_.userColorRow->setProperty(
            "swatch-color",
            data.chatColor.isEmpty() ? QVariant() : QVariant(data.chatColor));
    }
    this->offlinePublicHistoryAllowed_ = data.allowPublicHistory;
    this->offlineHistoryAutoFill_ = data.allowPublicHistory && data.autoFillHistory;
    this->resetPublicHistory();
    this->underlyingChannel_ = data.messages;
    this->channel_ = data.messages;
    setTwitchUsercardName(*this->ui_.nameLabel, *this->ui_.localizedNameLabel,
                         *this->ui_.localizedNameCopyButton, data.login,
                         data.displayName);
    this->ui_.userIDLabel->setText(uiText(TEXT_USER_ID) % data.userId);
    this->ui_.userIDLabel->setProperty("copy-text", data.userId);
    this->ui_.createdDateLabel->setText(data.createdText);
    this->ui_.followerCountLabel->setText(data.followersText);
    if (this->ui_.pronounsLabel)
    {
        this->ui_.pronounsLabel->setText(data.pronouns);
    }
    this->ui_.lastLiveLabel->hide();
    this->ui_.statusLabel->hide();
    this->ui_.chatterCountLabel->hide();
    this->setUsercardFollowage(std::nullopt);
    this->ui_.subageLabel->setText(tr("Подписка была — 1 месяц · тестовые данные"));
    this->ui_.subageRow->setVisible(true);
    this->ui_.subageIcon->setVisible(true);
    this->updateUsercardStatusIcons();
    this->ui_.subGiftRow->hide();
    this->ui_.userColorRow->hide();
    this->ui_.seventvPaintRow->hide();
    this->ui_.nameHistoryButton->hide();
    this->ui_.notesPreview->hide();
    this->ui_.badgesLabel->setVisible(true);
    this->ui_.badgesLabel->setEnabled(false);
    this->ui_.badgesLabel->setAccessibleDescription(
        tr("Badge lookup is disabled in offline preview"));
    this->ui_.followButton->hide();
    this->ui_.timeoutWidget->hide();
    this->ui_.badgeStrip->hide();
    this->ui_.avatarButton->setPixmap(data.avatar);
    this->earnedBadges_ = data.earnedBadges;
    this->earnedBadgesReady_ = !data.earnedBadges.empty();
    this->updateObservedBadges();
    this->updateQuickActions();
    this->bannerPixmap_ = data.banner;
    this->updateProfileBanner();
    this->usercardMessagesChannel_ =
        data.sourceMessages
            ? filterMessages(data.login, data.userId, data.sourceMessages)
            : data.messages;
    const auto visibleMessages = this->usercardMessagesChannel_;
    this->ui_.latestMessages->setChannel(visibleMessages ? visibleMessages
                                                         : Channel::getEmpty());
    this->ui_.latestMessages->setSourceChannel(
        data.messages ? data.messages : Channel::getEmpty());
    const bool hasMessages = visibleMessages && visibleMessages->hasMessages();
    this->ui_.latestMessages->setVisible(hasMessages);
    this->ui_.noMessagesLabel->setText(
        tr("В загруженном буфере канала сообщений нет"));
    this->ui_.noMessagesLabel->setVisible(!hasMessages);
    const auto channelName =
        data.messages ? data.messages->getName() : QString();
    this->setMessagesHeading(channelName);
    this->setWindowTitle(tr("%1 — offline usercard preview").arg(data.login));
#ifdef NOCTIS_PUBLIC_RELAY
    if (auto *feed = dynamic_cast<PublicLastMessageFeed *>(
            this->ui_.profileFacts->findChild<QObject *>("UsercardLastMessageFeed")))
        feed->sync();
#endif
    this->scheduleHistoryViewportFill();
    this->updatePublicHistoryButton();
}

void UserInfoPopup::loadProfileBanner(const QString &url)
{
    if (this->offlinePreview_ || url == this->bannerUrl_)
    {
        return;
    }
    this->bannerUrl_ = url;
    this->bannerPixmap_ = {};
    this->updateProfileBanner();
    if (getApp()->getStreamerMode()->isEnabled() &&
        getSettings()->streamerModeHideUsercardAvatars)
    {
        return;
    }
    const QUrl imageUrl(url);
    if (url.isEmpty() || imageUrl.scheme() != u"https")
    {
        return;
    }
    const auto generation = this->userDataRequestGeneration_;
    NetworkRequest(imageUrl)
        .caller(this)
        .timeout(8000)
        .cache()
        .onSuccess([this, generation, url](const NetworkResult &result) {
            if (generation != this->userDataRequestGeneration_ ||
                url != this->bannerUrl_ ||
                result.getData().size() > 4 * 1024 * 1024)
            {
                return;
            }
            QBuffer buffer;
            buffer.setData(result.getData());
            buffer.open(QIODevice::ReadOnly);
            QImageReader reader(&buffer);
            const auto dimensions = reader.size();
            if (!dimensions.isValid() || dimensions.width() > 8192 ||
                dimensions.height() > 4096 ||
                qint64(dimensions.width()) * dimensions.height() > 16'000'000)
            {
                return;
            }
            const auto image = reader.read();
            if (!image.isNull())
            {
                this->bannerPixmap_ = QPixmap::fromImage(image);
                this->updateProfileBanner();
            }
        })
        .execute();
}

void UserInfoPopup::updateProfileBanner()
{
    if (!this->ui_.banner)
    {
        return;
    }
    this->ui_.banner->setFixedHeight(std::max(1, int(62 * this->scale())));
    this->ui_.banner->show();
    static_cast<UsercardCoverLabel *>(this->ui_.banner)->setCover(this->bannerPixmap_, this->scale(),
        usercardChrome::palette(this->theme->isLightTheme()));
}

void UserInfoPopup::updateObservedBadges()
{
    auto *strip = static_cast<UsercardBadgeStrip *>(this->ui_.badgeStrip);
    if (!strip)
    {
        return;
    }
    std::vector<EmotePtr> badges;
    QSet<QString> seen;
    auto append = [&](const EmotePtr &emote) {
        if (!emote)
        {
            return;
        }
        const auto imageKey = emote->images.getImage1()->url().string;
        const auto key = imageKey.isEmpty() ? emote->id.string : imageKey;
        if (!key.isEmpty() && seen.contains(key))
        {
            return;
        }
        seen.insert(key);
        badges.push_back(emote);
    };
    for (const auto &emote : this->earnedBadges_)
    {
        append(emote);
    }
    if (!this->offlinePreview_ && this->underlyingChannel_ && !this->isKick_ &&
        !this->isYouTube_ && !this->userId_.isEmpty())
    {
        MessagePtr latest;
        for (const auto &message :
             this->underlyingChannel_->getUserHistory(this->userId_, Channel::HistorySelection::Author))
        {
            if (message->userID == this->userId_ &&
                !message->twitchBadges.empty())
            {
                latest = message;
            }
        }
        if (latest)
        {
            auto *channel =
                dynamic_cast<TwitchChannel *>(this->underlyingChannel_.get());
            for (const auto &badge : latest->twitchBadges)
            {
                auto emote =
                    channel ? channel->twitchBadge(badge.key_, badge.value_)
                            : std::optional<EmotePtr>{};
                if (!emote)
                {
                    emote = getApp()->getTwitchBadges()->badge(badge.key_,
                                                               badge.value_);
                }
                if (emote && *emote)
                {
                    append(*emote);
                }
            }
        }
    }
    auto *inventory = static_cast<UsercardBadgeScroll *>(this->ui_.badgeScroll)->inventory;
    const bool twitch = !this->isKick_ && !this->isYouTube_ && !this->userId_.isEmpty();
    const auto &name = this->ui_.nameLabel->getText();
    inventory->setIdentity(twitch ? this->userId_ : QString(),
                           name.isEmpty() ? this->userName_ : name,
                           this->offlinePreview_);
    // IRC only knows the badges worn on a message, never the collection size.
    const int count = !twitch || this->offlinePreview_ || this->earnedBadgesReady_
                          ? int(badges.size())
                          : this->earnedBadgesError_.isEmpty() ? -1 : -2;
    strip->setProperty("inventoryCount", count);
    inventory->setMetrics(count, this->scale());
    strip->setCollectionAvailable(inventory->enabledForUser(), count);
    strip->setBadges(std::move(badges), this->scale());
    // The strip handles hover itself with image previews; keep collection
    // availability accessible without a competing native text tooltip.
    strip->setAccessibleDescription(
        this->earnedBadgesReady_
            ? tr("Полученные значки Twitch и значки из загруженных сообщений")
        : this->earnedBadgesError_.isEmpty()
            ? tr("Значки из сообщений; коллекция Twitch загружается")
            : tr("Показаны только значки из сообщений. %1")
                  .arg(this->earnedBadgesError_));
}

void UserInfoPopup::requestEarnedBadges()
{
    if (this->offlinePreview_ || this->isKick_ || this->isYouTube_ ||
        this->userId_.isEmpty() || !this->underlyingChannel_)
    {
        return;
    }
    const auto uid = this->userId_;
    const auto channel = this->underlyingChannel_->getName();
    const auto generation = this->userDataRequestGeneration_;
    const QPointer<UserInfoPopup> self(this);
    const auto login = this->userName_;
    auto current = [self, uid, login, channel, generation] {
        return self && self->userId_ == uid && self->userName_ == login &&
               self->underlyingChannel_ &&
               self->underlyingChannel_->getName() == channel &&
               self->userDataRequestGeneration_ == generation;
    };
    usercardbadges::Request{
        current,
        [self, uid, login, channel](auto success, auto failure) {
            requestUsercardBadges(uid, login, channel, self, std::move(success), std::move(failure));
        },
        [self](int delay, auto task) {
            QTimer::singleShot(delay, self.data(), std::move(task));
        },
        [self](QVector<GqlBadge> badges) {
            if (auto *room = dynamic_cast<TwitchChannel *>(self->underlyingChannel_.get()))
                supplementChatBadges(*room, badges);
            self->earnedBadges_ = usercardBadgeEmotes(badges);
            self->earnedBadgesReady_ = true;
            self->earnedBadgesError_.clear();
            self->updateObservedBadges();
        },
        [self](const QString &error) {
            self->earnedBadgesError_ = error;
            self->updateObservedBadges();
        }}.start();
}

void UserInfoPopup::windowDeactivationEvent()
{
    // Opening this card's compact menu must not destroy the card (and its
    // open menus) before an action can be selected.
    for (auto *popup = QApplication::activePopupWidget(); popup;
         popup = popup->parentWidget())
    {
        if (popup == this)
        {
            return;
        }
    }
    if (this->editUserNotesDialog_.isNull() ||
        !this->editUserNotesDialog_->isVisible())
    {
        BaseWindow::windowDeactivationEvent();
    }
}

void UserInfoPopup::registerMnemonicButton(LabelButton *button, int key,
                                           std::function<void()> action)
{
    if (button == nullptr)
    {
        return;
    }

    this->mnemonicActions_[key] = {
        std::move(action),
        [button] {
            return !button->isHidden() && button->enabled();
        },
    };
}

void UserInfoPopup::keyPressEvent(QKeyEvent *event)
{
    if (this->offlinePreview_)
    {
        DraggablePopup::keyPressEvent(event);
        return;
    }
    const auto modifiers = event->modifiers() & ~Qt::KeypadModifier;
    if (modifiers == Qt::NoModifier || modifiers == Qt::AltModifier)
    {
        auto it = this->mnemonicActions_.find(event->key());
        if (it != this->mnemonicActions_.end())
        {
            const auto &[action, canRun] = it->second;
            if (!canRun || canRun())
            {
                action();
                event->accept();
                return;
            }
        }
    }

    DraggablePopup::keyPressEvent(event);
}

void UserInfoPopup::installEvents()
{
    std::shared_ptr<bool> ignoreNext = std::make_shared<bool>(false);

    // block
    QObject::connect(
        this->ui_.block, &QCheckBox::stateChanged,
        [this](int newState) mutable {
            if (this->isKick_ || this->isYouTube_)
            {
                return;
            }

            auto currentUser = getApp()->getAccounts()->twitch.getCurrent();

            const auto reenableBlockCheckbox = [this] {
                this->ui_.block->setEnabled(true);
            };

            if (!this->ui_.block->isEnabled())
            {
                reenableBlockCheckbox();
                return;
            }

            if (newState == Qt::Unchecked)
            {
                this->ui_.block->setEnabled(false);

                getApp()->getAccounts()->twitch.getCurrent()->unblockUser(
                    this->userId_, this->userName_, this,
                    [this, reenableBlockCheckbox, currentUser] {
                        this->channel_->addSystemMessage(
                            uiText(QString("You successfully unblocked user %1"))
                                .arg(this->userName_));
                        reenableBlockCheckbox();
                    },
                    [this, reenableBlockCheckbox] {
                        this->channel_->addSystemMessage(
                            uiText(QString("User %1 couldn't be unblocked, an unknown "
                                    "error occurred!"))
                                .arg(this->userName_));
                        reenableBlockCheckbox();
                    });
                return;
            }

            if (newState == Qt::Checked)
            {
                this->ui_.block->setEnabled(false);

                bool wasPinned = this->ensurePinned();
                auto btn = QMessageBox::warning(
                    this, uiText(u"Blocking ") % this->userName_,
                    uiText(u"Blocking %1 can cause unintended side-effects like unfollowing.\n\n"_s
                    "Are you sure you want to block %1?").arg(this->userName_),
                    QMessageBox::Yes | QMessageBox::Cancel,
                    QMessageBox::Cancel);
                if (wasPinned)
                {
                    this->togglePinned();
                }
                if (btn != QMessageBox::Yes)
                {
                    reenableBlockCheckbox();
                    QSignalBlocker blocker(this->ui_.block);
                    this->ui_.block->setCheckState(Qt::Unchecked);
                    return;
                }

                getApp()->getAccounts()->twitch.getCurrent()->blockUser(
                    this->userId_, this->userName_, this,
                    [this, reenableBlockCheckbox, currentUser] {
                        this->channel_->addSystemMessage(
                            uiText(QString("You successfully blocked user %1"))
                                .arg(this->userName_));
                        reenableBlockCheckbox();
                    },
                    [this, reenableBlockCheckbox] {
                        this->channel_->addSystemMessage(
                            uiText(QString("User %1 couldn't be blocked, an "
                                    "unknown error occurred!"))
                                .arg(this->userName_));
                        reenableBlockCheckbox();
                    });
                return;
            }

            qCWarning(chatterinoWidget)
                << "Unexpected check-state when blocking" << this->userName_
                << QMetaEnum::fromType<Qt::CheckState>().valueToKey(newState);
        });

    // ignore highlights
    QObject::connect(
        this->ui_.ignoreHighlights, &QCheckBox::clicked,
        [this](bool checked) mutable {
            this->ui_.ignoreHighlights->setEnabled(false);

            if (checked)
            {
                getSettings()->blacklistedUsers.insert(
                    HighlightBlacklistUser{this->userName_, false});
                this->ui_.ignoreHighlights->setEnabled(true);
            }
            else
            {
                const auto &vector = getSettings()->blacklistedUsers.raw();

                for (int i = 0; i < static_cast<int>(vector.size()); i++)
                {
                    if (this->userName_ ==
                        vector[static_cast<size_t>(i)].getPattern())
                    {
                        getSettings()->blacklistedUsers.removeAt(i);
                        i--;
                    }
                }
                if (getSettings()->isBlacklistedUser(this->userName_))
                {
                    this->ui_.ignoreHighlights->setToolTip(
                        uiText("Name matched by regex"));
                }
                else
                {
                    this->ui_.ignoreHighlights->setEnabled(true);
                }
            }
        });

    // user notes
    auto openNotes = [this]() mutable {
        if (this->editUserNotesDialog_.isNull())
        {
            this->editUserNotesDialog_ = new EditUserNotesDialog(this);
            // ignoring since it the dialog is only used in this instance
            std::ignore = this->editUserNotesDialog_->onOk.connect(
                [userId = this->userId_](const QString &newNotes) {
                    getApp()->getUserData()->setUserNotes(userId, newNotes);
                });
        }

        auto userData = getApp()->getUserData()->getUser(this->userId_);
        auto initialNotes = userData.has_value() ? userData->notes : QString();

        this->editUserNotesDialog_->setNotes(initialNotes);
        this->editUserNotesDialog_->updateWindowTitle(this->userName_);
        this->editUserNotesDialog_->show();
    };
    QObject::connect(this->ui_.notesAdd, &LabelButton::clicked,
                     [openNotes](Qt::MouseButton) mutable {
                         openNotes();
                     });
    this->registerMnemonicButton(this->ui_.notesAdd, Qt::Key_N, openNotes);

    this->userDataUpdatedConnection_ =
        std::make_unique<pajlada::Signals::ScopedConnection>(
            getApp()->getUserData()->userDataUpdated().connect([this]() {
                this->updateNotes();
            }));

    getSettings()->hideModActionsOnModUsercards.connect(
        [this](bool enabled) {
            if (enabled && getSettings()->showModActionsOnModUsercardsAsLeadMod)
            {
                if (auto *twitchChannel = dynamic_cast<TwitchChannel *>(
                        this->underlyingChannel_.get()))
                {
                    twitchChannel->refreshLeadModStatus();
                }
            }
            this->userStateChanged_.invoke();
        },
        this->signalHolder_);
    getSettings()->showModActionsOnModUsercardsAsLeadMod.connect(
        [this](bool enabled) {
            if (enabled && getSettings()->hideModActionsOnModUsercards)
            {
                if (auto *twitchChannel = dynamic_cast<TwitchChannel *>(
                        this->underlyingChannel_.get()))
                {
                    twitchChannel->refreshLeadModStatus();
                }
            }

            this->userStateChanged_.invoke();
        },
        this->signalHolder_);
    getSettings()->showLeadModRoleButtons.connect(
        [this](bool enabled) {
            if (enabled)
            {
                if (auto *twitchChannel = dynamic_cast<TwitchChannel *>(
                        this->underlyingChannel_.get()))
                {
                    twitchChannel->refreshLeadModStatus(true);
                }
            }

            this->userStateChanged_.invoke();
        },
        this->signalHolder_);
    getSettings()->showUsercardRoleManagementMenu.connect(
        [this](bool) {
            this->userStateChanged_.invoke();
        },
        this->signalHolder_);
    getSettings()->showUsercardSevenTVPaint.connect(
        [this](bool) {
            this->refreshSeventvPaint();
        },
        this->signalHolder_);
    getSettings()->showSevenTVUsercardButton.connect(
        [this](bool enabled) {
            if (enabled && this->seventvUserID_.isEmpty() &&
                !this->seventvUserLookupInFlight_ &&
                !this->seventvUserLookupFinished_ && !this->userId_.isEmpty())
            {
                auto userID = this->userId_;
                const QStringView kickPrefix = u"kick:";
                if (this->isKick_ && userID.startsWith(kickPrefix))
                {
                    userID = userID.mid(kickPrefix.size());
                }
                this->loadSevenTVAvatar(userID, this->isKick_, false);
                return;
            }

            this->refreshSevenTVUserButtonVisibility();
        },
        this->signalHolder_);
    getSettings()->showUsercardNameHistoryButton.connect(
        [this](bool) {
            this->updateNameHistoryButton();
        },
        this->signalHolder_);
    getSettings()->showFollowButtonInUsercard.connect(
        [this](bool enabled) {
            if (enabled && !this->isKick_ && !this->userId_.isEmpty())
            {
                this->refreshFollowingStatus(false);
            }
            this->updateUsercardFollowButton();
        },
        this->signalHolder_);
    getSettings()->showUsercardLiveViewerCount.connect(
        [this](bool) {
            this->updateLiveIndicatorDisplay();
        },
        this->signalHolder_);
    getSettings()->moltorinoAuthAccounts.connect(
        [this](const QString &, auto) {
            this->moderationCountsKey_.clear();
            ++this->moderationCountsGeneration_;
            this->twitchLogCountKey_.clear();
            ++this->twitchLogCountGeneration_;
            this->logMessageCount_.clearTwitch();
            if (!this->isKick_ && !this->userId_.isEmpty() &&
                getSettings()->showFollowButtonInUsercard)
            {
                this->refreshFollowingStatus(true);
            }
            this->updateUsercardFollowButton();
            this->userStateChanged_.invoke();
            this->updatePublicHistoryButton();
            this->maybeStartUsercardMessageAutoLoad();
        },
        this->signalHolder_);
    this->signalHolder_.managedConnect(
        getApp()->getWindows()->gifRepaintRequested, [this] {
            if (!this->isVisible() ||
                !getSettings()->showUsercardSevenTVPaint ||
                !this->seventvPaint_ || !this->seventvPaint_->animated() ||
                !this->paintDeadline_.advance())
            {
                return;
            }

            this->updateSeventvPaintPixmap();
        });
}

void UserInfoPopup::refreshTargetModerationStatus()
{
    if ((this->userName_.isEmpty() && this->userId_.isEmpty()) || !this->underlyingChannel_ ||
        !this->underlyingChannel_->isTwitchChannel())
    {
        return;
    }

    auto *channel = dynamic_cast<TwitchChannel *>(this->underlyingChannel_.get());
    this->isBroadcaster_ = channel && !this->userId_.isEmpty() && !channel->roomId().isEmpty()
        ? this->userId_ == channel->roomId()
        : this->userName_.compare(this->underlyingChannel_->getName(), Qt::CaseInsensitive) == 0;

    this->isMod_ = false;
    const auto messages = this->underlyingChannel_->getUserHistory(this->userId_, Channel::HistorySelection::Author);
    const auto latest = std::find_if(messages.rbegin(), messages.rend(), [this](const auto &message) {
        return isUsercardChatMessage(message, this->userId_, this->userName_);
    });
    if (latest != messages.rend())
    {
        this->updateTargetModerationStatusFromMessage(*latest);
    }
}

bool UserInfoPopup::updateTargetModerationStatusFromMessage(
    const MessagePtr &message)
{
    if ((this->userName_.isEmpty() && this->userId_.isEmpty()) ||
        !isUsercardChatMessage(message, this->userId_, this->userName_))
    {
        return false;
    }

    const bool moderator = messageHasTwitchBadge(*message, u"moderator") ||
                           messageHasTwitchBadge(*message, u"lead_moderator");
    bool changed = this->isMod_ != moderator;
    this->isMod_ = moderator;
    if (!this->isBroadcaster_ &&
        (messageHasTwitchBadge(*message, u"broadcaster") ||
         (this->underlyingChannel_ &&
          this->userName_.compare(this->underlyingChannel_->getName(),
                                  Qt::CaseInsensitive) == 0)))
    {
        this->isBroadcaster_ = true;
        changed = true;
    }

    return changed;
}

bool UserInfoPopup::showLocalModerationPanel() const
{
    if (this->split_ && !this->split_->getModerationMode())
        return false;
    if (const auto *channel = dynamic_cast<TwitchChannel *>(this->underlyingChannel_.get()))
        return channel->hasModRights() && (!this->userName_.isEmpty() || !this->userId_.isEmpty());
    return this->shouldShowModerationActions(false);
}

void UserInfoPopup::refreshUsercardModerationCounts()
{
    if (!this->ui_.timeoutWidget || this->offlinePreview_)
    {
        return;
    }
    const auto *channel = dynamic_cast<TwitchChannel *>(this->underlyingChannel_.get());
    const auto account = getApp()->getAccounts()->twitch.getCurrent();
    const bool showCounts = channel && this->showLocalModerationPanel();
    const bool available = showCounts && channel->hasModRights() &&
                           !channel->roomId().isEmpty() && !this->userId_.isEmpty() &&
                           account && !account->isAnon() && this->showLocalModerationPanel();
    const auto key = available ? QStringList{channel->roomId(), this->userId_,
                                             account->getUserId()}.join(u'|') : QString{};
    const auto placeholder = showCounts
        ? uiText("Bans: %1 · Timeouts: %2").arg(QStringLiteral("—"), QStringLiteral("—"))
        : QString{};
    if (key == this->moderationCountsKey_ && available)
    {
        return;
    }
    this->moderationCountsKey_ = key;
    this->moderationCountsIncomplete_ = false;
    const auto generation = ++this->moderationCountsGeneration_;
    this->ui_.timeoutWidget->setPunishmentCounts(placeholder);
    this->ui_.timeoutWidget->setPunishmentStatus(showCounts ? uiText("Ban status: unknown") : QString{});
    if (!available)
    {
        return;
    }
    const auto saved = MoltorinoAuth::resolveSelectedUserToken();
    const auto token = saved.userId == account->getUserId() && saved.hasToken()
                           ? saved.token : account->getOAuthToken();
    const auto channelId = channel->roomId();
    const auto accountId = account->getUserId();
    const auto targetId = this->userId_;
    const QPointer<UserInfoPopup> self(this);
    const auto valid = [self, generation, channelId, accountId, targetId] {
        if (!self || generation != self->moderationCountsGeneration_ ||
            self->userId_ != targetId || !self->showLocalModerationPanel())
            return false;
        const auto *source = dynamic_cast<TwitchChannel *>(self->underlyingChannel_.get());
        const auto current = getApp()->getAccounts()->twitch.getCurrent();
        return source && source->roomId() == channelId && source->hasModRights() &&
               current && current->getUserId() == accountId;
    };
    const auto refresh = [self, valid] {
        if (valid())
        {
            self->moderationCountsKey_.clear();
            self->refreshUsercardModerationCounts();
        }
    };
    const auto showLive = [self, valid, refresh, accountId, channelId, targetId] {
        if (!valid()) return false;
        const auto fact = liveRestriction::lookup(accountId, channelId, targetId);
        if (!fact) return false;
        if (fact->kind == liveRestriction::Kind::Timeout)
            self->ui_.timeoutWidget->startPunishmentCountdown(fact->until, refresh);
        else
        {
            const bool banned = fact->kind == liveRestriction::Kind::Ban;
            self->ui_.timeoutWidget->setPunishmentStatus(
                uiText(banned ? "Banned" : "Not banned"), banned);
        }
        return true;
    };
    if (!showLive())
        this->ui_.timeoutWidget->setPunishmentStatus(uiText("Checking..."));
    const auto showStatus = [self, valid](const GqlChatRestrictionStatus &status) {
            if (!valid())
                return;
            if (status.permanentlyBanned)
            {
                self->ui_.timeoutWidget->setPunishmentStatus(uiText("Banned"), true);
                return;
            }
            if (status.timeoutExpiresAt > QDateTime::currentDateTimeUtc())
            {
                self->ui_.timeoutWidget->startPunishmentCountdown(
                    status.timeoutExpiresAt, [self, valid] {
                        if (valid())
                        {
                            self->moderationCountsKey_.clear();
                            self->refreshUsercardModerationCounts();
                        }
                    });
                return;
            }
            self->ui_.timeoutWidget->setPunishmentStatus(uiText("Not banned"));
        };
    const auto render = [self, valid, showStatus, showLive, accountId, channelId, targetId, refresh]
                        (TwitchGql::CardModeration card) {
        if (!valid()) return;
        self->moderationCountsIncomplete_ = !card.complete();
        const auto fact = liveRestriction::lookup(accountId, channelId, targetId);
        // A null response immediately after a confirmed live punishment can
        // precede the update to Twitch's viewer card. Recheck once it settles.
        const bool settling = fact && fact->at.msecsTo(QDateTime::currentDateTimeUtc()) < 3000;
        if (settling)
            QTimer::singleShot(3500, self, refresh);
        if (card.status && !(settling && showLive()))
            showStatus(*card.status);
        else if (!card.status && !showLive())
            self->ui_.timeoutWidget->setPunishmentStatus(
                uiText(card.error == TwitchGql::CardError::Login ? "Check Twitch login" :
                       card.error == TwitchGql::CardError::Permission ? "Twitch access denied" :
                                                                       "Twitch unavailable"));
        else if (!card.status && !settling && fact)
            QTimer::singleShot(61000, self, refresh);
        // A live strike is evidence of at least one, never an exact total.
        const auto format = [](std::optional<int> count, bool more, bool confirmed) {
            if (confirmed && (!count || *count == 0)) return QStringLiteral("1+");
            return count ? QString(QLocale().toString(*count) + (more ? QStringLiteral("+") : QString()))
                         : QStringLiteral("—");
        };
        const auto &counts = card.counts;
        const bool ban = card.status && card.status->permanentlyBanned;
        const bool muted = card.status && card.status->timeoutExpiresAt > QDateTime::currentDateTimeUtc();
        const auto bans = format(counts.bans, counts.moreBans,
            ban || (fact && fact->kind == liveRestriction::Kind::Ban));
        const auto timeouts = format(counts.timeouts, counts.moreTimeouts,
            muted || (fact && fact->kind == liveRestriction::Kind::Timeout));
        self->ui_.timeoutWidget->setPunishmentCounts(uiText("Bans: %1 · Timeouts: %2").arg(bans, timeouts));
    };
    // A saved extra sign-in uses the TV client. A failed or partial read
    // may retry once, only for this account and while the same card is open.
    const bool tv = (saved.userId == accountId && saved.hasToken()) ||
                    account->getOAuthClient() == MoltorinoAuth::twitchTvClientId();
    const auto alternate = account->getOAuthToken().isEmpty() ? token : account->getOAuthToken();
    TwitchGql::getCardModeration(channelId, targetId, accountId, token, tv, this,
        [self, valid, render, channelId, targetId, accountId, tv, alternate](TwitchGql::CardModeration first) {
            if (!valid()) return;
            if (first.complete() || first.error == TwitchGql::CardError::Permission || alternate.isEmpty())
            {
                render(first);
                return;
            }
            TwitchGql::getCardModeration(channelId, targetId, accountId, alternate, !tv, self,
                [render, first](TwitchGql::CardModeration retry) {
                    if (!retry.status) retry.status = first.status;
                    if (!retry.counts.bans)
                    {
                        retry.counts.bans = first.counts.bans;
                        retry.counts.moreBans = first.counts.moreBans;
                    }
                    if (!retry.counts.timeouts)
                    {
                        retry.counts.timeouts = first.counts.timeouts;
                        retry.counts.moreTimeouts = first.counts.moreTimeouts;
                    }
                    render(retry);
                });
        });
}

void UserInfoPopup::scheduleModerationCountsRefresh()
{
    if (this->offlinePreview_ || this->moderationRefreshQueued_ ||
        !this->showLocalModerationPanel())
        return;
    this->moderationRefreshQueued_ = true;
    const auto generation = this->usercardMessagesRequestGeneration_;
    QTimer::singleShot(200, this, [this, generation] {
        if (generation != this->usercardMessagesRequestGeneration_)
            return;
        this->moderationRefreshQueued_ = false;
        this->moderationCountsKey_.clear();
        this->refreshUsercardModerationCounts();
    });
}

bool UserInfoPopup::shouldShowModerationActions(bool requireResolvedLogin) const
{
    if (this->isYouTube_)
    {
        return false;
    }
    if (!this->underlyingChannel_ ||
        (this->userName_.isEmpty() && (requireResolvedLogin || this->userId_.isEmpty())))
    {
        return false;
    }

    if (auto *twitchChannel =
            dynamic_cast<TwitchChannel *>(this->underlyingChannel_.get()))
    {
        const auto account = getApp()->getAccounts()->twitch.getCurrent();
        const bool isMyself = !this->userId_.isEmpty()
            ? account->getUserId() == this->userId_
            : account->getUserName().compare(this->userName_, Qt::CaseInsensitive) == 0;
        if (isMyself || !twitchChannel->hasModRights())
        {
            return false;
        }
        if (twitchChannel->isBroadcaster())
        {
            return true;
        }

        if (!getSettings()->hideModActionsOnModUsercards)
        {
            return true;
        }

        if (!this->isMod_ && !this->isBroadcaster_)
        {
            return true;
        }

        return getSettings()->showModActionsOnModUsercardsAsLeadMod &&
               twitchChannel->isLeadMod() && this->isMod_ &&
               !this->isBroadcaster_;
    }

    if (auto *kickChannel =
            dynamic_cast<KickChannel *>(this->underlyingChannel_.get()))
    {
        const bool isMyself =
            getApp()->getAccounts()->kick.current()->username().compare(
                this->userName_, Qt::CaseInsensitive) == 0;
        return kickChannel->hasModRights() && !isMyself;
    }

    return false;
}

bool UserInfoPopup::crossActionAvailable(bool requireResolvedLogin) const
{
    const auto *twitchChannel =
        dynamic_cast<TwitchChannel *>(this->underlyingChannel_.get());
    if ((this->split_ && !this->split_->getModerationMode()) ||
        this->isKick_ || this->isYouTube_ ||
        (this->userName_.isEmpty() && (requireResolvedLogin || this->userId_.isEmpty())) ||
        twitchChannel == nullptr || twitchChannel->roomId().isEmpty())
    {
        return false;
    }

    const auto account = getApp()->getAccounts()->twitch.getCurrent();
    const bool isMyself = !this->userId_.isEmpty()
        ? account->getUserId() == this->userId_
        : account->getUserName().compare(this->userName_, Qt::CaseInsensitive) == 0;
    if (isMyself)
    {
        return false;
    }

    auto auth = MoltorinoAuth::resolveModerationToken(twitchChannel->roomId(),
                                                      twitchChannel->getName());
    if (!auth.hasToken() &&
        getSettings()->showCrossActionsInUnmoderatedChannels)
    {
        auth = MoltorinoAuth::resolveCurrentUserToken();
    }
    return auth.hasToken() && !auth.legacy;
}

void UserInfoPopup::runCrossAction(const QString &command)
{
    if (!this->crossActionAvailable() || !this->underlyingChannel_)
    {
        return;
    }

    auto value = getApp()->getCommands()->execCommand(
        command + ' ' + this->userName_, this->underlyingChannel_, false);
    if (!value.isEmpty())
    {
        this->underlyingChannel_->sendMessage(value);
    }
}

void UserInfoPopup::setData(const QString &name, const ChannelPtr &channel)
{
    this->setData(name, channel, channel);
}

void UserInfoPopup::setData(const QString &name,
                            const ChannelPtr &contextChannel,
                            const ChannelPtr &openingChannel,
                            const QString &expectedUserId)
{
    if (this->offlinePreview_)
    {
        return;
    }
#ifdef NOCTIS_PUBLIC_RELAY
    const bool sameKnownTarget = !this->userId_.isEmpty() &&
        (expectedUserId == this->userId_ ||
         name == QStringLiteral("id:") + this->userId_);
    if (!sameKnownTarget)
        this->clearPublicBanCount();
#endif
    this->moderationCountsKey_.clear();
    ++this->moderationCountsGeneration_;
    this->twitchLogCountKey_.clear();
    ++this->twitchLogCountGeneration_;
    this->ui_.timeoutWidget->setPunishmentCounts({});
    this->ui_.timeoutWidget->setPunishmentStatus({});
    const QStringView idPrefix = u"id:";
    bool isId = name.startsWith(idPrefix);
    this->historyProfileDisplayName_.clear();
    this->loginHint_ = isId ? QString{} : name;
    if (isId)
    {
        this->userId_ = name.mid(idPrefix.size());
        this->updateNotes();
        this->userName_ = "";
    }
    else if (!expectedUserId.isEmpty())
    {
        // Resolve by this exact ID, never by the current owner of a saved nick.
        // Keep Twitch actions disabled until the canonical login is resolved;
        // the displayed login can use the saved login immediately.
        this->userId_ = expectedUserId;
        this->userName_.clear();
    }
    else
    {
        this->userId_.clear();
        this->userName_ = name;
        this->kickUserSlug_ = KickApi::slugify(name);
    }

    this->channel_ = openingChannel;

    if (!contextChannel->isEmpty())
    {
        this->underlyingChannel_ = contextChannel;
    }
    else
    {
        this->underlyingChannel_ = openingChannel;
    }
    this->twitchUserStateConnection_.reset();
    if (auto *twitchChannel =
            dynamic_cast<TwitchChannel *>(this->underlyingChannel_.get()))
    {
        QPointer<UserInfoPopup> self(this);
        const auto hadModRights = std::make_shared<bool>(twitchChannel->hasModRights());
        this->twitchUserStateConnection_ =
            std::make_unique<pajlada::Signals::ScopedConnection>(
                twitchChannel->userStateChanged.connect([self, hadModRights] {
                    QTimer::singleShot(0, self, [self, hadModRights] {
                        if (!self || !self->underlyingChannel_)
                        {
                            return;
                        }
                        const bool mod = self->underlyingChannel_->hasModRights();
                        if (std::exchange(*hadModRights, mod) != mod && self->usercardMessagesChannel_)
                            self->updateLatestMessages();
                        self->userStateChanged_.invoke();
                    });
                }));
    }

    this->setWindowTitle(
        uiText(TEXT_TITLE).arg(name, this->underlyingChannel_->getName()));
    this->isKick_ = this->underlyingChannel_->getType() == Channel::Type::Kick;
    this->isYouTube_ =
        this->forceYouTube_ ||
        this->underlyingChannel_->getType() == Channel::Type::YouTube;
    this->forceYouTube_ = false;
    if (this->ui_.contentTabs->currentWidget() != this->ui_.messagesPage)
    {
        this->ui_.contentTabs->setCurrentWidget(this->ui_.messagesPage);
    }
    if (!this->isKick_ && !this->isYouTube_)
    {
        this->ui_.rolesPage->setTarget(this->userId_,
                                      this->loginHint_);
    }
    else
    {
        this->ui_.rolesPage->setTarget({}, {});
    }
    this->ui_.contentTabs->setTabEnabled(
        this->ui_.contentTabs->indexOf(this->ui_.rolesPage),
        !this->isKick_ && !this->isYouTube_);
#ifdef NOCTIS_PUBLIC_RELAY
    const bool twitchCard = !this->isKick_ && !this->isYouTube_;
    if (!this->offlinePreview_)
        chatBanVisibility().bind(this->ui_.banTab, twitchCard ? this->userId_ : QString{});
    if (!twitchCard)
    {
        this->banSummaryTimer_->stop();
        this->clearPublicBanCount();
    }
    else if (this->isVisible() && !this->banSummaryTimer_->isActive())
    {
        this->banSummaryTimer_->start();
    }
    this->ui_.contentTabs->setTabEnabled(
        this->ui_.contentTabs->indexOf(this->ui_.banTab), twitchCard);
#endif
    if (this->seventvAvatar_)
    {
        this->seventvAvatar_->stop();
        this->seventvAvatar_->deleteLater();
        this->seventvAvatar_ = nullptr;
    }
    this->avatarPixmap_ = {};
    this->ui_.avatarButton->setPixmap({});
    this->ui_.switchAvatars->hide();
    this->avatarUrl_.clear();
    this->helixAvatarUrl_.clear();
    this->seventvAvatarUrl_.clear();
    this->isTwitchAvatarShown_ = true;
    this->bannerUrl_.clear();
    this->bannerPixmap_ = {};
    this->earnedBadges_.clear();
    static_cast<UsercardBadgeStrip *>(this->ui_.badgeStrip)->resetExpansion();
    this->earnedBadgesReady_ = false;
    this->earnedBadgesError_.clear();
    this->updateProfileBanner();
    this->setMessagesHeading(this->underlyingChannel_->getName());
    if (this->isKick_)
    {
        this->ui_.timeoutWidget->setMinTimeout(60);
    }

    this->resetNameHistory();
    this->resetUsercardMessageLoader();
    this->isMod_ = false;
    this->isBroadcaster_ = false;
    this->userDataRequestGeneration_++;
    this->seventvUserRequestGeneration_++;
    this->seventvUserID_.clear();
    this->seventvUserLookupInFlight_ = false;
    this->seventvUserLookupFinished_ = false;
    this->seventvPaintAsked_ = false;
    this->refreshSevenTVUserButtonVisibility();
    this->refreshSeventvPaint();
    this->refreshTargetModerationStatus();
    if (!this->isKick_)
    {
        if (auto *twitchChannel =
                dynamic_cast<TwitchChannel *>(this->underlyingChannel_.get()))
        {
            twitchChannel->refreshLeadModStatus();
        }
    }

    this->ui_.nameLabel->setText(name);
    this->ui_.nameLabel->setProperty("copy-text", name);
    this->ui_.localizedNameLabel->hide();
    this->ui_.localizedNameCopyButton->hide();
    this->ui_.userIDLabel->setText(uiText(TEXT_USER_ID) % (this->userId_.isEmpty()
                                                       ? uiText(TEXT_LOADING)
                                                       : this->userId_));
    this->ui_.userIDLabel->setProperty("copy-text", this->userId_);
    this->ui_.notesPreview->setText({});
    this->ui_.notesPreview->hide();
    this->resetUsercardInfoRows();
    this->resetFollowingStatus();
    this->updateUsercardFollowButton();

    if (this->isKick_)
    {
        this->updateKickUserData();
        if (this->ui_.pronounsLabel)
        {
            this->ui_.pronounsLabel->hide();
        }
    }
    else if (this->isYouTube_)
    {
        this->updateYouTubeUserData();
    }
    else
    {
        this->updateUserData();
        if (!this->userId_.isEmpty())
        {
            this->refreshFollowingStatus(false);
        }
    }

    this->userStateChanged_.invoke();

    if (this->isYouTube_)
    {
        this->updateYouTubeLatestMessages();
    }
    else if (!isId || !this->userId_.isEmpty())
    {
        this->updateLatestMessages();
    }
    // If we're opening by ID, this will be called as soon as we get the information from twitch

    auto type = this->channel_->getType();
    if (this->isYouTube_)
    {
        this->ui_.usercardLabel->setText(uiText("Open channel on &YouTube"));
        this->ui_.usercardLabel->setVisible(!this->youtubeChannelId_.isEmpty());
        this->ui_.userlogsLabel->hide();
    }
    else if (type == Channel::Type::TwitchLive ||
             type == Channel::Type::TwitchWhispers ||
             type == Channel::Type::Misc || type == Channel::Type::Kick)
    {
        // not a normal twitch channel, the url opened by the button will be invalid, so hide the button
        this->ui_.usercardLabel->hide();
        this->ui_.userlogsLabel->hide();
    }
    else
    {
        this->ui_.usercardLabel->setText(uiText("&Usercard"));
        this->ui_.usercardLabel->show();
        this->ui_.userlogsLabel->show();
    }

    this->updateBadgesButton();
    this->updateObservedBadges();
}

void UserInfoPopup::setYouTubeContext()
{
    this->forceYouTube_ = true;
}

#ifdef NOCTIS_PUBLIC_RELAY
void UserInfoPopup::setPublicBanCount(std::optional<qint64> count)
{
    if (count == this->publicBanCount_)
        return;
    this->publicBanCount_ = count;
    this->ui_.banSummaryPage->setTotalText(count
        ? uiText("Total bans: %1").arg(localizeNumbers(*count)) : uiText("Bans"));
    if (this->ui_.contentTabs->currentWidget() == this->ui_.banTab)
        this->updateMessagesHeadingLayout();
}

void UserInfoPopup::clearPublicBanCount()
{
    this->clearPublicBanSummary();
    this->setPublicBanCount({});
}

void UserInfoPopup::showPublicBanHistory()
{
    this->ui_.contentTabs->setCurrentWidget(this->ui_.banTab);
}

void UserInfoPopup::refreshPublicBanCount()
{
    if (!this->ui_.banSummaryPage->isVisible() || this->offlinePreview_)
        return;
    if (this->publicBanHistoryCount_)
    {
        this->setPublicBanCount(this->publicBanHistoryCount_);
        return;
    }
    if (!this->banHistoryLoaded_ || this->banHistoryLoading_)
        return;
    auto &markers = publicBanMarkers();
    this->setPublicBanCount(markers.updateSession() && !this->userName_.isEmpty()
        ? markers.requestCount(this->userId_) : std::nullopt);
}

void UserInfoPopup::clearPublicBanSummary()
{
    ++this->banSummaryGeneration_;
    this->banSummaryLease_.reset();
    this->banSummaryUserId_.clear();
    this->banHistoryCursor_.clear();
    this->banHistoryLoaded_ = false;
    this->banHistoryLoading_ = false;
    this->banHistoryRestart_ = false;
    this->publicBanHistoryCount_.reset();
    this->ui_.banSummaryPage->clear();
}

bool UserInfoPopup::canPreviewPublicBans() const
{
    const auto *channel = dynamic_cast<TwitchChannel *>(this->underlyingChannel_.get());
    return this->split_ && this->split_->getModerationMode() && channel &&
           channel->hasModRights() && !this->isKick_ && !this->isYouTube_ &&
           !this->userId_.isEmpty() && !this->userName_.isEmpty();
}

void UserInfoPopup::placePublicBanHistory(bool preview)
{
    // One scroll area, one cursor and one outstanding request for both views.
    auto *history = this->ui_.banSummaryPage;
    auto *host = preview ? this->ui_.messagesPage : this->ui_.banTab;
    if (history->parentWidget() == host)
        return;

    history->hide();
    history->setParent(host);
    history->setCompact(preview);
    static_cast<QVBoxLayout *>(host->layout())->insertWidget(0, history, 1);
    history->show();
    if (this->ui_.columns->orientation() == Qt::Vertical)
        this->updateResponsiveLayout();
}

void UserInfoPopup::refreshPublicBanSummary()
{
    if (!this->isVisible() || !this->ui_.latestMessages)
        return;
    auto *current = this->ui_.contentTabs->currentWidget();
    const bool full = current == this->ui_.banTab;
    if (full && !this->offlinePreview_)
        chatBanVisibility().bind(this->ui_.banTab, this->userId_);
    const bool preview = current == this->ui_.messagesPage &&
                         this->canPreviewPublicBans();
    if (!full && !preview)
    {
        if (this->ui_.banSummaryPage->parentWidget() != this->ui_.banTab ||
            this->banSummaryLease_ || this->offlinePreview_)
        {
            this->placePublicBanHistory(false);
            this->clearPublicBanSummary();
        }
        return;
    }
    const auto account = getApp()->getAccounts()->twitch.getCurrent();
    const auto unavailable = [this](const QString &text) {
        this->placePublicBanHistory(false);
        if (this->banSummaryLease_ || this->publicBanCount_)
            this->clearPublicBanCount();
        this->ui_.banSummaryPage->setAccessStatus(text);
    };
    if (!account || account->isAnon())
    {
        unavailable(uiText("Sign in to Twitch to view the ban database."));
        return;
    }

    const auto lease = noctis::publicServerCredential();
    if (!getSettings()->mist1xShareId || !lease ||
        lease->twitchId != account->getUserId().toLatin1())
    {
        const auto status = lease ? QString{} : noctis::publicServerStatus();
        unavailable(status.isEmpty()
                        ? uiText("The ban database requires Noctis Server access.")
                        : status);
        return;
    }
    if (this->userId_.isEmpty() || this->userName_.isEmpty())
    {
        unavailable(uiText("Waiting for the Twitch profile…"));
        return;
    }
    this->placePublicBanHistory(preview);
    if (this->banSummaryLease_ == lease->generation &&
        this->banSummaryUserId_ == this->userId_)
    {
        return;
    }

    this->clearPublicBanCount();
    this->banSummaryLease_ = lease->generation;
    this->banSummaryUserId_ = this->userId_;
    this->requestMorePublicBanHistory();
}

bool UserInfoPopup::isCurrentPublicBanHistory(size_t generation, const QString &accountId) const
{
    const auto current = getApp()->getAccounts()->twitch.getCurrent();
    const auto lease = noctis::publicServerCredential();
    return generation == this->banSummaryGeneration_ && current &&
           current->getUserId() == accountId && getSettings()->mist1xShareId &&
           this->userId_ == this->banSummaryUserId_ && lease &&
           lease->generation == this->banSummaryLease_ &&
           lease->twitchId == accountId.toLatin1() &&
           this->ui_.banSummaryPage->isVisible() &&
           (this->ui_.contentTabs->currentWidget() == this->ui_.banTab ||
            (this->ui_.contentTabs->currentWidget() == this->ui_.messagesPage &&
             this->canPreviewPublicBans()));
}

void UserInfoPopup::requestMorePublicBanHistory()
{
    const auto current = getApp()->getAccounts()->twitch.getCurrent();
    const auto generation = this->banSummaryGeneration_;
    if (!current || !this->isCurrentPublicBanHistory(generation, current->getUserId()) ||
        this->banHistoryLoading_ || (this->banHistoryLoaded_ && this->banHistoryCursor_.isEmpty()))
        return;

    const auto accountId = current->getUserId();
    const bool replacing = this->banHistoryRestart_;
    const QString cursor = replacing ? QString{} : this->banHistoryCursor_;
    this->banHistoryLoading_ = true;
    this->ui_.banSummaryPage->setPageStatus(uiText("Loading ban history…"));
    this->ui_.banSummaryPage->setMore({}, false);
    noctis::requestPublicBanHistory(this->userId_, cursor, this,
        [this, generation, accountId, replacing](std::optional<noctis::PublicBanHistoryPage> page) {
            if (!this->isCurrentPublicBanHistory(generation, accountId))
                return;

            this->banHistoryLoading_ = false;
            if (!page)
            {
                this->banHistoryRestart_ = this->banHistoryLoaded_;
                this->ui_.banSummaryPage->setPageStatus(uiText("Couldn't load ban history."));
                this->ui_.banSummaryPage->setMore(
                    this->banHistoryRestart_ ? uiText("Reload ban history") : uiText("Retry"), true);
                return;
            }
            const bool empty = (!this->banHistoryLoaded_ || replacing) && page->rows.isEmpty();
            if (replacing)
                this->ui_.banSummaryPage->clearRows();
            if (!this->banHistoryLoaded_ || replacing)
                this->banHistoryUnresolved_ = false;
            this->banHistoryUnresolved_ |= std::any_of(
                page->rows.cbegin(), page->rows.cend(), [](const auto &row) {
                    return row.status == noctis::PublicBanHistoryStatus::Unresolved;
                });
            auto &markers = publicBanMarkers();
            if (markers.updateSession())
                markers.reconcileHistory(this->userId_, page->totalBans,
                                         page->nextCursor.isEmpty(), this->banHistoryUnresolved_);
            this->publicBanHistoryCount_ = page->totalBans;
            if (page->totalBans)
                this->setPublicBanCount(page->totalBans);
            this->banHistoryLoaded_ = true;
            this->banHistoryRestart_ = false;
            this->banHistoryCursor_ = std::move(page->nextCursor);
            this->ui_.banSummaryPage->appendRows(page->rows);
            if (!page->rows.isEmpty())
                publicBanMarkers().markReviewed(this->userId_);
            this->ui_.banSummaryPage->setPageStatus(empty ? uiText("No recorded bans.") : QString{});
            this->ui_.banSummaryPage->setMore(
                this->banHistoryCursor_.isEmpty() ? QString{} : uiText("Show more channels"), true);
        });
}
#endif

void UserInfoPopup::openUserChannelAction(const QString &userName,
                                          MessagePlatform platform,
                                          const QString &channelName,
                                          const QString &channelId)
{
    QString url;
    switch (platform)
    {
        case MessagePlatform::YouTube:
            if (channelId.isEmpty())
            {
                return;
            }
            url = u"https://www.youtube.com/channel/" % channelId;
            break;
        case MessagePlatform::Kick:
            url = u"https://kick.com/" % KickApi::slugify(userName);
            break;
        case MessagePlatform::AnyOrTwitch:
            if (channelName.isEmpty())
            {
                return;
            }
            url = u"https://www.twitch.tv/popout/" % channelName %
                  u"/viewercard/" % userName;
            break;
    }

    if (url.isEmpty())
    {
        return;
    }

    if (getSettings()->openLinksIncognito && supportsIncognitoLinks())
    {
        openLinkIncognito(url);
    }
    else
    {
        QDesktopServices::openUrl(QUrl(url));
    }
}

void UserInfoPopup::updateYouTubeUserData()
{
    this->youtubeChannelId_ = YouTubeChannel::channelIdForDisplayName(
        this->underlyingChannel_, this->userName_);

    QString labelName = this->userName_;
    if (this->userName_.startsWith(u"UC") &&
        !this->youtubeChannelId_.isEmpty() && this->underlyingChannel_)
    {
        for (const auto &message :
             this->underlyingChannel_->getMessageSnapshot())
        {
            if (message->loginName == this->youtubeChannelId_ &&
                !message->displayName.isEmpty())
            {
                labelName = message->displayName;
                break;
            }
        }
    }
    this->ui_.nameLabel->setText(labelName);

    if (this->youtubeChannelId_.isEmpty())
    {
        this->ui_.userIDLabel->setText(uiText(u"ID ") % uiText(TEXT_UNAVAILABLE));
        this->ui_.userIDLabel->setProperty("copy-text",
                                           uiText(TEXT_UNAVAILABLE));
    }
    else
    {
        this->ui_.userIDLabel->setText(uiText(TEXT_USER_ID) % this->youtubeChannelId_);
        this->ui_.userIDLabel->setProperty("copy-text",
                                           this->youtubeChannelId_);
    }

    if (this->ui_.pronounsLabel)
    {
        this->ui_.pronounsLabel->hide();
    }
    this->ui_.followerCountLabel->hide();
    this->ui_.createdDateLabel->hide();
    this->ui_.followageRow->hide();
    this->ui_.subageRow->hide();
    this->hideUsercardSubGiftRow();
    this->ui_.chatterCountLabel->hide();
    this->ui_.lastLiveLabel->hide();
    this->ui_.sevenTVUserLabel->hide();
    this->ui_.rolesLabel->hide();
    this->ui_.notesAdd->hide();
    this->ui_.notesPreview->setVisible(false);
    this->ui_.block->hide();
    if (this->ui_.followButton)
    {
        this->ui_.followButton->hide();
    }

    this->loadYouTubeAvatar(
        YouTubeChannel::authorPhotoFor(this->youtubeChannelId_));
}

namespace {

template <typename Result, typename Work, typename Done>
void runAvatarTask(QObject *context, Work work, Done done)
{
    auto *watcher = new QFutureWatcher<Result>(context);
    QObject::connect(watcher, &QFutureWatcher<Result>::finished, context,
                     [watcher, done = std::move(done)] {
                         watcher->deleteLater();
                         done(watcher->result());
                     });
    watcher->setFuture(QtConcurrent::run(std::move(work)));
}

QByteArray readAvatarCache(const QString &filename)
{
    QFile file(filename);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

void cacheAvatar(const QByteArray &bytes, const QString &filename)
{
    std::ignore = QtConcurrent::run([bytes, filename] {
        QSaveFile file(filename);
        if (!file.open(QIODevice::WriteOnly) ||
            file.write(bytes) != bytes.size() || !file.commit())
        {
            qCWarning(chatterinoImage) << "Error writing avatar cache";
        }
    });
}

void requestStaticAvatar(QObject *context, const QString &url,
                         std::function<bool()> current,
                         std::function<void(QPixmap)> display)
{
    const auto filename = getApp()->getPaths().cacheDirectory() + "/" + hashUrl(url);
    runAvatarTask<QImage>(context,
        [filename] { return QImage::fromData(readAvatarCache(filename)); },
        [context, url, filename, current, display](QImage cached) {
            if (!current())
            {
                return;
            }
            if (!cached.isNull())
            {
                display(QPixmap::fromImage(std::move(cached)));
                return;
            }
            QNetworkRequest req{QUrl(url)};
            req.setHeader(QNetworkRequest::UserAgentHeader, "Chatterino");
            static auto *manager = createNetworkAccessManager();
            auto *reply = manager->get(req);
            setNetworkReplyTimeout(reply, 15000);
            QObject::connect(reply, &QNetworkReply::finished, reply,
                             &QObject::deleteLater);
            QObject::connect(reply, &QNetworkReply::finished, context,
                [context, reply, filename, current, display] {
                    if (!current() || reply->error() != QNetworkReply::NoError)
                    {
                        return;
                    }
                    const auto data = reply->readAll();
                    runAvatarTask<QImage>(context,
                        [data] { return QImage::fromData(data); },
                        [data, filename, current, display](QImage decoded) {
                            if (!decoded.isNull() && current())
                            {
                                display(QPixmap::fromImage(std::move(decoded)));
                                cacheAvatar(data, filename);
                            }
                        });
                });
        });
}

}  // namespace

void UserInfoPopup::loadYouTubeAvatar(const QString &url)
{
    const auto generation = this->userDataRequestGeneration_;
    if (url.isEmpty())
    {
        this->ui_.avatarButton->setPixmap(QPixmap());
        return;
    }
    this->avatarUrl_ = url;
    requestStaticAvatar(this, url, [this, generation, url] {
        return generation == this->userDataRequestGeneration_ &&
               url == this->avatarUrl_;
    }, [this](QPixmap avatar) {
        this->avatarPixmap_ = std::move(avatar);
        this->ui_.avatarButton->setPixmap(this->avatarPixmap_);
    });
}

void UserInfoPopup::updateYouTubeLatestMessages()
{
    const QString needle =
        YouTubeChannel::normalizeDisplayName(this->userName_);
    auto matches = [this, needle](const MessagePtr &message) {
        if (!this->youtubeChannelId_.isEmpty() &&
            message->loginName.compare(this->youtubeChannelId_,
                                       Qt::CaseInsensitive) == 0)
        {
            return true;
        }
        if (needle.isEmpty())
        {
            return false;
        }
        const auto name =
            YouTubeChannel::normalizeDisplayName(message->displayName);
        return name == needle || name.startsWith(needle);
    };

    auto channelPtr = std::make_shared<Channel>(
        this->underlyingChannel_ ? this->underlyingChannel_->getName()
                                 : QString(),
        Channel::Type::None);
    if (this->underlyingChannel_)
    {
        for (const auto &message :
             this->underlyingChannel_->getMessageSnapshot())
        {
            if (matches(message))
            {
                appendUsercardMessage(*channelPtr, message);
            }
        }
    }

    this->usercardMessagesChannel_ = channelPtr;
    this->ui_.latestMessages->setChannel(channelPtr);
    this->ui_.latestMessages->setSourceChannel(this->underlyingChannel_);

    this->updateUsercardMessagesVisibility();

    if (this->underlyingChannel_)
    {
        this->refreshConnection_ =
            std::make_unique<pajlada::Signals::ScopedConnection>(
                this->underlyingChannel_->messageAppended.connect(
                    [this, matches](auto message, auto) {
                        if (!matches(message))
                        {
                            return;
                        }
                        if (this->usercardMessagesChannel_)
                        {
                            appendUsercardMessage(*this->usercardMessagesChannel_,
                                                  message);
                            this->updateUsercardMessagesVisibility();
                        }
                    }));
    }
}

void UserInfoPopup::updateLatestMessages()
{
    const bool countMessages = getSettings()->usercardPublicLogs &&
                               !this->isKick_ && !this->isYouTube_ &&
                               !this->userId_.isEmpty() &&
                               this->underlyingChannel_->isTwitchChannel();
    this->usercardMessagesChannel_ = filterMessages(
        this->userName_, this->isKick_ ? QString{} : this->userId_,
        this->underlyingChannel_,
        countMessages ? &this->logMessageCount_ : nullptr);
    if (countMessages)
        this->refreshLogMessageCount();
    this->refreshTwitchLogMessageCount();
    if (countMessages)
        this->maybeRequestPublicLogCount();
    this->ui_.latestMessages->setChannel(this->usercardMessagesChannel_);
    this->ui_.latestMessages->setSourceChannel(this->underlyingChannel_);
    if (!this->publicHistoryMessages_.empty())
    {
        this->rebuildPublicHistoryView(true);
    }

    this->updateUsercardMessagesVisibility();
    this->maybeStartUsercardMessageAutoLoad();
    if (!this->usercardTwitchHistoryStarted_ && this->usercardMessagesChannel_ &&
        this->usercardMessagesChannel_->hasMessages())
        this->maybeLoadMoreUsercardMessagesFromScroll();
    this->scheduleHistoryViewportFill();

    this->refreshReplacedConnection_ =
        std::make_unique<pajlada::Signals::ScopedConnection>(
            this->underlyingChannel_->messageReplaced.connect(
                [this](size_t, const MessagePtr &previous, const MessagePtr &replacement) {
                    if (targetsUsercardModeration(replacement, this->userId_, this->userName_,
                                                  this->underlyingChannel_->getName()))
                    {
                        this->scheduleModerationCountsRefresh();
                        if (this->usercardMessagesChannel_ && previous &&
                            previous->flags.has(MessageFlag::Timeout))
                            this->usercardMessagesChannel_->replaceMessage(previous, replacement);
                    }
                }));
    this->refreshConnection_ =
        std::make_unique<pajlada::Signals::ScopedConnection>(
            this->underlyingChannel_->messageAppended.connect(
                [this](auto message, auto) {
                    if (message && getSettings()->usercardPublicLogs &&
                        !this->isKick_ && !this->isYouTube_ &&
                        this->underlyingChannel_->isTwitchChannel() &&
                        this->logMessageCount_.observeChatMessage(
                            *message, this->userId_, this->underlyingChannel_->getName()))
                        this->refreshLogMessageCount();
                    if (targetsUsercardModeration(message, this->userId_, this->userName_,
                                                  this->underlyingChannel_->getName()))
                        this->scheduleModerationCountsRefresh();
                    if (this->updateTargetModerationStatusFromMessage(message))
                    {
                        this->userStateChanged_.invoke();
                    }

                    if (!checkMessageUserName(
                            this->userName_, message,
                            this->isKick_ ? QString{} : this->userId_,
                            this->underlyingChannel_.get()))
                    {
                        return;
                    }

                    if ((this->usercardMessagesLoading_ || this->publicHistoryLoading_) &&
                        !this->historyWalk_.knownIds.isEmpty() && !message->id.isEmpty())
                    {
                        this->historyWalk_.knownIds.insert(message->id);
                    }
                    if (this->usercardMessagesChannel_ &&
                        this->usercardMessagesChannel_->hasMessages())
                    {
                        auto &card = *this->usercardMessagesChannel_;
                        if (auto row = usercardautomod::forAppend(card, message))
                            appendUsercardMessage(card, row);
                        this->updateUsercardMessagesVisibility();
                    }
                    else
                    {
                        // The ChannelView is currently hidden, so manually refresh
                        // and display the latest messages
                        this->updateLatestMessages();
                    }
                }));
}

void UserInfoPopup::updateUsercardMessagesVisibility()
{
    const bool hasMessages = this->usercardMessagesChannel_ &&
                             this->usercardMessagesChannel_->hasMessages();
    const bool hadMessages = this->ui_.latestMessages->isVisible();
    const bool hadNoMessagesLabel = this->ui_.noMessagesLabel->isVisible();
    const auto previousNoMessagesText = this->ui_.noMessagesLabel->getText();
    const auto noMessagesText =
        this->usercardMessagesLoading_ || this->publicHistoryLoading_
            ? tr("Загрузка сообщений…")
        : this->publicHistoryStatus_.isEmpty()
            ? tr("В загруженном буфере сообщений нет")
            : this->publicHistoryStatus_;

    this->ui_.latestMessages->setVisible(hasMessages);
    this->ui_.noMessagesLabel->setText(noMessagesText);
    this->ui_.noMessagesLabel->setVisible(!hasMessages);
    this->updatePublicHistoryButton();

    if (hadMessages != hasMessages || hadNoMessagesLabel != !hasMessages ||
        previousNoMessagesText != noMessagesText)
    {
        // Preserve the user's chosen responsive window size during loading and
        // empty/non-empty transitions; only its child layout needs updating.
        this->ui_.messagesPage->updateGeometry();
    }
}

bool UserInfoPopup::canUsePublicHistory() const
{
    return (this->offlinePreview_ ? this->offlinePublicHistoryAllowed_
                                 : getSettings()->usercardPublicLogs.getValue()) &&
           !this->isKick_ && !this->isYouTube_ && !this->userId_.isEmpty() &&
           this->underlyingChannel_ &&
           !this->underlyingChannel_->getName().isEmpty();
}

void UserInfoPopup::resetPublicHistory()
{
    this->logMessageCount_ = {};
    this->ui_.logMessageCountLabel->setText(
        uiText("Messages found in channel: %1").arg(u"…"));
    this->ui_.logMessageCountLabel->hide();
    this->historyRechecking_ = false;
    this->historyRecheckAdded_ = false;
    this->historyRecheckFailed_ = false;
    this->historyRecheckPublicPending_ = false;
    this->historyWalk_ = {};
    this->publicHistoryCursor_ = {};
    this->publicHistoryMessages_.clear();
    this->publicHistoryIncomplete_.clear();
    this->publicHistoryColor_.clear();
    this->publicHistoryDisplayName_.clear();
    this->publicHistoryTimestamps_.clear();
    this->publicHistoryStatus_.clear();
    this->publicHistoryStarted_ = false;
    this->publicHistoryLoading_ = false;
    this->publicHistoryComplete_ = false;
    this->publicHistoryPartialRetried_ = false;
    this->publicHistoryPreserveAnchor_ = false;
    this->historyViewportFillBlocked_ = false;
    this->historyViewportFillQueued_ = false;
    this->publicHistoryWindowLimited_ = false;
    this->updatePublicHistoryButton();
}

void UserInfoPopup::finishHistoryRecheck(bool added, bool failed)
{
    this->historyRecheckAdded_ |= added;
    this->historyRecheckFailed_ |= failed;
    if (std::exchange(this->historyRecheckPublicPending_, false) &&
        this->canUsePublicHistory())
    {
        this->requestPublicHistory(HistoryRequest::Recheck);
        return;
    }
    this->historyRechecking_ = false;
    this->publicHistoryStatus_ = this->historyRecheckAdded_
        ? tr("Найдены дополнительные сообщения")
        : this->historyRecheckFailed_ ? tr("Историю удалось проверить не полностью")
                                     : tr("Новых сообщений не найдено");
    this->updatePublicHistoryButton();
    this->updateUsercardMessagesVisibility();
}

void UserInfoPopup::refreshTwitchLogMessageCount()
{
    if (this->offlinePreview_)
        return;
    const auto *channel = dynamic_cast<TwitchChannel *>(this->underlyingChannel_.get());
    const auto account = getApp()->getAccounts()->twitch.getCurrent();
    const bool authorized = getSettings()->usercardPublicLogs && channel &&
        channel->hasModRights() && !channel->roomId().isEmpty() &&
        !this->userId_.isEmpty() && account && !account->isAnon();
    const auto key = authorized
        ? QStringList{channel->roomId(), this->userId_, account->getUserId()}.join(u'|')
        : QString{};
    if (key == this->twitchLogCountKey_)
        return;
    this->twitchLogCountKey_ = key;
    const auto generation = ++this->twitchLogCountGeneration_;
    this->twitchLogCountPending_ = false;
    this->logMessageCount_.clearTwitch();
    this->refreshLogMessageCount();
    if (!authorized)
    {
        this->maybeRequestPublicLogCount();
        return;
    }
    if (this->logMessageCount_.total() >= publiclogs::COUNT_LIMIT)
        return;
    const auto saved = MoltorinoAuth::resolveSelectedUserToken();
    const auto token = saved.userId == account->getUserId() && saved.hasToken()
        ? saved.token : account->getOAuthToken();
    const auto channelId = channel->roomId();
    const auto targetId = this->userId_;
    const auto accountId = account->getUserId();
    const QPointer<UserInfoPopup> self(this);
    this->twitchLogCountPending_ = true;
    TwitchGql::getUsercardMessageCount(channelId, targetId, token, this,
        [self, generation, channelId, targetId, accountId](
            std::optional<GqlUsercardMessageCount> data) {
            if (!self || generation != self->twitchLogCountGeneration_ ||
                self->userId_ != targetId || !getSettings()->usercardPublicLogs)
                return;
            self->twitchLogCountPending_ = false;
            const auto *source = dynamic_cast<TwitchChannel *>(self->underlyingChannel_.get());
            const auto account = getApp()->getAccounts()->twitch.getCurrent();
            if (!source || source->roomId() != channelId || !source->hasModRights() ||
                !account || account->getUserId() != accountId)
                return;
            if (data)
            {
                using Source = publiclogs::MessageCount::Source;
                self->logMessageCount_.setTwitchCount(data->count);
                self->logMessageCount_.markAvailable(Source::Twitch);
                for (const auto &id : data->ids)
                    self->logMessageCount_.observeMessage(id, Source::Twitch);
                self->refreshLogMessageCount();
            }
            self->maybeRequestPublicLogCount();
        });
}

void UserInfoPopup::maybeRequestPublicLogCount()
{
    // The end of Twitch's moderator history says nothing about older logs.
    // A verified total at the display cap is the only count that needs no supplement.
    if (this->offlinePreview_ || this->publicLogCountRequested_ ||
        this->twitchLogCountPending_ ||
        this->logMessageCount_.total() >= publiclogs::COUNT_LIMIT ||
        !getSettings()->usercardPublicLogs || this->userId_.isEmpty() ||
        this->userName_.isEmpty() ||
        !dynamic_cast<TwitchChannel *>(this->underlyingChannel_.get()))
        return;
    this->publicLogCountRequested_ = true;
    const auto uid = this->userId_;
    const auto room = this->underlyingChannel_->getName();
    const auto generation = this->usercardMessagesRequestGeneration_;
    publiclogs::prefetch(uid, this->userName_, room);
    publiclogs::requestPage(uid, this->userName_, room, {}, this,
        [this, generation, uid, room](const QJsonObject &page) {
            if (generation != this->usercardMessagesRequestGeneration_ ||
                this->userId_ != uid || !this->underlyingChannel_ ||
                this->underlyingChannel_->getName() != room || !getSettings()->usercardPublicLogs)
                return;
            this->logMessageCount_.observePage(
                page, uid, room, publiclogs::MessageCount::Source::Public);
            this->refreshLogMessageCount();
        }, true);
}

void UserInfoPopup::refreshLogMessageCount()
{
    const bool visible = getSettings()->usercardPublicLogs &&
        dynamic_cast<TwitchChannel *>(this->underlyingChannel_.get()) != nullptr &&
        !this->isKick_ && !this->isYouTube_;
    this->ui_.logMessageCountLabel->setVisible(visible);
    if (visible)
    {
        this->ui_.logMessageCountLabel->setText(
            uiText("Messages found in channel: %1").arg(this->logMessageCount_.display()));
    }
}

bool UserInfoPopup::hasCachedOlderHistory() const
{
    if (!this->usercardMessagesChannel_)
    {
        return false;
    }
    MessagePtr oldest;
    for (const auto &message :
         this->usercardMessagesChannel_->getMessageSnapshot())
    {
        if (message->userID == this->userId_)
        {
            oldest = message;
            break;
        }
    }
    return oldest && std::any_of(this->publicHistoryMessages_.begin(),
                                 this->publicHistoryMessages_.end(),
                                 [&](const auto &message) {
                                     return message->serverReceivedTime <
                                                oldest->serverReceivedTime ||
                                            (message->serverReceivedTime ==
                                                 oldest->serverReceivedTime &&
                                             message->id < oldest->id);
                                 });
}

void UserInfoPopup::scheduleHistoryViewportFill()
{
    const bool twitch = !this->offlinePreview_ && this->usercardTwitchHistoryStarted_ &&
        this->usercardMessagesHasNextPage_ && this->usercardMessagesError_.isEmpty();
    if (this->historyViewportFillQueued_ || this->historyViewportFillBlocked_ ||
        this->publicHistoryLoading_ || this->usercardMessagesLoading_ ||
        !this->ui_.latestMessages ||
        (!twitch && !this->publicHistoryStarted_ && !this->offlineHistoryAutoFill_) ||
        (this->offlinePreview_ && !this->offlineHistoryAutoFill_) ||
        (!twitch && !this->canUsePublicHistory()) || this->historyRechecking_)
        return;
    const auto generation = this->usercardMessagesRequestGeneration_;
    this->historyViewportFillQueued_ = true;
    QTimer::singleShot(0, this, [this, generation] {
        if (generation != this->usercardMessagesRequestGeneration_)
            return;
        this->historyViewportFillQueued_ = false;
        if (this->publicHistoryLoading_ || this->usercardMessagesLoading_ ||
            this->historyViewportFillBlocked_ ||
            !this->ui_.messagesPage->isVisible() || this->publicHistoryWindowLimited_)
            return;
        // A freshly replaced ChannelView can still carry the previous scrollbar
        // state until Qt delivers its layout event. Use the actual row heights.
        auto *view = this->ui_.latestMessages;
        if (this->usercardMessagesChannel_ && this->usercardMessagesChannel_->hasMessages())
        {
            view->performLayout(false, true);
            if (!view->getScrollBar().isHidden())
                return;
        }
        if (!this->offlinePreview_ && this->usercardTwitchHistoryStarted_ &&
            this->usercardMessagesHasNextPage_ && this->usercardMessagesError_.isEmpty())
            this->requestMoreUsercardMessages(false);
        else
            this->requestPublicHistory(HistoryRequest::FillViewport);
    });
}

void UserInfoPopup::requestPublicHistory(HistoryRequest reason)
{
    const bool recheck = reason == HistoryRequest::Recheck;
    const bool continuation = reason == HistoryRequest::ManualContinuation;
    const bool userInitiated = reason != HistoryRequest::FillViewport;
    const auto login = this->userName_.isEmpty() ? this->loginHint_ : this->userName_;
    if (!this->canUsePublicHistory() || this->publicHistoryLoading_ ||
        this->usercardMessagesLoading_ ||
        login.isEmpty() || (!userInitiated && !this->publicHistoryStarted_ &&
                            !this->offlineHistoryAutoFill_))
    {
        if (recheck)
            this->finishHistoryRecheck(false, true);
        return;
    }
    if (!recheck && !continuation && userInitiated && this->hasCachedOlderHistory())
    {
        this->rebuildPublicHistoryView(true);
        this->updateUsercardMessagesVisibility();
        return;
    }
    if (this->publicHistoryComplete_ && !recheck)
    {
        return;
    }

    if (!continuation)
    {
        this->historyWalk_.beginLogs(userInitiated && !recheck);
    }
    this->publicHistoryStarted_ = true;
    if (userInitiated)
    {
        this->historyViewportFillBlocked_ = false;
    }
    this->publicHistoryLoading_ = true;
    this->publicHistoryPreserveAnchor_ = userInitiated;
    this->publicHistoryStatus_ = recheck ? tr("Проверка…") : tr("Поиск в публичных логах…");
    this->updatePublicHistoryButton();
    this->updateUsercardMessagesVisibility();

    const auto generation = this->usercardMessagesRequestGeneration_;
    publiclogs::requestPage(
        this->userId_, login, this->underlyingChannel_->getName(),
        this->publicHistoryCursor_, this,
        [this, generation](const QJsonObject &page) {
            if (generation == this->usercardMessagesRequestGeneration_ &&
                this->publicHistoryLoading_)
            {
                this->applyPublicHistory(page);
            }
        }, false, recheck);
}

void UserInfoPopup::applyPublicHistory(const QJsonObject &data)
{
    if (!this->underlyingChannel_ ||
        data.value("identity").toObject().value("user_id").toString() !=
            this->userId_ ||
        data.value("channel").toString().compare(
            this->underlyingChannel_->getName(), Qt::CaseInsensitive) != 0)
    {
        return;
    }
    this->publicHistoryLoading_ = false;
    this->logMessageCount_.observePage(
        data, this->userId_, this->underlyingChannel_->getName(),
        publiclogs::MessageCount::Source::Public);
    this->refreshLogMessageCount();
    bool recheckAdded = false;
    const auto status = data.value("status").toString();
    const bool successful =
        status == u"found" || status == u"empty" || status == u"end";
    if (successful)
    {
        auto *renderChannel =
            dynamic_cast<TwitchChannel *>(this->underlyingChannel_.get());
        auto &ids = this->historyWalk_.knownIds;
        if (ids.isEmpty())
        {
            this->indexUsercardHistory();
        }
        int added = 0;
        QHash<QString, QJsonObject> duplicateTags;
        bool lookedUpColor = false;
        for (const auto &value : data.value("rows").toArray())
        {
            const auto row = value.toObject();
            const auto id = row.value("id").toString();
            if (row.value("user_id").toString() != this->userId_ ||
                row.value("channel").toString().compare(
                    this->underlyingChannel_->getName(), Qt::CaseInsensitive) !=
                    0)
            {
                continue;
            }
            this->publicHistoryTimestamps_.insert(id, row.value("time_utc").toString());
            if (!id.isEmpty() && ids.contains(id))
            {
                if (!row.value("badges").toString().isEmpty())
                    duplicateTags.insert(id, row);
                continue;
            }
            GqlUsercardMessage message;
            message.id = id;
            message.senderId = this->userId_;
            message.senderLogin = row.value("user").toString();
            message.senderDisplayName = row.value("display_name").toString();
            message.sentAt = row.value("time_utc").toString();
            message.text = row.value("text").toString();
            message.isFirstMessage = row.value("first_msg").toBool();
            message.senderColor = row.value("color").toString();
            message.senderBadges = row.value("badges").toString();
            if (message.senderLogin.isEmpty() ||
                !parseIvrTimestamp(message.sentAt).isValid())
            {
                continue;
            }
            if (message.senderColor.isEmpty() ||
                message.senderDisplayName.trimmed().isEmpty() ||
                (message.senderDisplayName == message.senderLogin &&
                 message.senderDisplayName == message.senderDisplayName.toLower()))
            {
                this->publicHistoryIncomplete_.insert(id, {message, QJsonObject{
                    {"badge_info", row.value("badge_info")}, {"emotes", row.value("emotes")}}});
            }
            if (message.senderColor.isEmpty())
            {
                if (!lookedUpColor)
                {
                    this->publicHistoryColor_ = this->knownChatColor();
                    lookedUpColor = true;
                }
                message.senderColor = this->publicHistoryColor_;
            }
            this->publicHistoryMessages_.push_back(makeUsercardModLogMessage(
                message, renderChannel, this->underlyingChannel_->getName(),
                this->userId_, this->historyProfileDisplayName_, row));
            ids.insert(id);
            ++added;
        }
        bool restored = false;
        if (!duplicateTags.isEmpty())
        {
            for (auto &existing : this->publicHistoryMessages_)
            {
                const auto row = duplicateTags.constFind(existing->id);
                if (row == duplicateTags.cend() || existing->userID != this->userId_)
                    continue;
                const auto badges = row->value("badges").toString();
                const auto info = row->value("badge_info").toString();
                if (restoreUsercardBadges(existing, renderChannel, badges, info))
                {
                    auto it = this->publicHistoryIncomplete_.find(existing->id);
                    if (it != this->publicHistoryIncomplete_.end())
                    {
                        it->first.senderBadges = badges;
                        it->second.insert("badge_info", info);
                    }
                    restored = true;
                }
            }
        }
        auto &cursor = this->publicHistoryCursor_;
        const auto oldCursor = cursor;
        const bool partial =
            data.value("error").toString() == u"partial_source";
        const bool retryPartial = partial && !this->publicHistoryPartialRetried_;
        if (retryPartial)
        {
            // keep the cursor: the next request covers this range again and
            // picks up what the late mirror holds (rows already shown are
            // skipped)
            this->publicHistoryPartialRetried_ = true;
        }
        else
        {
            if (!partial || data.value("more").toBool())
            {
                const auto next = data.value("next_cursor").toObject();
                if (!next.isEmpty())
                    cursor = next;
            }
            this->publicHistoryPartialRetried_ = false;
        }
        // A duplicate-only page still advances its own cursor. It is never
        // mistaken for the end of the other source's history.
        const bool complete =
            !data.value("more").toBool() &&
            data.value("error").toString() != u"partial_source";
        // A partial page with a next cursor can still fill the viewport. Give
        // the late mirror its one retry. Without an older cursor leave the
        // displayed rows in place for a later manual retry.
        const auto beforeTime = parseIvrTimestamp(oldCursor.value("time_utc").toString());
        const auto nextTime = parseIvrTimestamp(cursor.value("time_utc").toString());
        const bool advanced = UsercardHistoryWalk::isOlder(
            beforeTime, oldCursor.value("id").toString(),
            nextTime, cursor.value("id").toString(), oldCursor.isEmpty());
        if (!advanced && !complete)
        {
            // A malformed or repeated bound must not rewind the next click.
            cursor = oldCursor;
        }
        this->historyViewportFillBlocked_ = !complete && !advanced &&
            !(retryPartial && data.value("more").toBool());
        this->publicHistoryComplete_ = complete;
        const auto rows = data.value("rows").toArray().size();
        this->publicHistoryStatus_ =
            data.value("error").toString() == u"partial_source"
                ? tr("История частичная: один из источников недоступен")
            : tr("Публичные логи: получено %1 сообщений").arg(rows);
        if (restored || added)
        {
            recheckAdded = true;
            this->rebuildPublicHistoryView(
                this->publicHistoryPreserveAnchor_);
        }
        const bool canAdvance = !complete && !this->historyViewportFillBlocked_;
        if (!this->historyRechecking_ && this->historyWalk_.continueLogs(added > 0, canAdvance))
        {
            // Keep the button busy between pages. Yield for input and paint,
            // then resume only if this is still the same profile.
            this->publicHistoryLoading_ = true;
            const auto generation = this->usercardMessagesRequestGeneration_;
            QTimer::singleShot(0, this, [this, generation] {
                if (generation != this->usercardMessagesRequestGeneration_ ||
                    !this->publicHistoryLoading_)
                {
                    return;
                }
                this->publicHistoryLoading_ = false;
                this->requestPublicHistory(HistoryRequest::ManualContinuation);
                if (!this->publicHistoryLoading_)
                {
                    this->updateUsercardMessagesVisibility();
                }
            });
            return;
        }
    }
    else
    {
        this->publicHistoryStatus_ =
            status == u"refused" ? tr("Публичные логи закрыты для пользователя")
            : status == u"disabled"
                ? tr("Публичные логи сейчас отключены")
                : tr("История недоступна; повторите запрос кнопкой «История»");
        // Unknown coverage and a failed source do not prove a global end.
        this->historyViewportFillBlocked_ = true;
    }
    if (this->historyRechecking_)
    {
        this->finishHistoryRecheck(recheckAdded,
             !successful || data.value("error").toString() == u"partial_source");
        return;
    }
    this->updatePublicHistoryButton();
    this->updateUsercardMessagesVisibility();
    this->maybeStartUsercardMessageAutoLoad();
    this->scheduleHistoryViewportFill();
}

QString UserInfoPopup::knownChatColor() const
{
    if (this->ui_.userColorRow)
    {
        const QColor own(
            this->ui_.userColorRow->property("swatch-color").toString());
        if (own.isValid())
        {
            return own.name(QColor::HexRgb);
        }
    }
    if (!this->underlyingChannel_)
    {
        return {};
    }
    const auto snapshot = this->underlyingChannel_->getUserHistory(this->userId_, Channel::HistorySelection::Author);
    for (auto it = snapshot.rbegin(); it != snapshot.rend(); ++it)
    {
        if ((*it)->userID == this->userId_ && (*it)->usernameColor.isValid() &&
            !(*it)->flags.has(MessageFlag::System))
        {
            return (*it)->usernameColor.name(QColor::HexRgb);
        }
    }
    if (auto *chatters =
            dynamic_cast<ChannelChatters *>(this->underlyingChannel_.get()))
    {
        const auto color = chatters->getUserColor(this->userName_);
        if (color.isValid())
        {
            return color.name(QColor::HexRgb);
        }
    }
    return {};
}

namespace {

using ChangedHistoryRows = QHash<QString, std::pair<MessagePtr, MessagePtr>>;

// Keep date separators, the visible history window, selection and live Twitch
// copies intact. Only structural changes require rebuilding the view.
bool updateHistoryRows(const ChannelPtr &channel, const ChangedHistoryRows &rows)
{
    if (rows.isEmpty())
    {
        return true;
    }
    if (!channel)
    {
        return false;
    }
    const auto visible = channel->getMessageSnapshot();
    for (size_t i = 0; i < visible.size(); ++i)
    {
        const auto &old = visible[i];
        const auto found = rows.constFind(old->id);
        if (found == rows.cend())
        {
            continue;
        }
        if (old != found->first)
        {
            continue;
        }
        const auto &next = found->second;
        if (next->id != old->id || next->userID != old->userID ||
            next->serverReceivedTime != old->serverReceivedTime ||
            !channel->replaceMessage(i, old, next))
        {
            return false;
        }
    }
    return true;
}

}  // namespace

void UserInfoPopup::refreshPublicHistoryColors()
{
    if (this->publicHistoryIncomplete_.isEmpty() || !this->underlyingChannel_)
    {
        return;
    }
    const auto color = this->knownChatColor();
    if (color == this->publicHistoryColor_ &&
        this->historyProfileDisplayName_ == this->publicHistoryDisplayName_)
    {
        return;
    }
    this->publicHistoryColor_ = color;
    this->publicHistoryDisplayName_ = this->historyProfileDisplayName_;
    auto *renderChannel =
        dynamic_cast<TwitchChannel *>(this->underlyingChannel_.get());
    ChangedHistoryRows changed;
    for (auto &message : this->publicHistoryMessages_)
    {
        auto source = this->publicHistoryIncomplete_.constFind(message->id);
        if (source == this->publicHistoryIncomplete_.cend())
        {
            continue;
        }
        auto colored = source->first;
        if (colored.senderColor.isEmpty())
        {
            colored.senderColor = color;
        }
        const auto previous = message;
        message = makeUsercardModLogMessage(colored, renderChannel,
                                            this->underlyingChannel_->getName(),
                                            this->userId_,
                                            this->historyProfileDisplayName_, source->second);
        changed.insert(previous->id, std::make_pair(previous, message));
    }
    if (!updateHistoryRows(this->usercardMessagesChannel_, changed))
    {
        this->rebuildPublicHistoryView(true);
    }
}

void UserInfoPopup::requestUsercardHistoryDecorations(
    QHash<QString, GqlUsercardMessage> rows)
{
    if (rows.isEmpty() || this->offlinePreview_ ||
        !getSettings()->usercardPublicLogs ||
        !dynamic_cast<TwitchChannel *>(this->underlyingChannel_.get()))
    {
        return;
    }

    QDateTime newest;
    for (const auto &row : rows)
    {
        newest = std::max(newest, parseIvrTimestamp(row.sentAt));
    }
    // Bound the lookup to the page that was just displayed. This cursor is
    // independent of the scrolling cursor and includes the newest target row.
    const QJsonObject before{
        {"time_utc", newest.addMSecs(1).toUTC().toString(Qt::ISODateWithMs)},
        {"id", QStringLiteral("decorations")},
    };
    const auto generation = this->usercardMessagesRequestGeneration_;
    const auto uid = this->userId_;
    const auto channel = this->underlyingChannel_->getName();
    const QSet<QString> ids(rows.keyBegin(), rows.keyEnd());
    publiclogs::requestDecorations(uid, this->userName_, channel, before, ids, this,
        [this, generation, channel, uid, rows = std::move(rows)](const QJsonObject &page) {
            if (generation == this->usercardMessagesRequestGeneration_ &&
                this->userId_ == uid && this->underlyingChannel_ &&
                this->underlyingChannel_->getName() == channel &&
                getSettings()->usercardPublicLogs)
            {
                this->applyUsercardHistoryDecorations(page, rows);
            }
        });
}

void UserInfoPopup::applyUsercardHistoryDecorations(
    const QJsonObject &page, const QHash<QString, GqlUsercardMessage> &rows)
{
    auto *channel = dynamic_cast<TwitchChannel *>(this->underlyingChannel_.get());
    if (!channel || page.value("status").toString() != u"found")
    {
        return;
    }
    const auto name = channel->getName();
    QHash<QString, QJsonObject> enriched;
    for (const auto &value : page.value("rows").toArray())
    {
        const auto row = value.toObject();
        const auto id = row.value("id").toString();
        const auto original = rows.constFind(id);
        if (original == rows.cend() ||
            row.value("user_id").toString() != this->userId_ ||
            row.value("channel").toString().compare(name, Qt::CaseInsensitive) != 0)
        {
            continue;
        }
        const auto badges = row.value("badges").toString();
        // Emote offsets are valid only for the same unmodified message text.
        const auto emotes = row.value("text").toString() == original->text
            ? row.value("emotes").toString() : QString{};
        if (badges.isEmpty() && emotes.isEmpty())
        {
            continue;
        }
        enriched.insert(id, QJsonObject{{"badges", badges},
                                        {"badge_info", row.value("badge_info")},
                                        {"emotes", emotes}});
    }
    if (enriched.isEmpty())
    {
        return;
    }

    ChangedHistoryRows changed;
    for (auto &message : this->publicHistoryMessages_)
    {
        const auto replacement = enriched.constFind(message->id);
        if (replacement == enriched.cend())
        {
            continue;
        }
        auto decorated = rows.value(message->id);
        const auto badges = replacement->value("badges").toString();
        if (!message->twitchBadges.empty() && decorated.senderBadges.isEmpty() &&
            publiclogs::cachedChatBadges(this->userId_, name, message->id).isEmpty())
            continue;  // A richer copy arrived while this lookup was pending.
        if (!badges.isEmpty())
        {
            decorated.senderBadges = badges;
        }
        auto incomplete = this->publicHistoryIncomplete_.find(message->id);
        if (incomplete != this->publicHistoryIncomplete_.end())
        {
            incomplete->first.senderBadges = decorated.senderBadges;
            auto &metadata = incomplete->second;
            metadata.insert("badge_info", replacement->value("badge_info"));
            metadata.insert("emotes", replacement->value("emotes"));
            if (incomplete->first.senderColor.isEmpty() && !this->publicHistoryColor_.isEmpty())
            {
                decorated.senderColor = this->publicHistoryColor_;
            }
        }
        const auto previous = message;
        message = makeUsercardModLogMessage(decorated, channel, name,
                                            this->userId_, this->historyProfileDisplayName_,
                                            replacement.value());
        changed.insert(previous->id, std::make_pair(previous, message));
    }
    if (!updateHistoryRows(this->usercardMessagesChannel_, changed))
    {
        this->rebuildPublicHistoryView(true);
    }
}

void UserInfoPopup::rebuildPublicHistoryView(bool preserveAnchor)
{
    if (!this->underlyingChannel_ || this->userId_.isEmpty())
    {
        return;
    }
    QString anchor;
    qreal anchorOffset = 0;
    const auto &position = this->ui_.latestMessages->getScrollBar();
    if (preserveAnchor && this->usercardMessagesChannel_ && !position.isHidden() && !position.isAtBottom())
    {
        const auto before = this->usercardMessagesChannel_->getMessageSnapshot();
        const auto desired = std::max(0., position.getDesiredValue() - position.getMinimum());
        const auto index = size_t(desired);
        for (auto i = std::min(index, before.size()); i < before.size(); ++i)
        {
            if (!before[i]->id.isEmpty())
            {
                anchor = before[i]->id;
                anchorOffset = qreal(i) - desired;
                break;
            }
        }
    }
    QHash<QString, MessagePtr> byId;
    const auto channelName = this->underlyingChannel_->getName();
    auto add = [&](const MessagePtr &message, bool live) {
        // Live rows also include bans/timeouts/deletions about this person
        // (same rule as the plain list); Public log pages are their own messages.
        if (live ? !checkMessageUserName(this->userName_, message,
                                         this->userId_, this->underlyingChannel_.get())
                 : message->userID != this->userId_)
        {
            return;
        }
        const auto key =
            message->id.isEmpty()
                ? message->serverReceivedTime.toString(Qt::ISODateWithMs) +
                      QChar('|') + message->messageText
                : message->id;
        byId.insert(key, message);
    };
    for (const auto &message : this->publicHistoryMessages_)
    {
        add(message, false);
    }
    // Keep the full original message (emotes/replies/badges) whenever it is
    // already present in the live buffer; normalized log text cannot
    // replace that richer object.
    for (const auto &message : this->underlyingChannel_->getUserHistory(this->userId_, Channel::HistorySelection::UserCard))
    {
        add(message, true);
    }
    if (auto *twitch = dynamic_cast<TwitchChannel *>(this->underlyingChannel_.get()))
    {
        for (const auto &message : twitch->cachedModerationHistoryForUser(this->userId_))
        {
            add(message, true);
        }
    }
    std::vector<MessagePtr> messages;
    messages.reserve(size_t(byId.size()));
    for (const auto &message : byId)
    {
        messages.push_back(message);
    }
    usercardautomod::prepare(messages);
    std::sort(messages.begin(), messages.end(),
              [](const auto &a, const auto &b) {
                  if (a->serverReceivedTime != b->serverReceivedTime)
                      return a->serverReceivedTime < b->serverReceivedTime;
                  const bool aDeletion = a->flags.has(MessageFlag::Deletion);
                  const bool bDeletion = b->flags.has(MessageFlag::Deletion);
                  if (aDeletion != bDeletion)
                      return !aDeletion;
                  return a->id < b->id;
              });
    const auto capacity = size_t(std::max(
        2, std::min(getSettings()->scrollbackSplitLimit.getValue(),
                    getSettings()->scrollbackUsercardLimit.getValue())));
    std::vector<MessagePtr> rendered;
    QDate previousDate;
    for (const auto &message : messages)
    {
        const auto date = message->serverReceivedTime.toLocalTime().date();
        if (date.isValid() && date != previousDate)
        {
            rendered.push_back(makeUsercardDateSeparator(message->serverReceivedTime));
            previousDate = date;
        }
        rendered.push_back(message);
    }
    this->publicHistoryWindowLimited_ = rendered.size() > capacity;
    if (this->publicHistoryWindowLimited_)
    {
        size_t start = rendered.size() - capacity;
        if (preserveAnchor && !anchor.isEmpty())
        {
            const auto found = std::find_if(rendered.begin(), rendered.end(),
                                            [&](const auto &message) {
                                                return message->id == anchor;
                                            });
            if (found != rendered.end())
            {
                const auto index = size_t(found - rendered.begin());
                start = std::min(index > 50 ? index - 50 : 0,
                                 rendered.size() - capacity);
            }
        }
        rendered = std::vector<MessagePtr>(rendered.begin() + start,
                                           rendered.begin() + start + capacity);
    }
    auto channel = std::make_shared<Channel>(
        this->underlyingChannel_->getName(), Channel::Type::None);
    for (const auto &message : rendered)
    {
        channel->addMessage(message, MessageContext::Repost);
    }
    this->usercardMessagesChannel_ = channel;
    this->ui_.latestMessages->setChannel(channel);
    this->ui_.latestMessages->setSourceChannel(this->underlyingChannel_);
    if (!anchor.isEmpty())
    {
        const auto generation = this->usercardMessagesRequestGeneration_;
        QTimer::singleShot(0, this, [this, anchor, anchorOffset, generation,
                                     source = std::weak_ptr<Channel>(channel)] {
            if (generation == this->usercardMessagesRequestGeneration_ &&
                source.lock() == this->usercardMessagesChannel_)
            {
                const auto messages =
                    this->usercardMessagesChannel_->getMessageSnapshot();
                const auto found = std::find_if(
                    messages.begin(), messages.end(), [&](const auto &message) {
                        return message->id == anchor;
                    });
                if (found != messages.end())
                {
                    auto &scrollbar = this->ui_.latestMessages->getScrollBar();
                    scrollbar.setDesiredValue(scrollbar.getMinimum() +
                                              qreal(found - messages.begin()) -
                                              anchorOffset);
                }
            }
        });
    }
    // Keep memory bounded independently of remote history length. Cursors
    // remain per-source and are never derived from this visible window.
    if (this->publicHistoryMessages_.size() > capacity * 4)
    {
        std::sort(this->publicHistoryMessages_.begin(),
                  this->publicHistoryMessages_.end(),
                  [](const auto &a, const auto &b) {
                      return a->serverReceivedTime < b->serverReceivedTime;
                  });
        auto visibleTime = rendered.empty()
                               ? QDateTime{}
                               : rendered.front()->serverReceivedTime;
        const auto firstVisible =
            std::lower_bound(this->publicHistoryMessages_.begin(),
                             this->publicHistoryMessages_.end(), visibleTime,
                             [](const auto &message, const auto &time) {
                                 return message->serverReceivedTime < time;
                             });
        const auto visibleIndex =
            size_t(firstVisible - this->publicHistoryMessages_.begin());
        const auto start =
            std::min(visibleIndex > capacity ? visibleIndex - capacity : 0,
                     this->publicHistoryMessages_.size() - capacity * 4);
        this->publicHistoryMessages_ = std::vector<MessagePtr>(
            this->publicHistoryMessages_.begin() + start,
            this->publicHistoryMessages_.begin() + start + capacity * 4);
        if (start != 0)
        {
            const auto &oldest = this->publicHistoryMessages_.front();
            this->publicHistoryCursor_ = {
                {"time_utc", this->publicHistoryTimestamps_.value(oldest->id)},
                {"id", oldest->id},
            };
            this->publicHistoryComplete_ = false;
        }
        QSet<QString> retained;
        for (const auto &message : this->publicHistoryMessages_)
            retained.insert(message->id);
        for (const auto &message :
             this->underlyingChannel_->getUserHistory(
                 this->userId_, Channel::HistorySelection::UserCard))
            retained.insert(message->id);
        for (auto it = this->publicHistoryTimestamps_.begin();
             it != this->publicHistoryTimestamps_.end();)
        {
            if (!retained.contains(it.key()))
            {
                this->publicHistoryIncomplete_.remove(it.key());
                it = this->publicHistoryTimestamps_.erase(it);
            }
            else
                ++it;
        }
    }
}

void UserInfoPopup::updatePublicHistoryButton()
{
    if (!this->ui_.historyButton)
    {
        return;
    }
    const bool modLogs = !this->offlinePreview_ &&
        this->canLoadMoreUsercardMessages();
    const bool available = this->canUsePublicHistory();
    const bool loading = this->publicHistoryLoading_ || this->usercardMessagesLoading_;
    this->ui_.historyButton->setEnabled(
        !loading && (modLogs || available));
    this->ui_.historyButton->setText(
        this->historyRechecking_ ? tr("Проверка…") :
        loading ? tr("Загрузка…") : tr("История"));
    this->ui_.historyButton->setToolTip(
        (!this->usercardMessagesError_.isEmpty() && modLogs
            ? uiText("Couldn't load messages. Try again.")
         : !this->publicHistoryStatus_.isEmpty() ? this->publicHistoryStatus_
         : modLogs || available
            ? uiText("Load older messages. They also load when you scroll up.")
            : uiText("No source for older messages is available")) +
        (this->publicHistoryWindowLimited_
             ? tr(" · Буфер карточки ограничен; старые строки доступны "
                  "прокруткой")
             : QString{}));
}

void UserInfoPopup::resetUsercardMessageLoader()
{
    this->refreshReplacedConnection_.reset();
    this->resetPublicHistory();
    ++this->usercardMessagesRequestGeneration_;
    this->moderationRefreshQueued_ = false;
    this->twitchLogCountKey_.clear();
    ++this->twitchLogCountGeneration_;
    this->twitchLogCountPending_ = false;
    this->publicLogCountRequested_ = false;
    this->logMessageCount_.clearTwitch();
    this->usercardMessagesCursor_.clear();
    this->usercardMessagesError_.clear();
    this->usercardMessagesLoading_ = false;
    this->usercardMessagesHasNextPage_ = true;
    this->usercardTwitchHistoryStarted_ = false;
    this->usercardTwitchHistoryAuthId_.clear();
    this->usercardMessagesChannel_.reset();
    this->updatePublicHistoryButton();
}

bool UserInfoPopup::canLoadMoreUsercardMessages() const
{
    if (this->isKick_ || this->userName_.isEmpty() || this->userId_.isEmpty() ||
        !this->underlyingChannel_)
    {
        return false;
    }

    auto *twitchChannel =
        dynamic_cast<TwitchChannel *>(this->underlyingChannel_.get());
    if (twitchChannel == nullptr || twitchChannel->roomId().isEmpty())
    {
        return false;
    }

    return usercardHistoryAuth(*twitchChannel).hasToken();
}

void UserInfoPopup::maybeStartUsercardMessageAutoLoad()
{
    if (!this->offlinePreview_ && !this->usercardTwitchHistoryAuthId_.isEmpty())
    {
        const auto *channel = dynamic_cast<TwitchChannel *>(this->underlyingChannel_.get());
        if (!channel || usercardHistoryAuth(*channel).userId != this->usercardTwitchHistoryAuthId_)
        {
            // Drop history from the previous permission context, including
            // its count and outstanding callbacks. The local buffer remains.
            this->resetUsercardMessageLoader();
            this->updateLatestMessages();
            return;
        }
    }
    if (!this->offlinePreview_ && !this->usercardTwitchHistoryStarted_ &&
        !this->publicHistoryLoading_ && !this->usercardMessagesLoading_ &&
        !this->historyRechecking_ && this->canLoadMoreUsercardMessages())
    {
        this->requestMoreUsercardMessages(false);
        return;
    }
}

void UserInfoPopup::requestMoreUsercardMessages(bool manual)
{
    if (manual && this->moderationCountsIncomplete_)
        this->scheduleModerationCountsRefresh();
    if (this->usercardMessagesLoading_ || this->publicHistoryLoading_ ||
        this->historyRechecking_)
    {
        return;
    }
    const bool modLogs = !this->offlinePreview_ && this->canLoadMoreUsercardMessages();
    const bool publicLogs = this->canUsePublicHistory();
    if (manual && (!modLogs || !this->usercardMessagesHasNextPage_) &&
        (!publicLogs || this->publicHistoryComplete_) &&
        !this->hasCachedOlderHistory() && (modLogs || publicLogs))
    {
        this->historyRechecking_ = true;
        this->historyRecheckAdded_ = false;
        this->historyRecheckFailed_ = false;
        this->historyRecheckPublicPending_ = publicLogs;
        if (modLogs)
        {
            this->usercardMessagesLoading_ = true;
            this->updatePublicHistoryButton();
            this->fetchMoreUsercardMessages(this->historyWalk_.beginTwitch({}, false, true));
        }
        else
            this->finishHistoryRecheck(false, false);
        return;
    }
    if (!modLogs ||
        !this->usercardMessagesHasNextPage_ ||
        (!manual && !this->usercardMessagesError_.isEmpty()))
    {
        if (manual || !this->historyViewportFillBlocked_)
            this->requestPublicHistory(HistoryRequest::Manual);
        return;
    }

    this->usercardMessagesError_.clear();
    if (!this->usercardTwitchHistoryStarted_)
        this->historyViewportFillBlocked_ = false;
    this->usercardTwitchHistoryStarted_ = true;
    this->usercardMessagesLoading_ = true;
    this->updateUsercardMessagesVisibility();
    this->fetchMoreUsercardMessages(this->historyWalk_.beginTwitch(
        this->usercardMessagesCursor_, manual, false));
}

void UserInfoPopup::maybeLoadMoreUsercardMessagesFromScroll()
{
    if (this->offlinePreview_ || this->usercardMessagesLoading_ ||
        this->publicHistoryLoading_ || !this->ui_.messagesPage->isVisible())
    {
        return;
    }

    auto &scrollbar = this->ui_.latestMessages->getScrollBar();
    if (scrollbar.isAtBottom() || scrollbar.getDesiredValue() >
        scrollbar.getMinimum() + usercardMessagePreloadDistance(scrollbar))
    {
        return;
    }

    this->requestMoreUsercardMessages(false);
}

void UserInfoPopup::indexUsercardHistory()
{
    auto &ids = this->historyWalk_.knownIds;
    const auto indexRows = [&ids](const auto &messages) {
        ids.reserve(ids.size() + qsizetype(messages.size()));
        for (const auto &message : messages)
        {
            if (!message->id.isEmpty())
            {
                ids.insert(message->id);
            }
        }
    };
    indexRows(this->publicHistoryMessages_);
    if (this->usercardMessagesChannel_)
    {
        indexRows(this->usercardMessagesChannel_->getMessageSnapshot());
    }
    indexRows(this->underlyingChannel_->getUserHistory(
        this->userId_, Channel::HistorySelection::Author));
}

void UserInfoPopup::fetchMoreUsercardMessages(int emptyPageSkipsLeft, QString recheckCursor)
{
    auto *twitchChannel =
        dynamic_cast<TwitchChannel *>(this->underlyingChannel_.get());
    if (twitchChannel == nullptr)
    {
        this->usercardMessagesLoading_ = false;
        if (this->historyRechecking_)
        {
            this->finishHistoryRecheck(false, true);
            return;
        }
        this->updateUsercardMessagesVisibility();
        return;
    }

    const auto auth = usercardHistoryAuth(*twitchChannel);
    if (!auth.hasToken())
    {
        this->usercardMessagesError_ =
            uiText("No saved Chatterino Noctis moderator login found.");
        this->usercardMessagesLoading_ = false;
        if (this->historyRechecking_)
        {
            this->finishHistoryRecheck(false, true);
            return;
        }
        this->updateUsercardMessagesVisibility();
        this->requestPublicHistory(HistoryRequest::Manual);
        return;
    }

    this->usercardTwitchHistoryAuthId_ = auth.userId;
    const auto generation = this->usercardMessagesRequestGeneration_;
    const auto channelId = twitchChannel->roomId();
    const auto channelName = twitchChannel->getName();
    const auto targetUserId = this->userId_;
    const bool recheck = this->historyRechecking_;
    // Rechecking an exhausted history must start at the newest page, not at
    // the saved pagination cursor for older messages.
    const auto cursor = recheck ? recheckCursor : this->usercardMessagesCursor_;
    const QPointer<UserInfoPopup> self(this);
    const auto currentRequest = [self, generation, channelId, targetUserId,
                                 authId = auth.userId] {
        if (!self || generation != self->usercardMessagesRequestGeneration_ ||
            self->userId_ != targetUserId)
            return false;
        const auto *channel = dynamic_cast<TwitchChannel *>(self->underlyingChannel_.get());
        if (!channel || channel->roomId() != channelId ||
            usercardHistoryAuth(*channel).userId != authId)
        {
            self->resetUsercardMessageLoader();
            self->updateLatestMessages();
            return false;
        }
        return true;
    };

    TwitchGql::getUsercardMessagesBySender(
        channelId, targetUserId, cursor, auth.token, this,
        [self, currentRequest, targetUserId, channelName, recheck,
         emptyPageSkipsLeft](GqlUsercardMessagePage page) {
            if (!currentRequest())
            {
                return;
            }

            const bool stalled = page.hasNextPage &&
                !self->historyWalk_.advanceTwitch(page.nextCursor);
            if (!recheck && !stalled)
            {
                self->usercardMessagesHasNextPage_ = page.hasNextPage;
                if (page.hasNextPage)
                    self->usercardMessagesCursor_ = page.nextCursor;
            }

            if (!self->usercardMessagesChannel_)
            {
                self->usercardMessagesChannel_ =
                    std::make_shared<TwitchChannel>(channelName);
                self->ui_.latestMessages->setChannel(
                    self->usercardMessagesChannel_);
                self->ui_.latestMessages->setSourceChannel(
                    self->underlyingChannel_);
            }

            std::vector<MessagePtr> messages;
            messages.reserve(static_cast<size_t>(page.messages.size()));
            QHash<QString, GqlUsercardMessage> needsDecorations;
            auto *renderChannel =
                dynamic_cast<TwitchChannel *>(self->underlyingChannel_.get());
            using CountSource = publiclogs::MessageCount::Source;
            if (!page.hasNextPage || !page.messages.isEmpty())
                self->logMessageCount_.markAvailable(CountSource::Twitch);
            auto &known = self->historyWalk_.knownIds;
            if (known.isEmpty())
            {
                self->indexUsercardHistory();
            }
            const auto previouslyKnown = recheck ? known : QSet<QString>{};
            bool overlapped = false;
            for (auto it = page.messages.crbegin(); it != page.messages.crend();
                 ++it)
            {
                const auto sentAt = parseIvrTimestamp(it->sentAt);
                if (it->id.isEmpty() || !sentAt.isValid() ||
                    (!it->senderId.isEmpty() && it->senderId != targetUserId))
                {
                    continue;
                }
                self->logMessageCount_.observeMessage(it->id, CountSource::Twitch);
                if (known.contains(it->id))
                {
                    overlapped |= previouslyKnown.contains(it->id);
                    continue;
                }
                known.insert(it->id);
                needsDecorations.insert(it->id, *it);

                messages.push_back(makeUsercardModLogMessage(
                    *it, renderChannel, channelName, targetUserId,
                    self->historyProfileDisplayName_));
            }

            self->refreshLogMessageCount();
            if (self->historyRechecking_)
            {
                if (!messages.empty())
                {
                    self->publicHistoryMessages_.insert(
                        self->publicHistoryMessages_.end(), messages.begin(), messages.end());
                    self->rebuildPublicHistoryView(true);
                    self->requestUsercardHistoryDecorations(std::move(needsDecorations));
                }
                self->historyRecheckAdded_ |= !messages.empty();
                if (!stalled && page.hasNextPage && !overlapped && emptyPageSkipsLeft > 0)
                {
                    self->fetchMoreUsercardMessages(emptyPageSkipsLeft - 1, page.nextCursor);
                    return;
                }
                self->usercardMessagesLoading_ = false;
                self->finishHistoryRecheck(!messages.empty(), page.hasNextPage && !overlapped);
                return;
            }
            if (!messages.empty())
            {
                self->publicHistoryMessages_.insert(
                    self->publicHistoryMessages_.end(), messages.begin(), messages.end());
                self->rebuildPublicHistoryView(true);
                self->requestUsercardHistoryDecorations(std::move(needsDecorations));
                self->usercardMessagesLoading_ = false;
                self->usercardMessagesError_.clear();
                self->updateUsercardMessagesVisibility();
                self->scheduleHistoryViewportFill();
                QTimer::singleShot(0, self.data(), [self] {
                    if (self)
                    {
                        self->maybeLoadMoreUsercardMessagesFromScroll();
                    }
                });
                return;
            }

            if (!stalled && self->usercardMessagesHasNextPage_ && emptyPageSkipsLeft > 0)
            {
                self->fetchMoreUsercardMessages(emptyPageSkipsLeft - 1);
                return;
            }

            self->usercardMessagesLoading_ = false;
            if (self->usercardMessagesHasNextPage_)
                self->usercardMessagesError_ =
                    uiText("Twitch returned no new messages. Use History to retry.");
            self->updateUsercardMessagesVisibility();
            if (!page.hasNextPage)
            {
                self->requestMoreUsercardMessages(false);
            }
        },
        [self, currentRequest](const QString &error) {
            if (!currentRequest())
            {
                return;
            }

            qCWarning(chatterinoWidget)
                << "Failed to load usercard messages:" << error;
            self->usercardMessagesError_ = uiText("Could not load Twitch history. Use History to retry.");
            self->usercardMessagesLoading_ = false;
            if (self->historyRechecking_)
            {
                self->finishHistoryRecheck(false, true);
                return;
            }
            self->updateUsercardMessagesVisibility();
            self->requestMoreUsercardMessages(false);
        });
}

bool UserInfoPopup::applyResolvedTwitchIdentity(const HelixUser &user)
{
    if (user.id.isEmpty() || (!this->userId_.isEmpty() && this->userId_ != user.id))
    {
        return false;
    }

    const bool loginChanged = this->userName_ != user.login;
    if (this->userId_ != user.id || loginChanged)
    {
        // A name-only card can resolve its UID without a login change.
        // Discard roles inferred by name before using the verified identity.
        this->userId_ = user.id;
#ifdef NOCTIS_PUBLIC_RELAY
        if (!this->offlinePreview_)
            chatBanVisibility().bind(this->ui_.banTab, this->userId_);
#endif
        this->userName_ = user.login;
        if (loginChanged)
        {
            this->ui_.nameLabel->setText(user.login);
        }
        this->isMod_ = false;
        this->refreshTargetModerationStatus();
        this->userStateChanged_.invoke();
        if (loginChanged)
        {
            this->refreshSeventvPaint();
        }
    }
    return true;
}

void UserInfoPopup::updateUserData()
{
    this->ui_.userlogsLabel->setVisible(true);

    std::weak_ptr<bool> hack = this->lifetimeHack_;
    const auto requestGeneration = ++this->userDataRequestGeneration_;
    const auto isCurrentRequest = [this, hack, requestGeneration] {
        return hack.lock() &&
               requestGeneration == this->userDataRequestGeneration_;
    };
    auto currentUser = getApp()->getAccounts()->twitch.getCurrent();

    const auto onUserFetchFailed = [this, isCurrentRequest] {
        if (!isCurrentRequest())
        {
            return;
        }

        // this can occur when the account doesn't exist.
        if (getSettings()->showUsercardFollowerCount)
        {
            this->ui_.followerCountLabel->setText(
                uiText(TEXT_FOLLOWERS).arg(uiText(TEXT_UNAVAILABLE)));
            this->ui_.followerCountLabel->setVisible(true);
        }
        if (getSettings()->showUsercardCreatedDate)
        {
            this->ui_.createdDateLabel->setText(
                uiText(TEXT_CREATED).arg(uiText(TEXT_UNAVAILABLE)));
            this->ui_.createdDateLabel->setVisible(true);
        }

        this->ui_.nameLabel->setText(this->userName_.isEmpty()
                                         ? this->loginHint_
                                         : this->userName_);

        this->ui_.userIDLabel->setText(uiText(TEXT_USER_ID) %
                                       (this->userId_.isEmpty()
                                            ? uiText(TEXT_UNAVAILABLE)
                                            : this->userId_));
        this->ui_.userIDLabel->setProperty("copy-text", this->userId_);

        if (getSettings()->showUsercardFollowage)
        {
            this->ui_.followageLabel->setText({});
        }
        if (getSettings()->showUsercardSubage)
        {
            this->ui_.subageLabel->setText({});
        }
        this->hideUsercardSubGiftRow();
        if (getSettings()->showUsercardChatterCount)
        {
            this->ui_.chatterCountLabel->setText(uiText("Chatters: ") %
                                                 uiText(TEXT_UNAVAILABLE));
        }
        if (getSettings()->showUsercardLastLive)
        {
            this->ui_.lastLiveLabel->setText(uiText("Last live: ") % uiText(TEXT_UNAVAILABLE));
        }
        if (getSettings()->showUsercardColor)
        {
            this->ui_.userColorRow->setProperty("copy-color", {});
            this->ui_.userColorRow->setProperty("swatch-color", {});
            this->ui_.userColorLabel->setText(uiText("Color: ") % uiText(TEXT_UNAVAILABLE));
            this->updateUsercardStatusIcons();
        }
        if (getSettings()->showUsercardStatus)
        {
            this->ui_.statusLabel->setText(uiText("Status: ") % uiText(TEXT_UNAVAILABLE));
        }
        if (getSettings()->showPronouns && this->ui_.pronounsLabel)
        {
            this->ui_.pronounsLabel->setText(
                uiText(TEXT_PRONOUNS).arg(uiText(TEXT_UNSPECIFIED)));
        }

        this->seventvUserRequestGeneration_++;
        this->seventvUserID_.clear();
        this->seventvUserLookupInFlight_ = false;
        this->seventvUserLookupFinished_ = true;
        this->refreshSevenTVUserButtonVisibility();
    };
    // A message already supplies the Twitch ID and login. The GQL query
    // verifies that pair independently, so it needn't wait for Helix.
    const auto earlyLogin = this->userId_.isEmpty() ? QString{} : this->userName_;
    if (!earlyLogin.isEmpty())
        this->requestEarnedBadges();
    const auto onUserFetched = [this, isCurrentRequest, earlyLogin,
                                onUserFetchFailed,
                                currentUser](const HelixUser &user) {
        if (!isCurrentRequest())
        {
            return;
        }
        if (!this->applyResolvedTwitchIdentity(user))
        {
            onUserFetchFailed();
            return;
        }

        this->refreshUsercardModerationCounts();
        this->ui_.rolesPage->setTarget(user.id, user.login);
        this->historyProfileDisplayName_ = user.displayName;
        this->refreshFollowingStatus(false);
        this->updateUsercardFollowButton();

        // Upgrade a provisional name-only buffer to a strict UID-filtered one.
        this->updateLatestMessages();
        this->refreshPublicHistoryColors();
        this->updateQuickActions();

        this->resetNameHistory();
        this->updatePublicHistoryButton();
        this->maybeStartUsercardMessageAutoLoad();
        this->helixAvatarUrl_ = user.profileImageUrl;
        this->updateAvatarUrl();
        this->updateNotes();

        const auto label = setTwitchUsercardName(
            *this->ui_.nameLabel, *this->ui_.localizedNameLabel,
            *this->ui_.localizedNameCopyButton, user.login, user.displayName);
        this->scheduleExpandedBadgeFit();

        this->setWindowTitle(uiText(TEXT_TITLE).arg(
            label, this->underlyingChannel_->getName()));
        if (getSettings()->showUsercardCreatedDate)
        {
            auto createdAt =
                QDateTime::fromString(user.createdAt, Qt::ISODateWithMs);
            this->ui_.createdDateLabel->setText(
                formatAccountCreated(createdAt));
            this->ui_.createdDateLabel->setToolTip(
                formatLongFriendlyDuration(createdAt,
                                           QDateTime::currentDateTimeUtc()) +
                uiText(u" ago"_s));
            this->ui_.createdDateLabel->setMouseTracking(true);
            this->ui_.createdDateLabel->setVisible(true);
        }
        this->ui_.userIDLabel->setText(uiText(TEXT_USER_ID) % user.id);
        this->ui_.userIDLabel->setProperty("copy-text", user.id);

        this->loadCurrentAvatar();
        this->loadProfileBanner(user.offlineImageUrl);
        this->updateObservedBadges();
        if (this->userName_ != earlyLogin)
            this->requestEarnedBadges();

        if (getSettings()->showUsercardFollowerCount)
        {
            getHelix()->getChannelFollowers(
                user.id, {},
                [this, isCurrentRequest](const auto &followers) {
                    if (!isCurrentRequest() ||
                        !getSettings()->showUsercardFollowerCount)
                    {
                        return;
                    }
                    this->ui_.followerCountLabel->setText(
                        uiText(TEXT_FOLLOWERS).arg(localizeNumbers(followers.total)));
                    this->ui_.followerCountLabel->setVisible(true);
                },
                [this, isCurrentRequest](const auto &errorMessage) {
                    qCWarning(chatterinoTwitch)
                        << "Error getting followers:" << errorMessage;
                    if (!isCurrentRequest() ||
                        !getSettings()->showUsercardFollowerCount)
                    {
                        return;
                    }
                    this->ui_.followerCountLabel->setText(
                        uiText(TEXT_FOLLOWERS).arg(uiText(TEXT_UNAVAILABLE)));
                    this->ui_.followerCountLabel->setVisible(true);
                });
        }
        getHelix()->getStreamById(
            user.id,
            [this, isCurrentRequest](bool isLive, const auto &stream) {
                if (!isCurrentRequest())
                {
                    return;
                }

                if (isLive)
                {
                    this->isUserLive_ = true;
                    this->liveViewerCount_ = stream.viewerCount;
                }
                else
                {
                    this->isUserLive_ = false;
                    this->liveViewerCount_ = 0;
                }
                this->updateLiveIndicatorDisplay();
            },
            [id{user.id}]() {
                qCWarning(chatterinoWidget)
                    << "Failed to get stream for user ID" << id;
            },
            []() {});

        // get ignore state
        bool isIgnoring = currentUser->blockedUserIds().contains(user.id);

        // get ignoreHighlights state
        bool isIgnoringHighlights = false;
        const auto &vector = getSettings()->blacklistedUsers.raw();
        for (const auto &blockedUser : vector)
        {
            if (this->userName_ == blockedUser.getPattern())
            {
                isIgnoringHighlights = true;
                break;
            }
        }
        if (getSettings()->isBlacklistedUser(this->userName_) &&
            !isIgnoringHighlights)
        {
            this->ui_.ignoreHighlights->setToolTip(uiText("Name matched by regex"));
        }
        else
        {
            this->ui_.ignoreHighlights->setEnabled(true);
        }
        this->ui_.block->setChecked(isIgnoring);
        this->ui_.block->setEnabled(true);
        this->ui_.ignoreHighlights->setChecked(isIgnoringHighlights);
        this->ui_.notesAdd->setEnabled(true);

        auto type = this->underlyingChannel_->getType();

        if (type == Channel::Type::Twitch)
        {
            auto *followChannel =
                dynamic_cast<TwitchChannel *>(this->underlyingChannel_.get());
            const auto account = getApp()->getAccounts()->twitch.getCurrent();
            const bool ownCard = account && !account->isAnon() &&
                                 user.id == account->getUserId();
            const bool followageViaHelix =
                followChannel &&
                followChannel->hasModRights() &&
                !followChannel->roomId().isEmpty();
            const bool followageViaIvr =
                !ownCard && !followageViaHelix &&
                getSettings()->showUsercardFollowage;

            // get subage
            if (getSettings()->showUsercardSubage ||
                getSettings()->showUsercardSubGiftGifter || followageViaIvr)
            {
                getIvr()->getSubage(
                    this->userName_, this->underlyingChannel_->getName(),
                    [this, isCurrentRequest,
                     followageViaIvr](const IvrSubage &subageInfo) {
                        if (!isCurrentRequest())
                        {
                            return;
                        }

                        if (followageViaIvr)
                        {
                            auto followed = QDateTime::fromString(
                                subageInfo.followedAt, Qt::ISODateWithMs);
                            if (!followed.isValid())
                            {
                                followed = QDateTime::fromString(
                                    subageInfo.followedAt, Qt::ISODate);
                            }
                            this->setUsercardFollowage(
                                followed.isValid()
                                    ? std::optional<QDateTime>(followed)
                                    : std::nullopt);
                        }

                        if (!getSettings()->showUsercardSubage)
                        {
                            this->ui_.subageLabel->setText({});
                            this->ui_.subageRow->setVisible(false);
                            this->ui_.subageIcon->setVisible(false);
                            this->updateUsercardSubGiftRow(subageInfo);
                            return;
                        }

                        if (subageInfo.isSubHidden)
                        {
                            this->ui_.subageLabel->setText(
                                tr("Сведения о подписке скрыты"));
                            this->updateUsercardStatusIcons();
                            this->ui_.subageRow->setVisible(true);
                            this->ui_.subageIcon->setVisible(false);
                        }
                        else if (subageInfo.isSubbed)
                        {
                            auto subageText =
                                tr("Подписка T%1 — %2")
                                    .arg(subageInfo.subTier.left(1),
                                         formatRussianMonths(
                                             subageInfo.totalSubMonths));
                            if (getSettings()->showUsercardSubageRelativeTime)
                            {
                                subageText += formatUsercardYearsMonths(
                                    subageInfo.totalSubMonths);
                            }
                            this->ui_.subageLabel->setText(subageText);
                            this->updateUsercardStatusIcons();
                            this->ui_.subageRow->setVisible(true);
                            this->ui_.subageIcon->setVisible(true);
                        }
                        else if (subageInfo.totalSubMonths)
                        {
                            auto subageText =
                                tr("Подписка была — %1")
                                    .arg(formatRussianMonths(
                                        subageInfo.totalSubMonths));
                            if (getSettings()->showUsercardSubageRelativeTime)
                            {
                                subageText += formatUsercardYearsMonths(
                                    subageInfo.totalSubMonths);
                            }
                            this->ui_.subageLabel->setText(subageText);
                            this->updateUsercardStatusIcons();
                            this->ui_.subageRow->setVisible(true);
                            this->ui_.subageIcon->setVisible(true);
                        }
                        else
                        {
                            this->ui_.subageLabel->setText(
                                tr("Подписка не найдена"));
                            this->ui_.subageRow->setVisible(true);
                            this->ui_.subageIcon->setVisible(false);
                        }

                        this->updateUsercardSubGiftRow(subageInfo);
                    },
                    [this, isCurrentRequest, followageViaIvr] {
                        if (!isCurrentRequest())
                        {
                            return;
                        }

                        if (followageViaIvr)
                        {
                            this->setUsercardFollowage(std::nullopt);
                        }
                        if (getSettings()->showUsercardSubage)
                        {
                            this->ui_.subageLabel->setText(
                                tr("Нет информации"));
                            this->ui_.subageRow->setVisible(true);
                            this->ui_.subageIcon->setVisible(false);
                        }
                        if (getSettings()->showUsercardSubGiftGifter)
                        {
                            this->hideUsercardSubGiftRow();
                        }
                    });
            }

            // get followage
            if (getSettings()->showUsercardFollowage)
            {
                if (ownCard)
                {
                    const auto isOwnRequest = [isCurrentRequest, id = user.id] {
                        if (!isCurrentRequest())
                        {
                            return false;
                        }
                        const auto current =
                            getApp()->getAccounts()->twitch.getCurrent();
                        return current && !current->isAnon() &&
                               current->getUserId() == id;
                    };
                    const auto failed = [this, isOwnRequest] {
                        if (isOwnRequest())
                        {
                            this->setUsercardFollowage(
                                std::nullopt, uiText("Could not load your follow date"));
                        }
                    };
                    const auto lookup = [this, isOwnRequest, failed, id = user.id](
                                            const QString &channelId) {
                        if (!isOwnRequest())
                        {
                            return;
                        }
                        getHelix()->getFollowedChannel(
                            id, channelId, this,
                            [this, isOwnRequest](const auto &follow) {
                                if (!isOwnRequest())
                                {
                                    return;
                                }
                                if (!follow)
                                {
                                    this->setUsercardFollowage(
                                        std::nullopt, uiText("You do not follow this channel"));
                                }
                                else
                                {
                                    this->setUsercardFollowage(
                                        follow->followedAt, uiText("Could not load your follow date"));
                                }
                            },
                            [failed](const QString &) { failed(); });
                    };
                    if (followChannel && !followChannel->roomId().isEmpty())
                    {
                        lookup(followChannel->roomId());
                    }
                    else
                    {
                        getHelix()->getUserByName(
                            this->underlyingChannel_->getName(),
                            [lookup](const HelixUser &channel) { lookup(channel.id); },
                            failed);
                    }
                }
                else if (followageViaHelix)
                {
                    getHelix()->getChannelFollowers(
                        followChannel->roomId(), user.id,
                        [this, isCurrentRequest](const auto &response) {
                            if (!isCurrentRequest() ||
                                !getSettings()->showUsercardFollowage)
                            {
                                return;
                            }

                            if (response.specifiedFollower)
                            {
                                this->setUsercardFollowage(
                                    response.specifiedFollower->followedAt);
                            }
                            else
                            {
                                this->setUsercardFollowage(std::nullopt, uiText("Follow not found"));
                            }
                        },
                        [this, isCurrentRequest](const auto &errorMessage) {
                            qCWarning(chatterinoTwitch)
                                << "Error getting follow age:" << errorMessage;
                            if (!isCurrentRequest() ||
                                !getSettings()->showUsercardFollowage)
                            {
                                return;
                            }

                            this->setUsercardFollowage(std::nullopt, uiText("Could not load follow date"));
                        });
                }
            }

            getIvr()->getUser(
                user.login,
                [this, isCurrentRequest](const IvrUserProfile &profile) {
                    if (!isCurrentRequest())
                    {
                        return;
                    }

                    this->applyIvrUserProfile(profile);
                },
                [this, isCurrentRequest] {
                    if (!isCurrentRequest())
                    {
                        return;
                    }

                    if (getSettings()->showUsercardChatterCount)
                    {
                        this->ui_.chatterCountLabel->setText(uiText("Chatters: ") %
                                                             uiText(TEXT_UNAVAILABLE));
                    }
                    if (getSettings()->showUsercardLastLive)
                    {
                        this->ui_.lastLiveLabel->setText(uiText("Last live: ") %
                                                         uiText(TEXT_UNAVAILABLE));
                    }
                    if (getSettings()->showUsercardColor)
                    {
                        this->ui_.userColorRow->setProperty("copy-color", {});
                        this->ui_.userColorRow->setProperty("swatch-color", {});
                        this->ui_.userColorLabel->setText(uiText("Color: ") %
                                                          uiText(TEXT_UNAVAILABLE));
                        this->updateUsercardStatusIcons();
                    }
                    if (getSettings()->showUsercardStatus)
                    {
                        this->ui_.statusLabel->setText(uiText("Status: ") %
                                                       uiText(TEXT_UNAVAILABLE));
                    }
                });
        }

        // get roles
        getIvr()->getUserRoles(
            this->userName_,
            [this, isCurrentRequest](const IvrResolve &userInfo) {
                if (!isCurrentRequest())
                {
                    return;
                }

                QString rolesString = "";

                if (userInfo.isBot)
                {
                    rolesString += "Bot ";
                }
                if (userInfo.isPartner)
                {
                    rolesString += "Partner ";
                }
                if (userInfo.isAffiliate)
                {
                    rolesString += "Affiliate ";
                }
                if (userInfo.isStaff)
                {
                    rolesString += "Staff ";
                }
                if (userInfo.isExStaff)
                {
                    rolesString += "Ex-Staff ";
                }

                this->ui_.rolesLabel->setText((rolesString));

                if (userInfo.chatterCount >= 0)
                {
                    this->ui_.chatterCountLabel->setText(uiText(TEXT_CHATTERS).arg(
                        localizeNumbers(userInfo.chatterCount)));
                }
                else
                {
                    this->ui_.chatterCountLabel->setText(
                        uiText(TEXT_CHATTERS).arg(uiText(TEXT_UNAVAILABLE)));
                }

                if (!userInfo.lastBroadcastStartedAt.isEmpty())
                {
                    this->ui_.lastLiveLabel->setText(uiText(TEXT_LAST_LIVE).arg(
                        userInfo.lastBroadcastStartedAt.section("T", 0, 0)));
                    this->ui_.lastLiveLabel->setToolTip(
                        formatLongFriendlyDuration(
                            QDateTime::fromString(
                                userInfo.lastBroadcastStartedAt,
                                Qt::ISODateWithMs),
                            QDateTime::currentDateTimeUtc()) +
                        uiText(u" ago"_s));
                    this->ui_.lastLiveLabel->setMouseTracking(true);
                }
                else
                {
                    this->ui_.lastLiveLabel->setText(
                        uiText(TEXT_LAST_LIVE).arg(uiText(TEXT_UNAVAILABLE)));
                }

                if (!userInfo.chatColor.isEmpty())
                {
                    this->ui_.userColorRow->setProperty("copy-color",
                                                        userInfo.chatColor);
                    this->ui_.userColorRow->setProperty("swatch-color",
                                                        userInfo.chatColor);
                    this->ui_.userColorLabel->setText(
                        uiText(TEXT_COLOR).arg(userInfo.chatColor));
                    this->updateUsercardStatusIcons();
                    this->refreshPublicHistoryColors();
                }
                else
                {
                    this->ui_.userColorRow->setProperty("copy-color", {});
                    this->ui_.userColorRow->setProperty("swatch-color", {});
                    this->ui_.userColorLabel->setText(
                        uiText(TEXT_COLOR).arg(uiText(TEXT_UNAVAILABLE)));
                    this->updateUsercardStatusIcons();
                }
            },
            [] {});

        // get pronouns
        if (getSettings()->showPronouns)
        {
            getApp()->getPronouns()->getUserPronoun(
                user.login,
                [this, isCurrentRequest](const auto userPronoun) {
                    runInGuiThread([this, isCurrentRequest,
                                    userPronoun = std::move(userPronoun)]() {
                        if (!isCurrentRequest() ||
                            this->ui_.pronounsLabel == nullptr)
                        {
                            return;
                        }
                        if (!userPronoun.isUnspecified())
                        {
                            this->ui_.pronounsLabel->setText(
                                uiText(TEXT_PRONOUNS).arg(userPronoun.format()));
                        }
                        else
                        {
                            this->ui_.pronounsLabel->setText(
                                uiText(TEXT_PRONOUNS).arg(uiText(TEXT_UNSPECIFIED)));
                        }
                    });
                },
                [this, isCurrentRequest]() {
                    runInGuiThread([this, isCurrentRequest]() {
                        qCWarning(chatterinoTwitch) << "Error getting pronouns";
                        if (!isCurrentRequest())
                        {
                            return;
                        }
                        this->ui_.pronounsLabel->setText(
                            uiText(TEXT_PRONOUNS).arg(uiText(TEXT_UNSPECIFIED)));
                    });
                });
        }
    };

    if (!this->userId_.isEmpty())
    {
        getHelix()->getUserById(this->userId_, onUserFetched,
                                onUserFetchFailed);
    }
    else
    {
        getHelix()->getUserByName(this->userName_, onUserFetched,
                                  onUserFetchFailed);
    }

    this->ui_.block->setEnabled(false);
    this->ui_.ignoreHighlights->setEnabled(false);
    this->ui_.notesAdd->setEnabled(false);

    bool isMyself =
        getApp()->getAccounts()->twitch.getCurrent()->getUserName().compare(
            this->userName_, Qt::CaseInsensitive) == 0;
    this->ui_.block->setVisible(!isMyself);
    this->ui_.ignoreHighlights->setVisible(!isMyself);
}

void UserInfoPopup::loadAvatar(const QString &userID, const QString &pictureURL,
                               bool isKick)
{
    const auto generation = this->userDataRequestGeneration_;
    this->helixAvatarUrl_ = pictureURL;
    this->updateAvatarUrl();
    requestStaticAvatar(this, pictureURL, [this, generation, pictureURL] {
        return generation == this->userDataRequestGeneration_ &&
               pictureURL == this->helixAvatarUrl_;
    }, [this](QPixmap avatar) {
        // Keep the fallback ready for a manual switch without painting over
        // a 7TV avatar that finished first.
        this->avatarPixmap_ = std::move(avatar);
        if (this->isTwitchAvatarShown_)
        {
            this->ui_.avatarButton->setPixmap(this->avatarPixmap_);
        }
    });

    if (getSettings()->displaySevenTVAnimatedProfile ||
        getSettings()->showSevenTVUsercardButton)
    {
        this->loadSevenTVAvatar(userID, isKick);
    }
}

void UserInfoPopup::loadSevenTVAvatar(const QString &userID, bool isKick,
                                      bool allowAvatarDownload)
{
    const auto generation = ++this->seventvUserRequestGeneration_;
    if (userID.isEmpty())
    {
        this->seventvUserID_.clear();
        this->seventvUserLookupInFlight_ = false;
        this->seventvUserLookupFinished_ = true;
        this->refreshSevenTVUserButtonVisibility();
        return;
    }

    auto fmt = isKick ? SEVENTV_KICK_USER_API : SEVENTV_TWITCH_USER_API;
    const auto cacheKey = sevenTVUserCacheKey(userID, isKick);
    const auto cachedIt = sevenTVUserIDCache().constFind(cacheKey);
    const bool hadCachedUserID =
        cachedIt != sevenTVUserIDCache().constEnd() && !cachedIt->isEmpty();
    const bool needsAvatar =
        allowAvatarDownload && getSettings()->displaySevenTVAnimatedProfile;

    if (cachedIt != sevenTVUserIDCache().constEnd())
    {
        this->seventvUserID_ = *cachedIt;
        this->seventvUserLookupInFlight_ = false;
        this->seventvUserLookupFinished_ = true;
        this->refreshSevenTVUserButtonVisibility();

        if (!needsAvatar || this->seventvUserID_.isEmpty())
        {
            return;
        }
    }
    else
    {
        this->seventvUserID_.clear();
        this->seventvUserLookupInFlight_ = true;
        this->seventvUserLookupFinished_ = false;
        this->refreshSevenTVUserButtonVisibility();
    }

    NetworkRequest(fmt.arg(userID))
        .timeout(20000)
        .onSuccess([this, hack = std::weak_ptr<bool>(this->lifetimeHack_),
                    generation, cacheKey,
                    allowAvatarDownload](const NetworkResult &result) {
            if (!hack.lock() ||
                generation != this->seventvUserRequestGeneration_)
            {
                return;
            }

            const auto root = result.parseJson();
            const auto userObj = root["user"].toObject();
            this->seventvUserID_ = userObj["id"].toString();
            if (!this->seventvUserID_.isEmpty())
            {
                sevenTVUserIDCache().insert(cacheKey, this->seventvUserID_);
            }
            this->seventvUserLookupInFlight_ = false;
            this->seventvUserLookupFinished_ = true;
            this->refreshSevenTVUserButtonVisibility();

            if (!allowAvatarDownload ||
                !getSettings()->displaySevenTVAnimatedProfile)
            {
                return;
            }

            auto url = userObj["avatar_url"].toString();

            if (url.isEmpty())
            {
                return;
            }
            if (!url.startsWith(u"https:"))
            {
                url.prepend(u"https:");
            }
            this->seventvAvatarUrl_ = url;
            if (this->helixAvatarUrl_ == this->seventvAvatarUrl_)
            {
                return;
            }

            auto dotIdx = url.lastIndexOf('.') + 1;
            QByteArray format;
            if (dotIdx > 0)
            {
                auto end = url.size();
                auto queryIdx = url.lastIndexOf('?');
                if (queryIdx > dotIdx)
                {
                    end = queryIdx;
                }
                format = QStringView(url).sliced(dotIdx, end - dotIdx).toUtf8();
            }

            const auto filename =
                getApp()->getPaths().cacheDirectory() + "/" + hashUrl(url);
            const auto current = [this, generation, url] {
                return generation == this->seventvUserRequestGeneration_ &&
                       this->seventvAvatarUrl_ == url &&
                       getSettings()->displaySevenTVAnimatedProfile;
            };
            runAvatarTask<QByteArray>(this,
                [filename] { return readAvatarCache(filename); },
                [this, current, filename, format, url](const QByteArray &cached) {
                    if (!current() || (!cached.isEmpty() &&
                                       this->setSevenTVAvatar(cached, format)))
                    {
                        return;
                    }
                    NetworkRequest(url).caller(this).timeout(15000)
                        .onSuccess([this, current, filename, format](const NetworkResult &result) {
                            if (!current())
                            {
                                return;
                            }
                            const auto data = result.getData();
                            if (this->setSevenTVAvatar(data, format))
                            {
                                cacheAvatar(data, filename);
                            }
                        })
                        .onError([current](const NetworkResult &result) {
                            if (current())
                            {
                                qCWarning(chatterinoSeventv)
                                    << "Error fetching Profile Picture:" << result.error();
                            }
                        })
                        .execute();
                });

            return;
        })
        .onError([this, hack = std::weak_ptr<bool>(this->lifetimeHack_),
                  generation, cacheKey,
                  hadCachedUserID](const NetworkResult &result) {
            if (!hack.lock() ||
                generation != this->seventvUserRequestGeneration_)
            {
                return;
            }

            const auto status = result.status();
            if (status && *status == 404)
            {
                sevenTVUserIDCache().insert(cacheKey, {});
            }
            else if (hadCachedUserID)
            {
                return;
            }

            this->seventvUserID_.clear();
            this->seventvUserLookupInFlight_ = false;
            this->seventvUserLookupFinished_ = true;
            this->refreshSevenTVUserButtonVisibility();
        })
        .execute();
}

bool UserInfoPopup::setSevenTVAvatar(const QByteArray &data,
                                     const QByteArray &format)
{
    // Use the movie's own first frame to validate the image. Reading it once
    // with an independent QImageReader would decode the same frame twice.
    auto *buffer = new QBuffer();
    buffer->setData(data);
    buffer->open(QIODevice::ReadOnly);
    auto *movie = new QMovie(buffer, format, this);
    buffer->setParent(movie);
    if (!movie->isValid() || !movie->jumpToFrame(0))
    {
        qCWarning(chatterinoSeventv)
            << "Error reading Profile Picture, " << movie->lastErrorString();
        movie->deleteLater();
        return false;
    }

    if (this->seventvAvatar_)
    {
        this->seventvAvatar_->stop();
        this->seventvAvatar_->deleteLater();
    }
    QObject::connect(movie, &QMovie::frameChanged, this, [this, movie] {
        if (movie != this->seventvAvatar_ || this->isTwitchAvatarShown_)
        {
            return;
        }
        this->ui_.avatarButton->setPixmap(movie->currentPixmap());
    });

    this->seventvAvatar_ = movie;
    this->isTwitchAvatarShown_ = false;
    this->ui_.avatarButton->setPixmap(movie->currentPixmap());
    movie->start();
    this->ui_.switchAvatars->show();
    this->ui_.switchAvatars->setText(uiText(u"Show ") % this->platformName());
    this->updateAvatarUrl();
    return true;
}

void UserInfoPopup::updateNotes()
{
    static QRegularExpression onlySpaceRegex{"^\\s*$"};

    auto userData = getApp()->getUserData()->getUser(this->userId_);
    if (!userData.has_value() ||
        onlySpaceRegex.match(userData->notes).hasMatch())
    {
        this->ui_.notesPreview->setText("");
        this->ui_.notesPreview->setVisible(false);
        return;
    }

    this->ui_.notesPreview->setText(userData->notes);
    this->ui_.notesPreview->setVisible(true);
}

void UserInfoPopup::updateKickUserData()
{
    assert(this->isKick_);

    auto onChannelFetchFailed = [](UserInfoPopup *self) {
        // this can occur when the account doesn't exist.
        if (getSettings()->showUsercardFollowerCount)
        {
            self->ui_.followerCountLabel->setText(
                uiText(TEXT_FOLLOWERS).arg(uiText(TEXT_UNAVAILABLE)));
            self->ui_.followerCountLabel->setVisible(true);
        }
        if (getSettings()->showUsercardCreatedDate)
        {
            self->ui_.createdDateLabel->setText(
                uiText(TEXT_CREATED).arg(uiText(TEXT_UNAVAILABLE)));
            self->ui_.createdDateLabel->setVisible(true);
        }

        self->ui_.nameLabel->setText(self->userName_);

        self->ui_.userIDLabel->setText(uiText(u"ID ") % uiText(TEXT_UNAVAILABLE));
        self->ui_.userIDLabel->setProperty("copy-text",
                                           uiText(TEXT_UNAVAILABLE));

        self->seventvUserRequestGeneration_++;
        self->seventvUserID_.clear();
        self->seventvUserLookupInFlight_ = false;
        self->seventvUserLookupFinished_ = true;
        self->refreshSevenTVUserButtonVisibility();
    };
    auto fetchDefaultAvatar = [](UserInfoPopup *self) {
        // The "full" channel info doesn't include the profile picture.
        KickApi::privateChannelInfoSmall(
            self->userName_, [self = QPointer(self)](const auto &res) {
                if (!self || !res)
                {
                    return;
                }
                const auto &url = res->user.profilePictureURL;
                if (!url || *url == self->helixAvatarUrl_ ||
                    !self->helixAvatarUrl_.startsWith(u"https://kick.com"))
                {
                    return;
                }
                self->helixAvatarUrl_ = *url;
                self->updateAvatarUrl();
                self->loadCurrentAvatar();
            });
    };
    auto onChannelFetched = [fetchDefaultAvatar](
                                UserInfoPopup *self,
                                const KickPrivateChannelInfo &channel) {
        // Correct for when being opened with ID or slug/username mismatch.
        self->kickUserSlug_ = channel.slug;
        self->userName_ = channel.user.username;
        self->ui_.nameLabel->setText(channel.user.username);
        if (self->userName_.compare(self->kickUserSlug_, Qt::CaseInsensitive) !=
            0)
        {
            self->ui_.localizedNameLabel->setText(self->kickUserSlug_);
            self->ui_.localizedNameLabel->setProperty("copy-text",
                                                      self->kickUserSlug_);
            self->ui_.localizedNameLabel->setVisible(true);
            self->ui_.localizedNameCopyButton->setVisible(true);
        }

        // Ensure recent messages are shown
        self->updateLatestMessages();

        self->kickUserID_ = channel.user.userID;
        auto userIDStr = QString::number(self->kickUserID_);
        self->userId_ = u"kick:" % userIDStr;
        self->helixAvatarUrl_ = channel.user.profilePictureURL.value_or(
            u"https://kick.com/img/default-profile-pictures/default-avatar-2.webp"_s);
        self->updateAvatarUrl();
        self->loadCurrentAvatar();
        self->updateNotes();

        if (!channel.user.profilePictureURL.has_value())
        {
            fetchDefaultAvatar(self);
        }

        self->ui_.nameLabel->setText(channel.user.username);
        self->ui_.nameLabel->setProperty("copy-text", channel.user.username);

        self->setWindowTitle(uiText(TEXT_TITLE).arg(
            channel.user.username, self->underlyingChannel_->getName()));
        if (getSettings()->showUsercardCreatedDate)
        {
            self->ui_.createdDateLabel->setText(uiText(TEXT_CREATED).arg(
                channel.chatroom.createdAt.date().toString(Qt::ISODate)));
            self->ui_.createdDateLabel->setToolTip(
                formatLongFriendlyDuration(channel.chatroom.createdAt,
                                           QDateTime::currentDateTimeUtc()) +
                uiText(u" ago"_s));
            self->ui_.createdDateLabel->setMouseTracking(true);
            self->ui_.createdDateLabel->setVisible(true);
        }
        self->ui_.userIDLabel->setText(uiText(TEXT_USER_ID) % userIDStr);
        self->ui_.userIDLabel->setProperty("copy-text", userIDStr);

        if (getSettings()->showUsercardFollowerCount)
        {
            self->ui_.followerCountLabel->setText(
                uiText(TEXT_FOLLOWERS).arg(localizeNumbers(channel.followersCount)));
            self->ui_.followerCountLabel->setVisible(true);
        }

        // get ignoreHighlights state
        bool isIgnoringHighlights = false;
        const auto &vector = getSettings()->blacklistedUsers.raw();
        for (const auto &blockedUser : vector)
        {
            if (self->userName_ == blockedUser.getPattern())
            {
                isIgnoringHighlights = true;
                break;
            }
        }
        if (getSettings()->isBlacklistedUser(self->userName_) &&
            !isIgnoringHighlights)
        {
            self->ui_.ignoreHighlights->setToolTip(uiText("Name matched by regex"));
        }
        else
        {
            self->ui_.ignoreHighlights->setEnabled(true);
        }
        self->ui_.block->setChecked(/*is_ignoring=*/false);
        self->ui_.block->setEnabled(true);
        self->ui_.ignoreHighlights->setChecked(isIgnoringHighlights);
        self->ui_.notesAdd->setEnabled(true);
    };

    auto fetchChannelInfo = [self = QPointer(this), onChannelFetched,
                             onChannelFetchFailed](const QString &userName) {
        KickApi::privateChannelInfo(
            userName,
            [self, onChannelFetched, onChannelFetchFailed](const auto &res) {
                if (!self)
                {
                    return;
                }
                if (res)
                {
                    onChannelFetched(self.get(), *res);
                }
                else
                {
                    qCDebug(chatterinoKick)
                        << "Channel fetch failed" << res.error();
                    onChannelFetchFailed(self.get());
                }
            });
    };
    auto fetchUserInChannelInfo = [self = QPointer(this),
                                   channelName =
                                       this->underlyingChannel_->getName()](
                                      const QString &userName) {
        KickApi::privateUserInChannelInfo(
            userName, channelName, [self](const auto &res) {
                if (!self || !res)
                {
                    return;
                }

                self->setUsercardFollowage(res->followingSince);

                if (getSettings()->showUsercardSubage &&
                    res->subscriptionMonths)
                {
                    auto subageText = uiText(QString("Subscribed for %1 months"))
                                          .arg(*res->subscriptionMonths);
                    if (getSettings()->showUsercardSubageRelativeTime)
                    {
                        subageText +=
                            formatUsercardYearsMonths(*res->subscriptionMonths);
                    }
                    self->ui_.subageLabel->setText(subageText);
                    self->updateUsercardStatusIcons();
                    self->ui_.subageRow->setVisible(true);
                    self->ui_.subageIcon->setVisible(true);
                }
                else if (getSettings()->showUsercardSubage)
                {
                    self->ui_.subageLabel->setText({});
                    self->ui_.subageRow->setVisible(true);
                    self->ui_.subageIcon->setVisible(false);
                }

                self->hideUsercardSubGiftRow();
            });
    };

    if (!this->userId_.isEmpty() && this->userName_.isEmpty())
    {
        std::array ids{static_cast<uint64_t>(this->userId_.toULongLong())};
        getKickApi()->getChannels(
            ids, [self = QPointer(this), onChannelFetchFailed, fetchChannelInfo,
                  fetchUserInChannelInfo](const auto &res) {
                if (!self)
                {
                    return;
                }
                if (!res || res->size() != 1)
                {
                    onChannelFetchFailed(self);
                    return;
                }
                fetchChannelInfo((*res)[0].slug);
                fetchUserInChannelInfo((*res)[0].slug);
            });
    }
    else
    {
        fetchChannelInfo(this->userName_);
        fetchUserInChannelInfo(this->userName_);
    }

    this->ui_.block->setEnabled(false);
    this->ui_.ignoreHighlights->setEnabled(false);
    this->ui_.notesAdd->setEnabled(false);

    bool isMyself = false;  // FIXME: kick account
    this->ui_.block->setVisible(!isMyself);
    this->ui_.ignoreHighlights->setVisible(!isMyself);
}

void UserInfoPopup::onKickProfilePictureClick(Qt::MouseButton button)
{
    assert(this->isKick_);
    auto channelURL = QUrl("https://kick.com/" + this->kickUserSlug_);

    switch (button)
    {
        case Qt::LeftButton: {
            QDesktopServices::openUrl(channelURL);
        }
        break;

        // largely the same as on Twitch
        case Qt::RightButton: {
            if (this->avatarUrl_.isEmpty())
            {
                return;
            }

            auto *menu = new QMenu(this);
            menu->setAttribute(Qt::WA_DeleteOnClose);

            auto avatarUrl = this->avatarUrl_;

            // add context menu actions
            menu->addAction(uiText("Open &avatar in browser"), this, [avatarUrl] {
                QDesktopServices::openUrl(QUrl(avatarUrl));
            });

            menu->addAction(uiText("Copy a&vatar link"), this, [avatarUrl] {
                crossPlatformCopy(avatarUrl);
            });

            // we need to assign login name for msvc compilation
            auto username = this->userName_.toLower();
            menu->addAction(
                uiText("Open channel in a new &popup window"), this, [username] {
                    auto *app = getApp();
                    auto *split =
                        app->getWindows()
                            ->createWindow(WindowType::Popup, {.show = true})
                            .getNotebook()
                            .getOrAddSelectedPage()
                            ->appendNewSplit(false);
                    split->setChannel(
                        app->getKickChatServer()->getOrCreate(username));
                });

            menu->addAction(uiText("Open channel in a new &tab"), this, [username] {
                SplitContainer *container = getApp()
                                                ->getWindows()
                                                ->getMainWindow()
                                                .getNotebook()
                                                .addPage(true);
                auto *split = new Split(container);
                split->setChannel(
                    getApp()->getKickChatServer()->getOrCreate(username));
                container->insertSplit(split);
            });

            menu->addAction(uiText("Open channel in &browser"), this, [channelURL] {
                QDesktopServices::openUrl(channelURL);
            });

            this->appendCommonProfileActions(menu);

            menu->popup(QCursor::pos());
            menu->raise();
        }
        break;

        default:
            break;
    }
}

QString UserInfoPopup::showProfilePictureContextMenu()
{
    if (this->avatarUrl_.isEmpty())
    {
        return "No avatar is available for this user.";
    }

    if (this->isKick_)
    {
        this->onKickProfilePictureClick(Qt::RightButton);
        return {};
    }

    auto *menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);

    auto avatarUrl = this->avatarUrl_;
    auto channelURL =
        QUrl("https://www.twitch.tv/" + this->userName_.toLower());

    menu->addAction(uiText("Open &avatar in browser"), this, [avatarUrl] {
        QDesktopServices::openUrl(QUrl(avatarUrl));
    });

    menu->addAction(uiText("Copy a&vatar link"), this, [avatarUrl] {
        crossPlatformCopy(avatarUrl);
    });

    auto loginName = this->userName_.toLower();
    menu->addAction(uiText("Open channel in a new &popup window"), this, [loginName] {
        auto *app = getApp();
        auto &window =
            app->getWindows()->createWindow(WindowType::Popup, {.show = true});
        auto *split =
            window.getNotebook().getOrAddSelectedPage()->appendNewSplit(false);
        split->setChannel(app->getTwitch()->getOrAddChannel(loginName));
    });

    menu->addAction(uiText("Open channel in a new &tab"), this, [loginName] {
        ChannelPtr channel = getApp()->getTwitch()->getOrAddChannel(loginName);
        auto &notebook = getApp()->getWindows()->getMainWindow().getNotebook();
        SplitContainer *container = notebook.addPage(true);
        Split *split = new Split(container);
        split->setChannel(channel);
        container->insertSplit(split);
    });

    menu->addAction(uiText("Open channel in &browser"), this, [channelURL] {
        QDesktopServices::openUrl(channelURL);
    });

    this->appendCommonProfileActions(menu);

    menu->popup(QCursor::pos());
    menu->raise();
    return {};
}

bool UserInfoPopup::canShowRoleManagementMenu() const
{
    if (!getSettings()->showUsercardRoleManagementMenu || this->isKick_ ||
        this->isYouTube_ || this->userName_.isEmpty() ||
        !this->underlyingChannel_)
    {
        return false;
    }

    auto *twitchChannel =
        dynamic_cast<TwitchChannel *>(this->underlyingChannel_.get());
    if (twitchChannel == nullptr || twitchChannel->roomId().isEmpty())
    {
        return false;
    }

    const bool isMyself =
        getApp()->getAccounts()->twitch.getCurrent()->getUserName().compare(
            this->userName_, Qt::CaseInsensitive) == 0;
    const bool isChannelOwner =
        this->userName_.compare(twitchChannel->getName(),
                                Qt::CaseInsensitive) == 0;
    if (isMyself || isChannelOwner || this->isBroadcaster_)
    {
        return false;
    }

    const auto auth = MoltorinoAuth::resolveSavedBroadcasterToken(
        twitchChannel->roomId(), twitchChannel->getName());
    return auth.hasToken();
}

void UserInfoPopup::showRoleManagementMenu()
{
    if (this->ui_.rolesLabel == nullptr || !this->canShowRoleManagementMenu())
    {
        return;
    }

    auto *menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);

    const auto addAction = [this, menu](const QString &title,
                                        const QString &command,
                                        const QString &actionText) {
        menu->addAction(title, this, [this, command, actionText] {
            this->runRoleManagementCommand(command, actionText);
        });
    };

    addAction(uiText("Add lead moderator"), "/leadmod", "add lead moderator to");
    addAction(uiText("Remove lead moderator"), "/unleadmod",
              "remove lead moderator from");
    menu->addSeparator();
    addAction(uiText("Add editor"), "/editor", "add editor to");
    addAction(uiText("Remove editor"), "/uneditor", "remove editor from");
    menu->setFont(getApp()->getFonts()->getFont(FontStyle::UiMedium,
                                               this->scale()));
    styleMenu(menu);

    // The original role button now lives in the hidden action-controls host.
    // Anchor to the visible compact menu, or the profile viewport if scrolled.
    QWidget *anchor = this->ui_.actions;
    if (!anchor || anchor->visibleRegion().isEmpty())
    {
        anchor = this->ui_.profileScroll->viewport();
    }
    menu->popup(anchor->mapToGlobal(QPoint(0, anchor->height())));
    menu->raise();
}

void UserInfoPopup::runRoleManagementCommand(const QString &command,
                                             const QString &actionText)
{
    if (!this->underlyingChannel_ || this->userName_.isEmpty())
    {
        return;
    }

    const bool wasPinned = this->ensurePinned();
    auto reply = QMessageBox::warning(
        this, uiText("Confirm role change"),
        uiText(QString("Are you sure you want to %1 %2 in %3?"))
            .arg(actionText, this->userName_,
                 this->underlyingChannel_->getName()),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    if (wasPinned)
    {
        this->togglePinned();
    }
    if (reply != QMessageBox::Yes)
    {
        return;
    }

    auto value = command + ' ' + this->userName_;
    value = getApp()->getCommands()->execCommand(
        value, this->underlyingChannel_, false);
    if (!value.isEmpty())
    {
        this->underlyingChannel_->sendMessage(value);
    }
}

void UserInfoPopup::updateUsercardStatusIcons()
{
    const auto boxSize = std::max(1, qRound(15 * this->scale()));
    const auto iconSize = std::max(1, qRound(14 * this->scale()));
    const bool isLight = getApp()->getThemes()->isLightTheme();
    const auto iconScale = this->devicePixelRatioF();

    auto updateIcon = [boxSize, iconScale](QLabel *label, const QString &path,
                                           int iconSize) {
        if (label == nullptr)
        {
            return;
        }

        label->setFixedSize(boxSize, boxSize);
        label->setAlignment(Qt::AlignCenter);
        auto pixmap = renderUsercardStatusIcon(path, iconSize, iconScale);
        if (!pixmap.isNull())
        {
            QPainter tint(&pixmap);
            tint.setCompositionMode(QPainter::CompositionMode_SourceIn);
            tint.fillRect(pixmap.rect(), QColor(142, 145, 157));
        }
        label->setPixmap(pixmap);
    };

    auto updateColorSwatch = [this] {
        if (this->ui_.userColorSwatch == nullptr ||
            this->ui_.userColorRow == nullptr)
        {
            return;
        }

        auto colorText =
            this->ui_.userColorRow->property("copy-color").toString();
        if (colorText.isEmpty())
        {
            colorText =
                this->ui_.userColorRow->property("swatch-color").toString();
        }

        const QColor color(colorText);
        const auto swatchSize = std::max(1, qRound(8 * this->scale()));
        this->ui_.userColorSwatch->setFixedSize(swatchSize, swatchSize);
        if (color.isValid())
        {
            this->ui_.userColorSwatch->setStyleSheet(
                QString("QFrame#UsercardColorSwatch { background: %1; "
                        "border-radius: %2px; }")
                    .arg(color.name(QColor::HexRgb))
                    .arg(std::max(1, qRound(2 * this->scale()))));
        }
        else
        {
            this->ui_.userColorSwatch->setStyleSheet({});
        }
    };

    updateIcon(this->ui_.followageIcon,
               isLight ? ":/buttons/usercardFollow-lightMode.svg"
                       : ":/buttons/usercardFollow-darkMode.svg",
               iconSize);
    updateIcon(this->ui_.subageIcon,
               isLight ? ":/buttons/usercardSub-lightMode.svg"
                       : ":/buttons/usercardSub-darkMode.svg",
               iconSize);
    updateIcon(this->ui_.subGiftIcon,
               isLight ? ":/buttons/usercardGift-lightMode.svg"
                       : ":/buttons/usercardGift-darkMode.svg",
               iconSize);
    updateColorSwatch();
    this->updateNamePresentation();
}

void UserInfoPopup::setUsercardFollowage(
    const std::optional<QDateTime> &followedAt, const QString &emptyText)
{
    this->ui_.followageLabel->setProperty("openUrl", QVariant());
    this->ui_.followageLabel->unsetCursor();
    if (!getSettings()->showUsercardFollowage)
    {
        this->ui_.followageLabel->setText({});
        this->ui_.followageLabel->setToolTip({});
        this->ui_.followageRow->setVisible(false);
        this->ui_.followageIcon->setVisible(false);
        return;
    }

    if (!followedAt || !followedAt->isValid())
    {
        if (!emptyText.isEmpty())
        {
            this->ui_.followageLabel->setText(emptyText);
            this->ui_.followageLabel->setToolTip({});
            this->updateUsercardStatusIcons();
            this->ui_.followageRow->show();
            this->ui_.followageIcon->show();
            return;
        }
        // Twitch no longer tells anyone but moderators: the followage site
        // shows it (opened in the browser, on this person).
        const auto url =
            u"https://followage.showmasterokda.com/?user="_s +
            QString::fromUtf8(QUrl::toPercentEncoding(this->userName_));
        this->ui_.followageLabel->setText(uiText("Twitch hides the date"));
        this->ui_.followageLabel->setToolTip(
            uiText("Click to open the followage page in your browser."));
        this->ui_.followageLabel->setMouseTracking(true);
        this->ui_.followageLabel->setProperty("openUrl", url);
        this->ui_.followageLabel->setCursor(Qt::PointingHandCursor);
        this->ui_.followageRow->setVisible(true);
        this->ui_.followageIcon->setVisible(true);
        return;
    }
    const auto followedDate = followedAt->toLocalTime().date();
    auto relativeTime = QString();
    if (getSettings()->showUsercardFollowageRelativeTime)
    {
        relativeTime = formatUsercardFollowRelativeTime(followedDate);
    }
    this->ui_.followageLabel->setText(
        tr("Фоллов с ") + followedDate.toString(Qt::ISODate) + relativeTime);
    this->ui_.followageLabel->setToolTip(
        formatLongFriendlyDuration(*followedAt,
                                   QDateTime::currentDateTimeUtc()) +
        uiText(u" ago"_s));
    this->ui_.followageLabel->setMouseTracking(true);
    this->updateUsercardStatusIcons();
    this->ui_.followageRow->setVisible(true);
    this->ui_.followageIcon->setVisible(true);
}

void UserInfoPopup::updateUsercardSubGiftRow(const IvrSubage &subageInfo)
{
    if (!getSettings()->showUsercardSubGiftGifter || !subageInfo.isSubbed ||
        !subageInfo.isGiftSub())
    {
        this->hideUsercardSubGiftRow();
        return;
    }

    const auto gifterName = subageInfo.giftGifterName();
    this->ui_.subGiftLabel->setText(
        gifterName.isEmpty() ? uiText(QString("Gifted by an anonymous user"))
                             : uiText(QString("Gifted by %1")).arg(gifterName));
    this->updateUsercardStatusIcons();
    this->ui_.subGiftRow->setVisible(true);
    this->ui_.subGiftIcon->setVisible(true);
}

void UserInfoPopup::hideUsercardSubGiftRow()
{
    this->ui_.subGiftLabel->setText({});
    this->ui_.subGiftLabel->setToolTip({});
    this->ui_.subGiftRow->setVisible(false);
    this->ui_.subGiftIcon->setVisible(false);
}

void UserInfoPopup::resetUsercardInfoRows()
{
    auto *settings = getSettings();
    const bool showTwitchProfileRows = !this->isKick_ && !this->isYouTube_;

    this->ui_.followerCountLabel->setText(uiText(TEXT_FOLLOWERS).arg(""));
    this->ui_.followerCountLabel->setVisible(
        settings->showUsercardFollowerCount);

    this->ui_.createdDateLabel->setText(uiText(TEXT_CREATED).arg(""));
    this->ui_.createdDateLabel->setToolTip({});
    this->ui_.createdDateLabel->setVisible(settings->showUsercardCreatedDate);

    this->ui_.followageLabel->setText(tr("Фоллов: загрузка…"));
    this->ui_.followageLabel->setProperty("openUrl", QVariant());
    this->ui_.followageLabel->unsetCursor();
    this->ui_.followageLabel->setToolTip({});
    this->ui_.followageRow->setVisible(settings->showUsercardFollowage);
    this->ui_.followageIcon->setVisible(false);

    this->ui_.subageLabel->setText(tr("Подписка: загрузка…"));
    this->ui_.subageRow->setVisible(settings->showUsercardSubage);
    this->ui_.subageIcon->setVisible(false);

    this->hideUsercardSubGiftRow();

    this->ui_.chatterCountLabel->setText(uiText("Chatters: ..."));
    this->ui_.chatterCountLabel->setVisible(
        showTwitchProfileRows && settings->showUsercardChatterCount &&
        settings->showUserinfoPopupChatters.getValue());
    this->ui_.lastLiveLabel->setText(uiText("Last live: 0000-00-00"));
    this->ui_.lastLiveLabel->setToolTip({});
    this->ui_.lastLiveLabel->setVisible(
        showTwitchProfileRows && settings->showUsercardLastLive &&
        settings->showUserinfoPopupLastLive.getValue());
    this->ui_.userColorLabel->setText(uiText("Color: #FFFFFF"));
    this->ui_.userColorRow->setProperty("copy-color", {});
    this->ui_.userColorRow->setProperty("swatch-color", "#FFFFFF");
    this->ui_.userColorSwatch->setStyleSheet(
        "QFrame#UsercardColorSwatch { background: #FFFFFF; "
        "border-radius: 2px; }");
    this->ui_.userColorRow->setVisible(
        showTwitchProfileRows && settings->showUsercardColor &&
        settings->showUserinfoPopupColor.getValue());
    this->ui_.statusLabel->setText(uiText("Status: ..."));
    this->ui_.statusLabel->setVisible(showTwitchProfileRows &&
                                      settings->showUsercardStatus);
    this->ui_.bannedAvatarLabel->hide();

    this->isUserLive_ = false;
    this->liveViewerCount_ = 0;
    if (this->ui_.liveIndicator)
    {
        this->ui_.liveIndicator->hide();
    }

    this->updateUsercardStatusIcons();
    this->refreshSeventvPaint();
}

void UserInfoPopup::applyIvrUserProfile(const IvrUserProfile &profile)
{
    auto *settings = getSettings();

    this->ui_.bannedAvatarLabel->setVisible(profile.banned);

    if (settings->showUsercardChatterCount &&
        settings->showUserinfoPopupChatters.getValue())
    {
        this->ui_.chatterCountLabel->setText(
            profile.chatterCount
                ? uiText("Chatters: ") + localizeNumbers(*profile.chatterCount)
                : uiText("Chatters: ") % uiText(TEXT_UNAVAILABLE));
        this->ui_.chatterCountLabel->setVisible(true);
    }

    if (settings->showUsercardLastLive &&
        settings->showUserinfoPopupLastLive.getValue())
    {
        const auto lastLive = formatIvrDate(profile.lastBroadcastStartedAt);
        if (lastLive.isEmpty())
        {
            this->ui_.lastLiveLabel->setText(uiText("Last live: ") % uiText(TEXT_UNAVAILABLE));
            this->ui_.lastLiveLabel->setToolTip({});
        }
        else
        {
            this->ui_.lastLiveLabel->setText(uiText("Last live: ") + lastLive);
            if (!profile.lastBroadcastTitle.isEmpty())
            {
                this->ui_.lastLiveLabel->setToolTip(profile.lastBroadcastTitle);
                this->ui_.lastLiveLabel->setMouseTracking(true);
            }
        }
        this->ui_.lastLiveLabel->setVisible(true);
    }

    if (settings->showUsercardColor &&
        settings->showUserinfoPopupColor.getValue())
    {
        const QColor color(profile.chatColor);
        if (color.isValid())
        {
            const auto colorHex = color.name(QColor::HexRgb).toUpper();
            this->ui_.userColorRow->setProperty("copy-color", colorHex);
            this->ui_.userColorRow->setProperty("swatch-color", colorHex);
            this->ui_.userColorLabel->setText(uiText("Color: ") + colorHex);
            this->updateUsercardStatusIcons();
            this->refreshPublicHistoryColors();
            this->ui_.userColorRow->setVisible(true);
            this->updateSeventvPaintPixmap();
        }
        else
        {
            this->ui_.userColorRow->setProperty("copy-color", {});
            this->ui_.userColorRow->setProperty("swatch-color", {});
            this->ui_.userColorLabel->setText(uiText("Color: ") % uiText(TEXT_UNAVAILABLE));
            this->ui_.userColorRow->setVisible(true);
            this->updateSeventvPaintPixmap();
        }
    }

    if (settings->showUsercardStatus)
    {
        this->ui_.statusLabel->setText(uiText("Status: ") +
                                       formatUsercardStatus(profile));
        this->ui_.statusLabel->setVisible(true);
    }
}

void UserInfoPopup::refreshSevenTVUserButtonVisibility()
{
    if (this->ui_.sevenTVUserLabel == nullptr)
    {
        return;
    }

    const bool settingEnabled = getSettings()->showSevenTVUsercardButton;
    const bool hasSevenTVUser = !this->seventvUserID_.isEmpty();
    const bool lookupPending =
        !this->seventvUserLookupFinished_ && !hasSevenTVUser;
    const bool shouldShow = settingEnabled && (lookupPending || hasSevenTVUser);

    this->ui_.sevenTVUserLabel->setVisible(shouldShow);
    this->ui_.sevenTVUserLabel->setEnabled(settingEnabled && hasSevenTVUser);

    if (hasSevenTVUser)
    {
        this->ui_.sevenTVUserLabel->setToolTip(uiText("Open 7TV profile"));
    }
    else if (this->seventvUserLookupInFlight_)
    {
        this->ui_.sevenTVUserLabel->setToolTip(uiText("Checking 7TV profile..."));
    }
    else if (this->seventvUserLookupFinished_)
    {
        this->ui_.sevenTVUserLabel->setToolTip(uiText("No 7TV profile found"));
    }
    else
    {
        this->ui_.sevenTVUserLabel->setToolTip(uiText("7TV profile not loaded yet"));
    }
}

void UserInfoPopup::resetNameHistory()
{
    ++this->nameHistoryRequestGeneration_;
    if (this->nameHistoryMenu_ != nullptr)
    {
        this->nameHistoryMenu_->close();
        this->nameHistoryMenu_ = nullptr;
    }
    this->nameHistoryLogin_.clear();
    this->nameHistoryEntries_.clear();
    this->nameHistoryLoading_ = false;
    this->nameHistoryLoaded_ = false;
    this->applyCachedNameHistory();
    this->updateNameHistoryButton();
}

bool UserInfoPopup::applyCachedNameHistory()
{
    if (this->userName_.isEmpty() || this->userId_.isEmpty() || this->isKick_ ||
        this->isYouTube_)
    {
        return false;
    }

    const auto login = normalizeTwitchNameHistoryLogin(this->userName_);
    if (login.isEmpty())
    {
        return false;
    }

    auto cached = getCachedTwitchNameHistory(this->userId_, login);
    if (!cached)
    {
        return false;
    }

    this->nameHistoryLogin_ = login;
    this->nameHistoryEntries_ = cached->entries;
    this->nameHistoryLoading_ = false;
    this->nameHistoryLoaded_ = true;
    return true;
}

void UserInfoPopup::updateNameHistoryButton()
{
    if (this->ui_.nameHistoryButton == nullptr)
    {
        return;
    }

    const bool canShow = getSettings()->showUsercardNameHistoryButton &&
                         !this->isKick_ && !this->isYouTube_ &&
                         !this->userName_.isEmpty();
    this->ui_.nameHistoryButton->setVisible(canShow);
    this->ui_.nameHistoryButton->setEnabled(canShow &&
                                            !this->userId_.isEmpty());
    this->ui_.nameHistoryButton->setText(this->nameHistoryLoading_ ? "..."
                                                                   : uiText("aka"));

    if (!canShow)
    {
        if (this->nameHistoryMenu_ != nullptr)
        {
            this->nameHistoryMenu_->close();
            this->nameHistoryMenu_ = nullptr;
        }
        this->ui_.nameHistoryButton->setToolTip({});
        return;
    }
    if (this->userId_.isEmpty())
    {
        this->ui_.nameHistoryButton->setToolTip(
            uiText("Name history loads after Twitch profile data."));
        return;
    }
    if (this->nameHistoryLoading_)
    {
        this->ui_.nameHistoryButton->setToolTip(uiText("Fetching name history..."));
        return;
    }
    const auto login = normalizeTwitchNameHistoryLogin(this->userName_);
    if (this->nameHistoryLoaded_ && this->nameHistoryLogin_ == login &&
        this->nameHistoryEntries_.empty())
    {
        this->ui_.nameHistoryButton->setToolTip(uiText("No name history found"));
        return;
    }

    this->ui_.nameHistoryButton->setToolTip(uiText("Show name history"));
}

void UserInfoPopup::updateBadgesButton()
{
    if (this->ui_.badgesLabel == nullptr)
    {
        return;
    }

    bool canShow = !this->isKick_ && !this->isYouTube_ &&
                   !this->userName_.isEmpty() && this->underlyingChannel_ &&
                   !this->underlyingChannel_->getName().isEmpty();

    if (canShow && this->channel_)
    {
        const auto type = this->channel_->getType();
        if (type == Channel::Type::TwitchLive ||
            type == Channel::Type::TwitchWhispers ||
            type == Channel::Type::Misc || type == Channel::Type::Kick)
        {
            canShow = false;
        }
    }

    this->ui_.badgesLabel->setVisible(canShow);
    this->ui_.badgesLabel->setEnabled(canShow);
    if (!canShow)
    {
        this->ui_.badgesLabel->setAccessibleDescription({});
        return;
    }

    this->ui_.badgesLabel->setAccessibleDescription(uiText("Show all badges (%1)")
        .arg(this->ui_.badgeStrip ? this->ui_.badgeStrip->property("badgeCount").toInt() : 0));
}

void UserInfoPopup::toggleInlineBadges()
{
    if (auto *strip = static_cast<UsercardBadgeStrip *>(this->ui_.badgeStrip))
        strip->toggleExpansion();
}

void UserInfoPopup::showNameHistoryMenu()
{
    if (this->ui_.nameHistoryButton == nullptr || this->userName_.isEmpty() ||
        this->userId_.isEmpty() || this->isKick_ || this->isYouTube_)
    {
        return;
    }
    if (this->nameHistoryLoading_)
    {
        this->openNameHistoryMenu("Fetching name history...");
        return;
    }

    if (this->applyCachedNameHistory())
    {
        this->updateNameHistoryButton();
        this->openNameHistoryMenu();
        return;
    }

    const auto login = normalizeTwitchNameHistoryLogin(this->userName_);
    if (this->nameHistoryLoaded_ && this->nameHistoryLogin_ == login)
    {
        this->openNameHistoryMenu();
        return;
    }

    this->requestNameHistory();
}

void UserInfoPopup::openNameHistoryMenu(const QString &statusText)
{
    auto *button = this->ui_.nameHistoryButton;
    // This control lives in the hidden details container. The visible ⋮
    // menu now owns the action; its own visibility still reflects settings.
    if (button == nullptr || button->isHidden())
    {
        return;
    }

    if (this->nameHistoryMenu_ != nullptr)
    {
        this->nameHistoryMenu_->close();
    }

    auto *menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    this->nameHistoryMenu_ = menu;
    menu->setFont(getApp()->getFonts()->getFont(FontStyle::UiMedium,
                                               this->scale()));
    styleMenu(menu);

    if (!statusText.isEmpty())
    {
        auto *status = menu->addAction(statusText);
        status->setEnabled(false);
    }
    else if (this->nameHistoryEntries_.empty())
    {
        auto *empty = menu->addAction(uiText("No name history found"));
        empty->setEnabled(false);
    }
    else
    {
        for (const auto &entry : this->nameHistoryEntries_)
        {
            auto *action = new QWidgetAction(menu);
            action->setDefaultWidget(new NameHistoryMenuRow(
                entry.login, entry.leftText, entry.rightText, menu));
            menu->addAction(action);
        }

        if (static_cast<int>(this->nameHistoryEntries_.size()) >=
            TWITCH_NAME_HISTORY_LIMIT)
        {
            menu->addSeparator();
            auto *limited =
                menu->addAction(uiText(QString("Showing latest %1 names"))
                                    .arg(TWITCH_NAME_HISTORY_LIMIT));
            limited->setEnabled(false);
        }
    }

    QWidget *anchor = this->ui_.actions;
    if (!anchor || anchor->visibleRegion().isEmpty())
    {
        anchor = this->ui_.profileScroll->viewport();
    }
    menu->popup(anchor->mapToGlobal(QPoint(0, anchor->height())));
}

void UserInfoPopup::requestNameHistory()
{
    if (this->userName_.isEmpty() || this->userId_.isEmpty() || this->isKick_ ||
        this->isYouTube_)
    {
        return;
    }

    const auto login = normalizeTwitchNameHistoryLogin(this->userName_);
    if (login.isEmpty())
    {
        return;
    }

    const auto generation = ++this->nameHistoryRequestGeneration_;
    const auto userId = this->userId_;
    this->nameHistoryLogin_ = login;
    this->nameHistoryEntries_.clear();
    this->nameHistoryLoading_ = true;
    this->nameHistoryLoaded_ = false;
    this->updateNameHistoryButton();
    this->openNameHistoryMenu("Fetching name history...");

    const QPointer<UserInfoPopup> self(this);

    fetchTwitchNameHistoryByUserId(
        userId, login,
        [self, generation, userId, login](TwitchNameHistory history) mutable {
            if (!self || generation != self->nameHistoryRequestGeneration_ ||
                self->userId_ != userId ||
                normalizeTwitchNameHistoryLogin(self->userName_) != login)
            {
                return;
            }

            self->nameHistoryLogin_ = login;
            self->nameHistoryEntries_ = std::move(history.entries);
            self->nameHistoryLoading_ = false;
            self->nameHistoryLoaded_ = true;
            self->updateNameHistoryButton();
            self->openNameHistoryMenu();
        },
        [self, generation, userId, login](const QString &error) {
            if (!self || generation != self->nameHistoryRequestGeneration_ ||
                self->userId_ != userId ||
                normalizeTwitchNameHistoryLogin(self->userName_) != login)
            {
                return;
            }

            qCWarning(chatterinoWidget)
                << "Failed to fetch name history:" << error;
            self->nameHistoryEntries_.clear();
            self->nameHistoryLoading_ = false;
            self->nameHistoryLoaded_ = false;
            self->updateNameHistoryButton();
            self->openNameHistoryMenu("Name history unavailable");
        });
}

QStringView UserInfoPopup::platformName() const
{
    if (this->isKick_)
    {
        return u"Kick";
    }
    return u"Twitch";
}

void UserInfoPopup::appendCommonProfileActions(QMenu *menu)
{
    if (!this->isKick_ && !this->userName_.isEmpty())
    {
        menu->addAction(uiText("Open profile in &ChatVault"), this,
                        [url = chatVaultTwitchChannelUrl(this->userName_)] {
                            QDesktopServices::openUrl(QUrl(url));
                        });

        menu->addAction(uiText("Open profile in Lur&kology"), this,
                        [url = lurkologyTwitchProfileUrl(this->userName_)] {
                            QDesktopServices::openUrl(QUrl(url));
                        });

        menu->addAction(uiText("Open channel &logs in browser"), this,
                        [username = this->userName_] {
                            QDesktopServices::openUrl(QUrl(
                                "https://lurkology.com/logs?c=" + username));
                        });
    }

    if (!this->seventvUserID_.isEmpty())
    {
        menu->addAction(
            uiText("Open &7TV user in browser"), this, [id = this->seventvUserID_] {
                QDesktopServices::openUrl(QUrl(SEVENTV_USER_PAGE % id));
            });
    }
}

void UserInfoPopup::executeUsercardModerationAction(
    const UsercardModerationRequest &request)
{
    if (!this->underlyingChannel_)
    {
        return;
    }

    QString value;
    switch (request.action)
    {
        case UsercardModerationAction::Ban: {
            value = appendModerationReason("/ban " + this->userName_,
                                           request.reason);
        }
        break;

        case UsercardModerationAction::Unban: {
            value = "/unban " + this->userName_;
        }
        break;

        case UsercardModerationAction::Timeout: {
            if (request.durationSeconds <= 0)
            {
                return;
            }

            value = appendModerationReason(
                "/timeout " + this->userName_ + " " +
                    QString::number(request.durationSeconds) + 's',
                request.reason);
        }
        break;
    }

    value = getApp()->getCommands()->execCommand(
        value, this->underlyingChannel_, false);
    this->underlyingChannel_->sendMessage(value);
}

void UserInfoPopup::showUsercardModerationReasonPopup(
    const UsercardModerationRequest &request)
{
    if (request.action == UsercardModerationAction::Unban)
    {
        this->executeUsercardModerationAction(request);
        return;
    }

    if (this->moderationReasonPopup_)
    {
        this->moderationReasonPopup_->close();
    }

    const bool wasPinned = this->ensurePinned();

    const auto isBan = request.action == UsercardModerationAction::Ban;
    const auto initialReason =
        getSettings()->timeoutReasonPromptPrefillSavedReason.getValue()
            ? request.reason
            : QString();
    auto *popup = new ModerationReasonPopup(
        isBan ? "Ban reason" : "Timeout reason", "optional reason",
        initialReason,
        getSettings()->timeoutReasonPromptShowSendButton.getValue(),
        [self = QPointer<UserInfoPopup>(this),
         request](QString reason) mutable {
            if (!self)
            {
                return;
            }

            auto updatedRequest = request;
            updatedRequest.reason = reason;
            updatedRequest.promptForReason = false;
            self->executeUsercardModerationAction(updatedRequest);
        },
        this);

    popup->setAttribute(Qt::WA_DeleteOnClose);
    this->moderationReasonPopup_ = popup;
    if (wasPinned)
    {
        auto didRestorePin = std::make_shared<bool>(false);
        auto restorePin = [self = QPointer<UserInfoPopup>(this),
                           didRestorePin] {
            if (*didRestorePin)
            {
                return;
            }
            *didRestorePin = true;

            if (self)
            {
                self->togglePinned();
            }
        };
        std::ignore = popup->closing.connect(restorePin);
        QObject::connect(popup, &QObject::destroyed, this,
                         std::move(restorePin));
    }
    popup->showCenteredAt(QCursor::pos());
    popup->activateWindow();
    popup->raise();
}

//
// TimeoutWidget
//
namespace {
class UsercardModerationPill final : public Button
{
public:
    UsercardModerationPill(moderationchrome::Kind kind, QString label,
                          BaseWidget *parent)
        : Button(parent)
        , kind_(kind)
        , label_(std::move(label))
    {
        this->setCursor(Qt::PointingHandCursor);
        this->updateSize();
    }

    void setLabel(const QString &label)
    {
        this->label_ = label;
        this->updateSize();
        this->update();
    }

protected:
    void scaleChangedEvent(float scale) override
    {
        Button::scaleChangedEvent(scale);
        this->updateSize();
    }

    void themeChangedEvent() override
    {
        Button::themeChangedEvent();
        this->update();
    }

    void paintContent(QPainter &painter) override
    {
        const auto scale = this->scale();
        moderationchrome::paintPill(painter, QRectF(this->rect()), this->kind_,
                                    this->label_, this->buttonFont(), scale,
                                    this->theme->isLightTheme(), this->mouseOver(),
                                    this->leftMouseButtonDown());
        QPainterPath clip;
        clip.addRoundedRect(QRectF(this->rect()).adjusted(.5, .5, -.5, -.5),
                            4.5 * scale, 4.5 * scale);
        painter.setClipPath(clip, Qt::IntersectClip);
    }

private:
    QFont buttonFont() const
    {
        auto font = getApp()->getFonts()->getFont(FontStyle::UiTabs, this->scale());
        font.setHintingPreference(QFont::PreferFullHinting);
        return font;
    }

    void updateSize()
    {
        const auto scale = std::max(.1F, this->scale());
        const auto textWidth = QFontMetricsF(this->buttonFont()).horizontalAdvance(this->label_) / scale;
        const int width = this->label_.isEmpty() ? 26 :
            std::max(31, static_cast<int>(std::ceil(textWidth + (moderationchrome::hasGlyph(this->kind_) ? 26 : 9))));
        this->setScaleIndependentSize(width, 26);
    }

    moderationchrome::Kind kind_;
    QString label_;
};
}  // namespace

UserInfoPopup::TimeoutWidget::TimeoutWidget(QWidget *localHost, UserInfoPopup *card)
    : BaseWidget(nullptr)
    , localHost_(localHost)
{
    // Local punishments share one group. Cross-channel actions are physically
    // separated at the opposite end, so a click near Ban cannot trigger them.
    auto layout = LayoutCreator<TimeoutWidget>(this)
                      .setLayoutType<QHBoxLayout>()
                      .withoutMargin();
    layout->setSpacing(24);
    this->localActionsGroup_ = new QWidget(localHost);
    this->localActionsGroup_->setObjectName("UsercardLocalModerationActions");
    this->localActionsGroup_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    auto *localLayout = new QVBoxLayout(this->localActionsGroup_);
    this->localActionsGroup_->setAttribute(Qt::WA_StyledBackground);
    localLayout->setContentsMargins(12, 8, 12, 8);
    localLayout->setSpacing(5);
    auto *modTitle = new QLabel(uiText("Channel moderation"), this->localActionsGroup_);
    modTitle->setObjectName("UsercardModerationTitle");
    auto *headerRow = new QHBoxLayout;
    headerRow->setContentsMargins(0, 0, 0, 0);
    headerRow->setSpacing(8);
    headerRow->addWidget(modTitle);
    headerRow->addStretch(1);
    this->punishmentStatus_ = new QLabel(this->localActionsGroup_);
    this->punishmentStatus_->setObjectName("UsercardPunishmentStatus");
    this->punishmentStatus_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    this->punishmentStatus_->setWordWrap(true);
    headerRow->addWidget(this->punishmentStatus_);
    this->punishmentStatus_->hide();
    this->punishmentCountdownTimer_ = new QTimer(this);
    this->punishmentCountdownTimer_->setSingleShot(true);
    this->punishmentCountdownTimer_->setTimerType(Qt::PreciseTimer);
    connect(this->punishmentCountdownTimer_, &QTimer::timeout, this,
            &TimeoutWidget::updatePunishmentCountdown);
    localLayout->addLayout(headerRow);
    this->punishmentCounts_ = new QLabel(this->localActionsGroup_);
    this->punishmentCounts_->setObjectName("UsercardModerationCounts");
    this->punishmentCounts_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    localLayout->addWidget(this->punishmentCounts_);
    this->punishmentCounts_->hide();
    localHost->layout()->addWidget(this->localActionsGroup_);
    auto *actionLayout = new QHBoxLayout;
    actionLayout->setContentsMargins(0, 0, 0, 0);
    actionLayout->setSpacing(6);
    layout->addStretch(1);

    this->crossActionsGroup_ = new QWidget(this);
    this->crossActionsGroup_->setObjectName("UsercardCrossModerationActions");
    this->crossActionsGroup_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    auto *crossLayout = new QHBoxLayout(this->crossActionsGroup_);
    crossLayout->setContentsMargins(0, 0, 0, 0);
    crossLayout->setSpacing(9);
    layout->addWidget(this->crossActionsGroup_);
    this->crossActionsGroup_->hide();
    const QString reasonHint = uiText(
        "Use the configured reason prompt shortcut to edit the reason "
        "before sending.");

    const auto addButton = [&](UsercardModerationAction action,
                               const QString &title,
                               QWidget **buttonOut, QWidget **crossOut,
                               const QString &crossTooltip, bool crossIsBan) {
        using Kind = moderationchrome::Kind;
        auto *button = new UsercardModerationPill(crossIsBan ? Kind::Ban : Kind::Unban,
                                                 uiText(title), this);
        actionLayout->addWidget(button);
        button->setAccessibleName(uiText(title));
        button->setToolTip(action == UsercardModerationAction::Unban
                               ? uiText(title)
                               : uiText(title) + QStringLiteral("\n") +
                                     reasonHint);
        *buttonOut = button;

        QObject::connect(
            button, &Button::clicked,
            [this, action](Qt::MouseButton mouseButton) {
                if (!shouldHandleModerationButtonClick(mouseButton))
                {
                    return;
                }

                UsercardModerationRequest request;
                request.action = action;
                if (action == UsercardModerationAction::Ban)
                {
                    request.reason = timeoutBanReason();
                }
                request.promptForReason =
                    action != UsercardModerationAction::Unban &&
                    shouldPromptForModerationReason(mouseButton);

                this->buttonClicked.invoke(request);
            });

        auto *cross = new UsercardModerationPill(
            crossIsBan ? Kind::CrossBan : Kind::CrossUnban, {}, this);
        crossLayout->addWidget(cross);
        cross->setToolTip(uiText(crossTooltip));
        cross->setAccessibleName(uiText(crossTooltip));
        cross->setVisible(false);
        *crossOut = cross;
        QObject::connect(cross, &Button::leftClicked, this, [this, crossIsBan] {
            this->crossActionClicked.invoke(crossIsBan);
        });
    };

    const auto addTimeouts = [&] {
        auto *row = new QWidget;
        row->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        this->timeoutsColumn_ = row;
        localLayout->addWidget(row);
        auto *rowLayout = new FlowLayout(row, {0, 4, 4});

        // Keep the configured slots intact for shortcuts and their saved reasons.
        QMap<int, QStringList> shownReasons;
        int index = 0;
        for (const auto &item : getSettings()->timeoutButtons.getValue())
        {
            const auto duration = calculateTimeoutDuration(item);
            const auto reason = timeoutButtonReason(index++);
            if (duration <= 0 || shownReasons[duration].contains(reason))
            {
                continue;
            }
            auto &reasons = shownReasons[duration];
            reasons.append(reason);
            auto text = moderationchrome::durationLabel(QString::number(item.second), item.first);
            auto description = uiText("Timeout for %1").arg(text);
            if (!reason.isEmpty())
            {
                description += '\n' + uiText("Reason: %1").arg(reason);
            }
            if (reasons.size() > 1)
            {
                text += QStringLiteral(" ·%1").arg(reasons.size());
            }
            auto *button = new UsercardModerationPill(moderationchrome::Kind::Timeout, text, this);
            rowLayout->addWidget(button);
            button->setObjectName("UsercardTimeoutButton");
            button->setProperty("durationSeconds", duration);
            button->setAccessibleName(description);
            button->setToolTip(description + '\n' + reasonHint);
            this->timeoutButtons.emplace_back(button, duration);

            QObject::connect(button, &Button::clicked,
                             [this, duration, reason](Qt::MouseButton mouse) {
                                 if (!shouldHandleModerationButtonClick(mouse))
                                 {
                                     return;
                                 }

                                 UsercardModerationRequest request;
                                 request.action =
                                     UsercardModerationAction::Timeout;
                                 request.durationSeconds = duration;
                                 request.reason = reason;
                                 request.promptForReason =
                                     shouldPromptForModerationReason(mouse);

                                 this->buttonClicked.invoke(request);
                             });
        }
    };

    addButton(UsercardModerationAction::Unban, "Unban",
              &this->unbanButton_,
              &this->crossUnbanButton_,
              "Unban this user in other channels you moderate", false);
    addTimeouts();
    addButton(UsercardModerationAction::Ban, "Ban",
              &this->banButton_, &this->crossBanButton_,
              "Ban this user in other channels you moderate", true);
    actionLayout->addStretch(1);
    this->banButton_->setObjectName("UsercardLocalBan");
    auto *roleNotice = new QLabel(this->localActionsGroup_);
    auto *roleButtons = new cardroles::Buttons(this->localActionsGroup_, roleNotice,
        [this, card] {
            this->applyModerationVisibility();
            card->scheduleExpandedBadgeFit();
        }, [card]() -> cardroles::Target {
        const auto *channel = dynamic_cast<TwitchChannel *>(card->underlyingChannel_.get());
        if (!channel || card->offlinePreview_ || card->isKick_ || card->isYouTube_ ||
            card->userName_.isEmpty() || !card->split_ || !card->split_->getModerationMode() ||
            isAppAboutToQuit() || getApp()->isTest())
            return {};
        const auto account = getApp()->getAccounts()->twitch.getCurrent();
        if (!account || account->isAnon()) return {};
        const auto access = cardroles::permission(card->split_->getModerationMode(),
            channel->roomId(), account->getUserId(), card->userId_,
            channel->isBroadcaster() && account == cardroles::broadcasterAccess.lock(),
            channel->isMod(), channel->isLeadMod(), getSettings()->showLeadModRoleButtons);
        if (access == cardroles::Access::None) return {};
        return {channel->roomId(), account->getUserId(), card->userId_, card->userName_, access};
    });
    this->roleButtons_ = roleButtons;
    actionLayout->addWidget(roleButtons, 0, Qt::AlignVCenter);
    localLayout->addLayout(actionLayout);
    localLayout->addWidget(roleNotice);
    this->signalHolder_.managedConnect(card->userStateChanged_,
        [roleButtons] { roleButtons->refresh(); });
    getSettings()->moltorinoAuthAccounts.connect(
        [roleButtons](const QString &, auto) { roleButtons->refresh(true); },
        this->signalHolder_, false);
}

void UserInfoPopup::TimeoutWidget::setPunishmentCounts(const QString &text)
{
    if (this->punishmentCounts_->text() == text)
        return;
    this->punishmentCounts_->setText(text);
    this->punishmentCounts_->setVisible(!text.isEmpty());
}

void UserInfoPopup::TimeoutWidget::setPunishmentStatus(const QString &text, bool banned)
{
    this->punishmentCountdownTimer_->stop();
    this->punishmentExpiresAt_ = {};
    this->punishmentExpired_ = {};
    this->displayPunishmentStatus(text, banned);
}

void UserInfoPopup::TimeoutWidget::displayPunishmentStatus(const QString &text,
                                                          bool restricted)
{
    const auto style = restricted ? QStringLiteral("color: #e99ba6;") : QString{};
    if (this->punishmentStatus_->styleSheet() != style)
        this->punishmentStatus_->setStyleSheet(style);
    if (this->punishmentStatus_->text() != text)
        this->punishmentStatus_->setText(text);
    this->punishmentStatus_->setVisible(!text.isEmpty());
}

void UserInfoPopup::TimeoutWidget::startPunishmentCountdown(
    const QDateTime &expiresAt, std::function<void()> expired)
{
    this->punishmentExpiresAt_ = expiresAt;
    this->punishmentExpired_ = std::move(expired);
    this->updatePunishmentCountdown();
}

void UserInfoPopup::TimeoutWidget::updatePunishmentCountdown()
{
    const auto remaining = QDateTime::currentDateTimeUtc().msecsTo(
        this->punishmentExpiresAt_);
    if (remaining <= 0)
    {
        auto expired = std::move(this->punishmentExpired_);
        this->setPunishmentStatus({});
        if (expired)
            expired();
        return;
    }

    // Keep seconds visible through the last partial second, and read the
    // actual expiry on every tick so a delayed update cannot extend a mute.
    const auto seconds = std::min<qint64>((remaining - 1) / 1000 + 1,
                                         std::numeric_limits<int>::max());
    this->displayPunishmentStatus(
        uiText("Timeout · %1").arg(formatUiTime(int(seconds))), true);
    this->punishmentCountdownTimer_->start(int((remaining - 1) % 1000 + 1));
}

void UserInfoPopup::TimeoutWidget::setActionsEnabled(bool localEnabled, bool crossEnabled)
{
    this->unbanButton_->setEnabled(localEnabled);
    this->banButton_->setEnabled(localEnabled);
    this->timeoutsColumn_->setEnabled(localEnabled);
    this->crossActionsGroup_->setEnabled(crossEnabled);
}

void UserInfoPopup::TimeoutWidget::paintEvent(QPaintEvent *)
{
    //    QPainter painter(this);

    //    painter.setPen(QColor(255, 255, 255, 63));

    //    painter.drawLine(0, this->height() / 2, this->width(), this->height()
    //    / 2);
}

void UserInfoPopup::TimeoutWidget::setMinTimeout(int minSecs)
{
    this->minTimeoutSecs_ = minSecs;
    this->applyModerationVisibility();
}

void UserInfoPopup::TimeoutWidget::setModerationVisible(bool visible)
{
    this->moderationVisible_ = visible;
    this->applyModerationVisibility();
}

void UserInfoPopup::TimeoutWidget::setCrossVisible(bool visible)
{
    this->crossActionsGroup_->setVisible(visible);
    if (this->crossUnbanButton_ != nullptr)
    {
        static_cast<UsercardModerationPill *>(this->crossUnbanButton_)
            ->setLabel(uiText("Cross unban"));
        this->crossUnbanButton_->setVisible(visible);
    }
    if (this->crossBanButton_ != nullptr)
    {
        static_cast<UsercardModerationPill *>(this->crossBanButton_)
            ->setLabel(uiText("Cross ban"));
        this->crossBanButton_->setVisible(visible);
    }
}

void UserInfoPopup::TimeoutWidget::applyModerationVisibility()
{
    // A lead moderator may manage a mod's role even with punishment
    // controls hidden for other moderators. Keep those permissions separate.
    this->localHost_->setVisible(this->moderationVisible_ ||
                                 (this->roleButtons_ && !this->roleButtons_->isHidden()));
    if (this->unbanButton_ != nullptr)
    {
        this->unbanButton_->setVisible(this->moderationVisible_);
    }
    if (this->banButton_ != nullptr)
    {
        this->banButton_->setVisible(this->moderationVisible_);
    }
    if (this->timeoutsColumn_ != nullptr)
    {
        this->timeoutsColumn_->setVisible(this->moderationVisible_);
    }
    for (auto &[widget, dur] : this->timeoutButtons)
    {
        widget->setVisible(this->moderationVisible_ &&
                           dur >= this->minTimeoutSecs_);
    }
}

void UserInfoPopup::updateAvatarUrl()
{
    if (this->isTwitchAvatarShown_)
    {
        this->avatarUrl_ = this->helixAvatarUrl_;
    }
    else
    {
        this->avatarUrl_ = this->seventvAvatarUrl_;
    }
}

void UserInfoPopup::refreshSeventvPaint()
{
    if (!getSettings()->showUsercardSevenTVPaint)
    {
        this->seventvPaint_ = nullptr;
        if (this->ui_.seventvPaintRow)
        {
            this->ui_.seventvPaintRow->hide();
        }
        this->updateNamePresentation();
        return;
    }

    const auto paint = getApp()->getSeventvPaints()->getPaint(
        this->userName_.toLower(), this->isKick_);
    this->seventvPaint_ = paint;
    this->updateNamePresentation();

    if (!paint)
    {
        this->ui_.seventvPaintRow->hide();
        // Not seen in chat yet: ask 7TV (once per run) and look again.
        if (!this->isKick_ && !this->offlinePreview_ &&
            !this->userName_.isEmpty() && !this->userId_.isEmpty() &&
            !this->seventvPaintAsked_)
        {
            this->seventvPaintAsked_ = true;
            getApp()->getSeventvPaints()->noteTwitchChatter(
                this->userName_.toLower(), this->userId_);
            QTimer::singleShot(2500, this, [this] {
                if (!this->seventvPaint_)
                {
                    this->refreshSeventvPaint();
                }
            });
        }
        return;
    }

    this->ui_.seventvPaintRow->show();
    this->updateSeventvPaintPixmap();
}

void UserInfoPopup::previewModerationStrip(bool countsLoaded)
{
    if (!this->offlinePreview_ || !this->ui_.timeoutWidget)
    {
        return;
    }
    this->ui_.timeoutWidget->setModerationVisible(
        !qEnvironmentVariableIsSet("NOCTIS_PREVIEW_CROSS_ONLY"));
    const auto value = countsLoaded ? QStringLiteral("0") : QStringLiteral("—");
    this->ui_.timeoutWidget->setPunishmentCounts(
        uiText("Bans: %1 · Timeouts: %2").arg(value, value));
    const bool banned = countsLoaded && qEnvironmentVariableIsSet("NOCTIS_PREVIEW_BANNED");
    this->ui_.timeoutWidget->setPunishmentStatus(countsLoaded ? uiText(banned ? "Banned" : "Not banned") : uiText("Checking..."), banned);
    this->ui_.timeoutWidget->setCrossVisible(true);
    this->ui_.timeoutWidget->setActionsEnabled(countsLoaded, countsLoaded);
    this->ui_.timeoutWidget->setVisible(true);
    this->setModerationStripVisible(true);
    this->scheduleExpandedBadgeFit();
}

void UserInfoPopup::previewModerationTimeout(const QDateTime &expiresAt)
{
    if (!this->offlinePreview_ || !this->ui_.timeoutWidget)
        return;
    this->ui_.timeoutWidget->startPunishmentCountdown(expiresAt, [this] {
        this->ui_.timeoutWidget->setPunishmentStatus(uiText("Not banned"));
    });
}

void UserInfoPopup::setModerationStripVisible(bool visible)
{
    auto *strip = this->ui_.moderationStrip;
    if (strip == nullptr || strip->isVisibleTo(this) == visible)
    {
        return;
    }
    // The card grows by the strip instead of squeezing the profile column.
    const int stripHeight = std::max(strip->sizeHint().height(), 1);
    strip->setVisible(visible);
    auto geometry = this->geometry();
    geometry.setHeight(geometry.height() +
                       (visible ? stripHeight : -stripHeight));
    if (auto *screen = this->screen(); screen != nullptr && visible)
    {
        const auto available = screen->availableGeometry();
        if (geometry.height() > available.height())
        {
            geometry.setHeight(available.height());
        }
        if (geometry.bottom() > available.bottom())
        {
            geometry.moveBottom(available.bottom());
        }
    }
    if (this->badgeFitBase_)
    {
        // Asynchronously obtained moderator permissions can add/remove this
        // strip during a badge expansion. Retain the session, including the
        // collapsed height the user will return to.
        const int delta = visible ? stripHeight : -stripHeight;
        const int cap = std::max(this->minimumHeight(), this->screen()->availableGeometry().height());
        this->badgeFitBase_->setHeight(std::clamp(this->badgeFitBase_->height() + delta,
                                               this->minimumHeight(), cap));
        this->badgeFitTargetHeight_ = std::clamp(this->badgeFitTargetHeight_ + delta,
                                               this->badgeFitBase_->height(), cap);
        this->badgeFitExpectedSize_ = geometry.size();
    }
    this->applyAutoFitGeometry(geometry);
    this->update();
}

void UserInfoPopup::updateSeventvPaintPixmap()
{
    this->paintDeadline_.reset();
    if (this->seventvPaint_)
    {
        // A newly assigned paint may still be loading. Keep its first
        // animation pulse eligible when the image becomes available.
        this->paintDeadline_.include(
            this->seventvPaint_->ticksUntilFrameChange());
    }
    this->updateNamePresentation();
    const auto paint = this->seventvPaint_;
    if (!paint || !this->ui_.seventvPaintPixmapLabel)
    {
        return;
    }

    const auto font =
        getApp()->getFonts()->getFont(FontStyle::UiMedium, this->scale());
    const auto dpr = this->devicePixelRatioF();
    const QString paintName = paint->name.isEmpty() ? paint->id : paint->name;

    const QFontMetricsF metrics(font);
    const int lineHeight = std::max(1, qRound(metrics.height()));
    const int maxPaintWidth =
        this->ui_.profileScroll
            ? std::max(1, this->ui_.profileScroll->viewport()->width() -
                              int(130 * this->scale()))
            : int(220 * this->scale());
    const auto visiblePaintName =
        metrics.elidedText(paintName, Qt::ElideRight, maxPaintWidth);
    const int paintWidth =
        std::max(1, qRound(metrics.horizontalAdvance(visiblePaintName)));
    const QSizeF size(paintWidth, lineHeight);

    this->ui_.seventvPaintPixmapLabel->setFixedSize(paintWidth, lineHeight);

    QColor userColor = Qt::white;
    if (this->ui_.userColorRow)
    {
        const auto colorText =
            this->ui_.userColorRow->property("swatch-color").toString();
        if (!colorText.isEmpty())
        {
            userColor = QColor(colorText);
        }
    }

    const auto pixmap = paint->getPixmap(visiblePaintName, font, userColor,
                                         size, this->scale(), dpr, true);

    this->ui_.seventvPaintPixmapLabel->setPixmap(pixmap);
    this->ui_.seventvPaintPixmapLabel->setToolTip(paintName);
}

UserInfoPopup::~UserInfoPopup()
{
    unregisterActiveUsercard(this);
}

void UserInfoPopup::notifyFollowMutation(const QString &targetId,
                                         const QString &requestUserId,
                                         const QString &requestLogin,
                                         bool unfollow)
{
    auto current = getApp()->getAccounts()->twitch.getCurrent();
    bool accountMatches = false;
    if (current && !current->isAnon())
    {
        const auto currentUserId = current->getUserId().trimmed();
        const auto normalizedUserId = requestUserId.trimmed();
        if (!currentUserId.isEmpty() && !normalizedUserId.isEmpty())
        {
            accountMatches = normalizedUserId == currentUserId;
        }
        else
        {
            const auto currentLogin =
                current->getUserName().trimmed().toLower();
            const auto normalizedLogin = requestLogin.trimmed().toLower();
            accountMatches = !currentLogin.isEmpty() &&
                             !normalizedLogin.isEmpty() &&
                             normalizedLogin == currentLogin;
        }
    }

    if (!accountMatches)
    {
        return;
    }

    QMutexLocker locker(&activeUsercardsMutex());
    for (const auto &popup : activeUsercards())
    {
        if (!popup || popup->userId_ != targetId)
        {
            continue;
        }

        std::optional<QDateTime> followedAt;
        if (!unfollow)
        {
            followedAt = QDateTime::currentDateTimeUtc();
        }
        popup->setFollowingStatus(!unfollow, followedAt);
    }
}

bool UserInfoPopup::isFollowing() const
{
    return this->following_;
}

bool UserInfoPopup::isFollowingStatusKnown() const
{
    return this->followingStatusKnown_;
}

void UserInfoPopup::setFollowingStatus(bool following,
                                       std::optional<QDateTime> followedAt)
{
    const bool changed = this->followingStatusKnown_ != true ||
                         this->following_ != following ||
                         this->followedAt_ != followedAt;

    this->following_ = following;
    this->followingStatusKnown_ = true;
    this->followedAt_ = std::move(followedAt);
    auto account = getApp()->getAccounts()->twitch.getCurrent();
    if (account && !account->isAnon())
    {
        this->followingStatusUserId_ = account->getUserId();
    }

    if (changed)
    {
        this->followingStatusChanged_.invoke();
    }
}

void UserInfoPopup::resetFollowingStatus()
{
    const bool changed = this->followingStatusKnown_ || this->following_;
    this->following_ = false;
    this->followingStatusKnown_ = false;
    this->followedAt_.reset();
    this->followingStatusUserId_.clear();
    this->followingStatusFetchInFlight_.store(false);

    if (changed)
    {
        this->followingStatusChanged_.invoke();
    }
}

void UserInfoPopup::refreshFollowingStatus(bool force)
{
    if (getApp()->isTest())
    {
        return;
    }

    const auto targetUserId = this->userId_;
    auto account = getApp()->getAccounts()->twitch.getCurrent();
    const auto userId =
        account && !account->isAnon() ? account->getUserId() : QString();

    auto clearUnknown = [this] {
        const bool changed = this->followingStatusKnown_ || this->following_;
        this->following_ = false;
        this->followingStatusKnown_ = false;
        this->followedAt_.reset();
        this->followingStatusUserId_.clear();
        if (changed)
        {
            this->followingStatusChanged_.invoke();
        }
    };

    if (targetUserId.isEmpty() || userId.isEmpty())
    {
        clearUnknown();
        return;
    }

    if (userId == targetUserId)
    {
        this->followingStatusUserId_ = userId;
        this->setFollowingStatus(false);
        return;
    }

    if (!force && this->followingStatusKnown_ &&
        this->followingStatusUserId_ == userId)
    {
        return;
    }

    const auto now = QDateTime::currentDateTimeUtc();
    if (!force && this->lastFollowingStatusRefreshAt_.isValid() &&
        this->lastFollowingStatusRefreshAt_.msecsTo(now) <
            FOLLOWING_STATUS_RETRY_INTERVAL_MS)
    {
        return;
    }

    if (this->followingStatusFetchInFlight_.exchange(true))
    {
        return;
    }

    this->lastFollowingStatusRefreshAt_ = now;
    const auto requestUserId = userId;
    const auto requestTargetUserId = targetUserId;
    QPointer<UserInfoPopup> self(this);

    getHelix()->getFollowedChannel(
        requestUserId, requestTargetUserId, this,
        [self, requestUserId, requestTargetUserId](const auto &chan) {
            if (!self)
            {
                return;
            }

            self->followingStatusFetchInFlight_.store(false);

            auto current = getApp()->getAccounts()->twitch.getCurrent();
            const auto currentUserId = current && !current->isAnon()
                                           ? current->getUserId()
                                           : QString();
            if (currentUserId != requestUserId ||
                self->userId_ != requestTargetUserId)
            {
                self->refreshFollowingStatus(true);
                return;
            }

            self->followingStatusUserId_ = requestUserId;
            self->setFollowingStatus(
                chan.has_value(),
                chan ? std::optional<QDateTime>(chan->followedAt)
                     : std::nullopt);
        },
        [self](const QString &error) {
            if (!self)
            {
                return;
            }

            self->followingStatusFetchInFlight_.store(false);
            qCDebug(chatterinoTwitch)
                << "Failed to refresh usercard following status for"
                << self->userName_ << ':' << error;
        });
}

void UserInfoPopup::updateLiveIndicatorDisplay()
{
    if (this->ui_.liveIndicator == nullptr)
    {
        return;
    }

    if (this->isUserLive_ && !this->isKick_ && !this->isYouTube_ &&
        !this->userName_.isEmpty())
    {
        this->ui_.liveIndicator->setViewers(this->liveViewerCount_,
                                            getSettings()->showUsercardLiveViewerCount);
        this->ui_.liveIndicator->show();
    }
    else
    {
        this->ui_.liveIndicator->hide();
    }
}

void UserInfoPopup::updateUsercardFollowButton()
{
    if (this->ui_.followButton == nullptr)
    {
        return;
    }

    if (!getSettings()->showFollowButtonInUsercard || this->isKick_ ||
        this->userId_.isEmpty() ||
        !canUseFollowButtonForUser(this->userId_, this->userName_))
    {
        this->ui_.followButton->hide();
        return;
    }

    const auto following =
        this->isFollowingStatusKnown() && this->isFollowing();
    const auto displayName =
        this->ui_.localizedNameLabel->isVisible() &&
                !this->ui_.localizedNameLabel->getText().isEmpty()
            ? this->ui_.localizedNameLabel->getText()
            : (this->ui_.nameLabel->getText().isEmpty()
                   ? this->userName_
                   : this->ui_.nameLabel->getText());

    this->ui_.followButton->setSource(followButtonSource(following));
    this->ui_.followButton->setToolTip(
        formatFollowButtonToolTip(displayName, following, this->followedAt_));
    const int buttonSize = std::max(1, int(28 * this->scale()));
    this->ui_.followButton->setFixedSize(buttonSize, buttonSize);
    this->ui_.followButton->show();
}

void UserInfoPopup::toggleUsercardFollow()
{
    if (this->isKick_ || this->userId_.isEmpty() || this->userName_.isEmpty())
    {
        return;
    }

    const auto command = this->isFollowingStatusKnown() && this->isFollowing()
                             ? QStringLiteral("/unfollow")
                             : QStringLiteral("/follow");

    if (command == QStringLiteral("/unfollow") &&
        getSettings()->confirmUnfollowFromUsercard)
    {
        const auto displayName =
            this->ui_.localizedNameLabel->isVisible() &&
                    !this->ui_.localizedNameLabel->getText().isEmpty()
                ? this->ui_.localizedNameLabel->getText()
                : (this->ui_.nameLabel->getText().isEmpty()
                       ? this->userName_
                       : this->ui_.nameLabel->getText());

        const bool wasPinned = this->ensurePinned();

        QMessageBox box(this);
        box.setWindowTitle(uiText("Unfollow channel?"));
        box.setIcon(QMessageBox::Question);
        box.setText(
            uiText(QString("Are you sure you want to unfollow %1?")).arg(displayName));

        auto *confirmButton =
            box.addButton(uiText("Confirm"), QMessageBox::DestructiveRole);
        auto *cancelButton = box.addButton(uiText("Cancel"), QMessageBox::RejectRole);
        box.setDefaultButton(cancelButton);
        box.setEscapeButton(cancelButton);
        box.exec();

        if (wasPinned)
        {
            this->togglePinned();
        }

        if (box.clickedButton() != confirmButton)
        {
            return;
        }
    }

    CommandContext ctx{
        .words = {command, this->userName_},
        .rawText = command % u' ' % this->userName_,
        .channel = this->channel_,
        .twitchChannel =
            dynamic_cast<TwitchChannel *>(this->underlyingChannel_.get()),
        .kickChannel = nullptr,
    };
    const auto text = command == QStringLiteral("/unfollow")
                          ? commands::unfollow(ctx)
                          : commands::follow(ctx);
    if (!text.isEmpty())
    {
        this->channel_->sendMessage(text);
    }
}

void UserInfoPopup::loadCurrentAvatar()
{
    auto uid = this->userId_;
    if (uid.startsWith(u"kick:"))
    {
        uid = uid.mid(5);
    }

    if (getApp()->getStreamerMode()->isEnabled() &&
        getSettings()->streamerModeHideUsercardAvatars)
    {
        this->ui_.avatarButton->setPixmap(getResources().streamerMode);
        if (getSettings()->showSevenTVUsercardButton)
        {
            this->loadSevenTVAvatar(uid, this->isKick_, false);
        }
    }
    else
    {
        this->loadAvatar(uid, this->helixAvatarUrl_, this->isKick_);
    }
}

}  // namespace chatterino
