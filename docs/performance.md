# Performance notes

Measured on an M4 Max in the first sailing mission, Metal renderer, 1x internal resolution, hidden test window. "Busy" is the share of wall time a thread spends working.

## Where the time goes at 60 frames per second

| Thread | Busy | What it does there |
| --- | --- | --- |
| Game thread (recompiled game code) | about 30% | Mostly waits: for queue space on the VU1 worker, for the next vertical blank. |
| VU1 worker | 79% | 64% of its samples are inside generated VU1 code; `commitReadyPipelines` 5%, VIF1 unpacking 5%, thread-local lookups (`_tlv_get_addr`) 3%. Throughput 215 million VU1 cycles per busy second; a real VU1 runs 295 million per second. |
| GS stage (GIF packets to draw calls) | 16 to 18% | |
| Renderer thread (GS on the GPU) | 67% | Waiting for the GPU in read-backs, texture decoding, copying render targets to and from GS memory. |

The VU1 worker is now the thread closest to its limit.

## Done

| Change | Effect |
| --- | --- |
| `GS::vertexKick` called `getenv("PS2X_SS_BLITLOG")` on every state change; it is read once now. | That lookup was 20% of the GS stage thread's samples. GS stage busy at 60 fps: 32 to 36% before, 16 to 18% after. |
| At 60 fps the renderer samples its own render targets directly when the game uses one as a texture, instead of reading it back to GS memory, decoding it on the CPU and uploading it again (`PS2X_GS_SCALE_RTT`, already the rule above 1x). The rule now also accepts a texture declared larger than the target when the batch only samples inside it: the game copies its 640x448 back buffer to the display as a 1024x512 texture every frame. | Texture decodes per 5 s: 1,122 before, 208 after. Renderer thread busy at 60 fps: 82 to 84% before, 67% after. |
| Vertices are written straight into the batch array in `appendDraw` instead of one `vector::insert` per vertex. | `appendDraw` plus the insert were about 10% of the renderer thread's samples. Not measured separately. |

The direct sampling changes the picture slightly. Compared with itself, on against off, over 3,894 presents: 0.52% of displayed pixels differ, 0.17% by more than 8 of 255. The larger differences are the first and last pixel column of the water: the ripple pass samples just outside the 640-pixel-wide source there; the exact path reads what GS memory holds at those addresses, the direct path repeats the edge pixel. `PS2X_GS_SCALE_RTT=0` keeps the exact path at any frame rate; at 30 fps and 1x it is not used unless `PS2X_GS_SCALE_RTT=force` is set.

`PS2X_GS_COMPARE_RTT=<value>` (with `PS2X_GS_COMPARE`) creates the shadow renderer with that `PS2X_GS_SCALE_RTT` value, for this kind of self-comparison.

## VU1 code generator (arm64)

The VU1 worker is the thread that limits the frame rate above 60 (see [framerate.md](framerate.md)). A profile of its generated code (`PS2X_VU1_PERFMAP=1` with `PS2X_VU1_JITDUMP=<dir>` now also work on arm64: a perf map, each block's code and a per-pair offset list) showed where a block spends its time: 39% in the upper instruction (mostly the multiply-add family), 16% in the lower, 23% in the per-pair tail (cycle count, due checks) and 15% in the shared stall loop. One VU1 instruction pair costs about 100 host instructions.

Changes, measured with the frame rate set to Unlimited in the first sailing mission (Metal, 1x), where the VU1 worker is about 90% busy:

| Change | VU1 cycles per busy second | Game frames per second | Switch to turn it off |
| --- | --- | --- | --- |
| before | 213.6 million | about 66 | |
| ACC is not normalised again before a multiply-add: every instruction that writes ACC already stores a normalised value, and the normalisation sat on the ACC-to-ACC dependency chain | 223.8 million | about 68.7 | `PS2X_VU1_NATIVE_ACCNORM=1` |
| the cycle counter lives in a register (x26) and is only stored, not reloaded, on every pair | 233.8 million | about 72.4 | `PS2X_VU1_NATIVE_CYCREG=0` |
| a second base register (x24) for the scheduler fields that an immediate offset cannot reach, and the rarely taken calls of a pair (commit, PATH1 progress, flag hand-off of a dead-flag FMAC) moved behind the block so the usual path has no taken branch | 253.3 million | about 77.8 | `PS2X_VU1_NATIVE_FARBASE=0`, `PS2X_VU1_NATIVE_COLD=0` |
| the FMAC constants, ACC and the pending sticky bits of dead-flag FMACs stay in registers across a block (reloaded or flushed around helper calls) | 258.1 million | about 79 | `PS2X_VU1_NATIVE_REGS=0` |

Together: 21% more VU1 cycles per second. Run-to-run variation is about 2%. The second base register alone, in its first version (which did not reach the cycle counter), measured nothing: removing instructions that only build an address does not help on this processor; shortening dependency chains and removing taken branches does.

Each step was compared against the reference path with `PS2X_VU1_BC_CHECK=1` (every VU1 program run twice, state compared): 1,020,000 runs, 0 mismatches, each time. `PS2X_VU1_NATIVE_BREAK=1` is a self-test for that check: it leaves the register copy of ACC stale on purpose.

## Native VU1 programs

A hand-written host version of a microprogram skips the per-instruction bookkeeping altogether and is bit-identical to it. Two are done: 0x0540 and the lit draw 0x2C18, together about 45% of the VU1 work; each runs about 5 times faster than the generated code. With the frame rate set to Unlimited in the first sailing mission (Metal, 1x): 76 to 97 frames per second, VU1 cycles per busy second 262 to 346 million. On by default (`PS2X_VU1_PROGS=0` turns it off). How the arithmetic is matched and checked: [vu1.md](vu1.md).

Threads with the frame rate at Unlimited, sampled for 8 seconds in the first sailing mission (running = on a CPU core; the rest is waiting):

| Thread | Running, native programs off (76 fps) | Running, on (about 95 fps) | What it waits for with them on |
| --- | --- | --- | --- |
| Renderer | 51% | 70% | GPU read-backs 29.5%; 0.6% without work (25% before) |
| VU1 worker | 87% | 79% | 15% without a job, 5% for the stage after it |
| Game thread | 35% | 44% | 56% for the VU1 worker to take its transfers |
| GS stage | 23% | 28% | 65% without work, 7% for room in the renderer's queue |
| Main thread | 6.5% | 8% | 63% for the renderer to hand over the frame, the rest pacing |

So the renderer thread is now the one without slack: its CPU work plus its waits for read-backs fill it. How busy the GPU itself is was not measured.

`PS2X_GS_GPU_STATS=1` prints, every 5 seconds, who asked for each read-back (GPU to GS memory) and each upload (GS memory to GPU): `[gs:gpu:readback] <times>, <pixels>: <reason>: target page ...` and `[gs:gpu:upload] ...: target page ..., <what made it stale>`.

## Found, not done

- **The back buffer changes shape twice per frame.** The game draws its reflection view into the memory at frame-buffer page 70 as a 256x256 target, then the main view into the same memory as a 640x448 target. Each switch copies the old target from the GPU to GS memory and the new one from GS memory to the GPU: per game frame about 740,000 pixels read back (2.6 full frames) and 4.5 uploads, although the game overwrites the whole target right after. Skipping the copy when the next draw is a full clear would remove most of the renderer thread's GPU waits (23% of its samples before the direct-sampling change, not measured after) and conversion work. It needs care: anything that reads the memory before it is fully redrawn has to see the old content.
- **The display buffer (page 0, 16-bit) is read back in full every frame.** The caller that was not identified before was the palette load: every TEX0 write reaches the renderer's `LoadClut`, also for textures without a palette, whose palette address is 0, the memory of the display buffer. The renderer made that memory current each time. It now does so only when the palette is really read (an indexed texture format with a load request); `PS2X_GS_CLUT_RESOLVE_ALWAYS=1` is the old rule. This alone gains nothing at 1x: the same read-back then happens in the present, which converts the shown frame out of GS memory (see "Presentation at 1x" below). Removing it means presenting from the render target.
- **Read-backs per game frame** in the first sailing mission (1x), from the `[gs:gpu:readback]` lines: the display buffer for the present (640x448); the back buffer at page 70 when it changes from the main view to the reflection view (640x448) and back (256x256); the target at page 350, used as a texture (256x256) and read by the game through a GS-to-host transfer (64x64, the game thread waits for it); and every other frame the target at page 382 (256x256). Together about 740,000 pixels and 5.5 waits for the GPU per frame. The targets at pages 70 and 350 both change shape twice per frame and are uploaded again each time (`[gs:gpu:upload]` lines).
- **VU1 pipeline commits.** The generated code calls back into C++ whenever a delayed result becomes due: 11.4 million calls per second at 60 fps (8.1 million flag results from arithmetic, 3.4 million divide results), one call per 15 VU1 cycles, none of them wasted. The call, `commitReadyPipelines` and its thread-local reads together are about 12% of the worker's samples. Still open: committing the two common cases inside the generated code.
- **VU1 operand normalisation.** Every FMAC normalises its two source operands (12 instructions each). A register that an FMAC in the same block wrote is already normalised; a per-block analysis could skip those. Not done.
- **VU1 registers in memory.** Every VF register is loaded and stored around each instruction. ACC is now kept in a register; the same for the hottest VF registers of a block would shorten more dependency chains. Not done.
- **VU1 code generator.** 215 of a possible 295 million cycles per second. The generated code still does per-instruction bookkeeping (ready slots, stall test, flag pipeline) that a block-level analysis could remove where it is provably not needed. Largest possible gain, largest job.
- **Thread-local lookups on macOS.** `_tlv_get_addr` is 3% of the VU1 worker. Passing the state as a pointer instead of reading `thread_local` variables in the block loop would remove it.
- **One queue entry per primitive** between the GS stage and the renderer thread (about 2 million per second at 60 fps). The draw-list path that the Vulkan renderer uses (`PS2X_DRAWLIST=2`) sends one entry per run of primitives; it was not measured with Metal.
- **Presentation at 1x.** Above 1x the Metal window is drawn straight from the render target (done, see [macos.md](macos.md)). At 1x the shown frame is still converted out of GS memory on the CPU and uploaded as a texture: about 6% of the renderer thread at Unlimited.
