// SPDX-License-Identifier: MIT
#include "widgets/helper/ImageLightbox.hpp"

#include "Application.hpp"
#include "common/UiLanguage.hpp"
#include "messages/Image.hpp"
#include "messages/layouts/MessageLayoutElement.hpp"
#include "providers/links/ImagePreview.hpp"
#include "singletons/Settings.hpp"
#include "singletons/StreamerMode.hpp"

#include <QApplication>
#include <QCloseEvent>
#include <QEvent>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QResizeEvent>
#include <QTimer>
#include <QToolButton>
#include <QVariantAnimation>
#include <QWheelEvent>
#include <QWidget>

#include <algorithm>

namespace chatterino {
namespace {

class ImageLightbox final : public QWidget
{
public:
    ImageLightbox(QWidget *parent, ImagePtr image, QPixmap picture, ImagePtr original)
        : QWidget(parent)
        , image_(std::move(image))
        , picture_(std::move(picture))
        , original_(std::move(original))
        , previousFocus_(QApplication::focusWidget())
        , closeButton_(new QToolButton(this))
    {
        this->setObjectName(QStringLiteral("NoctisImageLightbox"));
        this->setAttribute(Qt::WA_DeleteOnClose);
        // A transparent child of the actual window, not a screenshot of it.
        // Qt composites the overlay over the live, continually painted chat.
        this->setAutoFillBackground(false);
        this->setFocusPolicy(Qt::StrongFocus);
        this->setMouseTracking(true);
        this->setAccessibleName(uiText("Image preview"));
        parent->installEventFilter(this);

        this->closeButton_->setText(QStringLiteral("×"));
        this->closeButton_->setAccessibleName(uiText("Close"));
        this->closeButton_->setCursor(Qt::PointingHandCursor);
        this->closeButton_->setFixedSize(34, 34);
        this->closeButton_->setFocusPolicy(Qt::NoFocus);
        this->closeButton_->setStyleSheet(QStringLiteral(
            "QToolButton { background-color: rgba(24,25,33,220);"
            "color: #e4e3ed; border: 1px solid rgba(154,143,190,125);"
            "border-radius: 12px; font-size: 22px; font-weight: 600; }"
            "QToolButton:hover { background-color: #363248; }"
            "QToolButton:pressed { background-color: #49405e; }"));
        connect(this->closeButton_, &QToolButton::clicked, this, &QWidget::close);

        this->fade_.setDuration(140);
        this->fade_.setStartValue(0.0);
        this->fade_.setEndValue(1.0);
        this->fade_.setEasingCurve(QEasingCurve::OutCubic);
        connect(&this->fade_, &QVariantAnimation::valueChanged, this,
                [this](const QVariant &value) {
                    this->opacity_ = value.toReal();
                    this->update();
                });

        if (this->image_->animated() || this->original_)
        {
            // Static screenshots need no polling or extra decoding.
            this->frames_.setInterval(33);
            this->originalDeadline_.start();
            connect(&this->frames_, &QTimer::timeout, this, [this] {
                if (this->original_)
                {
                    if (auto frame = this->original_->pixmapOrLoad(); frame && !frame->isNull())
                    {
                        // Never swap in a lower-resolution or unrelated-aspect preview.
                        const auto old = this->picture_.size();
                        const auto next = frame->size();
                        if (next.width() >= old.width() && next.height() >= old.height() &&
                            qAbs(qreal(next.width()) / next.height() - qreal(old.width()) / old.height()) <= .05 * qreal(old.width()) / old.height())
                        {
                            this->image_ = this->original_;
                            this->picture_ = *frame;
                            this->positionCloseButton();
                            this->update();
                        }
                        this->original_.reset();
                    }
                    else if (this->original_->isEmpty() || this->originalDeadline_.elapsed() >= 20000)
                        this->original_.reset();
                }
                if (!this->original_ && !this->image_->animated())
                {
                    this->frames_.stop();
                    return;
                }
                if (auto frame = this->image_->pixmapOrLoad(); frame && !frame->isNull())
                {
                    const bool resized = this->picture_.size() != frame->size();
                    this->picture_ = *frame;
                    if (resized)
                        this->positionCloseButton();
                    this->update();
                }
            });
            this->frames_.start();
        }
        if (auto *mode = getApp()->getStreamerMode())
        {
            connect(mode, &IStreamerMode::changed, this, [this](bool enabled) {
                if (enabled && getSettings()->streamerModeHideLinkThumbnails)
                    this->close();
            });
        }
        this->setGeometry(parent->rect());
        this->show();
        this->raise();
        this->setFocus(Qt::MouseFocusReason);
        this->fade_.start();
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched == this->parentWidget() &&
            event->type() == QEvent::Resize)
        {
            this->setGeometry(this->parentWidget()->rect());
        }
        return QWidget::eventFilter(watched, event);
    }

    bool event(QEvent *event) override
    {
        if (event->type() == QEvent::ShortcutOverride &&
            static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape)
        {
            event->accept();
            return true;
        }
        return QWidget::event(event);
    }

    void resizeEvent(QResizeEvent *) override
    {
        this->positionCloseButton();
        this->update();
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.fillRect(this->rect(), QColor(5, 5, 10, int(92 * this->opacity_)));
        painter.setOpacity(this->opacity_);

        const auto bounds = this->imageBounds();
        if (bounds.isEmpty())
            return;
        // Keep all of the image visible, with no stretching or cropping.
        QPainterPath contour;
        contour.addRoundedRect(bounds, 6, 6);
        painter.fillPath(contour, QColor(16, 16, 20, 235));
        painter.save();
        painter.setClipPath(contour);
        painter.drawPixmap(bounds, this->picture_, QRectF(this->picture_.rect()));
        painter.restore();
        painter.setPen(QPen(QColor(160, 155, 180, 155), 1));
        painter.drawPath(contour);
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        // Consume the gesture even outside the image; it must not select
        // or click through to the chat underneath the overlay.
        event->accept();
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton &&
            !this->imageBounds().contains(event->position()))
            this->close();
        event->accept();
    }

    void mouseDoubleClickEvent(QMouseEvent *event) override
    {
        event->accept();
    }

    void wheelEvent(QWheelEvent *event) override
    {
        event->accept();
    }

    void keyPressEvent(QKeyEvent *event) override
    {
        if (event->key() == Qt::Key_Escape)
            this->close();
        event->accept();
    }

    void closeEvent(QCloseEvent *event) override
    {
        this->setObjectName({});
        this->frames_.stop();
        this->fade_.stop();
        const auto shouldRestore = this->hasFocus();
        QWidget::closeEvent(event);
        if (shouldRestore && this->previousFocus_ &&
            this->previousFocus_->window() == this->window())
            this->previousFocus_->setFocus(Qt::OtherFocusReason);
    }

private:
    void positionCloseButton()
    {
        // The native caption buttons occupy the top-right of the window,
        // even above a Qt child overlay. Keep the viewer's close target
        // attached to the picture and well outside that hit-test region.
        constexpr int inset = 8;
        constexpr int safeTop = 64;
        const auto bounds = this->imageBounds();
        const int maxX = this->width() - this->closeButton_->width() - inset;
        const int maxY = this->height() - this->closeButton_->height() - inset;
        if (bounds.isEmpty() || maxX < inset || maxY < safeTop)
        {
            // Escape and clicking outside remain available in tiny windows.
            this->closeButton_->hide();
            return;
        }
        // Prefer the free strip just above the picture; a tall picture
        // may reach the caption-safe boundary, so fall back to its corner.
        const int above = qRound(bounds.top()) - this->closeButton_->height() - inset;
        const int y = above >= safeTop ? above : qRound(bounds.top()) + inset;
        this->closeButton_->move(
            std::clamp(qRound(bounds.right()) - this->closeButton_->width() - inset, inset, maxX),
            std::clamp(y, safeTop, maxY));
        this->closeButton_->show();
    }

    QRectF imageBounds() const
    {
        const qreal margin = std::clamp(qreal(std::min(this->width(), this->height())) * .04, 8., 36.);
        const QRectF area = QRectF(this->rect()).adjusted(margin, 50, -margin, -margin);
        if (area.isEmpty())
            return {};
        // Fill the useful viewing area even while the sharper original is
        // loading, or if the source has only supplied a small thumbnail.
        auto size = QSizeF(this->picture_.size()) / this->devicePixelRatioF();
        size.scale(area.size(), Qt::KeepAspectRatio);
        return QRectF(area.center() - QPointF(size.width() / 2, size.height() / 2), size);
    }

    ImagePtr image_;
    QPixmap picture_;
    ImagePtr original_;
    QElapsedTimer originalDeadline_;
    QPointer<QWidget> previousFocus_;
    QToolButton *closeButton_;
    QVariantAnimation fade_;
    QTimer frames_;
    qreal opacity_ = 0;
};

}  // namespace

bool handleImageLightboxClick(QWidget *source,
                              const MessageLayoutElement *element,
                              Qt::MouseButton button)
{
    const auto *preview = dynamic_cast<const ImagePreviewLayoutElement *>(element);
    if (!preview || button != Qt::LeftButton)
        return false;
    // Keep the preview available and reuse the locally cached upload original.
    const auto *mode = getApp()->getStreamerMode();
    if (!source || !getSettings()->showImagePreviews ||
        (mode && mode->isEnabled() && getSettings()->streamerModeHideLinkThumbnails) ||
        imagepreview::wasDeleted(preview->getLink().value))
        return true;
    const auto image = preview->image();
    const auto pixmap = image ? image->pixmapOrLoad() : std::nullopt;
    if (!pixmap || pixmap->isNull())
        return true;
    auto *parent = source->window();
    if (auto *old = parent->findChild<QWidget *>(QStringLiteral("NoctisImageLightbox"),
                                               Qt::FindDirectChildrenOnly))
        old->close();
    auto original = imagepreview::cachedOriginal(preview->getLink().value);
    if (!original)
    {
        const auto url = imagepreview::originalImageUrl(preview->getLink().value, image->url().string);
        if (!url.isEmpty())
            original = Image::fromLinkOriginal({url});
    }
    new ImageLightbox(parent, image, *pixmap, std::move(original));
    return true;
}

}  // namespace chatterino
