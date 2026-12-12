#pragma once

#include "providers/twitch/AutoReplyWords.hpp"

#include <QHash>
#include <QList>
#include <QSet>
#include <QString>
#include <algorithm>
#include <array>

namespace chatterino {

// Rebuilt on configuration changes, not for every incoming chat message.
class AutoReplyRuleIndex
{
public:
    void clear() { channels_.clear(); }

    void add(const QString &channel, QString key, qsizetype rule, bool exact)
    {
        auto &entry = channels_[channel];
        if (exact)
            entry.exact.insert(std::move(key), rule);
        else
        {
            entry.partialFinalized = false;
            entry.anchors.clear();
            entry.anchorLengths = 0;
            entry.partial.append({std::move(key), rule});
        }
    }

    void addWords(const QString &channel, const QString &phrase, qsizetype rule)
    {
        auto words = autoreplywords::tokens(phrase);
        if (words.isEmpty())
            return;
        auto &entry = channels_[channel];
        entry.wordRules.append({std::move(words), rule});
        entry.wordAnchors.clear();
    }

    void finalize()
    {
        qsizetype remainingAnchors = 16384;
        for (auto &entry : channels_)
        {
            entry.buildWordAnchors();
            std::stable_sort(entry.partial.begin(), entry.partial.end(),
                [](const auto &a, const auto &b) { return a.key.size() < b.key.size(); });
            entry.partialFinalized = true;
            entry.anchors.clear();
            entry.anchorLengths = 0;
            // A small group is faster to scan. Limit auxiliary storage across
            // all channels, even when an imported configuration is very large.
            if (entry.partial.size() < 32 || entry.partial.size() > remainingAnchors ||
                entry.partial.front().key.isEmpty())
                continue;
            entry.buildAnchors();
            remainingAnchors -= entry.partial.size();
        }
    }

    bool contains(const QString &channel) const { return channels_.contains(channel); }

    qsizetype match(const QString &channel, const QString &key) const
    {
        const auto entry = channels_.constFind(channel);
        if (entry == channels_.cend())
            return -1;
        const auto exact = entry->exact.constFind(key);
        if (exact != entry->exact.cend())
            return *exact;
        const auto partial = entry->matchPartial(key);
        return partial >= 0 ? partial : entry->matchWords(key);
    }

private:
    struct Partial { QString key; qsizetype rule; };
    struct WordRule { QStringList words; qsizetype rule; };
    struct ChannelIndex {
        QHash<QString, qsizetype> exact;
        QList<Partial> partial;
        QHash<quint64, QList<qsizetype>> anchors;
        unsigned anchorLengths = 0;
        bool partialFinalized = false;
        QList<WordRule> wordRules;
        QHash<QString, QList<qsizetype>> wordAnchors;

        void buildWordAnchors()
        {
            wordAnchors.clear();
            // If multiple keyword sets match, the more specific set wins.
            // For ties, keep configuration order.
            std::stable_sort(wordRules.begin(), wordRules.end(),
                [](const auto &a, const auto &b) { return a.words.size() > b.words.size(); });
            QHash<QString, qsizetype> frequencies;
            for (const auto &rule : wordRules)
                for (const auto &word : rule.words)
                    ++frequencies[word];
            for (qsizetype i = 0; i < wordRules.size(); ++i)
            {
                const auto &words = wordRules.at(i).words;
                const auto anchor = std::min_element(words.cbegin(), words.cend(),
                    [&](const auto &a, const auto &b) { return frequencies.value(a) < frequencies.value(b); });
                wordAnchors[*anchor].append(i);
            }
        }

        qsizetype matchWords(const QString &key) const
        {
            if (wordRules.isEmpty())
                return -1;
            const auto words = autoreplywords::tokens(key);
            const QSet<QString> present(words.cbegin(), words.cend());
            const auto matches = [&](const WordRule &rule) {
                return rule.words.size() <= present.size() &&
                    std::all_of(rule.words.cbegin(), rule.words.cend(),
                                [&](const auto &word) { return present.contains(word); });
            };
            if (wordAnchors.isEmpty())
            {
                for (const auto &rule : wordRules)
                    if (matches(rule)) return rule.rule;
                return -1;
            }
            qsizetype best = wordRules.size();
            for (const auto &word : words)
            {
                const auto bucket = wordAnchors.constFind(word);
                if (bucket == wordAnchors.cend()) continue;
                for (const auto rank : *bucket)
                {
                    if (rank >= best) break;
                    if (matches(wordRules.at(rank))) { best = rank; break; }
                }
                if (best == 0) break;
            }
            return best == wordRules.size() ? -1 : wordRules.at(best).rule;
        }

        // Pack up to three UTF-16 code units, including their length. A
        // substring match necessarily contains every such anchor of its key.
        static quint64 anchorAt(const QString &key, qsizetype offset, int length)
        {
            quint64 value = quint64(length) << 48;
            for (int i = 0; i < length; ++i)
                value |= quint64(key.at(offset + i).unicode()) << (i * 16);
            return value;
        }

        static std::array<quint64, 3> candidates(const QString &key, int length)
        {
            const auto last = key.size() - length;
            return {anchorAt(key, 0, length), anchorAt(key, last / 2, length),
                    anchorAt(key, last, length)};
        }

        void buildAnchors()
        {
            // Only three possible anchors per key, and exactly one stored
            // candidate per partial rule. Common command prefixes needn't
            // put all the otherwise distinct rules in a single bucket.
            QHash<quint64, qsizetype> frequencies;
            for (const auto &rule : partial)
            {
                const int length = int(std::min<qsizetype>(3, rule.key.size()));
                for (auto anchor : candidates(rule.key, length))
                    ++frequencies[anchor];
            }
            for (qsizetype i = 0; i < partial.size(); ++i)
            {
                const int length = int(std::min<qsizetype>(3, partial.at(i).key.size()));
                const auto choices = candidates(partial.at(i).key, length);
                const auto best = std::min_element(choices.begin(), choices.end(),
                    [&](auto a, auto b) { return frequencies.value(a) < frequencies.value(b); });
                anchors[*best].append(i);
                anchorLengths |= (1u << length);
            }
        }

        qsizetype matchPartial(const QString &key) const
        {
            if (!anchorLengths)
            {
                for (const auto &rule : partial)
                {
                    if (partialFinalized && rule.key.size() > key.size())
                        break;
                    if (key.contains(rule.key))
                        return rule.rule;
                }
                return -1;
            }

            // Frequent high-priority triggers still take the direct path.
            const auto head = std::min<qsizetype>(8, partial.size());
            for (qsizetype i = 0; i < head; ++i)
            {
                if (partial.at(i).key.size() > key.size())
                    return -1;
                if (key.contains(partial.at(i).key))
                    return partial.at(i).rule;
            }
            const auto limit = std::upper_bound(partial.cbegin(), partial.cend(), key.size(),
                [](qsizetype length, const Partial &rule) { return length < rule.key.size(); }) - partial.cbegin();
            if (head >= limit)
                return -1;

            qsizetype best = limit;
            QSet<quint64> checked;
            for (int length = 1; length <= 3; ++length)
            {
                if (!(anchorLengths & (1u << length)))
                    continue;
                for (qsizetype i = 0; i <= key.size() - length; ++i)
                {
                    const auto anchor = anchorAt(key, i, length);
                    const auto bucket = anchors.constFind(anchor);
                    if (bucket == anchors.cend() || bucket->front() >= best || checked.contains(anchor))
                        continue;
                    // A repeated fragment in the chat message must not cause
                    // the same whole-rule comparisons over and over again.
                    checked.insert(anchor);
                    for (auto rank : *bucket)
                    {
                        if (rank >= best)
                            break;
                        if (rank >= head && key.contains(partial.at(rank).key))
                        {
                            best = rank;
                            break;
                        }
                    }
                    if (best == head)
                        return partial.at(best).rule;
                }
            }
            return best == limit ? -1 : partial.at(best).rule;
        }
    };
    QHash<QString, ChannelIndex> channels_;
};

} // namespace chatterino
