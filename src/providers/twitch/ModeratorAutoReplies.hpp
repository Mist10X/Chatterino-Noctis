#pragma once

#include "providers/twitch/RepeatCommand.hpp"

#include <IrcTagsRef>
#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>
#include <pajlada/signals/signal.hpp>
#include <memory>

class QWidget;
namespace chatterino {
class TwitchChannel;
namespace moderator { struct Policy; }
namespace eventreply { struct Event; }

// The public host is separate from the owner's unrestricted Personal tool.
class ModeratorAutoReplies final : public QObject {
public:
    static ModeratorAutoReplies &instance();
    static ModeratorAutoReplies *existing();
    ~ModeratorAutoReplies() override;
    bool hasGrant() const;
    bool hasChannelAccess() const;
    bool canAutomoderate(TwitchChannel &channel) const;
    QStringList channels() const;
    QHash<QString, QString> verifiedRooms() const;
    void open(QWidget *parent);
    void maybeReply(TwitchChannel &channel, Communi::TagsRef tags,
                    const QString &text, const QString &login = {});
    void observeStream(TwitchChannel &channel);
    void observeEvent(TwitchChannel &channel, const eventreply::Event &event);
    pajlada::Signals::NoArgSignal changed;
private:
    friend repeatcommand::InputResult repeatcommand::dispatchInput(
        TwitchChannel &, const QString &, const std::function<bool()> &);
    repeatcommand::InputResult runRepeat(TwitchChannel &channel,
        const repeatcommand::Invocation &invocation, const QString &id,
        const std::function<bool()> &stillOpen);
#ifdef CHATTERINO_WITH_TESTS
    friend class ModeratorAutoRepliesTestAccess;
    // Only callable by the isolated test fixture, never by production UI,
    // settings, networking, or a command-line argument.
    void configureFixture(const moderator::Policy &policy, const QString &roleAccount,
                          const QStringList &roles, const QString &ruleChannel,
                          unsigned senderMask = 1, const QString &reply = QStringLiteral("fixture answer"),
                          bool allWords = false, int cooldownSeconds = 5, bool mentionAuthor = false);
    void reloadFixtureRules();
    void configureFixtureAccess(bool hasDecision, bool installationBlocked = false,
                                const QStringList &revokedTwitchIds = {});
    void refreshFixtureAccess();
    void changeFixtureParticipation(bool participating);
#endif
    explicit ModeratorAutoReplies(QObject *parent);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
