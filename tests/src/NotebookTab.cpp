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

TEST_F(NotebookTabFixture, CompactLiveTabBadgeFitsAndCentresEachCount)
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

    for (const float scale : {1.F, 1.5F})
    {
        SCOPED_TRACE(scale);
        this->notebook.setOverrideScale(scale);
        const auto initialWidth = background->minimumTabWidth();
        background->setHighlightState(HighlightState::NewMessage);
        EXPECT_EQ(background->minimumTabWidth(), initialWidth);
        int previousWidth = initialWidth;
        for (size_t count = 1; count <= 100; ++count)
        {
            MessageBuilder builder;
            const auto message = builder.release();
            background->updateHighlightState({.state = HighlightState::Highlighted,
                                               .message = message}, view);
            background->updateHighlightState({.state = HighlightState::Highlighted,
                                               .message = message}, view);
            EXPECT_EQ(background->highlightCount(), count);
            if (count != 1 && count != 12 && count != 100)
                continue;

            SCOPED_TRACE(count);
            const int badgeWidth = background->minimumTabWidth();
            EXPECT_GT(badgeWidth, previousWidth);
            EXPECT_LT(badgeWidth - initialWidth, qCeil(36 * scale));
            previousWidth = badgeWidth;

            const auto image = background->grab().toImage();
            const auto dpr = image.devicePixelRatio();
            QRect badge;
            bool liveRingPresent = false;
            for (int y = 0; y < image.height(); ++y)
            {
                for (int x = 0; x < image.width(); ++x)
                {
                    const auto pixel = image.pixelColor(x, y);
                    if (pixel == accent)
                        badge |= QRect(x, y, 1, 1);
                    liveRingPresent |= pixel.red() > 200 && pixel.green() < 45 &&
                                       pixel.blue() < 45;
                }
            }
            ASSERT_FALSE(badge.isEmpty());
            EXPECT_TRUE(liveRingPresent);
            EXPECT_GT(badge.left(), qRound(21 * scale * dpr));
            EXPECT_LT(badge.right(), image.width() - 1);

            const auto bodyHeight = qRound(14 * scale * dpr);
            const auto inset = qRound(2 * scale * dpr);
            const auto body = QRect(badge.left(), badge.top(), badge.width(), bodyHeight);
            const auto interior = body.adjusted(inset, inset, -inset, -inset);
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
            EXPECT_NEAR(digits.center().x(), body.center().x(), 1.5 * dpr);
            EXPECT_NEAR(digits.center().y(), body.center().y(), 1.5 * dpr);
        }
        this->notebook.select(background->page);
        EXPECT_EQ(background->highlightCount(), 0);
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
