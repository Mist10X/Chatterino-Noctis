// SPDX-License-Identifier: MIT
#pragma once

#include "Application.hpp"
#include "common/UiLanguage.hpp"
#include "singletons/Fonts.hpp"
#include "singletons/Settings.hpp"
#include "widgets/helper/NoctisTooltip.hpp"
#include "widgets/settingspages/SettingWidget.hpp"
#include "widgets/TooltipWidget.hpp"

#include <QApplication>
#include <QEventLoop>
#include <QFile>
#include <QFontInfo>
#include <QHelpEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace chatterino::preview {

inline QWidget *visibleTextTooltip()
{
    for (auto *widget : QApplication::topLevelWidgets())
        if (widget->objectName() == "NoctisTextTooltip" && widget->isVisible())
            return widget;
    return nullptr;
}

inline void requestTooltip(QWidget *owner, QPoint point)
{
    QHelpEvent event(QEvent::ToolTip, point, owner->mapToGlobal(point));
    QApplication::sendEvent(owner, &event);
    QCoreApplication::processEvents();
}

inline int checkNoctisTooltips(const QString &report, const QString &screenshot)
{
    noctistooltip::install();
    noctistooltip::install();
    QJsonArray checks;
    bool passed = true;
    const auto check = [&](QString name, bool ok) {
        passed &= ok;
        checks.append(QJsonObject{{"name", name}, {"ok", ok}});
    };

    QWidget host;
    QVBoxLayout layout(&host);
    auto *button = new QPushButton(uiText("Save rules"), &host);
    const auto duplicate = button->text();
    button->setToolTip(duplicate);
    layout.addWidget(button);
    auto *hint = new QPushButton(uiText("Options"), &host);
    const auto help = uiText("Use {timer} in a reply. It is sent only while this channel's timer is running.");
    hint->setToolTip(help);
    layout.addWidget(hint);
    auto *list = new QListWidget(&host);
    auto *item = new QListWidgetItem(QStringLiteral("Item"), list);
    item->setToolTip(QStringLiteral("Additional item information"));
    auto *duplicateItem = new QListWidgetItem(QStringLiteral("Duplicate"), list);
    duplicateItem->setToolTip(duplicateItem->text());
    layout.addWidget(list);
    auto *setting = SettingWidget::checkbox(uiText("Enable auto-replies"),
                                             getSettings()->showEmptyInput)
                        ->setTooltip(uiText("Enable auto-replies"));
    layout.addWidget(setting);
    host.resize(480, 320);
    host.show();
    QCoreApplication::processEvents();

    requestTooltip(button, button->rect().center());
    check("fully visible duplicate caption does not open a tip",
          !visibleTextTooltip());
    check("a duplicate settings tooltip has no visible hint icon or text",
          std::ranges::none_of(setting->findChildren<QWidget *>(),
                              [](QWidget *w) { return !w->toolTip().isEmpty(); }));

    requestTooltip(hint, hint->rect().center());
    auto *popup = visibleTextTooltip();
    check("useful QWidget tooltip uses common Noctis popup", popup != nullptr);
    if (popup)
    {
        auto *tipText = popup->findChild<QLabel *>("NoctisTooltipText");
        check("popup has chat font", tipText && tipText->font().family() ==
                getApp()->getFonts()->getFont(FontStyle::ChatMediumSmall, 1.F).family());
        check("popup fits on its screen",
              popup->screen()->availableGeometry().contains(popup->frameGeometry()));
        const auto image = popup->grab().toImage();
        check("popup has transparent rounded corners and opaque content",
              image.pixelColor(0, 0).alpha() < 64 &&
              image.pixelColor(image.width()/2, image.height()/2).alpha() > 150);
        if (!screenshot.isEmpty())
            popup->grab().save(screenshot);
        const auto point = hint->rect().center();
        const auto original = popup->pos();
        const auto moved = point + QPoint(0, 3);
        QMouseEvent move(QEvent::MouseMove, moved, hint->mapToGlobal(moved),
                         Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(hint, &move);
        check("common hover follows mouse without a second help event",
              popup->pos() == original + QPoint(0, 3));
        requestTooltip(hint, point);
        check("repeated hover returns to cursor anchor", popup->pos() == original);
        noctistooltip::showText(hint->mapToGlobal(point), "01:23:45", hint);
        // Qt sends delayed help events to the custom hover widget and then
        // its parents. Neither should replace or dismiss the active content.
        requestTooltip(hint, point);
        requestTooltip(&host, host.mapFromGlobal(hint->mapToGlobal(point)));
        check("delayed Qt help preserves the custom timestamp",
              visibleTextTooltip() == popup &&
              popup->findChild<QLabel *>("NoctisTooltipText")->text() == "01:23:45");
        QEvent geometryUpdate(QEvent::Resize);
        QApplication::sendEvent(&host, &geometryUpdate);
        check("ancestor relayout keeps a hover inside its region",
              visibleTextTooltip() == popup);
        QEventLoop dwell;
        QTimer::singleShot(8000, &dwell, &QEventLoop::quit);
        dwell.exec();
        check("stationary timestamp hover survives previous seven second limit",
              visibleTextTooltip() == popup);
    }
    QEvent leave(QEvent::Leave);
    QApplication::sendEvent(hint, &leave);
    check("tooltip hides when owner is left", !visibleTextTooltip());

    requestTooltip(hint, hint->rect().center());
    hint->setToolTip(QStringLiteral("Updated statistics"));
    popup = visibleTextTooltip();
    check("updated widget tooltip stays visible and refreshes text",
          popup && popup->findChild<QLabel *>("NoctisTooltipText")->text() ==
                       "Updated statistics");
    noctistooltip::hideText();

    noctistooltip::showText(hint->mapToGlobal(hint->rect().center()), "Saved",
                            hint, {}, 30);
    QEventLoop confirmation;
    QTimer::singleShot(150, &confirmation, &QEventLoop::quit);
    confirmation.exec();
    check("click confirmation still expires", !visibleTextTooltip());

    requestTooltip(list->viewport(), list->visualItemRect(item).center());
    check("item-model tooltip also uses common popup", visibleTextTooltip() != nullptr);
    requestTooltip(list->viewport(), list->visualItemRect(duplicateItem).center());
    check("fully visible duplicate item text is suppressed",
          !visibleTextTooltip());
    noctistooltip::hideText();
    const QString longUrl = "https://example.invalid/" + QString(200, u'x');
    noctistooltip::showText(hint->mapToGlobal(hint->rect().center()), longUrl, hint);
    popup = visibleTextTooltip();
    check("long unbroken value stays within screen", popup &&
          popup->screen()->availableGeometry().contains(popup->frameGeometry()) &&
          popup->width() < 700);
    host.hide();
    QCoreApplication::processEvents();
    check("hidden owner dismisses tooltip", !visibleTextTooltip());
    noctistooltip::hideText();

    BaseWidget previewOwner;
    TooltipWidget emoteTip(&previewOwner);
    emoteTip.setOverrideScale(1.3F);
    // Reproduce an existing profile with a Regular (possibly explicitly
    // named) chat face; media captions must be more readable without
    // changing the ordinary tooltip face on subsequent reuse.
    auto regular = emoteTip.font();
    regular.setWeight(QFont::Normal);
    regular.setStyleName(QStringLiteral("Regular"));
    emoteTip.setFont(regular);
    QPixmap wideSource(560, 280);
    wideSource.fill(QColor("#506bd1"));
    QPainter sourcePainter(&wideSource);
    sourcePainter.fillRect(QRect(0, 0, 280, 280), QColor("#b18de8"));
    sourcePainter.end();
    const auto source = Image::fromResourcePixmap(wideSource, 0.25F);
    emoteTip.setOne(TooltipEntry::scaled(source,
        QStringLiteral("scary<br>Alias of DogLookingSussyAndCold<br>Channel 7TV Emote<br>By: joosiie"), 1.F));
    emoteTip.show();
    QCoreApplication::processEvents();
    emoteTip.adjustSize();
    QLabel *media = nullptr;
    QLabel *caption = nullptr;
    for (auto *label : emoteTip.findChildren<QLabel *>())
    {
        if (!label->pixmap().isNull()) media = label;
        if (label->text().contains("scary")) caption = label;
    }
    check("wide emote retains its aspect ratio in a compact high-resolution preview",
          media && media->pixmap().deviceIndependentSize().width() <= 233 &&
          media->pixmap().deviceIndependentSize().width() >= 200 &&
          media->pixmap().width() == 2 * media->pixmap().height());
    check("emote caption wraps at compact width using a slightly smaller chat font",
          caption && caption->width() <= 264 && caption->wordWrap() &&
          qAbs(caption->font().pointSizeF() -
              std::max(7.5, emoteTip.font().pointSizeF() * 0.88)) < 0.2 &&
          caption->font().pointSizeF() >= 7.5);
    check("media caption resolves to the real compact semibold chat face",
          caption && QFontInfo(caption->font()).weight() >= QFont::DemiBold &&
          QFontInfo(caption->font()).family() == QFontInfo(regular).family());
    if (!screenshot.isEmpty())
        emoteTip.grab().save(screenshot + QStringLiteral("-emote.png"));
    emoteTip.setOne({.image = source, .text = {}, .customWidth = 450, .customHeight = 225});
    QCoreApplication::processEvents();
    check("explicit screenshot preview keeps its requested physical resolution",
          media && media->pixmap().size() == QSize(450, 225));
    emoteTip.setOne({.image = {}, .text = QStringLiteral("Ordinary tooltip")});
    QCoreApplication::processEvents();
    check("reused tooltip restores normal caption font for non-emote entries",
          caption && qAbs(caption->font().pointSizeF() -
                          emoteTip.font().pointSizeF()) < 0.2 &&
          QFontInfo(caption->font()).weight() == QFontInfo(regular).weight() &&
          QFontInfo(caption->font()).styleName() == QFontInfo(regular).styleName());
    emoteTip.hide();

    QFile output(report);
    if (!output.open(QIODevice::WriteOnly))
        return 2;
    output.write(QJsonDocument(QJsonObject{{"checks", checks}}).toJson());
    return passed ? 0 : 3;
}

}  // namespace chatterino::preview
