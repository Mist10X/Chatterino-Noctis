#include "widgets/dialogs/ModerationWorkspaceDialog.hpp"

#include "Application.hpp"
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
constexpr int MAX_CONTEXT_REQUESTS = 3;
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

void tintAction(QTableWidget *table, GqlModerationActionKind kind)
{
    auto *item = table->item(table->rowCount() - 1, 1);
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

void appendRow(QTableWidget *table, const QStringList &columns, const QString &id = {})
{
    const int row = table->rowCount();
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

class ModerationWorkspaceDialog final : public QDialog
{
public:
    ModerationWorkspaceDialog(QWidget *parent, std::shared_ptr<TwitchChannel> channel,
                          QString target, QString targetLogin, bool preview = false)
        : QDialog(parent, Qt::Window)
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
        setWindowTitle(uiText("Moderation workspace (test)"));
        setFont(getApp()->getFonts()->getFont(FontStyle::UiTabs,
            std::max(1.F, getSettings()->getClampedUiScale())));
        const auto bounds = parent && parent->screen() ? parent->screen()->availableGeometry().size() : QSize(900, 650);
        resize(std::min(970, bounds.width()), std::min(500, bounds.height()));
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
        }
        auto *bottom = new QHBoxLayout;
        auto *hint = new QLabel(uiText(target_.isEmpty() ? "Data stays in this window. Actions are sent only after confirmation." :
            "User history is filtered from the available channel log by Twitch ID."), this);
        hint->setObjectName("SecondaryText");
        hint->setWordWrap(true);
        bottom->addWidget(hint, 1);
        auto *closeButton = new QPushButton(uiText("Close"), this);
        connect(closeButton, &QPushButton::clicked, this, &QDialog::close);
        bottom->addWidget(closeButton);
        layout->addLayout(bottom);
        installMoltorinoDialogTheme(this, [this] {
            const auto *t = getTheme();
            setStyleSheet(QStringLiteral(R"(
                QDialog, QTabWidget::pane { background:%1; color:%2; border:0; }
                QLabel { background:transparent; color:%2; }
                QLabel#SecondaryText { color:%5; }
                QTabBar::tab { background:transparent; color:%5; padding:7px 14px; border-bottom:2px solid transparent; }
                QTabBar::tab:selected { color:%2; border-bottom-color:%6; }
                QTabBar::tab:hover { color:%2; background:%3; border-top-left-radius:5px; border-top-right-radius:5px; }
                QTableWidget { background:%1; color:%2; border:1px solid %4; border-radius:6px; alternate-background-color:%3; }
                QHeaderView::section { background:%3; color:%2; padding:6px; border:0; border-bottom:1px solid %4; }
                QTableWidget::item { padding:4px; }
                QTableWidget::item:selected { background:%7; color:%2; }
                QPushButton, QLineEdit, QPlainTextEdit { background:%3; color:%2; border:1px solid %4; border-radius:6px; padding:5px 8px; }
                QPushButton:hover, QLineEdit:focus, QPlainTextEdit:focus { border-color:%6; }
                QPushButton:disabled { color:%5; background:%1; }
                QScrollBar:vertical { background:transparent; width:8px; margin:0; }
                QScrollBar::handle:vertical { background:%4; border-radius:4px; min-height:24px; }
                QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height:0; }
                QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background:transparent; }
            )").arg(t->messages.backgrounds.regular.name(), t->messages.textColors.regular.name(),
                t->messages.backgrounds.alternate.name(), t->tabs.dividerLine.name(),
                t->messages.textColors.system.name(), t->tabs.selected.line.regular.name(),
                t->tabs.selected.backgrounds.regular.name()));
        });

        ensurePolished();
        const auto margins = layout->contentsMargins();
        setMinimumWidth(std::max(550, identity->minimumSize().width() +
                                      margins.left() + margins.right()));
        const int contentWidth = minimumWidth() - margins.left() - margins.right();
        const int frameWidth = 2 * tabs_->style()->pixelMetric(QStyle::PM_DefaultFrameWidth, nullptr, tabs_);
        const auto pageMargins = journal_->parentWidget()->layout()->contentsMargins();
        journalPrompt_->setMinimumHeight(journalPrompt_->heightForWidth(
            contentWidth - frameWidth - pageMargins.left() - pageMargins.right()));
        hint->setMinimumHeight(hint->heightForWidth(contentWidth - closeButton->sizeHint().width() - bottom->spacing()));
        tabs_->setMinimumHeight(tabs_->tabBar()->sizeHint().height() + frameWidth +
                               journal_->parentWidget()->minimumSizeHint().height());
        updateJournalStatus({});

        if (preview)
        {
            appendRow(heldTable_, {"02.12.26 01:05:48", "ExampleUser", "Synthetic held chat message"}, "fixture-held");
            heldDetail_->setPlainText("Synthetic held chat message");
            heldStatus_->setText(uiText("Pending in this client: %1").arg(1));
            appendRow(appealsTable_, {"02.12.26 01:05:48", "ExampleUser", "Synthetic unban request; no actual account or user data"}, "fixture-appeal");
            appealDetail_->setPlainText("Synthetic unban request; no actual account or user data");
            appealsStatus_->setText(uiText("Twitch returned %1 pending requests (within your permissions)").arg(1));
            QTimer::singleShot(0, this, [this] { loadJournal(true); });
            return;
        }

        connect(tabs_, &QTabWidget::currentChanged, this, [this](int index) {
            if (!valid()) { close(); return; }
            if (index == 1) updateAutoMod();
            if (index == 2 && !appealsLoaded_) loadAppeals(true);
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
        });
        timer->start();
        QTimer::singleShot(0, this, [this] { loadJournal(true); });
    }

private:
    struct JournalContext {
        std::map<qint64, QString> messages;
        std::vector<std::pair<int, qint64>> rows;
        QSet<QString> cursors;
        QString cursor;
        qint64 oldestAction = std::numeric_limits<qint64>::max();
        qint64 oldestRemote = std::numeric_limits<qint64>::max();
        bool done = false;
        bool failed = false;

        bool needsContext() const
        {
            return !rows.empty() && needsContextAt(oldestAction);
        }

        bool needsContextAt(qint64 actionTime) const
        {
            return !done && !failed && oldestRemote >= actionTime;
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
        setMinimumHeight(std::max(385, layout()->minimumSize().height()));
    }

    void updateJournalStatus(QString status)
    {
        journalStatus_->setText(std::move(status));
        const auto margins = layout()->contentsMargins();
        journalStatus_->setMinimumHeight(journalStatus_->heightForWidth(
            minimumWidth() - margins.left() - margins.right()));
        updateMinimumHeight();
    }

    QString logToken() const
    {
        const auto account = getApp()->getAccounts()->twitch.getCurrent();
        const auto saved = MoltorinoAuth::resolveSelectedUserToken();
        return saved.userId == actor_ && saved.hasToken() ? saved.token : account->getOAuthToken();
    }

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
        journal_ = makeTable(page, {uiText("Time"), uiText("Action"), uiText("Moderator"), uiText("User"),
                                    uiText("Previous message")});
        journal_->setColumnWidth(0, 142);
        journal_->setColumnWidth(1, 158);
        journal_->setColumnWidth(2, 128);
        journal_->setColumnWidth(3, 128);
        journal_->setColumnWidth(4, journal_->horizontalHeader()->sectionSizeHint(4));
        layout->addWidget(journal_, 1);
        journalDetails_ = new QStackedLayout;
        layout->addLayout(journalDetails_);
        journalDetail_ = new QPlainTextEdit(page);
        journalDetail_->setObjectName("ModerationWorkspaceJournalDetail");
        journalDetail_->setReadOnly(true);
        journalDetail_->setSizePolicy(journalDetail_->sizePolicy().horizontalPolicy(),
                                      QSizePolicy::Ignored);
        journalDetail_->setMinimumHeight(journalDetail_->fontMetrics().lineSpacing() * 2 + 16);
        journalDetail_->setMaximumHeight(100);
        journalDetails_->addWidget(journalDetail_);
        journalPrompt_ = new QLabel(uiText("Select an action to read the full chat message."), page);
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
        connect(journalFilter_, &QLineEdit::textChanged, this, [this](const QString &query) {
            for (int i = 0; i < journal_->rowCount(); ++i)
                filterJournalRow(i, query.trimmed());
        });
        connect(journal_, &QTableWidget::itemSelectionChanged, this, [this] {
            updateJournalDetail();
        });
        contextTimer_ = new QTimer(this);
        contextTimer_->setSingleShot(true);
        connect(contextTimer_, &QTimer::timeout, this, [this] {
            requestJournalContext(journalGeneration_);
        });
    }

    void filterJournalRow(int row, const QString &query)
    {
        bool matches = query.isEmpty();
        for (int column = 0; !matches && column < journal_->columnCount(); ++column)
        {
            matches = journal_->item(row, column)->text().contains(query, Qt::CaseInsensitive);
        }
        journal_->setRowHidden(row, !matches);
    }

    void updateJournalDetail()
    {
        const auto selection = journal_->selectionModel()->selectedRows(4);
        const auto *selected = selection.isEmpty() ? nullptr : journal_->itemFromIndex(selection.front());
        journalDetails_->setCurrentWidget(selected ? static_cast<QWidget *>(journalDetail_) : journalPrompt_);
        const auto text = selected ? selected->text() : QString{};
        if (journalDetail_->toPlainText() != text)
            journalDetail_->setPlainText(text);
    }

    void indexLocalJournalMessages()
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
            journalContexts_[message.userID].messages.try_emplace(
                message.serverReceivedTime.toMSecsSinceEpoch(), message.messageText);
        };
        if (preview_)
        {
            Message message;
            message.id = QStringLiteral("fixture-message");
            message.userID = QStringLiteral("10001");
            message.channelName = name;
            message.serverReceivedTime = PREVIEW_ACTION_TIME.addSecs(-15);
            message.messageText = QStringLiteral("Earlier chat message from ExampleUser");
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
        for (const auto &message : channel_->getMessageSnapshot())
        {
            if (message)
                index(*message);
        }
    }

    QString messageBefore(const JournalContext &context, qint64 actionTime) const
    {
        const auto next = context.messages.lower_bound(actionTime);
        if (next != context.messages.begin())
            return std::prev(next)->second;
        if (context.failed)
            return uiText("Previous message lookup failed.");
        if (!context.done && context.oldestRemote >= actionTime)
            return uiText("Looking for the previous message…");
        return uiText("No earlier chat message found.");
    }

    void appendJournalAction(const GqlModerationActionLogEntry &action)
    {
        const auto id = action.id.isEmpty() ? action.cursor : action.id;
        if (id.isEmpty() || !action.createdAt.isValid() || journalSeen_.contains(id) ||
            (!target_.isEmpty() && action.targetId != target_))
        {
            return;
        }
        journalSeen_.insert(id);
        const int row = journal_->rowCount();
        const auto time = action.createdAt.toMSecsSinceEpoch();
        const auto verifiedMessage = journalVerifiedMessages_.constFind(id);
        const bool cached = verifiedMessage != journalVerifiedMessages_.cend();
        QString message = cached ? *verifiedMessage : QStringLiteral("—");
        auto *context = action.targetId.isEmpty() || cached ? nullptr : &journalContexts_[action.targetId];
        if (context)
        {
            context->oldestAction = std::min(context->oldestAction, time);
            context->rows.emplace_back(row, time);
            message = messageBefore(*context, time);
        }
        appendRow(journal_, {localTime(action.createdAt), actionName(action),
                             twitchNameForList(action.moderatorLogin, action.moderatorDisplayName),
                             twitchNameForList(action.targetLogin, action.targetDisplayName),
                             message}, id);
        journal_->item(row, 0)->setData(CONTEXT_SENDER_ROLE, action.targetId);
        journal_->item(row, 0)->setData(CONTEXT_TIME_ROLE, time);
        tintAction(journal_, action.kind);
        filterJournalRow(row, journalFilter_->text().trimmed());
        if (context)
            queueJournalContext(action.targetId, *context);
    }

    bool canReadJournal(quint64 generation) const
    {
        return generation == journalGeneration_ && isVisible() && (preview_ || valid());
    }

    void loadJournal(bool reset)
    {
        if (!canReadJournal(journalGeneration_) || journalBusy_ || (!reset && journalDone_))
            return;
        ++journalGeneration_;
        contextTimer_->stop();
        contextInFlight_.clear();
        contextQueue_.clear();
        contextQueued_.clear();
        if (reset)
        {
            journal_->setRowCount(0);
            journalDetail_->clear();
            journalCursor_.clear();
            journalSeen_.clear();
            journalCursors_.clear();
            journalContexts_.clear();
            journalDone_ = false;
            indexLocalJournalMessages();
        }
        else
        {
            for (auto it = journalContexts_.cbegin(); it != journalContexts_.cend(); ++it)
                queueJournalContext(it.key(), it.value());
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
        journalMore_->setVisible(canRetry);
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

    void scheduleJournalContext()
    {
        if (contextRequestsInFlight_ >= MAX_CONTEXT_REQUESTS || contextQueue_.empty() ||
            contextTimer_->isActive())
            return;

        const auto delay = contextSpacing_.isValid()
            ? std::max<qint64>(0, contextSpacingMs_ - contextSpacing_.elapsed())
            : 0;
        contextTimer_->start(static_cast<int>(delay));
    }

    void queueJournalContext(const QString &uid, const JournalContext &context)
    {
        if (context.needsContext() && !contextQueued_.contains(uid) &&
            !contextInFlight_.contains(uid))
        {
            contextQueued_.insert(uid);
            contextQueue_.push_back(uid);
        }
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
        for (const auto &[row, time] : context.rows)
        {
            auto *cell = journal_->item(row, 4);
            const auto text = messageBefore(context, time);
            if (!context.failed && !context.needsContextAt(time) &&
                journalVerifiedMessages_.size() < MAX_CACHED_CONTEXTS)
            {
                if (const auto next = context.messages.lower_bound(time); next != context.messages.begin())
                    journalVerifiedMessages_.insert(journal_->item(row, 0)->data(Qt::UserRole).toString(),
                                                    std::prev(next)->second);
            }
            if (cell->text() != text)
            {
                cell->setText(text);
                filterJournalRow(row, query);
            }
        }
        updateJournalDetail();
    }

    void acceptJournalContext(const GqlUsercardMessagePageRequest &request,
                              quint64 generation, std::optional<GqlUsercardMessagePage> page)
    {
        const auto &uid = request.senderId;
        if (!finishContextRequest(uid, generation))
            return;
        auto &context = journalContexts_[uid];
        if (!page || (page->hasNextPage && (page->nextCursor.isEmpty() ||
                                           page->nextCursor == request.cursor ||
                                           context.cursors.contains(page->nextCursor))))
        {
            context.failed = true;
            updateJournalContextRows(context);
            scheduleJournalContext();
            return;
        }
        context.done = !page->hasNextPage;
        context.cursor = page->nextCursor;
        if (!context.cursor.isEmpty())
            context.cursors.insert(context.cursor);
        // The action log and held AutoMod events do not prove a sent message.
        for (const auto &message : page->messages)
        {
            const auto time = QDateTime::fromString(message.sentAt, Qt::ISODateWithMs);
            if (message.senderId != uid || !time.isValid() || message.text.isEmpty())
                continue;
            const auto stamp = time.toMSecsSinceEpoch();
            context.oldestRemote = std::min(context.oldestRemote, stamp);
            context.messages.try_emplace(stamp, message.text);
        }
        updateJournalContextRows(context);
        queueJournalContext(uid, context);
    }

    void requestJournalContext(quint64 generation)
    {
        if (!canReadJournal(generation))
            return;
        const int available = MAX_CONTEXT_REQUESTS - contextRequestsInFlight_;
        const int limit = contextBatchingSupported_ ? available : std::min(available, 1);
        QVector<GqlUsercardMessagePageRequest> requests;
        QString prioritySender;
        if (const auto *selected = journal_->item(journal_->currentRow(), 0))
        {
            const auto uid = selected->data(CONTEXT_SENDER_ROLE).toString();
            if (contextQueued_.contains(uid) && journalContexts_.constFind(uid)->needsContextAt(
                    selected->data(CONTEXT_TIME_ROLE).toLongLong()))
            {
                prioritySender = uid;
            }
        }
        while (!contextQueue_.empty() && requests.size() < limit)
        {
            const auto next = requests.isEmpty() && !prioritySender.isEmpty() &&
                              contextQueued_.contains(prioritySender)
                ? std::ranges::find(contextQueue_, prioritySender) : contextQueue_.begin();
            auto uid = std::move(*next);
            contextQueue_.erase(next);
            contextQueued_.remove(uid);
            const auto &context = *journalContexts_.constFind(uid);
            if (!context.needsContext())
                continue;
            contextInFlight_.insert(uid);
            requests.push_back({std::move(uid), context.cursor});
        }
        if (requests.isEmpty())
            return;

        const int operationCount = int(requests.size());
        contextRequestsInFlight_ += operationCount;
        // The first slots can share a round trip, while the next batch
        // waits for the full per-operation request budget.
        contextSpacingMs_ = (preview_ ? 45 : CONTEXT_PAGE_INTERVAL_MS) * operationCount;
        contextSpacing_.start();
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

    void makeAutoMod()
    {
        auto *page = new QWidget(tabs_);
        auto *layout = new QVBoxLayout(page);
        auto *info = new QLabel(uiText("AutoMod messages received by this client. Earlier held messages may be available only in Twitch Mod View."), page);
        info->setWordWrap(true); info->setObjectName("SecondaryText"); layout->addWidget(info);
        heldTable_ = makeTable(page, {uiText("Time"), uiText("User"), uiText("Message")});
        layout->addWidget(heldTable_, 1);
        heldDetail_ = new QPlainTextEdit(page); heldDetail_->setReadOnly(true); heldDetail_->setMaximumHeight(112); layout->addWidget(heldDetail_);
        auto *buttons = new QHBoxLayout;
        heldStatus_ = new QLabel(page); heldStatus_->setWordWrap(true); buttons->addWidget(heldStatus_, 1);
        allow_ = new QPushButton(uiText("Allow"), page); deny_ = new QPushButton(uiText("Deny"), page);
        buttons->addWidget(allow_); buttons->addWidget(deny_); layout->addLayout(buttons);
        tabs_->addTab(page, uiText("AutoMod"));
        connect(heldTable_, &QTableWidget::itemSelectionChanged, this, [this] { updateHeldSelection(); });
        connect(allow_, &QPushButton::clicked, this, [this] { decideHeld(true); });
        connect(deny_, &QPushButton::clicked, this, [this] { decideHeld(false); });
        updateHeldSelection();
    }

    void updateAutoMod()
    {
        if (!valid()) return;
        QHash<QString, MessagePtr> next;
        QSet<QString> disabled;
        const auto collect = [&](const auto &messages) {
            for (const auto &message : messages)
            {
                if (!message || !message->id.startsWith("automod_") ||
                    message->channelName.compare(channel_->getName(), Qt::CaseInsensitive) != 0 ||
                    !message->flags.has(MessageFlag::AutoModOffendingMessageHeader) ||
                    message->flags.has(MessageFlag::RecentMessage)) continue;
                if (message->flags.has(MessageFlag::Disabled)) { disabled.insert(message->id); continue; }
                if (!resolvedHeld_.contains(message->id)) next.insert(message->id, message);
            }
        };
        collect(getApp()->getTwitch()->getAutomodChannel()->getMessageSnapshot(1500));
        collect(channel_->getMessageSnapshot(1500));
        for (const auto &id : disabled) next.remove(id);
        if (next == held_) return;
        const auto selected = selectedId(heldTable_);
        held_ = std::move(next);
        auto rows = held_.values();
        std::sort(rows.begin(), rows.end(), [](const auto &a, const auto &b) { return a->serverReceivedTime > b->serverReceivedTime; });
        heldTable_->setRowCount(0);
        for (const auto &message : rows)
        {
            appendRow(heldTable_, {localTime(message->serverReceivedTime),
                twitchNameForList(message->loginName, message->displayName), message->messageText}, message->id);
            if (message->id == selected) heldTable_->selectRow(heldTable_->rowCount()-1);
        }
        updateHeldSelection();
    }

    void updateHeldSelection()
    {
        const auto id = selectedId(heldTable_);
        const auto message = held_.value(id);
        heldDetail_->setPlainText(message ? message->messageText : QString{});
        const bool action = message && !heldBusy_ && !uncertainHeld_.contains(id) && !message->flags.has(MessageFlag::Disabled);
        allow_->setEnabled(action); deny_->setEnabled(action);
        if (!heldBusy_) heldStatus_->setText(uiText("Pending in this client: %1").arg(held_.size()));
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
        if (!valid() || heldBusy_) return;
        updateAutoMod();
        const auto id = selectedId(heldTable_);
        const auto message = held_.value(id);
        if (!message || uncertainHeld_.contains(id) || message->flags.has(MessageFlag::Disabled)) return;
        confirmDecision(uiText("AutoMod"),
                        uiText(allow ? "Allow the selected message?" : "Deny the selected message?"),
                        [this, id, allow] { sendHeldDecision(id, allow); });
    }

    void sendHeldDecision(const QString &id, bool allow)
    {
        if (heldBusy_)
            return;
        updateAutoMod();
        const auto message = held_.value(id);
        if (!message || uncertainHeld_.contains(id) || message->flags.has(MessageFlag::Disabled))
            return;
        heldBusy_ = true; updateHeldSelection(); heldStatus_->setText(uiText("Sending decision…"));
        const QPointer<ModerationWorkspaceDialog> self(this);
        getHelix()->manageAutoModMessages(actor_, id.mid(8), allow ? "ALLOW" : "DENY",
            [self, id] {
                if (!self || !self->valid()) return;
                self->heldBusy_ = false; self->resolvedHeld_.insert(id);
                self->channel_->disableMessage(id); getApp()->getTwitch()->getAutomodChannel()->disableMessage(id);
                self->updateAutoMod(); self->updateHeldSelection();
                self->heldStatus_->setText(uiText("Decision confirmed by Twitch"));
            }, [self, id](HelixAutoModMessageError) {
                if (!self || !self->valid()) return;
                self->uncertainHeld_.insert(id);
                self->heldBusy_ = false; self->updateHeldSelection();
                self->heldStatus_->setText(uiText("Twitch did not confirm this AutoMod decision. Check it in Twitch Mod View."));
            });
    }

    void makeAppeals()
    {
        auto *page = new QWidget(tabs_);
        auto *layout = new QVBoxLayout(page);
        auto *tools = new QHBoxLayout;
        appealsStatus_ = new QLabel(page); appealsStatus_->setWordWrap(true); tools->addWidget(appealsStatus_, 1);
        appealsRefresh_ = new QPushButton(uiText("Refresh"), page); appealsMore_ = new QPushButton(uiText("Load more"), page);
        tools->addWidget(appealsRefresh_); tools->addWidget(appealsMore_); layout->addLayout(tools);
        appealsTable_ = makeTable(page, {uiText("Time"), uiText("User"), uiText("Request")});
        layout->addWidget(appealsTable_, 1);
        appealDetail_ = new QPlainTextEdit(page); appealDetail_->setReadOnly(true); appealDetail_->setMaximumHeight(118); layout->addWidget(appealDetail_);
        resolution_ = new QLineEdit(page); resolution_->setPlaceholderText(uiText("Optional resolution message (500 characters)")); resolution_->setMaxLength(500); layout->addWidget(resolution_);
        auto *buttons = new QHBoxLayout; buttons->addStretch(1);
        approveAppeal_ = new QPushButton(uiText("Approve unban"), page); denyAppeal_ = new QPushButton(uiText("Deny request"), page);
        buttons->addWidget(approveAppeal_); buttons->addWidget(denyAppeal_); layout->addLayout(buttons);
        tabs_->addTab(page, uiText("Unban requests"));
        connect(appealsRefresh_, &QPushButton::clicked, this, [this] { loadAppeals(true); });
        connect(appealsMore_, &QPushButton::clicked, this, [this] { loadAppeals(false); });
        connect(appealsTable_, &QTableWidget::itemSelectionChanged, this, [this] { updateAppealSelection(); });
        connect(approveAppeal_, &QPushButton::clicked, this, [this] { decideAppeal(true); });
        connect(denyAppeal_, &QPushButton::clicked, this, [this] { decideAppeal(false); });
        appealsMore_->setEnabled(false); updateAppealSelection();
    }

    void updateAppealSelection()
    {
        const auto id = selectedId(appealsTable_);
        const bool action = !appealsBusy_ && appeals_.contains(id);
        approveAppeal_->setEnabled(action); denyAppeal_->setEnabled(action);
        appealDetail_->setPlainText(appeals_.value(id).text);
    }

    void loadAppeals(bool reset)
    {
        if (!valid() || appealsBusy_) return;
        if (!reset && appealCursor_.isEmpty()) return;
        if (reset) { appeals_.clear(); appealCursors_.clear(); appealCursor_.clear(); appealsTable_->setRowCount(0); }
        if (appeals_.size() >= 1500) { appealsMore_->setEnabled(false); appealsStatus_->setText(uiText("Request limit reached")); return; }
        appealsBusy_ = true; appealsRefresh_->setEnabled(false); appealsMore_->setEnabled(false); updateAppealSelection();
        appealsStatus_->setText(uiText("Loading pending requests…"));
        QUrlQuery query{{"broadcaster_id", room_}, {"moderator_id", actor_}, {"status", "pending"}, {"first", "100"}};
        if (!target_.isEmpty()) query.addQueryItem("user_id", target_);
        const auto cursor = appealCursor_;
        if (!cursor.isEmpty()) query.addQueryItem("after", cursor);
        const QPointer<ModerationWorkspaceDialog> self(this);
        request(query, NetworkRequestType::Get).onSuccess([self, cursor](const NetworkResult &result) {
            if (!self || !self->valid()) return;
            self->appealsBusy_ = false; self->appealsRefresh_->setEnabled(true);
            const auto page = moderationWorkspace::parseAppeals(result.parseJson(), self->room_, "pending", cursor);
            if (!page || (!page->cursor.isEmpty() && self->appealCursors_.contains(page->cursor)))
            {
                self->appealsStatus_->setText(uiText("Twitch returned an invalid request list. Refresh to retry."));
                self->updateAppealSelection(); return;
            }
            self->appealsLoaded_ = true;
            self->appealCursor_ = page->cursor; self->appealCursors_.insert(page->cursor);
            for (const auto &item : page->items)
            {
                if (self->appeals_.contains(item.id) || (!self->target_.isEmpty() && item.userId != self->target_)) continue;
                self->appeals_.insert(item.id, item); appendRow(self->appealsTable_, {localTime(item.created),
                    twitchNameForList(item.login, item.name), item.text}, item.id);
            }
            self->appealsMore_->setEnabled(!page->cursor.isEmpty());
            self->appealsStatus_->setText(uiText("Twitch returned %1 pending requests (within your permissions)").arg(self->appeals_.size()));
            self->updateAppealSelection();
        }).onError([self](const NetworkResult &) {
            if (!self || !self->valid()) return;
            self->appealsBusy_ = false; self->appealsRefresh_->setEnabled(true); self->updateAppealSelection();
            self->appealsStatus_->setText(uiText("Unban requests unavailable. Twitch may require additional permission."));
        }).execute();
    }

    void decideAppeal(bool approve)
    {
        if (!valid() || appealsBusy_) return;
        const auto id = selectedId(appealsTable_);
        if (!appeals_.contains(id)) return;
        const auto appeal = appeals_.value(id);
        const auto status = approve ? QStringLiteral("approved") : QStringLiteral("denied");
        confirmDecision(uiText("Unban requests"),
                        uiText(approve ? "Approve the unban request from %1?" :
                                         "Deny the unban request from %1?").arg(appeal.login),
                        [this, id, status, uid = appeal.userId, comment = resolution_->text()] {
                            sendAppealDecision(id, status, uid, comment);
                        });
    }

    void sendAppealDecision(const QString &id, const QString &status,
                            const QString &uid, const QString &comment)
    {
        if (appealsBusy_ || !appeals_.contains(id) || appeals_.value(id).userId != uid)
            return;
        QUrlQuery query{{"broadcaster_id", room_}, {"moderator_id", actor_}, {"unban_request_id", id}, {"status", status}};
        if (!comment.isEmpty()) query.addQueryItem("resolution_text", comment);
        appealsBusy_ = true; appealsRefresh_->setEnabled(false); appealsMore_->setEnabled(false); updateAppealSelection(); appealsStatus_->setText(uiText("Sending decision…"));
        const QPointer<ModerationWorkspaceDialog> self(this);
        request(query, NetworkRequestType::Patch).onSuccess([self, id, status, uid](const NetworkResult &result) {
            if (!self || !self->valid()) return;
            self->appealsBusy_ = false; self->appealsRefresh_->setEnabled(true);
            if (!moderationWorkspace::confirmedAppealResolution(result.parseJson(), self->room_, id, self->actor_, status, uid))
            {
                self->appealsStatus_->setText(uiText("Twitch did not confirm the decision. Refresh before retrying."));
                self->appeals_.remove(id); self->updateAppealSelection(); return;
            }
            self->resolution_->clear(); self->loadAppeals(true);
        }).onError([self, id](const NetworkResult &) {
            if (!self || !self->valid()) return;
            self->appealsBusy_ = false; self->appealsRefresh_->setEnabled(true);
            self->appeals_.remove(id); self->updateAppealSelection();
            self->appealsStatus_->setText(uiText("Twitch did not confirm the decision. Refresh before retrying."));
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
    QSet<QString> journalSeen_, journalCursors_, resolvedHeld_, uncertainHeld_, appealCursors_;
    QHash<QString, JournalContext> journalContexts_;
    // Resolved actions are immutable. Reuse them on refresh while this
    // account- and channel-bound journal is open.
    QHash<QString, QString> journalVerifiedMessages_;
    std::deque<QString> contextQueue_;
    QSet<QString> contextQueued_, contextInFlight_;
    QElapsedTimer contextSpacing_;
    int contextRequestsInFlight_ = 0;
    int contextSpacingMs_ = 0;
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
