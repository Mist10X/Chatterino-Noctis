// SPDX-License-Identifier: MIT

#include "providers/twitch/EventReplyInput.hpp"
#include "Test.hpp"

#include <IrcMessage>

#include <memory>

using namespace chatterino::eventreply;

namespace {

const QString ROOM = "11148817";
const QString EVENT = "327249bb-81bc-4f87-8b43-c05720a2dd64";
const QString REWARD = "44c3554e-58bc-4753-bf94-b615931d1072";
constexpr qint64 NOW = 1728710962985;

std::optional<Event> notice(const QByteArray &type, const QByteArray &tags = {},
                            const QString &room = ROOM, qint64 now = NOW)
{
    const auto line = "@id=" + EVENT.toUtf8() + ";room-id=" + ROOM.toUtf8() +
                      ";user-id=441166175;login=viewer;msg-id=" + type +
                      ";tmi-sent-ts=" + QByteArray::number(NOW) + tags +
                      " :tmi.twitch.tv USERNOTICE #pajlada";
    std::unique_ptr<Communi::IrcMessage> input(
        Communi::IrcMessage::fromData(line, nullptr));
    return fromUserNotice(input->tags(), room, now);
}

}  // namespace

TEST(EventReplyInput, PaidSubscriptionAcceptsNewAndReturningNonGiftPaidTiers)
{
    for (const auto *kind : {"sub", "resub"})
    {
        for (const auto *plan : {"1000", "2000", "3000"})
        {
            const auto tags = QByteArray(";msg-param-was-gifted=false;msg-param-sub-plan=") + plan;
            const auto result = notice(kind, tags);
            ASSERT_TRUE(result);
            EXPECT_EQ(result->kind, Kind::PaidSubscription);
            EXPECT_EQ(result->id, EVENT);
            EXPECT_EQ(result->user, QStringLiteral("viewer"));
        }
        EXPECT_FALSE(notice(kind, ";msg-param-sub-plan=Prime"));
        EXPECT_FALSE(notice(kind));
        EXPECT_FALSE(notice(kind, ";msg-param-sub-plan=1000;msg-param-was-gifted=true"));
        EXPECT_FALSE(notice(kind, ";msg-param-sub-plan=1000;msg-param-recipient-id=123"));
    }
    EXPECT_TRUE(notice("resub", ";msg-param-sub-plan=1000"));
    EXPECT_FALSE(notice("resub", ";msg-param-sub-plan=1000;msg-param-gift-month-being-redeemed=2"));
    EXPECT_FALSE(notice("sharedchatnotice", ";source-msg-id=resub;msg-param-sub-plan=1000"));
    EXPECT_FALSE(notice("subgift", ";msg-param-sub-plan=1000;msg-param-community-gift-id=123"));
}

TEST(EventReplyInput, UsesOnlyMatchingDisplayNames)
{
    const auto sub = notice("sub", ";msg-param-sub-plan=1000;display-name=VieWer");
    ASSERT_TRUE(sub);
    EXPECT_EQ(sub->user, "VieWer");
    const auto gift = notice("submysterygift", ";msg-param-mass-gift-count=7;display-name=other");
    ASSERT_TRUE(gift);
    EXPECT_EQ(gift->user, "viewer");
    const auto raid = notice("raid", ";msg-param-login=raider;msg-param-viewerCount=2;msg-param-displayName=RaIDer");
    ASSERT_TRUE(raid);
    EXPECT_EQ(raid->user, "RaIDer");
}

TEST(EventReplyInput, GiftSummaryAndRaidAreDistinctLiveEvents)
{
    const auto gift = notice("submysterygift", ";msg-param-mass-gift-count=7;msg-param-sender-count=100");
    ASSERT_TRUE(gift);
    EXPECT_EQ(gift->kind, Kind::GiftBatch);
    EXPECT_EQ(gift->count, 7);
    EXPECT_EQ(gift->user, QStringLiteral("viewer"));
    EXPECT_FALSE(notice("anonsubmysterygift", ";msg-param-mass-gift-count=7"));
    EXPECT_FALSE(notice("submysterygift", ";msg-param-mass-gift-count=0"));

    const QByteArray raidTags = ";msg-param-login=raider;msg-param-viewerCount=42";
    const auto raid = notice("raid", raidTags);
    ASSERT_TRUE(raid);
    EXPECT_EQ(raid->kind, Kind::Raid);
    EXPECT_EQ(raid->count, 42);
    EXPECT_EQ(raid->user, QStringLiteral("raider"));
    EXPECT_FALSE(notice("raid", ";msg-param-login=raider"));
    EXPECT_FALSE(notice("unraid", raidTags));
    EXPECT_FALSE(notice("sharedchatnotice", raidTags + ";source-msg-id=raid"));
    EXPECT_FALSE(notice("raid", raidTags + ";source-room-id=5"));
    EXPECT_FALSE(notice("raid", raidTags + ";historical=1"));
    EXPECT_FALSE(notice("raid", raidTags, "2"));
    EXPECT_FALSE(notice("raid", raidTags, ROOM, NOW + 30001));
}

TEST(EventReplyInput, CanonicalRedemptionSourcesAreDisjoint)
{
    const auto line = "@id=" + EVENT.toUtf8() + ";room-id=" + ROOM.toUtf8() +
                      ";user-id=441166175;display-name=ViEwer;custom-reward-id=" + REWARD.toUtf8() +
                      ";tmi-sent-ts=" + QByteArray::number(NOW) +
                      " :viewer!viewer@viewer.tmi.twitch.tv PRIVMSG #pajlada :My nick";
    std::unique_ptr<Communi::IrcMessage> input(
        Communi::IrcMessage::fromData(line, nullptr));
    const auto chat = fromRewardMessage(input->tags(), ROOM, input->nick(), NOW);
    ASSERT_TRUE(chat);
    EXPECT_EQ(chat->kind, Kind::Reward);
    EXPECT_EQ(chat->id, EVENT);
    EXPECT_EQ(chat->rewardId, REWARD);
    EXPECT_EQ(chat->user, QStringLiteral("ViEwer"));

    QJsonObject reward{{"id", REWARD}, {"channel_id", ROOM},
                       {"is_user_input_required", true}};
    QJsonObject data{{"id", EVENT}, {"channel_id", ROOM},
                     {"redeemed_at", "2024-10-12T05:29:22.985000001Z"},
                     {"user", QJsonObject{{"id", "441166175"}, {"login", "viewer"}, {"display_name", "VIewer"}}},
                     {"reward", reward}};
    EXPECT_FALSE(fromRedemption(data, NOW));
    reward["is_user_input_required"] = false;
    data["reward"] = reward;
    const auto noInput = fromRedemption(data, NOW);
    ASSERT_TRUE(noInput);
    EXPECT_EQ(noInput->kind, Kind::Reward);
    EXPECT_EQ(noInput->id, EVENT);
    EXPECT_EQ(noInput->rewardId, REWARD);
    EXPECT_EQ(noInput->user, QStringLiteral("VIewer"));
    EXPECT_FALSE(fromRedemption(data, NOW + 30001));

    reward.remove("is_user_input_required");
    data["reward"] = reward;
    EXPECT_FALSE(fromRedemption(data, NOW));
}
