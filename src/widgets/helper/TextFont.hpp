// SPDX-License-Identifier: MIT
#pragma once

#include <QFont>
#include <QFontDatabase>

#include <algorithm>

namespace chatterino {

inline QFont withSemiBoldText(QFont font)
{
    // An explicitly named Regular face can otherwise override the weight.
    font.setStyleName({});
    font.setWeight(std::max(QFont::DemiBold, font.weight()));
    if (font.family().compare(QStringLiteral("Noctis Montserrat"), Qt::CaseInsensitive) == 0)
    {
        const bool bold = font.weight() >= QFont::Bold;
        for (const auto &style : QFontDatabase::styles(font.family()))
        {
            auto normalized = style.toLower();
            normalized.remove(u' ');
            normalized.remove(u'-');
            if (normalized == (bold ? QStringLiteral("bold") : QStringLiteral("semibold")) ||
                (!bold && normalized == QStringLiteral("demibold")))
            {
                font.setStyleName(style);
                break;
            }
        }
    }
    return font;
}

}  // namespace chatterino
