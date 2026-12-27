#pragma once
#include <string>

namespace foo_wiim {
// Sends command lines to wiimd, after a line with the current settings.
// The protocol is described in wiimd/lib/wiimd/protocol.rb.
void send_command(const std::string& lines);
}  // namespace foo_wiim
