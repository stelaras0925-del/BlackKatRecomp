// SPDX-License-Identifier: GPL-3.0-only
//
// In-play memory logger for SLUS_203.65 (BLACKKAT_MEMLOG=1, or =N for an N-second interval).
//
// A background thread samples guest RAM and the host process every interval and prints:
//
//   game    highest non-zero byte in the game's newlib sbrk area 0x008042B0..0x01C00000.
//           Guest RAM starts zeroed, so this tracks how far the game's malloc arena has been
//           written. It undercounts memory that was allocated but never written.
//   rt      the runtime guest heap 0x01C00000..0x01F00000 (SIF packets, stub buffers, thread
//           stacks the runtime hands out): "end" is PS2Runtime::guestHeapEnd(), the furthest
//           any block has ever reached; "touched" is the highest non-zero byte in the range.
//   cbstk   lowest non-zero byte in 0x01F00000..0x01FC0000, where the EE callback stacks are
//           carved downward from 0x01FC0000. This range is also the lower 768 KB of the main
//           thread's 1 MB stack, so a deep main stack shows up here too.
//   mstk    lowest non-zero byte in 0x01FC0000..0x02000000, the top 256 KB of the main stack
//           that the override keeps free of callback stacks. "FULL" means it reached 0x01FC0000.
//   host    resident memory of the whole process (MB) and its peak.
//
// Each guest value is "used bytes (free bytes left in the region)". The ranges come from the
// heap split in overrides/blackkat_slus_20365.cpp; with BLACKKAT_NO_HEAP_SPLIT=1 they don't
// apply. Reads race with the game threads on purpose; the numbers are approximate and only
// ever read memory.

#include "mem_log.h"

#include "host_platform.h"

#include "ps2_runtime.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>

#if defined(__APPLE__)
#include <mach/mach.h>
#endif
#if defined(__APPLE__) || defined(__linux__)
#include <sys/resource.h>
#endif

namespace
{
    constexpr uint32_t kGameHeapBase = 0x008042B0u;   // crt0 SetupHeap(_end = 0x8042AC), aligned
    constexpr uint32_t kGameHeapEnd = 0x01C00000u;    // kGameHeapEnd in the override
    constexpr uint32_t kRuntimeHeapEnd = 0x01F00000u; // kRuntimeHeapLimit in the override
    constexpr uint32_t kCallbackStackTop = 0x01FC0000u;
    constexpr uint32_t kMainStackTop = 0x02000000u;

    // Racy on purpose: the game writes guest RAM while we read it.
    uint64_t loadWord(const uint8_t *rdram, uint32_t addr)
    {
        return *reinterpret_cast<const volatile uint64_t *>(rdram + addr);
    }

    // One past the highest non-zero byte in [lo, hi), or lo if the range is all zero.
    uint32_t highestTouched(const uint8_t *rdram, uint32_t lo, uint32_t hi)
    {
        lo &= ~7u;
        for (uint32_t a = hi & ~7u; a > lo; a -= 8u)
        {
            const uint64_t w = loadWord(rdram, a - 8u);
            if (w != 0u)
            {
                uint32_t end = a;
                for (int b = 7; b >= 0 && ((w >> (b * 8)) & 0xFFu) == 0u; --b)
                    --end; // little-endian: high bytes are the higher addresses
                return end;
            }
        }
        return lo;
    }

    // The lowest non-zero byte in [lo, hi), or hi if the range is all zero.
    uint32_t lowestTouched(const uint8_t *rdram, uint32_t lo, uint32_t hi)
    {
        for (uint32_t a = lo & ~7u; a < hi; a += 8u)
        {
            const uint64_t w = loadWord(rdram, a);
            if (w != 0u)
            {
                uint32_t start = a;
                for (int b = 0; b < 8 && ((w >> (b * 8)) & 0xFFu) == 0u; ++b)
                    ++start;
                return start;
            }
        }
        return hi;
    }

    double hostResidentMB()
    {
#if defined(__APPLE__)
        mach_task_basic_info info{};
        mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
        if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&info), &count) ==
            KERN_SUCCESS)
            return static_cast<double>(info.resident_size) / (1024.0 * 1024.0);
#elif defined(__linux__)
        if (FILE *f = std::fopen("/proc/self/statm", "r"))
        {
            unsigned long size = 0, resident = 0;
            const int n = std::fscanf(f, "%lu %lu", &size, &resident);
            std::fclose(f);
            if (n == 2)
                return static_cast<double>(resident) * static_cast<double>(bkhost::pageSize()) / (1024.0 * 1024.0);
        }
#endif
        return 0.0;
    }

    double hostPeakMB()
    {
#if defined(__APPLE__) || defined(__linux__)
        rusage ru{};
        if (getrusage(RUSAGE_SELF, &ru) == 0)
        {
#if defined(__APPLE__)
            return static_cast<double>(ru.ru_maxrss) / (1024.0 * 1024.0); // bytes on macOS
#else
            return static_cast<double>(ru.ru_maxrss) / 1024.0; // KB on Linux
#endif
        }
#endif
        return 0.0;
    }

    double kb(uint32_t bytes) { return static_cast<double>(bytes) / 1024.0; }
}

struct BlackkatMemLog::Impl
{
    PS2Runtime &runtime;
    std::chrono::seconds interval;
    std::mutex mutex;
    std::condition_variable cv;
    bool stop = false;
    std::thread thread;

    // Peaks over the whole run.
    uint32_t peakGame = kGameHeapBase;
    uint32_t peakRtEnd = 0u;
    uint32_t peakRtTouched = kGameHeapEnd;
    uint32_t lowCb = kCallbackStackTop;
    uint32_t lowMain = kMainStackTop;
    double peakHost = 0.0;

    Impl(PS2Runtime &rt, std::chrono::seconds iv) : runtime(rt), interval(iv) {}

    void sample(double seconds)
    {
        const uint8_t *rdram = runtime.memory().getRDRAM();
        if (!rdram)
            return;

        const uint32_t game = highestTouched(rdram, kGameHeapBase, kGameHeapEnd);
        const uint32_t rtEnd = runtime.guestHeapEnd();
        const uint32_t rtTouched = highestTouched(rdram, kGameHeapEnd, kRuntimeHeapEnd);
        const uint32_t cb = lowestTouched(rdram, kRuntimeHeapEnd, kCallbackStackTop);
        const uint32_t mainSp = lowestTouched(rdram, kCallbackStackTop, kMainStackTop);
        const double host = hostResidentMB();

        peakGame = std::max(peakGame, game);
        peakRtEnd = std::max(peakRtEnd, rtEnd);
        peakRtTouched = std::max(peakRtTouched, rtTouched);
        lowCb = std::min(lowCb, cb);
        lowMain = std::min(lowMain, mainSp);
        peakHost = std::max(peakHost, host);

        // The runtime heap "end" is outside the split range until the override moves the heap.
        const uint32_t rtEndInRange = std::clamp(rtEnd, kGameHeapEnd, kRuntimeHeapEnd);

        std::fprintf(stderr,
                     "[memlog] t=%.0fs game %.0fK (%.0fK free, top 0x%08X) | rt end %.0fK touched %.0fK (%.0fK free) | "
                     "cbstk %.0fK | mstk %.0fK%s | host %.0f MB (peak %.0f MB)\n",
                     seconds,
                     kb(game - kGameHeapBase), kb(kGameHeapEnd - game), game,
                     kb(rtEndInRange - kGameHeapEnd), kb(rtTouched - kGameHeapEnd), kb(kRuntimeHeapEnd - std::max(rtEndInRange, rtTouched)),
                     kb(kCallbackStackTop - cb),
                     kb(kMainStackTop - mainSp), mainSp <= kCallbackStackTop ? " FULL" : "",
                     host, hostPeakMB());
    }

    void summary()
    {
        const uint32_t rtPeak = std::max(std::clamp(peakRtEnd, kGameHeapEnd, kRuntimeHeapEnd), peakRtTouched);
        std::fprintf(stderr,
                     "[memlog] PEAKS game sbrk %.0fK of %.0fK (top 0x%08X) | runtime heap %.0fK of %.0fK | "
                     "callback stacks %.0fK of %.0fK | main stack %.0fK of %.0fK%s | host %.0f MB\n",
                     kb(peakGame - kGameHeapBase), kb(kGameHeapEnd - kGameHeapBase), peakGame,
                     kb(rtPeak - kGameHeapEnd), kb(kRuntimeHeapEnd - kGameHeapEnd),
                     kb(kCallbackStackTop - lowCb), kb(kCallbackStackTop - kRuntimeHeapEnd),
                     kb(kMainStackTop - lowMain), kb(kMainStackTop - kCallbackStackTop),
                     lowMain <= kCallbackStackTop ? " (reached the callback stacks)" : "",
                     std::max(peakHost, hostPeakMB()));
        std::fflush(stderr);
    }

    void run()
    {
        const auto start = std::chrono::steady_clock::now();
        std::unique_lock<std::mutex> lock(mutex);
        while (!cv.wait_for(lock, interval, [this] { return stop; }))
        {
            const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            sample(t);
        }
    }
};

BlackkatMemLog::BlackkatMemLog(PS2Runtime &runtime)
{
    const char *env = std::getenv("BLACKKAT_MEMLOG");
    if (!env || !env[0] || env[0] == '0')
        return;
    const long n = std::strtol(env, nullptr, 10);
    const long seconds = (n >= 2) ? n : 5;
    m_impl = std::make_unique<Impl>(runtime, std::chrono::seconds(seconds));
    std::fprintf(stderr, "[memlog] on, every %lds (BLACKKAT_MEMLOG=N sets the interval); peaks print on exit\n", seconds);
    m_impl->thread = std::thread([impl = m_impl.get()] { impl->run(); });
}

BlackkatMemLog::~BlackkatMemLog()
{
    finish();
}

void BlackkatMemLog::finish()
{
    if (!m_impl)
        return;
    {
        std::lock_guard<std::mutex> lock(m_impl->mutex);
        m_impl->stop = true;
    }
    m_impl->cv.notify_all();
    if (m_impl->thread.joinable())
        m_impl->thread.join();
    m_impl->summary();
    m_impl.reset();
}
