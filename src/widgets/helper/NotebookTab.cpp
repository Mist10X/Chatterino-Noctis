// SPDX-FileCopyrightText: 2016 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "common/UiLanguage.hpp"
#include "widgets/helper/NotebookTab.hpp"

#include "Application.hpp"
#include "common/Channel.hpp"
#include "common/Common.hpp"
#include "common/QLogging.hpp"
#include "controllers/hotkeys/HotkeyCategory.hpp"
#include "controllers/hotkeys/HotkeyController.hpp"
#include "singletons/Fonts.hpp"
#include "singletons/Settings.hpp"
#include "singletons/Theme.hpp"
#include "singletons/WindowManager.hpp"
#include "util/Helpers.hpp"
#include "widgets/dialogs/ColorPickerDialog.hpp"
#include "widgets/dialogs/SettingsDialog.hpp"
#include "widgets/helper/TabAvatars.hpp"
#include "widgets/helper/RoundAvatar.hpp"
#include "widgets/Notebook.hpp"
#include "widgets/splits/DraggedSplit.hpp"
#include "widgets/splits/Split.hpp"
#include "widgets/splits/SplitContainer.hpp"
#include "widgets/Window.hpp"

#include <boost/bind/bind.hpp>
#include <boost/container_hash/hash.hpp>
#include <QAbstractAnimation>
#include <QApplication>
#include <QDebug>
#include <QDialogButtonBox>
#include <QIcon>
#include <QLabel>
#include <QLinearGradient>
#include <QLineEdit>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QtMath>

#include <algorithm>
#include <cmath>

using namespace Qt::StringLiterals;

namespace chatterino {
namespace {
constexpr size_t MAX_DISPLAYED_HIGHLIGHTS = 99;
constexpr size_t HIGHLIGHT_OVERFLOW = MAX_DISPLAYED_HIGHLIGHTS + 1;

QString highlightBadgeText(size_t count)
{
    return count > MAX_DISPLAYED_HIGHLIGHTS ? QStringLiteral("99+")
                                           : QString::number(count);
}

constexpr int HIGHLIGHT_BADGE_GAP = 2;

// Translates the given rectangle by an amount in the direction to appear like the tab is selected.
// For example, if location is Top, the rectangle will be translated in the negative Y direction,
// or "up" on the screen, by amount.
void translateRectForLocation(QRect &rect, NotebookTabLocation location,
                              int amount)
{
    switch (location)
    {
        case NotebookTabLocation::Top:
            rect.translate(0, -amount);
            break;
        case NotebookTabLocation::Left:
            rect.translate(-amount, 0);
            break;
        case NotebookTabLocation::Right:
            rect.translate(amount, 0);
            break;
        case NotebookTabLocation::Bottom:
            rect.translate(0, amount);
            break;
    }
}

float getCompactDivider(TabStyle tabStyle)
{
    switch (tabStyle)
    {
        case TabStyle::Compact:
            return 1.5;
        case TabStyle::Normal:
        default:
            return 1.0;
    }
}

float getCompactReducer(TabStyle tabStyle)
{
    switch (tabStyle)
    {
        case TabStyle::Compact:
            return 4.0;
        case TabStyle::Normal:
        default:
            return 0.0;
    }
}

bool colorsMatch(const std::shared_ptr<QColor> &lhs,
                 const std::shared_ptr<QColor> &rhs)
{
    if (lhs == nullptr || rhs == nullptr)
    {
        return lhs == rhs;
    }

    return *lhs == *rhs;
}

QColor makeTabHighlightLineColor(const QColor &color, bool windowFocused)
{
    QColor adjusted;

    if (color.hslHue() == -1)
    {
        adjusted = color.toRgb().lighter(170);
    }
    else
    {
        adjusted = color.toHsl();
        adjusted.setHsl(adjusted.hslHue(),
                        std::max(adjusted.hslSaturation(), 160),
                        std::max(adjusted.lightness(), 150), 255);
    }

    adjusted.setAlpha(255);

    if (!windowFocused)
    {
        adjusted = adjusted.darker(110);
    }

    return adjusted;
}

QColor tabColorFill(QColor color, bool selected, bool windowFocused)
{
    auto alpha = color.alpha();
    const auto cap = selected ? 110 : 85;
    alpha = std::clamp(alpha, 0, cap);
    if (!windowFocused)
    {
        alpha = alpha * 2 / 3;
    }

    color.setAlpha(alpha);
    return color;
}

QColor tabHighlightLineColor(QColor color, bool windowFocused)
{
    color.setAlpha(windowFocused ? 230 : 150);
    return color;
}

QIcon tabColorIcon(QColor color)
{
    QPixmap pixmap(18, 18);
    pixmap.fill(Qt::transparent);

    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);

    color.setAlpha(210);
    painter.setBrush(color);
    painter.setPen(QColor(255, 255, 255, 70));
    painter.drawRoundedRect(QRectF(3, 3, 12, 12), 3, 3);

    return QIcon(pixmap);
}

QColor opaqueTabColor(QColor color)
{
    color.setAlpha(255);
    return color;
}
}  // namespace

NotebookTab::NotebookTab(Notebook *notebook)
    : Button(notebook)
    , positionChangedAnimation_(this, "pos")
    , notebook_(notebook)
    , menu_(this)
{
    this->setContentCacheEnabled(false);
    this->setAcceptDrops(true);

    this->positionChangedAnimation_.setEasingCurve(
        QEasingCurve(QEasingCurve::InCubic));
    this->selectionAnimation_.setDuration(150);
    this->selectionAnimation_.setEasingCurve(QEasingCurve::InOutSine);
    this->selectionAnimation_.setStartValue(0.0);
    this->selectionAnimation_.setEndValue(1.0);
    QObject::connect(&this->selectionAnimation_, &QVariantAnimation::valueChanged,
                     this, [this] {
                         if (this->collapsesAvatarTitle())
                         {
                             this->tabSizeChanged();
                         }
                         this->update();
                     });

    getSettings()->showTabCloseButton.connect(
        [this] {
            this->tabSizeChanged();
        },
        this->managedConnections_);
    getSettings()->tabStyle.connect(
        [this] {
            this->tabSizeChanged();
        },
        this->managedConnections_);
    getSettings()->tabAvatarStyle.connect(
        [this] {
            this->tabSizeChanged();
        },
        this->managedConnections_);
    QObject::connect(&TabAvatars::instance(), &TabAvatars::loaded, this,
                     [this](const QString &login) {
                         if (login == this->avatarLogin_)
                         {
                             this->update();
                         }
                     });
    getSettings()->showTabLive.connect(
        [this](auto, auto) {
            this->update();
        },
        this->managedConnections_);
    getSettings()->colorTabHighlightsByMessage.connect(
        [this](auto, auto) {
            this->update();
        },
        this->managedConnections_);

    this->setMouseTracking(true);

    this->menu_.addAction(uiText(u"Rename Tab…"_s), this, [this]() {
        this->showRenameDialog();
    });

    // XXX: this doesn't update after changing hotkeys

    auto *closeTabAction = this->menu_.addAction(uiText("Close Tab"),
                          getApp()->getHotkeys()->getDisplaySequence(
                              HotkeyCategory::Window, "removeTab"),
                          [this]() {
                              this->notebook_->removePage(this->page);
                          });
    QObject::connect(&this->menu_, &QMenu::aboutToShow, this,
                     [this, closeTabAction] {
                         closeTabAction->setVisible(
                             this->notebook_->canClosePage(this->page));
                     });

    this->closeMultipleTabsMenu_ = this->menu_.addMenu(uiText("Close Multiple Tabs"));
    getSettings()->tabDirection.connect(
        [this](int val) {
            this->recreateCloseMultipleTabsMenu(
                static_cast<NotebookTabLocation>(val));
        },
        this->signalHolder_);

    this->menu_.addAction(
        uiText("Popup Tab"),
        getApp()->getHotkeys()->getDisplaySequence(HotkeyCategory::Window,
                                                   "popup", {{"window"}}),
        [this]() {
            if (auto *container = dynamic_cast<SplitContainer *>(this->page))
            {
                container->popup();
            }
        });

    auto *duplicateTabAction = this->menu_.addAction(uiText("Duplicate Tab"), [this]() {
        this->notebook_->duplicatePage(this->page);
    });
    QObject::connect(&this->menu_, &QMenu::aboutToShow, this,
                     [this, duplicateTabAction] {
                         duplicateTabAction->setVisible(
                             this->notebook_->canClosePage(this->page));
                     });

    this->highlightNewMessagesAction_ =
        new QAction(uiText("Mark Tab as Unread on New Messages"), &this->menu_);
    this->highlightNewMessagesAction_->setCheckable(true);
    this->highlightNewMessagesAction_->setChecked(this->highlightEnabled_);
    QObject::connect(this->highlightNewMessagesAction_, &QAction::triggered,
                     [this](bool checked) {
                         this->setHighlightsEnabled(checked);
                     });
    this->menu_.addAction(this->highlightNewMessagesAction_);

    this->menu_.addSeparator();

    this->notebook_->addNotebookActionsToMenu(&this->menu_);

    auto *tabColorMenu = this->menu_.addMenu(uiText("Tab Color"));
    const std::vector<std::pair<QString, QColor>> tabColorPresets = {
        {"Blue", QColor(91, 157, 255)},  {"Orange", QColor(255, 148, 67)},
        {"Red", QColor(244, 91, 91)},    {"Yellow", QColor(244, 190, 72)},
        {"Green", QColor(76, 196, 120)}, {"Purple", QColor(172, 123, 255)},
        {"Pink", QColor(238, 95, 161)},  {"Cyan", QColor(73, 205, 214)},
    };
    for (const auto &[name, color] : tabColorPresets)
    {
        auto *action = tabColorMenu->addAction(tabColorIcon(color), uiText(name));
        QObject::connect(action, &QAction::triggered, this, [this, color] {
            this->setCustomTabColor(color);
        });
    }

    tabColorMenu->addSeparator();
    auto *customColorAction =
        tabColorMenu->addAction(uiText("Custom Color..."), this, [this] {
            auto initialColor = this->hasCustomTabColor()
                                    ? opaqueTabColor(this->getCustomTabColor())
                                    : QColor(255, 148, 67);
            auto *dialog = new ColorPickerDialog(initialColor, this);
            QObject::connect(dialog, &ColorPickerDialog::colorConfirmed, this,
                             [this](const QColor &color) {
                                 if (color.isValid())
                                 {
                                     this->setCustomTabColor(color);
                                 }
                             });
            dialog->show();
        });
    customColorAction->setIcon(tabColorIcon(QColor(255, 148, 67)));

    auto *resetTabColorAction =
        tabColorMenu->addAction(uiText("Reset to Default"), this, [this] {
            this->resetCustomTabColor();
        });
    QObject::connect(
        tabColorMenu, &QMenu::aboutToShow, this, [this, resetTabColorAction] {
            resetTabColorAction->setEnabled(this->hasCustomTabColor());
        });
}

void NotebookTab::recreateCloseMultipleTabsMenu(
    const NotebookTabLocation tabLocation)
{
    this->closeMultipleTabsMenu_->clear();

    this->closeMultipleTabsMenu_->addAction(uiText("Close All Visible Tabs"), [this]() {
        auto reply = QMessageBox::question(
            this, uiText("Close All Visible Tabs"),
            uiText("Are you sure you want to close all visible tabs?"),
            QMessageBox::Yes | QMessageBox::Cancel);

        if (reply != QMessageBox::Yes)
        {
            return;
        }

        for (int i = this->notebook_->getPageCount() - 1; i >= 0; --i)
        {
            auto *page = this->notebook_->getPageAt(i);

            auto *container = dynamic_cast<SplitContainer *>(page);
            if (!container)
            {
                continue;
            }

            auto *tab = container->getTab();
            if (!tab || !tab->isVisible())
            {
                continue;
            }

            this->notebook_->removePage(page);
        }
    });

    QString beforeSelectedName;
    QString afterSelectedName;
    switch (tabLocation)
    {
        case Top:
        case Bottom:
            beforeSelectedName = uiText("Left");
            afterSelectedName = uiText("Right");
            break;
        case Left:
        case Right:
            beforeSelectedName = uiText("Top");
            afterSelectedName = uiText("Bottom");
            break;
    }

    this->closeTabsBeforeSelectedAction_ =
        this->closeMultipleTabsMenu_->addAction(
            uiText("Close Visible Tabs to ") + beforeSelectedName,
            [this, beforeSelectedName]() {
                auto reply = QMessageBox::question(
                    this, uiText("Close Visible Tabs to ") + beforeSelectedName,
                    uiText("Are you sure you want to close all visible tabs to the ") +
                        beforeSelectedName.toLower() + "?",
                    QMessageBox::Yes | QMessageBox::Cancel);

                if (reply != QMessageBox::Yes)
                {
                    return;
                }

                std::vector<QWidget *> pagesToRemove;
                for (int i = 0; i < this->notebook_->getPageCount(); ++i)
                {
                    auto *page = this->notebook_->getPageAt(i);
                    if (page == this->page)
                    {
                        break;
                    }

                    auto *container = dynamic_cast<SplitContainer *>(page);
                    if (!container)
                    {
                        continue;
                    }

                    auto *tab = container->getTab();
                    if (!tab || !tab->isVisible())
                    {
                        continue;
                    }

                    pagesToRemove.push_back(page);
                }

                for (auto *page : pagesToRemove)
                {
                    this->notebook_->removePage(page);
                }
            });

    this->closeTabsAfterSelectedAction_ =
        this->closeMultipleTabsMenu_->addAction(
            uiText("Close Visible Tabs to ") + afterSelectedName,
            [this, afterSelectedName]() {
                auto reply = QMessageBox::question(
                    this, uiText("Close Visible Tabs to ") + afterSelectedName,
                    uiText("Are you sure you want to close all visible tabs to the ") +
                        afterSelectedName + "?",
                    QMessageBox::Yes | QMessageBox::Cancel);

                if (reply != QMessageBox::Yes)
                {
                    return;
                }

                for (int i = this->notebook_->getPageCount() - 1; i >= 0; --i)
                {
                    auto *p = this->notebook_->getPageAt(i);
                    if (p == this->page)
                    {
                        break;
                    }

                    auto *container = dynamic_cast<SplitContainer *>(p);
                    if (!container)
                    {
                        continue;
                    }

                    auto *tab = container->getTab();
                    if (!tab || !tab->isVisible())
                    {
                        continue;
                    }

                    this->notebook_->removePage(p);
                }
            });

    this->closeMultipleTabsMenu_->addAction(
        uiText("Close Other Visible Tabs"), [this]() {
            auto reply = QMessageBox::question(
                this, uiText("Close Other Visible Tabs"),
                uiText("Are you sure you want to close all other visible tabs?"),
                QMessageBox::Yes | QMessageBox::Cancel);

            if (reply != QMessageBox::Yes)
            {
                return;
            }

            for (int i = this->notebook_->getPageCount() - 1; i >= 0; --i)
            {
                auto *p = this->notebook_->getPageAt(i);
                if (p == this->page)
                {
                    continue;
                }

                auto *container = dynamic_cast<SplitContainer *>(p);
                if (!container)
                {
                    continue;
                }

                auto *tab = container->getTab();
                if (!tab || !tab->isVisible())
                {
                    continue;
                }

                this->notebook_->removePage(p);
            }
        });
}

void NotebookTab::showRenameDialog()
{
    auto *dialog = new QDialog(this);

    auto *vbox = new QVBoxLayout;

    auto *lineEdit = new QLineEdit;
    lineEdit->setText(this->getCustomTitle());
    lineEdit->setPlaceholderText(this->getDefaultTitle());
    lineEdit->selectAll();

    vbox->addWidget(new QLabel(uiText("Name:")));
    vbox->addWidget(lineEdit);
    vbox->addStretch(1);

    auto *buttonBox =
        new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);

    vbox->addWidget(buttonBox);
    dialog->setLayout(vbox);

    QObject::connect(buttonBox, &QDialogButtonBox::accepted, [dialog] {
        dialog->accept();
        dialog->close();
    });

    QObject::connect(buttonBox, &QDialogButtonBox::rejected, [dialog] {
        dialog->reject();
        dialog->close();
    });

    dialog->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    dialog->setMinimumSize(dialog->minimumSizeHint().width() + 50,
                           dialog->minimumSizeHint().height() + 10);

    dialog->setWindowFlags(
        (dialog->windowFlags() & ~(Qt::WindowContextHelpButtonHint)) |
        Qt::Dialog | Qt::MSWindowsFixedSizeDialogHint);

    dialog->setWindowTitle(uiText("Rename Tab"));

    if (dialog->exec() == QDialog::Accepted)
    {
        QString newTitle = lineEdit->text();
        this->setCustomTitle(newTitle);
    }
}

void NotebookTab::themeChangedEvent()
{
    this->update();

    //    this->setMouseEffectColor(QColor("#999"));
    this->setMouseEffectColor(this->theme->tabs.regular.text);
}

void NotebookTab::growWidth(int width)
{
    this->growWidth_ = width;
}

int NotebookTab::normalTabWidthForHeight(int height) const
{
    float scale = this->notebook_->tabScale();
    int width = 0;

    auto metrics =
        getApp()->getFonts()->getFontMetrics(FontStyle::UiTabs, scale);

    if (this->avatarOnly())
    {
        return height;
    }
    if (!this->notebook_->canClosePage(this->page) ||
        this->getTitle() == QStringLiteral("/whispers"))
    {
        return height + (this->hasXButton() ? int(10 * scale) : 0);
    }

    // room for the avatar and the gap after it
    int avatar = this->showsAvatar()
                     ? this->avatarDiameter() + static_cast<int>(4 * scale)
                     : 0;

    float compactDivider = getCompactDivider(getSettings()->tabStyle);
    if (this->hasXButton())
    {
        width = static_cast<int>(metrics.horizontalAdvance(this->getTitle()) +
                                 (32 / compactDivider * scale)) +
                avatar;
    }
    else
    {
        width = static_cast<int>(metrics.horizontalAdvance(this->getTitle()) +
                                 (16 / compactDivider * scale)) +
                avatar;
    }

    const bool fullChannelName =
        getSettings()->tabStyle.getEnum() == TabStyle::Normal &&
        !this->avatarLogin_.isEmpty() &&
        this->getTitle().compare(this->avatarLogin_.section(':', -1),
                                 Qt::CaseInsensitive) == 0;
    if (fullChannelName)
    {
        // Normal tabs display the whole actual channel name. Keep the
        // previous width limit for custom names and composite split titles.
        width = std::max(width, height);
    }
    else if (static_cast<float>(height) > 150 * scale)
    {
        width = height;
    }
    else
    {
        width = std::clamp(width, height,
                           static_cast<int>(150 * scale) + avatar);
    }

    if (this->collapsesAvatarTitle())
    {
        return height + qRound((width - height) * this->selectionAnimation_.currentValue().toReal());
    }
    return width;
}

void NotebookTab::refreshAndCommitSize(bool notify)
{
    const auto previousMinimum = this->computedMinimumSize;
    this->refreshSize();
    // A wrapped row can stretch the tab beyond its computed minimum.
    // Even if its actual width stays unchanged, its new minimum must be
    // reflected in the positions and wrapping of the neighbouring tabs.
    if (notify && previousMinimum != this->computedMinimumSize)
    {
        this->commitSize(false);
        this->notebook_->refresh();
    }
    else
    {
        this->commitSize(notify);
    }
}

void NotebookTab::refreshSize()
{
    float scale = this->notebook_->tabScale();
    auto height = static_cast<int>(NOTEBOOK_TAB_HEIGHT * scale);
    int width = this->normalTabWidthForHeight(height) + this->highlightBadgeSpace();
    this->computedMinimumSize = {width, height};
    const bool whispers = !this->notebook_->canClosePage(this->page) ||
                          this->getTitle() == QStringLiteral("/whispers");
    this->setAccessibleName(whispers ? uiText("Whispers") : this->getTitle());
}

void NotebookTab::commitSize(bool notify)
{
    auto size = this->computedMinimumSize;
    if (size.width() < this->growWidth_)
    {
        size.setWidth(this->growWidth_);
    }

    if (this->size() != size)
    {
        this->resize(size);
        if (notify)
        {
            this->notebook_->refresh();
        }
    }
}

QSize NotebookTab::minimumTabSize() const
{
    return this->computedMinimumSize;
}

int NotebookTab::minimumTabWidth() const
{
    return this->computedMinimumSize.width();
}

void NotebookTab::queueMove(QPoint to, bool animated)
{
    this->queuedMove = to;
    this->queuedMoveAnimated = animated;
}

void NotebookTab::commitMove()
{
    this->moveAnimated(this->queuedMove, this->queuedMoveAnimated);
}

const QString &NotebookTab::getCustomTitle() const
{
    return this->customTitle_;
}

void NotebookTab::setCustomTitle(const QString &newTitle)
{
    if (this->customTitle_ != newTitle)
    {
        this->customTitle_ = newTitle;
        this->titleUpdated();
    }
}

void NotebookTab::resetCustomTitle()
{
    this->setCustomTitle(QString());
}

bool NotebookTab::hasCustomTitle() const
{
    return !this->customTitle_.isEmpty();
}

void NotebookTab::setCustomTabColor(const QColor &color)
{
    if (!color.isValid())
    {
        return;
    }

    const auto normalizedColor = opaqueTabColor(color);
    if (this->customTabColor_ != normalizedColor)
    {
        this->customTabColor_ = normalizedColor;
        this->tabColorUpdated();
    }
}

void NotebookTab::resetCustomTabColor()
{
    if (this->customTabColor_.isValid())
    {
        this->customTabColor_ = QColor();
        this->tabColorUpdated();
    }
}

bool NotebookTab::hasCustomTabColor() const
{
    return this->customTabColor_.isValid();
}

const QColor &NotebookTab::getCustomTabColor() const
{
    return this->customTabColor_;
}

void NotebookTab::setDefaultTitle(const QString &title)
{
    if (this->defaultTitle_ != title)
    {
        this->defaultTitle_ = title;

        if (this->customTitle_.isEmpty())
        {
            this->titleUpdated();
        }
    }
}

const QString &NotebookTab::getDefaultTitle() const
{
    return this->defaultTitle_;
}

const QString &NotebookTab::getTitle() const
{
    return this->customTitle_.isEmpty() ? this->defaultTitle_
                                        : this->customTitle_;
}

void NotebookTab::setAvatarLogin(const QString &login)
{
    if (this->avatarLogin_ != login)
    {
        this->avatarLogin_ = login;
        this->tabSizeChanged();
    }
}

bool NotebookTab::showsAvatar() const
{
    return !this->avatarLogin_.isEmpty() &&
           getSettings()->tabAvatarStyle.getEnum() != TabAvatarStyle::Off;
}

bool NotebookTab::collapsesAvatarTitle() const
{
    return getSettings()->tabStyle.getEnum() == TabStyle::Compact &&
           this->showsAvatar() &&
           getSettings()->tabAvatarStyle.getEnum() ==
               TabAvatarStyle::AvatarOnly;
}

bool NotebookTab::avatarOnly() const
{
    return this->collapsesAvatarTitle() &&
           this->selectionAnimation_.currentValue().toReal() == 0.0;
}

int NotebookTab::avatarDiameter() const
{
    return static_cast<int>(18 * this->notebook_->tabScale());
}

void NotebookTab::paintAvatar(QPainter &painter, QRect rect,
                              const QColor &text)
{
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);

    const int pixels = avatarPixelSize(rect.width(), this->devicePixelRatioF());
    auto avatar = TabAvatars::instance().circle(this->avatarLogin_, pixels);
    if (!avatar.isNull())
    {
        painter.drawPixmap(QRectF(rect), avatar, QRectF(avatar.rect()));
    }
    else
    {
        // the first letter until the avatar arrives
        auto back = text;
        back.setAlpha(45);
        painter.setPen(Qt::NoPen);
        painter.setBrush(back);
        painter.drawEllipse(QRectF(rect));
        painter.setPen(text);
        painter.drawText(rect, Qt::AlignCenter,
                         this->avatarLogin_.section(':', -1).left(1).toUpper());
    }

    // a live channel gets a ring instead of the dot
    if ((this->isLive_ || this->isRerun_) && getSettings()->showTabLive)
    {
        auto ring = this->isLive_ ? this->theme->tabs.liveIndicator
                                  : this->theme->tabs.rerunIndicator;
        auto width = 1.5 * this->notebook_->tabScale();
        painter.setPen(QPen(ring, width));
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(QRectF(rect).adjusted(-width / 2, -width / 2,
                                                  width / 2, width / 2));
    }

    painter.restore();
}

void NotebookTab::tabColorUpdated()
{
    // Queue up save because: Tab color changed
    getApp()->getWindows()->queueSave();
    this->update();
}

void NotebookTab::titleUpdated()
{
    // Queue up save because: Tab title changed
    getApp()->getWindows()->queueSave();
    this->refreshSize();
    this->update();
    this->notebook_->refresh();
}

bool NotebookTab::isSelected() const
{
    return this->selected_;
}

void NotebookTab::pruneHighlightSources(const std::vector<Split *> &splits)
{
    const auto removed = std::erase_if(this->highlightSources_, [&](const auto &entry) {
        return std::ranges::none_of(splits, [&](Split *split) {
            return split->getChannelView().getID() == entry.first;
        });
    });
    if (removed != 0)
        this->updateHighlightStateDueSourcesChange();
}

void NotebookTab::setDisplayedHighlightState(HighlightState state, size_t count)
{
    const auto previousSpace = this->highlightBadgeSpace();
    this->highlightState_ = state;
    this->badgeCount_ = state == HighlightState::None ? 0 : std::max<size_t>(1, count);
    if (this->highlightBadgeSpace() != previousSpace)
    {
        this->refreshAndCommitSize(true);
    }
}

void NotebookTab::updateHighlightStateDueSourcesChange()
{
    // Mentions have their own count and take precedence over ordinary chat.
    // Combine only matching sources so the same message in two splits counts once.
    const bool mentions = std::ranges::any_of(this->highlightSources_, [](const auto &entry) {
        return entry.second.state == HighlightState::Highlighted;
    });
    const auto newState = mentions ? HighlightState::Highlighted
        : this->highlightEnabled_ && !this->highlightSources_.empty()
            ? HighlightState::NewMessage : HighlightState::None;
    std::shared_ptr<QColor> newColor;
    std::size_t newestSequence = 0;
    const HighlightMessages *firstMessages = nullptr;
    HighlightMessages combinedMessages;

    for (const auto &[_, source] : this->highlightSources_)
    {
        if (source.state == newState)
        {
            if (!firstMessages)
            {
                firstMessages = &source.messages;
            }
            else if (firstMessages->size() < HIGHLIGHT_OVERFLOW &&
                     combinedMessages.size() < HIGHLIGHT_OVERFLOW)
            {
                if (combinedMessages.empty())
                    combinedMessages = *firstMessages;
                for (const auto &message : source.messages)
                {
                    combinedMessages.insert(message);
                    if (combinedMessages.size() == HIGHLIGHT_OVERFLOW)
                        break;
                }
            }
            if (source.sequence >= newestSequence)
            {
                newestSequence = source.sequence;
                newColor = source.color;
            }
        }
    }

    if (newState != HighlightState::Highlighted)
    {
        newColor.reset();
    }

    const auto count = firstMessages ? std::max<size_t>(
        1, std::max(firstMessages->size(), combinedMessages.size())) : 0;
    if (newState == HighlightState::NewMessage && this->highlightState_ == newState)
    {
        // Keep internal counts in sync without repainting the same dot.
        this->badgeCount_ = count;
        return;
    }
    if (this->highlightState_ != newState || this->badgeCount_ != count ||
        !colorsMatch(this->highlightColor_, newColor))
    {
        this->setDisplayedHighlightState(newState, count);
        this->highlightColor_ = std::move(newColor);
        this->update();
    }
}

void NotebookTab::copyHighlightStateAndSourcesFrom(const NotebookTab *sourceTab)
{
    if (this->isSelected())
    {
        assert(this->highlightSources_.empty());
        assert(this->highlightState_ == HighlightState::None);
        return;
    }

    if (!this->highlightEnabled_ &&
        sourceTab->highlightState_ == HighlightState::NewMessage)
    {
        return;
    }

    this->highlightSources_ = sourceTab->highlightSources_;
    this->lastHighlightSequence_ = sourceTab->lastHighlightSequence_;
    if (!this->highlightEnabled_)
    {
        std::erase_if(this->highlightSources_, [](const auto &entry) {
            return entry.second.state == HighlightState::NewMessage;
        });
    }

    if ((this->highlightState_ == sourceTab->highlightState_ &&
         this->badgeCount_ == sourceTab->badgeCount_ &&
         colorsMatch(this->highlightColor_, sourceTab->highlightColor_)) ||
        (this->highlightState_ == HighlightState::Highlighted &&
         sourceTab->highlightState_ != HighlightState::Highlighted))
    {
        return;
    }

    this->highlightColor_ = sourceTab->highlightColor_;
    this->setDisplayedHighlightState(sourceTab->highlightState_,
                                     sourceTab->badgeCount_);
    this->update();
}

void NotebookTab::setSelected(bool value)
{
    if (this->selected_ != value)
    {
        this->selectionAnimation_.setDirection(value ? QAbstractAnimation::Forward
                                                     : QAbstractAnimation::Backward);
        if (!this->isVisible())
        {
            this->selectionAnimation_.stop();
            this->selectionAnimation_.setCurrentTime(
                value ? this->selectionAnimation_.duration() : 0);
        }
        else if (this->selectionAnimation_.state() != QAbstractAnimation::Running)
        {
            this->selectionAnimation_.start();
        }
    }
    this->selected_ = value;

    // in "Avatar only" the selected tab also shows its name
    auto size = this->computedMinimumSize;
    this->refreshSize();
    if (size != this->computedMinimumSize)
    {
        this->notebook_->refresh();
    }

    const auto *selectedContainer = dynamic_cast<const SplitContainer *>(this->page);
    if (value && selectedContainer)
    {
        const auto readSplits = selectedContainer->getSplits();
        for (auto *window : getApp()->getWindows()->windows())
        {
            auto &splitNotebook = window->getNotebook();
            for (int i = 0; i < splitNotebook.getPageCount(); ++i)
            {
                auto *splitContainer =
                    dynamic_cast<SplitContainer *>(splitNotebook.getPageAt(i));
                if (splitContainer)
                {
                    auto *tab = splitContainer->getTab();
                    if (tab && tab != this && !tab->highlightSources_.empty())
                    {
                        for (auto *split : readSplits)
                        {
                            tab->highlightSources_.erase(
                                split->getChannelView().getID());
                        }
                        tab->updateHighlightStateDueSourcesChange();
                    }
                }
            }
        }
    }

    this->highlightSources_.clear();
    this->highlightColor_.reset();
    this->setDisplayedHighlightState(HighlightState::None);

    this->update();
}

void NotebookTab::setInLastRow(bool value)
{
    if (this->isInLastRow_ != value)
    {
        this->isInLastRow_ = value;
        this->update();
    }
}

void NotebookTab::setTabLocation(NotebookTabLocation location)
{
    if (this->tabLocation_ != location)
    {
        this->tabLocation_ = location;
        this->update();
    }
}

bool NotebookTab::setRerun(bool isRerun)
{
    if (this->isRerun_ != isRerun)
    {
        this->isRerun_ = isRerun;
        this->update();
        return true;
    }

    return false;
}

bool NotebookTab::setLive(bool isLive)
{
    if (this->isLive_ != isLive)
    {
        this->isLive_ = isLive;
        this->update();
        return true;
    }

    return false;
}

bool NotebookTab::isLive() const
{
    return this->isLive_;
}

HighlightState NotebookTab::highlightState() const
{
    return this->highlightState_;
}

size_t NotebookTab::highlightCount() const
{
    return this->highlightState_ == HighlightState::Highlighted ? this->badgeCount_ : 0;
}

size_t NotebookTab::unreadCount() const
{
    return this->highlightState_ == HighlightState::NewMessage ? this->badgeCount_ : 0;
}

void NotebookTab::setHighlightState(HighlightState newHighlightStyle)
{
    if (this->isSelected())
    {
        assert(this->highlightSources_.empty());
        assert(this->highlightState_ == HighlightState::None);
        return;
    }

    const bool hadHighlightColor = this->highlightColor_ != nullptr;

    if (!this->highlightEnabled_ &&
        newHighlightStyle == HighlightState::NewMessage)
    {
        return;
    }

    if (this->highlightState_ == newHighlightStyle &&
        !(newHighlightStyle == HighlightState::Highlighted &&
          hadHighlightColor))
    {
        return;
    }

    if (this->highlightState_ == HighlightState::Highlighted &&
        newHighlightStyle != HighlightState::Highlighted)
    {
        return;
    }

    this->highlightSources_.clear();
    this->highlightColor_.reset();
    this->setDisplayedHighlightState(newHighlightStyle);
    this->update();
}

void NotebookTab::updateHighlightState(const TabHighlight &highlight,
                                       const ChannelView &channelViewSource)
{
    const auto newHighlightStyle = highlight.state;

    if (this->isSelected())
    {
        assert(this->highlightSources_.empty());
        assert(this->highlightState_ == HighlightState::None);
        return;
    }

    if (!this->shouldMessageHighlight(channelViewSource))
    {
        return;
    }

    if (!this->highlightEnabled_ &&
        newHighlightStyle == HighlightState::NewMessage)
    {
        return;
    }

    // message is highlighting unvisible tab

    auto channelViewId = channelViewSource.getID();

    switch (newHighlightStyle)
    {
        case HighlightState::Highlighted: {
            auto &source = this->highlightSources_[channelViewId];
            if (source.state != HighlightState::Highlighted)
                source.messages.clear();
            const bool saturated = source.messages.size() == HIGHLIGHT_OVERFLOW;
            if (highlight.message && !saturated &&
                !source.messages.emplace(highlight.message).second)
            {
                return;
            }
            source.state = newHighlightStyle;
            source.color = highlight.color;
            source.sequence = ++this->lastHighlightSequence_;
            break;
        }
        case HighlightState::NewMessage: {
            auto &source = this->highlightSources_[channelViewId];
            if (source.state == HighlightState::Highlighted ||
                source.messages.size() >= HIGHLIGHT_OVERFLOW ||
                (highlight.message && !source.messages.emplace(highlight.message).second))
                return;
            source.state = newHighlightStyle;
            break;
        }
        case HighlightState::None:
            break;
    }

    this->updateHighlightStateDueSourcesChange();
}

bool NotebookTab::shouldMessageHighlight(
    const ChannelView &channelViewSource) const
{
    for (auto *window : getApp()->getWindows()->windows())
    {
        auto *visibleSplitContainer = window->getNotebook().getSelectedPage();
        if (visibleSplitContainer != nullptr)
        {
            const auto &visibleSplits = visibleSplitContainer->getSplits();
            for (const auto &visibleSplit : visibleSplits)
            {
                if (channelViewSource.getID() ==
                    visibleSplit->getChannelView().getID())
                {
                    return false;
                }
            }
        }
    }

    return true;
}

void NotebookTab::setHighlightsEnabled(const bool &newVal)
{
    this->highlightNewMessagesAction_->setChecked(newVal);
    this->highlightEnabled_ = newVal;
    if (!newVal)
    {
        std::erase_if(this->highlightSources_, [](const auto &entry) {
            return entry.second.state == HighlightState::NewMessage;
        });
        if (this->highlightState_ == HighlightState::NewMessage)
            this->updateHighlightStateDueSourcesChange();
    }
}

bool NotebookTab::hasHighlightsEnabled() const
{
    return this->highlightEnabled_;
}

QRect NotebookTab::getDesiredRect() const
{
    return QRect(this->positionAnimationDesiredPoint_, this->size());
}

void NotebookTab::tabSizeChanged()
{
    this->refreshAndCommitSize(true);
    this->update();
}

void NotebookTab::moveAnimated(QPoint targetPos, bool animated)
{
    this->positionAnimationDesiredPoint_ = targetPos;

    if (!animated || !this->notebook_->isVisible())
    {
        // The latest layout is authoritative. An older drag/reorder move
        // must not write its old position back on the next animation tick.
        this->positionChangedAnimation_.stop();
        this->move(targetPos);
        return;
    }

    if (this->positionChangedAnimation_.state() ==
            QAbstractAnimation::Running &&
        this->positionChangedAnimation_.endValue() == targetPos)
    {
        return;
    }

    this->positionChangedAnimation_.stop();
    if (this->pos() == targetPos)
    {
        return;
    }
    this->positionChangedAnimation_.setDuration(75);
    this->positionChangedAnimation_.setStartValue(this->pos());
    this->positionChangedAnimation_.setEndValue(targetPos);
    this->positionChangedAnimation_.start();
}

int NotebookTab::highlightBadgeSpace() const
{
    // Only mentions need layout space. Ordinary activity is painted in-place.
    if (this->highlightState_ != HighlightState::Highlighted || this->badgeCount_ == 0)
        return 0;

    // Reserve just one slot per digit range so the avatar and title keep
    // their position when the counter changes within that range.
    const int width = this->badgeCount_ < 10 ? 13
                    : this->badgeCount_ <= MAX_DISPLAYED_HIGHLIGHTS ? 18
                                                                      : 24;
    // Scale the complete slot once in the same precision as tabScale().
    return qCeil((width + HIGHLIGHT_BADGE_GAP) * this->notebook_->tabScale());
}

void NotebookTab::paintHighlightBadge(QPainter &painter, const QRectF &body,
                                      const QColor &color, qreal scale) const
{
    painter.save();
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    painter.drawRoundedRect(body, 3.5 * scale, 3.5 * scale);
    const auto tailX = body.left() + 3.5 * scale;
    QPainterPath tail;
    tail.moveTo(tailX, body.bottom() - scale);
    tail.lineTo(tailX + 4.5 * scale, body.bottom() - scale);
    tail.lineTo(tailX, body.bottom() + 2.5 * scale);
    tail.closeSubpath();
    painter.drawPath(tail);

    const auto text = highlightBadgeText(this->badgeCount_);
    // Keep the tab's actual font, scale and device metrics. Only shrink the
    // digits if the selected typeface would overflow the reserved badge.
    auto font = painter.font();
    auto ink = QFontMetricsF(font, painter.device()).tightBoundingRect(text);
    const qreal availableWidth = body.width() - 4 * scale;
    const qreal availableHeight = body.height() - 3 * scale;
    if (!ink.isEmpty() && (ink.width() > availableWidth || ink.height() > availableHeight))
    {
        const auto factor = std::min(availableWidth / ink.width(), availableHeight / ink.height());
        font.setPointSizeF(std::max<qreal>(1, font.pointSizeF() * factor));
        painter.setFont(font);
        ink = QFontMetricsF(font, painter.device()).tightBoundingRect(text);
    }
    painter.setPen(qGray(color.rgb()) >= 128 ? QColor(25, 19, 24) : Qt::white);
    // Centre the visible digits, independent of the font baseline and side bearings.
    painter.drawText(body.center() - ink.center(), text);
    painter.restore();
}

void NotebookTab::paintEvent(QPaintEvent *)
{
    auto *app = getApp();
    QPainter painter(this);
    float scale = this->notebook_->tabScale();

    painter.setFont(app->getFonts()->getFont(FontStyle::UiTabs, scale));
    auto metrics = app->getFonts()->getFontMetrics(FontStyle::UiTabs, scale);

    int height = int(scale * NOTEBOOK_TAB_HEIGHT);

    // select the right tab colors
    Theme::TabColors colors;

    if (this->selected_)
    {
        colors = this->theme->tabs.selected;
    }
    else if (this->highlightState_ == HighlightState::Highlighted)
    {
        colors = this->theme->tabs.highlighted;
    }
    else if (this->highlightState_ == HighlightState::NewMessage)
    {
        colors = this->theme->tabs.newMessage;
    }
    else
    {
        colors = this->theme->tabs.regular;
    }

    bool windowFocused = this->window() == QApplication::activeWindow();

    QBrush tabBackground;
    if (this->hasCustomTabColor())
    {
        // Use custom tab color if set
        QColor customColor = this->getCustomTabColor();
        // Apply slight dimming when window is unfocused
        if (!windowFocused)
        {
            customColor = customColor.darker(110);
        }
        tabBackground = customColor;
    }
    else
    {
        // Use theme colors when no custom color is set
        tabBackground = /*this->mouseOver_ ? colors.backgrounds.hover
                                     :*/
            (windowFocused ? colors.backgrounds.regular
                           : colors.backgrounds.unfocused);
    }

    // A rounded pill keeps the message alert distinct from the live ring.
    painter.setRenderHint(QPainter::Antialiasing);
    const auto windowBackground = app->getThemes()->window.background;
    auto mix = [](QColor a, QColor b, qreal amount) {
        return QColor::fromRgbF(a.redF() * (1 - amount) + b.redF() * amount,
                                a.greenF() * (1 - amount) + b.greenF() * amount,
                                a.blueF() * (1 - amount) + b.blueF() * amount);
    };
    const auto accent = colors.line.regular;
    const bool vertical = this->tabLocation_ == NotebookTabLocation::Left ||
                          this->tabLocation_ == NotebookTabLocation::Right;
    const QRectF pill = QRectF(this->rect())
                            .adjusted(vertical ? 3 * scale : 2 * scale,
                                      vertical ? 1.5 * scale : 4 * scale,
                                      vertical ? -3 * scale : -2 * scale,
                                      vertical ? -1.5 * scale : -3 * scale);
    const qreal radius = 7 * scale;

    const qreal selection = this->selectionAnimation_.currentValue().toReal();
    const bool highlighted = !this->selected_ &&
                             this->highlightState_ == HighlightState::Highlighted;
    const bool showBadge = highlighted && this->badgeCount_ > 0;
    const bool unread = !this->selected_ &&
                        this->highlightState_ == HighlightState::NewMessage;
    QColor alertColor = windowFocused ? colors.line.regular : colors.line.unfocused;
    if (highlighted && getSettings()->colorTabHighlightsByMessage &&
        this->highlightColor_ != nullptr && this->highlightColor_->isValid())
    {
        alertColor = makeTabHighlightLineColor(*this->highlightColor_, windowFocused);
    }

    QColor fill;
    if (this->hasCustomTabColor())
    {
        fill = tabColorFill(this->customTabColor_, this->selected_,
                            windowFocused);
        if (!fill.isValid() || fill.alpha() == 0)
        {
            fill = this->getCustomTabColor();
        }
        if (!windowFocused)
        {
            fill = fill.darker(110);
        }
    }
    else if (highlighted)
    {
        fill = mix(windowBackground, alertColor, this->mouseOver_ ? 0.22 : 0.16);
    }
    else if (selection > 0.0 || this->mouseOver_)
    {
        const auto base = this->mouseOver_ ? mix(windowBackground, colors.text, 0.08)
                                           : windowBackground;
        fill = mix(base, mix(windowBackground, this->theme->accent,
                             windowFocused ? 0.17 : 0.11), selection);
    }
    if (fill.isValid())
    {
        painter.setPen(Qt::NoPen);
        painter.setBrush(fill);
        painter.drawRoundedRect(pill, radius, radius);
    }
    (void)tabBackground;

    if (this->selected_)
    {
        painter.setPen(Qt::NoPen);
        painter.setBrush(windowFocused ? accent : colors.line.unfocused);
        const qreal thickness = 2.5 * scale;
        QRectF bar;
        if (vertical)
        {
            const qreal length = std::max<qreal>(10 * scale, pill.height() * 0.5);
            bar = QRectF(this->tabLocation_ == NotebookTabLocation::Left
                             ? pill.left() + 1 * scale
                             : pill.right() - thickness - 1 * scale,
                         pill.center().y() - length / 2, thickness, length);
        }
        else
        {
            const qreal length = std::max<qreal>(12 * scale, pill.width() * 0.42);
            bar = QRectF(pill.center().x() - length / 2,
                         this->tabLocation_ == NotebookTabLocation::Bottom
                             ? pill.top() + 1 * scale
                             : pill.bottom() - thickness + 1 * scale,
                         length, thickness);
        }
        // Grow the underline around its centre without moving the tab.
        const qreal inset = (vertical ? bar.height() : bar.width()) *
                            (1.0 - selection) * 0.25;
        bar = vertical ? bar.adjusted(0, inset, 0, -inset)
                       : bar.adjusted(inset, 0, -inset, 0);
        painter.drawRoundedRect(bar, thickness / 2, thickness / 2);
    }

    // draw live indicator
    const bool liveDot = (this->isLive_ || this->isRerun_) &&
                         getSettings()->showTabLive && !this->showsAvatar();
    if (liveDot)
    {
        // Live overrides rerun
        QBrush b;
        if (this->isLive_)
        {
            painter.setPen(this->theme->tabs.liveIndicator);
            b.setColor(this->theme->tabs.liveIndicator);
        }
        else
        {
            painter.setPen(this->theme->tabs.rerunIndicator);
            b.setColor(this->theme->tabs.rerunIndicator);
        }

        painter.setRenderHint(QPainter::Antialiasing);
        b.setStyle(Qt::SolidPattern);
        painter.setBrush(b);

        auto x = this->width() - this->highlightBadgeSpace() - (7 * scale);
        auto y = 4 * scale;
        auto diameter = 4 * scale;
        QRect liveIndicatorRect(x, y, diameter, diameter);
        translateRectForLocation(liveIndicatorRect, this->tabLocation_,
                                 this->selected_ ? 0 : -1);
        painter.drawEllipse(liveIndicatorRect);
    }

    // set the pen color
    painter.setPen(colors.text);

    float compactDivider = getCompactDivider(getSettings()->tabStyle);
    // set area for text
    int rectW =
        (!this->hasXButton() ? 0
                                            : int(16 * scale / compactDivider));
    QRect rect(0, 0, this->width() - rectW, height);

    // draw text
    int offset = int(scale * 4 / compactDivider);
    QRect textRect(offset, 0, this->width() - offset - offset, height);
    translateRectForLocation(textRect, this->tabLocation_,
                             this->selected_ ? -1 : -2);

    if (this->shouldDrawXButton() || (showBadge && this->hasXButton()))
    {
        textRect.setRight(textRect.right() - this->height() / 2);
    }

    if (showBadge)
    {
        const auto space = this->highlightBadgeSpace();
        const qreal width = space - HIGHLIGHT_BADGE_GAP * scale;
        const auto badgeHeight = 13 * scale;
        const QRectF badge(textRect.right() + 1 - width,
                           QRectF(textRect).center().y() - badgeHeight / 2,
                           width, badgeHeight);
        this->paintHighlightBadge(painter, badge, alertColor, scale);
        textRect.setRight(textRect.right() - space);
    }

    QRect avatarRect;
    if (this->showsAvatar())
    {
        const int diameter = this->avatarDiameter();
        avatarRect.setSize({diameter, diameter});
        if (this->avatarOnly())
        {
            avatarRect.moveCenter(textRect.center());
        }
        else
        {
            avatarRect.moveCenter(
                {textRect.left() + diameter / 2, textRect.center().y()});
            textRect.setLeft(avatarRect.right() + int(4 * scale));
        }
        this->paintAvatar(painter, avatarRect, colors.text);
        painter.setPen(colors.text);
    }

    const bool whispers = !this->notebook_->canClosePage(this->page) ||
                          this->getTitle() == QStringLiteral("/whispers");
    const bool titleClipped =
        metrics.horizontalAdvance(this->getTitle()) > textRect.width();
    const bool titleHidden = this->avatarOnly() || titleClipped;
    const auto tooltip = whispers ? uiText("Whispers")
                                  : (titleHidden ? this->getTitle() : QString());
    if (this->toolTip() != tooltip)
    {
        this->setToolTip(tooltip);
    }

    if (whispers)
    {
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(colors.text, 1.4 * scale, Qt::SolidLine,
                            Qt::RoundCap, Qt::RoundJoin));
        const QPointF center = textRect.center();
        const QRectF envelope(center.x() - 8 * scale,
                              center.y() - 5 * scale,
                              16 * scale, 11 * scale);
        painter.drawRoundedRect(envelope, 2 * scale, 2 * scale);
        painter.drawLine(envelope.topLeft() + QPointF(1.5 * scale, 1.5 * scale),
                         QPointF(center.x(), center.y() + 1.5 * scale));
        painter.drawLine(QPointF(center.x(), center.y() + 1.5 * scale),
                         envelope.topRight() + QPointF(-1.5 * scale, 1.5 * scale));
    }
    else if (!this->avatarOnly())
    {
        int width = metrics.horizontalAdvance(this->getTitle());
        Qt::Alignment alignment = width > textRect.width()
                                      ? Qt::AlignLeft | Qt::AlignVCenter
                                      : Qt::AlignHCenter | Qt::AlignVCenter;

        QTextOption option(alignment);
        option.setWrapMode(QTextOption::NoWrap);
        painter.save();
        if (this->collapsesAvatarTitle())
        {
            painter.setOpacity(selection);
            painter.setClipRect(textRect, Qt::IntersectClip);
        }
        painter.drawText(textRect, this->getTitle(), option);
        painter.restore();
    }

    if (unread)
    {
        // Draw above the avatar and its live ring. A solid rim also separates
        // the dot from bright profile photos or a custom tab colour.
        const bool avatar = !avatarRect.isEmpty();
        const qreal dotRadius = (avatar ? 2.85 : 2.4) * scale;
        const qreal rim = 1.5 * scale;
        qreal x = this->width() - (liveDot ? 14.5 : 5.5) * scale;
        if (avatar && !this->avatarOnly())
            x = std::min(x, QRectF(avatarRect).right() - 1.5 * scale);
        const QPointF center(x, (avatar ? 5.5 : 4.5) * scale);
        painter.setPen(Qt::NoPen);
        painter.setBrush(windowBackground);
        painter.drawEllipse(center, dotRadius + rim, dotRadius + rim);
        painter.setBrush(mix(windowBackground, this->theme->window.text, 0.52));
        painter.drawEllipse(center, dotRadius, dotRadius);
    }

    // draw close x
    if (this->shouldDrawXButton())
    {
        QRect xRect = this->getXRect();
        if (!xRect.isNull())
        {
            painter.setRenderHint(QPainter::Antialiasing);
            const QRectF box = QRectF(xRect).adjusted(1.5 * scale, 1.5 * scale,
                                                      -1.5 * scale, -1.5 * scale);
            if (this->mouseOverX_)
            {
                auto hover = colors.text;
                hover.setAlphaF(this->mouseDownX_ ? 0.28 : 0.16);
                painter.setPen(Qt::NoPen);
                painter.setBrush(hover);
                painter.drawEllipse(box);
            }
            auto cross = colors.text;
            cross.setAlphaF(this->mouseOverX_ ? 1.0 : 0.7);
            painter.setPen(QPen(cross, 1.4 * scale, Qt::SolidLine, Qt::RoundCap));
            const qreal a = box.width() * 0.3;
            painter.drawLine(QPointF(box.left() + a, box.top() + a),
                             QPointF(box.right() - a, box.bottom() - a));
            painter.drawLine(QPointF(box.right() - a, box.top() + a),
                             QPointF(box.left() + a, box.bottom() - a));
        }
    }
}

bool NotebookTab::hasXButton() const
{
    // Channel avatar tabs are selected by clicking, never closed by a
    // miniature hit target. Closing remains available from the context menu.
    return false;
}

bool NotebookTab::shouldDrawXButton() const
{
    return this->hasXButton() && (this->mouseOver_ || this->selected_) &&
           !this->avatarOnly();
}

void NotebookTab::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton)
    {
        this->mouseDown_ = true;
        this->mouseDownX_ = this->getXRect().contains(event->pos());

        this->notebook_->select(this->page);
    }

    this->update();

    if (this->notebook_->getAllowUserTabManagement())
    {
        switch (event->button())
        {
            case Qt::RightButton: {
                const int index = this->notebook_->indexOf(this->page);
                bool canCloseBefore = false;
                bool canCloseAfter = false;
                for (int i = 0; i < this->notebook_->getPageCount(); ++i)
                {
                    auto *page = dynamic_cast<SplitContainer *>(
                        this->notebook_->getPageAt(i));
                    if (page && page->getTab() && page->getTab()->isVisible() &&
                        this->notebook_->canClosePage(page))
                    {
                        canCloseBefore |= i < index;
                        canCloseAfter |= i > index;
                    }
                }
                this->closeTabsBeforeSelectedAction_->setVisible(canCloseBefore);
                this->closeTabsAfterSelectedAction_->setVisible(canCloseAfter);
                this->closeMultipleTabsMenu_->menuAction()->setVisible(
                    canCloseBefore || canCloseAfter);
                this->menu_.popup(event->globalPosition().toPoint() +
                                  QPoint(0, 8));
            }
            break;
            default:;
        }
    }
}

void NotebookTab::mouseReleaseEvent(QMouseEvent *event)
{
    this->mouseDown_ = false;

    auto removeThisPage = [this] {
        if (!this->notebook_->canClosePage(this->page))
        {
            return;
        }
        auto reply = QMessageBox::question(
            this, uiText("Remove this tab"),
            uiText("Are you sure that you want to remove this tab?"),
            QMessageBox::Yes | QMessageBox::Cancel);

        if (reply == QMessageBox::Yes)
        {
            this->notebook_->removePage(this->page);
        }
    };

    if (event->button() == Qt::MiddleButton &&
        this->notebook_->getAllowUserTabManagement())
    {
        if (this->rect().contains(event->pos()))
        {
            removeThisPage();
        }
    }
    else
    {
        if (this->hasXButton() && this->mouseDownX_ &&
            this->getXRect().contains(event->pos()))
        {
            this->mouseDownX_ = false;

            removeThisPage();
        }
        else
        {
            this->update();
        }
    }
}

void NotebookTab::mouseDoubleClickEvent(QMouseEvent *event)
{
    const auto canRenameTab = this->notebook_->getAllowUserTabManagement() &&
                              getSettings()->disableTabRenamingOnClick == false;

    if (event->button() == Qt::LeftButton && canRenameTab)
    {
        this->showRenameDialog();
    }
}

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
void NotebookTab::enterEvent(QEnterEvent *event)
#else
void NotebookTab::enterEvent(QEvent *event)
#endif
{
    this->mouseOver_ = true;

    this->update();

    Button::enterEvent(event);
}

void NotebookTab::leaveEvent(QEvent *event)
{
    this->mouseOverX_ = false;
    this->mouseOver_ = false;

    this->update();

    Button::leaveEvent(event);
}

void NotebookTab::dragEnterEvent(QDragEnterEvent *event)
{
    if (!event->mimeData()->hasFormat("chatterino/split"))
    {
        return;
    }

    if (!isDraggingSplit())
    {
        // Ensure dragging a split from a different Chatterino instance doesn't switch tabs around
        return;
    }

    event->acceptProposedAction();

    if (this->notebook_->getAllowUserTabManagement())
    {
        this->notebook_->select(this->page);
    }
}

void NotebookTab::dropEvent(QDropEvent *event)
{
    if (!event->mimeData()->hasFormat("chatterino/split"))
    {
        return;
    }

    if (!isDraggingSplit())
    {
        // Ensure dragging a split from a different Chatterino instance doesn't switch tabs around
        return;
    }

    auto *draggedSplit = dynamic_cast<Split *>(event->source());
    if (!draggedSplit)
    {
        qCDebug(chatterinoWidget)
            << "Dropped something that wasn't a split onto a notebook button";
        return;
    }

    if (auto *container = dynamic_cast<SplitContainer *>(this->page))
    {
        event->acceptProposedAction();
        container->insertSplit(draggedSplit);
    }
}

void NotebookTab::mouseMoveEvent(QMouseEvent *event)
{
    if (this->hasXButton())
    {
        bool overX = this->getXRect().contains(event->pos());

        if (overX != this->mouseOverX_)
        {
            // Over X state has been changed (we either left or entered it;
            this->mouseOverX_ = overX;

            this->update();
        }
    }

    QPoint relPoint = this->mapToParent(event->pos());

    if (this->mouseDown_ && !this->getDesiredRect().contains(relPoint) &&
        this->notebook_->getAllowUserTabManagement())
    {
        int index;
        QWidget *clickedPage =
            this->notebook_->tabAt(relPoint, index, this->width());

        if (clickedPage != nullptr && clickedPage != this->page)
        {
            this->notebook_->rearrangePage(this->page, index);
        }
    }

    Button::mouseMoveEvent(event);
}

void NotebookTab::wheelEvent(QWheelEvent *event)
{
    this->notebook_->scrollTabs(event);
}

void NotebookTab::update()
{
    Button::update();
}

QRect NotebookTab::getXRect() const
{
    if (this->avatarOnly())
    {
        return {};
    }

    QRect rect = this->rect();
    float s = this->notebook_->tabScale();
    int size = static_cast<int>(16 * s);

    int centerAdjustment = this->tabLocation_ == NotebookTabLocation::Top
                               ? (size / 3)   // slightly off true center
                               : (size / 2);  // true center

    float compactReducer = getCompactReducer(getSettings()->tabStyle);
    QRect xRect(rect.right() - static_cast<int>((20 - compactReducer) * s),
                rect.center().y() - centerAdjustment, size, size);

    if (this->selected_)
    {
        translateRectForLocation(xRect, this->tabLocation_, 1);
    }

    return xRect;
}

}  // namespace chatterino
