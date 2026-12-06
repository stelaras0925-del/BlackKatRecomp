// SPDX-License-Identifier: GPL-3.0-only
//
// controls.ini (see controls.h).

#include "controls.h"
#include "launcher.h" // configPath()

#include "raylib.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

// ps2xRuntime (ps2_pad.cpp)
int ps2xPadActionCount();
int ps2xPadButtonActionCount();
int ps2xPadGetKey(int action, int slot);
void ps2xPadSetKey(int action, int slot, int key);
int ps2xPadGetButton(int action);
void ps2xPadSetButton(int action, int button);
bool ps2xPadGetInvertRightStick(int axis);
void ps2xPadSetInvertRightStick(int axis, bool invert);

namespace
{
namespace fs = std::filesystem;

// Stable names for the file, in the runtime's action order.
const char *const kIds[] = {"up", "down", "left", "right", "cross", "circle", "square", "triangle", "l1", "r1", "l2", "r2",
                            "l3", "r3", "start", "select", "rs_up", "rs_down", "rs_left", "rs_right",
                            "ls_up", "ls_down", "ls_left", "ls_right"};
constexpr int kIdCount = static_cast<int>(sizeof(kIds) / sizeof(kIds[0]));

int actionOf(const std::string &id)
{
    for (int a = 0; a < kIdCount && a < ps2xPadActionCount(); ++a)
        if (id == kIds[a])
            return a;
    return -1;
}
}

namespace bkcontrols
{
std::string path()
{
    return (fs::path(bklaunch::configPath()).parent_path() / "controls.ini").string();
}

void load()
{
    std::ifstream f(path());
    std::string line;
    while (std::getline(f, line))
    {
        const size_t eq = line.find('=');
        if (eq == std::string::npos || line[0] == '#')
            continue;
        const std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        if (k.rfind("key.", 0) == 0) // key.<action>=<key>,<key>   (raylib key codes, 0 = unbound)
        {
            const int a = actionOf(k.substr(4));
            if (a < 0)
                continue;
            int k0 = 0, k1 = 0;
            std::sscanf(v.c_str(), "%d,%d", &k0, &k1);
            ps2xPadSetKey(a, 0, k0);
            ps2xPadSetKey(a, 1, k1);
        }
        else if (k == "invert.camera_x" || k == "invert.camera_y") // right stick; 1 = inverted
            ps2xPadSetInvertRightStick(k.back() == 'y' ? 1 : 0, std::atoi(v.c_str()) != 0);
        else if (k.rfind("pad.", 0) == 0) // pad.<action>=<raylib gamepad button, 0 = unbound>
        {
            const int a = actionOf(k.substr(4));
            if (a >= 0 && a < ps2xPadButtonActionCount())
                ps2xPadSetButton(a, std::atoi(v.c_str()));
        }
    }
}

bool save()
{
    std::error_code ec;
    fs::create_directories(fs::path(path()).parent_path(), ec);
    std::ofstream f(path(), std::ios::trunc);
    if (!f)
        return false;
    f << "# BlackKatRecomp controls. Edit in game: F1 > Controls. Values are raylib key codes\n"
         "# (two keys per input) and raylib gamepad button numbers; 0 means not bound.\n"
         "# invert.camera_x / invert.camera_y = 1 reverses the right stick (the camera).\n";
    for (int a = 0; a < kIdCount && a < ps2xPadActionCount(); ++a)
        f << "key." << kIds[a] << "=" << ps2xPadGetKey(a, 0) << "," << ps2xPadGetKey(a, 1) << "\n";
    for (int a = 0; a < kIdCount && a < ps2xPadButtonActionCount(); ++a)
        f << "pad." << kIds[a] << "=" << ps2xPadGetButton(a) << "\n";
    f << "invert.camera_x=" << (ps2xPadGetInvertRightStick(0) ? 1 : 0) << "\n";
    f << "invert.camera_y=" << (ps2xPadGetInvertRightStick(1) ? 1 : 0) << "\n";
    return static_cast<bool>(f);
}

std::string keyName(int k)
{
    if (k <= 0)
        return "-";
    if (k >= KEY_A && k <= KEY_Z)
        return std::string(1, static_cast<char>('A' + (k - KEY_A)));
    if (k >= KEY_ZERO && k <= KEY_NINE)
        return std::string(1, static_cast<char>('0' + (k - KEY_ZERO)));
    if (k >= KEY_F1 && k <= KEY_F12)
        return "F" + std::to_string(k - KEY_F1 + 1);
    if (k >= KEY_KP_0 && k <= KEY_KP_9)
        return "Keypad " + std::to_string(k - KEY_KP_0);
    switch (k)
    {
    case KEY_SPACE: return "Space";
    case KEY_ESCAPE: return "Esc";
    case KEY_ENTER: return "Enter";
    case KEY_TAB: return "Tab";
    case KEY_BACKSPACE: return "Backspace";
    case KEY_INSERT: return "Insert";
    case KEY_DELETE: return "Delete";
    case KEY_RIGHT: return "Right";
    case KEY_LEFT: return "Left";
    case KEY_DOWN: return "Down";
    case KEY_UP: return "Up";
    case KEY_PAGE_UP: return "Page Up";
    case KEY_PAGE_DOWN: return "Page Down";
    case KEY_HOME: return "Home";
    case KEY_END: return "End";
    case KEY_CAPS_LOCK: return "Caps Lock";
    case KEY_LEFT_SHIFT: return "Left Shift";
    case KEY_LEFT_CONTROL: return "Left Ctrl";
    case KEY_LEFT_ALT: return "Left Alt";
    case KEY_LEFT_SUPER: return "Left Cmd";
    case KEY_RIGHT_SHIFT: return "Right Shift";
    case KEY_RIGHT_CONTROL: return "Right Ctrl";
    case KEY_RIGHT_ALT: return "Right Alt";
    case KEY_RIGHT_SUPER: return "Right Cmd";
    case KEY_APOSTROPHE: return "'";
    case KEY_COMMA: return ",";
    case KEY_MINUS: return "-";
    case KEY_PERIOD: return ".";
    case KEY_SLASH: return "/";
    case KEY_SEMICOLON: return ";";
    case KEY_EQUAL: return "=";
    case KEY_LEFT_BRACKET: return "[";
    case KEY_BACKSLASH: return "\\";
    case KEY_RIGHT_BRACKET: return "]";
    case KEY_GRAVE: return "`";
    case KEY_KP_DECIMAL: return "Keypad .";
    case KEY_KP_DIVIDE: return "Keypad /";
    case KEY_KP_MULTIPLY: return "Keypad *";
    case KEY_KP_SUBTRACT: return "Keypad -";
    case KEY_KP_ADD: return "Keypad +";
    case KEY_KP_ENTER: return "Keypad Enter";
    case KEY_KP_EQUAL: return "Keypad =";
    default: return "Key " + std::to_string(k);
    }
}

std::string buttonName(int b)
{
    switch (b)
    {
    case GAMEPAD_BUTTON_LEFT_FACE_UP: return "D-pad up";
    case GAMEPAD_BUTTON_LEFT_FACE_RIGHT: return "D-pad right";
    case GAMEPAD_BUTTON_LEFT_FACE_DOWN: return "D-pad down";
    case GAMEPAD_BUTTON_LEFT_FACE_LEFT: return "D-pad left";
    case GAMEPAD_BUTTON_RIGHT_FACE_UP: return "Triangle / Y";
    case GAMEPAD_BUTTON_RIGHT_FACE_RIGHT: return "Circle / B";
    case GAMEPAD_BUTTON_RIGHT_FACE_DOWN: return "Cross / A";
    case GAMEPAD_BUTTON_RIGHT_FACE_LEFT: return "Square / X";
    case GAMEPAD_BUTTON_LEFT_TRIGGER_1: return "L1 / LB";
    case GAMEPAD_BUTTON_LEFT_TRIGGER_2: return "L2 / LT";
    case GAMEPAD_BUTTON_RIGHT_TRIGGER_1: return "R1 / RB";
    case GAMEPAD_BUTTON_RIGHT_TRIGGER_2: return "R2 / RT";
    case GAMEPAD_BUTTON_MIDDLE_LEFT: return "Select / Back";
    case GAMEPAD_BUTTON_MIDDLE: return "Home / Guide";
    case GAMEPAD_BUTTON_MIDDLE_RIGHT: return "Start";
    case GAMEPAD_BUTTON_LEFT_THUMB: return "L3 (left stick click)";
    case GAMEPAD_BUTTON_RIGHT_THUMB: return "R3 (right stick click)";
    default: return "-";
    }
}
}
