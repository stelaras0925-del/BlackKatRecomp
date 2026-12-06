// SPDX-License-Identifier: GPL-3.0-only
//
// Key and controller bindings of the PS2 pad: controls.ini next to the launcher's config.ini.
// The table itself lives in the runtime (ps2_pad.cpp, ps2xPad* functions); this file loads and
// saves it and names keys and buttons for the Controls window of the debug menu.
#pragma once

#include <string>

namespace bkcontrols
{
std::string path();
// Applies controls.ini to the runtime's table. A missing file leaves the defaults in place.
void load();
bool save();
// Display names ("Left Shift", "Cross / A"); "-" for 0 (unbound).
std::string keyName(int raylibKey);
std::string buttonName(int raylibGamepadButton);
}
