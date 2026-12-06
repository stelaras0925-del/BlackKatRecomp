// SPDX-License-Identifier: GPL-3.0-only
//
// Minimap in the top right corner of the window: Kat in the middle, an arrow for the way she faces,
// and the island around her. North up, or turning with Kat or with the camera. Drawn with Dear ImGui
// in the debug menu's frame (on Metal through ps2_ui.h when the window is a Metal window).
// Settings are in minimap.ini next to config.ini; see docs/debug-menu.md ("Minimap").
#pragma once

#include <cstdint>

namespace bkminimap
{
// Entries of the debug menu's "Minimap" menu (call between BeginMenu and EndMenu).
void menu();
// True when the minimap wants to be drawn this frame (it then needs an ImGui frame even with the menu hidden).
bool active();
// Inside the ImGui frame (after rlImGuiBegin, before ps2xUiEnd). menuBar: the F1 menu bar is showing.
void draw(const uint8_t *rdram, uint32_t ramSize, bool menuBar);
}
