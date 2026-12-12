// SPDX-License-Identifier: MIT
#include "widgets/dialogs/FeedbackDialog.hpp"

#include "Application.hpp"
#include "common/Mist1XVersion.hpp"
#include "common/UiLanguage.hpp"
#include "common/network/PublicServerAccess.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "singletons/Fonts.hpp"
#include "singletons/Paths.hpp"
#include "singletons/Settings.hpp"
#include "singletons/Theme.hpp"
#include "widgets/dialogs/WhatsNewDialog.hpp"

#include <boost/signals2/connection.hpp>
#include <QBuffer>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QIcon>
#include <QImageReader>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMimeData>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QResizeEvent>
#include <QSaveFile>
#include <QScreen>
#include <QShortcut>
#include <QSysInfo>
#include <QTimer>
#include <QUuid>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>
#include <utility>

namespace chatterino {
namespace {

constexpr auto MAX_IMAGE_BYTES = 8 * 1024 * 1024;
constexpr auto MAX_IMAGE_PIXELS = 32LL * 1024 * 1024;
constexpr auto MAX_DESCRIPTION = 4000;
QUrl feedbackServiceUrl(int route)
{
    const auto path = QStringLiteral("/v1/feedback");
    if (getApp()->isTest())
    {
        const auto port = qEnvironmentVariableIntValue(
            route == 0 ? "NOCTIS_FEEDBACK_FIXTURE_PORT" : "NOCTIS_FEEDBACK_FIXTURE_BACKUP_PORT");
        if (port > 0 && port <= 65535)
        {
            return QUrl(QStringLiteral("http://127.0.0.1:%1").arg(port) + path);
        }
        return {};
    }
    return noctis::publicServerUrl(route, path);
}

std::optional<noctis::PublicServerCredential> feedbackCredential(const QString &userId)
{
    auto credential = noctis::publicServerCredential();
    if (getApp()->isTest())
    {
        const auto fixtureId = qgetenv("NOCTIS_FEEDBACK_FIXTURE_TWITCH_ID");
        if (!fixtureId.isEmpty())
        {
            credential = noctis::PublicServerCredential{
                "fixture-client", "fixture-key", fixtureId};
        }
    }
    if (!credential || credential->twitchId != userId.toLatin1())
        return std::nullopt;
    return credential;
}

class Description : public QPlainTextEdit
{
public:
    std::function<bool(const QMimeData &)> pasteScreenshot;

protected:
    bool canInsertFromMimeData(const QMimeData *source) const override
    {
        return source->hasImage() || source->hasUrls() ||
               source->hasFormat("image/png") || source->hasFormat("image/jpeg") ||
               source->hasFormat("image/webp") ||
               QPlainTextEdit::canInsertFromMimeData(source);
    }

    void insertFromMimeData(const QMimeData *source) override
    {
        if (!this->pasteScreenshot(*source))
            QPlainTextEdit::insertFromMimeData(source);
    }
};

QString localImagePath(QString text)
{
    text = text.trimmed();
    if (text.size() >= 2 && text.startsWith(u'"') && text.endsWith(u'"'))
        text = text.sliced(1, text.size() - 2);
    if (text.startsWith(QStringLiteral("file:"), Qt::CaseInsensitive))
        text = QUrl(text).toLocalFile();
    const auto path = QDir::fromNativeSeparators(text);
    if (!QDir::isAbsolutePath(path) || path.startsWith(QStringLiteral("//")))
        return {};
    const auto suffix = QFileInfo(path).suffix().toLower();
    return suffix == u"png" || suffix == u"jpg" || suffix == u"jpeg" ||
                   suffix == u"webp"
               ? path
               : QString{};
}

class ScreenshotPreview : public QLabel
{
public:
    explicit ScreenshotPreview(QPixmap picture)
        : picture_(std::move(picture))
    {
        this->setAlignment(Qt::AlignCenter);
        this->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QLabel::resizeEvent(event);
        const auto bounds = this->contentsRect().size().boundedTo(this->picture_.size());
        this->setPixmap(this->picture_.scaled(bounds, Qt::KeepAspectRatio,
                                              Qt::SmoothTransformation));
    }

private:
    QPixmap picture_;
};

class FeedbackDialog : public QDialog
{
public:
    FeedbackDialog(QWidget *parent, QString userId, QString login)
        : QDialog(parent)
        , userId_(std::move(userId))
        , login_(std::move(login))
    {
        this->setAttribute(Qt::WA_DeleteOnClose);
        this->setObjectName("NoctisFeedbackDialog");
        this->setProperty("feedbackAccountId", this->userId_);
        this->accountChanged_ =
            getApp()->getAccounts()->twitch.currentUserChanged.connect([this] {
                if (!this->isActiveAccount())
                {
                    for (auto *preview : this->findChildren<QDialog *>(
                             "NoctisFeedbackScreenshotPreview"))
                        preview->close();
                    this->hide();
                }
                this->updateConnection();
            });
        this->setWindowTitle(uiText("Feedback"));
        this->setFont(getApp()->getFonts()->getFont(
            FontStyle::ChatMedium, getSettings()->getClampedUiScale()));
        const auto *theme = getTheme();
        this->setStyleSheet(QStringLiteral(R"(
QDialog#NoctisFeedbackDialog { background: %1; color: %2; }
QDialog#NoctisFeedbackDialog QLabel { color: %2; }
QDialog#NoctisFeedbackDialog QLabel#feedbackContext { color: %3; }
QDialog#NoctisFeedbackDialog QComboBox,
QDialog#NoctisFeedbackDialog QPlainTextEdit,
QDialog#NoctisFeedbackDialog QPushButton {
    color: %2; background: %4; border: 1px solid %5;
    border-radius: 6px; padding: 6px 9px;
}
QDialog#NoctisFeedbackDialog QPushButton:hover,
QDialog#NoctisFeedbackDialog QPushButton:focus,
QDialog#NoctisFeedbackDialog QPlainTextEdit:focus { border-color: %6; }
QDialog#NoctisFeedbackDialog QPushButton#feedbackSend { background: %6; color: #14111b; }
QDialog#NoctisFeedbackDialog QPushButton#feedbackSend:disabled { color: %3; background: %4; }
)").arg(theme->window.background.name(), theme->window.text.name(),
        theme->splits.header.text.name(), theme->splits.input.background.name(),
        theme->splits.header.border.name(), theme->accent.name()));

        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(16, 14, 16, 14);
        layout->setSpacing(9);
        auto *kindRow = new QHBoxLayout;
        this->kind_ = new QComboBox;
        this->kind_->setObjectName("feedbackKind");
        this->kind_->addItem(uiText("Bug report"), "bug");
        this->kind_->addItem(uiText("Suggestion"), "idea");
        this->kind_->addItem(uiText("Other"), "other");
        auto *kindLabel = new QLabel(uiText("Feedback type"));
        kindLabel->setBuddy(this->kind_);
        kindRow->addWidget(kindLabel);
        kindRow->addWidget(this->kind_, 1);
        layout->addLayout(kindRow);

        this->description_ = new Description;
        this->description_->setObjectName("feedbackDescription");
        this->description_->setPlaceholderText(
            uiText("What happened? How can we reproduce it?"));
        this->description_->setMinimumHeight(this->fontMetrics().height() * 4);
        auto *descriptionLabel = new QLabel(uiText("Description"));
        descriptionLabel->setBuddy(this->description_);
        layout->addWidget(descriptionLabel);
        layout->addWidget(this->description_, 1);
        connect(this->kind_, &QComboBox::currentIndexChanged, this, [this](int index) {
            static constexpr const char *placeholders[] = {
                "What happened? How can we reproduce it?",
                "What would you like to add or change?",
                "What would you like to share?"};
            this->description_->setPlaceholderText(uiText(placeholders[index]));
            this->description_->viewport()->update();
        });

        auto *attachments = new QHBoxLayout;
        this->thumbnail_ = new QPushButton;
        this->thumbnail_->setObjectName("feedbackThumbnail");
        this->thumbnail_->setIconSize(QSize(72, 42));
        this->thumbnail_->setAccessibleName(uiText("Open screenshot preview"));
        this->thumbnail_->setToolTip(uiText("Open screenshot preview"));
        this->thumbnail_->hide();
        connect(this->thumbnail_, &QPushButton::clicked, this,
                [this] { this->openScreenshotPreview(); });
        attachments->addWidget(this->thumbnail_);
        auto *attach = new QPushButton(uiText("Attach screenshot"));
        attach->setObjectName("feedbackAttach");
        attachments->addWidget(attach);
        this->remove_ = new QPushButton(uiText("Remove"));
        this->remove_->setObjectName("feedbackRemove");
        this->remove_->hide();
        attachments->addWidget(this->remove_);
        attachments->addStretch();
        layout->addLayout(attachments);
        auto *details = new QLabel(
            uiText("Sender: %1 · Noctis %2 · %3")
                .arg(this->login_, QStringLiteral(MIST1X_VERSION),
                     QSysInfo::prettyProductName()));
        details->setObjectName("feedbackContext");
        details->setTextFormat(Qt::PlainText);
        details->setWordWrap(true);
        layout->addWidget(details);

        this->connectionRequired_ =
            new QLabel(uiText("Connect to Noctis Server to send feedback."));
        this->connectionRequired_->setObjectName("feedbackConnectionRequired");
        this->connectionRequired_->setWordWrap(true);
        layout->addWidget(this->connectionRequired_);
        this->status_ = new QLabel(uiText("Paste a screenshot with Ctrl+V"));
        this->status_->setObjectName("feedbackStatus");
        this->status_->setTextFormat(Qt::PlainText);
        this->status_->setWordWrap(true);
        layout->addWidget(this->status_);
        auto *actions = new QHBoxLayout;
        this->connectServer_ = new QPushButton(uiText("Noctis Server"));
        this->connectServer_->setObjectName("feedbackServerAccess");
        actions->addWidget(this->connectServer_);
        actions->addStretch();
        auto *close = new QPushButton(uiText("Close"));
        actions->addWidget(close);
        this->send_ = new QPushButton(uiText("Send feedback"));
        this->send_->setObjectName("feedbackSend");
        this->updateSendButton();
        actions->addWidget(this->send_);
        layout->addLayout(actions);
        this->resize(std::max(this->sizeHint().width(), 480), this->sizeHint().height());

        this->network_.setProxy(QNetworkProxy::NoProxy);
        this->description_->pasteScreenshot = [this](const QMimeData &source) {
            return this->pasteScreenshot(source);
        };
        auto *paste = new QShortcut(QKeySequence::Paste, this);
        paste->setContext(Qt::WidgetWithChildrenShortcut);
        connect(paste, &QShortcut::activated, this, [this] {
            if (const auto *source = QApplication::clipboard()->mimeData();
                source && !this->pasteScreenshot(*source))
                this->description_->paste();
        });
        connect(attach, &QPushButton::clicked, this, [this] {
            const auto file = QFileDialog::getOpenFileName(
                this, uiText("Attach screenshot"), {}, "Images (*.png *.jpg *.jpeg *.webp)");
            if (file.isEmpty())
                return;
            this->loadScreenshot(file);
        });
        connect(this->remove_, &QPushButton::clicked, this, [this] {
            this->attachment_.clear();
            this->thumbnail_->setIcon({});
            this->thumbnail_->hide();
            this->remove_->hide();
        });
        connect(this->description_, &QPlainTextEdit::textChanged, this,
                [this] { this->updateSendButton(); });
        connect(close, &QPushButton::clicked, this, &QDialog::close);
        connect(this->send_, &QPushButton::clicked, this, [this] { this->send(); });
        connect(this->connectServer_, &QPushButton::clicked, this,
                [this] { showNoctisServerAccess(this); });
        auto *refresh = new QTimer(this);
        connect(refresh, &QTimer::timeout, this, [this] { this->updateConnection(); });
        refresh->start(1000);
    }

private:
    static QImage readScreenshot(QImageReader &reader)
    {
        const auto size = reader.size();
        if (!size.isValid() || qint64(size.width()) * size.height() > MAX_IMAGE_PIXELS)
            return {};
        reader.setAutoTransform(true);
        return reader.read();
    }

    void loadScreenshot(const QString &path)
    {
        QImageReader reader(path);
        const QFileInfo file(path);
        this->useImage(file.isFile() && file.size() <= MAX_IMAGE_BYTES
                           ? readScreenshot(reader)
                           : QImage{});
    }

    bool pasteScreenshot(const QMimeData &source)
    {
        if (source.hasImage())
        {
            const auto image = qvariant_cast<QImage>(source.imageData());
            if (!image.isNull())
            {
                this->useImage(image);
                return true;
            }
        }
        for (const auto &format : {QStringLiteral("image/png"),
                                   QStringLiteral("image/jpeg"),
                                   QStringLiteral("image/webp")})
        {
            if (!source.hasFormat(format))
                continue;
            auto bytes = source.data(format);
            QBuffer buffer(&bytes);
            QImageReader reader(&buffer);
            this->useImage(bytes.size() <= MAX_IMAGE_BYTES &&
                                   buffer.open(QIODevice::ReadOnly)
                               ? readScreenshot(reader)
                               : QImage{});
            return true;
        }
        for (const auto &url : source.urls())
        {
            if (const auto path = localImagePath(url.toLocalFile()); !path.isEmpty())
            {
                this->loadScreenshot(path);
                return true;
            }
        }
        if (const auto path = localImagePath(source.text());
            !path.isEmpty() && QFileInfo(path).isFile())
        {
            this->loadScreenshot(path);
            return true;
        }
        return false;
    }

    void openScreenshotPreview()
    {
        QPixmap picture;
        if (!picture.loadFromData(this->attachment_, "PNG"))
            return;
        const auto bounds = this->screen()->availableGeometry();
        const auto pictureSize = picture.size().scaled(bounds.size() * .82,
                                                        Qt::KeepAspectRatio)
                                     .boundedTo(picture.size());
        auto *dialog = new QDialog(this);
        dialog->setObjectName("NoctisFeedbackScreenshotPreview");
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setWindowModality(Qt::WindowModal);
        dialog->setWindowTitle(uiText("Screenshot preview"));
        dialog->setStyleSheet(QStringLiteral(
            "QDialog#NoctisFeedbackScreenshotPreview { background: %1; }")
                                  .arg(getTheme()->window.background.name()));
        auto *layout = new QVBoxLayout(dialog);
        layout->setContentsMargins(8, 8, 8, 8);
        layout->addWidget(new ScreenshotPreview(std::move(picture)));
        dialog->resize(pictureSize + QSize(16, 16));
        dialog->move(bounds.center() - QPoint(dialog->width() / 2, dialog->height() / 2));
        dialog->show();
    }

    bool isActiveAccount() const
    {
        const auto account = getApp()->getAccounts()->twitch.getCurrent();
        return account && !account->isAnon() && account->getUserId() == this->userId_;
    }

    void updateSendButton()
    {
        const auto text = this->description_->toPlainText().trimmed();
        this->updateConnection();
        if (text.size() > MAX_DESCRIPTION)
            this->status_->setText(uiText("The description must be at most 4,000 characters."));
        else if (this->descriptionTooLong_)
            this->status_->setText(uiText("Paste a screenshot with Ctrl+V"));
        this->descriptionTooLong_ = text.size() > MAX_DESCRIPTION;
    }

    void updateConnection()
    {
        const bool available = this->isActiveAccount() &&
                               feedbackCredential(this->userId_).has_value();
        this->connectionRequired_->setVisible(!available);
        this->connectServer_->setVisible(!available);
        const auto text = this->description_->toPlainText().trimmed();
        this->send_->setEnabled(available && !this->sending_ && !text.isEmpty() &&
                                text.size() <= MAX_DESCRIPTION);
    }

    void useImage(const QImage &image)
    {
        if (image.isNull() || qint64(image.width()) * image.height() > MAX_IMAGE_PIXELS)
        {
            this->status_->setText(uiText("This screenshot is too large or could not be opened."));
            return;
        }
        const auto scaled = image.width() > 2200 || image.height() > 2200
                                ? image.scaled(2200, 2200, Qt::KeepAspectRatio,
                                               Qt::SmoothTransformation)
                                : image;
        QByteArray payload;
        QBuffer buffer(&payload);
        buffer.open(QIODevice::WriteOnly);
        if (!scaled.save(&buffer, "PNG") || payload.size() > MAX_IMAGE_BYTES)
        {
            this->status_->setText(uiText("This screenshot is too large or could not be opened."));
            return;
        }
        this->attachment_ = std::move(payload);
        this->thumbnail_->setIcon(QIcon(QPixmap::fromImage(scaled.scaled(
            this->thumbnail_->iconSize(), Qt::KeepAspectRatio, Qt::SmoothTransformation))));
        this->thumbnail_->show();
        this->remove_->show();
        this->status_->setText(uiText("Screenshot attached."));
    }

    QJsonObject reportData() const
    {
        return {
            {"user_id", this->userId_},
            {"kind", this->kind_->currentData().toString()},
            {"description", this->description_->toPlainText().trimmed()},
            {"version", QStringLiteral(MIST1X_VERSION)}, {"os", QSysInfo::prettyProductName()},
            {"image", QString::fromLatin1(this->attachment_.toBase64())},
        };
    }

    void send()
    {
        if (!this->isActiveAccount())
        {
            this->status_->setText(uiText("The active account changed. Reopen the feedback form."));
            return;
        }
        const auto text = this->description_->toPlainText().trimmed();
        if (this->sending_ || text.isEmpty() || text.size() > MAX_DESCRIPTION)
            return;
        const auto credential = feedbackCredential(this->userId_);
        if (!credential)
        {
            this->updateConnection();
            return;
        }
        auto data = this->reportData();
        const auto fingerprint = QCryptographicHash::hash(
            QJsonDocument(data).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256);
        if (this->fingerprint_ != fingerprint)
        {
            this->fingerprint_ = fingerprint;
            this->reportId_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
        }
        data.insert("request_id", this->reportId_);
        this->sending_ = true;
        this->updateSendButton();
        this->status_->setText(uiText("Sending feedback…"));
        this->submit(0, *credential, QJsonDocument(data).toJson(QJsonDocument::Compact),
                     fingerprint);
    }

    void submit(int route, const noctis::PublicServerCredential &credential,
                const QByteArray &payload, const QByteArray &fingerprint)
    {
        QNetworkRequest request(feedbackServiceUrl(route));
        request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                             QNetworkRequest::ManualRedirectPolicy);
        request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
        request.setTransferTimeout(15000);
        request.setRawHeader("X-Noctis-Client", credential.id);
        request.setRawHeader("X-Noctis-Key", credential.key);
        request.setRawHeader("X-Noctis-Twitch", credential.twitchId);
        auto *reply = this->network_.post(request, payload);
        connect(reply, &QNetworkReply::finished, this, [this, reply, route, payload, fingerprint] {
            const auto response = QJsonDocument::fromJson(reply->read(4096)).object();
            const auto id = response.value("id").toInt();
            const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const auto error = reply->error();
            const bool ok = error == QNetworkReply::NoError &&
                            (status == 200 || status == 201) && id > 0;
            reply->deleteLater();
            // Always finish the original account's request. Only an active
            // draft can start another attempt on the secondary route.
            if (this->isVisible() && this->isActiveAccount() && route == 0 &&
                ((status == 0 && error != QNetworkReply::OperationCanceledError) ||
                 status == 502 || status == 503 || status == 504))
            {
                if (const auto current = feedbackCredential(this->userId_))
                {
                    this->submit(1, *current, payload, fingerprint);
                    return;
                }
            }
            this->sending_ = false;
            if (ok)
            {
                const auto currentFingerprint = QCryptographicHash::hash(
                    QJsonDocument(this->reportData()).toJson(QJsonDocument::Compact),
                    QCryptographicHash::Sha256);
                if (fingerprint == currentFingerprint)
                {
                    this->description_->clear();
                    this->remove_->click();
                }
                this->fingerprint_.clear();
                this->status_->setText(uiText("Feedback sent · #%1").arg(id));
            }
            else if (status == 401 || status == 403)
                this->status_->setText(uiText("Noctis Server did not allow sending. Your draft is still here."));
            else if (status == 429)
                this->status_->setText(uiText("Please wait before trying again."));
            else
                this->status_->setText(uiText("Could not send feedback. Your draft is still here."));
            this->updateSendButton();
        });
    }

    const QString userId_;
    const QString login_;
    QNetworkAccessManager network_;
    QComboBox *kind_;
    Description *description_;
    QPushButton *thumbnail_;
    QLabel *status_;
    QLabel *connectionRequired_;
    QPushButton *remove_;
    QPushButton *send_;
    QPushButton *connectServer_;
    QByteArray attachment_;
    QByteArray fingerprint_;
    QString reportId_;
    bool sending_ = false;
    boost::signals2::scoped_connection accountChanged_;
    bool descriptionTooLong_ = false;
};

}  // namespace

void showFeedbackIntroIfNew(QWidget *parent)
{
    const auto path = QDir(getApp()->getPaths().miscDirectory)
                          .filePath(QStringLiteral("noctis-feedback-public-intro-v1"));
    if (QFileInfo::exists(path))
        return;
    for (auto *dialog : parent->findChildren<QDialog *>(QString(),
                                                       Qt::FindDirectChildrenOnly))
    {
        if (!dialog->isVisible())
            continue;
        if (dialog->objectName() != u"NoctisFeedbackIntro")
        {
            QObject::connect(dialog, &QDialog::finished, parent, [parent] {
                QTimer::singleShot(0, parent, [parent] { showFeedbackIntroIfNew(parent); });
            }, Qt::SingleShotConnection);
        }
        return;
    }

    auto *intro = new QDialog(parent);
    intro->setObjectName("NoctisFeedbackIntro");
    intro->setAttribute(Qt::WA_DeleteOnClose);
    intro->setWindowModality(Qt::WindowModal);
    intro->setWindowTitle(uiText("Feedback"));
    const auto scale = getSettings()->getClampedUiScale();
    intro->setFont(getApp()->getFonts()->getFont(FontStyle::ChatMedium, scale));
    const auto *theme = getTheme();
    intro->setStyleSheet(QStringLiteral(R"(
QDialog#NoctisFeedbackIntro { background: %1; color: %2; }
QDialog#NoctisFeedbackIntro QLabel { color: %2; }
QDialog#NoctisFeedbackIntro QPushButton {
    background: %3; color: %2; border: 1px solid %4;
    border-radius: 6px; padding: 6px 12px;
}
QDialog#NoctisFeedbackIntro QPushButton:hover { border-color: %5; }
)").arg(theme->window.background.name(), theme->window.text.name(),
        theme->splits.input.background.name(), theme->splits.header.border.name(),
        theme->accent.name()));
    auto *layout = new QVBoxLayout(intro);
    layout->setContentsMargins(18, 15, 18, 15);
    layout->setSpacing(10);
    auto *text = new QLabel(uiText(
        "Tell us about bugs, ideas, and suggestions using the feedback button next to Settings. "
        "Sign in to Twitch and connect to Noctis Server to send feedback."));
    text->setTextFormat(Qt::PlainText);
    text->setWordWrap(true);
    layout->addWidget(text);
    auto *done = new QPushButton(uiText("Got it"));
    layout->addWidget(done, 0, Qt::AlignRight);
    QObject::connect(done, &QPushButton::clicked, intro, &QDialog::accept);
    QObject::connect(intro, &QDialog::finished, intro, [path] {
        QSaveFile marker(path);
        if (marker.open(QIODevice::WriteOnly) && marker.write("1") == 1)
            marker.commit();
    });
    intro->resize(qRound(424 * scale), intro->sizeHint().height());
    intro->show();
}

void showFeedbackDialog(QWidget *parent)
{
    const auto account = getApp()->getAccounts()->twitch.getCurrent();
    if (!account || account->isAnon())
        return;
    for (auto *existing : parent->findChildren<QDialog *>(
             "NoctisFeedbackDialog", Qt::FindDirectChildrenOnly))
    {
        if (existing->property("feedbackAccountId").toString() != account->getUserId())
            continue;
        existing->show();
        existing->raise();
        existing->activateWindow();
        return;
    }
    (new FeedbackDialog(parent, account->getUserId(), account->getUserName()))->show();
}

}  // namespace chatterino
