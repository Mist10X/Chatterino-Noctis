// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "messages/Image.hpp"

#include "controllers/emotes/EmoteController.hpp"
#include "messages/AnimationDeadline.hpp"
#include "mocks/BaseApplication.hpp"
#include "singletons/helper/GifTimer.hpp"
#include "Test.hpp"

#include <QColor>

using namespace chatterino;

namespace {

class ImageApplication : public mock::BaseApplication
{
public:
    EmoteController *getEmotes() override
    {
        return &this->emotes;
    }

    EmoteController emotes;
};

QPixmap makePixmap(QSize size, Qt::GlobalColor color)
{
    QPixmap pixmap(size);
    pixmap.fill(color);
    return pixmap;
}

bool hasColor(const detail::Frames &frames, QColor color)
{
    const auto pixmap = frames.current();
    return pixmap && pixmap->toImage().pixelColor(0, 0) == color;
}

}  // namespace

TEST(Image, EmptyCachedFrames)
{
    ImageApplication app;
    detail::Frames frames;
    EXPECT_TRUE(frames.empty());
    EXPECT_FALSE(frames.animated());
    EXPECT_FALSE(frames.current());
    EXPECT_FALSE(frames.frameSize());
}

TEST(Image, StaticCachedFrame)
{
    ImageApplication app;
    detail::Frames frames(QList<detail::Frame>{
        {.image = makePixmap({1, 1}, Qt::red), .duration = 20},
    });
    EXPECT_FALSE(frames.empty());
    EXPECT_FALSE(frames.animated());

    app.emotes.getGIFTimer()->advance();
    EXPECT_TRUE(hasColor(frames, Qt::red));
}

TEST(Image, CachedFramesUseSharedTimer)
{
    ImageApplication app;
    detail::Frames frames(QList<detail::Frame>{
        {.image = makePixmap({1, 1}, Qt::red), .duration = 20},
        {.image = makePixmap({2, 2}, Qt::blue), .duration = 60},
    });
    ASSERT_TRUE(frames.animated());
    ASSERT_EQ(frames.frameSize(), QSize(1, 1));

    auto *timer = app.emotes.getGIFTimer();
    timer->advance();
    EXPECT_TRUE(hasColor(frames, Qt::red));
    timer->advance();
    EXPECT_TRUE(hasColor(frames, Qt::blue));
    EXPECT_EQ(frames.frameSize(), QSize(1, 1));
}

TEST(Image, AnimationDeadlineMatchesUnevenFramesOverManyLoops)
{
    ImageApplication app;
    detail::Frames frames(QList<detail::Frame>{
        {.image = makePixmap({1, 1}, Qt::red), .duration = 100},
        {.image = makePixmap({1, 1}, Qt::blue), .duration = 27},
        {.image = makePixmap({1, 1}, Qt::green), .duration = 53},
        {.image = makePixmap({1, 1}, Qt::yellow), .duration = 73},
    });
    auto *timer = app.emotes.getGIFTimer();
    auto last = frames.current()->cacheKey();
    AnimationDeadline next;
    EXPECT_FALSE(next.advance());
    next.include(frames.ticksUntilFrameChange());
    EXPECT_EQ(frames.ticksUntilFrameChange(), 6U);
    for (int i = 0; i < 1000; ++i)
    {
        timer->advance();
        const auto key = frames.current()->cacheKey();
        ASSERT_EQ(next.advance(), key != last) << i;
        if (key != last)
        {
            next.reset();
            next.include(frames.ticksUntilFrameChange());
        }
        last = key;
    }
}

TEST(Image, EarliestVisibleAnimationWinsUntilPainted)
{
    AnimationDeadline next;
    next.include(7);
    next.include(2);
    next.include(4);
    EXPECT_FALSE(next.advance());
    EXPECT_TRUE(next.advance());
    EXPECT_TRUE(next.advance());
    next.reset();
    EXPECT_FALSE(next.advance());
}

TEST(Image, HiddenAnimationsResumeAtTheSameFrameAsVisibleOnes)
{
    ImageApplication app;
    auto *timer = app.emotes.getGIFTimer();
    const QList<detail::Frame> sample{
        {.image = makePixmap({1, 1}, Qt::red), .duration = 31},
        {.image = makePixmap({1, 1}, Qt::blue), .duration = 61},
        {.image = makePixmap({1, 1}, Qt::green), .duration = 108},
    };
    detail::Frames visible{QList<detail::Frame>(sample)};
    detail::Frames hidden{QList<detail::Frame>(sample)};
    for (const int skip : {1, 1, 8, 32001, 7, 344, 50050})
    {
        for (int i = 0; i < skip; ++i)
        {
            timer->advance();
            (void)visible.current();
        }
        EXPECT_EQ(hidden.ticksUntilFrameChange(),
                  visible.ticksUntilFrameChange());
        EXPECT_EQ(hidden.current()->cacheKey(), visible.current()->cacheKey());
        if (timer->position() % 200 == 0)
        {
            EXPECT_TRUE(hasColor(hidden, Qt::green));
        }
    }
    detail::Frames late{QList<detail::Frame>(sample)};
    EXPECT_EQ(late.current()->cacheKey(), visible.current()->cacheKey());
    EXPECT_EQ(late.ticksUntilFrameChange(), visible.ticksUntilFrameChange());
}

TEST(Image, CachedFramesClearReleasesClock)
{
    ImageApplication app;
    auto *timer = app.emotes.getGIFTimer();
    {
        detail::Frames frames(QList<detail::Frame>{
            {.image = makePixmap({1, 1}, Qt::red), .duration = 20},
            {.image = makePixmap({1, 1}, Qt::blue), .duration = 60},
        });
        frames.clear();
        EXPECT_TRUE(frames.empty());
        EXPECT_FALSE(frames.animated());
        EXPECT_FALSE(frames.current());
        EXPECT_FALSE(frames.frameSize());
        timer->advance();
    }
    timer->advance();
}
