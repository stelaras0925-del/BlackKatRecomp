# Black Kat Pirate (SLUS-20365): macOS port feature list

Everything built, made and worked on for the macOS port, as of 2026-12-05. Built from: git history, `git status`, `docs/*.md`, `README.md`, the patch series in `patches/ps2recomp-series/`, `src/`, and the `third_party/PS2Recomp` working tree. Links point to the detailed docs.

## What "committed" means here

- **Committed (C):** the 55 commits on `main`. They are the original fork's history (stelaras0925-del, 2026-11-10 to 2026-12-03), built for Linux/Windows with OpenGL and Vulkan. None of them is macOS work. They are summarised at the end as the base the port started from.
- **Uncommitted (U):** everything for the macOS port. It is in the working tree only: 20 modified files (7,524 lines added), 24 new files in the repository, and the runtime changes in patches `0003` to `0008` plus the `third_party/PS2Recomp` working tree (30 files changed, 16,511 lines added, 10 new files).
- **Research (R):** investigated and written up, no code yet.
- The original fork does not allow game code or game data to be pushed. `.gitignore` refuses ISO, ELF, IRX, VIV, BIOS and generated recompiled code, and the README says the repository ships no game data. Pushing the port would mean pushing only source, patches and docs, and the fork owner may not accept it.

## 1. Platform and build (U)

| Feature | Notes |
| --- | --- |
| Native Apple Silicon build | `macos-release` / `macos-debug` CMake presets, Apple Clang, Ninja, Homebrew. arm64 only; configure stops on Intel Macs. `blackkat`, `ps2_recomp` and `ps2_analyzer` all build. |
| SSE on ARM | sse2neon passed to `blackkat` and the generated C++ (`CMakeLists.txt`). |
| Host platform layer | `src/host_platform.h` and runtime `ps2_host_platform.h` (patch `0008`): executable path, macOS paths, Mach thread info for the profilers, arm64 thread state, 16 KiB page handling for `BLACKKAT_WATCH`. |
| macOS settings locations | `config.ini`, `debug_menu.ini`, `controls.ini`, `minimap.ini`, `gamecontrollerdb.txt` and save states under `~/Library/Application Support/blackkat/`. |
| Launcher on macOS | Re-executes itself after fork (AppKit rule), system open panel through `osascript`, macOS system fonts, Retina scaling, Metal choice in the renderer row. |
| Vulkan through MoltenVK | Portability extensions enabled when listed. Optional (`brew install molten-vk ...`). |
| OpenGL through CGL | Offscreen 4.1 core context in place of EGL. |
| Disc extraction without extra tools | `tools/extract_iso.sh` falls back to bsdtar (`/usr/bin/tar`); scripts run under macOS bash 3.2. |
| Headless Ghidra export | `tools/ghidra_export.sh [--recompile]`: import, analyse, export, apply SDK names and missed functions, run `ps2_recomp`. Reference run: 37,798 functions, 0 decode failures. |
| Disc image in memory | Whole image mapped read-only, then read in by a background thread; disc reads become memory copies. On by default, `PS2X_CD_IMAGE_IN_RAM=0` turns it off. |

## 2. Rendering (U)

| Feature | Notes |
| --- | --- |
| **Metal GS renderer** ([macos.md](macos.md)) | New device layer `gs_metal_device.mm` under the shared GPU renderer (`gs_gpu_backend.inl`). Dual-source blending, framebuffer fetch for destination-alpha test, GPU-side read-backs, 1x to 4x internal resolution. Default on Apple Silicon when no renderer was chosen. `--metal`, launcher "Metal", or `PS2X_GS_BACKEND=metal`. Falls back to OpenGL if Metal cannot start. |
| Metal window | The game picture is drawn straight into a Metal layer over the window (no OpenGL on screen). `PS2X_METAL_WINDOW=0` reverts. |
| Metal interface layer | The F1 menu, its windows, the runtime debug panel and the launcher are drawn by Metal on a second transparent layer (`ps2xUiEnd()` in `ps2_ui.h`). `PS2X_METAL_UI=0` reverts. |
| Smoothing and interpolation on Metal | `PS2X_SMOOTH` and `PS2X_INTERP` passes ported to Metal fragment functions. |
| Screenshots on Metal | Saved from the frame's pixels at internal resolution. |
| Renderer comparison tool | `PS2X_GS_COMPARE=gl\|metal\|cpu` runs a second renderer in the shadow and compares every present; `PS2X_GS_COMPARE_DUMP` writes both pictures. Metal vs OpenGL at 1x: 0.11% of pixels differ. |
| Water ripple setting on OpenGL and Metal | Ripple / Soft / Calm (`PS2X_GS_RIPPLE`) ported from the Vulkan renderer (`softenRipple`). |
| Measured | Renderer thread at 1x: 44% busy on Metal vs 57 to 58% on OpenGL. At 3x with a 60 fps target: about 57 fps on the Metal window vs 52 on the OpenGL window. |

## 3. Display and frame pacing (U, today)

| Feature | Notes |
| --- | --- |
| **Present sync** | The picture is latched half a vertical blank after each emulated blank instead of on raylib's own 60 Hz timer, and the Metal window holds each present for most of a blank. Fixes 30 fps frames being shown for 17 or 50 ms instead of 33 (judder, plainest on load and map screens). Default on. `PS2X_PRESENT_SYNC=0` off, `PS2X_PRESENT_SYNC_OFFSET_MS=<ms>` moves the latch point. In patch `0005` (`ps2_runtime.cpp`). See [framerate.md](framerate.md). |
| **Full-frame deinterlace** | Interlaced field-mode frames whose buffer holds a whole frame are shown as that frame (weave) instead of one line-doubled field per blank. Stops the up-and-down shimmer on still screens. Default `weave`; `PS2X_DEINTERLACE=field` is the old way. In patch `0003` (`gs_cpu_backend.cpp`). See [framerate.md](framerate.md). |

## 4. Frame rate and timing (U)

| Feature | Notes |
| --- | --- |
| **Frame rate unlock** ([framerate.md](framerate.md)) | F1 > Frame rate: 30, 60, 90, 120, 144, 240, Unlimited. **F6** toggles 30 and the last other choice. `BLACKKAT_FPS=<n>\|unlimited`, `BLACKKAT_60FPS=1`. Saved as `frame_rate`, `frame_rate_fast`. |
| Whole timing table written per frame | The game's timing variables (`0x330D68` to `0x7233B4`) are written each frame from the measured frame length, not only the two the public PCSX2 60 fps patch sets. |
| Finer vertical blanks and vsync poll | Emulated blank rate raised to about 960/s; the port's own vsync poll (`0x188F60`) so a late frame is late by about 1 ms, not 1/60 s. |
| Camera wrappers | Five camera functions get the real frame length, so the camera moves every frame. |
| Unlocked-rate timing fixes (today) | Game clock `FUN_00188EF0` (`0x330D60`) adds the real frame length in hundredths with carry; integer fps `0x330D6C` holds the selected rate (average for Unlimited); screen particles `FUN_0022A540` scaled by frame length; level fade in `FUN_0020D758` corrected; D-pad menu slider `FUN_00210288` scaled. |
| Movies paused out of the rate | A chosen rate is suspended during movies. |
| Emulated CPU speed | `PS2X_EE_OVERCLOCK=<percent>` or F1 > Frame rate. Automatic: 100% at 30, 200% at 60, up to 1000%. Saved as `cpu_percent`. |
| Deferred water readback | `PS2X_VIF1_READBACK_LAG=1` (on automatically above 30): the reflection texture is one frame old, which removes a full pipeline stop every frame. 48 fps became 59.6 to 60. |
| Queue a whole frame ahead | Menu option = `PS2X_VU1_THREAD_MAXJOBS=16`. |
| Measured | 60 fps: 59.98, 300 of 300 frames on time. Ship speed within 5% and game clock exact at every rate tested. Above about 65 fps (before native VU1 programs) the VU1 worker was the limit. |

## 5. Performance (U)

| Feature | Notes |
| --- | --- |
| **VU1 native blocks on arm64** | A64 code generator matching the x86-64 one (stages 1 to 3: pair frame, FMAC in NEON, then the rest of the op set). VU1 throughput 82 to 215 Mcyc per busy second; first mission from 22 to 23 fps to a steady 30. `MAP_JIT` write scopes and icache invalidation. 980,000 runs compared, 0 mismatches. |
| FMA contraction fix | `#pragma STDC FP_CONTRACT OFF` in the VU sources; before it 68% of compared runs differed. |
| arm64 code generator tuning | ACC normalisation skipped, cycle counter in a register, second base register, cold paths behind the block, FMAC constants and ACC kept in registers: +21% VU1 cycles per second. Each has an off switch (`PS2X_VU1_NATIVE_ACCNORM`, `_CYCREG`, `_FARBASE`, `_COLD`, `_REGS`). `PS2X_VU1_PERFMAP` / `PS2X_VU1_JITDUMP` now work on arm64. |
| **Native C++ VU1 programs (Julienne's VU1 rewrite)** | Hand-written host versions of microprograms 0x0540 and 0x2C18 (about 45% of VU1 work), bit-identical, about 5 times faster each. 76 to 97 fps at Unlimited. Registry in runtime `ps2_vu1_fast.h`, game functions in `src/overrides/blackkat_vu1_progs.cpp`. **On by default** (`PS2X_VU1_PROGS=0` turns it off). Checked with `PS2X_VU1_MATHTEST`, `PS2X_VU1_PROG_CHECK` (1.5 million runs, 0 mismatches) and `PS2X_VU1_BC_CHECK`. |
| Renderer samples its own targets at 60 fps | Texture decodes per 5 s 1,122 to 208; renderer thread 82 to 84% to 67% busy. `PS2X_GS_SCALE_RTT=0` keeps the exact path. |
| GS stage `getenv` fix | A lookup on every state change removed: GS stage 32 to 36% to 16 to 18% busy at 60 fps. |
| Faster vertex append | Vertices written straight into the batch array. |
| VU1 queue benchmarks | Run on 2026-12-05; results not written down here yet. |

## 6. Debug menu (F1) and cheats (U)

All new files: `src/debug_menu.cpp` (2,035 lines), `src/controls.cpp`, `src/map_reveal.cpp`, `src/minimap.cpp`. ImGui, drawn by Metal. Settings in `debug_menu.ini`. `BLACKKAT_DEBUG_MENU=0` removes it, `=open` starts open.

| Menu | Features |
| --- | --- |
| Game | Save / load state (same as F8 / F9). |
| Cheats | Infinite health; infinite ship health; infinite wind boost; ship power attack always ready, plus a live 0 to 1 slider; **sword power attack always charged** (level 1 to 3 held, `inf_sword_power`, `sword_power_level`) plus a live charge slider; no cannon reload; no item recharge time; map switches for unopened chests, buried chests, scrapbook shells; **buried chest reveal distance** slider; unlock all islands. |
| Gameplay | **"Ain't No Mountain High Enough"**: Kat no longer slides down steep slopes (wraps `FUN_0011fe08`, player only). `no_hill_slide`, `BLACKKAT_NO_HILL_SLIDE=1\|0`. |
| Minimap | Round map top right with Kat's facing arrow (red on foot, blue at sea). Three modes: North up, Turn with Kat, Turn with the camera. Island picture read from `FILES.VIV` on the disc at run time (Metal only), treasure dots, size, zoom, opacity. Hides on main menu, pause and map. `minimap.ini`, `BLACKKAT_MINIMAP`, `BLACKKAT_MINIMAP_MODE=0\|1\|2`. |
| Frame rate | See section 4. |
| Editors | Islands (unlock per island, unlock all, lock unvisited); Treasure (map switches, counts, list of what is left on the island, nearest first, with **chest kind and key labels**: Chest, Stone, Iron, Crystal, Skeleton chest, the key it needs, have key / no key); Player & Inventory; Ship (meters, hull sections, sails, repair, position); Value Viewer with floating overlay. |
| Controls | Two keys and one controller button per PS2 input, click to rebind, invert camera X / Y, reset. Saved in `controls.ini` (loaded even with the menu off). |
| Memory | Watch list (edit, freeze, saved); Scanner (equal / changed / increased ...); Hex view with player and ship shortcuts. |

Buried chest reveal distance: default 2.0 (as shipped), range 0.5 to 12.0, `buried_chest_reveal_distance`, `BLACKKAT_BURIED_REVEAL=<distance>`. The dig check is scaled with it so a dig started from the orb never fails. Tested from a save state on island 14.

Treasure on the map: icons are added by replacing the game's map icon pass `FUN_00227bd0` and drawing with the game's own sprite call; nothing in memory or the save changes.

## 7. Tooling, testing and diagnostics (U)

| Tool | Notes |
| --- | --- |
| Remote control ([remote-control.md](remote-control.md)) | `BLACKKAT_REMOTE=<dir>`: file-driven commands (`tap`, `pad`, `stick`, `shot`, `peek`, `poke`, `state`, `waitfor`, `sail`, `quit`) for scripted tests. Idle shutdown after `BLACKKAT_REMOTE_IDLE` seconds. Virtual controller `ps2x_pad_virtual`. |
| **Memory logger** ([memory.md](memory.md)) | `BLACKKAT_MEMLOG=1\|<seconds>`: game heap, runtime heap, callback stacks, main stack and host memory, plus a PEAKS line on quit. `src/mem_log.cpp`, `docs/memory.md` (guest memory map, why RAM stays at 32 MB). |
| VU1 analysis tools | `tools/vu1_disasm.py`, `tools/vu1_dump_report.py`, `tools/vu1_static_share.py`; `PS2X_VU1_DUMP`, `PS2X_VU1_PROFILE[_WATCH]`, `PS2X_VU1_DEPCHECK`. |
| Metal window and UI dumps | `PS2X_METAL_WINDOW_DUMP`, `PS2X_METAL_UI_DUMP`, `BLACKKAT_DEBUG_SHOT`. |
| Test switches | `PS2X_TEST_WINDOW=hidden\|unfocused\|background`, `PS2X_PAD_GAMEPAD=0`. |

## 8. Documentation (U)

New: `docs/macos.md`, `docs/debug-menu.md`, `docs/framerate.md`, `docs/performance.md`, `docs/memory.md`, `docs/vu1.md`, `docs/remote-control.md`. Updated: `README.md` (macOS build, options, env vars), `docs/disc.md`, `docs/savestate.md`, `patches/README.md` (patch `0008`).

## 9. Researched, not built (R)

| Item | Where |
| --- | --- |
| Orchids on the island map (item 58, four in chests, one pickup; sprite not identified) | research notes kept outside the repository |
| Pixel text filter and IM FELL menu font for OpenGL / Metal (Vulkan only today) | `docs/macos.md`, "Not ported" |
| 128 MB emulated RAM (decided against) | `docs/memory.md` |
| Further speed-ups: back-buffer shape changes, VU1 commits in generated code, operand normalisation, `_tlv_get_addr`, draw-list path on Metal, 1x presentation | `docs/performance.md`, "Found, not done" |
| More native VU1 programs (0x1EE0, 0x0BD8, 0x2460, 0x2190) and 0x2C18's clipping path | `docs/vu1.md` |
| Ship heading for the minimap at sea | `docs/debug-menu.md` |

## 10. Not ported or not tested on macOS

- Rumble (no device backend), `tools/pgo.sh`, an `.app` bundle, code signing, bundled MoltenVK.
- Frame-by-frame comparison of arm64 float results against x86.
- Most testing is the first sailing mission; later areas, long sessions and full-screen with menus open are not covered.

## 11. Environment variables and settings added by the port

| Variable | Default | Meaning |
| --- | --- | --- |
| `PS2X_GS_BACKEND=metal` | Metal when nothing chosen | Renderer (`cpu`, `gl`, `vulkan`, `metal`) |
| `PS2X_METAL_WINDOW=0` | on | Draw the window through OpenGL |
| `PS2X_METAL_UI=0` | on | Draw menus, launcher, screenshots through OpenGL |
| `PS2X_PRESENT_SYNC=0` | on | Turn off present sync |
| `PS2X_PRESENT_SYNC_OFFSET_MS` | half a blank | Latch point after the blank |
| `PS2X_DEINTERLACE=field` | `weave` | Old one-field-per-blank presentation |
| `BLACKKAT_FPS=<n>\|unlimited`, `BLACKKAT_60FPS=1` | 30 | Frame rate |
| `PS2X_EE_OVERCLOCK=<percent>` | automatic | Emulated CPU speed |
| `PS2X_VIF1_READBACK_LAG` | on above 30 | Deferred water readback |
| `PS2X_VU1_THREAD_MAXJOBS` | 8 | VU1 queue depth |
| `PS2X_VU1_PROGS=0` | on | Native C++ VU1 programs off |
| `PS2X_VU1_PROG_CHECK`, `_PROG_STATS`, `_MATHTEST`, `_BC_CHECK` | off | VU1 checks |
| `PS2X_VU1_NATIVE_*` | on | arm64 code generator steps |
| `PS2X_GS_SCALE_RTT=0` | rule-based | Exact render-to-texture path |
| `PS2X_GS_COMPARE`, `_COMPARE_DUMP`, `_COMPARE_RTT` | off | Renderer comparison |
| `PS2X_GS_RIPPLE` | 1 | Water ripple strength |
| `PS2X_CD_IMAGE_IN_RAM=0` | on | Read the disc from the file |
| `BLACKKAT_DEBUG_MENU=0\|open` | installed, closed | F1 menu |
| `BLACKKAT_NO_HILL_SLIDE=1\|0` | saved setting | Hill slide toggle |
| `BLACKKAT_BURIED_REVEAL=<distance>` | 2.0 | Buried chest reveal distance |
| `BLACKKAT_MINIMAP=1\|0`, `BLACKKAT_MINIMAP_MODE=0\|1\|2` | off, 0 | Minimap |
| `BLACKKAT_UNLOCK_ISLANDS=1` | off | Unlock sea chart |
| `BLACKKAT_MEMLOG=1\|<s>` | off | Memory logger |
| `BLACKKAT_REMOTE=<dir>`, `BLACKKAT_REMOTE_IDLE` | off, 60 s | Remote control ([remote-control.md](remote-control.md)) |

Settings files (in `~/Library/Application Support/blackkat/`): `config.ini` (launcher), `debug_menu.ini` (cheats, watches, frame rate, sliders), `controls.ini`, `minimap.ini`.

## 12. The base the port started from (C, original fork)

The 55 committed commits built the recompiled game on Linux/Windows: scaffold on PS2Recomp, reaching in-game, geometry and teleport fixes, VU1 interpreter speed-ups and an x86-64 VU1 JIT, VU1 worker thread, GS stage thread, OpenGL then Vulkan GS renderers, clean-room IPU video decoder and FMVs, SPU2 sound with Gaussian interpolation, launcher with resolution scaling and monitor choice, gamepad support with PS2/Xbox button prompts, widescreen 16:9 with HUD fixes, FXAA and hi-res render-to-texture on Vulkan, save states (F8/F9), audio crackle fixes, opt-in PGO, the vsync-poll fast path, and Vulkan 120 fps re-rendered in-between frames (`PS2X_RD`). Last commit: `ce4ae54`, 2026-12-03.
