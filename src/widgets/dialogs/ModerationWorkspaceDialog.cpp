#include "widgets/dialogs/ModerationWorkspaceDialog.hpp"

#include "Application.hpp"
#include "widgets/dialogs/AppealHistory.hpp"
#include "widgets/dialogs/JournalReadBudget.hpp"
#include "widgets/dialogs/BulkModerationPage.hpp"
#include <QSplitter>
#include <QStyledItemDelegate>
#include "providers/twitch/PanelIndicators.hpp"
#include "providers/twitch/api/TimedChatRestriction.hpp"
#include <QJsonArray>
#include "widgets/dialogs/NoctisDialogHeader.hpp"
#include "widgets/dialogs/RewardQueueDialog.hpp"
#include "widgets/dialogs/UserInfoPopup.hpp"
#include "widgets/helper/MenuStyle.hpp"
#include "widgets/splits/Split.hpp"
#include "util/WidgetHelpers.hpp"
#include <QCursor>
#include <QDateEdit>
#include <QMap>
#include <QMenu>
#include <QPersistentModelIndex>
#include <array>
#include "providers/twitch/JournalDeletion.hpp"
#include <QCache>
#include <QScrollBar>
#include <QScrollArea>
#include <QStringList>
#include "providers/twitch/eventsub/HeldQueue.hpp"
#include <pajlada/signals/signalholder.hpp>
#include <QSignalBlocker>
#include <functional>
#include "singletons/Paths.hpp"
#include <QComboBox>
#include <QDir>
#include <QSettings>
#include "common/UiLanguage.hpp"
#include "common/network/NetworkRequest.hpp"
#include "common/network/NetworkResult.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "messages/Message.hpp"
#include "providers/moltorino/MoltorinoAuth.hpp"
#include "providers/twitch/AutoModeration.hpp"
#include "providers/twitch/ModerationWorkspaceData.hpp"
#include "providers/twitch/ModeratorAutoReplies.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "providers/twitch/TwitchChannel.hpp"
#include "providers/twitch/TwitchIrcServer.hpp"
#include "providers/twitch/api/Helix.hpp"
#include "providers/twitch/api/TwitchGql.hpp"
#include "singletons/Fonts.hpp"
#include "singletons/Settings.hpp"
#include "util/Twitch.hpp"
#include "widgets/dialogs/MoltorinoDialogTheme.hpp"
#include "widgets/helper/ChannelAvatarLabel.hpp"

#include <QDialog>
#include <QElapsedTimer>
#include <QDesktopServices>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QStackedLayout>
#include <QStyle>
#include <QTabBar>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <QUrlQuery>
#include <QVBoxLayout>

#include <algorithm>
#include <deque>
#include <limits>
#include <map>
#include <ranges>
#include <vector>

namespace chatterino {
namespace {

constexpr int JOURNAL_PAGE_INTERVAL_MS = 150;
constexpr int CONTEXT_PAGE_INTERVAL_MS = 250;
constexpr int MAX_CONTEXT_REQUESTS = JournalReadBudget::CAPACITY;
constexpr int MAX_CACHED_CONTEXTS = 2048;
constexpr int CONTEXT_SENDER_ROLE = Qt::UserRole + 1;
constexpr int CONTEXT_TIME_ROLE = Qt::UserRole + 2;
const auto PREVIEW_ACTION_TIME = QDateTime::fromString(
    QStringLiteral("2026-12-02T01:05:48Z"), Qt::ISODate);

QString actionName(const GqlModerationActionLogEntry &action)
{
    switch (action.kind)
    {
        case GqlModerationActionKind::Ban: return uiText("Ban");
        case GqlModerationActionKind::Timeout: return uiText("Timeout");
        case GqlModerationActionKind::Unban: return uiText("Unban");
        case GqlModerationActionKind::Untimeout: return uiText("Untimeout");
        case GqlModerationActionKind::Delete: return uiText("Delete message");
        case GqlModerationActionKind::Message: return uiText("Message");
        case GqlModerationActionKind::Other: break;
    }
    const auto specific = moderationWorkspace::specificJournalActionLabel(
        action.icon, action.category, action.text,
        {action.moderatorDisplayName, action.moderatorLogin},
        {action.targetDisplayName, action.targetLogin});
    return specific.isEmpty() ? uiText("Unknown action") : uiText(specific);
}

QString localTime(const QDateTime &date)
{
    return date.isValid() ? date.toLocalTime().toString("dd.MM.yy HH:mm:ss") : QStringLiteral("—");
}

void tintAction(QTableWidget *table, GqlModerationActionKind kind, int row)
{
    auto *item = table->item(row, 1);
    if (!item) return;
    const bool light = getTheme()->isLightTheme();
    switch (kind)
    {
        case GqlModerationActionKind::Ban: item->setForeground(QColor(light ? "#a32939" : "#e99ba6")); break;
        case GqlModerationActionKind::Timeout: item->setForeground(QColor(light ? "#8d6300" : "#d9b786")); break;
        case GqlModerationActionKind::Unban:
        case GqlModerationActionKind::Untimeout: item->setForeground(QColor(light ? "#217754" : "#85cfb5")); break;
        default: break;
    }
}

QTableWidget *makeTable(QWidget *parent, const QStringList &headers)
{
    auto *table = new QTableWidget(0, headers.size(), parent);
    table->setSizePolicy(table->sizePolicy().horizontalPolicy(), QSizePolicy::Ignored);
    table->setMinimumHeight(90);
    table->setHorizontalHeaderLabels(headers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setAlternatingRowColors(true);
    table->setShowGrid(false);
    table->setWordWrap(false);
    table->setTextElideMode(Qt::ElideRight);
    table->verticalHeader()->hide();
    table->verticalHeader()->setDefaultSectionSize(table->fontMetrics().height() + 14);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    table->horizontalHeader()->setStretchLastSection(true);
    for (int i = 0; i + 1 < headers.size(); ++i)
        table->setColumnWidth(i, 140);
    return table;
}

void appendRow(QTableWidget *table, const QStringList &columns, const QString &id = {}, bool prepend = false)
{
    const int row = prepend ? 0 : table->rowCount();
    table->insertRow(row);
    for (int i = 0; i < columns.size(); ++i)
    {
        auto *item = new QTableWidgetItem(columns[i]);
        if (i == 0)
            item->setData(Qt::UserRole, id);
        table->setItem(row, i, item);
    }
}

QString selectedId(QTableWidget *table)
{
    auto *item = table->item(table->currentRow(), 0);
    return item ? item->data(Qt::UserRole).toString() : QString{};
}

class AppealQueueDelegate final : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &index) const override
    {
        const auto *theme = getTheme();
        const auto r = opt.rect.adjusted(3, 2, -3, -2);
        const bool chosen = opt.state.testFlag(QStyle::State_Selected);
        p->save();
        p->setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
        const auto accent = theme->tabs.selected.line.regular;
        p->setPen(Qt::NoPen);
        if (chosen || opt.state.testFlag(QStyle::State_MouseOver))
        {
            auto bg = accent;
            bg.setAlpha(chosen ? 50 : 24);
            p->setBrush(bg);
            p->drawRoundedRect(r, 6, 6);
        }
        if (chosen)
        {
            p->setBrush(accent);
            p->drawRoundedRect(QRect(r.left(), r.top() + 6, 3, r.height() - 12), 1.5, 1.5);
        }
        const auto text = r.adjusted(10, 4, -8, -4);
        const QRect top(text.left(), text.top(), text.width(), text.height() / 2);
        const auto bottom = top.translated(0, top.height());
        auto font = opt.font;
        const auto time = index.data(Qt::UserRole + 1).toString();
        const auto width = opt.fontMetrics.horizontalAdvance(time);
        p->setFont(font);
        p->setPen(theme->messages.textColors.system);
        p->drawText(top, Qt::AlignVCenter | Qt::AlignRight, time);
        const auto preview = index.data(Qt::UserRole + 2).toString();
        p->drawText(bottom, Qt::AlignVCenter | Qt::AlignLeft,
                    opt.fontMetrics.elidedText(preview, Qt::ElideRight, text.width()));
        font.setWeight(QFont::DemiBold);
        p->setFont(font);
        p->setPen(theme->messages.textColors.regular);
        p->drawText(top, Qt::AlignLeft | Qt::AlignVCenter, p->fontMetrics().elidedText(
                  index.data().toString(), Qt::ElideRight, std::max(0, text.width() - width - 8)));
        p->restore();
    }
};

class ModerationWorkspaceDialog final : public QDialog
{
public:
    ModerationWorkspaceDialog(QWidget *parent, std::shared_ptr<TwitchChannel> channel,
                          QString target, QString targetLogin, bool preview = false)
        // DialogCaption supplies the close button. Requesting a native close
        // button with CustomizeWindowHint restores the Windows caption.
        : QDialog(parent, Qt::Window | Qt::CustomizeWindowHint)
        , channel_(std::move(channel))
        , room_(preview ? QStringLiteral("fixture-room") : channel_->roomId())
        , actor_(preview ? QStringLiteral("fixture-moderator") : getApp()->getAccounts()->twitch.getCurrent()->getUserId())
        , target_(std::move(target))
        , targetLogin_(std::move(targetLogin))
        , preview_(preview)
    {
        setAttribute(Qt::WA_DeleteOnClose);
        setModal(false);
        setObjectName("NoctisModerationWorkspaceDialog");
        setProperty("moderationWorkspaceRoom", room_);
        setProperty("moderationWorkspaceActor", actor_);
        setProperty("moderationWorkspaceTarget", target_);
        setWindowTitle(uiText("Moderation workspace"));
        auto uiFont = getApp()->getFonts()->getFont(FontStyle::ChatMedium,
            std::clamp(getSettings()->getClampedUiScale(), 1.F, 1.4F));
        uiFont.setPointSizeF(std::max(11.5, uiFont.pointSizeF()));
        uiFont.setWeight(std::max(uiFont.weight(), QFont::DemiBold));
        uiFont.setStyleStrategy(QFont::PreferAntialias);
        uiFont.setHintingPreference(QFont::PreferVerticalHinting);
        setFont(uiFont);
        const auto bounds = parent && parent->screen() ? parent->screen()->availableGeometry().size() : QSize(1080, 650);
        resize(std::min(1080, bounds.width()), std::min(566, bounds.height()));
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(14, 14, 14, 14);
        layout->setSpacing(8);
        auto *identity = new QHBoxLayout;
        auto *name = new QLabel(preview ? QStringLiteral("example_channel") : channel_->getName(), this);
        name->setTextFormat(Qt::PlainText);
        auto *avatar = new ChannelAvatarLabel(name, this);
        if (!preview)
            avatar->setChannel(channel_->getName(), !getApp()->isTest());
        identity->addWidget(avatar);
        identity->addWidget(name);
        if (!target_.isEmpty())
        {
            auto *targetLabel = new QLabel(uiText("User: %1").arg(targetLogin_), this);
            targetLabel->setTextFormat(Qt::PlainText);
            identity->addWidget(targetLabel);
        }
        identity->addStretch(1);
        if (target_.isEmpty()) makeCounterMenu(identity);
        auto *web = new QPushButton(uiText("Twitch Mod View"), this);
        identity->addWidget(web);
        connect(web, &QPushButton::clicked, this, [this] {
            if (valid())
                QDesktopServices::openUrl(QUrl(
                    QStringLiteral("https://www.twitch.tv/moderator/") + channel_->getName()));
        });
        layout->addLayout(identity);
        tabs_ = new QTabWidget(this);
        layout->addWidget(tabs_, 1);
        makeJournal();
        layout->addWidget(journalStatus_);
        connect(tabs_, &QTabWidget::currentChanged, journalStatus_, [this](int index) {
            journalStatus_->setVisible(index == 0);
            updateMinimumHeight();
        });
        if (target_.isEmpty())
        {
            makeAutoMod();
            makeAppeals();
            makePanelPages();
        }
        QLabel *hint = nullptr;
        if (target_.isEmpty())
        {
            hint = new QLabel(uiText("Double-click a log, AutoMod or request row to open the user card."), this);
            hint->setObjectName("SecondaryText");
            hint->setWordWrap(true);
            layout->addWidget(hint);
            hint->hide();
            connect(tabs_, &QTabWidget::currentChanged, this, [this, hint](int index) {
                hint->setVisible(index == 1);
                updateMinimumHeight();
            });
        }
        if (target_.isEmpty())
        {
            auto *enter = new QPushButton(uiText("Bulk moderation"), tabs_);
            enter->setObjectName("OpenBulkModeration");
            tabs_->setCornerWidget(enter, Qt::TopRightCorner);
            auto *page = new bulkmoderation::Page(this, channel_, room_, actor_, preview_,
                [this] { return valid(); }, [this] { return logCredentials(); });
            page->hide();
            layout->addWidget(page, 1);
            connect(enter, &QPushButton::clicked, this, [this, page, hint] {
                if (!preview_ && !valid()) return;
                tabs_->hide();
                journalStatus_->hide();
                hint->hide();
                page->show();
                updateMinimumHeight();
                page->openPage();
            });
            connect(page->back, &QPushButton::clicked, this, [this, page, hint] {
                page->leave();
                page->hide();
                tabs_->show();
                journalStatus_->setVisible(tabs_->currentIndex() == 0);
                hint->setVisible(tabs_->currentIndex() == 1);
                updateMinimumHeight();
            });
        }
        installMoltorinoDialogTheme(this, [this] {
            const auto *t = getTheme();
            setStyleSheet(QStringLiteral(R"(
                QDialog, QTabWidget::pane { background:%1; color:%2; border:0; }
                QLabel { background:transparent; color:%2; }
                QLabel#SecondaryText { color:%5; }
                QTabBar#AppealHistoryTabs::tab:selected { color:%2; border-bottom-color:%6; }
                QTableWidget#AppealQueue { alternate-background-color:%1; }
                QLabel#AppealSubmitted, QLabel#AppealTotals { color:%2; font-weight:600; }
                QTabBar#AppealHistoryTabs::tab { padding:5px 10px; }
                QTextEdit#AppealHistoryText { background:%3; color:%2; border:1px solid %4; border-radius:7px; padding:4px 7px; }
                QSplitter::handle:hover { background:%4; border-radius:4px; }
                QPushButton#OpenBulkModeration, QLabel#BulkHeading { color:%10; }
                QPushButton#OpenBulkModeration { background:%11; border:1px solid %10; border-radius:7px; padding:4px 10px; }
                QPushButton#OpenBulkModeration:hover { background:%7; }
                QSpinBox { background:%3; color:%2; border:1px solid %4; border-radius:6px; padding:5px 6px; }
                QLabel#BulkStatus { color:%5; }
                QPushButton#BulkApply:enabled, QPushButton#BulkCancel:enabled { color:%9; }
                QPushButton#BulkFind:enabled { color:%8; }
                QPushButton#ApproveAppeal:enabled { color:%8; border-color:%8; }
                QPushButton#RejectAppeal:enabled { color:%9; border-color:%9; }
                QPushButton#ApproveAppeal:hover, QPushButton#RejectAppeal:hover { background:%7; }
                QTabBar::tab { background:transparent; color:%5; padding:7px 14px; border-bottom:2px solid transparent; }
                QTabBar::tab:selected { color:%2; border-bottom-color:%6; }
                QTabBar::tab:hover { color:%2; background:%3; border-top-left-radius:5px; border-top-right-radius:5px; }
                QTableWidget { background:%1; color:%2; border:1px solid %4; border-radius:6px; alternate-background-color:%3; }
                QHeaderView::section { background:%3; color:%2; padding:6px; border:0; border-bottom:1px solid %4; }
                QTableWidget::item { padding:4px; }
                QTableWidget::item:selected { background:%7; color:%2; }
                QPushButton, QLineEdit, QPlainTextEdit, QComboBox, QDateEdit { background:%3; color:%2; border:1px solid %4; border-radius:6px; padding:5px 8px; }
                QPushButton:checked, QPushButton:hover, QComboBox:hover, QLineEdit:focus, QPlainTextEdit:focus { border-color:%6; }
                QPushButton:disabled { color:%5; background:%1; }
                QScrollBar:vertical { background:transparent; width:8px; margin:0; }
                QScrollBar::handle:vertical { background:%4; border-radius:4px; min-height:24px; }
                QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height:0; }
                QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background:transparent; }
            )").arg(t->messages.backgrounds.regular.name(), t->messages.textColors.regular.name(),
                t->messages.backgrounds.alternate.name(), t->tabs.dividerLine.name(),
                t->isLightTheme() ? "#625d72" : "#b0acc2", t->tabs.selected.line.regular.name(),
                t->tabs.selected.backgrounds.regular.name(),
                t->isLightTheme() ? "#217754" : "#85cfb5",
                t->isLightTheme() ? "#a32939" : "#f29aa5",
                t->isLightTheme() ? "#874700" : "#f1be79",
                t->isLightTheme() ? "#ffefda" : "#2b211c"));
            if (historyView_) historyView_->refreshColors();
        });

        setProperty("noctisPreferredOpeningSize", true);
        widgets::installDialogHeader(*this);
        ensurePolished();
        // Keep the Qt controls on the same antialiased chat face as the caption.
        // Widget-specific style sheets can otherwise resolve back to the app font.
        for (auto *control : findChildren<QWidget *>())
        {
            if (control != appealName_ && !control->isWindow())
                control->setFont(uiFont);
        }
        const auto margins = layout->contentsMargins();
        setMinimumWidth(std::max(550, identity->minimumSize().width() +
                                      margins.left() + margins.right()));
        const int contentWidth = minimumWidth() - margins.left() - margins.right();
        const int frameWidth = 2 * tabs_->style()->pixelMetric(QStyle::PM_DefaultFrameWidth, nullptr, tabs_);
        const auto pageMargins = journal_->parentWidget()->layout()->contentsMargins();
        journalPrompt_->setMinimumHeight(journalPrompt_->heightForWidth(
            contentWidth - frameWidth - pageMargins.left() - pageMargins.right()));
        if (hint) hint->setMinimumHeight(hint->heightForWidth(contentWidth));
        tabs_->setMinimumHeight(tabs_->tabBar()->sizeHint().height() + frameWidth +
                               journal_->parentWidget()->minimumSizeHint().height());
        normalMinimum_ = QSize(minimumWidth(), tabs_->minimumHeight());
        updateJournalStatus({});
        for (auto *button : findChildren<QPushButton *>())
            button->setAutoDefault(false);

        if (preview)
        {
            appendRow(heldTable_, {"0:18", "ExampleUser", "Synthetic held chat message"}, "fixture-held");
            heldDetail_->setPlainText("Synthetic held chat message");
            heldStatus_->setText(uiText("Pending in this client: %1").arg(1));
            for (const auto &viewer : {QStringLiteral("ExampleUser"), QStringLiteral("ExampleSender"),
                                     QStringLiteral("ThirdViewer")})
            {
                const auto n = appeals_.size();
                Appeal a{"appeal-" + viewer, QString::number(10001 + n), viewer.toLower(), viewer,
                         n == 0 ? uiText("I forgot about the spoiler rule. Sorry, it won’t happen again.") :
                         n == 1 ? uiText("Please review my messages.") : uiText("I have read the rules."),
                         "pending", PREVIEW_ACTION_TIME.addSecs(3600 - n * 600)};
                appeals_.insert(a.id, a);
                appendAppeal(a);
            }
            filterQueue({});
            appealsStatus_->setText(uiText("Requests shown: %1").arg(appeals_.size()));
            refreshBadges();
            QTimer::singleShot(0, this, [this] { loadJournal(true); });
            return;
        }

        connect(tabs_, &QTabWidget::currentChanged, this, [this](int index) {
            if (!valid()) { close(); return; }
            if (index == 1) updateAutoMod();
            if (index == 2)
            {
                if (appealsLoaded_ && !appealStale_ && !appealsBusy_)
                    nextAppealPoll_ = std::min(nextAppealPoll_, QDateTime::currentMSecsSinceEpoch() + 20000);
                pollAppeals();
                refreshAppealContext();
            }
        });
        const auto closeIfUnauthorized = [this] {
            if (!valid())
                close();
        };
        connections_.managedConnect(channel_->userStateChanged, closeIfUnauthorized);
        if (auto *module = ModeratorAutoReplies::existing())
        {
            connections_.managedConnect(module->changed, closeIfUnauthorized);
        }
        auto *timer = new QTimer(this);
        timer->setInterval(1600);
        connect(timer, &QTimer::timeout, this, [this] {
            if (!valid()) { close(); return; }
            if (tabs_->currentIndex() == 1) updateAutoMod();
            if (!isMinimized())
            {
                pollJournal();
                pollAppeals();
                if (tabs_->currentIndex() == 4) refreshDecisionStats();
            }
        });
        timer->start();
        QTimer::singleShot(0, this, [this] {
            if (!valid()) return;
            if (target_.isEmpty())
            {
                watchHeld();
                pollAppeals();
            }
            openJournal();
        });
    }

private:
    struct JournalContext {
        // Never allow two local lines to short-circuit Twitch pagination.
        std::map<qint64, QString> messages, local;
        std::vector<std::pair<int, qint64>> rows;
        QSet<QString> cursors;
        QString cursor;
        qint64 oldestRemote = std::numeric_limits<qint64>::max();
        bool done = false;
        bool failed = false;
        int pages = 0;
        bool resetOnReply = false;

        void resetSearch()
        {
            pages = 0;
            resetOnReply = done = failed = false;
            oldestRemote = std::numeric_limits<qint64>::max();
            cursor.clear();
            cursors.clear();
        }

        bool needsContextAt(qint64 actionTime) const
        {
            if (done || failed)
                return false;
            auto next = messages.lower_bound(actionTime);
            // Seeing a single chat line does not establish a second one.
            for (int i = 0; i < 2; ++i)
            {
                if (next == messages.begin())
                    return true;
                --next;
            }
            return oldestRemote > next->first;
        }

        QStringList before(qint64 time, bool fallback = false) const
        {
            const auto &source = fallback ? local : messages;
            QStringList result;
            auto next = source.lower_bound(time);
            while (next != source.begin() && result.size() < 2)
                result.append((--next)->second);
            return result;
        }
    };

    bool valid() const
    {
        return !preview_ && isVisible() && channel_->roomId() == room_ &&
               canOpenModerationWorkspace(*channel_) &&
               getApp()->getAccounts()->twitch.getCurrent()->getUserId() == actor_;
    }

    void updateMinimumHeight()
    {
        layout()->invalidate();
        // Include the integrated caption above the layout, even at minimum size.
        const bool review = tabs_->currentIndex() == 2 && appealReview_;
        if (normalMinimum_.isValid())
        {
            const auto area = screen()->availableGeometry().size();
            const auto row = fontMetrics().lineSpacing();
            const int minWidth = std::min(area.width(), std::max(710, 480 + row * 16));
            setMinimumWidth(review ? std::max(normalMinimum_.width(), minWidth) : normalMinimum_.width());
            tabs_->setMinimumHeight(review ? std::min(area.height() - 115, 270 + 15 * row)
                                           : normalMinimum_.height());
        }
        setMinimumHeight(std::max(385, layout()->totalMinimumSize().height()));
    }

    void updateJournalStatus(QString status)
    {
        journalStatus_->setText(std::move(status));
        const auto margins = layout()->contentsMargins();
        journalStatus_->setMinimumHeight(journalStatus_->heightForWidth(
            minimumWidth() - margins.left() - margins.right()));
        updateMinimumHeight();
    }

    std::pair<QString, bool> logCredentials() const
    {
        const auto account = getApp()->getAccounts()->twitch.getCurrent();
        const auto saved = MoltorinoAuth::resolveSelectedUserToken();
        if (saved.userId == actor_ && saved.hasToken()) return {saved.token, true};
        return {account->getOAuthToken(), account->getOAuthClient() == MoltorinoAuth::twitchTvClientId()};
    }

    QString logToken() const { return logCredentials().first; }

    NetworkRequest request(const QUrlQuery &query, NetworkRequestType method)
    {
        const auto current = getApp()->getAccounts()->twitch.getCurrent();
        QUrl url("https://api.twitch.tv/helix/moderation/unban_requests");
        url.setQuery(query);
        return NetworkRequest(url, method).caller(this).timeout(8000)
            .followRedirects(false).header("Accept", "application/json")
            .header("Client-ID", current->getOAuthClient())
            .header("Authorization", "Bearer " + current->getOAuthToken());
    }

    using Action = GqlModerationActionLogEntry;
    using Kind = GqlModerationActionKind;
    QVector<Action> actions_;
    QComboBox *kindFilter_{}, *periodFilter_{}, *statPeriod_{}, *statGroup_{};
    QLineEdit *modFilter_{}, *userFilter_{};
    QDateEdit *statFrom_{}, *statUntil_{};
    QTableWidget *statistics_{};
    QLabel *statNotice_{};
    QWidget *rewardsPage_{};
    QPointer<RewardQueueDialog> rewards_;
    bool countHeld_ = true, countAppeals_ = true;
    int pagesInBurst_ = 0, pollFailures_ = 0;
    bool polling_ = false;
    qint64 nextJournalPoll_ = 0;

    void makeCounterMenu(QHBoxLayout *identity)
    {
        auto *button = new QPushButton(uiText("Counters"), this);
        auto *menu = new QMenu(button);
        styleMenu(menu);
        const auto add = [this, menu](const QString &title, const QString &key, bool &flag) {
            flag = preview_ || panelindicators::enabled(key);
            auto *action = menu->addAction(title);
            action->setCheckable(true);
            action->setChecked(flag);
            connect(action, &QAction::toggled, this, [this, key, &flag](bool enabled) {
                flag = enabled;
                if (!preview_)
                    panelindicators::settings().setValue(key, enabled);
                refreshBadges();
            });
        };
        add(uiText("AutoMod"), "held", countHeld_);
        add(uiText("Unban requests"), "requests", countAppeals_);
        button->setMenu(menu);
        identity->addWidget(button);
    }

    void refreshBadges()
    {
        if (!target_.isEmpty() || !tabs_ || tabs_->count() < 3)
            return;
        const int held = preview_ ? 1 : heldqueue::pendingCount(room_, actor_);
        const int appeals = preview_ ? int(appeals_.size()) : pendingAppealsCount();
        const auto badge = [](QString title, int n) {
            return n > 0 ? title + QStringLiteral("  ·  %1").arg(n) : title;
        };
        tabs_->setTabText(1, badge(uiText("AutoMod"), countHeld_ ? held : 0));
        tabs_->setTabText(2, badge(uiText("Unban requests"), countAppeals_ ? appeals : 0) +
            (countAppeals_ && hasMoreRequests_ && appeals > 0 ? QStringLiteral("+") : QString{}));
        if (tabs_->currentIndex() == 4)
            renderStatistics();
    }

    void openPerson(const QString &login, const QString &uid)
    {
        auto *split = dynamic_cast<Split *>(parentWidget());
        if (!split || !valid() || login.isEmpty() || uid.isEmpty() ||
            split->getSelectedChannel().get() != channel_.get())
            return;
        auto *card = new UserInfoPopup(getSettings()->autoCloseUserPopup, split);
        card->setData(login, channel_, channel_, uid);
        card->moveTo(QCursor::pos() - QPoint(card->width() / 3, card->height() / 5),
                     widgets::BoundsChecking::CursorPosition);
        card->show();
    }

    void makePanelPages()
    {
        rewardsPage_ = new QWidget(tabs_);
        rewardsPage_->setObjectName("ModerationRewards");
        auto *box = new QVBoxLayout(rewardsPage_);
        box->setContentsMargins(0, 0, 0, 0);
        tabs_->addTab(rewardsPage_, uiText("Rewards"));
        makeStatistics();
        refreshBadges();
        connect(tabs_, &QTabWidget::currentChanged, this, [this](int index) {
            if (!preview_ && !valid()) return;
            if (index == 3 && !rewards_)
            {
                auto *scroll = new QScrollArea(rewardsPage_);
                scroll->setFrameShape(QFrame::NoFrame);
                scroll->setWidgetResizable(true);
                rewardsPage_->layout()->addWidget(scroll);
                auto *host = new QWidget;
                scroll->setWidget(host);
                QPointer<ModerationWorkspaceDialog> self(this);
                rewards_ = new RewardQueueDialog(channel_.get(), host, host, [self] {
                    return self && self->valid();
                });
            }
            if (index == 4)
            {
                refreshDecisionStats();
                renderStatistics();
            }
        });
        connect(heldTable_, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
            const auto *cell = heldTable_->item(row, 1);
            const auto *first = heldTable_->item(row, 0);
            const auto message = first ? held_.value(first->data(Qt::UserRole).toString()) : nullptr;
            if (message && cell)
                openPerson(message->loginName, cell->data(Qt::UserRole).toString());
        });
        connect(appealsTable_, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
            if (auto *cell = appealsTable_->item(row, 0))
            {
                const auto appeal = appeals_.value(cell->data(Qt::UserRole).toString());
                openPerson(appeal.login, appeal.userId);
            }
        });
    }

    QComboBox *makePeriod(QWidget *parent, bool custom)
    {
        auto *period = new QComboBox(parent);
        period->setAccessibleName(uiText("Period"));
        period->addItems({uiText("Loaded actions"), uiText("Current stream"),
                          uiText("Last 24 hours"), uiText("Last 7 days")});
        if (custom) period->addItem(uiText("Date range"));
        return period;
    }

    // Treat unloaded dates and the current stream being offline explicitly.
    bool inPeriod(const QDateTime &date, int period) const
    {
        if (!date.isValid()) return false;
        if (period == 0) return true;
        const auto now = preview_ ? PREVIEW_ACTION_TIME : QDateTime::currentDateTimeUtc();
        if (period == 1)
        {
            if (preview_) return date >= now.addSecs(-600);
            auto stream = channel_->accessStreamStatus();
            return stream->live && stream->startedAt.isValid() && date >= stream->startedAt;
        }
        if (period == 4)
        {
            const auto day = date.toLocalTime().date();
            return day >= statFrom_->date() && day <= statUntil_->date();
        }
        return date >= now.addSecs(period == 2 ? -86400 : -604800);
    }

    void makeFilters(QWidget *page, QHBoxLayout *tools, QVBoxLayout *layout)
    {
        auto *toggle = new QPushButton(uiText("Filters"), page);
        toggle->setCheckable(true);
        toggle->setObjectName("JournalFilters");
        tools->insertWidget(1, toggle);
        auto *row = new QWidget(page);
        auto *fields = new QHBoxLayout(row);
        fields->setContentsMargins(0, 0, 0, 0);
        kindFilter_ = new QComboBox(row);
        kindFilter_->setObjectName("JournalKind");
        kindFilter_->setAccessibleName(uiText("Action"));
        kindFilter_->addItems({uiText("All actions"), uiText("Ban"), uiText("Timeout"),
                               uiText("Delete message"), uiText("Unban"), uiText("Untimeout"),
                               uiText("Other actions")});
        fields->addWidget(kindFilter_);
        for (auto **input : {&modFilter_, &userFilter_})
        {
            *input = new QLineEdit(row);
            (*input)->setClearButtonEnabled(true);
            fields->addWidget(*input, 1);
            connect(*input, &QLineEdit::textChanged, this, [this] { applyFilters(); });
        }
        modFilter_->setPlaceholderText(uiText("Moderator"));
        userFilter_->setPlaceholderText(uiText("User"));
        periodFilter_ = makePeriod(row, false);
        fields->addWidget(periodFilter_);
        for (auto *box : {kindFilter_, periodFilter_})
        {
            box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
            box->setMinimumContentsLength(8);
            connect(box, &QComboBox::currentIndexChanged, this, [this] { applyFilters(); });
        }
        auto *clear = new QPushButton(uiText("Reset"), row);
        fields->addWidget(clear);
        connect(clear, &QPushButton::clicked, this, [this] {
            kindFilter_->setCurrentIndex(0);
            periodFilter_->setCurrentIndex(0);
            modFilter_->clear();
            userFilter_->clear();
            journalFilter_->clear();
        });
        row->hide();
        layout->addWidget(row);
        connect(toggle, &QPushButton::toggled, row, &QWidget::setVisible);
        connect(toggle, &QPushButton::toggled, this, [this] { updateMinimumHeight(); });
    }

    bool matchesFilters(const Action &entry) const
    {
        static constexpr Kind kinds[] = {
            Kind::Other, Kind::Ban, Kind::Timeout, Kind::Delete, Kind::Unban, Kind::Untimeout};
        const int kind = kindFilter_->currentIndex();
        if (kind == 6 && entry.kind != Kind::Other && entry.kind != Kind::Message) return false;
        if (kind > 0 && kind < 6 && entry.kind != kinds[kind]) return false;
        const auto matches = [](QLineEdit *edit, const QString &login, const QString &name) {
            auto term = edit->text().trimmed();
            if (term.startsWith('@')) term.remove(0, 1);
            return term.isEmpty() || login.contains(term, Qt::CaseInsensitive) ||
                   name.contains(term, Qt::CaseInsensitive);
        };
        return matches(modFilter_, entry.moderatorLogin, entry.moderatorDisplayName) &&
               matches(userFilter_, entry.targetLogin, entry.targetDisplayName) &&
               inPeriod(entry.createdAt, periodFilter_->currentIndex());
    }

    void applyFilters()
    {
        const auto query = journalFilter_->text().trimmed();
        for (int i = 0; i < journal_->rowCount(); ++i)
            filterJournalRow(i, query);
        if (journal_->currentRow() >= 0 && journal_->isRowHidden(journal_->currentRow()))
            journal_->clearSelection();
        auto *button = findChild<QPushButton *>("JournalFilters");
        const bool active = kindFilter_->currentIndex() || periodFilter_->currentIndex() ||
                            !userFilter_->text().isEmpty() || !modFilter_->text().isEmpty();
        button->setText(uiText("Filters") + (active ? QStringLiteral(" •") : QString{}));
        prioritizeJournalContext();
    }

    void makeStatistics()
    {
        auto *page = new QWidget(tabs_);
        auto *layout = new QVBoxLayout(page);
        auto *toolbar = new QHBoxLayout;
        statGroup_ = new QComboBox(page);
        statGroup_->addItems({uiText("By moderator"), uiText("By hour"), uiText("By day")});
        statPeriod_ = makePeriod(page, true);
        toolbar->addWidget(statGroup_);
        toolbar->addWidget(statPeriod_);
        toolbar->addStretch();
        const auto today = preview_ ? PREVIEW_ACTION_TIME.toLocalTime().date() : QDate::currentDate();
        statFrom_ = new QDateEdit(today.addDays(-6), page);
        statUntil_ = new QDateEdit(today, page);
        statFrom_->setAccessibleName(uiText("From date"));
        statUntil_->setAccessibleName(uiText("Until date"));
        for (auto *edit : {statFrom_, statUntil_})
        {
            edit->setDisplayFormat("dd.MM.yyyy");
            edit->setCalendarPopup(true);
            edit->setMaximumDate(today);
            edit->hide();
            toolbar->addWidget(edit);
            connect(edit, &QDateEdit::dateChanged, this, [this] { renderStatistics(); });
        }
        layout->addLayout(toolbar);
        statistics_ = makeTable(page, {uiText("Moderator"), uiText("Bans"), uiText("Timeouts"),
            uiText("Deletions"), uiText("AutoMod"), uiText("Requests"), uiText("Total")});
        statistics_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        statistics_->setColumnWidth(0, 180);
        statistics_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
        layout->addWidget(statistics_, 1);
        statNotice_ = new QLabel(page);
        statNotice_->setObjectName("SecondaryText");
        statNotice_->setWordWrap(true);
        layout->addWidget(statNotice_);
        for (auto *combo : {statGroup_, statPeriod_})
            connect(combo, &QComboBox::currentIndexChanged, this, [this] { renderStatistics(); });
        tabs_->addTab(page, uiText("Statistics"));
    }

    void renderStatistics()
    {
        if (!statistics_ || tabs_->currentIndex() != 4) return;
        const int group = statGroup_->currentIndex(), period = statPeriod_->currentIndex();
        statFrom_->setVisible(period == 4);
        statUntil_->setVisible(period == 4);
        updateMinimumHeight();
        statistics_->horizontalHeaderItem(0)->setText(group ? uiText("Time") : uiText("Moderator"));
        QMap<QString, std::array<int, 6>> totals;
        const auto add = [&](const QDateTime &date, const QString &who, int index) {
            if (!inPeriod(date, period)) return;
            const auto key = group ? date.toLocalTime().toString(
                group == 1 ? "yyyy-MM-dd HH:00" : "yyyy-MM-dd") :
                (who.isEmpty() ? uiText("Unknown") : who.toLower());
            if (!totals.contains(key)) totals.insert(key, std::array<int, 6>{});
            auto &line = totals[key];
            ++line[index];
            ++line[5];
        };
        for (const auto &a : actions_)
        {
            if (a.kind == Kind::Ban || a.kind == Kind::Timeout || a.kind == Kind::Delete)
                add(a.createdAt, a.moderatorLogin.isEmpty() ? a.moderatorDisplayName : a.moderatorLogin,
                    a.kind == Kind::Ban ? 0 : a.kind == Kind::Timeout ? 1 : 2);
        }
        for (const auto &d : heldqueue::decisions(room_, actor_))
            if (d.status == "approved" || d.status == "denied") add(d.time, d.moderatorLogin, 3);
        for (const auto &d : appealDecisions())
            if (d.status == "approved" || d.status == "denied") add(d.time, d.moderatorLogin, 4);
        statistics_->setRowCount(0);
        for (auto it = totals.cbegin(); it != totals.cend(); ++it)
        {
            QStringList row{it.key()};
            for (auto n : it.value()) row.append(QString::number(n));
            appendRow(statistics_, row);
            for (int col = 1; col < statistics_->columnCount(); ++col)
                statistics_->item(statistics_->rowCount() - 1, col)->setTextAlignment(Qt::AlignCenter);
        }
        auto notice = uiText("Loaded log and reviewed requests only. AutoMod includes decisions received in this session. Times are local.");
        if (totals.isEmpty()) notice.prepend(uiText("No data for this period.") + " ");
        if (period == 4 && statFrom_->date() > statUntil_->date())
            notice = uiText("Start date must not be after end date.");
        if (statisticsFailed_) notice.prepend(uiText("Request statistics may be incomplete.") + " ");
        if (statisticsBusy_) notice.prepend(uiText("Checking recent actions…") + " ");
        statNotice_->setText(notice);
    }

    void shiftJournalRows()
    {
        for (auto &context : journalContexts_)
            for (auto &link : context.rows)
                ++link.first;
    }

    void recordAction(const Action &action, int row)
    {
        actions_.insert(row, action);
    }

    QString describe(const Action &a) const
    {
        const auto who = twitchNameForList(a.moderatorLogin, a.moderatorDisplayName);
        return localTime(a.createdAt) + "  ·  " + actionName(a) +
               (who.isEmpty() ? QString{} : "  ·  " + who);
    }

    QString actionLogBody(const Action &a) const
    {
        if (preview_) return {};
        return a.text;
    }

    QString timeline(int row) const
    {
        if (row < 0 || row >= actions_.size()) return {};
        const auto &a = actions_.at(row);
        QStringList lines{describe(a)};
        if (a.kind != Kind::Delete)
        {
            const auto body = actionLogBody(a);
            if (!body.isEmpty()) lines.append(body);
        }
        const auto detail = actionContext(row);
        if (!detail.isEmpty()) lines.append(detail);
        if (!a.targetId.isEmpty())
        {
            // Only already loaded actions. Never infer a causal link from proximity.
            for (int step : {1, -1})
            {
                for (int i = row + step; i >= 0 && i < actions_.size(); i += step)
                {
                    if (actions_[i].targetId != a.targetId) continue;
                    lines.append(uiText(step == 1 ? "Earlier" : "Later") + "  ·  " + describe(actions_[i]));
                    break;
                }
            }
        }
        return lines.join(u'\n');
    }

    QString requestedBan_;
    QDateTime activeBanTime_;
    bool banNotActive_ = false, checkingBan_ = false;
    QString banReason_, banModerator_;
    QElapsedTimer banAge_, statisticsAge_;
    bool statisticsBusy_ = false, statisticsFailed_ = false;
    bool hasMoreRequests_ = false;

    bool sameAppeal(const QString &id) const
    {
        return valid() && !id.isEmpty() && id == requestedBan_ && pendingView() &&
               selectedId(appealsTable_) == id && appeals_.contains(id);
    }

    // Only the broadcaster may fetch the reason through Get Banned Users.
    // Bind the reply to both the request and the time of this exact ban.
    void requestBanReason(const QString &id, const QString &uid, QDateTime created)
    {
        if (actor_ != room_ || !sameAppeal(id)) return;
        const auto current = getApp()->getAccounts()->twitch.getCurrent();
        if (current->getOAuthToken().isEmpty()) return;
        QUrl url("https://api.twitch.tv/helix/moderation/banned");
        url.setQuery(QUrlQuery{{"broadcaster_id", room_}, {"user_id", uid}});
        QPointer<ModerationWorkspaceDialog> self(this);
        NetworkRequest(url).caller(this).timeout(5000).followRedirects(false)
            .header("Client-ID", current->getOAuthClient())
            .header("Authorization", "Bearer " + current->getOAuthToken())
            .onSuccess([self, id, uid, created](const NetworkResult &result) {
                if (!self || !self->sameAppeal(id) || self->activeBanTime_ != created) return;
                const auto rows = result.parseJson().value("data").toArray();
                if (rows.size() != 1) return;
                const auto item = rows.at(0).toObject();
                const auto stamp = QDateTime::fromString(item.value("created_at").toString(), Qt::ISODateWithMs);
                if (item.value("user_id").toString() != uid || !stamp.isValid() ||
                    !item.value("expires_at").isString() || !item.value("expires_at").toString().isEmpty() ||
                    stamp.toSecsSinceEpoch() != created.toSecsSinceEpoch()) return;
                self->banReason_ = item.value("reason").toString();
                self->banModerator_ = item.value("moderator_login").toString();
                self->refreshAppealContext();
            }).execute();
    }

    int banQuerySerial_ = 0;

    void checkAppealBan(const QString &id, const QString &uid, const QDateTime &requested)
    {
        if (!valid() || tabs_->currentIndex() != 2) return;
        if (id == requestedBan_ && banAge_.isValid() && !banAge_.hasExpired(30000)) return;
        const auto serial = ++banQuerySerial_;
        if (requestedBan_ != id)
        {
            requestedBan_ = id;
            activeBanTime_ = {};
            banNotActive_ = false;
            banReason_.clear();
            banModerator_.clear();
        }
        checkingBan_ = true;
        banAge_.start();
        QPointer<ModerationWorkspaceDialog> self(this);
        QTimer::singleShot(150, this, [self, serial, id, uid, requested] {
            if (!self || self->banQuerySerial_ != serial || !self->sameAppeal(id)) return;
            const auto [token, tv] = self->logCredentials();
            TwitchGql::getTimedChatRestriction(self->room_, uid, token,
                [self, serial, id, uid, requested](GqlChatRestrictionStatus status, QDateTime stamp) {
                    if (!self || !self->sameAppeal(id) || self->banQuerySerial_ != serial) return;
                    self->checkingBan_ = false;
                    self->banNotActive_ = !status.permanentlyBanned || !stamp.isValid() || stamp > requested;
                    const auto previous = self->activeBanTime_;
                    self->activeBanTime_ = self->banNotActive_ ? QDateTime{} : stamp;
                    if (previous != self->activeBanTime_)
                    {
                        self->banReason_.clear();
                        self->banModerator_.clear();
                    }
                    self->refreshAppealContext();
                    if (self->banNotActive_) return;
                    self->requestBanReason(id, uid, stamp);
                },
                [self, serial](const QString &) {
                    if (!self || self->banQuerySerial_ != serial) return;
                    self->checkingBan_ = false;
                    self->activeBanTime_ = {};
                    self->banReason_.clear();
                    self->banModerator_.clear();
                    self->refreshAppealContext();
                }, tv);
        });
    }

    // Do not require visiting each history filter before statistics are useful.
    void refreshDecisionStats(int page = 0)
    {
        if (preview_ || !valid() || tabs_->currentIndex() != 4) return;
        if (!page)
        {
            if (statisticsBusy_ || (statisticsAge_.isValid() && !statisticsAge_.hasExpired(60000))) return;
            statisticsAge_.start();
            statisticsFailed_ = false;
        }
        const auto status = page == 0 ? QStringLiteral("approved") : QStringLiteral("denied");
        statisticsBusy_ = true;
        QPointer<ModerationWorkspaceDialog> self(this);
        request(appealQuery(status), NetworkRequestType::Get).onSuccess(
            [self, page, status](const NetworkResult &result) {
                if (!self || !self->valid()) return;
                const auto data = moderationWorkspace::parseAppeals(result.parseJson(), self->room_, status);
                self->statisticsBusy_ = false;
                if (!data) self->statisticsFailed_ = true;
                else
                    for (const auto &item : data->items)
                        if (item.resolved.isValid())
                            self->appealHistory_.insert(item.id, {item.id, item.moderator, item.status, item.resolved});
                if (page == 0) self->refreshDecisionStats(1);
                self->renderStatistics();
            }).onError([self](const NetworkResult &) {
                if (!self || !self->valid()) return;
                self->statisticsBusy_ = false;
                self->statisticsFailed_ = true;
                self->renderStatistics();
            }).execute();
    }

    void updateRequestText(const moderationWorkspace::Appeal &a)
    {
        QString text = a.text;
        if (a.resolved.isValid())
            text += "\n\n" + localTime(a.resolved) + " · " + a.moderator;
        if (!a.resolution.isEmpty()) text += "\n" + a.resolution;
        if (pendingView() && !banReason_.isEmpty())
            text = uiText("Reason: %1").arg(banReason_) + "\n" + uiText("Request") + "  ·  " + text;
        if (appealDetail_->toPlainText() != text) appealDetail_->setPlainText(text);
    }

    void refreshAppealContext()
    {
        if (preview_ || !appealContext_ || appealContext_->isHidden() || !pendingView() ||
            tabs_->currentIndex() != 2 || !valid()) return;
        const auto a = appeals_.value(selectedId(appealsTable_));
        if (a.userId.isEmpty()) return;
        checkAppealBan(a.id, a.userId, a.created);
        QString text = checkingBan_ ? uiText("Checking ban with Twitch…") :
                                     uiText("Twitch did not confirm an active ban for this request.");
        if (activeBanTime_.isValid() && !banNotActive_)
        {
            text = uiText("Ban") + "  ·  " + localTime(activeBanTime_);
            auto mod = banModerator_;
            if (mod.isEmpty())
            {
                for (const auto &action : actions_)
                    if (action.targetId == a.userId && action.kind == Kind::Ban &&
                        action.createdAt.toSecsSinceEpoch() == activeBanTime_.toSecsSinceEpoch())
                    {
                        mod = twitchNameForList(action.moderatorLogin, action.moderatorDisplayName);
                        break;
                    }
            }
            if (!mod.isEmpty()) text += "  ·  " + mod;
        }
        historyView_->setBanTime(activeBanTime_);
        appealContext_->setText(text);
        updateRequestText(a);
    }

    struct JournalSnapshot {
        GqlModerationActionLogPage first;
        QElapsedTimer age;
    };
    static QCache<QString, JournalSnapshot> &snapshots()
    {
        static QCache<QString, JournalSnapshot> pages(16);
        return pages;
    }
    QString journalKey() const
    {
        return actor_ + "/" + room_ + "/" + target_;
    }

    void rememberFirst(const GqlModerationActionLogPage &page)
    {
        if (preview_ || !target_.isEmpty() || page.actions.isEmpty()) return;
        auto *snapshot = new JournalSnapshot{page, {}};
        snapshot->age.start();
        snapshots().insert(journalKey(), snapshot);
    }

    void openJournal()
    {
        if (!valid()) return;
        const auto *prior = snapshots().object(journalKey());
        if (!prior || prior->age.hasExpired(90000))
        {
            loadJournal(true);
            return;
        }
        const auto page = prior->first;
        ++journalGeneration_;
        const auto &head = page.actions.front();
        recentAnchor_ = head.id.isEmpty() ? head.cursor : head.id;
        for (const auto &a : page.actions) appendJournalAction(a);
        journalDone_ = !page.hasNextPage;
        journalCursor_ = page.nextCursor;
        if (!journalCursor_.isEmpty()) journalCursors_.insert(journalCursor_);
        finishJournal(uiText("Checking recent actions…"), false);
        nextJournalPoll_ = 0;
        pollJournal();
    }

    QString journalSummary() const
    {
        return uiText("Twitch: %1 actions loaded · %2").arg(actions_.size())
            .arg(journalDone_ ? uiText("End of available log") : uiText("Recent actions"));
    }

    void pollJournal()
    {
        if (preview_ || !valid() || polling_ || journalBusy_ || !isVisible() ||
            QDateTime::currentMSecsSinceEpoch() < nextJournalPoll_) return;
        if (journalSeen_.isEmpty() && !journalDone_ && recentAnchor_.isEmpty()) return;
        polling_ = true;
        pollPage(journalGeneration_, {}, {}, 0);
    }

    void pollPage(quint64 generation, QString cursor, QVector<Action> fresh, int depth)
    {
        const QPointer<ModerationWorkspaceDialog> self(this);
        TwitchGql::getModerationActionLogs(room_, cursor, logToken(),
            [self, generation, cursor, fresh = std::move(fresh), depth](GqlModerationActionLogPage page) mutable {
                if (!self || !self->canReadJournal(generation)) return;
                if (!depth && !page.actions.isEmpty() &&
                    (!page.hasNextPage || !page.nextCursor.isEmpty()))
                    self->rememberFirst(page);
                bool overlap = false;
                for (const auto &a : page.actions)
                {
                    const auto id = a.id.isEmpty() ? a.cursor : a.id;
                    if (id.isEmpty()) continue;
                    if (self->recentAnchor_ == id || self->journalSeen_.contains(id))
                    {
                        overlap = true;
                        break;
                    }
                    fresh.append(a);
                }
                if (!overlap && page.hasNextPage && !self->recentAnchor_.isEmpty())
                {
                    if (depth < 3 && !page.nextCursor.isEmpty() && page.nextCursor != cursor)
                    {
                        self->pollPage(generation, page.nextCursor, std::move(fresh), depth + 1);
                        return;
                    }
                    // More than four new pages: don't join disjoint ranges.
                    self->polling_ = false;
                    if (!self->journalBusy_) self->loadJournal(true);
                    else self->nextJournalPoll_ = QDateTime::currentMSecsSinceEpoch() + 15000;
                    return;
                }
                self->polling_ = false;
                self->pollFailures_ = 0;
                self->nextJournalPoll_ = QDateTime::currentMSecsSinceEpoch() + 15000;
                if (!fresh.isEmpty())
                {
                    self->recentAnchor_ = fresh.first().id.isEmpty() ? fresh.first().cursor : fresh.first().id;
                    auto *bar = self->journal_->verticalScrollBar();
                    const int value = bar->value(), oldCount = self->journal_->rowCount();
                    const auto anchor = self->journal_->rowAt(0);
                    QPersistentModelIndex top(self->journal_->model()->index(anchor, 0));
                    self->journal_->setUpdatesEnabled(false);
                    {
                        QSignalBlocker block(self->journal_);
                        for (auto it = fresh.crbegin(); it != fresh.crend(); ++it)
                            self->appendJournalAction(*it, true);
                    }
                    if (value && top.isValid() && self->journal_->rowCount() > oldCount)
                        self->journal_->scrollTo(top, QAbstractItemView::PositionAtTop);
                    self->journal_->setUpdatesEnabled(true);
                    self->updateJournalDetail();
                    self->renderStatistics();
                    self->prioritizeJournalContext();
                }
                if (self->periodFilter_->currentIndex() > 0) self->applyFilters();
                if (!self->journalBusy_ && !self->journalReadFailed_)
                    self->updateJournalStatus(self->journalSummary());
            },
            [self, generation](const QString &) {
                if (!self || !self->canReadJournal(generation)) return;
                self->polling_ = false;
                self->pollFailures_ = std::min(self->pollFailures_ + 1, 4);
                self->nextJournalPoll_ = QDateTime::currentMSecsSinceEpoch() +
                                         (15000 << self->pollFailures_);
                self->updateJournalStatus(uiText("Log update failed. Showing saved actions. Retrying automatically."));
            });
    }
    QString recentAnchor_;
    bool journalReadFailed_ = false;

    void makeJournal()
    {
        auto *page = new QWidget(tabs_);
        auto *layout = new QVBoxLayout(page);
        auto *tools = new QHBoxLayout;
        journalFilter_ = new QLineEdit(page);
        journalFilter_->setPlaceholderText(uiText("Search loaded actions"));
        journalRefresh_ = new QPushButton(uiText("Refresh"), page);
        journalMore_ = new QPushButton(uiText("Retry"), page);
        journalMore_->hide();
        tools->addWidget(journalFilter_, 1);
        tools->addWidget(journalRefresh_);
        tools->addWidget(journalMore_);
        layout->addLayout(tools);
        makeFilters(page, tools, layout);
        journal_ = makeTable(page, {uiText("Time"), uiText("Action"), uiText("Moderator"), uiText("User"),
                                    uiText("Message context")});
        const int timeWidth = std::max(144, fontMetrics().horizontalAdvance("00.00.00 00:00:00") + 21);
        const int nameWidth = std::clamp(fontMetrics().horizontalAdvance("ExampleModerator") + 24, 152, 192);
        journal_->setColumnWidth(0, timeWidth);
        journal_->setColumnWidth(1, std::max(155, fontMetrics().horizontalAdvance(uiText("Delete message")) + 20));
        journal_->setColumnWidth(2, nameWidth);
        journal_->setColumnWidth(3, nameWidth);
        journal_->setColumnWidth(4, journal_->horizontalHeader()->sectionSizeHint(4));
        layout->addWidget(journal_, 1);
        journalDetails_ = new QStackedLayout;
        layout->addLayout(journalDetails_);
        journalDetail_ = new QPlainTextEdit(page);
        journalDetail_->setObjectName("ModerationWorkspaceJournalDetail");
        journalDetail_->setReadOnly(true);
        journalDetail_->setSizePolicy(journalDetail_->sizePolicy().horizontalPolicy(),
                                      QSizePolicy::Ignored);
        journalDetail_->setMinimumHeight(journalDetail_->fontMetrics().lineSpacing() * 3 + 18);
        journalDetail_->setMaximumHeight(146);
        journalDetails_->addWidget(journalDetail_);
        journalPrompt_ = new QLabel(uiText("Select a row for details. Double-click to open the user card."), page);
        journalPrompt_->setObjectName("SecondaryText");
        journalPrompt_->setProperty("moderationJournalPrompt", true);
        journalPrompt_->setWordWrap(true);
        journalPrompt_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
        journalDetails_->addWidget(journalPrompt_);
        journalDetails_->setCurrentWidget(journalPrompt_);
        journalStatus_ = new QLabel(this);
        journalStatus_->setWordWrap(true);
        journalStatus_->setObjectName("SecondaryText");
        journalStatus_->setProperty("moderationJournalStatus", true);
        journalStatus_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
        tabs_->addTab(page, uiText("Moderation log"));
        connect(journalRefresh_, &QPushButton::clicked, this, [this] { loadJournal(true); });
        connect(journalMore_, &QPushButton::clicked, this, [this] { loadJournal(false); });
        connect(journalFilter_, &QLineEdit::textChanged, this, [this] { applyFilters(); });
        connect(journal_, &QTableWidget::cellDoubleClicked, this, [this](int row, int column) {
            if (row < 0 || row >= actions_.size()) return;
            const auto &a = actions_.at(row);
            if (column == 2) openPerson(a.moderatorLogin, a.moderatorId);
            else openPerson(a.targetLogin, a.targetId);
        });
        connect(journal_, &QTableWidget::itemSelectionChanged, this, [this] {
            updateJournalDetail();
        });
        contextTimer_ = new QTimer(this);
        contextTimer_->setSingleShot(true);
        contextTimer_->setTimerType(Qt::PreciseTimer);
        contextSpacing_.start();
        connect(contextTimer_, &QTimer::timeout, this, [this] {
            requestJournalContext(journalGeneration_);
        });
        watchJournalContext();
    }

    void filterJournalRow(int row, const QString &query)
    {
        bool matches = query.isEmpty();
        for (int column = 0; !matches && column < journal_->columnCount(); ++column)
        {
            matches = journal_->item(row, column)->text().contains(query, Qt::CaseInsensitive);
        }
        if (!matches)
            matches = journal_->item(row, 4)->data(MESSAGE_TEXT_ROLE)
                          .toString().contains(query, Qt::CaseInsensitive);
        if (matches && row < actions_.size()) matches = matchesFilters(actions_.at(row));
        if (journal_->isRowHidden(row) == matches)
            journal_->setRowHidden(row, !matches);
        if (!matches && journal_->currentRow() == row) journal_->clearSelection();
    }

    void updateJournalDetail()
    {
        const auto selection = journal_->selectionModel()->selectedRows(4);
        const auto *selected = selection.isEmpty() ? nullptr : journal_->itemFromIndex(selection.front());
        journalDetails_->setCurrentWidget(selected ? static_cast<QWidget *>(journalDetail_) : journalPrompt_);
        refreshAppealContext();
        const auto text = selected ? timeline(selected->row()) : QString{};
        if (journalDetail_->toPlainText() != text)
            journalDetail_->setPlainText(text);
    }

    QElapsedTimer localIndexAge_;

    void indexLocalJournalMessages(bool recent = false)
    {
        const auto name = preview_ ? QStringLiteral("example_channel") : channel_->getName();
        const auto index = [&](const Message &message) {
            if (message.platform != MessagePlatform::AnyOrTwitch ||
                message.channelName.compare(name, Qt::CaseInsensitive) != 0 ||
                message.userID.isEmpty() || (!target_.isEmpty() && message.userID != target_) ||
                message.id.isEmpty() || message.id.startsWith(u"automod_") ||
                !message.serverReceivedTime.isValid() || message.messageText.isEmpty() ||
                message.flags.hasAny(MessageFlag::System, MessageFlag::ModerationAction,
                                     MessageFlag::Whisper, MessageFlag::AutoMod,
                                     MessageFlag::AutoModBlockedTerm, MessageFlag::AutoModOffendingMessage,
                                     MessageFlag::AutoModOffendingMessageHeader, MessageFlag::RestrictedMessage,
                                     MessageFlag::Subscription, MessageFlag::SharedMessage))
            {
                return;
            }
            journalContexts_[message.userID].local.try_emplace(
                message.serverReceivedTime.toMSecsSinceEpoch(), message.messageText);
        };
        localIndexAge_.start();
        if (preview_)
        {
            Message message;
            message.id = QStringLiteral("fixture-message");
            message.userID = QStringLiteral("10001");
            message.channelName = name;
            message.serverReceivedTime = PREVIEW_ACTION_TIME.addSecs(-15);
            message.messageText = QStringLiteral("Earlier chat message from ExampleUser (local copy)");
            index(message);
            message.serverReceivedTime = PREVIEW_ACTION_TIME.addSecs(-18);
            message.messageText = QStringLiteral("Local-only line must not appear");
            index(message);
            message.serverReceivedTime = PREVIEW_ACTION_TIME.addSecs(-4);
            message.messageText = QStringLiteral("Held AutoMod fixture must not appear");
            message.flags.set(MessageFlag::AutoModOffendingMessage);
            index(message);
            message.flags.unset(MessageFlag::AutoModOffendingMessage);
            message.channelName = QStringLiteral("other_channel");
            message.messageText = QStringLiteral("Other channel fixture must not appear");
            index(message);
            message.channelName = name;
            message.userID = QStringLiteral("10002");
            message.messageText = QStringLiteral("Different user fixture must not appear");
            index(message);
            message.userID = QStringLiteral("10001");
            message.serverReceivedTime = PREVIEW_ACTION_TIME;
            message.messageText = QStringLiteral("Message at the action time must not appear");
            index(message);
            return;
        }
        const auto snapshot = recent ? channel_->getMessageSnapshot(500) : channel_->getMessageSnapshot();
        for (const auto &message : snapshot)
        {
            if (message)
                index(*message);
        }
    }

    struct CachedLines {
        QStringList lines;
        QElapsedTimer age;
    };

    static QCache<QString, CachedLines> &verifiedContextCache()
    {
        static QCache<QString, CachedLines> cache(MAX_CACHED_CONTEXTS);
        return cache;
    }

    static constexpr int DETAIL_ROLE = Qt::UserRole + 73;
    static constexpr int CACHE_KEY_ROLE = Qt::UserRole + 74;
    static constexpr int MESSAGE_TEXT_ROLE = Qt::UserRole + 75;
    static constexpr int AUTO_PAGES = 8;
    static constexpr int SELECTED_PAGES = 24;

    QString actionContext(int row) const
    {
        auto *cell = journal_->item(row, 4);
        return cell ? cell->data(DETAIL_ROLE).toString() : QString{};
    }

    void fillJournalContext(int row, const QStringList &lines, const QString &fallback,
                            const QStringList &local = {})
    {
        auto *cell = journal_->item(row, 4);
        if (!cell)
            return;
        QString detail;
        const auto &shown = lines.isEmpty() ? local : lines;
        if (shown.isEmpty())
            detail = fallback;
        else
        {
            detail = lines.isEmpty() ? uiText("From live chat · context only, unverified") :
                                       uiText("Chat before the action (context only)");
            for (auto it = shown.crbegin(); it != shown.crend(); ++it)
                detail += u'\n' + *it;
        }
        if (cell->data(DETAIL_ROLE).toString() != detail)
        {
            cell->setData(DETAIL_ROLE, detail);
            cell->setData(MESSAGE_TEXT_ROLE, shown.join(u'\n'));
        }
        const auto text = shown.isEmpty() ? fallback : shown.front();
        if (text != cell->text())
            cell->setText(text);
    }

    QString contextFallback(const JournalContext &context, qint64 time) const
    {
        if (context.failed)
            return uiText("Previous message lookup failed.");
        if (!context.needsContextAt(time))
            return uiText("No earlier chat message found.");
        if (context.pages >= SELECTED_PAGES)
            return uiText("Earlier chat not found in the pages checked.");
        if (context.pages >= AUTO_PAGES)
            return uiText("Select this row to search further.");
        return uiText("Looking for the previous message…");
    }

    void appendJournalAction(const GqlModerationActionLogEntry &action, bool prepend = false)
    {
        const auto id = action.id.isEmpty() ? action.cursor : action.id;
        if (id.isEmpty() || !action.createdAt.isValid() || journalSeen_.contains(id) ||
            (!target_.isEmpty() && action.targetId != target_))
            return;
        journalSeen_.insert(id);
        if (prepend)
            shiftJournalRows();
        const int row = prepend ? 0 : journal_->rowCount();
        const auto time = action.createdAt.toMSecsSinceEpoch();
        appendRow(journal_, {localTime(action.createdAt), actionName(action),
                             twitchNameForList(action.moderatorLogin, action.moderatorDisplayName),
                             twitchNameForList(action.targetLogin, action.targetDisplayName),
                             QStringLiteral("—")}, id, prepend);
        auto *first = journal_->item(row, 0);
        first->setData(CONTEXT_SENDER_ROLE, action.targetId);
        first->setData(CONTEXT_TIME_ROLE, time);
        auto *cell = journal_->item(row, 4);
        if (action.kind == GqlModerationActionKind::Delete)
        {
            const auto body = journalDeletion::confirmedBody(actor_, room_, action.targetId,
                action.moderatorId, time, QString{}, action.text);
            const auto text = body.isEmpty() ? uiText("Deletion · message unavailable") : body;
            cell->setText(text);
            cell->setData(DETAIL_ROLE, body.isEmpty()
                ? uiText("Twitch log entry") + u'\n' + action.text
                : uiText("Deleted message · Twitch") + u'\n' + body);
        }
        else if ((action.kind == GqlModerationActionKind::Ban ||
                  action.kind == GqlModerationActionKind::Timeout) && !action.targetId.isEmpty())
        {
            const auto key = QStringList{actor_, room_, action.targetId,
                QString::number(time), id}.join(QChar(0x1f));
            auto *cached = verifiedContextCache().object(key);
            if (cached && !cached->age.hasExpired(300000))
                fillJournalContext(row, cached->lines, uiText("No earlier chat message found."));
            else
            {
                if (!localIndexAge_.isValid()) indexLocalJournalMessages();
                else if (prepend && !preview_ && localIndexAge_.elapsed() >= 1000)
                    indexLocalJournalMessages(true);
                first->setData(CACHE_KEY_ROLE, key);
                auto &context = journalContexts_[action.targetId];
                if (prepend && !context.rows.empty())
                {
                    if (contextInFlight_.contains(action.targetId))
                        context.resetOnReply = true;
                    else
                        context.resetSearch();
                }
                context.rows.emplace_back(row, time);
                fillJournalContext(row, context.before(time), contextFallback(context, time),
                                   context.before(time, true));
                queueJournalContext(action.targetId, context);
            }
        }
        tintAction(journal_, action.kind, row);
        recordAction(action, row);
        filterJournalRow(row, journalFilter_->text().trimmed());
    }

    bool canReadJournal(quint64 generation) const
    {
        return generation == journalGeneration_ && isVisible() && (preview_ || valid());
    }

    void loadJournal(bool reset)
    {
        if (!canReadJournal(journalGeneration_) || journalBusy_ || (!reset && journalDone_))
            return;
        pagesInBurst_ = 0;
        if (reset)
        {
            ++journalGeneration_;
            polling_ = false;
            contextTimer_->stop();
            contextInFlight_.clear();
            localIndexAge_.invalidate();
            recentAnchor_.clear();
            actions_.clear();
            journal_->setRowCount(0);
            journalDetail_->clear();
            journalCursor_.clear();
            journalSeen_.clear();
            journalCursors_.clear();
            journalContexts_.clear();
            journalDone_ = false;
        }
        journalBusy_ = true;
        journalRefresh_->setEnabled(false);
        journalMore_->hide();
        requestJournalPage(journalGeneration_);
    }

    void finishJournal(QString status, bool canRetry)
    {
        journalBusy_ = false;
        journalRefresh_->setEnabled(true);
        journalReadFailed_ = canRetry;
        journalMore_->setText(uiText(canRetry ? "Retry" : "Load earlier"));
        journalMore_->adjustSize();
        journalMore_->setVisible(canRetry || !journalDone_);
        if (!canRetry) nextJournalPoll_ = QDateTime::currentMSecsSinceEpoch() + 15000;
        refreshAppealContext();
        renderStatistics();
        prioritizeJournalContext();
        updateJournalStatus(std::move(status));
    }

    void requestJournalPage(quint64 generation)
    {
        if (!canReadJournal(generation))
            return;
        updateJournalStatus(uiText("Twitch: %1 actions loaded · %2")
            .arg(journal_->rowCount()).arg(uiText("Loading Twitch moderation log…")));
        const QPointer<ModerationWorkspaceDialog> self(this);
        const auto cursor = journalCursor_;
        const auto success = [self, cursor, generation](GqlModerationActionLogPage page) {
            if (!self || !self->canReadJournal(generation))
                return;
            if (page.hasNextPage && (page.nextCursor.isEmpty() || page.nextCursor == cursor ||
                                     self->journalCursors_.contains(page.nextCursor)))
            {
                self->finishJournal(uiText("Twitch returned an incomplete moderation log. Refresh to retry."), true);
                return;
            }
            if (cursor.isEmpty()) self->rememberFirst(page);
            if (self->recentAnchor_.isEmpty() && !page.actions.isEmpty())
            {
                const auto &a = page.actions.front();
                self->recentAnchor_ = a.id.isEmpty() ? a.cursor : a.id;
            }
            self->journalCursor_ = page.nextCursor;
            self->journalDone_ = !page.hasNextPage;
            if (!page.nextCursor.isEmpty())
                self->journalCursors_.insert(page.nextCursor);
            for (const auto &entry : page.actions)
                self->appendJournalAction(entry);
            if (self->journalDone_)
            {
                self->finishJournal(uiText("Twitch: %1 actions loaded · %2")
                    .arg(self->journal_->rowCount()).arg(uiText("End of available log")), false);
                return;
            }
            if (++self->pagesInBurst_ >= 3 && !self->preview_)
            {
                self->finishJournal(self->journalSummary(), false);
                return;
            }
            QTimer::singleShot(JOURNAL_PAGE_INTERVAL_MS, self, [self, generation] {
                if (self)
                    self->requestJournalPage(generation);
            });
        };
        if (preview_)
        {
            GqlModerationActionLogEntry first{
                .id = QStringLiteral("fixture-1"),
                .text = QStringLiteral("Action description must not appear"),
                .createdAt = PREVIEW_ACTION_TIME,
                .kind = GqlModerationActionKind::Ban,
                .moderatorLogin = QStringLiteral("examplemoderator"),
                .moderatorDisplayName = QStringLiteral("ExampleModerator"),
                .targetId = QStringLiteral("10001"),
                .targetLogin = QStringLiteral("exampleuser"),
                .targetDisplayName = QStringLiteral("ExampleUser")};
            if (cursor.isEmpty())
                success({{first}, QStringLiteral("fixture-empty-page"), true});
            else if (cursor == u"fixture-empty-page")
                success({{}, QStringLiteral("fixture-last-page"), true});
            else
            {
                auto last = first;
                last.id = QStringLiteral("fixture-2");
                last.createdAt = PREVIEW_ACTION_TIME.addSecs(-60);
                last.kind = GqlModerationActionKind::Untimeout;
                auto oldest = last;
                oldest.id = QStringLiteral("fixture-3");
                oldest.createdAt = PREVIEW_ACTION_TIME.addSecs(-90);
                oldest.kind = GqlModerationActionKind::Other;
                oldest.icon = QStringLiteral("VIP");
                oldest.text = QStringLiteral("ExampleModerator added ExampleVip as a VIP.");
                oldest.targetId = QStringLiteral("10003");
                oldest.targetLogin = QStringLiteral("examplevip");
                oldest.targetDisplayName = QStringLiteral("ExampleVip");
                auto fourth = oldest;
                fourth.id = QStringLiteral("fixture-4");
                fourth.createdAt = PREVIEW_ACTION_TIME.addSecs(-100);
                fourth.kind = GqlModerationActionKind::Ban;
                fourth.targetId = QStringLiteral("10004");
                fourth.targetLogin = QStringLiteral("examplesender");
                fourth.targetDisplayName = QStringLiteral("ExampleSender");
                success({{first, last, oldest, fourth}, {}, false});
            }
            return;
        }
        TwitchGql::getModerationActionLogs(room_, cursor, logToken(), success,
            [self, generation](const QString &) {
                if (self && self->canReadJournal(generation))
                {
                    self->finishJournal(uiText("Twitch moderation log unavailable. Check Twitch permissions or try again."), true);
                }
            });
    }


    void watchJournalContext()
    {
        connect(journal_->verticalScrollBar(), &QScrollBar::rangeChanged, this,
                [this] { prioritizeJournalContext(); });
        connect(journal_->verticalScrollBar(), &QScrollBar::valueChanged, this,
                [this] { prioritizeJournalContext(); });
        connect(journal_, &QTableWidget::itemSelectionChanged, this,
                [this] { prioritizeJournalContext(); });
        connect(tabs_, &QTabWidget::currentChanged, this,
                [this] { prioritizeJournalContext(); });
    }

    void prioritizeJournalContext()
    {
        scheduleJournalContext();
    }

    int contextInterval() const
    {
        return preview_ ? 45 : CONTEXT_PAGE_INTERVAL_MS;
    }

    int priorityContextRow() const
    {
        const int row = journal_->currentRow();
        if (row < 0 || journal_->isRowHidden(row))
            return -1;
        const auto *cell = journal_->item(row, 0);
        if (!cell || !cell->isSelected() || !cell->data(CACHE_KEY_ROLE).isValid())
            return -1;
        const auto uid = cell->data(CONTEXT_SENDER_ROLE).toString();
        const auto it = journalContexts_.constFind(uid);
        return it != journalContexts_.cend() && it->pages < SELECTED_PAGES &&
                       !contextInFlight_.contains(uid) &&
                       it->needsContextAt(cell->data(CONTEXT_TIME_ROLE).toLongLong())
                   ? row : -1;
    }

    void scheduleJournalContext()
    {
        if (!contextTimer_ || contextRequestsInFlight_ >= MAX_CONTEXT_REQUESTS)
            return;
        const int delay = contextBudget_.delay(contextSpacing_.elapsed(), contextInterval(),
                                               priorityContextRow() >= 0);
        if (!contextTimer_->isActive() || contextTimer_->remainingTime() > delay)
            contextTimer_->start(delay);
    }

    void queueJournalContext(const QString &, const JournalContext &context)
    {
        if (!context.rows.empty())
            scheduleJournalContext();
    }

    bool finishContextRequest(const QString &uid, quint64 generation)
    {
        --contextRequestsInFlight_;
        if (!canReadJournal(generation))
        {
            if (canReadJournal(journalGeneration_))
                scheduleJournalContext();
            return false;
        }
        contextInFlight_.remove(uid);
        return true;
    }

    void updateJournalContextRows(const JournalContext &context)
    {
        const auto query = journalFilter_->text().trimmed();
        bool selectedChanged = false;
        for (const auto &[row, time] : context.rows)
        {
            const auto *first = journal_->item(row, 0);
            if (!first)
                continue;
            const auto lines = context.before(time);
            const auto local = context.before(time, true);
            if (!context.failed && !context.needsContextAt(time) && (!lines.isEmpty() || local.isEmpty()))
            {
                auto *cached = new CachedLines{lines, {}};
                cached->age.start();
                verifiedContextCache().insert(first->data(CACHE_KEY_ROLE).toString(), cached);
            }
            fillJournalContext(row, lines, contextFallback(context, time), local);
            selectedChanged |= first->isSelected();
            filterJournalRow(row, query);
        }
        if (selectedChanged)
            updateJournalDetail();
    }

    void acceptJournalContext(const GqlUsercardMessagePageRequest &request,
                              quint64 generation, std::optional<GqlUsercardMessagePage> page)
    {
        const auto &uid = request.senderId;
        if (!finishContextRequest(uid, generation))
            return;
        auto &context = journalContexts_[uid];
        if (context.resetOnReply)
        {
            context.resetSearch();
            scheduleJournalContext();
            return;
        }
        if (!page || (page->hasNextPage && (page->nextCursor.isEmpty() ||
                                           page->nextCursor == request.cursor ||
                                           context.cursors.contains(page->nextCursor))))
        {
            context.failed = true;
            updateJournalContextRows(context);
            scheduleJournalContext();
            return;
        }
        ++context.pages;
        context.done = !page->hasNextPage;
        context.cursor = page->nextCursor;
        if (!context.cursor.isEmpty())
            context.cursors.insert(context.cursor);
        for (const auto &message : page->messages)
        {
            const auto time = QDateTime::fromString(message.sentAt, Qt::ISODateWithMs);
            if (message.senderId != uid || !time.isValid() || message.text.isEmpty())
                continue;
            const auto stamp = time.toMSecsSinceEpoch();
            context.oldestRemote = std::min(context.oldestRemote, stamp);
            // Twitch is authoritative. A live or restored chat copy is only a
            // placeholder, and must not overwrite Twitch on timestamp overlap.
            context.messages.insert_or_assign(stamp, message.text);
        }
        updateJournalContextRows(context);
        scheduleJournalContext();
    }

    void requestJournalContext(quint64 generation)
    {
        if (!canReadJournal(generation))
            return;
        const auto now = contextSpacing_.elapsed();
        const auto selected = priorityContextRow();
        if (contextBudget_.delay(now, contextInterval(), selected >= 0) > 0)
        {
            scheduleJournalContext();
            return;
        }
        const int available = std::min(MAX_CONTEXT_REQUESTS - contextRequestsInFlight_,
                                       contextBudget_.available(now, contextInterval()));
        const int limit = contextBatchingSupported_ ? available : std::min(available, 1);
        QVector<GqlUsercardMessagePageRequest> requests;
        const auto tryRow = [&](int row, int budget) {
            if (row < 0 || requests.size() >= limit)
                return;
            const auto *item = journal_->item(row, 0);
            // Only ban/timeout rows can carry a cache key.
            if (!item || !item->data(CACHE_KEY_ROLE).isValid())
                return;
            const auto uid = item->data(CONTEXT_SENDER_ROLE).toString();
            const auto it = journalContexts_.constFind(uid);
            const auto stamp = item->data(CONTEXT_TIME_ROLE).toLongLong();
            if (it == journalContexts_.cend() || it->pages >= budget ||
                contextInFlight_.contains(uid) || !it->needsContextAt(stamp))
                return;
            contextInFlight_.insert(uid);
            requests.push_back({uid, it->cursor});
        };
        if (journal_->isVisible() || preview_)
        {
            if (selected >= 0)
                tryRow(selected, SELECTED_PAGES);
            // Enumerate visible rows by pixel, skipping arbitrarily many
            // hidden filter results without scanning the full table.
            const int bottom = journal_->viewport()->height();
            for (int y = 0; y < bottom && requests.size() < limit;)
            {
                const int shown = journal_->rowAt(y);
                if (shown < 0)
                    break;
                tryRow(shown, AUTO_PAGES);
                y = std::max(y + 1, journal_->rowViewportPosition(shown) +
                                     journal_->rowHeight(shown));
            }
        }
        if (requests.isEmpty())
            return;

        const int operationCount = int(requests.size());
        contextRequestsInFlight_ += operationCount;
        contextBudget_.consume(now, contextInterval(), operationCount);
        const QPointer<ModerationWorkspaceDialog> self(this);
        if (preview_)
        {
            setProperty("ModerationWorkspaceFixtureContextOperations",
                        property("ModerationWorkspaceFixtureContextOperations").toInt() + operationCount);
            setProperty("ModerationWorkspaceFixturePeakRequests",
                        std::max(property("ModerationWorkspaceFixturePeakRequests").toInt(),
                                 contextRequestsInFlight_));
            setProperty("ModerationWorkspaceFixturePeakBatch",
                        std::max(property("ModerationWorkspaceFixturePeakBatch").toInt(),
                                 operationCount));
            for (const auto &request : requests)
            {
                const auto &uid = request.senderId;
                const int number = request.cursor.isEmpty() ? 1 : request.cursor.toInt() + 1;
                GqlUsercardMessagePage page;
                page.hasNextPage = uid == u"10001" && number < 6;
                if (page.hasNextPage)
                    page.nextCursor = QString::number(number);
                if (uid == u"10001" && number == 1)
                {
                    GqlUsercardMessage first;
                    first.senderId = uid;
                    first.sentAt = PREVIEW_ACTION_TIME.addSecs(-15).toString(Qt::ISODateWithMs);
                    first.text = QStringLiteral("Earlier chat message from ExampleUser");
                    page.messages.push_back(std::move(first));
                }
                if (uid == u"10001" && number == 6)
                {
                    GqlUsercardMessage older;
                    older.senderId = uid;
                    older.sentAt = PREVIEW_ACTION_TIME.addSecs(-75).toString(Qt::ISODateWithMs);
                    older.text = QStringLiteral("Earlier chat recovered from page six");
                    page.messages.push_back(std::move(older));
                }
                const int delay = uid == u"10001" && request.cursor.isEmpty() ? 420 : 0;
                QTimer::singleShot(delay, this,
                    [this, request, generation, page = std::move(page)]() mutable {
                        acceptJournalContext(request, generation, std::move(page));
                    });
            }
        }
        else if (requests.size() == 1)
        {
            const auto request = requests.front();
            TwitchGql::getUsercardMessagesBySender(room_, request.senderId, request.cursor, logToken(), this,
                [self, request, generation](GqlUsercardMessagePage page) {
                    if (self)
                        self->acceptJournalContext(request, generation, std::move(page));
                },
                [self, request, generation](const QString &) {
                    if (self)
                        self->acceptJournalContext(request, generation, std::nullopt);
                });
        }
        else
        {
            TwitchGql::getUsercardMessagesBySenders(room_, requests, logToken(), this,
                [self, requests, generation](std::optional<GqlUsercardMessagePages> pages) {
                    if (!self)
                        return;
                    if (!pages)
                    {
                        // A server which doesn't return positional replies
                        // can still serve the same persisted requests one at a time.
                        for (const auto &request : requests)
                        {
                            if (self->finishContextRequest(request.senderId, generation))
                            {
                                self->contextBatchingSupported_ = false;
                                self->queueJournalContext(request.senderId,
                                    *self->journalContexts_.constFind(request.senderId));
                            }
                        }
                        return;
                    }
                    for (qsizetype i = 0; i < requests.size(); ++i)
                        self->acceptJournalContext(requests[i], generation, std::move((*pages)[i]));
                },
                [self, requests, generation] {
                    if (!self)
                        return;
                    for (const auto &request : requests)
                        self->acceptJournalContext(request, generation, std::nullopt);
                });
        }
        scheduleJournalContext();
    }

    pajlada::Signals::SignalHolder heldConnections_;
    QLabel *heldFeedStatus_{};
    bool heldSyncScheduled_ = false;
    QString heldNotice_, heldDetailId_;

    void makeAutoMod()
    {
        auto *page = new QWidget(tabs_);
        auto *layout = new QVBoxLayout(page);
        heldFeedStatus_ = new QLabel(page);
        heldFeedStatus_->setTextFormat(Qt::PlainText);
        heldFeedStatus_->setWordWrap(true);
        heldFeedStatus_->setObjectName("SecondaryText");
        heldFeedStatus_->setText(uiText("AutoMod messages received by this client. Earlier held messages may be available only in Twitch Mod View."));
        layout->addWidget(heldFeedStatus_);
        heldTable_ = makeTable(page, {uiText("Waiting"), uiText("User"), uiText("Message")});
        layout->addWidget(heldTable_, 1);
        heldDetail_ = new QPlainTextEdit(page);
        heldDetail_->setReadOnly(true);
        heldDetail_->setMaximumHeight(112);
        layout->addWidget(heldDetail_);
        auto *buttons = new QHBoxLayout;
        heldStatus_ = new QLabel(page);
        heldStatus_->setTextFormat(Qt::PlainText);
        heldStatus_->setWordWrap(true);
        buttons->addWidget(heldStatus_, 1);
        allow_ = new QPushButton(uiText("Allow"), page);
        deny_ = new QPushButton(uiText("Deny"), page);
        buttons->addWidget(allow_);
        buttons->addWidget(deny_);
        layout->addLayout(buttons);
        tabs_->addTab(page, uiText("AutoMod"));
        connect(heldTable_, &QTableWidget::itemSelectionChanged, this, [this] {
            heldNotice_.clear();
            updateHeldSelection();
        });
        connect(allow_, &QPushButton::clicked, this, [this] { decideHeld(true); });
        connect(deny_, &QPushButton::clicked, this, [this] { decideHeld(false); });
        updateHeldSelection();
    }

    void watchHeld()
    {
        if (!heldTable_ || preview_)
            return;
        const auto schedule = [this] {
            if (heldSyncScheduled_)
                return;
            heldSyncScheduled_ = true;
            QTimer::singleShot(0, this, [this] {
                heldSyncScheduled_ = false;
                if (valid())
                    syncHeldRows();
            });
        };
        heldConnections_.managedConnect(heldqueue::changed(),
            [this, schedule](const QString &room, const QString &actor) {
                if (room == room_ && actor == actor_)
                    schedule();
            });
        schedule();
    }

    // Only reconcile on a batch of EventSub events. Keep unaffected rows,
    // the current item, and the text selection in the detail view intact.
    void syncHeldRows()
    {
        if (!heldTable_ || !valid())
            return;
        const auto &feed = heldqueue::snapshot(room_, actor_);
        const auto selected = selectedId(heldTable_);
        {
            const QSignalBlocker block(heldTable_);
            if (!feed.pending.contains(selected))
                heldTable_->setCurrentCell(-1, -1);
            for (int row = heldTable_->rowCount() - 1; row >= 0; --row)
            {
                const auto id = heldTable_->item(row, 0)->data(Qt::UserRole).toString();
                if (feed.pending.contains(id))
                    continue;
                held_.remove(id);
                uncertainHeld_.remove(id);
                heldTable_->removeRow(row);
            }
            for (const auto &id : feed.order)
            {
                if (held_.contains(id))
                    continue;
                const auto &entry = feed.pending.constFind(id).value();
                const auto &message = entry.message;
                if (!message)
                    continue;
                held_.insert(id, message);
                heldTable_->insertRow(0);
                auto *when = new QTableWidgetItem();
                when->setData(Qt::UserRole, id);
                when->setData(Qt::UserRole + 1, entry.time);
                auto *name = new QTableWidgetItem(twitchNameForList(message->loginName, message->displayName));
                name->setData(Qt::UserRole, entry.userId);
                heldTable_->setItem(0, 0, when);
                heldTable_->setItem(0, 1, name);
                heldTable_->setItem(0, 2, new QTableWidgetItem(entry.text));
            }
        }
        if (!feed.connected())
            heldFeedStatus_->setText(uiText("AutoMod events disconnected. Check the queue in Twitch Mod View."));
        else if (feed.interrupted)
            heldFeedStatus_->setText(uiText("AutoMod is connected. Some older holds may be missing. Check Twitch Mod View."));
        else
            heldFeedStatus_->setText(uiText("AutoMod messages received by this client. Earlier held messages may be available only in Twitch Mod View."));
        updateAutoMod();
        this->refreshBadges();
    }

    void updateAutoMod()
    {
        if (!heldTable_ || !valid())
            return;
        if (heldTable_->isVisible())
        {
            const auto now = QDateTime::currentDateTimeUtc();
            for (int row = 0; row < heldTable_->rowCount(); ++row)
            {
                auto *cell = heldTable_->item(row, 0);
                const auto time = cell->data(Qt::UserRole + 1).toDateTime();
                const auto age = std::max<qint64>(0, time.secsTo(now));
                const auto label = QStringLiteral("%1:%2").arg(age / 60).arg(age % 60, 2, 10, QChar(u'0'));
                if (cell->text() != label)
                    cell->setText(label);
            }
        }
        updateHeldSelection();
    }

    bool canDecideHeld(const QString &id) const
    {
        const auto &feed = heldqueue::snapshot(room_, actor_);
        const auto message = held_.value(id);
        return !heldBusy_ && message && feed.connected() && feed.pending.contains(id) &&
               !uncertainHeld_.contains(id) && !message->flags.has(MessageFlag::Disabled);
    }

    void updateHeldSelection()
    {
        const auto id = selectedId(heldTable_);
        if (heldDetailId_ != id)
        {
            heldDetailId_ = id;
            const auto entry = heldqueue::snapshot(room_, actor_).pending.value(id);
            if (!entry.message)
                heldDetail_->clear();
            else
                heldDetail_->setPlainText(localTime(entry.time) + " · " + entry.reason
                                          + '\n' + entry.text);
        }
        const bool action = canDecideHeld(id);
        allow_->setEnabled(action);
        deny_->setEnabled(action);
        if (heldBusy_)
            heldStatus_->setText(uiText("Sending decision…"));
        else if (!heldNotice_.isEmpty())
            heldStatus_->setText(heldNotice_);
        else if (uncertainHeld_.contains(id))
            heldStatus_->setText(uiText("Twitch did not confirm this AutoMod decision. Check it in Twitch Mod View."));
        else
            heldStatus_->setText(uiText("Pending in this client: %1").arg(held_.size()));
    }

    void confirmDecision(const QString &title, const QString &question,
                         std::function<void()> decided)
    {
        auto *confirmation = new QMessageBox(QMessageBox::Question, title, question,
                                              QMessageBox::Yes | QMessageBox::No, this);
        confirmation->setTextFormat(Qt::PlainText);
        confirmation->setDefaultButton(QMessageBox::No);
        confirmation->setAttribute(Qt::WA_DeleteOnClose);
        connect(confirmation, &QMessageBox::finished, this,
                [this, decided = std::move(decided)](int result) {
                    if (result == QMessageBox::Yes && valid())
                        decided();
                });
        confirmation->open();
    }

    void decideHeld(bool allow)
    {
        const auto id = selectedId(heldTable_);
        if (!valid() || !canDecideHeld(id))
            return;
        const auto entry = heldqueue::snapshot(room_, actor_).pending.value(id);
        const auto question = uiText(allow ? "Allow the selected message?" : "Deny the selected message?");
        confirmDecision(uiText("AutoMod"), question + "\n\n" + entry.message->loginName + " · " + entry.text,
                        [this, id, allow] { sendHeldDecision(id, allow); });
    }

    void sendHeldDecision(const QString &id, bool allow)
    {
        if (!valid() || !canDecideHeld(id))
            return;
        heldBusy_ = true;
        heldNotice_.clear();
        updateHeldSelection();
        const QPointer<ModerationWorkspaceDialog> self(this);
        getHelix()->manageAutoModMessages(actor_, id.mid(8), allow ? "ALLOW" : "DENY",
            [self, id, room = room_, actor = actor_] {
                heldqueue::resolve(room, actor, id);
                if (!self || !self->valid())
                    return;
                self->heldBusy_ = false;
                self->channel_->disableMessage(id);
                getApp()->getTwitch()->getAutomodChannel()->disableMessage(id);
                self->heldNotice_ = uiText("Decision confirmed by Twitch");
                self->syncHeldRows();
            }, [self, id, room = room_, actor = actor_](HelixAutoModMessageError error) {
                const bool gone = error == HelixAutoModMessageError::MessageAlreadyProcessed ||
                                  error == HelixAutoModMessageError::MessageNotFound;
                if (gone)
                    heldqueue::resolve(room, actor, id);
                if (!self || !self->valid())
                    return;
                self->heldBusy_ = false;
                if (gone)
                {
                    self->channel_->disableMessage(id);
                    getApp()->getTwitch()->getAutomodChannel()->disableMessage(id);
                }
                switch (error)
                {
                    case HelixAutoModMessageError::MessageAlreadyProcessed:
                        self->heldNotice_ = uiText("This message has already been reviewed.");
                        break;
                    case HelixAutoModMessageError::MessageNotFound:
                        self->heldNotice_ = uiText("This hold has expired or is no longer available.");
                        break;
                    case HelixAutoModMessageError::UserNotAuthenticated:
                        self->heldNotice_ = uiText("Sign in to Twitch again to review AutoMod messages.");
                        break;
                    case HelixAutoModMessageError::UserNotAuthorized:
                        self->heldNotice_ = uiText("Twitch access to review AutoMod messages is missing.");
                        break;
                    default:
                        self->uncertainHeld_.insert(id);
                        self->heldNotice_ = uiText("Twitch did not confirm this AutoMod decision. Check it in Twitch Mod View.");
                        break;
                }
                self->syncHeldRows();
            });
    }

    using Appeal = moderationWorkspace::Appeal;
    struct AppealDecision {
        QString id, moderatorLogin, status;
        QDateTime time;
    };
    QHash<QString, AppealDecision> appealHistory_;
    QHash<QString, QString> appealDrafts_;
    QComboBox *appealFilter_{}, *appealTemplates_{};
    QLabel *appealContext_{}, *appealName_{}, *appealEmpty_{}, *appealSubmitted_{}, *replyLength_{};
    QWidget *appealReview_{};
    ChannelAvatarLabel *appealAvatar_{};
    AppealHistory *historyView_{};
    QLineEdit *appealSearch_{};
    bool firstReview_ = true;
    QSize normalMinimum_;
    QStringList appealReplies_;
    QString appealDraftKey_;
    int pendingCount_ = -1;
    qint64 nextAppealPoll_ = 0;
    int appealFailures_ = 0;
    bool appealStale_ = false, writingAppeal_ = false;
    bool canResolve_ = true;

    int pendingAppealsCount() const { return pendingCount_; }
    QList<AppealDecision> appealDecisions() const { return appealHistory_.values(); }

    void resizeEvent(QResizeEvent *event) override
    {
        QDialog::resizeEvent(event);
        adaptReview();
    }

    void adaptReview()
    {
        if (!appealReview_ || !approveAppeal_ || tabs_->currentIndex() != 2) return;
        const bool compact = width() < 710 || height() < 560;
        if (compact == compactReview_) return;
        compactReview_ = compact;
        auto body = font();
        // Keep the 11.5 pt minimum even on short displays at high scaling.
        if (compact) body.setPointSizeF(11.5);
        for (auto *w : tabs_->widget(2)->findChildren<QWidget *>())
            if (!w->isWindow() && w != appealName_) w->setFont(body);
        auto title = body;
        title.setPointSizeF(body.pointSizeF() + (compact ? 0.5 : 2));
        appealName_->setFont(title);
        const auto selected = appeals_.value(selectedId(appealsTable_));
        appealSubmitted_->setText(uiText(compact ? "Request" : "Unban request") + "    ·    " + localTime(selected.created));
        const int row = QFontMetrics(body).lineSpacing();
        appealReview_->layout()->setSpacing(compact ? 3 : 6);
        appealDetail_->setFixedHeight(row * 2 + (compact ? 18 : 24));
        historyView_->setCompact(compact, row);
        approveAppeal_->setText(uiText(compact ? "Unban" : "Approve unban"));
        denyAppeal_->setText(uiText(compact ? "Deny" : "Deny request"));
        appealTemplates_->setMinimumContentsLength(compact ? 8 : 14);
        appealTemplates_->setItemText(0, uiText(compact ? "Templates" : "Reply templates"));
        auto *split = appealSplit_;
        split->widget(0)->setMinimumWidth(compact ? 135 : 178);
        split->widget(1)->setMinimumWidth(compact ? 320 : 395);
        split->setSizes(compact ? QList<int>{150, 360} : QList<int>{258, 744});
    }

    bool compactReview_ = false;
    QSplitter *appealSplit_{};

    void makeAppeals()
    {
        auto *page = new QWidget(tabs_);
        auto *layout = new QVBoxLayout(page);
        auto *tools = new QHBoxLayout;
        appealFilter_ = new QComboBox(page);
        appealFilter_->setObjectName("UnbanRequestStatus");
        appealFilter_->setAccessibleName(uiText("Unban requests"));
        appealFilter_->addItem(uiText("Pending requests"), "pending");
        appealFilter_->addItem(uiText("Approved requests"), "approved");
        appealFilter_->addItem(uiText("Denied requests"), "denied");
        appealFilter_->addItem(uiText("Acknowledged requests"), "acknowledged");
        appealFilter_->addItem(uiText("Canceled requests"), "canceled");
        tools->addWidget(appealFilter_);
        appealsStatus_ = new QLabel(page);
        appealsStatus_->setWordWrap(true);
        appealsStatus_->setObjectName("SecondaryText");
        tools->addWidget(appealsStatus_, 1);
        appealsRefresh_ = new QPushButton(uiText("Refresh"), page);
        appealsMore_ = new QPushButton(uiText("Load more"), page);
        tools->addWidget(appealsRefresh_);
        tools->addWidget(appealsMore_);
        layout->addLayout(tools);
        auto *split = new QSplitter(Qt::Horizontal, page);
        appealSplit_ = split;
        split->setChildrenCollapsible(false);
        split->setHandleWidth(12);
        layout->addWidget(split, 1);
        auto *left = new QWidget;
        auto *queue = new QVBoxLayout(left);
        queue->setContentsMargins(0, 0, 0, 0);
        appealSearch_ = new QLineEdit(left);
        appealSearch_->setObjectName("AppealSearch");
        appealSearch_->setPlaceholderText(uiText("Search by username"));
        appealSearch_->setAccessibleName(uiText("Search by username"));
        appealSearch_->setClearButtonEnabled(true);
        queue->addWidget(appealSearch_);
        appealsTable_ = makeTable(left, {uiText("Requests")});
        appealsTable_->setObjectName("AppealQueue");
        appealsTable_->setAccessibleName(uiText("Unban requests"));
        appealsTable_->horizontalHeader()->hide();
        appealsTable_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        appealsTable_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        appealsTable_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        appealsTable_->setItemDelegate(new AppealQueueDelegate(appealsTable_));
        appealsTable_->verticalHeader()->setDefaultSectionSize(appealsTable_->fontMetrics().height() * 2 + 20);
        queue->addWidget(appealsTable_, 1);
        left->setMinimumWidth(178);
        split->addWidget(left);

        auto *right = new QWidget;
        auto *reviewScroll = new QScrollArea;
        reviewScroll->setFrameShape(QFrame::NoFrame);
        reviewScroll->setStyleSheet("QScrollArea { background:transparent; border:0; }");
        reviewScroll->setWidgetResizable(true);
        reviewScroll->setWidget(right);
        right->setAutoFillBackground(false);
        reviewScroll->setMinimumWidth(395);
        auto *stack = new QStackedLayout(right);
        appealEmpty_ = new QLabel(right);
        appealEmpty_->setObjectName("SecondaryText");
        appealEmpty_->setAlignment(Qt::AlignCenter);
        appealEmpty_->setWordWrap(true);
        stack->addWidget(appealEmpty_);
        appealReview_ = new QWidget(right);
        stack->addWidget(appealReview_);
        split->addWidget(reviewScroll);
        split->setStretchFactor(0, 0);
        split->setStretchFactor(1, 1);
        split->setSizes({258, 744});
        auto *review = new QVBoxLayout(appealReview_);
        review->setContentsMargins(0, 0, 0, 0);
        review->setSpacing(6);
        auto *user = new QHBoxLayout;
        appealName_ = new QLabel(appealReview_);
        appealName_->setTextFormat(Qt::PlainText);
        appealName_->setObjectName("AppealName");
        auto heading = font();
        heading.setWeight(QFont::DemiBold);
        heading.setPointSizeF(heading.pointSizeF() + 2);
        appealName_->setFont(heading);
        appealName_->setTextInteractionFlags(Qt::TextSelectableByMouse);
        appealName_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        appealAvatar_ = new ChannelAvatarLabel(appealName_, appealReview_);
        user->addWidget(appealAvatar_);
        user->addWidget(appealName_, 1);
        auto *totals = new QLabel(appealReview_);
        totals->setObjectName("AppealTotals");
        user->addWidget(totals);
        review->addLayout(user);
        appealContext_ = new QLabel(appealReview_);
        appealContext_->setWordWrap(true);
        appealContext_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        appealContext_->setTextFormat(Qt::PlainText);
        appealContext_->setObjectName("SecondaryText");
        appealContext_->setTextInteractionFlags(Qt::TextSelectableByMouse);
        review->addWidget(appealContext_);
        historyView_ = new AppealHistory(appealReview_, totals, room_, preview_,
            [this] { return valid(); }, [this] { return logCredentials(); });
        review->addWidget(historyView_, 1);
        appealSubmitted_ = new QLabel(appealReview_);
        appealSubmitted_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        appealSubmitted_->setTextFormat(Qt::PlainText);
        appealSubmitted_->setObjectName("AppealSubmitted");
        review->addWidget(appealSubmitted_);
        appealDetail_ = new QPlainTextEdit(appealReview_);
        appealDetail_->setAccessibleName(uiText("Unban request"));
        appealDetail_->setReadOnly(true);
        appealDetail_->setFixedHeight(fontMetrics().lineSpacing() * 2 + 24);
        review->addWidget(appealDetail_);
        auto *edit = new QHBoxLayout;
        resolution_ = new QLineEdit(appealReview_);
        resolution_->setObjectName("AppealResolution");
        resolution_->setPlaceholderText(uiText("Optional reply to the user"));
        resolution_->setMaxLength(500);
        edit->addWidget(resolution_, 1);
        appealTemplates_ = new QComboBox(appealReview_);
        appealTemplates_->setObjectName("AppealTemplates");
        appealTemplates_->setAccessibleName(uiText("Reply templates"));
        appealTemplates_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        appealTemplates_->setMinimumContentsLength(14);
        edit->addWidget(appealTemplates_);
        review->addLayout(edit);
        auto *buttons = new QHBoxLayout;
        replyLength_ = new QLabel("0 / 500", appealReview_);
        replyLength_->setObjectName("SecondaryText");
        buttons->addWidget(replyLength_);
        buttons->addStretch(1);
        approveAppeal_ = new QPushButton(uiText("Approve unban"), appealReview_);
        approveAppeal_->setObjectName("ApproveAppeal");
        denyAppeal_ = new QPushButton(uiText("Deny request"), appealReview_);
        denyAppeal_->setObjectName("RejectAppeal");
        buttons->addWidget(denyAppeal_);
        buttons->addWidget(approveAppeal_);
        review->addLayout(buttons);
        connect(appealSearch_, &QLineEdit::textChanged, this, [this] {
            filterQueue(selectedId(appealsTable_));
        });
        connect(tabs_, &QTabWidget::currentChanged, this, [this](int index) {
            if (index != 2) return;
            updateMinimumHeight();
            if (firstReview_)
            {
                firstReview_ = false;
                const auto area = screen()->availableGeometry();
                if (width() >= 900 && height() <= std::max(580, minimumHeight()) && !isMaximized())
                {
                    resize(width(), std::max(height(), std::min(756, area.height() - 24)));
                    if (frameGeometry().bottom() > area.bottom())
                        move(x(), std::max(area.top(), area.bottom() - height() + 1));
                }
            }
            adaptReview();
            updateAppealSelection();
            historyView_->activate();
        });

        tabs_->addTab(page, uiText("Unban requests"));
        connect(appealsRefresh_, &QPushButton::clicked, this, [this] {
            if (!valid() || appealsBusy_) return;
            banAge_.invalidate();
            historyView_->reload();
            refreshAppealContext();
            loadAppeals(true);
        });
        connect(appealsMore_, &QPushButton::clicked, this, [this] { loadAppeals(false); });
        connect(appealsTable_, &QTableWidget::currentCellChanged, this, [this] { updateAppealSelection(); });
        connect(approveAppeal_, &QPushButton::clicked, this, [this] { decideAppeal(true); });
        connect(denyAppeal_, &QPushButton::clicked, this, [this] { decideAppeal(false); });
        connect(appealFilter_, &QComboBox::currentIndexChanged, this, [this] {
            if (appealsBusy_ || !valid()) return;
            const QSignalBlocker block(appealsTable_);
            appealsTable_->setRowCount(0);
            appeals_.clear();
            appealCursor_.clear();
            appealCursors_.clear();
            appealPages_ = 1;
            appealsLoaded_ = false;
            updateAppealSelection();
            loadAppeals(true);
        });
        connect(resolution_, &QLineEdit::textChanged, this, [this](const QString &text) {
            replyLength_->setText(QString::number(text.size()) + " / 500");
            if (appealDraftKey_.isEmpty()) return;
            if (text.isEmpty()) appealDrafts_.remove(appealDraftKey_);
            else appealDrafts_.insert(appealDraftKey_, text);
        });
        if (!preview_)
        {
            QSettings storage(templatePath(), QSettings::IniFormat);
            appealReplies_ = storage.value(templateKey()).toStringList();
        }
        populateTemplates();
        connect(appealTemplates_, &QComboBox::activated, this, [this](int index) {
            if (!valid() || appealDraftKey_.isEmpty() || index < 1) return;
            const auto previous = appealReplies_;
            const auto text = resolution_->text().trimmed();
            if (index <= appealReplies_.size())
            {
                resolution_->setText(appealReplies_.at(index - 1));
                resolution_->setFocus();
            }
            else if (index == appealReplies_.size() + 1)
            {
                if (text.isEmpty()) appealsStatus_->setText(uiText("Enter a reply to save it as a template."));
                else if (!appealReplies_.contains(text)) appealReplies_.append(text);
            }
            else if (index == appealReplies_.size() + 2 && !appealReplies_.removeOne(text))
                appealsStatus_->setText(uiText("Select the saved reply first."));
            if (previous != appealReplies_)
            {
                QSettings storage(templatePath(), QSettings::IniFormat);
                storage.setValue(templateKey(), appealReplies_);
                storage.sync();
                if (storage.status() != QSettings::NoError)
                {
                    appealReplies_ = previous;
                    appealsStatus_->setText(uiText("Could not save templates."));
                }
                else appealsStatus_->setText(uiText("Templates updated for this channel."));
                populateTemplates();
            }
            appealTemplates_->setCurrentIndex(0);
        });
        updateAppealSelection();
    }

    QString templatePath() const
    {
        return QDir(getApp()->getPaths().settingsDirectory).filePath("moderation-replies.ini");
    }

    QString templateKey() const { return actor_ + u'/' + room_ + "/templates"; }

    void populateTemplates()
    {
        appealTemplates_->clear();
        appealTemplates_->addItem(uiText(compactReview_ ? "Templates" : "Reply templates"));
        for (const auto &text : appealReplies_)
            appealTemplates_->addItem(fontMetrics().elidedText(text, Qt::ElideRight, 360));
        appealTemplates_->addItem(uiText("Save current reply as template"));
        appealTemplates_->addItem(uiText("Remove current template"));
    }

    bool pendingView() const { return appealFilter_->currentData().toString() == "pending"; }

    void updateAppealButtons()
    {
        const auto id = selectedId(appealsTable_);
        const bool edit = !preview_ && pendingView() && canResolve_ && appeals_.contains(id) &&
                          !writingAppeal_ && !appealStale_;
        approveAppeal_->setEnabled(edit && !appealsBusy_);
        denyAppeal_->setEnabled(edit && !appealsBusy_);
        resolution_->setEnabled(edit);
        appealTemplates_->setEnabled(edit);
        appealsRefresh_->setEnabled(!appealsBusy_);
        appealsMore_->setEnabled(!appealsBusy_ && !appealStale_ && !appealCursor_.isEmpty());
        appealFilter_->setEnabled(!appealsBusy_);
        appealsTable_->setEnabled(!writingAppeal_);
        appealSearch_->setEnabled(!writingAppeal_);
        appealsMore_->setMinimumWidth(appealsMore_->minimumSizeHint().width());
        appealsMore_->setVisible(!appealCursor_.isEmpty());
    }

    void appendAppeal(const Appeal &appeal)
    {
        appendRow(appealsTable_, {twitchNameForList(appeal.login, appeal.name)}, appeal.id);
        auto *item = appealsTable_->item(appealsTable_->rowCount() - 1, 0);
        const auto created = appeal.created.toLocalTime();
        const auto date = created.toString(created.date() == QDate::currentDate() ? "HH:mm" : "dd.MM.yy");
        item->setData(Qt::UserRole + 1, date);
        item->setData(Qt::UserRole + 2, appeal.text.left(160).simplified());
        item->setData(Qt::AccessibleTextRole, item->text() + "  " + localTime(appeal.created));
    }

    void filterQueue(const QString &preferred)
    {
        const QSignalBlocker block(appealsTable_);
        const auto query = appealSearch_->text().trimmed();
        int match = -1;
        for (int i = 0; i < appealsTable_->rowCount(); ++i)
        {
            const auto *cell = appealsTable_->item(i, 0);
            const auto id = cell->data(Qt::UserRole).toString();
            const auto a = appeals_.value(id);
            const bool show = a.login.contains(query, Qt::CaseInsensitive) ||
                              a.name.contains(query, Qt::CaseInsensitive);
            appealsTable_->setRowHidden(i, !show);
            if (show && (match < 0 || preferred == id)) match = i;
        }
        appealsTable_->setCurrentCell(match, match < 0 ? -1 : 0);
        updateAppealSelection();
    }

    void updateAppealSelection()
    {
        const auto appeal = appeals_.value(selectedId(appealsTable_));
        const auto key = appeal.id.isEmpty() ? QString{} : moderationWorkspace::appealDraftKey(appeal);
        const auto draft = pendingView() ? key : QString{};
        if (draft != appealDraftKey_)
        {
            appealDraftKey_ = draft;
            const QSignalBlocker block(resolution_);
            resolution_->setText(appealDrafts_.value(draft));
        }
        replyLength_->setText(QString::number(resolution_->text().size()) + " / 500");
        const bool selected = !key.isEmpty();
        auto *stack = static_cast<QStackedLayout *>(appealReview_->parentWidget()->layout());
        stack->setCurrentIndex(selected ? 1 : 0);
        appealEmpty_->setText(appeals_.isEmpty() ? uiText("No request selected") :
                                                    uiText("No matching users"));
        for (QWidget *widget : std::initializer_list<QWidget *>{resolution_, appealTemplates_,
                               replyLength_, approveAppeal_, denyAppeal_})
            widget->setVisible(selected && pendingView());

        appealName_->setText(twitchNameForList(appeal.login, appeal.name));
        appealAvatar_->setChannel(appeal.login, !preview_ && tabs_->currentIndex() == 2);
        historyView_->selectRequest(key, appeal.userId, appeal.login);
        appealSubmitted_->setText(uiText(compactReview_ ? "Request" : "Unban request") + "    ·    " + localTime(appeal.created));
        if (requestedBan_ != appeal.id || !pendingView())
        {
            ++banQuerySerial_;
            requestedBan_.clear();
            checkingBan_ = false;
            activeBanTime_ = {};
            banModerator_.clear();
            banReason_.clear();
            banNotActive_ = false;
            appealContext_->clear();
        }
        const bool show = selected && pendingView();
        appealContext_->setVisible(show);
        if (!show) historyView_->setBanTime({});
        if (preview_ && show)
        {
            historyView_->setBanTime(PREVIEW_ACTION_TIME);
            appealContext_->setText(uiText("Ban") + "  ·  " + localTime(PREVIEW_ACTION_TIME) + "  ·  ModExample");
        }
        updateRequestText(appeal);
        refreshAppealContext();
        updateAppealButtons();
    }

    void pollAppeals()
    {
        if (preview_ || !target_.isEmpty() || !appealFilter_ || !valid() ||
            appealsBusy_ || QDateTime::currentMSecsSinceEpoch() < nextAppealPoll_) return;
        if (!pendingView())
        {
            // Keep the pending count current without changing the viewed history.
            fetchAppealCount();
            return;
        }
        loadAppeals(true);
    }

    void scheduleAppeals()
    {
        nextAppealPoll_ = QDateTime::currentMSecsSinceEpoch() +
                    (appealsTable_->isVisible() && pendingView()
                        ? std::max(20000, 4000 * appealPages_) : 60000);
    }

    void failAppealRead(const QString &error, int code, int retry = 0)
    {
        appealsBusy_ = false;
        writingAppeal_ = false;
        appealStale_ = true;
        if (pendingView() || code == 401 || code == 403)
            pendingCount_ = -1;
        const bool auth = code == 401 || code == 403;
        const int seconds = auth ? 300 : std::max(retry, std::min(300, 10 << std::min(++appealFailures_, 5)));
        nextAppealPoll_ = QDateTime::currentMSecsSinceEpoch() + qint64(seconds) * 1000;
        appealsStatus_->setText(auth ? uiText("Check Twitch sign-in and unban permissions.") :
                                code == 429 ? uiText("Twitch rate limit. Retry in %1 s.").arg(seconds) : error);
        updateAppealButtons();
        if (pendingCount_ < 0) panelindicators::remember(room_, actor_, -1);
        refreshBadges();
    }

    void fetchAppealCount()
    {
        scheduleAppeals();
        const QPointer<ModerationWorkspaceDialog> self(this);
        request(appealQuery("pending"), NetworkRequestType::Get).onSuccess([self](const NetworkResult &res) {
            if (!self || !self->valid() || self->pendingView() || self->appealsBusy_) return;
            const auto page = moderationWorkspace::parseAppeals(res.parseJson(), self->room_, "pending");
            self->pendingCount_ = page ? int(page->items.size()) : -1;
            self->hasMoreRequests_ = page && !page->cursor.isEmpty();
            panelindicators::remember(self->room_, self->actor_, self->pendingCount_, self->hasMoreRequests_);
            self->refreshBadges();
        }).onError([self](const NetworkResult &res) {
            if (!self || !self->valid() || self->pendingView() || self->appealsBusy_) return;
            self->pendingCount_ = -1;
            panelindicators::remember(self->room_, self->actor_, -1);
            self->nextAppealPoll_ = QDateTime::currentMSecsSinceEpoch() +
                              qint64(std::max(120, res.retryAfter().toInt())) * 1000;
            self->refreshBadges();
        }).execute();
    }

    QUrlQuery appealQuery(const QString &status) const
    {
        return {{"broadcaster_id", room_}, {"moderator_id", actor_},
                {"status", status}, {"first", "100"}};
    }

    struct AppealScan {
        QHash<QString, Appeal> rows;
        QStringList ids;
        QSet<QString> cursors;
        QString status;
        int pages = 1;
    };

    void loadAppeals(bool reset)
    {
        if (preview_ || !target_.isEmpty() || !valid() || appealsBusy_) return;
        if (!reset && appealCursor_.isEmpty()) return;
        auto scan = std::make_shared<AppealScan>();
        scan->status = appealFilter_->currentData().toString();
        scan->pages = std::max(1, appealPages_) + (reset ? 0 : 1);
        appealsBusy_ = true;
        updateAppealButtons();
        if (appeals_.isEmpty() || !reset)
            appealsStatus_->setText(uiText("Loading unban requests…"));
        readAppeals(scan, {});
    }

    int appealPages_ = 1;

    void readAppeals(const std::shared_ptr<AppealScan> &scan, const QString &cursor)
    {
        if (!valid()) return;
        auto query = appealQuery(scan->status);
        if (!cursor.isEmpty()) query.addQueryItem("after", cursor);
        const QPointer<ModerationWorkspaceDialog> self(this);
        request(query, NetworkRequestType::Get).onSuccess([self, scan, cursor](const NetworkResult &result) {
            if (!self || !self->valid()) return;
            const auto page = moderationWorkspace::parseAppeals(result.parseJson(), self->room_, scan->status, cursor);
            if (!page || (!page->cursor.isEmpty() && scan->cursors.contains(page->cursor)))
            {
                self->failAppealRead(uiText("Twitch returned an invalid request list. Refresh to retry."), 0);
                return;
            }
            if (!cursor.isEmpty()) scan->cursors.insert(cursor);
            for (const auto &item : page->items)
            {
                if (scan->rows.contains(item.id)) continue;
                scan->ids.append(item.id);
                scan->rows.insert(item.id, item);
            }
            const auto pages = int(scan->cursors.size()) + 1;
            if (!page->cursor.isEmpty() && pages < scan->pages && pages < 15)
            {
                self->readAppeals(scan, page->cursor);
                return;
            }
            self->finishAppeals(*scan, page->cursor, pages);
        }).onError([self](const NetworkResult &result) {
            if (self && self->valid())
                self->failAppealRead(uiText("Cannot refresh requests. Decisions paused."),
                                     result.status().value_or(0), result.retryAfter().toInt());
        }).execute();
    }

    void finishAppeals(const AppealScan &scan, const QString &cursor, int pages)
    {
        appealPages_ = pages;
        appealCursor_ = pages < 15 ? cursor : QString{};
        appealFailures_ = 0;
        appealsBusy_ = false;
        appealStale_ = false;
        appealsLoaded_ = true;
        if (pendingView())
        {
            pendingCount_ = int(scan.rows.size());
            hasMoreRequests_ = !cursor.isEmpty();
            panelindicators::remember(room_, actor_, pendingCount_, hasMoreRequests_);
        }
        for (const auto &item : scan.rows)
            if (item.resolved.isValid() && !item.moderator.isEmpty() &&
                (item.status == "approved" || item.status == "denied"))
                appealHistory_.insert(item.id, {item.id, item.moderator, item.status, item.resolved});
        if (appeals_ != scan.rows)
        {
            const auto selected = selectedId(appealsTable_);
            auto *scroll = appealsTable_->verticalScrollBar();
            const auto position = scroll->value();
            const QSignalBlocker guard(appealsTable_);
            appealsTable_->setRowCount(0);
            appeals_ = scan.rows;
            for (const auto &id : scan.ids)
            {
                const auto &item = scan.rows.constFind(id).value();
                appendAppeal(item);
            }
            filterQueue(selected);
            if (selected == selectedId(appealsTable_)) scroll->setValue(position);
        }
        updateAppealButtons();
        if (!canResolve_ && pendingView())
            appealsStatus_->setText(uiText("Read only. Twitch did not grant permission to resolve requests."));
        else if (scan.rows.isEmpty())
            appealsStatus_->setText(uiText("No requests visible with your permissions."));
        else if (!cursor.isEmpty() && pages >= 15)
            appealsStatus_->setText(uiText("Request limit reached"));
        else
            appealsStatus_->setText(uiText("Requests shown: %1").arg(scan.rows.size()));
        if (pendingView()) scheduleAppeals();
        refreshBadges();
    }

    void decideAppeal(bool approve)
    {
        if (!valid() || appealsBusy_ || appealStale_ || !pendingView() || !canResolve_) return;
        const auto appeal = appeals_.value(selectedId(appealsTable_));
        if (appeal.id.isEmpty() || appeal.status != "pending" ||
            appealDraftKey_ != moderationWorkspace::appealDraftKey(appeal)) return;
        const auto status = approve ? QStringLiteral("approved") : QStringLiteral("denied");
        const auto comment = resolution_->text();
        auto question = uiText(approve ? "Approve the unban request from %1?" :
                                       "Deny the unban request from %1?").arg(appeal.login);
        if (!comment.isEmpty()) question += "\n\n" + comment;
        confirmDecision(uiText("Unban requests"), question, [this, appeal, status, comment] {
            if (appealsBusy_ || appealStale_ || !pendingView() || !canResolve_ ||
                selectedId(appealsTable_) != appeal.id || appeals_.value(appeal.id) != appeal ||
                resolution_->text() != comment) return;
            if (!valid()) return;
            auto query = appealQuery("pending");
            query.addQueryItem("user_id", appeal.userId);
            writingAppeal_ = appealsBusy_ = true;
            updateAppealButtons();
            appealsStatus_->setText(uiText("Checking request with Twitch…"));
            const QPointer<ModerationWorkspaceDialog> self(this);
            request(query, NetworkRequestType::Get).onSuccess([self, appeal, status, comment](const NetworkResult &result) {
                if (!self || !self->valid()) return;
                if (!moderationWorkspace::matchesPendingRequest(result.parseJson(), self->room_, appeal))
                {
                    self->failAppealRead(uiText("Request changed. No decision sent. Refresh the list."), 0);
                    return;
                }
                self->sendAppealDecision(appeal, status, comment);
            }).onError([self](const NetworkResult &res) {
                if (self && self->valid())
                    self->failAppealRead(uiText("Could not check the request. No decision sent."),
                                         res.status().value_or(0), res.retryAfter().toInt());
            }).execute();
        });
    }

    void sendAppealDecision(const Appeal &appeal, const QString &status, const QString &comment)
    {
        QUrlQuery query{{"broadcaster_id", room_}, {"moderator_id", actor_},
                        {"unban_request_id", appeal.id}, {"status", status}};
        if (!comment.isEmpty()) query.addQueryItem("resolution_text", comment);
        appealsStatus_->setText(uiText("Sending decision…"));
        const QPointer<ModerationWorkspaceDialog> self(this);
        request(query, NetworkRequestType::Patch).onSuccess([self, appeal, status](const NetworkResult &result) {
            if (!self || !self->valid()) return;
            const auto root = result.parseJson();
            if (!moderationWorkspace::confirmedAppealResolution(root, self->room_, appeal.id,
                                                             self->actor_, status, appeal.userId))
            {
                self->failAppealRead(uiText("Twitch did not confirm the decision. Refresh before retrying."), 0);
                return;
            }
            const auto row = root.value("data").toArray().at(0).toObject();
            self->appealHistory_.insert(appeal.id, {appeal.id, row.value("moderator_login").toString(),
                status, QDateTime::fromString(row.value("resolved_at").toString(), Qt::ISODateWithMs)});
            self->appealDrafts_.remove(moderationWorkspace::appealDraftKey(appeal));
            self->appeals_.remove(appeal.id);
            {
                const QSignalBlocker guard(self->appealsTable_);
                self->appealsTable_->removeRow(self->appealsTable_->currentRow());
                self->filterQueue(selectedId(self->appealsTable_));
            }
            self->pendingCount_ = int(self->appeals_.size());
            panelindicators::remember(self->room_, self->actor_, self->pendingCount_, self->hasMoreRequests_);
            self->refreshBadges();
            self->appealsBusy_ = self->writingAppeal_ = false;
            self->loadAppeals(true);
        }).onError([self](const NetworkResult &res) {
            if (!self || !self->valid()) return;
            const int code = res.status().value_or(0);
            if (code == 403) self->canResolve_ = false;
            self->failAppealRead(uiText("Twitch did not confirm the decision. Refresh before retrying."),
                                 code, res.retryAfter().toInt());
        }).execute();
    }

    pajlada::Signals::SignalHolder connections_;
    std::shared_ptr<TwitchChannel> channel_;
    const QString room_, actor_, target_, targetLogin_;
    const bool preview_;
    QTabWidget *tabs_{};
    QStackedLayout *journalDetails_{};
    QTableWidget *journal_{}, *heldTable_{}, *appealsTable_{};
    QPlainTextEdit *journalDetail_{}, *heldDetail_{}, *appealDetail_{};
    QLineEdit *journalFilter_{}, *resolution_{};
    QTimer *contextTimer_{};
    QLabel *journalStatus_{}, *journalPrompt_{}, *heldStatus_{}, *appealsStatus_{};
    QPushButton *journalRefresh_{}, *journalMore_{}, *allow_{}, *deny_{}, *appealsRefresh_{}, *appealsMore_{}, *approveAppeal_{}, *denyAppeal_{};
    bool journalBusy_ = false, journalDone_ = false, heldBusy_ = false, appealsBusy_ = false, appealsLoaded_ = false;
    quint64 journalGeneration_ = 0;
    QString journalCursor_, appealCursor_;
    QSet<QString> journalSeen_, journalCursors_, uncertainHeld_, appealCursors_;
    QHash<QString, JournalContext> journalContexts_;
    QSet<QString> contextInFlight_;
    QElapsedTimer contextSpacing_;
    int contextRequestsInFlight_ = 0;
    JournalReadBudget contextBudget_;
    bool contextBatchingSupported_ = true;
    QHash<QString, MessagePtr> held_;
    QHash<QString, moderationWorkspace::Appeal> appeals_;
};
} // namespace

QDialog *makeModerationWorkspacePreview(QWidget *parent)
{
    return new ModerationWorkspaceDialog(parent, {}, {}, {}, true);
}

bool canOpenModerationWorkspace(TwitchChannel &channel)
{
    return !channel.isEmpty() && !channel.roomId().isEmpty() &&
           permittedAutoModeration(channel);
}

void panelindicators::watchMenu(QMenu *menu, QAction *action,
                                std::shared_ptr<TwitchChannel> channel)
{
    // One scoped Helix read on opening a menu with a stale count. Merely
    // building a menu, or disabling its counter, never makes a request.
    QObject::connect(menu, &QMenu::aboutToShow, action, [action, channel] {
        const auto account = getApp()->getAccounts()->twitch.getCurrent();
        if (!channel || !account || account->isAnon() || !canOpenModerationWorkspace(*channel)) return;
        const auto actor = account->getUserId(), room = channel->roomId();
        if (actor.isEmpty() || room.isEmpty()) return;
        action->setText(title(room, actor));
        const auto prior = snapshots().value({room, actor});
        if (!enabled("requests") || account->getOAuthToken().isEmpty() ||
            (prior.age.isValid() && !prior.age.hasExpired(prior.count < 0 ? 120000 : 60000))) return;
        remember(room, actor, -1);
        QUrl url("https://api.twitch.tv/helix/moderation/unban_requests");
        url.setQuery(QUrlQuery{{"broadcaster_id", room}, {"moderator_id", actor},
                               {"status", "pending"}, {"first", "100"}});
        NetworkRequest(url).caller(action).timeout(5000).followRedirects(false)
            .header("Client-ID", account->getOAuthClient())
            .header("Authorization", "Bearer " + account->getOAuthToken())
            .onSuccess([weak = QPointer<QAction>(action), channel, room, actor](const NetworkResult &result) {
                if (!weak || room != channel->roomId() || !canOpenModerationWorkspace(*channel) ||
                    getApp()->getAccounts()->twitch.getCurrent()->getUserId() != actor) return;
                const auto page = moderationWorkspace::parseAppeals(result.parseJson(), room, "pending");
                const auto current = snapshots().value({room, actor});
                if (!page || current.count >= 0) return; // the panel may have refreshed in the meantime
                remember(room, actor, int(page->items.size()), !page->cursor.isEmpty());
                weak->setText(title(room, actor));
            }).execute();
    });
}

void showModerationWorkspaceDialog(QWidget *parent, std::shared_ptr<TwitchChannel> channel,
                                  const QString &targetId, const QString &targetLogin)
{
    if (!parent || !channel || !canOpenModerationWorkspace(*channel))
        return;
    const auto actor = getApp()->getAccounts()->twitch.getCurrent()->getUserId();
    for (auto *existing : parent->findChildren<QDialog *>("NoctisModerationWorkspaceDialog", Qt::FindDirectChildrenOnly))
    {
        if (existing->property("moderationWorkspaceRoom").toString() == channel->roomId() &&
            existing->property("moderationWorkspaceTarget").toString() == targetId &&
            existing->property("moderationWorkspaceActor").toString() == actor &&
            existing->isVisible())
        { existing->show(); existing->raise(); existing->activateWindow(); return; }
    }
    auto *dialog = new ModerationWorkspaceDialog(parent, std::move(channel), targetId, targetLogin);
    dialog->show(); dialog->raise(); dialog->activateWindow();
}
} // namespace chatterino
