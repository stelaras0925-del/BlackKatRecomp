# Debug menu

`blackkat` has an in-game debug menu in the style of the developer tools in Ship of Harkinian and PaperBoat: a menu bar over the game picture with editors for game values, a value overlay, and generic memory tools. It is drawn with Dear ImGui (rlImGui) through the runtime's debug-UI hook, `PS2Runtime::setDebugUiCallbacks`. The code is `src/debug_menu.cpp`.

**F1** shows or hides the menu. Cheats, frozen watches and the floating value overlay keep working while it is hidden.

| Menu | Entry | What it does |
| --- | --- | --- |
| Game | Save state / Load state | Same as F8 / F9 ([savestate.md](savestate.md)). |
| Cheats | Infinite health | Writes max health to health every frame. |
| Cheats | Infinite ship health | Keeps the four hull sections and the sails of the player's ship at their maximum. A section that is already at 0 is left alone. |
| Cheats | Infinite wind boost | Keeps the wind boost meter full, so a boost can always start and does not run out. |
| Cheats | Ship power attack always ready | Keeps the power attack meter full and its ready flag set (it normally fills in about 90 seconds). |
| Cheats | Ship power attack (slider) | The ship's power attack meter, 0 to 1, live. The attack fires only when it is full ("ready"). Greyed out while "always ready" is on. |
| Cheats | Sword power attack always charged | Keeps Kat's Square power attack charged to the level set by "Sword charge level held" (1 to 3, default 3), so it can be used again right away. Saved as `inf_sword_power` and `sword_power_level`. See "Sword power attack" below. |
| Cheats | Sword charge (slider) | The charge of Kat's power attack, 0 to 1, live, with the level it gives. Replaced by "Sword charge level held" while the toggle is on. |
| Cheats | No cannon reload | Clears the reload timer of every cannon on the player's ship each frame. |
| Cheats | No item recharge time | Keeps the wait of rechargeable items (Voodoo Doll, Golden Harp) at zero. |
| Cheats | Map: show unopened chests / buried chests / scrapbook shells | Adds icons to the game's own island map (Select). See "Treasure on the map" below. |
| Cheats | Buried chest reveal distance | How near Kat must be to a buried chest before the dig orb shows, in world units. Default 2.0 (the game as shipped), range 0.5 to 12.0; "Reset" puts it back to 2.0. Saved as `buried_chest_reveal_distance`; `BLACKKAT_BURIED_REVEAL=<distance>` sets it for one run. See "Buried chest reveal distance" below. |
| Cheats | Unlock all islands on the sea chart | Marks every island on the sea chart as reachable. See "Islands" below. |
| Gameplay | Ain't No Mountain High Enough | Kat no longer slides back down hillsides that are too steep, so she can walk up any slope. Off is the game as shipped. Saved as `no_hill_slide`; `BLACKKAT_NO_HILL_SLIDE=1` / `=0` sets it for one run. See "Hill sliding" below. |
| Minimap | Show minimap, North up / Turn with Kat / Turn with the camera, island picture, unopened chests and shells, size, zoom, opacity | A round map in the top right corner with an arrow for the way Kat faces. Stays on screen with the menu closed. Saved in `minimap.ini`; `BLACKKAT_MINIMAP=1` / `=0` and `BLACKKAT_MINIMAP_MODE=0` / `1` / `2` set it for one run. See "Minimap" below. |
| Frame rate | 30, 60, 90, 120, 144, 240, Unlimited | Sets the game's frame rate while playing; 30 is the game untouched, the others are experimental. **F6** switches between 30 and the last other choice. "Above 30: queue a whole frame ahead" removes the last slow frames (less tested). "Emulated CPU speed" sets how much game code the emulated main CPU gets done per frame (automatic: 100% at 30, 200% at 60, more above). The choices are saved (`frame_rate`, `frame_rate_fast`, `cpu_percent`). See [framerate.md](framerate.md). |
| Editors | Islands | Every island on the sea chart with its name, map number and an "unlocked" box; "Unlock all" and "Lock all I have not been to". See "Islands" below. |
| Editors | Treasure | The three map switches, the island's chest and shell counts, and a list of everything still to find on the island Kat is on (chest kind and key, contents, locked or buried, distance from the camera target), nearest first. |
| Editors | Player & Inventory | Health, max health, health containers, sword level, sword power attack (toggle and charge slider, as in Cheats), gold, and the count of every inventory item (names read from the game's item table). |
| Editors | Ship | Ship cheats, wind boost and power attack meters (sliders), hull sections, sail health, "Repair everything", ship position. |
| Controls | Keyboard & controller bindings | Shows and changes which keys (two per input) and which controller button drive each PS2 pad input. See "Controls" below. |
| Editors | Value Viewer | Chooses what the value overlay shows; "Floating overlay" keeps it on screen with the menu closed. Labelled watches are listed too. |
| Memory | Watch | Address, type (u8 to float), live value, edit, freeze. Saved between runs. |
| Memory | Scanner | Search guest RAM for a value, then narrow down with equal / changed / unchanged / increased / decreased. "Watch" sends a hit to the watch list. |
| Memory | Hex View | Read-only hex dump with shortcuts to the player and ship objects. |

While an ImGui text field has the keyboard, key presses do not reach the game pad (`ps2xPadSetKeyboardBlocked` in `ps2_pad.cpp`). Gamepads are not blocked.

Settings, cheats and the watch list are saved in `debug_menu.ini` next to the launcher's `config.ini`.

| Variable | Meaning |
| --- | --- |
| `BLACKKAT_DEBUG_MENU=0` | Do not install the menu at all. |
| `BLACKKAT_DEBUG_MENU=open` | Start with the menu showing. |
| `BLACKKAT_DEBUG_SHOT=<png>[@frame]` | Save the window (game picture plus menu) once at that host frame (default 600). For tests. |
| `PS2X_PAD_GAMEPAD=0` | Ignore controllers (keyboard only). For tests, so a connected controller cannot disturb a scripted run. |

## Controls

The Controls window lists the 16 PS2 buttons and the eight stick directions, with what each does in the game on land and at sea. Each has two keyboard slots; the buttons also have one controller button. Click a binding and press the new key or controller button; "x" clears it; "Reset to defaults" restores the built-in layout. Changes apply immediately and are saved in `controls.ini` next to `config.ini` (raylib key codes and gamepad button numbers, `0` = not bound). The file is loaded at start even with `BLACKKAT_DEBUG_MENU=0`.

- Controller sticks always drive the PS2 sticks. The stick rows bind keys to stick directions (default: I/K/J/L for the right stick, nothing for the left stick).
- "Invert X axis" and "Invert Y axis" reverse the camera, which is the right stick. They apply to the controller stick and to the keys bound to the right stick, and are saved as `invert.camera_x` / `invert.camera_y`. "Reset to defaults" turns both off.
- L2 and R2 keep their analog value while they are bound to a controller trigger. Bound to any other button they are on/off.
- F1, F8 and F9 cannot be bound.
- The binding table is in the runtime (`ps2_pad.cpp`, the `ps2xPad*` functions); `src/controls.cpp` loads and saves it.

## Treasure on the map

The island map (Select) normally shows a chest only after Kat has walked up to it, and no buried chests or scrapbook shells. Three switches (Cheats menu, or the Treasure window) add them for the island the map shows:

- **Unopened chests**: every chest that is not opened yet, with the game's own icon for its lock.
- **Buried chests**: the game's green X at every chest that is still buried.
- **Scrapbook shells**: the shell icon at every shell that is still lying in the world, and a small shell at the upper right corner of every unopened chest that holds one. These are the collectibles the map counts in its top right corner; the game's item table calls them "Art Coin" (item 24, 200 in the game: 162 loose, 38 in chests).

The Treasure window's "What" column names each chest by its lock type (chest `+0x64`): Chest (0), Stone chest (1), Iron chest (2), Crystal chest (3), Skeleton chest (4), followed by the key while the chest is locked (`+0x3C`), e.g. "Crystal chest (Crystal Key)", and "Buried ..." for a buried one. Hovering the name shows the raw values (record address, internal name, lock type, locked and buried flags, key item). The "State" column says "locked, have key" / "locked, no key" / "unlocked"; the key item of a lock type is at player `+0x24C + 4 * type`, and the key of type 4, the Skeleton Key, opens every lock (`FUN_0023cbf8`).

How the names were checked:

- **Chest look, from code.** The lock type picks the chest model: `FUN_0023d460` passes `+0x64` to `FUN_001d2598`, which stores it at render object `+0x398` and loads `0x3936C0[type]`: `CHEST_WOOD`, `CHEST_STONE`, `CHEST_IRON`, `CHEST_CRYSTAL`, `CHEST_BONE`.
- **Chest names, from the walkthrough.** On Buccaneer Bay its stone, iron and crystal chests have the contents of the lock type 1, 2 and 3 chests in memory (e.g. the stone chest with 25 Throwing Knives and 15 Mini Kegs is type 1, the crystal chest is type 3), and its counts (23 chests, 10 scrapbook shells) are the game's.
- **Key names.** The game's item table calls the four keys (items 54 to 57, player `+0x250..+0x25C`) Iron Key, Copper Key, Brass Key and Skeleton Key, which is not what players see. The walkthrough's "Iron Key" is in a regular chest with a Fire Tiki and 1,000 Doubloons in the Lonely Tombs; in memory the only chest that holds a key holds the Copper Key, a Fire Tiki and a Topaz (island 19, map name "Tiki's Tomb"), so the walkthrough's Iron Key is lock type 2, the Iron chest's key. The walkthrough says each key opens the chest of the same name, so types 1 and 3 are the Stone Key and the Crystal Key (the other three keys come from bosses, not chests). Type 4, the Skeleton Key, is confirmed by the code above.

Nothing in the game's memory or in a save is changed. `src/map_reveal.cpp` replaces the game's map icon pass (`FUN_00227bd0`), runs the original, and then draws the extra sprites with the game's own sprite call (`FUN_00208ee0`), using the same world-to-map arithmetic as the game (`FUN_00228a40`). The settings are `map_chests`, `map_buried` and `map_shells` in `debug_menu.ini`. With `BLACKKAT_DEBUG_MENU=0` the override is not installed.

## Minimap

The Minimap menu shows a round map in the top right corner of the window (below the menu bar while the menu is open): the island around Kat, Kat in the middle, and an arrow for the way she faces. The arrow is red on foot and blue at sea. It stays on screen with the menu closed, like the floating value overlay.

| Entry | What it does |
| --- | --- |
| Show minimap | On or off. Off by default. |
| North up | The map does not turn; north (+z, the top of the game's island map) is up and the arrow turns. |
| Turn with Kat | The map turns so that the way Kat faces is always up; an "N" on the rim shows north. |
| Turn with the camera | The map turns with the camera (eye to look-at), so up on the minimap is ahead on the screen. |
| Island picture (from the disc) | Draws the game's own island map under the minimap. Without it, the minimap shows the island's edges as an outline. |
| Unopened chests and shells | Yellow dots for unopened chests, green for buried chests, pink for scrapbook shells still lying in the world (the same lists as the map switches and the Treasure window). |
| Size | Diameter as a fraction of the window height (0.12 to 0.5, default 0.28). |
| Zoom | How many world units the minimap spans across (40 to 1200, default 250; an island is 1000). |
| Opacity | 0.2 to 1. The arrow is always fully opaque. |

The settings are saved in `minimap.ini` next to `config.ini` (`enabled`, `mode` 0 / 1 / 2, `size`, `zoom`, `opacity`, `picture`, `treasure`). For one run, `BLACKKAT_MINIMAP=1` or `=0` turns it on or off and `BLACKKAT_MINIMAP_MODE=0`, `1` or `2` picks north up, turn with Kat or turn with the camera.

The minimap hides when no game is loaded (main menu), while the game is paused (the Start menu or the map, `0x0041104C`) and while the map screen is open (`0x004133A0`). With `BLACKKAT_DEBUG_MENU=0` it is not available.

**How it works.** `src/minimap.cpp` reads guest memory once per host frame and changes nothing in it. It is drawn with Dear ImGui on the background draw list of the debug menu's frame, so on the Metal window it goes through `ps2xUiEnd()` like the menu, with no runtime change.

| Address | Meaning |
| --- | --- |
| `0x00349490` | Kat's object. Position x, y, z at `+0x14` / `+0x18` / `+0x1C` (her mover is at `+0x10`; `FUN_0021d0f8`). |
| Kat `+0x68` | Pointer to her world matrix, 4x4 floats in 16-byte rows. Row 2 is the way she faces: heading `atan2(m[+0x20], m[+0x28])`, 0 = +z, clockwise (`FUN_001ad778`, the script command `FACE_HEADING_RADIANS`). Checked by walking Kat: the walking direction and row 2 agreed within 0.2 degrees. |
| `0x00411CB8` | s32, 1 while Kat is on foot (`FUN_00222a48`). Otherwise the minimap follows the ship (player `+0x4F4`, position ship `+0x1C`) and takes its heading from the ship's movement; the ship's own heading is not located yet. |
| `0x0044D948 + 0x218 + island * 0x144` | The island's map record: `+0x04` internal name (`Map_Pirate_A` for Buccaneer Bay), `+0x50` size in 1/128 of 1000 world units (`FUN_00225e88`). |
| `0x0041104C` | s32, 1 while the game is paused (Start menu or map). Found by comparing save states; read by about 20 game functions. |

The island picture is the game's own pause-map background, `<internal name>.raw` in `FILES.VIV` (`FUN_00226678` logs "Loading map background %s"). It is read from the disc image at run time, never copied into the repository: the minimap takes the image path from `BLACKKAT_ISO` (the launcher sets it), finds `FILES.VIV` in the ISO 9660 root directory, and reads its index. `FILES.VIV` is an EA BIGF archive: `BIGF`, u32 little-endian archive size, u32 big-endian file count, u32 big-endian header size, then per file a u32 big-endian offset, a u32 big-endian size and the NUL-terminated name (5,567 entries on the NTSC-U disc, 4,409 different names; the log counts names). A map `.raw` is a u16 width and u16 height (640 x 448) followed by RGB24 pixels; the island square `[0, size] x [0, size]` fills the 514 x 336 rectangle at (63, 56), +x to the right and +z up, the same arithmetic as `FUN_00228a40`. The minimap crops that rectangle, uploads it once per island as a Metal texture (`ps2x_metal_ui_texture`) and draws it as a textured disc, so it can turn smoothly. The island is square in the world but 514 x 336 on the game's map, so the minimap shows it narrower than the pause map does. Without the Metal interface (OpenGL) there is no picture, only the outline. The log shows `[minimap] FILES.VIV: <n> files` and `[minimap] island picture <name>.raw loaded`.

Tested from a save state on island 14 (Valley of the Apes): the picture loads, Kat's place on the minimap matches the game's pause map (about 4 pixels apart), and walking 21 units south and 37 north moved her on the pause map by the predicted amounts. All three modes were checked with Kat facing away from north. Not tested yet: quitting to the main menu, cutscenes and shops.

## Islands

The sea chart is the large map behind L2 in open water (sail away from the island until the orb shows). The game keeps one record per island on it and unlocks an island when the story hands out its chart or chart stone: the island scripts call `FUN_00290820(map, 1)`, which sets one flag. The Islands window and the Cheats entry set the same flag; nothing else is changed. `BLACKKAT_UNLOCK_ISLANDS=1` does it once a game is running.

- A new game has 30 islands on the chart and only Buccaneer Bay (map 12) unlocked.
- The names in the window are read from the game's map table.
- The flags are part of the save.
- Story events on an island still run in their usual order. Arriving somewhere early can leave a quest in a state the game never expected, so keep a save from before.
- Checked: all 30 flags are set and stay set while the game runs (memory dump after 20 seconds). Not checked: choosing an unlocked island on the sea chart and sailing there.

## Hill sliding

On foot, the game slides Kat back down any ground that is steeper than the island allows for that kind of ground. The ground contact pass `FUN_0011fe08` (called for the player from `FUN_001adba8`, returning to `0x1AE2AC`) takes the terrain normal under her and compares its upward part with `cos(limit)`, where `limit` is a slope angle in degrees from the island record (`0x0044D948 + 0x218 + island * 0x144`, eight floats at `+0xE8`, one per ground material). On steeper ground it sets mover `+0x210` (player `+0x220`) to 1 to 4 and lowers the grip at mover `+0x1D0` to 0.05. The player's state update (`FUN_001b0908`, at `0x1B0C68`) then puts her in state `0x29`, the slide, with a 30-tick timer at player `+0x460` ("Slide timer expired" ends it; the sound is `SOUND_EVENT_KAT_SLIDE_A`, 0x30D).

"Ain't No Mountain High Enough" (`src/overrides/blackkat_slus_20365.cpp`, `blackkatGroundContact`) wraps `FUN_0011fe08`. For the player's call only, it sets the eight slope limits of the current island to 180 degrees, runs the original, and puts the table back. No ground is then too steep, so the slide never starts and the grip stays as on flat ground. Other characters and the saved game are not affected; the slide states of the sword moves (`sw_slide_a`) are separate and unchanged. With `BLACKKAT_DEBUG_MENU=0` the wrapper is not installed.

## Sword power attack

Kat's power attack (Square) has three levels; each plays a bigger move (moves 10, 11, 12). The game keeps a charge from 0.0 to 1.0 and the level (charge × 3, rounded down) in the object at `0x00411CB8`:

- Every sword hit on an enemy adds 0.03: the damage handler `FUN_002593e8` (damage type 0x16, at `0x2595C4`) calls `FUN_00239770`, which passes the tuning value at `0x0045C1CC` (0.03 in a RAM dump; loaded from the game data) to `FUN_0021d420`. That function adds it while `+0x00` is non-zero and `+0x08` is not 1, clamps the charge to 0..1, sets the level, and plays a cue (0x11 to 0x13) when the level goes up. Level 1 needs 12 hits, level 2 needs 23 and level 3 a full 1.0 (34 hits). Nothing drains it over time.
- Square (`FUN_00217b78` case 4) fires when the level is at least 1, then `FUN_0021d508` zeroes the charge and the level.

The slider writes the charge and the level together, as `FUN_0021d420` does (no cue is played). "Always charged" writes the smallest charge of the chosen level each frame the level differs and the game would charge it (`+0x00` non-zero), so after each attack it is back at once. Nothing is changed when the toggle is off.

## Buried chest reveal distance

Buried chests are invisible until Kat stands almost on top of one: then the special action orb shows the dig icon and L2 digs the chest up. Three places in the game measure the distance to the nearest buried chest, all through `FUN_0023cff8(0x43AF38, island, &dist)`. It returns the nearest chest of the island that is active (`+0x34`) and still buried (`+0x38`) and writes its distance in world units, the game's fast estimate `max(|dx|,|dz|) + 0.25 * min(|dx|,|dz|)` on the ground plane:

| Caller (return address) | Test | Effect |
| --- | --- | --- |
| `FUN_0022ac18`, special action detector (`0x22B1E0`) | `dist <= 2.0` | Special action 2: the dig orb shows. This is the reveal distance. |
| `FUN_0021b5e8`, the dig (`0x21B664`) | `dist > 5.0` | No dig: it calls `FUN_0020d5d8(0x3D27C8, 4)` instead of unearthing the chest (it logs "Closest treasure chest %d is %f away." first). |
| `FUN_0023bfa0`, per-frame chest pass (`0x23C100`) | `dist <= 12.0` | A "treasure nearby" cue every 120 ticks through `FUN_002070f0`, with a level that rises as Kat gets nearer; the first time also `FUN_0020ee08` (most likely the tutorial hint). |

The three limits are constants in the code, not data, so the slider cannot change them in memory. Instead `blackkatNearestBuriedChest` (`src/overrides/blackkat_slus_20365.cpp`) wraps `FUN_0023cff8` and rescales the distance it hands back: `real * 2.0 / reveal`. For the orb check the game's `<= 2.0` then means `real <= reveal`. Above 2.0 the dig check gets the same factor, so its `<= 5.0` means `real <= 2.5 * reveal`: the same margin over the orb as in the game, and a dig started from the orb never fails. Below 2.0 the dig is left as shipped. The wrapper tells its callers apart by the return address (each is a single `jal`; the recompiler's `entry_0022b1cc` copy of the detector sets the same one), and does nothing if the original was stopped part way by an EE checkpoint (`pc` not back at the return address; the rest then runs unwrapped). The nearby cue and the map are left as shipped. At 2.0 the wrapper changes nothing. The range stops at 12.0, the range of the nearby cue, so the orb never shows before the game has signalled that a chest is near; the 0.5 minimum (a quarter of the game's value) keeps the chest findable. Each time the orb check changes its answer, a `[buriedchest]` line goes to the log. With `BLACKKAT_DEBUG_MENU=0` the wrapper is not installed.

What a larger distance changes in play:

- **Other actions wait.** `FUN_0022ac18` tries the special actions in a fixed order and takes the first that fits: sea and dock actions and boarding the ship (within 15.0), then the dig, then opening a chest (4.0), a quest-giver (6.0), the smuggler (5.0), another action within 3.0 that is not identified yet, and teleporters (2.0). Inside the reveal radius of a buried chest the dig orb wins, so a large radius can hide those actions until the chest is dug. The game does the same within 2.0.
- **No wall or height check.** The distance is horizontal only: an octagon about 1.0 times the slider along x or z and about 1.13 times on the diagonals, the same shape as in the game. The only other test, `FUN_001cf298`, is whether an object stands on the chest spot. With a large radius a chest can be dug through a gate or a wall, or from a ledge above or below it.
- **The chest comes up where it always does.** `FUN_0023e2f0` clears `+0x38`, sets the chest's rotation, adds it to the world and posts script event 9, at the chest's own position; Kat does not move, so at a large distance she digs some way from where the chest appears. Opening it is a separate action (nearest unburied chest within 4.0), so she still walks up to it.
- **The "treasure nearby" cue, the map icons and the Treasure window** use the real distance and are unchanged.
- **Saves.** The wrapper only changes the distance on the caller's stack. A chest dug this way is stored exactly as after a normal dig; the only difference a save can show is order (a chest behind a gate dug before the gate was opened).
- `BLACKKAT_BURIED_REVEAL` sets the value for the run, and the next time the menu saves its settings it is written to `debug_menu.ini` like any other change.

Tested from a save state on island 14 (`dump_174290`), with a buried chest moved in steps of one unit along x past Kat: at 2.0 the dig orb showed for 3 to 4 of the steps and the wrapper logged nothing, at 6.0 for 12 of them. At 6.0, L2 at a real distance of 5.99, at the edge of the radius, dug the chest up (the dig check saw 2.00 against its 5.0).

## Game addresses

All addresses are for `SLUS_203.65`, NTSC-U v1.00. They were found in the Ghidra project (`tools/ghidra_export.sh` creates it under `build/ghidra/proj`) by following the game's own log strings, then checked against a RAM dump of the first sailing mission (`BLACKKAT_RAMDUMP`).

| Address | Type | Meaning | How it was found |
| --- | --- | --- | --- |
| `0x00411CE0` | object | Player status | Passed as `this` to the accessors below. |
| `+0x00` | s32 | Health containers (1 to 7) | `FUN_0021ebf8` (set item count), heart-container branch. |
| `+0x04` | s32 | Health | `FUN_002228b8`; printed by "OUCH!  Player takes %d damage.  %d health remaining" in `FUN_001afef8`. |
| `+0x08` | s32 | Max health | `FUN_00222938`; compared with health before "Full health - denied" in `FUN_00229188`. |
| `+0x0C` | s32 | Sword level | `FUN_0021ebf8`, sword branch. |
| `+0x24` | s32 | Ship type (index into the ship table at `0x00457268`, 0x1BC bytes each) | `FUN_00223490`, `FUN_002232f8`. |
| `+0x2C + 4*item` | s32 | Count of inventory item `item` | `FUN_00222e30`. Gold is item 23, so `0x00411D68` ("Automatically converting %d %s loot to %d gold"). |
| `+0x1C8` | s32 | 1 while the player has a ship in the world | `FUN_0021ebf8`, cannon branch. |
| `+0x1D0` | s32 | Number of rechargeable items | `FUN_00223278` ("Starting recharge of item %d - %d seconds"). |
| `+0x1D4 + 12*i` | s32[3] | Rechargeable item `i`: item index, recharge seconds, ticks left (0 = usable) | Same, and the countdown in `FUN_0021de00` ("Rechargable item index %d has recharged."). |
| `+0x500` / `+0x504` | float / s32 | Ship power attack meter (0 to 1) and its ready flag | `FUN_00220798` fills it; `FUN_00217b78` case 2 fires when the flag is set and clears both. |
| `0x00411CC8` / `0x00411CCC` | float / s32 | Sword power attack charge (0 to 1) and level (0 to 3, charge × 3 rounded down), in the object at `0x00411CB8` | `FUN_0021d420` adds to both; `FUN_0021d518` reads the level; `FUN_0021d508` zeroes them. See "Sword power attack". |
| `+0x508` / `+0x50C` | s32 / float | Wind boost active flag and meter (0 to 1); the game calls it "ship turbo" | `FUN_0021de00` drains or refills it ("Not Decrementing ship turbo"); `FUN_00217b78` cases 0x16/0x17 start a boost only at 1.0. |
| `+0x4F4` | pointer | Player ship object | "Sail health = %.2f of %.2f" in `FUN_00223380`. |
| `0x00454D48` | table | Item definitions, 0x88 bytes each, 75 entries: name at `+0x04`, type at `+0x24`, price at `+0x7C`, max count at `+0x80` | `FUN_00241d48` (`0x0044D948 + 0x7400 + item * 0x88`). Already filled in at the main menu, so the menu also checks health containers and max health before it reports a loaded game. |
| `0x00411CF4` | s32 | Island Kat is on | `FUN_00222b88`. |
| `0x0043AF38` | table | Chests of all islands: s32 count, then 0xB0-byte records. `+0x04` island, `+0x08` / `+0x0C` x / z, `+0x14` name, `+0x34` active, `+0x38` buried, `+0x3C` locked, `+0x40` opened, `+0x4C` buried chest marked on map, `+0x50` seen (shown on map), `+0x64` lock type, `+0x6C` five loot slots {present, item, amount}, `+0xA8` extra gold | "Chest index = %d, locked = %d, lock_type = %d, open = %d" in `FUN_0023cbf8`; "Treasure chest %d has been revealed on the map" in `FUN_0023bfa0`; filled by the island loader `FUN_00230570`; map icons in `FUN_00227bd0`. RAM dump: 257 chests. |
| `0x00434760` | table | Pickups of all islands: s32 count, then 0x18-byte records {item, amount, island, x, z}. One-time pickups: count at `+0x3664`, list at `+0x3EE0` (0x10 bytes: index, record, render id, taken). Shell totals: `+0x6500` all, `+0x6504 + 4 * island`; found: `+0x666C` all, `+0x6670 + 4 * island` | `FUN_0023a9b0` (add), `FUN_0023ab88` (spawn on island load, skips taken ones), `FUN_0023beb0` / `FUN_0023bed8` (counters). RAM dump: 331 pickups, 162 of them shells. |
| `0x0044D620` | table | Sea chart: s32 count, then up to 50 records of 16 bytes: `+0` used, `+4` unlocked, `+8` visited, `+12` map number | `FUN_0023f5a8` adds an island, `FUN_0023f7d8` sets the unlocked flag (script call `FUN_00290820`). |
| `0x0044DB84` | table | Map display names: `char[]` at `+ map * 0x144` ("Buccaneer Bay" for map 12) | Part of the map database at `0x0044D948` (internal names such as `MAP_PIRATE_A` at `+0x30358 + map * 0x20`). |
| `0x00684990` | bits | Script flags (`FUN_00290cc8` tests, `FUN_00290d10` sets) | Used by the per-island scripts, e.g. `FUN_002a2180` (Voodoo A). |
| `0x004133A0` | object | Pause / map screen: `+0x00` open, `+0x04` page (0 = map), `+0x10` island shown, `+0x14` island size (1000) | `FUN_00225e88` opens it, `FUN_002289a0` draws it. |
| ship `+0x1C` | float[3] | Position | Matches the camera look-at in the RAM dump. |
| ship `+0xB00` / `+0xB04` | float | Max health of one hull section / of the sails | RAM dump (300 and 150 on the starting ship). |
| ship `+0xB1C` | float[4] | Hull section health | "Health %f, %f, %f, %f" in `FUN_0013d268`. |
| ship `+0xB2C` | float | Sail health | `FUN_00223380`. |
| ship `+0xA7C` / `+0xA84` | u8[4] / pointer[4] | Per side: cannon count and pointer to 0x50-byte cannon records | `FUN_0014cc78`. |
| cannon `+0x3C` | s32 | Tick the cannon last fired; 0 = ready | `FUN_0014cc78` zeroes it for all cannons before a power attack. In a RAM dump it held the tick of the last shot. |
| `0x0030CD58` / `0x0030CD68` | float[3] | Camera eye / look-at | Already used by the runtime's frame smoothing. |

Not wired up yet, but located: Black Kat's object is at `0x00349490` with an invulnerability timer at `+0x344` (the golden harp sets it through `FUN_001b8698`) and a speed-boost timer at `+0x490` (`FUN_001bba10`); the ship's invulnerability timer is at ship `+0x538` (`FUN_00148a90`). The game also contains a developer command parser (`debug.cpp`, four-letter commands such as `goto`, `hide`, `wire`, `fill`, `resurrectship`).

## Limits

- The editors write raw values. When the game changes cannons, swords or ship upgrades itself it also updates other state (cannons fitted to the ship, the equipped sword); a raw edit does not.
- Values are read and written from the host thread while the game thread runs. A write can land in the middle of a game update.
- The addresses are fixed for this one executable. With another region or revision the editors would show "No game is loaded".
