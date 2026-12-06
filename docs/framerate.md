# Frame rate

The game is written for 30 frames per second. The F1 menu, **Frame rate**, offers 30 (the game untouched), 60, 90, 120, 144, 240 and Unlimited; all but 30 are experimental. **F6** switches between 30 and the last other choice while playing. The choice is saved in `debug_menu.ini`.

```bash
BLACKKAT_FPS=120 blackkat --play --metal        # or 60, 90, ..., unlimited
BLACKKAT_60FPS=1 blackkat --play --metal        # the same as BLACKKAT_FPS=60
```

The environment variable wins over the saved choice for that run. Use the Metal renderer.

## Frame pacing at 30 frames per second

Two runtime changes keep each picture on screen for the same time. Both are on by default.

**Present sync** (`PS2X_PRESENT_SYNC`, patch 0005, `ps2_runtime.cpp`). The window used to present on raylib's own 60 Hz timer, which was not locked to the emulated vertical blank. The two clocks drifted in phase, so a 30 fps game frame was sometimes latched once or three times instead of twice and stayed on screen about 17 or 50 ms instead of 33. That showed as stutter, plainest on load and map screens with a small steady loop. Now, at the 60 presents per second cap with the game's 60 Hz vertical blank, the picture is latched half a blank after each emulated blank. The Metal window also holds each present for at least most of a blank (`presentDrawable:afterMinimumDuration:`), so every picture gets the same number of display refreshes.

- `PS2X_PRESENT_SYNC=0` turns it off.
- `PS2X_PRESENT_SYNC_OFFSET_MS=<ms>` (0 to 16) moves the latch point after the blank; the default is half a blank.
- It applies only at the 60 presents per second cap with a 60 Hz blank and no `PS2X_INTERP` pacing, so it does not act at the other frame rates below.

**Full-frame deinterlace** (`PS2X_DEINTERLACE`, patch 0003, `gs_cpu_backend.cpp`). In interlaced field mode the runtime used to show one field's rows per blank, line-doubled (even rows, then odd rows), so a still picture shook up and down. When the displayed buffer holds a whole frame (more rows than one field), it is now shown as that frame, as a TV weaves the two fields.

- `PS2X_DEINTERLACE=weave` is the default; `PS2X_DEINTERLACE=field` restores the old way.
- Field-sized buffers and frame mode (FFMD=1) are shown as before either way.
- The log prints which mode is used at start (`[gs] interlaced field-mode frames: ...`).

## How the game keeps time

The game counts time in vertical blanks of 1/60 s. These variables belong together (the game sets them in `FUN_00188e38`, `FUN_001012d0` and `FUN_00188fe8`):

| Address | Type | Meaning | At 30 (the game's choice) | The game's own 60 set |
| --- | --- | --- | --- | --- |
| `0x00330D68` | s32 | vertical blanks per second | 60 | 60 |
| `0x00330D6C` | s32 | game frames per second | 30 | 60 |
| `0x00330D70` | float | the same | 30.0 | 60.0 |
| `0x00330D88` | s32 | vertical blanks per game frame | 2 | 1 |
| `0x00330D94` | float | the same as a float | 2.0 | 1.0 |
| `0x00330D98` | float | the float above times the time scale | 2.0 | 1.0 |
| `0x00723220` | float | time scale (1.0; the game changes it itself) | 1.0 | 1.0 |
| `0x007233B4` | float | frames per second / time scale | 30.0 | 60.0 |
| `0x00723308` | float | seconds per game frame | 1/30 | 1/60 |
| `0x0072339C` | float | seconds per vertical blank | 1/60 | 1/60 |
| `0x00330D58` | s64 | vertical blanks so far, times 100 (interrupt handler) | | |
| `0x00330D60` | s64 | the game's clock: blanks counted by game frames, times 100 | | |

`FUN_00188e38` sets the 60 column at start-up; `FUN_001012d0` then selects the 30 column. The frame limiter is `FUN_00188f60`: it polls the blank counter and reports how many frame periods have gone by.

The integer at `0x00330D88` is used all over the game: timers subtract it, per-blank speeds are multiplied by it, durations are written as "blanks per second times seconds". So the game steps in whole sixtieths of a second, and 60 frames per second is the highest rate it can express by itself.

The public PCSX2 "60 FPS" patch for SLUS-20365 (marked beta) writes two of these variables (`0x00330D88` = 1 and `0x00723308` = 1/60). The first version of this port's 60 mode did the same; the others then stay at their 30 values. The port now writes the whole set.

## How other rates work

- **Finer vertical blanks.** The emulated vertical-blank rate is raised to a multiple of the target near 1000 per second (960 for 60, 120, 240 and Unlimited; `ps2x_set_vblank_hz` in the runtime). Only the interrupt rate changes: EE cycles per second, timers, the IOP and sound keep their rates.
- **Frame limiter.** The port's version of the vsync poll (`0x188F60`) waits the matching number of fine blanks per frame (16 for 60, 8 for 120, 1 for Unlimited). A frame that misses its slot is late by about a millisecond, not by a whole 1/60 s.
- **Step from measured time.** At every frame start the port writes the table above from the time the frame before it took. The float values take any step. The integer gets the whole sixtieths that have gone by: 1 every frame at 60, 0 and 1 in turn at 120. Timers and per-blank code therefore keep real time and move in 1/60 s steps. The step never exceeds 1/30 s; below 30 frames per second the game slows down as it always did.
- **Camera.** Five camera functions use the integer for movement or for turning seconds into frames (`0x103B78`, `0x103D48`, `0x108860`, `0x1053D8`, `0x105920`). Each is wrapped: it runs with a count of 1 and gets the frame's real length through its argument, the camera's follow rate or the blanks-per-second value. Without this the camera would move in 1/60 s steps under a ship that moves every frame.
- **One integer timer** (`FUN_0020d758`) adds `(int)(blanks as float)` per frame, which is 0 for any frame shorter than 1/60 s. Its wrapper hands it the whole blanks.
- **Game clock.** `FUN_00188ef0` adds the integer blank count to the clock at `0x00330D60` (hundredths of a blank) every frame, so above 60 it moved only on some frames. Its wrapper adds the frame's real length in hundredths, carrying the remainder.
- **Integer frames per second** (`0x00330D6C`) holds the selected rate instead of the measured one; with Unlimited, an average that changes at most every two seconds. Camera code (`FUN_001062f8`) counts frames against a quarter of it, once with an equality test.
- **Fixed 1/30 steps.** The level fade in `FUN_0020d758` (obj+0x19048) gets 1/30 minus the frame's real length added back before the game subtracts its 1/30. The D-pad menu slider in `FUN_00210288` (obj+0x1CC) has its change per frame scaled to the frame's length.
- **Screen particles** (`FUN_0022a540`) multiply their velocity by the integer count; the wrapper runs them with a count of 1 and velocities scaled by the frame's length.
- **Movies** pace themselves on 60 vertical blanks per second. A selected rate is suspended from a movie's start until half a second after its last decoded picture.
- **Window.** Up to 60 the window presents 60 times per second; above, at the display's refresh rate (`ps2x_set_present_fps`).
- **Renderer.** As before at 60: the water readback is one frame late and the renderer samples its render targets directly (see below).

Code: `fpsFrameStarts`, `blackkatVsyncPoll`, `blackkat60Fps` and the wrappers after it in `src/overrides/blackkat_slus_20365.cpp`.

## Measured with the new rates

First sailing mission, M4 Max (120 Hz display), Metal, 1x internal resolution, hidden test window.

| Rate chosen | Game frames per second | Frames on time | VU1 worker busy | Renderer thread busy |
| --- | --- | --- | --- | --- |
| 60 | 59.98 | 300 of 300 in 5 s | 79% | 63% |
| 120 | about 65 | none | 90% | 71% |
| Unlimited | about 65 | not applicable | 90% | 72% |

Above about 65 frames per second this scene is limited by the VU1 worker thread (see [performance.md](performance.md)), not by the frame-rate code: the game thread spends most of its time waiting for it.

Game speed, measured by driving the game through the remote control ([remote-control.md](remote-control.md)): sails set for 5 s, then the ship's position every 2 s; then the camera stick held for 2 s.

| Rate chosen | Ship distance per 2 s (three intervals) | Camera turn in 2 s | Game clock |
| --- | --- | --- | --- |
| 30 | 26.3, 27.6, 27.9 | 181 degrees | 60.0 blanks/s |
| 60 | 25.2, 26.6, 27.3 | 164 degrees | 60.0 |
| 120 (ran at about 64) | 25.6, 27.5, 27.8 | 164 degrees | 60.0 |
| Unlimited (ran at about 64) | 25.4, 27.3, 27.7 | 166 degrees | 60.0 |

The ship is within 5% of the 30 fps run in every interval and within 2% in the last one. The camera turns about 10% slower than at 30 at every other rate. The game clock keeps real time at every rate.

## Emulated CPU speed

The game thread is held to the emulated PS2 clock: executed game code is charged PS2 cycles, and when it gets ahead of real time it waits. At 60 frames per second that wait sat in the middle of a frame, between the game finishing a batch of work and handing the next batch to VU1.

`PS2X_EE_OVERCLOCK=<percent>` (or F1, Frame rate, Emulated CPU speed) charges executed game code fewer cycles: 200 means the emulated main CPU gets twice as much done per unit of emulated time. Waiting is not scaled, so timers, vertical blanks and sound keep their real rates. "Automatic" (the default) is 100% at 30, 200% at 60 and in proportion above (400% at 120, at most 1000%, which Unlimited uses).

| At 60 frames per second | 100% | 200% |
| --- | --- | --- |
| One-vsync frames in 5 s | 287 of 300 in this run (298 in an earlier one) | 300 of 300 |
| Game thread, time in its vertical-blank wait | 0 ms per second | about 105 ms per second |
| Game thread processor use | 31% of a core | 63% of a core |

The extra processor use is the game's own wait loop: it polls for the vertical blank, and the faster emulated CPU runs that loop more often. Above 200% was not measured. A game that times something with a delay loop would see that delay shrink; none was noticed in the first sailing mission.

## What held it below 60

Setting the two variables alone gave 45 to 49 game frames per second on an M4 Max, although no thread was fully busy. A sample of the game thread showed where it stopped:

| Game thread | Share of its time |
| --- | --- |
| waiting for queue space on the VU1 worker | 45% |
| waiting for the Graphics Synthesizer in a GS-to-memory readback | 25% |
| running game code | about 27% |

The readback is the water: once per frame the game downloads a 64x64 block (16,384 bytes) of the rendered reflection through VIF1 and uses it as a texture. A readback has to see everything drawn before it, so the game thread waited for the VU1 worker and the renderer to finish all queued work, every frame. With that stop in the frame, game code, VU1 work and rendering ran one after the other instead of side by side.

## Deferred readback

`PS2X_VIF1_READBACK_LAG=1` removes the stop. The 60 fps mode turns it on (and off again with the mode); `PS2X_VIF1_READBACK_LAG=0` keeps the exact behaviour.

- The game gets the bytes that the same request (same destination address, same size) produced the last time. The new readback is queued in order behind the drawing it belongs to; the renderer thread fetches it when it gets there, and its result serves the next request.
- The first request for a destination, and any request after a short read, still waits.
- Effect on the picture: the water reflection texture is one game frame old (1/60 s in this mode).
- The 60 fps mode also lets the renderer sample its render targets directly (`ps2x_set_gs_rtt`, see [performance.md](performance.md)); that changes the first and last pixel column of the water.
- The non-waiting fetch exists for the GPU renderer (OpenGL and Metal). Other renderers fall back to a waiting fetch on the GS stage thread.

Code: `deferReadback`, `runReadback` in `ps2_vu1_async.inl`, the call in `PS2Memory::writeIORegister` (VIF1 channel, direction "to memory"), `GSGpuBackend::ConsumeLocalToHostAsync` and `ps2x_gs_readback_async` in the GS frontend.

## Measured at 60 (first version of the 60 mode)

First sailing mission, M4 Max, 1x internal resolution, hidden test window, 80-second runs.

| Setup | Game frames per second | One-vsync frames in 5 s | VU1 worker busy | Renderer thread busy |
| --- | --- | --- | --- | --- |
| default (30 fps) | 30.00 | none: all frames take 2 | 40% | 43% (Metal) |
| `BLACKKAT_60FPS=1`, readback waiting, Metal | 48 | 221 of 241 | 64% | 67% |
| `BLACKKAT_60FPS=1`, Metal | 59.6 to 59.9 | 298 of 300 | 80% | 82% |
| `BLACKKAT_60FPS=1 PS2X_VU1_THREAD_MAXJOBS=16`, Metal | 60.00 | 300 of 300 | 80% | 84% |
| `BLACKKAT_60FPS=1`, OpenGL | 54 | 250 of 273 | 87% | 99% |

These rows were measured before the renderer changes in [performance.md](performance.md); with them the Metal renderer thread is 67% busy at 60 and the VU1 worker (79%) is the thread closest to its limit. With OpenGL the renderer thread was the limit at 60 (not measured again). Slower Macs, heavier scenes and higher internal resolutions were not measured.

"At 60: queue a whole frame ahead" in the Frame rate menu is the same as `PS2X_VU1_THREAD_MAXJOBS=16`. `PS2X_VU1_THREAD_MAXJOBS` is how many VU1 jobs the game thread may queue ahead (default 8, about half a frame here). 16 removed the last two-vsync frames. The upstream note on this setting says that 32 let the game run more than a frame ahead and showed single frames drawn from a wrong view, so 16 is not the default; it was not checked for that fault.

## Not known

- Whether the game logic is correct at every step length everywhere. Checked: ship speed, camera turn rate and the game clock in the first sailing mission (table above), menus, loading.
- Code with per-frame constants that do not go through the timing variables. One was seen (`FUN_0020d758` subtracts a fixed 1/30 from a value each frame); such code runs faster at higher rates. How many there are is not known.
- Everything driven by the integer blank count moves in 1/60 s steps above 60: on-screen display animations, timers, effects. Only the camera functions listed above were changed.
- A movie that starts while a rate is selected (a cutscene in the middle of the game). The start-up movies were checked: they play before the rate is applied.
- On-foot areas, cutscenes and long sessions at any rate above 30.
- Rates above about 65 in a heavy scene: not reached on this Mac, so not seen.
- `BLACKKAT_120FPS=1`, `PS2X_SMOOTH=1` and `PS2X_INTERP=1` are different things: they present interpolated or camera-warped pictures of a 30 fps game.
