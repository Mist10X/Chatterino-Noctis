// SPDX-License-Identifier: MIT
#pragma once

#include "Application.hpp"
#include "PublicLogsChecks.hpp"
#include "common/UiLanguage.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "providers/twitch/api/Helix.hpp"
#include "singletons/Paths.hpp"
#include "widgets/dialogs/FeedbackDialog.hpp"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>

namespace chatterino {

namespace {

class FeedbackReceiver
{
public:
    QTcpServer server;
    QByteArray status = "201 Created";
    int submissions = 0;
    bool valid = true;
    QByteArray payload;

    bool start()
    {
        QObject::connect(&server, &QTcpServer::newConnection, &server, [this] {
            while (auto *socket = server.nextPendingConnection())
            {
                QObject::connect(socket, &QTcpSocket::disconnected, socket,
                                 &QObject::deleteLater);
                QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket] {
                    const auto bytes = socket->peek(socket->bytesAvailable());
                    const auto end = bytes.indexOf("\r\n\r\n");
                    if (end < 0)
                        return;
                    const auto header = bytes.first(end).toLower();
                    qint64 length = -1;
                    for (const auto &line : header.split('\n'))
                        if (line.startsWith("content-length:"))
                            length = line.mid(15).trimmed().toLongLong();
                    if (length < 0 || bytes.size() - end - 4 < length)
                        return;
                    const auto body = socket->read(end + 4 + length).sliced(end + 4);
                    const auto data = QJsonDocument::fromJson(body).object();
                    auto headers = header.split('\n');
                    for (auto &line : headers)
                        line = line.trimmed();
                    valid &= header.startsWith("post /v1/feedback http/1.") &&
                             headers.contains("x-noctis-client: fixture-client") &&
                             headers.contains("x-noctis-key: fixture-key") &&
                             headers.contains("x-noctis-twitch: 730501") &&
                             !header.contains("\nauthorization:") &&
                             !header.contains("\nx-noctis-preview-key:") &&
                             data.size() == 7 && !data.contains("login") &&
                             data.value("user_id").toString() == u"730501" &&
                             data.value("description").toString() == u"existing draftordinary text" &&
                             data.value("request_id").toString().size() == 36 &&
                             !data.value("image").toString().isEmpty() &&
                             (payload.isEmpty() || payload == body);
                    payload = body;
                    ++submissions;
                    const QByteArray response = status.startsWith("201") ? "{\"id\":42}" : "{}";
                    socket->write("HTTP/1.1 " + status +
                                  "\r\nConnection: close\r\nContent-Type: application/json\r\nContent-Length: " +
                                  QByteArray::number(response.size()) + "\r\n\r\n" + response);
                    socket->disconnectFromHost();
                });
            }
        });
        return server.listen(QHostAddress::LocalHost, 0);
    }
};

}  // namespace

inline int runFeedbackChecks(const QString &reportPath, const QString &screenshot)
{
    QJsonArray checks;
    bool ok = true;
    const auto check = [&](QString name, bool pass) {
        ok &= pass;
        checks.append(QJsonObject{{"name", std::move(name)}, {"ok", pass}});
    };
    const auto finish = [&] {
        QFile report(reportPath);
        if (!reportPath.isEmpty() && report.open(QIODevice::WriteOnly))
            report.write(QJsonDocument(checks).toJson());
        return ok ? 0 : 48;
    };

    QWidget host;
    host.resize(640, 480);
    host.show();
    showFeedbackDialog(&host);
    check("anonymous account cannot open the form",
          !host.findChild<QDialog *>("NoctisFeedbackDialog"));
    QFile priorPilotMarker(QDir(getApp()->getPaths().miscDirectory)
                               .filePath("noctis-feedback-intro-v1"));
    check("profile has already seen the pilot invitation",
          priorPilotMarker.open(QIODevice::WriteOnly) && priorPilotMarker.write("1") == 1);
    priorPilotMarker.close();
    QDialog prior(&host);
    prior.setWindowModality(Qt::WindowModal);
    prior.show();
    showFeedbackIntroIfNew(&host);
    check("intro waits for the current dialog",
          !host.findChild<QDialog *>("NoctisFeedbackIntro"));
    prior.accept();
    QApplication::processEvents();
    auto *intro = host.findChild<QDialog *>("NoctisFeedbackIntro");
    check("public intro appears separately even before Twitch login after the pilot",
          intro && intro->isVisible());
    if (intro)
        intro->accept();
    QApplication::processEvents();
    showFeedbackIntroIfNew(&host);
    QApplication::processEvents();
    auto *repeatIntro = host.findChild<QDialog *>("NoctisFeedbackIntro");
    check("intro is not shown again in this profile", !repeatIntro || !repeatIntro->isVisible());

    Helix::initialize();
    auto &accounts = getApp()->getAccounts()->twitch;
    accounts.accounts.append(std::make_shared<TwitchAccount>(
        "feedback_fixture", "", "", "730501"));
    accounts.accounts.append(std::make_shared<TwitchAccount>(
        "other_feedback_fixture", "", "", "730502"));
    accounts.load();
    accounts.currentUsername = "feedback_fixture";
    showFeedbackDialog(&host);
    auto *dialog = host.findChild<QDialog *>("NoctisFeedbackDialog");
    check("logged-in account opens the form", dialog && dialog->isVisible());
    if (!dialog)
        return finish();
    auto *kind = dialog->findChild<QComboBox *>("feedbackKind");
    auto *description = dialog->findChild<QPlainTextEdit *>("feedbackDescription");
    auto *thumbnail = dialog->findChild<QPushButton *>("feedbackThumbnail");
    auto *remove = dialog->findChild<QPushButton *>("feedbackRemove");
    auto *send = dialog->findChild<QPushButton *>("feedbackSend");
    auto *status = dialog->findChild<QLabel *>("feedbackStatus");
    check("feedback controls exist", kind && description && thumbnail && remove && send && status);
    if (!kind || !description || !thumbnail || !remove || !send || !status)
        return finish();
    check("Russian category reads Баг", kind->itemText(0) == QStringLiteral("Баг"));
    kind->setFocus();
    QApplication::processEvents();
    const auto bugHint = description->viewport()->grab().toImage();
    kind->setCurrentIndex(1);
    QApplication::processEvents();
    check("hint repaints while focus stays on the category",
          !description->hasFocus() && description->placeholderText().contains(u"добавить") &&
              bugHint != description->viewport()->grab().toImage());
    description->setPlainText("existing draft");
    kind->setCurrentIndex(2);
    check("type selection preserves a draft", description->toPlainText() == u"existing draft");

    QTemporaryDir directory;
    const auto path = QDir(directory.path()).filePath("copied screenshot.png");
    QImage image(320, 180, QImage::Format_RGB32);
    image.fill(Qt::magenta);
    check("fixture image saved", directory.isValid() && image.save(path));
    QApplication::clipboard()->setImage(image);
    description->paste();
    check("clipboard bitmap attaches without editing the report",
          thumbnail->isVisible() && description->toPlainText() == u"existing draft");
    remove->click();
    auto *urls = new QMimeData;
    urls->setUrls({QUrl::fromLocalFile(path)});
    QApplication::clipboard()->setMimeData(urls);
    description->paste();
    check("Explorer file clipboard attaches a local screenshot",
          thumbnail->isVisible() && description->toPlainText() == u"existing draft");
    remove->click();
    QApplication::clipboard()->setText(u'"' + QDir::toNativeSeparators(path) + u'"');
    description->paste();
    check("plain copied screenshot path attaches the image",
          thumbnail->isVisible() && description->toPlainText() == u"existing draft");
    thumbnail->click();
    QApplication::processEvents();
    auto *preview = dialog->findChild<QDialog *>("NoctisFeedbackScreenshotPreview");
    check("thumbnail opens an image preview", preview && preview->isVisible());
    if (preview)
        preview->close();
    QApplication::processEvents();
    check("closing preview leaves the report open", dialog->isVisible());
    QApplication::clipboard()->setText("ordinary text");
    description->moveCursor(QTextCursor::End);
    description->paste();
    check("ordinary text still pastes normally",
          description->toPlainText() == u"existing draftordinary text");
    QApplication::clipboard()->clear();
    if (!screenshot.isEmpty())
        check("fixture screenshot saved", dialog->grab().save(screenshot));

    auto *connection = dialog->findChild<QLabel *>("feedbackConnectionRequired");
    auto *serverAccess = dialog->findChild<QPushButton *>("feedbackServerAccess");
    FeedbackReceiver primary;
    FeedbackReceiver backup;
    if (!primary.start() || !backup.start() || !connection || !serverAccess)
    {
        check("feedback HTTP fixture is listening", false);
        return finish();
    }
    qputenv("NOCTIS_FEEDBACK_FIXTURE_PORT", QByteArray::number(primary.server.serverPort()));
    qputenv("NOCTIS_FEEDBACK_FIXTURE_BACKUP_PORT", QByteArray::number(backup.server.serverPort()));
    const auto waitFor = [&](const QString &message) {
        return publiclogchecks::waitUntil([&] { return status->text() == message; }, 6000);
    };
    const auto draftRetained = [&] {
        return description->toPlainText() == u"existing draftordinary text" &&
               thumbnail->isVisible();
    };
    check("a disconnected account can draft and open Noctis Server access",
          connection->isVisible() && serverAccess->isVisible() && !send->isEnabled() &&
              draftRetained());
    send->click();
    qputenv("NOCTIS_FEEDBACK_FIXTURE_TWITCH_ID", "730502");
    send->click();
    check("a lease belonging to another Twitch account cannot send",
          !send->isEnabled() && primary.submissions == 0 && backup.submissions == 0);
    qputenv("NOCTIS_FEEDBACK_FIXTURE_TWITCH_ID", "730501");
    check("approval enables the existing draft without a browser",
          publiclogchecks::waitUntil([&] { return send->isEnabled(); }, 2500) &&
              !connection->isVisible() && !serverAccess->isVisible() &&
              send->text() == uiText("Send feedback") && draftRetained());

    primary.status = "503 Service Unavailable";
    send->click();
    accounts.currentUsername = "other_feedback_fixture";
    showFeedbackDialog(&host);
    QDialog *other = nullptr;
    for (auto *candidate : host.findChildren<QDialog *>("NoctisFeedbackDialog"))
        if (candidate != dialog)
            other = candidate;
    const auto *otherText = other ? other->findChild<QPlainTextEdit *>("feedbackDescription") : nullptr;
    check("switching accounts isolates the draft and screenshot",
          !dialog->isVisible() && other && other->isVisible() && otherText &&
              otherText->toPlainText().isEmpty());
    check("an inactive draft completes without retrying as another user",
          waitFor(uiText("Could not send feedback. Your draft is still here.")) &&
              primary.submissions == 1 && backup.submissions == 0 && primary.valid);
    accounts.currentUsername = "feedback_fixture";
    showFeedbackDialog(&host);
    check("returning to the original account restores the draft and send button",
          dialog->isVisible() && send->isEnabled() && draftRetained());
    primary.submissions = 0;
    const auto denied =
        uiText("Noctis Server did not allow sending. Your draft is still here.");
    primary.status = "401 Unauthorized";
    send->click();
    check("an expired approval retains the draft and is never retried on backup",
          waitFor(denied) && draftRetained() && primary.submissions == 1 &&
              backup.submissions == 0 && primary.valid);
    primary.status = "403 Forbidden";
    send->click();
    check("a server denial retains the draft and is never retried on backup",
          waitFor(denied) && draftRetained() && primary.submissions == 2 &&
              backup.submissions == 0);
    primary.status = "429 Too Many Requests";
    send->click();
    check("rate limiting retains the draft and is never retried on backup",
          waitFor(uiText("Please wait before trying again.")) && draftRetained() &&
              primary.submissions == 3 && backup.submissions == 0);
    primary.status = "503 Service Unavailable";
    send->click();
    check("backup receives the identical report and bound Noctis headers on failure",
          waitFor(uiText("Feedback sent · #%1").arg(42)) &&
              description->toPlainText().isEmpty() && !thumbnail->isVisible() &&
              primary.submissions == 4 && backup.submissions == 1 &&
              primary.valid && backup.valid && primary.payload == backup.payload);

    dialog->close();
    QApplication::processEvents();
    qunsetenv("NOCTIS_FEEDBACK_FIXTURE_TWITCH_ID");
    qunsetenv("NOCTIS_FEEDBACK_FIXTURE_BACKUP_PORT");
    qunsetenv("NOCTIS_FEEDBACK_FIXTURE_PORT");
    return finish();
}

}  // namespace chatterino
