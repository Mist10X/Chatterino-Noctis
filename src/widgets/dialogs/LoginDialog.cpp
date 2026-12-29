// SPDX-FileCopyrightText: 2017 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "common/UiLanguage.hpp"
#include "widgets/dialogs/LoginDialog.hpp"

#include "Application.hpp"
#include "common/Common.hpp"
#include "common/network/NetworkRequest.hpp"
#include "common/QLogging.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "singletons/Settings.hpp"
#include "util/Clipboard.hpp"
#include "util/Helpers.hpp"
#include "widgets/dialogs/MoltorinoAuthPage.hpp"

#ifdef USEWINSDK
#    include <Windows.h>
#endif

#include <pajlada/settings/setting.hpp>
#include <QClipboard>
#include <QDebug>
#include <QDesktopServices>
#include <QMessageBox>
#include <QRegularExpression>
#include <QUrl>

namespace chatterino {

namespace {

bool logInWithCredentials(QWidget *parent, QString userID,
                          QString username, QString clientID,
                          QString oauthToken)
{
    userID = userID.trimmed();
    username = username.trimmed();
    clientID = clientID.trimmed();
    oauthToken = oauthToken.trimmed();
    QStringList errors;

    if (userID.isEmpty())
    {
        errors.append(uiText("Missing user ID"));
    }
    if (username.isEmpty())
    {
        errors.append(uiText("Missing username"));
    }
    if (clientID.isEmpty())
    {
        errors.append(uiText("Missing Client ID"));
    }
    if (oauthToken.isEmpty())
    {
        errors.append(uiText("Missing OAuth Token"));
    }

    if (errors.length() > 0)
    {
        QMessageBox messageBox(parent);
        messageBox.setWindowTitle(uiText("Invalid account credentials"));
        messageBox.setIcon(QMessageBox::Critical);
        messageBox.setText(errors.join("<br>"));
        messageBox.exec();
        return false;
    }

    static const QRegularExpression uidPattern(QStringLiteral("\\A[1-9][0-9]{0,19}\\z"));
    static const QRegularExpression loginPattern(QStringLiteral("\\A[A-Za-z0-9_]+\\z"));
    auto &accounts = getApp()->getAccounts()->twitch;
    const auto existing = accounts.findUserByUsername(username);
    if (!uidPattern.match(userID).hasMatch() ||
        !loginPattern.match(username).hasMatch() ||
        (existing && existing->getUserId() != userID))
    {
        QMessageBox::warning(parent, uiText("Invalid account credentials"),
            uiText("Could not select the Twitch account. Check the login details and try again."));
        return false;
    }

    std::string basePath = "/accounts/uid" + userID.toStdString();
    pajlada::Settings::Setting<QString>::set(basePath + "/username", username);
    pajlada::Settings::Setting<QString>::set(basePath + "/userID", userID);
    pajlada::Settings::Setting<QString>::set(basePath + "/clientID", clientID);
    pajlada::Settings::Setting<QString>::set(basePath + "/oauthToken",
                                             oauthToken);

    accounts.reloadUsers();
    // An imported selection can already name this account without having
    // valid credentials. Reassigning the same setting emits no signal.
    if (accounts.getCurrent()->isAnon() &&
        accounts.currentUsername.getValue() == username)
        accounts.currentUsername = QString{};
    accounts.currentUsername = username;
    if (accounts.getCurrent()->isAnon() ||
        accounts.getCurrent()->getUserId() != userID)
    {
        QMessageBox::warning(parent, uiText("Invalid account credentials"),
            uiText("Could not select the Twitch account. Check the login details and try again."));
        return false;
    }
    getSettings()->requestSave();
    return true;
}

}  // namespace

BasicLoginWidget::BasicLoginWidget()
{
    const QString logInLink = "https://chatterino.com/client_login";
    this->setLayout(&this->ui_.layout);

    this->ui_.loginButton.setText(uiText("Log in (Opens in browser)"));
    this->ui_.pasteCodeButton.setText(uiText("Paste login info"));
    this->ui_.unableToOpenBrowserHelper.setWindowTitle(
        uiText("Chatterino Noctis - unable to open in browser"));
    this->ui_.unableToOpenBrowserHelper.setWordWrap(true);
    this->ui_.unableToOpenBrowserHelper.hide();
    this->ui_.unableToOpenBrowserHelper.setText(
        uiText(QString("An error occurred while attempting to open <a href=\"%1\">the "
                "log in link (%1)</a> - open it manually in your browser and "
                "proceed from there."))
            .arg(logInLink));
    this->ui_.unableToOpenBrowserHelper.setOpenExternalLinks(true);

    this->ui_.channelPointsHint.setText(
        uiText("The Device login tab enables channel points, pinned messages, and "
        "other mod features. The usual login below is enough for chat."));
    this->ui_.channelPointsHint.setWordWrap(true);
    this->ui_.channelPointsHint.setAlignment(Qt::AlignLeft | Qt::AlignTop);
    this->ui_.layout.addWidget(&this->ui_.channelPointsHint);

    this->ui_.horizontalLayout.addWidget(&this->ui_.loginButton);
    this->ui_.horizontalLayout.addWidget(&this->ui_.pasteCodeButton);

    this->ui_.buttonRowCenter.addStretch(1);
    this->ui_.buttonRowCenter.addLayout(&this->ui_.horizontalLayout);
    this->ui_.buttonRowCenter.addStretch(1);
    this->ui_.layout.addLayout(&this->ui_.buttonRowCenter);

    this->ui_.layout.addWidget(&this->ui_.unableToOpenBrowserHelper);
    this->ui_.layout.addStretch(1);

    connect(&this->ui_.loginButton, &QPushButton::clicked, [this, logInLink]() {
        qCDebug(chatterinoWidget) << "open login in browser";
        if (!QDesktopServices::openUrl(QUrl(logInLink)))
        {
            qCWarning(chatterinoWidget) << "open login in browser failed";
            this->ui_.unableToOpenBrowserHelper.show();
        }
    });

    connect(&this->ui_.pasteCodeButton, &QPushButton::clicked, [this]() {
        const auto clipboard = getClipboardText();
        const QStringList parameters = clipboard.trimmed().split(';');
        QString oauthToken, clientID, username, userID;

        for (const auto &param : parameters)
        {
            const auto eq = param.indexOf('=');
            if (eq <= 0)
            {
                continue;
            }
            const auto key = param.left(eq).trimmed();
            const auto value = param.mid(eq + 1).trimmed();

            if (key == "oauth_token")
            {
                oauthToken = value;
            }
            else if (key == "client_id")
            {
                clientID = value;
            }
            else if (key == "username")
            {
                username = value;
            }
            else if (key == "user_id")
            {
                userID = value;
            }
        }

        if (logInWithCredentials(this, userID, username, clientID, oauthToken))
        {
            if (getClipboardText() == clipboard)
                crossPlatformCopy("");
            this->window()->close();
        }
    });
}

AdvancedLoginWidget::AdvancedLoginWidget()
{
    this->setLayout(&this->ui_.layout);

    this->ui_.instructionsLabel.setText(uiText("1. Fill in your username"
                                        "\n2. Fill in your user ID"
                                        "\n3. Fill in your client ID"
                                        "\n4. Fill in your OAuth token"
                                        "\n5. Press Add user"));
    this->ui_.instructionsLabel.setWordWrap(true);

    this->ui_.layout.addWidget(&this->ui_.instructionsLabel);
    this->ui_.layout.addLayout(&this->ui_.formLayout);
    this->ui_.layout.addLayout(&this->ui_.buttonUpperRow.layout);

    this->refreshButtons();

    this->ui_.formLayout.addRow("Username", &this->ui_.usernameInput);
    this->ui_.formLayout.addRow("User ID", &this->ui_.userIDInput);
    this->ui_.formLayout.addRow("Client ID", &this->ui_.clientIDInput);
    this->ui_.formLayout.addRow("OAuth token", &this->ui_.oauthTokenInput);

    this->ui_.oauthTokenInput.setEchoMode(QLineEdit::Password);

    connect(&this->ui_.userIDInput, &QLineEdit::textChanged, [this]() {
        this->refreshButtons();
    });
    connect(&this->ui_.usernameInput, &QLineEdit::textChanged, [this]() {
        this->refreshButtons();
    });
    connect(&this->ui_.clientIDInput, &QLineEdit::textChanged, [this]() {
        this->refreshButtons();
    });
    connect(&this->ui_.oauthTokenInput, &QLineEdit::textChanged, [this]() {
        this->refreshButtons();
    });

    this->ui_.buttonUpperRow.addUserButton.setText(uiText("Add user"));
    this->ui_.buttonUpperRow.clearFieldsButton.setText(uiText("Clear fields"));

    this->ui_.buttonUpperRow.layout.addWidget(
        &this->ui_.buttonUpperRow.addUserButton);
    this->ui_.buttonUpperRow.layout.addWidget(
        &this->ui_.buttonUpperRow.clearFieldsButton);

    connect(&this->ui_.buttonUpperRow.clearFieldsButton, &QPushButton::clicked,
            [this]() {
                this->ui_.userIDInput.clear();
                this->ui_.usernameInput.clear();
                this->ui_.clientIDInput.clear();
                this->ui_.oauthTokenInput.clear();
            });

    connect(&this->ui_.buttonUpperRow.addUserButton, &QPushButton::clicked,
            [this]() {
                QString userID = this->ui_.userIDInput.text();
                QString username = this->ui_.usernameInput.text();
                QString clientID = this->ui_.clientIDInput.text();
                QString oauthToken = this->ui_.oauthTokenInput.text();

                logInWithCredentials(this, userID, username, clientID,
                                     oauthToken);
            });
}

void AdvancedLoginWidget::refreshButtons()
{
    if (this->ui_.userIDInput.text().isEmpty() ||
        this->ui_.usernameInput.text().isEmpty() ||
        this->ui_.clientIDInput.text().isEmpty() ||
        this->ui_.oauthTokenInput.text().isEmpty())
    {
        this->ui_.buttonUpperRow.addUserButton.setEnabled(false);
    }
    else
    {
        this->ui_.buttonUpperRow.addUserButton.setEnabled(true);
    }
}

LoginDialog::LoginDialog(QWidget *parent)
    : QDialog(parent)
{
    this->setMinimumWidth(300);
    this->setWindowFlags(
        (this->windowFlags() & ~(Qt::WindowContextHelpButtonHint)) |
        Qt::Dialog | Qt::MSWindowsFixedSizeDialogHint);

    this->setWindowTitle(uiText("Add new account"));

    this->setLayout(&this->ui_.mainLayout);
    this->ui_.mainLayout.addWidget(&this->ui_.tabWidget);

    this->ui_.tabWidget.addTab(&this->ui_.basic, uiText("Basic"));
    this->ui_.tabWidget.addTab(createMoltorinoAuthLoginPage(this, [this] {
        this->ui_.tabWidget.setCurrentWidget(&this->ui_.basic);
        this->ui_.basic.ui_.loginButton.setFocus(Qt::OtherFocusReason);
    }), uiText("Device login"));
    this->ui_.tabWidget.addTab(&this->ui_.advanced, uiText("Advanced"));
    this->ui_.tabWidget.addTab(&this->ui_.kick, uiText("Kick"));

    this->ui_.buttonBox.setStandardButtons(QDialogButtonBox::Close);

    QObject::connect(&this->ui_.buttonBox, &QDialogButtonBox::rejected,
                     [this]() {
                         this->close();
                     });

    this->ui_.mainLayout.addWidget(&this->ui_.buttonBox);
}

}  // namespace chatterino
