// SPDX-License-Identifier: GPL-3.0-only
//
// In-game debug menu (see debug_menu.h and docs/debug-menu.md).

#include "debug_menu.h"
#include "launcher.h" // configPath(): debug_menu.ini lives next to config.ini
#include "controls.h" // controls.ini and key / button names
#include "minimap.h"     // the Minimap menu and the minimap itself

#include "raylib.h"
#include "rlgl.h"
#include "imgui.h"
#include "rlImGui.h"
#include "ps2_ui.h" // ps2xRuntime: ps2xUiEnd() draws the interface through OpenGL, or Metal over the Metal game window

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
extern "C" void ps2x_window_overlay(int visible); // ps2xRuntime: host UI was drawn this frame

// ps2xRuntime (ps2_pad.cpp): the binding table the Controls window edits
int ps2xPadActionCount();
int ps2xPadButtonActionCount();
const char *ps2xPadActionName(int action);
int ps2xPadGetKey(int action, int slot);
void ps2xPadSetKey(int action, int slot, int key);
int ps2xPadGetButton(int action);
void ps2xPadSetButton(int action, int button);
void ps2xPadResetBindings();
bool ps2xPadGetInvertRightStick(int axis);
void ps2xPadSetInvertRightStick(int axis, bool invert);

namespace
{
namespace fs = std::filesystem;
using bkdebug::Host;
using bkdebug::kBuriedChestRevealVanilla;
using bkdebug::kBuriedChestRevealMin;
using bkdebug::kBuriedChestRevealMax;

// ---- SLUS_203.65 (NTSC-U v1.00) game data -------------------------------------------------
// Found in the Ghidra project from the game's own log strings, then checked against a RAM dump
// of the first sailing mission (docs/debug-menu.md has the derivation):
//   0x411CE0  player status object. FUN_002228b8/FUN_00222938 return +4/+8 (health / max health,
//             printed by "OUCH!  Player takes %d damage.  %d health remaining"); FUN_00222e30
//             returns the item count at +0x2C + item*4; FUN_0021ebf8 sets one.
//   0x454D48  item table (0x44D948 + 0x7400, FUN_00241d48), 0x88 bytes per item, name at +4.
//   +0x4F4    pointer to the player's ship object ("Sail health = %.2f of %.2f", FUN_00223380).
constexpr uint32_t kPlayer = 0x00411CE0u;
constexpr uint32_t kPlayerContainers = kPlayer + 0x00u; // s32, 1..7 health containers
constexpr uint32_t kPlayerHealth = kPlayer + 0x04u;     // s32
constexpr uint32_t kPlayerMaxHealth = kPlayer + 0x08u;  // s32
constexpr uint32_t kPlayerSword = kPlayer + 0x0Cu;      // s32, sword level
constexpr uint32_t kPlayerShipType = kPlayer + 0x24u;   // s32, index into the ship table
constexpr uint32_t kPlayerItems = kPlayer + 0x2Cu;      // s32[item]
constexpr uint32_t kPlayerHasShip = kPlayer + 0x1C8u;   // s32
constexpr uint32_t kPlayerShipPtr = kPlayer + 0x4F4u;   // guest pointer
// Meters and cooldowns, all updated once per frame by FUN_0021de00(player status):
//   rechargeable items ("Starting recharge of item %d - %d seconds", FUN_00223278): a count and
//   12-byte entries {item, seconds, ticks left}; an item can be used again when ticks left is 0.
//   ship power attack: meter 0..1 that fills over about 90 s, plus a "ready" flag the fire action
//   tests (FUN_00217b78 case 2) and clears together with the meter.
//   wind boost (the game's "ship turbo"): starts only when the meter is 1.0 (case 0x16/0x17),
//   drains while active, refills while the sails are at least half intact.
constexpr uint32_t kPlayerRechargeCount = kPlayer + 0x1D0u; // s32
constexpr uint32_t kPlayerRecharge = kPlayer + 0x1D4u;      // {s32 item, s32 seconds, s32 ticksLeft}[]
constexpr uint32_t kPlayerPowerMeter = kPlayer + 0x500u;    // float 0..1
constexpr uint32_t kPlayerPowerReady = kPlayer + 0x504u;    // s32
constexpr uint32_t kPlayerBoostActive = kPlayer + 0x508u;   // s32
constexpr uint32_t kPlayerBoostMeter = kPlayer + 0x50Cu;    // float 0..1
// Kat's sword power attack (Square). Controller object at 0x411CB8: FUN_0021d420 adds the charge
// per sword hit (0.03, tuning float at 0x45C1CC) to +0x10 while +0x00 != 0 and +0x08 != 1,
// clamps it to 0..1 and sets the level at +0x14 to (int)(charge * 3). FUN_00217b78 case 4 fires
// at level 1 to 3 (moves 10/11/12) and FUN_0021d508 zeroes both.
constexpr uint32_t kSwordCtrl = 0x00411CB8u;
constexpr uint32_t kSwordCharge = kSwordCtrl + 0x10u; // float 0..1
constexpr uint32_t kSwordLevel = kSwordCtrl + 0x14u;  // s32 0..3
constexpr uint32_t kItemTable = 0x00454D48u;
constexpr uint32_t kItemSize = 0x88u;
constexpr int kItemCount = 75; // 0..74 in the retail table
constexpr int kItemGold = 23;  // "Gold Doubloons"
constexpr uint32_t kItemName = 0x04u, kItemType = 0x24u, kItemPrice = 0x7Cu, kItemMax = 0x80u;
// Ship object (player ship at *kPlayerShipPtr)
constexpr uint32_t kShipPos = 0x1Cu;      // float[3]
constexpr uint32_t kShipHullMax = 0xB00u; // float, per hull section
constexpr uint32_t kShipSailMax = 0xB04u; // float
constexpr uint32_t kShipHull = 0xB1Cu;    // float[4], hull sections
constexpr uint32_t kShipSail = 0xB2Cu;    // float
// Cannons: per side (4) a count byte and a pointer to 0x50-byte cannon records. +0x3C in a
// record is the tick it last fired; the game's own power attack zeroes it for every cannon
// (FUN_0014cc78) so that all of them can fire at once.
constexpr uint32_t kShipCannonCount = 0xA7Cu; // u8[4]
constexpr uint32_t kShipCannonPtr = 0xA84u;   // guest pointer[4]
constexpr uint32_t kCannonSize = 0x50u, kCannonLastFired = 0x3Cu;
// Camera (already used by the runtime's frame smoothing): eye and look-at, float[3] each
constexpr uint32_t kCamEye = 0x0030CD58u, kCamAt = 0x0030CD68u;

// Treasure. Both tables are filled for every island when a game starts (island loader
// FUN_00230570); docs/debug-menu.md lists where each field was seen.
constexpr uint32_t kPlayerIsland = kPlayer + 0x14u; // s32, island Kat is on (FUN_00222b88)
constexpr uint32_t kChests = 0x0043AF38u;           // s32 count, then records
constexpr uint32_t kChestSize = 0xB0u;
constexpr int kChestMax = 0x140;
constexpr uint32_t kChestIsland = 0x04u, kChestX = 0x08u, kChestZ = 0x0Cu, kChestName = 0x14u; // s32, float, float, char[32]
constexpr uint32_t kChestActive = 0x34u, kChestBuried = 0x38u, kChestLocked = 0x3Cu, kChestOpen = 0x40u; // s32 flags
constexpr uint32_t kChestBuriedOnMap = 0x4Cu, kChestOnMap = 0x50u;                                       // s32 flags
constexpr uint32_t kChestLockType = 0x64u;  // s32, 1..4 when locked: stone, iron, crystal, skeleton chest
constexpr uint32_t kPlayerKeyItem = kPlayer + 0x24Cu; // s32[lock type]: the item that opens it (FUN_002230d8)
constexpr uint32_t kChestLoot = 0x6Cu;      // {s32 present, s32 item, s32 amount}[5]
constexpr uint32_t kChestGold = 0xA8u;      // s32, extra gold
// Sea chart (the large map behind L2 in open water): the islands the game knows and which of them can be
// sailed to. The island scripts unlock one with FUN_00290820(map, 1) -> FUN_0023f7d8(0x44D620, map, 1).
constexpr uint32_t kSeaChart = 0x0044D620u;       // s32 count, then up to 50 records of 16 bytes
constexpr uint32_t kSeaChartRec = 0x10u, kSeaChartMax = 50u;
constexpr uint32_t kSeaUsed = 0x04u, kSeaUnlocked = 0x08u, kSeaVisited = 0x0Cu, kSeaMap = 0x10u; // from the table start, s32 each
constexpr uint32_t kMapNames = 0x0044DB84u, kMapNameStride = 0x144u; // display name of map id n: char[] at +n*0x144
constexpr uint32_t kPickups = 0x00434760u;  // s32 count, then 0x18-byte records {item, amount, island, x, z}
constexpr int kPickupMax = 0x244;
constexpr uint32_t kPickupOnceCount = kPickups + 0x3664u; // s32
constexpr uint32_t kPickupOnceList = kPickups + 0x3EE0u;  // {s32 index, s32 record, s32 renderId, s32 taken}[]
constexpr uint32_t kArtCoinTotal = kPickups + 0x6500u, kArtCoinTotalIsland = kPickups + 0x6504u; // s32, s32[island]
constexpr uint32_t kArtCoinFound = kPickups + 0x666Cu, kArtCoinFoundIsland = kPickups + 0x6670u; // s32, s32[island]
constexpr int kItemArtCoin = 24; // "Art Coin": the scrapbook shell the map screen counts

// ---- guest memory ---------------------------------------------------------------------------
const Host *g_host = nullptr;

bool inRam(uint32_t a, uint32_t n)
{
    return g_host && g_host->rdram && a >= 0x00080000u && a < g_host->ramSize && n <= g_host->ramSize - a;
}
template <typename T>
T rd(uint32_t a, T fallback = T{})
{
    a &= 0x01FFFFFFu;
    if (!inRam(a, sizeof(T)))
        return fallback;
    T v;
    std::memcpy(&v, g_host->rdram + a, sizeof(T));
    return v;
}
template <typename T>
void wr(uint32_t a, T v)
{
    a &= 0x01FFFFFFu;
    if (inRam(a, sizeof(T)))
        std::memcpy(g_host->rdram + a, &v, sizeof(T));
}
std::string rdStr(uint32_t a, size_t maxLen)
{
    a &= 0x01FFFFFFu;
    std::string s;
    if (!inRam(a, static_cast<uint32_t>(maxLen)))
        return s;
    for (size_t i = 0; i < maxLen; ++i)
    {
        const char c = static_cast<char>(g_host->rdram[a + i]);
        if (!c)
            break;
        s += (c >= 32 && c < 127) ? c : '?';
    }
    return s;
}

// The item table is filled in when a game starts; before that (title screen, menus) the editors
// only say that no game is loaded.
bool gameLoaded()
{
    // The item table is already in memory at the main menu, so also require a started game: the player
    // status has no health containers and no maximum health until New Game / Continue fills it in.
    if (rdStr(kItemTable + kItemGold * kItemSize + kItemName, 32) != "Gold Doubloons")
        return false;
    const int32_t containers = rd<int32_t>(kPlayer), maxHealth = rd<int32_t>(kPlayerMaxHealth);
    return containers >= 1 && containers <= 7 && maxHealth > 0;
}
uint32_t shipPtr()
{
    if (!gameLoaded() || rd<int32_t>(kPlayerHasShip) != 1)
        return 0;
    const uint32_t p = rd<uint32_t>(kPlayerShipPtr) & 0x01FFFFFFu;
    if (!inRam(p, 0xD00u))
        return 0;
    const float hullMax = rd<float>(p + kShipHullMax);
    return (std::isfinite(hullMax) && hullMax > 0.0f && hullMax < 1.0e6f) ? p : 0;
}

// ---- typed values (watches, scanner) ---------------------------------------------------------
enum ValType : int { U8, S8, U16, S16, U32, S32, F32, kValTypes };
const char *const kTypeNames[kValTypes] = {"u8", "s8", "u16", "s16", "u32", "s32", "float"};
constexpr uint32_t kTypeSize[kValTypes] = {1, 1, 2, 2, 4, 4, 4};

double readVal(int t, uint32_t a)
{
    switch (t)
    {
    case U8: return rd<uint8_t>(a);
    case S8: return rd<int8_t>(a);
    case U16: return rd<uint16_t>(a);
    case S16: return rd<int16_t>(a);
    case U32: return rd<uint32_t>(a);
    case S32: return rd<int32_t>(a);
    default: return rd<float>(a);
    }
}
double rawVal(int t, const uint8_t *p)
{
    switch (t)
    {
    case U8: return *p;
    case S8: return static_cast<int8_t>(*p);
    case U16: { uint16_t v; std::memcpy(&v, p, 2); return v; }
    case S16: { int16_t v; std::memcpy(&v, p, 2); return v; }
    case U32: { uint32_t v; std::memcpy(&v, p, 4); return v; }
    case S32: { int32_t v; std::memcpy(&v, p, 4); return v; }
    default: { float v; std::memcpy(&v, p, 4); return v; }
    }
}
void writeVal(int t, uint32_t a, double v)
{
    switch (t)
    {
    case U8: wr<uint8_t>(a, static_cast<uint8_t>(static_cast<int64_t>(v))); break;
    case S8: wr<int8_t>(a, static_cast<int8_t>(static_cast<int64_t>(v))); break;
    case U16: wr<uint16_t>(a, static_cast<uint16_t>(static_cast<int64_t>(v))); break;
    case S16: wr<int16_t>(a, static_cast<int16_t>(static_cast<int64_t>(v))); break;
    case U32: wr<uint32_t>(a, static_cast<uint32_t>(static_cast<int64_t>(v))); break;
    case S32: wr<int32_t>(a, static_cast<int32_t>(static_cast<int64_t>(v))); break;
    default: wr<float>(a, static_cast<float>(v)); break;
    }
}
std::string fmtVal(int t, double v)
{
    char b[48];
    if (t == F32)
        std::snprintf(b, sizeof b, "%.6g", v);
    else
        std::snprintf(b, sizeof b, "%lld", static_cast<long long>(v));
    return b;
}
// Decimal, 0x hex, or a float. False when the text is not a number.
bool parseVal(const char *s, double &out)
{
    while (*s == ' ')
        ++s;
    if (!*s)
        return false;
    char *end = nullptr;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
        out = static_cast<double>(std::strtoull(s + 2, &end, 16));
    else
        out = std::strtod(s, &end);
    while (end && *end == ' ')
        ++end;
    return end && end != s && *end == 0;
}
bool parseAddr(const char *s, uint32_t &out)
{
    while (*s == ' ')
        ++s;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
        s += 2;
    char *end = nullptr;
    const unsigned long v = std::strtoul(s, &end, 16);
    if (!end || end == s)
        return false;
    out = static_cast<uint32_t>(v) & 0x01FFFFFFu;
    return true;
}

// ---- state ------------------------------------------------------------------------------------
struct Watch
{
    std::string label;
    uint32_t addr = 0;
    int type = S32;
    bool frozen = false;
    double frozenValue = 0.0;
};

struct State
{
    bool initialized = false;
    bool visible = false;
    bool capturesKeyboard = false;
    // windows
    bool winPlayer = true, winShip = false, winViewer = false, winWatch = false, winScan = false, winHex = false, winAbout = false;
    bool winControls = false, winTreasure = false, winIslands = false;
    // extra icons on the game's island map (drawn by src/map_reveal.cpp)
    bool mapChests = false, mapBuried = false, mapArtCoins = false;
    // frame rate (applied by src/overrides through bkdebug::frameRate())
    int frameRate = 30, fastRate = 60; // frames per second (30 = original, 0 = unlimited); the rate F6 switches to
    bool fpsQueueAhead = false;
    int cpuPercent = 0; // emulated main CPU speed (100 = PS2, 0 = automatic)
    // Controls window: which binding is waiting for a key or button (-1 = none)
    int captureAction = -1, captureSlot = 0; // slot 0/1 = keyboard, 2 = gamepad button
    uint64_t captureFrame = 0;
    // cheats
    bool infHealth = false, infShip = false;
    bool infWind = false, infShipPower = false, noCannonReload = false, noItemRecharge = false;
    bool infSwordPower = false; // Cheats: keep Kat's sword power attack charged
    int swordHoldLevel = 3;     // the level (1 to 3) infSwordPower holds
    // gameplay (applied by src/overrides through bkdebug::gameplay())
    bool noHillSlide = false; // "Ain't No Mountain High Enough": Kat no longer slides down steep ground
    float buriedRevealDist = kBuriedChestRevealVanilla; // Cheats: dig orb distance for buried chests (world units)
    // value viewer
    bool vvFloating = false;
    float vvOpacity = 0.5f;
    bool vvHealth = true, vvGold = true, vvShip = true, vvMeters = true, vvShipPos = false, vvCamera = false, vvVsync = false;
    // watches
    std::vector<Watch> watches;
    char newWatchAddr[16] = "";
    char newWatchLabel[48] = "";
    int newWatchType = S32;
    // scanner
    int scanType = S32;
    char scanValue[32] = "";
    bool scanActive = false;
    std::vector<uint32_t> scanHits;
    std::vector<uint8_t> scanSnap;
    std::string scanMsg;
    // hex view
    char hexAddr[16] = "411CE0";
    uint32_t hexBase = kPlayer;
    // items
    char itemFilter[32] = "";
    bool dirty = false; // settings changed since the last save
    uint64_t frame = 0;
    std::string shotPath; // BLACKKAT_DEBUG_SHOT
    uint64_t shotFrame = 0;
};
State g;
// Copies of the map switches for the game thread (bkdebug::mapReveal()).
std::atomic<bool> g_mapChests{false}, g_mapBuried{false}, g_mapArtCoins{false};
// Copies of the Gameplay switches for the game thread (bkdebug::gameplay()).
std::atomic<bool> g_noHillSlide{false};
std::atomic<float> g_buriedRevealDist{kBuriedChestRevealVanilla};
// A buried chest reveal distance from a file or the environment, kept inside the slider's range.
float cleanRevealDist(const char *v)
{
    const float d = static_cast<float>(std::atof(v));
    return d > 0.0f ? std::clamp(d, kBuriedChestRevealMin, kBuriedChestRevealMax) : kBuriedChestRevealVanilla;
}
// Copies of the frame rate switches for the game thread (bkdebug::frameRate()).
std::atomic<int> g_frameRate{30};
// A frame rate from a file or the environment: 30, 0 (unlimited) or a target between 31 and 500.
int cleanRate(int r)
{
    if (r == 0)
        return 0;
    return (r < 31 || r > 500) ? 30 : r;
}
std::atomic<bool> g_fpsQueueAhead{false};
std::atomic<int> g_cpuPercent{0};

std::string settingsPath()
{
    return (fs::path(bklaunch::configPath()).parent_path() / "debug_menu.ini").string();
}

void loadSettings()
{
    std::ifstream f(settingsPath());
    std::string line;
    bool haveRate = false;
    while (std::getline(f, line))
    {
        const size_t eq = line.find('=');
        if (eq == std::string::npos)
            continue;
        const std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        auto b = [&](const char *name, bool &dst) { if (k == name) dst = (v == "1"); };
        b("win_player", g.winPlayer); b("win_ship", g.winShip); b("win_viewer", g.winViewer);
        b("win_watch", g.winWatch); b("win_scan", g.winScan); b("win_hex", g.winHex); b("win_controls", g.winControls);
        b("inf_health", g.infHealth); b("inf_ship", g.infShip);
        b("inf_wind", g.infWind); b("inf_ship_power", g.infShipPower); b("inf_sword_power", g.infSwordPower);
        if (k == "sword_power_level") g.swordHoldLevel = std::clamp(std::atoi(v.c_str()), 1, 3);
        b("no_cannon_reload", g.noCannonReload); b("no_item_recharge", g.noItemRecharge);
    b("no_hill_slide", g.noHillSlide);
        b("win_treasure", g.winTreasure); b("map_chests", g.mapChests); b("map_buried", g.mapBuried); b("map_shells", g.mapArtCoins);
        b("fps60_queue_ahead", g.fpsQueueAhead); b("win_islands", g.winIslands);
        if (k == "fps60" && v == "1" && !haveRate) g.frameRate = 60; // file written before the other rates existed
        if (k == "frame_rate") { g.frameRate = cleanRate(std::atoi(v.c_str())); haveRate = true; }
        if (k == "frame_rate_fast") { const int r = cleanRate(std::atoi(v.c_str())); g.fastRate = r == 30 ? 60 : r; }
        if (k == "buried_chest_reveal_distance") g.buriedRevealDist = cleanRevealDist(v.c_str());
        if (k == "cpu_percent") { const int p = std::atoi(v.c_str()); g.cpuPercent = p <= 0 ? 0 : std::clamp(p, 50, 1000); }
        b("vv_meters", g.vvMeters);
        b("vv_floating", g.vvFloating); b("vv_health", g.vvHealth); b("vv_gold", g.vvGold);
        b("vv_ship", g.vvShip); b("vv_ship_pos", g.vvShipPos); b("vv_camera", g.vvCamera); b("vv_vsync", g.vvVsync);
        if (k == "vv_opacity")
            g.vvOpacity = std::clamp(static_cast<float>(std::atof(v.c_str())), 0.0f, 1.0f);
        if (k == "watch") // addr|type|frozen|value|label
        {
            std::stringstream ss(v);
            std::string a, t, fr, val, label;
            std::getline(ss, a, '|'); std::getline(ss, t, '|'); std::getline(ss, fr, '|'); std::getline(ss, val, '|');
            std::getline(ss, label);
            Watch w;
            if (!parseAddr(a.c_str(), w.addr))
                continue;
            w.type = std::clamp(std::atoi(t.c_str()), 0, static_cast<int>(kValTypes) - 1);
            w.frozen = fr == "1";
            w.frozenValue = std::atof(val.c_str());
            w.label = label;
            g.watches.push_back(w);
        }
    }
}

void saveSettings()
{
    std::error_code ec;
    fs::create_directories(fs::path(settingsPath()).parent_path(), ec);
    std::ofstream f(settingsPath(), std::ios::trunc);
    if (!f)
        return;
    f << "# BlackKatRecomp debug menu (F1 in game). Written by blackkat.\n";
    auto b = [&](const char *name, bool v) { f << name << "=" << (v ? 1 : 0) << "\n"; };
    b("win_player", g.winPlayer); b("win_ship", g.winShip); b("win_viewer", g.winViewer);
    b("win_watch", g.winWatch); b("win_scan", g.winScan); b("win_hex", g.winHex); b("win_controls", g.winControls);
    b("inf_health", g.infHealth); b("inf_ship", g.infShip);
    b("inf_wind", g.infWind); b("inf_ship_power", g.infShipPower); b("inf_sword_power", g.infSwordPower);
    f << "sword_power_level=" << g.swordHoldLevel << "\n";
    b("no_cannon_reload", g.noCannonReload); b("no_item_recharge", g.noItemRecharge);
    b("no_hill_slide", g.noHillSlide);
    b("win_treasure", g.winTreasure); b("map_chests", g.mapChests); b("map_buried", g.mapBuried); b("map_shells", g.mapArtCoins);
    b("fps60_queue_ahead", g.fpsQueueAhead); b("win_islands", g.winIslands);
    f << "frame_rate=" << g.frameRate << "\n";
    f << "frame_rate_fast=" << g.fastRate << "\n";
    f << "cpu_percent=" << g.cpuPercent << "\n";
    f << "buried_chest_reveal_distance=" << g.buriedRevealDist << "\n";
    b("vv_meters", g.vvMeters);
    b("vv_floating", g.vvFloating); b("vv_health", g.vvHealth); b("vv_gold", g.vvGold);
    b("vv_ship", g.vvShip); b("vv_ship_pos", g.vvShipPos); b("vv_camera", g.vvCamera); b("vv_vsync", g.vvVsync);
    f << "vv_opacity=" << g.vvOpacity << "\n";
    for (const Watch &w : g.watches)
    {
        char a[16];
        std::snprintf(a, sizeof a, "%08X", w.addr);
        f << "watch=" << a << "|" << w.type << "|" << (w.frozen ? 1 : 0) << "|" << w.frozenValue << "|" << w.label << "\n";
    }
}

// ---- per-frame work that runs with the menu hidden too ----------------------------------------
int seaChartCount();
int unlockAllIslands();

// Sets the sword power attack charge the way FUN_0021d420 does: the level follows the charge.
void setSwordCharge(float c)
{
    c = std::clamp(std::isfinite(c) ? c : 0.0f, 0.0f, 1.0f);
    wr<float>(kSwordCharge, c);
    wr<int32_t>(kSwordLevel, std::clamp(static_cast<int32_t>(c * 3.0f), 0, 3));
}
// The smallest charge of a level (1 to 3); level 3 needs a full 1.0.
float swordChargeForLevel(int level)
{
    return level >= 3 ? 1.0f : static_cast<float>(std::clamp(level, 0, 3)) / 3.0f + 0.001f;
}
float clampUnit(float c)
{
    return std::clamp(std::isfinite(c) ? c : 0.0f, 0.0f, 1.0f);
}
void applyCheats()
{
    if (gameLoaded())
    {
        // BLACKKAT_UNLOCK_ISLANDS=1: unlock every island on the sea chart once a game is running (tests, quick starts).
        static const bool s_unlockEnv = []() { const char *e = std::getenv("BLACKKAT_UNLOCK_ISLANDS"); return e && e[0] == '1'; }();
        static bool s_unlockDone = false;
        if (s_unlockEnv && !s_unlockDone && seaChartCount() > 0)
        {
            s_unlockDone = true;
            std::fprintf(stderr, "[debug-menu] BLACKKAT_UNLOCK_ISLANDS: %d islands unlocked on the sea chart\n", unlockAllIslands());
        }
        if (g.infHealth)
        {
            const int32_t mx = rd<int32_t>(kPlayerMaxHealth);
            if (mx > 0 && rd<int32_t>(kPlayerHealth) > 0 && rd<int32_t>(kPlayerHealth) < mx)
                wr<int32_t>(kPlayerHealth, mx);
        }
        if (g.infShip)
            if (const uint32_t s = shipPtr())
            {
                const float hullMax = rd<float>(s + kShipHullMax), sailMax = rd<float>(s + kShipSailMax);
                for (uint32_t i = 0; i < 4; ++i)
                    if (rd<float>(s + kShipHull + 4 * i) > 0.0f) // a destroyed section stays destroyed
                        wr<float>(s + kShipHull + 4 * i, hullMax);
                if (std::isfinite(sailMax) && sailMax > 0.0f && rd<float>(s + kShipSail) > 0.0f)
                    wr<float>(s + kShipSail, sailMax);
            }
        if (g.infWind)
            wr<float>(kPlayerBoostMeter, 1.0f); // full: a boost can always start and never runs out
        if (g.infShipPower)
        {
            wr<float>(kPlayerPowerMeter, 1.0f);
            wr<int32_t>(kPlayerPowerReady, 1);
        }
        if (g.infSwordPower && rd<int32_t>(kSwordCtrl) != 0 && rd<int32_t>(kSwordLevel) != g.swordHoldLevel)
            setSwordCharge(swordChargeForLevel(g.swordHoldLevel));
        if (g.noItemRecharge)
        {
            const int32_t n = std::clamp(rd<int32_t>(kPlayerRechargeCount), 0, 16);
            for (int32_t i = 0; i < n; ++i)
                wr<int32_t>(kPlayerRecharge + 12u * static_cast<uint32_t>(i) + 8u, 0);
        }
        if (g.noCannonReload)
            if (const uint32_t s = shipPtr())
                for (uint32_t side = 0; side < 4; ++side)
                {
                    const uint32_t count = std::min<uint32_t>(rd<uint8_t>(s + kShipCannonCount + side), 32u);
                    const uint32_t base = rd<uint32_t>(s + kShipCannonPtr + 4 * side) & 0x01FFFFFFu;
                    if (!count || !inRam(base, count * kCannonSize))
                        continue;
                    for (uint32_t c = 0; c < count; ++c)
                        wr<int32_t>(base + c * kCannonSize + kCannonLastFired, 0);
                }
    }
    for (const Watch &w : g.watches)
        if (w.frozen)
            writeVal(w.type, w.addr, w.frozenValue);
}

// ---- windows -----------------------------------------------------------------------------------
void helpMarker(const char *text)
{
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", text);
}

bool noGameNotice()
{
    if (gameLoaded())
        return false;
    ImGui::TextWrapped("No game is loaded yet. Start or continue a game; the values appear once it is running.");
    return true;
}

bool inputS32(const char *label, uint32_t addr, int step, int stepFast, int lo, int hi)
{
    int v = rd<int32_t>(addr);
    ImGui::SetNextItemWidth(160);
    if (ImGui::InputInt(label, &v, step, stepFast))
    {
        wr<int32_t>(addr, std::clamp(v, lo, hi));
        return true;
    }
    return false;
}

const char *itemCategory(int type)
{
    switch (type)
    {
    case 0: return "Thrown weapons";
    case 1: return "Swords";
    case 3: return "Cannons";
    case 5: return "Figureheads";
    case 6: return "Ship upgrades";
    case 7: return "Keys";
    case 8: return "Ship ammunition";
    case 10: return "Gems";
    case 12: return "Gold";
    case 13: return "Art coins";
    case 14: return "Quest items";
    case 15: return "Chart stones";
    default: return "Other";
    }
}

const char *swordLevelFmt(int32_t level)
{
    switch (level)
    {
    case 1: return "%.2f (level 1)";
    case 2: return "%.2f (level 2)";
    case 3: return "%.2f (level 3)";
    default: return "%.2f (not charged)";
    }
}
// The sword controls shared by the Player window and the Cheats menu.
void swordPowerControls(bool inMenu)
{
    if (inMenu)
        g.dirty |= ImGui::MenuItem("Sword power attack always charged", nullptr, &g.infSwordPower);
    else if (ImGui::Checkbox("Sword power attack always charged", &g.infSwordPower))
        g.dirty = true;
    if (inMenu)
    {
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Keeps Kat's Square power attack charged to the level below,\n"
                              "so it can be used again right away.");
    }
    else
        helpMarker("Keeps Kat's Square power attack charged to the level below, so it can be used again right away.");
    if (inMenu)
        ImGui::SetNextItemWidth(160.0f);
    if (g.infSwordPower)
    {
        g.dirty |= ImGui::SliderInt("Sword charge level held", &g.swordHoldLevel, 1, 3, "level %d", ImGuiSliderFlags_AlwaysClamp);
        if (!inMenu)
            helpMarker("1 to 3: the level the toggle keeps. The game plays a bigger move at each level.");
    }
    else
    {
        float c = clampUnit(rd<float>(kSwordCharge));
        const float frameW = ImGui::CalcItemWidth();
        ImGui::BeginDisabled(!gameLoaded());
        if (ImGui::SliderFloat("Sword charge", &c, 0.0f, 1.0f, swordLevelFmt(rd<int32_t>(kSwordLevel)), ImGuiSliderFlags_AlwaysClamp))
            setSwordCharge(c);
        ImGui::EndDisabled();
        {
            // Ticks where level 1 and level 2 end (charge 1/3 and 2/3), placed the way ImGui places
            // the grab: inset by the 2 px grab padding and half the grab.
            const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
            const float grab = ImGui::GetStyle().GrabMinSize, usable = frameW - 4.0f - grab;
            ImDrawList *dl = ImGui::GetWindowDrawList();
            for (float t : {1.0f / 3.0f, 2.0f / 3.0f})
            {
                const float x = std::floor(mn.x + 2.0f + grab * 0.5f + t * usable) + 0.5f;
                dl->AddLine(ImVec2(x, mn.y + 1.0f), ImVec2(x, mn.y + 5.0f), ImGui::GetColorU32(ImGuiCol_Text), 1.0f);
                dl->AddLine(ImVec2(x, mx.y - 5.0f), ImVec2(x, mx.y - 1.0f), ImGui::GetColorU32(ImGuiCol_Text), 1.0f);
            }
        }
        if (!inMenu)
            helpMarker("The charge of the power attack, 0 to 1. Each sword hit on an enemy adds 0.03; level 1 starts at 0.34, level 2 at 0.67, level 3 at 1.0.");
    }
}
// The ship power attack meter; the attack fires only when it is full (ready flag set).
void shipPowerSlider(bool inMenu)
{
    float power = clampUnit(rd<float>(kPlayerPowerMeter));
    if (inMenu)
        ImGui::SetNextItemWidth(160.0f);
    ImGui::BeginDisabled(!gameLoaded() || g.infShipPower);
    if (ImGui::SliderFloat("Ship power attack", &power, 0.0f, 1.0f, rd<int32_t>(kPlayerPowerReady) ? "%.2f (ready)" : "%.2f", ImGuiSliderFlags_AlwaysClamp))
    {
        wr<float>(kPlayerPowerMeter, power);
        wr<int32_t>(kPlayerPowerReady, power >= 1.0f ? 1 : 0);
    }
    ImGui::EndDisabled();
}

void drawPlayerWindow()
{
    ImGui::SetNextWindowSize(ImVec2(470, 560), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(16, 40), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Player & Inventory", &g.winPlayer))
    {
        ImGui::End();
        return;
    }
    if (noGameNotice())
    {
        ImGui::End();
        return;
    }
    ImGui::SeparatorText("Black Kat");
    inputS32("Health", kPlayerHealth, 5, 25, 0, 100000);
    ImGui::SameLine();
    if (ImGui::Button("Refill"))
        wr<int32_t>(kPlayerHealth, rd<int32_t>(kPlayerMaxHealth));
    inputS32("Max health", kPlayerMaxHealth, 5, 25, 1, 100000);
    inputS32("Health containers", kPlayerContainers, 1, 1, 1, 7);
    helpMarker("Raw value (1 to 7). The game normally changes it together with max health when a container is picked up.");
    inputS32("Sword level", kPlayerSword, 1, 1, 0, 5);
    helpMarker("Raw value. The game also keeps one 'Sword' item per level in the inventory below.");
    swordPowerControls(false);
    if (ImGui::Checkbox("Infinite health", &g.infHealth))
        g.dirty = true;
    helpMarker("Keeps health at max health every frame.");

    if (const int32_t nRecharge = std::clamp(rd<int32_t>(kPlayerRechargeCount), 0, 16); nRecharge > 0)
    {
        ImGui::SeparatorText("Rechargeable items");
        if (ImGui::Checkbox("No recharge time", &g.noItemRecharge))
            g.dirty = true;
        helpMarker("Items such as the Voodoo Doll and the Golden Harp can normally be used again only after a wait. This keeps the wait at zero.");
        for (int32_t i = 0; i < nRecharge; ++i)
        {
            const uint32_t e = kPlayerRecharge + 12u * static_cast<uint32_t>(i);
            const int32_t item = rd<int32_t>(e), secs = rd<int32_t>(e + 4), left = rd<int32_t>(e + 8);
            const std::string name = (item >= 0 && item < kItemCount) ? rdStr(kItemTable + static_cast<uint32_t>(item) * kItemSize + kItemName, 32) : std::string("?");
            if (left > 0)
                ImGui::Text("%s: ready in %.0f s (of %d s)", name.c_str(), left / 60.0f, secs);
            else
                ImGui::Text("%s: ready (recharge %d s)", name.c_str(), secs);
        }
    }

    ImGui::SeparatorText("Gold");
    const uint32_t goldAddr = kPlayerItems + 4u * kItemGold;
    inputS32("Gold doubloons", goldAddr, 100, 1000, 0, 1000000000);
    for (int add : {1000, 10000, 100000})
    {
        char lbl[24];
        std::snprintf(lbl, sizeof lbl, "+%d", add);
        if (ImGui::Button(lbl))
            wr<int32_t>(goldAddr, static_cast<int32_t>(std::min<int64_t>(1000000000, static_cast<int64_t>(rd<int32_t>(goldAddr)) + add)));
        ImGui::SameLine();
    }
    ImGui::NewLine();

    ImGui::SeparatorText("Inventory");
    ImGui::SetNextItemWidth(180);
    ImGui::InputTextWithHint("##filter", "filter by name", g.itemFilter, sizeof g.itemFilter);
    helpMarker("Counts are written straight into the inventory. For cannons, swords and ship upgrades the game does extra work "
               "when it changes them itself (fitting cannons to the ship, equipping a sword), which a raw edit skips.");
    std::string filter = g.itemFilter;
    std::transform(filter.begin(), filter.end(), filter.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (ImGui::BeginTable("items", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Item", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Category");
        ImGui::TableSetupColumn("Count", ImGuiTableColumnFlags_WidthFixed, 110);
        ImGui::TableSetupColumn("Max", ImGuiTableColumnFlags_WidthFixed, 80);
        ImGui::TableHeadersRow();
        for (int i = 0; i < kItemCount; ++i)
        {
            const uint32_t def = kItemTable + static_cast<uint32_t>(i) * kItemSize;
            const std::string name = rdStr(def + kItemName, 32);
            if (name.empty() || name == "Stub" || i == kItemGold)
                continue;
            std::string lower = name;
            std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (!filter.empty() && lower.find(filter) == std::string::npos)
                continue;
            const int type = rd<int32_t>(def + kItemType), maxCount = rd<int32_t>(def + kItemMax);
            const uint32_t countAddr = kPlayerItems + 4u * static_cast<uint32_t>(i);
            ImGui::PushID(i);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::Text("%s", name.c_str());
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("item %d, count at 0x%08X, price %d", i, countAddr, rd<int32_t>(def + kItemPrice));
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", itemCategory(type));
            ImGui::TableNextColumn();
            int v = rd<int32_t>(countAddr);
            ImGui::SetNextItemWidth(100);
            if (ImGui::InputInt("##n", &v, 1, 10))
                wr<int32_t>(countAddr, std::clamp(v, 0, 1000000000));
            ImGui::TableNextColumn();
            if (maxCount > 0)
            {
                char lbl[24];
                std::snprintf(lbl, sizeof lbl, "%d", maxCount);
                if (ImGui::SmallButton(lbl))
                    wr<int32_t>(countAddr, maxCount);
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Set the count to the item's maximum");
            }
            else
                ImGui::TextDisabled("-");
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::End();
}

void drawShipWindow()
{
    ImGui::SetNextWindowSize(ImVec2(440, 520), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(500, 40), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Ship", &g.winShip))
    {
        ImGui::End();
        return;
    }
    if (noGameNotice())
    {
        ImGui::End();
        return;
    }
    if (ImGui::Checkbox("Infinite ship health", &g.infShip))
        g.dirty = true;
    helpMarker("Keeps the four hull sections and the sails at their maximum every frame.");
    if (ImGui::Checkbox("Infinite wind boost", &g.infWind))
        g.dirty = true;
    helpMarker("Keeps the wind boost meter full, so a boost can always be started and does not run out.");
    if (ImGui::Checkbox("Ship power attack always ready", &g.infShipPower))
        g.dirty = true;
    helpMarker("Keeps the power attack meter full and its ready flag set. Normally the meter takes about 90 seconds to fill.");
    if (ImGui::Checkbox("No cannon reload", &g.noCannonReload))
        g.dirty = true;
    helpMarker("Clears the reload timer of every cannon on the player's ship each frame, as the game itself does for a power attack.");
    ImGui::SeparatorText("Meters");
    {
        float boost = rd<float>(kPlayerBoostMeter);
        if (ImGui::SliderFloat("Wind boost", &boost, 0.0f, 1.0f, rd<int32_t>(kPlayerBoostActive) ? "%.2f (boosting)" : "%.2f"))
            wr<float>(kPlayerBoostMeter, boost);
        shipPowerSlider(false);
    }
    const uint32_t s = shipPtr();
    if (!s)
    {
        ImGui::TextWrapped("The player's ship is not in the world right now (on foot, in a menu, or between maps).");
        ImGui::End();
        return;
    }
    const float hullMax = rd<float>(s + kShipHullMax), sailMax = rd<float>(s + kShipSailMax);
    ImGui::Text("Ship object 0x%08X, ship type %d", s, rd<int32_t>(kPlayerShipType));
    ImGui::SeparatorText("Hull sections");
    for (uint32_t i = 0; i < 4; ++i)
    {
        float v = rd<float>(s + kShipHull + 4 * i);
        char lbl[24];
        std::snprintf(lbl, sizeof lbl, "Section %u", i + 1);
        if (ImGui::SliderFloat(lbl, &v, 0.0f, hullMax, "%.0f"))
            wr<float>(s + kShipHull + 4 * i, v);
    }
    ImGui::SeparatorText("Sails");
    float sail = rd<float>(s + kShipSail);
    if (ImGui::SliderFloat("Sail health", &sail, 0.0f, sailMax > 0.0f ? sailMax : 1.0f, "%.0f"))
        wr<float>(s + kShipSail, sail);
    if (ImGui::Button("Repair everything"))
    {
        for (uint32_t i = 0; i < 4; ++i)
            wr<float>(s + kShipHull + 4 * i, hullMax);
        wr<float>(s + kShipSail, sailMax);
    }
    helpMarker("Writes the health values only. Masts or cannons that are already destroyed are not rebuilt.");
    ImGui::SeparatorText("Position");
    ImGui::Text("x %.1f   y %.1f   z %.1f", rd<float>(s + kShipPos), rd<float>(s + kShipPos + 4), rd<float>(s + kShipPos + 8));
    ImGui::End();
}

// ---- treasure --------------------------------------------------------------------------------
std::string itemName(int item)
{
    if (item == kItemArtCoin)
        return "Scrapbook shell"; // "Art Coin" in the item table; the game draws it as a shell
    return (item >= 0 && item < kItemCount) ? rdStr(kItemTable + static_cast<uint32_t>(item) * kItemSize + kItemName, 32) : "item " + std::to_string(item);
}

// ---- Islands (sea chart) ------------------------------------------------------------
int seaChartCount()
{
    const int n = rd<int32_t>(kSeaChart);
    return (n > 0 && n <= static_cast<int>(kSeaChartMax)) ? n : 0;
}

std::string mapDisplayName(int map)
{
    if (map < 0 || map > 80)
        return "map " + std::to_string(map);
    const std::string s = rdStr(kMapNames + static_cast<uint32_t>(map) * kMapNameStride, 40);
    return s.empty() ? "map " + std::to_string(map) : s;
}

// Sets the "can be sailed to" flag of every island the game has put on the sea chart. Returns how many changed.
int unlockAllIslands()
{
    int changed = 0;
    for (int i = 0, n = seaChartCount(); i < n; ++i)
    {
        const uint32_t r = kSeaChart + static_cast<uint32_t>(i) * kSeaChartRec;
        if (rd<int32_t>(r + kSeaUsed) == 1 && rd<int32_t>(r + kSeaUnlocked) != 1)
        {
            wr<int32_t>(r + kSeaUnlocked, 1);
            ++changed;
        }
    }
    return changed;
}

void drawIslandsWindow()
{
    ImGui::SetNextWindowSize(ImVec2(470, 520), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(120, 60), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Islands", &g.winIslands))
    {
        ImGui::End();
        return;
    }
    const int n = gameLoaded() ? seaChartCount() : 0;
    if (n == 0)
    {
        ImGui::TextDisabled("Start or load a game first.");
        ImGui::End();
        return;
    }
    if (ImGui::Button("Unlock all"))
        unlockAllIslands();
    ImGui::SameLine();
    if (ImGui::Button("Lock all I have not been to"))
        for (int i = 0; i < n; ++i)
        {
            const uint32_t r = kSeaChart + static_cast<uint32_t>(i) * kSeaChartRec;
            if (rd<int32_t>(r + kSeaUsed) == 1 && rd<int32_t>(r + kSeaVisited) != 1)
                wr<int32_t>(r + kSeaUnlocked, 0);
        }
    ImGui::SameLine();
    helpMarker("These are the islands on the sea chart: sail into open water until the orb shows, then press L2 (dock / world map). "
               "An unlocked island can be chosen there. The game unlocks them itself as the story hands out charts and chart stones; "
               "this sets the same flag. Story events on an island still run in their usual order, so arriving early can leave a quest in a state the game never expected. "
               "The flags are part of the save.");
    const int here = rd<int32_t>(kPlayerIsland);
    if (ImGui::BeginTable("islands", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Unlocked", ImGuiTableColumnFlags_WidthFixed, 70.0f);
        ImGui::TableSetupColumn("Island");
        ImGui::TableSetupColumn("Map", ImGuiTableColumnFlags_WidthFixed, 40.0f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 90.0f);
        ImGui::TableHeadersRow();
        for (int i = 0; i < n; ++i)
        {
            const uint32_t r = kSeaChart + static_cast<uint32_t>(i) * kSeaChartRec;
            if (rd<int32_t>(r + kSeaUsed) != 1)
                continue;
            const int map = rd<int32_t>(r + kSeaMap);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::PushID(i);
            bool unlocked = rd<int32_t>(r + kSeaUnlocked) == 1;
            if (ImGui::Checkbox("##u", &unlocked))
                wr<int32_t>(r + kSeaUnlocked, unlocked ? 1 : 0);
            ImGui::PopID();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(mapDisplayName(map).c_str());
            ImGui::TableNextColumn();
            ImGui::Text("%d", map);
            ImGui::TableNextColumn();
            if (map == here)
                ImGui::TextUnformatted("you are here");
            else if (rd<int32_t>(r + kSeaVisited) == 1)
                ImGui::TextDisabled("visited");
        }
        ImGui::EndTable();
    }
    ImGui::End();
}

void drawTreasureWindow()
{
    ImGui::SetNextWindowSize(ImVec2(860, 470), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(60, 80), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Treasure", &g.winTreasure))
    {
        ImGui::End();
        return;
    }
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Show on the island map:");
    ImGui::SameLine();
    g.dirty |= ImGui::Checkbox("Unopened chests", &g.mapChests);
    ImGui::SameLine();
    g.dirty |= ImGui::Checkbox("Buried chests", &g.mapBuried);
    ImGui::SameLine();
    g.dirty |= ImGui::Checkbox("Scrapbook shells", &g.mapArtCoins);
    ImGui::SameLine();
    helpMarker("Adds icons to the game's own map (pause screen) for everything on the island that is still there. "
               "Nothing in the game or the save is changed: turn a switch off and the map is as before. "
               "Scrapbook shells are the shell collectibles the map counts in its top right corner; the game's item table calls them \"Art Coin\". "
               "A shell inside a chest is drawn at the chest's upper right corner.");
    if (noGameNotice())
    {
        ImGui::End();
        return;
    }

    struct Row { int kind; std::string what, state; float dist; std::string label, tip; }; // kind 0 chest, 1 buried chest, 2 scrapbook shell
    std::vector<Row> rows;
    const int island = rd<int32_t>(kPlayerIsland);
    const float px = rd<float>(kCamAt), pz = rd<float>(kCamAt + 8);
    auto distance = [&](float x, float z) { return std::sqrt((x - px) * (x - px) + (z - pz) * (z - pz)); };
    int chestsHere = 0, chestsOpen = 0;
    const int chests = std::clamp(rd<int32_t>(kChests), 0, kChestMax);
    for (int i = 0; i < chests; ++i)
    {
        const uint32_t r = kChests + 4u + static_cast<uint32_t>(i) * kChestSize;
        if (rd<int32_t>(r + kChestIsland) != island)
            continue;
        ++chestsHere;
        if (rd<int32_t>(r + kChestOpen) == 1)
            ++chestsOpen;
        if (rd<int32_t>(r + kChestActive) != 1 || rd<int32_t>(r + kChestOpen) != 0)
            continue;
        Row row;
        const bool buried = rd<int32_t>(r + kChestBuried) == 1;
        row.kind = buried ? 1 : 0;
        for (int k = 0; k < 5; ++k)
        {
            const uint32_t l = r + kChestLoot + static_cast<uint32_t>(k) * 12u;
            if (rd<int32_t>(l) == 0)
                continue;
            row.what += (row.what.empty() ? "" : ", ") + std::to_string(rd<int32_t>(l + 8)) + " " + itemName(rd<int32_t>(l + 4));
        }
        if (const int gold = rd<int32_t>(r + kChestGold); gold > 0)
            row.what += (row.what.empty() ? "" : ", ") + std::to_string(gold) + " " + itemName(kItemGold);
        if (row.what.empty())
            row.what = rdStr(r + kChestName, 32);
        // Lock type (+0x64) picks the chest model (FUN_0023d460 -> FUN_001d2598, table 0x3936C0:
        // CHEST_WOOD, CHEST_STONE, CHEST_IRON, CHEST_CRYSTAL, CHEST_BONE) and, while the chest is
        // locked (+0x3C), the key: item player[+0x24C + 4 * type]. The game opens a locked chest with
        // the key of its lock type or with the key of type 4, the Skeleton Key (FUN_0023cbf8). The
        // key names are the walkthrough's: the item table calls the four keys Iron, Copper, Brass and
        // Skeleton Key, and the walkthrough's "Iron Key" is the item-table "Copper Key" (lock type 2).
        static const char *const kChestLooks[5] = {"Chest", "Stone chest", "Iron chest", "Crystal chest", "Skeleton chest"};
        static const char *const kKeyNames[5] = {"", "Stone Key", "Iron Key", "Crystal Key", "Skeleton Key"};
        const int lock = rd<int32_t>(r + kChestLockType);
        const bool locked = rd<int32_t>(r + kChestLocked) == 1;
        const bool special = lock >= 1 && lock <= 4;
        const int keyItem = special ? rd<int32_t>(kPlayerKeyItem + static_cast<uint32_t>(lock) * 4u) : -1;
        row.label = special ? kChestLooks[lock] : "Chest";
        if (special && locked)
            row.label += std::string(" (") + kKeyNames[lock] + ")";
        if (buried)
            row.label = special ? "Buried " + std::string(1, static_cast<char>(std::tolower(row.label[0]))) + row.label.substr(1) : "Buried chest";
        {
            char tip[256];
            std::snprintf(tip, sizeof tip,
                          "Chest record 0x%08X, name \"%s\"\nlock type (+0x64) %d, locked (+0x3C) %d, buried (+0x38) %d\n"
                          "key item %d (\"%s\" in the game's item table)",
                          r, rdStr(r + kChestName, 32).c_str(), lock, locked ? 1 : 0, buried ? 1 : 0, keyItem,
                          keyItem >= 0 && keyItem < kItemCount ? itemName(keyItem).c_str() : "-");
            row.tip = tip;
        }
        if (buried)
            row.state = rd<int32_t>(r + kChestBuriedOnMap) == 1 ? "buried, marked on map" : "buried";
        else
        {
            if (locked)
            {
                auto haveKey = [](int type) {
                    const int item = rd<int32_t>(kPlayerKeyItem + static_cast<uint32_t>(type) * 4u);
                    return item >= 0 && item < kItemCount && rd<int32_t>(kPlayerItems + static_cast<uint32_t>(item) * 4u) > 0;
                };
                row.state = (special && (haveKey(lock) || haveKey(4))) ? "locked, have key" : "locked, no key";
            }
            else
                row.state = "unlocked";
            if (rd<int32_t>(r + kChestOnMap) == 1)
                row.state += ", seen";
        }
        row.dist = distance(rd<float>(r + kChestX), rd<float>(r + kChestZ));
        rows.push_back(std::move(row));
    }
    const int once = std::clamp(rd<int32_t>(kPickupOnceCount), 0, kPickupMax);
    for (int i = 0; i < once; ++i)
    {
        const uint32_t e = kPickupOnceList + static_cast<uint32_t>(i) * 0x10u;
        const int record = rd<int32_t>(e + 4);
        if (rd<int32_t>(e + 12) != 0 || record < 0 || record >= kPickupMax)
            continue;
        const uint32_t r = kPickups + 4u + static_cast<uint32_t>(record) * 0x18u;
        if (rd<int32_t>(r) != kItemArtCoin || rd<int32_t>(r + 8) != island)
            continue;
        rows.push_back({2, "1 " + itemName(kItemArtCoin), "lying in the world", distance(rd<float>(r + 12), rd<float>(r + 16)), "Shell", ""});
    }
    std::sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) { return a.dist < b.dist; });

    const bool islandOk = island >= 0 && island < 90;
    ImGui::Text("Island %d: %d of %d chests opened. Scrapbook shells: %d of %d here, %d of %d in the whole game.", island, chestsOpen, chestsHere,
                islandOk ? rd<int32_t>(kArtCoinFoundIsland + static_cast<uint32_t>(island) * 4u) : 0,
                islandOk ? rd<int32_t>(kArtCoinTotalIsland + static_cast<uint32_t>(island) * 4u) : 0,
                rd<int32_t>(kArtCoinFound), rd<int32_t>(kArtCoinTotal));
    if (rows.empty())
        ImGui::TextDisabled("Nothing left to find on this island.");
    else if (ImGui::BeginTable("treasure", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit))
    {
        static const char *const kKinds[3] = {"Chest", "Buried chest", "Shell"};
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("What", ImGuiTableColumnFlags_WidthFixed, 200);
        ImGui::TableSetupColumn("Holds", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("State", ImGuiTableColumnFlags_WidthFixed, 190);
        ImGui::TableSetupColumn("Distance", ImGuiTableColumnFlags_WidthFixed, 70);
        ImGui::TableHeadersRow();
        for (const Row &row : rows)
        {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(row.label.empty() ? kKinds[row.kind] : row.label.c_str());
            if (!row.tip.empty() && ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", row.tip.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(row.what.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(row.state.c_str());
            ImGui::TableNextColumn();
            ImGui::Text("%.0f", row.dist);
        }
        ImGui::EndTable();
    }
    ImGui::End();
}

void viewerRows()
{
    const bool loaded = gameLoaded();
    if (g.vvHealth && loaded)
        ImGui::Text("Health  %d / %d", rd<int32_t>(kPlayerHealth), rd<int32_t>(kPlayerMaxHealth));
    if (g.vvGold && loaded)
        ImGui::Text("Gold    %d", rd<int32_t>(kPlayerItems + 4u * kItemGold));
    const uint32_t s = shipPtr();
    if (g.vvShip && s)
        ImGui::Text("Hull    %.0f %.0f %.0f %.0f / %.0f   Sails %.0f / %.0f", rd<float>(s + kShipHull), rd<float>(s + kShipHull + 4),
                    rd<float>(s + kShipHull + 8), rd<float>(s + kShipHull + 12), rd<float>(s + kShipHullMax), rd<float>(s + kShipSail),
                    rd<float>(s + kShipSailMax));
    if (g.vvMeters && loaded)
        ImGui::Text("Wind    %3.0f%%%s   Power attack %3.0f%%%s", rd<float>(kPlayerBoostMeter) * 100.0f, rd<int32_t>(kPlayerBoostActive) ? " (on)" : "",
                    rd<float>(kPlayerPowerMeter) * 100.0f, rd<int32_t>(kPlayerPowerReady) ? " (ready)" : "");
    if (g.vvMeters && loaded)
        ImGui::Text("Sword   %3.0f%% (level %d)", clampUnit(rd<float>(kSwordCharge)) * 100.0f, rd<int32_t>(kSwordLevel));
    if (g.vvShipPos && s)
        ImGui::Text("Ship    %.1f %.1f %.1f", rd<float>(s + kShipPos), rd<float>(s + kShipPos + 4), rd<float>(s + kShipPos + 8));
    if (g.vvCamera)
    {
        ImGui::Text("Cam eye %.1f %.1f %.1f", rd<float>(kCamEye), rd<float>(kCamEye + 4), rd<float>(kCamEye + 8));
        ImGui::Text("Cam at  %.1f %.1f %.1f", rd<float>(kCamAt), rd<float>(kCamAt + 4), rd<float>(kCamAt + 8));
    }
    if (g.vvVsync && g_host)
        ImGui::Text("Vsync   %llu", static_cast<unsigned long long>(g_host->vsync));
    for (const Watch &w : g.watches)
        if (!w.label.empty())
            ImGui::Text("%s  %s", w.label.c_str(), fmtVal(w.type, readVal(w.type, w.addr)).c_str());
}

// The overlay stays on screen with the menu closed (like the value viewer in Ship of Harkinian
// and PaperBoat) when "Floating" is on.
void drawViewerOverlay()
{
    ImGui::SetNextWindowBgAlpha(g.vvOpacity);
    // Top right, clear of the editor windows' default positions.
    ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().DisplaySize.x - 12.0f, g.visible ? 34.0f : 12.0f), ImGuiCond_FirstUseEver, ImVec2(1.0f, 0.0f));
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing |
                                   ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings | (g.visible ? 0 : ImGuiWindowFlags_NoInputs);
    if (ImGui::Begin("##value-overlay", nullptr, flags))
    {
        viewerRows();
        // The window auto-resizes; when its rows get wider, pull it back inside the right edge.
        const ImVec2 p = ImGui::GetWindowPos(), s = ImGui::GetWindowSize();
        const float maxX = ImGui::GetIO().DisplaySize.x - s.x - 12.0f;
        if (maxX > 0.0f && p.x > maxX)
            ImGui::SetWindowPos(ImVec2(maxX, p.y));
    }
    ImGui::End();
}

void drawViewerWindow()
{
    ImGui::SetNextWindowSize(ImVec2(380, 330), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(500, 580), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Value Viewer", &g.winViewer))
    {
        ImGui::End();
        return;
    }
    bool ch = false;
    ch |= ImGui::Checkbox("Floating overlay (stays visible with the menu closed)", &g.vvFloating);
    ImGui::SetNextItemWidth(160);
    ch |= ImGui::SliderFloat("Overlay opacity", &g.vvOpacity, 0.0f, 1.0f, "%.2f");
    ImGui::SeparatorText("Show");
    ch |= ImGui::Checkbox("Health", &g.vvHealth);
    ImGui::SameLine();
    ch |= ImGui::Checkbox("Gold", &g.vvGold);
    ImGui::SameLine();
    ch |= ImGui::Checkbox("Ship health", &g.vvShip);
    ch |= ImGui::Checkbox("Wind boost / power attacks", &g.vvMeters);
    ch |= ImGui::Checkbox("Ship position", &g.vvShipPos);
    ImGui::SameLine();
    ch |= ImGui::Checkbox("Camera", &g.vvCamera);
    ImGui::SameLine();
    ch |= ImGui::Checkbox("Vsync counter", &g.vvVsync);
    ImGui::TextDisabled("Labelled entries of the Memory Watch window are listed too.");
    g.dirty |= ch;
    ImGui::SeparatorText("Values");
    viewerRows();
    ImGui::End();
}

void addWatch(uint32_t addr, int type, const std::string &label)
{
    Watch w;
    w.addr = addr & 0x01FFFFFFu;
    w.type = type;
    w.label = label;
    g.watches.push_back(w);
    g.dirty = true;
}

void drawWatchWindow()
{
    ImGui::SetNextWindowSize(ImVec2(640, 320), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(60, 120), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Memory Watch", &g.winWatch))
    {
        ImGui::End();
        return;
    }
    ImGui::SetNextItemWidth(90);
    ImGui::InputTextWithHint("##addr", "address", g.newWatchAddr, sizeof g.newWatchAddr, ImGuiInputTextFlags_CharsHexadecimal);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(70);
    ImGui::Combo("##type", &g.newWatchType, kTypeNames, kValTypes);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(180);
    ImGui::InputTextWithHint("##label", "label (optional)", g.newWatchLabel, sizeof g.newWatchLabel);
    ImGui::SameLine();
    uint32_t a = 0;
    if (ImGui::Button("Add") && parseAddr(g.newWatchAddr, a) && inRam(a, kTypeSize[g.newWatchType]))
    {
        addWatch(a, g.newWatchType, g.newWatchLabel);
        g.newWatchAddr[0] = g.newWatchLabel[0] = 0;
    }
    helpMarker("Addresses are guest EE addresses in hex (0x00100000 to 0x01FFFFFF). The list is saved in debug_menu.ini.");
    int remove = -1;
    if (ImGui::BeginTable("watches", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Label", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Address");
        ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, 70);
        ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthFixed, 130);
        ImGui::TableSetupColumn("Freeze");
        ImGui::TableSetupColumn("");
        ImGui::TableHeadersRow();
        for (size_t i = 0; i < g.watches.size(); ++i)
        {
            Watch &w = g.watches[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            char lbl[48];
            std::snprintf(lbl, sizeof lbl, "%s", w.label.c_str());
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::InputText("##l", lbl, sizeof lbl))
            {
                w.label = lbl;
                g.dirty = true;
            }
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::Text("%08X", w.addr);
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(64);
            if (ImGui::Combo("##t", &w.type, kTypeNames, kValTypes))
                g.dirty = true;
            ImGui::TableNextColumn();
            // Editing: the field shows the live value until it is focused, then keeps the typed text.
            char val[32];
            std::snprintf(val, sizeof val, "%s", fmtVal(w.type, w.frozen ? w.frozenValue : readVal(w.type, w.addr)).c_str());
            ImGui::SetNextItemWidth(124);
            if (ImGui::InputText("##v", val, sizeof val, ImGuiInputTextFlags_EnterReturnsTrue))
            {
                double nv = 0.0;
                if (parseVal(val, nv))
                {
                    writeVal(w.type, w.addr, nv);
                    w.frozenValue = nv;
                    g.dirty |= w.frozen;
                }
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Type a value and press Enter (decimal, 0x hex, or a float)");
            ImGui::TableNextColumn();
            if (ImGui::Checkbox("##f", &w.frozen))
            {
                w.frozenValue = readVal(w.type, w.addr);
                g.dirty = true;
            }
            ImGui::TableNextColumn();
            if (ImGui::SmallButton("x"))
                remove = static_cast<int>(i);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (remove >= 0)
    {
        g.watches.erase(g.watches.begin() + remove);
        g.dirty = true;
    }
    ImGui::End();
}

// Cheat-engine style search over guest RAM: a first scan (exact value, or "unknown") and then
// filters against the previous scan. This is how new values are found for the watch list.
constexpr uint32_t kScanLo = 0x00100000u;

void scanSnapshot()
{
    g.scanSnap.assign(g_host->rdram, g_host->rdram + g_host->ramSize);
}

void scanFirst(bool exact, double value)
{
    g.scanHits.clear();
    const uint32_t sz = kTypeSize[g.scanType], hi = g_host->ramSize - sz;
    if (exact)
        for (uint32_t a = kScanLo; a <= hi; a += sz)
        {
            const double v = rawVal(g.scanType, g_host->rdram + a);
            if (g.scanType == F32 ? std::fabs(v - value) <= std::max(1e-4, std::fabs(value) * 1e-5) : v == value)
                g.scanHits.push_back(a);
        }
    else
        for (uint32_t a = kScanLo; a <= hi; a += sz)
            g.scanHits.push_back(a);
    scanSnapshot();
    g.scanActive = true;
}

// mode: 0 equal to value, 1 changed, 2 unchanged, 3 increased, 4 decreased
void scanNext(int mode, double value)
{
    std::vector<uint32_t> keep;
    keep.reserve(g.scanHits.size() / 4 + 16);
    for (uint32_t a : g.scanHits)
    {
        const double cur = rawVal(g.scanType, g_host->rdram + a), old = rawVal(g.scanType, g.scanSnap.data() + a);
        bool ok = false;
        switch (mode)
        {
        case 0: ok = g.scanType == F32 ? std::fabs(cur - value) <= std::max(1e-4, std::fabs(value) * 1e-5) : cur == value; break;
        case 1: ok = cur != old; break;
        case 2: ok = cur == old; break;
        case 3: ok = cur > old; break;
        default: ok = cur < old; break;
        }
        if (ok)
            keep.push_back(a);
    }
    g.scanHits.swap(keep);
    scanSnapshot();
}

void drawScanWindow()
{
    ImGui::SetNextWindowSize(ImVec2(520, 420), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(120, 160), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Memory Scanner", &g.winScan))
    {
        ImGui::End();
        return;
    }
    if (!g_host || !g_host->rdram)
    {
        ImGui::End();
        return;
    }
    ImGui::BeginDisabled(g.scanActive);
    ImGui::SetNextItemWidth(80);
    ImGui::Combo("Type", &g.scanType, kTypeNames, kValTypes);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::SetNextItemWidth(140);
    ImGui::InputTextWithHint("Value", "value", g.scanValue, sizeof g.scanValue);
    double value = 0.0;
    const bool haveValue = parseVal(g.scanValue, value);
    if (!g.scanActive)
    {
        ImGui::BeginDisabled(!haveValue);
        if (ImGui::Button("First scan: equal to value"))
            scanFirst(true, value);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("First scan: unknown value"))
            scanFirst(false, 0.0);
        ImGui::TextWrapped("Search guest memory for a value, change it in the game, then narrow the list down with the next scans. "
                           "Add what is left to the Memory Watch window to edit or freeze it.");
    }
    else
    {
        ImGui::BeginDisabled(!haveValue);
        if (ImGui::Button("Equal to value"))
            scanNext(0, value);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Changed"))
            scanNext(1, 0);
        ImGui::SameLine();
        if (ImGui::Button("Unchanged"))
            scanNext(2, 0);
        ImGui::SameLine();
        if (ImGui::Button("Increased"))
            scanNext(3, 0);
        ImGui::SameLine();
        if (ImGui::Button("Decreased"))
            scanNext(4, 0);
        ImGui::SameLine();
        if (ImGui::Button("New scan"))
        {
            g.scanActive = false;
            g.scanHits.clear();
            g.scanHits.shrink_to_fit();
            g.scanSnap.clear();
            g.scanSnap.shrink_to_fit();
        }
        ImGui::Text("%zu address(es)%s", g.scanHits.size(), g.scanHits.size() > 500 ? ", showing the first 500" : "");
        if (ImGui::BeginTable("hits", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit))
        {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("Address");
            ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthFixed, 130);
            ImGui::TableSetupColumn("Previous", ImGuiTableColumnFlags_WidthFixed, 130);
            ImGui::TableSetupColumn("");
            ImGui::TableHeadersRow();
            const size_t n = std::min<size_t>(g.scanHits.size(), 500);
            for (size_t i = 0; i < n; ++i)
            {
                const uint32_t a = g.scanHits[i];
                ImGui::PushID(static_cast<int>(i));
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::Text("%08X", a);
                ImGui::TableNextColumn();
                ImGui::Text("%s", fmtVal(g.scanType, rawVal(g.scanType, g_host->rdram + a)).c_str());
                ImGui::TableNextColumn();
                ImGui::TextDisabled("%s", fmtVal(g.scanType, rawVal(g.scanType, g.scanSnap.data() + a)).c_str());
                ImGui::TableNextColumn();
                if (ImGui::SmallButton("Watch"))
                {
                    addWatch(a, g.scanType, "");
                    g.winWatch = true;
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
    }
    ImGui::End();
}

void drawHexWindow()
{
    ImGui::SetNextWindowSize(ImVec2(620, 380), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(180, 200), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Hex View", &g.winHex))
    {
        ImGui::End();
        return;
    }
    ImGui::SetNextItemWidth(100);
    if (ImGui::InputText("Address", g.hexAddr, sizeof g.hexAddr, ImGuiInputTextFlags_CharsHexadecimal | ImGuiInputTextFlags_EnterReturnsTrue))
        parseAddr(g.hexAddr, g.hexBase);
    ImGui::SameLine();
    if (ImGui::Button("Go"))
        parseAddr(g.hexAddr, g.hexBase);
    ImGui::SameLine();
    if (ImGui::Button("-0x100"))
        g.hexBase = g.hexBase >= 0x100 ? g.hexBase - 0x100 : 0;
    ImGui::SameLine();
    if (ImGui::Button("+0x100"))
        g.hexBase += 0x100;
    ImGui::SameLine();
    if (ImGui::Button("Player"))
        g.hexBase = kPlayer;
    ImGui::SameLine();
    if (ImGui::Button("Ship") && shipPtr())
        g.hexBase = shipPtr();
    g.hexBase &= 0x01FFFFF0u;
    if (ImGui::BeginChild("hex", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar))
    {
        for (uint32_t row = 0; row < 32; ++row)
        {
            const uint32_t a = g.hexBase + row * 16;
            if (!inRam(a, 16))
                break;
            char line[128];
            int n = std::snprintf(line, sizeof line, "%08X  ", a);
            for (uint32_t i = 0; i < 16; ++i)
                n += std::snprintf(line + n, sizeof line - static_cast<size_t>(n), "%02X%s", g_host->rdram[a + i], i == 7 ? "  " : " ");
            n += std::snprintf(line + n, sizeof line - static_cast<size_t>(n), " ");
            for (uint32_t i = 0; i < 16; ++i)
            {
                const uint8_t c = g_host->rdram[a + i];
                line[n++] = (c >= 32 && c < 127) ? static_cast<char>(c) : '.';
            }
            line[n] = 0;
            ImGui::TextUnformatted(line);
        }
    }
    ImGui::EndChild();
    ImGui::End();
}

// View and change which keys and controller buttons drive each PS2 pad input. Click a binding,
// then press the new key or button. The table is the runtime's (ps2_pad.cpp); changes apply at
// once and are written to controls.ini.
// What each pad input does in the game, on land and at sea, in the order of the runtime's binding
// table (ps2_pad.cpp). From the controller tables of the player walkthrough; L3 is not listed there.
const char *const kGameActions[24][2] = {
    {"Move Kat", "Steer the ship"}, {"Move Kat", "Steer the ship"}, {"Move Kat", "Steer the ship"}, {"Move Kat", "Steer the ship"},
    {"Swing sword", "Fire cannons"},
    {"Jump (twice: jump-roll)", "Wind boost"},
    {"Sword power attack", "Ship power attack"},
    {"Use selected item", "Use selected item"},
    {"Block", "Wind boost"},
    {"Cycle items", "Cycle items"},
    {"Open, dig, talk, board", "Dock, world map"}, // "special action", when the orb shows
    {"Cycle items", "Cycle items"},
    {"-", "-"},
    {"Centre camera", "Centre camera"},
    {"Pause, options", "Pause, options"},
    {"Map, captain's log", "Map, captain's log"},
    {"Camera", "Camera"}, {"Camera", "Camera"}, {"Camera", "Camera"}, {"Camera", "Camera"},
    {"Move Kat", "Steer the ship"}, {"Move Kat", "Steer the ship"}, {"Move Kat", "Steer the ship"}, {"Move Kat", "Steer the ship"}};

void drawControlsWindow()
{
    ImGui::SetNextWindowSize(ImVec2(940, 620), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(170, 60), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Controls", &g.winControls))
    {
        if (!g.winControls)
            g.captureAction = -1;
        ImGui::End();
        return;
    }
    const bool capturing = g.captureAction >= 0;
    bool changed = false;
    if (capturing)
    {
        // The click that started the capture is still in this frame's queue: wait one frame.
        if (g.frame > g.captureFrame + 1)
        {
            if (g.captureSlot < 2)
            {
                for (int k = GetKeyPressed(); k != 0; k = GetKeyPressed())
                {
                    if (k == KEY_F1 || k == KEY_F8 || k == KEY_F9)
                        continue; // menu, save state, load state
                    ps2xPadSetKey(g.captureAction, g.captureSlot, k);
                    g.captureAction = -1;
                    changed = true;
                    break;
                }
            }
            else
            {
                for (int gp = 0; gp < 4 && g.captureAction >= 0; ++gp)
                {
                    if (!IsGamepadAvailable(gp))
                        continue;
                    for (int b = GAMEPAD_BUTTON_LEFT_FACE_UP; b <= GAMEPAD_BUTTON_RIGHT_THUMB; ++b)
                        if (IsGamepadButtonPressed(gp, b))
                        {
                            ps2xPadSetButton(g.captureAction, b);
                            g.captureAction = -1;
                            changed = true;
                            break;
                        }
                }
            }
        }
        if (g.captureAction >= 0)
        {
            ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.4f, 1.0f), "Press a %s for \"%s\"...", g.captureSlot < 2 ? "key" : "controller button",
                               ps2xPadActionName(g.captureAction));
            ImGui::SameLine();
            if (ImGui::SmallButton("Cancel"))
                g.captureAction = -1;
        }
    }
    if (g.captureAction < 0)
        ImGui::TextWrapped("Click a binding, then press the new key or controller button. \"x\" removes a binding. F1, F8 and F9 are reserved.");

    int padCount = 0;
    std::string padNames;
    for (int gp = 0; gp < 4; ++gp)
        if (IsGamepadAvailable(gp))
        {
            ++padCount;
            const char *n = GetGamepadName(gp);
            padNames += std::string(padNames.empty() ? "" : ", ") + (n ? n : "controller");
        }
    if (padCount)
        ImGui::TextDisabled("Controller: %s", padNames.c_str());
    else
        ImGui::TextDisabled("No controller connected. Controller buttons can be rebound once one is plugged in.");

    // Camera = right stick. The inversion is applied to the controller stick and to the keys bound
    // to the right stick rows below.
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Camera (right stick):");
    for (int axis = 0; axis < 2; ++axis)
    {
        bool inv = ps2xPadGetInvertRightStick(axis);
        ImGui::SameLine();
        if (ImGui::Checkbox(axis == 0 ? "Invert X axis" : "Invert Y axis", &inv))
        {
            ps2xPadSetInvertRightStick(axis, inv);
            changed = true;
        }
    }

    const int actions = ps2xPadActionCount(), buttonActions = ps2xPadButtonActionCount();
    if (ImGui::BeginTable("bindings", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit,
                          ImVec2(0, -ImGui::GetFrameHeightWithSpacing() - 4)))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("PS2 input", ImGuiTableColumnFlags_WidthFixed, 124);
        ImGui::TableSetupColumn("On land", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("At sea", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Key 1", ImGuiTableColumnFlags_WidthFixed, 138);
        ImGui::TableSetupColumn("Key 2", ImGuiTableColumnFlags_WidthFixed, 138);
        ImGui::TableSetupColumn("Controller", ImGuiTableColumnFlags_WidthFixed, 196);
        ImGui::TableHeadersRow();
        for (int a = 0; a < actions; ++a)
        {
            ImGui::PushID(a);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::Text("%s", ps2xPadActionName(a));
            for (int mode = 0; mode < 2; ++mode)
            {
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::TextDisabled("%s", a < 24 ? kGameActions[a][mode] : "");
            }
            for (int slot = 0; slot < 3; ++slot)
            {
                ImGui::TableNextColumn();
                ImGui::PushID(slot);
                if (slot == 2 && a >= buttonActions)
                {
                    ImGui::TextDisabled("controller stick");
                    ImGui::PopID();
                    continue;
                }
                const bool mine = g.captureAction == a && g.captureSlot == slot;
                const int cur = slot < 2 ? ps2xPadGetKey(a, slot) : ps2xPadGetButton(a);
                const std::string name = mine ? std::string("...") : (slot < 2 ? bkcontrols::keyName(cur) : bkcontrols::buttonName(cur));
                const float w = (slot < 2 ? 104.0f : 162.0f);
                ImGui::BeginDisabled(slot == 2 && padCount == 0);
                if (ImGui::Button(name.c_str(), ImVec2(w, 0)))
                {
                    g.captureAction = mine ? -1 : a;
                    g.captureSlot = slot;
                    g.captureFrame = g.frame;
                    while (GetKeyPressed() != 0) {} // drop keys typed before the click
                }
                ImGui::EndDisabled();
                ImGui::SameLine(0, 4);
                if (ImGui::SmallButton("x") && cur != 0)
                {
                    if (slot < 2)
                        ps2xPadSetKey(a, slot, 0);
                    else
                        ps2xPadSetButton(a, 0);
                    changed = true;
                }
                ImGui::PopID();
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (ImGui::Button("Reset to defaults"))
    {
        ps2xPadResetBindings();
        g.captureAction = -1;
        changed = true;
    }
    ImGui::SameLine();
    ImGui::TextDisabled("Saved in %s", bkcontrols::path().c_str());
    if (changed)
        bkcontrols::save();
    ImGui::End();
}

void drawAboutWindow()
{
    ImGui::SetNextWindowSize(ImVec2(460, 0), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("About the debug menu", &g.winAbout, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::TextWrapped("F1 shows or hides this menu. Cheats, frozen watches and the floating value overlay keep working while it is hidden.");
        ImGui::TextWrapped("While a text field has the keyboard, key presses do not reach the game pad.");
        ImGui::TextWrapped("The editors write into the running game's memory. They can put the game into states it never reaches by "
                           "itself; save first (F8) if you care about the session.");
        ImGui::Separator();
        ImGui::TextDisabled("Settings: %s", settingsPath().c_str());
        ImGui::TextDisabled("Game data: SLUS_203.65 NTSC-U v1.00 (docs/debug-menu.md)");
    }
    ImGui::End();
}

void drawMenuBar()
{
    if (!ImGui::BeginMainMenuBar())
        return;
    if (ImGui::BeginMenu("Game"))
    {
        if (ImGui::MenuItem("Save state", "F8") && g_host->saveState)
            g_host->saveState();
        if (ImGui::MenuItem("Load state", "F9") && g_host->loadState)
            g_host->loadState();
        ImGui::Separator();
        if (ImGui::MenuItem("Hide menu", "F1"))
            g.visible = false;
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Cheats"))
    {
        g.dirty |= ImGui::MenuItem("Infinite health", nullptr, &g.infHealth);
        g.dirty |= ImGui::MenuItem("Infinite ship health", nullptr, &g.infShip);
        ImGui::Separator();
        g.dirty |= ImGui::MenuItem("Infinite wind boost", nullptr, &g.infWind);
        g.dirty |= ImGui::MenuItem("Ship power attack always ready", nullptr, &g.infShipPower);
        shipPowerSlider(true);
        swordPowerControls(true);
        g.dirty |= ImGui::MenuItem("No cannon reload", nullptr, &g.noCannonReload);
        g.dirty |= ImGui::MenuItem("No item recharge time", nullptr, &g.noItemRecharge);
        ImGui::Separator();
        g.dirty |= ImGui::MenuItem("Map: show unopened chests", nullptr, &g.mapChests);
        g.dirty |= ImGui::MenuItem("Map: show buried chests", nullptr, &g.mapBuried);
        g.dirty |= ImGui::MenuItem("Map: show scrapbook shells", nullptr, &g.mapArtCoins);
        ImGui::Separator();
        ImGui::SetNextItemWidth(160.0f);
        g.dirty |= ImGui::SliderFloat("Buried chest reveal distance", &g.buriedRevealDist,
                                      kBuriedChestRevealMin, kBuriedChestRevealMax, "%.1f", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("How near Kat must be to a buried chest before the dig orb shows.\n"
                              "2.0 is the game as shipped (Ctrl+click to type a value).\n"
                              "Large values: inside the radius digging comes before opening chests,\n"
                              "talking to quest-givers or the smuggler, and teleporters; there is\n"
                              "no wall or height check, so chests can be dug through gates or from ledges.");
        ImGui::SameLine();
        if (ImGui::SmallButton("Reset##buried"))
        {
            g.buriedRevealDist = kBuriedChestRevealVanilla;
            g.dirty = true;
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Unlock all islands on the sea chart", nullptr, false, gameLoaded()))
            unlockAllIslands();
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Gameplay"))
    {
        g.dirty |= ImGui::MenuItem("Ain't No Mountain High Enough", nullptr, &g.noHillSlide);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Kat no longer slides back down hillsides that are too steep,\n"
                              "so she can walk up any slope. Off is the game as shipped.");
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Minimap"))
    {
        bkminimap::menu();
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Frame rate"))
    {
        // Applied by the game thread at its next frame; safe to switch while playing.
        ImGui::TextDisabled("F6 switches between 30 and the last other choice while playing");
        static const int kRates[] = {30, 60, 90, 120, 144, 240, 0};
        for (int r : kRates)
        {
            char label[64];
            if (r == 30)
                std::snprintf(label, sizeof(label), "30 frames per second (original)");
            else if (r == 0)
                std::snprintf(label, sizeof(label), "Unlimited (experimental)");
            else
                std::snprintf(label, sizeof(label), "%d frames per second (experimental)", r);
            if (ImGui::MenuItem(label, nullptr, g.frameRate == r) && g.frameRate != r)
            {
                g.frameRate = r;
                if (r != 30)
                    g.fastRate = r;
                g.dirty = true;
            }
        }
        ImGui::Separator();
        ImGui::BeginDisabled(g.frameRate == 30);
        g.dirty |= ImGui::MenuItem("Above 30: queue a whole frame ahead (smoother)", nullptr, &g.fpsQueueAhead);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Removes the last slow frames at 60. Less tested: a deeper queue once showed\nsingle frames drawn from a wrong view.");
        ImGui::Separator();
        if (ImGui::BeginMenu("Emulated CPU speed"))
        {
            static const int kSteps[] = {0, 100, 150, 200, 300, 400, 500, 750, 1000};
            for (int pct : kSteps)
            {
                char label[64];
                if (pct == 0)
                    std::snprintf(label, sizeof(label), "Automatic (100%% at 30, 200%% at 60, 400%% at 120, ...)");
                else
                    std::snprintf(label, sizeof(label), pct == 100 ? "100%% (a real PS2)" : "%d%%", pct);
                if (ImGui::MenuItem(label, nullptr, g.cpuPercent == pct) && g.cpuPercent != pct)
                {
                    g.cpuPercent = pct;
                    g.dirty = true;
                }
            }
            ImGui::Separator();
            ImGui::TextDisabled("Game code is charged less emulated time, so it hands");
            ImGui::TextDisabled("its work to VU1 sooner and misses fewer frames above 30.");
            ImGui::TextDisabled("Uses more of one processor core.");
            ImGui::EndMenu();
        }
        ImGui::Separator();
        ImGui::TextDisabled("Above 30 the water reflection is one frame late.");
        ImGui::TextDisabled("Use the Metal renderer; OpenGL reaches about 54.");
        ImGui::TextDisabled("Above 60 the window follows the display's refresh rate.");
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Editors"))
    {
        g.dirty |= ImGui::MenuItem("Player & Inventory", nullptr, &g.winPlayer);
        g.dirty |= ImGui::MenuItem("Ship", nullptr, &g.winShip);
        g.dirty |= ImGui::MenuItem("Treasure", nullptr, &g.winTreasure);
        g.dirty |= ImGui::MenuItem("Islands", nullptr, &g.winIslands);
        g.dirty |= ImGui::MenuItem("Value Viewer", nullptr, &g.winViewer);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Controls"))
    {
        g.dirty |= ImGui::MenuItem("Keyboard & controller bindings", nullptr, &g.winControls);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Memory"))
    {
        g.dirty |= ImGui::MenuItem("Watch", nullptr, &g.winWatch);
        g.dirty |= ImGui::MenuItem("Scanner", nullptr, &g.winScan);
        g.dirty |= ImGui::MenuItem("Hex View", nullptr, &g.winHex);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Help"))
    {
        ImGui::MenuItem("About", nullptr, &g.winAbout);
        ImGui::EndMenu();
    }
    ImGui::SameLine(ImGui::GetWindowWidth() - 330);
    ImGui::TextDisabled("%s | %.0f fps | F1 hides", gameLoaded() ? "game loaded" : "no game loaded", ImGui::GetIO().Framerate);
    ImGui::EndMainMenuBar();
}
} // namespace

namespace bkdebug
{
bool enabled()
{
    const char *e = std::getenv("BLACKKAT_DEBUG_MENU");
    return !(e && e[0] == '0');
}

void init()
{
    if (g.initialized)
        return;
    rlImGuiSetup(true);
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr; // window layout is not persisted; the settings are in debug_menu.ini
#if defined(__APPLE__)
    // A proportional system font reads better than the built-in bitmap font on a Retina display.
    std::error_code ec;
    if (const char *font = "/System/Library/Fonts/Supplemental/Arial.ttf"; fs::is_regular_file(font, ec))
        io.FontDefault = io.Fonts->AddFontFromFileTTF(font, 15.0f);
#endif
    ImGui::GetStyle().WindowRounding = 6.0f;
    ImGui::GetStyle().FrameRounding = 3.0f;
    ImGui::GetStyle().Colors[ImGuiCol_WindowBg].w = 1.0f; // opaque: text over a bright game picture is hard to read
    ImGui::GetStyle().Colors[ImGuiCol_PopupBg].w = 1.0f;
    loadSettings();
    // BLACKKAT_60FPS=1 / =0 and BLACKKAT_FPS=<n>|unlimited win over the saved choice for this run.
    if (const char *e = std::getenv("BLACKKAT_60FPS"); e && (e[0] == '1' || e[0] == '0'))
        g.frameRate = (e[0] == '1') ? 60 : 30;
    if (const char *e = std::getenv("BLACKKAT_FPS"); e && e[0])
        g.frameRate = (e[0] == 'u' || e[0] == 'U' || e[0] == 'm' || e[0] == 'M') ? 0 : cleanRate(std::atoi(e));
    if (g.frameRate != 30)
        g.fastRate = g.frameRate;
    // BLACKKAT_NO_HILL_SLIDE=1 / =0 wins over the saved Gameplay switch for this run (tests).
    if (const char *e = std::getenv("BLACKKAT_NO_HILL_SLIDE"); e && (e[0] == '1' || e[0] == '0'))
        g.noHillSlide = e[0] == '1';
    g_noHillSlide.store(g.noHillSlide, std::memory_order_relaxed);
    // BLACKKAT_BURIED_REVEAL=<distance> wins over the saved Cheats slider for this run (tests).
    if (const char *e = std::getenv("BLACKKAT_BURIED_REVEAL"); e && e[0])
        g.buriedRevealDist = cleanRevealDist(e);
    g_buriedRevealDist.store(g.buriedRevealDist, std::memory_order_relaxed);
    g_frameRate.store(g.frameRate, std::memory_order_relaxed);
    g_fpsQueueAhead.store(g.fpsQueueAhead, std::memory_order_relaxed);
    g_cpuPercent.store(g.cpuPercent, std::memory_order_relaxed);
    // BLACKKAT_DEBUG_MENU=open: start with the menu showing (it is hidden until F1 otherwise).
    if (const char *e = std::getenv("BLACKKAT_DEBUG_MENU"); e && std::strcmp(e, "open") == 0)
        g.visible = true;
    // BLACKKAT_DEBUG_SHOT=<png>[@frame]: save the window (game picture + menu) once, for tests.
    if (const char *e = std::getenv("BLACKKAT_DEBUG_SHOT"); e && e[0])
    {
        g.shotPath = e;
        g.shotFrame = 600;
        if (const size_t at = g.shotPath.rfind('@'); at != std::string::npos)
        {
            g.shotFrame = static_cast<uint64_t>(std::max(1, std::atoi(g.shotPath.c_str() + at + 1)));
            g.shotPath.resize(at);
        }
    }
    g.initialized = true;
}

void draw(const Host &host)
{
    if (!g.initialized)
        return;
    g_host = &host;
    ++g.frame;
    // Edge of the key state (like F6 below): also works for keys sent by a test script.
    static bool s_f1Held = false;
    const bool f1Down = IsKeyDown(KEY_F1);
    if (f1Down && !s_f1Held)
        g.visible = !g.visible;
    s_f1Held = f1Down;
    // F6: 30 <-> 60 frames per second, for comparing while playing (edge of the key state, like F8/F9 in the runtime).
    static bool s_f6Held = false;
    const bool f6Down = IsKeyDown(KEY_F6);
    if (f6Down && !s_f6Held)
    {
        g.frameRate = (g.frameRate == 30) ? g.fastRate : 30;
        g.dirty = true;
    }
    s_f6Held = f6Down;
    applyCheats();
    g_mapChests.store(g.mapChests, std::memory_order_relaxed);
    g_mapBuried.store(g.mapBuried, std::memory_order_relaxed);
    g_mapArtCoins.store(g.mapArtCoins, std::memory_order_relaxed);
    g_noHillSlide.store(g.noHillSlide, std::memory_order_relaxed);
    g_buriedRevealDist.store(g.buriedRevealDist, std::memory_order_relaxed);
    g_frameRate.store(g.frameRate, std::memory_order_relaxed);
    g_fpsQueueAhead.store(g.fpsQueueAhead, std::memory_order_relaxed);
    g_cpuPercent.store(g.cpuPercent, std::memory_order_relaxed);

    const bool overlay = g.vvFloating || bkminimap::active();
    g.capturesKeyboard = false;
    if (!g.shotPath.empty() && g.frame == g.shotFrame && ps2xUiOnMetal())
        ps2x_metal_ui_capture_next(); // BLACKKAT_DEBUG_SHOT with the interface on Metal: keep this frame's pixels
    if (g.visible || overlay)
    {
        rlImGuiBegin();
        if (g.visible)
        {
            drawMenuBar();
            if (g.winPlayer) drawPlayerWindow();
            if (g.winShip) drawShipWindow();
            if (g.winTreasure) drawTreasureWindow();
            if (g.winIslands) drawIslandsWindow();
            if (g.winViewer) drawViewerWindow();
            if (g.winWatch) drawWatchWindow();
            if (g.winScan) drawScanWindow();
            if (g.winHex) drawHexWindow();
            if (g.winControls) drawControlsWindow();
            else g.captureAction = -1;
            if (g.winAbout) drawAboutWindow();
            // While a binding waits for its key, that key must not also reach the game.
            g.capturesKeyboard = ImGui::GetIO().WantTextInput || g.captureAction >= 0;
        }
        if (g.vvFloating)
            drawViewerOverlay();
        bkminimap::draw(host.rdram, host.ramSize, g.visible);
        ps2xUiEnd();
        // Something was drawn through OpenGL: the window picture must come that way too (Metal window).
        if (const ImDrawData *dd = ImGui::GetDrawData(); dd && dd->TotalVtxCount > 0)
            ps2x_window_overlay(1);
    }
    if (g.dirty && (g.frame % 120) == 0) // at most one write every couple of seconds
    {
        saveSettings();
        g.dirty = false;
    }
    if (!g.shotPath.empty() && g.frame == g.shotFrame && ps2xUiOnMetal())
    {
        // The interface layer alone (the game picture is a separate layer below it): the menu over black.
        const unsigned char *px = nullptr;
        int w = 0, h = 0;
        if (ps2x_metal_ui_captured(&px, &w, &h) && w > 0 && h > 0)
        {
            Image img{const_cast<unsigned char *>(px), w, h, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
            const bool ok = ExportImage(img, g.shotPath.c_str());
            std::fprintf(stderr, "[debugmenu] screenshot %s %dx%d %s (interface layer)\n", g.shotPath.c_str(), w, h, ok ? "ok" : "FAILED");
        }
        else
            std::fprintf(stderr, "[debugmenu] screenshot: the menu was not on screen in that frame\n");
    }
    else if (!g.shotPath.empty() && g.frame == g.shotFrame)
    {
        rlDrawRenderBatchActive();
        const int w = GetRenderWidth(), h = GetRenderHeight();
        if (unsigned char *px = rlReadScreenPixels(w, h))
        {
            Image img{px, w, h, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
            const bool ok = ExportImage(img, g.shotPath.c_str());
            std::fprintf(stderr, "[debugmenu] screenshot %s %dx%d %s\n", g.shotPath.c_str(), w, h, ok ? "ok" : "FAILED");
            RL_FREE(px);
        }
    }
    g_host = nullptr;
}

void shutdown()
{
    if (!g.initialized)
        return;
    if (g.dirty)
        saveSettings();
    rlImGuiShutdown();
    g.initialized = false;
}

bool wantsKeyboard()
{
    return g.initialized && g.visible && g.capturesKeyboard;
}

FrameRate frameRate()
{
    return {g_frameRate.load(std::memory_order_relaxed), g_fpsQueueAhead.load(std::memory_order_relaxed), g_cpuPercent.load(std::memory_order_relaxed)};
}

Gameplay gameplay()
{
    return {g_noHillSlide.load(std::memory_order_relaxed), g_buriedRevealDist.load(std::memory_order_relaxed)};
}

MapReveal mapReveal()
{
    return {g_mapChests.load(std::memory_order_relaxed), g_mapBuried.load(std::memory_order_relaxed), g_mapArtCoins.load(std::memory_order_relaxed)};
}
}
