// SPDX-License-Identifier: MIT
#include "providers/twitch/EventReplies.hpp"
#include "providers/twitch/AutoReplyDelay.hpp"

#include "Application.hpp"
#include "common/UiLanguage.hpp"
#include "providers/twitch/AutoModerationRules.hpp"
#include "providers/twitch/ModeratorExtension.hpp"
#include "providers/twitch/RepeatCommand.hpp"
#include "providers/twitch/ReplyVariants.hpp"
#include "singletons/Paths.hpp"

#include <QDir>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>

#include <algorithm>
#include <utility>

namespace chatterino::eventreply {
namespace {

constexpr int MAX_RULES = 512;
constexpr qint64 MAX_FILE_SIZE = 1024 * 1024;
constexpr int MAX_GIFT_THRESHOLD = 10000;

const QHash<QString, Kind> &kinds()
{
    static const QHash<QString, Kind> values{
        {"reward", Kind::Reward},
        {"paid_subscription", Kind::PaidSubscription},
        {"gift_batch", Kind::GiftBatch},
        {"raid", Kind::Raid},
    };
    return values;
}

QString pathFor(const QString &accountId)
{
    if (!automoderation::validId(accountId))
    {
        return {};
    }
    return QDir(getApp()->getPaths().settingsDirectory)
        .filePath("noctis-event-replies-" + accountId + ".json");
}

bool validText(const QString &text)
{
    static const QRegularExpression controls(QStringLiteral("[\\x00-\\x1f\\x7f]"));
    return !text.isEmpty() && text.size() <= 500 && !text.startsWith(u'/') &&
           !text.startsWith(u'.') && repeatcommand::validOutput(text) &&
           !controls.match(text).hasMatch();
}

bool validRule(const Rule &rule)
{
    return automoderation::validId(rule.roomId) && !kinds().key(rule.kind).isEmpty() &&
           (rule.kind == Kind::Reward ? automoderation::rewardId(rule.rewardId)
                                      : rule.rewardId.isEmpty()) &&
           rule.delaySeconds >= 0 && rule.delaySeconds <= autoreply::MaxDelaySeconds &&
           rule.repeats >= 1 && rule.repeats <= repeatcommand::MaxMessages &&
           rule.minimumGifts >= 1 && rule.minimumGifts <= MAX_GIFT_THRESHOLD &&
           (rule.presetId.isEmpty() ||
            moderatorextension::validActionId(rule.presetId)) &&
           validText(rule.text.trimmed()) &&
           std::ranges::all_of(rule.replyVariants, validText);
}

QString ruleKey(const Rule &rule)
{
    return rule.roomId + u'/' + kinds().key(rule.kind) + u'/' + rule.rewardId.toLower();
}

QString normalizeVariables(QString text, Kind kind)
{
    // Older localized editors advertised translated variable names.
    if (kind == Kind::Raid)
    {
        return text.replace("{рейдер}", "{raider}").replace("{зрителей}", "{viewers}");
    }
    text.replace("{ник}", "{user}");
    if (kind == Kind::GiftBatch)
    {
        text.replace("{количество}", "{count}");
    }
    return text;
}

std::optional<Rule> decodeRule(const QJsonValue &value)
{
    const auto item = value.toObject();
    const auto type = kinds().constFind(item.value("kind").toString());
    if (type == kinds().cend() || !item.value("enabled").isBool())
    {
        return {};
    }
    Rule rule{item.value("roomId").toString(), type.value(),
              item.value("rewardId").toString().toLower(),
              normalizeVariables(item.value("text").toString(), type.value()),
              item.value("repeats").toInt(),
              item.value("minimumGifts").toInt(), item.value("enabled").toBool(),
              item.value("presetId").toString()};
    rule.delaySeconds = std::clamp(item.value("delaySeconds").toInt(), 0, autoreply::MaxDelaySeconds);
    rule.replyVariants = replyvariants::fromJson(item.value("replyVariants").toArray());
    for (auto &variant : rule.replyVariants)
        variant = normalizeVariables(std::move(variant), rule.kind);
    return validRule(rule) ? std::optional<Rule>(std::move(rule)) : std::nullopt;
}

std::optional<Rules> readRules(const QString &path)
{
    QFile file(path);
    if (!file.exists())
    {
        return Rules{};
    }
    if (!file.open(QIODevice::ReadOnly) || file.size() > MAX_FILE_SIZE)
    {
        return {};
    }
    const auto object = QJsonDocument::fromJson(file.readAll()).object();
    const auto data = object.value("rules");
    if (object.value("schema").toInt() != 1 || !data.isArray())
    {
        return {};
    }
    const auto entries = data.toArray();
    if (entries.size() > MAX_RULES)
    {
        return {};
    }
    Rules rules;
    QSet<QString> keys;
    for (const auto &entry : entries)
    {
        auto rule = decodeRule(entry);
        if (!rule || keys.contains(ruleKey(*rule)))
        {
            return {};
        }
        keys.insert(ruleKey(*rule));
        rules.append(std::move(*rule));
    }
    return rules;
}

QHash<QString, std::optional<Rules>> &ruleCache()
{
    static QHash<QString, std::optional<Rules>> cache;
    return cache;
}

Rule fromPreset(const moderatorextension::EventReplyPreset &preset)
{
    const auto kind = kinds().value(preset.kind);
    return {preset.roomId, kind, preset.rewardId,
            normalizeVariables(preset.text, kind), preset.repeats,
            preset.minimumGifts, false, preset.id};
}

}  // namespace

Rules loadRules(const QString &accountId)
{
    const auto path = pathFor(accountId);
    if (path.isEmpty())
    {
        return {};
    }
    auto &cache = ruleCache();
    if (!cache.contains(path))
    {
        cache.insert(path, readRules(path));
    }
    return cache.value(path).value_or(Rules{});
}

QString saveRules(const QString &accountId, const Rules &rules)
{
    const auto path = pathFor(accountId);
    const auto ioError = uiText("Event reply rules could not be saved.");
    if (path.isEmpty() || rules.size() > MAX_RULES || !readRules(path))
    {
        return ioError;
    }
    QSet<QString> keys;
    QJsonArray entries;
    auto normalized = rules;
    for (auto &rule : normalized)
    {
        rule.text = normalizeVariables(rule.text.trimmed(), rule.kind);
        for (auto &variant : rule.replyVariants)
            variant = normalizeVariables(variant.trimmed(), rule.kind);
        if (!validRule(rule))
        {
            return uiText("Check the event, message and number of sends.");
        }
        const auto key = ruleKey(rule);
        if (keys.contains(key))
        {
            return uiText("Only one rule is allowed for each event or reward in a channel.");
        }
        keys.insert(key);
        entries.append(QJsonObject{
            {"roomId", rule.roomId},
            {"kind", kinds().key(rule.kind)},
            {"rewardId", rule.rewardId.toLower()},
            {"text", rule.text},
            {"replyVariants", QJsonArray::fromStringList(rule.replyVariants)},
            {"repeats", rule.repeats},
            {"delaySeconds", rule.delaySeconds},
            {"minimumGifts", rule.minimumGifts},
            {"enabled", rule.enabled},
            {"presetId", rule.presetId},
        });
    }
    const auto bytes = QJsonDocument(
        QJsonObject{{"schema", 1}, {"rules", entries}}).toJson();
    QSaveFile file(path);
    if (bytes.size() > MAX_FILE_SIZE || !file.open(QIODevice::WriteOnly) ||
        file.write(bytes) != bytes.size() || !file.commit())
    {
        return ioError;
    }
    ruleCache().insert(path, std::move(normalized));
    return {};
}

QList<Preset> presets(const QString &roomId)
{
    QList<Preset> result;
    for (const auto &preset : moderatorextension::active().eventReplyPresets)
    {
        if (preset.roomId == roomId)
        {
            result.append({preset.id, preset.title.localized(), fromPreset(preset)});
        }
    }
    return result;
}

std::optional<Rule> resolve(const Rule &rule)
{
    if (rule.presetId.isEmpty())
    {
        return rule;
    }
    const auto &presets = moderatorextension::active().eventReplyPresets;
    const auto preset = std::ranges::find(presets, rule.presetId,
                                          &moderatorextension::EventReplyPreset::id);
    if (preset == presets.end())
    {
        return {};
    }
    auto current = fromPreset(*preset);
    if (ruleKey(current) != ruleKey(rule))
    {
        return {};
    }
    current.enabled = rule.enabled;
    return current;
}

std::optional<Rule> match(const Rules &rules, const Event &event)
{
    const auto it = std::ranges::find_if(rules, [&](const Rule &rule) {
        return rule.enabled && rule.roomId == event.roomId &&
               rule.kind == event.kind &&
               (event.kind != Kind::Reward ||
                rule.rewardId.compare(event.rewardId, Qt::CaseInsensitive) == 0);
    });
    if (it == rules.end())
    {
        return {};
    }
    auto rule = resolve(*it);
    if (rule && event.kind == Kind::GiftBatch &&
        event.count < rule->minimumGifts)
    {
        return {};
    }
    return rule;
}

QString render(const QString &text, const Event &event)
{
    auto result = normalizeVariables(text.trimmed(), event.kind);
    if (event.kind == Kind::Raid)
    {
        result.replace("{raider}", event.user)
            .replace("{viewers}", QString::number(event.count));
    }
    else
    {
        result.replace("{user}", event.user);
    }
    if (event.kind == Kind::GiftBatch)
    {
        result.replace("{count}", QString::number(event.count));
    }
    return validText(result) ? result : QString{};
}

QString renderReply(const Rule &rule, const Event &event)
{
    return replyvariants::choose(rule.text, rule.replyVariants,
        [&event](const QString &text) { return render(text, event); });
}

}  // namespace chatterino::eventreply
