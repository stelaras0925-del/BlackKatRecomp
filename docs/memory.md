# Memory use and the memory logger

This page maps how SLUS_203.65 uses the emulated 32 MB of EE main RAM, and explains the memory logger (`BLACKKAT_MEMLOG`), which measures that use while you play. It also records why the emulated RAM stays at 32 MB.

## Guest memory map

The heap split in `src/overrides/blackkat_slus_20365.cpp` sets these ranges.

| Range | Size | Owner |
| --- | --- | --- |
| `0x00100000`–`0x008042AC` | about 7 MB | The game's ELF: code, data and bss. `_end` is `0x8042AC`. |
| `0x008042B0`–`0x01C00000` | about 20 MB | The game's newlib `sbrk`/malloc area. The game's MEM heaps live here. The override's `EndOfHeap` caps it at `kGameHeapEnd`. Test runs peaked at `0x01AE4000`, which leaves about 1.1 MB free. |
| `0x01C00000`–`0x01F00000` | 3 MB | The runtime guest heap (`PS2Runtime::guestMalloc`): SIF command packets, stub buffers such as the MPEG callback data, and stacks for threads created without one. |
| `0x01F00000`–`0x02000000` | 1 MB | The main thread stack, from `SetupThread`: stack `0x01F00000`, size `0x100000`. It grows down from `0x02000000`. |
| `0x01F00000`–`0x01FC0000` | 768 KB | The EE callback invocation stacks (16 KB each), carved downward from `0x01FC0000`. The override reserves the top 256 KB of the main stack so they don't start on main()'s live frames. |

The last two rows overlap. The callback stacks share the lower 768 KB of the main thread's stack range, so this layout is only safe while main() uses less than 256 KB of stack. The logger reports `FULL` if it doesn't.

## The memory logger

`src/mem_log.cpp` holds the logger. It's off unless the environment variable is set:

```bash
BLACKKAT_MEMLOG=1 build/macos-release/bin/blackkat     # one line every 5 seconds
BLACKKAT_MEMLOG=10 build/macos-release/bin/blackkat    # one line every 10 seconds
```

A background thread samples guest RAM and the host process. It writes to stderr:

```
[memlog] t=60s game 18900K (1500K free, top 0x01A0D2B0) | rt end 12K touched 12K (3060K free) | cbstk 48K | mstk 20K | host 900 MB (peak 950 MB)
```

The values in that example are made up. Each field means:

| Field | What it measures |
| --- | --- |
| `game` | The highest non-zero byte in the game's malloc area, as bytes used, bytes left before `kGameHeapEnd`, and the address. |
| `rt end` | `PS2Runtime::guestHeapEnd()`: the furthest any runtime heap block has ever reached. |
| `rt touched` | The highest non-zero byte in the runtime heap range. |
| `cbstk` | How deep the callback stacks have reached below `0x01FC0000`. A main stack deeper than 256 KB also shows up here. |
| `mstk` | How deep the main stack has reached below `0x02000000`, within its reserved 256 KB. `FULL` means it reached the callback stacks. |
| `host` | The whole process's resident memory and its peak, in MB. |

On a normal quit it prints one summary line:

```
[memlog] PEAKS game sbrk ...K of 20462K (top 0x...) | runtime heap ...K of 3072K | callback stacks ...K of 768K | main stack ...K of 256K | host ... MB
```

### Limits

- Guest RAM starts zeroed, so the logger measures memory that has been **written**. Memory that was allocated but never written isn't counted. Memory that was freed still counts, because its bytes stay non-zero.
- The logger reads guest RAM while the game runs, without locking, so a sample can be slightly off. It never writes.
- The ranges assume the heap split. With `BLACKKAT_NO_HEAP_SPLIT=1` they don't apply.
- The PEAKS line prints only when the game quits normally, not when it is killed (Ctrl+C, `timeout`). The periodic lines are always there.
- The cost is a scan from the end of each range to the first non-zero word, every interval, on its own thread.

## Why emulated RAM stays at 32 MB

Growing EE RAM to 128 MB (a devkit's size) was looked at on 2026-12-05.

- In the runtime, the size is almost entirely one constant: `PS2_RAM_SIZE` in `ps2xRuntime/include/runtime/ps2_memory.h`. 128 MB is a power of two and ends below the I/O space at `0x10000000`, so the fast path stays one mask. Hard-coded values that would also need changing:
  - the `0x01F00000` heap cap, in `ps2_runtime.cpp` (`kGuestHeapHardLimit`) and in `SetupHeap`/`EndOfHeap` in `Kernel/Syscalls/System.cpp`;
  - the override's `kGameHeapEnd` and `kRuntimeHeapLimit`;
  - a few literal `0x1FFFFFF` masks.
- The stock game gets nothing from it. Its malloc area is capped by the override and peaked under it. The game never loads more because more RAM is there.
- Risks:
  - Savestates break silently. The loader restores RAM only when the stored size matches (`ps2_savestate.cpp`), so an old state would load with stale RAM.
  - Stray accesses above 32 MB would no longer wrap around onto real data.
  - It needs a new runtime patch, and `ps2_runtime.cpp` belongs to patch 0005.
- Where more guest RAM would help: putting the runtime heap and callback stacks above 32 MB, where the game never looks. That would also end the callback-stack/main-stack overlap. Only worth doing if the logger shows the runtime heap or stacks running short.

## Measurements

Record runs here: date, build, what was played, and the PEAKS line.

| Date | Build | Played | PEAKS |
| --- | --- | --- | --- |
| 2026-12-05 | macos-release, first logger build | 15 s smoke run from boot, `BLACKKAT_MEMLOG=2`, stopped by `timeout` (no PEAKS line) | t=8s: game 19314K (1149K free, top `0x01AE0AFE`), runtime heap 0K of 3072K, callback stacks 704K of 768K, main stack 51K of 256K, host 2624 MB |

Notes on the first run: the game's malloc area reaches its known peak within 2 seconds of boot and stays there, so it is sized once, not grown. The runtime heap was never touched.

The `cbstk 704K` reading is a false alarm. RAM dumps at 3 s and 12 s (`BLACKKAT_RAMDUMP=3,12`), read in 16 KB blocks, show:

- `0x01F10000`: one fixed 43-byte record, the same in both dumps and written before 3 s. It is not a stack, and what writes it is not known. Because the logger reports the lowest written byte, this record alone makes `cbstk` read 704K.
- `0x01FBC000`–`0x01FC0000`: the only callback stack in use, with 3 non-zero bytes. So 1 of 48 stacks was used.
- `0x01FF3230`–`0x02000000`: the main thread's stack, about 52 KB of its reserved 256 KB at 12 s. Most of it looks like pixel data, so a function probably keeps an image buffer on the stack.
- Only 3 EE threads existed (main, CD-read callback, one more), all at invocation depth 0.

The callback-stack area is far from full in this run. It was 12 seconds from boot, so gameplay could use more stacks, but each new thread or nesting level adds only 16 KB.
