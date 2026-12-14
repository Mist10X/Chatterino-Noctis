// SPDX-License-Identifier: MIT
#pragma once

#include <QRandomGenerator>
#include <QRegularExpression>
#include <QStringList>

namespace chatterino::funreply {

// Parse only fun placeholders. Other variables are resolved in the normal
// participant/category pipeline. Each occurrence gets its own draws.
template <typename Draw>
QString render(const QString &text, Draw draw)
{
    if (!text.contains(u'{'))
        return text;
    static const QRegularExpression token(
        QStringLiteral(R"(\{(slots|pick|random|dice)(?=[:}]|$))"));
    QString result;
    qsizetype pos = 0;
    for (;;)
    {
        const auto match = token.match(text, pos);
        if (!match.hasMatch())
            break;
        result += QStringView(text).sliced(pos, match.capturedStart() - pos);
        const auto start = match.capturedEnd();
        const auto end = text.indexOf(u'}', start);
        if (end < 0)
            return {};
        const auto kind = match.capturedView(1);
        const bool hasArgs = start != end;
        const auto args = hasArgs ? text.mid(start + 1, end - start - 1) : QString{};
        if (args.contains(u'{'))
            return {};
        if (kind == u"dice")
        {
            if (hasArgs)
                return {};
            result += QString::number(1 + draw(6));
        }
        else if (kind == u"random")
        {
            const auto parts = args.split(u':');
            if (parts.size() != 2)
                return {};
            bool lowOk = false;
            bool highOk = false;
            const int low = parts[0].toInt(&lowOk);
            const int high = parts[1].toInt(&highOk);
            if (!lowOk || !highOk || low > high ||
                low < -1000000000 || high > 1000000000)
                return {};
            result += QString::number(low + draw(high - low + 1));
        }
        else
        {
            const bool reels = kind == u"slots";
            auto choices = reels && !hasArgs
                ? QStringList{QStringLiteral("🍒"), QStringLiteral("🍋"),
                              QStringLiteral("🍇"), QStringLiteral("🔔"), QStringLiteral("⭐")}
                : args.split(u'|');
            if (choices.size() < 2)
                return {};
            for (auto &choice : choices)
            {
                choice = choice.trimmed();
                if (choice.isEmpty())
                    return {};
            }
            const auto pick = [&] { return choices.at(draw(static_cast<int>(choices.size()))); };
            if (reels)
            {
                result += QStringLiteral("[ ");
                result += pick();
                result += QStringLiteral(" | ");
                result += pick();
                result += QStringLiteral(" | ");
                result += pick();
                result += QStringLiteral(" ]");
            }
            else
                result += pick();
        }
        pos = end + 1;
    }
    result += QStringView(text).sliced(pos);
    return result;
}

inline QString expand(const QString &text)
{
    return render(text, [](int limit) { return QRandomGenerator::global()->bounded(limit); });
}

template <typename Rule>
bool validVariables(const Rule &rule)
{
    const auto valid = [](const QString &text) {
        return text.isEmpty() || !render(text, [](int) { return 0; }).isEmpty();
    };
    if (!valid(rule.reply))
        return false;
    for (const auto &other : rule.replyVariants)
        if (!valid(other))
            return false;
    return true;
}

}  // namespace chatterino::funreply
