// SPDX-License-Identifier: MIT
// Source-only build. No policy fetch, settings writes or message handling.
#include "providers/twitch/AutoModeration.hpp"
#include "providers/twitch/EventReplies.hpp"
#include "providers/twitch/ModeratorAutoReplies.hpp"

namespace chatterino {

struct ModeratorAutoReplies::Impl {};

ModeratorAutoReplies::ModeratorAutoReplies(QObject *parent)
    : QObject(parent)
{
}
ModeratorAutoReplies::~ModeratorAutoReplies() = default;

ModeratorAutoReplies &ModeratorAutoReplies::instance()
{
    static ModeratorAutoReplies disabled(nullptr);
    return disabled;
}

ModeratorAutoReplies *ModeratorAutoReplies::existing()
{
    return nullptr;
}

bool ModeratorAutoReplies::hasGrant() const { return false; }
bool ModeratorAutoReplies::hasChannelAccess() const { return false; }
bool ModeratorAutoReplies::canAutomoderate(TwitchChannel &) const { return false; }
QStringList ModeratorAutoReplies::channels() const { return {}; }
QHash<QString, QString> ModeratorAutoReplies::verifiedRooms() const { return {}; }
void ModeratorAutoReplies::open(QWidget *) {}
void ModeratorAutoReplies::maybeReply(TwitchChannel &, Communi::TagsRef,
                                      const QString &, const QString &) {}
void ModeratorAutoReplies::observeStream(TwitchChannel &) {}
void ModeratorAutoReplies::observeEvent(TwitchChannel &, const eventreply::Event &) {}
void eventreply::observe(TwitchChannel &, const Event &) {}

repeatcommand::InputResult repeatcommand::dispatchInput(
    TwitchChannel &, const QString &, const std::function<bool()> &)
{
    return InputResult::Unmatched;
}

bool permittedAutoModeration(TwitchChannel &) { return false; }
void openAutoModeration(QWidget *, AutoModerationRewardsFetcher,
                        std::function<QWidget *(QWidget *)>) {}
void observeAutoModerationMessage(TwitchChannel &, Communi::TagsRef,
                                  const QString &, const QString &) {}
void observeAutoModerationHeldMessage(TwitchChannel &, const QString &,
                                      const QString &, const QString &,
                                      const QString &, const QString &,
                                      qint64, qint64) {}
void observeAutoModerationTimeout(TwitchChannel &, Communi::TagsRef) {}
void invalidateAutoModerationTimeouts(TwitchChannel &) {}

} // namespace chatterino
