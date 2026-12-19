// SPDX-FileCopyrightText: 2024 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "widgets/Scrollbar.hpp"

#include "Application.hpp"
#include "mocks/BaseApplication.hpp"
#include "singletons/Fonts.hpp"
#include "singletons/Settings.hpp"
#include "singletons/Theme.hpp"
#include "singletons/WindowManager.hpp"
#include "Test.hpp"
#include "widgets/helper/ScrollbarHighlight.hpp"

#include <QString>

#include <memory>
#include <random>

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

    WindowManager windowManager;
};

}  // namespace

TEST(Scrollbar, AddHighlight)
{
    MockApplication mockApplication;

    Scrollbar scrollbar(10, nullptr);
    EXPECT_EQ(scrollbar.getHighlights().size(), 0);

    for (int i = 0; i < 15; ++i)
    {
        auto color = std::make_shared<QColor>(i, 0, 0);
        ScrollbarHighlight scrollbarHighlight{color};
        scrollbar.addHighlight(scrollbarHighlight);
    }

    EXPECT_EQ(scrollbar.getHighlights().size(), 10);
    auto highlights = scrollbar.getHighlights();
    for (int i = 0; i < 10; ++i)
    {
        auto highlight = highlights[i];
        EXPECT_EQ(highlight.getColor().red(), i + 5);
    }
}

TEST(Scrollbar, AddHighlightsAtStart)
{
    MockApplication mockApplication;

    Scrollbar scrollbar(10, nullptr);
    EXPECT_EQ(scrollbar.getHighlights().size(), 0);

    {
        scrollbar.addHighlightsAtStart({
            {
                std::make_shared<QColor>(1, 0, 0),
            },
        });
        auto highlights = scrollbar.getHighlights();
        EXPECT_EQ(highlights.size(), 1);
        EXPECT_EQ(highlights[0].getColor().red(), 1);
    }

    {
        scrollbar.addHighlightsAtStart({
            {
                std::make_shared<QColor>(2, 0, 0),
            },
        });
        auto highlights = scrollbar.getHighlights();
        EXPECT_EQ(highlights.size(), 2);
        EXPECT_EQ(highlights[0].getColor().red(), 2);
        EXPECT_EQ(highlights[1].getColor().red(), 1);
    }

    {
        scrollbar.addHighlightsAtStart({
            {
                std::make_shared<QColor>(4, 0, 0),
            },
            {
                std::make_shared<QColor>(3, 0, 0),
            },
        });
        auto highlights = scrollbar.getHighlights();
        EXPECT_EQ(highlights.size(), 4);
        EXPECT_EQ(highlights[0].getColor().red(), 4);
        EXPECT_EQ(highlights[1].getColor().red(), 3);
        EXPECT_EQ(highlights[2].getColor().red(), 2);
        EXPECT_EQ(highlights[3].getColor().red(), 1);
    }

    {
        // Adds as many as it can, in reverse order
        scrollbar.addHighlightsAtStart({
            {std::make_shared<QColor>(255, 0, 0)},
            {std::make_shared<QColor>(255, 0, 0)},
            {std::make_shared<QColor>(255, 0, 0)},
            {std::make_shared<QColor>(255, 0, 0)},
            {std::make_shared<QColor>(255, 0, 0)},
            {std::make_shared<QColor>(10, 0, 0)},
            {std::make_shared<QColor>(9, 0, 0)},
            {std::make_shared<QColor>(8, 0, 0)},
            {std::make_shared<QColor>(7, 0, 0)},
            {std::make_shared<QColor>(6, 0, 0)},
            {std::make_shared<QColor>(5, 0, 0)},
        });
        auto highlights = scrollbar.getHighlights();
        EXPECT_EQ(highlights.size(), 10);
        for (const auto &highlight : highlights)
        {
            std::cout << highlight.getColor().red() << '\n';
        }
        EXPECT_EQ(highlights[0].getColor().red(), 10);
        EXPECT_EQ(highlights[1].getColor().red(), 9);
        EXPECT_EQ(highlights[2].getColor().red(), 8);
        EXPECT_EQ(highlights[3].getColor().red(), 7);
        EXPECT_EQ(highlights[4].getColor().red(), 6);
        EXPECT_EQ(highlights[5].getColor().red(), 5);
        EXPECT_EQ(highlights[6].getColor().red(), 4);
        EXPECT_EQ(highlights[7].getColor().red(), 3);
        EXPECT_EQ(highlights[8].getColor().red(), 2);
        EXPECT_EQ(highlights[9].getColor().red(), 1);
    }

    {
        // Adds as many as it can, in reverse order
        // Since the highlights are already full, nothing will be added
        scrollbar.addHighlightsAtStart({
            {std::make_shared<QColor>(255, 0, 0)},
            {std::make_shared<QColor>(255, 0, 0)},
            {std::make_shared<QColor>(255, 0, 0)},
            {std::make_shared<QColor>(255, 0, 0)},
            {std::make_shared<QColor>(255, 0, 0)},
            {std::make_shared<QColor>(255, 0, 0)},
            {std::make_shared<QColor>(255, 0, 0)},
            {std::make_shared<QColor>(255, 0, 0)},
            {std::make_shared<QColor>(255, 0, 0)},
            {std::make_shared<QColor>(255, 0, 0)},
        });
        auto highlights = scrollbar.getHighlights();
        EXPECT_EQ(highlights.size(), 10);
        for (const auto &highlight : highlights)
        {
            std::cout << highlight.getColor().red() << '\n';
        }
        EXPECT_EQ(highlights[0].getColor().red(), 10);
        EXPECT_EQ(highlights[1].getColor().red(), 9);
        EXPECT_EQ(highlights[2].getColor().red(), 8);
        EXPECT_EQ(highlights[3].getColor().red(), 7);
        EXPECT_EQ(highlights[4].getColor().red(), 6);
        EXPECT_EQ(highlights[5].getColor().red(), 5);
        EXPECT_EQ(highlights[6].getColor().red(), 4);
        EXPECT_EQ(highlights[7].getColor().red(), 3);
        EXPECT_EQ(highlights[8].getColor().red(), 2);
        EXPECT_EQ(highlights[9].getColor().red(), 1);
    }
}

TEST(Scrollbar, SparseMarksFollowLogicalRows)
{
    MockApplication app;
    Scrollbar bar(13, nullptr);
    std::vector<ScrollbarHighlight> rows;
    std::mt19937 gen(731);
    size_t limit = 13;
    const auto trim = [&] {
        if (limit && rows.size() > limit)
        {
            rows.erase(rows.begin(), rows.end() - limit);
        }
    };
    const auto mark = [&] {
        if (gen() % 3 != 0)
        {
            return ScrollbarHighlight{};
        }
        auto color = std::make_shared<QColor>(gen() % 256, 1, 2);
        return ScrollbarHighlight{
            color,
            gen() % 2 ? ScrollbarHighlight::Default : ScrollbarHighlight::Line,
            gen() % 2 == 0, gen() % 2 == 0};
    };
    for (int step = 0; step < 3000; ++step)
    {
        SCOPED_TRACE(step);
        const auto choice = gen() % 25;
        if (choice == 24)
        {
            const size_t previous = rows.size();
            rows.erase(rows.begin(), rows.begin() + gen() % (rows.size() + 1));
            std::vector<Scrollbar::InsertedMark> added;
            const auto num = gen() % 9;
            size_t pos = 0;
            for (size_t j = 0; j < num && (!limit || rows.size() < limit); ++j)
            {
                pos += gen() % (rows.size() - pos + 1);
                const auto value = mark();
                rows.insert(rows.begin() + pos, value);
                added.insert(added.begin(),
                             Scrollbar::InsertedMark{pos, value});
                ++pos;
            }
            ASSERT_TRUE(bar.mergeHighlights(previous, rows.size(), added));
        }
        else if (choice == 0)
        {
            bar.clearHighlights();
            rows.clear();
        }
        else if (choice < 4)
        {
            limit = gen() % 19;
            bar.setMessageLimit(limit);
            trim();
        }
        else if (choice < 9)
        {
            std::vector<ScrollbarHighlight> page(gen() % 8);
            for (auto &row : page)
            {
                row = mark();
            }
            bar.addHighlightsAtStart(page);
            rows.insert(rows.begin(), page.begin(), page.end());
            trim();
        }
        else if (choice < 15)
        {
            const size_t index = gen() % (rows.size() + 2);
            const auto value = mark();
            bar.replaceHighlight(index, value);
            if (index < rows.size())
            {
                rows[index] = value;
            }
        }
        else
        {
            rows.push_back(mark());
            bar.addHighlight(rows.back());
            trim();
        }
        const auto actual = bar.getHighlights();
        ASSERT_EQ(actual.size(), rows.size());
        for (size_t i = 0; i < rows.size(); ++i)
        {
            ASSERT_EQ(actual[i].isNull(), rows[i].isNull());
            ASSERT_EQ(actual[i].getStyle(), rows[i].getStyle());
            ASSERT_EQ(actual[i].getColor(), rows[i].getColor());
            ASSERT_EQ(actual[i].isRedeemedHighlight(),
                      rows[i].isRedeemedHighlight());
            ASSERT_EQ(actual[i].isFirstMessageHighlight(),
                      rows[i].isFirstMessageHighlight());
        }
    }
}
