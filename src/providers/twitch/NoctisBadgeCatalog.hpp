// SPDX-License-Identifier: MIT
#pragma once

#include <QByteArray>
#include <QList>
#include <QString>
#include <QUrl>

#include <functional>
#include <memory>

namespace chatterino {
struct Emote;
class MessageElement;
struct MessageLayoutContainer;
struct MessageLayoutContext;

namespace personal_badges {

// The catalog and layout hooks live on the GUI thread. Background message
// builders never need to wait for the service or retain stale assignments.
void start(const QList<QUrl> &routes);
void load(const QString &url, std::function<void(QByteArray)> done);
std::shared_ptr<const Emote> find(const QString &userId);

class Slot
{
public:
    bool handle(MessageElement &element, MessageLayoutContainer &container,
                const MessageLayoutContext &ctx);

private:
    bool used_ = false;
};

namespace testing {
void begin(const QList<QUrl> &routes, const QString &cache);
bool refresh();
bool busy();
void end();
}  // namespace testing

}  // namespace personal_badges
}  // namespace chatterino
