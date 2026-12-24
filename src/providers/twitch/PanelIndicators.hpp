#pragma once

#include "Application.hpp"
#include "common/UiLanguage.hpp"
#include "providers/twitch/eventsub/HeldQueue.hpp"
#include "singletons/Paths.hpp"

#include <QAction>
#include <QMenu>
#include <QDir>
#include <memory>

namespace chatterino { class TwitchChannel; }
#include <QElapsedTimer>
#include <QSettings>

namespace chatterino::panelindicators {

void watchMenu(QMenu *menu, QAction *action, std::shared_ptr<TwitchChannel> channel);

// Only GUI thread; an unseen queue or an expired snapshot is not a zero.
struct Pending {
    int count = -1;
    bool more = false;
    QElapsedTimer age;
};

inline auto &snapshots()
{
    static QHash<QPair<QString, QString>, Pending> values;
    return values;
}

inline void remember(const QString &room, const QString &actor, int count, bool more = false)
{
    auto &cache = snapshots();
    if (cache.size() >= 128 && !cache.contains({room, actor}))
        cache.erase(cache.begin());
    auto &item = cache[{room, actor}];
    item.count = count;
    item.more = more;
    item.age.start();
}

inline QSettings settings()
{
    return QSettings(QDir(getApp()->getPaths().settingsDirectory)
                         .filePath("moderation-panel.ini"), QSettings::IniFormat);
}

inline bool enabled(const QString &key)
{
    return settings().value(key, true).toBool();
}

inline QString title(const QString &room, const QString &actor)
{
    const auto pending = snapshots().value({room, actor});
    const int appeals = enabled("requests") && pending.age.isValid() && pending.age.elapsed() < 90000
                            ? std::max(pending.count, 0) : 0;
    const int held = enabled("held") ? heldqueue::pendingCount(room, actor) : 0;
    const int count = held + appeals;
    auto title = uiText("Moderation workspace");
    if (count > 0)
        title += QStringLiteral("  ·  %1").arg(count);
    if (appeals && pending.more) title += QChar(u'+');
    return title;
}

} // namespace chatterino::panelindicators
