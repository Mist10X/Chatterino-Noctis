// SPDX-License-Identifier: MIT
#pragma once

#include "Application.hpp"
#include "common/UiLanguage.hpp"
#include "singletons/Paths.hpp"
#include "singletons/Theme.hpp"
#include "singletons/WindowManager.hpp"

#include <pajlada/signals/signalholder.hpp>
#include <QCheckBox>
#include <QDir>
#include <QHBoxLayout>
#include <QPointer>
#include <QSet>
#include <QSettings>

namespace chatterino {

// GUI-thread preference, local to this Noctis profile. This is deliberately
// separate from both the ban history cache and the set of reviewed users.
class ChatBanVisibility
{
public:
    explicit ChatBanVisibility(QString path)
        : path_(std::move(path))
    {
        const QSettings settings(path_, QSettings::IniFormat);
        for (const auto &uid : settings.childKeys())
            if (valid(uid) && settings.value(uid).toBool())
                hidden_.insert(uid);
    }

    bool hidden(const QString &uid) const
    {
        return hidden_.contains(uid);
    }

    bool setHidden(const QString &uid, bool hide)
    {
        if (!valid(uid))
            return false;
        if (hidden(uid) == hide)
            return true;
        QSettings settings(path_, QSettings::IniFormat);
        if (hide)
            settings.setValue(uid, true);
        else
            settings.remove(uid);
        settings.sync();
        if (settings.status() != QSettings::NoError)
            return false;
        if (hide)
            hidden_.insert(uid);
        else
            hidden_.remove(uid);
        for (const auto &box : controls_)
            if (box && box->property("twitchUid").toString() == uid)
                box->setChecked(hide);
        return true;
    }

    QWidget *createRow(QWidget *parent, QMargins insets)
    {
        controls_.removeAll(nullptr);
        // QCheckBox paints its indicator in the style's own rectangle.
        // Widget contents margins cannot reliably inset it on Windows.
        auto *row = new QWidget(parent);
        row->setObjectName("ChatBanBadgeRow");
        auto *layout = new QHBoxLayout(row);
        layout->setContentsMargins(insets);
        layout->setSpacing(0);
        auto *box = new Control(row);
        layout->addWidget(box, 1, Qt::AlignVCenter);
        box->setObjectName("ChatBanBadgeHidden");
        box->setCursor(Qt::PointingHandCursor);
        row->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        row->hide();
        controls_.append(box);
        QObject::connect(box, &QCheckBox::clicked, box, [this, box](bool hide) {
            const auto uid = box->property("twitchUid").toString();
            if (!setHidden(uid, hide))
            {
                box->setChecked(hidden(uid));
                return;
            }
            getApp()->getWindows()->repaintVisibleChatWidgets();
        });
        return row;
    }

    void bind(QWidget *host, const QString &uid)
    {
        if (auto *row = host->findChild<QWidget *>("ChatBanBadgeRow",
                                                   Qt::FindDirectChildrenOnly))
        {
            auto *box = row->findChild<QCheckBox *>("ChatBanBadgeHidden");
            box->setProperty("twitchUid", uid);
            box->setChecked(hidden(uid));
            row->setVisible(valid(uid));
        }
    }

private:
    class Control final : public QCheckBox
    {
    public:
        explicit Control(QWidget *parent)
            : QCheckBox(uiText("Hide this user's ban badge in chat"), parent)
        {
            signals_.managedConnect(getApp()->getThemes()->updated, [this] { applyTheme(); });
            applyTheme();
        }

    private:
        void applyTheme()
        {
            auto *theme = getApp()->getThemes();
            auto outline = theme->window.text;
            outline.setAlpha(138);
            setStyleSheet(QStringLiteral(R"(
                QCheckBox { spacing: 6px; padding: 0; margin: 0; background: transparent; color: %1; }
                QCheckBox::indicator { width: 0.78em; height: 0.78em; border-radius: 3px;
                    border: 1px solid %5; background: %2; }
                QCheckBox::indicator:checked { image: url(:/buttons/menu-check-%3.svg);
                    border-color: %4; }
                QCheckBox::indicator:hover, QCheckBox::indicator:focus { border-color: %4; }
            )").arg(theme->window.text.name(), theme->window.background.name(),
                    theme->isLightTheme() ? QStringLiteral("light") : QStringLiteral("dark"),
                    theme->accent.name(), outline.name(QColor::HexArgb)));
        }

        pajlada::Signals::SignalHolder signals_;
    };

    static bool valid(const QString &uid)
    {
        if (uid.isEmpty() || uid.size() > 20 || uid.front() == u'0')
            return false;
        for (const auto c : uid)
            if (c < u'0' || c > u'9')
                return false;
        return true;
    }

    QString path_;
    QSet<QString> hidden_;
    QList<QPointer<QCheckBox>> controls_;
};

inline ChatBanVisibility &chatBanVisibility()
{
    static const auto path = [] {
        return QDir(getApp()->getPaths().settingsDirectory)
            .filePath("hidden-chat-ban-badges.ini");
    };
    if (getApp()->isTest())
    {
        // Several MockApplications can run in a single test process.
        static QString profile;
        static std::unique_ptr<ChatBanVisibility> fixture;
        const auto &directory = getApp()->getPaths().settingsDirectory;
        if (!fixture || profile != directory)
        {
            fixture = std::make_unique<ChatBanVisibility>(path());
            profile = directory;
        }
        return *fixture;
    }
    static ChatBanVisibility instance(path());
    return instance;
}

}  // namespace chatterino
