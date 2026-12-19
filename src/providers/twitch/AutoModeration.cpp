#include "providers/twitch/AutoModeration.hpp"
#include "providers/twitch/AntiSpamPage.hpp"
#include "providers/twitch/AutoModerationRules.hpp"
#include "providers/twitch/AutoModerationJournal.hpp"
#include "providers/twitch/AutoModerationTable.hpp"
#include "providers/twitch/EventReplyPage.hpp"
#include "providers/twitch/ModeratorAutoReplies.hpp"
#include "providers/twitch/ModeratorExtension.hpp"
#include "providers/twitch/AutomationDialog.hpp"
#include "Application.hpp"
#include "common/UiLanguage.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "providers/IvrApi.hpp"
#include "providers/moltorino/MoltorinoAuth.hpp"
#include "providers/seventv/SeventvEmotes.hpp"
#include "providers/seventv/SeventvPersonalEmotes.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "providers/twitch/TwitchChannel.hpp"
#include "providers/twitch/TwitchIrcServer.hpp"
#include "providers/twitch/api/Helix.hpp"
#include "providers/twitch/api/TwitchGql.hpp"
#include "singletons/Fonts.hpp"
#include "singletons/Paths.hpp"
#include "singletons/Settings.hpp"
#include "singletons/Theme.hpp"
#include "widgets/dialogs/MoltorinoDialogTheme.hpp"
#include "widgets/helper/MenuStyle.hpp"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFormLayout>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QItemSelectionModel>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QQueue>
#include <QSaveFile>
#include <QScrollArea>
#include <QScreen>
#include <QSet>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTableWidget>
#include <QTabWidget>
#include <QTabBar>
#include <QTimer>
#include <QVBoxLayout>
#include <memory>
#include <algorithm>
#include <boost/signals2/connection.hpp>

namespace chatterino {
namespace {
using namespace automoderation;
const qint64 sessionStart = QDateTime::currentMSecsSinceEpoch();

// Resolve original, case-sensitive codes before spam text normalization.
// Only locally known 7TV emotes qualify. Twitch-tagged emotes are handled
// by the caller so an overlapping name cannot exempt a native Twitch emote.
bool onlySevenTVEmotes(const TwitchChannel &channel, const QString &sender,
                       QString text, bool ignoreInvisible)
{
    if (ignoreInvisible)
        text.removeIf([](QChar ch) {
            return ch.category() == QChar::Other_Format || ch == u'\u2800';
        });
    const auto *global = getApp()->getSeventvEmotes();
    const auto *personal = getApp()->getSeventvPersonalEmotes();
    auto remaining = QStringView{text}.trimmed();
    if (remaining.isEmpty())
        return false;
    while (!remaining.isEmpty())
    {
        qsizetype length = 0;
        while (length < remaining.size() && !remaining[length].isSpace())
            ++length;
        const EmoteNameView code{remaining.first(length)};
        if (!channel.seventvEmote(code) && !(global && global->globalEmote(code)) &&
            !(personal && personal->getEmoteForTwitchUser(sender, code)))
            return false;
        remaining = remaining.sliced(length).trimmed();
    }
    return true;
}

struct SeenTarget {
    QString login;
    bool protectedRole = true;
    qint64 seenAt = 0;
};
struct TimeoutEvidence {
    qint64 until = 0;
    qint64 observedAt = 0;
    std::weak_ptr<TwitchChannel> source;
};
struct State {
    QString uid;
    bool healthy = true;
    quint64 generation = 0;
    QHash<QString, Config> configs;
    ActionHistory history;
    std::shared_ptr<ActionLog> log;
    QJsonArray legacy;
    ActionGate gate;
    // A warning must never consume the moderation slot for the next repeat.
    ActionGate warningGate;
    SpamDetector spam;
    QHash<QString, SeenTarget> roles;
    QHash<QString, TimeoutEvidence> timeouts;
    QHash<QString, qint64> timeoutEvidenceFloor;
};
QHash<QString, std::shared_ptr<State>> states;
boost::signals2::scoped_connection accountChanged;
AccountController *watchedAccounts = nullptr;
AutoModerationRoleFetcher fixtureRoleFetcher;

QString activeUid()
{
    const auto account = getApp()->getAccounts()->twitch.getCurrent();
    return account && !account->isAnon() ? account->getUserId() : QString{};
}
QString path(const QString &uid)
{
    return QDir(getApp()->getPaths().settingsDirectory)
        .filePath(QStringLiteral("noctis-auto-moderation-") + uid + ".json");
}
std::shared_ptr<State> stateFor(const QString &uid)
{
    if (!validId(uid)) return {};
    auto *accounts = getApp()->getAccounts();
    if (accounts != watchedAccounts || !accountChanged.connected())
    {
        watchedAccounts = accounts;
        accountChanged = accounts->twitch.currentUserChanged.connect([]{
            for (auto &state : states)
            {
                ++state->generation;
                state->roles.clear();
                state->spam.clear();
                state->timeouts.clear();
                state->timeoutEvidenceFloor.clear();
            }
        });
    }
    if (auto old = states.value(uid)) return old;
    auto state = std::make_shared<State>();
    state->uid = uid;
    states.insert(uid, state);
    state->log = std::make_shared<ActionLog>(path(uid));
    QFile file(path(uid));
    if (!file.exists())
    {
        state->healthy = state->log->load({}, state->history);
        return state;
    }
    if (!file.open(QIODevice::ReadOnly) || file.size() > 4 * 1024 * 1024)
    {
        state->healthy = false; return state;
    }
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(file.readAll(), &error);
    const auto object = document.object();
    if (error.error != QJsonParseError::NoError || !document.isObject() ||
        object.value("schema").toInt() != 1 || !object.value("channels").isObject() ||
        !object.value("journal").isArray())
    {
        state->healthy = false; return state;
    }
    const auto configs = object.value("channels").toObject();
    for (auto it = configs.begin(); it != configs.end(); ++it)
    {
        auto decoded = decode(it.value().toObject());
        if (!decoded || login(it.key()) != it.key()) { state->healthy = false; return state; }
        state->configs.insert(it.key(), std::move(*decoded));
    }
    state->legacy = object.value("journal").toArray();
    state->healthy = state->log->load(state->legacy, state->history);
    return state;
}
bool save(State &s, const QHash<QString, Config> &configs)
{
    if (!s.healthy) return false;
    QJsonObject channels;
    for (auto it = configs.cbegin(); it != configs.cend(); ++it)
        channels.insert(it.key(), encode(it.value()));
    // Keep an unmigrated legacy journal until the first durable sidecar.
    const auto bytes = QJsonDocument(QJsonObject{
        {"schema",1},{"channels",channels},{"journal",s.legacy}
    }).toJson(QJsonDocument::Compact);
    QSaveFile file(path(s.uid));
    if (bytes.size() > 4 * 1024 * 1024 || !file.open(QIODevice::WriteOnly) ||
        file.write(bytes) != bytes.size() || !file.commit())
        return false;
    // Only invalidate incompatible series after a successful commit. A
    // plain save must not re-arm warnings or discard other rooms' counts.
    for (auto it = s.configs.cbegin(); it != s.configs.cend(); ++it)
    {
        if (!it->enabled || (!it->spam.warn && !it->spam.punish))
            continue;
        const auto next = configs.constFind(it.key());
        const bool reset = next == configs.cend() || !next->enabled ||
            next->roomId != it->roomId || next->dryRun != it->dryRun ||
            !it->spam.compatibleWith(next->spam);
        if (reset)
            s.spam.clearRoom(it->roomId);
    }
    s.configs = configs;
    ++s.generation;
    return true;
}
QString kindText(Kind kind)
{
    switch (kind)
    {
        case Kind::Words: return uiText("Word timeout");
        case Kind::RewardTimeout: return uiText("Reward timeout");
        case Kind::RewardUntimeout: return uiText("Reward untimeout");
    }
    return {};
}
QString targetKey(const QString &room, const QString &uid)
{
    return room + u'/' + uid;
}
bool reserve(State &s, const QString &key, const QString &channel,
             const Rule &rule, const QString &target, const QString &status)
{
    return s.healthy && s.history.put(QJsonObject{
        {"id",key},{"channel",channel},{"at",QDateTime::currentMSecsSinceEpoch()},
        {"kind",int(rule.kind)},{"target",target},{"trigger",rule.title.isEmpty() ? rule.trigger : rule.title},
        {"status",status},{"wordBan",isWordBan(rule)},{"wordDelete",isWordDelete(rule)}}, false);
}

void finish(const std::shared_ptr<State> &s, const QString &key, const QString &status)
{
    auto it = s->history.entries.find(key);
    if (it == s->history.entries.end())
        return;
    it->insert("status",status);
    ActionIo::instance().queue(s->log, *it, [s](bool ok) {
        if (!ok)
            s->healthy = false;
        else
            s->legacy = {};
    });
}
struct Intent {
    std::shared_ptr<State> state;
    QString event, channel, room;
    Rule rule;
    quint64 generation;
    qint64 at;
    int moduleRevision;
    bool held = false;
    std::optional<QString> warning;
};
bool proceed(const Intent &i)
{
    if (isAppAboutToQuit() || !i.state->healthy || activeUid() != i.state->uid ||
        i.generation != i.state->generation ||
        !freshEvent(i.at, QDateTime::currentMSecsSinceEpoch()) ||
        ((!i.rule.moduleAction.isEmpty() || !i.rule.moduleMatcher.isEmpty()) &&
         i.moduleRevision!=moderatorextension::active().revision))
        return false;
    const auto c = i.state->configs.value(i.channel);
    if (!c.enabled || c.roomId != i.room) return false;
    const auto channel = getApp()->getTwitch()->getChannelOrEmpty(i.channel);
    auto *tc = dynamic_cast<TwitchChannel *>(channel.get());
    return tc && tc->roomId() == i.room && permittedAutoModeration(*tc);
}
void execute(const Intent &i, const QString &targetId, const QString &targetLogin,
             const std::optional<QString> &accountType = std::nullopt,
             bool roleSnapshotConfirmed = false, bool persisted = false)
{
    if (!proceed(i)) { finish(i.state,i.event,"Action canceled"); return; }
    const auto c = i.state->configs.value(i.channel);
    const auto now = QDateTime::currentMSecsSinceEpoch();
    const auto tk = targetKey(i.room,targetId);
    const auto known = i.state->roles.value(tk);
    const auto observedChannel=std::dynamic_pointer_cast<TwitchChannel>(
        getApp()->getTwitch()->getChannelOrEmpty(i.channel));
    // Only protect the account performing moderation, not other local accounts.
    if (!validId(targetId) || targetId == i.room || targetId == i.state->uid ||
        c.exceptions.contains(targetLogin) ||
        (known.protectedRole && known.seenAt > 0) ||
        (accountType && !accountType->isEmpty()))
    {
        finish(i.state,i.event,"Protected or excluded target"); return;
    }
    const bool permanentBan = isWordBan(i.rule);
    const bool deleteMessage = isWordDelete(i.rule);
    const auto messageId=i.event.mid(i.room.size()+1);
    // The Helix endpoint without a message ID deletes the entire chat.
    if(deleteMessage && (!rewardId(messageId) || messageId=="00000000-0000-0000-0000-000000000000"))
    { finish(i.state,i.event,"Invalid message ID"); return; }
    const bool untimeout = i.rule.kind == Kind::RewardUntimeout;
    const auto evidence=i.state->timeouts.value(tk);
    if (untimeout && (!observedChannel || evidence.source.lock()!=observedChannel ||
                      !canRemoveTimeout(evidence.until,now)))
    {
        finish(i.state,i.event,"No confirmed active timeout"); return;
    }
    // Recent IRC badge evidence remains the fast path. Reward targets may
    // never have sent a message in this session, so request the channel's
    // public role roster once instead of treating the missing evidence as a
    // permanent failure. Keep all known protected-role observations.
    if (!untimeout && !roleSnapshotConfirmed &&
        (i.held || known.seenAt <= 0 || now - known.seenAt > 30 * 60 * 1000 ||
         known.login != targetLogin))
    {
        // A successful Twitch user lookup must explicitly report an ordinary
        // global account type before a channel roster can establish eligibility.
        if ((i.rule.kind==Kind::Words && !i.held) || !accountType || !accountType->isEmpty())
        { finish(i.state,i.event,"Target role could not be confirmed"); return; }
        auto resolved=std::make_shared<bool>(false);
        const auto succeeded=[i,targetId,targetLogin,accountType,resolved]
            (const QJsonArray &mods,const QJsonArray &vips) {
            if(std::exchange(*resolved,true)) return;
            if(!proceed(i)) {finish(i.state,i.event,"Action canceled");return;}
            const auto status=checkRoleSnapshot(mods,vips,i.state->uid,i.room,targetId,targetLogin);
            if(status==RoleSnapshot::Protected)
            {finish(i.state,i.event,"Protected or excluded target");return;}
            if(status!=RoleSnapshot::Ordinary)
            {finish(i.state,i.event,"Target role could not be confirmed");return;}
            // Revalidate current permission, generation, exclusions and any
            // newer live badge observation before dispatch. No delayed retry.
            execute(i,targetId,targetLogin,accountType,true);
        };
        const auto failed=[i,resolved] {
            if(std::exchange(*resolved,true)) return;
            finish(i.state,i.event,"Target role list unavailable");
        };
        if(getApp()->isTest())
        {
            if(fixtureRoleFetcher) fixtureRoleFetcher(i.channel,succeeded,failed);
            else failed();
        }
        else
        {
            getIvr()->getModVip(i.channel,[succeeded](const IvrModVip &roles) {
                succeeded(roles.mods,roles.vips);
            },failed);
        }
        return;
    }
    if (c.dryRun)
    {
        finish(i.state, i.event, i.warning ? "Test: would warn" : "Test: would perform action");
        return;
    }
    // The intent is already deduplicated in memory. Persist it before
    // sending anything, then recheck the account, role, time and channel
    // on the GUI thread. Unconfirmed actions are never retried.
    if (!persisted)
    {
        const auto row = i.state->history.entries.value(i.event);
        if (row.isEmpty())
            return;
        ActionIo::instance().queue(i.state->log, row,
            [i, targetId, targetLogin, accountType, roleSnapshotConfirmed](bool ok) {
                if (!ok)
                {
                    i.state->healthy = false;
                    return;
                }
                i.state->legacy = {};
                if (isAppAboutToQuit())
                    return;
                execute(i, targetId, targetLogin, accountType, roleSnapshotConfirmed, true);
            });
        return;
    }
    // Twitch's DELETE removes both timeouts and bans. Require the latest
    // live evidence of an active finite timeout in this channel instance and
    // never retry an ambiguous result. A server-side concurrent change is
    // still possible because the endpoint is not conditional.
    if (!proceed(i) || i.state->configs.value(i.channel).dryRun)
    { finish(i.state,i.event,"Action canceled"); return; }
    if (i.warning)
    {
        if (i.warning->isEmpty() || !observedChannel)
        {
            finish(i.state, i.event, "Warning not sent");
            return;
        }
        if (!i.state->warningGate.take(i.room))
        {
            finish(i.state, i.event, "Skipped: warning cooldown");
            return;
        }
        const bool sent = observedChannel->sendReply(*i.warning, {});
        finish(i.state, i.event, sent ? "Warning sent to chat" : "Warning not sent");
        return;
    }
    if (!i.state->gate.take(i.room))
    {
        finish(i.state,i.event,"Skipped: another action was just sent in this channel");
        return;
    }
    if (deleteMessage)
    {
        const auto confirmed = [i] { finish(i.state,i.event,"Action confirmed"); };
        const auto failed = [i] { finish(i.state,i.event,"Action failed or unconfirmed; not retried"); };
        if (i.held)
        {
            getHelix()->manageAutoModMessages(i.state->uid, messageId, "DENY",
                confirmed, [failed](auto) { failed(); });
        }
        else
        {
            getHelix()->deleteChatMessages(i.room, i.state->uid, messageId,
                confirmed, [failed](auto, const QString &) { failed(); });
        }
        return;
    }
    const auto requestedAt=QDateTime::currentMSecsSinceEpoch();
    const std::weak_ptr<TwitchChannel> source=observedChannel;
    if (untimeout)
    {
        const auto latest=i.state->timeouts.value(tk);
        if (latest.source.lock()!=observedChannel ||
            !canRemoveTimeout(latest.until,requestedAt))
        { finish(i.state,i.event,"No confirmed active timeout"); return; }
        // Consume evidence before dispatch; an ambiguous response must not
        // allow a later redemption to repeat the same removal.
        i.state->timeouts.insert(tk,{0,std::max(i.at,latest.observedAt),source});
        getHelix()->unbanUser(i.room,i.state->uid,targetId,
            [i] { finish(i.state,i.event,"Action confirmed"); },
            [i](auto,const QString &) { finish(i.state,i.event,"Action failed or unconfirmed; not retried"); });
        return;
    }
    const std::optional<int> seconds = permanentBan ? std::nullopt : std::optional<int>(i.rule.seconds);
    getHelix()->banUser(i.room, i.state->uid, targetId, seconds, i.rule.reason,
        [i,tk,seconds,requestedAt,source,evidence] {
            // Do not overwrite a newer live clear-chat or permanent ban with
            // a delayed acknowledgement of an earlier request.
            const auto latest=i.state->timeouts.value(tk);
            if (i.state->generation==i.generation && source.lock() &&
                latest.observedAt==evidence.observedAt && latest.until==evidence.until)
                i.state->timeouts.insert(tk,{seconds ? requestedAt+qint64(*seconds)*1000 : 0,
                    std::max(i.at,latest.observedAt),source});
            finish(i.state,i.event,"Action confirmed");
        },
        [i](auto, const QString &) { finish(i.state,i.event,"Action failed or unconfirmed; not retried"); });
}
QString durationText(int seconds)
{
    return QString::number(seconds) + uiText(" sec");
}
}

void setAutoModerationRoleFetcherForTesting(AutoModerationRoleFetcher fetcher)
{
    if(getApp()->isTest()) fixtureRoleFetcher=std::move(fetcher);
}

void observeAutoModerationTimeout(TwitchChannel &channel, Communi::TagsRef tags)
{
    if (tags.has("historical") || !permittedAutoModeration(channel)) return;
    const auto s = stateFor(activeUid());
    if (!s || !s->healthy || !s->configs.contains(channel.getName())) return;
    const auto room = tags.getOrEmpty("room-id");
    const auto target = tags.getOrEmpty("target-user-id");
    if (!validId(target) || room != channel.roomId()) return;
    bool valid = false;
    const auto timestamp = tags.getOrEmpty("tmi-sent-ts").toLongLong(&valid);
    if (!valid || timestamp < sessionStart ||
        timestamp < s->timeoutEvidenceFloor.value(room) ||
        !freshEvent(timestamp,QDateTime::currentMSecsSinceEpoch())) return;
    const auto key = targetKey(room,target);
    const auto seconds = tags.getOrEmpty("ban-duration").toInt(&valid);
    const auto previous=s->timeouts.value(key);
    if (previous.observedAt > timestamp ||
        (previous.observedAt==timestamp && previous.until==0)) return;
    // Keep a tombstone for an indefinite ban; delayed older finite events
    // must not turn it back into a timeout.
    const auto until=valid && seconds>0 && seconds<=1209600 ?
        timestamp+qint64(seconds)*1000 : 0;
    s->timeouts.insert(key,{until,timestamp,channel.weakFromThis()});
    if (s->timeouts.size() > 4096) s->timeouts.clear();
}

void invalidateAutoModerationTimeouts(TwitchChannel &channel)
{
    const auto room=channel.roomId();
    if (room.isEmpty()) return;
    const auto prefix=room+u'/';
    for (auto &s : states)
    {
        if (s->configs.value(channel.getName()).roomId!=room) continue;
        ++s->generation; // cancel pending lookups/old acknowledgements
        s->spam.clearRoom(room);
        s->timeoutEvidenceFloor[room]=QDateTime::currentMSecsSinceEpoch();
        for (auto it=s->timeouts.begin();it!=s->timeouts.end();)
            if (it.key().startsWith(prefix)) it=s->timeouts.erase(it);
            else ++it;
    }
}

void observeAutoModerationMessage(TwitchChannel &channel, Communi::TagsRef tags,
                                  const QString &author, const QString &text)
{
    if (tags.has("historical") || !permittedAutoModeration(channel)) return;
    const auto uid = activeUid();
    const auto s = stateFor(uid);
    if (!s || !s->healthy || !s->configs.contains(channel.getName())) return;
    const auto c = s->configs.value(channel.getName());
    const auto room = tags.getOrEmpty("room-id");
    const auto source = tags.getOrEmpty("source-room-id");
    const auto sender = tags.getOrEmpty("user-id");
    const auto event = tags.getOrEmpty("id");
    const auto name = login(author);
    bool ok = false;
    const auto timestamp = tags.getOrEmpty("tmi-sent-ts").toLongLong(&ok);
    const auto now = QDateTime::currentMSecsSinceEpoch();
    if (room.isEmpty() || room != channel.roomId() || room != c.roomId ||
        (!source.isEmpty() && source != room) || tags.getOrEmpty("msg-id") == "sharedchatnotice" ||
        !validId(sender) || name.isEmpty() || event.isEmpty() || event.size() > 128 ||
        !ok || timestamp < sessionStart || !freshEvent(timestamp,now) || !tags.has("badges")) return;
    const auto tk = targetKey(room,sender);
    if (s->roles.size() > 4096) s->roles.clear();
    if (s->roles.value(tk).seenAt <= timestamp)
        s->roles.insert(tk,{name,protectedBadges(tags.getOrEmpty("badges")) ||
                            tags.getOrEmpty("mod")=="1" || tags.getOrEmpty("vip")=="1",timestamp});
    if (const auto timeout=s->timeouts.value(tk); timeout.observedAt>0 && timestamp>timeout.observedAt)
        s->timeouts.insert(tk,{0,timestamp,channel.weakFromThis()}); // later live message disproves it
    const auto key = room + u'/' + event;
    if (!c.enabled || s->history.entries.contains(key)) return;
    const auto reward = tags.getOrEmpty("custom-reward-id");
    const auto &bundle=moderatorextension::active();
    const auto rule = match(c,text,reward,&bundle);
    if (c.spam.warn || c.spam.punish)
    {
        // Explicit word/reward rules take priority. A redemption, protected
        // author or different moderated message interrupts a consecutive run.
        const bool eligible = !rule && reward.isEmpty() && sender != uid &&
            sender != room && !c.exceptions.contains(name) &&
            !s->roles.value(tk).protectedRole &&
            !(c.spam.ignoreSevenTVOnly && tags.getOrEmpty("emotes").isEmpty() &&
              onlySevenTVEmotes(channel, sender, text, c.spam.ignoreInvisible));
        const auto result = s->spam.observe(c.spam, tk, key, eligible ? text : QString{}, timestamp);
        if (eligible && result != SpamResult::None)
        {
            Rule penalty;
            penalty.seconds = c.spam.timeoutSeconds;
            penalty.reason = c.spam.reason;
            const bool warn = result == SpamResult::Warn;
            if (!warn && c.spam.action == SpamAction::Delete)
                penalty.moduleAction = WordDeleteAction;
            if (!warn && c.spam.action == SpamAction::Ban)
                penalty.moduleAction = WordBanAction;
            penalty.title = warn ? "Spam warning" : isWordBan(penalty) ? "Spam ban" :
                            isWordDelete(penalty) ? "Spam deletion" : "Spam timeout";
            if (!reserve(*s, key, channel.getName(), penalty, name, "Pending action"))
                return;
            auto &record = s->history.entries[key];
            record.insert("antiSpam", true);
            Intent intent{s, key, channel.getName(), room, penalty, s->generation, timestamp,
                          penalty.moduleAction.isEmpty() ? 0 : bundle.revision};
            if (warn)
            {
                const auto display = tags.getOrEmpty("display-name");
                intent.warning = c.spam.renderWarning(
                    display.compare(name, Qt::CaseInsensitive) == 0 ? display : name);
                record.insert("reply", *intent.warning);
            }
            else if (c.spam.action == SpamAction::Timeout)
                record.insert("duration", penalty.seconds);
            execute(intent, sender, name);
            return;
        }
    }
    if (!rule) return;
    const bool words = rule->kind == Kind::Words;
    const auto target = words ? name : rewardTargetLogin(text);
    if (!reserve(*s,key,channel.getName(),*rule,target,"Pending action")) return;
    if (target.isEmpty())
    { finish(s,key,"Invalid target login"); return; }
    const int moduleRevision=rule->moduleAction.isEmpty() && rule->moduleMatcher.isEmpty()?0:bundle.revision;
    const Intent action{s,key,channel.getName(),room,*rule,s->generation,timestamp,moduleRevision};
    if (words)
    {
        execute(action,sender,name);
        return;
    }
    if (!proceed(action)) { finish(s,key,"Action canceled"); return; }
    getHelix()->getUserByName(target,[action,target](HelixUser user) {
        if (user.login.toLower() != target || !validId(user.id))
        { finish(action.state,action.event,"Invalid target login"); return; }
        execute(action,user.id,target,user.accountType);
    },[action] { finish(action.state,action.event,"Target lookup failed"); });
}

void observeAutoModerationHeldMessage(TwitchChannel &channel,
                                      const QString &room, const QString &sender,
                                      const QString &author, const QString &messageId,
                                      const QString &text, qint64 heldAt, qint64 eventAt)
{
    if (!permittedAutoModeration(channel)) return;
    const auto s = stateFor(activeUid());
    if (!s || !s->healthy || !s->configs.contains(channel.getName())) return;
    const auto c = s->configs.value(channel.getName());
    const auto now = QDateTime::currentMSecsSinceEpoch();
    const auto name = login(author);
    if (!c.enabled || !validId(room) || room != channel.roomId() || room != c.roomId ||
        !validId(sender) || name.isEmpty() || !rewardId(messageId) ||
        messageId == "00000000-0000-0000-0000-000000000000" ||
        heldAt < sessionStart || eventAt < sessionStart ||
        !freshEvent(heldAt,now) || !freshEvent(eventAt,now)) return;
    const auto key = room + u'/' + messageId;
    if (s->history.entries.contains(key)) return;
    const auto &bundle=moderatorextension::active();
    const auto rule = match(c,text,{},&bundle,QStringLiteral("held"));
    if (!rule) return;
    if (!reserve(*s,key,channel.getName(),*rule,name,"Pending action")) return;
    const Intent action{s,key,channel.getName(),room,*rule,
        s->generation,heldAt,bundle.revision,true};
    if (!proceed(action)) { finish(s,key,"Action canceled"); return; }
    // AutoMod payloads carry no badge information. Never assume an ordinary
    // role: check the target's identity/type and the channel's mod/VIP roster.
    if (sender == room || sender == s->uid || c.exceptions.contains(name) ||
        (s->roles.value(targetKey(room,sender)).seenAt > 0 &&
         s->roles.value(targetKey(room,sender)).protectedRole))
    { finish(s,key,"Protected or excluded target"); return; }
    getHelix()->getUserById(sender,[action,sender,name](HelixUser user) {
        if (user.id != sender || login(user.login) != name)
        { finish(action.state,action.event,"Invalid target login"); return; }
        execute(action,sender,name,user.accountType);
    },[action] { finish(action.state,action.event,"Target lookup failed"); });
}

void openAutoModeration(QWidget *parent,
                        AutoModerationRewardsFetcher fixtureFetcher,
                        std::function<QWidget *(QWidget *)> commandPage)
{
    moderatorextension::UiLease moduleUi;
    const auto &bundle=moderatorextension::active();
    const auto uid = activeUid();
    auto s = stateFor(uid);
    if (!s) return;
    QHash<QString,QString> rooms;
    getApp()->getTwitch()->forEachChannel([&](const ChannelPtr &channel) {
        if (auto *tc = dynamic_cast<TwitchChannel *>(channel.get());
            tc && permittedAutoModeration(*tc) && validId(tc->roomId()))
            rooms.insert(tc->getName(),tc->roomId());
    });
    auto channels = rooms.keys();
    channels.sort(Qt::CaseInsensitive);
    const auto eventRooms = [] {
        const auto *replies = ModeratorAutoReplies::existing();
        return replies ? replies->verifiedRooms() : QHash<QString, QString>{};
    };
    const auto verifyEventRoom = [eventRooms, uid](const QString &name, const QString &room) {
        return activeUid() == uid && validId(room) && eventRooms().value(name) == room;
    };
    AutoModerationRewardsFetcher fetchRewards;
#if MOLTORINO_ENABLE_CHANNEL_POINT_REWARDS
    if (getApp()->isTest())
    {
        fetchRewards = std::move(fixtureFetcher);
    }
    else
    {
        fetchRewards = [](const QString &name, auto success, auto failure) {
            const auto auth = MoltorinoAuth::resolveCurrentUserToken();
            const auto token = auth.hasToken() ? auth.token
                : getApp()->getAccounts()->twitch.getCurrent()->getOAuthToken();
            if (token.isEmpty())
            {
                failure({});
                return;
            }
            TwitchGql::getChannelPointRewards(name, token, std::move(success), std::move(failure));
        };
    }
#else
    Q_UNUSED(fixtureFetcher);
#endif
    QDialog dialog(parent);
    dialog.setObjectName("NoctisAutoModeration");
    dialog.setWindowTitle(uiText("Automatic moderation"));
    dialog.resize(720,480);
    dialog.setMinimumSize(540,390);
    dialog.setSizeGripEnabled(true);
    auto font = getApp()->getFonts()->getFont(FontStyle::ChatMedium,
        std::clamp(getSettings()->getClampedUiScale(),1.F,1.4F));
    font.setWeight(std::max(font.weight(),QFont::Medium));
    dialog.setFont(font);
    // Give each table and nested scroll area the final style on creation.
    // Reapplying an identical sheet would repolish the entire dialog.
    const auto applySheet = [&dialog] {
        auto *t = getTheme();
        const auto sheet = QStringLiteral(R"(
QDialog, QTabWidget::pane, QTableWidget { background:%1; color:%2; }
QScrollArea#AutoModerationScroll, QWidget#AutoModerationContent,
QScrollArea#RepeatCommandEditorScroll, QWidget#RepeatCommandEditor,
QScrollArea#EventReplyEditorScroll, QWidget#EventReplyEditor,
QScrollArea#AntiSpamScroll, QWidget#AntiSpamPage { background:%1; border:0; }
QFrame#AntiSpamSection { border:1px solid %4; border-radius:6px; }
QScrollBar:vertical { background:transparent; width:9px; margin:0; }
QScrollBar::handle:vertical { background:%4; border-radius:4px; min-height:24px; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height:0; }
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background:transparent; }
QLabel, QCheckBox { background:transparent; color:%2; }
QLabel#MutedText, QLabel#AutoModerationStatus, QLabel#EventReplyStatus { color:%5; }
QLabel#EventReplyPreview { background:%3; border:1px solid %4; border-radius:6px; padding:6px 8px; }
QTableWidget { border:1px solid %4; border-radius:6px; alternate-background-color:%3; }
QListWidget#EventReplyRules { background:%1; color:%2; border:1px solid %4; border-radius:6px; }
QListWidget#EventReplyRules::item { padding:6px 8px; }
QListWidget#EventReplyRules::item:selected { background:%3; color:%2; }
QHeaderView::section { background:%3; color:%2; padding:6px; border:0; border-bottom:1px solid %4; }
QTableWidget::item { padding:4px; }
QTableWidget::item:selected { background:%3; color:%2; }
QTabBar::tab { background:transparent;color:%5;padding:7px 14px; }
QTabBar::tab:selected { color:%2; border-bottom:2px solid %6; }
QPushButton, QLineEdit, QComboBox, QSpinBox, QPlainTextEdit { background:%3;color:%2;border:1px solid %4;border-radius:5px;padding:5px 8px; }
QPushButton:hover, QComboBox:focus, QSpinBox:focus, QLineEdit:focus, QPlainTextEdit:focus { border-color:%6; }
QPushButton#SaveRules, QPushButton#RepeatCommandSave, QPushButton#EventReplySave { background:%6;color:%1; }
)")
                               .arg(t->messages.backgrounds.regular.name(),
                                    t->messages.textColors.regular.name(),
                                    t->messages.backgrounds.alternate.name(),
                                    t->tabs.dividerLine.name(),
                                    t->messages.textColors.system.name(),
                                    t->tabs.selected.line.regular.name());
        if (dialog.styleSheet() != sheet)
        {
            dialog.setStyleSheet(sheet);
        }
    };
    applySheet();
    auto *rootLayout = new QVBoxLayout(&dialog);
    rootLayout->setContentsMargins(14,12,14,12);
    auto *scroll = new QScrollArea(&dialog);
    scroll->setObjectName("AutoModerationScroll");
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    auto *content = new QWidget(scroll);
    content->setObjectName("AutoModerationContent");
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(0,0,0,0);
    layout->setSizeConstraint(QLayout::SetMinimumSize);
    scroll->setWidget(content);
    rootLayout->addWidget(scroll,1);
    auto *top = new QHBoxLayout;
    auto *channel = new QComboBox(&dialog);
    channel->setObjectName("AutoModerationChannel");
    channel->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    channel->setMinimumContentsLength(12);
    channel->addItems(channels);
    auto *enabled = new QCheckBox(uiText("Enable automatic moderation"),&dialog);
    enabled->setObjectName("AutoModerationEnabled");
    auto *dryRun = new QCheckBox(uiText("Test mode (no warnings or penalties)"),&dialog);
    dryRun->setObjectName("AutoModerationDryRun");
    top->addWidget(new QLabel(uiText("Channel"),&dialog));
    top->addWidget(channel,1);
    layout->addLayout(top);
    auto *flags = new QVBoxLayout;
    flags->setSpacing(2);
    flags->addWidget(enabled);
    flags->addWidget(dryRun);
    layout->addLayout(flags);
    auto *hint = new QLabel(uiText("Only live events in a verified moderation channel are processed. Protected roles and excluded users are never punished."),&dialog);
    hint->setWordWrap(true);
    hint->setObjectName("MutedText");
    layout->addWidget(hint);
    auto *exceptions = new QLineEdit(&dialog);
    exceptions->setObjectName("AutoModerationExceptions");
    exceptions->setPlaceholderText(uiText("Excluded logins, separated by spaces"));
    layout->addWidget(exceptions);
    auto *tabs = new QTabWidget(&dialog);
    tabs->setObjectName("AutoModerationTabs");
    tabs->setUsesScrollButtons(true);
    // The outer scroll area supplies overflow space; never let the
    // largest inactive tab dictate the minimum size of the whole window.
    tabs->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Ignored);
    tabs->setMinimumHeight(235);
    layout->addWidget(tabs,1);
    auto setupPage = [&](const QString &title) {
        auto *page = new QWidget(tabs);
        auto *pageLayout = new QVBoxLayout(page);
        pageLayout->setContentsMargins(8,8,8,8);
        tabs->addTab(page,title);
        return pageLayout;
    };
    auto *wordPage = setupPage(bundle.label("words","Words"));
    auto *wordHint = new QLabel(uiText("Rules apply to chat and messages held by AutoMod. To delete a message with an emote, enter the emote code and choose Whole word and Delete message."), &dialog);
    wordHint->setTextFormat(Qt::PlainText);
    wordHint->setWordWrap(true);
    wordPage->addWidget(wordHint);
    auto *groupControls = new QHBoxLayout;
    auto *groupFilter = new QComboBox(&dialog);
    groupFilter->setObjectName("AutoModerationWordGroup");
    groupFilter->setAccessibleName(uiText("Filter word rules by group"));
    groupFilter->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    groupFilter->setMinimumContentsLength(12);
    auto *manageGroups = new QPushButton(uiText("Groups"), &dialog);
    manageGroups->setObjectName("AutoModerationGroups");
    auto *groupMenu = new QMenu(manageGroups);
    groupMenu->setObjectName("AutoModerationGroupMenu");
    manageGroups->setMenu(groupMenu);
    groupControls->addWidget(groupFilter, 1);
    groupControls->addWidget(manageGroups);
    wordPage->addLayout(groupControls);
    auto *words = new AutoModerationTable(7,&dialog);
    words->setObjectName("AutoModerationWords");
    words->setHorizontalHeaderLabels({uiText("Enabled"),bundle.label("word_pattern","Word or phrase"),uiText("Action"),uiText("Timeout duration"),uiText("Reason"),uiText("Parameters"),bundle.label("word_match_mode","Matching mode")});
    words->horizontalHeader()->moveSection(6,2);
    words->setColumnHidden(5, true);
    words->setComboCaptions(2, {uiText("Timeout"), uiText("Ban"), uiText("Delete message")});
    QStringList wordModes{bundle.label("word_substring","Contains phrase"),
                          bundle.label("word_whole","Whole word"),
                          bundle.label("word_exact","Full match"),
                          bundle.label("word_all","All words")};
    for (const auto &matcher : bundle.wordMatchers)
        wordModes.append(matcher.title.localized());
    words->setComboCaptions(6, wordModes);
    wordPage->addWidget(words,1);
    // Rules can be edited even when the scroll area cannot display the entire form.
    const auto makeRuleButtons = [&] {
        auto *footer = new QWidget(&dialog);
        auto *row = new QHBoxLayout(footer);
        row->setContentsMargins(0, 0, 0, 0);
        rootLayout->addWidget(footer);
        return row;
    };
    auto *wordButtons = makeRuleButtons();
    auto *addWord = new QPushButton(uiText("Add rule"),&dialog);
    addWord->setObjectName("AutoModerationAddWord");
    auto *removeWord = new QPushButton(uiText("Remove selected"),&dialog);
    removeWord->setObjectName("AutoModerationRemoveWord");
    wordButtons->addWidget(addWord);wordButtons->addWidget(removeWord);wordButtons->addStretch();
    auto *rewardPage = setupPage(bundle.label("rewards","Rewards"));
    auto *rewardHint = new QLabel(uiText("Enter one nickname first. If you use @, mention only one person. Untimeout requires a confirmed active timeout; known permanent bans are excluded."),&dialog);
    rewardHint->setWordWrap(true);
    rewardPage->addWidget(rewardHint);
    auto *rewards = new AutoModerationTable(6,&dialog);
    rewards->setObjectName("AutoModerationRewards");
    rewards->setHorizontalHeaderLabels({uiText("Enabled"),uiText("Reward"),uiText("Action"),uiText("Timeout duration"),uiText("Reason"),uiText("Parameters")});
    rewards->setColumnHidden(5,true);
    rewards->setComboCaptions(2, {uiText("Timeout"), uiText("Remove timeout")});
    rewardPage->addWidget(rewards,1);
    auto *rewardButtons = makeRuleButtons();
    auto *refreshRewards = new QPushButton(uiText("Refresh rewards"),&dialog);
    refreshRewards->setObjectName("AutoModerationRefreshRewards");
    auto *addReward = new QPushButton(uiText("Add rule"),&dialog);
    addReward->setObjectName("AutoModerationAddReward");
    auto *removeReward = new QPushButton(uiText("Remove selected"),&dialog);
    removeReward->setObjectName("AutoModerationRemoveReward");
    rewardButtons->addWidget(refreshRewards);rewardButtons->addWidget(addReward);rewardButtons->addWidget(removeReward);rewardButtons->addStretch();
    auto *historyPage = setupPage(bundle.label("history","History"));
    const QHash<QString,QWidget *> pageById{{"words",wordPage->parentWidget()},
        {"rewards",rewardPage->parentWidget()},{"history",historyPage->parentWidget()}};
    for(int index=0;index<bundle.moderationOrder.size();++index)
        tabs->tabBar()->moveTab(tabs->indexOf(pageById.value(bundle.moderationOrder[index])),index);
    QWidget *commands = commandPage ? commandPage(tabs) : nullptr;
    if (commands) tabs->addTab(commands,uiText("Commands"));
    // Keep command actions outside the scrollable body. At the minimum window
    // size the editor may scroll, but adding/removing/saving is always visible.
    auto *commandFooter = commands ? commands->findChild<QWidget *>("RepeatCommandFooter") : nullptr;
    if (commandFooter)
    {
        rootLayout->addWidget(commandFooter);
        commandFooter->hide();
    }
    auto eventChannels = eventRooms();
    auto *eventReplies = new eventreply::EventReplyPage(
        tabs, uid, getApp()->getAccounts()->twitch.getCurrent()->getUserName(),
        verifyEventRoom, fetchRewards);
    eventReplies->setRooms(eventChannels);
    tabs->addTab(eventReplies, uiText("Event auto-replies"));
    auto *spamScroll = new QScrollArea(tabs);
    spamScroll->setObjectName("AntiSpamScroll");
    spamScroll->setFrameShape(QFrame::NoFrame);
    spamScroll->setWidgetResizable(true);
    auto *spam = new AntiSpamPage(spamScroll);
    spamScroll->setWidget(spam);
    tabs->addTab(spamScroll, uiText("Anti-spam (Test)"));
    auto *eventFooter = eventReplies->footer();
    rootLayout->addWidget(eventFooter);
    eventFooter->hide();
    const auto updateRuleButtons = [&] {
        const auto *page = tabs->currentWidget();
        wordButtons->parentWidget()->setVisible(page == wordPage->parentWidget());
        rewardButtons->parentWidget()->setVisible(page == rewardPage->parentWidget());
    };
    QObject::connect(tabs, &QTabWidget::currentChanged, &dialog, updateRuleButtons);
    tabs->setCurrentIndex(0);
    updateRuleButtons();
    auto *history = new AutoModerationTable(4,&dialog);
    history->setObjectName("AutoModerationHistory");
    history->setHorizontalHeaderLabels({uiText("Time"),uiText("Action"),uiText("User"),uiText("Status")});
    history->setEditTriggers(QAbstractItemView::NoEditTriggers);
    history->setWordWrap(true);
    history->setTextElideMode(Qt::ElideNone);
    historyPage->addWidget(history,1);
    auto *status = new QLabel(&dialog);
    status->setObjectName("AutoModerationStatus");
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    status->setMinimumHeight(status->fontMetrics().height() + 6);
    status->setSizePolicy(QSizePolicy::Preferred,QSizePolicy::Minimum);
    // Drop stale save/validation messages as soon as the user fixes the form.
    const auto clearSpamStatus = [s, status, tabs, spamScroll] {
        if (s->healthy && tabs->currentWidget() == spamScroll)
            status->clear();
    };
    for (auto *box : spam->findChildren<QSpinBox *>())
        QObject::connect(box, &QSpinBox::valueChanged, status, clearSpamStatus);
    for (auto *box : spam->findChildren<QCheckBox *>())
        QObject::connect(box, &QCheckBox::toggled, status, clearSpamStatus);
    QObject::connect(spam->findChild<QPlainTextEdit *>("AntiSpamWarning"),
                     &QPlainTextEdit::textChanged, status, clearSpamStatus);
    rootLayout->addWidget(status);
    auto *buttons = new QHBoxLayout;
    auto *saveButton = new QPushButton(uiText("Save rules"),&dialog);
    saveButton->setObjectName("SaveRules");
    auto *close = new QPushButton(uiText("Close"),&dialog);
    buttons->addStretch();buttons->addWidget(saveButton);buttons->addWidget(close);
    rootLayout->addLayout(buttons);
    for (auto *table : {words,rewards,history})
    {
        table->verticalHeader()->hide();
        table->setSelectionBehavior(QAbstractItemView::SelectRows);
        table->setSelectionMode(QAbstractItemView::SingleSelection);
        table->setAlternatingRowColors(true);
        table->setShowGrid(false);
    }
    words->setSelectionMode(QAbstractItemView::ExtendedSelection);
    QHash<QString,Config> draft = s->configs;
    QHash<QString,QList<std::pair<QString,QString>>> rewardChoices;
    QSet<QString> loadingRewards;
    QString selected;
    constexpr int wordGroupRole = Qt::UserRole;
    constexpr int ruleOrderRole = Qt::UserRole + 1;
    int nextRuleOrder = 0;
    const auto setWordGroup = [&](int row, const QString &group) {
        auto *item = words->item(row, 1);
        item->setData(wordGroupRole, group);
        item->setToolTip(group.isEmpty() ? QString{} : uiText("Group: %1").arg(group));
    };
    const auto activeWordGroup = [&] {
        return groupFilter->currentData().toString();
    };
    const auto filterWordRows = [&] {
        const auto group = activeWordGroup();
        const bool all = groupFilter->currentIndex() == 0;
        const auto current = words->currentRow();
        if (current >= 0 && !all && words->item(current, 1)->data(wordGroupRole).toString() != group)
            words->setCurrentItem(nullptr);
        words->clearSelection();
        for (int row = 0; row < words->rowCount(); ++row)
            words->setRowHidden(row, !all && words->item(row, 1)->data(wordGroupRole).toString() != group);
    };
    const auto updateGroupFilter = [&](const QString &active = {}, bool ungrouped = false) {
        const QSignalBlocker blocker(groupFilter);
        groupFilter->clear();
        groupFilter->addItem(uiText("All word rules"));
        groupFilter->addItem(uiText("Ungrouped"), QString{});
        for (const auto &group : draft.value(selected).groups)
            groupFilter->addItem(group, group);
        groupFilter->setCurrentIndex(active.isEmpty()
            ? (ungrouped ? 1 : 0) : std::max(0, groupFilter->findData(active)));
        filterWordRows();
    };
    QObject::connect(groupFilter, &QComboBox::currentIndexChanged, &dialog, filterWordRows);
    auto populateRewardCombo = [&](QComboBox *combo,const QString &name,const QString &id,const QString &title) {
        const QSignalBlocker blocker(combo);
        combo->clear();
        combo->addItem(uiText("Choose a reward"),QString{});
        for(const auto &[itemId,itemTitle] : rewardChoices.value(name))
            combo->addItem(itemTitle,itemId);
        if(!id.isEmpty() && combo->findData(id)<0)
            combo->addItem(title.isEmpty() ? id : title,id);
        combo->setCurrentIndex(std::max(0,combo->findData(id)));
    };
    auto duration = [&](QTableWidget *table,int row,int col,int seconds) {
        auto *spin = new QSpinBox(table);
        spin->setRange(1,86400); spin->setSuffix(uiText(" sec"));spin->setValue(seconds);
        spin->setKeyboardTracking(false);table->setCellWidget(row,col,spin);
        return spin;
    };
    auto checkCell = [](QTableWidget *table,int row,bool value) {
        auto *item = new QTableWidgetItem;
        item->setFlags(Qt::ItemIsEnabled|Qt::ItemIsSelectable|Qt::ItemIsUserCheckable);
        item->setCheckState(value ? Qt::Checked : Qt::Unchecked);
        table->setItem(row,0,item);
    };
    auto appendAction = [&](QTableWidget *table,int row,const Rule &r,bool word) {
        auto *action = new QComboBox(table);
        action->addItem(uiText("Timeout"),int(Kind::RewardTimeout));
        if (word)
        {
            action->addItem(uiText("Ban"),int(Kind::RewardTimeout));
            action->setItemData(1,QString::fromLatin1(WordBanAction),Qt::UserRole+1);
            action->addItem(uiText("Delete message"),int(Kind::RewardTimeout));
            action->setItemData(2,QString::fromLatin1(WordDeleteAction),Qt::UserRole+1);
        }
        else
        {
            action->addItem(uiText("Remove timeout"),int(Kind::RewardUntimeout));
        }
        if (!isBuiltInAction(r))
        {
            action->setPlaceholderText(word ? uiText("Choose action") : uiText("Choose mute or unmute"));
            action->setProperty("legacyAction", r.moduleAction);
            action->setProperty("legacyParameters", r.moduleParameters);
            action->setCurrentIndex(-1);
        }
        else
        {
            action->setCurrentIndex(isWordBan(r) || r.kind==Kind::RewardUntimeout ? 1 :
                                    isWordDelete(r) ? 2 : 0);
        }
        table->setCellWidget(row,2,action);
        auto *spin = duration(table,row,3,r.seconds);
        table->setItem(row,4,new QTableWidgetItem(r.reason));
        const auto sync = [action, spin, table] {
            const bool valid = action->currentIndex() >= 0;
            const auto id = action->currentData(Qt::UserRole+1).toString();
            spin->setEnabled(action->currentIndex()==0);
            for (int row = 0; row < table->rowCount(); ++row)
            {
                if (table->cellWidget(row, 2) != action)
                    continue;
                auto *checkbox = table->item(row, 0);
                if (valid)
                    checkbox->setFlags(checkbox->flags() | Qt::ItemIsUserCheckable);
                else
                {
                    checkbox->setCheckState(Qt::Unchecked);
                    checkbox->setFlags(checkbox->flags() & ~Qt::ItemIsUserCheckable);
                }
                auto *reason = table->item(row, 4);
                reason->setFlags(id == WordDeleteAction ? reason->flags() & ~Qt::ItemIsEditable
                                                        : reason->flags() | Qt::ItemIsEditable);
                break;
            }
        };
        QObject::connect(action,&QComboBox::currentIndexChanged,spin,[sync](int){sync();});
        sync();
    };
    auto appendWord = [&](const Rule &r) {
        const int row=words->rowCount();words->insertRow(row);checkCell(words,row,r.enabled);
        words->item(row, 0)->setData(ruleOrderRole, nextRuleOrder++);
        words->setItem(row,1,new QTableWidgetItem(r.trigger));
        setWordGroup(row, r.group);
        auto *mode = new QComboBox(words);
        mode->setObjectName("AutoModerationMatchMode");
        mode->addItem(bundle.label("word_substring","Contains phrase"),int(MatchMode::Substring));
        mode->addItem(bundle.label("word_whole","Whole word"),int(MatchMode::WholeWord));
        mode->addItem(bundle.label("word_exact","Full match"),int(MatchMode::Exact));
        mode->addItem(bundle.label("word_all","All words"),int(MatchMode::AllWords));
        for(const auto &matcher:bundle.wordMatchers)
        {
            mode->addItem(matcher.title.localized(),int(MatchMode::Substring));
            const int index=mode->count()-1;
            mode->setItemData(index,matcher.id,Qt::UserRole+1);
            if(matcher.help)mode->setItemData(index,QStringLiteral("<qt>%1</qt>")
                .arg(matcher.help->localized().toHtmlEscaped()),Qt::ToolTipRole);
        }
        int index=mode->findData(int(r.matchMode));
        if(!r.moduleMatcher.isEmpty())
        {
            index=mode->findData(r.moduleMatcher,Qt::UserRole+1);
            if(index<0)
            {
                mode->addItem(uiText("Unavailable module matcher (%1)").arg(r.moduleMatcher),int(MatchMode::Substring));
                index=mode->count()-1;
                mode->setItemData(index,r.moduleMatcher,Qt::UserRole+1);
            }
        }
        mode->setCurrentIndex(index);
        const auto updateModeHint=[mode]{mode->setToolTip(mode->currentData(Qt::ToolTipRole).toString());};
        QObject::connect(mode,&QComboBox::currentIndexChanged,mode,[updateModeHint](int){updateModeHint();});
        updateModeHint();
        words->setCellWidget(row,6,mode);
        appendAction(words,row,r,true);
    };
    auto appendReward = [&](const Rule &r) {
        const int row=rewards->rowCount();rewards->insertRow(row);checkCell(rewards,row,r.enabled);
        rewards->item(row, 0)->setData(ruleOrderRole, nextRuleOrder++);
        auto *picker=new QComboBox(rewards);
        populateRewardCombo(picker,selected,r.trigger,r.title);
        rewards->setCellWidget(row,1,picker);
        appendAction(rewards,row,r,false);
    };
    auto collect = [&] {
        if (selected.isEmpty()) return;
        auto &config = draft[selected];
        config.roomId = rooms.value(selected);
        config.enabled = enabled->isChecked();
        config.dryRun = dryRun->isChecked();
        config.spam = spam->value();
        config.exceptions = exceptions->text().simplified().toLower().split(u' ',Qt::SkipEmptyParts);
        QList<std::pair<int, Rule>> ordered;
        ordered.reserve(words->rowCount() + rewards->rowCount());
        for(int row=0; row<words->rowCount();++row)
        {
            auto *action=qobject_cast<QComboBox *>(words->cellWidget(row,2));
            auto *mode=qobject_cast<QComboBox *>(words->cellWidget(row,6));
            ordered.emplaceBack(words->item(row, 0)->data(ruleOrderRole).toInt(),
                Rule{Kind::Words,words->item(row,1)->text().trimmed(),{},
                qobject_cast<QSpinBox *>(words->cellWidget(row,3))->value(), words->item(row,4)->text().trimmed(),
                action->currentIndex()>=0 && words->item(row,0)->checkState()==Qt::Checked,
                action->currentIndex()<0 ? action->property("legacyAction").toString() :
                    action->currentData(Qt::UserRole+1).toString(),
                action->currentIndex()<0 ? action->property("legacyParameters").toJsonObject() : QJsonObject{},
                MatchMode(mode->currentData().toInt()),mode->currentData(Qt::UserRole+1).toString(),
                words->item(row, 1)->data(wordGroupRole).toString()});
        }
        for(int row=0; row<rewards->rowCount();++row)
        {
            auto *picker = qobject_cast<QComboBox *>(rewards->cellWidget(row,1));
            auto *action = qobject_cast<QComboBox *>(rewards->cellWidget(row,2));
            const bool legacy=action->currentIndex()<0;
            ordered.emplaceBack(rewards->item(row, 0)->data(ruleOrderRole).toInt(),
                Rule{legacy?Kind::RewardTimeout:Kind(action->currentData().toInt()),picker->currentData().toString(),
                picker->currentText(),qobject_cast<QSpinBox *>(rewards->cellWidget(row,3))->value(),
                rewards->item(row,4)->text().trimmed(),!legacy && rewards->item(row,0)->checkState()==Qt::Checked,
                legacy?action->property("legacyAction").toString():QString{},
                legacy?action->property("legacyParameters").toJsonObject():QJsonObject{}});
        }
        std::ranges::sort(ordered, {}, [](const auto &entry) { return entry.first; });
        config.rules.clear();
        config.rules.reserve(ordered.size());
        for (auto &entry : ordered)
            config.rules.append(std::move(entry.second));
    };
    QList<QStringList> displayedHistory;
    auto showHistory = [&] {
        QList<QStringList> rows;
        for(auto id=s->history.order.crbegin();id!=s->history.order.crend() && rows.size()<200;++id)
        {
            const auto it = s->history.entries.constFind(*id);
            if(it->value("channel").toString()!=selected) continue;
            const auto at=QDateTime::fromMSecsSinceEpoch(it->value("at").toInteger()).toString("dd.MM HH:mm:ss");
            auto result=uiText(it->value("status").toString());
            if(const auto seconds=it->value("duration").toInt();seconds>0)
                result+=QStringLiteral(" · ")+QString::number(seconds)+uiText(" sec");
            if(!it->value("reply").toString().isEmpty())
                result+=QStringLiteral(" · ")+it->value("reply").toString();
            rows.append({at, it->value("antiSpam").toBool() ? uiText(it->value("trigger").toString()) :
                         it->value("wordDelete").toBool(false) ? uiText("Word delete") :
                         it->value("wordBan").toBool(false) ? uiText("Word ban") : kindText(Kind(it->value("kind").toInt())),
                         it->value("target").toString(), result});
        }
        if (rows == displayedHistory) return;
        displayedHistory = rows;
        history->setRowCount(rows.size());
        for (int row=0; row<rows.size(); ++row)
            for (int column=0; column<4; ++column)
                history->setItem(row,column,new QTableWidgetItem(rows[row][column]));
        history->fitHistoryContents();
    };
    auto requestRewards = [&](bool force) {
#if MOLTORINO_ENABLE_CHANNEL_POINT_REWARDS
        if(selected.isEmpty() || activeUid()!=uid || !fetchRewards) return;
        const auto name=selected;
        auto tc=std::dynamic_pointer_cast<TwitchChannel>(getApp()->getTwitch()->getChannelOrEmpty(name));
        if(!tc || !permittedAutoModeration(*tc) || tc->roomId()!=rooms.value(name)) return;
        if(loadingRewards.contains(name))
        {
            refreshRewards->setEnabled(false);
            status->setText(uiText("Loading rewards..."));
            return;
        }
        const auto showCount = [&] {
            const auto count=rewardChoices.value(selected).size();
            status->setText(count ? uiText("Available text-input rewards: %1").arg(count)
                                  : uiText("No rewards requiring text input were found."));
        };
        if(!force && rewardChoices.contains(name))
        {
            refreshRewards->setEnabled(true);
            showCount();
            return;
        }
        loadingRewards.insert(name);
        refreshRewards->setEnabled(false);
        status->setText(uiText("Loading rewards..."));
        QPointer<QDialog> guard(&dialog);
        auto success=[&,guard,name](GqlChannelPointRewards result) {
            if(!guard)return;
            loadingRewards.remove(name);
            auto currentChannel=std::dynamic_pointer_cast<TwitchChannel>(getApp()->getTwitch()->getChannelOrEmpty(name));
            const bool current=selected==name;
            if(current) refreshRewards->setEnabled(true);
            if(activeUid()!=uid || !currentChannel || !permittedAutoModeration(*currentChannel) ||
               result.channelId!=rooms.value(name) || currentChannel->roomId()!=rooms.value(name))
            {
                if(current) status->setText(uiText("Unable to load rewards."));
                return;
            }
            QList<std::pair<QString,QString>> choices;
            for(const auto &r:result.rewards)
                if(!r.isAutomatic && r.isUserInputRequired && rewardId(r.id)) choices.append({r.id,r.title});
            rewardChoices[name]=choices;
            if(!current)return;
            for(int row=0;row<rewards->rowCount();++row)
            {
                auto *combo=qobject_cast<QComboBox *>(rewards->cellWidget(row,1));
                const auto id=combo->currentData().toString(),title=combo->currentText();
                populateRewardCombo(combo,name,id,title);
            }
            const auto count=choices.size();
            status->setText(count ? uiText("Available text-input rewards: %1").arg(count)
                                  : uiText("No rewards requiring text input were found."));
        };
        auto failure=[&,guard,name](const QString &) {
            if(!guard)return;
            loadingRewards.remove(name);
            if(selected==name)
            {
                refreshRewards->setEnabled(true);
                status->setText(uiText("Unable to load rewards. Check the connection and sign-in for extra features."));
            }
        };
        fetchRewards(name, std::move(success), std::move(failure));
#else
        Q_UNUSED(force);
#endif
    };
    auto load = [&](const QString &name) {
        collect();
        selected=name;
        nextRuleOrder=0;
        words->setRowCount(0);rewards->setRowCount(0);
        Config config=draft.value(name);
        if (!config.roomId.isEmpty() && config.roomId!=rooms.value(name)) config=Config{};
        config.roomId=rooms.value(name);
        draft.insert(name,config);
        enabled->setChecked(config.enabled);dryRun->setChecked(config.dryRun);
        spam->load(config.spam);
        exceptions->setText(config.exceptions.join(u' '));
        for(const auto &r:config.rules)
            if(r.kind==Kind::Words) appendWord(r);else appendReward(r);
        updateGroupFilter();
        showHistory();
        if(tabs->currentWidget()==rewardPage->parentWidget()) requestRewards(false);
    };
    QObject::connect(channel,&QComboBox::currentTextChanged,&dialog,load);
    QObject::connect(addWord,&QPushButton::clicked,&dialog,[&] {
        Rule rule;
        rule.group=activeWordGroup();
        appendWord(rule);
        words->setCurrentCell(words->rowCount()-1,1);
        words->editItem(words->item(words->rowCount()-1,1));
    });
    const auto selectedWordRows = [&] {
        QList<int> rows;
        for (const auto &index : words->selectionModel()->selectedRows())
            if (!words->isRowHidden(index.row()))
                rows.append(index.row());
        return rows;
    };
    QObject::connect(removeWord,&QPushButton::clicked,&dialog,[&] {
        auto rows = selectedWordRows();
        std::ranges::sort(rows, std::greater<int>{});
        for (const auto row : rows)
            words->removeRow(row);
    });
    QObject::connect(addReward,&QPushButton::clicked,&dialog,[&] {
        appendReward(Rule{Kind::RewardTimeout});
        requestRewards(false);
    });
    QObject::connect(removeReward,&QPushButton::clicked,&dialog,[&] {if(rewards->currentRow()>=0)rewards->removeRow(rewards->currentRow());});
    const auto editGroup = [&](const QString &oldName) {
        const auto room = selected;
        QInputDialog input(&dialog);
        input.setObjectName("AutoModerationGroupName");
        input.setFont(dialog.font());
        input.setWindowTitle(oldName.isEmpty() ? uiText("Create group") : uiText("Rename group"));
        input.setLabelText(uiText("Group name"));
        input.setTextValue(oldName);
        input.setOkButtonText(uiText("Save"));
        input.setCancelButtonText(uiText("Cancel"));
        if (automationdialog::run(input) != QDialog::Accepted ||
            room != selected || activeUid() != uid || !dialog.isVisible())
            return;

        const auto name = input.textValue().trimmed();
        if (!validGroupName(name))
        {
            status->setText(uiText("Enter a group name of up to 64 characters."));
            return;
        }
        auto &groups = draft[selected].groups;
        const auto key = groupKey(name);
        if (std::ranges::any_of(groups, [&](const auto &other) {
                return other != oldName && groupKey(other) == key;
            }))
        {
            status->setText(uiText("A group with this name already exists."));
            return;
        }
        if (oldName.isEmpty())
            groups.append(name);
        else
        {
            const auto groupIndex = groups.indexOf(oldName);
            if (groupIndex < 0)
                return;
            groups[groupIndex] = name;
            for (int row = 0; row < words->rowCount(); ++row)
                if (words->item(row, 1)->data(wordGroupRole).toString() == oldName)
                    setWordGroup(row, name);
        }
        status->clear();
        updateGroupFilter(name);
    };
    QObject::connect(groupMenu, &QMenu::aboutToShow, &dialog, [&] {
        delete groupMenu->findChild<QMenu *>("AutoModerationMoveToGroup",
                                            Qt::FindDirectChildrenOnly);
        groupMenu->clear();
        const auto current = activeWordGroup();
        auto *createGroup = groupMenu->addAction(uiText("Create group"));
        createGroup->setObjectName("AutoModerationCreateGroup");
        QObject::connect(createGroup, &QAction::triggered, &dialog, [&] { editGroup({}); });
        auto *renameGroup = groupMenu->addAction(uiText("Rename group"));
        renameGroup->setObjectName("AutoModerationRenameGroup");
        renameGroup->setEnabled(!current.isEmpty());
        QObject::connect(renameGroup, &QAction::triggered, &dialog, [&, current] { editGroup(current); });
        auto *removeGroup = groupMenu->addAction(uiText("Remove group"));
        removeGroup->setObjectName("AutoModerationRemoveGroup");
        removeGroup->setEnabled(!current.isEmpty());
        QObject::connect(removeGroup, &QAction::triggered, &dialog, [&, current] {
            draft[selected].groups.removeAll(current);
            for (int row = 0; row < words->rowCount(); ++row)
                if (words->item(row, 1)->data(wordGroupRole).toString() == current)
                    setWordGroup(row, {});
            updateGroupFilter({}, true);
            status->setText(uiText("Group removed. Its rules are now ungrouped."));
        });
        auto *move = groupMenu->addMenu(uiText("Move selected to group"));
        move->setObjectName("AutoModerationMoveToGroup");
        move->menuAction()->setObjectName("AutoModerationMoveToGroup");
        move->setEnabled(!selectedWordRows().isEmpty());
        const auto addMoveAction = [&](const QString &label, const QString &name) {
            auto *action = move->addAction(label);
            action->setData(name);
            QObject::connect(action, &QAction::triggered, &dialog, [&, name] {
                for (const auto row : selectedWordRows())
                    setWordGroup(row, name);
                filterWordRows();
            });
        };
        addMoveAction(uiText("Ungrouped"), {});
        for (const auto &name : draft.value(selected).groups)
            addMoveAction(name, name);
        styleMenu(move);
        styleMenu(groupMenu);
    });
    QObject::connect(refreshRewards,&QPushButton::clicked,&dialog,[&] {requestRewards(true);});
    QObject::connect(tabs,&QTabWidget::currentChanged,&dialog,[&](int index) {
        const bool commandTab = commands && tabs->widget(index)==commands;
        const bool eventTab = tabs->widget(index) == eventReplies;
        const bool ownScope = commandTab || eventTab;
        for (auto *widget : {static_cast<QWidget *>(channel),static_cast<QWidget *>(enabled),
                             static_cast<QWidget *>(dryRun),static_cast<QWidget *>(hint),
                             static_cast<QWidget *>(exceptions),static_cast<QWidget *>(saveButton),
                             static_cast<QWidget *>(status)})
            widget->setVisible(!ownScope);
        top->itemAt(0)->widget()->setVisible(!ownScope);
        if (commandFooter) commandFooter->setVisible(commandTab);
        eventFooter->setVisible(eventTab);
        eventReplies->setOpen(eventTab);
        if(tabs->widget(index)==rewardPage->parentWidget()) requestRewards(false);
    });
    QObject::connect(saveButton,&QPushButton::clicked,&dialog,[&] {
        collect();
        if(activeUid()!=uid || !s->healthy) {status->setText(uiText("Unable to save rules."));return;}
        const auto moderationSettings = [](Config config) {
            config.groups.clear();
            for (auto &rule : config.rules)
                rule.group.clear();
            return encode(config);
        };
        bool confirm=false;
        for(auto it=draft.cbegin();it!=draft.cend();++it)
        {
            if(!rooms.contains(it.key())) continue;
            const auto &c=it.value();
            if (!c.spam.validWarning())
            {
                status->setText(uiText("Enter up to 10 warning messages of up to 420 characters each. Use plain text without commands."));
                return;
            }
            if (!c.spam.valid())
            {
                status->setText(uiText("Check anti-spam settings for %1. The warning must come before the penalty.").arg(it.key()));
                return;
            }
            auto tc=std::dynamic_pointer_cast<TwitchChannel>(getApp()->getTwitch()->getChannelOrEmpty(it.key()));
            if(!tc || !permittedAutoModeration(*tc) || tc->roomId()!=c.roomId || !validate(c))
            {status->setText(uiText("Check moderation rules for %1: incomplete or duplicate rules.").arg(it.key()));return;}
            const auto old=s->configs.value(it.key());
            if(c.enabled && !c.dryRun && moderationSettings(c)!=moderationSettings(old)) confirm=true;
        }
        if(confirm)
        {
            QMessageBox confirmation(QMessageBox::Question,uiText("Enable real moderation?"),
                uiText("Rules can send warnings, time out or ban users, and delete messages on Twitch. Check them in test mode first."),
                QMessageBox::Yes|QMessageBox::No,&dialog);
            confirmation.setDefaultButton(QMessageBox::No);
            if(automationdialog::run(confirmation)!=QMessageBox::Yes) return;
        }
        // Recheck after the modal confirmation: accounts/roles may change.
        if(activeUid()!=uid) {dialog.reject();return;}
        for(auto it=draft.cbegin();it!=draft.cend();++it)
        {
            if(!rooms.contains(it.key()))continue;
            auto tc=std::dynamic_pointer_cast<TwitchChannel>(getApp()->getTwitch()->getChannelOrEmpty(it.key()));
            if(!tc || !permittedAutoModeration(*tc) || tc->roomId()!=it->roomId)
            {status->setText(uiText("Unable to save rules."));return;}
        }
        auto nextConfigs = s->configs;
        for(auto it=draft.cbegin();it!=draft.cend();++it)
            if(rooms.contains(it.key())) nextConfigs[it.key()]=it.value();
        status->setText(save(*s,nextConfigs)?uiText("Auto-reply rules saved."):uiText("Unable to save rules."));
    });
    QObject::connect(close,&QPushButton::clicked,&dialog,&QDialog::reject);
    const auto updateAvailability = [&] {
        const bool available = !channels.isEmpty() && s->healthy;
        saveButton->setEnabled(available);
        tabs->setEnabled(available || commands || !eventChannels.isEmpty());
        for (int index = 0; index < tabs->count(); ++index)
        {
            const auto *page = tabs->widget(index);
            tabs->setTabEnabled(index, page == commands ||
                (page == eventReplies ? !eventChannels.isEmpty() : available));
        }
        enabled->setEnabled(available);
        dryRun->setEnabled(available);
    };
    QTimer tick(&dialog);tick.setInterval(1000);
    QObject::connect(&tick,&QTimer::timeout,&dialog,[&] {
        if (!s->healthy && saveButton->isEnabled())
        {
            updateAvailability();
            status->setText(uiText("Moderation data could not be read or saved. Actions are disabled."));
        }
        if(activeUid()!=uid){dialog.reject();return;}
        if(!selected.isEmpty())
        {
            auto tc=std::dynamic_pointer_cast<TwitchChannel>(getApp()->getTwitch()->getChannelOrEmpty(selected));
            if(!tc || !permittedAutoModeration(*tc)){dialog.reject();return;}
        }
        const auto nextEvents = eventRooms();
        if (nextEvents != eventChannels)
        {
            eventChannels = nextEvents;
            eventReplies->setRooms(eventChannels);
            updateAvailability();
        }
        if(tabs->currentWidget()==historyPage->parentWidget())showHistory();
    });tick.start();
    if(!channels.isEmpty())load(channels.first());
    else status->setText(uiText("No verified moderator channels are currently available."));
    updateAvailability();
    if (channels.isEmpty() || !s->healthy)
    {
        if (commands)
            tabs->setCurrentWidget(commands);
        else if (!eventChannels.isEmpty())
            tabs->setCurrentWidget(eventReplies);
    }
    if(!s->healthy)status->setText(uiText("Moderation data could not be read or saved. Actions are disabled."));
    installMoltorinoDialogTheme(&dialog,[&] {
        applySheet();
        for(auto *child:dialog.findChildren<QWidget *>())child->setFont(font);
        for(auto *table:{words,rewards,history})table->verticalHeader()->setDefaultSectionSize(table->fontMetrics().height()+18);
        history->fitHistoryContents();
    });
    // Open large enough for the widest localized table and for the entire
    // editor at the active font scale. Only deliberate resizing / a small
    // monitor should require scrolling through the form.
    const int tableWidth = std::max({words->preferredReadableWidth(),
        rewards->preferredReadableWidth(), history->preferredReadableWidth()});
    const int naturalWidth = std::max(860, tableWidth + 72);
    const int naturalHeight = std::max(650, dialog.fontMetrics().height() * 29 + 92);
    auto *screen = parent ? parent->screen() : dialog.screen();
    const auto area = screen ? screen->availableGeometry().size() : QSize(naturalWidth + 40, naturalHeight + 48);
    dialog.resize(std::min(naturalWidth,std::max(540,area.width()-32)),
                  std::min(naturalHeight,std::max(390,area.height()-48)));
    automationdialog::run(dialog);
    tick.stop();
    for(auto *child:dialog.findChildren<QWidget *>())QObject::disconnect(child,nullptr,&dialog,nullptr);
}
} // namespace chatterino



