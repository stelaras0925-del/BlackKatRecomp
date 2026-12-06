// SPDX-License-Identifier: GPL-3.0-only
//
// Extra icons on the game's own island map (the pause screen): unopened chests, buried chests and
// Art Coins the game does not show by itself. The switches live in the debug menu (F1 > Cheats);
// see docs/debug-menu.md.
#pragma once

class PS2Runtime;

// Call after PS2Runtime::loadELF(). Does nothing with BLACKKAT_DEBUG_MENU=0.
void blackkatInstallMapReveal(PS2Runtime &runtime);
