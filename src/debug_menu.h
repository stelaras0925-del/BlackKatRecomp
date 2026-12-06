// SPDX-License-Identifier: GPL-3.0-only
//
// In-game debug menu for the blackkat binary (Dear ImGui through rlImGui, drawn over the game
// picture through PS2Runtime::setDebugUiCallbacks). F1 shows or hides it.
//
// The menu has no dependency on the runtime headers: main.cpp hands it the guest RAM and a few
// callbacks each frame. See docs/debug-menu.md for what each window does and where the game
// addresses come from.
#pragma once

#include <cstdint>

namespace bkdebug
{
struct Host
{
    uint8_t *rdram = nullptr;      // guest main memory (EE RDRAM)
    uint32_t ramSize = 0;          // bytes behind rdram
    uint64_t vsync = 0;            // EE vsync counter
    void (*saveState)() = nullptr; // same as F8
    void (*loadState)() = nullptr; // same as F9
};

// False when BLACKKAT_DEBUG_MENU=0: main.cpp then does not install the callbacks at all.
bool enabled();
void init();
// Called once per presented host frame, between BeginDrawing() and EndDrawing(). Applies the
// active cheats and frozen watches even while the menu is hidden.
void draw(const Host &host);
void shutdown();
// True while the menu is open and ImGui is using the keyboard (the pad then ignores the keys).
bool wantsKeyboard();

// "Show on map" switches (Cheats menu). Read on the game thread by the island-map override in
// map_reveal.cpp.
struct MapReveal
{
    bool chests = false;   // chests Kat has not walked up to yet
    bool buried = false;   // buried chests
    bool artCoins = false; // scrapbook shells (item "Art Coin"), loose or inside a chest
};
MapReveal mapReveal();

// The game's own reveal distance for buried chests: FUN_0022ac18 shows the dig orb at 2.0 world units.
constexpr float kBuriedChestRevealVanilla = 2.0f;
constexpr float kBuriedChestRevealMin = 0.5f, kBuriedChestRevealMax = 12.0f;

// Gameplay menu, read on the game thread by src/overrides.
struct Gameplay
{
    bool noHillSlide = false; // "Ain't No Mountain High Enough": no slide down slopes steeper than the ground allows
    // Cheats menu: how near Kat must be to a buried chest before the dig orb shows (world units).
    float buriedChestRevealDist = kBuriedChestRevealVanilla;
};
Gameplay gameplay();

// Frame rate menu, read by the game thread once per game frame (src/overrides).
struct FrameRate
{
    int rate = 30;           // game frames per second: 30 = the game untouched, 0 = unlimited, else the target (experimental)
    bool queueAhead = false; // above 30: let the game queue a whole frame of VU1 work ahead (smoother, less tested)
    int cpuPercent = 0;      // emulated main CPU speed, percent of a real PS2; 0 = automatic (100 at 30 fps, more above)
};
FrameRate frameRate();
}
