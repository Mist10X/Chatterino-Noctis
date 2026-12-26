// SPDX-FileCopyrightText: 2024 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "widgets/helper/NotebookTab.hpp"

#include "common/Literals.hpp"
#include "common/Channel.hpp"
#include "controllers/hotkeys/HotkeyController.hpp"
#include "gmock/gmock.h"
#include "mocks/BaseApplication.hpp"
#include "messages/MessageBuilder.hpp"
#include "singletons/Fonts.hpp"
#include "singletons/Theme.hpp"
#include "singletons/WindowManager.hpp"
#include "Test.hpp"
#include "widgets/Notebook.hpp"

#include <QApplication>
#include <QDebug>
#include <QDir>
#include <QImage>
#include <QString>
#include <QWheelEvent>
#include <QtMath>

using namespace chatterino;
using ::testing::Exactly;

namespace {

class MockApplication : public mock::BaseApplication
{
public:
    MockApplication()
        : windowManager(this->args_, this->paths_, this->settings, this->theme,
                        this->fonts)
    {
    }

    WindowManager *getWindows() override
    {
        return &this->windowManager;
    }
    HotkeyController *getHotkeys() override
    {
        return &this->hotkeys;
    }
    HotkeyController hotkeys;
    WindowManager windowManager;
};

class MockNotebookTab : public NotebookTab
{
public:
    explicit MockNotebookTab(Notebook *notebook)
        : NotebookTab(notebook)
    {
    }

    MOCK_METHOD(void, update, (), (override));
};

class NotebookTabFixture : public ::testing::Test
{
protected:
    NotebookTabFixture()
        : notebook(nullptr)
        , tab(&this->notebook)
    {
    }

    MockApplication mockApplication;
    Notebook notebook;
    MockNotebookTab tab;
};

class NotebookWheelFixture : public ::testing::Test
{
protected:
    NotebookWheelFixture()
        : notebook(nullptr)
    {
        this->notebook.setAttribute(Qt::WA_DontShowOnScreen);
        this->notebook.resize(500, 300);
        this->firstTab = this->notebook.addPage(new QWidget, "first", true);
        this->notebook.addPage(new QWidget, "second");
        this->notebook.show();
        QApplication::processEvents();
    }

    static void scroll(QWidget *target, QPoint position, int delta)
    {
        QWheelEvent event(position, target->mapToGlobal(position), {},
                          {0, delta}, Qt::NoButton, Qt::NoModifier,
                          Qt::NoScrollPhase, false);
        QApplication::sendEvent(target, &event);
    }

    MockApplication app;
    Notebook notebook;
    NotebookTab *firstTab{};
};

}  // namespace

/// The highlight state must settable
TEST_F(NotebookTabFixture, SetHighlightState)
{
    EXPECT_CALL(this->tab, update).Times(Exactly(1));
    EXPECT_EQ(this->tab.highlightState(), HighlightState::None);
    this->tab.setHighlightState(HighlightState::NewMessage);
    EXPECT_EQ(this->tab.highlightState(), HighlightState::NewMessage);
}

/// The highlight state must be able to "upgrade" from NewMessage to Highlighted
TEST_F(NotebookTabFixture, UpgradeHighlightState)
{
    EXPECT_CALL(this->tab, update).Times(Exactly(2));
    EXPECT_EQ(this->tab.highlightState(), HighlightState::None);
    this->tab.setHighlightState(HighlightState::NewMessage);
    EXPECT_EQ(this->tab.highlightState(), HighlightState::NewMessage);
    this->tab.setHighlightState(HighlightState::Highlighted);
    EXPECT_EQ(this->tab.highlightState(), HighlightState::Highlighted);
}

/// The highlight state must stay as NewMessage when called twice
TEST_F(NotebookTabFixture, SameHighlightStateNewMessage)
{
    EXPECT_CALL(this->tab, update).Times(Exactly(1));
    EXPECT_EQ(this->tab.highlightState(), HighlightState::None);
    this->tab.setHighlightState(HighlightState::NewMessage);
    EXPECT_EQ(this->tab.highlightState(), HighlightState::NewMessage);
    this->tab.setHighlightState(HighlightState::NewMessage);
    EXPECT_EQ(this->tab.highlightState(), HighlightState::NewMessage);
}

/// The highlight state must stay as Highlighted when called twice, and must not call update more than once
TEST_F(NotebookTabFixture, SameHighlightStateHighlighted)
{
    EXPECT_CALL(this->tab, update).Times(Exactly(1));
    EXPECT_EQ(this->tab.highlightState(), HighlightState::None);
    this->tab.setHighlightState(HighlightState::Highlighted);
    EXPECT_EQ(this->tab.highlightState(), HighlightState::Highlighted);
    this->tab.setHighlightState(HighlightState::Highlighted);
    EXPECT_EQ(this->tab.highlightState(), HighlightState::Highlighted);
}

/// The highlight state must not downgrade from Highlighted to NewMessage
TEST_F(NotebookTabFixture, DontDowngradeHighlightState)
{
    EXPECT_CALL(this->tab, update).Times(Exactly(1));
    EXPECT_EQ(this->tab.highlightState(), HighlightState::None);
    this->tab.setHighlightState(HighlightState::Highlighted);
    EXPECT_EQ(this->tab.highlightState(), HighlightState::Highlighted);
    this->tab.setHighlightState(HighlightState::NewMessage);
    EXPECT_EQ(this->tab.highlightState(), HighlightState::Highlighted);
}

TEST_F(NotebookTabFixture, RemovingLastSplitClearsOldHighlight)
{
    ChannelView view(nullptr);
    EXPECT_CALL(this->tab, update).Times(Exactly(2));
    this->tab.updateHighlightState({.state = HighlightState::Highlighted}, view);
    ASSERT_EQ(this->tab.highlightState(), HighlightState::Highlighted);

    this->tab.pruneHighlightSources({});
    EXPECT_EQ(this->tab.highlightState(), HighlightState::None);
}

TEST_F(NotebookTabFixture, CompactLiveTabShowsUnreadDotAndMentionCount)
{
    auto &app = this->mockApplication;
    app.settings.tabStyle = QStringLiteral("compact");
    app.settings.tabAvatarStyle = QStringLiteral("avataronly");
    app.settings.showTabLive = true;
    app.settings.colorTabHighlightsByMessage = false;
    const QColor accent(255, 80, 90);
    app.theme.tabs.highlighted.line.regular = accent;
    app.theme.tabs.highlighted.line.unfocused = accent;
    app.theme.tabs.liveIndicator = QColor(255, 0, 0);
    app.theme.window.background = Qt::black;
    app.theme.window.text = Qt::white;
    app.theme.tabs.regular.text = QColor(200, 250, 250);
    const auto previews = qEnvironmentVariable("NOCTIS_TAB_BADGE_PREVIEW_DIR");
    if (!previews.isEmpty())
        ASSERT_TRUE(QDir().mkpath(previews));

    const auto &avatarDir = app.getPaths().twitchProfileAvatars;
    ASSERT_TRUE(QDir().mkpath(avatarDir));
    QImage avatar(24, 24, QImage::Format_RGB32);
    avatar.fill(QColor(48, 62, 86));
    ASSERT_TRUE(avatar.save(QDir(avatarDir).filePath("tab_alert_fixture.png")));

    auto *current = this->notebook.addPage(new QWidget, "Current", true);
    auto *background = this->notebook.addPage(new QWidget, "Background");
    background->setAvatarLogin("tab_alert_fixture");
    background->setLive(true);
    this->notebook.resize(500, 300);
    ChannelView view(nullptr);

    for (const auto state : {HighlightState::NewMessage, HighlightState::Highlighted})
    for (const float scale : {1.F, 1.2F, 1.25F, 1.5F})
    {
        const bool mention = state == HighlightState::Highlighted;
        SCOPED_TRACE(mention);
        SCOPED_TRACE(scale);
        this->notebook.setOverrideScale(scale);
        const auto initialWidth = background->minimumTabWidth();
        EXPECT_EQ(initialWidth, int(NOTEBOOK_TAB_HEIGHT * scale));
        const auto idle = background->grab().toImage();
        for (size_t count = 1; count <= 100; ++count)
        {
            MessageBuilder builder;
            const auto message = builder.release();
            background->updateHighlightState({.state = state, .message = message}, view);
            background->updateHighlightState({.state = state, .message = message}, view);
            EXPECT_EQ(background->highlightCount(), mention ? count : 0);
            EXPECT_EQ(background->unreadCount(), mention ? 0 : count);
            const int extra = !mention ? 0 : count < 10 ? 15 : count <= 99 ? 20 : 26;
            EXPECT_EQ(background->minimumTabWidth(), initialWidth + qCeil(extra * scale));
            if (count != 1 && count != 10 && count != 100)
                continue;

            SCOPED_TRACE(count);
            const auto image = background->grab().toImage();
            ASSERT_EQ(image.height(), idle.height());
            if (!previews.isEmpty())
            {
                const auto name = QStringLiteral("%1-%2-%3.png")
                    .arg(mention ? "mention" : "unread").arg(qRound(scale * 100))
                    .arg(count == 100 ? QStringLiteral("99+") : QString::number(count));
                EXPECT_TRUE(image.save(QDir(previews).filePath(name)));
            }
            const auto dpr = image.devicePixelRatio();
            if (!mention)
            {
                ASSERT_EQ(image.size(), idle.size());
                QRect dot;
                int ring = 0;
                for (int y = 0; y < image.height(); ++y)
                    for (int x = 0; x < image.width(); ++x)
                    {
                        const auto pixel = image.pixelColor(x, y);
                        if (qGray(pixel.rgb()) > 112)
                            dot |= QRect(x, y, 1, 1);
                        if (pixel == QColor(255, 0, 0))
                            ++ring;
                    }
                EXPECT_GT(ring, 0);
                ASSERT_FALSE(dot.isEmpty());
                // White on black in this fixture. Keep the centre muted and opaque.
                const auto centre = image.pixelColor(dot.center());
                EXPECT_NEAR(qGray(centre.rgb()), 133, 1);
                EXPECT_EQ(centre.alpha(), 255);
                EXPECT_GT(dot.left(), image.width() / 2);
                EXPECT_LT(dot.bottom(), image.height() / 2);
                EXPECT_GT(dot.top(), 0);
                EXPECT_LT(dot.right(), image.width() - 1);
                EXPECT_NEAR(dot.width(), 5 * scale * dpr, 1);
                EXPECT_NEAR(dot.width(), dot.height(), 1);
                // The live ring must not touch the dot, even at fractional
                // scales where their edges fall between physical pixels.
                const auto edge = dot.adjusted(-1, -1, 1, 1).intersected(image.rect());
                for (int y = edge.top(); y <= edge.bottom(); ++y)
                    for (int x = edge.left(); x <= edge.right(); ++x)
                    {
                        const auto pixel = image.pixelColor(x, y);
                        EXPECT_FALSE(pixel.red() > 150 && pixel.green() < 45);
                    }
                continue;
            }
            ASSERT_GT(image.width(), idle.width());
            QRect badge;
            QRect liveRing;
            for (int y = 0; y < image.height(); ++y)
            {
                for (int x = 0; x < image.width(); ++x)
                {
                    const auto pixel = image.pixelColor(x, y);
                    if (x < idle.width() && idle.pixelColor(x, y) == QColor(255, 0, 0))
                        EXPECT_EQ(pixel, QColor(255, 0, 0));
                    if (pixel == accent)
                        badge |= QRect(x, y, 1, 1);
                    if (pixel == QColor(255, 0, 0))
                        liveRing |= QRect(x, y, 1, 1);
                }
            }
            ASSERT_FALSE(badge.isEmpty());
            ASSERT_FALSE(liveRing.isEmpty());
            EXPECT_GT(badge.left(), liveRing.right() + 1);
            // Text is centred in the bubble body, excluding the tail
            // protruding below its left edge. Measure the opposite side.
            int bottom = badge.top();
            for (int y = badge.top(); y <= badge.bottom(); ++y)
                for (int x = badge.right() - badge.width() / 3; x <= badge.right(); ++x)
                    if (image.pixelColor(x, y) == accent)
                        bottom = y;
            ASSERT_LT(bottom, badge.bottom());
            badge.setBottom(bottom);
            EXPECT_NEAR(badge.center().y(), liveRing.center().y(), 2 * scale * dpr);
            EXPECT_GT(badge.top(), 0);
            EXPECT_LT(badge.bottom(), image.height() - 1);
            EXPECT_LT(badge.right(), image.width() - 1);
            EXPECT_GE(badge.right(), image.width() - qCeil(5 * scale * dpr));

            const auto inset = qRound(2 * scale * dpr);
            const auto interior = badge.adjusted(inset, inset, -inset, -inset);
            QRect digits;
            for (int y = interior.top(); y <= interior.bottom(); ++y)
            {
                for (int x = interior.left(); x <= interior.right(); ++x)
                {
                    if (qGray(image.pixel(x, y)) < 100)
                        digits |= QRect(x, y, 1, 1);
                }
            }
            ASSERT_FALSE(digits.isEmpty());
            EXPECT_NEAR(digits.center().x(), badge.center().x(), 1.5 * dpr);
            EXPECT_NEAR(digits.center().y(), badge.center().y(), 1.5 * dpr);
        }
        this->notebook.select(background->page);
        EXPECT_EQ(background->highlightCount(), 0);
        EXPECT_EQ(background->unreadCount(), 0);
        this->notebook.select(current->page);
        EXPECT_EQ(background->minimumTabWidth(), initialWidth);
    }
}

TEST_F(NotebookTabFixture, MultipleViewsCountTheSameAlertOnce)
{
    ChannelView first(nullptr);
    ChannelView second(nullptr);
    first.setChannel(std::make_shared<Channel>("first", Channel::Type::None));
    second.setChannel(std::make_shared<Channel>("second", Channel::Type::None));
    ASSERT_NE(first.getID(), second.getID());
    MessageBuilder firstBuilder;
    MessageBuilder secondBuilder;
    const TabHighlight shared{.state = HighlightState::Highlighted,
                              .message = firstBuilder.release()};
    const TabHighlight distinct{.state = HighlightState::Highlighted,
                                .message = secondBuilder.release()};
    this->tab.updateHighlightState(shared, first);
    this->tab.updateHighlightState(shared, second);
    EXPECT_EQ(this->tab.highlightCount(), 1);
    this->tab.updateHighlightState(distinct, second);
    EXPECT_EQ(this->tab.highlightCount(), 2);
    this->tab.pruneHighlightSources({});
    EXPECT_EQ(this->tab.highlightCount(), 0);
}

TEST_F(NotebookTabFixture, UnreadCapsResetsAndKeepsMentionPriority)
{
    auto *current = this->notebook.addPage(new QWidget, "Current", true);
    auto *background = this->notebook.addPage(new QWidget, "Background");
    ChannelView first(nullptr);
    ChannelView second(nullptr);
    first.setChannel(std::make_shared<Channel>("first", Channel::Type::None));
    second.setChannel(std::make_shared<Channel>("second", Channel::Type::None));
    const auto normalWidth = background->minimumTabWidth();
    for (size_t i = 1; i <= 105; ++i)
    {
        MessageBuilder builder;
        const TabHighlight chat{.state = HighlightState::NewMessage, .message = builder.release()};
        background->updateHighlightState(chat, first);
        background->updateHighlightState(chat, first);
        background->updateHighlightState(chat, second);
        EXPECT_EQ(background->unreadCount(), std::min<size_t>(i, 100));
        EXPECT_EQ(background->highlightCount(), 0);
        EXPECT_EQ(background->minimumTabWidth(), normalWidth);
    }
    MessageBuilder mention;
    background->updateHighlightState(
        {.state = HighlightState::Highlighted, .message = mention.release()}, first);
    EXPECT_EQ(background->highlightCount(), 1);
    EXPECT_EQ(background->unreadCount(), 0);
    background->setHighlightsEnabled(false);
    EXPECT_EQ(background->highlightCount(), 1);
    background->pruneHighlightSources({});
    EXPECT_EQ(background->highlightState(), HighlightState::None);
    EXPECT_EQ(background->minimumTabWidth(), normalWidth);
    MessageBuilder other;
    const TabHighlight chat{.state = HighlightState::NewMessage, .message = other.release()};
    background->updateHighlightState(chat, first);
    EXPECT_EQ(background->unreadCount(), 0);
    background->setHighlightsEnabled(true);
    background->updateHighlightState(chat, first);
    EXPECT_EQ(background->unreadCount(), 1);
    this->notebook.select(background->page);
    EXPECT_EQ(background->unreadCount(), 0);
    background->updateHighlightState(chat, first);
    EXPECT_EQ(background->unreadCount(), 0);
    this->notebook.select(current->page);
    EXPECT_EQ(background->minimumTabWidth(), normalWidth);
}

TEST_F(NotebookWheelFixture, ScrollOnTab)
{
    scroll(this->firstTab, this->firstTab->rect().center(), -120);
    EXPECT_EQ(this->notebook.getSelectedIndex(), 1);
}

TEST_F(NotebookWheelFixture, ScrollOnTabStripBackground)
{
    const QPoint position{this->notebook.width() - 5, 14};
    ASSERT_EQ(this->notebook.childAt(position), nullptr);

    scroll(&this->notebook, position, -120);
    EXPECT_EQ(this->notebook.getSelectedIndex(), 1);
}

TEST_F(NotebookWheelFixture, ScrollOverPageDoesNotChangeTab)
{
    const QPoint position{this->notebook.width() / 2,
                          this->notebook.height() / 2};
    ASSERT_TRUE(
        this->notebook.getSelectedPage()->geometry().contains(position));

    scroll(&this->notebook, position, -120);
    EXPECT_EQ(this->notebook.getSelectedIndex(), 0);
}

TEST_F(NotebookWheelFixture, SmallDeltasAccumulateAcrossTabStrip)
{
    const QPoint background{this->notebook.width() - 5, 14};
    ASSERT_EQ(this->notebook.childAt(background), nullptr);

    scroll(this->firstTab, this->firstTab->rect().center(), -60);
    EXPECT_EQ(this->notebook.getSelectedIndex(), 0);
    scroll(&this->notebook, background, -60);
    EXPECT_EQ(this->notebook.getSelectedIndex(), 1);
}
