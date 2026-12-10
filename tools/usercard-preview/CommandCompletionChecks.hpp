// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#pragma once

#include "providers/twitch/TwitchChannel.hpp"
#include "singletons/Settings.hpp"
#include "widgets/helper/ResizingTextEdit.hpp"
#include "widgets/splits/Split.hpp"
#include "widgets/splits/SplitInput.hpp"

#include <QApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QPixmap>

#include <algorithm>
#include <memory>

namespace commandcompletionchecks {

inline int run(chatterino::Split &split, const QString &reportPath,
               const QString &screenshotBase, int width)
{
    using namespace chatterino;
    auto *settings = getSettings();
    settings->showCommandSuggestions = true;
    settings->includePotatCommands = false;
    settings->includeSupibotCommands = false;

    auto channel = std::make_shared<TwitchChannel>(QStringLiteral("fixture"));
    split.setChannel(IndirectChannel(channel));
    split.resize(width, 260);
    split.show();
    auto &input = split.getInput();
    auto *edit = dynamic_cast<ResizingTextEdit *>(input.findChild<QTextEdit *>());
    auto *strip =
        input.findChild<QWidget *>(QStringLiteral("commandCompletionWidget"));
    if (!edit || !strip)
    {
        return 2;
    }

    QJsonArray checks;
    QJsonArray measurements;
    int failures = 0;
    auto settle = [] {
        QApplication::processEvents();
        QApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
        QApplication::processEvents();
    };
    auto press = [edit](Qt::Key key) {
        QKeyEvent event(QEvent::KeyPress, key, Qt::NoModifier);
        QApplication::sendEvent(edit, &event);
    };

    for (const float scale : {1.F, 1.5F})
    {
        const auto scaleLabel = QString::number(qRound(scale * 100.F));
        auto check = [&](const QString &name, bool ok) {
            checks.append(QJsonObject{
                {"name", QStringLiteral("%1 at %2%").arg(name, scaleLabel)},
                {"ok", ok},
            });
            failures += ok ? 0 : 1;
        };
        input.setOverrideScale(scale);
        input.setInputText({});
        settle();
        const int splitWidth = split.width();
        const int editorHeight = edit->height();
        const int inputHeight = input.height();
        edit->setFocus();
        edit->insertPlainText(QStringLiteral("/us"));
        settle();

        auto rows = strip->findChildren<QLabel *>(
            QStringLiteral("commandCompletionRow"));
        rows.erase(std::remove_if(rows.begin(), rows.end(),
                                  [](const auto *row) {
                                      return !row->isVisible();
                                  }),
                   rows.end());
        std::sort(rows.begin(), rows.end(), [](const auto *a, const auto *b) {
            return a->y() < b->y();
        });
        const int rowHeight = std::max(18, qRound(20 * scale));
        check(QStringLiteral("/us displays two command rows"),
              strip->isVisible() && rows.size() == 2);
        check(QStringLiteral("Both commands expose their full parameter text"),
              rows.size() == 2 && rows[0]->text().startsWith(u"/user ") &&
                  rows[1]->text().startsWith(u"/usercard ") &&
                  rows[0]->text().contains(u"<username> [channel]") &&
                  rows[1]->text().contains(u"<username> [channel]"));
        check(QStringLiteral("Two rows fit at the original height plus two pixels"),
              rows.size() == 2 && strip->height() <= 2 * rowHeight + 2 &&
                  rows[0]->height() == rowHeight &&
                  rows[1]->height() == rowHeight &&
                  strip->rect().contains(rows[0]->geometry()) &&
                  strip->rect().contains(rows[1]->geometry()));
        check(QStringLiteral("The input stays one line and the split keeps its width"),
              split.width() == splitWidth && edit->height() == editorHeight &&
                  input.height() - inputHeight <= 2 * rowHeight + 2);
        measurements.append(QJsonObject{
            {"scale", scale},
            {"devicePixelRatio", input.devicePixelRatioF()},
            {"rows", static_cast<int>(rows.size())},
            {"rowHeight", rows.empty() ? 0 : rows.front()->height()},
            {"stripHeight", strip->height()},
            {"inputGrowth", input.height() - inputHeight},
            {"editorHeight", edit->height()},
            {"splitWidth", split.width()},
        });

        if (!screenshotBase.isEmpty())
        {
            check(QStringLiteral("The visible strip renders in the screenshot"),
                  input.grab().save(screenshotBase + QLatin1Char('-') +
                                    scaleLabel + QStringLiteral(".png")));
        }

        press(Qt::Key_Down);
        press(Qt::Key_Tab);
        settle();
        check(QStringLiteral("Down and Tab insert the second command"),
              edit->toPlainText() == QStringLiteral("/usercard "));
        press(Qt::Key_Escape);
        settle();
        check(QStringLiteral("Escape closes suggestions without discarding the draft"),
              strip->isHidden() &&
                  edit->toPlainText() == QStringLiteral("/usercard "));
    }

    QFile report(reportPath);
    if (!report.open(QIODevice::WriteOnly))
    {
        return 3;
    }
    report.write(QJsonDocument(QJsonObject{{"checks", checks},
                                           {"measurements", measurements}})
                     .toJson());
    return failures == 0 ? 0 : 1;
}

}  // namespace commandcompletionchecks
