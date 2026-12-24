#pragma once
#include <QDateTime>
#include <QRegularExpression>
#include <QString>

namespace chatterino::automoderation {
inline bool validId(const QString &value)
{
    static const QRegularExpression re(QStringLiteral("\\A[1-9][0-9]{0,19}\\z"));
    return re.match(value).hasMatch();
}
inline bool rewardId(const QString &value)
{
    static const QRegularExpression re(QStringLiteral("\\A[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}\\z"));
    return re.match(value).hasMatch();
}
inline bool freshEvent(qint64 eventMs, qint64 nowMs)
{
    return eventMs > 0 && eventMs <= nowMs + 5000 && nowMs - eventMs <= 30000;
}
inline QDateTime heldTimestamp(const QString &input)
{
    // EventSub timestamps may carry nanosecond precision. Qt uses ms.
    static const QRegularExpression timestamp(QStringLiteral(
        R"(\A(\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2})(?:\.(\d{1,9}))?(Z|[+-]\d{2}:\d{2})\z)"));
    const auto match = timestamp.match(input);
    if (!match.hasMatch()) return {};
    return QDateTime::fromString(match.captured(1) + u'.' +
        match.captured(2).left(3).leftJustified(3,u'0') + match.captured(3),
        Qt::ISODateWithMs);
}
} // namespace chatterino::automoderation
