// SPDX-License-Identifier: GPL-3.0-only
//
// Extra icons on the game's island map. Nothing in the game's memory is changed: the override runs
// the game's own icon pass (FUN_00227bd0) and then draws more sprites with the game's own sprite
// call, at the positions the game keeps for every chest and pickup of the island.
//
// How the pieces were found (SLUS_203.65 v1.00, by following the game's own log strings):
//   FUN_00227bd0(screen)  draws all icons of the island map. screen+0x04 = page (0 = map),
//                         +0x10 = island shown, +0x14 = island size in world units (s32).
//                         It shows a chest only if its "seen" flag is set ("Treasure chest %d has
//                         been revealed on the map", FUN_0023bfa0: Kat came within 15 units), and
//                         a buried chest only if record+0x4C is set.
//   FUN_00228a40          world position -> map pixel:  x = px * 514 / size - 257,
//                         y = (size - pz) * 336 / size - 168, clamped to the 640x448 GUI space.
//   FUN_00208ee0(1.0f, 0x3CF1C0, sprite, x0, y0, x1, y1)   draws one GUI sprite.
//   Chest manager 0x0043AF38: s32 count, then 0xB0-byte records ("Chest index = %d, locked = %d,
//                         lock_type = %d, open = %d", FUN_0023cbf8; filled by the island loader
//                         FUN_00230570, object type 0xD).
//   Pickup manager 0x00434760: s32 count, then 0x18-byte records {item, amount, island, x, z};
//                         the one-time pickups are listed at +0x3EE0 (0x10 bytes each:
//                         {index, record, render id, taken}), count at +0x3664. Item 0x18 is the
//                         Art Coin, the collectible the map screen counts next to the chests.

#include "map_reveal.h"

#include "debug_menu.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <cstdint>
#include <cstring>
#include <iostream>

namespace
{
constexpr uint32_t kMapDrawIcons = 0x00227BD0u;
constexpr uint32_t kGuiSprite = 0x00208EE0u;
constexpr uint32_t kGui = 0x003CF1C0u;

constexpr uint32_t kChests = 0x0043AF38u;
constexpr uint32_t kChestSize = 0xB0u;
constexpr int32_t kChestMax = 0x140;
constexpr uint32_t kPickups = 0x00434760u;
constexpr uint32_t kPickupOnceCount = 0x3664u;
constexpr uint32_t kPickupOnceList = 0x3EE0u;
constexpr int32_t kPickupMax = 0x244;
constexpr int32_t kItemArtCoin = 0x18;

// GUI sprite numbers the game itself uses on this screen.
constexpr int kSpriteChest = 0x42;       // unlocked chest
constexpr int kSpriteBuried = 0x44;      // buried chest
constexpr int kSpriteArtCoin = 0x4A;     // the Art Coin next to the "found / total" counter
constexpr int kSpriteChestLock[5] = {0x42, 0x4C, 0x4B, 0x4D, 0x4E}; // by lock type 0..4

PS2Runtime::RecompiledFunction g_origMapDrawIcons = nullptr;
PS2Runtime::RecompiledFunction g_guiSprite = nullptr;

template <typename T>
T rd(uint8_t *rdram, uint32_t addr)
{
    T v{};
    if (const uint8_t *p = getMemPtr(rdram, addr))
        std::memcpy(&v, p, sizeof(T));
    return v;
}

// One sprite centred on a world position, the same arithmetic as FUN_00228a40. Returns false if
// the guest call did not come straight back (then the caller must stop touching the context).
bool drawIcon(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime, uint32_t ra, int sprite, float size, float px, float pz, int w, int h, int dx = 0, int dy = 0)
{
    const int hw = w / 2, hh = h / 2;
    int x = static_cast<int>(px * 514.0f / size) - 0x101 + dx;
    int y = static_cast<int>((size - pz) * 336.0f / size) - 0xA8 + dy;
    if (x < hw - 0x140) x = hw - 0x140;
    else if (x > 0x13F - hw) x = 0x13F - hw;
    if (y < hh - 0xE0) y = hh - 0xE0;
    else if (y > 0xDF - hh) y = 0xDF - hh;

    ctx->f[12] = 1.0f;
    SET_GPR_U32(ctx, 4, kGui);
    SET_GPR_S32(ctx, 5, sprite);
    SET_GPR_S32(ctx, 6, x - hw);
    SET_GPR_S32(ctx, 7, y - hh);
    SET_GPR_S32(ctx, 8, x + hw);
    SET_GPR_S32(ctx, 9, y + hh);
    SET_GPR_U32(ctx, 31, ra);
    ctx->pc = kGuiSprite;
    g_guiSprite(rdram, ctx, runtime);
    return ctx->pc == ra;
}

void blackkatMapDrawIcons(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
{
    const uint32_t ra = getRegU32(ctx, 31);
    const uint32_t screen = getRegU32(ctx, 4);
    g_origMapDrawIcons(rdram, ctx, runtime);

    const bkdebug::MapReveal want = bkdebug::mapReveal();
    if (!(want.chests || want.buried || want.artCoins))
        return;
    // Only after a complete pass of the original (it is back at its caller), and only on the map
    // page. After the return the argument and temporary registers are free to use.
    if (ctx->pc != ra || rd<int32_t>(rdram, screen + 0x04u) != 0)
        return;
    const int32_t island = rd<int32_t>(rdram, screen + 0x10u);
    const float size = static_cast<float>(rd<int32_t>(rdram, screen + 0x14u));
    if (!(size > 0.0f))
        return;

    if (want.chests || want.buried)
    {
        const int32_t n = rd<int32_t>(rdram, kChests);
        for (int32_t i = 0; i < n && i < kChestMax; ++i)
        {
            const uint32_t r = kChests + 4u + static_cast<uint32_t>(i) * kChestSize;
            if (rd<int32_t>(rdram, r + 0x04u) != island || rd<int32_t>(rdram, r + 0x34u) != 1 || rd<int32_t>(rdram, r + 0x40u) != 0)
                continue; // other island, emptied, or already open
            const bool buried = rd<int32_t>(rdram, r + 0x38u) == 1;
            int sprite, side;
            if (buried)
            {
                if (!want.buried || rd<int32_t>(rdram, r + 0x4Cu) == 1)
                    continue; // the game draws this one itself
                sprite = kSpriteBuried;
                side = 0x20;
            }
            else
            {
                if (!want.chests || rd<int32_t>(rdram, r + 0x50u) == 1)
                    continue;
                const int32_t lock = rd<int32_t>(rdram, r + 0x64u);
                sprite = (lock >= 0 && lock <= 4) ? kSpriteChestLock[lock] : kSpriteChest;
                side = 0x10;
            }
            if (!drawIcon(rdram, ctx, runtime, ra, sprite, size, rd<float>(rdram, r + 0x08u), rd<float>(rdram, r + 0x0Cu), side, side))
                return;
        }
    }
    // Art Coins go on top, so one lying next to a chest is not hidden under the chest icon.
    if (want.artCoins)
    {
        // Coins inside a chest: a coin at the chest's upper right corner, whether or not the chest
        // itself is shown.
        const int32_t chests = rd<int32_t>(rdram, kChests);
        for (int32_t i = 0; i < chests && i < kChestMax; ++i)
        {
            const uint32_t r = kChests + 4u + static_cast<uint32_t>(i) * kChestSize;
            if (rd<int32_t>(rdram, r + 0x04u) != island || rd<int32_t>(rdram, r + 0x34u) != 1 || rd<int32_t>(rdram, r + 0x40u) != 0)
                continue;
            bool holdsCoin = false;
            for (uint32_t k = 0; k < 5u; ++k) // loot slots: {present, item, amount}
                holdsCoin |= rd<int32_t>(rdram, r + 0x6Cu + k * 12u) != 0 && rd<int32_t>(rdram, r + 0x70u + k * 12u) == kItemArtCoin;
            if (holdsCoin && !drawIcon(rdram, ctx, runtime, ra, kSpriteArtCoin, size, rd<float>(rdram, r + 0x08u), rd<float>(rdram, r + 0x0Cu), 0x0C, 0x0C, 7, -7))
                return;
        }
        const int32_t n = rd<int32_t>(rdram, kPickups + kPickupOnceCount);
        for (int32_t i = 0; i < n && i < kPickupMax; ++i)
        {
            const uint32_t e = kPickups + kPickupOnceList + static_cast<uint32_t>(i) * 0x10u;
            const int32_t record = rd<int32_t>(rdram, e + 0x04u);
            if (rd<int32_t>(rdram, e + 0x0Cu) != 0 || record < 0 || record >= kPickupMax)
                continue; // already taken
            const uint32_t r = kPickups + 4u + static_cast<uint32_t>(record) * 0x18u;
            if (rd<int32_t>(rdram, r) != kItemArtCoin || rd<int32_t>(rdram, r + 0x08u) != island)
                continue;
            if (!drawIcon(rdram, ctx, runtime, ra, kSpriteArtCoin, size, rd<float>(rdram, r + 0x0Cu), rd<float>(rdram, r + 0x10u), 0x10, 0x10))
                return;
        }
    }
    // Leave the context as a plain return from the original.
    SET_GPR_U32(ctx, 31, ra);
    ctx->pc = ra;
}
}

void blackkatInstallMapReveal(PS2Runtime &runtime)
{
    if (!bkdebug::enabled())
        return;
    if (!runtime.hasFunction(kMapDrawIcons) || !runtime.hasFunction(kGuiSprite))
    {
        std::cerr << "[blackkat] map icons: FUN_00227bd0 / FUN_00208ee0 are not in this build; the map switches do nothing" << std::endl;
        return;
    }
    g_origMapDrawIcons = runtime.lookupFunction(kMapDrawIcons);
    g_guiSprite = runtime.lookupFunction(kGuiSprite);
    const bool ok = g_origMapDrawIcons && g_guiSprite && runtime.replaceFunction(kMapDrawIcons, &blackkatMapDrawIcons);
    std::cerr << "[blackkat] map icons: island map pass @0x227BD0 " << (ok ? "bound" : "FAILED") << std::endl;
}
