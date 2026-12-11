#include "widgets/helper/ServiceHealthCard.hpp"
#include "common/UiLanguage.hpp"
#include "widgets/Window.hpp"

#include "widgets/buttons/InitUpdateButton.hpp"
#include "widgets/dialogs/WelcomeDialog.hpp"
#include "widgets/helper/UpdateBanner.hpp"

#include "Application.hpp"
#include "common/Args.hpp"
#include "common/Common.hpp"
#include "common/Modes.hpp"
#include "common/QLogging.hpp"
#include "common/Version.hpp"
#ifdef NOCTIS_PUBLIC_RELAY
#    include "common/network/PublicServerAccess.hpp"
#    include "singletons/Paths.hpp"
#    include "widgets/buttons/SvgButton.hpp"
#    include "widgets/helper/PublicServerNoticeBanner.hpp"
#    include <QDir>
#    include <QPainter>
#endif
#include "controllers/accounts/AccountController.hpp"
#include "controllers/hotkeys/HotkeyController.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "providers/twitch/ModeratorAutoReplies.hpp"
#include "providers/twitch/TwitchIrcServer.hpp"
#include "singletons/Resources.hpp"
#include "singletons/Settings.hpp"
#include "singletons/StreamerMode.hpp"
#include "singletons/Theme.hpp"
#include "singletons/Updates.hpp"
#include "singletons/WindowManager.hpp"
#include "util/RapidJsonSerializeQSize.hpp"
#include "widgets/AccountSwitchPopup.hpp"
// #include "widgets/buttons/InitMoltorinoUpdateButton.hpp"
#include "widgets/buttons/LabelButton.hpp"
#include "widgets/buttons/PixmapButton.hpp"
#include "widgets/buttons/TitlebarButton.hpp"
#include "widgets/dialogs/FeedbackDialog.hpp"
#include "widgets/dialogs/SettingsDialog.hpp"
#include "widgets/dialogs/switcher/QuickSwitcherPopup.hpp"
#include "widgets/dialogs/UpdateDialog.hpp"
#include "widgets/dialogs/WelcomeDialog.hpp"
#include "widgets/dialogs/WhatsNewDialog.hpp"
#include "widgets/helper/NotebookTab.hpp"
#include "widgets/Notebook.hpp"
#include "widgets/splits/ClosedSplits.hpp"
#include "widgets/splits/Split.hpp"
#include "widgets/splits/SplitContainer.hpp"

#ifndef NDEBUG
#    include "providers/twitch/PubSubManager.hpp"
#    include "providers/twitch/PubSubMessages.hpp"
#    include "util/SampleData.hpp"

#    include <rapidjson/document.h>
#endif

#include <QApplication>
#include <QDialog>
#include <QTimer>
#include <QPointer>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QHeaderView>
#include <QMenuBar>
#include <QObject>
#include <QPalette>
#include <QStandardItemModel>
#include <QVBoxLayout>

namespace chatterino {

Window::Window(WindowType type, QWidget *parent)
    : BaseWindow(
          {BaseWindow::EnableCustomFrame, BaseWindow::ClearBuffersOnDpiChange},
          parent)
    , type_(type)
    , notebook_(new SplitNotebook(this))
{
    this->addCustomTitlebarButtons();
    this->addShortcuts();
    this->addLayout();

#ifdef Q_OS_MACOS
    this->addMenuBar();
#endif

    this->bSignals_.emplace_back(
        getApp()->getAccounts()->twitch.currentUserChanged.connect([this] {
            this->onAccountSelected();
        }));
    this->signalHolder_.managedConnect(
        getApp()->getAccounts()->twitch.currentUserNameChanged,
        [this] { this->onAccountSelected(); });
    this->signalHolder_.managedConnect(
        getApp()->getAccounts()->twitch.currentUserDisplayNameChanged,
        [this] { this->onAccountSelected(); });
    this->onAccountSelected();

    if (type == WindowType::Main)
    {
        this->resize(int(600 * this->scale()), int(500 * this->scale()));
        if (!getApp()->getArgs().uiSnapshot && !getApp()->getArgs().dontSaveSettings)
        {
            QTimer::singleShot(1600, this, [this] {
                showNoctisServerIntro(this);
            });
        }
#ifdef Q_OS_LINUX
        if (this->theme->window.background.alpha() != 255)
        {
            this->setAttribute(Qt::WA_TranslucentBackground);
        }
#endif
    }
    else
    {
        auto lastPopup = getSettings()->lastPopupSize.getValue();
        if (lastPopup.isEmpty())
        {
            lastPopup = getSettings()->lastPopupSize.getDefaultValue();
        }
        this->resize(lastPopup.width(), lastPopup.height());
    }

    this->signalHolder_.managedConnect(getApp()->getHotkeys()->onItemsUpdated,
                                       [this]() {
                                           this->clearShortcuts();
                                           this->addShortcuts();
                                       });
    if (type == WindowType::Main || type == WindowType::Popup)
    {
        getSettings()->tabDirection.connect(
            [this](int val) {
                this->notebook_->setTabLocation(NotebookTabLocation(val));
            },
            this->signalHolder_);
    }
}

WindowType Window::getType()
{
    return this->type_;
}

SplitNotebook &Window::getNotebook()
{
    return *this->notebook_;
}

void Window::setPopupID(size_t id)
{
    this->popupID_ = id;
}

std::optional<size_t> Window::popupID() const
{
    return this->popupID_;
}

bool Window::event(QEvent *event)
{
    switch (event->type())
    {
        case QEvent::WindowActivate: {
            getApp()->getWindows()->selectedWindow_ = this;
            break;
        }

        case QEvent::WindowDeactivate: {
            auto *page = this->notebook_->getSelectedPage();

            if (page != nullptr)
            {
                std::vector<Split *> splits = page->getSplits();
                for (Split *split : splits)
                {
                    split->unpause();
                    split->updateLastReadMessage();
                }

                page->hideResizeHandles();
            }
        }
        break;

        default:;
    }

    return BaseWindow::event(event);
}

void Window::closeEvent(QCloseEvent *event)
{
    if (isAppAboutToQuit())
    {
        qCWarning(chatterinoWidget)
            << "Window closeEvent ran when Application is already dead";
        return;
    }

    auto *app = getApp();

    if (this->type_ == WindowType::Main &&
        app->getWindows()->hideMainWindowToTray())
    {
        event->ignore();
        return;
    }

    if (this->type_ == WindowType::Main)
    {
        app->getWindows()->save();
        app->getWindows()->closeAll();
    }
    else
    {
        QRect rect = this->getBounds();
        QSize newSize(rect.width(), rect.height());
        getSettings()->lastPopupSize.setValue(newSize);
    }

    app->getWindows()->selectedWindow_ = nullptr;

    this->closed.invoke();

    if (this->type_ == WindowType::Main)
    {
        // exit() emits aboutToQuit synchronously. Finish the actual close
        // event first, so the OS can hide the main window before any slow
        // network/controller teardown starts. The layout was saved above
        // while the native window was still in its real pre-close state.
        QTimer::singleShot(0, qApp, [] {
            QApplication::exit();
        });
    }
}

void Window::addLayout()
{
    auto *layout = new QVBoxLayout();

    layout->addWidget(this->notebook_);
    this->getLayoutContainer()->setLayout(layout);

    layout->setContentsMargins(0, 0, 0, 0);

    this->notebook_->setAllowUserTabManagement(true);
    this->notebook_->setShowAddButton(true);

#ifdef NOCTIS_PUBLIC_RELAY
    if (this->type_ == WindowType::Main)
    {
        const auto dismissalPath = getApp()->getArgs().dontSaveSettings
            ? QString{}
            : QDir(getApp()->getPaths().miscDirectory)
                .filePath(QStringLiteral("dismissed-server-notice"));
        SvgButton *reopen = nullptr;
        auto *banner = new PublicServerNoticeBanner(
            this->notebook_, dismissalPath, [this](bool available) {
                if (this->serverNoticeButton_)
                    this->serverNoticeButton_->setVisible(available);
                this->notebook_->refresh();
            });
        if (this->hasCustomWindowFrame())
        {
            reopen = this->addTitleBarButton<SvgButton>(
                [banner] { banner->reopen(); },
                SvgButton::Src{.dark = ":/settings/topic-notifications.svg", .light = {}});
        }
        else
        {
            reopen = this->notebook_->addWorkspaceNotificationButton();
            QObject::connect(reopen, &SvgButton::leftClicked, banner,
                             [banner] { banner->reopen(); });
        }
        this->serverNoticeButton_ = reopen;
        reopen->setObjectName("NoctisReopenServerNotice");
        reopen->setAccessibleName(uiText("Show Noctis Server notice"));
        reopen->setToolTip(reopen->accessibleName());
        reopen->hide();
        this->notebook_->setWorkspaceBanner(banner);
        const auto refresh = [banner] { banner->setNotice(noctis::publicServerNotice()); };
        noctis::watchPublicServerNotice(banner, refresh);
        refresh();
    }
#endif
}

void Window::addCustomTitlebarButtons()
{
    if (!this->hasCustomWindowFrame())
    {
        return;
    }
    if (this->type_ != WindowType::Main)
    {
        return;
    }

    this->addTitleBarButton<TitleBarButton>(
        [this] {
            getApp()->getWindows()->showSettingsDialog(this);
        },
        TitleBarButtonStyle::Settings);

#ifdef NOCTIS_PUBLIC_RELAY
    auto *feedback = this->addTitleBarButton<PixmapButton>([this] {
        showFeedbackDialog(this);
    });
    feedback->setObjectName("NoctisFeedbackButton");
    feedback->setAccessibleName(uiText("Feedback"));
    feedback->setToolTip(uiText("Feedback"));
    QPixmap feedbackIcon(48, 48);
    feedbackIcon.fill(Qt::transparent);
    {
        QPainter painter(&feedbackIcon);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(QColor(144, 128, 202), 3.4, Qt::SolidLine,
                           Qt::RoundCap, Qt::RoundJoin));
        painter.drawRoundedRect(QRectF(8, 9, 32, 24), 6, 6);
        painter.drawLine(QPointF(17, 34), QPointF(13, 39));
        painter.drawLine(QPointF(18, 19), QPointF(30, 19));
        painter.drawLine(QPointF(18, 24), QPointF(26, 24));
    }
    feedback->setPixmap(feedbackIcon);
    const auto refreshFeedback = [this, feedback] {
        const auto account = getApp()->getAccounts()->twitch.getCurrent();
        feedback->setVisible(account && !account->isAnon());
        if (auto *dialog = this->findChild<QDialog *>("NoctisFeedbackDialog",
                                                      Qt::FindDirectChildrenOnly))
            dialog->close();
    };
    this->bSignals_.emplace_back(
        getApp()->getAccounts()->twitch.currentUserChanged.connect(refreshFeedback));
    refreshFeedback();
#endif

    // shown only while a newer Chatterino Noctis is out
    auto *update = this->addTitleBarButton<PixmapButton>([] {});
    initUpdateButton(*update, [] {}, this->signalHolder_);
#ifdef NOCTIS_PUBLIC_RELAY
    auto *serverAccess = this->addTitleBarButton<PixmapButton>([this] {
        showNoctisServerAccess(this);
    });
    serverAccess->setObjectName("NoctisServerAccessButton");
    serverAccess->setAccessibleName(uiText("Noctis Server"));
    QPixmap serverPixmap(48, 48);
    serverPixmap.fill(Qt::transparent);
    {
        QPainter painter(&serverPixmap);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(101, 87, 139));
        painter.drawRoundedRect(QRectF(2, 2, 44, 44), 10, 10);
        painter.setPen(QPen(QColor(227, 222, 243), 2.8));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(QRectF(11, 12, 26, 10), 3, 3);
        painter.drawRoundedRect(QRectF(11, 26, 26, 10), 3, 3);
        painter.drawPoint(QPointF(17, 17));
        painter.drawPoint(QPointF(17, 31));
    }
    serverAccess->setPixmap(serverPixmap);
    const auto refreshServerAccess = [serverAccess] {
        const auto show = noctis::shouldShowPublicServerPrompt() &&
                          !noctis::publicServerCredential().has_value();
        if (serverAccess->isHidden() == show)
            serverAccess->setVisible(show);
        const auto status = noctis::publicServerStatus();
        if (serverAccess->toolTip() != status)
            serverAccess->setToolTip(status);
    };
    auto *serverAccessTimer = new QTimer(serverAccess);
    QObject::connect(serverAccessTimer, &QTimer::timeout, serverAccess,
                     refreshServerAccess);
    serverAccessTimer->start(1000);
    refreshServerAccess();
#endif
    initUpdateBanner(this, this->signalHolder_);
    if (!getApp()->getArgs().uiSnapshot && !getApp()->getArgs().dontSaveSettings)
    {
        QTimer::singleShot(1200, this, [this] {
            // before "Getting started": it tells an update from a new copy
            showWhatsNewIfUpdated(this);
            showWelcomeDialogIfNew(this);
#ifdef NOCTIS_PUBLIC_RELAY
            QTimer::singleShot(600, this, [this] { showFeedbackIntroIfNew(this); });
#endif
        });
    }

    this->userLabel_ = this->addTitleBarLabel([this] {
        getApp()->getWindows()->showAccountSelectPopup(
            this->userLabel_->mapToGlobal(
                this->userLabel_->rect().bottomLeft()));
    });

    auto &moderator = ModeratorAutoReplies::instance();
    auto *autoReplies = this->addTitleBarLabel([this] {
        ModeratorAutoReplies::instance().open(this);
    });
    autoReplies->setText(uiText("Auto-replies"));
    autoReplies->setAccessibleName(autoReplies->text());
    autoReplies->setObjectName("ModeratorAutoRepliesButton");
    autoReplies->setVisible(moderator.hasChannelAccess());
    this->signalHolder_.managedConnect(moderator.changed, [this, autoReplies] {
        autoReplies->setVisible(ModeratorAutoReplies::instance().hasChannelAccess());
    });

    auto *health = this->addTitleBarButton<PixmapButton>([] {});
    auto *healthCard = new ServiceHealthCard(health);
    QObject::connect(health, &Button::leftClicked, healthCard, &ServiceHealthCard::open);
    this->signalHolder_.managedConnect(servicehealth::changed, [healthCard] { healthCard->refresh(); });

    this->streamerModeTitlebarIcon_ =
        this->addTitleBarButton<PixmapButton>([this] {
            getApp()->getWindows()->showSettingsDialog(
                this, SettingsDialogPreference::StreamerMode);
        });
    QObject::connect(getApp()->getStreamerMode(), &IStreamerMode::changed, this,
                     &Window::updateStreamerModeIcon);

    this->updateStreamerModeIcon();
}

void Window::updateStreamerModeIcon()
{
    if (this->streamerModeTitlebarIcon_ == nullptr)
    {
        return;
    }
#ifdef Q_OS_WIN
    assert(this->getType() == WindowType::Main);
    if (getTheme()->isLightTheme())
    {
        this->streamerModeTitlebarIcon_->setPixmap(
            getResources().buttons.streamerModeEnabledLight);
    }
    else
    {
        this->streamerModeTitlebarIcon_->setPixmap(
            getResources().buttons.streamerModeEnabledDark);
    }
    this->streamerModeTitlebarIcon_->setVisible(
        getApp()->getStreamerMode()->isEnabled());
#else

    assert(false &&
           "Streamer mode TitleBar icon should not exist on non-Windows OSes");

#endif
}

void Window::themeChangedEvent()
{
    this->updateStreamerModeIcon();
    BaseWindow::themeChangedEvent();
}

void Window::addDebugStuff(HotkeyController::HotkeyMap &actions)
{
#ifndef NDEBUG
    actions.emplace("addMiscMessage", [=](std::vector<QString>) -> QString {
        const auto &messages = getSampleMiscMessages();
        static int index = 0;
        const auto &msg = messages[index++ % messages.size()];
        getApp()->getTwitch()->addFakeMessage(msg);
        return "";
    });

    actions.emplace("addCheerMessage", [=](std::vector<QString>) -> QString {
        const auto &messages = getSampleCheerMessages();
        static int index = 0;
        const auto &msg = messages[index++ % messages.size()];
        getApp()->getTwitch()->addFakeMessage(msg);
        return "";
    });

    actions.emplace("addLinkMessage", [=](std::vector<QString>) -> QString {
        const auto &messages = getSampleLinkMessages();
        static int index = 0;
        const auto &msg = messages[index++ % messages.size()];
        getApp()->getTwitch()->addFakeMessage(msg);
        return "";
    });

    actions.emplace("addRewardMessage", [=](std::vector<QString>) -> QString {
        rapidjson::Document doc;
        static bool alt = true;
        if (alt)
        {
            auto oMessage =
                parsePubSubBaseMessage(getSampleChannelRewardMessage());
            auto oInnerMessage =
                oMessage->toInner<PubSubMessageMessage>()
                    ->toInner<PubSubCommunityPointsChannelV1Message>();

            getApp()->getTwitch()->addFakeMessage(
                getSampleChannelRewardIRCMessage());
            getApp()->getTwitchPubSub()->pointReward.redeemed.invoke(
                oInnerMessage->data.value("redemption").toObject());
            alt = !alt;
        }
        else
        {
            auto oMessage =
                parsePubSubBaseMessage(getSampleChannelRewardMessage2());
            auto oInnerMessage =
                oMessage->toInner<PubSubMessageMessage>()
                    ->toInner<PubSubCommunityPointsChannelV1Message>();
            getApp()->getTwitchPubSub()->pointReward.redeemed.invoke(
                oInnerMessage->data.value("redemption").toObject());
            alt = !alt;
        }
        return "";
    });

    actions.emplace("addEmoteMessage", [=](std::vector<QString>) -> QString {
        const auto &messages = getSampleEmoteTestMessages();
        static int index = 0;
        const auto &msg = messages[index++ % messages.size()];
        getApp()->getTwitch()->addFakeMessage(msg);
        return "";
    });

    actions.emplace("addSubMessage", [=](std::vector<QString>) -> QString {
        const auto &messages = getSampleSubMessages();
        static int index = 0;
        const auto &msg = messages[index++ % messages.size()];
        getApp()->getTwitch()->addFakeMessage(msg);
        return "";
    });
#endif
}

void Window::addShortcuts()
{
    HotkeyController::HotkeyMap actions{
        {"openSettings",
         [this](std::vector<QString>) -> QString {
             SettingsDialog::showDialog(this);
             return "";
         }},
        {"openAccountSelector",
         [](const std::vector<QString> &) -> QString {
             getApp()->getWindows()->showAccountSelectPopup({0, 0});
             return "";
         }},
        {"newSplit",
         [this](std::vector<QString>) -> QString {
             this->notebook_->getOrAddSelectedPage()->appendNewSplit(true);
             return "";
         }},
        {"openTab",
         [this](std::vector<QString> arguments) -> QString {
             if (arguments.size() == 0)
             {
                 qCWarning(chatterinoHotkeys)
                     << "openTab shortcut called without arguments. "
                        "Takes only "
                        "one argument: tab specifier";
                 return "openTab shortcut called without arguments. "
                        "Takes only "
                        "one argument: tab specifier";
             }
             auto target = arguments.at(0);
             if (target == "last")
             {
                 this->notebook_->selectLastTab();
             }
             else if (target == "next")
             {
                 this->notebook_->selectNextTab();
             }
             else if (target == "previous")
             {
                 this->notebook_->selectPreviousTab();
             }
             else
             {
                 bool ok;
                 int result = target.toInt(&ok);
                 if (ok)
                 {
                     this->notebook_->selectVisibleIndex(result);
                 }
                 else
                 {
                     qCWarning(chatterinoHotkeys)
                         << "Invalid argument for openTab shortcut";
                     return QString("Invalid argument for openTab "
                                    "shortcut: \"%1\". Use \"last\", "
                                    "\"next\", \"previous\" or an integer.")
                         .arg(target);
                 }
             }
             return "";
         }},
        {"selectTabHistoryBack",
         [this](const std::vector<QString> &) -> QString {
             this->notebook_->selectHistoryBack(true);
             return "";
         }},
        {"selectTabHistoryForward",
         [this](const std::vector<QString> &) -> QString {
             this->notebook_->selectHistoryForward(true);
             return "";
         }},
        {"popup",
         [this](std::vector<QString> arguments) -> QString {
             if (arguments.size() == 0)
             {
                 return "popup action called without arguments. Takes only "
                        "one: \"split\" or \"window\".";
             }
             if (arguments.at(0) == "split")
             {
                 if (auto *page = dynamic_cast<SplitContainer *>(
                         this->notebook_->getSelectedPage()))
                 {
                     if (auto *split = page->getSelectedSplit())
                     {
                         split->popup();
                     }
                 }
             }
             else if (arguments.at(0) == "window")
             {
                 if (auto *page = dynamic_cast<SplitContainer *>(
                         this->notebook_->getSelectedPage()))
                 {
                     page->popup();
                 }
             }
             else
             {
                 return R"(Invalid popup target. Use "split" or "window".)";
             }
             return "";
         }},
        {"zoom",
         [](std::vector<QString> arguments) -> QString {
             if (arguments.size() == 0)
             {
                 qCWarning(chatterinoHotkeys)
                     << "zoom shortcut called without arguments. Takes "
                        "only "
                        "one argument: \"in\", \"out\", or \"reset\"";
                 return "zoom shortcut called without arguments. Takes "
                        "only "
                        "one argument: \"in\", \"out\", or \"reset\"";
             }
             auto change = 0.0f;
             auto direction = arguments.at(0);
             if (direction == "reset")
             {
                 getSettings()->uiScale.setValue(1);
                 return "";
             }

             if (direction == "in")
             {
                 change = 0.1f;
             }
             else if (direction == "out")
             {
                 change = -0.1f;
             }
             else
             {
                 qCWarning(chatterinoHotkeys)
                     << "Invalid zoom direction, use \"in\", \"out\", or "
                        "\"reset\"";
                 return "Invalid zoom direction, use \"in\", \"out\", or "
                        "\"reset\"";
             }
             getSettings()->setClampedUiScale(
                 getSettings()->getClampedUiScale() + change);
             return "";
         }},
        {"newTab",
         [this](std::vector<QString>) -> QString {
             this->notebook_->addPage(true);
             return "";
         }},
        {"removeTab",
         [this](std::vector<QString>) -> QString {
             this->notebook_->removeCurrentPage();
             return "";
         }},
        {"reopenSplit",
         [this](std::vector<QString>) -> QString {
             if (ClosedSplits::empty())
             {
                 return "";
             }
             ClosedSplits::SplitInfo si = ClosedSplits::pop();
             SplitContainer *splitContainer{nullptr};
             if (si.tab)
             {
                 splitContainer = dynamic_cast<SplitContainer *>(si.tab->page);
             }
             if (!splitContainer)
             {
                 splitContainer = this->notebook_->getOrAddSelectedPage();
             }
             Split *split = new Split(splitContainer);
             split->setChannel(
                 getApp()->getTwitch()->getOrAddChannel(si.channelName));
             split->setFilters(si.filters);
             splitContainer->insertSplit(split);
             if (auto *actualContainer =
                     dynamic_cast<SplitContainer *>(split->parentWidget()))
             {
                 splitContainer = actualContainer;
             }
             splitContainer->setSelected(split);
             this->notebook_->select(splitContainer);
             return "";
         }},
        {"toggleLocalR9K",
         [](std::vector<QString>) -> QString {
             getSettings()->hideSimilar.setValue(false);
             getSettings()->similarityEnabled.setValue(!getSettings()->similarityEnabled);
             return "";
         }},
        {"openQuickSwitcher",
         [this](std::vector<QString>) -> QString {
             auto *quickSwitcher = new QuickSwitcherPopup(this);
             quickSwitcher->show();
             return "";
         }},
        {"quit",
         [](std::vector<QString>) -> QString {
             QApplication::exit();
             return "";
         }},
        {"moveTab",
         [this](std::vector<QString> arguments) -> QString {
             if (arguments.size() == 0)
             {
                 qCWarning(chatterinoHotkeys)
                     << "moveTab shortcut called without arguments. "
                        "Takes only one argument: new index (number, "
                        "\"next\" "
                        "or \"previous\")";
                 return "moveTab shortcut called without arguments. "
                        "Takes only one argument: new index (number, "
                        "\"next\" "
                        "or \"previous\")";
             }
             int newIndex = -1;
             bool indexIsGenerated = false;

             auto target = arguments.at(0);
             qCDebug(chatterinoHotkeys) << target;
             if (target == "next")
             {
                 newIndex = this->notebook_->getSelectedIndex() + 1;
                 indexIsGenerated = true;
             }
             else if (target == "previous")
             {
                 newIndex = this->notebook_->getSelectedIndex() - 1;
                 indexIsGenerated = true;
             }
             else
             {
                 bool ok;
                 int result = target.toInt(&ok);
                 if (!ok)
                 {
                     qCWarning(chatterinoHotkeys)
                         << "Invalid argument for moveTab shortcut";
                     return QString("Invalid argument for moveTab shortcut: "
                                    "%1. Use \"next\" or \"previous\" or an "
                                    "integer.")
                         .arg(target);
                 }
                 newIndex = result;
             }
             if (newIndex >= this->notebook_->getPageCount() || 0 > newIndex)
             {
                 if (indexIsGenerated)
                 {
                     return "";
                 }
                 qCWarning(chatterinoHotkeys)
                     << "Invalid index for moveTab shortcut:" << newIndex;
                 return QString("Invalid index for moveTab shortcut: %1.")
                     .arg(newIndex);
             }
             this->notebook_->rearrangePage(this->notebook_->getSelectedPage(),
                                            newIndex);
             return "";
         }},
        {"setStreamerMode",
         [](std::vector<QString> arguments) -> QString {
             auto mode = 2;
             if (arguments.size() != 0)
             {
                 auto arg = arguments.at(0);
                 if (arg == "off")
                 {
                     mode = 0;
                 }
                 else if (arg == "on")
                 {
                     mode = 1;
                 }
                 else if (arg == "toggle")
                 {
                     mode = 2;
                 }
                 else if (arg == "auto")
                 {
                     mode = 3;
                 }
                 else
                 {
                     qCWarning(chatterinoHotkeys)
                         << "Invalid argument for setStreamerMode hotkey: "
                         << arg;
                     return uiText(QString("Invalid argument for setStreamerMode "
                                    "hotkey: %1. Use \"on\", \"off\", "
                                    "\"toggle\" or \"auto\"."))
                         .arg(arg);
                 }
             }

             if (mode == 0)
             {
                 getSettings()->enableStreamerMode.setValue(
                     StreamerModeSetting::Disabled);
             }
             else if (mode == 1)
             {
                 getSettings()->enableStreamerMode.setValue(
                     StreamerModeSetting::Enabled);
             }
             else if (mode == 2)
             {
                 if (getApp()->getStreamerMode()->isEnabled())
                 {
                     getSettings()->enableStreamerMode.setValue(
                         StreamerModeSetting::Disabled);
                 }
                 else
                 {
                     getSettings()->enableStreamerMode.setValue(
                         StreamerModeSetting::Enabled);
                 }
             }
             else if (mode == 3)
             {
                 getSettings()->enableStreamerMode.setValue(
                     StreamerModeSetting::DetectStreamingSoftware);
             }
             return "";
         }},
        {"setTabVisibility",
         [this](std::vector<QString> arguments) -> QString {
             QString arg = arguments.empty() ? "toggle" : arguments.front();

             if (arg == "off")
             {
                 this->notebook_->hideAllTabsAction->trigger();
             }
             else if (arg == "on")
             {
                 this->notebook_->showAllTabsAction->trigger();
             }
             else if (arg == "toggle")
             {
                 this->notebook_->toggleTabVisibility();
             }
             else if (arg == "liveOnly")
             {
                 this->notebook_->onlyShowLiveTabsAction->trigger();
             }
             else if (arg == "toggleLiveOnly")
             {
                 return "toggleLiveOnly is no longer a valid argument for "
                        "setTabVisibility";
             }
             else
             {
                 qCWarning(chatterinoHotkeys)
                     << "Invalid argument for setTabVisibility hotkey: " << arg;
                 return QString("Invalid argument for setTabVisibility hotkey: "
                                "%1. Use \"on\", \"off\", \"toggle\", or "
                                "\"liveOnly\".")
                     .arg(arg);
             }

             return "";
         }},
    };

    this->addDebugStuff(actions);

    this->shortcuts_ = getApp()->getHotkeys()->shortcutsForCategory(
        HotkeyCategory::Window, actions, this);
}

void Window::addMenuBar()
{
    QMenuBar *mainMenu = new QMenuBar();
    mainMenu->setNativeMenuBar(true);

    QMenu *menu = mainMenu->addMenu(QString());

    QAction *about = menu->addAction(QString());
    about->setMenuRole(QAction::AboutRole);
    connect(about, &QAction::triggered, this, [this] {
        SettingsDialog::showDialog(this, SettingsDialogPreference::About);
    });

    QAction *prefs = menu->addAction(QString());
    prefs->setMenuRole(QAction::PreferencesRole);
    connect(prefs, &QAction::triggered, this, [this] {
        SettingsDialog::showDialog(this);
    });

    QMenu *windowMenu = mainMenu->addMenu(uiText(QString("Window")));

    QAction *minimizeWindow = windowMenu->addAction(uiText(QString("Minimize")));
    minimizeWindow->setShortcuts({QKeySequence("Meta+M")});
    connect(minimizeWindow, &QAction::triggered, this, [this] {
        this->setWindowState(Qt::WindowMinimized);
    });

    QAction *nextTab = windowMenu->addAction(uiText(QString("Select next tab")));
    nextTab->setShortcuts({QKeySequence("Meta+Tab")});
    connect(nextTab, &QAction::triggered, this, [this] {
        this->notebook_->selectNextTab();
    });

    QAction *prevTab = windowMenu->addAction(uiText(QString("Select previous tab")));
    prevTab->setShortcuts({QKeySequence("Meta+Shift+Tab")});
    connect(prevTab, &QAction::triggered, this, [this] {
        this->notebook_->selectPreviousTab();
    });

    QMenu *helpMenu = mainMenu->addMenu(uiText(QString("Help")));

    QAction *helpWiki = helpMenu->addAction(uiText(QString("Chatterino Wiki")));
    connect(helpWiki, &QAction::triggered, this, []() {
        QDesktopServices::openUrl(QUrl(LINK_CHATTERINO_WIKI.toString()));
    });

    QAction *helpGithub = helpMenu->addAction(uiText(QString("Chatterino GitHub")));
    connect(helpGithub, &QAction::triggered, this, []() {
        QDesktopServices::openUrl(QUrl(LINK_CHATTERINO_SOURCE.toString()));
    });

    QAction *helpDiscord = helpMenu->addAction(uiText(QString("Chatterino Discord")));
    connect(helpDiscord, &QAction::triggered, this, []() {
        QDesktopServices::openUrl(QUrl(LINK_CHATTERINO_DISCORD.toString()));
    });
}

void Window::onAccountSelected()
{
    auto user = getApp()->getAccounts()->twitch.getCurrent();

    QString windowTitle = Version::instance().fullVersion();

#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
    if (user->isAnon())
    {
        windowTitle += " - not logged in";
    }
    else
    {
        windowTitle += " - " + user->getDisplayName();
    }
#endif

    if (getApp()->getArgs().safeMode)
    {
        windowTitle += " (safe mode)";
    }

    this->setWindowTitle(windowTitle);

    if (this->userLabel_)
    {
        if (user->isAnon())
        {
            this->userLabel_->setText(uiText("anonymous"));
        }
        else
        {
            this->userLabel_->setText(user->getDisplayName());
        }
    }
}

}  // namespace chatterino
