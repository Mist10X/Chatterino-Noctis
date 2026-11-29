// SPDX-License-Identifier: MIT
#pragma once

#include <Qt>

class QWidget;

namespace chatterino {

class MessageLayoutElement;

/// A left click on a picture is different from a click on its URL.
/// Returns true for a picture click, including a stale/hidden preview.
bool handleImageLightboxClick(QWidget *source,
                              const MessageLayoutElement *element,
                              Qt::MouseButton button);

}  // namespace chatterino
