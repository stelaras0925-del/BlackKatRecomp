# Patches

## `ps2recomp-series/` (what the build uses)

`tools/apply_patches.sh` applies these to `third_party/PS2Recomp` at the pinned commit, in the
order listed in `ps2recomp-series/series`. Together they are the exact PS2Recomp tree the port is
built and tested with. Each patch owns a set of files; no file appears in two patches.

| Patch | Files |
|---|---|
| `0001-recompiler-codegen.patch` | `control_flow_emitter.cpp` (REGIMM 64-bit branches), `ps2_runtime_macros.h` |
| `0002-iop-sound.patch` | IOP emulator/kernel/memory (SPU2 ADMA output, hardware voices, Gaussian interpolation, native SNDDRV mixer, quantum 32, ADMA pacing, short-gap concealment, ADMA sample-1 crossfade, CGR-7 locked host pitch + wall-clock IOP catch-up, ~5 Hz DC blocker, tighter post-underrun declick cap, IOP kernel savestate hooks) |
| `0003-gs-cpu-gpu.patch` | GS frontend (incl. the Vulkan backend selection, draw-list hooks, and GS savestate pack/unpack), CPU backend, GPU backend (`gs_gpu_backend.inl`), GIF arbiter, draw tagging (`gs_drawtag.inl`), widescreen HUD (`gs_wshud.inl`, with menu-panel centring) |
| `0004-vu1-vif1.patch` | VU1 core/JIT (`ps2_vu1_native.inl`, M3, later JIT helper/speed-up work), async VU1 thread (`PS2X_GS_STAGE_PIPE` default off; `PS2X_VU1_THREAD_MAXJOBS` default 8, was 32; `PS2X_VU1_KICKLOG` / `PS2X_VU1_KICKDUMP` / `PS2X_VU1_MTXLOG` debug logs), VIF1 interpreter; `runtime/ps2_vu1_fast.h`: arithmetic and registry for hand-written native versions of VU1 microprograms (`PS2X_VU1_PROGS`, default on, `=0` off; the functions themselves are game code, `src/overrides/blackkat_vu1_progs.cpp`) |
| `0005-ee-core-ipu-sched.patch` | EE scheduler (incl. CGR-7 `iopCatchupToWall`), `ps2_memory.cpp` (IPU glue, SPR chain DMA, timer batching), `ps2_runtime.cpp` (F8/F9 poll, optional `PS2X_SMOOTH` / `BLACKKAT_120FPS` present pan, `PS2X_RD` re-rendered 120 fps in-betweens presenter, override trampoline that defers EE checkpoints inside host overrides: `PS2X_OVR_ATOMIC`, default 64, 0 = off), `game_overrides.cpp` (runtime stub bindings are not wrapped by that trampoline), `PS2X_IRQLOG`, `ps2_pad.cpp` (Right Ctrl as R3; I/K/J/L as the right stick for keyscript camera orbit; `ps2xPadSetKeyboardBlocked` for the debug menu; configurable key and controller bindings, `ps2xPad*Key` / `ps2xPad*Button`, with the old layout as the default), `ps2_ipu.inl` |
| `0006-vulkan.patch` | Vulkan GS backend (`PS2X_GS_BACKEND=vulkan`): `gs_vk_backend.cpp`, `gs_vk_render.inl`, `gs_vk_vram.inl` (`begin()` waitAll, mid-frame kick semaphore chain), FBA second pass, depth as z/2^32, ATE, wideLines for 1 px lines, newest-written RTT alias wins for overlapping 0x46 widths (`PS2X_VK_RTT_ALIAS=0` restores the old rule; `PS2X_VK_ALIASLOG=1` logs it), 17e keep-hi-res is opt-in (`PS2X_VK_RTT_KEEP17E=1`), upload hash log stays behind `PS2X_VK_RTTLOG`, `gs_drawlist.inl`, RD re-render of in-between frames (`PS2X_RD`, shadow targets, jump/hidden cuts, async L2H, `PS2X_RD_SPIKE` / `PS2X_VK_SPIKE` detectors, vertex shader `gs_vk_draw_rd.vert`), shaders `shaders/gs_vk_*` (compiled with glslangValidator), `ps2xRuntime/CMakeLists.txt`, `gs_backend.h`, `gs_types.h` |
| `0007-savestate-rtc.patch` | Save states (`ps2_savestate.h` / `.cpp` / `ps2_savestate_ee.inl`), CDVD savestate hooks (`iop_cdvd.cpp`), `sceCdReadClock` JST (UTC+9) in `CD.cpp` |
| `0008-macos-host.patch` | `ps2_host_platform.h` (executable path on Linux and macOS). `ps2_ui.h`: where the host interface is drawn (`ps2xUiEnd()` in place of `rlImGuiEnd()`: OpenGL, or a Metal layer over the Metal game window), used by `ps2_debug_panel.cpp` and by the game's launcher and F1 menu; the Metal side (interface layer, main-thread drawing of composed pictures, the interpolation passes) is in `gs_metal_device.mm`. Metal device layer for the GPU renderer: `gs_metal_device.h`, `gs_metal_device.mm` (`PS2X_GS_BACKEND=metal`; the renderer side is in `gs_gpu_backend.inl`, the selection and `PS2X_GS_COMPARE` in `gs_frontend.cpp`, both 0003; the build wiring in `CMakeLists.txt`, 0006). The rest of the macOS port is inside the patches that own each file: CGL context in `gs_gpu_backend.inl` (0003), sse2neon include and the x86-64 guard for the native blocks (0004), `ps2xGlfwWindow()`, evdev rumble guard and macOS paths (0005), MoltenVK portability extensions and the `OpenGL.framework` link (0006), `st_mtimespec` and the macOS save-state directory (0007). See [docs/macos.md](../docs/macos.md). |

```bash
tools/apply_patches.sh            # apply (skips patches that are already applied)
tools/apply_patches.sh --check    # dry run; exit 2 if something is pending, 1 on a conflict
tools/apply_patches.sh --reset    # back to the pinned commit (asks first; -y to skip the question)
```

CMake runs `--check` at configure time (`-DBKR_APPLY_PATCHES=OFF` turns that off) and stops with
a message if the series is missing.

### Refreshing the series after changing the submodule

From `third_party/PS2Recomp`, for a tracked file `git diff --full-index -- <file>`, for a file the
series adds `git diff --no-index --full-index -- /dev/null <file>`, appended to the patch that owns
that file. Then check on a clean copy: `tools/apply_patches.sh --reset -y && tools/apply_patches.sh`.

## `ps2recomp-*.patch` and `blackkat-*.patch` in this directory (history only)

These are the per-feature diffs written while the work was done. Many were made against an
intermediate state of the submodule (or with `third_party/PS2Recomp/` path prefixes), several
overlap or supersede each other (e.g. the SPU2/ADMA patches were regenerated, the VU1 native JIT
went through M2 and M3), and a few changes are in no single patch (e.g. `ps2_gif_arbiter.cpp`).
Applied in commit order on the pinned commit, 32 of 45 fail. They are kept as a record of what each
change was for; do not apply them. `blackkat-*.patch` describe changes to this repository's own
`src/` and are already committed.
