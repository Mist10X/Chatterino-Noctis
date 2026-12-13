// SPDX-License-Identifier: MIT
#pragma once

#include "common/ChannelChatters.hpp"
#include "messages/Message.hpp"

#include <QRegularExpression>
#include <QString>

namespace chatterino::twitchmention {

// Localized names, nicknames and Unicode lookalikes are not Twitch logins.
inline QString casedLogin(const QString &login, const QString &display)
{
    if (login.size() != display.size() ||
        login.compare(display, Qt::CaseInsensitive) != 0)
        return login;
    for (const auto ch : display)
        if (ch.unicode() > 127)
            return login;
    return display;
}

inline QString resolve(const QString &login, const ChannelChatters *channel,
                       const Message *source = nullptr)
{
    if (login.isEmpty() || (source && source->platform != MessagePlatform::AnyOrTwitch))
        return login;
    if (source)
    {
        for (const Message *who : {source, source->replyParent.get()})
        {
            if (who && who->loginName.compare(login, Qt::CaseInsensitive) == 0 &&
                !who->displayName.isEmpty())
                return casedLogin(who->loginName, who->displayName);
        }
    }
    if (channel)
    {
        const auto chatters = channel->accessChatters();
        if (chatters->contains(login))
            for (const auto &name : chatters->filterByPrefix(login))
                if (name.size() == login.size())
                    return casedLogin(login, name);
    }
    return login;
}

// Only rewrite standalone mentions in command output. Leave URLs, email
// addresses, command arguments and unrecognized names as supplied.
inline QString commandText(QString text, const ChannelChatters *channel,
                           const Message *source = nullptr)
{
    if (!text.contains(u'@') || (!channel && !source) ||
        (text.startsWith(u'/') && !text.startsWith("/me ")) || text.startsWith(u'.'))
        return text;
    static const QRegularExpression tag(QStringLiteral(
        R"((?<!\S)@([A-Za-z0-9_]{1,25})(?=[,!.?:;)]*(?:\s|$)))"));
    auto matches = tag.globalMatch(text);
    while (matches.hasNext())
    {
        const auto match = matches.next();
        const auto name = match.captured(1);
        const auto resolved = resolve(name, channel, source);
        if (resolved != name)
            text.replace(match.capturedStart(1), name.size(), resolved);
    }
    return text;
}

}  // namespace chatterino::twitchmention
