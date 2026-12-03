// SPDX-License-Identifier: MIT
#pragma once

#include "Application.hpp"
#include "OwnTimeoutChecks.hpp"
#include "common/Channel.hpp"
#include "singletons/Settings.hpp"
#include "singletons/WindowManager.hpp"
#include "widgets/Notebook.hpp"
#include "widgets/dialogs/EmotePopup.hpp"

#include <QFile>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScreen>

#include <memory>

namespace chatterino::emotePickerSizing {

inline bool run(float scale, const QString &reportPath, const QString &screenshot)
{
    getSettings()->setClampedUiScale(scale);
    auto *windows = getApp()->getWindows();
    const auto work = QGuiApplication::primaryScreen()->availableGeometry();
    const auto makePicker = [] {
        auto popup = std::make_unique<EmotePopup>();
        popup->setAttribute(Qt::WA_DontShowOnScreen);
        popup->loadChannel(std::make_shared<Channel>("emote_size_fixture", Channel::Type::None));
        popup->show();
        owntimeout::pump(60);
        return popup;
    };

    QJsonArray checks;
    bool passed = true;
    const auto check = [&](const char *name, bool pass) {
        checks.append(QJsonObject{{"name", name}, {"ok", pass}});
        passed &= pass;
    };

    windows->setEmotePopupBounds({});
    auto first = makePicker();
    const auto compact = first->size();
    check("Fresh picker starts compact and within the available work area",
          work.contains(first->frameGeometry()) && compact.width() <= 500 * first->scale() &&
              compact.height() <= 515 * first->scale());
    const auto *search = first->findChild<QLineEdit *>("EmotePickerSearch");
    const auto *notebook = first->findChild<Notebook *>();
    check("Compact picker shows search and a usable catalog",
          search && search->isVisible() && notebook && notebook->isVisible() &&
              notebook->getSelectedPage() != nullptr &&
              notebook->getSelectedPage()->height() > search->height());
    first->close();

    windows->setEmotePopupBounds(QRect(work.topLeft(), work.size() * 2));
    auto restored = makePicker();
    check("Legacy oversized bounds reopen at the compact size",
          restored->size() == compact && work.contains(restored->frameGeometry()));
    if (!screenshot.isEmpty())
    {
        restored->grab().save(screenshot);
    }

    // Applying a size at runtime must not feed back into the opening cap.
    const QSize expanded(work.width() * 95 / 100, work.height() * 95 / 100);
    restored->resize(expanded);
    owntimeout::pump(30);
    check("The picker can be enlarged beyond its opening limits",
          restored->size() == expanded && restored->width() > compact.width() &&
              restored->height() > compact.height());

    const QSize custom = compact - QSize(35, 40);
    restored->resize(custom);
    owntimeout::pump(60);
    const auto normal = windows->emotePopupBounds();
    restored->showMaximized();
    owntimeout::pump(60);
    check("Maximizing does not save maximized bounds",
          restored->isMaximized() && normal.size() == custom &&
              windows->emotePopupBounds() == normal);
    restored->close();
    check("Closing maximized retains the last normal bounds",
          windows->emotePopupBounds() == normal);

    auto customPicker = makePicker();
    check("A normal manually selected size survives reopening",
          customPicker->size() == custom);
    customPicker->close();

    windows->setEmotePopupBounds(
        QRect(work.bottomRight() + QPoint(30000, 30000), custom));
    auto moved = makePicker();
    check("An absent saved monitor falls back to the available display",
          moved->size() == custom && work.contains(moved->frameGeometry()));

    QFile report(reportPath);
    if (!reportPath.isEmpty())
    {
        passed &= report.open(QIODevice::WriteOnly) &&
            report.write(QJsonDocument(QJsonObject{
                {"checks", checks}, {"compactWidth", compact.width()},
                {"compactHeight", compact.height()}, {"workWidth", work.width()},
                {"workHeight", work.height()},
                {"scale", moved->scale()}, {"devicePixelRatio", moved->devicePixelRatioF()},
            }).toJson()) > 0;
    }
    return passed;
}

}  // namespace chatterino::emotePickerSizing
