// SPDX-License-Identifier: MIT
#pragma once

class QWidget;

namespace chatterino {

enum class SetupView { Welcome, Access, Settings };

QWidget *makePublicSetup(QWidget *parent, SetupView view);

}  // namespace chatterino
