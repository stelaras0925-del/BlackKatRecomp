# macOS

`blackkat`, `ps2_recomp` and `ps2_analyzer` build natively on macOS with Apple Clang on Apple Silicon (arm64). Intel Macs are not supported: the presets set `CMAKE_OSX_ARCHITECTURES=arm64` and configure stops on any other macOS target. The Linux build is unchanged. This page lists what the macOS build needs, what it does differently, and what is not ported yet.

Status: the tools, the runtime and the launcher build and start on an M4 Max with macOS 27.2 (Apple Clang 21, CMake 4.4). The launcher runs, the disc check and `tools/extract_iso.sh` work, and all four GS renderers initialise (CPU, OpenGL through CGL, Metal, Vulkan through MoltenVK 1.4.2). The Ghidra export and `ps2_recomp` run on macOS (see "Ghidra export and recompile" below), and the recompiled game boots: intro movie, main menu, New Game, the opening ship cutscene and the first sailing mission, at full speed (60 vsyncs per second) with both the OpenGL and the Vulkan renderer. Those runs used a hidden window with sound output off (`PS2X_TEST_WINDOW=hidden`, `PS2X_HOST_AUDIO=0`) and scripted key presses, so host audio, a visible window, controllers and saving are not covered yet.

## Requirements

- Xcode or the Command Line Tools (`xcode-select --install`).
- [Homebrew](https://brew.sh) packages:

```bash
brew install cmake ninja pkgconf ffmpeg                      # required
brew install molten-vk vulkan-loader vulkan-headers glslang  # Vulkan renderer (optional)
```

Without the second line the build still works. Configure prints `Vulkan GS backend disabled`, and the OpenGL and CPU renderers remain.

Nothing else is needed to extract the disc: `/usr/bin/tar` on macOS is bsdtar, which reads ISO 9660, and `tools/extract_iso.sh` uses it when 7z and xorriso are not installed.

## Build

```bash
git clone --recurse-submodules https://github.com/stelaras0925-del/BlackKatRecomp.git
cd BlackKatRecomp

tools/apply_patches.sh
cmake --preset macos-release
cmake --build --preset macos-release
```

Binaries land in `build/macos-release/bin/`. `macos-debug` is the Debug preset. The presets do not name a compiler, so CMake uses Apple Clang from the active Xcode.

`tools/apply_patches.sh` and `tools/extract_iso.sh` run under the bash 3.2 that macOS ships as `/bin/bash`.

The first configure clones PS2Recomp's dependencies. Several are full clones with submodules (toml11 pulls the history of nlohmann/json for its tests), so it can take a long time on a slow connection. A shallow clone made by hand can be passed in instead, for example `-DFETCHCONTENT_SOURCE_DIR_TOML11=/path/to/toml11` (the same works for `FMT`, `RABBITIZER`, `RAYLIB`, `IMGUI`, `RLIMGUI`, `LIBDWARF` and `NLOHMANN_JSON`; the tags are in PS2Recomp's `CMakeLists.txt` files).

## Ghidra export and recompile

The function map comes from a headless Ghidra run, so no GUI steps are needed:

```bash
brew install ghidra
# Emotion Engine extension: download the zip that names your exact Ghidra version from
# https://github.com/chaoticgd/ghidra-emotionengine-reloaded/releases and unpack it into
# ~/Library/ghidra/ghidra_<version>_PUBLIC/Extensions/

tools/extract_iso.sh /path/to/your.iso
tools/ghidra_export.sh --recompile
cmake --preset macos-release          # picks up build/generated
cmake --build --preset macos-release
```

`tools/ghidra_export.sh` imports `game/SLUS_203.65` with the `r5900:LE:32:default` language, analyzes it, runs PS2Recomp's `ExportPS2Functions.java`, applies `config/sdk_names.csv` and `config/missed_functions.csv` through `tools/apply_sdk_names.py`, and writes `build/ghidra/slus_203.65_recomp.toml`. With `--recompile` it then runs `ps2_recomp` on that TOML. The script is not macOS-specific; set `GHIDRA_HOME` where Ghidra is not a Homebrew install.

Reference numbers from Ghidra 12.1.4 with extension v2.1.38: 6,192 functions and 31,050 executable labels exported (37,242 rows), 556 rows added from `config/missed_functions.csv`, 113 stub bindings, 1 entry-point label; `ps2_recomp` reports 37,798 functions, 0 decode failures, 0 unhandled instructions and 0 errors. `tools/find_missed_functions.py` then finds no further function candidates (76 addresses, all rejected). The analysis and export take about a minute, the recompile a few seconds, and compiling the 37,799 generated files about 35 minutes on an M4 Max.

## What is different from Linux

| Area | Linux | macOS |
| --- | --- | --- |
| SSE intrinsics in the runtime and the generated C++ | native (`-msse4.1`) | sse2neon, fetched by PS2Recomp. The top-level `CMakeLists.txt` passes the define and include path on to `blackkat`. |
| VU1 native blocks (`PS2X_VU1_NATIVE`) | x86-64 machine code, on by default | arm64 machine code, on by default (see "VU1 native blocks on arm64" below) |
| OpenGL GS renderer context | offscreen EGL (`libEGL.so.1`) | offscreen CGL, 4.1 core profile, entry points from `OpenGL.framework` |
| Metal GS renderer | not built | `--metal`, "Metal" in the launcher, or `PS2X_GS_BACKEND=metal` (see "Metal renderer" below) |
| Vulkan GS renderer | native driver | MoltenVK. The instance enables `VK_KHR_portability_enumeration` and the device `VK_KHR_portability_subset` when the driver lists them. `wideLines` is not available, so 1 px lines use the existing fallback. |
| Launcher file dialog | kdialog or zenity | the system open panel, through `osascript` (`choose file`) |
| Launcher process | forked child | forked child that re-executes `blackkat` (AppKit cannot be used after `fork` without `exec`) |
| Launcher fonts | fontconfig | Arial and Georgia Bold from `/System/Library/Fonts/Supplemental`, fontconfig as the fallback |
| Launcher scaling | window in pixels, desktop scale from GLFW | window in points; text and scissor rectangles use the Retina backing scale |
| Settings | `$XDG_CONFIG_HOME/blackkat/config.ini`, default `~/.config/blackkat/config.ini` | `~/Library/Application Support/blackkat/config.ini` (`XDG_CONFIG_HOME` still wins when set) |
| `gamecontrollerdb.txt` | `~/.config/blackkat/` | `~/Library/Application Support/blackkat/` |
| Save states | `~/.local/share/blackkat/savestates` | `~/Library/Application Support/blackkat/savestates` (`XDG_DATA_HOME` and `PS2X_SAVESTATE_PATH` still win) |
| Controller rumble | evdev force feedback | not sent (no device backend yet) |
| GLFW window pointer | raylib's `GetWindowHandle()` | `ps2xGlfwWindow()`: on macOS `GetWindowHandle()` is the `NSWindow`, which GLFW functions cannot take |
| `BLACKKAT_PROF`, `PS2X_PROF`, `BLACKKAT_WATCH` | `/proc`, `gettid`, `REG_RIP` | Mach `thread_info`, `pthread_threadid_np`, the arm64 thread state, the dyld image list. The write watch uses the host page size (16 KiB on Apple Silicon) and also handles `SIGBUS`. |

The host-specific code is in `src/host_platform.h` (blackkat) and `ps2xRuntime/include/ps2_host_platform.h` (runtime, added by `patches/ps2recomp-series/0008-macos-host.patch`). The other runtime changes are inside the patches that own each file.

## Not ported

- **Checking arm64 output against x86.** The EE FPU and VU code was tuned against x86 SSE behaviour. sse2neon covers the intrinsics and the first mission renders correctly, but float edge cases (NaN handling in min/max, float-to-int overflow) can differ and have not been compared frame by frame against the Linux build.
- **Rumble.** The rumble state machine still runs and logs, but nothing reaches the controller.
- **`tools/pgo.sh`.** It is written for one Linux machine (PulseAudio sink, `ionice`, fixed dump paths). `-DBLACKKAT_PGO=generate|use` has not been tried with Apple Clang (profiles would be merged with `xcrun llvm-profdata`).
- **An app bundle.** The build produces command-line binaries that link Homebrew's FFmpeg and Vulkan loader. There is no `.app`, no bundled MoltenVK and no code signing.

## Troubleshooting

- `[gs:vk] vkCreateInstance` fails or no device is listed: the Vulkan loader did not find MoltenVK. `brew install molten-vk vulkan-loader` installs the ICD manifest in `$(brew --prefix)/etc/vulkan/icd.d/`; `VK_ICD_FILENAMES` can point to it directly.
- The disc image is in iCloud Drive and reads hang: the file is not downloaded. Download it in Finder first, or copy it out of iCloud Drive.
- `PS2X_TEST_WINDOW=hidden` gives an empty launcher screenshot: a window that was never shown has no framebuffer on macOS. Use `unfocused`.

## VU1 native blocks on arm64

The game sends all its 3D geometry through VU1 microprograms, and the game thread waits for the VU1 worker. With the C++ block loop alone an M4 Max could not keep the game at its 30 frames per second: in the first sailing mission it produced 22 to 23 game frames per second in an uneven mix of 2-vsync and 3-vsync frames, with the game thread waiting about 70% of the time for a VU1 worker that was 82% busy (`BLACKKAT_FRAMELOG=1`, `PS2X_VU1_THREAD_STATS=1`).

`compileBlockA64` in `ps2_vu1_core.cpp` and `Vu1EmitA64` in `ps2_vu1_native.inl` emit the same blocks as the x86-64 emitter, as A64 code:

| Stage | What is native | VU1 throughput (Mcyc per busy second) | Game frames per second |
| --- | --- | --- | --- |
| none (`PS2X_VU1_NATIVE=0`) | nothing, C++ block loop | 82 | 22 to 23 |
| 1 | the per-pair frame: stall test with baked-in ready slots, the shared advance loop, ready-slot writes, VF0/VI0 reset, PC and branch update, cycle advance with the commit-hint test, XGKICK / stop / E-bit / budget exits, block chaining | 93 | 25 |
| 2 | FMAC (ADD, SUB, MUL, MADD, MSUB, all operand forms) in NEON, with the dead-flag carry inline | 120 | 30, every frame 2 vsyncs |
| 3 | the rest of the x86-64 op set: MAX, MINI, ITOF, FTOI, ABS, CLIP (with the flag-pipeline push), DIV / SQRT / RSQRT, and the lower ops (LQ, LQI, LQD, SQ, SQI, SQD, ILW, ILWR, ISW, ISWR, MOVE, MR32, MTIR, MFIR, IADD, IADDI, IADDIU, ISUBIU, IAND, IOR, FCAND, FCOR, FCGET, FCSET, XTOP, XITOP, XGKICK, B, BAL, JR, JALR, IBEQ, IBNE, IBLTZ, IBGTZ, IBLEZ, IBGEZ, with the branch-read VI backup) | 215 | 30, every frame 2 vsyncs |

Measured in the first sailing mission, OpenGL backend, hidden test window. With stage 3 the worker is about 41% busy there. The arm64 emitter now covers the same ops as the x86-64 one; ops that call the interpreter on x86-64 do so here too. Not ported: the `PS2X_VU1_PERFMAP` / `PS2X_VU1_JITDUMP` debugging aids, and the dead-flag statistics counter is a plain increment instead of an atomic one.

- Apple Silicon maps JIT memory with `MAP_JIT` and makes it either writable or executable per thread: `Vu1JitWriteScope` wraps the emission (`pthread_jit_write_protect_np`) and `sys_icache_invalidate` runs afterwards.
- `PS2X_VU1_BC_CHECK=1` compares every VU1 program against the reference interpreter. With all three stages on: 980,000 runs compared, 0 mismatches.
- **Fused multiply-add.** Clang contracts `a * b + c` into one fused instruction by default on arm64. That changes VU results (before the fix 68% of compared runs differed in a VF register, with or without native blocks). The three VU sources now start with `#pragma STDC FP_CONTRACT OFF`. The rest of the runtime and the generated game code are still built with the compiler default.

## Metal renderer

`blackkat --metal`, **Metal** in the launcher, or `PS2X_GS_BACKEND=metal` draws the Graphics Synthesizer picture through Metal. It needs an Apple Silicon GPU; if Metal cannot start, the game falls back to OpenGL. OpenGL stays the default.

It is the same renderer as the OpenGL one, on another graphics API. `gs_gpu_backend.inl` keeps all GS logic for both: render targets and their coherency with GS memory, the texture cache, batching, the blend and test decisions, presentation, internal resolution (`PS2X_GS_SCALE`, 1x to 4x). Where that file used to call OpenGL it now calls either OpenGL or the Metal device layer, `gs_metal_device.mm` (Objective-C++, 927 lines, plain C++ interface in `gs_metal_device.h`).

| | OpenGL path | Metal path |
| --- | --- | --- |
| Shaders | GLSL 3.30 | the same shader in Metal Shading Language, compiled without fast-math |
| Blending | dual-source blending | dual-source blending, same factors |
| Destination alpha test (DATE), kept alpha bit | copies the destination rectangle to a second texture before the batch, the shader samples the copy | the shader reads the destination pixel directly (framebuffer fetch), no copy |
| Flat shading | provoking vertex = last | the last vertex's colour is written to all vertices of the primitive before the draw |
| Uploads from GS memory to a target | `glTexSubImage2D` | staging buffer and a blit pass in the command stream, so they stay ordered behind earlier draws |
| Reading a target back | `glReadPixels` | the GPU copies the rectangle into a CPU-visible buffer, then one wait. Reading the texture itself was slower: render targets are stored GPU-compressed and `getBytes` decompresses on the CPU (25% of the renderer thread at 3x before the change) |
| Command submission | driver | one open command buffer; a render pass stays open while the colour/depth pair is unchanged; committed on a read-back, at the end of each present, or after 2,048 draws |

Measured in the first sailing mission (M4 Max, hidden test window, 30 game frames per second in every row):

| Internal resolution | Renderer thread busy, OpenGL | Renderer thread busy, Metal |
| --- | --- | --- |
| 1x | 57 to 58% | 44% |
| 2x | 66% | 59% |
| 3x | 71 to 73% | 71% |
| 4x | not measured | 74% |

The game itself does not get faster: it is locked to 30 frames per second and neither renderer was the limit. What changes at 1x is the processor time the renderer thread uses.

**Checked against OpenGL.** `PS2X_GS_COMPARE=gl|metal|cpu` (debug, slow) runs a second renderer in the shadow on its own copy of GS memory, feeds it exactly the same commands, and compares after every present. `PS2X_GS_COMPARE_DUMP=<present>[,<present>...]` writes both pictures of those presents as `gscmp_<present>_<renderer>.ppm`. Metal against OpenGL over 4,496 presents (menus, loading, first sailing mission):

- displayed picture at 1x: 0.110% of pixels differ, 0.029% by more than 8 of 255; worst frame 946 pixels of 286,720;
- GS memory at 1x: 0.2% of bytes differ per present, 94.5% of those by one;
- displayed picture at 2x: 0.9% of pixels differ, none by more than 8.

The remaining differences are single scattered pixels. Their cause was not investigated. Both GPU renderers differ from the CPU rasterizer far more (23 to 30% of pixels in the same test), so that comparison says nothing about which of the two is closer to it.

The launcher's water reflection setting (Ripple / Soft / Calm, `PS2X_GS_RIPPLE` or `PS2X_VK_RIPPLE` = 1, 0.4, 0) now works with OpenGL and Metal as well as Vulkan. The renderer recognises the game's ripple pass (a dense triangle mesh that copies the reflection into a target of the same width with slightly shifted texture coordinates) and scales the shift, with the same rule as the Vulkan renderer (`softenRipple` in `gs_gpu_backend.inl`). In the first sailing mission the pass is found every frame (6,144 vertices, shifts of 1 to 1.6 texels). The text and menu-font settings next to it remain Vulkan only; see the notes below.

### Not ported: text filter and menu font (notes for later)

The launcher's Remaster row has two settings that only the Vulkan renderer implements. The Vulkan renderer (`gs_vk_*.inl`) is separate code from the renderer that OpenGL and Metal share (`gs_gpu_backend.inl`), so each has to be rebuilt there, once, and then works for both. Nothing below has been started.

**Pixel text / Smooth / Sharp** (`PS2X_VK_TEXT_FILTER=off|smooth|sharp`; launcher `g_textFilter`, config key `text_filter`)

- What it does: above 1x internal resolution, 2D sprites drawn with nearest sampling (menus, HUD, text) are filtered inside their own texel rectangle, so neighbours in the texture atlas do not bleed in. Smooth is an alpha-weighted bilinear filter; Sharp is a cubic B-spline reconstruction whose alpha (or luminance) is re-thresholded against the local 2x2 minimum and maximum, which gives crisp letter outlines. At 1x it does nothing, by design.
- Where it is in Vulkan:
  - Detection, in the draw code of `gs_vk_render.inl` (search `PS2X_VK_TEXT_FILTER`): `txOn` = sprite class, textured, fixed-point texture coordinates, nearest filter, target at least 8 pages wide, scale above 1. `txLin` = the Sharp variant for linear-filtered 2D batches with an indexed texture (the menu font strips: constant z and q).
  - Per sprite, the texel rectangle `rect[0..3]` (floor/ceil of the sprite's texture coordinates) goes into every vertex (`f[12..15]`).
  - Flags: bit 15 (filter on) and bit 16 (sharp) in `pc[2]`, the scale in `pc[19]`.
  - Shader, `shaders/gs_vk_draw.frag`: `txFilter`, `bspl`, `txSharp` (about 70 lines) and the two branches in `main` that call them (`vRect`).
- What the shared renderer needs:
  - A vertex has 12 floats there (`kFloatsPerVertex`). The rectangle makes it 16: the OpenGL attribute set-up and the Metal vertex descriptor both change, and every place that steps through `m_verts`.
  - The same detection in `appendDraw`, and two flag bits plus the scale in the uniforms.
  - The three shader functions twice: in the GLSL fragment shader (`kFragmentShader` in `gs_gpu_backend.inl`) and in its Metal twin in `gs_metal_device.mm`. Texel fetches are simpler than in Vulkan: this renderer samples textures already decoded to RGBA8, the Vulkan one decodes GS memory in the shader.
  - Launcher: the buttons are disabled unless Vulkan is chosen (`vkOnly` in `src/launcher.cpp`); the environment variable is set in the same file. A renderer-neutral name read by both (as `PS2X_GS_RIPPLE` / `PS2X_VK_RIPPLE`) keeps one setting for all.
- Size: moderate. `softenRipple` in `gs_gpu_backend.inl` is the example of a Vulkan setting ported this way; this one is larger because of the vertex format and the shader work.
- How to check: `PS2X_GS_COMPARE` cannot compare against Vulkan. Compare screenshots of the main menu and the HUD at 2x to 4x against the Vulkan renderer with the same setting.

**Original font / IM FELL** (`PS2X_VK_FONT=imfell|off`; launcher `g_menuFont`, config key `menu_font`)

- What it does: the front-end menu lettering is redrawn from a high-resolution atlas of a vector font, keeping the game's colours, outline, shadow and layout.
- Where it is in Vulkan: `gs_vk_font.inl` (316 lines). It loads `assets/fonts/imfell_menu.p2f` (made by `tools/gen_menu_font.py`; the asset and the font's licence are in the repository), recognises the game's 512x512 font atlas upload by a hash of the uploaded bytes (`fontBeginTx`, `fontUpload`, `fontRecordUpload`), turns itself off when anything else writes that memory (`fontInvalidate`, `fontDrawCheck`), and remaps each two-triangle glyph quad to the new glyph (`fontActive`, `fontMapTri`). The shader samples the atlas through an extra texture (flag bit 17, `pc[21]`, binding 5) and takes the outline and fill colours from the game's colour table.
- What the shared renderer needs: the same four parts: asset loading, upload recognition and invalidation, glyph remapping in the draw path, and an extra texture with a shader branch in both shading languages.
- Size: roughly twice the text filter.

Limits:

- Metal is the default renderer on Apple Silicon when no renderer has been chosen (no launcher settings file yet, no `--opengl` / `--vulkan` / `--cpu`). A settings file that says OpenGL keeps OpenGL.
- **The window: everything shown is drawn by Metal.** raylib still creates the window, handles input and sound and owns an OpenGL context, but with the Metal renderer nothing on screen comes from OpenGL:
  - *The game picture.* A view with a Metal layer lies over the window's content (`ps2x_metal_window_attach` in `gs_metal_device.mm`). The renderer thread draws each presented frame straight into it: from the scaled render target above 1x (nothing is read back), from the frame converted out of GS memory at 1x.
  - *The F1 menu, its windows and the runtime's debug panel.* A second, transparent Metal layer above the picture (`ps2x_metal_ui_attach`). The main thread draws Dear ImGui's triangles into it with its own command queue; the window server blends the two layers. The game picture keeps coming from the renderer thread while a menu is open. `ps2_ui.h` has the small interface: `ps2xUiEnd()` replaces `rlImGuiEnd()` and draws through Metal or, elsewhere, through OpenGL as before.
  - *The launcher.* The same interface layer, opaque; its animated background is drawn with Dear ImGui draw commands instead of raylib's.
  - *Camera smoothing (`PS2X_SMOOTH`) and frame interpolation (`PS2X_INTERP`).* The main thread composes these pictures itself and draws them into the game layer with Metal. The interpolation's passes (luminance, block motion estimation, vector median, in-between picture) are Metal fragment functions with the same arithmetic as the OpenGL ones.
  - *Screenshots* (`PS2X_SHOT` and its variants, the remote-control `shot` command) are saved from the frame's pixels, at the renderer's internal resolution, while the window is still drawn. Hidden test windows use the same path: the renderer hands back the frame and nothing is drawn.
  - *Window covered or minimised:* nothing is drawn (a drawable would take a second to arrive); the game keeps running.
- **What OpenGL still does.** raylib clears and swaps its own framebuffer once per window frame. That framebuffer lies under the Metal layers and is never seen. Skipping it would mean taking over raylib's frame timing and input polling; not done.
- **Switches.** `PS2X_METAL_UI=0`: the interface, the smoothing and interpolation modes, screenshots and hidden windows go through OpenGL again, and the window falls back to the OpenGL path while a menu is open (the behaviour before this change). `PS2X_METAL_WINDOW=0`: the whole window through OpenGL. Both also apply to the launcher.
- **Not on Metal:** `PS2X_SHOT_WINDOW` (a copy of the OpenGL window framebuffer) has no Metal counterpart; `BLACKKAT_DEBUG_SHOT` saves the interface layer alone (the menu over black); `PS2X_RD` is a feature of the Vulkan renderer. The Vulkan and OpenGL GS renderers remain selectable and use the OpenGL window path as before.
- **Measured** at 3x internal resolution with a 60 frames per second target in the first sailing mission, where the renderer thread is the limit: about 57 game frames per second with the Metal window against about 52 with the OpenGL window (four 5-second intervals each: 58.7, 58.0, 54.3, 71.2 against 52.8, 47.8, 55.4, 50.5). Measured before the interface moved to Metal; not repeated since.
- **Checked** with visible 640x448 test windows (`PS2X_TEST_WINDOW=background`: shown without focus, on top), captured by window number: the game picture; the F1 menu over the running picture, and the picture alone again after F1; the picture with camera smoothing; the picture at 3x with a 1920x1344 screenshot taken at the same time; frame interpolation at 120 presents per second (its dumped in-between picture lies between the two frames: mean difference 3.4 and 2.2 against 5.5 between the frames); the launcher. Hidden windows: screenshots at 1x and 3x, the launcher drawn by Metal and by OpenGL side by side (no visible difference), the OpenGL renderer and `PS2X_METAL_UI=0` unchanged. `PS2X_METAL_WINDOW_DUMP=<file.ppm>@<n>` saves what the renderer drew into the window at its n-th present, `PS2X_METAL_UI_DUMP=<file.ppm>@<n>` the interface layer's n-th frame.
- Tested in the menus, the loading screens and the first sailing mission, at 1x to 4x, in runs of 80 seconds (memory use stayed level between 45 s and 80 s). Not tested: areas past the first mission, long sessions, save states, movies, resizing the window or going full screen while a menu is open, a second monitor.
- `PS2X_METAL=OFF` at configure time builds without it.
