// SPDX-License-Identifier: MIT
#pragma once

#include <QJsonArray>
#include <QRandomGenerator>
#include <QStringList>

#include <algorithm>
#include <utility>

namespace chatterino::replyvariants {

inline void readEditor(const QString &text, QString &first, QStringList &extra)
{
    auto lines = text.split(u'\n');
    for (auto &line : lines)
        line = line.trimmed();
    lines.removeAll(QString{});
    first = lines.isEmpty() ? QString{} : lines.takeFirst();
    extra = std::move(lines);
}

inline QString editorText(const QString &first, const QStringList &extra)
{
    return extra.isEmpty() ? first : first + u'\n' + extra.join(u'\n');
}

inline QStringList fromJson(const QJsonArray &values)
{
    QStringList lines;
    lines.reserve(values.size());
    for (const auto &value : values)
        lines.append(value.toString().trimmed());
    return lines;
}

// Try variants in a random order. A template that cannot be expanded
// doesn't prevent another valid variant from being sent.
template <typename Render>
QString choose(const QString &first, const QStringList &extra,
               const Render &render, QRandomGenerator &random = *QRandomGenerator::global())
{
    if (extra.isEmpty())
        return render(first);
    const auto pick = [&](qsizetype size) {
        return qsizetype(random.bounded(static_cast<quint32>(size)));
    };
    const auto index = pick(extra.size() + 1);
    auto result = render(index == 0 ? first : extra.at(index - 1));
    if (!result.isEmpty())
        return result;

    auto remaining = extra;
    if (index > 0)
        remaining[index - 1] = first;
    while (!remaining.isEmpty())
    {
        const auto candidate = pick(remaining.size());
        result = render(remaining.at(candidate));
        if (!result.isEmpty())
            return result;
        remaining.swapItemsAt(candidate, remaining.size() - 1);
        remaining.removeLast();
    }
    return {};
}

}  // namespace chatterino::replyvariants
