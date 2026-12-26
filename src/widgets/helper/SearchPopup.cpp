// SPDX-FileCopyrightText: 2018 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "common/UiLanguage.hpp"
#include "widgets/helper/SearchPopup.hpp"

#include "Application.hpp"
#include "common/Channel.hpp"
#include "controllers/filters/FilterSet.hpp"
#include "controllers/hotkeys/HotkeyController.hpp"
#include "messages/MessageElement.hpp"
#include "messages/search/AuthorPredicate.hpp"
#include "messages/search/BadgePredicate.hpp"
#include "messages/search/ChannelPredicate.hpp"
#include "messages/search/LinkPredicate.hpp"
#include "messages/search/MessageFlagsPredicate.hpp"
#include "messages/search/RegexPredicate.hpp"
#include "messages/search/SearchQuery.hpp"
#include "messages/search/SubstringPredicate.hpp"
#include "messages/search/SubtierPredicate.hpp"
#include "singletons/Fonts.hpp"
#include "singletons/Settings.hpp"
#include "singletons/Theme.hpp"
#include "singletons/WindowManager.hpp"
#include "util/ChannelHelpers.hpp"
#include "widgets/helper/ChannelView.hpp"
#include "widgets/splits/Split.hpp"

#include <QCheckBox>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPalette>
#include <QPushButton>
#include <QRegularExpression>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace chatterino {

namespace chatsearch {
namespace {

using Status = Message::ClientDetectionStatus;

class ClientPredicate final : public MessagePredicate
{
public:
    ClientPredicate(const QString &values, bool negate)
        : MessagePredicate(negate)
    {
        for (const auto &name : values.split(',', Qt::SkipEmptyParts))
        {
            if (name == "web")
                clients_.push_back(Status::Web);
            else if (name == "android")
                clients_.push_back(Status::Android);
            else if (name == "ios")
                clients_.push_back(Status::IOS);
            else if (name == "mobile")
                clients_.push_back(Status::MobileNew);
            else if (name == "abnormal")
                clients_.push_back(Status::Abnormal);
            else if (name == "unknown")
                clients_.push_back(Status::Unknown);
        }
    }

private:
    bool appliesToImpl(const Message &message) override
    {
        return std::ranges::find(clients_, message.clientDetection) != clients_.end();
    }

    std::vector<Status> clients_;
};

QStringList normalized(const QString &key, const QString &value)
{
    auto values = value.split(',', Qt::SkipEmptyParts);
    for (auto &item : values)
    {
        item = item.trimmed();
        if (key == "from" && item.startsWith('@'))
            item.remove(0, 1);
        if (key == "from" || key == "in")
            continue;
        item = item.toLower();
        if (key == "client")
        {
            if (item == "webchat") item = "web";
            if (item == "iphone") item = "ios";
        }
        else if (key == "badge")
        {
            if (item == "mod") item = "moderator";
            if (item == "sub") item = "subscriber";
            if (item == "prime") item = "premium";
        }
        else if (key == "is")
        {
            if (item == "disabled") item = "deleted";
            if (item == "subscription") item = "sub";
            if (item == "ban") item = "timeout";
            if (item == "repeated-message" || item == "repeated-messages" ||
                item == "repeated_message" || item == "repeated_messages")
                item = "repeated";
        }
    }
    values.removeAll(QString{});
    values.removeDuplicates();
    return values;
}

void eraseTerm(QString &text, qsizetype start, qsizetype length)
{
    if (start > 0 && text.at(start - 1).isSpace())
    {
        --start;
        ++length;
    }
    else if (start + length < text.size() && text.at(start + length).isSpace())
    {
        ++length;
    }
    text.remove(start, length);
}

}  // namespace

Query::Query(const QString &text)
    : text_(text)
{
    static const QRegularExpression token(
        R"query(([!\-])?(\w+):("(?:\\.|[^"\\])+"(?=\s|$)|\S+)|\S+)query");
    auto it = token.globalMatch(text);
    while (it.hasNext())
    {
        const auto match = it.next();
        auto key = match.captured(2).toLower();
        auto value = match.captured(3);
        if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
            value = value.mid(1, value.size() - 2);

        const bool negated = !match.capturedView(1).isEmpty();
        if (key == "regex")
        {
            ++count_;
        }
        else if (key == "from" || key == "badge" || key == "subtier" ||
                 key == "in" || key == "is" || key == "client" ||
                 (key == "has" && value.compare("link", Qt::CaseInsensitive) == 0))
        {
            const auto values = normalized(key, value);
            value = values.join(',');
            count_ += std::max<qsizetype>(1, values.size());
            if (!negated && !first_.contains(key))
                first_.insert(key, static_cast<qsizetype>(terms_.size()));
        }
        else
        {
            key.clear();
            value = match.captured();
        }
        terms_.push_back({match.capturedStart(), match.capturedLength(),
                          std::move(key), std::move(value), negated});
    }
}

qsizetype Query::count() const
{
    return count_;
}

QStringList Query::values(const QString &key) const
{
    const auto index = first_.value(key, -1);
    if (index < 0)
        return {};
    return terms_[index].value.split(',', Qt::SkipEmptyParts);
}

QString Query::withValues(const QString &key, const QStringList &values) const
{
    auto text = text_;
    auto joined = values.join(',');
    if (joined.contains(' '))
        joined = '"' + joined + '"';
    const auto replacement = key + ':' + joined;
    const auto index = first_.value(key, -1);
    if (index < 0)
    {
        if (values.isEmpty()) return text;
        if (!text.isEmpty() && !text.back().isSpace())
            text += ' ';
        return text + replacement;
    }
    const auto &term = terms_[index];
    if (values.isEmpty())
        eraseTerm(text, term.start, term.length);
    else
        text.replace(term.start, term.length, replacement);
    return text;
}

QString Query::cleared() const
{
    auto text = text_;
    for (auto it = terms_.rbegin(); it != terms_.rend(); ++it)
    {
        if (!it->key.isEmpty())
            eraseTerm(text, it->start, it->length);
    }
    return text.trimmed();
}

std::vector<std::unique_ptr<MessagePredicate>> Query::predicates() const
{
    std::vector<std::unique_ptr<MessagePredicate>> predicates;
    predicates.reserve(terms_.size());
    for (const auto &term : terms_)
    {
        const auto &name = term.key;
        const auto &value = term.value;
        const auto isNegated = term.negated;

        if (name == "from")
        {
            predicates.push_back(
                std::make_unique<AuthorPredicate>(value, isNegated));
        }
        else if (name == "badge")
        {
            predicates.push_back(
                std::make_unique<BadgePredicate>(value, isNegated));
        }
        else if (name == "subtier")
        {
            predicates.push_back(
                std::make_unique<SubtierPredicate>(value, isNegated));
        }
        else if (name == "client")
        {
            predicates.push_back(
                std::make_unique<ClientPredicate>(value, isNegated));
        }
        else if (name == "has" && value == "link")
        {
            predicates.push_back(std::make_unique<LinkPredicate>(isNegated));
        }
        else if (name == "in")
        {
            predicates.push_back(
                std::make_unique<ChannelPredicate>(value, isNegated));
        }
        else if (name == "is")
        {
            predicates.push_back(
                std::make_unique<MessageFlagsPredicate>(value, isNegated));
        }
        else if (name == "regex")
        {
            predicates.push_back(
                std::make_unique<RegexPredicate>(value, isNegated));
        }
        else
        {
            predicates.push_back(
                std::make_unique<SubstringPredicate>(value));
        }
    }

    return predicates;
}

}  // namespace chatsearch

// Based on Leafyrino's search panel (Leafyzito/leafyrino ed68547f, MIT).
// Keep the chat view parented directly to SearchPopup for jump-to-message.
class SearchFilterPanel final : public QScrollArea
{
public:
    SearchFilterPanel(SearchPopup *window, QLineEdit *input, QPushButton *button)
        : QScrollArea(window)
        , input_(input)
        , button_(button)
    {
        this->hide();
        this->setWidgetResizable(true);
        this->setFrameShape(QFrame::NoFrame);
        this->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        this->viewport()->setAutoFillBackground(false);
        button_->setCheckable(true);
        button_->setObjectName("SearchFilters");
        QObject::connect(button_, &QPushButton::toggled, this, [this, window](bool open) {
            if (open && !this->widget())
                this->build();
            this->setVisible(open);
            if (!window->isMaximized() && !window->isFullScreen())
            {
                const auto available = window->screen()->availableGeometry();
                if (open)
                {
                    growth_ = std::clamp(available.width() - window->width() - 16,
                                         0, this->width());
                }
                window->resize(window->width() + (open ? growth_ : -growth_),
                               window->height());
                if (open && window->isVisible() &&
                    window->frameGeometry().right() > available.right())
                    window->move(std::max(available.left(), available.right() -
                                          window->frameGeometry().width() + 1), window->y());
            }
            if (!open)
                growth_ = 0;
            panelOpen_ = open;
            this->sync(chatsearch::Query(input_->text()));
        });
    }

    void addChannel(const QString &name)
    {
        if (!name.isEmpty() && !name.startsWith('/') &&
            !channels_.contains(name, Qt::CaseInsensitive))
            channels_.append(name);
    }

    void refreshFonts(float scale)
    {
        scale_ = scale;
        auto *fonts = getApp()->getFonts();
        const auto text = fonts->getFont(FontStyle::ChatMedium, scale);
        input_->setFont(text);
        button_->setFont(text);
        this->setFont(text);
        auto *content = this->widget();
        if (!content)
            return;  // Filters are built on first expansion.

        content->setFont(text);
        users_->setFont(text);
        clear_->setFont(text);
        const auto heading = fonts->getFont(FontStyle::ChatMediumBold, scale);
        for (auto *header : content->findChildren<QToolButton *>("SearchGroup"))
            header->setFont(heading);
        for (const auto &group : groups_)
        {
            if (group.more)
                group.more->setFont(text);
            for (const auto &[box, value] : group.options)
                box->setFont(text);
        }

        // Include closed sections and "Show more" items in the width, too.
        content->ensurePolished();
        int width = content->sizeHint().width();
        for (const auto &group : groups_)
            for (const auto &[box, value] : group.options)
                width = std::max(width, box->sizeHint().width() + 26);
        this->setFixedWidth(width + this->verticalScrollBar()->sizeHint().width());
    }

    void restore()
    {
        if (!restored_)
        {
            restored_ = true;
            button_->setChecked(panelOpen_.getValue());
        }
    }

    void sync(const chatsearch::Query &query)
    {
        button_->setText(query.count() == 0 ? uiText("Filters")
                                             : uiText("Filters (%1)").arg(query.count()));
        if (this->isHidden() || !this->widget())
            return;

        clear_->setEnabled(query.count() > 0);
        if (!users_->hasFocus())
            users_->setText(query.values("from").join(", "));
        for (const auto &group : groups_)
        {
            const auto values = query.values(group.key);
            for (const auto &[box, value] : group.options)
            {
                const bool checked = values.contains(value, Qt::CaseInsensitive);
                if (checked && !box->isChecked())
                {
                    if (group.toggle)
                        group.toggle->setChecked(true);
                    if (group.more && group.moreBody->isAncestorOf(box))
                        group.more->setChecked(true);
                }
                box->setChecked(checked);
            }
        }
    }

private:
    struct Group {
        QString key;
        QToolButton *toggle{};
        QToolButton *more{};
        QWidget *moreBody{};
        std::vector<std::pair<QCheckBox *, QString>> options;
    };

    // Preserve QLineEdit undo/redo for panel edits as well as manual typing.
    void replace(const QString &text)
    {
        if (input_->text() == text)
            return;
        input_->selectAll();
        input_->insert(text);
    }

    static QVBoxLayout *column(QWidget *widget, int indent)
    {
        auto *layout = new QVBoxLayout(widget);
        layout->setContentsMargins(indent, 0, 0, 0);
        layout->setSpacing(4);
        return layout;
    }

    static QToolButton *section(QVBoxLayout *layout, QWidget *body,
                                const QString &title, bool expanded)
    {
        auto *button = new QToolButton;
        if (!title.isEmpty())
            button->setObjectName("SearchGroup");
        button->setCheckable(true);
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        layout->addWidget(button);
        layout->addWidget(body);
        const auto update = [button, body, title](bool visible) {
            body->setVisible(visible);
            button->setArrowType(visible ? Qt::DownArrow : Qt::RightArrow);
            button->setText(title.isEmpty()
                                ? (visible ? uiText("Show less") : uiText("Show more"))
                                : title);
        };
        button->setChecked(expanded);
        update(expanded);
        QObject::connect(button, &QToolButton::toggled, body, update);
        return button;
    }

    void addOption(Group &group, QVBoxLayout *layout, const QString &label,
                   const QString &value)
    {
        auto *box = new QCheckBox(label);
        layout->addWidget(box);
        group.options.emplace_back(box, value);
        QObject::connect(box, &QCheckBox::clicked, this,
                         [this, key = group.key, value](bool checked) {
            const chatsearch::Query query(input_->text());
            auto values = query.values(key);
            values.removeIf([&](const auto &item) {
                return item.compare(value, Qt::CaseInsensitive) == 0;
            });
            if (checked)
                values.append(value);
            this->replace(query.withValues(key, values));
        });
    }

    using Option = std::pair<const char *, const char *>;
    void addGroup(QVBoxLayout *parent, const QString &label, const QString &key,
                  std::initializer_list<Option> options, int common = 0)
    {
        auto *body = new QWidget;
        auto *layout = column(body, 10);
        auto &group = groups_.emplace_back();
        group.key = key;
        group.toggle = section(parent, body, label, common > 0);
        int index = 0;
        for (const auto &[text, value] : options)
        {
            if (common && index++ == common)
            {
                group.moreBody = new QWidget;
                group.more = section(layout, group.moreBody, {}, false);
                layout = column(group.moreBody, 0);
            }
            this->addOption(group, layout, uiText(text), value);
        }
    }

    void build()
    {
        auto *content = new QWidget;
        auto *layout = column(content, 0);
        layout->setContentsMargins(8, 2, 8, 8);
        layout->setSizeConstraint(QLayout::SetMinAndMaxSize);
        clear_ = new QPushButton(uiText("Clear filters"));
        layout->addWidget(clear_);
        QObject::connect(clear_, &QPushButton::clicked, this, [this] {
            this->replace(chatsearch::Query(input_->text()).cleared());
        });
        auto &links = groups_.emplace_back();
        links.key = "has";
        this->addOption(links, layout, uiText("With links"), "link");

        auto *from = new QWidget;
        section(layout, from, uiText("From user"), true);
        users_ = new QLineEdit;
        users_->setPlaceholderText(uiText("username, username"));
        users_->setClearButtonEnabled(true);
        column(from, 10)->addWidget(users_);
        QObject::connect(users_, &QLineEdit::textEdited, this,
                         [this](const QString &input) {
            static const QRegularExpression separators(R"([,\s@"]+)");
            auto users = input.split(separators, Qt::SkipEmptyParts);
            users.removeDuplicates();
            this->replace(chatsearch::Query(input_->text()).withValues("from", users));
        });
        QObject::connect(users_, &QLineEdit::editingFinished, this, [this] {
            users_->setText(chatsearch::Query(input_->text()).values("from").join(", "));
        });

        this->addGroup(layout, uiText("Message type"), "is", {
            {"Deleted messages", "deleted"}, {"Timeouts and bans", "timeout"},
            {"Replies", "reply"}, {"Highlights", "highlighted"},
            {"First-time chatters", "first-msg"}, {"Cheers", "cheer-msg"},
            {"Subscriptions", "sub"}, {"Watch streaks", "watch-streak"},
            {"Channel rewards", "redemption"}, {"Announcements", "announcement"},
            {"Repeated messages", "repeated"}, {"Shared chat", "shared"},
            {"Restricted users", "restricted"}, {"Monitored users", "monitored"},
            {"System messages", "system"},
        }, 5);
        this->addGroup(layout, uiText("Badges"), "badge", {
            {"Broadcaster", "broadcaster"}, {"Moderator", "moderator"},
            {"VIP", "vip"}, {"Subscriber", "subscriber"}, {"Founder", "founder"},
            {"Verified", "partner"}, {"Lead moderator", "lead_moderator"},
            {"Gifted subs", "sub-gifter"}, {"Top gifter", "sub-gift-leader"},
            {"Cheered bits", "bits"}, {"Top cheerer", "bits-leader"},
            {"Prime", "premium"}, {"Turbo", "turbo"}, {"Artist", "artist-badge"},
            {"Predicted", "predictions"}, {"Twitch staff", "staff"},
        }, 4);
        this->addGroup(layout, uiText("Subscription tier"), "subtier", {
            {"Tier 1", "1"}, {"Tier 2", "2"}, {"Tier 3", "3"},
        });
        this->addGroup(layout, uiText("Sent from"), "client", {
            {"Web", "web"}, {"Android", "android"}, {"iOS", "ios"},
            {"Mobile", "mobile"}, {"Abnormal", "abnormal"}, {"Unknown", "unknown"},
        });
        if (channels_.size() > 1)
        {
            auto *body = new QWidget;
            auto &group = groups_.emplace_back();
            group.key = "in";
            group.toggle = section(layout, body, uiText("Channel"), false);
            auto *items = column(body, 10);
            for (const auto &name : channels_)
                this->addOption(group, items, name, name);
        }
        layout->addStretch();
        this->setWidget(content);
        content->setAutoFillBackground(false);
        this->refreshFonts(scale_);
    }

    // Per-window handle to a single saved preference. Do not register another
    // Settings dialog snapshot entry on every invocation of Ctrl+F.
    pajlada::Settings::Setting<bool> panelOpen_{"/search/filtersPanelOpen", false};
    QLineEdit *input_{};
    QPushButton *button_{};
    QPushButton *clear_{};
    QLineEdit *users_{};
    QStringList channels_;
    std::vector<Group> groups_;
    float scale_{1.0F};
    int growth_{};
    bool restored_{};
};

ChannelPtr SearchPopup::filter(const QString &text, const QString &channelName,
                               const std::vector<MessagePtr> &snapshot)
{
    ChannelPtr channel(new Channel(channelName, Channel::Type::None));

    const chatsearch::Query query(text);
    this->filterPanel_->sync(query);
    auto predicates = query.predicates();

    for (size_t i = 0; i < snapshot.size(); ++i)
    {
        MessagePtr message = snapshot[i];

        bool accept = true;
        for (const auto &pred : predicates)
        {
            if (!pred->appliesTo(*message))
            {
                accept = false;
                break;
            }
        }

        if (accept)
        {
            auto overrideFlags = std::optional<MessageFlags>(message->flags);
            overrideFlags->set(MessageFlag::DoNotLog);

            channel->addMessage(message, MessageContext::Repost, overrideFlags);
        }
    }

    return channel;
}

SearchPopup::SearchPopup(QWidget *parent, Split *split)
    : BasePopup(
          {
              BaseWindow::DisableLayoutSave,
              BaseWindow::BoundsCheckOnShow,
          },
          parent)
    , split_(split)
{
    this->initLayout();
    if (this->split_ && this->split_->getChannelView().hasSelection())
    {
        this->searchInput_->setText(
            this->split_->getChannelView().getSelectedText().trimmed());
        this->searchInput_->selectAll();
    }
    this->resize(400, 600);
    this->addShortcuts();

    const auto refreshFonts = [this] {
        this->filterPanel_->refreshFonts(this->scale());
        this->resultCountLabel_->setFont(this->searchInput_->font());
        this->layoutResultCountLabel();
    };
    this->signalHolder_.managedConnect(getApp()->getFonts()->fontChanged, refreshFonts);
    this->signalHolder_.managedConnect(this->scaleChanged,
                                       [refreshFonts](float) { refreshFonts(); });
    this->themeChangedEvent();
    refreshFonts();
}

void SearchPopup::addShortcuts()
{
    HotkeyController::HotkeyMap actions{
        {"search",
         [this](const std::vector<QString> &) -> QString {
             this->searchInput_->setFocus();
             this->searchInput_->selectAll();
             return "";
         }},
        {"delete",
         [this](const std::vector<QString> &) -> QString {
             this->close();
             return "";
         }},

        {"reject", nullptr},
        {"accept", nullptr},
        {"openTab", nullptr},
        {"scrollPage", nullptr},
    };

    this->shortcuts_ = getApp()->getHotkeys()->shortcutsForCategory(
        HotkeyCategory::PopupWindow, actions, this);
}

void SearchPopup::addChannel(ChannelView &channel)
{
    if (this->searchChannels_.empty())
    {
        this->channelView_->setSourceChannel(channel.underlyingChannel());
        this->channelName_ = channel.underlyingChannel()->getName();
    }
    else if (this->searchChannels_.size() == 1)
    {
        this->channelView_->setSourceChannel(
            std::make_shared<Channel>("multichannel", Channel::Type::None));

        auto flags = this->channelView_->getFlags();
        flags.set(MessageElementFlag::ChannelName);
        flags.unset(MessageElementFlag::ModeratorTools);
        this->channelView_->setOverrideFlags(flags);
    }

    this->searchChannels_.append(std::ref(channel));
    this->filterPanel_->addChannel(channel.underlyingChannel()->getName());

    this->updateWindowTitle();
}

void SearchPopup::goToMessage(const MessagePtr &message)
{
    for (const auto &view : this->searchChannels_)
    {
        const auto type = view.get().underlyingChannel()->getType();
        if (type == Channel::Type::TwitchMentions ||
            type == Channel::Type::TwitchAutomod)
        {
            getApp()->getWindows()->scrollToMessage(message);
            return;
        }

        if (view.get().scrollToMessage(message))
        {
            return;
        }
    }
}

void SearchPopup::goToMessageId(const QString &messageId)
{
    for (const auto &view : this->searchChannels_)
    {
        if (view.get().scrollToMessageId(messageId))
        {
            return;
        }
    }
}

void SearchPopup::updateWindowTitle()
{
    QString historyName;

    if (this->searchChannels_.size() > 1)
    {
        this->setWindowTitle(uiText("Searching all open tabs"));
        this->searchInput_->setPlaceholderText(uiText("Search all open tabs"));
        return;
    }
    else if (this->channelName_ == "/automod")
    {
        historyName = "automod";
    }
    else if (this->channelName_ == "/mentions")
    {
        historyName = "mentions";
    }
    else if (this->channelName_ == "/whispers")
    {
        historyName = "whispers";
    }
    else if (this->channelName_.isEmpty())
    {
        historyName = "<empty>'s";
    }
    else
    {
        historyName = QString("%1's").arg(this->channelName_);
    }
    this->setWindowTitle(uiText("Searching in ") + historyName + uiText(" history"));
    this->searchInput_->setPlaceholderText(uiText("Type to search"));
}

void SearchPopup::showEvent(QShowEvent *e)
{
    this->filterPanel_->restore();
    this->search();
    BaseWindow::showEvent(e);
}

bool SearchPopup::eventFilter(QObject *object, QEvent *event)
{
    if (object == this->searchInput_)
    {
        if (event->type() == QEvent::Resize)
        {
            this->layoutResultCountLabel();
        }
        else if (event->type() == QEvent::KeyPress)
        {
            QKeyEvent *keyEvent = static_cast<QKeyEvent *>(event);
            if (keyEvent == QKeySequence::DeleteStartOfWord &&
                this->searchInput_->selectionLength() > 0)
            {
                this->searchInput_->backspace();
                return true;
            }
        }
    }
    return false;
}

void SearchPopup::themeChangedEvent()
{
    BasePopup::themeChangedEvent();

    this->setPalette(getTheme()->palette);
    if (this->filterPanel_)
    {
        auto *button = this->findChild<QPushButton *>("SearchFilters");
        const auto style = QStringLiteral(R"(
            QPushButton, QToolButton, QLineEdit {
                color: palette(text); background: palette(button);
                border: 1px solid palette(mid); border-radius: 6px; padding: 4px 7px;
            }
            QToolButton { background: transparent; border-color: transparent; }
            QPushButton:hover, QPushButton:checked, QToolButton:hover,
            QLineEdit:focus { border-color: %1; }
            QPushButton:disabled { color: palette(placeholder-text); }
            QCheckBox { spacing: 6px; color: palette(text); }
            QCheckBox::indicator { width: 13px; height: 13px; border-radius: 3px;
                border: 1px solid palette(mid); background: palette(base); }
            QCheckBox::indicator:checked { image: url(:/buttons/menu-check-%2.svg);
                border-color: %1; }
            QCheckBox::indicator:hover { border-color: %1; }
        )").arg(this->theme->accent.name(), this->theme->isLightTheme() ? "light" : "dark");
        this->filterPanel_->setStyleSheet(style);
        button->setStyleSheet(style);
    }
    this->updateResultCountLabelStyle();
}

void SearchPopup::updateResultCountLabelStyle()
{
    if (this->resultCountLabel_ == nullptr)
    {
        return;
    }

    const auto color =
        this->searchInput_ != nullptr
            ? this->searchInput_->palette().color(QPalette::PlaceholderText)
            : getTheme()->palette.color(QPalette::PlaceholderText);
    this->resultCountLabel_->setStyleSheet(
        QStringLiteral("color: %1; background: transparent;")
            .arg(color.name(QColor::HexRgb)));
}

void SearchPopup::search()
{
    if (this->snapshot_.size() == 0)
    {
        this->snapshot_ = this->buildSnapshot();
    }

    const auto total = this->snapshot_.size();
    auto channel =
        filter(this->searchInput_->text(), this->channelName_, this->snapshot_);
    this->channelView_->setChannel(channel);
    this->updateResultCount(channel->countMessages(), total);
}

void SearchPopup::updateResultCount(size_t matches, size_t total)
{
    if (this->searchInput_->text().trimmed().isEmpty())
    {
        this->resultCountLabel_->setText(QString::number(total));
        this->resultCountLabel_->setAccessibleName(
            uiText(QString("%1 messages in history")).arg(total));
    }
    else
    {
        this->resultCountLabel_->setText(
            QString("%1/%2").arg(matches).arg(total));
        this->resultCountLabel_->setAccessibleName(
            uiText(QString("%1 matching messages out of %2 total"))
                .arg(matches)
                .arg(total));
    }

    this->layoutResultCountLabel();
}

void SearchPopup::layoutResultCountLabel()
{
    if (this->resultCountLabel_ == nullptr || this->searchInput_ == nullptr)
    {
        return;
    }

    const QFontMetrics fm(this->resultCountLabel_->font());
    const int labelWidth =
        fm.horizontalAdvance(this->resultCountLabel_->text());
    const int labelHeight = fm.height();

    constexpr int CLEAR_BUTTON_PADDING = 28;
    this->searchInput_->setTextMargins(
        0, 0, labelWidth + CLEAR_BUTTON_PADDING + 4, 0);
    const int x =
        this->searchInput_->width() - CLEAR_BUTTON_PADDING - labelWidth;
    const int y = (this->searchInput_->height() - labelHeight) / 2;

    this->resultCountLabel_->setGeometry(x, y, labelWidth, labelHeight);
}

std::vector<MessagePtr> SearchPopup::buildSnapshot()
{
    if (this->searchChannels_.length() == 1)
    {
        const auto channelPtr = this->searchChannels_.at(0);
        return channelPtr.get().channel()->getMessageSnapshot();
    }

    auto combinedSnapshot = std::vector<std::shared_ptr<const Message>>{};
    for (auto &channel : this->searchChannels_)
    {
        ChannelView &sharedView = channel.get();

        const FilterSetPtr filterSet = sharedView.getFilterSet();
        std::vector<MessagePtr> snapshot =
            sharedView.channel()->getMessageSnapshot();

        for (const auto &message : snapshot)
        {
            if (filterSet &&
                !filterSet->filter(message, sharedView.underlyingChannel()))
            {
                continue;
            }

            combinedSnapshot.push_back(message);
        }
    }

    // remove any duplicate messages from splits containing the same channel
    deduplicateMessages(combinedSnapshot);

    std::sort(combinedSnapshot.begin(), combinedSnapshot.end(),
              [](MessagePtr &a, MessagePtr &b) {
                  return a->serverReceivedTime < b->serverReceivedTime;
              });

    return combinedSnapshot;
}

void SearchPopup::initLayout()
{
    {
        auto *layout1 = new QVBoxLayout(this);
        auto *filters = new QPushButton(uiText("Filters"), this);
        layout1->setContentsMargins(0, 0, 0, 0);
        layout1->setSpacing(0);

        {
            auto *layout2 = new QHBoxLayout();
            layout2->setContentsMargins(8, 8, 8, 8);
            layout2->setSpacing(8);

            {
                this->searchInput_ = new QLineEdit(this);
                layout2->addWidget(this->searchInput_);

                this->resultCountLabel_ = new QLabel(this->searchInput_);
                this->resultCountLabel_->setAttribute(
                    Qt::WA_TransparentForMouseEvents);
                this->resultCountLabel_->raise();
                this->updateResultCountLabelStyle();

                this->searchInput_->setPlaceholderText(uiText("Type to search"));
                this->searchInput_->setClearButtonEnabled(true);
                this->searchInput_->findChild<QAbstractButton *>()->setIcon(
                    QPixmap(":/buttons/clearSearch.png"));
                QObject::connect(this->searchInput_, &QLineEdit::textChanged,
                                 this, &SearchPopup::search);
                this->searchInput_->installEventFilter(this);
            }

            layout2->addWidget(filters);
            layout1->addLayout(layout2);
        }

        {
            this->channelView_ = new ChannelView(
                this, this->split_, ChannelView::Context::Search,
                getSettings()->scrollbackSplitLimit);

            auto *row = new QHBoxLayout;
            row->setSpacing(0);
            row->addWidget(this->channelView_, 1);
            this->filterPanel_ = new SearchFilterPanel(this, this->searchInput_, filters);
            row->addWidget(this->filterPanel_);
            layout1->addLayout(row, 1);
        }

        this->setLayout(layout1);
    }

    this->searchInput_->setFocus();
}

}  // namespace chatterino
