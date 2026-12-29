// SPDX-FileCopyrightText: 2017 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "common/UiLanguage.hpp"
#include "widgets/dialogs/SettingsDialog.hpp"
#ifdef NOCTIS_PUBLIC_RELAY
#    include "widgets/dialogs/PublicSetup.hpp"
#endif

#include "Application.hpp"
#include "common/Args.hpp"
#include "common/QLogging.hpp"
#include "controllers/commands/CommandController.hpp"
#include "controllers/hotkeys/HotkeyController.hpp"
#include "singletons/Fonts.hpp"
#include "singletons/Settings.hpp"
#include "singletons/Theme.hpp"
#include "util/LayoutCreator.hpp"
#include "widgets/BaseWindow.hpp"
#include "widgets/helper/SettingsDialogTab.hpp"
#include "widgets/helper/UsercardChrome.hpp"
#include "widgets/settingspages/AboutPage.hpp"
#include "widgets/settingspages/AccountsPage.hpp"
#include "widgets/settingspages/CommandPage.hpp"
#include "widgets/settingspages/ExternalToolsPage.hpp"
#include "widgets/settingspages/FiltersPage.hpp"
#include "widgets/settingspages/GeneralPage.hpp"
#include "widgets/settingspages/GeneralPageView.hpp"
#include "widgets/settingspages/HighlightingPage.hpp"
#include "widgets/settingspages/IgnoresPage.hpp"
#include "widgets/settingspages/KeyboardSettingsPage.hpp"
#include "widgets/settingspages/NoctisPage.hpp"
#include "widgets/settingspages/ModerationPage.hpp"
#include "widgets/settingspages/MoltorinoPage.hpp"
#include "widgets/settingspages/NicknamesPage.hpp"
#include "widgets/settingspages/NotificationPage.hpp"
#include "widgets/settingspages/PluginsPage.hpp"
#include "widgets/settingspages/TechnorinoPage.hpp"

#include <QDateTime>
#include <QDebug>
#include <QApplication>
#include <QDialogButtonBox>
#include <QLabel>
#include <QScrollArea>
#include <QScrollBar>
#include <QScreen>
#include <QResizeEvent>
#include <QLineEdit>
#include <QPointer>

#include <algorithm>

using namespace Qt::Literals;

namespace chatterino {

namespace {

/// One topic of the settings: its sections in order. The settings themselves
/// come from the pages' code (see routeSetting()).
struct Topic {
    const char *name;
    const char *icon;
    std::vector<const char *> sections;
    SettingsTabId id = SettingsTabId::None;
};

const std::vector<Topic> &topics()
{
    static const std::vector<Topic> list{
        {"Appearance",
         ":/settings/topic-appearance.svg",
         {"Language and theme", "Window", "Tabs", "Chat header", "Messages",
          "Usernames", "Client detection", "Messages per second", "Overlay"},
         SettingsTabId::General},
        {"Chat",
         ":/settings/topic-chat.svg",
         {"Scrolling", "Mouse", "What to show in chat", "Hidden messages",
          "Unique chat (R9K)", "Mentions and whispers", "Reply threads",
          "Message history", "If I am banned or timed out", "Pinned Messages",
          "Poll and Prediction", "Points and Rewards", "Raids and gifted subs",
          "Chatter list", "Shared chat"},
         SettingsTabId::Noctis},
        {"Chat input",
         ":/settings/topic-input.svg",
         {"Input Box", "Slow mode", "Sending", "Autocompletion", "Commands"}},
        {"Emotes and badges",
         ":/settings/topic-emotes.svg",
         {"Emotes", "Emote providers", "Visible badges", "More badges",
          "7TV paints"}},
        {"User cards",
         ":/settings/topic-usercard.svg",
         {"Usercard", "Buttons and actions"}},
        {"Links and search",
         ":/settings/topic-links.svg",
         {"Link Previews", "Links", "Search"}},
        {"Translation", ":/settings/topic-translation.svg", {"Translation"}},
        {"Streamer Mode", ":/settings/topic-streamer.svg", {"Streamer Mode"}},
        {"Moderation tools", ":/settings/topic-moderation.svg", {"Moderation"}},
        {"Sign-in for extra features",
         ":/settings/topic-login.svg",
         {"Authentication"},
         SettingsTabId::Moltorino},
        {"YouTube and Kick", ":/settings/topic-platforms.svg", {"YouTube", "Kick"}},
        {"Fun", ":/settings/topic-fun.svg", {"Fun"}},
        {"System settings",
         ":/settings/topic-system.svg",
         {"Startup and tray", "Sound", "Connection", "Updates",
          "AppData & Cache", "Experimental"},
         SettingsTabId::Technorino},
    };
    return list;
}

class TopicPage : public SettingsPage
{
public:
    explicit TopicPage(const Topic &topic)
    {
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        this->view_ = GeneralPageView::withSectionPicker(this);
        layout->addWidget(this->view_);
        for (const auto *section : topic.sections)
        {
            this->view_->addTitle(QString::fromUtf8(section));
        }
    }

    GeneralPageView *view() const
    {
        return this->view_;
    }

    bool filterElements(const QString &query) override
    {
        return this->view_->filterElements(query) || query.isEmpty();
    }

private:
    GeneralPageView *view_{};
};

#ifdef NOCTIS_PUBLIC_RELAY
class ServerSettingsPage final : public SettingsPage
{
public:
    ServerSettingsPage()
    {
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        auto *area = new QScrollArea(this);
        area->setFrameShape(QFrame::NoFrame);
        area->setWidgetResizable(true);
        area->setWidget(makePublicSetup(area, SetupView::Settings));
        layout->addWidget(area);
    }

    bool filterElements(const QString &query) override
    {
        // A server action and its prerequisites must always be visible together.
        static const QString keywords = QStringLiteral(
            "сервер noctis server заявка заявки заявку подать запросить доступ подключение "
            "аккаунт регистрация настройки вход участие список пользователей без vpn без впн "
            "7tv 7тв помощь диагностика с чего начать установка модуль mods id "
            "request apply application access permission users list automatic account "
            "history diagnostics getting started connection installation");
        if (query.trimmed().isEmpty())
            return true;
        const auto words = query.simplified().split(u' ');
        return std::ranges::all_of(words, [](const QString &word) {
            return keywords.contains(word, Qt::CaseInsensitive);
        });
    }
};
#endif

QFont settingsFont()
{
    const auto scale = SettingsPage::interfaceScale();
    auto font = getApp()->getFonts()->getFont(FontStyle::ChatMedium, scale);
    font.setWeight(std::max(QFont::Medium, font.weight()));
    return font;
}

QSize openingSize(const QScreen *screen)
{
    // Reserve enough room for the sidebar and the wider settings tables at
    // the initial size. Scale the width with the actual settings typography,
    // not unrestricted chat zoom, and leave user resizing unrestricted.
    const auto fontScale = std::max(1., settingsFont().pointSizeF() / 10.);
    const QSize preferred(qRound(1040 * fontScale), 640);
    if (!screen)
    {
        return preferred;
    }
    // availableGeometry uses logical pixels. Leave room for the native frame.
    return preferred.boundedTo(screen->availableGeometry().size() - QSize(24, 48));
}

QString settingsDialogStyle(const usercardChrome::Palette &c, const QFont &font)
{
    auto family = font.family();
    family.replace('\\', QStringLiteral("\\\\"));
    family.replace('"', QStringLiteral("\\\""));
    const auto typography = QStringLiteral(
        "QWidget#SettingsDialog, QWidget#SettingsDialog QWidget { font-family: \"%1\"; font-size: %2pt; font-weight: %4; }"
        "QWidget#SettingsDialog chatterino--TitleLabel { font-size: %3pt; font-weight: 600; }"
        "QWidget#SettingsDialog QLabel#settingsCaption { font-size: %5pt; font-weight: 700; }")
        .arg(family).arg(font.pointSizeF()).arg(font.pointSizeF() * 1.22)
        .arg(int(font.weight())).arg(font.pointSizeF() * .9);
    return typography + QStringLiteral(R"(
        QWidget#SettingsDialog, QScrollArea#generalSettingsScrollContent,
        QWidget#settingsScrollBody { background: %1; }
        QScrollArea { border: none; }
        QScrollArea#settingsSidebar, QWidget#settingsSidebarViewport, QWidget#tabWidget {
            background: %2; border-radius: 9px;
        }
        QLabel#settingsCaption {
            color: %5; background: transparent; border-bottom: 1px solid %4;
            padding: 10px 8px 5px 12px;
            margin: 3px 8px 3px 4px;
        }
        chatterino--TitleLabel { color: %3; font-weight: 600; padding: 5px 0px 3px; }
        chatterino--SubtitleLabel { color: %5; font-weight: 600; }
        chatterino--DescriptionLabel, QLabel#description, chatterino--NavigationLabel { color: %6; }
        QLabel#settingsWarning { color: %10; }
        QLabel#settingsError { color: palette(bright-text); }
        QLineEdit, QComboBox, QAbstractSpinBox, QPushButton {
            color: %3; background: %7; border: 1px solid %4; border-radius: 6px;
            padding: 3px 7px;
        }
        QComboBox, QAbstractSpinBox { padding-right: 20px; }
        QComboBox::drop-down {
            subcontrol-origin: padding; subcontrol-position: center right;
            width: 20px; border: none; background: transparent;
        }
        QComboBox::down-arrow { image: url(:/buttons/settings-chevron.svg); width: 12px; height: 12px; }
        QComboBox QAbstractItemView {
            color: %3; background: %7; border: 1px solid %4;
            selection-background-color: %8; selection-color: %3; padding: 3px;
        }
        QLineEdit#settingsSearch { padding: 6px 11px; border-radius: 8px; }
        QPushButton:hover, QComboBox:hover { background: %8; }
        QPushButton:pressed { background: %4; }
        QSlider::groove:horizontal { height: 5px; border-radius: 2px; background: %4; }
        QSlider::sub-page:horizontal { background: %5; border-radius: 2px; }
        QSlider::handle:horizontal { background: %3; border: 1px solid %5;
            border-radius: 6px; width: 12px; margin: -4px 0; }
        QSlider::handle:horizontal:hover, QSlider::handle:horizontal:focus { background: %5; }
        QLineEdit:focus, QComboBox:focus, QAbstractSpinBox:focus, QPushButton:focus {
            border-color: %5;
        }
        QDialogButtonBox QPushButton { min-width: 62px; padding: 5px 12px; }
        QPushButton#settingsOk { background: %8; border-color: %5; }
        QPushButton#settingsOk:hover, QPushButton#settingsOk:focus { background: %5; color: %1; }
        QTabWidget::pane { border: 1px solid %4; border-radius: 6px; }
        QTabBar::tab { color: %6; padding: 4px 8px; border-bottom: 2px solid transparent; }
        QTabBar::tab:selected { color: %3; border-bottom-color: %5; }
        QTabBar::tab:hover { background: %8; }
        QHeaderView::section {
            background: %7; color: %3; padding: 3px 5px;
            border: none; border-right: 1px solid %4; border-bottom: 1px solid %4;
        }
        QLineEdit:disabled, QComboBox:disabled, QAbstractSpinBox:disabled,
        QPushButton:disabled { color: %9; }
        QScrollBar:vertical { background: transparent; width: 8px; margin: 2px 0; }
        QScrollBar::handle:vertical { background: %4; border-radius: 4px; min-height: 24px; }
        QScrollBar::handle:vertical:hover { background: %6; }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
        QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }
        QScrollBar:horizontal { background: transparent; height: 8px; margin: 0 2px; }
        QScrollBar::handle:horizontal { background: %4; border-radius: 4px; min-width: 24px; }
        QScrollBar::handle:horizontal:hover { background: %6; }
        QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; }
        QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal { background: transparent; }
    )").arg(c.messages, c.profile, c.foreground, c.border, c.accent, c.muted,
            c.panel, c.cover, c.disabled).arg(
                getTheme()->isLightTheme() ? "#825728" : "#d8ae79");
}

}  // namespace

SettingsDialog::SettingsDialog(QWidget *parent)
    : BaseWindow(
          {
              BaseWindow::Flags::DisableCustomScaling,
              BaseWindow::Flags::Dialog,
              BaseWindow::DisableLayoutSave,
              BaseWindow::BoundsCheckOnShow,
          },
          parent)
{
    this->setObjectName("SettingsDialog");
    this->setWindowTitle(uiText("Chatterino Noctis Settings"));
    this->setWindowRole(u"chatterino.settings"_s);
    // Disable the ? button in the titlebar until we decide to use it
    this->setWindowFlags(this->windowFlags() &
                         ~Qt::WindowContextHelpButtonHint);

    this->resize(openingSize(parent ? parent->screen() : this->screen()));
    this->themeChangedEvent();
    this->initUi();
    this->addTabs();
    this->updateTypography();
    const auto refreshFont = [this] {
        this->themeChangedEvent();
        this->updateTypography();
    };
    this->signalHolder_.managedConnect(getApp()->getFonts()->fontChanged, refreshFont);
    getSettings()->uiScale.connect(refreshFont, this->signalHolder_, false);

    this->addShortcuts();
    this->signalHolder_.managedConnect(getApp()->getHotkeys()->onItemsUpdated,
                                       [this]() {
                                           this->clearShortcuts();
                                           this->addShortcuts();
                                       });
}

void SettingsDialog::addShortcuts()
{
    this->setSearchPlaceholderText();
    HotkeyController::HotkeyMap actions{
        {"search",
         [this](std::vector<QString>) -> QString {
             this->ui_.search->setFocus();
             this->ui_.search->selectAll();
             return "";
         }},
        {"delete", nullptr},
        {"accept", nullptr},
        {"reject", nullptr},
        {"scrollPage", nullptr},
        {"openTab", nullptr},
    };

    this->shortcuts_ = getApp()->getHotkeys()->shortcutsForCategory(
        HotkeyCategory::PopupWindow, actions, this);
}
void SettingsDialog::setSearchPlaceholderText()
{
    QString searchHotkey;
    auto searchSeq = getApp()->getHotkeys()->getDisplaySequence(
        HotkeyCategory::PopupWindow, "search");
    if (!searchSeq.isEmpty())
    {
        searchHotkey =
            "(" + searchSeq.toString(QKeySequence::SequenceFormat::NativeText) +
            ")";
    }
    this->ui_.search->setPlaceholderText(uiText("Find in settings... ") + searchHotkey);
}

void SettingsDialog::initUi()
{
    auto outerBox = LayoutCreator<QWidget>(this->getLayoutContainer())
                        .setLayoutType<QVBoxLayout>()
                        .withoutSpacing();

    outerBox->setContentsMargins(10, 10, 10, 8);
    outerBox->setSpacing(8);

    // TOP
    auto title = outerBox.emplace<PageHeader>();
    auto edit = LayoutCreator<PageHeader>(title.getElement())
                    .setLayoutType<QHBoxLayout>()
                    .withoutMargin()
                    .emplace<QLineEdit>()
                    .assign(&this->ui_.search);
    this->setSearchPlaceholderText();
    edit->setObjectName("settingsSearch");
    title->layout()->setContentsMargins(0, 0, 0, 0);
    edit->setClearButtonEnabled(true);
    edit->findChild<QAbstractButton *>()->setIcon(
        QPixmap(":/buttons/clearSearch.png"));
    this->ui_.search->installEventFilter(this);

    QObject::connect(edit.getElement(), &QLineEdit::textChanged, this,
                     &SettingsDialog::filterElements);

    // CENTER
    auto centerBox =
        outerBox.emplace<QHBoxLayout>().withoutMargin().withoutSpacing();

    centerBox->setSpacing(8);

    // left side (tabs), scrolls when the window is low
    this->ui_.sidebar = new QScrollArea;
    this->ui_.sidebar->setObjectName("settingsSidebar");
    this->ui_.sidebar->viewport()->setObjectName("settingsSidebarViewport");
    this->ui_.sidebar->setWidgetResizable(true);
    this->ui_.sidebar->setFrameShape(QFrame::NoFrame);
    this->ui_.sidebar->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    this->ui_.tabContainerContainer = new QWidget;
    this->ui_.tabContainer = new QVBoxLayout(this->ui_.tabContainerContainer);
    this->ui_.tabContainer->setContentsMargins(0, 0, 0, 0);
    this->ui_.sidebar->setWidget(this->ui_.tabContainerContainer);
    centerBox->addWidget(this->ui_.sidebar);

    // right side (pages)
    centerBox.emplace<QStackedLayout>()
        .assign(&this->ui_.pageStack)
        .withoutMargin();

    this->ui_.pageStack->setContentsMargins(0, 0, 0, 0);

    // BOTTOM
    auto buttons = outerBox.emplace<QDialogButtonBox>(Qt::Horizontal);
    {
        this->ui_.okButton =
            buttons->addButton(uiText("Ok"), QDialogButtonBox::YesRole);
        this->ui_.okButton->setObjectName("settingsOk");
        this->ui_.cancelButton =
            buttons->addButton(uiText("Cancel"), QDialogButtonBox::NoRole);
    }

    buttons->setContentsMargins(0, 0, 0, 0);

    // ---- misc
    this->ui_.tabContainerContainer->setObjectName("tabWidget");
    this->ui_.pageStack->setObjectName("pages");

    QObject::connect(this->ui_.okButton, &QPushButton::clicked, this,
                     &SettingsDialog::onOkClicked);
    QObject::connect(this->ui_.cancelButton, &QPushButton::clicked, this,
                     &SettingsDialog::onCancelClicked);
}

void SettingsDialog::filterElements(const QString &text)
{
    // filter elements and hide pages
    for (auto &&tab : this->tabs_)
    {
        // filterElements returns true if anything on the page matches the search query
        tab->setVisible(tab->page()->filterElements(text) ||
                        tab->name().contains(text, Qt::CaseInsensitive));
    }

    // find next visible page
    if (this->lastSelectedByUser_ && this->lastSelectedByUser_->isVisible())
    {
        this->selectTab(this->lastSelectedByUser_, false);
    }
    else if (!this->selectedTab_->isVisible())
    {
        for (auto &&tab : this->tabs_)
        {
            if (tab->isVisible())
            {
                this->selectTab(tab, false);
                break;
            }
        }
    }

    // a caption shows while any tab under it does
    QWidget *caption = nullptr;
    bool captionHasTabs = false;
    const auto finishCaption = [&] {
        if (caption != nullptr)
        {
            caption->setVisible(captionHasTabs);
        }
    };
    for (int i = 0; i < this->ui_.tabContainer->count(); i++)
    {
        auto *widget = this->ui_.tabContainer->itemAt(i)->widget();
        if (widget == nullptr)
        {
            continue;
        }
        if (std::ranges::find(this->captions_, widget) != this->captions_.end())
        {
            finishCaption();
            caption = widget;
            captionHasTabs = false;
        }
        else
        {
            captionHasTabs |= !widget->isHidden();
        }
    }
    finishCaption();
}

void SettingsDialog::setElementFilter(const QString &query)
{
    this->ui_.search->setText(query);
}

bool SettingsDialog::eventFilter(QObject *object, QEvent *event)
{
    if (object == this->ui_.search && event->type() == QEvent::KeyPress)
    {
        auto *keyEvent = dynamic_cast<QKeyEvent *>(event);
        if (keyEvent == QKeySequence::DeleteStartOfWord &&
            this->ui_.search->selectionLength() > 0)
        {
            this->ui_.search->backspace();
            return true;
        }
    }
    return false;
}

void SettingsDialog::addTabs()
{
    this->ui_.tabContainer->setSpacing(1);
    this->ui_.tabContainer->setContentsMargins(0, 4, 0, 12);

    // The topic pages are built first, then the pages that hold the settings
    // send each of them to its topic and section (see routeSetting()).
    std::vector<std::pair<const Topic *, TopicPage *>> built;
    for (const auto &topic : topics())
    {
        // owned by the dialog from the start: a topic never opened must go
        // away with it (its settings point into the pages below)
        auto *page = new TopicPage(topic);
        page->setParent(this);
        page->hide();
        built.emplace_back(&topic, page);
    }
    SettingsTopics::setActive([&built](const QString &name) -> GeneralPageView * {
        for (const auto &[topic, page] : built)
        {
            if (name == QLatin1String(topic->name))
            {
                return page->view();
            }
        }
        return nullptr;
    });
    for (auto *source : std::initializer_list<SettingsPage *>{
             new GeneralPage, new NoctisPage, new MoltorinoPage,
             new TechnorinoPage})
    {
        source->setParent(this);
        source->hide();
        this->sourcePages_.push_back(source);
    }
    SettingsTopics::setActive({});

    const auto addTopic = [&](const char *name) {
        for (const auto &[topic, page] : built)
        {
            if (qstrcmp(topic->name, name) == 0)
            {
                page->view()->finishTopic();
                this->addTab(
                    [page] {
                        return page;
                    },
                    uiText(QString::fromUtf8(topic->name)),
                    QString::fromUtf8(topic->icon), topic->id);
            }
        }
    };

    // Constructors are wrapped in std::function to remove some strain from first time loading.
    this->addCaption(uiText("Main settings"));
    addTopic("Appearance");
#ifdef NOCTIS_PUBLIC_RELAY
    this->addTab([] { return new ServerSettingsPage; }, uiText("Noctis Server"),
                 ":/settings/topic-server.svg");
#endif
    addTopic("Chat");
    addTopic("Chat input");
    addTopic("Emotes and badges");
    addTopic("User cards");
    addTopic("Links and search");
    addTopic("Translation");
    addTopic("Streamer Mode");

    this->addCaption(uiText("Rules and moderation"));
    addTopic("Moderation tools");
    // clang-format off
    this->addTab([]{return new ModerationPage;},       uiText("Moderation buttons and logs"), ":/settings/topic-modbuttons.svg", SettingsTabId::Moderation);
    this->addTab([]{return new HighlightingPage;},     uiText("Highlights"),     ":/settings/topic-highlights.svg");
    this->addTab([]{return new IgnoresPage;},          uiText("Ignores"),        ":/settings/topic-ignores.svg");
    this->addTab([]{return new FiltersPage;},          uiText("Filters"),        ":/settings/topic-filters.svg");
    this->addTab([]{return new NicknamesPage;},        uiText("Nicknames"),      ":/settings/topic-nicknames.svg");
    this->addTab([]{return new CommandPage;},          uiText("Commands"),       ":/settings/topic-commands.svg");

    this->addCaption(uiText("Accounts and alerts"));
    this->addTab([]{return new AccountsPage;},         uiText("Accounts"),       ":/settings/topic-accounts.svg", SettingsTabId::Accounts);
    addTopic("Sign-in for extra features");
    this->addTab([]{return new NotificationPage;},     uiText("Live Notifications"),  ":/settings/topic-notifications.svg");

    this->addCaption(uiText("More settings"));
    addTopic("YouTube and Kick");
    addTopic("Fun");
    this->addTab([]{return new KeyboardSettingsPage;}, uiText("Hotkeys"),        ":/settings/topic-hotkeys.svg");
    this->addTab([]{return new ExternalToolsPage;},    uiText("External tools"), ":/settings/topic-tools.svg");
#ifdef CHATTERINO_HAVE_PLUGINS
    this->addTab([]{return new PluginsPage;},          uiText("Plugins"),        ":/settings/topic-plugins.svg");
#endif
    addTopic("System settings");
    this->ui_.tabContainer->addStretch(1);
    this->addTab([]{return new AboutPage;},            uiText("About"),          ":/settings/topic-about.svg", SettingsTabId::About, Qt::AlignBottom);
    // clang-format on
}

void SettingsDialog::addCaption(const QString &text)
{
    auto *label = new QLabel(text);
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::NoTextInteraction);
    label->setObjectName("settingsCaption");
    this->ui_.tabContainer->addWidget(label);
    this->captions_.push_back(label);
}

void SettingsDialog::updateTypography()
{
    const auto font = settingsFont();
    this->setFont(font);
    const auto bodyFont = QFontMetrics(font);
    int preferred = 164;
    for (const auto *tab : this->tabs_)
    {
        preferred = std::max(preferred, bodyFont.horizontalAdvance(tab->name()) +
                                         SettingsDialogTab::textInset);
    }
    const int width = std::min(preferred, std::clamp(this->width() / 4, 120, 250));
    this->ui_.tabContainerContainer->setFixedWidth(width);
    this->ui_.sidebar->setFixedWidth(width + 8);
    for (auto *tab : this->tabs_)
    {
        const auto labelHeight = bodyFont.boundingRect(
            QRect(0, 0, width - SettingsDialogTab::textInset, 1000),
            Qt::AlignLeft | Qt::TextWordWrap, tab->name()).height();
        tab->setFixedHeight(std::max(29, labelHeight + 10));
    }
}

void SettingsDialog::addTab(std::function<SettingsPage *()> page,
                            const QString &name, const QString &iconPath,
                            SettingsTabId id, Qt::Alignment alignment)
{
    auto *tab =
        new SettingsDialogTab(this, std::move(page), name, iconPath, id);

    this->ui_.tabContainer->addWidget(tab, 0, alignment);
    this->tabs_.push_back(tab);

    if (this->tabs_.size() == 1)
    {
        this->selectTab(tab);
    }
}

void SettingsDialog::selectTab(SettingsDialogTab *tab, bool byUser)
{
    // add page if it's not been added yet
    [&] {
        for (int i = 0; i < this->ui_.pageStack->count(); i++)
        {
            if (this->ui_.pageStack->itemAt(i)->widget() == tab->page())
            {
                return;
            }
        }

        this->ui_.pageStack->addWidget(tab->page());
    }();

    this->ui_.pageStack->setCurrentWidget(tab->page());

    if (this->selectedTab_ != nullptr)
    {
        this->selectedTab_->setSelected(false);
    }

    tab->setSelected(true);
    this->selectedTab_ = tab;
    this->ui_.sidebar->ensureWidgetVisible(tab);
    if (byUser)
    {
        this->lastSelectedByUser_ = tab;
    }
}

void SettingsDialog::selectTab(SettingsTabId id)
{
    auto *t = this->tab(id);
    assert(t);
    if (!t)
    {
        return;
    }

    this->selectTab(t);
}

SettingsDialogTab *SettingsDialog::tab(SettingsTabId id)
{
    for (auto &&tab : this->tabs_)
    {
        if (tab->id() == id)
        {
            return tab;
        }
    }

    assert(false);
    return nullptr;
}

void SettingsDialog::showDialog(QWidget *parent,
                                SettingsDialogPreference preferredTab)
{
    static QPointer<SettingsDialog> instance;
    if (instance)
    {
        instance->refresh();
    }
    else
    {
        instance = new SettingsDialog(parent);
    }

    // Resets the cancel button.
    getSettings()->saveSnapshot();

    switch (preferredTab)
    {
        case SettingsDialogPreference::Accounts:
            instance->selectTab(SettingsTabId::Accounts);
            break;

        case SettingsDialogPreference::ModerationActions:
            if (auto *tab = instance->tab(SettingsTabId::Moderation))
            {
                instance->selectTab(tab);
                if (auto *page = dynamic_cast<ModerationPage *>(tab->page()))
                {
                    page->selectModerationActions();
                }
            }
            break;

        case SettingsDialogPreference::StreamerMode: {
            instance->selectTab(SettingsTabId::General);
        }
        break;

        case SettingsDialogPreference::About: {
            instance->selectTab(SettingsTabId::About);
        }
        break;

        case SettingsDialogPreference::Moltorino: {
            instance->selectTab(SettingsTabId::Moltorino);
        }
        break;

        default:;
    }

    if (instance->isMinimized())
    {
        instance->setWindowState(
            (instance->windowState() & ~Qt::WindowMinimized) |
            Qt::WindowActive);
    }
    if (instance->width() < 200 || instance->height() < 120)
    {
        instance->resize(openingSize(parent ? parent->screen() : instance->screen()));
    }
    instance->show();
    if (preferredTab == SettingsDialogPreference::StreamerMode)
    {
        // this is needed because each time the settings are opened, the query is reset
        instance->setElementFilter("Streamer Mode");
    }
    instance->activateWindow();
    instance->raise();
    instance->setFocus();
}

void SettingsDialog::saveSnapshot(QWidget *parent, const QString &spec,
                                  const QString &file)
{
    showDialog(parent);
    SettingsDialog *dialog = nullptr;
    for (auto *widget : QApplication::allWidgets())
    {
        if (auto *d = dynamic_cast<SettingsDialog *>(widget))
        {
            dialog = d;
        }
    }
    if (dialog == nullptr)
    {
        return;
    }
    const auto name = spec.section(':', 0, 0);
    const auto scroll = spec.section(':', 1, 1).toInt();
    for (auto *tab : dialog->tabs_)
    {
        if (!name.isEmpty() && tab->name().contains(name, Qt::CaseInsensitive))
        {
            dialog->selectTab(tab);
            break;
        }
    }
    const auto query = spec.section(':', 2);
    if (!query.isEmpty())
    {
        dialog->setElementFilter(query);
    }
    QCoreApplication::processEvents();
    if (scroll > 0)
    {
        if (auto *page = dialog->ui_.pageStack->currentWidget())
        {
            for (auto *area : page->findChildren<QScrollArea *>())
            {
                area->verticalScrollBar()->setValue(scroll);
            }
        }
    }
    QCoreApplication::processEvents();
    dialog->grab().save(file, "PNG");
}

void SettingsDialog::refresh()
{
    // Update tabs that have already been opened. Calling page() here would
    // construct every settings page on repeated opens, which is rough during
    // startup and defeats the lazy loading above.
    for (auto *tab : this->tabs_)
    {
        if (auto *page = tab->createdPage())
        {
            page->onShow();
        }
    }
    for (auto *page : this->sourcePages_)
    {
        page->onShow();
    }
}

void SettingsDialog::themeChangedEvent()
{
    BaseWindow::themeChangedEvent();
    const bool light = this->theme->isLightTheme();
    auto colors = usercardChrome::palette(light);
    if (!light && !surfaces::custom)
    {
        colors.messages = "#101012";
        colors.profile = "#131315";
        colors.panel = "#19191c";
        colors.cover = "#242427";
        colors.border = "#303033";
        colors.foreground = "#dedee0";
        colors.muted = "#aeacb1";
        colors.accent = "#978da8";
    }
    auto palette = this->palette();
    palette.setColor(QPalette::Window, QColor(colors.messages));
    palette.setColor(QPalette::Base, QColor(colors.profile));
    palette.setColor(QPalette::AlternateBase, QColor(colors.panel));
    palette.setColor(QPalette::Button, QColor(colors.panel));
    palette.setColor(QPalette::PlaceholderText, QColor(colors.muted));
    palette.setColor(QPalette::BrightText, QColor(light ? "#9c3545" : "#df949f"));
    for (const auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
    {
        palette.setColor(role, QColor(colors.foreground));
        palette.setColor(QPalette::Disabled, role, QColor(colors.disabled));
    }
    palette.setColor(QPalette::Highlight, QColor(colors.cover));
    palette.setColor(QPalette::HighlightedText, QColor(colors.foreground));
    palette.setColor(QPalette::Link, QColor(colors.accent));
    this->setPalette(palette);
    this->overrideBackgroundColor_ = QColor(colors.messages);
    this->setStyleSheet(settingsDialogStyle(colors, settingsFont()));
}

void SettingsDialog::resizeEvent(QResizeEvent *event)
{
    BaseWindow::resizeEvent(event);
    if (this->ui_.sidebar && event->size().width() != event->oldSize().width())
    {
        this->updateTypography();
    }
}

void SettingsDialog::showEvent(QShowEvent *e)
{
    this->ui_.search->setText("");
    BaseWindow::showEvent(e);
}

///// Widget creation helpers
void SettingsDialog::onOkClicked()
{
    if (!getApp()->getArgs().dontSaveSettings)
    {
        getApp()->getCommands()->save();
    }

    getSettings()->requestSave();

    this->close();
}

void SettingsDialog::onCancelClicked()
{
    getSettings()->restoreSnapshot();

    this->close();
}

}  // namespace chatterino
