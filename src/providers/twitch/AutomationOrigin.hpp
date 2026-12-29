// SPDX-License-Identifier: MIT
#pragma once

#include <QString>
#include <QStringView>
#include <QTextBoundaryFinder>

#include <utility>

namespace chatterino::automationorigin {

// Transport metadata, never a permission or proof of identity. IRC supports a
// nonce, but the HTTPS send path and some relays only carry the message body.
// A single CGJ or CGJ + one tag is already used by ordinary Chatterino sends.
inline constexpr QStringView shortMark = u"\u034f\u034f";
inline constexpr QStringView tagMark = u"\U000e006e\U000e0061";
inline constexpr QStringView noncePrefix = u"ccaa069bac";

inline bool hasMark(QStringView text)
{
    return text.contains(shortMark) || text.contains(tagMark);
}

inline bool isAutomatic(QStringView text, QStringView nonce)
{
    return (nonce.size() == 32 && nonce.startsWith(noncePrefix)) || hasMark(text);
}

inline QString clean(QString text)
{
    // Do not touch the text of ordinary human messages. The sender may also
    // have appended its normal duplicate suffix after the origin marker.
    if (!hasMark(text))
        return text;
    text.remove(shortMark.toString());
    text.remove(tagMark.toString());
    return text.trimmed();
}

inline QString mark(QString text)
{
    text = clean(std::move(text));
    if (text.isEmpty())
        return {};
    // Keep the marker separated from emotes and URLs. At the chat limit trim
    // only at a grapheme boundary and always leave space for the short form.
    constexpr qsizetype limit = 500;
    constexpr qsizetype last = limit - 1 - shortMark.size();
    if (text.size() > last)
    {
        QTextBoundaryFinder boundary(QTextBoundaryFinder::Grapheme, text);
        boundary.setPosition(last + 1);
        const auto end = boundary.toPreviousBoundary();
        if (end <= 0)
            return {};
        text.truncate(end);
        text = text.trimmed();
        if (text.isEmpty())
            return {};
    }
    text += u' ';
    text += shortMark;
    if (text.size() + tagMark.size() <= limit)
        text += tagMark;
    return text;
}

}  // namespace chatterino::automationorigin
