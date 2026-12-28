// SPDX-FileCopyrightText: 2024 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "common/UiLanguage.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "controllers/commands/Command.hpp"
#include "controllers/commands/CommandContext.hpp"
#include "controllers/commands/CommandController.hpp"
#include "controllers/commands/builtin/twitch/SendWhisper.hpp"
#include "controllers/commands/common/ChannelAction.hpp"
#include "controllers/twitch/LiveController.hpp"
#include "mocks/BaseApplication.hpp"
#include "mocks/EmoteController.hpp"
#include "mocks/Helix.hpp"
#include "mocks/LinkResolver.hpp"
#include "mocks/Logging.hpp"
#include "mocks/TwitchIrcServer.hpp"
#include "messages/Emote.hpp"
#include "messages/Image.hpp"
#include "messages/Message.hpp"
#include "providers/twitch/AutoReplyFollowage.hpp"
#include "providers/twitch/PubSubManager.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "providers/twitch/TwitchChannel.hpp"
#include "providers/twitch/UsercardRoleAccess.hpp"
#include "providers/twitch/api/UsercardChannelRoles.hpp"
#include <QJsonDocument>
#include "common/ProfileDiskQueue.hpp"
#include <QCoreApplication>
#include "providers/twitch/TwitchMention.hpp"
#include "singletons/Settings.hpp"
#include "singletons/WindowManager.hpp"
#include "Test.hpp"
#include "TwitchChannelTestAccess.hpp"
#include "widgets/dialogs/PredictionDialog.hpp"

#include <QApplication>
#include <QLabel>
#include <QLineEdit>
#include <QScopeGuard>
#include <QStringBuilder>

#include <algorithm>

using namespace chatterino;

using ::testing::_;
using ::testing::StrictMock;

namespace {

class MockLiveController : public ITwitchLiveController
{
public:
    MOCK_METHOD(void, add, (const std::shared_ptr<TwitchChannel> &), (override));
};

class MockApplication : public mock::BaseApplication
{
public:
    MockApplication()
        : windowManager(this->args, this->paths_, this->settings, this->theme,
                        this->fonts)
        , commands(this->paths_)
        , pubSub("wss://127.0.0.1:9050")
    {
    }

    WindowManager *getWindows() override
    {
        return &this->windowManager;
    }

    ITwitchIrcServer *getTwitch() override
    {
        return &this->twitch;
    }

    AccountController *getAccounts() override
    {
        return &this->accounts;
    }

    CommandController *getCommands() override
    {
        return &this->commands;
    }

    EmoteController *getEmotes() override
    {
        return &this->emotes;
    }

    ILogging *getChatLogger() override
    {
        return &this->chatLogger;
    }

    ILinkResolver *getLinkResolver() override
    {
        return &this->linkResolver;
    }

    PubSub *getTwitchPubSub() override
    {
        return &this->pubSub;
    }

    ITwitchLiveController *getTwitchLiveController() override
    {
        return &this->liveController;
    }

    ::testing::NiceMock<MockLiveController> liveController;
    mock::EmptyLogging chatLogger;
    mock::EmptyLinkResolver linkResolver;
    AccountController accounts;
    WindowManager windowManager;
    CommandController commands;
    mock::MockTwitchIrcServer twitch;
    mock::EmoteController emotes;
    PubSub pubSub;
};

}  // namespace

namespace chatterino {

TEST(UsercardRoles, OnlyCurrentBroadcasterAndConfirmedLeadInModerationMode)
{
    using namespace cardroles;
    EXPECT_TRUE(canManageBoth({"channel:manage:moderators", "channel:manage:vips"}));
    EXPECT_FALSE(canManageBoth({"channel:manage:moderators", "channel:read:vips"}));
    EXPECT_EQ(permission(true,"10","10","20",true,false,false,false), Access::Broadcaster);
    EXPECT_EQ(permission(true,"10","30","20",false,true,true,true), Access::Lead);
    EXPECT_EQ(permission(false,"10","10","20",true,false,false,false), Access::None);
    EXPECT_EQ(permission(false,"10","30","20",false,true,true,true), Access::None);
    EXPECT_EQ(permission(true,"10","30","20",false,true,false,true), Access::None);
    EXPECT_EQ(permission(true,"10","30","20",false,true,true,false), Access::None);
    EXPECT_EQ(permission(true,"10","30","30",false,true,true,true), Access::None);
    EXPECT_EQ(permission(true,"10","30","10",false,true,true,true), Access::None);
    EXPECT_EQ(permission(true,"10","10","20",false,true,true,true), Access::None);
    EXPECT_EQ(permission(true,"10","30","20",true,false,false,true), Access::None);
    EXPECT_EQ(permission(true,"10","30","",false,true,true,true), Access::None);
    EXPECT_TRUE(allowed(Role::None,Role::Moderator));
    EXPECT_TRUE(allowed(Role::None,Role::Vip));
    EXPECT_TRUE(allowed(Role::Moderator,Role::Moderator));
    EXPECT_TRUE(allowed(Role::Vip,Role::Vip));
    EXPECT_FALSE(allowed(Role::Moderator,Role::Vip));
    EXPECT_FALSE(allowed(Role::Vip,Role::Moderator));
}

TEST(UsercardRoles, IdentityAndCompletenessOfTwitchResponses)
{
    using namespace cardroles;
    const QJsonObject helix{{"data",QJsonArray{QJsonObject{{"user_id","20"}}}}};
    EXPECT_EQ(membership(helix,"20"),true);
    EXPECT_FALSE(membership(helix,"30"));
    EXPECT_FALSE(membership({},"20"));
    EXPECT_EQ(membership({{"data",QJsonArray{}}},"20"),false);
    Target key{"10","30","20","viewer",Access::Lead};
    auto data = QJsonDocument::fromJson(R"({"data":{"currentUser":{"id":"30"},
        "target":{"id":"20","login":"VIEWER","isModerator":false},
        "owner":{"id":"10","vips":{"pageInfo":{"hasNextPage":true},
        "edges":[{"cursor":"next","node":{"id":"40"}}]}}}})").object();
    auto page = parseLeadPage(data,key);
    ASSERT_TRUE(page);
    EXPECT_EQ(page->next,"next");
    auto raw = QJsonDocument(data).toJson(QJsonDocument::Compact);
    auto vip = parseLeadPage(QJsonDocument::fromJson(QByteArray(raw).replace("40","20")).object(),key);
    ASSERT_TRUE(vip);
    EXPECT_EQ(vip->role,Role::Vip);
    auto mod = parseLeadPage(QJsonDocument::fromJson(QByteArray(raw).replace("false","true")).object(),key);
    ASSERT_TRUE(mod);
    EXPECT_EQ(mod->role,Role::Moderator);
    for (auto invalid : {"30","20","10","VIEWER","hasNextPage","isModerator"})
        EXPECT_FALSE(parseLeadPage(QJsonDocument::fromJson(QByteArray(raw).replace(invalid,"missing")).object(),key));
    data.insert("errors",QJsonArray{});
    EXPECT_FALSE(parseLeadPage(data,key));
}

TEST(Commands, FollowageOnlyUsesAuthorizedLookupForTheAuthor)
{
    using namespace autoreply;

    MockApplication app;
    testing::NiceMock<mock::Helix> helix;
    initializeHelix(&helix);
    const auto language = activeUiLanguage();
    const auto restore = qScopeGuard([language] { initializeUiLanguage(language); });
    initializeUiLanguage("en");
    auto &accounts = app.accounts.twitch;
    const auto login = QStringLiteral("followage_sender");
    const auto uid = QStringLiteral("731100");
    const auto author = QStringLiteral("731101");
    const auto otherRoom = QStringLiteral("731102");
    auto account = std::make_shared<TwitchAccount>(login, "", "", uid);
    accounts.accounts.append(account);
    accounts.load();
    accounts.currentUsername = login;
    const auto live = accounts.getCurrent();
    ASSERT_TRUE(live && !live->isAnon());
    ASSERT_EQ(live->getUserId(), uid);

    auto channel = std::make_shared<TwitchChannel>("followage_test_room");
    TwitchChannelTestAccess::setRoomId(*channel, otherRoom);
    auto render = [&](const QString &who, const QString &reply = "{followage}") {
        QString result;
        resolveFollowage(*channel, who, reply,
                         [&](const QString &value) { result = value; });
        return result;
    };
    EXPECT_CALL(helix, getChannelFollowers).Times(0);
    EXPECT_CALL(helix, getFollowedChannel).Times(0);
    EXPECT_EQ(render(author, "regular reply"), "regular reply");
    EXPECT_EQ(render(author), unavailableFollowage());

    rememberFollowageScopes(live, QJsonArray{"user:read:follows", "moderator:read:followers"});
    EXPECT_EQ(render(author), unavailableFollowage());
    ASSERT_TRUE(testing::Mock::VerifyAndClearExpectations(&helix));

    EXPECT_CALL(helix, getFollowedChannel(uid, otherRoom, _, _, _))
        .WillOnce([](const auto &, const auto &room, auto, auto done, auto) {
            done(HelixFollowedChannel(QJsonObject{
                {"broadcaster_id", room},
                {"followed_at", QDateTime(QDate(2025, 3, 5), QTime(0, 15)).toUTC()
                                    .toString(Qt::ISODate)}}));
        });
    EXPECT_EQ(render(uid, "@sender · {followage}"), QStringLiteral("@sender · 05.03.2025"));

    TwitchChannelTestAccess::setRoomId(*channel, uid); // selected account owns this room
    EXPECT_CALL(helix, getChannelFollowers(uid, author, _, _))
        .WillOnce([](auto, auto, auto done, auto) {
            done(HelixGetChannelFollowersResponse(QJsonObject{{"total", 0}, {"data", QJsonArray{}}}, true));
        })
        .WillOnce([](auto, auto, auto, auto fail) { fail("Forbidden"); });
    EXPECT_EQ(render(author), "does not follow this channel");
    EXPECT_EQ(render(author), unavailableFollowage());

    forgetFollowageScopes(live.get());
    EXPECT_EQ(render(author), unavailableFollowage());

    const auto now = QDateTime::currentDateTimeUtc();
    EXPECT_EQ(formatFollowage(now, now), now.toLocalTime().toString("dd.MM.yyyy"));
    EXPECT_EQ(formatFollowage(now.addSecs(1), now), unavailableFollowage());
}

TEST(Commands, PhoneVerificationWhisperErrorIsLocalizedWithSettingsLink)
{
    MockApplication app;
    testing::NiceMock<mock::Helix> helix;
    initializeHelix(&helix);
    const auto language = activeUiLanguage();
    const auto restore = qScopeGuard([language] { initializeUiLanguage(language); });
    initializeUiLanguage("ru");
    auto &accounts = app.accounts.twitch;
    accounts.accounts.append(std::make_shared<TwitchAccount>("sender","","","731001"));
    accounts.load();
    accounts.currentUsername = "sender";
    auto channel = std::make_shared<TwitchChannel>("example");
    EXPECT_CALL(helix, getUserByName(QString("target"), _, _))
        .WillOnce([](auto, auto done, auto) {
            done(HelixUser(QJsonObject{{"id","731002"},{"login","target"}}));
        });
    EXPECT_CALL(helix, sendWhisper(QString("731001"), QString("731002"), QString("hello"), _, _))
        .WillOnce([](auto, auto, auto, auto, auto fail) {
            fail(HelixWhisperError::NoVerifiedPhone, QString{});
        });
    commands::sendWhisper({{"/w","target","hello"}, "/w target hello", channel, channel.get(), nullptr});
    const auto lines = channel->getMessageSnapshot();
    ASSERT_EQ(lines.size(), 1);
    EXPECT_TRUE(lines[0]->messageText.startsWith(QStringLiteral("Не удалось отправить личное сообщение:")));
    EXPECT_TRUE(lines[0]->messageText.contains(QStringLiteral("подтверждённый номер телефона")));
    EXPECT_TRUE(lines[0]->messageText.contains(QStringLiteral("https://www.twitch.tv/settings/security")));
}

TEST(Commands, parseBanActions)
{
    MockApplication app;

    std::shared_ptr<TwitchChannel> channel =
        std::make_shared<TwitchChannel>("forsen");

    CommandContext ctx{};

    QString command("/ban");
    QString usage("usage string");
    bool withDuration = false;
    bool withReason = true;

    struct Test {
        CommandContext inputContext;

        std::vector<commands::PerformChannelAction> expectedActions;
        QString expectedError;
    };

    std::vector<Test> tests{
        {
            // Normal ban with an added reason, with the user maybe trying to use the --channel parameter at the end, but it gets eaten by the reason
            .inputContext =
                {
                    .words = {"/ban", "forsen", "the", "ban", "reason",
                              "--channel", "xD"},
                    .channel = channel,
                    .twitchChannel = channel.get(),
                },
            .expectedActions =
                {
                    {
                        .channel =
                            {
                                .login = "forsen",
                                .displayName = "forsen",
                            },
                        .target =
                            {
                                .login = "forsen",
                            },
                        .reason = "the ban reason --channel xD",
                        .duration = 0,
                    },
                },
            .expectedError = "",
        },
        {
            // Normal ban with an added reason
            .inputContext =
                {
                    .words = {"/ban", "forsen", "the", "ban", "reason"},
                    .channel = channel,
                    .twitchChannel = channel.get(),
                },
            .expectedActions =
                {
                    {
                        .channel =
                            {
                                .login = "forsen",
                                .displayName = "forsen",
                            },
                        .target =
                            {
                                .login = "forsen",
                            },
                        .reason = "the ban reason",
                        .duration = 0,
                    },
                },
            .expectedError = "",
        },
        {
            // Normal ban without an added reason
            .inputContext =
                {
                    .words = {"/ban", "forsen"},
                    .channel = channel,
                    .twitchChannel = channel.get(),
                },
            .expectedActions =
                {
                    {
                        .channel =
                            {
                                .login = "forsen",
                                .displayName = "forsen",
                            },
                        .target =
                            {
                                .login = "forsen",
                            },
                        .reason = "",
                        .duration = 0,
                    },
                },
            .expectedError = "",
        },
        {
            // User forgot to specify who to ban
            .inputContext =
                {
                    .words = {"/ban"},
                    .channel = channel,
                    .twitchChannel = channel.get(),
                },
            .expectedActions = {},
            .expectedError = "Missing target - " % usage,
        },
        {
            // User tried to use /ban outside of a channel context (shouldn't really be able to happen)
            .inputContext =
                {
                    .words = {"/ban"},
                },
            .expectedActions = {},
            .expectedError =
                "A " % command %
                " action must be performed with a channel as a context",
        },
        {
            // User tried to use /ban without a target, but with a --channel specified
            .inputContext =
                {
                    .words = {"/ban", "--channel", "pajlada"},
                    .channel = channel,
                    .twitchChannel = channel.get(),
                },
            .expectedActions = {},
            .expectedError = "Missing target - " % usage,
        },
        {
            // User overriding the ban to be done in the pajlada channel
            .inputContext =
                {
                    .words = {"/ban", "--channel", "pajlada", "forsen"},
                    .channel = channel,
                    .twitchChannel = channel.get(),
                },
            .expectedActions =
                {
                    {
                        .channel =
                            {
                                .login = "pajlada",
                            },
                        .target =
                            {
                                .login = "forsen",
                            },
                        .reason = "",
                        .duration = 0,
                    },
                },
            .expectedError = "",
        },
        {
            // User overriding the ban to be done in the pajlada channel and in the channel with the id 11148817
            .inputContext =
                {
                    .words = {"/ban", "--channel", "pajlada", "--channel",
                              "id:11148817", "forsen"},
                    .channel = channel,
                    .twitchChannel = channel.get(),
                },
            .expectedActions =
                {
                    {
                        .channel =
                            {
                                .login = "pajlada",
                            },
                        .target =
                            {
                                .login = "forsen",
                            },
                        .reason = "",
                        .duration = 0,
                    },
                    {
                        .channel =
                            {
                                .id = "11148817",
                            },
                        .target =
                            {
                                .login = "forsen",
                            },
                        .reason = "",
                        .duration = 0,
                    },
                },
            .expectedError = "",
        },
        {
            // User overriding the ban to be done in the pajlada channel and in the channel with the id 11148817, with a reason specified
            .inputContext =
                {
                    .words = {"/ban", "--channel", "pajlada", "--channel",
                              "id:11148817", "forsen", "the", "ban", "reason"},
                    .channel = channel,
                    .twitchChannel = channel.get(),
                },
            .expectedActions =
                {
                    {
                        .channel =
                            {
                                .login = "pajlada",
                            },
                        .target =
                            {
                                .login = "forsen",
                            },
                        .reason = "the ban reason",
                        .duration = 0,
                    },
                    {
                        .channel =
                            {
                                .id = "11148817",
                            },
                        .target =
                            {
                                .login = "forsen",
                            },
                        .reason = "the ban reason",
                        .duration = 0,
                    },
                },
            .expectedError = "",
        },
    };

    for (const auto &test : tests)
    {
        auto oActions = commands::parseChannelAction(
            test.inputContext, command, usage, withDuration, withReason);

        if (!test.expectedActions.empty())
        {
            ASSERT_TRUE(oActions.has_value()) << oActions.error();
            auto actions = *oActions;
            ASSERT_EQ(actions.size(), test.expectedActions.size());
            ASSERT_EQ(actions, test.expectedActions);
        }
        else
        {
            ASSERT_FALSE(oActions.has_value());
        }

        if (!test.expectedError.isEmpty())
        {
            ASSERT_FALSE(oActions.has_value());
            ASSERT_EQ(oActions.error(), test.expectedError);
        }
    }
}

TEST(Commands, parseTimeoutActions)
{
    MockApplication app;

    std::shared_ptr<TwitchChannel> channel =
        std::make_shared<TwitchChannel>("forsen");

    CommandContext ctx{};

    QString command("/timeout");
    QString usage("usage string");
    bool withDuration = true;
    bool withReason = true;

    struct Test {
        CommandContext inputContext;

        std::vector<commands::PerformChannelAction> expectedActions;
        QString expectedError;
    };

    std::vector<Test> tests{
        {
            // Normal timeout without an added reason, with the default duration
            .inputContext =
                {
                    .words = {"/timeout", "forsen"},
                    .channel = channel,
                    .twitchChannel = channel.get(),
                },
            .expectedActions =
                {
                    {
                        .channel =
                            {
                                .login = "forsen",
                                .displayName = "forsen",
                            },
                        .target =
                            {
                                .login = "forsen",
                            },
                        .reason = "",
                        .duration = 10 * 60,
                    },
                },
            .expectedError = "",
        },
        {
            // Normal timeout without an added reason, with a custom duration
            .inputContext =
                {
                    .words = {"/timeout", "forsen", "5m"},
                    .channel = channel,
                    .twitchChannel = channel.get(),
                },
            .expectedActions =
                {
                    {
                        .channel =
                            {
                                .login = "forsen",
                                .displayName = "forsen",
                            },
                        .target =
                            {
                                .login = "forsen",
                            },
                        .reason = "",
                        .duration = 5 * 60,
                    },
                },
            .expectedError = "",
        },
        {
            // Normal timeout without an added reason, with a custom duration, with an added reason
            .inputContext =
                {
                    .words = {"/timeout", "forsen", "5m", "the", "timeout",
                              "reason"},
                    .channel = channel,
                    .twitchChannel = channel.get(),
                },
            .expectedActions =
                {
                    {
                        .channel =
                            {
                                .login = "forsen",
                                .displayName = "forsen",
                            },
                        .target =
                            {
                                .login = "forsen",
                            },
                        .reason = "the timeout reason",
                        .duration = 5 * 60,
                    },
                },
            .expectedError = "",
        },
        {
            // Normal timeout without an added reason, with an added reason, but user forgot to specify a timeout duration so it fails
            .inputContext =
                {
                    .words = {"/timeout", "forsen", "the", "timeout", "reason"},
                    .channel = channel,
                    .twitchChannel = channel.get(),
                },
            .expectedActions = {},
            .expectedError = "Invalid duration - " % usage,
        },
        {
            // User forgot to specify who to timeout
            .inputContext =
                {
                    .words = {"/timeout"},
                    .channel = channel,
                    .twitchChannel = channel.get(),
                },
            .expectedActions = {},
            .expectedError = "Missing target - " % usage,
        },
        {
            // User tried to use /timeout outside of a channel context (shouldn't really be able to happen)
            .inputContext =
                {
                    .words = {"/timeout"},
                },
            .expectedActions = {},
            .expectedError =
                "A " % command %
                " action must be performed with a channel as a context",
        },
        {
            // User tried to use /timeout without a target, but with a --channel specified
            .inputContext =
                {
                    .words = {"/timeout", "--channel", "pajlada"},
                    .channel = channel,
                    .twitchChannel = channel.get(),
                },
            .expectedActions = {},
            .expectedError = "Missing target - " % usage,
        },
        {
            // User overriding the timeout to be done in the pajlada channel
            .inputContext =
                {
                    .words = {"/timeout", "--channel", "pajlada", "forsen"},
                    .channel = channel,
                    .twitchChannel = channel.get(),
                },
            .expectedActions =
                {
                    {
                        .channel =
                            {
                                .login = "pajlada",
                            },
                        .target =
                            {
                                .login = "forsen",
                            },
                        .reason = "",
                        .duration = 10 * 60,
                    },
                },
            .expectedError = "",
        },
        {
            // User overriding the timeout to be done in the pajlada channel and in the channel with the id 11148817
            .inputContext =
                {
                    .words = {"/timeout", "--channel", "pajlada", "--channel",
                              "id:11148817", "forsen"},
                    .channel = channel,
                    .twitchChannel = channel.get(),
                },
            .expectedActions =
                {
                    {
                        .channel =
                            {
                                .login = "pajlada",
                            },
                        .target =
                            {
                                .login = "forsen",
                            },
                        .reason = "",
                        .duration = 10 * 60,
                    },
                    {
                        .channel =
                            {
                                .id = "11148817",
                            },
                        .target =
                            {
                                .login = "forsen",
                            },
                        .reason = "",
                        .duration = 10 * 60,
                    },
                },
            .expectedError = "",
        },
        {
            // User overriding the timeout to be done in the pajlada channel and in the channel with the id 11148817, with a custom duration
            .inputContext =
                {
                    .words = {"/timeout", "--channel", "pajlada", "--channel",
                              "id:11148817", "forsen", "5m"},
                    .channel = channel,
                    .twitchChannel = channel.get(),
                },
            .expectedActions =
                {
                    {
                        .channel =
                            {
                                .login = "pajlada",
                            },
                        .target =
                            {
                                .login = "forsen",
                            },
                        .reason = "",
                        .duration = 5 * 60,
                    },
                    {
                        .channel =
                            {
                                .id = "11148817",
                            },
                        .target =
                            {
                                .login = "forsen",
                            },
                        .reason = "",
                        .duration = 5 * 60,
                    },
                },
            .expectedError = "",
        },
        {
            // User overriding the timeout to be done in the pajlada channel and in the channel with the id 11148817, with a reason specified
            .inputContext =
                {
                    .words = {"/timeout", "--channel", "pajlada", "--channel",
                              "id:11148817", "forsen", "10m", "the", "timeout",
                              "reason"},
                    .channel = channel,
                    .twitchChannel = channel.get(),
                },
            .expectedActions =
                {
                    {
                        .channel =
                            {
                                .login = "pajlada",
                            },
                        .target =
                            {
                                .login = "forsen",
                            },
                        .reason = "the timeout reason",
                        .duration = 10 * 60,
                    },
                    {
                        .channel =
                            {
                                .id = "11148817",
                            },
                        .target =
                            {
                                .login = "forsen",
                            },
                        .reason = "the timeout reason",
                        .duration = 10 * 60,
                    },
                },
            .expectedError = "",
        },
    };

    for (const auto &test : tests)
    {
        auto oActions = commands::parseChannelAction(
            test.inputContext, command, usage, withDuration, withReason);

        if (!test.expectedActions.empty())
        {
            ASSERT_TRUE(oActions.has_value()) << oActions.error();
            auto actions = *oActions;
            ASSERT_EQ(actions.size(), test.expectedActions.size());
            ASSERT_EQ(actions, test.expectedActions);
        }
        else
        {
            ASSERT_FALSE(oActions.has_value());
        }

        if (!test.expectedError.isEmpty())
        {
            ASSERT_FALSE(oActions.has_value());
            ASSERT_EQ(oActions.error(), test.expectedError);
        }
    }
}

TEST(Commands, parseUnbanActions)
{
    MockApplication app;

    std::shared_ptr<TwitchChannel> channel =
        std::make_shared<TwitchChannel>("forsen");

    CommandContext ctx{};

    QString command("/unban");
    QString usage("usage string");
    bool withDuration = false;
    bool withReason = false;

    struct Test {
        CommandContext inputContext;

        std::vector<commands::PerformChannelAction> expectedActions;
        QString expectedError;
    };

    std::vector<Test> tests{
        {
            // Normal unban
            .inputContext =
                {
                    .words = {"/unban", "forsen"},
                    .channel = channel,
                    .twitchChannel = channel.get(),
                },
            .expectedActions =
                {
                    {
                        .channel =
                            {
                                .login = "forsen",
                                .displayName = "forsen",
                            },
                        .target =
                            {
                                .login = "forsen",
                            },
                    },
                },
            .expectedError = "",
        },
        {
            // Normal unban but user input some random junk after the target
            .inputContext =
                {
                    .words = {"/unban", "forsen", "foo", "bar", "baz"},
                    .channel = channel,
                    .twitchChannel = channel.get(),
                },
            .expectedActions =
                {
                    {
                        .channel =
                            {
                                .login = "forsen",
                                .displayName = "forsen",
                            },
                        .target =
                            {
                                .login = "forsen",
                            },
                    },
                },
            .expectedError = "",
        },
        {
            // User forgot to specify who to unban
            .inputContext =
                {
                    .words = {"/unban"},
                    .channel = channel,
                    .twitchChannel = channel.get(),
                },
            .expectedActions = {},
            .expectedError = "Missing target - " % usage,
        },
        {
            // User tried to use /unban outside of a channel context (shouldn't really be able to happen)
            .inputContext =
                {
                    .words = {"/unban"},
                },
            .expectedActions = {},
            .expectedError =
                "A " % command %
                " action must be performed with a channel as a context",
        },
        {
            // User tried to use /unban without a target, but with a --channel specified
            .inputContext =
                {
                    .words = {"/unban", "--channel", "pajlada"},
                    .channel = channel,
                    .twitchChannel = channel.get(),
                },
            .expectedActions = {},
            .expectedError = "Missing target - " % usage,
        },
        {
            // User overriding the unban to be done in the pajlada channel
            .inputContext =
                {
                    .words = {"/unban", "--channel", "pajlada", "forsen"},
                    .channel = channel,
                    .twitchChannel = channel.get(),
                },
            .expectedActions =
                {
                    {
                        .channel =
                            {
                                .login = "pajlada",
                            },
                        .target =
                            {
                                .login = "forsen",
                            },
                    },
                },
            .expectedError = "",
        },
        {
            // User overriding the unban to be done in the pajlada channel and in the channel with the id 11148817
            .inputContext =
                {
                    .words = {"/unban", "--channel", "pajlada", "--channel",
                              "id:11148817", "forsen"},
                    .channel = channel,
                    .twitchChannel = channel.get(),
                },
            .expectedActions =
                {
                    {
                        .channel =
                            {
                                .login = "pajlada",
                            },
                        .target =
                            {
                                .login = "forsen",
                            },
                    },
                    {
                        .channel =
                            {
                                .id = "11148817",
                            },
                        .target =
                            {
                                .login = "forsen",
                            },
                    },
                },
            .expectedError = "",
        },
    };

    for (const auto &test : tests)
    {
        auto oActions = commands::parseChannelAction(
            test.inputContext, command, usage, withDuration, withReason);

        if (!test.expectedActions.empty())
        {
            ASSERT_TRUE(oActions.has_value()) << oActions.error();
            auto actions = *oActions;
            ASSERT_EQ(actions.size(), test.expectedActions.size());
            ASSERT_EQ(actions, test.expectedActions);
        }
        else
        {
            ASSERT_FALSE(oActions.has_value());
        }

        if (!test.expectedError.isEmpty())
        {
            ASSERT_FALSE(oActions.has_value());
            ASSERT_EQ(oActions.error(), test.expectedError);
        }
    }
}

TEST(Commands, MentionsKeepTwitchCase)
{
    MockApplication app;
    StrictMock<mock::Helix> helix;
    initializeHelix(&helix);
    auto channel = std::make_shared<TwitchChannel>("test_room");
    channel->updateOnlineChatters({"MiSt1X_X", "MiSt1X_X2", "OtherUser"});
    channel->updateOnlineChatters({"mist1x_x", "mist1x_x2", "otheruser"});
    Message msg;
    msg.loginName = "author";
    msg.displayName = "AuThor";
    EXPECT_EQ(twitchmention::resolve("author", channel.get(), &msg), "AuThor");
    EXPECT_EQ(twitchmention::resolve("otheruser", channel.get(), &msg), "OtherUser");
    const Command cmd("!hi", "hi @{user.name}, @{1}! @otheruser x@otheruser https://x/@otheruser");
    EXPECT_EQ(app.commands.execCustomCommand({"!hi", "mist1x_x"}, cmd, true,
                                            channel, &msg),
              "hi @AuThor, @MiSt1X_X! @OtherUser x@otheruser https://x/@otheruser");
    msg.displayName = QStringLiteral("別名");
    EXPECT_EQ(twitchmention::resolve("author", channel.get(), &msg), "author");
    EXPECT_EQ(twitchmention::resolve("UnKnown", channel.get(), &msg), "UnKnown");
    EXPECT_EQ(twitchmention::casedLogin("ak", QStringLiteral("aK")), "ak");
}

TEST(Commands, E2E)
{
    ::testing::InSequence seq;
    MockApplication app;

    QJsonObject pajlada;
    pajlada["id"] = "11148817";
    pajlada["login"] = "pajlada";
    pajlada["display_name"] = "pajlada";
    pajlada["created_at"] = "2010-03-17T11:50:53Z";
    pajlada["description"] = " ͡° ͜ʖ ͡°)";
    pajlada["profile_image_url"] =
        "https://static-cdn.jtvnw.net/jtv_user_pictures/"
        "cbe986e3-06ad-4506-a3aa-eb05466c839c-profile_image-300x300.png";

    QJsonObject testaccount420;
    testaccount420["id"] = "117166826";
    testaccount420["login"] = "testaccount_420";
    testaccount420["display_name"] = "테스트계정420";
    testaccount420["created_at"] = "2016-02-27T18:55:59Z";
    testaccount420["description"] = "";
    testaccount420["profile_image_url"] =
        "https://static-cdn.jtvnw.net/user-default-pictures-uv/"
        "ead5c8b2-a4c9-4724-b1dd-9f00b46cbd3d-profile_image-300x300.png";

    QJsonObject forsen;
    forsen["id"] = "22484632";
    forsen["login"] = "forsen";
    forsen["display_name"] = "Forsen";
    forsen["created_at"] = "2011-05-19T00:28:28Z";
    forsen["description"] =
        "Approach with caution! No roleplaying or tryharding allowed.";
    forsen["profile_image_url"] =
        "https://static-cdn.jtvnw.net/jtv_user_pictures/"
        "forsen-profile_image-48b43e1e4f54b5c8-300x300.png";

    std::shared_ptr<TwitchChannel> channel =
        std::make_shared<TwitchChannel>("pajlada");
    channel->setRoomId("11148817");

    StrictMock<mock::Helix> mockHelix;
    initializeHelix(&mockHelix);

    EXPECT_CALL(mockHelix, update).Times(1);
    EXPECT_CALL(mockHelix, loadBlocks).Times(1);
    EXPECT_CALL(mockHelix, getChannelBadges(QString("11148817"), _, _)).Times(1);

    auto account = std::make_shared<TwitchAccount>(
        testaccount420["login"].toString(), "token", "oauthclient",
        testaccount420["id"].toString());
    getApp()->getAccounts()->twitch.accounts.append(account);
    getApp()->getAccounts()->twitch.currentUsername =
        testaccount420["login"].toString();
    getApp()->getAccounts()->twitch.load();

    // Simple single-channel ban
    EXPECT_CALL(mockHelix, fetchUsers(QStringList{"11148817"},
                                      QStringList{"forsen"}, _, _))
        .WillOnce([=](auto, auto, auto success, auto) {
            std::vector<HelixUser> users{
                HelixUser(pajlada),
                HelixUser(forsen),
            };
            success(users);
        });

    EXPECT_CALL(mockHelix,
                banUser(pajlada["id"].toString(), QString("117166826"),
                        forsen["id"].toString(), std::optional<int>{},
                        QString(""), _, _))
        .Times(1);

    getApp()->getCommands()->execCommand("/ban forsen", channel, false);

    // Multi-channel ban
    EXPECT_CALL(mockHelix, fetchUsers(QStringList{"11148817"},
                                      QStringList{"forsen"}, _, _))
        .WillOnce([=](auto, auto, auto success, auto) {
            std::vector<HelixUser> users{
                HelixUser(pajlada),
                HelixUser(forsen),
            };
            success(users);
        });

    EXPECT_CALL(mockHelix, banUser(pajlada["id"].toString(),
                                   testaccount420["id"].toString(),
                                   forsen["id"].toString(),
                                   std::optional<int>{}, QString(""), _, _))
        .Times(1);

    EXPECT_CALL(mockHelix,
                fetchUsers(QStringList{},
                           QStringList{"forsen", "testaccount_420"}, _, _))
        .WillOnce([=](auto, auto, auto success, auto) {
            std::vector<HelixUser> users{
                HelixUser(testaccount420),
                HelixUser(forsen),
            };
            success(users);
        });

    EXPECT_CALL(mockHelix, banUser(testaccount420["id"].toString(),
                                   testaccount420["id"].toString(),
                                   forsen["id"].toString(),
                                   std::optional<int>{}, QString(""), _, _))
        .Times(1);

    getApp()->getCommands()->execCommand(
        "/ban --channel id:11148817 --channel testaccount_420 forsen", channel,
        false);

    // ID-based ban
    EXPECT_CALL(mockHelix,
                banUser(pajlada["id"].toString(), QString("117166826"),
                        forsen["id"].toString(), std::optional<int>{},
                        QString(""), _, _))
        .Times(1);

    getApp()->getCommands()->execCommand("/ban id:22484632", channel, false);

    // ID-based redirected ban
    EXPECT_CALL(mockHelix,
                banUser(testaccount420["id"].toString(), QString("117166826"),
                        forsen["id"].toString(), std::optional<int>{},
                        QString(""), _, _))
        .Times(1);

    getApp()->getCommands()->execCommand(
        "/ban --channel id:117166826 id:22484632", channel, false);

    // name-based redirected ban
    EXPECT_CALL(mockHelix, fetchUsers(QStringList{"22484632"},
                                      QStringList{"testaccount_420"}, _, _))
        .WillOnce([=](auto, auto, auto success, auto) {
            std::vector<HelixUser> users{
                HelixUser(testaccount420),
                HelixUser(forsen),
            };
            success(users);
        });
    EXPECT_CALL(mockHelix,
                banUser(testaccount420["id"].toString(), QString("117166826"),
                        forsen["id"].toString(), std::optional<int>{},
                        QString(""), _, _))
        .Times(1);

    getApp()->getCommands()->execCommand(
        "/ban --channel testaccount_420 id:22484632", channel, false);

    // Multi-channel timeout
    EXPECT_CALL(mockHelix, fetchUsers(QStringList{"11148817"},
                                      QStringList{"forsen"}, _, _))
        .WillOnce([=](auto, auto, auto success, auto) {
            std::vector<HelixUser> users{
                HelixUser(pajlada),
                HelixUser(forsen),
            };
            success(users);
        });

    EXPECT_CALL(mockHelix, banUser(pajlada["id"].toString(),
                                   testaccount420["id"].toString(),
                                   forsen["id"].toString(),
                                   std::optional<int>{600}, QString(""), _, _))
        .Times(1);

    EXPECT_CALL(mockHelix,
                fetchUsers(QStringList{},
                           QStringList{"forsen", "testaccount_420"}, _, _))
        .WillOnce([=](auto, auto, auto success, auto) {
            std::vector<HelixUser> users{
                HelixUser(testaccount420),
                HelixUser(forsen),
            };
            success(users);
        });

    EXPECT_CALL(mockHelix, banUser(testaccount420["id"].toString(),
                                   testaccount420["id"].toString(),
                                   forsen["id"].toString(),
                                   std::optional<int>{600}, QString(""), _, _))
        .Times(1);

    getApp()->getCommands()->execCommand(
        "/timeout --channel id:11148817 --channel testaccount_420 forsen",
        channel, false);

    // Multi-channel unban
    EXPECT_CALL(mockHelix, fetchUsers(QStringList{"11148817"},
                                      QStringList{"forsen"}, _, _))
        .WillOnce([=](auto, auto, auto success, auto) {
            std::vector<HelixUser> users{
                HelixUser(pajlada),
                HelixUser(forsen),
            };
            success(users);
        });

    EXPECT_CALL(mockHelix, unbanUser(pajlada["id"].toString(),
                                     testaccount420["id"].toString(),
                                     forsen["id"].toString(), _, _))
        .Times(1);

    EXPECT_CALL(mockHelix,
                fetchUsers(QStringList{},
                           QStringList{"forsen", "testaccount_420"}, _, _))
        .WillOnce([=](auto, auto, auto success, auto) {
            std::vector<HelixUser> users{
                HelixUser(testaccount420),
                HelixUser(forsen),
            };
            success(users);
        });

    EXPECT_CALL(mockHelix, unbanUser(testaccount420["id"].toString(),
                                     testaccount420["id"].toString(),
                                     forsen["id"].toString(), _, _))
        .Times(1);

    getApp()->getCommands()->execCommand(
        "/unban --channel id:11148817 --channel testaccount_420 forsen",
        channel, false);

    // Test the normal command/Helix failure route in Russian, preserving the
    // lookup result's display-name casing.
    const auto language = activeUiLanguage();
    const auto restoreLanguage = qScopeGuard([language] {
        initializeUiLanguage(language);
    });
    initializeUiLanguage("ru");
    EXPECT_CALL(mockHelix, fetchUsers(QStringList{"11148817"},
                                      QStringList{"forsen"}, _, _))
        .WillOnce([=](auto, auto, auto success, auto) {
            success(std::vector<HelixUser>{HelixUser(pajlada), HelixUser(forsen)});
        });
    EXPECT_CALL(mockHelix, banUser(pajlada["id"].toString(),
                                   testaccount420["id"].toString(),
                                   forsen["id"].toString(),
                                   std::optional<int>{}, QString(""), _, _))
        .WillOnce([](auto, auto, auto, auto, auto, auto, auto failure) {
            failure(HelixBanUserError::CannotBanUser, QString("Protected user"));
        });
    getApp()->getCommands()->execCommand("/ban forsen", channel, false);
    ASSERT_TRUE(channel->getLastMessage());
    EXPECT_EQ(channel->getLastMessage()->messageText,
              QStringLiteral("Не удалось забанить · Нельзя забанить Forsen."));
}

TEST(Commands, ChannelBadgeCatalogSurvivesRestart)
{
    MockApplication app;
    StrictMock<mock::Helix> helix;
    initializeHelix(&helix);
    EXPECT_CALL(helix, update).Times(1);
    EXPECT_CALL(helix, loadBlocks).Times(1);
    auto account = std::make_shared<TwitchAccount>("test_badges", "token", "client", "42");
    app.accounts.twitch.accounts.append(account);
    app.accounts.twitch.currentUsername = "test_badges";
    app.accounts.twitch.load();

    const auto catalog = [](QString version, QString url) {
        return HelixChannelBadges(QJsonObject{{"data", QJsonArray{QJsonObject{
            {"set_id", "subscriber"}, {"versions", QJsonArray{QJsonObject{
                {"id", version}, {"title", "Fixture badge"}, {"image_url_1x", url},
                {"image_url_2x", url}, {"image_url_4x", url}}}}}}}});
    };
    auto channel = std::make_shared<TwitchChannel>("badge_cache_fixture");
    TwitchChannelTestAccess::setRoomId(*channel, "912345678");
    ResultCallback<HelixChannelBadges> stale;
    EXPECT_CALL(helix, getChannelBadges(QString("912345678"), _, _))
        .WillOnce([&](auto, auto success, auto) { stale = success; })
        .WillOnce([&](auto, auto success, auto) {
            success(catalog("3", "https://example.invalid/sub3.png"));
        })
        .WillOnce([&](auto, auto success, auto) {
            success(catalog("6", "https://example.invalid/sub6.png"));
        })
        .WillOnce([](auto, auto, auto) {});
    channel->initialize();
    channel->initialize();
    stale(catalog("3", "https://example.invalid/stale.png"));
    auto badge = channel->twitchBadge("subscriber", "3");
    ASSERT_TRUE(badge);
    EXPECT_EQ((*badge)->images.getImage1()->url().string, "https://example.invalid/sub3.png");
    channel->initialize();
    channel.reset();

    auto restored = std::make_shared<TwitchChannel>("badge_cache_fixture");
    TwitchChannelTestAccess::setRoomId(*restored, "912345678");
    restored->initialize(); // official catalog has not returned yet
    ProfileDiskQueue::badges().flush();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    for (const auto &version : {QStringLiteral("3"), QStringLiteral("6")})
    {
        auto cached = restored->twitchBadge("subscriber", version);
        ASSERT_TRUE(cached);
        EXPECT_EQ((*cached)->images.getImage1()->url().string,
                  QString("https://example.invalid/sub%1.png").arg(version));
    }
    // A new refresh may supersede the network call before disk completion.
    // History must survive without replacing the fresh version.
    auto racing = std::make_shared<TwitchChannel>("badge_cache_fixture");
    TwitchChannelTestAccess::setRoomId(*racing, "912345678");
    EXPECT_CALL(helix, getChannelBadges(QString("912345678"), _, _))
        .WillOnce([&](auto, auto success, auto) {
            success(catalog("3", "https://example.invalid/new3.png"));
        })
        .WillOnce([](auto, auto, auto) {});
    racing->initialize();
    racing->initialize();
    ProfileDiskQueue::badges().flush();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    auto fresh = racing->twitchBadge("subscriber", "3");
    ASSERT_TRUE(fresh);
    EXPECT_EQ((*fresh)->images.getImage1()->url().string, "https://example.invalid/new3.png");
    EXPECT_TRUE(racing->twitchBadge("subscriber", "6"));
    TwitchChannelTestAccess::setRoomId(*restored, "912345679");
    EXPECT_FALSE(restored->twitchBadge("subscriber", "3"));
}

TEST(Commands, PredictionCommandOpensDialogInsteadOfCreatingViaArgs)
{
    MockApplication app;

    StrictMock<mock::Helix> mockHelix;
    initializeHelix(&mockHelix);

    auto channel = std::make_shared<TwitchChannel>("pajlada");

    std::vector<QWidget *> existingDialogs;
    for (auto *widget : QApplication::topLevelWidgets())
    {
        if (dynamic_cast<PredictionDialog *>(widget) != nullptr)
        {
            existingDialogs.push_back(widget);
        }
    }

    EXPECT_CALL(mockHelix, createPrediction(_, _, _, _, _, _)).Times(0);

    getApp()->getCommands()->execCommand(
        "/prediction --title \"Question\" --choice \"A\" --choice \"B\" "
        "--duration 60",
        channel, false);

    PredictionDialog *openedDialog = nullptr;
    for (auto *widget : QApplication::topLevelWidgets())
    {
        auto *dialog = dynamic_cast<PredictionDialog *>(widget);
        if (dialog != nullptr &&
            std::find(existingDialogs.begin(), existingDialogs.end(), widget) ==
                existingDialogs.end())
        {
            openedDialog = dialog;
            break;
        }
    }

    ASSERT_NE(openedDialog, nullptr);
    EXPECT_NE(openedDialog->findChild<QLabel *>("PredictionHeaderTitle"),
              nullptr);

    openedDialog->close();
    QApplication::processEvents();
}

}  // namespace chatterino
