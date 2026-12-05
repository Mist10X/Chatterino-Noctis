// SPDX-FileCopyrightText: 2025 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "widgets/helper/LiveIndicator.hpp"

#include "common/UiLanguage.hpp"
#include "util/Helpers.hpp"

namespace chatterino {

LiveIndicator::LiveIndicator(QWidget *parent)
    : QToolButton(parent)
{
    this->setText(uiText("Live"));
    this->setToolButtonStyle(Qt::ToolButtonTextOnly);
    this->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    this->setCursor(Qt::PointingHandCursor);
    this->setFocusPolicy(Qt::StrongFocus);
}

void LiveIndicator::setViewers(int viewers, bool showViewerCount)
{
    const auto count = localizeNumbers(viewers);
    auto label = uiText("Live");
    if (showViewerCount)
        label += QStringLiteral(" · ") + count;
    this->setText(label);
    this->setToolTip(showViewerCount ? QString{}
                                    : uiText("Live with %1 viewers").arg(count));
}

}  // namespace chatterino
