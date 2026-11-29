#pragma once

#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>

#include <deque>
#include <functional>

class QTimer;
class QJsonObject;

namespace chatterino {

/// Finds 7TV personal emote sets that the EventAPI did not announce.
///
/// 7TV only sends a personal set when the owner's extension reports presence
/// in the channel, so after a restart (or for a chatter without the
/// extension running) the set is unknown and their emotes stay plain text.
/// Remembered sets are refreshed while chatting, at a bounded request rate.
/// The selected account is refreshed every minute even without a message.
class SeventvPersonalLookup final : public QObject
{
public:
    static SeventvPersonalLookup &instance();

    /// A live chat message from this user: load their personal set if it is
    /// not known yet. GUI thread.
    void noteChatter(const QString &userID, const QString &login);
    // Reuse an explicit, complete cosmetic lookup's linked-account result.
    void noteCosmeticAccount(const QString &userID, const QString &login, bool present);
    void refreshOwn();

    /// The EventAPI assigned a personal set: remember it for next time.
    /// Any thread.
    void remember(const QString &userID, const QString &emoteSetID);

    /// For tests: where the remembered sets are kept (read right away).
    void setStorePath(const QString &path);
    void save();
    QString rememberedSet(const QString &userID) const;
    int queued() const;

#ifdef CHATTERINO_WITH_TESTS
    using FixtureFetch = std::function<void(const QString &,
        std::function<void(const QJsonObject &)>, std::function<void(int)>)>;
    void setRefreshFixtureForTest(FixtureFetch user,FixtureFetch set,std::function<qint64()> clock);
#endif

private:
    SeventvPersonalLookup();

    struct Known {
        QString emoteSetID;  // empty: the user has no personal set
        qint64 at = 0;
    };

    void load();
    void scheduleSave();
    void lookUpNext();
    void store(const QString &userID, const QString &emoteSetID);
    void refreshUser(const QString &userID, const QString &login, bool own);
    void finish(const QString &userID, qint64 delayMs);
    qint64 clockMs() const;

    QString path_;
    bool loaded_ = false;
    QHash<QString, Known> known_;
    QSet<QString> pending_;
    QSet<QString> inFlight_;
    QSet<QString> cosmeticAbsent_;
    QHash<QString, qint64> nextRefresh_;
    QString currentOwnID_;
    qint64 backoffUntil_ = 0;
    uint64_t generation_ = 0;
#ifdef CHATTERINO_WITH_TESTS
    FixtureFetch fixtureUser_,fixtureSet_;
    std::function<qint64()> fixtureClock_;
#endif
    std::deque<std::pair<QString, QString>> queue_;  // user id, login
    QTimer *pace_;
    QTimer *saveTimer_;
};

}  // namespace chatterino
