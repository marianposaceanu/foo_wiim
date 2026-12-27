#pragma once
#include "core/controller.h"

namespace foo_wiim {
// The controller lives from on_init to on_quit; null outside that window.
wiim::Controller* controller();
// Reads the Advanced preferences into the controller before each command.
void apply_settings();
}  // namespace foo_wiim
