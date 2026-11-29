#include "controllers/commands/builtin/twitch/AddModerator.hpp"

#include "Application.hpp"
#include "common/UiLanguage.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "controllers/commands/builtin/twitch/ModVipActions.hpp"
#include "controllers/commands/CommandContext.hpp"
#include "providers/twitch/api/Helix.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "providers/twitch/TwitchChannel.hpp"
#include "util/Twitch.hpp"

namespace chatterino::commands {

QString addModerator(const CommandContext &ctx)
{
    if (ctx.channel == nullptr)
    {
        return "";
    }

    if (ctx.twitchChannel == nullptr)
    {
        ctx.channel->addSystemMessage(
            uiText("The /mod command only works in Twitch channels."));
        return "";
    }
    if (ctx.words.size() < 2)
    {
        ctx.channel->addSystemMessage(
            uiText("Usage: \"/mod <username>\" - Grant moderator status to a "
            "user. Use \"/mods\" to list the moderators of this channel."));
        return "";
    }

    auto currentUser = getApp()->getAccounts()->twitch.getCurrent();
    if (currentUser->isAnon())
    {
        ctx.channel->addSystemMessage(uiText("You must be logged in to mod someone!"));
        return "";
    }

    auto target = ctx.words.at(1);
    stripChannelName(target);

    if (tryRunModVipActionWithLeadModGql(ctx, target,
                                         ModVipAction::AddModerator))
    {
        return "";
    }

    getHelix()->getUserByName(
        target,
        [twitchChannel{ctx.twitchChannel},
         channel{ctx.channel}](const HelixUser &targetUser) {
            getHelix()->addChannelModerator(
                twitchChannel->roomId(), targetUser.id, [] {},
                [channel, targetUser](auto error, auto message) {
                    QString errorMessage =
                        uiText("Failed to add channel moderator - ");

                    using Error = HelixAddChannelModeratorError;

                    switch (error)
                    {
                        case Error::UserMissingScope: {
                            errorMessage += uiText("Missing required scope. "
                                            "Re-login with your "
                                            "account and try again.");
                        }
                        break;

                        case Error::UserNotAuthorized: {
                            errorMessage += uiText("You don't have permission to "
                                            "perform that action.");
                        }
                        break;

                        case Error::Ratelimited: {
                            errorMessage +=
                                uiText("You are being ratelimited by Twitch. Try "
                                "again in a few seconds.");
                        }
                        break;

                        case Error::TargetIsVIP: {
                            errorMessage +=
                                uiText("%1 is currently a VIP, \"/unvip\" "
                                        "them and "
                                        "retry this command.")
                                    .arg(targetUser.displayName);
                        }
                        break;

                        case Error::TargetAlreadyModded: {
                            errorMessage =
                                uiText("%1 is already a moderator of this "
                                        "channel.")
                                    .arg(targetUser.displayName);
                        }
                        break;

                        case Error::Forwarded: {
                            errorMessage += uiText(message);
                        }
                        break;

                        case Error::Unknown:
                        default: {
                            errorMessage += uiText("An unknown error has occurred.");
                        }
                        break;
                    }
                    channel->addSystemMessage(errorMessage);
                });
        },
        [channel{ctx.channel}, target] {
            channel->addSystemMessage(
                uiText("Could not look up user: %1. Check the username or log "
                        "in again.")
                    .arg(target));
        });

    return "";
}

}  // namespace chatterino::commands
