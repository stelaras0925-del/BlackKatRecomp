// SPDX-License-Identifier: GPL-3.0-only
//
// Minimap (see minimap.h). Everything it shows is read from guest memory each frame; nothing in the
// game's memory is changed. The island picture is the game's own pause-map background, read from the
// player's disc image at run time (never shipped with the port).
//
// Game addresses (SLUS_203.65 v1.00):
//   0x00349490  Kat's object. Her mover is at +0x10; position x, y, z at +0x14 / +0x18 / +0x1C
//               (FUN_0021d0f8 returns the mover, FUN_001ad778 reads +0x14..). +0x68 points to her world
//               matrix (4x4 floats, 16-byte rows); row 2 (+0x20 x, +0x28 z) is the way she faces (the
//               camera looks along it; FUN_001ad778, script command FACE_HEADING_RADIANS, steps along it).
//   0x00411CB8  s32, 1 while Kat is on foot (FUN_00222a48: the map then marks Kat, otherwise the ship).
//   0x00411CE0  player status: +0x14 island, +0x1C8 has a ship, +0x4F4 ship object (position at +0x1C).
//   0x0044D948  map database: island record at +0x218 + island * 0x144; +0x04 internal name
//               ("Map_Pirate_A"), +0x50 size in 1/128 of 1000 world units (FUN_00225e88: size = v * 1000 / 128).
//   0x004133A0  pause / map screen, +0x00 open.
//   0x0041104C  s32, 1 while the game is paused: the Start menu ("Paused - Game Options") or the map
//               (found by comparing save states; read by some 20 game functions).
//   0x0030CD58 / 0x0030CD68  camera eye / look-at.
//   World to map (FUN_00228a40): the island square [0, size] x [0, size] fills the 514 x 336 rectangle
//   at (63, 56) of the 640 x 448 picture "<name>.raw" in FILES.VIV (+x right, +z up); the .raw files are
//   u16 width, u16 height, then RGB24 (FUN_00226678 "Loading map background %s", FUN_00154440).

#include "minimap.h"

#include "launcher.h" // configPath(): minimap.ini lives next to config.ini

#include "imgui.h"
#include "rlImGui.h" // ps2_ui.h's ps2xUiEnd() falls back to rlImGuiEnd()
#include "ps2_ui.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace
{
constexpr uint32_t kKat = 0x00349490u;
constexpr uint32_t kKatPos = kKat + 0x14u;
constexpr uint32_t kKatMatrixPtr = kKat + 0x68u;
constexpr uint32_t kOnFoot = 0x00411CB8u;
constexpr uint32_t kPlayer = 0x00411CE0u;
constexpr uint32_t kPlayerIsland = kPlayer + 0x14u;
constexpr uint32_t kPlayerMaxHealth = kPlayer + 0x08u;
constexpr uint32_t kPlayerHasShip = kPlayer + 0x1C8u;
constexpr uint32_t kPlayerShipPtr = kPlayer + 0x4F4u;
constexpr uint32_t kShipPos = 0x1Cu;
constexpr uint32_t kMapDb = 0x0044D948u, kMapRec = 0x218u, kMapRecSize = 0x144u, kMapRecName = 0x04u, kMapRecSize128 = 0x50u;
constexpr int kIslandMax = 64;
constexpr uint32_t kPauseScreen = 0x004133A0u;
constexpr uint32_t kPaused = 0x0041104Cu;
constexpr uint32_t kCamEye = 0x0030CD58u, kCamAt = 0x0030CD68u;
constexpr uint32_t kItemTable = 0x00454D48u, kItemSize = 0x88u, kItemName = 0x04u;
constexpr int kItemGold = 23;
// Treasure (as in map_reveal.cpp / the Treasure window).
constexpr uint32_t kChests = 0x0043AF38u, kChestSize = 0xB0u;
constexpr int kChestMax = 0x140;
constexpr uint32_t kPickups = 0x00434760u, kPickupOnceCount = kPickups + 0x3664u, kPickupOnceList = kPickups + 0x3EE0u;
constexpr int kPickupMax = 0x244, kItemArtCoin = 24;
// The island inside the map picture (FUN_00228a40).
constexpr int kPicW = 640, kPicH = 448, kIsleX = 63, kIsleY = 56, kIsleW = 514, kIsleH = 336;

enum Mode { kNorthUp = 0, kKatUp = 1, kCameraUp = 2 };

struct Settings
{
    bool enabled = false;
    int mode = kNorthUp;
    float size = 0.28f;    // diameter, fraction of the window height
    float zoom = 250.0f;   // world units across the minimap
    float opacity = 0.9f;
    bool picture = true;   // the island picture from the disc
    bool treasure = false; // unopened chests and shells
} s;
bool s_loaded = false;

// ---- guest memory ---------------------------------------------------------------------------
const uint8_t *g_ram = nullptr;
uint32_t g_ramSize = 0;

template <typename T>
T rd(uint32_t a)
{
    T v{};
    a &= 0x01FFFFFFu;
    if (g_ram && a >= 0x00080000u && a + sizeof(T) <= g_ramSize)
        std::memcpy(&v, g_ram + a, sizeof(T));
    return v;
}
std::string rdStr(uint32_t a, size_t max)
{
    std::string out;
    for (size_t i = 0; i < max; ++i)
    {
        const char c = rd<char>(a + static_cast<uint32_t>(i));
        if (!c)
            break;
        out += c;
    }
    return out;
}
bool gameLoaded()
{
    std::string gold = rdStr(kItemTable + kItemGold * kItemSize + kItemName, 32);
    if (gold != "Gold Doubloons")
        return false;
    const int32_t containers = rd<int32_t>(kPlayer);
    return containers >= 1 && containers <= 7 && rd<int32_t>(kPlayerMaxHealth) > 0;
}
bool finite(float v) { return std::isfinite(v) && std::fabs(v) < 1.0e6f; }

// ---- settings -------------------------------------------------------------------------------
std::string iniPath() { return (fs::path(bklaunch::configPath()).parent_path() / "minimap.ini").string(); }

void loadSettings()
{
    s_loaded = true;
    std::ifstream in(iniPath());
    std::string line;
    while (std::getline(in, line))
    {
        const size_t eq = line.find('=');
        if (eq == std::string::npos)
            continue;
        const std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        const float f = std::strtof(v.c_str(), nullptr);
        if (k == "enabled") s.enabled = f != 0.0f;
        else if (k == "mode") s.mode = std::clamp(static_cast<int>(f), 0, 2);
        else if (k == "size") s.size = std::clamp(f, 0.12f, 0.5f);
        else if (k == "zoom") s.zoom = std::clamp(f, 40.0f, 1200.0f);
        else if (k == "opacity") s.opacity = std::clamp(f, 0.2f, 1.0f);
        else if (k == "picture") s.picture = f != 0.0f;
        else if (k == "treasure") s.treasure = f != 0.0f;
    }
    // For one run (tests): BLACKKAT_MINIMAP=1|0, BLACKKAT_MINIMAP_MODE=0|1|2.
    if (const char *e = std::getenv("BLACKKAT_MINIMAP"); e && (e[0] == '0' || e[0] == '1'))
        s.enabled = e[0] == '1';
    if (const char *e = std::getenv("BLACKKAT_MINIMAP_MODE"); e && e[0] >= '0' && e[0] <= '2')
        s.mode = e[0] - '0';
}

void saveSettings()
{
    std::error_code ec;
    fs::create_directories(fs::path(iniPath()).parent_path(), ec);
    std::ofstream out(iniPath(), std::ios::trunc);
    out << "enabled=" << (s.enabled ? 1 : 0) << "\nmode=" << s.mode << "\nsize=" << s.size << "\nzoom=" << s.zoom
        << "\nopacity=" << s.opacity << "\npicture=" << (s.picture ? 1 : 0) << "\ntreasure=" << (s.treasure ? 1 : 0) << "\n";
}

void ensureLoaded()
{
    if (!s_loaded)
        loadSettings();
}

// ---- island pictures from the disc ------------------------------------------------------------
// FILES.VIV on the disc image is an EA "BIGF" archive: "BIGF", u32 LE archive size, u32 BE count,
// u32 BE header size, then per file: u32 BE offset, u32 BE size, name, NUL.
struct Viv
{
    bool tried = false;
    std::string status = "not read yet";
    std::string iso;
    uint64_t base = 0; // byte offset of FILES.VIV in the image
    std::map<std::string, std::pair<uint32_t, uint32_t>> files; // lower-case name -> offset, size
} g_viv;

std::string lower(std::string v)
{
    for (char &c : v)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return v;
}

uint32_t be32(const uint8_t *p) { return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3]; }
uint32_t le32(const uint8_t *p) { return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24); }

bool readAt(std::ifstream &f, uint64_t off, void *dst, size_t n)
{
    f.seekg(static_cast<std::streamoff>(off));
    f.read(static_cast<char *>(dst), static_cast<std::streamsize>(n));
    return static_cast<size_t>(f.gcount()) == n;
}

void openViv()
{
    if (g_viv.tried)
        return;
    g_viv.tried = true;
    const char *iso = std::getenv("BLACKKAT_ISO"); // the launcher sets it; or give it for a classic run
    if (!iso || !iso[0])
    {
        g_viv.status = "no disc image (BLACKKAT_ISO not set)";
        return;
    }
    g_viv.iso = iso;
    std::ifstream f(iso, std::ios::binary);
    if (!f)
    {
        g_viv.status = "cannot open the disc image";
        return;
    }
    // ISO 9660: primary volume descriptor in sector 16, root directory record at +156.
    uint8_t pvd[2048];
    if (!readAt(f, 16u * 2048u, pvd, sizeof pvd) || std::memcmp(pvd + 1, "CD001", 5) != 0)
    {
        g_viv.status = "not an ISO 9660 image";
        return;
    }
    const uint32_t rootLba = le32(pvd + 156 + 2), rootSize = le32(pvd + 156 + 10);
    std::vector<uint8_t> dir(std::min<uint32_t>(rootSize, 1u << 20));
    if (!readAt(f, uint64_t(rootLba) * 2048u, dir.data(), dir.size()))
    {
        g_viv.status = "cannot read the disc's root directory";
        return;
    }
    uint64_t vivLba = 0;
    for (size_t i = 0; i < dir.size();)
    {
        const uint8_t len = dir[i];
        if (len == 0)
        {
            i = (i / 2048u + 1u) * 2048u;
            continue;
        }
        if (i + 33 > dir.size() || i + 33 + dir[i + 32] > dir.size())
            break;
        const std::string name(reinterpret_cast<const char *>(&dir[i + 33]), dir[i + 32]);
        if (lower(name).rfind("files.viv", 0) == 0)
            vivLba = le32(&dir[i + 2]);
        i += len;
    }
    if (!vivLba)
    {
        g_viv.status = "FILES.VIV not found on the disc";
        return;
    }
    g_viv.base = vivLba * 2048u;
    uint8_t h[16];
    if (!readAt(f, g_viv.base, h, sizeof h) || std::memcmp(h, "BIGF", 4) != 0)
    {
        g_viv.status = "FILES.VIV is not a BIGF archive";
        return;
    }
    const uint32_t count = be32(h + 8), headerSize = be32(h + 12);
    if (headerSize < 16 || headerSize > (8u << 20))
    {
        g_viv.status = "FILES.VIV header looks wrong";
        return;
    }
    std::vector<uint8_t> idx(headerSize - 16);
    if (!readAt(f, g_viv.base + 16, idx.data(), idx.size()))
    {
        g_viv.status = "cannot read the FILES.VIV index";
        return;
    }
    size_t p = 0;
    for (uint32_t k = 0; k < count && p + 9 <= idx.size(); ++k)
    {
        const uint32_t off = be32(&idx[p]), size = be32(&idx[p + 4]);
        size_t e = p + 8;
        while (e < idx.size() && idx[e])
            ++e;
        g_viv.files[lower(std::string(reinterpret_cast<const char *>(&idx[p + 8]), e - (p + 8)))] = {off, size};
        p = e + 1;
    }
    g_viv.status = "FILES.VIV: " + std::to_string(g_viv.files.size()) + " files";
    std::fprintf(stderr, "[minimap] %s\n", g_viv.status.c_str());
}

struct Picture
{
    uint64_t tex = 0; // ps2x_metal_ui_texture handle; 0 = none
    bool tried = false;
};
std::map<std::string, Picture> g_pictures;

// The island part of "<name>.raw" as a texture, or 0.
uint64_t islandPicture(const std::string &name)
{
    if (name.empty() || !ps2xUiOnMetal())
        return 0;
    Picture &pic = g_pictures[name];
    if (pic.tried)
        return pic.tex;
    pic.tried = true;
    openViv();
    const auto it = g_viv.files.find(lower(name + ".raw"));
    if (it == g_viv.files.end())
    {
        std::fprintf(stderr, "[minimap] %s.raw not in FILES.VIV\n", name.c_str());
        return 0;
    }
    std::ifstream f(g_viv.iso, std::ios::binary);
    std::vector<uint8_t> raw(it->second.second);
    if (!f || raw.size() < 4 || !readAt(f, g_viv.base + it->second.first, raw.data(), raw.size()))
        return 0;
    const int w = raw[0] | (raw[1] << 8), h = raw[2] | (raw[3] << 8);
    if (w != kPicW || h != kPicH || raw.size() < 4u + size_t(w) * size_t(h) * 3u)
    {
        std::fprintf(stderr, "[minimap] %s.raw: unexpected picture %dx%d (%zu bytes)\n", name.c_str(), w, h, raw.size());
        return 0;
    }
    std::vector<uint8_t> rgba(size_t(kIsleW) * kIsleH * 4u);
    for (int y = 0; y < kIsleH; ++y)
        for (int x = 0; x < kIsleW; ++x)
        {
            const uint8_t *src = &raw[4u + (size_t(kIsleY + y) * w + size_t(kIsleX + x)) * 3u];
            uint8_t *dst = &rgba[(size_t(y) * kIsleW + x) * 4u];
            dst[0] = src[0];
            dst[1] = src[1];
            dst[2] = src[2];
            dst[3] = 255;
        }
    pic.tex = ps2x_metal_ui_texture(0, rgba.data(), kIsleW, kIsleH);
    std::fprintf(stderr, "[minimap] island picture %s.raw loaded (texture %llu)\n", name.c_str(), static_cast<unsigned long long>(pic.tex));
    return pic.tex;
}

// ---- view -----------------------------------------------------------------------------------
struct View
{
    ImVec2 c;          // centre on screen
    float R = 0;       // radius in pixels
    float k = 0;       // pixels per world unit
    float ox = 0, oz = 0; // world position in the centre
    ImVec2 up{0, -1};  // north-up screen direction of the view's "up" (unit)
    ImVec2 right{1, 0};
    // World offset (dx, dz) from the centre -> screen position.
    ImVec2 toScreen(float dx, float dz) const
    {
        const float sx = dx, sy = -dz; // north up
        return ImVec2(c.x + k * (sx * right.x + sy * right.y), c.y - k * (sx * up.x + sy * up.y));
    }
    // Screen offset from the centre -> world offset.
    void toWorld(float px, float py, float &dx, float &dz) const
    {
        const float a = px / k, b = -py / k; // components along right and up
        const float sx = a * right.x + b * up.x, sy = a * right.y + b * up.y;
        dx = sx;
        dz = -sy;
    }
};

// Facing direction state (ship: from movement).
float g_lastFx = 0.0f, g_lastFz = 1.0f;
float g_prevX = 0.0f, g_prevZ = 0.0f;
bool g_havePrev = false;

void setDir(float fx, float fz)
{
    const float l = std::sqrt(fx * fx + fz * fz);
    if (l > 1.0e-3f && finite(l))
    {
        g_lastFx = fx / l;
        g_lastFz = fz / l;
    }
}

void drawMinimap(bool menuBar)
{
    const int32_t island = rd<int32_t>(kPlayerIsland);
    if (island < 0 || island >= kIslandMax)
        return;
    const uint32_t rec = kMapDb + kMapRec + static_cast<uint32_t>(island) * kMapRecSize;
    float size = static_cast<float>(rd<int32_t>(rec + kMapRecSize128)) * 1000.0f / 128.0f;
    if (!(size > 10.0f && size < 100000.0f))
        size = 1000.0f;
    const std::string mapName = rdStr(rec + kMapRecName, 31);

    // Where the player is and which way they face.
    float px, pz;
    const bool onFoot = rd<int32_t>(kOnFoot) == 1;
    if (onFoot)
    {
        px = rd<float>(kKatPos);
        pz = rd<float>(kKatPos + 8u);
        const uint32_t m = rd<uint32_t>(kKatMatrixPtr);
        setDir(rd<float>(m + 0x20u), rd<float>(m + 0x28u));
        g_havePrev = false;
    }
    else
    {
        if (rd<int32_t>(kPlayerHasShip) != 1)
            return;
        const uint32_t ship = rd<uint32_t>(kPlayerShipPtr);
        px = rd<float>(ship + kShipPos);
        pz = rd<float>(ship + kShipPos + 8u);
        if (g_havePrev)
        {
            const float dx = px - g_prevX, dz = pz - g_prevZ;
            if (dx * dx + dz * dz > 0.0004f) // moved: heading from the movement
                setDir(0.8f * g_lastFx + 0.2f * dx / std::sqrt(dx * dx + dz * dz), 0.8f * g_lastFz + 0.2f * dz / std::sqrt(dx * dx + dz * dz));
        }
        g_prevX = px;
        g_prevZ = pz;
        g_havePrev = true;
    }
    if (!finite(px) || !finite(pz))
        return;

    // The view's "up" in world terms.
    float vx = 0.0f, vz = 1.0f;
    if (s.mode == kKatUp)
    {
        vx = g_lastFx;
        vz = g_lastFz;
    }
    else if (s.mode == kCameraUp)
    {
        const float cx = rd<float>(kCamAt) - rd<float>(kCamEye), cz = rd<float>(kCamAt + 8u) - rd<float>(kCamEye + 8u);
        const float l = std::sqrt(cx * cx + cz * cz);
        if (l > 1.0e-3f && finite(l))
        {
            vx = cx / l;
            vz = cz / l;
        }
    }

    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    View v;
    v.R = std::max(40.0f, s.size * disp.y * 0.5f);
    const float margin = std::max(10.0f, disp.y * 0.02f);
    const float top = menuBar ? ImGui::GetFrameHeight() : 0.0f;
    v.c = ImVec2(disp.x - margin - v.R, top + margin + v.R);
    v.k = v.R * 2.0f / s.zoom;
    v.ox = px;
    v.oz = pz;
    v.up = ImVec2(vx, -vz);              // north-up screen direction of the view's up
    v.right = ImVec2(-v.up.y, v.up.x);   // clockwise quarter turn

    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    const int alpha = static_cast<int>(std::clamp(s.opacity, 0.0f, 1.0f) * 255.0f);
    const ImU32 white = IM_COL32(255, 255, 255, alpha);
    constexpr int kSeg = 64;

    // Background: the island picture (a textured disc, uv per rim vertex), or a plain sea colour.
    const uint64_t tex = s.picture ? islandPicture(mapName) : 0;
    dl->AddCircleFilled(v.c, v.R, IM_COL32(28, 52, 74, alpha), kSeg);
    if (tex)
    {
        auto uvAt = [&](float sx, float sy) {
            float dx, dz;
            v.toWorld(sx, sy, dx, dz);
            return ImVec2((px + dx) / size, 1.0f - (pz + dz) / size);
        };
        dl->PushTexture(ImTextureRef(static_cast<ImTextureID>(tex)));
        dl->PrimReserve(kSeg * 3, kSeg + 1);
        const ImDrawIdx base = static_cast<ImDrawIdx>(dl->_VtxCurrentIdx);
        dl->PrimWriteVtx(v.c, uvAt(0.0f, 0.0f), white);
        for (int i = 0; i < kSeg; ++i)
        {
            const float a = 2.0f * 3.14159265f * static_cast<float>(i) / kSeg;
            const float sx = std::cos(a) * v.R, sy = std::sin(a) * v.R;
            dl->PrimWriteVtx(ImVec2(v.c.x + sx, v.c.y + sy), uvAt(sx, sy), white);
        }
        for (int i = 0; i < kSeg; ++i)
        {
            dl->PrimWriteIdx(base);
            dl->PrimWriteIdx(static_cast<ImDrawIdx>(base + 1 + i));
            dl->PrimWriteIdx(static_cast<ImDrawIdx>(base + 1 + (i + 1) % kSeg));
        }
        dl->PopTexture();
    }
    else
    {
        // Island bounds, clipped to the disc's bounding square.
        dl->PushClipRect(ImVec2(v.c.x - v.R, v.c.y - v.R), ImVec2(v.c.x + v.R, v.c.y + v.R), true);
        const ImVec2 q[4] = {v.toScreen(-px, -pz), v.toScreen(size - px, -pz), v.toScreen(size - px, size - pz), v.toScreen(-px, size - pz)};
        dl->AddPolyline(q, 4, IM_COL32(200, 180, 120, alpha), ImDrawFlags_Closed, 1.5f);
        dl->PopClipRect();
    }

    // Treasure dots (within the disc).
    if (s.treasure)
    {
        auto dot = [&](float wx, float wz, ImU32 col, float r) {
            const ImVec2 p = v.toScreen(wx - px, wz - pz);
            const float ddx = p.x - v.c.x, ddy = p.y - v.c.y;
            if (ddx * ddx + ddy * ddy <= (v.R - r) * (v.R - r))
            {
                dl->AddCircleFilled(p, r, col, 12);
                dl->AddCircle(p, r, IM_COL32(0, 0, 0, alpha), 12, 1.0f);
            }
        };
        const int chests = std::clamp(rd<int32_t>(kChests), 0, kChestMax);
        for (int i = 0; i < chests; ++i)
        {
            const uint32_t r = kChests + 4u + static_cast<uint32_t>(i) * kChestSize;
            if (rd<int32_t>(r + 0x04u) != island || rd<int32_t>(r + 0x34u) != 1 || rd<int32_t>(r + 0x40u) != 0)
                continue;
            const bool buried = rd<int32_t>(r + 0x38u) == 1;
            dot(rd<float>(r + 0x08u), rd<float>(r + 0x0Cu), buried ? IM_COL32(90, 200, 90, alpha) : IM_COL32(240, 200, 60, alpha), 4.0f);
        }
        const int n = std::clamp(rd<int32_t>(kPickupOnceCount), 0, kPickupMax);
        for (int i = 0; i < n; ++i)
        {
            const uint32_t e = kPickupOnceList + static_cast<uint32_t>(i) * 0x10u;
            const int32_t record = rd<int32_t>(e + 0x04u);
            if (rd<int32_t>(e + 0x0Cu) != 0 || record < 0 || record >= kPickupMax)
                continue;
            const uint32_t r = kPickups + 4u + static_cast<uint32_t>(record) * 0x18u;
            if (rd<int32_t>(r) != kItemArtCoin || rd<int32_t>(r + 0x08u) != island)
                continue;
            dot(rd<float>(r + 0x0Cu), rd<float>(r + 0x10u), IM_COL32(240, 150, 200, alpha), 3.0f);
        }
    }

    // Rim, north mark (when the map turns), and Kat's arrow in the middle.
    dl->AddCircle(v.c, v.R, IM_COL32(20, 14, 8, alpha), kSeg, 3.0f);
    dl->AddCircle(v.c, v.R - 2.0f, IM_COL32(210, 180, 120, alpha), kSeg, 1.5f);
    if (s.mode != kNorthUp)
    {
        const ImVec2 n = v.toScreen(0.0f, 1.0f);
        float nx = n.x - v.c.x, ny = n.y - v.c.y;
        const float l = std::sqrt(nx * nx + ny * ny);
        if (l > 0.0f)
        {
            nx /= l;
            ny /= l;
            const ImVec2 at(v.c.x + nx * (v.R - 10.0f), v.c.y + ny * (v.R - 10.0f));
            dl->AddCircleFilled(at, 8.0f, IM_COL32(20, 14, 8, alpha), 16);
            const char *txt = "N";
            const ImVec2 ts = ImGui::CalcTextSize(txt);
            dl->AddText(ImVec2(at.x - ts.x * 0.5f, at.y - ts.y * 0.5f), IM_COL32(255, 240, 200, alpha), txt);
        }
    }
    {
        const ImVec2 tip = v.toScreen(g_lastFx, g_lastFz); // one world unit ahead, then scaled to a fixed length
        float ax = tip.x - v.c.x, ay = tip.y - v.c.y;
        const float l = std::sqrt(ax * ax + ay * ay);
        if (l > 0.0f)
        {
            ax /= l;
            ay /= l;
        }
        else
        {
            ax = 0.0f;
            ay = -1.0f;
        }
        const float L = std::max(9.0f, v.R * 0.13f);
        const ImVec2 p0(v.c.x + ax * L, v.c.y + ay * L);
        const ImVec2 p1(v.c.x - ax * L * 0.6f - ay * L * 0.65f, v.c.y - ay * L * 0.6f + ax * L * 0.65f);
        const ImVec2 p2(v.c.x - ax * L * 0.3f, v.c.y - ay * L * 0.3f);
        const ImVec2 p3(v.c.x - ax * L * 0.6f + ay * L * 0.65f, v.c.y - ay * L * 0.6f - ax * L * 0.65f);
        const ImU32 fill = onFoot ? IM_COL32(230, 40, 40, 255) : IM_COL32(40, 120, 230, 255);
        dl->AddTriangleFilled(p0, p1, p2, fill);
        dl->AddTriangleFilled(p0, p2, p3, fill);
        const ImVec2 outline[4] = {p0, p1, p2, p3};
        dl->AddPolyline(outline, 4, IM_COL32(255, 255, 255, 255), ImDrawFlags_Closed, 1.5f);
    }
}
} // namespace

namespace bkminimap
{
void menu()
{
    ensureLoaded();
    bool ch = false;
    ch |= ImGui::MenuItem("Show minimap", nullptr, &s.enabled);
    ImGui::Separator();
    ch |= ImGui::RadioButton("North up", &s.mode, kNorthUp);
    ch |= ImGui::RadioButton("Turn with Kat (the way she faces is up)", &s.mode, kKatUp);
    ch |= ImGui::RadioButton("Turn with the camera", &s.mode, kCameraUp);
    ImGui::Separator();
    ch |= ImGui::Checkbox("Island picture (from the disc)", &s.picture);
    ch |= ImGui::Checkbox("Unopened chests and shells", &s.treasure);
    ImGui::SetNextItemWidth(180.0f);
    ImGui::SliderFloat("Size", &s.size, 0.12f, 0.5f, "%.2f");
    ch |= ImGui::IsItemDeactivatedAfterEdit();
    ImGui::SetNextItemWidth(180.0f);
    ImGui::SliderFloat("Zoom (world units across)", &s.zoom, 40.0f, 1200.0f, "%.0f", ImGuiSliderFlags_Logarithmic);
    ch |= ImGui::IsItemDeactivatedAfterEdit();
    ImGui::SetNextItemWidth(180.0f);
    ImGui::SliderFloat("Opacity", &s.opacity, 0.2f, 1.0f, "%.2f");
    ch |= ImGui::IsItemDeactivatedAfterEdit();
    if (s.picture)
        ImGui::TextDisabled("%s", ps2xUiOnMetal() ? g_viv.status.c_str() : "island picture needs the Metal window");
    if (ch)
        saveSettings();
}

bool active()
{
    ensureLoaded();
    return s.enabled;
}

void draw(const uint8_t *rdram, uint32_t ramSize, bool menuBar)
{
    ensureLoaded();
    if (!s.enabled || !rdram)
        return;
    g_ram = rdram;
    g_ramSize = ramSize;
    if (gameLoaded() && rd<int32_t>(kPauseScreen) == 0 && rd<int32_t>(kPaused) == 0)
        drawMinimap(menuBar);
    g_ram = nullptr;
}
}
