// SPDX-License-Identifier: MIT
#pragma once

class QDialog;

namespace chatterino::widgets {

// Installs an integrated heading without reparenting the existing controls.
// Can also be called before the first size calculation.
void installDialogHeader(QDialog &dialog);

}  // namespace chatterino::widgets
