# VU1 in this game: what it runs and how the runs relate

Measured in the first sailing mission (NTSC-U SLUS-20365) on the macOS port. Other scenes may differ. See [performance.md](performance.md) for the cost of the generated code and [framerate.md](framerate.md) for why the VU1 worker limits the frame rate.

## The job

VU1 turns the game's models into the screen-space triangles the Graphics Synthesizer draws. The game puts packed vertex data, matrices and small programs into a display list; VIF1 unpacks a batch into VU1's 16 KB data memory and starts a program; the program transforms the batch, builds a draw packet in data memory and sends it with XGKICK. Then the next batch.

## Per frame

- About 1,600 to 1,900 program runs and about 3 million VU1 cycles. The 16 "jobs" per frame in the worker statistics are queue entries; each holds many runs.
- The usual pattern is a set-up run followed by one draw run (sometimes two): `set-up, draw, set-up, draw, ...`.
- The same code image (0x4000 bytes) holds all programs; 17 different entry points were seen in one frame.

## Data memory layout (in 16-byte words, "qwords")

| Qwords | Use |
| --- | --- |
| 0x000-0x01F | Header: matrices and parameters unpacked by VIF1. The set-up program writes its result to 0x010-0x013. |
| 0x014-0x20B and 0x20C-0x3FF | Two input buffers. VIF1's TOP register alternates between 0x014 and 0x20C from one batch to the next (double buffering), so on a PS2 the next batch can be unpacked while the current one runs. |
| inside the same buffers | The draw packet a program builds for XGKICK. |

## The programs

Static look at the code reachable from each entry point (instruction pairs, loops, kinds of instruction) plus what a run touches. "Share" is the share of VU1 cycles from the dependency measurement.

| Entry | Runs per frame | Share | What it is |
| --- | --- | --- | --- |
| 0x0000 | about 640 | 1.8% | Set-up: loads two 4x4 matrices (8 loads), multiplies them (multiply-adds) and stores the product in 0x010-0x013. 66 cycles. No draw output. Needs nothing from earlier runs. |
| 0x0278, 0x0368 | 18, 11 | small | Set-up variants of the same shape, also writing 0x010-0x013. The draw program 0x19D0 that follows them takes registers over from them. |
| 0x2C18 | about 340 | 43% | Lit draw with a clipping fallback (see below): 605 pairs reachable, 10 loops, 8 computed jumps, 8 divides, 7 CLIP instructions, 11 flag tests, 4 XGKICK sites. About 110 qwords unpacked per run, 2,700 cycles per run. |
| 0x3090 | 3 | 2.7% | A variant of the clipping draw (576 pairs, same structure). |
| 0x1EE0, 0x2460, 0x26F0, 0x2190 | 24, 12, 4, (not in the dumped frame) | 14%, 6%, 2%, 5.5% | Large batches: 400 to 550 qwords unpacked into 0x020-0x264, output written to 0x2A9-0x3DD, 15,000 to 20,000 cycles per run. Five loops, shortest 8 pairs, clamps (MAX/MINI). They read tables left by an earlier program (see below). |
| 0x0BD8 | about 300 | 11% | Draw with a 29-pair loop per vertex (17 multiply-adds, 18 multiplies, 10 conversions). 50 qwords in, no clipping path. |
| 0x1318, 0x0540, 0x14D8, 0x0848 | 91, 45, 16, (not in the dumped frame) | 4%, 1.8%, small, 3% | Simple draws: one loop of 12 to 15 pairs per vertex, one or two divides. |
| 0x19D0, 0x1B60 | 68, 6 | 3.3%, small | Draws that write many more qwords than they read (0x08D-0x3ED): they expand their input. |
| 0x10B0, 0x0E50, 0x2988 | 6, 3, 4 | small | Variants of the 29-pair draw. |

Every draw program has the same skeleton: load the matrix from 0x010-0x013, loop over the vertices (transform by multiply-adds, perspective divide, CLIP and a flag test, conversion to fixed point), store into the packet, XGKICK once.

Grouped: the clipping draw is about 46% of the cycles, the large-batch draws about 28%, the simple and medium draws about 23%, set-up about 2%.

## What a run takes over from earlier runs

Measured with `PS2X_VU1_DEPCHECK=1`: each run is first tried on a copy with part of its starting state replaced by junk; a different XGKICK output, different memory written or different registers left means the run depends on that state.

- **Registers:** 7% of the cycles are in runs that need a register an earlier run left (mostly 0x19D0 after its set-up variant).
- **The matrix at 0x010-0x013:** every draw program reads exactly these four qwords. They are written by the set-up program, which depends on nothing earlier. (The test only sees a write that changes the value; the set-up program usually writes the same matrix again.)
- **Tables left by one program for another:** 0x2190 reads 55 qwords and 0x1EE0 12 qwords written by 0x1688 up to 27 and 65 runs earlier; 0x1EE0 reads 6 qwords written by 0x0848; 0x19D0 reads 4 qwords written by 0x0278 / 0x0368.
- **Occasional leftovers:** several draw programs, the clipping draw included, read a qword left by an earlier draw in a minority of runs (0.1 to 0.5 qwords per run on average), up to about 1,050 runs back. What these reads are is not known.
- Nothing a program writes was seen to be needed longer than about half a frame.

## Consequences for splitting the work

- Output order is not a problem: packets can be produced out of order and merged.
- A run needs its own unpacked batch, the four-qword matrix from its set-up run, sometimes a table from a producer program, and occasionally a leftover qword. No fixed cut is provably safe because of the last item; a split has to record what each piece read and redo a piece that read something an earlier, unfinished piece wrote.
- Runs last a few microseconds, so work has to be handed out in chunks of many runs.
- Nearly half of the time is one program (the clipping draw). Making that program cheap helps as much as any split.

## How much input is the same from frame to frame

Each batch's unpacked input was fingerprinted over about three frames (5,200 runs, `tools/vu1_static_share.py`). Share of runs whose input came back in another frame: clipping draw 0x2C18 99.8%, 0x2460 / 0x0540 / 0x26F0 / 0x14D8 100%, 0x19D0 99%, 0x1EE0 73%, 0x1318 49%, 0x0BD8 47%, 0x2190 0%. Weighted by cycles: 80% of VU1's work is on batches whose vertex data does not change between frames. These shares are an upper bound: the script takes a batch's input to be the bytes that differ from the previous run's output, so data that VIF unpacks unchanged over what was already there is not seen, and two different inputs can look the same.

## One program read instruction by instruction: 0x0540

Disassembled with `tools/vu1_disasm.py <dump file> 0x0540 46`. It is a plain vertex transform:

- **Input at TOP** (the batch buffer): qword 0 is the GIF tag for the output packet, its low 15 bits also the vertex count n; then n positions, n colours, n texture coordinates (s, t).
- **Matrix:** qwords 0x10-0x13 (the set-up program's product) are loaded as four columns.
- **Per vertex** (a 12-pair loop that keeps three vertices in flight):
  - clip = column0 * x + column1 * y + column2 * z + column3 (w taken as 1 inside the loop)
  - Q = 1 / clip.w
  - screen.xyz = clip.xyz * Q * (2048, 2048, -32768) + (2048, 2048, 32768), converted to fixed point with 4 fraction bits (FTOI4)
  - texture coordinates = (s, t, 1) * Q; the colour is copied as it is
  - CLIP sets the six outside flags of the vertex (|x|, |y|, |z| against w). If this vertex or one of the two before it has a flag set, the vertex is written with the "do not draw" bit, so the triangle it would complete is dropped, not clipped.
- **Output at TOP + 248:** the GIF tag, then three qwords per vertex (texture coordinates, colour, position), sent with one XGKICK.

So the simple draws never clip: they drop any triangle that reaches outside the clip volume. That suggests the game sends batches near the edge to the clipping program 0x2C18 instead; not confirmed.

As a GPU vertex shader this is: position = matrix * vertex, perspective divide by the hardware, viewport scale and offset as above, texture coordinates and colour passed through. Differences to expect: the PS2 rounds positions to 1/16 pixel by truncation and the GPU rasterises with its own sub-pixel rule; a triangle the program drops would be clipped and drawn by the GPU.

## The largest program, 0x2C18: a lit draw with a clipping fallback

Its hot code is one block of 30 instruction pairs at 0x2D90 (31% of the generated-code time in a profile; the block that stores an unclipped vertex, 0x2F80, is another 3%, the program's prologue 2%). No block of the actual clipping code reached 1.6%. So about 85% or more of this program's time is the ordinary per-vertex loop, and clipping is the rare path. (From one sampled profile; the exact split was not counted per instruction.)

Per vertex the loop does:

- transform the position by the matrix at qwords 0x10-0x13 (as in 0x0540), perspective divide, viewport scale and offset, FTOI4;
- load a normal (signed bytes, scaled by about 1/127), turn it with a 3x3 matrix from qwords 0-2;
- three dot products with light directions (VF8-VF10), clamp at zero, combine with the light colours (VF11, VF13, VF14) and an ambient term (VF12);
- multiply the vertex colour by the light, scale by 1/128, clamp, convert to integers;
- convert the texture coordinates from 4.12 fixed point and multiply by Q;
- CLIP, then test the outside flags of the last three vertices together with a per-vertex "strip restart" flag from the input. If none is set, branch to the short store path (0x2F80) and continue; if only the restart flag is set, skip; otherwise go into the clipping code.

How often each path is taken, counted with `PS2X_VU1_PROFILE_WATCH` over 763,187 runs (24.4 million vertices, 32 per run) while sailing and turning in the first mission:

| Path | Vertices | Runs that take it at least once |
| --- | --- | --- |
| short store path (drawn) | 69.7% | |
| written as "do not draw" because of the restart flag or because it is one of the first two vertices | 30.0% | 96% |
| plane tests (a vertex of the triangle is outside) | 0.32% | 0.49% |
| of those, rejected because all three vertices are outside the same plane | 0.29% | |
| the clipping subroutines (0x3D28, 0x2FB8, 0x3E38) | 0.034% | 0.26% |

So 99.74% of the runs never enter the clipping code. A native version can cover everything up to the plane tests and give the remaining runs back whole.

About 30 floating-point vector operations per vertex. In the generated code each costs 130 to 150 host instructions, because every operation re-checks that the plain float result is the PS2's result.

## Native versions of programs

A microprogram can be replaced by a host function that does one whole run and leaves exactly what the microprogram leaves. On by default; `PS2X_VU1_PROGS=0` turns it off. The launcher has the same switch (Display, Performance: **Native C++ VU1 programs**, config key `vu1_native`); it applies at launch, and `PS2X_VU1_PROGS` in the environment wins over it. Two programs are done: 0x0540 (plain transform) and 0x2C18 (the lit draw, 43% of the VU1 work). The functions run on the CPU, on the VU1 worker thread, with NEON on Apple Silicon; nothing here runs on the GPU.

### The parts

- `runtime/ps2_vu1_fast.h` (PS2Recomp patch 0004): the arithmetic and the registry (`ps2x_vu1_register_program`). Nothing in it is specific to this game.
- The hook in `VU1Interpreter::run`: when a program starts at a registered entry point and the code in micro memory has the registered hash, the function is called; if it returns false, the microprogram runs as before.
- `src/overrides/blackkat_vu1_progs.cpp`: this game's functions. Each is a transliteration of the microprogram, one line per instruction pair, in the same order.

### How the arithmetic is made to match

The existing VU1 (interpreter and generated code, which are compared bit for bit) defines the results. Its rules:

- Operands are normalised first: a denormal becomes a signed zero, infinity and NaN become the largest finite number with the same sign.
- ADD, SUB and MUL are one IEEE single-precision operation; MADD and MSUB are two (product, then sum, never fused). Rounding is toward zero.
- The result is kept as it is when its exponent field is between 3 and 252, or when it is an exact zero (a zero factor, x + -x, x - x). Outside that, the VU1 clamps or flushes the value and derives the flags from an exact calculation.
- A multiply-add also leaves that range when the product does, when the accumulator is very large, or when the sum cancels heavily.
- Inside the range the flags of a lane are simple: zero if the result is zero, sign from its sign bit, never overflow or underflow.

The native operations compute the same IEEE operations in the same order with the same rounding mode, and each one also reports the lanes that are outside the range. A function that sees any such lane gives the whole run back to the microprogram without having changed anything. So the native path never has to reproduce the clamping and exact-flag rules: it only has to detect when they would apply. (The cancellation test is slightly stricter than the VU1's own; that costs a fallback, never a wrong result.)

The other operations have no such range: operand normalisation, MAX/MINI, FTOI, ITOF, CLIP and DIV are reproduced for all inputs.

### What a function has to leave behind

Learned from 0x0540:

- The output memory and the XGKICK address.
- Every register, including what the program's look-ahead leaves. 0x0540 loads up to three positions and one texture coordinate ahead of the vertex it works on, so at the end it has read past its input and transformed whatever was there; those values stay in VF19, VF22, VF28-VF31, ACC and Q. (This look-ahead is one source of the "reads memory an earlier run left" measured above; whether it explains all of them was not checked.)
- MAC and the current status bits from the last arithmetic instruction executed; the sticky status bits from every one; the divide flags from every DIV; the clip flag word after every CLIP.
- The program counter, and the target of the last branch taken.
- The cycle count. For 0x0540: 34 + 17 per vertex + 1 per vertex written as "do not draw" (12 pairs and 5 stall cycles per vertex; a hidden vertex runs one more pair). For 0x2C18: 71 + 74 per vertex (34 pairs and 40 stall cycles), + 3 for a vertex with the restart flag, + 5 for one of the first two vertices or a plane rejection, + 3 per plane tested.

0x2C18 is not covered completely: when a triangle crosses a clip plane the program calls its clipping subroutines, and the function gives such a run back (0.25% to 0.6% of its runs, see the table in the section on 0x2C18). Everything before that point is covered: the drawn path, the restart flag, the first two vertices and the rejection of triangles that are outside one plane.

### How it is checked

| Check | What it compares | Result |
| --- | --- | --- |
| `PS2X_VU1_MATHTEST=<cases>` at start-up | every native operation against the interpreter, one instruction per run, on random and edge-case inputs (zeros, denormals, infinities, NaNs, values at both ends of the range, operands that cancel) | 200,000 cases per operation: 4.3 million ADD/SUB/MUL/MADD/MSUB lanes, 0 mismatches in value or flags; all other operations 0 mismatches |
| `PS2X_VU1_PROG_CHECK=1` | each native run on a copy, then the microprogram for real: all registers, flags, program counter, cycle count and the whole data memory | 0x0540: 135,011 runs, 0 mismatches. 0x2C18: 1,501,329 runs, 0 mismatches (sailing and turning in the first mission) |
| `PS2X_VU1_BC_CHECK=1` with the native programs on | every VU1 run against the reference interpreter, including the packet sent | 1,500,000 runs (about 365,000 of them native), 0 mismatches |

`PS2X_VU1_PROG_STATS=1` prints how many runs each function took, how many it gave back and why. `PS2X_VU1_PROG_CHECK_PRINT=<n>` sets how many mismatches the check prints (default 30).

### Measured (first sailing mission, Apple Silicon, Metal, 1x)

| | Generated code | Native | |
| --- | --- | --- | --- |
| 0x0540, per run (72 vertices in the runs looked at) | 6.6 microseconds | 1.3 with the packet hand-over (1.0 for the arithmetic) | about 5 times faster |
| 0x2C18, per run (32 vertices on average) | 7.4 microseconds | 1.4 with the packet hand-over (1.2 for the arithmetic) | about 5 times faster |
| VU1 cycles per busy second of the worker | 262 million | 346 million | +32% |
| Frame rate with the limit set to Unlimited | 76 | 97 | +28% |

Runs given back: 0x0540 0.06% (all because a value left the arithmetic range); 0x2C18 0.25% while sailing (0.007% arithmetic range, the rest the clipping path).

At 97 frames per second the VU1 worker is still 86% busy.

### Not done, not known

- The other programs (0x1EE0 14%, 0x0BD8 11%, 0x2460 6%, 0x2190 6% of the work, and smaller ones).
- The clipping subroutines of 0x2C18.
- The per-operation range tests are most of the native cost. Proving ranges for a whole batch up front would remove most of them. Not tried.
- Only tested in the first sailing mission.
- On x86-64 the same code compiles to plain scalar loops (no SSE version was written); it was built on Linux but not run there.

## Tools

- `PS2X_VU1_DUMP=<seconds>,<count>`: dump that many runs (code, data before and after, registers) to `build/vudump/` under the working directory. `tools/vu1_dump_report.py <dir>` prints the per-program table and the order of programs in a frame.
- `tools/vu1_disasm.py <dump file> <hex address> <pairs>`: disassembly of a program from a dump file.
- `PS2X_VU1_PROGS=0` (off), `PS2X_VU1_PROG_CHECK=1`, `PS2X_VU1_PROG_STATS=1`, `PS2X_VU1_MATHTEST=<cases>`: native programs, see above.
- `PS2X_VU1_PROFILE=1`: hot programs and pairs every 5 s (interpreter only, slow). With `PS2X_VU1_PROFILE_WATCH=<hex pc>,...` (up to 8) also how often each of those pairs ran and in how many runs.
- `PS2X_VU1_DEPCHECK=1`: the dependency measurement (very slow; prints `[vu1:dep]` lines every 20,000 runs).
- `PS2X_VU1_PERFMAP=1` with `PS2X_VU1_JITDUMP=<dir>`: generated code per block with per-pair offsets, for profiling.
