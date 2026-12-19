#include "providers/twitch/ModeratorAutoReplies.hpp"

#include "providers/twitch/AutoReplyFollowage.hpp"
#include "providers/twitch/AutoModeration.hpp"
#include "providers/twitch/AutoModerationRules.hpp"
#include "providers/twitch/ModeratorExtension.hpp"
#include "providers/twitch/AutomationDialog.hpp"
#include "providers/twitch/AutoReplyGuide.hpp"
#include "providers/twitch/CategoryTracker.hpp"
#include "providers/twitch/ModeratorModule.hpp"
#include "providers/twitch/ModeratorReplyFeatures.hpp"
#include "providers/twitch/ReplyQuestionConflicts.hpp"
#include "providers/twitch/AutoReplyDelay.hpp"
#include "providers/twitch/AutoReplyMessage.hpp"
#include "providers/twitch/FunReplyVariables.hpp"
#include "providers/twitch/AutoReplyWords.hpp"
#include "providers/twitch/AutoReplyRuleIndex.hpp"
#include "providers/twitch/RepeatCommand.hpp"
#include "providers/twitch/EventReplies.hpp"
#include "providers/twitch/ReplyVariants.hpp"
#include "providers/twitch/RepeatCommandPage.hpp"

#include "Application.hpp"
#include "common/Args.hpp"
#include "common/UiLanguage.hpp"
#include "common/network/NetworkRequest.hpp"
#include "common/network/NetworkResult.hpp"
#include "common/network/PublicModsAccess.hpp"
#include "common/network/PublicServerAccess.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "providers/twitch/TwitchChannel.hpp"
#include "providers/twitch/TwitchIrcServer.hpp"
#include "providers/twitch/api/Helix.hpp"
#include "singletons/Fonts.hpp"
#include "singletons/Paths.hpp"
#include "singletons/Settings.hpp"
#include "singletons/Theme.hpp"
#include "util/CancellationToken.hpp"
#include "widgets/dialogs/MoltorinoDialogTheme.hpp"
#include "widgets/Window.hpp"
#include "widgets/Notebook.hpp"
#include "widgets/splits/Split.hpp"
#include "widgets/splits/SplitContainer.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTimeEdit>
#include <QFormLayout>
#include <QFrame>
#include <QLineEdit>
#include <QSplitter>
#include <QStackedWidget>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QHeaderView>
#include <QHash>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QPushButton>
#include <QSaveFile>
#include <QScreen>
#include <QScrollArea>
#include <QSpinBox>
#include <QTabBar>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QPlainTextEdit>
#include <QQueue>
#include <QSignalBlocker>
#include <QUrlQuery>
#include <boost/signals2/connection.hpp>
#include <optional>
#include <algorithm>

namespace chatterino {
namespace {
constexpr auto MODULE_URL =
    "https://raw.githubusercontent.com/Mist10X/Chatterino-Noctis/main/moderator/module.json";
constexpr int MODULE_REFRESH_MS = 5 * 60 * 1000;
constexpr int MODULE_FRESH_MS = 6 * 60 * 1000;
constexpr int ACCESS_REFRESH_MS = 30 * 1000;
constexpr int ROLE_REFRESH_MS = 60 * 1000;
constexpr int ROLE_FRESH_MS = 90 * 1000;
constexpr int MAX_DEDUP = 8192;
constexpr int MAX_LOCAL_RULES = 200;
QPointer<ModeratorAutoReplies> service;

struct Rule {
    QString channel;
    QStringList triggers;
    QString reply;
    bool exact = true;
    bool enabled = true;
    QString title;
    bool allWords = false;
    QList<QStringList> wordSets;
    bool repeatCommand = false;
    QStringList replyVariants;
    int delaySeconds = 0;
    int userCooldown = 10;
    int funCooldown = -1;  // Negative for ordinary replies.

    QString label() const { return title.isEmpty() ? triggers.value(0) : title; }
};

QString currentId()
{
    const auto account = getApp()->getAccounts()->twitch.getCurrent();
    return account && !account->isAnon() ? account->getUserId() : QString{};
}

bool fresh(const QElapsedTimer &timer, int limit)
{
    return timer.isValid() && timer.elapsed() < limit;
}

bool validRule(const Rule &r)
{
    if (r.funCooldown >= 0 &&
        (!r.exact || r.allWords || r.repeatCommand ||
         !std::ranges::all_of(r.triggers, autoreply::validFunTrigger)))
        return false;
    return moderator::validChannel(r.channel) &&
           !r.triggers.empty() && r.triggers.size() <= 30 &&
           std::all_of(r.triggers.begin(), r.triggers.end(), [](const auto &trigger) {
               return !trigger.simplified().isEmpty() && trigger.size() <= 500;
           }) && r.title.size() <= 80 && moderator::validReply(r.reply) &&
           std::ranges::all_of(r.replyVariants, moderator::validReply) &&
           (!r.repeatCommand || (r.exact && !r.allWords && r.replyVariants.isEmpty() &&
                repeatcommand::validOutput(r.reply) &&
               std::all_of(r.triggers.begin(), r.triggers.end(), repeatcommand::validTrigger)));
}

bool prepareRule(Rule &r)
{
    if (!validRule(r)) return false;
    r.wordSets.clear();
    if (r.allWords)
        for (const auto &trigger : r.triggers)
        {
            auto words = autoreplywords::tokens(trigger);
            if (words.isEmpty()) return false;
            r.wordSets.append(std::move(words));
        }
    return true;
}

class RuleDialog final : public QDialog {
public:
    explicit RuleDialog(QWidget *parent) : QDialog(parent) {}
};

}

struct ModeratorAutoReplies::Impl {
    ModeratorAutoReplies &owner;
    QTimer timer;
    autoreply::UserCooldowns userCooldowns;
    autoreply::DelayQueue replyDelay;
    autoreply::DelayQueue eventDelay;
    boost::signals2::scoped_connection accountChanged;
    pajlada::Signals::SignalHolder settingsConnections;
    std::optional<moderator::Policy> policy;
    std::unique_ptr<moderator::Matcher> matcher;
    qint64 highestRevision = 0;
    QByteArray highestDigest;
    QElapsedTimer policyRequest, policyFresh, roleRequest, roleFresh;
    bool fetchingPolicy = false, fetchingRoles = false;
    std::unique_ptr<QNetworkAccessManager> accessNetwork;
    QElapsedTimer accessRequest;
    noctis::modsaccess::CachedAccess access;
    BoolSetting accessReconnectRequired{"/moltorino/moderator/accessReconnectRequired", false};
    QString accessInstallation;
    QByteArray accessClientId;
    quint64 accessLeaseGeneration = 0;
    quint64 accessRequestGeneration = 0;
    bool fetchingAccess = false;
    QString account, roleAccount;
    HelixModeratedChannels roles;
    CancellationToken roleToken;
    quint64 roleGeneration = 0;
    QList<Rule> rules;
    struct ChannelRules {
        int eligible = 0;
        std::vector<moderator::MatchRule> inputs;
        QList<qsizetype> indices;
        std::vector<moderator::MatchRule> funInputs;
        QList<qsizetype> funIndices;
        QSet<QString> funKeys;
    };
    QHash<QString, ChannelRules> preparedChannels;
    AutoReplyRuleIndex replyIndex;
    int indexedLimit = -1;

    void invalidateRuleIndex()
    {
        preparedChannels.clear();
        replyIndex.clear();
        indexedLimit = -1;
    }

    void ensureRuleIndex(int limit)
    {
        if (indexedLimit == limit)
            return;
        invalidateRuleIndex();
        for (qsizetype index = 0; index < rules.size(); ++index)
        {
            const auto &rule = rules.at(index);
            if (!rule.enabled || !validRule(rule))
                continue;
            auto &group = preparedChannels[rule.channel];
            if (++group.eligible > limit || rule.repeatCommand)
                continue;
            if (rule.funCooldown >= 0)
            {
                group.funInputs.push_back({rule.triggers, true, false, {}});
                group.funIndices.append(index);
                for (const auto &trigger : rule.triggers)
                    group.funKeys.insert(trigger.simplified().toCaseFolded());
                continue;
            }
            group.inputs.push_back({rule.triggers, rule.exact, rule.allWords, rule.wordSets});
            group.indices.append(index);
            for (const auto &trigger : rule.triggers)
            {
                if (rule.allWords)
                    replyIndex.addWords(rule.channel, trigger, index);
                else
                    replyIndex.add(rule.channel, trigger.simplified().toCaseFolded(),
                                   index, rule.exact);
            }
        }
        replyIndex.finalize();
        indexedLimit = limit;
    }

    bool enabled = false;
    int cooldown = 10;
    unsigned senderRoles = moderator::DEFAULT_SENDER_ROLES;
    bool mentionAuthor = false;
    QHash<QString, qint64> manualTimers;
    QHash<QString, moderator::CategoryState> categoryStates;
    QHash<QString, QElapsedTimer> lastReplies;
    QSet<QString> pauseFunRooms;

    bool funPaused(const TwitchChannel &channel) const
    {
        return pauseFunRooms.contains(channel.roomId()) && channel.isLive();
    }

    QHash<QString, QElapsedTimer> lastAccountReply;
    QHash<QString, QElapsedTimer> lastChannelSend;
    QSet<QString> seenEvents;
    QQueue<QString> eventOrder;
    repeatcommand::Batch repeatBatch;

    explicit Impl(ModeratorAutoReplies &o) : owner(o)
    {
    }
    ~Impl()
    {
        roleToken.cancel();
    }
    QString fileName() const
    {
        if (!moderator::validUserId(account))
            return {};
        return QDir(getApp()->getPaths().settingsDirectory).filePath(
            QStringLiteral("moderator-auto-replies-") + account + ".json");
    }
    std::optional<noctis::PublicServerCredential> currentLease() const
    {
#ifdef NOCTIS_PUBLIC_RELAY
        auto credential = noctis::publicServerCredential();
        if (credential && credential->twitchId == account.toLatin1())
            return credential;
#endif
        return {};
    }
    std::optional<noctis::PublicServerCredential> currentPolicyCredential() const
    {
#ifdef NOCTIS_PUBLIC_RELAY
        const auto credential = noctis::publicServerPolicyCredential();
        if (getSettings()->mist1xShareId && credential &&
            credential->twitchId == account.toLatin1())
            return credential;
#endif
        return {};
    }
    bool currentLeaseMatches() const
    {
        const auto lease = currentLease();
        return lease && lease->id == accessClientId &&
               lease->generation == accessLeaseGeneration;
    }
    bool granted() const
    {
        return policy && matcher && matcher->valid() &&
            fresh(policyFresh, MODULE_FRESH_MS) &&
            policy->expires > QDateTime::currentDateTimeUtc() &&
            account == currentId() && getSettings()->mist1xShareId &&
            !accessReconnectRequired && access.allows(account);
    }
    bool rolesValid() const
    {
        return granted() && roleAccount == account && fresh(roleFresh, ROLE_FRESH_MS);
    }
    bool hasChannelAccess() const
    {
        return rolesValid() && !roles.isEmpty();
    }
    HelixModeratedChannels includeOwnChannel(HelixModeratedChannels confirmed) const
    {
        const auto user = getApp()->getAccounts()->twitch.getCurrent();
        if (user && !user->isAnon() && user->getUserId() == account)
        {
            const auto login = user->getUserName().toLower();
            if (moderator::validChannel(login) && moderator::validUserId(account))
                confirmed.insert(login, account);
        }
        return confirmed;
    }
    QDir categoryDirectory() const
    {
        return moderator::categoryDirectory(getApp()->getPaths().settingsDirectory, this->account);
    }

    std::optional<QString> expand(TwitchChannel &channel, const QString &reply)
    {
        const auto status = channel.accessStreamStatus();
        const auto now = QDateTime::currentSecsSinceEpoch();
        categorytracker::State category;
        const auto uid = channel.roomId();
        if (status->live && moderator::hasCategoryTokens(reply) && moderator::validUserId(uid))
        {
            const auto observed = categorytracker::latest(uid);
            auto saved = this->categoryStates.value(uid);
            if (!observed.matches(status->streamId, status->gameId, now) &&
                saved.stream.isEmpty() && !getApp()->isTest())
                saved = moderator::readCategory(this->categoryDirectory().filePath(uid + ".json"));
            category = moderator::categoryForReply(saved, observed, status->streamId, status->gameId, now);
        }
        return moderator::expandReply(reply, status->live, status->streamId,
            status->gameId, status->game, category, this->manualTimers.value(channel.getName()), now);
    }

    void loadRules()
    {
        replyDelay.cancel();
        eventDelay.cancel();
        invalidateRuleIndex();
        rules.clear();
        enabled = false;
        cooldown = 10;
        senderRoles = moderator::DEFAULT_SENDER_ROLES;
        mentionAuthor = false;
        manualTimers.clear();
        pauseFunRooms.clear();
        categoryStates.clear();
        QFile file(fileName());
        if (fileName().isEmpty() || !file.open(QIODevice::ReadOnly) || file.size() > 1024 * 1024)
            return;
        const auto data = QJsonDocument::fromJson(file.readAll()).object();
        enabled = data.value("enabled").toBool(false);
        cooldown = std::clamp(data.value("cooldown").toInt(10), 0, 300);
        senderRoles = moderator::decodeRoles(data.value("senderRoles"));
        mentionAuthor = data.value("mentionAuthor").toBool(false);
        for (const auto &item : data.value("pauseFunRooms").toArray())
            if (moderator::validUserId(item.toString()))
                pauseFunRooms.insert(item.toString());
        manualTimers = moderator::decodeTimers(data.value("manualTimers").toObject(), QDateTime::currentSecsSinceEpoch());
        for (const auto &entry : data.value("rules").toArray())
        {
            const auto object = entry.toObject();
            Rule r{object.value("channel").toString(), {}, object.value("reply").toString(),
                   object.value("exact").toBool(true), object.value("enabled").toBool(true), object.value("title").toString(),
                   object.value("allWords").toBool(false)};
            r.repeatCommand = object.value("repeatCommand").toBool(false);
            r.delaySeconds = std::clamp(object.value("delaySeconds").toInt(), 0, autoreply::MaxDelaySeconds);
            r.replyVariants = replyvariants::fromJson(object.value("replyVariants").toArray());
            for (const auto &value : object.value("triggers").toArray())
                r.triggers.append(value.toString());
            autoreply::loadFunSettings(r, object, cooldown);
            if (prepareRule(r) && rules.size() < MAX_LOCAL_RULES)
                rules.append(std::move(r));
        }
    }
    bool save(bool newEnabled, int newCooldown, const QList<Rule> &newRules,
              unsigned newSenderRoles, const QHash<QString, qint64> &newTimers,
              std::optional<bool> newMentionAuthor = std::nullopt,
              const QSet<QString> *newPauseRooms = nullptr)
    {
        if (!granted() || !rolesValid() || newCooldown < 0 || newCooldown > 300 ||
            newRules.size() > MAX_LOCAL_RULES || newSenderRoles > 15 || newTimers.size() > 1000)
            return false;
        QJsonArray array;
        auto preparedRules = newRules;
        for (auto &r : preparedRules)
        {
            if (!prepareRule(r))
                return false;
            QJsonArray triggers;
            for (const auto &trigger : r.triggers)
                triggers.append(trigger);
            array.append(QJsonObject{{"channel", r.channel}, {"triggers", triggers},
                                     {"reply", r.reply},
                                     {"replyVariants", QJsonArray::fromStringList(r.replyVariants)},
                                     {"delaySeconds", r.delaySeconds},
                                      {"funCooldown", r.funCooldown}, {"userCooldown", r.userCooldown},
                                     {"exact", r.allWords || r.exact}, {"allWords", r.allWords},
                                     {"repeatCommand", r.repeatCommand},
                                     {"enabled", r.enabled}, {"title", r.title}});
        }
        const bool mention = newMentionAuthor.value_or(mentionAuthor);
        auto rooms = (newPauseRooms ? *newPauseRooms : pauseFunRooms).values();
        std::sort(rooms.begin(), rooms.end());
        QSaveFile file(fileName());
        const auto raw = QJsonDocument(QJsonObject{{"enabled", newEnabled},
            {"cooldown", newCooldown}, {"rules", array}, {"senderRoles", moderator::encodeRoles(newSenderRoles)},
            {"pauseFunRooms", QJsonArray::fromStringList(rooms)},
            {"manualTimers", moderator::encodeTimers(newTimers)}, {"mentionAuthor", mention}}).toJson();
        if (raw.size() > 1024 * 1024 || !file.open(QIODevice::WriteOnly) || file.write(raw) != raw.size() || !file.commit())
            return false;
        if (newPauseRooms)
        {
            // Toggling the live pause must not cancel unrelated queued replies.
            pauseFunRooms = *newPauseRooms;
            return true;
        }
        replyDelay.cancel();
        eventDelay.cancel();
        repeatBatch.cancel();
        invalidateRuleIndex();
        rules = std::move(preparedRules);
        enabled = newEnabled;
        cooldown = newCooldown;
        senderRoles = newSenderRoles;
        mentionAuthor = mention;
        manualTimers = newTimers;
        return true;
    }
    bool setTimer(const QString &channel, qint64 start)
    {
        if (!rolesValid() || !roles.contains(channel) || !moderator::validChannel(channel) ||
            start < 0 || start > QDateTime::currentSecsSinceEpoch()) return false;
        auto next = manualTimers;
        if (start) next.insert(channel, start);
        else next.remove(channel);
        return save(enabled, cooldown, rules, senderRoles, next);
    }
    bool permittedChannel(TwitchChannel &channel) const
    {
        const bool currentBroadcaster =
            channel.isBroadcaster() && channel.roomId() == account;
        const bool currentModerator =
            channel.isBroadcaster() ? currentBroadcaster : channel.isMod();
        return rolesValid() && !channel.isAnonymous() && currentModerator &&
               moderator::validChannel(channel.getName()) && roles.contains(channel.getName());
    }
    void invalidateRoles()
    {
        replyDelay.cancel();
        eventDelay.cancel();
        repeatBatch.cancel();
        roleToken.cancel();
        ++roleGeneration;
        fetchingRoles = false;
        roleAccount.clear();
        roles.clear();
        roleFresh.invalidate();
        roleRequest.invalidate();
    }
    void accountSelected()
    {
        const auto id = currentId();
        if (id == account)
            return;
        invalidateRoles();
        invalidateAccess();
        account = id;
        loadRules();
        owner.changed.invoke();
        // Helix updates its credentials on the same account-change signal.
        QTimer::singleShot(0, &owner, [this] { tick(); });
    }
    void invalidateAccess()
    {
        ++accessRequestGeneration;
        fetchingAccess = false;
        accessRequest.invalidate();
        accessClientId.clear();
    }
    void participationChanged()
    {
        if (!getSettings()->mist1xShareId && accessReconnectRequired.setValue(true))
            getSettings()->requestSave();
        invalidateAccess();
        invalidateRoles();
        owner.changed.invoke();
        if (!getApp()->isTest())
            QTimer::singleShot(0, &owner, [this] { tick(); });
    }
    void confirmReconnection()
    {
        if (access.allows(account) && accessReconnectRequired.setValue(false))
            getSettings()->requestSave();
    }
    void fetchAccess(const noctis::PublicServerCredential &credential)
    {
        if (fetchingAccess)
            return;
        accessRequest.start();
        fetchingAccess = true;
        if (!accessNetwork)
            accessNetwork = std::make_unique<QNetworkAccessManager>();
        const auto generation = ++accessRequestGeneration;
        const auto uid = account;
        const auto self = QPointer<ModeratorAutoReplies>(&owner);
        noctis::modsaccess::requestDecision(*accessNetwork,
            accessInstallation, credential, &owner,
            [self, uid, generation](noctis::modsaccess::Reply result) {
                if (!self)
                    return;
                auto &state = *self->impl_;
                if (state.accessRequestGeneration != generation ||
                    state.account != uid || currentId() != uid)
                    return;
                state.fetchingAccess = false;
                const auto credential = state.currentPolicyCredential();
                if (!credential || credential->id != state.accessClientId ||
                    credential->generation != state.accessLeaseGeneration ||
                    !result.decision)
                    return;
                // A verified denial still applies after the server tears down
                // the resource lease. Positive decisions require a live lease.
                if (result.decision->allows(uid) && !state.currentLeaseMatches())
                    return;
                const bool previouslyGranted = state.granted();
                state.access.apply(std::move(result), getApp()->getPaths().settingsDirectory);
                state.confirmReconnection();
                const bool currentlyGranted = state.granted();
                if (!currentlyGranted)
                    state.invalidateRoles();
                if (previouslyGranted != currentlyGranted)
                    self->changed.invoke();
                if (currentlyGranted)
                    state.tick();
            });
    }
    void updateAccess()
    {
        if (accessInstallation.isEmpty() && !getApp()->isTest())
        {
            accessInstallation = noctis::modsaccess::installationId();
            if (accessInstallation.isEmpty())
                return;
            access = noctis::modsaccess::cachedAccess(accessInstallation);
            owner.changed.invoke();
        }

        // An explicitly blocked client still needs to receive its signed
        // decision. Transport failures leave the last signed decision in use.
        const auto credential = currentPolicyCredential();
        if (!credential)
        {
            if (!accessClientId.isEmpty())
                invalidateAccess();
            return;
        }
        if (credential->id != accessClientId ||
            credential->generation != accessLeaseGeneration)
        {
            invalidateAccess();
            accessClientId = credential->id;
            accessLeaseGeneration = credential->generation;
        }
        if (!fresh(accessRequest, ACCESS_REFRESH_MS))
            fetchAccess(*credential);
    }
    void fetchModule()
    {
        if (fetchingPolicy)
            return;
        fetchingPolicy = true;
        policyRequest.start();
        const auto self = QPointer<ModeratorAutoReplies>(&owner);
        QUrl url(QString::fromLatin1(MODULE_URL));
        QUrlQuery query;
        query.addQueryItem("r", QString::number(QDateTime::currentSecsSinceEpoch() / 60));
        url.setQuery(query);
        NetworkRequest(url).caller(&owner).timeout(15000)
            .header("Cache-Control", "no-cache")
            .followRedirects(false)
            .onSuccess([self](const NetworkResult &result) {
                if (!self) return;
                auto &s = *self->impl_;
                s.fetchingPolicy = false;
                const auto p = moderator::verifyPolicy(result.getData(), moderator::ownerPublicKey(),
                                                        QDateTime::currentDateTimeUtc());
                // Access is checked separately against the signed server
                // decision. Still enforce signed module revision ordering.
                if (!p || p->revision < s.highestRevision ||
                    (p->revision == s.highestRevision && p->digest != s.highestDigest))
                {
                    s.policy.reset(); s.matcher.reset(); s.policyFresh.invalidate();
                    s.invalidateRoles(); self->changed.invoke(); return;
                }
                if (!s.policy || s.policy->digest != p->digest || !s.matcher)
                {
                    auto next = std::make_unique<moderator::Matcher>(p->source);
                    if (!next->valid())
                    {
                        s.policy.reset(); s.matcher.reset(); s.policyFresh.invalidate();
                        s.invalidateRoles(); self->changed.invoke(); return;
                    }
                    s.matcher = std::move(next);
                }
                s.highestRevision = p->revision;
                s.highestDigest = p->digest;
                s.policy = p;
                s.policyFresh.start();
                if (!s.granted()) s.invalidateRoles();
                self->changed.invoke();
                s.tick();
            })
            .onError([self](const NetworkResult &) {
                if (!self) return;
                auto &s = *self->impl_;
                s.fetchingPolicy = false; s.policy.reset(); s.matcher.reset();
                s.policyFresh.invalidate(); s.invalidateRoles(); self->changed.invoke();
            }).execute();
    }
    void fetchRoles()
    {
        if (!granted() || fetchingRoles)
            return;
        const auto uid = account;
        const auto generation = ++roleGeneration;
        roleRequest.start();
        fetchingRoles = true;
        roleToken.cancel();
        roleToken = CancellationToken(false);
        const auto self = QPointer<ModeratorAutoReplies>(&owner);
        getHelix()->getModeratedChannels(uid,
            [self, uid, generation](HelixModeratedChannels result) {
                if (!self) return;
                auto &s = *self->impl_;
                if (s.roleGeneration != generation || s.account != uid || currentId() != uid || !s.granted())
                    return;
                s.fetchingRoles = false;
                HelixModeratedChannels confirmed;
                for (auto it = result.cbegin(); it != result.cend(); ++it)
                {
                    const auto login = it.key().toLower();
                    if (moderator::validChannel(login) && moderator::validUserId(it.value()))
                        confirmed.insert(login, it.value());
                }
                confirmed = s.includeOwnChannel(std::move(confirmed));
                const bool diff = s.roles != confirmed || !s.rolesValid();
                s.roles = std::move(confirmed);
                s.roleAccount = uid;
                s.roleFresh.start();
                if (diff) self->changed.invoke();
            },
            [self, uid, generation](const QString &) {
                if (!self) return;
                auto &s = *self->impl_;
                if (s.roleGeneration != generation || s.account != uid)
                    return;
                s.fetchingRoles = false;
                s.roleFresh.invalidate(); s.roles.clear(); s.roleAccount.clear();
                self->changed.invoke();
            }, CancellationToken(roleToken));
    }
    void tick()
    {
        if (account != currentId())
        {
            accountSelected();
            return;
        }
        if (!moderator::validUserId(account))
            return;
        updateAccess();
        if (!fresh(policyRequest, MODULE_REFRESH_MS))
            fetchModule();
        if (granted() && !fresh(roleRequest, ROLE_REFRESH_MS))
            fetchRoles();
        if (hasChannelAccess()) moderatorextension::start();
        // Expiry must also remove UI while a request is stalled.
        if (policy && (!fresh(policyFresh, MODULE_FRESH_MS) ||
                       policy->expires <= QDateTime::currentDateTimeUtc()))
        {
            policy.reset(); matcher.reset(); invalidateRoles();
            owner.changed.invoke();
        }
        if (roleFresh.isValid() && !fresh(roleFresh, ROLE_FRESH_MS))
        {
            invalidateRoles();
            owner.changed.invoke();
        }
        if (fetchingRoles && !fresh(roleRequest, ROLE_FRESH_MS))
        {
            invalidateRoles();
            owner.changed.invoke();
        }
    }
    bool reserve(const QString &id)
    {
        if (seenEvents.contains(id)) return false;
        seenEvents.insert(id); eventOrder.enqueue(id);
        while (eventOrder.size() > MAX_DEDUP)
            seenEvents.remove(eventOrder.dequeue());
        return true;
    }
};

ModeratorAutoReplies &ModeratorAutoReplies::instance()
{
    if (!service)
        service = new ModeratorAutoReplies(qApp);
    return *service;
}
ModeratorAutoReplies *ModeratorAutoReplies::existing()
{
    return service;
}
ModeratorAutoReplies::ModeratorAutoReplies(QObject *parent)
    : QObject(parent), impl_(std::make_unique<Impl>(*this))
{
    if (getApp()->isTest() || getApp()->getArgs().safeMode ||
        getApp()->getArgs().uiSnapshot || getApp()->getArgs().dontSaveSettings)
        return;
    impl_->accountChanged = getApp()->getAccounts()->twitch.currentUserChanged.connect(
        [this] { impl_->accountSelected(); });
    getSettings()->mist1xShareId.connect([this](bool) { impl_->participationChanged(); },
                                       impl_->settingsConnections, false);
    if (!getSettings()->mist1xShareId)
        impl_->participationChanged();
    QObject::connect(&impl_->timer, &QTimer::timeout, this, [this] { impl_->tick(); });
    impl_->timer.start(5000);
    impl_->accountSelected();
}
ModeratorAutoReplies::~ModeratorAutoReplies() = default;
#ifdef CHATTERINO_WITH_TESTS
void ModeratorAutoReplies::configureFixture(const moderator::Policy &policy,
    const QString &roleAccount, const QStringList &roles, const QString &ruleChannel,
    unsigned senderMask, const QString &reply, bool allWords, int cooldownSeconds,
    bool mentionAuthor)
{
    if (!getApp()->isTest())
        return;
    auto &s = *impl_;
    s.account = currentId();
    s.policy = policy;
    s.matcher = std::make_unique<moderator::Matcher>(policy.source);
    s.roleAccount = roleAccount;
    HelixModeratedChannels confirmed;
    for (const auto &name : roles)
    {
        const auto channel = std::dynamic_pointer_cast<TwitchChannel>(
            getApp()->getTwitch()->getChannelOrEmpty(name));
        confirmed.insert(name, channel ? channel->roomId() : QString{});
    }
    s.roles = s.includeOwnChannel(std::move(confirmed));
    s.policyFresh.start();
    s.roleFresh.start();
    s.access = {noctis::modsaccess::Decision{}, true};
    s.enabled = true;
    s.cooldown = cooldownSeconds;
    s.senderRoles = senderMask;
    s.invalidateRuleIndex();
    s.rules = {{ruleChannel, {"fixture question"}, reply, true, true}};
    s.rules[0].allWords = allWords;
    s.mentionAuthor = mentionAuthor;
    prepareRule(s.rules[0]);
    changed.invoke();
}
void ModeratorAutoReplies::configureFixtureAccess(bool hasDecision, bool installationBlocked,
                                                  const QStringList &revokedTwitchIds)
{
    if (!getApp()->isTest())
        return;
    auto &s = *impl_;
    if (hasDecision)
    {
        s.access = {noctis::modsaccess::Decision{
            installationBlocked, QSet<QString>(revokedTwitchIds.begin(), revokedTwitchIds.end())},
            true};
        s.confirmReconnection();
    }
    changed.invoke();
}
void ModeratorAutoReplies::refreshFixtureAccess()
{
    if (!getApp()->isTest())
        return;
    impl_->updateAccess();
}
void ModeratorAutoReplies::changeFixtureParticipation(bool participating)
{
    if (!getApp()->isTest())
        return;
    getSettings()->mist1xShareId = participating;
    impl_->participationChanged();
}
void ModeratorAutoReplies::reloadFixtureRules()
{
    if (getApp()->isTest()) impl_->loadRules();
}
#endif
bool ModeratorAutoReplies::hasGrant() const { return impl_->granted(); }
bool ModeratorAutoReplies::hasChannelAccess() const { return impl_->hasChannelAccess(); }
bool ModeratorAutoReplies::canAutomoderate(TwitchChannel &channel) const
{
    return impl_->permittedChannel(channel);
}
bool permittedAutoModeration(TwitchChannel &channel)
{
    auto *module = ModeratorAutoReplies::existing();
    return module && module->canAutomoderate(channel);
}
QStringList ModeratorAutoReplies::channels() const
{
    if (!impl_->rolesValid())
        return {};
    auto list = impl_->roles.keys();
    list.sort(Qt::CaseInsensitive);
    return list;
}

QHash<QString, QString> ModeratorAutoReplies::verifiedRooms() const
{
    if (!impl_->rolesValid())
        return {};
    auto rooms = impl_->roles;
    rooms.removeIf([](auto it) {
        return !moderator::validUserId(it.value());
    });
    return rooms;
}

void eventreply::observe(TwitchChannel &channel, const Event &event)
{
    if (auto *replies = ModeratorAutoReplies::existing())
        replies->observeEvent(channel, event);
}

void ModeratorAutoReplies::observeEvent(TwitchChannel &channel,
                                       const eventreply::Event &event)
{
    auto &state = *impl_;
    const auto uid = state.account;
    const auto ready = [this, uid, room = event.roomId](TwitchChannel &target) {
        if (isAppAboutToQuit())
            return false;
        const auto &s = *impl_;
        if (s.account != uid || target.roomId() != room ||
            s.roles.value(target.getName()) != room || !s.permittedChannel(target))
            return false;
        const auto &restriction = target.ownRestrictionOf(uid);
        using Kind = TwitchChannel::OwnRestriction::Kind;
        return restriction.kind != Kind::Banned &&
               (restriction.kind != Kind::TimedOut ||
                restriction.until <= QDateTime::currentDateTimeUtc());
    };
    if (event.id.isEmpty() || !moderator::validUserId(event.roomId) ||
        automoderation::login(event.user).isEmpty() || !ready(channel))
        return;

    const auto rule = eventreply::match(eventreply::loadRules(uid), event);
    if (!rule)
        return;
    const auto output = eventreply::renderReply(*rule, event);
    if (output.isEmpty() || !moderatorextension::claimReplyEvent(event.roomId, event.id))
        return;

    const auto weak = channel.weakFromThis();
    auto send = [weak, uid, event, rule, output, ready] {
        const auto live = weak.lock();
        if (!live || !ready(*live) || eventreply::match(eventreply::loadRules(uid), event) != rule)
            return false;
        bool sent = false;
        live->sendMessageSignal.invoke(output, sent);
        return sent;
    };

    state.eventDelay.schedule(rule->delaySeconds,
        [this, repeats = rule->repeats, send = std::move(send)]() mutable {
            impl_->repeatBatch.enqueue(repeats, std::move(send));
        });
}

void ModeratorAutoReplies::observeStream(TwitchChannel &channel)
{
    auto &s = *impl_;
    if (!s.permittedChannel(channel) || !moderator::validUserId(channel.roomId())) return;
    const auto status = *channel.accessStreamStatus();
    if (!status.live || !status.startedAt.isValid()) return;
    const auto now = QDateTime::currentSecsSinceEpoch();
    const auto start = status.startedAt.toSecsSinceEpoch();
    const auto uid = channel.roomId();
    if (getApp()->isTest())
        s.categoryStates[uid].observe(status.streamId, status.gameId, status.game, start, now);
    else
    {
        s.categoryStates[uid] = moderator::observeCategoryFile(s.categoryDirectory(), uid, status.streamId,
            status.gameId, status.game, start, now);
    }
}

repeatcommand::InputResult repeatcommand::dispatchInput(
    TwitchChannel &channel, const QString &text, const std::function<bool()> &stillOpen)
{
    const auto command = parseInput(text);
    auto *module = ModeratorAutoReplies::existing();
    if (!command || !module)
        return InputResult::Unmatched;
    return module->runRepeat(channel, *command, {}, stillOpen);
}

repeatcommand::InputResult ModeratorAutoReplies::runRepeat(
    TwitchChannel &channel, const repeatcommand::Invocation &invocation,
    const QString &id, const std::function<bool()> &stillOpen)
{
    using Result = repeatcommand::InputResult;
    auto &s = *impl_;
    auto findRepeat = [](const Impl &state, const QString &name, const repeatcommand::Invocation &command) -> const Rule * {
        int eligible = 0;
        for (const auto &rule : state.rules)
        {
            if (!rule.enabled || rule.channel != name || !validRule(rule)) continue;
            if (state.policy && ++eligible > state.policy->maximumRules) break;
            if (rule.repeatCommand && repeatcommand::matches(rule.triggers, command)) return &rule;
        }
        return nullptr;
    };
    const auto *rule = findRepeat(s, channel.getName(), invocation);
    if (!rule)
        return Result::Unmatched;
    if (!invocation.count)
        return Result::InvalidCount;
    if (!s.enabled || !s.policy || s.account != currentId() || channel.roomId().isEmpty() ||
        !s.permittedChannel(channel) || !stillOpen())
        return Result::Unavailable;
    if (s.repeatBatch.active())
        return Result::Busy;
    const auto original = rule->reply;
    auto output = original.trimmed();
    if (output.contains(u'{'))
    {
        auto expanded = s.expand(channel, output);
        if (!expanded) return Result::Unavailable;
        output = *expanded;
    }
    output = twitchmention::commandText(output.simplified(), &channel);
    if (!moderator::validReply(output) || !repeatcommand::validOutput(output) ||
        (!id.isEmpty() && !moderatorextension::claimReplyEvent(channel.roomId(), id)))
        return Result::Unavailable;
    const auto uid = s.account;
    const auto room = channel.roomId();
    const auto name = channel.getName();
    const auto revision = s.policy->revision;
    const auto weak = std::weak_ptr<Channel>(channel.sharedFromThis());
    autoreply::resolveFollowage(channel, uid, std::move(output),
        [this, weak, guard = s.replyDelay.guard(), uid, room, name, invocation, original, revision, findRepeat, stillOpen](QString output) {
            if (guard.expired() || isAppAboutToQuit() || !moderator::validReply(output) ||
                !repeatcommand::validOutput(output) || impl_->repeatBatch.active())
                return;
            impl_->repeatBatch.startCommand(invocation.count, [this, weak, uid, room, name, invocation, original, output, revision, findRepeat, stillOpen] {
                if (isAppAboutToQuit()) return false;
                auto &state = *impl_;
                const auto live = std::dynamic_pointer_cast<TwitchChannel>(weak.lock());
                if (!live || !stillOpen() || !state.enabled || state.account != uid || currentId() != uid ||
                    live->roomId() != room || !state.permittedChannel(*live) || !state.policy ||
                    state.policy->revision != revision) return false;
                const auto *configured = findRepeat(state, name, invocation);
                if (!configured || configured->reply != original) return false;
                if (original.contains(u'{') && !state.expand(*live, original))
                    return false;
                const auto &restriction = live->ownRestrictionOf(uid);
                using Restriction = TwitchChannel::OwnRestriction::Kind;
                if (restriction.kind == Restriction::Banned || (restriction.kind == Restriction::TimedOut &&
                    restriction.until > QDateTime::currentDateTimeUtc())) return false;
                bool sent = false;
                const QScopedValueRollback<const TwitchChannel *> dispatch(
                    repeatcommand::sendingCommand, live.get());
                live->sendMessageSignal.invoke(output, sent);
                return sent;
            });
        });
    return Result::Handled;
}

void ModeratorAutoReplies::maybeReply(TwitchChannel &channel, Communi::TagsRef tags,
                                       const QString &text, const QString &login)
{
    auto &s = *impl_;
    if (!s.enabled || !s.permittedChannel(channel))
        return;
    const auto id = tags.getOrEmpty("id");
    const auto sender = tags.getOrEmpty("user-id");
    if (id.isEmpty() || id.size() > 128 || !moderator::validUserId(sender) ||
        s.seenEvents.contains(id))
        return;
    const auto roomId = tags.getOrEmpty("room-id");
    const auto sourceRoom = tags.getOrEmpty("source-room-id");
    if ((!sourceRoom.isEmpty() && (roomId.isEmpty() || sourceRoom != roomId)) ||
        tags.getOrEmpty("msg-id") == "sharedchatnotice")
        return;
    const auto &restriction = channel.ownRestrictionOf(s.account);
    using Restriction = TwitchChannel::OwnRestriction::Kind;
    if (restriction.kind == Restriction::Banned ||
        (restriction.kind == Restriction::TimedOut && restriction.until > QDateTime::currentDateTimeUtc()))
        return;
    // Reserve even a message received during a cooldown. A repeated event
    // after the cooldown must not turn into a new intent to send.
    const bool own = sender == s.account;
    if (own && (!text.startsWith(u'!') || roomId.isEmpty() || roomId != channel.roomId() ||
                tags.has("historical") || !repeatcommand::ownsCommand(sender, currentId(), s.account,
                    channel.isMod() || channel.isBroadcaster())))
        return;
    if (!s.reserve(id))
        return;
    // Only the explicit numeric form can start a repeat batch.
    if (const auto invocation = own ? repeatcommand::parse(text) : std::nullopt)
    {
        this->runRepeat(channel, *invocation, id, [] { return true; });
        return;
    }
    const bool allowRegular = !own && moderator::acceptsRole(s.senderRoles, moderator::senderRole(tags));
    if (!allowRegular && !text.startsWith(u'!'))
        return;
    const auto roomKey = s.account + '/' + channel.getName();
    auto &global = s.lastAccountReply[s.account];
    auto &channelSend = s.lastChannelSend[roomKey];
    if (fresh(channelSend, 1000 * s.policy->minimumCooldown) || fresh(global, 1000) ||
        (!text.startsWith(u'!') && fresh(s.lastReplies[roomKey], 1000 * s.cooldown)))
        return;
    s.ensureRuleIndex(s.policy->maximumRules);
    const auto group = s.preparedChannels.constFind(channel.getName());
    if (group == s.preparedChannels.cend())
        return;
    // The local index only rejects misses. Keep signed selection authoritative.
    const auto match = [&](const QString &input) -> std::optional<size_t> {
        if (s.replyIndex.match(channel.getName(), input.simplified().toCaseFolded()) < 0)
            return std::nullopt;
        return s.matcher->match(input, group->inputs);
    };
    std::optional<size_t> matched;
    if (allowRegular)
        matched = match(text);
    if (allowRegular && !matched && tags.has("reply-parent-user-login"))
    {
        const auto addressed = autoreply::replyTriggerText(
            tags.getOrEmpty("reply-parent-user-login"), text);
        if (!addressed.isEmpty())
            matched = match(addressed);
    }
    QString targetLogin;
    const auto *indices = &group->indices;
    if (!matched && text.startsWith(u'!') && !group->funInputs.empty() &&
        !s.funPaused(channel))
    {
        indices = &group->funIndices;
        matched = autoreply::matchFun(text, targetLogin,
            [&](const QString &input) -> std::optional<size_t> {
                if (!group->funKeys.contains(input.toCaseFolded()))
                    return std::nullopt;
                return s.matcher->match(input, group->funInputs);
            });
    }
    if (!matched || *matched >= static_cast<size_t>(indices->size()))
        return;
    const auto &rule = s.rules.at(indices->at(static_cast<qsizetype>(*matched)));
    const auto key = autoreply::cooldownKey(rule, roomKey);
    const auto pause = rule.funCooldown < 0 ? s.cooldown : rule.funCooldown;
    auto &last = s.lastReplies[key];
    const int personal = rule.funCooldown < 0 ? 0 : rule.userCooldown;
    const auto userKey = personal ? key + u'/' + sender : QString{};
    if (fresh(last, 1000 * pause) || s.userCooldowns.active(userKey))
        return;
    const auto author = twitchmention::casedLogin(login, tags.getOrEmpty("display-name"));
    const auto dispatch = [this, id, sender, author, targetLogin, key, pause, roomKey, userKey, personal](
                              TwitchChannel &channel, const Rule &rule,
                              const QStringList &participants) {
        auto &s = *impl_;
        if (rule.funCooldown >= 0 && s.funPaused(channel)) return;
        bool standalone = false;
        auto reply = replyvariants::choose(rule.reply, rule.replyVariants,
            [&](const QString &text) {
                auto output = rule.funCooldown >= 0 ? funreply::expand(text).trimmed() : text.trimmed();
                standalone = rule.funCooldown >= 0 || output.startsWith("{user}");
                if (output.contains(u'{'))
                    output = autoreply::expandParticipants(
                        output, channel, author,
                        getApp()->getAccounts()->twitch.getCurrent()->getUserName(), targetLogin, participants);
                if (output.contains(u'{'))
                    output = s.expand(channel, output).value_or(QString{});
                // A bot response must never echo back as a command.
                if (rule.funCooldown >= 0 && !repeatcommand::validOutput(output))
                    return QString{};
                return moderator::validReply(output) ? output : QString{};
            });
        if (reply.isEmpty() || !s.permittedChannel(channel))
            return;
        if (s.mentionAuthor && !standalone)
        {
            reply = autoreply::withAuthorMention(author, reply);
            if (reply.isEmpty())
                return;
        }
        if (!moderatorextension::claimReplyEvent(channel.roomId(),id))
            return;
        autoreply::resolveFollowage(channel, sender, std::move(reply),
            [this, id, weak = channel.weakFromThis(), guard = s.replyDelay.guard(),
             uid = s.account, room = channel.roomId(), delay = rule.delaySeconds,
             fun = rule.funCooldown >= 0, plain = standalone || s.mentionAuthor,
             key, pause, roomKey, userKey, personal](QString reply) {
                if (guard.expired() || isAppAboutToQuit() || !moderator::validReply(reply) ||
                    (fun && !repeatcommand::validOutput(reply)))
                    return;
                auto &s = *impl_;
                const auto live = weak.lock();
                if (!s.enabled || s.account != uid || !live || live->roomId() != room ||
                    !s.permittedChannel(*live) || (fun && s.funPaused(*live)))
                    return;
                auto &last = s.lastReplies[key];
                auto &global = s.lastAccountReply[uid];
                auto &channelSend = s.lastChannelSend[roomKey];
                if (fresh(last, 1000 * pause) || s.userCooldowns.active(userKey) ||
                    fresh(channelSend, 1000 * s.policy->minimumCooldown) || fresh(global, 1000))
                    return;
                const auto &limit = live->ownRestrictionOf(uid);
                using Kind = TwitchChannel::OwnRestriction::Kind;
                if (limit.kind == Kind::Banned ||
                    (limit.kind == Kind::TimedOut && limit.until > QDateTime::currentDateTimeUtc()))
                    return;
                const auto send = [reply = std::move(reply), id, plain](TwitchChannel &target) {
                    if (plain)
                        target.sendMessage(reply);
                    else
                        target.sendReply(reply, id);
                };
                if (delay == 0)
                {
                    last.start();
                    channelSend.start();
                    s.userCooldowns.start(userKey, personal);
                    global.start();
                    send(*live);
                    return;
                }

                s.replyDelay.schedule(delay,
                    [this, weak, uid, room, send, key, pause, roomKey, userKey, personal, fun] {
                        if (isAppAboutToQuit())
                            return;
                        auto &state = *impl_;
                        const auto live = weak.lock();
                        if (!state.enabled || state.account != uid || !live ||
                            live->roomId() != room || !state.permittedChannel(*live) ||
                            (fun && state.funPaused(*live)))
                            return;
                        const auto &restriction = live->ownRestrictionOf(uid);
                        using Kind = TwitchChannel::OwnRestriction::Kind;
                        if (restriction.kind == Kind::Banned ||
                            (restriction.kind == Kind::TimedOut &&
                             restriction.until > QDateTime::currentDateTimeUtc()))
                            return;
                        auto &last = state.lastReplies[key];
                        auto &global = state.lastAccountReply[uid];
                        auto &channelSend = state.lastChannelSend[roomKey];
                        if (fresh(last, 1000 * pause) || state.userCooldowns.active(userKey) ||
                            fresh(channelSend, 1000 * state.policy->minimumCooldown) ||
                            fresh(global, 1000))
                            return;
                        last.start();
                        channelSend.start();
                        state.userCooldowns.start(userKey, personal);
                        global.start();
                        send(*live);
                    });
            });
    };
    if (!autoreply::needsParticipants(rule, targetLogin))
    {
        dispatch(channel, rule, {});
        return;
    }
    autoreply::requestParticipants(channel,
        [this, weak = channel.weakFromThis(), guard = s.replyDelay.guard(), room = channel.roomId(),
         rule, uid = s.account, dispatch, key, pause, roomKey, userKey]
        (const QStringList &names) {
            if (guard.expired() || isAppAboutToQuit())
                return;
            const auto live = weak.lock();
            auto &state = *impl_;
            if (!live || live->roomId() != room || !state.enabled || state.account != uid || !state.policy || !state.permittedChannel(*live) ||
                fresh(state.lastReplies[key], 1000 * pause) || state.userCooldowns.active(userKey) ||
                fresh(state.lastChannelSend[roomKey], 1000 * state.policy->minimumCooldown) ||
                fresh(state.lastAccountReply[uid], 1000))
                return;
            const auto &limit = live->ownRestrictionOf(uid);
            if (limit.kind == Restriction::Banned ||
                (limit.kind == Restriction::TimedOut &&
                 limit.until > QDateTime::currentDateTimeUtc()))
                return;
            dispatch(*live, rule, names);
        });
}

void ModeratorAutoReplies::open(QWidget *parent)
{
    if (!hasChannelAccess()) return;
    if (automationdialog::raiseExisting("NoctisAutoReplyEditor")) return;
    moderatorextension::UiLease moduleUi;
    const auto &bundle=moderatorextension::active();
    auto &s = *impl_;
    const auto uid = s.account;
    const auto allowed = channels();
    const auto revision = s.policy->revision;
    const auto minimumCooldown = s.policy->minimumCooldown;
    const auto maximumRules = s.policy->maximumRules;
    RuleDialog dialog(parent);
    dialog.setObjectName("NoctisAutoReplyEditor");
    dialog.setWindowTitle(uiText("Chat auto-replies"));
    dialog.resize(880, 570);
    const auto scale = std::clamp(getSettings()->getClampedUiScale(), 1.F, 1.4F);
    auto font = getApp()->getFonts()->getFont(FontStyle::ChatMedium, scale);
    font.setWeight(std::max(font.weight(), QFont::Medium));
    dialog.setFont(font);
    auto *layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(12, 8, 12, 8);
    layout->setSpacing(8);

    auto *header = new QHBoxLayout;
    auto *primary = new QTabBar(&dialog);
    primary->setObjectName("ModeratorReplyTabs");
    primary->setDrawBase(false);
    primary->setExpanding(false);
    const QStringList nativePages{"rules","options","timer"};
    const QStringList titles{"Reply rules","Options","Manual timer"};
    for(const auto &id:bundle.replyOrder)
    {
        const int page=nativePages.indexOf(id);
        const int tab=primary->addTab(bundle.label(id,titles[page]));
        primary->setTabData(tab,page);
    }
    const int funTab = primary->addTab(uiText("Fun commands"));
    primary->setTabData(funTab, 3);
    const auto rulesTab = [&] {
        for (int i = 0; i < primary->count(); ++i)
            if (primary->tabData(i).toInt() == 0)
                return i;
        return 0;
    }();
    bool funPage = false;
    auto *enabled = new QCheckBox(uiText("Enable replies to chat messages"), &dialog);
    auto *help = new QPushButton(uiText("Help"), &dialog);
    help->setObjectName("ModeratorHelpButton");
    QObject::connect(help, &QPushButton::clicked, &dialog, [&dialog, font] { autoreply::openGuide(dialog, font); });
    enabled->setChecked(s.enabled);
    header->addWidget(primary);
    header->addStretch();
    header->addWidget(help);
    auto *moderation = new QPushButton(bundle.label("moderation","Automatic moderation"), &dialog);
    moderation->setObjectName("AutoModerationButton");
    header->addWidget(moderation);
    header->addWidget(enabled);
    layout->addLayout(header);
    auto *pages = new QStackedWidget(&dialog);
    pages->setObjectName("ModeratorReplyPages");
    layout->addWidget(pages, 1);

    auto *rulesPage = new QWidget(pages);
    auto *ruleLayout = new QVBoxLayout(rulesPage);
    ruleLayout->setContentsMargins(0, 0, 0, 0);
    auto *tabs = new QTabBar(rulesPage);
    tabs->setObjectName("ModeratorChannelTabs");
    tabs->setDrawBase(false);
    tabs->setUsesScrollButtons(true);
    tabs->setExpanding(false);
    tabs->setElideMode(Qt::ElideNone);
    for (const auto &channel : allowed) tabs->addTab(channel);
    if (auto *window = dynamic_cast<Window *>(parent))
        if (auto *page = window->getNotebook().getSelectedPage())
            if (auto *split = page->getSelectedSplit())
                if (auto channel = split->getSelectedChannel())
                {
                    const auto index = allowed.indexOf(channel->getName());
                    if (index >= 0) tabs->setCurrentIndex(static_cast<int>(index));
                }
    auto *channelRow = new QHBoxLayout;
    channelRow->addWidget(tabs, 1);
    auto *pauseLive = new QCheckBox(uiText("Pause fun commands while live"), rulesPage);
    pauseLive->setObjectName("PauseFunLive");
    pauseLive->hide();
    channelRow->addWidget(pauseLive);
    ruleLayout->addLayout(channelRow);
    const auto selectedRoom = [&] { return s.roles.value(tabs->tabText(tabs->currentIndex())); };
    const auto updatePause = [&] {
        const auto room = selectedRoom();
        pauseLive->setEnabled(moderator::validUserId(room));
        pauseLive->setChecked(s.pauseFunRooms.contains(room));
    };
    QObject::connect(tabs, &QTabBar::currentChanged, &dialog, updatePause);

    auto *hint = new QLabel(uiText("No verified moderator channels are currently available."), rulesPage);
    hint->setObjectName("SecondaryText");
    hint->setWordWrap(true);
    hint->setVisible(allowed.isEmpty());
    ruleLayout->addWidget(hint);
    auto *splitter = new QSplitter(Qt::Horizontal, rulesPage);
    auto *table = new QTableWidget(0, 2, splitter);
    table->setObjectName("ModeratorRulesTable");
    table->setHorizontalHeaderLabels({uiText("Rule or group"), uiText("Status")});
    table->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    table->verticalHeader()->hide();
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setShowGrid(false);
    table->setAlternatingRowColors(true);
    table->setMinimumWidth(qRound(180 * scale));

    auto *editor = new QFrame(splitter);
    editor->setObjectName("RuleEditor");
    auto *fields = new QVBoxLayout(editor);
    fields->setContentsMargins(14, 8, 14, 8);
    auto *form = new QFormLayout;
    auto *channelName = new QLabel(editor);
    auto *group = new QLineEdit(editor);
    group->setObjectName("ModeratorGroupName");
    group->setMaxLength(80);
    group->setPlaceholderText(uiText("Optional group name"));
    form->addRow(uiText("Channel"), channelName);
    form->addRow(uiText("Group"), group);
    auto *matchMode = new QComboBox(editor);
    matchMode->setObjectName("ModeratorMatchMode");
    matchMode->addItem(uiText("Full match"));
    matchMode->addItem(uiText("Contains phrase"));
    matchMode->addItem(uiText("All words"));
    form->addRow(uiText("Matching mode"), matchMode);
    auto *funCooldown = new QSpinBox(editor);
    funCooldown->setObjectName("FunCommandCooldown");
    funCooldown->setRange(0, autoreply::MaxFunCooldown);
    funCooldown->setSuffix(uiText(" sec"));
    funCooldown->setKeyboardTracking(false);
    auto *userCooldown = new QSpinBox(editor);
    userCooldown->setObjectName("FunUserCooldown");
    userCooldown->setRange(0, autoreply::MaxFunCooldown);
    userCooldown->setSuffix(uiText(" sec"));
    userCooldown->setKeyboardTracking(false);
    auto *pauses = new QWidget(editor);
    auto *pauseRow = new QHBoxLayout(pauses);
    pauseRow->setContentsMargins(0, 0, 0, 0);
    pauseRow->addWidget(funCooldown, 1);
    auto *perUser = new QLabel(uiText("Per user"), pauses);
    perUser->setBuddy(userCooldown);
    pauseRow->addWidget(perUser);
    pauseRow->addWidget(userCooldown, 1);
    form->addRow(uiText("Global cooldown"), pauses);
    form->setRowVisible(pauses, false);
    auto *delay = new QSpinBox(editor);
    delay->setObjectName("AutoReplyDelay");
    delay->setRange(0, autoreply::MaxDelaySeconds);
    delay->setSuffix(uiText(" sec"));
    delay->setSpecialValueText(uiText("No delay"));
    delay->setKeyboardTracking(false);
    fields->addLayout(form);
    auto *ruleEnabled = new QCheckBox(uiText("Enable rule"), editor);
    auto *flags = new QHBoxLayout;
    flags->addWidget(ruleEnabled);
    flags->addStretch();
    auto *delayLabel = new QLabel(uiText("Delay before replying"), editor);
    delayLabel->setBuddy(delay);
    flags->addWidget(delayLabel);
    flags->addWidget(delay);
    fields->addLayout(flags);
    const int lineHeight = QFontMetrics(font).lineSpacing();
    auto *edit = new QPlainTextEdit(editor);
    edit->setObjectName("ModeratorTriggerVariants");
    edit->setPlaceholderText(uiText("One question per line"));
    const auto updateTriggerHint = [edit, matchMode, &funPage] {
        if (funPage)
        {
            edit->setPlaceholderText(uiText("!command <user> · one command per line"));
            return;
        }
        edit->setPlaceholderText(uiText(matchMode->currentIndex() == 3
            ? "One command per line, e.g. !tg. Type !tg 5 in chat."
            : matchMode->currentIndex() == 2
            ? "All words on any one line must appear in the message, in any order."
            : "One question per line"));
    };
    QObject::connect(matchMode, &QComboBox::currentIndexChanged, &dialog, updateTriggerHint);
    edit->setTabChangesFocus(true);
    edit->setMinimumHeight(3 * lineHeight + 16);
    edit->document()->setDocumentMargin(7);
    edit->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto *reply = new QPlainTextEdit(editor);
    reply->setObjectName("ModeratorReplyText");
    reply->setTabChangesFocus(true);
    reply->setMinimumHeight(3 * lineHeight + 16);
    auto *textFields = new QSplitter(Qt::Vertical, editor);
    textFields->setChildrenCollapsible(false);
    textFields->setHandleWidth(7);
    const auto addTextField = [&](const QString &caption, QPlainTextEdit *input) {
        auto *section = new QWidget(textFields);
        auto *sectionLayout = new QVBoxLayout(section);
        sectionLayout->setContentsMargins(0, 0, 0, 0);
        auto *label = new QLabel(caption, section);
        sectionLayout->addWidget(label);
        sectionLayout->addWidget(input, 1);
        textFields->addWidget(section);
        return label;
    };
    auto *triggerLabel = addTextField(uiText("Question variants"), edit);
    addTextField(uiText("Reply variants · one per line"), reply);
    reply->setPlaceholderText(uiText("A reply is picked at random."));
    QObject::connect(matchMode, &QComboBox::currentIndexChanged, &dialog, [matchMode, triggerLabel] {
        triggerLabel->setText(uiText(matchMode->currentIndex() == 3 ? "Repeat commands" : "Question variants"));
    });
    fields->addWidget(textFields, 1);
    auto *variables = new QLabel(uiText("Variables: {game}, {game_time}, {game_since}, {game_total}, {timer}, {followage}"), editor);
    variables->setObjectName("SecondaryText");
    variables->setToolTip(uiText("Use {user} for the author and {random_user} for a random chatter."));
    variables->setTextFormat(Qt::PlainText);
    variables->setWordWrap(true);
    fields->addWidget(variables);
    splitter->addWidget(table);
    splitter->addWidget(editor);
    splitter->setChildrenCollapsible(false);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 2);
    splitter->setSizes({290, 590});
    ruleLayout->addWidget(splitter, 1);
    pages->addWidget(rulesPage);

    auto *optionsPage = new QWidget(pages);
    auto *options = new QVBoxLayout(optionsPage);
    options->setSpacing(12);
    auto *restriction = new QLabel(uiText("Auto-replies are available only on your verified moderator channels."), optionsPage);
    restriction->setObjectName("SecondaryText");
    restriction->setWordWrap(true);
    options->addWidget(restriction);
    auto *cooldownRow = new QHBoxLayout;
    auto *cooldown = new QSpinBox(optionsPage);
    cooldown->setObjectName("ModeratorReplyCooldown");
    cooldown->setRange(minimumCooldown, 300);
    cooldown->setValue(std::max(s.cooldown, minimumCooldown));
    cooldown->setSuffix(uiText(" sec"));
    if (minimumCooldown == 0)
        cooldown->setSpecialValueText(uiText("No extra pause"));
    cooldown->setKeyboardTracking(false);
    cooldownRow->addWidget(new QLabel(uiText("Pause between replies in a channel"), optionsPage));
    cooldownRow->addWidget(cooldown);
    cooldownRow->addStretch();
    options->addLayout(cooldownRow);
    auto *deliveryRow = new QHBoxLayout;
    auto *deliveryMode = new QComboBox(optionsPage);
    deliveryMode->setObjectName("AutoReplyDeliveryMode");
    deliveryMode->addItem(uiText("Reply to message"), false);
    deliveryMode->addItem(uiText("Mention the author (@username)"), true);
    deliveryMode->setCurrentIndex(s.mentionAuthor ? 1 : 0);
    auto *deliveryLabel = new QLabel(uiText("Send as"), optionsPage);
    deliveryLabel->setBuddy(deliveryMode);
    deliveryRow->addWidget(deliveryLabel);
    deliveryRow->addWidget(deliveryMode);
    deliveryRow->addStretch();
    options->addLayout(deliveryRow);
    auto *rolesRow = new QHBoxLayout;
    rolesRow->addWidget(new QLabel(uiText("Reply to"), optionsPage));
    QList<std::pair<moderator::SenderRole, QCheckBox *>> roleChecks;
    for (const auto &option : moderator::ROLE_OPTIONS)
    {
        auto *check = new QCheckBox(uiText(option.label), optionsPage);
        check->setObjectName(QStringLiteral("ModeratorSenderRole_") + QString::fromLatin1(option.key));
        check->setChecked(moderator::acceptsRole(s.senderRoles, option.role));
        rolesRow->addWidget(check);
        roleChecks.append({option.role, check});
    }
    rolesRow->addStretch();
    options->addLayout(rolesRow);
    auto *trackingHelp = new QLabel(uiText("Category timers use saved observations. If an observation is missing, timing starts with the first reading available."), optionsPage);
    trackingHelp->setObjectName("SecondaryText");
    trackingHelp->setWordWrap(true);
    options->addWidget(trackingHelp);
    options->addStretch();
    pages->addWidget(optionsPage);

    auto *timerPage = new QWidget(pages);
    auto *timerLayout = new QVBoxLayout(timerPage);
    auto *timerForm = new QFormLayout;
    auto *timerChannel = new QComboBox(timerPage);
    timerChannel->setObjectName("ModeratorTimerChannel");
    timerChannel->addItems(allowed);
    timerForm->addRow(uiText("Channel"), timerChannel);
    auto *elapsed = new QLabel(timerPage);
    elapsed->setObjectName("ModeratorTimerElapsed");
    timerForm->addRow(uiText("Elapsed time"), elapsed);
    auto *startMode = new QComboBox(timerPage);
    startMode->setObjectName("ModeratorTimerStartMode");
    startMode->addItems({uiText("Minutes ago"), uiText("Local date and time")});
    auto *minutesAgo = new QSpinBox(timerPage);
    minutesAgo->setObjectName("ModeratorTimerMinutes");
    minutesAgo->setRange(0, 525600);
    minutesAgo->setSpecialValueText(uiText("Now"));
    auto *startDate = new QDateTimeEdit(timerPage);
    startDate->setObjectName("ModeratorTimerDate");
    startDate->setDisplayFormat("dd.MM.yyyy  HH:mm:ss");
    auto *startOptions = new QHBoxLayout;
    startOptions->addWidget(startMode);
    startOptions->addWidget(minutesAgo);
    startOptions->addWidget(startDate);
    startOptions->addStretch();
    timerForm->addRow(uiText("Timer start"), startOptions);
    timerLayout->addLayout(timerForm);
    auto *timerAction = new QPushButton(timerPage);
    timerAction->setObjectName("ModeratorTimerAction");
    timerAction->setAutoDefault(false);
    timerAction->setMinimumWidth(std::max(QFontMetrics(font).horizontalAdvance(uiText("Start timer")),
        QFontMetrics(font).horizontalAdvance(uiText("Stop timer"))) + qRound(24 * scale));
    auto *timerApply = new QPushButton(uiText("Apply start time"), timerPage);
    timerApply->setObjectName("ModeratorTimerApply");
    timerApply->setAutoDefault(false);
    auto *timerButtons = new QHBoxLayout;
    timerButtons->addWidget(timerApply); timerButtons->addWidget(timerAction); timerButtons->addStretch();
    timerLayout->addLayout(timerButtons);
    auto *timerHelp = new QLabel(uiText("Use {timer} in a reply. It is sent only while this channel's timer is running."), timerPage);
    timerHelp->setObjectName("SecondaryText");
    timerHelp->setWordWrap(true);
    timerLayout->addWidget(timerHelp);
    timerLayout->addStretch();
    pages->addWidget(timerPage);

    auto *buttons = new QHBoxLayout;
    auto *add = new QPushButton(uiText("Add rule or group"), &dialog);
    add->setObjectName("AutoReplyAdd");
    auto *remove = new QPushButton(uiText("Remove selected"), &dialog);
    auto *save = new QPushButton(uiText("Save rules"), &dialog);
    save->setObjectName("SaveRules");
    auto *close = new QPushButton(uiText("Close"), &dialog);
    buttons->addWidget(add); buttons->addWidget(remove); buttons->addStretch();
    buttons->addWidget(moderatorextension::moduleButton(&dialog));
    buttons->addWidget(save); buttons->addWidget(close);
    layout->addLayout(buttons);
    auto *status = new QLabel(&dialog);
    status->setObjectName("ModeratorReplyStatus");
    status->setWordWrap(true);
    status->setTextFormat(Qt::PlainText);
    layout->addWidget(status);

    auto draft = repeatcommand::onlyRules(s.rules, false);
    QList<int> visibleRows;
    int activeRule = -1;
    bool filling = false;
    auto updateRule = [&] {
        if (filling || activeRule < 0 || activeRule >= draft.size()) return;
        auto &r = draft[activeRule];
        r.title = group->text().trimmed();
        r.triggers = edit->toPlainText().split(u'\n');
        replyvariants::readEditor(reply->toPlainText(), r.reply, r.replyVariants);
        r.delaySeconds = delay->value();
        if (r.funCooldown >= 0)
        {
            r.funCooldown = funCooldown->value();
            r.userCooldown = userCooldown->value();
        }
        r.exact = matchMode->currentIndex() != 1;
        r.allWords = matchMode->currentIndex() == 2;
        r.repeatCommand = false;
        r.enabled = ruleEnabled->isChecked();
        const auto row = visibleRows.indexOf(activeRule);
        if (row >= 0 && row < table->rowCount())
        {
            table->item(row, 0)->setText(r.label());
            table->item(row, 1)->setText(uiText(r.enabled ? "Enabled" : "Disabled"));
        }
    };
    auto selectRow = [&](int row) {
        updateRule();
        filling = true;
        activeRule = row >= 0 && row < visibleRows.size() ? visibleRows.at(row) : -1;
        const bool valid = activeRule >= 0;
        group->setEnabled(valid);
        edit->setEnabled(valid); reply->setEnabled(valid); matchMode->setEnabled(valid);
        ruleEnabled->setEnabled(valid); remove->setEnabled(valid);
        delay->setEnabled(valid);
        delay->setValue(valid ? draft[activeRule].delaySeconds : 0);
        funCooldown->setEnabled(valid);
        userCooldown->setEnabled(valid);
        funCooldown->setValue(valid && funPage ? draft[activeRule].funCooldown : 5);
        userCooldown->setValue(valid && funPage ? draft[activeRule].userCooldown : 10);
        group->setText(valid ? draft[activeRule].title : QString{});
        edit->setPlainText(valid ? draft[activeRule].triggers.join(u'\n') : QString{});
        reply->setPlainText(valid ? replyvariants::editorText(draft[activeRule].reply,
                                                              draft[activeRule].replyVariants)
                                 : QString{});
        matchMode->setCurrentIndex(!valid ? 0 : draft[activeRule].allWords ? 2 : draft[activeRule].exact ? 0 : 1);
        updateTriggerHint();
        triggerLabel->setText(funPage ? uiText("Command variants") : uiText("Question variants"));
        ruleEnabled->setChecked(!valid || draft[activeRule].enabled);
        filling = false;
    };
    const auto countRules = [&](int tab) {
        return std::count_if(draft.cbegin(), draft.cend(), [&](const Rule &r) {
            return r.channel == allowed[tab];
        });
    };
    auto loadChannel = [&](int tab) {
        updateRule(); activeRule = -1; visibleRows.clear();
        QSignalBlocker blocker(table);
        table->setRowCount(0);
        const bool valid = tab >= 0 && tab < allowed.size();
        channelName->setText(valid ? allowed[tab] : QString{});
        if (valid)
        {
            for (int i = 0; i < draft.size(); ++i)
            {
                const auto &r = draft[i];
                if (r.channel != allowed[tab] || (r.funCooldown >= 0) != funPage) continue;
                visibleRows.append(i);
                const int row = table->rowCount();
                table->insertRow(row);
                table->setItem(row, 0, new QTableWidgetItem(r.label()));
                table->setItem(row, 1, new QTableWidgetItem(uiText(r.enabled ? "Enabled" : "Disabled")));
            }
        }
        if (table->rowCount()) table->selectRow(0);
        selectRow(table->rowCount() ? 0 : -1);
        add->setEnabled(valid && draft.size() < MAX_LOCAL_RULES && countRules(tab) < maximumRules);
        save->setEnabled(valid);
    };
    auto accessStillValid = [&] {
        return hasGrant() && s.account == uid && s.policy->revision == revision && channels() == allowed;
    };
    pajlada::Signals::ScopedConnection changedConnection(changed.connect([&] {
        if (!accessStillValid()) dialog.reject();
    }));
    auto saveOptions = [&](bool newEnabled, int newCooldown, unsigned mask,
                           std::optional<bool> mentionAuthor = std::nullopt) {
        if (!accessStillValid() || !s.rolesValid()) { dialog.reject(); return false; }
        if (!newEnabled) s.enabled = false; // stop immediately, even if writing fails
        const bool saved = s.save(newEnabled, newCooldown, s.rules, mask, s.manualTimers, mentionAuthor);
        if (saved) status->clear();
        else status->setText(uiText("Unable to save rules."));
        return saved;
    };
    QObject::connect(enabled, &QCheckBox::toggled, &dialog, [&](bool checked) {
        if (!saveOptions(checked, s.cooldown, s.senderRoles))
        {
            const QSignalBlocker blocker(enabled);
            enabled->setChecked(s.enabled);
        }
    });
    QObject::connect(cooldown, &QSpinBox::valueChanged, &dialog, [&](int value) {
        if (!saveOptions(s.enabled, value, s.senderRoles))
        {
            const QSignalBlocker blocker(cooldown);
            cooldown->setValue(std::max(s.cooldown, minimumCooldown));
        }
    });
    for (const auto &[role, check] : roleChecks)
    {
        QObject::connect(check, &QCheckBox::toggled, &dialog, [&, role, check](bool value) {
            const auto bit = static_cast<unsigned>(role);
            const auto mask = value ? s.senderRoles | bit : s.senderRoles & ~bit;
            if (!saveOptions(s.enabled, s.cooldown, mask))
            {
                const QSignalBlocker blocker(check);
                check->setChecked(moderator::acceptsRole(s.senderRoles, role));
            }
        });
    }

    QObject::connect(tabs, &QTabBar::currentChanged, &dialog, loadChannel);
    QObject::connect(table, &QTableWidget::currentCellChanged, &dialog,
                     [&](int row, int, int, int) { selectRow(row); });
    QObject::connect(group, &QLineEdit::textChanged, &dialog, updateRule);
    QObject::connect(edit, &QPlainTextEdit::textChanged, &dialog, updateRule);
    QObject::connect(reply, &QPlainTextEdit::textChanged, &dialog, updateRule);
    QObject::connect(matchMode, &QComboBox::currentIndexChanged, &dialog, updateRule);
    QObject::connect(delay, &QSpinBox::valueChanged, &dialog, updateRule);
    QObject::connect(deliveryMode, &QComboBox::currentIndexChanged, &dialog, [&](int) {
        if (!saveOptions(s.enabled, s.cooldown, s.senderRoles, deliveryMode->currentData().toBool()))
        {
            const QSignalBlocker blocker(deliveryMode);
            deliveryMode->setCurrentIndex(s.mentionAuthor ? 1 : 0);
        }
    });
    QObject::connect(ruleEnabled, &QCheckBox::toggled, &dialog, updateRule);
    QObject::connect(add, &QPushButton::clicked, &dialog, [&] {
        updateRule();
        if (!accessStillValid() || !s.rolesValid()) { dialog.reject(); return; }
        const auto tab = tabs->currentIndex();
        if (tab < 0 || tab >= allowed.size() || draft.size() >= MAX_LOCAL_RULES ||
            countRules(tab) >= maximumRules) return;
        Rule rule;
        rule.channel = allowed[tab];
        if (funPage)
            rule.funCooldown = 5;
        draft.append(rule);
        activeRule = -1;
        loadChannel(tab);
        table->selectRow(table->rowCount() - 1);
        selectRow(table->rowCount() - 1);
        edit->setFocus();
    });
    QObject::connect(remove, &QPushButton::clicked, &dialog, [&] {
        if (activeRule < 0) return;
        draft.removeAt(activeRule); activeRule = -1; loadChannel(tabs->currentIndex());
    });
    QObject::connect(save, &QPushButton::clicked, &dialog, [&] {
        updateRule();
        if (!accessStillValid() || !s.rolesValid()) { dialog.reject(); return; }
        const auto selectLocation = [&](qsizetype rule, qsizetype line) {
            primary->setCurrentIndex(draft.at(rule).funCooldown >= 0 ? funTab : rulesTab);
            tabs->setCurrentIndex(static_cast<int>(allowed.indexOf(draft.at(rule).channel)));
            const auto row = visibleRows.indexOf(static_cast<int>(rule));
            if (row >= 0)
            {
                table->selectRow(static_cast<int>(row));
                selectRow(static_cast<int>(row));
            }
            replyquestions::selectLine(*edit, line);
        };
        for (qsizetype row = 0; row < draft.size(); ++row)
        {
            const auto &r = draft.at(row);
            if (r.funCooldown >= 0 && allowed.contains(r.channel))
            {
                if (!funreply::validVariables(r))
                {
                    selectLocation(row, 0);
                    status->setText(uiText("Check the range or list in the reply. See Help → Variables."));
                    reply->setFocus();
                    return;
                }
                for (qsizetype i = 0; i < r.triggers.size(); ++i)
                    if (!r.triggers[i].trimmed().isEmpty() && !autoreply::validFunTrigger(r.triggers[i]))
                    {
                        selectLocation(row, i);
                        status->setText(uiText("Enter !command or !command <user>."));
                        return;
                    }
            }
            if (!r.allWords || !allowed.contains(r.channel)) continue;
            for (qsizetype line = 0; line < r.triggers.size(); ++line)
            {
                const auto &phrase = r.triggers.at(line);
                if (!phrase.trimmed().isEmpty() && autoreplywords::tokens(phrase).isEmpty())
                {
                    selectLocation(row, line);
                    status->setText(uiText("Line %1 must contain at least one word.").arg(line + 1));
                    return;
                }
            }
        }
        const auto conflicts = replyquestions::findConflicts(draft, activeRule,
            [&](const Rule &rule) { return allowed.contains(rule.channel); },
            [](const Rule &rule, const QString &phrase) { return autoreplywords::conflictKey(phrase, rule.allWords); });
        if (conflicts.first)
        {
            const auto &location = conflicts.first->second;
            status->setText(replyquestions::describe(conflicts, draft));
            selectLocation(location.rule, location.line);
            return;
        }
        auto rules = repeatcommand::mergeRules(draft, s.rules);
        if (rules.size() > MAX_LOCAL_RULES)
        {
            status->setText(uiText("Check the trigger and reply before saving."));
            return;
        }
        const auto combinedConflicts = replyquestions::findConflicts(rules, -1,
            [&](const Rule &rule) { return allowed.contains(rule.channel); },
            [](const Rule &rule, const QString &phrase) { return autoreplywords::conflictKey(phrase, rule.allWords); });
        if (combinedConflicts.first)
        {
            status->setText(replyquestions::describe(combinedConflicts, rules));
            return;
        }
        QHash<QString, int> counts;
        for (auto &r : rules)
        {
            if (allowed.contains(r.channel))
            {
                for (auto &trigger : r.triggers) trigger = trigger.simplified();
                r.triggers.removeAll(QString{});
            }
            if (!validRule(r) || (allowed.contains(r.channel) && ++counts[r.channel] > maximumRules))
            {
                status->setText(uiText("Check the trigger and reply before saving."));
                return;
            }
        }
        status->setText(s.save(s.enabled, cooldown->value(), rules, s.senderRoles, s.manualTimers)
            ? uiText("Auto-reply rules saved.") : uiText("Unable to save rules."));
    });
    QObject::connect(moderation, &QPushButton::clicked, &dialog, [&] {
        const auto preferred = tabs->tabText(tabs->currentIndex());
        openAutoModeration(&dialog, {}, [&](QWidget *page) {
            return repeatcommand::makePage(page, s.rules, allowed, preferred,
                [&](const QList<Rule> &commands) -> QString {
                    if (!accessStillValid() || !s.rolesValid()) return uiText("Unable to save rules.");
                    const auto merged = repeatcommand::mergeRules(s.rules, commands);
                    if (merged.size() > MAX_LOCAL_RULES) return uiText("Check the trigger and reply before saving.");
                    QHash<QString, int> counts;
                    for (const auto &rule : merged)
                        if (!validRule(rule) || (allowed.contains(rule.channel) && ++counts[rule.channel] > maximumRules))
                            return uiText("Check the trigger and reply before saving.");
                    const auto conflicts = replyquestions::findConflicts(merged, -1,
                        [&](const Rule &rule) { return allowed.contains(rule.channel); },
                        [](const Rule &rule, const QString &phrase) { return autoreplywords::conflictKey(phrase, rule.allWords); });
                    if (conflicts.first) return replyquestions::describe(conflicts, merged);
                    return s.save(s.enabled, s.cooldown, merged, s.senderRoles, s.manualTimers)
                        ? QString{} : uiText("Unable to save rules.");
                });
        });
    });

    auto refreshTimer = [&] {
        const auto name = timerChannel->currentText();
        const auto start = s.manualTimers.value(name);
        const auto seconds = std::max<qint64>(0, QDateTime::currentSecsSinceEpoch() - start);
        elapsed->setText(start ? QStringLiteral("%1:%2:%3").arg(seconds / 3600)
                         .arg(seconds / 60 % 60, 2, 10, QLatin1Char('0'))
                         .arg(seconds % 60, 2, 10, QLatin1Char('0')) : uiText("Timer stopped"));
        timerAction->setText(uiText(start ? "Stop timer" : "Start timer"));
        timerAction->setEnabled(!name.isEmpty());
    };
    auto loadTimer = [&] {
        const auto start = s.manualTimers.value(timerChannel->currentText());
        minutesAgo->setValue(0);
        startDate->setDateTime(start ? QDateTime::fromSecsSinceEpoch(start).toLocalTime() : QDateTime::currentDateTime());
        startMode->setCurrentIndex(start ? 1 : 0);
        minutesAgo->setVisible(!start);
        startDate->setVisible(start != 0);
        startMode->setEnabled(timerChannel->currentIndex() >= 0);
        timerApply->setVisible(start != 0);
        refreshTimer();
    };
    auto saveTimer = [&](bool stop) {
        if (!accessStillValid() || !s.rolesValid()) { dialog.reject(); return; }
        const auto name = timerChannel->currentText();
        if (!allowed.contains(name)) return;
        const auto now = QDateTime::currentSecsSinceEpoch();
        const auto start = startMode->currentIndex() == 0 ? now - qint64(minutesAgo->value()) * 60 : startDate->dateTime().toSecsSinceEpoch();
        if (!stop && (start <= 0 || start > now))
        {
            status->setText(uiText("Choose a start time in the past or present."));
            return;
        }
        if (!s.setTimer(name, stop ? 0 : start))
        {
            status->setText(uiText("Unable to save rules."));
            return;
        }
        status->clear(); loadTimer();
    };
    QObject::connect(startMode, &QComboBox::currentIndexChanged, &dialog, [=](int mode) {
        minutesAgo->setVisible(mode == 0);
        startDate->setVisible(mode == 1);
    });
    QObject::connect(timerChannel, &QComboBox::currentTextChanged, &dialog, loadTimer);
    QObject::connect(timerApply, &QPushButton::clicked, &dialog, [&] { saveTimer(false); });
    QObject::connect(timerAction, &QPushButton::clicked, &dialog, [&] {
        saveTimer(s.manualTimers.contains(timerChannel->currentText()));
    });
    QTimer timerTick;
    timerTick.setInterval(1000);
    QObject::connect(&timerTick, &QTimer::timeout, &dialog, refreshTimer);
    QObject::connect(pauseLive, &QCheckBox::clicked, &dialog, [&](bool checked) {
        const auto room = selectedRoom();
        auto next = s.pauseFunRooms;
        if (checked)
            next.insert(room);
        else
            next.remove(room);
        if (!accessStillValid() || !s.rolesValid() || !moderator::validUserId(room) ||
            !s.save(s.enabled, s.cooldown, s.rules, s.senderRoles, s.manualTimers, std::nullopt, &next))
        {
            updatePause();
            status->setText(uiText("Unable to save rules."));
        }
    });
    QObject::connect(primary, &QTabBar::currentChanged, &dialog, [&](int index) {
        pauseLive->setVisible(primary->tabData(index).toInt() == 3);
        if (!pauseLive->isHidden()) updatePause();
        const int page=primary->tabData(index).toInt();
        pages->setCurrentIndex(page == 3 ? 0 : page);
        if ((page == 0 || page == 3) && funPage != (page == 3))
        {
            funPage = page == 3;
            form->setRowVisible(matchMode, !funPage);
            form->setRowVisible(pauses, funPage);
            add->setText(funPage ? uiText("Add command") : uiText("Add rule or group"));
            table->horizontalHeaderItem(0)->setText(funPage ? uiText("Command") : uiText("Rule or group"));
            variables->setText(funPage ? uiText("{user} · {target} · {random_user} · {followage}\n{slots} · {pick:A|B} · {random:1:100} · {dice}")
                                       : uiText("Variables: {game}, {game_time}, {game_since}, {game_total}, {timer}, {followage}"));
            variables->setToolTip(funPage ? uiText("Add <user> after the command to accept an optional @mention. All lines in a rule share one cooldown.")
                                          : uiText("Use {user} for the author and {random_user} for a random chatter."));
            loadChannel(tabs->currentIndex());
        }
        for (auto *action : {add, remove, save})
            action->setVisible((page == 0 || page == 3) && !allowed.isEmpty());
        if (page == 2)
        {
            const auto name = tabs->tabText(tabs->currentIndex());
            if (timerChannel->findText(name) >= 0) timerChannel->setCurrentText(name);
            loadTimer(); timerTick.start();
        }
        else timerTick.stop();
    });
    QObject::connect(close, &QPushButton::clicked, &dialog, &QDialog::accept);

    if (allowed.isEmpty())
    {
        tabs->hide(); splitter->hide(); add->hide(); remove->hide(); save->hide();
        enabled->setEnabled(false); cooldown->setEnabled(false);
        deliveryMode->setEnabled(false);
        for (const auto &[role, check] : roleChecks) check->setEnabled(false);
        timerPage->setEnabled(false);
    }
    loadChannel(tabs->currentIndex());
    loadTimer();
    Q_EMIT primary->currentChanged(primary->currentIndex());
    installMoltorinoDialogTheme(&dialog, [&dialog, table, textFields, font] {
        const auto *t = getTheme();
        dialog.setStyleSheet(QStringLiteral(R"(
QDialog, QStackedWidget, QTableWidget { background:%1; color:%2; }
QLabel, QCheckBox { color:%2; background:transparent; }
QLabel#SecondaryText, QLabel#ModeratorReplyStatus { color:%8; }
QCheckBox::indicator { width:14px; height:14px; border:1px solid %8; border-radius:3px; background:%9; }
QCheckBox::indicator:checked { image:url(:/buttons/menu-check-%10.svg); border-color:%7; }
QFrame#RuleEditor { background:%3; border:1px solid %4; border-radius:7px; }
QTableWidget { alternate-background-color:%3; border:0; }
QTableWidget::item { padding:3px 8px; border-bottom:1px solid %4; }
QTableWidget::item:selected { background:%5; color:%6; }
QHeaderView::section { background:%1; color:%8; border:0; border-bottom:1px solid %4; padding:5px 8px; }
QTabBar::tab { background:transparent; color:%2; padding:5px 12px; border-bottom:1px solid %4; }
QTabBar::tab:selected { color:%7; border-bottom:2px solid %7; }
QPushButton { background:transparent; color:%7; border:0; padding:5px 8px; }
QPushButton:hover, QTabBar::tab:hover { background:%3; color:%2; }
QPushButton:focus { text-decoration:underline; }
QPushButton#SaveRules { background:%5; color:%6; border-radius:4px; }
QPushButton#ModeratorHelpButton { background:%3; color:%7; border:1px solid %4; border-radius:5px; padding:4px 10px; }
QPushButton#ModeratorHelpButton:hover { border-color:%7; color:%2; }
QPushButton#AutoModerationButton { background:%3; color:%7; border:1px solid %4; border-radius:5px; padding:4px 10px; }
QDateTimeEdit, QSpinBox, QComboBox, QPlainTextEdit, QLineEdit { background:%9; color:%2; border:1px solid %4; border-radius:5px; padding:5px 7px; }
QDateTimeEdit:focus, QSpinBox:focus, QComboBox:focus, QPlainTextEdit:focus, QLineEdit:focus { border-color:%7; }
QPlainTextEdit#ModeratorTriggerVariants { padding:0; }
QPlainTextEdit QScrollBar:vertical { width:12px; background:transparent; margin:3px 2px; }
QPlainTextEdit QScrollBar::handle:vertical { background:%8; border-radius:4px; min-height:22px; }
QPlainTextEdit QScrollBar::add-line:vertical, QPlainTextEdit QScrollBar::sub-line:vertical { height:0; }
QPlainTextEdit QScrollBar::add-page:vertical, QPlainTextEdit QScrollBar::sub-page:vertical { background:transparent; }
QSplitter::handle:vertical { background:%3; }
QSplitter::handle:vertical:hover { background:%4; }
)").arg(t->messages.backgrounds.regular.name(), t->messages.textColors.regular.name(),
        t->messages.backgrounds.alternate.name(), t->tabs.dividerLine.name(),
        t->tabs.selected.backgrounds.regular.name(), t->tabs.selected.text.name(),
        t->tabs.selected.line.regular.name(), t->messages.textColors.system.name(),
        t->splits.input.background.name()).arg(t->isLightTheme() ? "light" : "dark"));
        for (auto *child : dialog.findChildren<QWidget *>()) child->setFont(font);
        int minimumTextHeight = textFields->handleWidth();
        for (int i = 0; i < textFields->count(); ++i)
        {
            auto *section = textFields->widget(i);
            section->layout()->activate();
            const auto height = section->layout()->minimumSize().height();
            section->setMinimumHeight(height);
            minimumTextHeight += height;
        }
        textFields->setMinimumHeight(minimumTextHeight);
        table->verticalHeader()->setDefaultSectionSize(table->fontMetrics().height() + 14);
    });
    automationdialog::run(dialog);
    timerTick.stop();
    for (auto *widget : dialog.findChildren<QWidget *>())
        QObject::disconnect(widget, nullptr, &dialog, nullptr);
}
}  // namespace chatterino
