#include "providers/twitch/LocalChatMute.hpp"
#include "providers/twitch/JournalDeletion.hpp"
#include "providers/twitch/eventsub/HeldQueue.hpp"
// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "widgets/helper/ChannelView.hpp"

#include "mocks/BaseApplication.hpp"
#include "controllers/accounts/AccountController.hpp"
#include "providers/twitch/TwitchAccount.hpp"
#include "widgets/helper/ChatBanVisibility.hpp"
#include "controllers/hotkeys/HotkeyController.hpp"
#include "widgets/helper/SearchPopup.hpp"
#include <QLineEdit>
#include <QPushButton>
#include <QToolButton>
#include <QStyleOptionButton>
#include <QVBoxLayout>
#include "mocks/TwitchIrcServer.hpp"
#include "messages/MessageElement.hpp"
#include "messages/MessageBuilder.hpp"
#include "messages/Message.hpp"
#include "messages/layouts/MessageLayout.hpp"
#include "messages/layouts/MessageLayoutContext.hpp"
#include "messages/layouts/MessageLayoutElement.hpp"
#include "providers/repetitions/RepeatedMessageDetector.hpp"
#include "providers/twitch/ModerationWorkspaceData.hpp"
#include "providers/twitch/api/AppealActions.hpp"
#include "providers/twitch/api/UsercardModeration.hpp"
#include "providers/twitch/LiveRestriction.hpp"
#include "providers/twitch/api/TwitchGql.hpp"
#include "providers/twitch/api/Helix.hpp"
#include "providers/twitch/eventsub/ModerationLiftHistory.hpp"
#include "util/VectorMessageSink.hpp"
#include "common/Channel.hpp"
#include "singletons/WindowManager.hpp"
#include "Test.hpp"
#include "widgets/buttons/Button.hpp"
#include "widgets/Scrollbar.hpp"
#include "controllers/moderationactions/ModerationAction.hpp"
#include "widgets/helper/NoctisTooltip.hpp"

#include <QApplication>
#include <QImage>
#include <QMouseEvent>
#include <QJsonArray>
#include <QTemporaryDir>

#include <algorithm>
#include <random>
#include <unordered_map>

using namespace chatterino;

namespace {

class MockApplication : public mock::BaseApplication
{
public:
    MockApplication()
        : windowManager(this->args, this->paths_, this->settings, this->theme,
                        this->fonts)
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

    AccountController accounts;
    WindowManager windowManager;
    mock::MockTwitchIrcServer twitch;
};

}  // namespace

TEST(ChannelViewTest, LocalClearAndHistoryMergeAreIsolatedBetweenViews)
{
    MockApplication app;
    auto room = std::make_shared<Channel>("fixture", Channel::Type::None);
    const auto make = [](int seconds) {
        auto msg = std::make_shared<Message>();
        msg->id = QString::number(seconds);
        msg->serverReceivedTime = QDateTime::fromSecsSinceEpoch(1'700'000'000 + seconds);
        return msg;
    };
    const auto a = make(1), b = make(2), c = make(3), d = make(4), e = make(5);
    ChannelView cleared(nullptr);
    ChannelView retained(nullptr);
    cleared.setChannel(room);
    retained.setChannel(room);
    room->addMessage(a, MessageContext::Repost);
    room->addMessage(c, MessageContext::Repost);
    const auto firstLayout = retained.getMessagesSnapshot().at(0);
    const auto thirdLayout = retained.getMessagesSnapshot().at(1);
    cleared.clearMessages();
    room->fillInMissingMessages({a, b, b, c, d});
    const auto &kept = retained.getMessagesSnapshot();
    ASSERT_EQ(kept.size(), 4U);
    EXPECT_EQ(kept.at(0), firstLayout);
    EXPECT_EQ(kept.at(2), thirdLayout);
    const auto &fresh = cleared.getMessagesSnapshot();
    ASSERT_EQ(fresh.size(), 2U);
    EXPECT_EQ(fresh.at(0)->getMessagePtr(), b);
    EXPECT_EQ(fresh.at(1)->getMessagePtr(), d);
    const auto latestLayout = kept.at(3);
    room->fillInMissingMessages({d, e});
    EXPECT_EQ(retained.getMessagesSnapshot().at(3), latestLayout);
    EXPECT_EQ(retained.getMessagesSnapshot().size(), 5U);
    EXPECT_EQ(cleared.getMessagesSnapshot().size(), 3U);

    retained.setPausable(true);
    retained.pause(PauseReason::Mouse);
    room->fillInMissingMessages({make(0)});
    ASSERT_EQ(retained.getMessagesSnapshot().size(), 5U);
    EXPECT_EQ(retained.getMessagesSnapshot().front(), firstLayout);
    retained.unpause(PauseReason::Mouse);
    ASSERT_EQ(retained.getMessagesSnapshot().size(), 6U);
    EXPECT_EQ(retained.getMessagesSnapshot().at(1), firstLayout);
}

TEST(ChannelViewTest, TimeoutFindsOlderRowsAndKeepsStackingWindow)
{
    MockApplication app;
    Channel channel("fixture", Channel::Type::None);
    channel.setMessageLimit(0);
    const auto time = QDateTime::fromSecsSinceEpoch(1'700'000'000);
    const auto make = [&](QString id, QString user) {
        auto msg = std::make_shared<Message>();
        msg->id = std::move(id);
        msg->loginName = std::move(user);
        msg->serverReceivedTime = time;
        return msg;
    };
    auto target = make("old", "reader");
    auto whisper = make("whisper", "reader");
    whisper->flags.set(MessageFlag::Whisper);
    auto mod = make("mod", "reader");
    mod->flags.set(MessageFlag::ModerationAction);
    auto oldBan = make("old-ban", "moderator");
    oldBan->flags.set(MessageFlag::Timeout, MessageFlag::ModerationAction);
    oldBan->timeoutUser = "reader";
    channel.addMessagesAtStart({target, whisper, mod, oldBan});
    for (int i = 0; i < 2110; ++i)
    {
        channel.addMessage(make(QString::number(i), "other"),
                           MessageContext::Repost);
    }
    auto recent = make("new", "reader");
    channel.addMessage(recent, MessageContext::Repost);
    auto ban = make("new-ban", "moderator");
    ban->timeoutUser = "reader";
    ban->flags.set(MessageFlag::Timeout, MessageFlag::ModerationAction);
    channel.addOrReplaceTimeout(ban, time);
    EXPECT_EQ(channel.getLastMessage(), ban);
    EXPECT_EQ(channel.findMessageByID(u"old-ban"), oldBan);
    EXPECT_TRUE(target->flags.has(MessageFlag::Disabled));
    EXPECT_TRUE(target->flags.has(MessageFlag::InvalidReplyTarget));
    EXPECT_TRUE(recent->flags.has(MessageFlag::Disabled));
    EXPECT_FALSE(whisper->flags.has(MessageFlag::Disabled));
    EXPECT_FALSE(mod->flags.has(MessageFlag::Disabled));
    ASSERT_TRUE(channel.findMessageByID(u"87"));
    EXPECT_FALSE(
        channel.findMessageByID(u"87")->flags.has(MessageFlag::Disabled));
    auto replacement = make("replaced", "other");
    channel.replaceMessage(target, replacement);
    EXPECT_EQ(channel.findMessageByID(u"replaced"), replacement);
    EXPECT_FALSE(channel.findMessageByID(u"old"));
    channel.setMessageLimit(2);
    EXPECT_FALSE(channel.findMessageByID(u"replaced"));
    EXPECT_EQ(channel.findMessageByID(u"new"), recent);
    channel.clearMessages();
    EXPECT_FALSE(channel.findMessageByID(u"new"));
}

TEST(ChannelViewTest, BadgeUpdatesKeepOriginalPositionsAfterEviction)
{
    MockApplication app;
    struct Room : Channel {
        using Channel::Channel;
        using Channel::userMessageCandidates;
    };
    Room room("fixture", Channel::Type::None);
    room.setMessageLimit(8);
    const auto make = [](int author) {
        auto msg = std::make_shared<Message>();
        msg->userID = QString::number(author);
        return msg;
    };
    for (int i = 0; i < 10; ++i)
    {
        room.addMessage(make(i % 4), MessageContext::Repost);
    }
    const auto selected = room.userMessageCandidates({"1"});
    EXPECT_EQ(room.userMessageCandidates({}).size(), 8);
    std::vector<size_t> positions;
    for (const auto &[index, message] : selected)
    {
        if (message->userID == "1")
        {
            positions.push_back(index);
            ASSERT_TRUE(room.replaceMessage(index, message, make(7)));
        }
    }
    EXPECT_EQ(positions, (std::vector<size_t>{3, 7}));
    auto matches = room.userMessageCandidates({"7"});
    EXPECT_EQ(std::ranges::count_if(matches,
                                    [](const auto &row) {
                                        return row.second->userID == "7";
                                    }),
              2);
    room.clearMessages();
    EXPECT_TRUE(room.userMessageCandidates({"7"}).empty());
}

TEST(ChannelViewTest, UserHistoryChecksFullIdAndKeepsLegacyModeration)
{
    MockApplication app;
    Channel channel("fixture", Channel::Type::None);
    using Selection = Channel::HistorySelection;
    std::unordered_map<size_t, QString> tags;
    QString a, b;
    for (int i = 1; i <= 32769; ++i)
    {
        const auto id = QString::number(i);
        auto [it, unique] = tags.emplace(qHash(QStringView(id)) % 32768, id);
        if (!unique)
        {
            a = it->second;
            b = id;
            break;
        }
    }
    ASSERT_FALSE(a.isEmpty());
    auto add = [&](QString author, QString target,
                   QString login) -> MessagePtr {
        auto msg = std::make_shared<Message>();
        msg->id = QString::number(channel.countMessages() + 1);
        msg->userID = author;
        msg->timeoutUserID = target;
        msg->timeoutUser = login;
        if (!login.isEmpty())
            msg->flags.set(MessageFlag::Timeout);
        channel.addMessage(msg, MessageContext::Repost);
        return msg;
    };
    auto collision = add(b, {}, {});
    auto oldNotice = add({}, {}, "user");
    auto normal = add(a, {}, {});
    auto notice = add(b, a, "user");
    auto other = add({}, b, "user");
    EXPECT_EQ(channel.getUserHistory(a, Selection::Author),
              (std::vector<MessagePtr>{normal}));
    EXPECT_EQ(channel.getUserHistory(a, Selection::UserCard),
              (std::vector<MessagePtr>{oldNotice, normal, notice}));
    EXPECT_EQ(channel.getModerationSnapshot(),
              (std::vector<MessagePtr>{notice, other}));
    EXPECT_EQ(channel.getUserHistory({}, Selection::UserCard),
              channel.getMessageSnapshot());
    channel.replaceMessage(2, collision);
    EXPECT_TRUE(channel.getUserHistory(a, Selection::Author).empty());
    EXPECT_EQ(channel.getUserHistory(a, Selection::UserCard),
              (std::vector<MessagePtr>{oldNotice, notice}));
    channel.clearMessages();
    EXPECT_TRUE(channel.getUserHistory(a, Selection::UserCard).empty());
}

TEST(ChannelViewTest, UnseenReplayAndActionRowsStayInSync)
{
    MockApplication app;
    Channel channel("fixture", Channel::Type::None);
    const auto make = [](const char *id) {
        auto msg = std::make_shared<Message>();
        msg->id = QString::fromLatin1(id);
        return msg;
    };
    auto notice = make("action");
    notice->flags.set(MessageFlag::System, MessageFlag::ModerationAction);
    auto target = make("target");
    target->timeoutUserID = "1792";
    auto live = make("chat");
    auto extra = make("new");
    const std::vector<MessagePtr> page{make("action"), live,  live,
                                       make(""),       extra, make("new")};
    channel.addMessagesAtStart({notice});
    const auto first = channel.filterHistoryPage(page);
    EXPECT_FALSE(first.hasChat);
    EXPECT_EQ(first.unseen, (std::vector<MessagePtr>{live, extra}));
    channel.addMessagesAtStart({live, target});
    auto replay = channel.filterHistoryPage(page);
    EXPECT_TRUE(replay.hasChat);
    EXPECT_EQ(replay.unseen, (std::vector<MessagePtr>{extra}));
    EXPECT_EQ(channel.getModerationSnapshot(),
              (std::vector<MessagePtr>{target, notice}));
    channel.replaceMessage(2, extra);
    EXPECT_TRUE(channel.filterHistoryPage(page).hasChat);
    EXPECT_EQ(channel.getModerationSnapshot(),
              (std::vector<MessagePtr>{target}));
    channel.setMessageLimit(1);
    EXPECT_TRUE(channel.getModerationSnapshot().empty());
    EXPECT_EQ(channel.findMessageByID(u"new"), extra);
}

TEST(ChannelViewTest, HistoryMergeMatchesIndividualInsertions)
{
    MockApplication app;
    Channel channel("fixture", Channel::Type::None);
    const auto base = QDateTime::fromSecsSinceEpoch(1'700'000'000);
    std::mt19937 gen(754);
    for (int trial = 0; trial < 400; ++trial)
    {
        SCOPED_TRACE(trial);
        const size_t limit = 1 + gen() % 35;
        channel.clearMessages();
        channel.setMessageLimit(limit);
        const size_t initial = 1 + gen() % limit;
        const size_t total = initial + 1 + gen() % 32;
        std::vector<MessagePtr> old;
        std::vector<MessagePtr> page;
        std::vector<MessagePtr> expected;
        for (size_t i = 0; i < total; ++i)
        {
            auto msg = std::make_shared<Message>();
            msg->id = QString::number(static_cast<int>(i));
            msg->serverReceivedTime = base.addSecs(gen() % 17);
            const auto type = gen() % 6;
            if (type >= 2)
            {
                msg->flags.set(MessageFlag::System);
            }
            if (type == 2)
            {
                msg->id.clear();
                msg->channelNotice = Message::ChannelNotice::ChatDateDivider;
            }
            if (type == 3)
            {
                msg->flags.set(MessageFlag::ModerationAction,
                               MessageFlag::Timeout);
            }
            if (type == 4)
            {
                msg->id.prepend("eventsub-action:");
            }
            (i < initial ? old : page).push_back(msg);
        }
        channel.addMessagesAtStart(old);

        // Independent, slow reference: insert each incoming row before the
        // first eligible original anchor, evicting the oldest row as needed.
        expected = old;
        for (const auto &msg : page)
        {
            const bool mod = msg->id.startsWith("eventsub-action:");
            auto anchor =
                std::find_if(old.begin(), old.end(), [&](const auto &row) {
                    if (row->serverReceivedTime <= msg->serverReceivedTime)
                    {
                        return false;
                    }
                    return !row->flags.has(MessageFlag::System) ||
                           row->id.startsWith("eventsub-action:") ||
                           (mod &&
                            (row->channelNotice ==
                                 Message::ChannelNotice::ChatDateDivider ||
                             row->flags.has(MessageFlag::Timeout)));
                });
            if (anchor == old.end())
            {
                expected.push_back(msg);
            }
            else
            {
                auto where =
                    std::find(expected.begin(), expected.end(), *anchor);
                if (where != expected.end())
                {
                    expected.insert(where, msg);
                }
            }
            if (expected.size() > limit)
            {
                expected.erase(expected.begin());
            }
        }
        channel.fillInMissingMessages(page);
        ASSERT_EQ(channel.getMessageSnapshot(), expected);
    }
}

TEST(ChannelViewTest, MixedPageChoosesAnchorsByNoticeType)
{
    MockApplication app;
    Channel channel("fixture", Channel::Type::None);
    channel.setMessageLimit(7);
    const auto base = QDateTime::fromSecsSinceEpoch(1'700'000'000);
    const auto make = [&](QString id, int seconds, bool system = false) {
        auto row = std::make_shared<Message>();
        row->id = std::move(id);
        row->serverReceivedTime = base.addSecs(seconds);
        row->flags.set(MessageFlag::System, system);
        return row;
    };
    auto old = make("old", 0);
    auto divider = make({}, 4, true);
    divider->channelNotice = Message::ChannelNotice::ChatDateDivider;
    auto notice = make("notice", 6, true);
    notice->flags.set(MessageFlag::Timeout, MessageFlag::ModerationAction);
    auto last = make("last", 10);
    auto chat = make("chat", 1);
    auto ban = make("eventsub-action:b", 2, true);
    auto lift = make("eventsub-lift:b", 4, true);
    auto more = make("more", 5);
    channel.addMessagesAtStart({old, divider, notice, last});
    const std::vector<MessagePtr> page{chat, ban, ban, lift, more, last};
    channel.fillInMissingMessages(page);
    const std::vector<MessagePtr> expected{ban,  divider, lift, notice,
                                           chat, more,    last};
    EXPECT_EQ(channel.getMessageSnapshot(), expected);
    channel.fillInMissingMessages(page);
    EXPECT_EQ(channel.getMessageSnapshot(), expected);
}

TEST(ChannelViewTest, HistoryFillPreservesOrderAndDeduplicatesAcrossCapacity)
{
    MockApplication app;
    Channel channel("fixture", Channel::Type::None);
    channel.setMessageLimit(4);
    const auto time = QDateTime::fromSecsSinceEpoch(1'700'000'000);
    const auto make = [&](const char *id, int seconds) {
        auto msg = std::make_shared<Message>();
        msg->id = QString::fromLatin1(id);
        msg->serverReceivedTime = time.addSecs(seconds);
        return msg;
    };
    const auto a = make("a", 0), b = make("b", 1), c = make("c", 2);
    const auto d = make("d", 3), e = make("e", 4), f = make("f", 4);
    channel.addMessagesAtStart({a, b, c});
    const std::vector<MessagePtr> page{b, d, d, e, f};
    channel.fillInMissingMessages(page);
    const std::vector<MessagePtr> expected{c, d, e, f};
    EXPECT_EQ(channel.getMessageSnapshot(), expected);
    channel.fillInMissingMessages({d, e, e, f});
    EXPECT_EQ(channel.getMessageSnapshot(), expected);

    // Restored and live rows can be out of timestamp order. Looking only at
    // the final row would place the incoming message after the wrong day.
    Channel mixed("other", Channel::Type::None);
    const auto nextDay = make("next-day", 86400);
    mixed.addMessagesAtStart({a, nextDay, b});
    mixed.fillInMissingMessages({b, c});
    EXPECT_EQ(mixed.getMessageSnapshot(),
              (std::vector<MessagePtr>{a, c, nextDay, b}));
}

TEST(ChannelViewTest, InlineModerationHoverKeepsButtonsWithoutHints)
{
    MockApplication app;
    const QStringList commands{"/ban {user.name}", "/timeout {user.name} 10m",
                               "/delete {msg.id}", "/pin {msg.id}", "!custom {user.name}"};
    for (const auto &command : commands)
        app.settings.moderationActions.append(ModerationAction(command));

    ChannelView view(nullptr);
    view.setOverrideFlags(MessageElementFlag::ModeratorTools);
    view.resize(500, 140);
    view.show();
    auto channel = std::make_shared<Channel>(QStringLiteral("fixture"),
                                             Channel::Type::None);
    view.setChannel(channel);
    MessageBuilder builder;
    builder.emplace<TwitchModerationElement>(true, false, false);
    channel->addMessage(builder.release(), MessageContext::Repost);
    QImage image(view.size(), QImage::Format_ARGB32_Premultiplied);
    view.render(&image);
    const auto &rows = view.getMessagesSnapshot();
    ASSERT_EQ(rows.size(), 1);
    QHash<QString, QPoint> centers;
    for (int y = 0; y < rows[0]->getHeight(); ++y)
        for (int x = 0; x < view.width(); ++x)
            if (const auto *el = rows[0]->getElementAt(QPointF(x, y));
                el && el->getLink().type == Link::UserAction)
                centers.insert(el->getLink().value, el->getRect().center().toPoint());

    const auto hintVisible = [] {
        return std::ranges::any_of(QApplication::topLevelWidgets(), [](QWidget *widget) {
            return widget->objectName() == "NoctisTextTooltip" && widget->isVisible();
        });
    };
    for (const auto &command : commands)
    {
        ASSERT_TRUE(centers.contains(command));
        const auto point = centers.value(command);
        const auto global = view.mapToGlobal(point);
        noctistooltip::showText(global, "Previous hint", &view);
        ASSERT_TRUE(hintVisible());
        QMouseEvent move(QEvent::MouseMove, point, global, Qt::NoButton,
                         Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(&view, &move);
        EXPECT_EQ(view.cursor().shape(), Qt::PointingHandCursor);
        EXPECT_FALSE(hintVisible());
    }
}

TEST(ChannelViewTest, FreshProfileShowsHighlightWhenChatFits)
{
    MockApplication app;
    EXPECT_TRUE(app.settings.enableSelfHighlight);
    EXPECT_FALSE(app.settings.hideScrollbarHighlights);
    ChannelView view(nullptr);
    view.resize(320, 180);
    view.show();

    auto channel = std::make_shared<Channel>(QStringLiteral("fixture"),
                                             Channel::Type::None);
    view.setChannel(channel);
    MessageBuilder builder;
    builder->flags.set(MessageFlag::Highlighted);
    const QColor markerColor(208, 52, 92);
    builder->highlightColor = std::make_shared<QColor>(markerColor);
    channel->addMessage(builder.release(), MessageContext::Repost);

    ASSERT_TRUE(view.scrollbar()->isHidden());
    const auto marker = [&] {
        QImage image(view.size(), QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        view.render(&image);
        const QRect area = view.scrollbar()->geometry();
        return image.pixelColor(area.right(), area.top() + area.height() / 2);
    };
    EXPECT_EQ(marker(), markerColor);
    app.settings.hideScrollbarHighlights = true;
    EXPECT_NE(marker(), markerColor);
    app.settings.hideScrollbarHighlights = false;
    EXPECT_EQ(marker(), markerColor);
}

TEST(ChannelViewTest, ReadTwitchAlertsStayReadAcrossReplays)
{
    MockApplication app;
    ChannelView view(nullptr);
    auto channel = std::make_shared<Channel>(QStringLiteral("fixture"),
                                             Channel::Type::Twitch);
    const auto base = QDateTime::fromMSecsSinceEpoch(1780000000000LL);
    const auto send = [&](QString id, int offset) {
        MessageBuilder b;
        b->flags.set(MessageFlag::Highlighted, MessageFlag::ShowInMentions);
        b->channelName = channel->getName();
        b->id = std::move(id);
        b->serverReceivedTime = base.addMSecs(offset);
        channel->addMessage(b.release(), MessageContext::Repost);
    };
    send("loaded", 0);
    view.setChannel(channel);
    int alerts = 0;
    pajlada::Signals::ScopedConnection connection =
        view.tabHighlightRequested.connect([&](const TabHighlight &event) {
            if (event.state == HighlightState::Highlighted) ++alerts;
        });
    send("loaded", 0);
    EXPECT_EQ(alerts, 0);
    send("first", 1);
    send("second", 2);
    send("third", 3);
    EXPECT_EQ(alerts, 3);
    view.updateLastReadMessage();
    alerts = 0;
    send("first", 1);
    send("second", 2);
    send("third", 3);
    send("missing-old", 1);
    send("first", 4);
    EXPECT_EQ(alerts, 0);
    send("same-time", 3);
    send("new", 5);
    EXPECT_EQ(alerts, 2);
    channel = std::make_shared<Channel>(QStringLiteral("other"), Channel::Type::Twitch);
    view.setChannel(channel);
    send("first", 1);
    EXPECT_EQ(alerts, 3);
}

TEST(ChannelViewTest, UnreadChatExcludesHistoryOwnSystemAndDuplicateIds)
{
    MockApplication app;
    app.accounts.twitch.accounts.append(
        std::make_shared<TwitchAccount>("own_fixture", "", "", "930117"));
    ChannelView view(nullptr);
    auto channel = std::make_shared<Channel>(QStringLiteral("fixture"),
                                             Channel::Type::Twitch);
    auto append = [&](const QString &id, MessageFlags flags = {}, QString uid = "930118") {
        MessageBuilder builder;
        builder->flags = flags;
        builder->channelName = channel->getName();
        builder->loginName = "viewer";
        builder->userID = uid;
        builder->id = id;
        channel->addMessage(builder.release(), MessageContext::Repost);
    };
    append("snapshot");
    view.setChannel(channel);
    QStringList seen;
    pajlada::Signals::ScopedConnection connection =
        view.tabHighlightRequested.connect([&](const TabHighlight &event) {
            ASSERT_EQ(event.state, HighlightState::NewMessage);
            ASSERT_NE(event.message, nullptr);
            seen.append(event.message->id);
        });
    append("snapshot");
    append("history", {MessageFlag::RecentMessage});
    append("offline", {MessageFlag::DisconnectedMessage});
    append("own", {}, "930117");
    append("status", {MessageFlag::System});
    append("silent", {MessageFlag::DoNotTriggerNotification});
    append("live");
    append("live");
    append("another");
    EXPECT_EQ(seen, QStringList({"live", "another"}));
}

TEST(ChannelViewTest, SearchFiltersFollowChatFontBeforeAndAfterExpansion)
{
    class SearchApplication final : public MockApplication
    {
    public:
        HotkeyController *getHotkeys() override
        {
            return &this->hotkeys;
        }
        HotkeyController hotkeys;
    } app;

    SearchPopup search(nullptr);
    auto *toggle = search.findChild<QPushButton *>("SearchFilters");
    ASSERT_NE(toggle, nullptr);
    search.setOverrideScale(1.25F);
    const auto checkFont = [&](QWidget *control, FontStyle style) {
        const auto expected = app.fonts.getFont(style, search.scale());
        const auto actual = control->font();
        EXPECT_EQ(actual.family(), expected.family());
        EXPECT_EQ(actual.weight(), expected.weight());
        EXPECT_EQ(actual.styleName(), expected.styleName());
        EXPECT_EQ(actual.pixelSize(), expected.pixelSize());
        EXPECT_EQ(actual.pointSizeF(), expected.pointSizeF());
    };
    checkFont(toggle, FontStyle::ChatMedium);
    toggle->setChecked(true);
    const auto groups = search.findChildren<QToolButton *>("SearchGroup");
    const auto options = search.findChildren<QCheckBox *>();
    const auto fields = search.findChildren<QLineEdit *>();
    ASSERT_FALSE(groups.empty());
    ASSERT_FALSE(options.empty());
    ASSERT_GE(fields.size(), 2);
    for (float scale : {1.25F, 1.5F, 1.0F})
    {
        search.setOverrideScale(scale);
        checkFont(toggle, FontStyle::ChatMedium);
        for (auto *group : groups)
            checkFont(group, FontStyle::ChatMediumBold);
        for (auto *box : options)
            checkFont(box, FontStyle::ChatMedium);
        for (auto *field : fields)
            checkFont(field, FontStyle::ChatMedium);
    }
    app.settings.chatFontSize = 17;
    checkFont(groups.front(), FontStyle::ChatMediumBold);
    checkFont(options.front(), FontStyle::ChatMedium);
    checkFont(toggle, FontStyle::ChatMedium);
}

TEST(ChannelViewTest, BanBadgeRowAlignsWithCardsAndUsesCompactFont)
{
    MockApplication app;
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    ChatBanVisibility preferences(directory.filePath("visibility.ini"));
    for (const auto margins : {QMargins(8, 6, 8, 0), QMargins(10, 4, 10, 8)})
    {
        QWidget host;
        QVBoxLayout layout(&host);
        layout.setContentsMargins(0, 0, 0, 0);
        auto *row = preferences.createRow(&host, margins);
        layout.addWidget(row);
        auto *box = row->findChild<QCheckBox *>();
        ASSERT_NE(box, nullptr);
        preferences.bind(&host, "930118");
        QFont compact("Noctis Montserrat");
        compact.setPixelSize(13);
        compact.setWeight(QFont::DemiBold);
        box->setFont(compact);
        host.setStyleSheet("QWidget { background: #14141b; }");
        host.resize(362, row->sizeHint().height());
        host.ensurePolished();
        layout.activate();
        row->layout()->activate();
        EXPECT_EQ(box->x(), margins.left());
        EXPECT_GE(box->y(), margins.top());
        EXPECT_GE(row->height() - box->geometry().bottom() - 1, margins.bottom());
        EXPECT_EQ(box->font().family(), compact.family());
        EXPECT_EQ(box->font().weight(), compact.weight());
        EXPECT_EQ(box->font().pixelSize(), compact.pixelSize());
        QStyleOptionButton option;
        option.initFrom(box);
        option.text = box->text();
        const auto indicator = box->style()->subElementRect(
            QStyle::SE_CheckBoxIndicator, &option, box);
        const auto text = box->style()->subElementRect(
            QStyle::SE_CheckBoxContents, &option, box);
        EXPECT_LE(qAbs(indicator.center().y() - text.center().y()), 1);
        EXPECT_TRUE(box->rect().contains(indicator));
        const auto output = qEnvironmentVariable("NOCTIS_BAN_ROW_PREVIEW_DIR");
        if (!output.isEmpty())
        {
            box->setText(QStringLiteral("Скрыть значок банов в чате"));
            for (const auto checked : {false, true})
            {
                box->setChecked(checked);
                ASSERT_TRUE(row->grab().save(QDir(output).filePath(
                    QStringLiteral("row-%1-%2.png").arg(margins.left()).arg(int(checked)))));
            }
        }
        preferences.bind(&host, {});
        EXPECT_TRUE(row->isHidden());
    }
}

TEST(ChannelViewTest, BanBadgePreferenceTracksTwitchIdAndPersistsOnlyInProfile)
{
    MockApplication app;
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const auto path = directory.filePath("visibility.ini");
    ChatBanVisibility preferences(path);
    QWidget card, pinned;
    auto *row = preferences.createRow(&card, {8, 6, 8, 0});
    auto *pinnedRow = preferences.createRow(&pinned, {10, 4, 10, 8});
    auto *toggle = row->findChild<QCheckBox *>();
    auto *other = pinnedRow->findChild<QCheckBox *>();
    ASSERT_TRUE(toggle && other);
    preferences.bind(&card, "930118");
    preferences.bind(&pinned, "930118");
    EXPECT_FALSE(toggle->isChecked());
    toggle->click();
    EXPECT_TRUE(other->isChecked());
    EXPECT_TRUE(preferences.hidden("930118"));
    EXPECT_FALSE(preferences.hidden("930119"));
    EXPECT_TRUE(ChatBanVisibility(path).hidden("930118"));
    EXPECT_FALSE(ChatBanVisibility(directory.filePath("other.ini")).hidden("930118"));
    preferences.bind(&card, "930119");
    EXPECT_FALSE(toggle->isChecked());
    preferences.bind(&card, "kick:930118");
    EXPECT_TRUE(row->isHidden());
    EXPECT_FALSE(preferences.setHidden("login", true));
    other->click();
    EXPECT_FALSE(ChatBanVisibility(path).hidden("930118"));
}

TEST(ChannelViewTest, TabAlertsOnlyForLiveMessages)
{
    MockApplication app;
    ChannelView view(nullptr);
    auto channel = std::make_shared<Channel>(QStringLiteral("fixture"),
                                             Channel::Type::None);
    view.setChannel(channel);
    std::vector<HighlightState> alerts;
    pajlada::Signals::ScopedConnection connection =
        view.tabHighlightRequested.connect([&](const TabHighlight &alert) {
            alerts.push_back(alert.state);
        });
    const MessageFlags highlight = {MessageFlag::Highlighted,
                                    MessageFlag::ShowInMentions};
    auto append = [&](MessageFlags flags, std::optional<MessageFlags> overrideFlags = {}) {
        MessageBuilder builder;
        builder->flags = flags;
        channel->addMessage(builder.release(), MessageContext::Repost, overrideFlags);
    };

    append(highlight | MessageFlag::RecentMessage, highlight);
    append(highlight, highlight | MessageFlag::DoNotTriggerNotification);
    app.settings.shownSimilarTriggerHighlights = false;
    append(highlight | MessageFlag::Similar, highlight);
    append(highlight, highlight | MessageFlag::Similar);
    EXPECT_TRUE(alerts.empty());

    app.settings.shownSimilarTriggerHighlights = true;
    append(highlight | MessageFlag::Similar);
    EXPECT_EQ(alerts, (std::vector{HighlightState::Highlighted}));
    alerts.clear();
    append(highlight);
    EXPECT_EQ(alerts, (std::vector{HighlightState::Highlighted}));
}

TEST(ChannelViewTest, RepetitionDetectionRespectsOriginalRestrictions)
{
    MockApplication app;
    EXPECT_TRUE(app.settings.enableRepeatedMessageDetector);
    EXPECT_TRUE(app.settings.repeatedMessagesOnlyModChannels);
    EXPECT_TRUE(app.settings.repeatedMessagesShowOnlyModerationMode);
    RepeatedMessageDetector detector;
    RepeatedMessageCheck check{
        .channelID = "123", .userID = "456", .messageID = "one",
        .message = "repeated fixture message", .channelCanModerate = false,
    };
    EXPECT_FALSE(detector.check(check));
    app.settings.repeatedMessagesOnlyModChannels = false;
    EXPECT_FALSE(detector.check(check));
    check.messageID = "two";
    EXPECT_EQ(detector.check(check), 2);
    EXPECT_FALSE(detector.check(check)); // duplicate delivery does not count
    check.channelID = "789";
    check.messageID = "three";
    EXPECT_FALSE(detector.check(check)); // state is channel-specific
    app.settings.repeatedMessagesOnlyModChannels = true;
    check.messageID = "four";
    EXPECT_FALSE(detector.check(check));
    check.channelCanModerate = true;
    EXPECT_EQ(detector.check(check), 2);
    check.senderIsModerator = true;
    check.messageID = "five";
    EXPECT_FALSE(detector.check(check));
    check.senderIsModerator = false;
    check.senderIsBroadcaster = true;
    check.messageID = "six";
    EXPECT_FALSE(detector.check(check));
    check.senderIsBroadcaster = false;
    check.historical = true;
    EXPECT_FALSE(detector.check(check));
}

TEST(ChannelViewTest, TwitchAppealActionsValidateScopeAndAdvanceEachKind)
{
    using TwitchGql::AppealHistory;
    const auto connection = [](QString kind, QString id, QString cursor, bool more) {
        const QJsonObject node{{"id", id}, {"timestamp", "2026-12-10T01:02:03.123Z"},
                              {"type", kind}, {"localizedLabel", QJsonObject{{"fallbackString", "Event"}}}};
        return QJsonObject{{"__typename", "ModLogsTargetedActionsConnection"},
            {"edges", QJsonArray{QJsonObject{{"cursor", cursor}, {"node", node}}}},
            {"pageInfo", QJsonObject{{"hasNextPage", more}}}};
    };
    QJsonObject logs;
    for (const auto *name : {"BAN", "TIMEOUT", "UNBAN", "UNTIMEOUT", "WARN",
                              "ACKNOWLEDGE_WARNING", "UNBAN_REQUEST_CREATED",
                              "UNBAN_REQUEST_APPROVED", "UNBAN_REQUEST_DENIED"})
        logs.insert(name, connection(name, name, name, false));
    logs.insert("BAN", connection("BAN", "ban1", "cursor1", true));
    logs.insert("TIMEOUT", connection("TIMEOUT", "timeout1", "cursor2", true));
    const auto response = [&]() {
        return QJsonObject{{"data", QJsonObject{{"reviewTarget", QJsonObject{{"id", "42"}}},
            {"reviewChannel", QJsonObject{{"id", "27"}}}, {"viewerCardModLogs", logs}}}};
    };
    const auto parse = [&](const QString &cursor = {}) {
        return TwitchGql::parseAppealPage(response(), "27", "42", cursor, AppealHistory::Actions);
    };
    auto first = parse();
    ASSERT_TRUE(first);
    ASSERT_EQ(first->data.actions.size(), 9);
    EXPECT_FALSE(first->incomplete);
    EXPECT_TRUE(first->data.hasNextPage);
    EXPECT_EQ(first->data.actions.front().targetId, "42");
    EXPECT_EQ(first->data.actions.front().text, "Event");
    EXPECT_FALSE(TwitchGql::parseAppealPage(response(), "27", "43", {}, AppealHistory::Actions));
    EXPECT_FALSE(TwitchGql::parseAppealPage(response(), "28", "42", {}, AppealHistory::Actions));
    EXPECT_FALSE(parse(first->data.nextCursor));
    logs.insert("TIMEOUT", connection("TIMEOUT", "timeout2", "cursor3", false));
    EXPECT_FALSE(parse(first->data.nextCursor));
    logs.insert("BAN", connection("BAN", "ban2", "cursor4", false));
    auto last = parse(first->data.nextCursor);
    ASSERT_TRUE(last);
    EXPECT_FALSE(last->data.hasNextPage);
    EXPECT_EQ(last->data.actions.size(), 2);
    logs.insert("WARN", QJsonObject{{"__typename", "ModLogsTargetedActionsError"}});
    auto partial = parse();
    ASSERT_TRUE(partial);
    EXPECT_TRUE(partial->incomplete);
    EXPECT_EQ(partial->data.actions.size(), 8);
    logs.insert("BAN", connection("TIMEOUT", "foreign", "cursor4", false));
    EXPECT_FALSE(parse());
    logs.insert("BAN", connection("BAN", "broken", "", true));
    EXPECT_FALSE(parse());
    logs.insert("BAN", connection("BAN", "ban3", "next", false));
    auto error = response();
    error.insert("errors", QJsonArray{QJsonObject{{"message", "denied"}}});
    EXPECT_FALSE(TwitchGql::parseAppealPage(error, "27", "42", {}, AppealHistory::Actions));
    auto basic = TwitchGql::parseAppealPage(response(), "27", "42", {}, AppealHistory::BasicActions);
    ASSERT_TRUE(basic);
    EXPECT_TRUE(basic->incomplete);
    EXPECT_EQ(basic->data.actions.size(), 2);
}

TEST(ChannelViewTest, TwitchAppealCommentsBelongToThisChannelOnly)
{
    QJsonObject node{{"id", "note"}, {"timestamp", "2026-12-10T01:02:03Z"},
                     {"text", "Moderator note"}, {"channel", QJsonObject{{"id", "27"}}},
                     {"author", QJsonObject{{"id", "16"}, {"login", "mod"}}}};
    const auto parse = [&](const QString &cursor = {}) {
        const QJsonObject connection{{"__typename", "ModLogsCommentConnection"},
            {"edges", QJsonArray{QJsonObject{{"cursor", "next"}, {"node", node}}}},
            {"pageInfo", QJsonObject{{"hasNextPage", true}}}};
        const QJsonObject data{{"reviewTarget", QJsonObject{{"id", "42"}}},
            {"reviewChannel", QJsonObject{{"id", "27"}}},
            {"viewerCardModLogs", QJsonObject{{"comments", connection}}}};
        return TwitchGql::parseAppealPage(QJsonObject{{"data", data}}, "27", "42", cursor,
                                          TwitchGql::AppealHistory::Comments);
    };
    auto first = parse();
    ASSERT_TRUE(first);
    ASSERT_EQ(first->data.actions.size(), 1);
    EXPECT_EQ(first->data.actions.front().moderatorLogin, "mod");
    EXPECT_EQ(first->data.actions.front().text, "Moderator note");
    EXPECT_EQ(first->data.nextCursor, "next");
    EXPECT_FALSE(parse("next"));
    node.insert("channel", QJsonObject{{"id", "28"}});
    EXPECT_FALSE(parse());
    node.remove("channel");
    EXPECT_FALSE(parse());
}

TEST(ChannelViewTest, TwitchUsercardSummaryRequiresSelectedAccountAndPreservesPartialResults)
{
    const auto connection = [](QString id) {
        return QJsonObject{{"__typename", "ModLogsTargetedActionsConnection"},
            {"count", QJsonValue::Null},
            {"edges", QJsonArray{QJsonObject{{"node", QJsonObject{{"id", id}}}}}},
            {"pageInfo", QJsonObject{{"hasNextPage", true}}}};
    };
    const QJsonObject logs{{"bans", connection("ban1")}, {"timeouts", connection("timeout1")}};
    const QJsonObject data{{"currentUser", QJsonObject{{"id", "41"}}},
                           {"viewerCardModLogs", logs}, {"chatRoomBanStatus", QJsonValue::Null}};
    QJsonObject response{{"data", data}};
    const auto ok = TwitchGql::parseCardModeration(QJsonArray{response}, "41");
    ASSERT_TRUE(ok.complete());
    EXPECT_EQ(ok.counts.bans, 1);
    EXPECT_TRUE(ok.counts.moreBans);
    EXPECT_FALSE(ok.status->permanentlyBanned);
    const auto wrong = TwitchGql::parseCardModeration(response, "7");
    EXPECT_FALSE(wrong.status);
    EXPECT_FALSE(wrong.counts.bans);
    EXPECT_EQ(wrong.error, TwitchGql::CardError::Login);
    response.insert("errors", QJsonArray{
        QJsonObject{{"message", "forbidden"}, {"path", QJsonArray{"chatRoomBanStatus"}}},
        QJsonObject{{"message", "forbidden"}, {"path", QJsonArray{"viewerCardModLogs", "bans"}}}});
    const auto partial = TwitchGql::parseCardModeration(response, "41");
    EXPECT_EQ(partial.error, TwitchGql::CardError::Permission);
    EXPECT_FALSE(partial.status);
    EXPECT_FALSE(partial.counts.bans);
    EXPECT_EQ(partial.counts.timeouts, 1);
    EXPECT_TRUE(partial.counts.moreTimeouts);
    EXPECT_FALSE(TwitchGql::parseCardModeration(QJsonArray{response, response}, "41").status);
}

TEST(ChannelViewTest, TwitchUsercardLiveRestrictionsAreFreshScopedAndOrdered)
{
    using namespace liveRestriction;
    const auto now = QDateTime::fromString("2026-12-24T02:11:00Z", Qt::ISODate);
    const auto expires = now.addSecs(600);
    observe("17", "500", "33", {Kind::Timeout, now, expires}, now);
    const auto timeout = lookup("17", "500", "33", now);
    ASSERT_TRUE(timeout);
    EXPECT_EQ(timeout->until, expires);
    EXPECT_FALSE(lookup("17", "501", "33", now));
    EXPECT_FALSE(lookup("18", "500", "33", now));
    EXPECT_FALSE(lookup("17", "500", "32", now));
    EXPECT_FALSE(lookup("17", "500", "33", now.addSecs(61)));
    observe("17", "500", "33", {Kind::Lift, now.addSecs(1), {}}, now);
    observe("17", "500", "33", {Kind::Ban, now, {}}, now);
    const auto lift = lookup("17", "500", "33", now.addSecs(1));
    ASSERT_TRUE(lift);
    EXPECT_EQ(lift->kind, Kind::Lift);
    observe("17", "500", "34", {Kind::Timeout, now, now.addSecs(5)}, now);
    EXPECT_FALSE(lookup("17", "500", "34", now.addSecs(5)));
    observe("17", "500", "35", {Kind::Timeout, now, {}}, now);
    EXPECT_FALSE(lookup("17", "500", "35", now));
    disconnectRoom("500");
    EXPECT_FALSE(lookup("17", "500", "33", now.addSecs(2)));
}

TEST(ChannelViewTest, TwitchUsercardCountsAreAuthoritativeOrUnavailable)
{
    const auto connection = [](int count, bool more) {
        return QJsonObject{{"__typename", "ModLogsTargetedActionsConnection"},
                           {"count", count},
                           {"pageInfo", QJsonObject{{"hasNextPage", more}}}};
    };
    const auto response = [](QJsonObject bans, QJsonObject timeouts) {
        return QJsonObject{{"data", QJsonObject{{"viewerCardModLogs",
            QJsonObject{{"bans", bans}, {"timeouts", timeouts}}}}}};
    };
    auto counts = TwitchGql::parseUsercardModerationCounts(
        response(connection(0, false), connection(99, true)));
    ASSERT_TRUE(counts);
    EXPECT_EQ(counts->bans, 0);
    EXPECT_FALSE(counts->moreBans);
    EXPECT_EQ(counts->timeouts, 99);
    EXPECT_TRUE(counts->moreTimeouts);
    auto zero = connection(0, false);
    zero.remove("pageInfo");
    counts = TwitchGql::parseUsercardModerationCounts(response(zero, zero));
    ASSERT_TRUE(counts);
    EXPECT_EQ(counts->bans, 0);
    EXPECT_EQ(counts->timeouts, 0);
    auto emptyPage = connection(0, false);
    emptyPage["count"] = QJsonValue::Null;
    counts = TwitchGql::parseUsercardModerationCounts(response(emptyPage, zero));
    ASSERT_TRUE(counts);
    EXPECT_FALSE(counts->bans);
    EXPECT_EQ(counts->timeouts, 0);
    emptyPage["edges"] = QJsonArray{};
    counts = TwitchGql::parseUsercardModerationCounts(response(emptyPage, emptyPage));
    ASSERT_TRUE(counts);
    EXPECT_EQ(counts->bans, 0);
    EXPECT_EQ(counts->timeouts, 0);
    counts = TwitchGql::parseUsercardModerationCounts(
        response({{"__typename", "ModLogsTargetedActionsError"}}, connection(0, false)));
    ASSERT_TRUE(counts);
    EXPECT_FALSE(counts->bans);
    EXPECT_EQ(counts->timeouts, 0);
    counts = TwitchGql::parseUsercardModerationCounts(
        response(connection(-1, false), connection(0, false)));
    ASSERT_TRUE(counts);
    EXPECT_FALSE(counts->bans);
    EXPECT_EQ(counts->timeouts, 0);
    EXPECT_FALSE(TwitchGql::parseUsercardModerationCounts(response({}, {})));
    EXPECT_FALSE(TwitchGql::parseUsercardModerationCounts(QJsonObject{}));
}

TEST(ChannelViewTest, TwitchUsercardMessageCountUsesOnlyAuthorizedConnectionData)
{
    const auto response = [](QJsonObject messages) {
        return QJsonObject{{"data", QJsonObject{{"viewerCardModLogs",
            QJsonObject{{"messages", messages}}}}}};
    };
    QJsonObject connection{{"__typename", "ViewerCardModLogsMessagesConnection"},
        {"count", 42}};
    auto count = TwitchGql::parseUsercardMessageCount(response(connection), "1001");
    ASSERT_TRUE(count && count->count);
    EXPECT_EQ(*count->count, 42);
    connection["count"] = 0;
    count = TwitchGql::parseUsercardMessageCount(response(connection), "1001");
    ASSERT_TRUE(count && count->count);
    EXPECT_EQ(*count->count, 0);
    connection.remove("count");
    EXPECT_FALSE(TwitchGql::parseUsercardMessageCount(response(connection), "1001"));
    connection["edges"] = QJsonArray{};
    connection["pageInfo"] = QJsonObject{{"hasNextPage", false}};
    count = TwitchGql::parseUsercardMessageCount(response(connection), "1001");
    ASSERT_TRUE(count && count->count);
    EXPECT_EQ(*count->count, 0);
    const auto row = [](QString type, QString id, QString uid) {
        return QJsonObject{{"node", QJsonObject{{"__typename", type}, {"id", id},
            {"sender", QJsonObject{{"id", uid}}}}}};
    };
    connection["edges"] = QJsonArray{row("ViewerCardModLogsChatMessage", "a", "1001"),
        row("ViewerCardModLogsChatMessage", "a", "1001"),
        row("ViewerCardModLogsChatMessage", "b", "1001"),
        row("ViewerCardModLogsChatMessage", "foreign", "1002"),
        row("ViewerCardModLogsCaughtMessage", "held", "1001")};
    count = TwitchGql::parseUsercardMessageCount(response(connection), "1001");
    ASSERT_TRUE(count);
    EXPECT_FALSE(count->count);
    EXPECT_EQ(count->ids.size(), 2);
    EXPECT_TRUE(count->ids.contains("a"));
    EXPECT_TRUE(count->ids.contains("b"));
    connection["__typename"] = "ViewerCardModLogsMessagesError";
    EXPECT_FALSE(TwitchGql::parseUsercardMessageCount(response(connection), "1001"));
    EXPECT_FALSE(TwitchGql::parseUsercardMessageCount(QJsonObject{}, "1001"));
}

TEST(ChannelViewTest, AppealContextUsesOnlyEarlierMessagesAndPreservesRedactions)
{
    struct Row { QDateTime time; };
    const auto ban = QDateTime::fromSecsSinceEpoch(100);
    const QVector<Row> rows{{ban.addSecs(-1)}, {ban.addMSecs(-1)}, {ban}, {ban.addSecs(1)}};
    EXPECT_EQ(appealcontext::lastBefore(rows, ban), &rows.at(1));
    EXPECT_EQ(appealcontext::lastBefore(rows, ban.addSecs(-2)), nullptr);
    EXPECT_EQ(appealcontext::lastBefore(rows, {}), nullptr);
    EXPECT_EQ(appealcontext::lastBefore(QVector<Row>{}, ban), nullptr);
    QJsonObject deleted{{"__typename", "ViewerCardModLogsChatMessage"}, {"id", "removed"},
        {"sender", QJsonObject{{"id", "42"}, {"login", "user"}}},
        {"isDeleted", true}, {"sentAt", "2026-12-24T11:00:00Z"}};
    const auto response = [&] {
        QJsonObject messages{{"edges", QJsonArray{QJsonObject{{"node", deleted}}}},
                             {"pageInfo", QJsonObject{{"hasNextPage", false}}}};
        return QJsonObject{{"data", QJsonObject{{"viewerCardModLogs", QJsonObject{{"messages", messages}}}}}};
    };
    auto card = TwitchGql::parseUsercardMessagePage(response(), "42", {});
    ASSERT_TRUE(card);
    EXPECT_TRUE(card->messages.isEmpty());
    auto page = TwitchGql::parseSenderHistoryPage(response(), "42", {}, true);
    ASSERT_TRUE(page);
    ASSERT_EQ(page->messages.size(), 1);
    EXPECT_TRUE(page->messages.front().isDeleted);
    EXPECT_TRUE(page->messages.front().text.isEmpty());
    EXPECT_FALSE(TwitchGql::parseSenderHistoryPage(response(), "43", {}, true));
    deleted["sender"] = QJsonObject{{"id", "42"}};
    deleted["content"] = QJsonObject{{"text", "context"}};
    page = TwitchGql::parseSenderHistoryPage(response(), "42", {}, true);
    ASSERT_TRUE(page);
    ASSERT_EQ(page->messages.size(), 1);
    EXPECT_EQ(page->messages.front().text, "context");
}

TEST(ChannelViewTest, TwitchUsercardHistoryRejectsDeniedMalformedAndStalledPages)
{
    const auto response = [](QJsonObject messages) {
        return QJsonObject{{"data", QJsonObject{{"viewerCardModLogs",
            QJsonObject{{"messages", messages}}}}}};
    };
    const auto row = [](QString id, QString uid, QString type = "ViewerCardModLogsChatMessage") {
        return QJsonObject{{"cursor", id + "-cursor"},
            {"node", QJsonObject{{"__typename", type}, {"id", id},
                {"sentAt", "2026-11-29T12:00:00Z"},
                {"sender", QJsonObject{{"id", uid}, {"login", "viewer"}}},
                {"content", QJsonObject{{"text", "fixture"}}}}}};
    };
    QJsonObject connection{{"__typename", "ViewerCardModLogsMessagesConnection"},
        {"edges", QJsonArray{}}, {"pageInfo", QJsonObject{{"hasNextPage", false}}}};
    auto page = TwitchGql::parseUsercardMessagePage(response(connection), "1001", {});
    ASSERT_TRUE(page);
    EXPECT_TRUE(page->messages.isEmpty());
    EXPECT_FALSE(page->hasNextPage);
    connection["edges"] = QJsonArray{row("a", "1001"),
        row("held", "1001", "ViewerCardModLogsCaughtMessage"),
        row("action", "1001", "ViewerCardModLogsModActionsMessage")};
    connection["pageInfo"] = QJsonObject{{"hasNextPage", true}};
    page = TwitchGql::parseUsercardMessagePage(response(connection), "1001", {});
    ASSERT_TRUE(page);
    EXPECT_EQ(page->messages.size(), 1);
    EXPECT_EQ(page->messages.front().id, "a");
    EXPECT_EQ(page->nextCursor, "action-cursor"); // omitted rows still advance
    EXPECT_TRUE(page->hasNextPage);
    EXPECT_FALSE(TwitchGql::parseUsercardMessagePage(response(connection), "1001", "action-cursor"));
    connection["edges"] = QJsonArray{row("foreign", "1002")};
    EXPECT_FALSE(TwitchGql::parseUsercardMessagePage(response(connection), "1001", {}));
    connection["edges"] = QJsonArray{};
    EXPECT_FALSE(TwitchGql::parseUsercardMessagePage(response(connection), "1001", {}));
    connection.remove("pageInfo");
    EXPECT_FALSE(TwitchGql::parseUsercardMessagePage(response(connection), "1001", {}));
    EXPECT_FALSE(TwitchGql::parseUsercardMessagePage(response({{"__typename", "ViewerCardModLogsMessagesError"}}), "1001", {}));
    EXPECT_FALSE(TwitchGql::parseUsercardMessagePage(QJsonObject{}, "1001", {}));
}

TEST(ChannelViewTest, TwitchUsercardRestrictionDistinguishesActiveTimeoutAndPermanentBan)
{
    const auto response = [](QJsonValue value) {
        return QJsonObject{{"data", QJsonObject{{"chatRoomBanStatus", value}}}};
    };
    const auto now = QDateTime::fromString("2026-11-29T12:05:00Z", Qt::ISODate);
    const auto expiry = QDateTime::fromString("2026-11-29T12:10:00Z", Qt::ISODate);
    const auto record = QJsonObject{{"createdAt", "2026-11-29T12:00:00Z"},
                                   {"expiresAt", "2026-11-29T12:10:00Z"}};
    auto status = TwitchGql::parseChatRestrictionStatus(response(record), now);
    ASSERT_TRUE(status);
    EXPECT_FALSE(status->permanentlyBanned);
    EXPECT_EQ(status->timeoutExpiresAt, expiry);
    status = TwitchGql::parseChatRestrictionStatus(response(record), expiry.addSecs(1));
    ASSERT_TRUE(status);
    EXPECT_FALSE(status->timeoutExpiresAt.isValid());
    status = TwitchGql::parseChatRestrictionStatus(response(QJsonObject{
        {"createdAt", "2026-11-29T12:00:00Z"}, {"expiresAt", QJsonValue::Null}}), now);
    ASSERT_TRUE(status);
    EXPECT_TRUE(status->permanentlyBanned);
    EXPECT_FALSE(TwitchGql::parseChatRestrictionStatus(response(QJsonObject{
        {"createdAt", "2026-11-29T12:00:00Z"}, {"expiresAt", "invalid"}}), now));
    EXPECT_FALSE(TwitchGql::parseChatRestrictionStatus(response(QJsonObject{}), now));
}

TEST(ChannelViewTest, TwitchFollowLookupRejectsAggregateOnlyOrWrongIdentity)
{
    using Response = HelixGetChannelFollowersResponse;
    EXPECT_TRUE(Response::parse(QJsonObject{{"total", 5}}, {}));
    EXPECT_FALSE(Response::parse(QJsonObject{{"total", 5}}, "1001"));
    const auto empty = Response::parse(QJsonObject{{"total", 0}, {"data", QJsonArray{}}}, "1001");
    ASSERT_TRUE(empty);
    EXPECT_FALSE(empty->specifiedFollower);
    const QJsonObject row{{"user_id", "1001"}, {"user_login", "viewer"},
                          {"followed_at", "2026-11-29T12:00:00Z"}};
    const auto found = Response::parse(QJsonObject{{"total", 1}, {"data", QJsonArray{row}}}, "1001");
    ASSERT_TRUE(found && found->specifiedFollower);
    EXPECT_EQ(found->specifiedFollower->userId, "1001");
    EXPECT_FALSE(Response::parse(QJsonObject{{"total", 1}, {"data", QJsonArray{row}}}, "1002"));
    EXPECT_FALSE(Response::parse(QJsonObject{{"total", 1}, {"data", QJsonArray{QJsonObject{{"user_id", "1001"}}}}}, "1001"));
}

TEST(ChannelViewTest, TwitchPermanentBanStatusIsAuthoritative)
{
    const auto result = [](QJsonValue value) {
        return QJsonObject{{"data", QJsonObject{{"chatRoomBanStatus", value}}}};
    };
    EXPECT_EQ(TwitchGql::parseChatBanStatus(result(QJsonValue::Null)), false);
    EXPECT_EQ(TwitchGql::parseChatBanStatus(result(QJsonObject{{"createdAt", "2026-11-29T12:00:00Z"}, {"expiresAt", QJsonValue::Null}})), true);
    EXPECT_EQ(TwitchGql::parseChatBanStatus(result(QJsonObject{{"createdAt", "2026-11-29T12:00:00Z"}, {"expiresAt", "2026-11-29T12:10:00Z"}})), false);
    EXPECT_FALSE(TwitchGql::parseChatBanStatus(result(QJsonObject{{"createdAt", "2026-11-29T12:00:00Z"}})).has_value());
    EXPECT_FALSE(TwitchGql::parseChatBanStatus(QJsonObject{}).has_value());
    EXPECT_FALSE(TwitchGql::parseChatBanStatus(QJsonObject{{"data", QJsonObject{{"chatRoomBanStatus", QJsonValue::Null}}}, {"errors", QJsonArray{QJsonObject{{"message", "Unauthorized"}}}}}).has_value());
}

TEST(ChannelViewTest, ModerationLiftHistoryPersistsSortedAndDeduplicated)
{
    MockApplication app;
    namespace history = eventsub::liftHistory;
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const auto now = QDateTime::currentDateTimeUtc();
    const auto path = dir.filePath(history::fileName("123", "456"));
    const auto makeRow = [&](const char *id, const char *kind, int seconds) {
        return QJsonObject{{"id", QStringLiteral("eventsub-lift:") + QString::fromLatin1(id)},
            {"kind", QString::fromLatin1(kind)}, {"time", now.addSecs(seconds).toString(Qt::ISODateWithMs)},
            {"target", "target"}, {"targetId", "789"}, {"actor", "moderator"}};
    };
    const auto unban = makeRow("one", "unban", -40);
    const auto untimeout = makeRow("two", "untimeout", -20);
    ASSERT_TRUE(history::append(path, untimeout, now));
    ASSERT_TRUE(history::append(path, unban, now));
    ASSERT_TRUE(history::append(path, unban, now));
    const auto rows = history::read(path, now);
    ASSERT_EQ(rows.size(), 2);
    EXPECT_EQ(rows[0], unban);
    EXPECT_EQ(rows[1], untimeout);
    EXPECT_TRUE(history::read(path, now.addDays(31)).empty());
    EXPECT_TRUE(history::read(dir.filePath(history::fileName("124", "456")), now).empty());
    EXPECT_TRUE(history::fileName("../123", "456").isEmpty());
    auto channel = std::make_shared<Channel>("fixture", Channel::Type::Twitch);
    const auto message = [&](const QDateTime &stamp, const QString &id, bool lift) {
        auto row = std::make_shared<Message>();
        row->id = id;
        row->serverReceivedTime = stamp;
        if (lift)
            row->flags.set(MessageFlag::System, MessageFlag::EventSub, MessageFlag::ModerationAction, MessageFlag::Untimeout);
        return row;
    };
    auto normal = message(now.addSecs(-30), "normal", false);
    auto first = message(history::time(unban), unban.value("id").toString(), true);
    auto second = message(history::time(untimeout), untimeout.value("id").toString(), true);
    channel->addMessagesAtStart({normal});
    channel->fillInMissingMessages({first, second});
    channel->fillInMissingMessages({first, second});
    const auto snapshot = channel->getMessageSnapshot();
    ASSERT_EQ(snapshot.size(), 3);
    EXPECT_EQ(snapshot[0], first);
    EXPECT_EQ(snapshot[1], normal);
    EXPECT_EQ(snapshot[2], second);
}

TEST(ChannelViewTest, SavedPunishmentActorRequiresExactEventAndPreservesNotice)
{
    MockApplication app;
    namespace history = eventsub::liftHistory;
    QTemporaryDir dir;
    const auto now = QDateTime::currentDateTimeUtc();
    const auto time = now.addSecs(-20);
    auto notice = MessageBuilder(timeoutMessage, "target", QString{}, false, time).release();
    notice->timeoutUserID = "789";
    VectorMessageSink sink({}, MessageFlag::RecentMessage);
    sink.addOrReplaceTimeout(notice, time);
    ASSERT_TRUE(notice->flags.has(MessageFlag::RecentMessage));
    QJsonObject row{{"id", "eventsub-action:one"}, {"kind", "ban"},
        {"time", time.addMSecs(500).toString(Qt::ISODateWithMs)},
        {"target", "target"}, {"targetId", "789"}, {"actor", "mod"}, {"actorName", "Mod"}};
    const auto path = dir.filePath(history::fileName("123", "456"));
    ASSERT_TRUE(history::append(path, row, now));
    auto rows = history::read(path, now);
    ASSERT_EQ(rows.size(), 1);
    ASSERT_TRUE(history::uniqueMatch(*notice, rows));
    auto enriched = history::withActor(*notice, row);
    ASSERT_TRUE(enriched);
    EXPECT_EQ(enriched->loginName, "mod");
    EXPECT_EQ(enriched->timeoutUserID, "789");
    EXPECT_EQ(enriched->serverReceivedTime, time);
    EXPECT_EQ(enriched->channelNotice, Message::ChannelNotice::ModerationBan);
    EXPECT_TRUE(enriched->messageText.contains("Mod"));
    EXPECT_TRUE(history::missingKind(*enriched).isEmpty());
    auto incorrect = row;
    incorrect["targetId"] = "999";
    EXPECT_FALSE(history::matches(*notice, incorrect));
    incorrect = row; incorrect["kind"] = "timeout";
    EXPECT_FALSE(history::matches(*notice, incorrect));
    incorrect = row; incorrect["source"] = "other";
    EXPECT_FALSE(history::matches(*notice, incorrect));
    incorrect = row; incorrect["time"] = time.addSecs(20).toString(Qt::ISODateWithMs);
    EXPECT_FALSE(history::matches(*notice, incorrect));
    incorrect = row; incorrect["id"] = "eventsub-action:two"; incorrect["actor"] = "other";
    rows.push_back(incorrect);
    EXPECT_FALSE(history::uniqueMatch(*notice, rows));
    notice->count = 2;
    EXPECT_FALSE(history::matches(*notice, row));
}

TEST(ChannelViewTest, RepetitionCounterVisibilityAndSimilarityFilter)
{
    MockApplication app;
    const auto flag = MessageElementFlag::RepeatedMessageCounter;
    ChannelView chat(nullptr, ChannelView::Context::None);
    EXPECT_FALSE(chat.getFlags().has(flag));
    app.settings.repeatedMessagesShowOnlyModerationMode = true;
    EXPECT_FALSE(chat.getFlags().has(flag));
    app.settings.repeatedMessagesShowOnlyModerationMode = false;
    ChannelView card(nullptr, ChannelView::Context::UserCard);
    EXPECT_TRUE(card.getFlags().has(flag));
    app.settings.repeatedMessagesShowInUsercards = false;
    EXPECT_FALSE(card.getFlags().has(flag));

    app.settings.hideSimilar = true;
    app.settings.hideModerated = true;
    MessageBuilder builder;
    builder->flags.set(MessageFlag::Similar, MessageFlag::RepeatedMessage);
    builder.emplace<TextElement>(QStringLiteral("repeat"), MessageElementFlag::Text);
    builder.emplace<TextElement>(QStringLiteral("x2"), flag);
    const auto message = builder.release();
    MessageColors colors{};
    MessageLayoutContext ctx{.messageColors = colors,
                             .flags = {MessageElementFlag::Text, flag},
                             .width = 500, .message = *message};
    const auto hasCounter = [&] {
        MessageLayout layout(message);
        layout.layout(ctx, false);
        for (int y = 0; y < layout.getHeight(); ++y)
            for (int x = 0; x < layout.getWidth(); ++x)
                if (const auto *element = layout.getElementAt({double(x), double(y)});
                    element && element->getCreator().getFlags().has(flag))
                    return true;
        return false;
    };
    EXPECT_TRUE(hasCounter());
    app.settings.hideSimilar = false;
    EXPECT_TRUE(hasCounter());
    ctx.flags.unset(flag);
    EXPECT_FALSE(hasCounter());
    app.settings.enableRepeatedMessageDetector = false;
    EXPECT_FALSE(chat.getFlags().has(flag));
}

TEST(ChannelViewTest, GoToBottomGeometryUpdatesWhenScaleChanges)
{
    MockApplication mockApplication;

    ChannelView view(nullptr);
    view.resize(320, 180);

    const auto widgets = view.findChildren<QWidget *>();
    const auto it =
        std::find_if(widgets.begin(), widgets.end(), [](QWidget *w) {
            return dynamic_cast<Button *>(w) != nullptr &&
                   !w->accessibleName().isEmpty();
        });
    auto *button =
        it == widgets.end() ? nullptr : dynamic_cast<Button *>(*it);
    ASSERT_NE(button, nullptr);

    auto *scrollbar = view.scrollbar();
    ASSERT_NE(scrollbar, nullptr);

    const auto initialHeight = button->height();
    const auto initialScrollbarWidth = scrollbar->width();
    const auto initialLabelFontHeight = button->fontMetrics().height();

    view.setOverrideScale(1.5F);

    EXPECT_GT(button->height(), initialHeight);
    EXPECT_GT(scrollbar->width(), initialScrollbarWidth);
    EXPECT_GT(button->fontMetrics().height(), initialLabelFontHeight);
    EXPECT_GE(button->font().weight(), QFont::DemiBold);
    EXPECT_GE(button->height(), qRound(view.scale() * 26));
    EXPECT_GE(button->height(), button->fontMetrics().height() + qRound(view.scale() * 8));
    EXPECT_EQ(button->geometry().bottom(), view.rect().bottom() - qRound(view.scale() * 5));
    EXPECT_LT(button->geometry().right(), scrollbar->geometry().left());
    EXPECT_LT(button->width(), view.width());
    EXPECT_EQ(scrollbar->width(), int(view.scale() * 16));
}

TEST(ChannelViewTest, TwitchModeratorHistoryBatchKeepsSenderAndCursorPerReply)
{
    const auto response = [](const QString &sender, const QString &cursor) {
        const QJsonObject node{{"__typename", "ViewerCardModLogsChatMessage"},
            {"id", "message-" + sender}, {"sentAt", "2026-11-29T12:00:00Z"},
            {"sender", QJsonObject{{"id", sender}, {"login", "viewer"}}},
            {"content", QJsonObject{{"text", "fixture"}}}};
        const QJsonObject messages{{"edges", QJsonArray{QJsonObject{{"cursor", cursor}, {"node", node}}}},
            {"pageInfo", QJsonObject{{"hasNextPage", true}}}};
        return QJsonObject{{"data", QJsonObject{{"viewerCardModLogs",
            QJsonObject{{"messages", messages}}}}}};
    };
    const QVector<GqlUsercardMessagePageRequest> requests{
        {"1001", "previous"}, {"1002", {}}, {"1003", "stalled"}};
    QJsonArray batch{response("1001", "next"),
        QJsonObject{{"errors", QJsonArray{QJsonObject{{"message", "denied"}}}}},
        response("1003", "stalled")};
    auto parsed = TwitchGql::parseUsercardMessagePages(batch, requests);
    ASSERT_TRUE(parsed);
    ASSERT_TRUE(parsed->at(0));
    EXPECT_EQ(parsed->at(0)->nextCursor, "next");
    EXPECT_FALSE(parsed->at(1));
    EXPECT_FALSE(parsed->at(2));

    batch[1] = response("1003", "other-sender");
    batch[2] = response("1003", "older");
    parsed = TwitchGql::parseUsercardMessagePages(batch, requests);
    ASSERT_TRUE(parsed);
    EXPECT_FALSE(parsed->at(1));
    ASSERT_TRUE(parsed->at(2));
    EXPECT_EQ(parsed->at(2)->messages.front().senderId, "1003");
    batch.removeLast();
    EXPECT_FALSE(TwitchGql::parseUsercardMessagePages(batch, requests));
}

TEST(ModerationWorkspace, AppealsRejectWrongRoomMalformedAndRepeatedCursor)
{
    using namespace moderationWorkspace;
    auto response = [](QJsonArray rows, QString cursor = {}) {
        return QJsonObject{{"data", rows}, {"pagination", cursor.isEmpty() ? QJsonObject{} : QJsonObject{{"cursor", cursor}}}};
    };
    const QJsonObject request{{"id", "appeal"}, {"broadcaster_id", "12"}, {"user_id", "24"},
        {"user_login", "viewer"}, {"user_name", "Viewer"}, {"text", "please review"}, {"status", "pending"},
        {"created_at", "2026-12-01T10:00:00Z"}};
    const auto page = parseAppeals(response({request}, "next"), "12", "pending");
    ASSERT_TRUE(page);
    ASSERT_EQ(page->items.size(), 1);
    EXPECT_EQ(page->items[0].userId, "24");
    EXPECT_EQ(page->cursor, "next");
    EXPECT_FALSE(parseAppeals(response({request}, "next"), "12", "pending", "next"));
    EXPECT_FALSE(parseAppeals(response({request}), "17", "pending"));
    EXPECT_FALSE(parseAppeals(response({request, request}), "12", "pending"));
    EXPECT_FALSE(parseAppeals(response({request}), "12", "approved"));
    EXPECT_FALSE(parseAppeals(QJsonObject{}, "12", "pending"));
    EXPECT_TRUE(parseAppeals(response({}), "12", "pending"));
}

TEST(ModerationWorkspace, AppealDecisionRequiresConfirmedIdentityAndStatus)
{
    using namespace moderationWorkspace;
    QJsonObject row{{"id", "appeal"}, {"broadcaster_id", "12"}, {"moderator_id", "34"},
        {"user_id", "24"}, {"status", "approved"}, {"resolved_at", "2026-12-01T11:00:00Z"}};
    auto root = [&] { return QJsonObject{{"data", QJsonArray{row}}}; };
    EXPECT_TRUE(confirmedAppealResolution(root(), "12", "appeal", "34", "approved", "24"));
    EXPECT_FALSE(confirmedAppealResolution(root(), "12", "other", "34", "approved", "24"));
    EXPECT_FALSE(confirmedAppealResolution(root(), "12", "appeal", "19", "approved", "24"));
    EXPECT_FALSE(confirmedAppealResolution(root(), "12", "appeal", "34", "approved", "11"));
    row["status"] = "pending";
    EXPECT_FALSE(confirmedAppealResolution(root(), "12", "appeal", "34", "approved", "24"));
}

TEST(ModerationWorkspace, LogRequiresValidPageAndAdvancingCursor)
{
    auto log = [](QJsonObject connection) {
        return QJsonObject{{"data", QJsonObject{{"channel", QJsonObject{{"moderationActionLogs", connection}}}}}};
    };
    const QJsonObject node{{"id", "event"}, {"createdAt", "2026-12-01T10:00:00Z"}, {"filterCategoryID", "BANS_AND_UNBANS"}};
    const QJsonObject edge{{"cursor", "next"}, {"node", node}};
    auto page = TwitchGql::parseModerationActionLogPage(log({{"edges", QJsonArray{edge}}, {"pageInfo", QJsonObject{{"hasNextPage", true}}}}), {});
    ASSERT_TRUE(page);
    EXPECT_EQ(page->actions.size(), 1);
    EXPECT_EQ(page->actions.front().kind, GqlModerationActionKind::Ban);
    EXPECT_EQ(page->nextCursor, "next");
    EXPECT_FALSE(TwitchGql::parseModerationActionLogPage(log({{"edges", QJsonArray{edge}}}), "next"));
    EXPECT_FALSE(TwitchGql::parseModerationActionLogPage(log({{"pageInfo", QJsonObject{{"hasNextPage", false}}}}), {}));
    EXPECT_TRUE(TwitchGql::parseModerationActionLogPage(log({{"edges", QJsonArray{}}}), {}));
}

TEST(ModerationWorkspace, JournalActionLabelsUseTypedActionsAndCompleteRolePhrases)
{
    using moderationWorkspace::specificJournalActionLabel;
    const QStringList actor{"FixtureMod", "fixturemod"};
    const QStringList target{"FixtureUser", "fixtureuser"};
    EXPECT_EQ(specificJournalActionLabel("VIP_ADD", {}, "Unknown locale", actor, target),
              "VIP granted");
    EXPECT_EQ(specificJournalActionLabel({}, "REMOVE_MODERATOR", {}, actor, target),
              "Moderator removed");
    EXPECT_EQ(specificJournalActionLabel("VIP", {}, "VIP removed by FixtureMod.", actor, target),
              "VIP removed");
    EXPECT_EQ(specificJournalActionLabel("VIP", {}, "FixtureMod has added FixtureUser as a VIP of this channel.", actor, target),
              "VIP granted");
    EXPECT_EQ(specificJournalActionLabel("VIP", {}, "No usable description", actor, target),
              "VIP role changed");
    EXPECT_TRUE(specificJournalActionLabel({}, "OTHER", "Message mentioning a VIP added earlier.", actor, target).isEmpty());
    EXPECT_TRUE(specificJournalActionLabel({}, "OTHER", "FixtureMod added DifferentUser as a VIP.", actor, target).isEmpty());
}

TEST(ModerationWorkspace, DeletedTextRequiresExactTwitchEvidenceAndMatchingIdentities)
{
    using namespace chatterino::journalDeletion;
    const auto now = QDateTime::fromMSecsSinceEpoch(100000);
    const QString id = QStringLiteral("f01cf152-6386-46ce-b732-54496e72e8d0");
    const QString body = QStringLiteral("exactly what was deleted");
    remember("account", "room", "author", "mod", id, body, now);
    EXPECT_EQ(confirmedBody("account", "room", "author", "mod", 100001, {}, id), body);
    EXPECT_EQ(confirmedBody("account", "room", "author", "mod", 100001, body, {}), body);
    EXPECT_EQ(confirmedBody("account", "room", "author", "mod", 100001, {}, QStringLiteral("log\n") + body), body);
    EXPECT_TRUE(confirmedBody("account", "room", "author", "mod", 100000, {}, "deleted").isEmpty());
    EXPECT_TRUE(confirmedBody("account", "room", "author", "mod", 107000, body, id).isEmpty());
    EXPECT_TRUE(confirmedBody("other", "room", "author", "mod", 100000, body, id).isEmpty());
    EXPECT_TRUE(confirmedBody("account", "other", "author", "mod", 100000, body, id).isEmpty());
    EXPECT_TRUE(confirmedBody("account", "room", "other", "mod", 100000, body, id).isEmpty());
    EXPECT_TRUE(confirmedBody("account", "room", "author", "other", 100000, body, id).isEmpty());
    const QString another = QStringLiteral("bc96c515-e01b-4676-b7c0-88152076aa19");
    remember("account", "room", "author", "mod", another, "different text", now);
    EXPECT_TRUE(confirmedBody("account", "room", "author", "mod", 100000, id, another).isEmpty());
}

TEST(ModerationWorkspace, TwitchDeletionLogPreservesItsBodyForVerification)
{
    const auto fragments = [](const QString &text) {
        return QJsonObject{{"fragments", QJsonArray{QJsonObject{{"text", text}}}}};
    };
    const QJsonObject node{{"id", "action"}, {"createdAt", "2026-12-01T10:00:00Z"},
                           {"icon", "DELETE"}, {"content", fragments("log")},
                           {"contentBody", fragments("message in log")}};
    const QJsonObject logs{{"edges", QJsonArray{QJsonObject{{"node", node}}}}};
    const QJsonObject channel{{"moderationActionLogs", logs}};
    const auto page = chatterino::TwitchGql::parseModerationActionLogPage(
        QJsonObject{{"data", QJsonObject{{"channel", channel}}}}, {});
    ASSERT_TRUE(page);
    ASSERT_EQ(page->actions.size(), 1);
    const auto &entry = page->actions.front();
    EXPECT_EQ(entry.kind, chatterino::GqlModerationActionKind::Delete);
    const auto body = [](const auto &action) -> QString {
        if constexpr (requires { action.detail; })
            return action.detail;
        return action.text.section(u'\n', 1);
    };
    EXPECT_EQ(body(entry), QStringLiteral("message in log"));
}

TEST(ModerationWorkspace, HeldReorderedOrRepeatedEvents)
{
    chatterino::heldqueue::Feed queue;
    EXPECT_TRUE(queue.add("one", {}));
    EXPECT_FALSE(queue.add("one", {}));
    EXPECT_EQ(queue.order.size(), 1);
    EXPECT_TRUE(queue.finish("one", {}));  // Helix first
    EXPECT_FALSE(queue.add("one", {}));
    EXPECT_TRUE(queue.pending.isEmpty());
    EXPECT_TRUE(queue.order.isEmpty());
    EXPECT_TRUE(queue.history.isEmpty());
    const chatterino::heldqueue::Decision decision{
        "one", "33", "mod", "approved", QDateTime::currentDateTimeUtc()};
    EXPECT_TRUE(queue.finish("one", decision));
    EXPECT_FALSE(queue.finish("one", decision));
    ASSERT_EQ(queue.history.size(), 1);
    EXPECT_EQ(queue.history.front().moderatorId, QStringLiteral("33"));
    EXPECT_FALSE(queue.finish("two", {"two", {}, {}, "expired", {}}));
    EXPECT_FALSE(queue.add("two", {}));
    EXPECT_EQ(queue.history.size(), 1);
    EXPECT_TRUE(queue.finish("three", {"three", "34", "other", "denied", {}}));
    EXPECT_FALSE(queue.add("three", {}));
    EXPECT_EQ(queue.history.size(), 2);
}

TEST(ModerationWorkspace, HeldIsolationAndDisconnect)
{
    namespace held = chatterino::heldqueue;
    const auto room = QStringLiteral("held-fixture-room");
    const auto actor = QStringLiteral("held-fixture-account");
    held::link(room, actor, "s1", true, held::Link::Ready);
    EXPECT_FALSE(held::snapshot(room, actor).connected());
    held::link(room, actor, "s1", false, held::Link::Ready);
    EXPECT_TRUE(held::snapshot(room, actor).connected());
    held::hold(room, actor, "automod_one", {});
    EXPECT_EQ(held::pendingCount(room, actor), 1);
    EXPECT_EQ(held::pendingCount(room, "other-account"), 0);
    EXPECT_EQ(held::pendingCount("other-room", actor), 0);
    held::resolve(room, "other-account", "automod_one");
    EXPECT_EQ(held::pendingCount(room, actor), 1);
    held::link(room, actor, "s1", false, held::Link::Interrupted);
    EXPECT_TRUE(held::snapshot(room, actor).interrupted);
    EXPECT_FALSE(held::snapshot(room, actor).connected());
    EXPECT_EQ(held::pendingCount(room, actor), 0);
    held::link(room, actor, "s2", false, held::Link::Ready);
    held::hold(room, actor, "automod_two", {});
    held::link(room, actor, "s1", false, held::Link::Unsubscribed);
    EXPECT_TRUE(held::snapshot(room, actor).connected());
    EXPECT_EQ(held::pendingCount(room, actor), 1);
    held::link(room, actor, "s2", false, held::Link::Unsubscribed);
    held::link(room, actor, "s1", true, held::Link::Unsubscribed);
    EXPECT_EQ(held::pendingCount(room, actor), 0);
}

TEST(ModerationWorkspace, HeldQueueBounded)
{
    chatterino::heldqueue::Feed queue;
    for (int i = 0; i <= 500; ++i)
        ASSERT_TRUE(queue.add(QString::number(i), {}));
    EXPECT_EQ(queue.pending.size(), 500);
    EXPECT_EQ(queue.order.size(), 500);
    EXPECT_TRUE(queue.interrupted);
    EXPECT_FALSE(queue.pending.contains("0"));
    EXPECT_TRUE(queue.pending.contains("500"));
}

TEST(ModerationWorkspace, ResolutionPreflightBindsExactPendingRequestAndDraft)
{
    using namespace moderationWorkspace;
    QJsonObject row{{"id", "req1"}, {"broadcaster_id", "12"}, {"user_id", "24"},
        {"user_login", "viewer"}, {"user_name", "Viewer"}, {"text", "review this"},
        {"status", "pending"}, {"resolved_at", QJsonValue::Null},
        {"created_at", "2026-12-01T10:00:00Z"}};
    auto root = [&] { return QJsonObject{{"data", QJsonArray{row}}, {"pagination", QJsonObject{}}}; };
    const auto page = parseAppeals(root(), "12", "pending");
    ASSERT_TRUE(page);
    ASSERT_EQ(page->items.size(), 1);
    const auto a = page->items.front();
    EXPECT_TRUE(matchesPendingRequest(root(), "12", a));
    EXPECT_FALSE(matchesPendingRequest(root(), "13", a));
    row["id"] = "req2";
    EXPECT_FALSE(matchesPendingRequest(root(), "12", a));
    auto b = a;
    b.id = "req2";
    EXPECT_NE(appealDraftKey(a), appealDraftKey(b));
    b = a;
    b.userId = "25";
    EXPECT_NE(appealDraftKey(a), appealDraftKey(b));
    row["id"] = "req1";
    row["text"] = "edited";
    EXPECT_FALSE(matchesPendingRequest(root(), "12", a));
    row["text"] = "review this";
    row["resolved_at"] = "2026-12-01T11:00:00Z";
    EXPECT_FALSE(matchesPendingRequest(root(), "12", a));
    row["status"] = "denied";
    row["moderator_login"] = "othermod";
    row["resolution_text"] = "declined";
    EXPECT_FALSE(matchesPendingRequest(root(), "12", a));
    const auto history = parseAppeals(root(), "12", "denied");
    ASSERT_TRUE(history);
    ASSERT_EQ(history->items.size(), 1);
    EXPECT_EQ(history->items.front().moderator, "othermod");
    EXPECT_EQ(history->items.front().resolution, "declined");
    EXPECT_TRUE(history->items.front().resolved.isValid());
}

TEST(LocalChatMute, StreamMuteRequiresExactLiveBroadcastAfterRestart)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const auto path = directory.filePath("local-chat-mutes.json");
    const auto now = QDateTime::currentMSecsSinceEpoch();
    {
        localchatmute::Store mutes(path);
        EXPECT_FALSE(mutes.mute("100", "200", {}, 5, now));
        EXPECT_FALSE(mutes.muteUntilStreamEnd("100", "200", {}, "400", now));
        EXPECT_FALSE(mutes.muteUntilStreamEnd("100", "200", "300", {}, now));
        EXPECT_FALSE(mutes.muteUntilStreamEnd("100", "100", "300", "400", now));
        EXPECT_FALSE(mutes.muteUntilStreamEnd("100", "200", "300", "invalid", now));
        ASSERT_TRUE(mutes.muteUntilStreamEnd("100", "200", "300", "400", now));
        ASSERT_TRUE(mutes.mute("100", "201", "300", 5, now));
    }
    {
        localchatmute::Store mutes(path);
        EXPECT_FALSE(mutes.hides("100", "200", "300", now, now));
        EXPECT_FALSE(mutes.hides("100", "200", "300", now, now, u"401"));
        EXPECT_FALSE(mutes.hides("100", "200", "301", now, now, u"400"));
        EXPECT_FALSE(mutes.hides("101", "200", "300", now, now, u"400"));
        EXPECT_FALSE(mutes.hides("100", "200", "300", now - 1, now, u"400"));
        mutes.observeStream("300", "400", true);
        mutes.observeStream("301", {});
        EXPECT_TRUE(mutes.hides("100", "200", "300", now, now + 86'400'000, u"400"));
        mutes.observeStream("300", "401");
        EXPECT_FALSE(mutes.hides("100", "200", "300", now, now, u"400"));
        EXPECT_TRUE(mutes.hides("100", "201", "300", now, now));
    }
    localchatmute::Store restored(path);
    EXPECT_FALSE(restored.hides("100", "200", "300", now, now, u"400"));
    EXPECT_TRUE(restored.hides("100", "201", "300", now, now));
}

TEST(LocalChatMute, StreamEndClearsOnlyThisChannelAndAllowsEarlyUnmute)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const auto path = directory.filePath("local-chat-mutes.json");
    const auto now = QDateTime::currentMSecsSinceEpoch();
    {
        localchatmute::Store mutes(path);
        ASSERT_TRUE(mutes.muteUntilStreamEnd("anonymous", "200", "300", "400", now));
        ASSERT_TRUE(mutes.muteUntilStreamEnd("anonymous", "200", "1300", "401", now));
        mutes.observeStream("300", {});
    }
    localchatmute::Store mutes(path);
    EXPECT_FALSE(mutes.hides("anonymous", "200", "300", now, now, u"400"));
    EXPECT_TRUE(mutes.hides("anonymous", "200", "1300", now, now, u"401"));
    ASSERT_TRUE(mutes.unmute("anonymous", "200", "1300"));
    EXPECT_FALSE(mutes.hides("anonymous", "200", "1300", now, now, u"401"));
}
