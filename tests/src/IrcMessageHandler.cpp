// SPDX-FileCopyrightText: 2022 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "providers/twitch/IrcMessageHandler.hpp"
#include "providers/twitch/LocalChatMute.hpp"
#include "widgets/helper/ChannelView.hpp"
#include <QTemporaryDir>
#include "providers/twitch/AutoModeration.hpp"
#include "providers/twitch/eventsub/Connection.hpp"
#include "providers/twitch/eventsub/HeldQueue.hpp"
#include "twitch-eventsub-ws/messages/metadata.hpp"
#include "twitch-eventsub-ws/payloads/automod-message-hold-v2.hpp"
#include "providers/twitch/ModeratorExtension.hpp"
#include "providers/twitch/EventReplies.hpp"
#include "providers/twitch/api/TwitchGql.hpp"
#include <QComboBox>
#include <QLineEdit>
#include <QSpinBox>
#include <QLabel>
#include <QPlainTextEdit>
#include <QSignalBlocker>
#include <QScrollBar>
#include <QScreen>
#include <QTableWidget>
#include <QEvent>
#include <QCheckBox>
#include <QPushButton>
#include <QScrollArea>
#include <QTabWidget>

#include "controllers/twitch/LiveController.hpp"
#include "widgets/dialogs/ModerationWorkspaceDialog.hpp"
#include "providers/twitch/ModeratorAutoReplies.hpp"
#include "providers/twitch/ModeratorModule.hpp"
#include <QThread>

#include "common/Literals.hpp"
#include "common/UiLanguage.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "controllers/highlights/HighlightController.hpp"
#include "controllers/ignores/IgnorePhrase.hpp"
#include "controllers/sound/NullBackend.hpp"
#include "lib/Snapshot.hpp"
#include "messages/Emote.hpp"
#include "messages/Message.hpp"
#include "messages/MessageBuilder.hpp"
#include "messages/MessageThread.hpp"
#include "messages/ReplyThreadHistory.hpp"
#if __has_include("providers/twitch/AutoReplyMessage.hpp")
#    include "providers/twitch/AutoReplyMessage.hpp"
#endif
#include "messages/EmoteModifierEffects.hpp"
#include "messages/layouts/MessageLayoutElement.hpp"
#include "messages/Image.hpp"
#include <QPainter>
#include <QImage>
#include "messages/MessageElement.hpp"
#include "mocks/BaseApplication.hpp"
#include "mocks/ChatterinoBadges.hpp"
#include "mocks/DisabledStreamerMode.hpp"
#include "mocks/EmoteController.hpp"
#include "mocks/Helix.hpp"
#include "mocks/LinkResolver.hpp"
#include "mocks/Logging.hpp"
#include "mocks/TwitchIrcServer.hpp"
#include "mocks/UserData.hpp"
#include "providers/bttv/BttvBadges.hpp"
#include "providers/ffz/FfzBadges.hpp"
#include "providers/folhinha/FolhinhaBadges.hpp"
#include "providers/homies/HomiesBadges.hpp"
#include "providers/seventv/SeventvBadges.hpp"
#include "providers/seventv/SeventvPersonalEmotes.hpp"
#include "providers/seventv/SeventvPersonalLookup.hpp"
#include "providers/seventv/eventapi/Dispatch.hpp"
#include "providers/twitch/api/Helix.hpp"
#include "providers/twitch/ChannelPointReward.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "providers/twitch/TwitchBadge.hpp"
#include "providers/twitch/TwitchBadges.hpp"
#include "providers/twitch/TwitchChannel.hpp"
#include "providers/twitch/UsercardBadges.hpp"
#include "providers/twitch/UsercardBadgeRequest.hpp"
#include "singletons/WindowManager.hpp"
#include "Test.hpp"
#include "TwitchChannelTestAccess.hpp"
#include "util/IrcHelpers.hpp"
#include "util/VectorMessageSink.hpp"

#include <IrcConnection>
#include <QDebug>
#include <QApplication>
#include <QDialog>
#include <QEventLoop>
#include <QTabBar>
#include <QAction>
#include <QInputDialog>
#include <QMenu>
#include <QScopeGuard>
#include <QTimer>
#include <QScopedValueRollback>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QStringBuilder>

#include <chrono>
#include <functional>
#include <thread>
#include <unordered_map>
#include <vector>

using namespace chatterino;
using namespace literals;

#ifdef NOCTIS_WITH_AUTOMATION
#include "providers/twitch/AutomationOrigin.hpp"
#include "providers/twitch/FunReplyVariables.hpp"
#include "providers/twitch/AutomationDialog.hpp"
#include "providers/twitch/AutoModerationRules.hpp"
#include "providers/twitch/AutoModerationJournal.hpp"
#include "providers/twitch/ModeratorReplyFeatures.hpp"
#include "providers/twitch/RepeatActions.hpp"
namespace chatterino {
class ModeratorAutoRepliesTestAccess
{
public:
    static void configure(ModeratorAutoReplies &module, const moderator::Policy &policy,
                          const QString &roleAccount, const QStringList &channels,
                          const QString &ruleChannel, unsigned senderMask = 1,
                          const QString &reply = "fixture answer", bool allWords = false,
                          int cooldownSeconds = 5, bool mentionAuthor = false)
    {
        module.configureFixture(policy, roleAccount, channels, ruleChannel,
                                senderMask, reply, allWords, cooldownSeconds, mentionAuthor);
    }

    static void reloadRules(ModeratorAutoReplies &module)
    {
        module.reloadFixtureRules();
    }
    static void setAccess(ModeratorAutoReplies &module, bool hasDecision,
                          bool installationBlocked = false,
                          const QStringList &revokedTwitchIds = {})
    {
        module.configureFixtureAccess(hasDecision, installationBlocked, revokedTwitchIds);
    }
    static void pollWithoutLease(ModeratorAutoReplies &module)
    {
        module.refreshFixtureAccess();
    }
    static void participate(ModeratorAutoReplies &module, bool participating)
    {
        module.changeFixtureParticipation(participating);
    }
};
}
#endif

namespace {

#ifdef NOCTIS_WITH_AUTOMATION
QString checkedAutomaticText(const QString &wire)
{
    EXPECT_TRUE(automationorigin::hasMark(wire));
    return automationorigin::clean(wire);
}
#endif

/// Controls whether snapshots will be updated (true) or verified (false)
///
/// In CI, all snapshots must be verified, thus the integrity tests checks for
/// this constant.
///
/// When adding a test, start with `{ "input": "..." }` and set this to `true`
/// to generate an initial snapshot. Make sure to verify the output!
constexpr bool UPDATE_SNAPSHOTS = false;

const QString IRC_CATEGORY = u"IrcMessageHandler"_s;

class MockApplication : public mock::BaseApplication
{
public:
    MockApplication(const QString &settingsData)
        : mock::BaseApplication(settingsData, /*runMigrations*/ true)
        , highlights(this->settings, &this->accounts)
        , windows(this->args, this->paths_, this->settings, this->theme,
                  this->fonts)
    {
    }

    EmoteController *getEmotes() override
    {
        return &this->emotes;
    }

    IUserDataController *getUserData() override
    {
        return &this->userData;
    }

    AccountController *getAccounts() override
    {
        return &this->accounts;
    }

    ITwitchIrcServer *getTwitch() override
    {
        return &this->twitch;
    }

    IChatterinoBadges *getChatterinoBadges() override
    {
        return &this->chatterinoBadges;
    }

    FfzBadges *getFfzBadges() override
    {
        return &this->ffzBadges;
    }

    BttvBadges *getBttvBadges() override
    {
        return &this->bttvBadges;
    }

    SeventvBadges *getSeventvBadges() override
    {
        return &this->seventvBadges;
    }

    FolhinhaBadges *getFolhinhaBadges() override
    {
        return &this->folhinhaBadges;
    }

    HomiesBadges *getHomiesBadges() override
    {
        return &this->homiesBadges;
    }

    HighlightController *getHighlights() override
    {
        return &this->highlights;
    }

    SeventvPersonalEmotes *getSeventvPersonalEmotes() override
    {
        return &this->personalEmotes;
    }

    BttvEmotes *getBttvEmotes() override
    {
        return &this->bttvEmotes;
    }

    FfzEmotes *getFfzEmotes() override
    {
        return &this->ffzEmotes;
    }

    SeventvEmotes *getSeventvEmotes() override
    {
        return &this->seventvEmotes;
    }

    ILogging *getChatLogger() override
    {
        return &this->logging;
    }

    TwitchBadges *getTwitchBadges() override
    {
        return &this->twitchBadges;
    }

    ILinkResolver *getLinkResolver() override
    {
        return &this->linkResolver;
    }

    ISoundController *getSound() override
    {
        return &this->sound;
    }

    WindowManager *getWindows() override
    {
        return &this->windows;
    }

    mock::EmptyLogging logging;
    AccountController accounts;
    mock::EmoteController emotes;
    mock::Helix helix;
    mock::UserDataController userData;
    mock::MockTwitchIrcServer twitch;
    mock::ChatterinoBadges chatterinoBadges;
    FfzBadges ffzBadges;
    BttvBadges bttvBadges;
    SeventvBadges seventvBadges;
    FolhinhaBadges folhinhaBadges;
    HomiesBadges homiesBadges;
    HighlightController highlights;
    SeventvPersonalEmotes personalEmotes;
    BttvEmotes bttvEmotes;
    FfzEmotes ffzEmotes;
    SeventvEmotes seventvEmotes;
    TwitchBadges twitchBadges;
    mock::EmptyLinkResolver linkResolver;
    NullBackend sound;
    WindowManager windows;
};

std::pair<const EmoteName, EmotePtr> makeEmote(Emote &&emote)
{
    auto ptr = std::make_shared<Emote>(std::move(emote));
    ptr->homePage = {u"https://chatterino.com/" % ptr->name.string};
    ptr->tooltip = {ptr->name.string % u" Tooltip"_s};
    ptr->author = {u"Chatterino"_s};
    ptr->images = {
        Url{u"https://chatterino.com/" % ptr->name.string % u".png"}};
    return {ptr->name, ptr};
}

using EmoteMapPtr = std::shared_ptr<const EmoteMap>;

EmoteMapPtr makeEmotes(auto &&...emotes)
{
    auto map = std::make_shared<EmoteMap>();
    ((map->emplace(makeEmote(std::forward<decltype(emotes)>(emotes)))), ...);
    return map;
}

QT_WARNING_PUSH
QT_WARNING_DISABLE_CLANG("-Wmissing-field-initializers")

struct MockEmotes {
    EmoteMapPtr seventv;
    EmoteMapPtr bttv;
    EmoteMapPtr ffz;
    EmoteMapPtr twitchAccount;

    static MockEmotes channel()
    {
        return {
            .seventv = makeEmotes(
                Emote{
                    .name = {u"7TVEmote"_s},
                    .id = {u"1"_s},
                },
                Emote{
                    .name = {u"7TVEmote0w"_s},
                    .zeroWidth = true,
                    .id = {u"2"_s},
                    .baseName = EmoteName{u"ZeroWidth"_s},
                },
                Emote{
                    .name = {u"PogChamp"_s},
                    .id = {u"3"_s},
                }),
            .bttv = makeEmotes(
                Emote{
                    .name = {u"BTTVEmote"_s},
                },
                Emote{
                    .name = {u"Kappa"_s},
                }),
            .ffz = makeEmotes(
                Emote{
                    .name = {u"FFZEmote"_s},
                },
                Emote{
                    .name = {u"Keepo"_s},
                }),
        };
    }

    static MockEmotes twitchdev()
    {
        return {
            .seventv = makeEmotes(Emote{
                .name = {u"7TVTwitchDev"_s},
                .id = {u"t5"_s},
            }),
            .bttv = makeEmotes(Emote{
                .name = {u"BTTVTwitchDev"_s},
            }),
            .ffz = makeEmotes(Emote{
                .name = {u"FFZTwitchDev"_s},
            }),
        };
    }

    static MockEmotes global()
    {
        return {
            .seventv = makeEmotes(Emote{
                .name = {u"7TVGlobal"_s},
                .id = {u"G1"_s},
            }),
            .bttv = makeEmotes(Emote{
                .name = {u"BTTVGlobal"_s},
            }),
            .ffz = makeEmotes(Emote{
                .name = {u"FFZGlobal"_s},
            }),
            .twitchAccount = makeEmotes(Emote{
                .name = {u"MyCoolTwitchEmote"_s},
                .id = {u"5678"_s},
            }),
        };
    }
};

const QByteArray CHEERMOTE_JSON{R"({
    "prefix": "Cheer",
    "tiers": [
    {
        "min_bits": 1,
        "id": "1",
        "color": "#979797",
        "images": {
            "dark": {
                "animated": {
                    "1": "https://chatterino.com/bits/1.gif",
                    "2": "https://chatterino.com/bits/2.gif",
                    "4": "https://chatterino.com/bits/4.gif"
                },
                "static": {
                    "1": "https://chatterino.com/bits/1.png",
                    "2": "https://chatterino.com/bits/2.png",
                    "4": "https://chatterino.com/bits/4.png"
                }
            }
        },
        "can_cheer": true,
        "show_in_bits_card": true
    },
    {
        "min_bits": 100,
        "id": "100",
        "color": "#9c3ee8",
        "images": {
            "dark": {
                "animated": {
                    "1": "https://chatterino.com/bits/1.gif",
                    "2": "https://chatterino.com/bits/2.gif",
                    "4": "https://chatterino.com/bits/4.gif"
                },
                "static": {
                    "1": "https://chatterino.com/bits/1.png",
                    "2": "https://chatterino.com/bits/2.png",
                    "4": "https://chatterino.com/bits/4.png"
                }
            }
        },
        "can_cheer": true,
        "show_in_bits_card": true
    }
    ],
    "type": "global_first_party",
    "order": 1,
    "last_updated": "2018-05-22T00:06:04Z",
    "is_charitable": false
})"_ba};

const QByteArray LOCAL_BADGE_JSON{R"({
    "data": [
        {
            "set_id": "subscriber",
            "versions": [
                {
                "click_url": null,
                "description": "Subscriber",
                "id": "3072",
                "image_url_1x": "https://chatterino.com/tb-1",
                "image_url_2x": "https://chatterino.com/tb-2",
                "image_url_4x": "https://chatterino.com/tb-3",
                "title": "Subscriber"
                }
            ]
        }
    ]
})"_ba};

const QByteArray SETTINGS_DEFAULT{"{}"_ba};

std::shared_ptr<TwitchChannel> makeMockTwitchChannel(
    const QString &name, const testlib::Snapshot &snapshot)
{
    auto chan = std::make_shared<TwitchChannel>(name);
    auto mocks = MockEmotes::channel();
    chan->setSeventvEmotes(std::move(mocks.seventv));
    chan->setBttvEmotes(std::move(mocks.bttv));
    chan->setFfzEmotes(std::move(mocks.ffz));

    QJsonObject defaultImage{
        {u"url_1x"_s, u"https://chatterino.com/reward1x.png"_s},
        {u"url_2x"_s, u"https://chatterino.com/reward2x.png"_s},
        {u"url_4x"_s, u"https://chatterino.com/reward4x.png"_s},
    };
    chan->addKnownChannelPointReward({{
        {u"channel_id"_s, u"11148817"_s},
        {u"id"_s, u"unused"_s},
        {u"reward"_s,
         {{
             {u"channel_id"_s, u"11148817"_s},
             {u"cost"_s, 1},
             {u"id"_s, u"31a2344e-0fce-4229-9453-fb2e8b6dd02c"_s},
             {u"is_user_input_required"_s, true},
             {u"title"_s, u"my reward"_s},
             {u"image"_s, defaultImage},
         }}},
    }});
    chan->addKnownChannelPointReward({{
        {u"channel_id"_s, u"11148817"_s},
        {u"id"_s, u"unused"_s},
        {u"reward"_s,
         {{
             {u"channel_id"_s, u"11148817"_s},
             {u"cost"_s, 1},
             {u"id"_s, u"dc8d1dac-256e-42b9-b7ba-40b32e5294e2"_s},
             {u"is_user_input_required"_s, false},
             {u"title"_s, u"test"_s},
             {u"image"_s, defaultImage},
         }}},
    }});
    chan->addKnownChannelPointReward({{
        {u"channel_id"_s, u"11148817"_s},
        {u"id"_s, u"unused"_s},
        {u"reward"_s,
         {{
             {u"channel_id"_s, u"11148817"_s},
             {u"cost"_s, 1},
             {u"default_bits_cost"_s, 2},
             {u"bits_cost"_s, 0},
             {u"pricing_type"_s, u"BITS"_s},
             {u"reward_type"_s, u"CELEBRATION"_s},
             {u"is_user_input_required"_s, false},
             {u"title"_s, u"BitReward"_s},
             {u"image"_s, defaultImage},
         }}},
        {u"redemption_metadata"_s,
         QJsonObject{
             {u"celebration_emote_metadata"_s,
              QJsonObject{
                  {u"emote"_s,
                   {{
                       {u"id"_s, u"42"_s},
                       {u"token"_s, u"MyBitsEmote"_s},
                   }}},
              }},
         }},
    }});

    chan->setUserColor("UserColor", {1, 2, 3, 4});
    chan->setUserColor("UserColor2", {5, 6, 7, 8});
    chan->addRecentChatter("UserChatter");
    chan->addRecentChatter("UserColor");

    chan->setCheerEmoteSets({
        HelixCheermoteSet{QJsonDocument::fromJson(CHEERMOTE_JSON).object()},
    });

    chan->setFfzChannelBadges({{u"123456"_s, {3, 4}}});

    chan->addTwitchBadgeSets(HelixChannelBadges{
        QJsonDocument::fromJson(LOCAL_BADGE_JSON).object(),
    });

    if (snapshot.param("ffzCustomVipBadge").toBool())
    {
        chan->setFfzCustomVipBadge(std::make_shared<Emote>(Emote{
            .name = {},
            .images = {Url{"https://chatterino.com/ffz-vip1x.png"}},
            .tooltip = {"VIP"},
            .homePage = {},
        }));
    }
    if (snapshot.param("ffzCustomModBadge").toBool())
    {
        chan->setFfzCustomModBadge(std::make_shared<Emote>(Emote{
            .name = {},
            .images = {Url{"https://chatterino.com/ffz-mod1x.png"}},
            .tooltip = {"Moderator"},
            .homePage = {},
        }));
    }

    return chan;
}

QT_WARNING_POP

}  // namespace

class TestIrcMessageHandlerP : public ::testing::TestWithParam<QString>
{
public:
    void SetUp() override
    {
        auto param = TestIrcMessageHandlerP::GetParam();
        this->snapshot = testlib::Snapshot::read(IRC_CATEGORY, param);

        this->mockApplication =
            std::make_unique<MockApplication>(QString::fromUtf8(
                this->snapshot->mergedSettings(SETTINGS_DEFAULT)));
        auto mocks = MockEmotes::global();
        this->mockApplication->seventvEmotes.setGlobalEmotes(mocks.seventv);
        this->mockApplication->bttvEmotes.setEmotes(mocks.bttv);
        this->mockApplication->ffzEmotes.setEmotes(mocks.ffz);
        this->mockApplication->getAccounts()->twitch.getCurrent()->setEmotes(
            mocks.twitchAccount);
        this->mockApplication->getUserData()->setUserColor(u"117691339"_s,
                                                           u"#DAA521"_s);

        this->mockApplication->getAccounts()
            ->twitch.getCurrent()
            ->blockUserLocally(u"12345"_s, u"blocked"_s);

        auto makeBadge = [](QStringView platform, QStringView name) {
            return std::make_shared<Emote>(Emote{
                .name = {platform.toString().toLower() % ':' % name},
                .images = {Url{u"https://chatterino.com/" % name % u".png"}},
                .tooltip = {name % u" badge"},
                .homePage = {},
                .zeroWidth = false,
                .id = {},
                .author = {},
                .baseName = {},
            });
        };

        // Chatterino
        this->mockApplication->chatterinoBadges.setBadge(
            {u"123456"_s}, makeBadge(u"chatterino", u"Chatterino"));

        // FrankerFaceZ
        this->mockApplication->ffzBadges.registerBadge(
            1, {.emote = makeBadge(u"frankerfacez", u"FFZ1"),
                .color = {9, 10, 11, 12}});
        this->mockApplication->ffzBadges.registerBadge(
            2, {.emote = makeBadge(u"frankerfacez", u"FFZ2"),
                .color = {13, 14, 15, 16}});
        this->mockApplication->ffzBadges.registerBadge(
            3, {.emote = makeBadge(u"frankerfacez", u"FFZ2"),
                .color = {17, 18, 19, 20}});
        this->mockApplication->ffzBadges.registerBadge(
            4, {.emote = makeBadge(u"frankerfacez", u"FFZ2"),
                .color = {21, 22, 23, 24}});
        this->mockApplication->getFfzBadges()->assignBadgeToUser({u"123456"_s},
                                                                 1);
        this->mockApplication->getFfzBadges()->assignBadgeToUser({u"123456"_s},
                                                                 2);

        // 7TV
        this->mockApplication->getSeventvBadges()->registerBadge({
            {u"id"_s, u"1"_s},
            {u"name"_s, u"7TV badge name"_s},
            {u"tooltip"_s, u"7TV badge"_s},
            {
                u"host"_s,
                {{
                    {u"url"_s, u"//chatterino.com/7tv/"_s},
                    {u"files"_s,
                     QJsonArray{
                         {{
                             {u"name"_s, u"1x"_s},
                             {u"format"_s, u"WEBP"_s},
                             {u"width"_s, 16},
                         }},
                     }},
                }},
            },
        });
        this->mockApplication->getSeventvBadges()->assignBadgeToUser(
            u"1"_s, {u"123456"_s});

        // BetterTTV
        this->mockApplication->getBttvBadges()->registerBadge({
            {u"startedAt"_s, u"2017-01-11T09:54:10.000Z"_s},
            {u"url"_s, u"https://chatterino.com/betterttv/test.png"_s},
        });
        this->mockApplication->getBttvBadges()->assignBadgeToUser(
            u"https://chatterino.com/betterttv/test.png"_s, {u"123456"_s});

        // Twitch
        this->mockApplication->getTwitchBadges()->loadLocalBadges();

        this->twitchdevChannel = std::make_shared<TwitchChannel>("twitchdev");
        this->twitchdevChannel->setRoomId("141981764");

        auto tdMocks = MockEmotes::twitchdev();
        this->twitchdevChannel->setSeventvEmotes(std::move(tdMocks.seventv));
        this->twitchdevChannel->setBttvEmotes(std::move(tdMocks.bttv));
        this->twitchdevChannel->setFfzEmotes(std::move(tdMocks.ffz));

        this->mockApplication->twitch.mockChannels.emplace(
            "twitchdev", this->twitchdevChannel);

        const auto helixExpectations =
            this->snapshot->param("helixExpectations").toObject();
        if (!helixExpectations.isEmpty())
        {
            initializeHelix(&this->mockHelix);

            int nCalls =
                helixExpectations.value("getSharedChatSession").toInt();
            if (nCalls > 0)
            {
                EXPECT_CALL(this->mockHelix, getSharedChatSession)
                    .Times(nCalls);
            }
        }
    }

    void TearDown() override
    {
        this->twitchdevChannel.reset();
        this->mockApplication.reset();
        this->snapshot.reset();
    }

    std::shared_ptr<TwitchChannel> twitchdevChannel;
    std::unique_ptr<MockApplication> mockApplication;
    std::unique_ptr<testlib::Snapshot> snapshot;
    testing::StrictMock<mock::Helix> mockHelix;
};

/// This tests the process of parsing IRC messages and emitting `MessagePtr`s.
///
/// Even though it's in the message builder category, this uses
/// `IrcMesssageHandler` to ensure the correct (or: "real") arguments to build
/// messages.
///
/// Tests are contained in `tests/snapshots/IrcMessageHandler`. Fixtures
/// consist of an object with the keys `input`, `output`, `settings` (optional),
/// and `params` (optional).
///
/// `UPDATE_SNAPSHOTS` (top) controls whether the `output` will be generated or
/// checked.
///
/// `params` is an optional object with the following keys:
/// - `prevMessages`: An array of past messages (used for replies)
/// - `findAllUsernames`: A boolean controlling the equally named setting
///   (default: false)
/// - `nAdditional`: Include n additional built messages (from `prevMessages`)
/// - `helixExpectations`: An object with names of Helix API methods that will
///   be called during the test and the expected call count. Name of the method
///   is the key and the number of calls its value.
TEST_P(TestIrcMessageHandlerP, Run)
{
    auto channel = makeMockTwitchChannel(u"pajlada"_s, *snapshot);

    VectorMessageSink sink;

    const auto &userData = snapshot->param("userData").toObject();
    for (auto it = userData.begin(); it != userData.end(); ++it)
    {
        const auto &userID = it.key();
        const auto &data = it.value().toObject();
        if (auto color = data.value("color").toString(); !color.isEmpty())
        {
            this->mockApplication->getUserData()->setUserColor(userID, color);
        }
    }

    for (auto prevInput : snapshot->param("prevMessages").toArray())
    {
        auto *ircMessage = Communi::IrcMessage::fromData(
            prevInput.toString().toUtf8(), nullptr);
        ASSERT_NE(ircMessage, nullptr);
        IrcMessageHandler::parseMessageInto(ircMessage, sink, channel.get());
        delete ircMessage;
    }

    auto *ircMessage =
        Communi::IrcMessage::fromData(snapshot->inputUtf8(), nullptr);
    ASSERT_NE(ircMessage, nullptr);

    auto nAdditionalMessages = snapshot->param("nAdditional").toInt(0);
    ASSERT_GE(sink.messages().size(), nAdditionalMessages);

    auto firstAddedMsg = sink.messages().size() - nAdditionalMessages;
    IrcMessageHandler::parseMessageInto(ircMessage, sink, channel.get());

    QJsonArray got;
    for (auto i = firstAddedMsg; i < sink.messages().size(); i++)
    {
        got.append(sink.messages()[i]->toJson());
    }

    delete ircMessage;

    ASSERT_TRUE(snapshot->run(got, UPDATE_SNAPSHOTS))
        << "Snapshot " << snapshot->name() << " failed. Expected JSON to be\n"
        << QJsonDocument(snapshot->output().toArray()).toJson() << "\nbut got\n"
        << QJsonDocument(got).toJson() << "\ninstead.";
}

INSTANTIATE_TEST_SUITE_P(
    IrcMessage, TestIrcMessageHandlerP,
    testing::ValuesIn(testlib::Snapshot::discover(IRC_CATEGORY)));

TEST(LocalChatMute, CardVisibilityTracksModerationMode)
{
    EXPECT_TRUE(localchatmute::showCardAction(false, u"123", u"456"));
    EXPECT_FALSE(localchatmute::showCardAction(true, u"123", u"456"));
    EXPECT_FALSE(localchatmute::showCardAction(false, u"123", u"123"));
    EXPECT_FALSE(localchatmute::showCardAction(false, u"123", u""));
}

TEST(UsercardBadgeRequest, RecoveryScopeAndRealSmallCollections)
{
    using namespace usercardbadges;
    bool current = true;
    int attempts = 0, received = -1, failed = 0;
    int result = -1;
    QString error = "Network Error: timeout";
    std::function<void()> retry;
    Request request{
        [&] { return current; },
        [&](auto success, auto failure) {
            ++attempts;
            if (result < 0)
                failure(error);
            else
                success(QVector<GqlBadge>(result));
        },
        [&](int delay, auto task) {
            EXPECT_GT(delay, transientCacheMs);
            retry = std::move(task);
        },
        [&](QVector<GqlBadge> items) { received = int(items.size()); },
        [&](const QString &) { ++failed; }};
    request.start();
    EXPECT_EQ(countText(received), QStringLiteral("…"));
    ASSERT_TRUE(retry);
    result = 52;
    std::exchange(retry, {})();
    EXPECT_EQ(received, 52);
    result = 2;
    request.start();
    EXPECT_EQ(countText(received), QStringLiteral("2"));
    EXPECT_FALSE(retry);
    result = 0;
    request.start();
    EXPECT_EQ(received, 0);
    EXPECT_FALSE(retry);
    result = -1;
    request.start();
    ASSERT_TRUE(retry);
    current = false;
    std::exchange(retry, {})();
    EXPECT_EQ(attempts, 5);
    EXPECT_EQ(failed, 0);
    current = true;
    request.start();
    ASSERT_TRUE(retry);
    std::exchange(retry, {})();
    ASSERT_TRUE(retry);
    std::exchange(retry, {})();
    EXPECT_FALSE(retry);
    EXPECT_EQ(failed, 1);
    error = "Twitch badge identity no longer matches this card";
    request.start();
    EXPECT_FALSE(retry);
    EXPECT_EQ(failed, 2);
}

TEST(LocalChatMute, IntervalsPersistAndStayScopedToViewerTargetAndChannel)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const auto path = directory.filePath("local-chat-mutes.json");
    const auto now = QDateTime::currentMSecsSinceEpoch();
    {
        QFile legacy(path);
        ASSERT_TRUE(legacy.open(QIODevice::WriteOnly));
        const QJsonObject previous{{"viewer", "101"}, {"target", "200"}, {"room", ""},
                                   {"from", now}, {"until", now + 900'000}};
        ASSERT_GT(legacy.write(QJsonDocument(QJsonArray{previous}).toJson()), 0);
        legacy.close();
        localchatmute::Store mutes(path);
        ASSERT_TRUE(mutes.mute("100", "200", "300", 5, now));
        EXPECT_FALSE(mutes.mute("101", "200", {}, 15, now));
        EXPECT_FALSE(mutes.mute("100", "100", "300", 5, now));
        EXPECT_FALSE(mutes.mute("100", "broken", "300", 5, now));
    }
    localchatmute::Store mutes(path);
    EXPECT_FALSE(mutes.hides("100", "200", "300", now - 1, now));
    EXPECT_TRUE(mutes.hides("100", "200", "300", now, now));
    EXPECT_FALSE(mutes.hides("100", "200", "301", now, now));
    EXPECT_FALSE(mutes.hides("102", "200", "300", now, now));
    EXPECT_FALSE(mutes.hides("100", "201", "300", now, now));
    EXPECT_FALSE(mutes.hides("100", "200", "300", now + 300'000, now + 300'000));
    EXPECT_TRUE(mutes.hides("101", "200", "301", now, now));
    ASSERT_TRUE(mutes.unmute("101", "200", "301"));
    EXPECT_FALSE(mutes.hides("101", "200", "300", now, now));
    EXPECT_TRUE(mutes.hides("100", "200", "300", now, now));
}

TEST(LocalChatMute, LiveChatAndMentionsHideMessagesWhileCardKeepsThem)
{
    MockApplication app(QString::fromUtf8(SETTINGS_DEFAULT));
    initializeHelix(&app.helix);
    app.settings.enableSelfHighlight = true;
    app.settings.showSelfHighlightInMentions = true;
    app.settings.enableSelfHighlightTaskbar = false;
    app.settings.enableSelfHighlightSound = false;
    app.settings.enablePinnedMessages = false;
    auto &accounts = app.getAccounts()->twitch;
    accounts.accounts.append(std::make_shared<TwitchAccount>("fixture_account", "", "", "95000001"));
    accounts.load();
    accounts.currentUsername = "fixture_account";

    auto room = std::make_shared<TwitchChannel>("mute_test");
    TwitchChannelTestAccess::setRoomId(*room, "95000002");
    ChannelView chat(nullptr);
    ChannelView card(nullptr, ChannelView::Context::UserCard);
    chat.setChannel(room);
    card.setChannel(room);

    const auto messageId = [](int sequence) {
        return QStringLiteral("00000000-0000-4000-8000-%1").arg(sequence, 12, 10, QChar('0'));
    };
    const auto mentions = app.getTwitch()->getMentionsChannel();
    const auto receive = [&](int sequence) {
        const auto line = QByteArray("@id=") + messageId(sequence).toUtf8() +
            ";room-id=95000002;user-id=95000003;display-name=Fixture_Viewer;badges=;"
            "tmi-sent-ts=" + QByteArray::number(QDateTime::currentMSecsSinceEpoch()) +
            " :fixture_viewer!fixture_viewer@fixture_viewer.tmi.twitch.tv PRIVMSG #mute_test :hi @fixture_account";
        std::unique_ptr<Communi::IrcMessage> irc(Communi::IrcMessage::fromData(line, nullptr));
        ASSERT_NE(irc, nullptr);
        auto *privmsg = dynamic_cast<Communi::IrcPrivateMessage *>(irc.get());
        ASSERT_NE(privmsg, nullptr);
        IrcMessageHandler::parsePrivMessageInto(privmsg, *room, room.get(), false);
    };

    receive(1);
    ASSERT_TRUE(mentions->findMessageByID(messageId(1)));
    ASSERT_TRUE(chat.channel()->findMessageByID(messageId(1)));

    auto &mutes = localchatmute::store();
    ASSERT_TRUE(mutes.mute("95000001", "95000003", "95000002", 5));
    receive(2);
    EXPECT_TRUE(room->findMessageByID(messageId(2)));
    EXPECT_TRUE(card.channel()->findMessageByID(messageId(2)));
    EXPECT_FALSE(mentions->findMessageByID(messageId(2)));
    EXPECT_FALSE(chat.channel()->findMessageByID(messageId(2)));
    EXPECT_TRUE(chat.channel()->findMessageByID(messageId(1)));

    ASSERT_TRUE(mutes.unmute("95000001", "95000003", "95000002"));
    receive(3);
    EXPECT_TRUE(chat.channel()->findMessageByID(messageId(3)));
    EXPECT_TRUE(mentions->findMessageByID(messageId(3)));
    EXPECT_FALSE(chat.channel()->findMessageByID(messageId(2)));
}

TEST(IrcMessageHandler, BareMentionRecognizesSavedInactiveTwitchAccount)
{
    MockApplication app(u"{}"_s);
    initializeHelix(&app.helix);
    auto &accounts = app.getAccounts()->twitch;
    auto active = std::make_shared<TwitchAccount>("primary_account", "", "", "730011");
    auto inactive = std::make_shared<TwitchAccount>("secondary_2x", "", "", "730012");
    accounts.accounts.append(active);
    accounts.accounts.append(inactive);
    accounts.load();
    accounts.currentUsername = active->getUserName();
    ASSERT_EQ(accounts.getCurrent(), active);

    auto channel = std::make_shared<TwitchChannel>("pajlada");
    ASSERT_FALSE(channel->accessChatters()->contains(inactive->getUserName()));
    ASSERT_FALSE(channel->getUserColor(inactive->getUserName()).isValid());

    const auto parse = [&](QByteArray text) {
        const auto data = QByteArray("@id=saved-account;room-id=11148817;user-id=730011;"
                                     "display-name=Primary_Account;tmi-sent-ts=1790452460376 "
                                     ":primary_account!a@a.tmi.twitch.tv PRIVMSG #pajlada :") + text;
        std::unique_ptr<Communi::IrcMessage> irc(Communi::IrcMessage::fromData(data, nullptr));
        VectorMessageSink sink;
        IrcMessageHandler::parseMessageInto(irc.get(), sink, channel.get());
        return sink.messages().front();
    };
    const auto mentionTargets = [](const MessagePtr &msg) {
        QStringList targets;
        for (const auto &element : msg->elements)
        {
            if (dynamic_cast<const MentionElement *>(element.get()))
            {
                EXPECT_EQ(element->getLink().type, Link::UserInfo);
                targets.append(element->getLink().value);
            }
        }
        return targets;
    };

    EXPECT_EQ(mentionTargets(parse("Secondary_2X! secondary_2x_extra")),
              QStringList{u"Secondary_2X"_s});
    app.settings.findAllUsernames = false;
    EXPECT_TRUE(mentionTargets(parse("secondary_2x")).isEmpty());
    app.settings.findAllUsernames = true;

    auto emotes = makeEmotes(Emote{.name = {u"secondary_2x"_s}});
    const auto expectedEmote = emotes->begin()->second;
    channel->setSeventvEmotes(std::move(emotes));
    const auto combined = parse("secondary_2x @secondary_2x");
    EXPECT_EQ(mentionTargets(combined), QStringList{u"secondary_2x"_s});
    EXPECT_TRUE(std::ranges::any_of(combined->elements, [&](const auto &element) {
        const auto *emote = dynamic_cast<const EmoteElement *>(element.get());
        return emote && emote->getEmote() == expectedEmote;
    }));
    channel->setSeventvEmotes(std::make_shared<EmoteMap>());
    accounts.accounts.removeFirstMatching([&](const auto &item) { return item == inactive; });
    EXPECT_TRUE(mentionTargets(parse("secondary_2x")).isEmpty());
}

TEST(TestIrcMessageHandlerP, Integrity)
{
    ASSERT_FALSE(UPDATE_SNAPSHOTS);  // make sure fixtures are actually tested
}

TEST(IrcMessageHandler, NoctisAllModifiersWithoutProviderMetadata)
{
    using namespace emote_modifiers;
    MockApplication app(QString::fromUtf8(SETTINGS_DEFAULT));
    initializeHelix(&app.helix);
    auto channel = std::make_shared<TwitchChannel>("pajlada");
    auto mocks = MockEmotes::channel();
    channel->setSeventvEmotes(std::move(mocks.seventv));
    channel->setBttvEmotes(std::move(mocks.bttv));
    channel->setFfzEmotes(std::move(mocks.ffz));
    const auto parse = [&](QString text, QString base, QStringList expected, bool native) {
        QByteArray tags;
        if (native)
        {
            const auto start = text.indexOf(base);
            tags = "25:" + QByteArray::number(start) + "-" + QByteArray::number(start + base.size() - 1);
        }
        const QByteArray data = "@tmi-sent-ts=1790452460376;id=863f60c5-3de6-4ecf-b2ff-20cdd85c12e9;"
            "room-id=11148817;user-id=730001;display-name=FixtureUser;badges=;badge-info=;flags=;user-type=;emotes=" + tags +
            " :fixtureuser!fixtureuser@fixtureuser.tmi.twitch.tv PRIVMSG #pajlada :" + text.toUtf8();
        std::unique_ptr<Communi::IrcMessage> irc(Communi::IrcMessage::fromData(data, nullptr));
        ASSERT_NE(irc, nullptr);
        VectorMessageSink sink;
        IrcMessageHandler::parseMessageInto(irc.get(), sink, channel.get());
        ASSERT_EQ(sink.messages().size(), 1);
        const LayeredEmoteElement *layer = nullptr;
        for (const auto &item : sink.messages().front()->elements)
            if (const auto *candidate = dynamic_cast<const LayeredEmoteElement *>(item.get())) layer = candidate;
        ASSERT_NE(layer, nullptr) << text.toStdString();
        ASSERT_EQ(layer->getModifiers().size(), size_t(expected.size())) << text.toStdString();
        for (qsizetype i = 0; i < expected.size(); ++i)
            EXPECT_EQ(layer->getModifiers()[i]->name.string, expected[i]);
        EXPECT_EQ(layer->getEmotes().front().ptr->name.string, base);
    };
    for (const auto &spec : EFFECT_SPECS)
    {
        const auto name = spec.name.toString();
        for (const QString base : {QStringLiteral("7TVEmote"), QStringLiteral("BTTVEmote"), QStringLiteral("FFZEmote"), QStringLiteral("Kappa")})
        {
            const auto text = spec.source == BTTV ? name + " " + base : base + " " + name;
            parse(text, base, {name}, base == "Kappa");
        }
    }
    parse("w!  h! 7TVEmote ffzSpin ffzRainbow", "7TVEmote", {"w!", "h!", "ffzSpin", "ffzRainbow"}, false);
    parse("w!h!BTTVEmote ffzY", "BTTVEmote", {"w!", "h!", "ffzY"}, false);
}

TEST(IrcMessageHandler, NoctisModifierGeometryAndEveryPairRenders)
{
    using namespace emote_modifiers;
    MockApplication app(QString::fromUtf8(SETTINGS_DEFAULT));
    for (const auto &[size, expectedWidth] : std::array{
        std::pair{QSizeF(28,28), 56.0}, std::pair{QSizeF(56,28), 112.0},
        std::pair{QSizeF(84,28), 112.0}, std::pair{QSizeF(112,28), 112.0},
        std::pair{QSizeF(140,28), 140.0}})
    {
        EXPECT_EQ(layoutGeometry(size, BTTV_WIDE, true).size, QSizeF(expectedWidth, size.height()));
        EXPECT_EQ(layoutGeometry(size, BTTV_WIDE | WIDE, true).size, QSizeF(expectedWidth, size.height()));
        const auto rotated = layoutGeometry(size, BTTV_WIDE | ROTATE_LEFT, true);
        const auto oriented = QSizeF(size.height(), size.width());
        const auto fit = std::min(1.0, size.height() * 1.5 / size.width());
        EXPECT_NEAR(rotated.size.width(), oriented.width() * widthScale(BTTV_WIDE, oriented) * fit, 1e-8);
        EXPECT_NEAR(rotated.size.height(), oriented.height() * fit, 1e-8);
        EXPECT_LE(rotated.size.height(), size.height() * 1.5 + 1e-8);
        EXPECT_EQ(layoutGeometry(size, WIDE, true).size, QSizeF(expectedWidth, size.height()));
        EXPECT_EQ(layoutGeometry(size, ROTATE_LEFT | ROTATE_RIGHT, true).size, size);
        EXPECT_EQ(layoutGeometry(size, SPIN | SHAKE, false).size, size);
    }
    QPixmap source(28, 28);
    source.fill(QColor("#dea34a"));
    { QPainter painter(&source); painter.fillRect(0, 0, 9, 17, QColor("#2c78c9")); }
    const auto image = Image::fromPixmap(source);
    Emote emote;
    emote.name = EmoteName{"fixture"};
    emote.images = ImageSet{image};
    EmoteElement base(std::make_shared<const Emote>(std::move(emote)), MessageElementFlag::Emote);
    const auto frame = [&](QSizeF size, uint32_t flags) {
        LayeredImageLayoutElement element(base, {image}, {size}, size, flags, true);
        QImage canvas(qCeil(element.getRect().width()), qCeil(element.getRect().height()), QImage::Format_ARGB32_Premultiplied);
        canvas.fill(Qt::transparent);
        { QPainter painter(&canvas); element.paintModifierPreview(painter, 700); }
        return canvas;
    };
    const auto wide = frame({56, 28}, BTTV_WIDE);
    EXPECT_EQ(wide.size(), QSize(112, 28));
    EXPECT_GT(qAlpha(wide.pixel(1, 14)), 0);
    EXPECT_GT(qAlpha(wide.pixel(110, 14)), 0);
    EXPECT_EQ(frame({84, 28}, BTTV_WIDE).size(), QSize(112, 28));
    EXPECT_EQ(frame({112, 28}, BTTV_WIDE).size(), QSize(112, 28));
    // The rotated square must be wide on screen, not twice as tall.
    const auto rotatedWide = frame({28,28}, BTTV_WIDE | ROTATE_RIGHT);
    EXPECT_EQ(rotatedWide.size(), QSize(56,28));
    EXPECT_GT(qAlpha(rotatedWide.pixel(1,14)), 0);
    EXPECT_GT(qAlpha(rotatedWide.pixel(54,14)), 0);
    const auto veryWideRotated = frame({112,28}, BTTV_WIDE | ROTATE_LEFT);
    EXPECT_LE(veryWideRotated.height(), 42);
    EXPECT_GT(qAlpha(veryWideRotated.pixel(veryWideRotated.width()/2, 1)), 0);
    EXPECT_GT(qAlpha(veryWideRotated.pixel(veryWideRotated.width()/2, veryWideRotated.height()-2)), 0);
    const auto original = frame({28,28}, 0);
    const auto flippedX = frame({28,28}, FLIP_X);
    const auto flippedY = frame({28,28}, FLIP_Y);
    EXPECT_EQ(original.pixel(3, 3), flippedX.pixel(24, 3));
    EXPECT_EQ(original.pixel(3, 3), flippedY.pixel(3, 24));
    EXPECT_NE(original.pixel(3, 3), flippedX.pixel(3, 3));
    EXPECT_NE(original.pixel(3, 3), flippedY.pixel(3, 3));
    EXPECT_NE(original.pixel(3, 3), frame({28,28}, CURSED).pixel(3, 3));
    LayeredImageLayoutElement zeroSpace(base, {image}, {{28,28}}, {28,28}, ZERO_SPACE, true);
    EXPECT_TRUE(zeroSpace.removesPreviousSpace());
    for (size_t i = 0; i < EFFECT_SPECS.size(); ++i)
    {
        for (size_t j = i; j < EFFECT_SPECS.size(); ++j)
        {
            const auto flags = EFFECT_SPECS[i].flags | EFFECT_SPECS[j].flags;
            for (const auto dimensions : {QSizeF(28,28), QSizeF(112,28), QSizeF(14,28), QSizeF(42,14)})
            {
                for (const bool animate : {false,true})
                {
                    const auto geometry = layoutGeometry(dimensions, flags, animate);
                    EXPECT_GT(geometry.size.width(), 0);
                    EXPECT_LE(geometry.size.height(), dimensions.height()*1.5+1e-8);
                    EXPECT_GT(geometry.fit, 0);
                }
            }
            const QSizeF size(84, 28);
            LayeredImageLayoutElement element(base, {image}, {size}, size, flags, true);
            element.setPosition({8,8});
            const auto rect = element.getRect();
            ASSERT_GT(rect.width(), 0);
            ASSERT_GT(rect.height(), 0);
            EXPECT_LE(rect.height(), 42.0 + 1e-8);
            bool visibleDuringCycle = false;
            for (const unsigned long time : {0UL, 700UL, 1230UL})
            {
                QImage canvas(qCeil(rect.width())+16, qCeil(rect.height())+16, QImage::Format_ARGB32_Premultiplied);
                canvas.fill(Qt::transparent);
                { QPainter painter(&canvas); element.paintModifierPreview(painter, time); }
                for (int y = 0; y < canvas.height() && !visibleDuringCycle; ++y)
                    for (int x = 0; x < canvas.width(); ++x)
                        if (qAlpha(canvas.pixel(x,y)) != 0) { visibleDuringCycle = true; break; }
                // A modified emote must not cover the next chat element, even
                // while rotating, shaking or spinning with a wide base.
                EXPECT_EQ(qAlpha(canvas.pixel(2, 2)), 0);
                for (int x = 0; x < canvas.width(); ++x)
                { EXPECT_EQ(qAlpha(canvas.pixel(x, 2)), 0); EXPECT_EQ(qAlpha(canvas.pixel(x, canvas.height()-2)), 0); }
                for (int y = 0; y < canvas.height(); ++y)
                { EXPECT_EQ(qAlpha(canvas.pixel(2, y)), 0); EXPECT_EQ(qAlpha(canvas.pixel(canvas.width()-2, y)), 0); }
            }
            EXPECT_TRUE(visibleDuringCycle) << EFFECT_SPECS[i].name.toString().toStdString()
                                            << " + " << EFFECT_SPECS[j].name.toString().toStdString();
        }
    }
    auto animatedImage = Image::fromPixmap(source);
    QPixmap second(28, 28);
    second.fill(QColor("#3b7abf"));
    detail::assignFrames(animatedImage, {{source, 80}, {second, 80}});
    QCoreApplication::processEvents();
    ASSERT_TRUE(animatedImage->animated());
    const auto combined = BTTV_WIDE | FLIP_Y | BOUNCE | SPIN | PARTY | BTTV_SHAKE;
    LayeredImageLayoutElement animated(base, {animatedImage}, {{84,28}}, {84,28}, combined, true);
    QImage canvas(qCeil(animated.getRect().width()), qCeil(animated.getRect().height()), QImage::Format_ARGB32_Premultiplied);
    canvas.fill(Qt::transparent);
    { QPainter painter(&canvas); EXPECT_FALSE(animated.paintModifierPreview(painter, 1010).isEmpty()); }
    EXPECT_GT(qAlpha(canvas.pixel(canvas.width()/2, canvas.height()/2)), 0);
}

TEST(IrcMessageHandler, RaidBadgesAreDisabledAndWhisperCardsHaveNoModerationActions)
{
    MockApplication app(QString::fromUtf8(SETTINGS_DEFAULT));
    initializeHelix(&app.helix);
    auto channel = std::make_shared<TwitchChannel>("pajlada");
    channel->raidOrigins.remember("fixturechannel", "FixtureChannel", 1790452460000);
    auto parse = [&](QByteArray flag) {
        const QByteArray data = "@tmi-sent-ts=1790452460376;id=raid-fixture;"
            "room-id=11148817;user-id=730001;display-name=FixtureUser;"
            "badges=;badge-info=;flags=;user-type=;emotes=" + flag +
            " :fixtureuser!fixtureuser@fixtureuser.tmi.twitch.tv PRIVMSG #pajlada :fixture text";
        std::unique_ptr<Communi::IrcMessage> irc(Communi::IrcMessage::fromData(data, nullptr));
        VectorMessageSink sink;
        IrcMessageHandler::parseMessageInto(irc.get(), sink, channel.get());
        return sink.messages().front();
    };
    const auto raidCount = [](const Message &message) {
        return std::ranges::count_if(message.elements, [](const auto &el) {
            return dynamic_cast<const RaidOriginElement *>(el.get()) != nullptr;
        });
    };
    EXPECT_EQ(raidCount(*parse(";is_raider=0")), 0);
    EXPECT_EQ(raidCount(*parse({})), 0);
    const auto marked = parse(";is_raider=1");
    EXPECT_EQ(raidCount(*marked), 0);

    Message whisper;
    whisper.elements.push_back(std::make_unique<TwitchModerationElement>(true, false, false));
    MessageBuilder::makeWhisperCard(whisper, "Whisper", "fixtureuser");
    EXPECT_TRUE(whisper.flags.has(MessageFlag::Whisper));
    EXPECT_TRUE(std::ranges::none_of(whisper.elements, [](const auto &el) {
        return dynamic_cast<const TwitchModerationElement *>(el.get()) != nullptr;
    }));
}

TEST(IrcMessageHandler, DropsProgressSuppressedOnlyInServiceText)
{
    MockApplication app(QString::fromUtf8(SETTINGS_DEFAULT));
    initializeHelix(&app.helix);
    auto channel = std::make_shared<TwitchChannel>("pajlada");
    auto count = [&](const QByteArray &line) {
        std::unique_ptr<Communi::IrcMessage> msg(Communi::IrcMessage::fromData(line, nullptr));
        VectorMessageSink sink({}, MessageFlag::RecentMessage);
        IrcMessageHandler::parseMessageInto(msg.get(), sink, channel.get());
        return sink.messages().size();
    };
    EXPECT_EQ(count(R"(@msg-id=fixture;system-msg=Twitch's\sgift\sgave\sdrops\sprogress\sto\s12\susers! :tmi.twitch.tv USERNOTICE #pajlada)"), 0);
    EXPECT_EQ(count(R"(@historical=1;msg-id=fixture;system-msg=Gifter's\sgift\sgave\sDrops\sprogress\sto\s1\suser! :tmi.twitch.tv USERNOTICE #pajlada)"), 0);
    EXPECT_EQ(count(":tmi.twitch.tv NOTICE #pajlada :Gifter's gift gave drops progress to 100 users!"), 0);
    EXPECT_EQ(count(R"(@msg-id=subgift;system-msg=Gifter\sgifted\sa\ssub! :tmi.twitch.tv USERNOTICE #pajlada)"), 1);
    EXPECT_EQ(count("@id=test;user-id=123;display-name=Test :test!test@test.tmi.twitch.tv PRIVMSG #pajlada :Twitch's gift gave drops progress to 12 users!"), 1);
    EXPECT_EQ(count(R"(@msg-id=fixture;system-msg=Opened\sa\schest\sand\sgot\s1\semote(s)! :tmi.twitch.tv USERNOTICE #pajlada)"), 0);
    EXPECT_EQ(count(R"(@historical=1;msg-id=fixture;system-msg=Opened\sa\schest\sand\sgot\s12\semote(s)! :tmi.twitch.tv USERNOTICE #pajlada)"), 0);
    EXPECT_EQ(count(":tmi.twitch.tv NOTICE #pajlada :Opened a chest and got 1 emote(s)!"), 0);
    EXPECT_EQ(count(":tmi.twitch.tv NOTICE #pajlada :Opened a chest and got 1 emote!"), 0);
    EXPECT_EQ(count(":tmi.twitch.tv NOTICE #pajlada :Opened a chest and got 3 emotes!"), 0);
    EXPECT_EQ(count(":tmi.twitch.tv NOTICE #pajlada :Opened a chest and got 3 emotes! More info"), 1);
    EXPECT_EQ(count("@id=chest;user-id=123;display-name=Test :test!test@test.tmi.twitch.tv PRIVMSG #pajlada :Opened a chest and got 1 emote(s)!"), 1);
}

TEST(IrcMessageHandler, SevenTVBadgeReplacementInHistory)
{
    MockApplication app(QString::fromUtf8(SETTINGS_DEFAULT));
    initializeHelix(&app.helix);
    auto channel = std::make_shared<TwitchChannel>("pajlada");
    using F = MessageElementFlag;
    const auto add = [](MessageBuilder &builder, const QString &name, F flag) {
        auto emote = std::make_shared<Emote>(Emote{.name = EmoteName{name}});
        builder.emplace<BadgeElement>(emote, flag);
        if (flag != F::BadgeSubscription)
            builder->externalBadges.append(name);
    };
    MessageBuilder old;
    old->userID = "730001";
    add(old, "sub", F::BadgeSubscription);
    add(old, "7tv:A", F::BadgeSevenTV);
    add(old, "7tv:B", F::BadgeSevenTV);
    add(old, "other", F::BadgeChatterino);
    old.emplace<TextElement>("fixture", F::Username);
    const auto original = old.release();
    const auto refresh = [&](const MessagePtr &msg, const QString &name) {
        MessageBuilder current;
        if (!name.isEmpty())
            add(current, name, F::BadgeSevenTV);
        return MessageBuilder::refreshHistoryBadges(*msg, channel.get(), current.release());
    };
    const auto visible = [](const MessagePtr &msg) {
        QStringList result;
        for (const auto &element : msg->elements)
            if (const auto *el = dynamic_cast<const BadgeElement *>(element.get()))
                result.append(el->getEmote()->name.string);
        return result;
    };
    const auto replaced = refresh(original, "7tv:C");
    ASSERT_TRUE(replaced);
    const auto names = visible(replaced);
    EXPECT_EQ(names.size(), 3);
    EXPECT_TRUE(names.contains("sub") && names.contains("7tv:C") && names.contains("other"));
    EXPECT_FALSE(replaced->externalBadges.contains("7tv:A"));
    EXPECT_FALSE(replaced->externalBadges.contains("7tv:B"));
    EXPECT_TRUE(replaced->externalBadges.contains("7tv:C"));
    EXPECT_FALSE(refresh(replaced, "7tv:C"));
    EXPECT_FALSE(MessageBuilder::refreshHistoryBadges(*replaced, channel.get(), {}));
    const auto again = refresh(replaced, "7tv:D");
    ASSERT_TRUE(again);
    EXPECT_EQ(visible(again).size(), 3);
    EXPECT_TRUE(visible(again).contains("7tv:D"));
    const auto cleared = refresh(again, {});
    ASSERT_TRUE(cleared);
    EXPECT_EQ(visible(cleared), (QStringList{"sub", "other"}));
    EXPECT_EQ(cleared->externalBadges, QStringList{"other"});
    EXPECT_FALSE(refresh(cleared, {}));
}

TEST(IrcMessageHandler, MissingBadgeUsesSameArtworkInPickerAndChat)
{
    MockApplication app(QString::fromUtf8(SETTINGS_DEFAULT));
    initializeHelix(&app.helix);
    auto channel = std::make_shared<TwitchChannel>("pajlada");
    const auto find = [](const MessagePtr &msg) -> EmotePtr {
        for (const auto &el : msg->elements)
        {
            const auto *badge = dynamic_cast<const BadgeElement *>(el.get());
            if (badge && badge->twitchBadgeSlug() == QStringLiteral("special"))
                return badge->getEmote();
        }
        return {};
    };
    const GqlBadge item{.setID = "special", .version = "3", .title = "Flower",
                        .image1x = "https://example.invalid/18",
                        .image2x = "https://example.invalid/36",
                        .image4x = "https://example.invalid/72"};
    const auto preview = MessageBuilder::makeSelfBadgePreviewMessage(
        channel.get(), "730001", "fixtureuser", "FixtureUser", std::nullopt,
        {TwitchBadge("special", "3")},
        {{"special", "3", item.title, item.image1x, item.image2x, item.image4x},
         {"special", "4", "Other", "https://example.invalid/wrong", {}, {}}});
    const auto icon = find(preview);
    ASSERT_TRUE(icon);
    EXPECT_EQ(icon->images.getImage1()->url().string, item.image1x);
    EXPECT_EQ(icon->images.getImage1()->width(), 18);
    EXPECT_EQ(icon->images.getImage2()->width(), 18);
    EXPECT_EQ(icon->images.getImage3()->width(), 18);
    auto parse = [&](QByteArray tags) {
        const QByteArray data = "@tmi-sent-ts=1790452460376;id=chat-art;"
            "room-id=11148817;user-id=730001;display-name=FixtureUser;"
            "badges=" + tags + ";badge-info=;flags=;user-type=;emotes="
            " :fixtureuser!fixtureuser@fixtureuser.tmi.twitch.tv PRIVMSG #pajlada :fixture";
        std::unique_ptr<Communi::IrcMessage> irc(Communi::IrcMessage::fromData(data, nullptr));
        return MessageBuilder::makeIrcMessage(channel.get(), irc.get(), {}, "fixture", 0).first;
    };
    const auto early = parse("special/3");
    ASSERT_FALSE(find(early));
    ASSERT_EQ(early->twitchBadges.size(), 1);
    supplementChatBadges(*channel, {item});
    const auto live = find(parse("special/3"));
    ASSERT_TRUE(live);
    EXPECT_EQ(live->images.getImage1(), icon->images.getImage1());
    EXPECT_FALSE(find(parse("special/4")));
    EXPECT_FALSE(find(parse("")));
    auto other = std::make_shared<TwitchChannel>("other");
    EXPECT_FALSE(other->twitchBadge("special", "3"));
    auto highOnly = item;
    highOnly.image1x.clear();
    highOnly.image2x.clear();
    supplementChatBadges(*other, {highOnly});
    auto high = other->twitchBadge("special", "3");
    ASSERT_TRUE(high);
    EXPECT_EQ((*high)->images.getImage1()->width(), 18);
    EXPECT_EQ((*high)->images.getImage1()->url().string, item.image4x);
    MessageBuilder external;
    auto restored = MessageBuilder::refreshHistoryBadges(*early, channel.get(), external.release());
    ASSERT_TRUE(restored);
    EXPECT_TRUE(find(restored));
}

TEST(IrcMessageHandler, RaidNoticeFromHistoryDoesNotGiveAnyoneABadge)
{
    MockApplication app(QString::fromUtf8(SETTINGS_DEFAULT));
    initializeHelix(&app.helix);
    auto channel = std::make_shared<TwitchChannel>("pajlada");
    const QByteArray notice = "@badges=;login=fixturechannel;msg-param-displayName=FixtureChannel;"
        "tmi-sent-ts=1790452460000;room-id=11148817;user-id=730001;"
        "display-name=FixtureChannel;historical=1;msg-id=raid;id=raid-historical;"
        "msg-param-login=fixturechannel;msg-param-viewerCount=20;"
        "system-msg=Raid :tmi.twitch.tv USERNOTICE #pajlada";
    std::unique_ptr<Communi::IrcMessage> irc(Communi::IrcMessage::fromData(notice, nullptr));
    VectorMessageSink history({}, MessageFlag::RecentMessage);
    IrcMessageHandler::parseMessageInto(irc.get(), history, channel.get());
    ASSERT_FALSE(history.messages().empty());
    auto parse = [&](QByteArray id, QByteArray flag) {
        const QByteArray data = "@tmi-sent-ts=1790452460376;id=raid-message;"
            "room-id=11148817;user-id=" + id + ";display-name=FixtureUser;"
            "badges=;badge-info=;flags=;user-type=;emotes=" + flag +
            " :fixtureuser!fixtureuser@fixtureuser.tmi.twitch.tv PRIVMSG #pajlada :fixture text";
        std::unique_ptr<Communi::IrcMessage> message(Communi::IrcMessage::fromData(data, nullptr));
        auto [parsed, alert] = MessageBuilder::makeIrcMessage(channel.get(), message.get(), {}, "fixture text", 0);
        return std::ranges::count_if(parsed->elements, [](const auto &el) {
            return dynamic_cast<const RaidOriginElement *>(el.get()) != nullptr;
        });
    };
    EXPECT_EQ(parse("730001", {}), 0);
    EXPECT_EQ(parse("730002", {}), 0);
    EXPECT_EQ(parse("730002", ";is-raider=1"), 0);
    EXPECT_EQ(parse("730001", ";is-raider=0"), 0);
}


TEST(IrcMessageHandler, ReplyThreadRestoresMissingParentsOnce)
{
    auto make = [](const QString &id, int seconds, MessagePtr parent = {}) {
        auto msg = std::make_shared<Message>();
        msg->id = id;
        msg->messageText = "same";
        msg->serverReceivedTime = QDateTime::fromSecsSinceEpoch(seconds);
        msg->replyParent = parent;
        return msg;
    };
    auto root = make("root", 1);
    auto thread = std::make_shared<MessageThread>(root);
    auto first = make("first", 2, root);
    auto middle = make("middle", 3, first);
    auto last = make("last", 4, middle);
    first->replyThread = last->replyThread = thread;
    thread->addToThread(MessagePtr(first));
    thread->addToThread(MessagePtr(last));
    auto other = make("unrelated", 5);
    auto copy = make("first", 2, root);
    copy->replyThread = std::make_shared<MessageThread>(make("root", 1));
    ReplyThreadHistory history(*thread);
    const auto rows = history.initial(*thread, {root, copy, other, last});
    EXPECT_EQ(rows, (std::vector<MessagePtr>{root, copy, middle, last}));
    EXPECT_TRUE(history.incoming(first).empty());
    EXPECT_TRUE(history.incoming(middle).empty());
    EXPECT_TRUE(history.incoming(other).empty());
    auto next = make("next", 6, last);
    next->replyThread = copy->replyThread;
    EXPECT_EQ(history.incoming(next), (std::vector<MessagePtr>{next}));
    EXPECT_TRUE(history.incoming(make("next", 6, last)).empty());
    auto missing = make("missing", 7, next);
    auto child = make("child", 8, missing);
    child->replyThread = thread;
    EXPECT_EQ(history.incoming(child), (std::vector<MessagePtr>{missing, child}));
    EXPECT_TRUE(history.incoming(missing).empty());
    auto local = make("", 9, root);
    EXPECT_EQ(history.incoming(local).size(), 1U);
    EXPECT_TRUE(history.incoming(local).empty());
    EXPECT_EQ(history.incoming(make("", 10, root)).size(), 1U);
}

#if __has_include("providers/twitch/AutoReplyMessage.hpp")
TEST(IrcMessageHandler, AutoReplyExplicitAuthorGetsOneMention)
{
    using autoreply::hasAuthorMention;
    EXPECT_TRUE(hasAuthorMention("the_joskiy", u"@the_joskiy Night Concierge"));
    EXPECT_TRUE(hasAuthorMention("MyNick", u" @mynick, hello"));
    EXPECT_TRUE(hasAuthorMention("MyNick", u"@MyNick"));
    EXPECT_FALSE(hasAuthorMention("MyNick", u"@MyNick_2"));
    EXPECT_FALSE(hasAuthorMention("MyNick", u"@MyNick2"));
    EXPECT_FALSE(hasAuthorMention("MyNick", u"hello @MyNick"));
    EXPECT_FALSE(hasAuthorMention("MyNick", u"Night Concierge"));
    EXPECT_FALSE(hasAuthorMention("MyNick", u""));
}
#endif

TEST(IrcMessageHandler, ReplyButtonTargetsMessageInsideAnExistingThread)
{
    MockApplication app(QString::fromUtf8(SETTINGS_DEFAULT));
    initializeHelix(&app.helix);
    auto channel = std::make_shared<TwitchChannel>("pajlada");
    auto root = std::make_shared<Message>();
    root->id = "thread-root";
    root->loginName = "thread_owner";
    auto thread = std::make_shared<MessageThread>(root);
    const QByteArray data =
        "@id=fixture-reply;user-id=730002;display-name=FixtureUser;"
        "emotes=;reply-parent-msg-id=thread-root;reply-parent-user-login=thread_owner;"
        "reply-parent-display-name=ThreadOwner;reply-parent-msg-body=Original "
        ":fixtureuser!fixtureuser@fixtureuser.tmi.twitch.tv PRIVMSG #pajlada :response";
    std::unique_ptr<Communi::IrcMessage> irc(Communi::IrcMessage::fromData(data, nullptr));
    const auto [message, alert] = MessageBuilder::makeIrcMessage(
        channel.get(), irc.get(), {}, "response", 0, thread);
    ASSERT_EQ(message->replyThread, thread);

    bool hasReplyButton = false;
    bool hasThreadPreview = false;
    for (const auto &element : message->elements)
    {
        const auto link = element->getLink();
        if (element->getFlags().has(MessageElementFlag::ReplyButton))
        {
            hasReplyButton = true;
            EXPECT_EQ(link.type, Link::ReplyToMessage);
            EXPECT_EQ(link.value, message->id);
        }
        if (element->getFlags().has(MessageElementFlag::RepliedMessage) &&
            link.type == Link::ViewThread)
        {
            hasThreadPreview = true;
            EXPECT_EQ(link.value, root->id);
        }
    }
    EXPECT_TRUE(hasReplyButton);
    EXPECT_TRUE(hasThreadPreview);
}

TEST(IrcMessageHandler, DirectReplyNotificationsUseImmediateParentNotThreadRoot)
{
    MockApplication app(QString::fromUtf8(R"({"highlighting":{"thread":{"directReplySoundOnly":true,"enableSound":true,"enableTaskbarFlashing":true}}})"));
    initializeHelix(&app.helix);
    auto &accounts = app.getAccounts()->twitch;
    accounts.accounts.append(std::make_shared<TwitchAccount>("fixture_account", "", "", "730001"));
    accounts.load();
    accounts.currentUsername = "fixture_account";
    ASSERT_EQ(accounts.getCurrent()->getUserId(), "730001");
    ASSERT_TRUE(getSettings()->enableDirectReplySound.getValue());
    auto channel = std::make_shared<TwitchChannel>("pajlada");
    auto root = std::make_shared<Message>();
    root->id = "root-id";
    root->userID = "730001";
    root->loginName = "fixture_account";
    root->displayName = "Fixture_Account";
    root->messageText = "root";
    auto thread = std::make_shared<MessageThread>(root);
    thread->markSubscribed();
    auto parse = [&](QByteArray parent, QByteArray sender, QByteArray extra,
                     std::shared_ptr<MessageThread> replyThread) {
        const QByteArray data = "@tmi-sent-ts=1790452460376;id=fixture-reply;"
            "room-id=11148817;user-id=" + sender + ";display-name=FixtureUser;"
            "badges=;badge-info=;flags=;user-type=;emotes=;"
            "reply-parent-msg-id=parent-id;reply-parent-user-id=" + parent +
            ";reply-thread-parent-msg-id=root-id;reply-thread-parent-user-login=fixture_account" + extra +
            " :fixtureuser!fixtureuser@fixtureuser.tmi.twitch.tv PRIVMSG #pajlada :fixture text";
        std::unique_ptr<Communi::IrcMessage> message(Communi::IrcMessage::fromData(data, nullptr));
        return MessageBuilder::makeIrcMessage(channel.get(), message.get(), {},
            extra == ";mention=1" ? "@fixture_account hello" : "fixture text", 0, replyThread);
    };
    const auto [direct, directAlert] = parse("730001", "730002", {}, thread);
    EXPECT_TRUE(directAlert.playSound);
    EXPECT_TRUE(directAlert.windowAlert);
    const auto [other, otherAlert] = parse("730002", "730003", {}, thread);
    EXPECT_TRUE(other->flags.has(MessageFlag::SubscribedThread));
    EXPECT_TRUE(other->flags.has(MessageFlag::ShowInMentions));
    EXPECT_TRUE(other->flags.has(MessageFlag::DoNotTriggerNotification));
    EXPECT_FALSE(direct->flags.has(MessageFlag::DoNotTriggerNotification));
    EXPECT_TRUE(parse("730001", "730002", ";historical=1", thread).first->flags.has(
        MessageFlag::DoNotTriggerNotification));
    EXPECT_TRUE(other->flags.has(MessageFlag::Highlighted));
    const auto mention = parse("730002", "730003", ";mention=1", thread).first;
    EXPECT_TRUE(mention->flags.has(MessageFlag::ShowInMentions));
    EXPECT_FALSE(mention->flags.has(MessageFlag::DoNotTriggerNotification));
    EXPECT_FALSE(otherAlert.playSound);
    EXPECT_FALSE(otherAlert.windowAlert);
    const auto unloadedThread = parse("730001", "730002", {}, {}).second;
    EXPECT_TRUE(unloadedThread.playSound);
    EXPECT_TRUE(unloadedThread.windowAlert);
    const auto selfReply = parse("730001", "730001", {}, {}).second;
    EXPECT_FALSE(selfReply.playSound);
    EXPECT_FALSE(selfReply.windowAlert);
    const auto historical = parse("730001", "730002", ";historical=1", thread).second;
    EXPECT_FALSE(historical.playSound);
    EXPECT_FALSE(historical.windowAlert);
    const auto unknownParent = parse("", "730002", {}, thread).second;
    EXPECT_FALSE(unknownParent.playSound);
    EXPECT_FALSE(unknownParent.windowAlert);
    getSettings()->enableThreadHighlightTaskbar = false;
    const auto soundOnly = parse("730001", "730002", {}, thread).second;
    EXPECT_TRUE(soundOnly.playSound);
    EXPECT_FALSE(soundOnly.windowAlert);
    getSettings()->enableThreadHighlightTaskbar = true;
    getSettings()->enableThreadHighlight = false;
    EXPECT_TRUE(parse("730001", "730002", {}, thread).second.playSound);
    EXPECT_FALSE(parse("730001", "730002", {}, thread).second.windowAlert);
    EXPECT_FALSE(parse("730002", "730003", {}, thread).second.playSound);
    getSettings()->enableThreadHighlight = true;
    getSettings()->enableDirectReplySound = false;
    EXPECT_FALSE(parse("730002", "730003", {}, thread).first->flags.has(
        MessageFlag::DoNotTriggerNotification));
    EXPECT_TRUE(parse("730002", "730003", {}, thread).second.playSound);
    EXPECT_TRUE(parse("730002", "730003", {}, thread).second.windowAlert);
    const auto alertOnly = parse("730001", "730002", {}, {}).second;
    EXPECT_FALSE(alertOnly.playSound);
    EXPECT_TRUE(alertOnly.windowAlert);
}

TEST(IrcMessageHandler, SeparateSimilarMessagesRemainVisibleForAllRoles)
{
    MockApplication app(QString::fromUtf8(SETTINGS_DEFAULT));
    initializeHelix(&app.helix);
    app.settings.similarityEnabled = true;
    app.settings.hideSimilar = true; // legacy saved setting must not hide chat
    app.settings.colorSimilarDisabled = true;
    app.settings.hideModerated = true;
    auto channel = std::make_shared<TwitchChannel>("pajlada");
    for (const bool moderator : {false,true})
    {
        VectorMessageSink sink;
        for (int i=0; i<2; ++i)
        {
            const QByteArray data = "@tmi-sent-ts=1790452460376;id=fixture-repeat-" +
                QByteArray::number(i) + ";room-id=11148817;user-id=730001;display-name=FixtureUser;"
                "badge-info=;flags=;user-type=;emotes=;badges=" +
                (moderator ? QByteArray("moderator/1;mod=1") : QByteArray(";mod=0")) +
                " :fixtureuser!fixtureuser@fixtureuser.tmi.twitch.tv PRIVMSG #pajlada :fixture text";
            std::unique_ptr<Communi::IrcMessage> irc(Communi::IrcMessage::fromData(data,nullptr));
            ASSERT_NE(irc,nullptr);
            IrcMessageHandler::parseMessageInto(irc.get(),sink,channel.get());
        }
        ASSERT_EQ(sink.messages().size(),2u);
        EXPECT_NE(sink.messages()[0]->id,sink.messages()[1]->id);
        EXPECT_TRUE(sink.messages()[1]->flags.has(MessageFlag::Similar));
        for (const auto &message : sink.messages())
            EXPECT_FALSE(message->flags.has(MessageFlag::Disabled));
    }
}

TEST(IrcMessageHandler, ImportedSelectionAndOwnJoinIgnoreLoginCaseAndOuterSpaces)
{
    MockApplication app(QString::fromUtf8(SETTINGS_DEFAULT));
    initializeHelix(&app.helix);
    auto &accounts = app.getAccounts()->twitch;
    accounts.accounts.append(
        std::make_shared<TwitchAccount>("Fixture_User", "", "", "95000001"));
    accounts.load();
    accounts.currentUsername = " fixture_user ";
    ASSERT_EQ(accounts.getCurrent()->getUserId(), "95000001");
    app.settings.twitchReadConnectionMode = QStringLiteral("authenticated");
    auto channel = std::make_shared<TwitchChannel>("testroom");
    app.twitch.mockChannels.emplace("testroom", channel);
    int joined = 0;
    pajlada::Signals::ScopedConnection connection(
        channel->joined.connect([&] { ++joined; }));
    for (const auto *line : {":fixture_user!user@test JOIN #testroom",
                             ":other!user@test JOIN #testroom"})
    {
        std::unique_ptr<Communi::IrcMessage> irc(
            Communi::IrcMessage::fromData(line, nullptr));
        ASSERT_TRUE(irc);
        IrcMessageHandler::instance().handleJoinMessage(irc.get());
        EXPECT_EQ(joined, 1);
    }
}

TEST(IrcMessageHandler, RecentMessagesDoNotUpdateCurrentUserState)
{
    MockApplication app(QString::fromUtf8(SETTINGS_DEFAULT));
    initializeHelix(&app.helix);
    auto &accounts = app.getAccounts()->twitch;
    accounts.accounts.append(
        std::make_shared<TwitchAccount>("forsenwiki", "", "", "405330073"));
    accounts.load();
    accounts.currentUsername = "forsenwiki";
    ASSERT_EQ(accounts.getCurrent()->getUserId(), "405330073");

    auto channel = std::make_shared<TwitchChannel>("pajlada");
    ASSERT_FALSE(channel->isVip());
    const QByteArray data =
        "@tmi-sent-ts=1790452460376;id=863f60c5-3de6-4ecf-b2ff-20cdd85c12e9;"
        "room-id=11148817;user-id=405330073;display-name=forsenWiki;"
        "badges=vip/1;badge-info=;flags=;user-type=;emotes= "
        ":forsenwiki!forsenwiki@forsenwiki.tmi.twitch.tv "
        "PRIVMSG #pajlada :peepoZ";

    // A message that isn't from a live sink does not set vip status
    auto *historyMessage = Communi::IrcMessage::fromData(data, nullptr);
    ASSERT_NE(historyMessage, nullptr);
    VectorMessageSink historySink({}, MessageFlag::RecentMessage);
    IrcMessageHandler::parseMessageInto(historyMessage, historySink,
                                        channel.get());
    delete historyMessage;
    ASSERT_EQ(historySink.messages().size(), 1);
    EXPECT_FALSE(channel->isVip());

    // The same message parsed from a live sink sets vip status
    auto *liveMessage = Communi::IrcMessage::fromData(data, nullptr);
    ASSERT_NE(liveMessage, nullptr);
    VectorMessageSink liveSink(channel->sinkTraits());
    IrcMessageHandler::parseMessageInto(liveMessage, liveSink, channel.get());
    delete liveMessage;
    ASSERT_EQ(liveSink.messages().size(), 1);
    EXPECT_TRUE(channel->isVip());
}

#if defined(CHATTERINO_HAVE_PLUGINS) && defined(NOCTIS_WITH_AUTOMATION)
TEST(IrcMessageHandler, ModerationWorkspaceRequiresActiveModsGrantAndChannelRole)
{
    struct LiveControllerFixture final : ITwitchLiveController {
        void add(const std::shared_ptr<TwitchChannel> &) override {}
    };
    struct WorkspaceApplication final : MockApplication {
        using MockApplication::MockApplication;
        ITwitchLiveController *getTwitchLiveController() override
        {
            return &liveController;
        }
        LiveControllerFixture liveController;
    };
    WorkspaceApplication app(QString::fromUtf8(SETTINGS_DEFAULT));
    initializeHelix(&app.helix);
    app.settings.enablePinnedMessages = false;
    auto &accounts = app.accounts.twitch;
    accounts.accounts.append(
        std::make_shared<TwitchAccount>("workspacefixture", "", "", "730501"));
    accounts.accounts.append(
        std::make_shared<TwitchAccount>("otherfixture", "", "", "730502"));
    accounts.load();
    accounts.currentUsername = "workspacefixture";
    ASSERT_EQ(accounts.getCurrent()->getUserId(), "730501");

    auto channel = std::make_shared<TwitchChannel>("testroom");
    TwitchChannelTestAccess::setRoomId(*channel, "730503");
    TwitchChannelTestAccess::setMod(*channel, true);
    auto module = std::unique_ptr<ModeratorAutoReplies>(&ModeratorAutoReplies::instance());
    QWidget parent;
    const auto windows = [&] {
        return parent.findChildren<QDialog *>("NoctisModerationWorkspaceDialog",
                                              Qt::FindDirectChildrenOnly);
    };
    EXPECT_FALSE(canOpenModerationWorkspace(*channel));
    showModerationWorkspaceDialog(&parent, channel);
    EXPECT_TRUE(windows().isEmpty());

    moderator::Policy policy;
    policy.revision = 1;
    policy.version = "1.0.0";
    policy.expires = QDateTime::currentDateTimeUtc().addDays(1);
    policy.openAccess = true;
    policy.source = "noctis-native-v1";
    auto configure = [&](const QString &account, const QStringList &rooms) {
        ModeratorAutoRepliesTestAccess::configure(*module, policy, account, rooms, "testroom");
    };
    configure("730501", {"otherroom"});
    EXPECT_FALSE(canOpenModerationWorkspace(*channel));
    configure("730502", {"testroom"});
    EXPECT_FALSE(module->hasChannelAccess());
    EXPECT_FALSE(canOpenModerationWorkspace(*channel));
    configure("730501", {"testroom"});
    TwitchChannelTestAccess::setMod(*channel, false);
    EXPECT_FALSE(canOpenModerationWorkspace(*channel));
    TwitchChannelTestAccess::setMod(*channel, true);
    ASSERT_TRUE(canOpenModerationWorkspace(*channel));

    showModerationWorkspaceDialog(&parent, channel);
    ASSERT_EQ(windows().size(), 1);
    EXPECT_TRUE(windows().front()->isVisible());
    EXPECT_EQ(windows().front()->windowTitle(), uiText("Moderation workspace"));
    showModerationWorkspaceDialog(&parent, channel);
    EXPECT_EQ(windows().size(), 1);

    // Revoke synchronously before the queued journal request can run.
    const QPointer<QDialog> revoked(windows().front());
    ModeratorAutoRepliesTestAccess::setAccess(*module, true, false, {"730501"});
    EXPECT_FALSE(module->hasChannelAccess());
    EXPECT_FALSE(canOpenModerationWorkspace(*channel));
    EXPECT_FALSE(revoked && revoked->isVisible());
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    EXPECT_TRUE(windows().isEmpty());

    ModeratorAutoRepliesTestAccess::setAccess(*module, true);
    EXPECT_TRUE(module->hasChannelAccess());
    showModerationWorkspaceDialog(&parent, channel, "730504", "viewer");
    ASSERT_EQ(windows().size(), 1);
    const QPointer<QDialog> oldAccount(windows().front());
    EXPECT_EQ(oldAccount->property("moderationWorkspaceTarget").toString(), "730504");
    accounts.currentUsername = "otherfixture";
    EXPECT_FALSE(canOpenModerationWorkspace(*channel));
    configure("730502", {"testroom"});
    TwitchChannelTestAccess::setMod(*channel, true);
    EXPECT_TRUE(canOpenModerationWorkspace(*channel));
    EXPECT_FALSE(oldAccount && oldAccount->isVisible());
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    EXPECT_TRUE(windows().isEmpty());
}

TEST(IrcMessageHandler, ModeratorRepeatCommandDispatchesTwentyAndStopsOnRoleLoss)
{
    MockApplication app(QString::fromUtf8(SETTINGS_DEFAULT));
    initializeHelix(&app.helix);
    app.settings.enablePinnedMessages = false;
    auto &accounts = app.accounts.twitch;
    accounts.accounts.append(
        std::make_shared<TwitchAccount>("fixturemod", "", "", "730601"));
    accounts.load();
    accounts.currentUsername = "fixturemod";
    ASSERT_EQ(accounts.getCurrent()->getUserId(), "730601");

    auto channel = std::make_shared<TwitchChannel>("repeattest");
    TwitchChannelTestAccess::setRoomId(*channel, "730602");
    TwitchChannelTestAccess::setMod(*channel, true);
    auto module = std::unique_ptr<ModeratorAutoReplies>(&ModeratorAutoReplies::instance());
    moderator::Policy policy;
    policy.revision = 1;
    policy.version = "1.0.0";
    policy.expires = QDateTime::currentDateTimeUtc().addDays(1);
    policy.openAccess = true;
    policy.source = "noctis-native-v1";
    ModeratorAutoRepliesTestAccess::configure(*module, policy, "730601",
                                              {"repeattest"}, "repeattest");

    const QJsonObject command{{"channel", "repeattest"}, {"triggers", QJsonArray{"!tg", "!тг"}},
        {"reply", "fixture answer"}, {"repeatCommand", true}};
    QFile rules(QDir(app.getPaths().settingsDirectory).filePath("moderator-auto-replies-730601.json"));
    ASSERT_TRUE(rules.open(QIODevice::WriteOnly));
    ASSERT_GT(rules.write(QJsonDocument(QJsonObject{{"enabled", true},
        {"rules", QJsonArray{command}}}).toJson()), 0);
    rules.close();
    ModeratorAutoRepliesTestAccess::reloadRules(*module);
    ASSERT_TRUE(module->canAutomoderate(*channel));

    int sends = 0;
    bool loseRole = false;
    QEventLoop firstBatch;
    pajlada::Signals::ScopedConnection connection(channel->sendMessageSignal.connect(
        [&](const QString &text, bool &sent) {
            EXPECT_EQ(repeatcommand::privilegedSpacing(channel.get()), repeatcommand::CommandSpacingMs);
            EXPECT_EQ(checkedAutomaticText(text), "fixture answer");
            sent = true;
            if (++sends == 20)
                firstBatch.quit();
            if (loseRole)
                TwitchChannelTestAccess::setMod(*channel, false);
        }));
    const auto incoming = [&](const QByteArray &id, int count, bool automatic = false) {
        const auto text = QStringLiteral("!tg %1").arg(count);
        const auto data = "@id=" + id + ";tmi-sent-ts=1790452460376;room-id=730602;"
            "user-id=730601;display-name=fixturemod;badges=moderator/1;"
            "badge-info=;flags=;user-type=mod;mod=1;emotes= :fixturemod!fixturemod@fixturemod.tmi.twitch.tv "
            "PRIVMSG #repeattest :" + (automatic ? automationorigin::mark(text) : text).toUtf8();
        std::unique_ptr<Communi::IrcMessage> message(Communi::IrcMessage::fromData(data, nullptr));
        auto *priv = dynamic_cast<Communi::IrcPrivateMessage *>(message.get());
        ASSERT_NE(priv, nullptr);
        VectorMessageSink sink(channel->sinkTraits());
        IrcMessageHandler::parsePrivMessageInto(priv, sink, channel.get(), true);
    };
    incoming("repeat-oversize", 21);
    incoming("repeat-automatic", 2, true);
    incoming("repeat-max", 20);
    incoming("repeat-while-active", 1);
    EXPECT_EQ(sends, 0); // The triggering message consumes the first send slot.
    QTimer::singleShot(5000, &firstBatch, &QEventLoop::quit);
    firstBatch.exec();
    EXPECT_EQ(repeatcommand::privilegedSpacing(channel.get()), repeatcommand::PrivilegedSendSpacingMs);
    ASSERT_EQ(sends, 20);

    loseRole = true;
    incoming("repeat-max", 20); // Replaying the same message cannot start another series.
    incoming("repeat-role-loss", 5);
    QEventLoop drain;
    QTimer::singleShot(400, &drain, &QEventLoop::quit);
    drain.exec();
    EXPECT_EQ(sends, 21);
    EXPECT_FALSE(module->canAutomoderate(*channel));

    loseRole = false;
    using Result = repeatcommand::InputResult;
    bool open = true;
    const auto local = [&](const QString &text) {
        return repeatcommand::dispatchInput(*channel, text, [&open] { return open; });
    };
    EXPECT_EQ(local("!other 5"), Result::Unmatched);
    EXPECT_EQ(local("!tg 5"), Result::Unavailable);
    TwitchChannelTestAccess::setMod(*channel, true);
    EXPECT_EQ(local("!tg"), Result::InvalidCount);
    EXPECT_EQ(local("!tg 0"), Result::InvalidCount);
    EXPECT_EQ(local("!tg 21"), Result::InvalidCount);
    EXPECT_EQ(local("!tg 3 extra"), Result::InvalidCount);
    const int before = sends;
    ASSERT_EQ(local("!Тг  5"), Result::Handled);
    EXPECT_EQ(local("!tg 1"), Result::Busy);
    EXPECT_EQ(sends, before);
    QEventLoop localBatch;
    QTimer::singleShot(600, &localBatch, &QEventLoop::quit);
    localBatch.exec();
    EXPECT_EQ(sends, before + 5);
    ASSERT_EQ(local("!tg 2"), Result::Handled);
    open = false;
    QTimer::singleShot(200, &localBatch, &QEventLoop::quit);
    localBatch.exec();
    EXPECT_EQ(sends, before + 5);
}

TEST(IrcMessageHandler, ModeratorEventRepliesDispatchAcrossRoomsAndStopOnRoleLoss)
{
    using namespace eventreply;
    MockApplication app(QString::fromUtf8(SETTINGS_DEFAULT));
    initializeHelix(&app.helix);
    auto &accounts = app.accounts.twitch;
    const QString uid = "730701";
    accounts.accounts.append(std::make_shared<TwitchAccount>("eventmod", "", "", uid));
    accounts.load();
    accounts.currentUsername = "eventmod";
    ASSERT_EQ(accounts.getCurrent()->getUserId(), uid);

    auto raidRoom = std::make_shared<TwitchChannel>("raidtest");
    auto subRoom = std::make_shared<TwitchChannel>("subtest");
    TwitchChannelTestAccess::setRoomId(*raidRoom, "730702");
    TwitchChannelTestAccess::setRoomId(*subRoom, "730703");
    TwitchChannelTestAccess::setMod(*raidRoom, true);
    TwitchChannelTestAccess::setMod(*subRoom, true);
    app.twitch.mockChannels["raidtest"] = raidRoom;
    app.twitch.mockChannels["subtest"] = subRoom;
    auto module = std::unique_ptr<ModeratorAutoReplies>(&ModeratorAutoReplies::instance());
    moderator::Policy policy;
    policy.revision = 1;
    policy.version = "1.0.0";
    policy.expires = QDateTime::currentDateTimeUtc().addDays(1);
    policy.openAccess = true;
    policy.source = "noctis-native-v1";
    ModeratorAutoRepliesTestAccess::configure(*module, policy, uid, {"raidtest", "subtest"}, "raidtest");
    // Event rules are independent of the switch for replies to chat messages.
    ModeratorAutoRepliesTestAccess::reloadRules(*module);
    ASSERT_EQ(module->verifiedRooms().value("raidtest"), raidRoom->roomId());
    ASSERT_EQ(module->verifiedRooms().value("subtest"), subRoom->roomId());
    ASSERT_TRUE(saveRules(uid, {
        {raidRoom->roomId(), Kind::Raid, {}, "Raid from {raider} with {viewers}", 3, 5, true},
        {subRoom->roomId(), Kind::PaidSubscription, {}, "Thanks {user}", 1, 5, true},
        {subRoom->roomId(), Kind::GiftBatch, {}, "Thanks {user} for {count} gifts",
         1, 5, true, {}, {}, 1},
    }).isEmpty());

    QStringList sent;
    pajlada::Signals::ScopedConnection raidConnection(raidRoom->sendMessageSignal.connect(
        [&](const QString &text, bool &ok) {
            sent.append(checkedAutomaticText(text));
            ok = true;
            TwitchChannelTestAccess::setMod(*raidRoom, false);
        }));
    QEventLoop received;
    std::chrono::steady_clock::time_point giftReceivedAt;
    pajlada::Signals::ScopedConnection subConnection(subRoom->sendMessageSignal.connect(
        [&](const QString &text, bool &ok) {
            sent.append(checkedAutomaticText(text));
            ok = true;
            if (sent.back() == "Thanks giftmod for 7 gifts")
            {
                EXPECT_GE(std::chrono::steady_clock::now() - giftReceivedAt,
                          std::chrono::seconds(1));
                received.quit();
            }
        }));
    const auto incoming = [&](const TwitchChannel &target, const QByteArray &id,
                              const QByteArray &eventTags, const QByteArray &login = "viewer",
                              const QByteArray &badges = {}) {
        const auto raw = "@id=" + id + ";room-id=" + target.roomId().toUtf8() +
            ";user-id=730704;login=" + login + ";display-name=" + login +
            ";badges=" + badges + ";system-msg=Event;"
            "tmi-sent-ts=" + QByteArray::number(QDateTime::currentMSecsSinceEpoch()) +
            ";msg-id=" + eventTags + " :tmi.twitch.tv USERNOTICE #" + target.getName().toUtf8();
        std::unique_ptr<Communi::IrcMessage> message(Communi::IrcMessage::fromData(raw, nullptr));
        ASSERT_TRUE(message);
        IrcMessageHandler::instance().handleUserNoticeMessage(message.get(), app.twitch);
    };
    const QByteArray raidId = "7585621c-4603-4605-a92d-727a3bf70ea2";
    const QByteArray raidTags = "raid;msg-param-login=raider;msg-param-viewerCount=15";
    incoming(*raidRoom, raidId, raidTags);
    incoming(*raidRoom, raidId, raidTags);
    incoming(*subRoom, "7585621c-4603-4605-a92d-727a3bf70ea3",
             "subgift;msg-param-sub-plan=1000;msg-param-recipient-user-name=viewer");
    const QByteArray subId = "7585621c-4603-4605-a92d-727a3bf70ea4";
    incoming(*subRoom, subId, "sub;msg-param-sub-plan=1000");
    incoming(*subRoom, subId, "sub;msg-param-sub-plan=1000");
    incoming(*subRoom, "7585621c-4603-4605-a92d-727a3bf70ea5",
             "resub;msg-param-sub-plan=1000;msg-param-was-gifted=true", "giftviewer");
    incoming(*subRoom, "7585621c-4603-4605-a92d-727a3bf70ea6",
             "resub;msg-param-sub-plan=Prime", "primeviewer");
    incoming(*subRoom, "7585621c-4603-4605-a92d-727a3bf70ea7",
             "resub;msg-param-sub-plan=3000;msg-param-was-gifted=false", "returningviewer", "vip/1");
    giftReceivedAt = std::chrono::steady_clock::now();
    incoming(*subRoom, "7585621c-4603-4605-a92d-727a3bf70ea8",
             "submysterygift;msg-param-mass-gift-count=7", "giftmod", "moderator/1");
    QTimer::singleShot(2000, &received, &QEventLoop::quit);
    received.exec();
    EXPECT_EQ(sent, (QStringList{"Raid from raider with 15", "Thanks viewer",
                                "Thanks returningviewer", "Thanks giftmod for 7 gifts"}));
}

TEST(IrcMessageHandler, FunRollsAreIndependentAndOnlyExpandTheirOwnTokens)
{
    int draws = 0;
    const auto pick = [&](int limit) { return draws++ % limit; };
    EXPECT_EQ(funreply::render("{user} {slots:🍒|🍋} {pick:one|two words} {game}", pick),
              "{user} [ 🍒 | 🍋 | 🍒 ] two words {game}");
    EXPECT_EQ(draws, 4);
    EXPECT_EQ(funreply::render("{dice} {dice} {random:-5:5}", pick), "5 6 1");
    EXPECT_EQ(funreply::render("{random:-4:4}", [](int n){ return n - 1; }), "4");
    EXPECT_EQ(funreply::render("{slots}", [](int){ return 0; }), "[ 🍒 | 🍒 | 🍒 ]");
    EXPECT_EQ(funreply::render("{slots}", [](int n){ return n - 1; }), "[ ⭐ | ⭐ | ⭐ ]");
    EXPECT_EQ(funreply::expand("{random:9:9} {random_user} {target}"), "9 {random_user} {target}");
    for (const auto *invalid : {"{pick:one}", "{slots:a||b}", "{dice:4}", "{random:2:1}",
                                "{random:a:3}", "{random:0:99999999999}", "{slots:{user}|A}", "{pick:a|b"})
        EXPECT_TRUE(funreply::expand(invalid).isEmpty()) << invalid;
}

TEST(IrcMessageHandler, ModeratorAutoRepliesOnlyLiveVerifiedChannelAndAccount)
{
    const auto previousLanguage = activeUiLanguage();
    const auto restoreLanguage = qScopeGuard([&] { initializeUiLanguage(previousLanguage); });
    if (qEnvironmentVariableIsSet("NOCTIS_NAV_RU"))
        initializeUiLanguage("ru");
    MockApplication app(QString::fromUtf8(SETTINGS_DEFAULT));
    initializeHelix(&app.helix);
    app.settings.enableDirectReplySound = false;
    app.settings.enableThreadHighlightTaskbar = false;
    app.settings.enableThreadHighlight = false;
    app.settings.enablePinnedMessages = false;
    auto &accounts = app.accounts.twitch;
    accounts.accounts.append(
        std::make_shared<TwitchAccount>("fixturemod", "", "", "1000"));
    accounts.load();
    accounts.currentUsername = "fixturemod";
    ASSERT_EQ(accounts.getCurrent()->getUserId(), "1000");
    auto module = std::unique_ptr<ModeratorAutoReplies>(&ModeratorAutoReplies::instance());
    EXPECT_FALSE(module->hasGrant());
    EXPECT_TRUE(module->channels().empty());
    moderator::Policy policy;
    policy.revision = 1;
    policy.version = "1.0.0";
    policy.expires = QDateTime::currentDateTimeUtc().addDays(1);
    policy.allowed = {"1000"};
    policy.minimumCooldown = 0;
    policy.source = "noctis-native-v1";
    auto confirmedRoom = std::make_shared<TwitchChannel>("example");
    TwitchChannelTestAccess::setRoomId(*confirmedRoom, "11148817");
    app.twitch.mockChannels["example"] = confirmedRoom;
    ModeratorAutoRepliesTestAccess::configure(*module, policy, "1000",
        {"example", "another"}, "example", 1, "fixture answer", true, 0);
    QFile variedRules(QDir(app.getPaths().settingsDirectory)
                          .filePath("moderator-auto-replies-1000.json"));
    ASSERT_TRUE(variedRules.open(QIODevice::WriteOnly));
    ASSERT_GT(variedRules.write(R"({"enabled":true,"cooldown":0,"senderRoles":["viewer"],"rules":[
        {"channel":"example","triggers":["fixture question"],"allWords":true,
         "reply":"{timer}","replyVariants":["fixture answer"]},
        {"channel":"example","triggers":["!snejok"],"exact":true,
         "reply":"{user} кинул снежок в {random_user} snejok"},
        {"channel":"example","triggers":["!снежок <user>"],"funCooldown":0,
         "userCooldown":10,"reply":"{user} -> {target}"},
        {"channel":"example","triggers":["!test"],"funCooldown":0,
         "userCooldown":0,"reply":"fun {user}"},
        {"channel":"example","triggers":["!spin"],"exact":true,"funCooldown":0,
         "userCooldown":0,"reply":"{user} {slots:🍒|🍒} {random:7:7}"},
        {"channel":"example","triggers":["!loop"],"exact":true,"funCooldown":0,
         "userCooldown":0,"reply":"!spin"},
        {"channel":"example","triggers":["!ordinary"],"exact":true,"reply":"regular"},
        {"channel":"example","triggers":["!sizecheck"],"exact":true,
         "reply":"one","replyVariants":["two","three","four","five"]},
        {"channel":"example","triggers":["@fixturemod hi"],
         "reply":"delayed answer","delaySeconds":1}]})"), 0);
    variedRules.close();
    ModeratorAutoRepliesTestAccess::reloadRules(*module);
    ASSERT_TRUE(module->hasGrant());
    EXPECT_EQ(module->channels(), (QStringList{"another", "example", "fixturemod"}));
    auto ownChannel=std::make_shared<TwitchChannel>("fixturemod");
    TwitchChannelTestAccess::setRoomId(*ownChannel,"1000");
    EXPECT_TRUE(module->canAutomoderate(*ownChannel));
    auto wrongRoom=std::make_shared<TwitchChannel>("fixturemod");
    TwitchChannelTestAccess::setRoomId(*wrongRoom,"1001");
    TwitchChannelTestAccess::setMod(*wrongRoom,true);
    EXPECT_FALSE(module->canAutomoderate(*wrongRoom));
    bool correctTabs = false;
    QTimer::singleShot(0, [&] {
        for (auto *widget : QApplication::topLevelWidgets())
        {
            auto *dialog = qobject_cast<QDialog *>(widget);
            if (!dialog || !dialog->isVisible()) continue;
            auto *tabs = dialog->findChild<QTabBar *>("ModeratorChannelTabs");
            correctTabs = tabs && tabs->count() == 3 &&
                tabs->tabText(0) == "another" && tabs->tabText(1) == "example" &&
                tabs->tabText(2) == "fixturemod";
            auto *primary = dialog->findChild<QTabBar *>("ModeratorReplyTabs");
            auto *add = dialog->findChild<QPushButton *>("AutoReplyAdd");
            auto *rules = dialog->findChild<QTableWidget *>("ModeratorRulesTable");
            auto *input = dialog->findChild<QPlainTextEdit *>("ModeratorTriggerVariants");
            auto *reply = dialog->findChild<QPlainTextEdit *>("ModeratorReplyText");
            auto *pause = dialog->findChild<QSpinBox *>("FunCommandCooldown");
            auto *personal = dialog->findChild<QSpinBox *>("FunUserCooldown");
            if (correctTabs && primary && add && rules && reply && input && pause && personal)
            {
                tabs->setCurrentIndex(0);
                primary->setCurrentIndex(3);
                EXPECT_EQ(rules->rowCount(), 0);
                add->click();
                EXPECT_EQ(rules->rowCount(), 1);
                EXPECT_TRUE(reply->toPlainText().isEmpty());
                EXPECT_TRUE(input->toPlainText().isEmpty());
                EXPECT_EQ(pause->value(), 5);
                EXPECT_EQ(personal->value(), 10);
                input->setPlainText("!game <user>");
                reply->setPlainText("{user} test {target}");
                pause->setValue(12);
                personal->setValue(34);
                auto *search = dialog->findChild<QLineEdit *>("AutomationRuleSearch");
                ASSERT_NE(search, nullptr);
                search->setText("TARGET");
                EXPECT_EQ(rules->rowCount(), 1);
                search->setText("nothing matches");
                EXPECT_EQ(rules->rowCount(), 0);
                search->clear();
                EXPECT_EQ(rules->rowCount(), 1);
                EXPECT_EQ(reply->toPlainText(), "{user} test {target}");
                {
                    auto *answers = dialog->findChild<QPlainTextEdit *>("ModeratorReplyText");
                    ASSERT_NE(answers, nullptr);
                    ASSERT_TRUE(dialog->findChild<QWidget *>("NoctisDialogHeader"));
                    QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
                    EXPECT_EQ(answers->font().weight(), dialog->font().weight());
                    EXPECT_EQ(answers->font().family(), dialog->font().family());
                    const QSignalBlocker freeze(answers);
                    const auto previous = answers->toPlainText();
                    const auto initial = dialog->size();
                    answers->setPlainText("one\ntwo\nthree\nfour\nfive");
                    const auto available = dialog->screen()->availableGeometry().height();
                    EXPECT_LE(initial.height(), std::max(dialog->minimumHeight(), available * 88 / 100));
                    if (available >= 780)
                        EXPECT_EQ(answers->verticalScrollBar()->maximum(), 0)
                            << "answer height " << answers->height() << " in " << initial.height();
                    if (qEnvironmentVariableIsSet("NOCTIS_NAV_CAPTURE"))
                            dialog->grab().save(qEnvironmentVariable("NOCTIS_NAV_CAPTURE") + "/replies.png");
                    answers->setPlainText(QString("another line\n").repeated(15));
                    EXPECT_EQ(dialog->size(), initial);
                    answers->setPlainText(previous);
                }
                primary->setCurrentIndex(0);
                EXPECT_EQ(rules->rowCount(), 0);
                primary->setCurrentIndex(3);
                EXPECT_EQ(reply->toPlainText(), "{user} test {target}");
                EXPECT_EQ(pause->value(), 12);
                EXPECT_EQ(personal->value(), 34);
                tabs->setCurrentIndex(1);
                auto *livePause = dialog->findChild<QCheckBox *>("PauseFunLive");
                ASSERT_TRUE(livePause && livePause->isVisible() && livePause->isEnabled());
                EXPECT_FALSE(livePause->isChecked());
                livePause->click();
                EXPECT_TRUE(livePause->isChecked());
                tabs->setCurrentIndex(0);
                EXPECT_FALSE(livePause->isChecked());
                tabs->setCurrentIndex(1);
                EXPECT_TRUE(livePause->isChecked());
                livePause->click();
                EXPECT_FALSE(livePause->isChecked());
                livePause->click();
                EXPECT_TRUE(livePause->isChecked());
            }
            else
                ADD_FAILURE() << "Missing custom command controls";
            dialog->reject();
        }
    });
    module->open(nullptr);
    EXPECT_TRUE(correctTabs);
    ModeratorAutoRepliesTestAccess::reloadRules(*module);

    auto channel = std::make_shared<TwitchChannel>("example");
    TwitchChannelTestAccess::setMod(*channel, true);
    int sends = 0;
    int refused = 0;
    pajlada::Signals::ScopedConnection connection(channel->sendReplySignal.connect(
        [&](const QString &text, const QString &id, bool &sent) {
            const auto body = checkedAutomaticText(text);
            if (id == "local-rejection")
            {
                ++refused;
                sent = false;
                return;
            }
            ++sends;
            EXPECT_EQ(body, sends == 3 ? "delayed answer" : "fixture answer");
            EXPECT_EQ(id, sends == 3 ? "delayed-event" :
                          sends == 1 ? "live-event" : "second-event");
            sent = true;
        }));
    auto incoming = [&](const QByteArray &id, bool live, const QByteArray &badges = "",
                        const QByteArray &text = "question for the fixture",
                        const QByteArray &extraTags = "", bool own = false) {
        const QByteArray login = own ? "fixturemod" : "viewer";
        const QByteArray identity = own ? "1000;display-name=FixtureMod" : "2000;display-name=VieWer";
        const auto data = "@id=" + id + ";tmi-sent-ts=1790452460376;room-id=11148817;"
            "user-id=" + identity + ";badges=" + badges +
            ";badge-info=;flags=;user-type=;emotes=" + extraTags +
            " :" + login + "!" + login + "@" + login + ".tmi.twitch.tv PRIVMSG #example :" + text;
        std::unique_ptr<Communi::IrcMessage> message(Communi::IrcMessage::fromData(data, nullptr));
        auto *priv = dynamic_cast<Communi::IrcPrivateMessage *>(message.get());
        ASSERT_NE(priv, nullptr);
        VectorMessageSink sink(channel->sinkTraits());
        IrcMessageHandler::parsePrivMessageInto(priv, sink, channel.get(), live);
    };
    incoming("historical", false);
    EXPECT_EQ(sends, 0);
    incoming("moderator", true, "moderator/1");
    EXPECT_EQ(sends, 0);
    incoming("missing-word", true, "", "fixture questions");
    incoming("other-auto", true, "", automationorigin::mark("question for the fixture").toUtf8());
    EXPECT_EQ(sends, 0);
    incoming("local-rejection", true);
    incoming("local-rejection", true);
    EXPECT_EQ(refused, 1);
    EXPECT_EQ(sends, 0);
    incoming("live-event", true);
    EXPECT_EQ(sends, 1);
    incoming("live-event", true);
    EXPECT_EQ(sends, 1);
    incoming("too-fast", true);
    EXPECT_EQ(sends, 1);
    QThread::msleep(1100);
    // The account-wide anti-flood remains; no deferred answer for a repeat.
    incoming("too-fast", true);
    EXPECT_EQ(sends, 1);
    incoming("live-event", true);
    EXPECT_EQ(sends, 1);
    incoming("second-event", true);
    EXPECT_EQ(sends, 2);
    QThread::msleep(1100);
    incoming("no-parent", true, "", "hi");
    incoming("wrong-parent", true, "", "hi", ";reply-parent-user-login=other");
    const QByteArray parentTags =
        ";reply-parent-user-login=fixturemod;reply-parent-user-id=1000;"
        "reply-parent-msg-id=00000000-0000-4000-8000-000000000033";
    incoming("delayed-event", true, "", "hi", parentTags);
    incoming("delayed-event", true, "", "hi", parentTags);
    EXPECT_EQ(sends, 2);
    QEventLoop delayed;
    QTimer::singleShot(400, &delayed, &QEventLoop::quit);
    delayed.exec();
    EXPECT_EQ(sends, 2);
    QTimer::singleShot(900, &delayed, &QEventLoop::quit);
    delayed.exec();
    ASSERT_EQ(sends, 3);

    QThread::msleep(1100);
    QStringList plain;
    pajlada::Signals::ScopedConnection messages(channel->sendMessageSignal.connect(
        [&](const QString &text, bool &sent) {
            plain.append(checkedAutomaticText(text));
            sent = true;
        }));
    channel->updateOnlineChatters({"VIEWER", "fixturemod", "not a login"});
    // Only the connected roster contains QuietViewer. Lucky only spoke
    // recently and can still be explicitly targeted.
    app.settings.chatterListDataMode = QStringLiteral("twitch");
    ResultCallback<HelixChatters> rosterReady;
    EXPECT_CALL(app.helix, getChatters).Times(1).WillOnce(
        [&](const QString &room, const QString &uid, size_t limit, const QObject *,
            const auto &success, const auto &) {
            EXPECT_EQ(room, "11148817");
            EXPECT_EQ(uid, "1000");
            EXPECT_EQ(limit, 5000U);
            rosterReady = success;
        });
    EXPECT_TRUE(plain.isEmpty());
    channel->addRecentChatter("Lucky");
    incoming("history-snow", false, "", "!snejok");
    incoming("wrong-room", true, "", "!snejok", ";source-room-id=3000");
    EXPECT_TRUE(plain.isEmpty());
    incoming("snow", true, "", "!snejok");
    incoming("snow", true, "", "!snejok");
    EXPECT_TRUE(plain.isEmpty());
    ASSERT_TRUE(rosterReady);
    HelixChatters snapshot;
    snapshot.chatters = {"viewer", "fixturemod", "bad login", "QuietViewer"};
    snapshot.total = 4;
    rosterReady(snapshot);
    EXPECT_EQ(plain, QStringList{QStringLiteral("VieWer кинул снежок в QuietViewer snejok")});
    EXPECT_EQ(sends, 3);

    QThread::msleep(1100);
    incoming("throw-bad", true, "", "!снежок @other extra");
    incoming("throw", true, "", "!снежок @lucky");
    ASSERT_EQ(plain.size(), 2);
    EXPECT_EQ(plain.back(), "VieWer -> Lucky");
    QThread::msleep(1100);
    incoming("throw-again", true, "", "!снежок @other");
    EXPECT_EQ(plain.size(), 2);
    // Viewer-only regular rules must not block fun commands from other roles.
    for (const QByteArray badge : {"moderator/1", "vip/1", "broadcaster/1"})
    {
        const auto before = plain.size();
        incoming("ordinary-" + badge, true, badge, "!ordinary");
        incoming("auto-" + badge, true, badge, automationorigin::mark("!test").toUtf8());
        EXPECT_EQ(plain.size(), before);
        incoming("fun-" + badge, true, badge, "!test");
        ASSERT_EQ(plain.size(), before + 1);
        EXPECT_EQ(plain.back(), "fun VieWer");
        EXPECT_EQ(sends, 3);
        QThread::msleep(1100);  // Public account-wide rate limit
    }
    incoming("own-history", false, "moderator/1", "!spin", "", true);
    incoming("own-phrase-auto", true, "moderator/1", automationorigin::mark("fixture question").toUtf8(), "", true);
    ASSERT_EQ(plain.size(), 5);
    incoming("own-phrase", true, "moderator/1", "fixture question", "", true);
    incoming("own-allowed-role", true, "", "fixture question", "", true);
    incoming("own-embedded-bang", true, "moderator/1", "fixture question !ordinary", "", true);
    ASSERT_EQ(plain.size(), 5);
    const auto autoCommand = automationorigin::mark("!ordinary").toUtf8();
    incoming("other-command-auto", true, "", autoCommand);
    incoming("own-command-auto", true, "moderator/1", autoCommand, "", true);
    EXPECT_EQ(sends, 3);
    ASSERT_EQ(plain.size(), 5);
    incoming("own-normal", true, "moderator/1", "!ordinary", "", true);
    ASSERT_EQ(plain.size(), 6);
    EXPECT_EQ(plain.takeLast(), "regular");
    QThread::msleep(1100);
    incoming("own-normal", true, "moderator/1", "!ordinary", "", true);
    incoming("own-loop", true, "moderator/1", "!loop", "", true);
    incoming("own-count", true, "moderator/1", "!spin 5", "", true);
    EXPECT_EQ(plain.size(), 5);
    incoming("own-spin", true, "moderator/1", "!spin", "", true);
    ASSERT_EQ(plain.size(), 6);
    EXPECT_EQ(plain.back(), "FixtureMod [ 🍒 | 🍒 | 🍒 ] 7");
    QThread::msleep(1100);
    incoming("own-spin", true, "moderator/1", "!spin", "", true);
    EXPECT_EQ(plain.size(), 6);
    TwitchChannelTestAccess::setLiveFlag(*channel, true);
    ASSERT_TRUE(channel->isLive());
    incoming("paused-fun", true, "moderator/1", "!spin", "", true);
    EXPECT_EQ(plain.size(), 6);
    TwitchChannelTestAccess::setLiveFlag(*channel, false);
    ASSERT_FALSE(channel->isLive());
    incoming("resumed-fun", true, "moderator/1", "!spin", "", true);
    ASSERT_EQ(plain.size(), 7);
    EXPECT_EQ(plain.back(), "FixtureMod [ 🍒 | 🍒 | 🍒 ] 7");
    plain.removeLast();
    QThread::msleep(1100);
    incoming("lose-role-while-pending", true, "", "hi", parentTags);
    TwitchChannelTestAccess::setMod(*channel, false);
    incoming("role-lost", true);
    incoming("fun-role-lost", true, "moderator/1", "!test");
    incoming("own-role-lost", true, "", "!spin", "", true);
    incoming("own-normal-role-lost", true, "", "!ordinary", "", true);
    EXPECT_FALSE(channel->isMod());
    EXPECT_EQ(plain.size(), 6);
    QTimer::singleShot(1200, &delayed, &QEventLoop::quit);
    delayed.exec();
    EXPECT_EQ(sends, 3);
    ModeratorAutoRepliesTestAccess::setAccess(*module, false);
    ModeratorAutoRepliesTestAccess::pollWithoutLease(*module);
    EXPECT_TRUE(module->hasGrant());
    EXPECT_TRUE(module->canAutomoderate(*ownChannel));
    ModeratorAutoRepliesTestAccess::setAccess(*module, true, true);
    EXPECT_FALSE(module->hasGrant());
    EXPECT_FALSE(module->canAutomoderate(*ownChannel));
    ModeratorAutoRepliesTestAccess::pollWithoutLease(*module);
    ModeratorAutoRepliesTestAccess::setAccess(*module, false);
    EXPECT_TRUE(module->channels().empty());
    EXPECT_FALSE(module->hasGrant());
    ModeratorAutoRepliesTestAccess::setAccess(*module, true, false, {"1000"});
    EXPECT_FALSE(module->hasGrant());
    EXPECT_FALSE(module->canAutomoderate(*ownChannel));
    ModeratorAutoRepliesTestAccess::pollWithoutLease(*module);
    ModeratorAutoRepliesTestAccess::setAccess(*module, false);
    EXPECT_FALSE(module->hasGrant());

    // A restoration from Noctis Server supersedes the obsolete GitHub ACL.
    policy.allowed.clear();
    policy.revoked.insert("1000");
    policy.openAccess = true;
    ModeratorAutoRepliesTestAccess::configure(*module, policy, "1000",
        {"example"}, "example");
    EXPECT_TRUE(module->hasGrant());
    EXPECT_TRUE(module->canAutomoderate(*ownChannel));
    EXPECT_FALSE(module->canAutomoderate(*wrongRoom));
    ModeratorAutoRepliesTestAccess::setAccess(*module, true, true);
    ModeratorAutoRepliesTestAccess::pollWithoutLease(*module);
    ModeratorAutoRepliesTestAccess::setAccess(*module, false);
    EXPECT_FALSE(module->hasGrant());
    ModeratorAutoRepliesTestAccess::setAccess(*module, true);
    ModeratorAutoRepliesTestAccess::pollWithoutLease(*module);
    EXPECT_TRUE(module->hasGrant());
    EXPECT_TRUE(module->canAutomoderate(*ownChannel));

    ModeratorAutoRepliesTestAccess::participate(*module, false);
    EXPECT_FALSE(module->hasGrant());
    ModeratorAutoRepliesTestAccess::participate(*module, true);
    ModeratorAutoRepliesTestAccess::pollWithoutLease(*module);
    EXPECT_FALSE(module->hasGrant());
    ModeratorAutoRepliesTestAccess::setAccess(*module, true, true);
    EXPECT_FALSE(module->hasGrant());
    ModeratorAutoRepliesTestAccess::setAccess(*module, true);
    EXPECT_TRUE(module->hasGrant());
}

static void checkSingleAuthorMention(const QString &answer, bool mentionMode)
{
    MockApplication app(QString::fromUtf8(SETTINGS_DEFAULT));
    initializeHelix(&app.helix);
    auto &accounts = app.accounts.twitch;
    accounts.accounts.append(std::make_shared<TwitchAccount>("fixturemod", "", "", "1000"));
    accounts.load();
    accounts.currentUsername = "fixturemod";
    auto module = std::unique_ptr<ModeratorAutoReplies>(&ModeratorAutoReplies::instance());
    moderator::Policy policy;
    policy.revision = 1;
    policy.version = "1.0.0";
    policy.expires = QDateTime::currentDateTimeUtc().addDays(1);
    policy.allowed = {"1000"};
    policy.source = "noctis-native-v1";
    ModeratorAutoRepliesTestAccess::configure(*module, policy, "1000", {"example"}, "example",
        static_cast<unsigned>(moderator::SenderRole::Vip), answer, false, 5, mentionMode);
    auto channel = std::make_shared<TwitchChannel>("example");
    TwitchChannelTestAccess::setRoomId(*channel, "3000");
    TwitchChannelTestAccess::setMod(*channel, true);

    int messages = 0;
    int replies = 0;
    pajlada::Signals::ScopedConnection messageConnection(channel->sendMessageSignal.connect(
        [&](const QString &text, bool &sent) {
            ++messages;
            EXPECT_EQ(checkedAutomaticText(text), "@Fixture_Viewer Fixture answer");
            sent = true;
        }));
    pajlada::Signals::ScopedConnection replyConnection(channel->sendReplySignal.connect(
        [&](const QString &, const QString &, bool &) { ++replies; }));
    Communi::TagsRef::MapType tags{{"id", "invalid-login"}, {"user-id", "2000"}, {"display-name", "Fixture_Viewer"},
                                   {"room-id", "3000"}, {"badges", "vip/1"}};
    module->maybeReply(*channel, Communi::TagsRef(tags), "fixture question", "bad login");
    EXPECT_EQ(messages, 0);
    tags["id"] = "valid-login";
    module->maybeReply(*channel, Communi::TagsRef(tags), "fixture question", "fixture_viewer");
    module->maybeReply(*channel, Communi::TagsRef(tags), "fixture question", "fixture_viewer");
    EXPECT_EQ(messages, 1);
    EXPECT_EQ(replies, 0);
}

TEST(IrcMessageHandler, ModeratorAutoReplyCanMentionTheAuthorWithoutReplying)
{
    checkSingleAuthorMention("Fixture answer", true);
}

TEST(IrcMessageHandler, ExplicitAuthorMentionInThreadMode)
{
    checkSingleAuthorMention("@{user} Fixture answer", false);
}

TEST(IrcMessageHandler, ExplicitAuthorMentionInMentionMode)
{
    checkSingleAuthorMention("@{user} Fixture answer", true);
}

TEST(IrcMessageHandler, ModeratorAutoRepliesSelectedRoleAndCategoryReply)
{
    MockApplication app(QString::fromUtf8(SETTINGS_DEFAULT));
    initializeHelix(&app.helix);
    auto &accounts = app.accounts.twitch;
    accounts.accounts.append(std::make_shared<TwitchAccount>("fixturemod", "", "", "1000"));
    accounts.load();
    accounts.currentUsername = "fixturemod";
    ASSERT_EQ(accounts.getCurrent()->getUserId(), "1000");
    auto module = std::unique_ptr<ModeratorAutoReplies>(&ModeratorAutoReplies::instance());
    moderator::Policy policy;
    policy.revision = 1;
    policy.version = "1.0.0";
    policy.expires = QDateTime::currentDateTimeUtc().addDays(1);
    policy.allowed = {"1000"};
    policy.source = "noctis-native-v1";
    ModeratorAutoRepliesTestAccess::configure(*module, policy, "1000", {"example"}, "example",
        static_cast<unsigned>(moderator::SenderRole::Vip), "Playing {game}");
    auto channel = std::make_shared<TwitchChannel>("example");
    TwitchChannelTestAccess::setRoomId(*channel, "3000");
    TwitchChannelTestAccess::setMod(*channel, true);
    int sends = 0;
    pajlada::Signals::ScopedConnection connection(channel->sendReplySignal.connect(
        [&](const QString &text, const QString &id, bool &sent) {
            ++sends;
            EXPECT_EQ(checkedAutomaticText(text), "Playing Fixture Game");
            EXPECT_EQ(id, "vip-live");
            sent = true;
        }));
    Communi::TagsRef::MapType tags{{"id", "offline"}, {"user-id", "2000"}, {"room-id", "3000"}, {"badges", "vip/1"}};
    auto incoming = [&] { module->maybeReply(*channel, Communi::TagsRef(tags), "fixture question"); };
    incoming();
    EXPECT_EQ(sends, 0);
    HelixStream stream;
    stream.id = "4000";
    stream.gameId = "5000";
    stream.gameName = "Fixture Game";
    stream.startedAt = QDateTime::currentDateTimeUtc().addSecs(-30).toString(Qt::ISODate);
    TwitchChannelTestAccess::setLiveStream(*channel, stream);
    tags["id"] = "viewer-live"; tags["badges"] = "";
    incoming(); EXPECT_EQ(sends, 0);
    tags["id"] = "moderator-live"; tags["badges"] = "moderator/1";
    incoming(); EXPECT_EQ(sends, 0);
    tags["id"] = "own-live"; tags["user-id"] = "1000"; tags["badges"] = "vip/1";
    module->maybeReply(*channel, Communi::TagsRef(tags), automationorigin::mark("fixture question"));
    EXPECT_EQ(sends, 0);
    tags["id"] = "vip-automatic"; tags["user-id"] = "2000";
    module->maybeReply(*channel, Communi::TagsRef(tags), automationorigin::mark("fixture question"));
    EXPECT_EQ(sends, 0);
    tags["id"] = "vip-live";
    incoming(); EXPECT_EQ(sends, 1);
    incoming(); EXPECT_EQ(sends, 1);
    TwitchChannelTestAccess::setMod(*channel, false);
    tags["id"] = "after-role-loss";
    incoming(); EXPECT_EQ(sends, 1);
}
#endif

TEST_P(TestIrcMessageHandlerP, CloneElements)
{
    auto channel = makeMockTwitchChannel(u"pajlada"_s, *this->snapshot);

    VectorMessageSink sink;

    for (auto prevInput : this->snapshot->param("prevMessages").toArray())
    {
        auto *ircMessage = Communi::IrcMessage::fromData(
            prevInput.toString().toUtf8(), nullptr);
        ASSERT_NE(ircMessage, nullptr);
        IrcMessageHandler::parseMessageInto(ircMessage, sink, channel.get());
        delete ircMessage;
    }

    auto *ircMessage =
        Communi::IrcMessage::fromData(this->snapshot->inputUtf8(), nullptr);
    ASSERT_NE(ircMessage, nullptr);
    IrcMessageHandler::parseMessageInto(ircMessage, sink, channel.get());
    delete ircMessage;

    for (const auto &message : sink.messages())
    {
        for (const auto &original : message->elements)
        {
            auto originalObj = original->toJson();
            auto clonedObj = original->clone()->toJson();
            ASSERT_EQ(originalObj, clonedObj)
                << "\noriginal:\n"
                << QJsonDocument(originalObj).toJson() << "\ncloned:\n"
                << QJsonDocument(clonedObj).toJson();
        }
    }
}

TEST(IrcMessageHandler, SevenTVLiveAdditionUpdatesChatAndCatalogueOnce)
{
    MockApplication app(u"{}"_s);
    auto channel = std::make_shared<TwitchChannel>("seven-fixture");
    using namespace seventv::eventapi;
    const Dispatch dispatch(QJsonObject{{"type","emote_set.update"},
        {"body",QJsonObject{{"id","seven-set"},{"actor",QJsonObject{{"display_name","fixture-mod"}}}}}});
    const QJsonObject emote{{"id","hero-id"},{"name","hero"},
        {"data",QJsonObject{{"name","hero"},{"listed",true},
            {"owner",QJsonObject{{"display_name","fixture-owner"}}},
            {"host",QJsonObject{{"url","//127.0.0.1:9051"},
                {"files",QJsonArray{QJsonObject{{"name","1x.webp"},{"format","WEBP"},
                    {"width",32},{"height",32}}}}}}}}};
    const EmoteAddDispatch added(dispatch,emote);
    ASSERT_TRUE(added.validate());
    channel->addSeventvEmote(added);
    const auto original = channel->seventvEmote(EmoteName{"hero"});
    ASSERT_TRUE(original);
    auto messages = channel->getMessageSnapshot();
    ASSERT_EQ(messages.size(),1u);
    EXPECT_TRUE(messages.back()->flags.has(MessageFlag::LiveUpdatesAdd));
    EXPECT_TRUE(messages.back()->messageText.contains("hero"));
    const auto displayedEmote = [](const MessagePtr &message) -> EmotePtr {
        for (const auto &element : message->elements)
        {
            const auto *image = dynamic_cast<const EmoteElement *>(element.get());
            if (image)
            {
                return image->getEmote();
            }
        }
        return {};
    };
    EXPECT_EQ(displayedEmote(messages.back()), *original);
    EXPECT_EQ(messages.back()->channelNotice, chatterino::Message::ChannelNotice::SevenTVEmoteAdded);
    channel->addSeventvEmote(added);
    EXPECT_EQ(channel->getMessageSnapshot().size(),1u);
    channel->removeSeventvEmote(EmoteRemoveDispatch(dispatch,emote));
    EXPECT_FALSE(channel->seventvEmote(EmoteName{"hero"}));
    messages = channel->getMessageSnapshot();
    ASSERT_EQ(messages.size(),2u);
    EXPECT_TRUE(messages.back()->flags.has(MessageFlag::LiveUpdatesRemove));
    const auto deletion = messages.back();
    EXPECT_EQ(displayedEmote(deletion), *original);
    EXPECT_EQ(deletion->channelNotice, chatterino::Message::ChannelNotice::SevenTVEmoteRemoved);
    EXPECT_TRUE(messages.back()->messageText.contains("hero"));
    // Reusing the same name for a new emote must not change the picture
    // referenced by the previous removal notice.
    auto replacement = emote;
    replacement["id"] = "hero-new-id";
    auto data = replacement["data"].toObject();
    auto host = data["host"].toObject();
    host["url"] = "//127.0.0.1:9051/replacement";
    data["host"] = host;
    replacement["data"] = data;
    channel->addSeventvEmote(EmoteAddDispatch(dispatch, replacement));
    const auto current = channel->seventvEmote(EmoteName{"hero"});
    ASSERT_TRUE(current);
    EXPECT_NE(*original, *current);
    const auto retained = displayedEmote(deletion);
    ASSERT_EQ(retained, *original);
    EXPECT_NE(retained->images.getImage1()->url().string,
              (*current)->images.getImage1()->url().string);
}

TEST(IrcMessageHandler, HistoricalDeletionRetainsEventDate)
{
    MockApplication app(u"{}"_s);
    auto channel = std::make_shared<TwitchChannel>("delete-fixture");
    VectorMessageSink sink;
    const auto parse = [&](const QByteArray &line) {
        auto *message = Communi::IrcMessage::fromData(line, nullptr);
        ASSERT_NE(message, nullptr);
        IrcMessageHandler::parseMessageInto(message, sink, channel.get());
        delete message;
    };
    parse("@historical=1;tmi-sent-ts=1790452460376;id=deleted-fixture;"
          "user-id=42;display-name=Fixture;room-id=11148817;emotes= "
          ":fixture!fixture@fixture.tmi.twitch.tv PRIVMSG #delete-fixture :test");
    parse("@historical=1;tmi-sent-ts=1790452470376;target-msg-id=deleted-fixture "
          ":tmi.twitch.tv CLEARMSG #delete-fixture :test");
    ASSERT_EQ(sink.messages().size(), 2U);
    const auto &original = sink.messages().front();
    const auto &deletion = sink.messages().back();
    EXPECT_TRUE(deletion->flags.has(MessageFlag::Deletion));
    EXPECT_EQ(deletion->serverReceivedTime.toMSecsSinceEpoch(), 1790452470376LL);
    EXPECT_GT(deletion->serverReceivedTime, original->serverReceivedTime);
    EXPECT_EQ(deletion->timeoutUserID, original->userID);
}

TEST(IrcMessageHandler, SevenTVOwnPersonalSetRefreshesEveryMinuteWithoutChatOrRestart)
{
    MockApplication app(u"{}"_s);
    initializeHelix(&app.helix);
    app.settings.enableSevenTVPersonalEmotes=true;
    auto &accounts=app.accounts.twitch;
    accounts.accounts.append(std::make_shared<TwitchAccount>("fixtureuser","","","930001"));
    accounts.load();accounts.currentUsername="fixtureuser";
    ASSERT_EQ(accounts.getCurrent()->getUserId(),"930001");
    auto &lookup=SeventvPersonalLookup::instance();
    lookup.setStorePath(QDir(app.getPaths().settingsDirectory).filePath("seven-refresh-fixture.json"));
    qint64 clock=QDateTime::currentMSecsSinceEpoch();
    int userCalls=0,setCalls=0;
    QString name="old";
    bool fail=false,empty=false;
    lookup.setRefreshFixtureForTest(
        [&](const QString &id,auto ok,auto error){
            EXPECT_EQ(id,"930001");++userCalls;
            if(fail){error(429);return;}
            ok(QJsonObject{{"user",QJsonObject{{"id","fixture-user"},{"emote_sets",QJsonArray{QJsonObject{{"id","personal-set"},{"flags",4}}}}}}});
        },[&](const QString &id,auto ok,auto){
            EXPECT_EQ(id,"personal-set");++setCalls;
            QJsonArray emotes;
            if(!empty) emotes.append(QJsonObject{{"id",name+"-id"},{"name",name},
                {"data",QJsonObject{{"name",name},{"listed",true},{"state",QJsonArray{"PERSONAL"}},
                    {"owner",QJsonObject{{"display_name","fixture-owner"}}},
                    {"host",QJsonObject{{"url","//127.0.0.1:9051"},{"files",QJsonArray{QJsonObject{{"name","1x.webp"},{"format","WEBP"},{"width",32},{"height",32}}}}}}}}});
            ok(QJsonObject{{"id","personal-set"},{"flags",4},{"emotes",emotes}});
        },[&]{return clock;});
    lookup.noteCosmeticAccount("930001", "fixtureuser", false);
    lookup.refreshOwn();
    EXPECT_EQ(userCalls,1);EXPECT_EQ(setCalls,1);
    ASSERT_TRUE(app.personalEmotes.getEmoteForTwitchUser("930001",EmoteName{"old"}));
    name="200";clock+=59999;lookup.refreshOwn();
    EXPECT_EQ(userCalls,1);EXPECT_FALSE(app.personalEmotes.getEmoteForTwitchUser("930001",EmoteName{"200"}));
    ++clock;lookup.refreshOwn();
    EXPECT_EQ(userCalls,2);EXPECT_EQ(setCalls,2);
    EXPECT_TRUE(app.personalEmotes.getEmoteForTwitchUser("930001",EmoteName{"200"}));
    EXPECT_FALSE(app.personalEmotes.getEmoteForTwitchUser("930001",EmoteName{"old"}));
    lookup.refreshOwn();EXPECT_EQ(userCalls,2);
    fail=true;clock+=60000;lookup.refreshOwn();
    EXPECT_EQ(userCalls,3);EXPECT_EQ(setCalls,2);
    EXPECT_TRUE(app.personalEmotes.getEmoteForTwitchUser("930001",EmoteName{"200"}));
    fail=false;empty=true;clock+=60000;lookup.refreshOwn();
    EXPECT_EQ(userCalls,4);EXPECT_EQ(setCalls,3);
    EXPECT_FALSE(app.personalEmotes.getEmoteForTwitchUser("930001",EmoteName{"200"}));
    lookup.setRefreshFixtureForTest({},{},{});
    lookup.setStorePath({});
}

TEST(IrcMessageHandler, SevenTVCosmeticAbsenceCancelsOnlyPendingPersonalDiscovery)
{
    MockApplication app(u"{}"_s);
    initializeHelix(&app.helix);
    app.settings.enableSevenTVPersonalEmotes = true;
    auto &lookup = SeventvPersonalLookup::instance();
    lookup.setStorePath(QDir(app.getPaths().settingsDirectory).filePath("seven-cross-lookup-fixture.json"));
    int calls = 0;
    lookup.setRefreshFixtureForTest([&](const QString &, auto, auto error) { ++calls; error(404); },
                                    [](const QString &, auto, auto) {},
                                    [] { return QDateTime::currentMSecsSinceEpoch(); });
    lookup.noteChatter("730001", "first");
    EXPECT_EQ(calls, 1);
    lookup.noteChatter("730002", "second");
    EXPECT_EQ(lookup.queued(), 1);
    lookup.noteCosmeticAccount("730002", "second", false);
    EXPECT_EQ(lookup.queued(), 0);
    lookup.noteChatter("730002", "second");
    EXPECT_EQ(lookup.queued(), 0);
    lookup.noteCosmeticAccount("730002", "second", true);
    EXPECT_EQ(lookup.queued(), 1);
    EXPECT_EQ(calls, 1);
    lookup.setRefreshFixtureForTest({}, {}, {});
    lookup.setStorePath({});
}

TEST(IrcMessageHandler, DuplicateChannelPointRewardIrcMessageIgnored)
{
    MockApplication app(u"{}"_s);
    auto channel = std::make_shared<TwitchChannel>("pajlada");
    TwitchChannelTestAccess::setRoomId(*channel, u"11148817"_s);

    const auto rewardRedemption = QJsonObject{{
        {u"channel_id"_s, u"11148817"_s},
        {u"id"_s, u"redemption-1"_s},
        {u"user"_s,
         QJsonObject{
             {u"id"_s, u"129546453"_s},
             {u"login"_s, u"nerixyz"_s},
             {u"display_name"_s, u"nerixyz"_s},
         }},
        {u"reward"_s,
         {{
             {u"channel_id"_s, u"11148817"_s},
             {u"cost"_s, 1},
             {u"id"_s, u"31a2344e-0fce-4229-9453-fb2e8b6dd02c"_s},
             {u"is_user_input_required"_s, true},
             {u"title"_s, u"my reward"_s},
         }}},
    }};

    const QByteArray raw =
        "@tmi-sent-ts=1726662938032;subscriber=1;"
        "id=87af876f-5591-4a63-924f-46f465ecd3c4;"
        "room-id=11148817;user-id=129546453;display-name=nerixyz;"
        "badges=subscriber/24;badge-info=subscriber/27;color=#FF0000;"
        "flags=;user-type=;emotes=;"
        "custom-reward-id=31a2344e-0fce-4229-9453-fb2e8b6dd02c "
        ":nerixyz!nerixyz@nerixyz.tmi.twitch.tv PRIVMSG #pajlada "
        ":reward 1";

    auto parse = [&] {
        auto *ircMessage = Communi::IrcMessage::fromData(raw, nullptr);
        ASSERT_NE(ircMessage, nullptr);
        IrcMessageHandler::parseMessageInto(ircMessage, *channel,
                                            channel.get());
        delete ircMessage;
    };

    parse();
    EXPECT_EQ(channel->countMessages(), 1);
    ASSERT_NE(channel->getLastMessage(), nullptr);
    EXPECT_EQ(channel->getLastMessage()->reward, nullptr);

    parse();
    EXPECT_EQ(channel->countMessages(), 1);

    channel->addChannelPointReward(ChannelPointReward(rewardRedemption));
    EXPECT_EQ(channel->countMessages(), 1);
    ASSERT_NE(channel->getLastMessage(), nullptr);
    ASSERT_NE(channel->getLastMessage()->reward, nullptr);
    EXPECT_EQ(channel->getLastMessage()->reward->title, "my reward");
}

#ifdef NOCTIS_WITH_AUTOMATION
namespace {

void drainModerationIo()
{
    auto &io = chatterino::automoderation::ActionIo::instance();
    // First deliver durable reservations, then writes queued by mock Helix.
    for (int step = 0; step < 2; ++step)
    {
        ASSERT_TRUE(io.pool.waitForDone(5000));
        QCoreApplication::sendPostedEvents(&io.receiver, QEvent::MetaCall);
    }
}

QJsonObject readModerationData(QFile &settings)
{
    drainModerationIo();
    auto doc = QJsonDocument::fromJson(settings.readAll()).object();
    chatterino::automoderation::ActionLog file(settings.fileName());
    chatterino::automoderation::ActionHistory state;
    EXPECT_TRUE(file.load(doc.value("journal").toArray(), state));
    QJsonArray rows;
    for (const auto &id : std::as_const(state.order))
    {
        rows.append(state.entries.value(id));
    }
    doc.insert("journal", rows);
    return doc;
}

}  // namespace

TEST(IrcMessageHandler, HeldAutoModBanRequiresVerifiedRoleAndDeduplicatesApproval)
{
    using namespace automoderation;
    MockApplication app(QString::fromUtf8(SETTINGS_DEFAULT));
    initializeHelix(&app.helix);
    auto &accounts=app.accounts.twitch;
    accounts.accounts.append(std::make_shared<TwitchAccount>("heldmoderator","","","730201"));
    accounts.load();
    accounts.currentUsername="heldmoderator";
    auto module = std::unique_ptr<ModeratorAutoReplies>(&ModeratorAutoReplies::instance());
    moderator::Policy policy;
    policy.revision=1;policy.version="1.0.0";policy.expires=QDateTime::currentDateTimeUtc().addDays(1);
    policy.allowed={"730201"};policy.source="noctis-native-v1";
    ModeratorAutoRepliesTestAccess::configure(*module,policy,"730201",{"heldfixture"},"heldfixture");
    auto channel=std::make_shared<TwitchChannel>("heldfixture");
    TwitchChannelTestAccess::setRoomId(*channel,"730202");
    TwitchChannelTestAccess::setMod(*channel,true);
    app.twitch.mockChannels["heldfixture"]=channel;
    ASSERT_TRUE(permittedAutoModeration(*channel));
    const Config config{"730202",true,false,{"excluded"},{
        {Kind::Words,"p",{},600,"fixture held ban",true,WordBanAction,{},MatchMode::WholeWord},
        {Kind::Words,"delete fixture",{},600,"",true,WordDeleteAction,{}},
        {Kind::Words,"timeout fixture",{},42,"fixture held timeout",true}
    }};
    const auto path=QDir(app.getPaths().settingsDirectory).filePath("noctis-auto-moderation-730201.json");
    {
        QFile file(path);
        ASSERT_TRUE(file.open(QIODevice::WriteOnly));
        file.write(QJsonDocument(QJsonObject{{"schema",1},{"channels",QJsonObject{{"heldfixture",encode(config)}}},{"journal",QJsonArray{}}}).toJson());
    }
    const QString id="534955fe-feea-4a0a-83c6-172acbd96961";
    const QString vipId="534955fe-feea-4a0a-83c6-172acbd96962";
    const QJsonArray mods{QJsonObject{{"id","730201"},{"login","heldmoderator"}}};
    const QJsonArray vips{QJsonObject{{"id","730204"},{"login","heldvip"}}};
    int rosterCalls=0, bans=0, deletions=0, timeouts=0;
    setAutoModerationRoleFetcherForTesting([&](const QString &name,auto success,auto) {
        EXPECT_EQ(name,"heldfixture"); ++rosterCalls; success(mods,vips);
    });
    EXPECT_CALL(app.helix,getUserById(QString("730203"),testing::_,testing::_))
        .Times(4)
        .WillRepeatedly([](auto,auto done,auto){done(HelixUser(QJsonObject{{"id","730203"},{"login","helduser"},{"type",""}}));});
    EXPECT_CALL(app.helix,getUserById(QString("730204"),testing::_,testing::_))
        .WillOnce([](auto,auto done,auto){done(HelixUser(QJsonObject{{"id","730204"},{"login","heldvip"},{"type",""}}));});
    EXPECT_CALL(app.helix,banUser(QString("730202"),QString("730201"),QString("730203"),
            std::optional<int>{},QString("fixture held ban"),testing::_,testing::_))
        .WillOnce([&](auto,auto,auto,auto,auto,auto done,auto){++bans;done();});
    EXPECT_CALL(app.helix,deleteChatMessages(testing::_,testing::_,testing::_,testing::_,testing::_)).Times(0);
    auto observe=[&](QString messageId,QString sender,QString loginName,QString text,qint64 age=0){
        const auto now=QDateTime::currentMSecsSinceEpoch();
        if (messageId != id)
            heldqueue::hold("730202","730201","automod_" + messageId,{{},sender,text,{},{}});
        observeAutoModerationHeldMessage(*channel,"730202",sender,loginName,messageId,text,now-age,now);
        drainModerationIo();
    };
    observe(id,"730203","helduser","apple");
    EXPECT_EQ(bans,0);
    // Exercise the actual EventSub adapter, including a nine-digit timestamp.
    QString time=QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    time.insert(time.size()-1,QStringLiteral("123456"));
    const QJsonObject event{
        {"broadcaster_user_id","730202"},{"broadcaster_user_login","heldfixture"},
        {"broadcaster_user_name","heldfixture"},{"user_id","730203"},
        {"user_login","helduser"},{"user_name","helduser"},{"message_id",id},
        {"held_at",time},{"reason","automod"},
        {"automod",QJsonObject{{"category","swearing"},{"level",1},{"boundaries",QJsonArray{}}}},
        {"blocked_term",QJsonValue::Null},
        {"message",QJsonObject{{"text","p!"},{"fragments",QJsonArray{QJsonObject{{"text","p!"},{"type","text"}}}}}}
    };
    using Payload=eventsub::lib::payload::automod_message_hold::v2::Payload;
    Payload payload{};
    payload.event=boost::json::value_to<decltype(payload.event)>(
        boost::json::parse(QJsonDocument(event).toJson(QJsonDocument::Compact).toStdString()));
    eventsub::Connection connection;
    eventsub::lib::messages::Metadata metadata{};
    metadata.messageTimestamp=std::chrono::system_clock::now();
    eventsub::Connection previous;
    previous.markRequestSubscribed({"automod.message.hold", "2", "730200", {}});
    previous.onAutomodMessageHold(metadata, payload);
    EXPECT_EQ(heldqueue::pendingCount("730202", "730200"), 0);
    EXPECT_EQ(rosterCalls, 0);
    connection.markRequestSubscribed({"automod.message.hold", "2", "730201", {}});
    connection.onAutomodMessageHold(metadata,payload);
    // Duplicate arrival before the durable reservation callback must
    // neither dispatch early nor perform a second role lookup.
    EXPECT_EQ(bans, 0);
    observe(id,"730203","helduser","p");
    drainModerationIo();
    EXPECT_EQ(bans,1);
    EXPECT_EQ(rosterCalls,1);
    observe(id,"730203","helduser","p");
    const auto raw="@id="+id.toUtf8()+";room-id=730202;user-id=730203;badges=;tmi-sent-ts="+
        QByteArray::number(QDateTime::currentMSecsSinceEpoch())+
        " :helduser!helduser@helduser.tmi.twitch.tv PRIVMSG #heldfixture :p";
    std::unique_ptr<Communi::IrcMessage> irc(Communi::IrcMessage::fromData(raw,nullptr));
    VectorMessageSink sink(channel->sinkTraits());
    IrcMessageHandler::parsePrivMessageInto(dynamic_cast<Communi::IrcPrivateMessage *>(irc.get()),sink,channel.get(),true);
    drainModerationIo();
    EXPECT_EQ(bans,1);
    QThread::msleep(1050);
    observe(vipId,"730204","heldvip","p");
    EXPECT_EQ(bans,1);
    EXPECT_EQ(rosterCalls,2);
    observe("534955fe-feea-4a0a-83c6-172acbd96963","730203","helduser","p",31000);
    EXPECT_EQ(bans,1);
    const QString deleteId = "534955fe-feea-4a0a-83c6-172acbd96964";
    EXPECT_CALL(app.helix,manageAutoModMessages(QString("730201"),deleteId,
        QString("DENY"),testing::_,testing::_))
        .WillOnce([&](auto,auto,auto,auto done,auto){++deletions;done();});
    EXPECT_CALL(app.helix,banUser(QString("730202"),QString("730201"),QString("730203"),
        std::optional<int>{42},QString("fixture held timeout"),testing::_,testing::_))
        .WillOnce([&](auto,auto,auto,auto,auto,auto done,auto){++timeouts;done();});
    QThread::msleep(1050);
    observe(deleteId,"730203","helduser","delete fixture");
    observe(deleteId,"730203","helduser","delete fixture");
    EXPECT_EQ(deletions,1);
    QThread::msleep(1050);
    observe("534955fe-feea-4a0a-83c6-172acbd96965","730203","helduser","timeout fixture");
    EXPECT_EQ(timeouts,1);
    EXPECT_EQ(rosterCalls,4);
    const QString cancelled = "534955fe-feea-4a0a-83c6-172acbd96966";
    const auto now = QDateTime::currentMSecsSinceEpoch();
    heldqueue::hold("730202","730201","automod_" + cancelled,{{},"730203","p",{},{}});
    observeAutoModerationHeldMessage(*channel,"730202","730203","helduser",cancelled,"p",now,now);
    heldqueue::resolve("730202","730201","automod_" + cancelled);
    drainModerationIo();
    EXPECT_EQ(rosterCalls,5);
    EXPECT_EQ(bans,1);
    heldqueue::feeds().remove({"730202", "730201"});
    setAutoModerationRoleFetcherForTesting({});
    QFile file(path);
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    const auto entries=readModerationData(file)["journal"].toArray();
    ASSERT_EQ(entries.size(),5);
    EXPECT_EQ(entries[4].toObject()["status"].toString(),"Action canceled");
    EXPECT_EQ(entries[0].toObject()["status"].toString(),"Action confirmed");
    EXPECT_EQ(entries[1].toObject()["status"].toString(),"Protected or excluded target");
    EXPECT_EQ(entries[2].toObject()["status"].toString(),"Action confirmed");
    EXPECT_TRUE(entries[2].toObject()["wordDelete"].toBool());
    EXPECT_EQ(entries[3].toObject()["status"].toString(),"Action confirmed");
    EXPECT_FALSE(entries[3].toObject()["wordBan"].toBool());
    EXPECT_FALSE(entries[3].toObject()["wordDelete"].toBool());

    for (int n = 0; n < 8; ++n)
    {
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }
}

TEST(IrcMessageHandler, ModuleV3HotUpdateKeepsMatchersAndOnlyBuiltInActions)
{
    using namespace automoderation;
    const auto packages=qEnvironmentVariable("NOCTIS_MODERATOR_API3_PACKAGES");
    if(packages.isEmpty())GTEST_SKIP()<<"Local signed API 3 packages not provided";
    auto package=[&](const QString &name) {
        QFile file(QDir(packages).filePath(name));
        return file.open(QIODevice::ReadOnly)?file.readAll():QByteArray{};
    };
    const auto first=package("NoctisModerator-3.0.0.json");
    const auto next=package("NoctisModerator-3.1.0.json");
    ASSERT_FALSE(first.isEmpty());
    ASSERT_FALSE(next.isEmpty());
    MockApplication app(QString::fromUtf8(SETTINGS_DEFAULT));
    initializeHelix(&app.helix);
    auto &accounts=app.accounts.twitch;
    accounts.accounts.append(std::make_shared<TwitchAccount>("modulemoderator","","","730301"));
    accounts.load();
    accounts.currentUsername="modulemoderator";
    auto module = std::unique_ptr<ModeratorAutoReplies>(&ModeratorAutoReplies::instance());
    moderator::Policy policy;
    policy.revision=1;policy.version="1.0.0";policy.expires=QDateTime::currentDateTimeUtc().addDays(1);
    policy.allowed={"730301"};policy.source="noctis-native-v1";
    ModeratorAutoRepliesTestAccess::configure(*module,policy,"730301",{"modulefixture"},"modulefixture");
    auto channel=std::make_shared<TwitchChannel>("modulefixture");
    TwitchChannelTestAccess::setRoomId(*channel,"730302");
    TwitchChannelTestAccess::setMod(*channel,true);
    app.twitch.mockChannels["modulefixture"]=channel;
    ASSERT_TRUE(permittedAutoModeration(*channel));
    const Config config{"730302",true,false,{},{
        {Kind::Words,"p",{},600,"fixture ban",true,WordBanAction,{},MatchMode::Substring,"exact-case"},
        {Kind::Words,"ping test",{},600,"",true,WordDeleteAction,{},MatchMode::Substring,"any-word"},
        {Kind::Words,"legacy fixture",{},600,"",false,"held-only-ban",{}}
    }};
    const auto path=QDir(app.getPaths().settingsDirectory).filePath("noctis-auto-moderation-730301.json");
    {
        QFile file(path);
        ASSERT_TRUE(file.open(QIODevice::WriteOnly));
        file.write(QJsonDocument(QJsonObject{{"schema",1},{"channels",QJsonObject{{"modulefixture",encode(config)}}},{"journal",QJsonArray{}}}).toJson());
    }
    const QString heldId="534955fe-feea-4a0a-83c6-172acbd96971";
    const QString deleteId="534955fe-feea-4a0a-83c6-172acbd96972";
    int bans=0,deletions=0,rosters=0;
    setAutoModerationRoleFetcherForTesting([&](const QString &,auto success,auto) {
        ++rosters;success(QJsonArray{QJsonObject{{"id","730301"},{"login","modulemoderator"}}},QJsonArray{});
    });
    EXPECT_CALL(app.helix,getUserById(QString("730303"),testing::_,testing::_))
        .WillOnce([](auto,auto done,auto){done(HelixUser(QJsonObject{{"id","730303"},{"login","moduleuser"},{"type",""}}));});
    EXPECT_CALL(app.helix,banUser(QString("730302"),QString("730301"),QString("730303"),
        std::optional<int>{},QString("fixture ban"),testing::_,testing::_))
        .WillOnce([&](auto,auto,auto,auto,auto,auto done,auto){++bans;done();});
    EXPECT_CALL(app.helix,deleteChatMessages(QString("730302"),QString("730301"),deleteId,testing::_,testing::_))
        .WillOnce([&](auto,auto,auto,auto done,auto){++deletions;done();});
    auto held=[&](QString text) {
        const auto now=QDateTime::currentMSecsSinceEpoch();
        heldqueue::hold("730302","730301","automod_" + heldId,{{},"730303",text,{},{}});
        observeAutoModerationHeldMessage(*channel,"730302","730303","moduleuser",heldId,text,now,now);
        drainModerationIo();
    };
    auto incoming=[&](QString id,QByteArray text){
        const auto raw="@id="+id.toUtf8()+";room-id=730302;user-id=730303;badges=;tmi-sent-ts="+
            QByteArray::number(QDateTime::currentMSecsSinceEpoch())+
            " :moduleuser!moduleuser@moduleuser.tmi.twitch.tv PRIVMSG #modulefixture :"+text;
        std::unique_ptr<Communi::IrcMessage> irc(Communi::IrcMessage::fromData(raw,nullptr));
        VectorMessageSink sink(channel->sinkTraits());
        IrcMessageHandler::parsePrivMessageInto(dynamic_cast<Communi::IrcPrivateMessage *>(irc.get()),sink,channel.get(),true);
        drainModerationIo();
    };
    held("p"); // definition unavailable; no fallback or network lookup
    EXPECT_EQ(bans,0);
    // Signed modules are process-wide. Other fixtures start from the built-in
    // bundle and must never need to downgrade an installed package.
    QScopedValueRollback<moderatorextension::Store> restoreModule(moderatorextension::store());
    ASSERT_EQ(moderatorextension::store().offer(first),moderatorextension::Store::Result::Activated);
    held("P"); // signed matching definition is case-sensitive
    EXPECT_EQ(bans,0);
    held("p");
    EXPECT_EQ(bans,1);
    EXPECT_EQ(rosters,1);
    incoming(heldId,"p");
    EXPECT_EQ(bans,1);
    QTimer::singleShot(0,[&]{
        auto *dialog=automationdialog::current();
        ASSERT_NE(dialog,nullptr);
        auto *table=dialog->findChild<QTableWidget *>("AutoModerationWords");
        ASSERT_NE(table,nullptr);
        auto *mode=qobject_cast<QComboBox *>(table->cellWidget(0,6));
        auto *action=qobject_cast<QComboBox *>(table->cellWidget(0,2));
        ASSERT_TRUE(mode && action);
        EXPECT_EQ(mode->currentData(Qt::UserRole+1).toString(),"exact-case");
        EXPECT_EQ(action->currentData(Qt::UserRole+1).toString(),WordBanAction);
        EXPECT_EQ(action->count(),3);
        EXPECT_EQ(action->findData("held-only-ban",Qt::UserRole+1),-1);
        auto *legacy = qobject_cast<QComboBox *>(table->cellWidget(2,2));
        ASSERT_NE(legacy,nullptr);
        EXPECT_EQ(legacy->count(),3);
        EXPECT_EQ(legacy->currentIndex(),-1);
        EXPECT_FALSE(table->item(2,0)->flags().testFlag(Qt::ItemIsUserCheckable));
        legacy->setCurrentIndex(1);
        EXPECT_TRUE(table->item(2,0)->flags().testFlag(Qt::ItemIsUserCheckable));
        EXPECT_EQ(table->item(2,0)->checkState(),Qt::Unchecked);
        QCoreApplication::processEvents();
        EXPECT_GE(table->columnWidth(2), action->sizeHint().width());
        EXPECT_GE(table->columnWidth(6), mode->sizeHint().width());
        EXPECT_GE(table->columnWidth(3), table->cellWidget(0,3)->sizeHint().width());
        EXPECT_TRUE(table->isColumnHidden(5));
        auto *reason=table->item(0,4);
        const auto initialReason=reason->text();
        table->scrollToItem(reason);
        table->openPersistentEditor(reason);
        QCoreApplication::processEvents();
        const auto editors=table->viewport()->findChildren<QLineEdit *>(QString{},Qt::FindDirectChildrenOnly);
        ASSERT_EQ(editors.size(),1);
        editors.first()->setText(QString(150,u'W'));
        QCoreApplication::processEvents();
        EXPECT_TRUE(table->visualItemRect(reason).contains(editors.first()->geometry()));
        editors.first()->setText(initialReason);
        table->closePersistentEditor(reason);
        EXPECT_EQ(mode->findData("any-word",Qt::UserRole+1),-1);
        EXPECT_EQ(moderatorextension::store().offer(next),moderatorextension::Store::Result::Deferred);
        EXPECT_EQ(moderatorextension::active().revision,5);
        EXPECT_EQ(mode->findData("any-word",Qt::UserRole+1),-1);
        dialog->reject();
    });
    openAutoModeration(nullptr);
    EXPECT_EQ(moderatorextension::active().revision,6);
    QTimer::singleShot(0,[&]{
        auto *dialog=automationdialog::current();
        ASSERT_NE(dialog,nullptr);
        auto *table=dialog->findChild<QTableWidget *>("AutoModerationWords");
        ASSERT_NE(table,nullptr);
        auto *mode=qobject_cast<QComboBox *>(table->cellWidget(1,6));
        auto *action=qobject_cast<QComboBox *>(table->cellWidget(1,2));
        ASSERT_TRUE(mode && action);
        EXPECT_EQ(mode->currentData(Qt::UserRole+1).toString(),"any-word");
        EXPECT_EQ(action->currentData(Qt::UserRole+1).toString(),WordDeleteAction);
        EXPECT_TRUE(mode->findData("exact-case",Qt::UserRole+1)>=0);
        auto *save=dialog->findChild<QPushButton *>("SaveRules");
        ASSERT_NE(save,nullptr);
        save->click(); // unchanged selections; no confirmation necessary
        dialog->reject();
    });
    openAutoModeration(nullptr);
    QThread::msleep(1050);
    incoming(deleteId,"pingpong");
    EXPECT_EQ(deletions,0);
    incoming(deleteId,"hello PING!");
    EXPECT_EQ(deletions,1);
    incoming(deleteId,"ping");
    EXPECT_EQ(deletions,1);
    setAutoModerationRoleFetcherForTesting({});
    QFile journal(path);
    ASSERT_TRUE(journal.open(QIODevice::ReadOnly));
    const auto doc=readModerationData(journal);
    const auto saved=decode(doc["channels"].toObject()["modulefixture"].toObject());
    ASSERT_TRUE(saved);
    EXPECT_EQ(encode(*saved),encode(config));
    const auto entries=doc["journal"].toArray();
    ASSERT_EQ(entries.size(),2);
    EXPECT_TRUE(entries[0].toObject()["wordBan"].toBool());
    EXPECT_TRUE(entries[1].toObject()["wordDelete"].toBool());
    EXPECT_EQ(entries[0].toObject()["status"].toString(),"Action confirmed");
    EXPECT_EQ(entries[1].toObject()["status"].toString(),"Action confirmed");
}

TEST(IrcMessageHandler, AutoModerationGroupsSaveAndOrganizeMoreThanOneHundredRules)
{
    const auto previousLanguage = activeUiLanguage();
    const auto restoreLanguage = qScopeGuard([&] { initializeUiLanguage(previousLanguage); });
    if (qEnvironmentVariableIsSet("NOCTIS_NAV_RU"))
        initializeUiLanguage("ru");
    using namespace automoderation;
    MockApplication app(QString::fromUtf8(SETTINGS_DEFAULT));
    initializeHelix(&app.helix);
    auto &accounts = app.accounts.twitch;
    accounts.accounts.append(
        std::make_shared<TwitchAccount>("groups_fixture", "", "", "730501"));
    accounts.load();
    accounts.currentUsername = "groups_fixture";
    ASSERT_EQ(accounts.getCurrent()->getUserId(), "730501");

    auto module = std::unique_ptr<ModeratorAutoReplies>(&ModeratorAutoReplies::instance());
    moderator::Policy policy;
    policy.revision = 1;
    policy.version = "1.0.0";
    policy.expires = QDateTime::currentDateTimeUtc().addDays(1);
    policy.allowed = {"730501"};
    policy.source = "noctis-native-v1";

    auto first = std::make_shared<TwitchChannel>("fixture_groups_a");
    auto second = std::make_shared<TwitchChannel>("fixture_groups_b");
    TwitchChannelTestAccess::setRoomId(*first, "730502");
    TwitchChannelTestAccess::setRoomId(*second, "730503");
    for (const auto &channel : {first, second})
    {
        TwitchChannelTestAccess::setMod(*channel, true);
        app.twitch.mockChannels[channel->getName()] = channel;
    }
    ModeratorAutoRepliesTestAccess::configure(*module, policy, "730501",
        {first->getName(), second->getName()}, first->getName());
    ASSERT_TRUE(permittedAutoModeration(*first));
    ASSERT_TRUE(permittedAutoModeration(*second));

    Config legacy{"730502", true, true, {}, {}};
    for (int i = 0; i < 100; ++i)
        legacy.rules.append(Rule{Kind::Words, QString("fixture-rule-%1").arg(i)});
    legacy.rules.insert(1, Rule{Kind::RewardTimeout,
        "313969fe-cc9f-4a0a-83c6-172acbd96957", "Fixture reward"});
    const auto path = QDir(app.getPaths().settingsDirectory)
        .filePath("noctis-auto-moderation-730501.json");
    {
        QFile file(path);
        ASSERT_TRUE(file.open(QIODevice::WriteOnly));
        const auto bytes = QJsonDocument(QJsonObject{
            {"schema", 1}, {"channels", QJsonObject{{first->getName(), encode(legacy)}}},
            {"journal", QJsonArray{}},
        }).toJson();
        ASSERT_EQ(file.write(bytes), bytes.size());
    }
    const auto readSaved = [&]() -> std::optional<Config> {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly))
            return std::nullopt;
        return decode(readModerationData(file)
                          .value("channels").toObject()
                          .value(first->getName()).toObject());
    };

    QTimer::singleShot(0, [&] {
        auto *dialog = automationdialog::current();
        ASSERT_NE(dialog, nullptr);
        const auto close = qScopeGuard([dialog] { dialog->reject(); });
        auto *words = dialog->findChild<QTableWidget *>("AutoModerationWords");
        auto *filter = dialog->findChild<QComboBox *>("AutoModerationWordGroup");
        auto *channel = dialog->findChild<QComboBox *>("AutoModerationChannel");
        auto *groups = dialog->findChild<QPushButton *>("AutoModerationGroups");
        auto *add = dialog->findChild<QPushButton *>("AutoModerationAddWord");
        auto *save = dialog->findChild<QPushButton *>("SaveRules");
        ASSERT_TRUE(words && filter && channel && groups && add && save);
        auto *tabs = dialog->findChild<QTabWidget *>("AutoModerationTabs");
        auto *scroll = dialog->findChild<QScrollArea *>("AutoModerationScroll");
        auto *rewards = dialog->findChild<QTableWidget *>("AutoModerationRewards");
        auto *remove = dialog->findChild<QPushButton *>("AutoModerationRemoveWord");
        auto *refreshReward = dialog->findChild<QPushButton *>("AutoModerationRefreshRewards");
        auto *addReward = dialog->findChild<QPushButton *>("AutoModerationAddReward");
        auto *removeReward = dialog->findChild<QPushButton *>("AutoModerationRemoveReward");
        ASSERT_TRUE(tabs && scroll && rewards && remove && refreshReward && addReward && removeReward);
        const auto visible = [&](QWidget *button) {
            EXPECT_TRUE(button->isVisible());
            EXPECT_TRUE(button->visibleRegion().contains(button->rect()));
            EXPECT_FALSE(scroll->isAncestorOf(button));
        };
        visible(add);
        visible(remove);
        visible(save);

        const auto initialSize = dialog->size();
        dialog->resize(dialog->minimumSize());
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        visible(add);
        visible(remove);
        tabs->setCurrentWidget(rewards->parentWidget());
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        EXPECT_FALSE(add->isVisible());
        visible(refreshReward);
        visible(addReward);
        visible(removeReward);
        visible(save);
        tabs->setCurrentWidget(words->parentWidget());
        dialog->resize(initialSize);
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        EXPECT_FALSE(addReward->isVisible());
        visible(add);
        ASSERT_EQ(channel->currentText(), first->getName());
        ASSERT_EQ(words->rowCount(), 100);
        auto *searchBox = dialog->findChild<QLineEdit *>("AutomationRuleSearch");
        auto *sections = dialog->findChild<QComboBox *>("AutomationSections");
        const auto entries = dialog->findChildren<QPushButton *>("AutomationSection");
        ASSERT_TRUE(searchBox && sections);
        ASSERT_EQ(entries.size(), tabs->count());
        dialog->resize(1510, 760);
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        EXPECT_FALSE(sections->isVisible());
        EXPECT_TRUE(entries.first()->isVisible());
        for (auto *entry : entries)
        {
            for (auto *label : entry->findChildren<QLabel *>())
            {
                EXPECT_GE(label->width(), label->sizeHint().width());
                EXPECT_GE(label->height(), label->sizeHint().height());
            }
        }
        if (qEnvironmentVariableIsSet("NOCTIS_NAV_CAPTURE"))
            dialog->grab().save(qEnvironmentVariable("NOCTIS_NAV_CAPTURE") + "/moderation.png");
        entries.at(tabs->indexOf(rewards->parentWidget()))->click();
        EXPECT_EQ(tabs->currentWidget(), rewards->parentWidget());
        entries.at(tabs->indexOf(words->parentWidget()))->click();
        EXPECT_EQ(tabs->currentWidget(), words->parentWidget());
        searchBox->setText("FIXTURE-RULE-53");
        EXPECT_TRUE(words->isRowHidden(0));
        EXPECT_FALSE(words->isRowHidden(53));
        searchBox->setText("nothing matches");
        EXPECT_TRUE(words->isRowHidden(53));
        const auto original = words->item(53, 1)->text();
        words->item(53, 1)->setText(words->item(0, 1)->text());
        tabs->setCurrentWidget(rewards->parentWidget());
        save->click();
        EXPECT_EQ(tabs->currentWidget(), words->parentWidget());
        EXPECT_EQ(words->currentRow(), 53);
        EXPECT_TRUE(searchBox->text().isEmpty());
        EXPECT_FALSE(words->isRowHidden(53));
        words->item(53, 1)->setText(original);
        searchBox->clear();
        EXPECT_FALSE(words->isRowHidden(0));
        dialog->resize(dialog->minimumSize());
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        EXPECT_TRUE(sections->isVisible());
        EXPECT_FALSE(entries.first()->isVisible());
        visible(add);
        visible(save);
        dialog->resize(initialSize);
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        EXPECT_EQ(filter->count(), 2);

        const auto groupAction = [&](const char *name) -> QAction * {
            auto *menu = dialog->findChild<QMenu *>("AutoModerationGroupMenu");
            if (!menu)
                return nullptr;
            QMetaObject::invokeMethod(menu, "aboutToShow", Qt::DirectConnection);
            for (auto *action : menu->actions())
                if (action->objectName() == QString::fromLatin1(name))
                    return action;
            return nullptr;
        };
        const auto enterName = [&](QAction *action, const QString &name) {
            ASSERT_NE(action, nullptr);
            ASSERT_TRUE(action->isEnabled());
            QTimer::singleShot(0, dialog, [dialog, name] {
                auto *prompt = dialog->findChild<QInputDialog *>("AutoModerationGroupName");
                ASSERT_NE(prompt, nullptr);
                prompt->setTextValue(name);
                prompt->accept();
            });
            action->trigger();
        };
        QTimer::singleShot(3500, dialog, [dialog] {
            auto *prompt = dialog->findChild<QInputDialog *>("AutoModerationGroupName");
            if (prompt && prompt->isVisible())
                prompt->reject();
        });
        const auto groupName = QStringLiteral("Смайлики");
        enterName(groupAction("AutoModerationCreateGroup"), groupName);
        ASSERT_GE(filter->findText(groupName), 2);
        filter->setCurrentIndex(0);
        words->setCurrentCell(0, 1);
        words->selectRow(0);
        auto *move = groupAction("AutoModerationMoveToGroup");
        ASSERT_TRUE(move && move->menu());
        QAction *moveHere = nullptr;
        for (auto *action : move->menu()->actions())
            if (action->data().toString() == groupName)
                moveHere = action;
        ASSERT_NE(moveHere, nullptr);
        moveHere->trigger();
        filter->setCurrentIndex(filter->findText(groupName));
        EXPECT_FALSE(words->isRowHidden(0));
        EXPECT_TRUE(words->isRowHidden(1));

        add->click();
        ASSERT_EQ(words->rowCount(), 101);
        constexpr int emoteRow = 100;
        EXPECT_FALSE(words->isRowHidden(emoteRow));
        words->setCurrentCell(emoteRow, 2);
        words->item(emoteRow, 1)->setText("FixtureEmote");
        words->item(emoteRow, 0)->setCheckState(Qt::Checked);
        auto *action = qobject_cast<QComboBox *>(words->cellWidget(emoteRow, 2));
        auto *mode = qobject_cast<QComboBox *>(words->cellWidget(emoteRow, 6));
        ASSERT_TRUE(action && mode);
        const int deleteIndex = action->findData(QString::fromLatin1(WordDeleteAction), Qt::UserRole + 1);
        ASSERT_GE(deleteIndex, 0);
        action->setCurrentIndex(deleteIndex);
        mode->setCurrentIndex(mode->findData(int(MatchMode::WholeWord)));

        const auto renamed = QStringLiteral("Смайлики канала");
        enterName(groupAction("AutoModerationRenameGroup"), renamed);
        EXPECT_EQ(filter->currentText(), renamed);
        if (const auto shot = qEnvironmentVariable("NOCTIS_AUTOMOD_GROUPS_SCREENSHOT"); !shot.isEmpty())
            EXPECT_TRUE(dialog->grab().save(shot));
        channel->setCurrentText(second->getName());
        EXPECT_EQ(filter->count(), 2);
        EXPECT_EQ(words->rowCount(), 0);
        channel->setCurrentText(first->getName());
        EXPECT_EQ(words->rowCount(), 101);
        ASSERT_GE(filter->findText(renamed), 2);
        save->click();

        const auto persisted = readSaved();
        ASSERT_TRUE(persisted);
        ASSERT_EQ(persisted->rules.size(), 102);
        EXPECT_EQ(persisted->groups, QStringList{renamed});
        EXPECT_EQ(persisted->rules.front().trigger, "fixture-rule-0");
        EXPECT_EQ(persisted->rules[1].kind, Kind::RewardTimeout);
        EXPECT_EQ(persisted->rules.front().group, renamed);
        EXPECT_EQ(persisted->rules.back().group, renamed);
        const auto matching = match(*persisted, "hello FixtureEmote!", {});
        ASSERT_TRUE(matching);
        EXPECT_TRUE(isWordDelete(*matching));
        EXPECT_FALSE(match(*persisted, "FixtureEmoteExtra", {}));

        filter->setCurrentIndex(filter->findText(renamed));
        auto *removeGroup = groupAction("AutoModerationRemoveGroup");
        ASSERT_TRUE(removeGroup && removeGroup->isEnabled());
        removeGroup->trigger();
        EXPECT_EQ(filter->count(), 2);
        EXPECT_EQ(words->rowCount(), 101);
        save->click();
        const auto ungrouped = readSaved();
        ASSERT_TRUE(ungrouped);
        EXPECT_TRUE(ungrouped->groups.isEmpty());
        ASSERT_EQ(ungrouped->rules.size(), 102);
        EXPECT_TRUE(ungrouped->rules.front().group.isEmpty());
        EXPECT_TRUE(ungrouped->rules.back().group.isEmpty());
        EXPECT_TRUE(isWordDelete(ungrouped->rules.back()));
    });
    openAutoModeration(nullptr, [&](const QString &name, auto success, auto) {
        GqlChannelPointRewards result;
        result.channelId = name == first->getName() ? first->roomId() : second->roomId();
        success(std::move(result));
    });
}

TEST(IrcMessageHandler, AntiSpamLiveChatWarningsActionsAndEditor)
{
    using namespace automoderation;
    MockApplication app(QString::fromUtf8(SETTINGS_DEFAULT));
    initializeHelix(&app.helix);
    auto &accounts = app.accounts.twitch;
    accounts.accounts.append(std::make_shared<TwitchAccount>("spamfixture", "", "", "730801"));
    accounts.load();
    accounts.currentUsername = "spamfixture";
    const auto room = [&](const QString &name, const QString &id, bool mod) {
        auto ch = std::make_shared<TwitchChannel>(name);
        TwitchChannelTestAccess::setRoomId(*ch, id);
        TwitchChannelTestAccess::setMod(*ch, mod);
        app.twitch.mockChannels[name] = ch;
        return ch;
    };
    const auto language = activeUiLanguage();
    const auto restoreLanguage = qScopeGuard([language] { initializeUiLanguage(language); });
    initializeUiLanguage("ru");
    auto live = room("spam_a", "730802", true);
    auto guest = room("spam_b", "730803", false);
    auto banned = room("spam_c", "730804", true);
    auto deleted = room("spam_d", "730805", true);
    auto test = room("spam_e", "730806", true);
    for (auto &ch : {live, banned, guest})
        ch->setSeventvEmotes(makeEmotes(Emote{.name = {u"mad"_s}}));
    app.seventvEmotes.setGlobalEmotes(makeEmotes(Emote{.name = {u"global7"_s}}));
    auto module = std::unique_ptr<ModeratorAutoReplies>(&ModeratorAutoReplies::instance());
    moderator::Policy policy;
    policy.revision = 1;
    policy.version = "1.0.0";
    policy.expires = QDateTime::currentDateTimeUtc().addDays(1);
    policy.allowed = {"730801"};
    policy.source = "noctis-native-v1";
    ModeratorAutoRepliesTestAccess::configure(*module, policy, "730801",
        {live->getName(), guest->getName(), banned->getName(), deleted->getName(), test->getName()}, live->getName());

    Config config{"730802", true, false, {"excluded"}};
    config.spam.warn = config.spam.punish = true;
    config.spam.warning = "@{user} stop {count}/{seconds}";
    config.spam.reason = "spam";
    QJsonObject rooms{{live->getName(), encode(config)}};
    config.roomId = guest->roomId();
    config.rules.append(Rule{Kind::Words, "repeat"});
    rooms.insert(guest->getName(), encode(config));
    config.rules.clear();
    config.dryRun = true;
    config.roomId = test->roomId();
    rooms.insert(test->getName(), encode(config));
    config.dryRun = config.spam.warn = false;
    config.spam.punishAt = 2;
    config.spam.ignoreSevenTVOnly = false;
    config.spam.action = SpamAction::Ban;
    config.roomId = banned->roomId();
    rooms.insert(banned->getName(), encode(config));
    config.spam.ignoreSevenTVOnly = true;
    config.spam.action = SpamAction::Delete;
    config.roomId = deleted->roomId();
    rooms.insert(deleted->getName(), encode(config));
    const auto path = QDir(app.getPaths().settingsDirectory)
                          .filePath("noctis-auto-moderation-730801.json");
    {
        QFile file(path);
        ASSERT_TRUE(file.open(QIODevice::WriteOnly));
        file.write(QJsonDocument(QJsonObject{{"schema",1},{"channels",rooms},
                                             {"journal",QJsonArray{}}}).toJson());
    }
    ASSERT_TRUE(permittedAutoModeration(*live));
    ASSERT_FALSE(permittedAutoModeration(*guest));
    QStringList warnings;
    for (const auto &ch : {live, guest, banned, deleted, test})
        std::ignore = ch->sendReplySignal.connect([&, name = ch->getName()](
            const QString &text, const QString &parent, bool &sent) {
            EXPECT_TRUE(parent.isEmpty());
            warnings.append(name + u'/' + checkedAutomaticText(text));
            sent = true;
        });

    int actions = 0;
    EXPECT_CALL(app.helix,banUser(QString("730802"),QString("730801"),QString("730810"),
                                  std::optional<int>(30),QString("spam"),testing::_,testing::_))
        .WillOnce([&](auto,auto,auto,auto,auto,auto done,auto){++actions;done();});
    EXPECT_CALL(app.helix,banUser(QString("730804"),QString("730801"),QString("730810"),
                                  std::optional<int>{},QString("spam"),testing::_,testing::_))
        .WillOnce([&](auto,auto,auto,auto,auto,auto done,auto){++actions;done();});
    const QByteArray id = "b73c4a5b-f0ca-4677-9023-172acbd96957";
    EXPECT_CALL(app.helix,deleteChatMessages(QString("730805"), QString("730801"),
                                            QString::fromUtf8(id),testing::_,testing::_))
        .WillOnce([&](auto,auto,auto,auto done,auto){++actions;done();});
    const auto post = [&](auto ch, QByteArray mid, QByteArray login = "viewer",
                          QByteArray user = "730810", QByteArray extra = "", QByteArray body = {}) {
        if (body.isEmpty())
            body = ch == live ? "mad hello" : ch == guest || ch == test ? "repeat" : "mad";
        const auto raw = "@id=" + mid + ";room-id=" + ch->roomId().toUtf8() +
            ";user-id=" + user + ";badges=" + extra + ";display-name=VieWer;tmi-sent-ts=" +
            QByteArray::number(QDateTime::currentMSecsSinceEpoch()) +
            " :" + login + "!" + login + "@" + login + ".tmi.twitch.tv PRIVMSG #" +
            ch->getName().toUtf8() + " :" + body;
        std::unique_ptr<Communi::IrcMessage> irc(Communi::IrcMessage::fromData(raw, nullptr));
        ASSERT_TRUE(irc);
        observeAutoModerationMessage(*ch, irc->tags(), QString::fromUtf8(login),
                                     QString::fromUtf8(body));
        drainModerationIo();
    };
    for (int i = 0; i < 6; ++i)
    {
        const auto key = QByteArray::number(i);
        post(live, "vip" + key, "vipuser", "730811", "vip/1");
        post(live, "excluded" + key, "excluded", "730812");
        post(live, "self" + key, "spamfixture", "730801");
        post(live, "old" + key, "viewer", "730810", ";historical=1");
        post(live, "shared" + key, "viewer", "730810", ";source-room-id=900");
        post(test, "test" + key);
    }
    EXPECT_TRUE(warnings.isEmpty());
    EXPECT_EQ(actions, 0);
    post(live, "before1");
    post(live, "before2");
    for (int i = 0; i < 6; ++i)
    {
        const auto key = QByteArray::number(i);
        post(live, "mad" + key, "viewer", "730810", {}, "mad");
        post(live, "combo" + key, "other", "730813", {}, " mad   global7 mad  ");
        post(guest, "global" + key, "viewer", "730810", {}, "global7");
    }
    EXPECT_TRUE(warnings.isEmpty());
    EXPECT_EQ(actions, 0);
    post(live, "one");
    post(live, "two");
    post(live, "other", "other", "730813");
    post(live, "one");
    EXPECT_TRUE(warnings.isEmpty());
    post(live, "three");
    post(live, "three");
    post(live, "four");
    EXPECT_EQ(warnings, QStringList({"spam_a/@VieWer stop 3/30"}));
    EXPECT_EQ(actions, 0);
    post(live, "five");
    post(live, "five");
    EXPECT_EQ(actions, 1);
    post(banned, "first");
    post(banned, "second");
    post(deleted, "first");
    post(deleted, id);
    EXPECT_EQ(actions, 3);
    TwitchChannelTestAccess::setMod(*guest, true);
    EXPECT_TRUE(permittedAutoModeration(*guest));
    TwitchChannelTestAccess::setMod(*guest, false);
    EXPECT_FALSE(permittedAutoModeration(*guest));
    for (int i = 0; i < 9; ++i)
        post(guest, "guest" + QByteArray::number(i));
    EXPECT_EQ(warnings.size(), 1);
    EXPECT_EQ(actions, 3);
    {
        QFile file(path);
        ASSERT_TRUE(file.open(QIODevice::ReadOnly));
        const auto history = readModerationData(file).value("journal").toArray();
        QStringList results;
        for (const auto &value : history)
            if (value.toObject().value("channel").toString() == test->getName())
                results.append(value.toObject().value("status").toString());
        EXPECT_EQ(results, QStringList({"Test: would warn", "Test: would perform action"}));
    }

    QTimer::singleShot(0, [&] {
        auto *dialog = automationdialog::current();
        ASSERT_NE(dialog, nullptr);
        const auto close = qScopeGuard([dialog] { dialog->reject(); });
        auto *tabs = dialog->findChild<QTabWidget *>("AutoModerationTabs");
        auto *picker = dialog->findChild<QComboBox *>("AutoModerationChannel");
        auto *warn = dialog->findChild<QSpinBox *>("AntiSpamWarnAt");
        auto *punish = dialog->findChild<QCheckBox *>("AntiSpamPunish");
        auto *save = dialog->findChild<QPushButton *>("SaveRules");
        auto *page = dialog->findChild<QScrollArea *>("AntiSpamScroll");
        auto *skip = dialog->findChild<QCheckBox *>("AntiSpamIgnoreSevenTVOnly");
        ASSERT_TRUE(tabs && picker && warn && punish && save && page && skip);
        EXPECT_TRUE(tabs->tabText(tabs->indexOf(page)).contains(uiText("Anti-spam (Test)")));
        EXPECT_EQ(picker->findText(guest->getName()), -1);
        tabs->setCurrentWidget(page);
        EXPECT_EQ(picker->findText(guest->getName()), -1);
        picker->setCurrentText(test->getName());
        EXPECT_TRUE(punish->isEnabled());
        EXPECT_EQ(warn->value(), 3);
        warn->setValue(5);
        save->click();
        {
            QFile file(path);
            ASSERT_TRUE(file.open(QIODevice::ReadOnly));
            EXPECT_EQ(QJsonDocument::fromJson(file.readAll()).object().value("channels").toObject(), rooms);
        }
        EXPECT_TRUE(skip->isChecked());
        skip->click();
        warn->setValue(4);
        auto *status = dialog->findChild<QLabel *>("AutoModerationStatus");
        ASSERT_TRUE(status);
        EXPECT_TRUE(status->text().isEmpty());
        picker->setCurrentText(live->getName());
        EXPECT_EQ(warn->value(), 3);
        picker->setCurrentText(test->getName());
        EXPECT_EQ(warn->value(), 4);
        EXPECT_FALSE(skip->isChecked());
        QCoreApplication::processEvents();
        if (const auto screenshot = qEnvironmentVariable("NOCTIS_SPAM_SCREENSHOT"); !screenshot.isEmpty())
            EXPECT_TRUE(dialog->grab().save(screenshot));
        save->click();
    });
    openAutoModeration(nullptr);
    QFile file(path);
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    const auto saved = QJsonDocument::fromJson(file.readAll()).object().value("channels").toObject();
    EXPECT_EQ(saved.value(live->getName()), rooms.value(live->getName()));
    EXPECT_EQ(saved.value(guest->getName()), rooms.value(guest->getName()));
    EXPECT_EQ(saved.value(test->getName()).toObject().value("antiSpam").toObject().value("warnAt").toInt(), 4);
    EXPECT_FALSE(saved.value(test->getName()).toObject().value("antiSpam").toObject()
                     .value("ignoreSevenTVOnly").toBool(true));
    file.close();

    // Save after two messages, then change both threshold and interval.
    post(test, "keep1", "keepuser", "730819");
    post(test, "keep2", "keepuser", "730819");
    post(test, "keep2", "keepuser", "730819");
    QTimer::singleShot(0, [&] {
        auto *dialog = automationdialog::current();
        ASSERT_NE(dialog, nullptr);
        const auto close = qScopeGuard([dialog] { dialog->reject(); });
        auto *tabs = dialog->findChild<QTabWidget *>("AutoModerationTabs");
        auto *picker = dialog->findChild<QComboBox *>("AutoModerationChannel");
        auto *limit = dialog->findChild<QSpinBox *>("AntiSpamWarnAt");
        auto *period = dialog->findChild<QSpinBox *>("AntiSpamWindowSeconds");
        auto *save = dialog->findChild<QPushButton *>("SaveRules");
        ASSERT_TRUE(tabs && picker && limit && period && save);
        tabs->setCurrentWidget(dialog->findChild<QScrollArea *>("AntiSpamScroll"));
        picker->setCurrentText(test->getName());
        limit->setValue(3);
        period->setValue(180);
        save->click();
        save->click();
    });
    openAutoModeration(nullptr);
    invalidateAutoModerationTimeouts(*guest);
    post(test, "keep2", "keepuser", "730819");
    post(test, "keep3", "keepuser", "730819");
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    const auto afterSave = readModerationData(file).value("journal").toArray();
    QStringList triggers;
    for (const auto &row : afterSave)
        if (row.toObject().value("target").toString() == "keepuser")
            triggers.append(row.toObject().value("id").toString());
    EXPECT_EQ(triggers, QStringList({"730806/keep3"}));
    file.close();
}

TEST(IrcMessageHandler, AutoModerationPilotUsesLiveEventsAndFiniteActions)
{
    using namespace automoderation;
    MockApplication app(QString::fromUtf8(SETTINGS_DEFAULT));
    initializeHelix(&app.helix);
    auto &accounts = app.accounts.twitch;
    accounts.accounts.append(std::make_shared<TwitchAccount>("fixturemoderator","","","730001"));
    // A secondary account saved in the same installation must remain eligible.
    accounts.accounts.append(std::make_shared<TwitchAccount>("alice","","","730003"));
    accounts.load();
    accounts.currentUsername = "fixturemoderator";
    ASSERT_EQ(accounts.getCurrent()->getUserId(),"730001");
    ASSERT_TRUE(TwitchChannel::isOwnAccountId("730003"));
    auto module = std::unique_ptr<ModeratorAutoReplies>(&ModeratorAutoReplies::instance());
    moderator::Policy policy;
    policy.revision=1;policy.version="1.0.0";policy.expires=QDateTime::currentDateTimeUtc().addDays(1);
    policy.allowed={"730001"};policy.source="noctis-native-v1";
    auto ch=std::make_shared<TwitchChannel>("automodtest");
    TwitchChannelTestAccess::setRoomId(*ch,"730002");
    TwitchChannelTestAccess::setMod(*ch,true);
    app.twitch.mockChannels["automodtest"]=ch;
    ModeratorAutoRepliesTestAccess::configure(*module,policy,"730001",{"automodtest"},"automodtest");
    ASSERT_TRUE(permittedAutoModeration(*ch));

    const QString mute="313969fe-cc9f-4a0a-83c6-172acbd96957";
    const QString unmute="313969fe-cc9f-4a0a-83c6-172acbd96958";
    Config config{"730002",true,false,{},{
        {Kind::Words,"fixture phrase",{},600,"fixture word",true},
        {Kind::RewardTimeout,mute,"Reward mute",120,"fixture reward",true},
        {Kind::RewardUntimeout,unmute,"Reward unmute",1,"fixture unmute",true}
    }};
    const auto fileName=QDir(app.getPaths().settingsDirectory).filePath("noctis-auto-moderation-730001.json");
    {
        QFile file(fileName);
        ASSERT_TRUE(file.open(QIODevice::WriteOnly));
        file.write(QJsonDocument(QJsonObject{{"schema",1},{"channels",QJsonObject{{"automodtest",encode(config)}}},{"journal",QJsonArray{}}}).toJson());
    }
    int actions=0;
    QScopedValueRollback<moderatorextension::Store> restoreModule(moderatorextension::store());
    const auto extensionFixture=qEnvironmentVariable("NOCTIS_MODERATOR_EXTENSION_PACKAGES");
    const bool hasV2=!extensionFixture.isEmpty() &&
        QFile::exists(QDir(extensionFixture).filePath("NoctisModerator-2.1.0.json"));
    auto readPackage=[&](const QString &name) {
        QFile file(QDir(extensionFixture).filePath(name));
        if(!file.open(QIODevice::ReadOnly))return QByteArray{};
        return file.readAll();
    };
    if(!extensionFixture.isEmpty())
        ASSERT_EQ(moderatorextension::store().offer(readPackage("NoctisModerator-1.0.0.json")),
                  moderatorextension::Store::Result::Activated);
    EXPECT_CALL(app.helix,banUser(QString("730002"),QString("730001"),QString("730003"),std::optional<int>(600),
                                 QString("fixture word"),testing::_,testing::_))
        .WillOnce([&](auto,auto,auto,auto,auto,auto done,auto){++actions;done();});
    EXPECT_CALL(app.helix,banUser(QString("730002"),QString("730001"),QString("730004"),std::optional<int>(120),
                                 QString("fixture reward"),testing::_,testing::_))
        .WillOnce([&](auto,auto,auto,auto,auto,auto done,auto){++actions;done();});
    EXPECT_CALL(app.helix,unbanUser(QString("730002"),QString("730001"),QString("730004"),
                                  testing::_,testing::_))
        .WillOnce([&](auto,auto,auto,auto done,auto){++actions;done();});
    EXPECT_CALL(app.helix,getUserByName(QString("bob"),testing::_,testing::_))
        .Times(4).WillRepeatedly([](auto,auto success,auto){ success(HelixUser(QJsonObject{{"id","730004"},{"login","bob"}})); });
    auto incoming=[&](const QByteArray &id,const QByteArray &author,const QByteArray &user,const QByteArray &text,
                      const QByteArray &reward={},bool live=true,const QByteArray &badges={}) {
        const auto raw="@id="+id+";room-id=730002;user-id="+user+";badges="+badges+
            ";tmi-sent-ts="+QByteArray::number(QDateTime::currentMSecsSinceEpoch())+
            (reward.isEmpty()?QByteArray{}:";custom-reward-id="+reward)+
            " : "+author+"!"+author+"@"+author+".tmi.twitch.tv PRIVMSG #automodtest :"+text;
        // Use a normal IRC prefix without the extra space after ':'.
        QByteArray line=raw;line.replace(" : "," :");
        std::unique_ptr<Communi::IrcMessage> message(Communi::IrcMessage::fromData(line,nullptr));
        auto *priv=dynamic_cast<Communi::IrcPrivateMessage *>(message.get());
        ASSERT_NE(priv,nullptr);
        VectorMessageSink sink(ch->sinkTraits());
        IrcMessageHandler::parsePrivMessageInto(priv,sink,ch.get(),live);
        drainModerationIo();
    };
    incoming("old","alice","730003","fixture phrase",{},false);
    EXPECT_EQ(actions,0);
    incoming("seen","bob","730004","hello");
    incoming("live-word","alice","730003","fixture phrase");
    EXPECT_EQ(actions,1);
    QThread::msleep(1050);
    incoming("live-word","alice","730003","fixture phrase");
    EXPECT_EQ(actions,1);
    incoming("reward-mute","buyer","730005","@bob alice thanks",mute.toUtf8());
    EXPECT_EQ(actions,2);
    QThread::msleep(1050);
    incoming("reward-unmute","buyer","730005","Bob thanks",unmute.toUtf8());
    EXPECT_EQ(actions,3);
    // A later permanent ban must invalidate an older finite event, even
    // when delivery order is reversed.
    auto evidence=[&](qint64 timestamp,const QByteArray &duration) {
        const auto raw="@room-id=730002;target-user-id=730004;tmi-sent-ts="+QByteArray::number(timestamp)+
            duration+" :tmi.twitch.tv CLEARCHAT #automodtest :bob";
        std::unique_ptr<Communi::IrcMessage> msg(Communi::IrcMessage::fromData(raw,nullptr));
        ASSERT_NE(msg,nullptr);
        observeAutoModerationTimeout(*ch,msg->tags());
    };
    QThread::msleep(1050);
    auto evidenceAt=QDateTime::currentMSecsSinceEpoch();
    evidence(evidenceAt,{});
    evidence(evidenceAt-1,";ban-duration=600");
    incoming("permanent-skip","buyer","730005","Bob",unmute.toUtf8());
    EXPECT_EQ(actions,3);
    QThread::msleep(1050);
    evidence(QDateTime::currentMSecsSinceEpoch(),";ban-duration=600");
    invalidateAutoModerationTimeouts(*ch);
    incoming("disconnected-skip","buyer","730005","Bob",unmute.toUtf8());
    EXPECT_EQ(actions,3);
    // Persisted event reservation prevents reprocessing after the cooldown.
    QThread::msleep(1050);
    incoming("reward-unmute","buyer","730005","Bob",unmute.toUtf8());
    EXPECT_EQ(actions,3);
    incoming("wrong-target","buyer","730005","@bob-invalid alice",mute.toUtf8());
    EXPECT_EQ(actions,3);
    // Actual dialog path: selecting Rewards fetches its eligible choices
    // automatically, then switching to test mode persists the configuration.
    int rewardFetchCalls=0;
    const QString additional="313969fe-cc9f-4a0a-83c6-172acbd96959";
    const QString textless="313969fe-cc9f-4a0a-83c6-172acbd96960";
    QTimer::singleShot(0,[&]{
        auto *dialog=automationdialog::current();
        ASSERT_NE(dialog,nullptr);
        auto *tabs=dialog->findChild<QTabWidget *>("AutoModerationTabs");
        auto *dry=dialog->findChild<QCheckBox *>("AutoModerationDryRun");
        auto *save=dialog->findChild<QPushButton *>("SaveRules");
        EXPECT_TRUE(tabs && tabs->count()==5);
        EXPECT_TRUE(dry && save);
        if(tabs)
        {
            auto *events = dialog->findChild<QWidget *>("EventReplyPage");
            EXPECT_EQ(tabs->indexOf(events), 3);
            if (events)
            {
                auto *eventChannel = events->findChild<QComboBox *>("EventReplyChannel");
                EXPECT_TRUE(eventChannel && eventChannel->findData(ch->roomId()) >= 0);
            }
            EXPECT_EQ(rewardFetchCalls,0);
            tabs->setCurrentIndex(1);
            EXPECT_EQ(rewardFetchCalls,1);
            auto *table=dialog->findChild<QTableWidget *>("AutoModerationRewards");
            auto *refresh=dialog->findChild<QPushButton *>("AutoModerationRefreshRewards");
            EXPECT_TRUE(table && table->rowCount()==2 && refresh);
            if(table && table->rowCount()==2 && refresh)
            {
                auto *picker=qobject_cast<QComboBox *>(table->cellWidget(0,1));
                EXPECT_TRUE(picker);
                if(picker)
                {
                    EXPECT_EQ(picker->currentData().toString(),mute);
                    EXPECT_GT(picker->findData(additional),0);
                    EXPECT_EQ(picker->findData(textless),-1);
                    refresh->click();
                    EXPECT_EQ(rewardFetchCalls,2);
                    EXPECT_EQ(picker->currentData().toString(),mute);
                    EXPECT_GT(picker->findData(additional),0);
                }
            }
        }
        if(dry&&save){dry->setChecked(true);save->click();}
        if(!extensionFixture.isEmpty())
        {
            EXPECT_EQ(moderatorextension::store().offer(readPackage("NoctisModerator-1.1.0.json")),
                      moderatorextension::Store::Result::Deferred);
            EXPECT_EQ(moderatorextension::active().revision,1);
        }
        if(const auto screenshot=qEnvironmentVariable("NOCTIS_AUTOMOD_SCREENSHOT");!screenshot.isEmpty())dialog->grab().save(screenshot);
        dialog->reject();
    });
    openAutoModeration(nullptr,[&](const QString &name,auto success,auto) {
        EXPECT_EQ(name,"automodtest");
        ++rewardFetchCalls;
        GqlChannelPointRewards result;
        result.channelId="730002";
        for(const auto &id:{mute,unmute,additional,textless})
        {
            GqlChannelPointReward reward;
            reward.id=id;reward.title="Fixture "+id.right(2);
            reward.isUserInputRequired=id!=textless;
            result.rewards.append(reward);
        }
        success(std::move(result));
    });
    QThread::msleep(1050);
    incoming("dry-word","alice","730003","fixture phrase");
    EXPECT_EQ(actions,3);
    QThread::msleep(1050);
    // IRC updates our current moderator role from the sender's badges.
    incoming("own-active","fixturemoderator","730001","fixture phrase",{},true,"moderator/1");
    QThread::msleep(1050);
    incoming("broadcaster","automodtest","730002","fixture phrase");
    QThread::msleep(1050);
    incoming("protected-vip","vipviewer","730006","fixture phrase",{},true,"vip/1");
    EXPECT_EQ(actions,3);
    QFile file(fileName);
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    const auto saved=readModerationData(file);
    EXPECT_TRUE(saved["channels"].toObject()["automodtest"].toObject()["dryRun"].toBool());
    QHash<QString,QString> journal;
    for(auto item:saved["journal"].toArray())
        journal.insert(item.toObject()["id"].toString(),item.toObject()["status"].toString());
    EXPECT_EQ(journal.size(),10);
    EXPECT_EQ(journal.value("730002/live-word"),"Action confirmed");
    EXPECT_EQ(journal.value("730002/reward-mute"),"Action confirmed");
    EXPECT_EQ(journal.value("730002/reward-unmute"),"Action confirmed");
    EXPECT_EQ(journal.value("730002/permanent-skip"),"No confirmed active timeout");
    EXPECT_EQ(journal.value("730002/disconnected-skip"),"No confirmed active timeout");
    EXPECT_EQ(journal.value("730002/wrong-target"),"Invalid target login");
    EXPECT_EQ(journal.value("730002/dry-word"),"Test: would perform action");
    EXPECT_EQ(journal.value("730002/own-active"),"Protected or excluded target");
    EXPECT_EQ(journal.value("730002/broadcaster"),"Protected or excluded target");
    EXPECT_EQ(journal.value("730002/protected-vip"),"Protected or excluded target");
    if(!extensionFixture.isEmpty())
    {
        file.close();
        ASSERT_EQ(moderatorextension::active().revision,2);
        QTimer::singleShot(0,[&]{
            auto *dialog=automationdialog::current();
            ASSERT_NE(dialog,nullptr);
            auto *tabs=dialog->findChild<QTabWidget *>("AutoModerationTabs");
            auto *table=dialog->findChild<QTableWidget *>("AutoModerationRewards");
            auto *save=dialog->findChild<QPushButton *>("SaveRules");
            EXPECT_TRUE(tabs && table && save);
            if(tabs && table && save)
            {
                EXPECT_EQ(tabs->tabText(1),moderatorextension::active().label("rewards","Rewards"));
                auto *action=qobject_cast<QComboBox *>(table->cellWidget(0,2));
                EXPECT_TRUE(action);
                if(action)
                {
                    const int index=action->findData("random-timeout-1-3-min",Qt::UserRole+1);
                    EXPECT_EQ(index,-1);
                    EXPECT_EQ(action->count(),2);
                }
            }
            dialog->reject();
        });
        openAutoModeration(nullptr);
        QFile updated(fileName);
        ASSERT_TRUE(updated.open(QIODevice::ReadOnly));
        const auto doc=readModerationData(updated);
        const auto entries=doc["journal"].toArray();
        ASSERT_EQ(entries.size(),10);
        const auto stored=decode(doc["channels"].toObject()["automodtest"].toObject());
        ASSERT_TRUE(stored);
        EXPECT_TRUE(stored->rules[1].moduleAction.isEmpty());
    }
    if(hasV2)
    {
        ASSERT_EQ(moderatorextension::store().offer(readPackage("NoctisModerator-2.0.0.json")),
                  moderatorextension::Store::Result::Activated);
        QTimer::singleShot(0,[&]{
            auto *dialog=automationdialog::current();
            ASSERT_NE(dialog,nullptr);
            auto *table=dialog->findChild<QTableWidget *>("AutoModerationRewards");
            auto *save=dialog->findChild<QPushButton *>("SaveRules");
            EXPECT_TRUE(table && save);
            if(table && save)
            {
                auto *action=qobject_cast<QComboBox *>(table->cellWidget(0,2));
                EXPECT_TRUE(action);
                EXPECT_TRUE(table->isColumnHidden(5));
                if(action)
                {
                    const int index=action->findData("adaptive-reward",Qt::UserRole+1);
                    EXPECT_EQ(index,-1);
                    EXPECT_EQ(action->count(),2);
                }
            }
            EXPECT_EQ(moderatorextension::store().offer(readPackage("NoctisModerator-2.1.0.json")),
                      moderatorextension::Store::Result::Deferred);
            EXPECT_EQ(moderatorextension::active().revision,3);
            dialog->reject();
        });
        openAutoModeration(nullptr);
        ASSERT_EQ(moderatorextension::active().revision,4);
        QTimer::singleShot(0,[&]{
            auto *dialog=automationdialog::current();
            ASSERT_NE(dialog,nullptr);
            auto *tabs=dialog->findChild<QTabWidget *>("AutoModerationTabs");
            auto *table=dialog->findChild<QTableWidget *>("AutoModerationWords");
            auto *save=dialog->findChild<QPushButton *>("SaveRules");
            EXPECT_TRUE(tabs && table && save);
            if(tabs && table && save)
            {
                EXPECT_EQ(tabs->tabText(0),moderatorextension::active().label("rewards","Rewards"));
                auto *action=qobject_cast<QComboBox *>(table->cellWidget(0,2));
                EXPECT_TRUE(action);
                if(action)
                {
                    const int index=action->findData("word-warning",Qt::UserRole+1);
                    EXPECT_EQ(index,-1);
                    EXPECT_EQ(action->count(),3);
                }
            }
            dialog->reject();
        });
        openAutoModeration(nullptr);
        QThread::msleep(1050);
        incoming("module-warning","alice","730003","fixture phrase");
        EXPECT_EQ(actions,3);
        QFile updated(fileName);
        ASSERT_TRUE(updated.open(QIODevice::ReadOnly));
        const auto doc=readModerationData(updated);
        const auto entries=doc["journal"].toArray();
        ASSERT_EQ(entries.size(),11);
        EXPECT_EQ(entries[10].toObject()["status"].toString(),"Test: would perform action");
        EXPECT_FALSE(entries[10].toObject().contains("reply"));
        const auto saved=decode(doc["channels"].toObject()["automodtest"].toObject());
        ASSERT_TRUE(saved);
        EXPECT_TRUE(saved->rules[0].moduleAction.isEmpty());
        EXPECT_TRUE(saved->rules[1].moduleAction.isEmpty());
    }
    // A purchased reward can target someone who has not chatted this session.
    // The mocked public role roster replaces missing recent badge evidence,
    // but may never override protected roles, uncertainty or a duplicate.
    const QJsonArray rosterMods{QJsonObject{{"id","730001"},{"login","fixturemoderator"}}};
    const QJsonArray rosterVips{QJsonObject{{"id","730009"},{"login","silentvip"}}};
    int rosterCalls=0;
    setAutoModerationRoleFetcherForTesting([&](const QString &channel,auto success,auto) {
        EXPECT_EQ(channel,"automodtest");
        ++rosterCalls;success(rosterMods,rosterVips);
    });
    EXPECT_CALL(app.helix,getUserByName(QString("silentviewer"),testing::_,testing::_))
        .WillOnce([](auto,auto success,auto){success(HelixUser(QJsonObject{{"id","730008"},{"login","silentviewer"},{"type",""}}));});
    EXPECT_CALL(app.helix,getUserByName(QString("silentvip"),testing::_,testing::_))
        .WillOnce([](auto,auto success,auto){success(HelixUser(QJsonObject{{"id","730009"},{"login","silentvip"},{"type",""}}));});
    EXPECT_CALL(app.helix,getUserByName(QString("silentstaff"),testing::_,testing::_))
        .WillOnce([](auto,auto success,auto){success(HelixUser(QJsonObject{{"id","730010"},{"login","silentstaff"},{"type","staff"}}));});
    EXPECT_CALL(app.helix,getUserByName(QString("silentunknown"),testing::_,testing::_))
        .WillOnce([](auto,auto success,auto){success(HelixUser(QJsonObject{{"id","730011"},{"login","silentunknown"}}));});
    QThread::msleep(1050);
    incoming("silent-reward","buyer","730005","silentviewer",mute.toUtf8());
    QThread::msleep(1050);
    incoming("silent-reward","buyer","730005","silentviewer",mute.toUtf8());
    incoming("silent-vip-reward","buyer","730005","silentvip",mute.toUtf8());
    QThread::msleep(1050);
    incoming("silent-staff-reward","buyer","730005","silentstaff",mute.toUtf8());
    QThread::msleep(1050);
    incoming("silent-unknown-reward","buyer","730005","silentunknown",mute.toUtf8());
    EXPECT_EQ(rosterCalls,2);
    EXPECT_EQ(actions,3); // dry run, no real moderation
    QFile inspected(fileName);
    ASSERT_TRUE(inspected.open(QIODevice::ReadOnly));
    const auto evidenceEntries=readModerationData(inspected)["journal"].toArray();
    inspected.close();
    QHash<QString,QString> statuses;
    for(const auto &entry:evidenceEntries)
        statuses.insert(entry.toObject()["id"].toString().section('/',1),
                        entry.toObject()["status"].toString());
    EXPECT_EQ(statuses.value("silent-reward"),"Test: would perform action");
    EXPECT_EQ(statuses.value("silent-vip-reward"),"Protected or excluded target");
    EXPECT_EQ(statuses.value("silent-staff-reward"),"Protected or excluded target");
    EXPECT_EQ(statuses.value("silent-unknown-reward"),"Target role could not be confirmed");
    EXPECT_CALL(app.helix,getUserByName(QString("silentunavailable"),testing::_,testing::_))
        .WillOnce([](auto,auto success,auto){success(HelixUser(QJsonObject{{"id","730012"},{"login","silentunavailable"},{"type",""}}));});
    setAutoModerationRoleFetcherForTesting([](const QString &,auto,auto fail){fail();});
    QThread::msleep(1050);
    incoming("silent-unavailable-reward","buyer","730005","silentunavailable",mute.toUtf8());
    EXPECT_CALL(app.helix,getUserByName(QString("silentlate"),testing::_,testing::_))
        .WillOnce([](auto,auto success,auto){success(HelixUser(QJsonObject{{"id","730013"},{"login","silentlate"},{"type",""}}));});
    std::function<void(const QJsonArray &,const QJsonArray &)> pendingRoster;
    setAutoModerationRoleFetcherForTesting([&](const QString &,auto success,auto){pendingRoster=success;});
    QThread::msleep(1050);
    incoming("silent-late-reward","buyer","730005","silentlate",mute.toUtf8());
    EXPECT_TRUE(bool(pendingRoster));
    // New live information wins over the public roster while the fetch is in flight.
    incoming("silent-late-protected","silentlate","730013","hello",{},true,"vip/1");
    if(pendingRoster){pendingRoster(rosterMods,rosterVips);pendingRoster(rosterMods,rosterVips);}
    QFile finalJournal(fileName);
    ASSERT_TRUE(finalJournal.open(QIODevice::ReadOnly));
    const auto finalEntries=readModerationData(finalJournal)["journal"].toArray();
    finalJournal.close();
    statuses.clear();
    for(const auto &entry:finalEntries)
        statuses.insert(entry.toObject()["id"].toString().section('/',1),
                        entry.toObject()["status"].toString());
    EXPECT_EQ(statuses.value("silent-unavailable-reward"),"Target role list unavailable");
    EXPECT_EQ(statuses.value("silent-late-reward"),"Protected or excluded target");
    EXPECT_EQ(actions,3);
    setAutoModerationRoleFetcherForTesting({});
    TwitchChannelTestAccess::setMod(*ch,false);
    EXPECT_FALSE(permittedAutoModeration(*ch));
    // Finish queued UI/reward work while the mock application is still alive.
    for (int n = 0; n < 8; ++n)
    {
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }
}

TEST(IrcMessageHandler, AutoModerationWordsCanPermanentlyBanOnlyInAuthorizedChannel)
{
    using namespace automoderation;
    MockApplication app(QString::fromUtf8(SETTINGS_DEFAULT));
    initializeHelix(&app.helix);
    auto &accounts=app.accounts.twitch;
    accounts.accounts.append(std::make_shared<TwitchAccount>("fixturemoderator","","","730101"));
    accounts.load();
    accounts.currentUsername="fixturemoderator";
    ASSERT_EQ(accounts.getCurrent()->getUserId(),"730101");
    auto module=std::unique_ptr<ModeratorAutoReplies>(&ModeratorAutoReplies::instance());
    moderator::Policy policy;
    policy.revision=1;policy.version="1.0.0";policy.expires=QDateTime::currentDateTimeUtc().addDays(1);
    policy.allowed={"730101"};policy.source="noctis-native-v1";
    ModeratorAutoRepliesTestAccess::configure(*module,policy,"730101",{"banfixture"},"banfixture");
    auto ch=std::make_shared<TwitchChannel>("banfixture");
    TwitchChannelTestAccess::setRoomId(*ch,"730102");
    TwitchChannelTestAccess::setMod(*ch,true);
    app.twitch.mockChannels["banfixture"]=ch;
    ASSERT_TRUE(permittedAutoModeration(*ch));
    Config config{"730102",true,false,{"excluded"},{
        {Kind::Words,"fixture phrase",{},600,"fixture ban",true,WordBanAction,{}},
        {Kind::Words,"delete phrase",{},600,"",true,WordDeleteAction,{}}
    }};
    const auto path=QDir(app.getPaths().settingsDirectory).filePath("noctis-auto-moderation-730101.json");
    {
        QFile file(path);
        ASSERT_TRUE(file.open(QIODevice::WriteOnly));
        file.write(QJsonDocument(QJsonObject{{"schema",1},{"channels",QJsonObject{{"banfixture",encode(config)}}},{"journal",QJsonArray{}}}).toJson());
    }
    int actions=0;
    EXPECT_CALL(app.helix,banUser(QString("730102"),QString("730101"),QString("730103"),std::optional<int>{},
                                 QString("fixture ban"),testing::_,testing::_))
        .WillOnce([&](auto,auto,auto,auto,auto,auto done,auto){++actions;done();});
    const QString deleteId="534955fe-feea-4a0a-83c6-172acbd96957";
    int deletions=0;
    EXPECT_CALL(app.helix,deleteChatMessages(QString("730102"),QString("730101"),deleteId,testing::_,testing::_))
        .WillOnce([&](auto,auto,auto,auto done,auto){++deletions;done();});
    auto incoming=[&](QByteArray id,QByteArray name,QByteArray uid,QByteArray badges={},bool live=true,QByteArray text="FIXTURE PHRASE"){
        const auto raw="@id="+id+";room-id=730102;user-id="+uid+";badges="+badges+
            ";tmi-sent-ts="+QByteArray::number(QDateTime::currentMSecsSinceEpoch())+
            " :"+name+"!"+name+"@"+name+".tmi.twitch.tv PRIVMSG #banfixture :"+text;
        std::unique_ptr<Communi::IrcMessage> message(Communi::IrcMessage::fromData(raw,nullptr));
        auto *priv=dynamic_cast<Communi::IrcPrivateMessage *>(message.get());
        ASSERT_NE(priv,nullptr);
        VectorMessageSink sink(ch->sinkTraits());
        IrcMessageHandler::parsePrivMessageInto(priv,sink,ch.get(),live);
        drainModerationIo();
    };
    incoming("history","ordinary","730103",{},false);
    EXPECT_EQ(actions,0);
    incoming("live-ban","ordinary","730103");
    EXPECT_EQ(actions,1);
    QThread::msleep(1050);
    incoming("live-ban","ordinary","730103");
    EXPECT_EQ(actions,1);
    incoming("vip-skip","vipuser","730104","vip/1");
    QThread::msleep(1050);
    incoming("excluded-skip","excluded","730105");
    EXPECT_EQ(actions,1);
    // A protected or excluded target consumed no real action slot.
    incoming(deleteId.toUtf8(),"ordinary2","730108",{},true,"DELETE PHRASE");
    EXPECT_EQ(deletions,1);
    QThread::msleep(1050);
    incoming("not-a-uuid","ordinary2","730108",{},true,"DELETE PHRASE");
    EXPECT_EQ(deletions,1);
    QTimer::singleShot(0,[&]{
        auto *dialog=automationdialog::current();
        ASSERT_NE(dialog,nullptr);
        auto *table=dialog->findChild<QTableWidget *>("AutoModerationWords");
        auto *dry=dialog->findChild<QCheckBox *>("AutoModerationDryRun");
        auto *save=dialog->findChild<QPushButton *>("SaveRules");
        EXPECT_TRUE(table && dry && save);
        if(table && dry && save)
        {
            auto *action=qobject_cast<QComboBox *>(table->cellWidget(0,2));
            EXPECT_EQ(action->currentData(Qt::UserRole+1).toString(),WordBanAction);
            EXPECT_FALSE(table->cellWidget(0,3)->isEnabled());
            action->setCurrentIndex(0);
            EXPECT_TRUE(table->cellWidget(0,3)->isEnabled());
            action->setCurrentIndex(action->findData(WordBanAction,Qt::UserRole+1));
            EXPECT_FALSE(table->cellWidget(0,3)->isEnabled());
            auto *deleteAction=qobject_cast<QComboBox *>(table->cellWidget(1,2));
            ASSERT_NE(deleteAction,nullptr);
            EXPECT_EQ(deleteAction->currentData(Qt::UserRole+1).toString(),WordDeleteAction);
            EXPECT_FALSE(table->cellWidget(1,3)->isEnabled());
            EXPECT_FALSE(table->item(1,4)->flags().testFlag(Qt::ItemIsEditable));
            dry->setChecked(true);
            save->click();
        }
        dialog->reject();
    });
    openAutoModeration(nullptr);
    QThread::msleep(1050);
    incoming("dry","another","730106");
    EXPECT_EQ(actions,1);
    // Dry runs are not subject to the live dispatch interval.
    incoming("534955fe-feea-4a0a-83c6-172acbd96958","another","730106",{},true,"DELETE PHRASE");
    EXPECT_EQ(deletions,1);
    TwitchChannelTestAccess::setMod(*ch,false);
    QThread::msleep(1050);
    incoming("no-role","another","730107");
    EXPECT_EQ(actions,1);
    QFile journal(path);
    ASSERT_TRUE(journal.open(QIODevice::ReadOnly));
    const auto entries=readModerationData(journal)["journal"].toArray();
    QHash<QString,QJsonObject> rows;
    for(const auto &entry:entries)
        rows.insert(entry.toObject()["id"].toString().section('/',1),entry.toObject());
    EXPECT_EQ(rows.value("live-ban")["status"].toString(),"Action confirmed");
    EXPECT_TRUE(rows.value("live-ban")["wordBan"].toBool());
    EXPECT_TRUE(rows.value(deleteId)["wordDelete"].toBool());
    EXPECT_EQ(rows.value(deleteId)["status"].toString(),"Action confirmed");
    EXPECT_EQ(rows.value("not-a-uuid")["status"].toString(),"Invalid message ID");
    EXPECT_EQ(rows.value("534955fe-feea-4a0a-83c6-172acbd96958")["status"].toString(),"Test: would perform action");
    EXPECT_EQ(rows.value("vip-skip")["status"].toString(),"Protected or excluded target");
    EXPECT_EQ(rows.value("excluded-skip")["status"].toString(),"Protected or excluded target");
    EXPECT_EQ(rows.value("dry")["status"].toString(),"Test: would perform action");
    EXPECT_FALSE(rows.contains("no-role"));
    // Drain deferred dialog and channel work before the mock application dies.
    journal.close();
    for (int n = 0; n < 8; ++n)
    {
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }
}

#endif
