#pragma once

#include <QCache>
#include <QJsonObject>
#include <QList>
#include <QRandomGenerator>
#include <QStringList>

#include <optional>

namespace chatterino::automoderation {

enum class SpamAction { Delete, Timeout, Ban };
enum class SpamResult { None, Warn, Punish };

enum class SpamStep { Counted, Changed, Expired, AlreadyWarned, Duplicate, Late, Empty };
struct SpamProgress {
    SpamStep step = SpamStep::Counted;
    int count = 0;
    int threshold = 0;
};

struct AntiSpamConfig {
    bool warn = false;
    bool punish = false;
    bool consecutive = true;
    bool ignoreCase = true;
    bool ignoreSpaces = true;
    bool ignoreInvisible = true;
    bool ignoreSevenTVOnly = true;
    int windowSeconds = 30;
    int warnAt = 3;
    int punishAt = 5;
    int timeoutSeconds = 30;
    QString warning;
    QString reason;
    SpamAction action = SpamAction::Timeout;

    bool operator==(const AntiSpamConfig &) const = default;

    // Thresholds, time windows and output text are evaluated on the next
    // message. Never reuse differently normalized or warning-only samples
    // to start issuing new punishments.
    bool compatibleWith(const AntiSpamConfig &next) const
    {
        return (next.warn || next.punish) && (!next.punish || this->punish) &&
               this->consecutive == next.consecutive &&
               this->ignoreCase == next.ignoreCase &&
               this->ignoreSpaces == next.ignoreSpaces &&
               this->ignoreInvisible == next.ignoreInvisible &&
               this->ignoreSevenTVOnly == next.ignoreSevenTVOnly;
    }

    bool validWarning() const
    {
        const auto lines = this->warning.split(u'\n');
        if (lines.size() > 10 || (this->warn && this->warning.trimmed().isEmpty()))
            return false;
        for (const auto &line : lines)
        {
            const auto plain = line.trimmed();
            if (line.size() > 420 || line.contains(u'\r') || line.contains(QChar::Null) ||
                plain.startsWith(u'/') || plain.startsWith(u'.'))
                return false;
        }
        return true;
    }

    bool valid() const
    {
        return this->windowSeconds >= 1 && this->windowSeconds <= 600 &&
               this->warnAt >= 2 && this->warnAt <= 100 &&
               this->punishAt >= 2 && this->punishAt <= 100 &&
               (!this->warn || !this->punish || this->warnAt < this->punishAt) &&
               this->timeoutSeconds >= 1 && this->timeoutSeconds <= 1209600 &&
               this->reason.size() <= 300 && this->action >= SpamAction::Delete &&
               this->action <= SpamAction::Ban && this->validWarning();
    }

    QString renderWarning(const QString &user) const
    {
        QStringList variants;
        for (const auto &line : this->warning.split(u'\n'))
            if (!line.trimmed().isEmpty())
                variants.append(line.trimmed());
        if (variants.isEmpty())
            return {};
        auto text = variants.at(QRandomGenerator::global()->bounded(int(variants.size())));
        text.replace(QStringLiteral("{user}"), user);
        text.replace(QStringLiteral("{count}"), QString::number(this->warnAt));
        text.replace(QStringLiteral("{seconds}"), QString::number(this->windowSeconds));
        if (text.size() > 500 || text.startsWith(u'/') || text.startsWith(u'.'))
            return {};
        return text;
    }

    QJsonObject encode() const
    {
        return {{"warn", warn}, {"punish", punish}, {"consecutive", consecutive},
                {"ignoreCase", ignoreCase}, {"ignoreSpaces", ignoreSpaces},
                {"ignoreInvisible", ignoreInvisible}, {"windowSeconds", windowSeconds},
                {"ignoreSevenTVOnly", ignoreSevenTVOnly},
                {"warnAt", warnAt}, {"punishAt", punishAt}, {"timeoutSeconds", timeoutSeconds},
                {"warning", warning}, {"reason", reason}, {"action", int(action)}};
    }

    static std::optional<AntiSpamConfig> decode(const QJsonObject &obj)
    {
        AntiSpamConfig c;
        c.warn = obj.value("warn").toBool();
        c.punish = obj.value("punish").toBool();
        c.consecutive = obj.value("consecutive").toBool();
        c.ignoreCase = obj.value("ignoreCase").toBool();
        c.ignoreSpaces = obj.value("ignoreSpaces").toBool();
        c.ignoreInvisible = obj.value("ignoreInvisible").toBool();
        c.windowSeconds = obj.value("windowSeconds").toInt();
        c.ignoreSevenTVOnly = obj.value("ignoreSevenTVOnly").toBool(true);
        c.warnAt = obj.value("warnAt").toInt();
        c.punishAt = obj.value("punishAt").toInt();
        c.timeoutSeconds = obj.value("timeoutSeconds").toInt();
        c.warning = obj.value("warning").toString();
        c.reason = obj.value("reason").toString();
        c.action = SpamAction(obj.value("action").toInt(-1));
        // Never reinterpret a missing or malformed action as a real punishment.
        auto fields = c.encode();
        // The first anti-spam profiles predate the 7TV checkbox.
        if (!obj.contains("ignoreSevenTVOnly"))
            fields.remove("ignoreSevenTVOnly");
        for (auto it = fields.begin(); it != fields.end(); ++it)
            if (obj.value(it.key()) != it.value())
                return {};
        if (!c.valid())
            return {};
        return c;
    }
};

// One instance per signed-in moderator. Only repeated message IDs and the
// bounded rolling window are kept in process, never written to the journal.
class SpamDetector
{
    struct Series {
        QString text;
        QList<qint64> times;
        bool warned = false;
    };
    QCache<QString, Series> series_{16384};
    QCache<QString, bool> seen_{32768};

public:
    void clear()
    {
        this->series_.clear();
        this->seen_.clear();
    }

    // Keep delivery IDs separate. Replaying a Twitch event after a settings
    // change must not count it a second time.
    void clearRoom(const QString &room)
    {
        const auto prefix = room + u'/';
        const auto viewer = QStringLiteral("viewer/") + prefix;
        for (const auto &key : this->series_.keys())
            if (key.startsWith(prefix) || key.startsWith(viewer))
                this->series_.remove(key);
    }

    SpamResult observe(const AntiSpamConfig &c, const QString &actor,
                       const QString &event, QString text, qint64 at,
                       SpamProgress *progress = nullptr)
    {
        if (progress)
            *progress = {};
        if ((!c.warn && !c.punish) || event.isEmpty())
            return SpamResult::None;
        if (this->seen_.contains(event))
        {
            if (progress) progress->step = SpamStep::Duplicate;
            return SpamResult::None;
        }
        this->seen_.insert(event, new bool(true));
        if (c.ignoreInvisible)
        {
            text.removeIf([](QChar ch) {
                return ch.category() == QChar::Other_Format || ch == u'\u2800';
            });
        }
        if (c.ignoreSpaces)
            text = text.simplified();
        if (c.ignoreCase)
            text = text.toCaseFolded();

        // actor is "room ID/user ID". In non-consecutive mode each distinct
        // text has an independent window, so interleaving cannot evade it.
        const auto key = c.consecutive ? actor : actor + u'/' + text;
        auto *s = this->series_.object(key);
        if (s && !s->times.isEmpty() && at < s->times.back())
        {
            if (progress) progress->step = SpamStep::Late;
            return SpamResult::None;
        }
        if (text.isEmpty())
        {
            if (progress) progress->step = SpamStep::Empty;
            if (c.consecutive)
                this->series_.remove(key);
            return SpamResult::None;
        }
        if (!s)
        {
            s = new Series;
            this->series_.insert(key, s);
        }
        if (c.consecutive && s->text != text)
        {
            if (progress && !s->times.isEmpty())
                progress->step = SpamStep::Changed;
            s->text = std::move(text);
            s->times.clear();
        }
        const auto oldest = at - qint64(c.windowSeconds) * 1000;
        while (!s->times.isEmpty() && s->times.front() < oldest)
        {
            if (progress) progress->step = SpamStep::Expired;
            s->times.removeFirst();
        }
        if (s->times.isEmpty())
            s->warned = false;
        s->times.append(at);
        if (progress)
        {
            progress->count = int(s->times.size());
            progress->threshold = c.warn && !s->warned ? c.warnAt :
                                  c.punish ? c.punishAt : 0;
            if (s->warned)
                progress->step = SpamStep::AlreadyWarned;
        }
        if (c.punish && s->times.size() >= c.punishAt)
        {
            this->series_.remove(key);
            return SpamResult::Punish;
        }
        if (c.warn && !s->warned && s->times.size() >= c.warnAt)
        {
            s->warned = true;
            return SpamResult::Warn;
        }
        // Preserve enough timestamps for a later threshold increase.
        if (s->times.size() > 100)
            s->times.removeFirst();
        return SpamResult::None;
    }
};

}  // namespace chatterino::automoderation
