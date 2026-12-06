#pragma once

#include "providers/twitch/ModeratorExtension.hpp"
#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>
#include <optional>

namespace chatterino::automoderation {

enum class Kind { Words, RewardTimeout, RewardUntimeout };
enum class MatchMode { Substring, WholeWord, Exact, AllWords };
struct Rule {
    Kind kind = Kind::Words;
    QString trigger; // literal phrase or confirmed custom reward ID
    QString title;
    int seconds = 600;
    QString reason;
    bool enabled = true;
    QString moduleAction; // optional signed action preset; empty = legacy action
    QJsonObject moduleParameters;
    MatchMode matchMode = MatchMode::Substring;
    QString moduleMatcher; // optional signed matcher ID; never fall back to a substring
    QString group;
};
struct Config {
    QString roomId;
    bool enabled = false;
    bool dryRun = true;
    QStringList exceptions;
    QList<Rule> rules;
    QStringList groups;
};

// Preserve the existing preset format for older hosts, which must not
// accidentally execute a permanent ban as a timeout.
inline constexpr auto WordBanAction = "noctis-builtin-word-ban";
inline constexpr auto WordDeleteAction = "noctis-builtin-word-delete";
inline bool isWordBan(const Rule &rule)
{
    return rule.kind == Kind::Words && rule.moduleAction == WordBanAction;
}
inline bool isWordDelete(const Rule &rule)
{
    return rule.kind == Kind::Words && rule.moduleAction == WordDeleteAction;
}

inline QString login(QString value)
{
    value = value.trimmed();
    if (value.startsWith(u'@')) value.remove(0, 1);
    static const QRegularExpression re(QStringLiteral("\\A[A-Za-z0-9_]{2,25}\\z"));
    return re.match(value).hasMatch() ? value.toLower() : QString{};
}
// A reward has one target. Accept accompanying text without interpreting every
// word as a separate punishment target. A malformed leading @mention fails
// closed; do not fall through to a different person.
inline QString rewardTargetLogin(const QString &text)
{
    const auto value = text.trimmed();
    static const QRegularExpression first(
        QStringLiteral(R"(\A@?([A-Za-z0-9_]{2,25})(?=$|\s|[,;]|[!?]+(?=\s|$)|:(?=\s|$)|\.(?=\s|$)))"));
    if (const auto match = first.match(value); match.hasMatch())
        return login(match.captured(1));
    if (value.startsWith(u'@'))
        return {};
    // An explicit mention can follow explanatory text, but not occur inside
    // an email address, URL or another token.
    static const QRegularExpression mention(
        QStringLiteral(R"((?:\A|\s|\()@([^\s]+))"));
    const auto match = mention.match(value);
    if (!match.hasMatch())
        return {};
    auto token = match.captured(1);
    while (!token.isEmpty() && QStringLiteral(",;:!?().").contains(token.back()))
        token.chop(1);
    return login(token);
}
inline bool validId(const QString &value)
{
    static const QRegularExpression re(QStringLiteral("\\A[1-9][0-9]{0,19}\\z"));
    return re.match(value).hasMatch();
}
inline bool rewardId(const QString &value)
{
    static const QRegularExpression re(QStringLiteral("\\A[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}\\z"));
    return re.match(value).hasMatch();
}
inline bool protectedBadges(const QString &badges)
{
    for (const auto &badge : badges.split(u',', Qt::SkipEmptyParts))
    {
        const auto name = badge.section(u'/', 0, 0);
        if (name == u"moderator" || name == u"lead_moderator" || name == u"broadcaster" ||
            name == u"staff" || name == u"admin" || name == u"global_mod" || name == u"vip")
            return true;
    }
    return false;
}
enum class RoleSnapshot { Unknown, Ordinary, Protected };

// The same public channel roster used by /mods and /vips. Only a complete,
// valid response that also agrees with the actor's moderator role may
// substitute for a missing recent badge observation. Never persist it.
inline RoleSnapshot checkRoleSnapshot(const QJsonArray &mods, const QJsonArray &vips,
                                      const QString &actorId, const QString &roomId,
                                      const QString &targetId, const QString &targetLogin)
{
    if (!validId(actorId) || !validId(roomId) || !validId(targetId) ||
        login(targetLogin) != targetLogin || targetLogin.isEmpty())
        return RoleSnapshot::Unknown;
    QSet<QString> ids, names;
    bool actorVerified = actorId == roomId;
    bool targetProtected = false;
    for (const auto *list : {&mods, &vips})
    {
        if (list->size() > 10000) return RoleSnapshot::Unknown;
        for (const auto &value : *list)
        {
            if (!value.isObject()) return RoleSnapshot::Unknown;
            const auto row = value.toObject();
            const auto id = row.value("id").toString();
            const auto name = login(row.value("login").toString());
            if (!validId(id) || name.isEmpty() || ids.contains(id) || names.contains(name))
                return RoleSnapshot::Unknown;
            ids.insert(id); names.insert(name);
            if (id == actorId && list == &mods) actorVerified = true;
            if (id == targetId) targetProtected = true;
            if (name == targetLogin && id != targetId) return RoleSnapshot::Unknown;
        }
    }
    if (targetProtected) return RoleSnapshot::Protected;
    return actorVerified ? RoleSnapshot::Ordinary : RoleSnapshot::Unknown;
}
inline bool validRule(const Rule &r)
{
    if (!r.moduleMatcher.isEmpty() &&
        (r.kind != Kind::Words || r.matchMode != MatchMode::Substring ||
         !moderatorextension::validActionId(r.moduleMatcher)))
        return false;
    if (int(r.matchMode) < int(MatchMode::Substring) ||
        int(r.matchMode) > int(MatchMode::AllWords) ||
        (r.kind != Kind::Words && r.matchMode != MatchMode::Substring))
        return false;
    if ((r.moduleAction == WordBanAction || r.moduleAction == WordDeleteAction) &&
        (r.kind != Kind::Words || !r.moduleParameters.isEmpty()))
        return false;
    static const QRegularExpression profile(QStringLiteral("\\A[a-z][a-z0-9-]{0,39}\\z"));
    if(!r.moduleAction.isEmpty() &&
       (r.kind==Kind::RewardUntimeout || !profile.match(r.moduleAction).hasMatch() ||
        r.moduleParameters.size()>24 || QJsonDocument(r.moduleParameters).toJson(QJsonDocument::Compact).size()>8192))return false;
    return r.reason.size() <= 300 && r.title.size() <= 120 &&
        (r.kind == Kind::Words ? !r.trigger.simplified().isEmpty() && r.trigger.size() <= 200
                               : rewardId(r.trigger)) &&
        (r.kind == Kind::RewardUntimeout || (r.seconds >= 1 && r.seconds <= 86400));
}
inline bool containsWholePhrase(const QString &text, const QString &phrase)
{
    if (phrase.isEmpty()) return false;
    // Unicode letters, marks, numbers and connector punctuation belong to
    // words. Punctuation and whitespace otherwise delimit literal matches.
    const QRegularExpression boundary(
        QStringLiteral(R"((?<![\p{L}\p{M}\p{N}\p{Pc}])%1(?![\p{L}\p{M}\p{N}\p{Pc}]))")
            .arg(QRegularExpression::escape(phrase)));
    return boundary.match(text).hasMatch();
}
inline bool matchesWordRule(const Rule &rule, const QString &foldedText)
{
    const auto phrase = rule.trigger.toCaseFolded();
    switch (rule.matchMode)
    {
        case MatchMode::Substring: return foldedText.contains(phrase);
        case MatchMode::WholeWord: return containsWholePhrase(foldedText, phrase);
        case MatchMode::Exact: return foldedText.trimmed() == phrase.trimmed();
        case MatchMode::AllWords:
        {
            const auto words = phrase.simplified().split(u' ', Qt::SkipEmptyParts);
            if (words.isEmpty()) return false;
            for (const auto &word : words)
                if (!containsWholePhrase(foldedText, word)) return false;
            return true;
        }
    }
    return false;
}
inline std::optional<Rule> match(const Config &c, const QString &text, const QString &reward,
                                const moderatorextension::Bundle *bundle=nullptr,
                                const QString &source=QStringLiteral("message"))
{
    if (!c.enabled) return {};
    // A reward message is never also interpreted as a word-rule violation.
    const auto key = text.toCaseFolded();
    for (const auto &rule : c.rules)
    {
        if (!rule.enabled || !validRule(rule)) continue;
        // Old custom reward presets remain in the profile for manual
        // conversion, but can no longer trigger invisible actions.
        if (rule.kind != Kind::Words && !rule.moduleAction.isEmpty()) continue;
        if (!reward.isEmpty())
        {
            if (rule.kind != Kind::Words && rule.trigger.compare(reward, Qt::CaseInsensitive) == 0)
                return rule;
        }
        else if (rule.kind == Kind::Words)
        {
            // A normal mute or delete rule cannot consume a held event
            // before a later rule which explicitly handles AutoMod.
            if(source==QStringLiteral("held") && !isWordBan(rule) &&
               (rule.moduleAction.isEmpty() || isWordDelete(rule)))continue;
            if(bundle && !rule.moduleAction.isEmpty() && !isWordBan(rule) && !isWordDelete(rule))
            {
                const auto action=bundle->rewardAction(rule.moduleAction);
                if(!action || !action->sources.contains(source))continue;
            }
            if (!rule.moduleMatcher.isEmpty())
            {
                const auto matcher=bundle?bundle->wordMatcher(rule.moduleMatcher):std::nullopt;
                if(matcher && moderatorextension::matches(*matcher,text,rule.trigger,source))
                    return rule;
            }
            else if(matchesWordRule(rule,key))
                return rule;
        }
    }
    return {};
}
inline bool validGroupName(const QString &name)
{
    if (name.isEmpty() || name.size() > 64 || name != name.trimmed())
        return false;
    for (const auto character : name)
    {
        const auto category = character.category();
        if (category == QChar::Other_Control || category == QChar::Separator_Line ||
            category == QChar::Separator_Paragraph)
            return false;
    }
    return true;
}

inline QString groupKey(const QString &name)
{
    return name.trimmed().toCaseFolded();
}

inline bool validate(const Config &c)
{
    if (!validId(c.roomId) || c.exceptions.size() > 100) return false;
    QSet<QString> groups;
    groups.reserve(c.groups.size());
    for (const auto &name : c.groups)
    {
        const auto key = groupKey(name);
        if (!validGroupName(name) || groups.contains(key))
            return false;
        groups.insert(key);
    }
    QSet<QString> seen;
    seen.reserve(c.rules.size());
    for (const auto &r : c.rules)
    {
        if (!validRule(r)) return false;
        if (!r.group.isEmpty() &&
            (r.kind != Kind::Words || !validGroupName(r.group) ||
             !groups.contains(groupKey(r.group))))
            return false;
        const auto key = QString(r.kind == Kind::Words ? u"word:" : u"reward:") + r.trigger.toCaseFolded();
        if (seen.contains(key)) return false;
        seen.insert(key);
    }
    for (const auto &name : c.exceptions)
        if (login(name) != name) return false;
    return true;
}
inline QJsonObject encode(const Config &c)
{
    QJsonArray rules;
    for (const auto &r : c.rules)
    {
        QJsonObject object{{"kind", int(r.kind)}, {"trigger",r.trigger}, {"title",r.title},
            {"seconds",r.seconds}, {"reason",r.reason}, {"enabled",r.enabled}};
        if(!r.moduleAction.isEmpty())
        {
            // A client predating presets must not silently execute a preset as
            // a fixed timeout. Old rules retain exactly their old representation.
            object["enabled"]=false;
            object["moduleAction"]=r.moduleAction;
            object["moduleEnabled"]=r.enabled;
            if(!r.moduleParameters.isEmpty())object["moduleParameters"]=r.moduleParameters;
        }
        if (r.matchMode != MatchMode::Substring)
        {
            // Older clients only know substring matching. An old host must
            // not punish a broader set of messages when opening this file.
            object["matchMode"] = int(r.matchMode);
            object["matchEnabled"] = r.enabled;
            object["enabled"] = false;
            if (!r.moduleAction.isEmpty()) object["moduleEnabled"] = false;
        }
        if (!r.moduleMatcher.isEmpty())
        {
            object["moduleMatcher"]=r.moduleMatcher;
            object["matcherEnabled"]=r.enabled;
            object["enabled"]=false;
            if(!r.moduleAction.isEmpty())object["moduleEnabled"]=false;
        }
        if (!r.group.isEmpty())
            object["group"] = r.group;
        rules.append(object);
    }
    QJsonObject result{{"roomId",c.roomId},{"enabled",c.enabled},{"dryRun",c.dryRun},
            {"exceptions",QJsonArray::fromStringList(c.exceptions)},{"rules",rules}};
    if (!c.groups.isEmpty())
        result["groups"] = QJsonArray::fromStringList(c.groups);
    return result;
}
inline std::optional<Config> decode(const QJsonObject &obj)
{
    Config c{obj.value("roomId").toString(), obj.value("enabled").toBool(false),
             obj.value("dryRun").toBool(true)};
    QHash<QString, QString> groupNames;
    if (const auto groups = obj.value("groups"); !groups.isUndefined())
    {
        if (!groups.isArray()) return {};
        for (const auto &value : groups.toArray())
        {
            if (!value.isString()) return {};
            const auto group = value.toString().trimmed();
            c.groups.append(group);
            groupNames.insert(groupKey(group), group);
        }
    }
    for (const auto &value : obj.value("exceptions").toArray())
        c.exceptions.append(value.toString());
    for (const auto &value : obj.value("rules").toArray())
    {
        auto r = value.toObject();
        const int kind = r.value("kind").toInt(-1);
        if (kind < 0 || kind > 2) return {};
        const auto profile=r.value("moduleAction").toString();
        const int mode = r.value("matchMode").toInt(0);
        if (mode < int(MatchMode::Substring) || mode > int(MatchMode::AllWords) ||
            (r.contains("matchMode") && (!r.value("matchMode").isDouble() ||
             r.value("matchMode").toDouble() != mode ||
             (mode != 0 && !r.value("matchEnabled").isBool())))) return {};
        const auto matcher=r.value("moduleMatcher").toString();
        if(r.contains("moduleMatcher") &&
           (matcher.isEmpty() || !r.value("matcherEnabled").isBool() || mode!=0))
            return {};
        const bool enabled = !matcher.isEmpty()?r.value("matcherEnabled").toBool(false):
            mode != 0 ? r.value("matchEnabled").toBool(false) :
            (profile.isEmpty()?r.value("enabled").toBool(true):r.value("moduleEnabled").toBool(false));
        const auto storedGroup = r.value("group");
        if (!storedGroup.isUndefined() && !storedGroup.isString())
            return {};
        const auto group = storedGroup.toString().trimmed();
        c.rules.append(Rule{Kind(kind),r.value("trigger").toString(),r.value("title").toString(),
            r.value("seconds").toInt(600),r.value("reason").toString(),
            enabled,profile,r.value("moduleParameters").toObject(),MatchMode(mode),matcher,
            groupNames.value(groupKey(group), group)});
    }
    return validate(c) ? std::optional<Config>(std::move(c)) : std::nullopt;
}
inline bool freshEvent(qint64 eventMs, qint64 nowMs)
{
    return eventMs > 0 && eventMs <= nowMs + 5000 && nowMs - eventMs <= 30000;
}
inline QDateTime heldTimestamp(const QString &input)
{
    // EventSub timestamps may carry nanosecond precision. Qt uses ms.
    static const QRegularExpression timestamp(QStringLiteral(
        R"(\A(\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2})(?:\.(\d{1,9}))?(Z|[+-]\d{2}:\d{2})\z)"));
    const auto match = timestamp.match(input);
    if (!match.hasMatch()) return {};
    return QDateTime::fromString(match.captured(1) + u'.' +
        match.captured(2).left(3).leftJustified(3,u'0') + match.captured(3),
        Qt::ISODateWithMs);
}
// Only consider a confirmed finite timeout that has not essentially expired.
inline bool canRemoveTimeout(qint64 until, qint64 now)
{
    return until > now + 1000;
}
} // namespace chatterino::automoderation
