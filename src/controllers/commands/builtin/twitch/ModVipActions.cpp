#include "controllers/commands/builtin/twitch/ModVipActions.hpp"

#include "common/Channel.hpp"
#include "common/UiLanguage.hpp"
#include "controllers/commands/CommandContext.hpp"
#include "providers/moltorino/MoltorinoAuth.hpp"
#include "providers/twitch/api/TwitchGql.hpp"
#include "providers/twitch/TwitchChannel.hpp"
#include "util/PostToThread.hpp"
#include "util/Twitch.hpp"

#include <functional>
#include <optional>
#include <utility>

namespace chatterino::commands {
namespace {

struct ModVipActionInfo {
    QString authAction;
    QString failurePrefix;
};

ModVipActionInfo actionInfo(ModVipAction action)
{
    switch (action)
    {
        case ModVipAction::AddModerator:
            return {
                "adding moderators",
                "Failed to add channel moderator - ",
            };

        case ModVipAction::RemoveModerator:
            return {
                "removing moderators",
                "Failed to remove channel moderator - ",
            };

        case ModVipAction::AddVIP:
            return {
                "adding VIP",
                "Failed to add VIP - ",
            };

        case ModVipAction::RemoveVIP:
            return {
                "removing VIP",
                "Failed to remove VIP - ",
            };

        case ModVipAction::AddLeadModerator:
            return {
                "adding lead moderator",
                "Failed to add lead moderator - ",
            };

        case ModVipAction::RemoveLeadModerator:
            return {
                "removing lead moderator",
                "Failed to remove lead moderator - ",
            };

        case ModVipAction::AddEditor:
            return {
                "adding editor",
                "Failed to add editor - ",
            };

        case ModVipAction::RemoveEditor:
            return {
                "removing editor",
                "Failed to remove editor - ",
            };
    }

    return {};
}

QString permissionMessage()
{
    return uiText("This action needs broadcaster or lead mod permission.");
}

QString broadcasterPermissionMessage()
{
    return uiText("This action needs the broadcaster account.");
}

QString normalizeGqlRoleError(ModVipAction action, const QString &target,
                              const QString &error)
{
    const auto info = actionInfo(action);
    const auto normalized =
        MoltorinoAuth::normalizeAuthError(info.authAction, error);
    const auto upper = normalized.toUpper();
    const auto lower = normalized.toLower();

    if (lower.contains("permission") || lower.contains("not authorized") ||
        lower.contains("not_authorized") || lower.contains("unauthorized") ||
        lower.contains("forbidden") || lower.contains("service error"))
    {
        if (action == ModVipAction::AddLeadModerator ||
            action == ModVipAction::RemoveLeadModerator ||
            action == ModVipAction::AddEditor ||
            action == ModVipAction::RemoveEditor)
        {
            return broadcasterPermissionMessage();
        }

        return permissionMessage();
    }

    switch (action)
    {
        case ModVipAction::AddModerator:
            if (upper.contains("ALREADY") && upper.contains("MOD"))
            {
                return uiText("%1 is already a moderator of this channel.")
                    .arg(target);
            }
            if (upper.contains("VIP"))
            {
                return uiText("%1 is currently a VIP, \"/unvip\" them and "
                               "retry this command.")
                    .arg(target);
            }
            break;

        case ModVipAction::RemoveModerator:
            if ((upper.contains("NOT") || upper.contains("MISSING")) &&
                upper.contains("MOD"))
            {
                return uiText("%1 is not a moderator of this channel.")
                    .arg(target);
            }
            break;

        case ModVipAction::AddVIP:
            if (upper.contains("ALREADY") && upper.contains("VIP"))
            {
                return uiText("%1 is already a VIP of this channel.")
                    .arg(target);
            }
            if (upper.contains("MODERATOR") || upper.contains("TARGET_IS_MOD"))
            {
                return uiText("%1 is currently a moderator. Remove moderator "
                               "status before adding VIP.")
                    .arg(target);
            }
            break;

        case ModVipAction::RemoveVIP:
            if ((upper.contains("NOT") || upper.contains("MISSING")) &&
                upper.contains("VIP"))
            {
                return uiText("%1 is not a VIP of this channel.").arg(target);
            }
            break;

        case ModVipAction::AddLeadModerator:
            if (upper.contains("ALREADY") || upper.contains("ROLE_ASSIGNED"))
            {
                return uiText("%1 is already a lead moderator of this channel.")
                    .arg(target);
            }
            break;

        case ModVipAction::RemoveLeadModerator:
            if (upper.contains("UNASSIGNED") ||
                upper.contains("NOT_ASSIGNED") ||
                ((upper.contains("NOT") || upper.contains("MISSING")) &&
                 (upper.contains("LEAD") || upper.contains("ROLE") ||
                  upper.contains("MOD"))))
            {
                return uiText("%1 is not a lead moderator of this channel.")
                    .arg(target);
            }
            break;

        case ModVipAction::AddEditor:
            if ((upper.contains("ALREADY") || upper.contains("EXISTS")) &&
                upper.contains("EDITOR"))
            {
                return uiText("%1 is already an editor of this channel.")
                    .arg(target);
            }
            break;

        case ModVipAction::RemoveEditor:
            if ((upper.contains("NOT") || upper.contains("MISSING") ||
                 upper.contains("DOES_NOT_EXIST")) &&
                upper.contains("EDITOR"))
            {
                return uiText("%1 is not an editor of this channel.")
                    .arg(target);
            }
            break;
    }

    return uiText(normalized);
}

void runGqlRoleMutation(ModVipAction action, const QString &channelId,
                        const QString &target, const QString &token,
                        std::function<void()> successCallback,
                        std::function<void(const QString &)> failureCallback)
{
    switch (action)
    {
        case ModVipAction::AddModerator:
            TwitchGql::modUser(channelId, target, token,
                               std::move(successCallback),
                               std::move(failureCallback));
            return;

        case ModVipAction::RemoveModerator:
            TwitchGql::unmodUser(channelId, target, token,
                                 std::move(successCallback),
                                 std::move(failureCallback));
            return;

        case ModVipAction::AddVIP:
            TwitchGql::grantVIP(channelId, target, token,
                                std::move(successCallback),
                                std::move(failureCallback));
            return;

        case ModVipAction::RemoveVIP:
            TwitchGql::revokeVIP(channelId, target, token,
                                 std::move(successCallback),
                                 std::move(failureCallback));
            return;

        case ModVipAction::AddLeadModerator:
            TwitchGql::assignLeadModerator(channelId, target, token,
                                           std::move(successCallback),
                                           std::move(failureCallback));
            return;

        case ModVipAction::RemoveLeadModerator:
            TwitchGql::unassignLeadModerator(channelId, target, token,
                                             std::move(successCallback),
                                             std::move(failureCallback));
            return;

        case ModVipAction::AddEditor:
            TwitchGql::addEditorUser(channelId, target, token,
                                     std::move(successCallback),
                                     std::move(failureCallback));
            return;

        case ModVipAction::RemoveEditor:
            TwitchGql::removeEditorUser(channelId, target, token,
                                        std::move(successCallback),
                                        std::move(failureCallback));
            return;
    }
}

QString successMessage(ModVipAction action, const QString &target)
{
    switch (action)
    {
        case ModVipAction::AddLeadModerator:
            return uiText("Added %1 as lead moderator.").arg(target);
        case ModVipAction::RemoveLeadModerator:
            return uiText("Removed lead moderator from %1.").arg(target);
        case ModVipAction::AddEditor:
            return uiText("Added %1 as editor.").arg(target);
        case ModVipAction::RemoveEditor:
            return uiText("Removed editor from %1.").arg(target);
        default:
            return {};
    }
}

QString usageForAction(ModVipAction action)
{
    switch (action)
    {
        case ModVipAction::AddLeadModerator:
            return uiText("Usage: \"/leadmod <username>\" - Grant lead "
                                  "moderator status.");
        case ModVipAction::RemoveLeadModerator:
            return uiText("Usage: \"/unleadmod <username>\" - Revoke "
                                  "lead moderator status.");
        case ModVipAction::AddEditor:
            return uiText("Usage: \"/editor <username>\" - Add a channel editor.");
        case ModVipAction::RemoveEditor:
            return uiText("Usage: \"/uneditor <username>\" - Remove a channel editor.");
        default:
            return {};
    }
}

bool actionNeedsTargetUserId(ModVipAction action)
{
    return action == ModVipAction::AddLeadModerator ||
           action == ModVipAction::RemoveLeadModerator;
}

void addRoleFailureMessage(const ChannelPtr &channel, ModVipAction action,
                           const QString &target, const QString &error)
{
    runInGuiThread([channel, action, target, error] {
        if (channel != nullptr)
        {
            const auto info = actionInfo(action);
            channel->addSystemMessage(
                uiText(info.failurePrefix) +
                normalizeGqlRoleError(action, target, error));
        }
    });
}

void runElevatedRoleMutation(const ChannelPtr &channel, ModVipAction action,
                             const QString &channelId,
                             const QString &targetValue,
                             const QString &targetDisplay, const QString &token)
{
    runGqlRoleMutation(
        action, channelId, targetValue, token,
        [channel, action, targetDisplay] {
            runInGuiThread(
                [channel, message = successMessage(action, targetDisplay)] {
                    if (channel != nullptr && !message.isEmpty())
                    {
                        channel->addSystemMessage(message);
                    }
                });
        },
        [channel, action, targetDisplay](const QString &error) {
            addRoleFailureMessage(channel, action, targetDisplay, error);
        });
}

QString runElevatedRoleCommand(const CommandContext &ctx, ModVipAction action)
{
    if (ctx.channel == nullptr)
    {
        return "";
    }

    if (ctx.twitchChannel == nullptr)
    {
        ctx.channel->addSystemMessage(
            uiText("This role command only works in Twitch channels."));
        return "";
    }

    if (ctx.words.size() < 2)
    {
        ctx.channel->addSystemMessage(usageForAction(action));
        return "";
    }

    const auto channelId = ctx.twitchChannel->roomId();
    if (channelId.isEmpty())
    {
        ctx.channel->addSystemMessage(
            uiText("Channel ID is still loading. Try again in a moment."));
        return "";
    }

    const auto channelName = ctx.twitchChannel->getName();
    QString authError;
    const auto auth = MoltorinoAuth::resolveSavedBroadcasterToken(
        channelId, channelName, &authError);
    if (!auth.hasToken())
    {
        const auto info = actionInfo(action);
        ctx.channel->addSystemMessage(
            authError.isEmpty()
                ? MoltorinoAuth::authRequiredMessage(info.authAction)
                : authError);
        return "";
    }

    auto target = ctx.words.at(1).trimmed();
    stripChannelName(target);
    if (target.isEmpty())
    {
        ctx.channel->addSystemMessage(usageForAction(action));
        return "";
    }

    auto [targetLogin, targetUserId] = parseUserNameOrID(target);
    if (targetLogin.isEmpty() && targetUserId.isEmpty())
    {
        ctx.channel->addSystemMessage(usageForAction(action));
        return "";
    }
    if (!targetLogin.isEmpty())
    {
        targetLogin = targetLogin.trimmed().toLower();
        if (!twitchUserNameRegexp().match(targetLogin).hasMatch())
        {
            ctx.channel->addSystemMessage(
                uiText("Invalid Twitch username: %1").arg(targetLogin));
            return "";
        }
    }

    if (actionNeedsTargetUserId(action))
    {
        if (!targetUserId.isEmpty())
        {
            if (targetUserId == channelId)
            {
                ctx.channel->addSystemMessage(
                    uiText("The broadcaster already owns the channel."));
                return "";
            }

            runElevatedRoleMutation(ctx.channel, action, channelId,
                                    targetUserId, targetUserId, auth.token);
            return "";
        }

        TwitchGql::getUserByLogin(
            targetLogin, auth.token,
            [channel{ctx.channel}, action, channelId, targetLogin,
             token = auth.token](std::optional<GqlUser> user) mutable {
                if (!user)
                {
                    runInGuiThread([channel, targetLogin] {
                        if (channel != nullptr)
                        {
                            channel->addSystemMessage(
                                uiText("Could not look up user: %1.")
                                    .arg(targetLogin));
                        }
                    });
                    return;
                }

                if (user->id == channelId)
                {
                    runInGuiThread([channel] {
                        if (channel != nullptr)
                        {
                            channel->addSystemMessage(
                                uiText("The broadcaster already owns the channel."));
                        }
                    });
                    return;
                }

                const auto display = user->displayName.isEmpty()
                                         ? user->login
                                         : user->displayName;
                runElevatedRoleMutation(channel, action, channelId, user->id,
                                        display, token);
            },
            [channel{ctx.channel}, action, targetLogin](const QString &error) {
                addRoleFailureMessage(channel, action, targetLogin, error);
            });
        return "";
    }

    if (targetLogin.isEmpty())
    {
        ctx.channel->addSystemMessage(uiText("This command needs a Twitch username."));
        return "";
    }

    if (targetLogin.compare(channelName, Qt::CaseInsensitive) == 0)
    {
        ctx.channel->addSystemMessage(
            uiText("The broadcaster already owns the channel."));
        return "";
    }

    runElevatedRoleMutation(ctx.channel, action, channelId, targetLogin,
                            targetLogin, auth.token);
    return "";
}

}  // namespace

bool tryRunModVipActionWithLeadModGql(const CommandContext &ctx,
                                      const QString &target,
                                      ModVipAction action)
{
    if (ctx.channel == nullptr || ctx.twitchChannel == nullptr)
    {
        return false;
    }

    if (ctx.twitchChannel->isBroadcaster() || !ctx.twitchChannel->isMod())
    {
        return false;
    }

    if (ctx.twitchChannel->roomId().isEmpty())
    {
        ctx.channel->addSystemMessage(
            uiText("Channel ID is still loading. Try again in a moment."));
        return true;
    }

    const auto info = actionInfo(action);
    QString authError;
    const auto auth = MoltorinoAuth::resolveModerationToken(
        ctx.twitchChannel->roomId(), ctx.twitchChannel->getName(), &authError);
    if (!auth.hasToken())
    {
        ctx.channel->addSystemMessage(
            authError.isEmpty()
                ? MoltorinoAuth::authRequiredMessage(info.authAction)
                : authError);
        return true;
    }

    runGqlRoleMutation(
        action, ctx.twitchChannel->roomId(), target, auth.token, [] {},
        [channel{ctx.channel}, action, target,
         prefix = info.failurePrefix](const QString &error) {
            runInGuiThread([channel, action, target, prefix, error] {
                if (channel != nullptr)
                {
                    channel->addSystemMessage(
                        prefix + normalizeGqlRoleError(action, target, error));
                }
            });
        });

    return true;
}

QString addLeadModerator(const CommandContext &ctx)
{
    return runElevatedRoleCommand(ctx, ModVipAction::AddLeadModerator);
}

QString removeLeadModerator(const CommandContext &ctx)
{
    return runElevatedRoleCommand(ctx, ModVipAction::RemoveLeadModerator);
}

QString addEditor(const CommandContext &ctx)
{
    return runElevatedRoleCommand(ctx, ModVipAction::AddEditor);
}

QString removeEditor(const CommandContext &ctx)
{
    return runElevatedRoleCommand(ctx, ModVipAction::RemoveEditor);
}

}  // namespace chatterino::commands
