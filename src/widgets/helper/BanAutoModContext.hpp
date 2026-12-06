// SPDX-License-Identifier: MIT

#pragma once

#include "common/UiLanguage.hpp"

#include <QLabel>

namespace chatterino {

inline void styleBanAutoModContext(QLabel *label, bool light)
{
    label->setStyleSheet(QStringLiteral("color: %1;")
                             .arg(light ? QStringLiteral("#214a83")
                                        : QStringLiteral("#a8ceff")));
}

inline QLabel *makeBanAutoModContext(QWidget *parent, bool light)
{
    auto *label = new QLabel(uiText("Ban after AutoMod"), parent);
    label->setObjectName("BanAutoModContext");
    label->setWordWrap(true);
    label->setTextFormat(Qt::PlainText);
    auto policy = label->sizePolicy();
    policy.setHorizontalPolicy(QSizePolicy::Ignored);
    label->setSizePolicy(policy);
    styleBanAutoModContext(label, light);
    return label;
}

}  // namespace chatterino
