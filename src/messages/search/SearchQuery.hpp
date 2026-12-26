// SPDX-FileCopyrightText: 2026 Contributors to Chatterino <https://chatterino.com>
// SPDX-License-Identifier: MIT

#pragma once

#include "messages/search/MessagePredicate.hpp"

#include <QHash>
#include <QStringList>

#include <vector>

namespace chatterino::chatsearch {

// One interpretation of the text for matching, the count and panel edits.
// The panel edits the first positive term of a kind. Other AND conditions,
// exclusions, plain words and regular expressions retain their original text.
class Query
{
public:
    explicit Query(const QString &text);
    std::vector<std::unique_ptr<MessagePredicate>> predicates() const;
    qsizetype count() const;
    QStringList values(const QString &key) const;
    QString withValues(const QString &key, const QStringList &values) const;
    QString cleared() const;

private:
    struct Term {
        qsizetype start;
        qsizetype length;
        QString key;
        QString value;
        bool negated;
    };

    QString text_;
    std::vector<Term> terms_;
    QHash<QString, qsizetype> first_;
    qsizetype count_{};
};

}  // namespace chatterino::chatsearch
