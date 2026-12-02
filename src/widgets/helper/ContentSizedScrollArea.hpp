// SPDX-License-Identifier: MIT

#pragma once

#include <QScrollArea>

#include <algorithm>

namespace chatterino {

/**
 * A scroll area whose preferred height includes all the current contents.
 * The ordinary scroll-area minimum still lets a window fit on a small screen.
 */
class ContentSizedScrollArea : public QScrollArea
{
public:
    explicit ContentSizedScrollArea(QWidget *parent = nullptr)
        : QScrollArea(parent)
    {
        auto policy = this->sizePolicy();
        policy.setHeightForWidth(true);
        this->setSizePolicy(policy);
    }

    QSize sizeHint() const override
    {
        auto hint = QScrollArea::sizeHint();
        const auto height = this->heightForWidth(hint.width());
        if (height >= 0)
        {
            hint.setHeight(height);
        }
        return hint;
    }

    int heightForWidth(int width) const override
    {
        auto *content = this->widget();
        if (!content)
        {
            return -1;
        }

        const auto frame = 2 * this->frameWidth();
        const auto contentWidth = std::max(1, width - frame);
        const auto measured = content->heightForWidth(contentWidth);
        const auto height = measured < 0 ? content->sizeHint().height()
                                         : measured;
        return std::max({height, content->minimumHeight(),
                         content->minimumSizeHint().height()}) +
               frame;
    }
};

}  // namespace chatterino
