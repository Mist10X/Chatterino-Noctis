#pragma once

#include <QString>
#include <memory>

class QWidget;
class QDialog;

namespace chatterino {
class TwitchChannel;

bool canOpenModerationWorkspace(TwitchChannel &channel);

void showModerationWorkspaceDialog(QWidget *parent, std::shared_ptr<TwitchChannel> channel,
                               const QString &targetId = {}, const QString &targetLogin = {});
// Test-only fixture, no channel/account credentials and no network calls.
QDialog *makeModerationWorkspacePreview(QWidget *parent);
}
