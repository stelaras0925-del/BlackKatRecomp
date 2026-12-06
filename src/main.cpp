#include <algorithm>
#include <cctype>
#include <cmath>
#include <utility>
// SPDX-License-Identifier: GPL-3.0-only
//
// Host entry for the Black Kat recompilation. Recompiled guest code is not
// required to link this binary: until ps2_recomp has written build/generated,
// the function table is empty and loadELF still boots the runtime.

#include "ps2_runtime.h"
#include "ps2_host_platform.h" // disc image in memory
#include "launcher.h"
#include "debug_menu.h"
#include "controls.h"
#include "map_reveal.h"
#include "mem_log.h"
#include "runtime/ps2_savestate.h"
#include "runtime/ee_scheduler.h"

#include <cstdlib>
#include <exception>
#include <filesystem>
#include <iostream>
#include <string>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <unordered_map>
#include <thread>
#include <vector>
#include <atomic>
#include <csignal>
#include "host_platform.h" // thread ids, signal PC, exe base, per-thread CPU time (Linux + macOS)
#include <sys/time.h>
#include <execinfo.h>
#include <unistd.h>
#include <sys/mman.h>
#include <map>
#include <cstring>
#include <pthread.h>

// Clang/GCC PGO normally dumps via atexit, but this process finishes with
// std::_Exit (skips atexit) and training runs are stopped with SIGTERM.
// Flush explicitly so tools/pgo.sh can collect .profraw / .gcda. Weak
// symbols keep non-PGO builds unchanged.
extern "C" int __llvm_profile_write_file(void) __attribute__((weak));
extern "C" void __gcov_dump(void) __attribute__((weak));

namespace
{
    void writePgoProfile()
    {
        if (__llvm_profile_write_file)
            __llvm_profile_write_file();
        if (__gcov_dump)
            __gcov_dump();
    }

    void pgoSignalFlush(int sig)
    {
        writePgoProfile();
        std::_Exit((sig == SIGINT || sig == SIGTERM) ? 0 : 128 + sig);
    }

    void installPgoSignalFlush()
    {
        struct sigaction sa{};
        sa.sa_handler = pgoSignalFlush;
        sigemptyset(&sa.sa_mask);
        sigaction(SIGINT, &sa, nullptr);
        sigaction(SIGTERM, &sa, nullptr);
    }

    std::filesystem::path guestElfPath(int argc, char *argv[])
    {
        if (argc >= 2 && argv[1] != nullptr && argv[1][0] != '\0')
        {
            return std::filesystem::path(argv[1]);
        }
        return std::filesystem::path("game") / "SLUS_203.65";
    }

    void setupTerminateLogger()
    {
        std::set_terminate([]()
                           {
                               std::cerr << "[blackkat] unhandled exception" << std::endl;
                               const std::exception_ptr ep = std::current_exception();
                               if (ep)
                               {
                                   try
                                   {
                                       std::rethrow_exception(ep);
                                   }
                                   catch (const std::exception &e)
                                   {
                                       std::cerr << "[blackkat] " << e.what() << std::endl;
                                   }
                                   catch (...)
                                   {
                                       std::cerr << "[blackkat] non-std exception" << std::endl;
                                   }
                               }
                               std::abort();
                           });
    }

    // BLACKKAT_PROF="start,dur": SIGPROF sampler (1 kHz of process CPU time),
    // records the interrupted RIP + tid from <start>s for <dur>s, then writes
    // blackkat_prof.txt ("tid offset" per line, offset relative to the main
    // executable's load base) for addr2line. perf is not installed.
    constexpr size_t kProfMax = 1u << 20;
    uint64_t g_profRip[kProfMax];
    uint32_t g_profTid[kProfMax];
    constexpr int kProfDepth = 10;
    constexpr size_t kProfStackMax = 1u << 18;
    void *g_profStack[kProfStackMax][kProfDepth];
    uint8_t g_profStackN[kProfStackMax];
    std::atomic<size_t> g_profN{0};
    std::atomic<bool> g_profOn{false};

    void profHandler(int, siginfo_t *, void *uc)
    {
        if (!g_profOn.load(std::memory_order_relaxed))
            return;
        const size_t i = g_profN.fetch_add(1, std::memory_order_relaxed);
        if (i >= kProfMax)
            return;
        g_profRip[i] = bkhost::signalPc(uc);
        g_profTid[i] = bkhost::threadId();
        if (i < kProfStackMax)
            g_profStackN[i] = static_cast<uint8_t>(backtrace(g_profStack[i], kProfDepth));
    }

    uintptr_t exeBase() { return bkhost::exeBase(); }

    // PS2X_PROF=1: once per second print the CPU% of every thread (summed by
    // thread name, from /proc/self/task/*/schedstat = ns on CPU; on macOS from Mach
    // thread_info), e.g.
    //   [prof] t=31 GameThread=99 VU1Worker=41 GSStage=8 GSGpu=23 blackkat=12 ...
    // 100 = one core fully busy. Reads /proc (or thread_info) only; no hooks in the hot paths.
    void startThreadProf()
    {
        const char *e = std::getenv("PS2X_PROF");
        if (!e || !*e || *e == '0')
            return;
        std::thread([]()
                    {
                        bkhost::setThreadName("Prof");
                        std::map<int, std::pair<std::string, uint64_t>> last;
                        auto t0 = std::chrono::steady_clock::now();
                        auto prev = t0;
                        for (;;)
                        {
                            std::this_thread::sleep_for(std::chrono::seconds(1));
                            const auto now = std::chrono::steady_clock::now();
                            const double wallNs = std::chrono::duration<double, std::nano>(now - prev).count();
                            prev = now;
                            std::map<int, std::pair<std::string, uint64_t>> cur;
                            bkhost::forEachThreadCpu([&cur](int tid, const std::string &name, uint64_t ns)
                                                     { cur[tid] = {name, ns}; });
                            if (last.empty())
                            {
                                last = std::move(cur); // first pass: baseline only
                                continue;
                            }
                            std::map<std::string, double> byName;
                            double total = 0.0;
                            for (const auto &[tid, v] : cur)
                            {
                                auto it = last.find(tid);
                                const uint64_t before = (it != last.end()) ? it->second.second : 0;
                                if (it == last.end() && !last.empty())
                                    continue; // new thread: skip its first partial second
                                const double pct = 100.0 * double(v.second - before) / wallNs;
                                std::string n = v.first;
                                if (n.rfind("GSRast", 0) == 0)
                                    n = "GSRast*";
                                byName[n] += pct;
                                total += pct;
                            }
                            last = std::move(cur);
                            std::vector<std::pair<double, std::string>> v;
                            for (const auto &[n, p] : byName)
                                if (p >= 0.5)
                                    v.push_back({p, n});
                            std::sort(v.begin(), v.end(), [](auto &a, auto &b) { return a.first > b.first; });
                            std::string line;
                            char buf[96];
                            for (const auto &[p, n] : v)
                            {
                                std::snprintf(buf, sizeof(buf), " %s=%.0f", n.c_str(), p);
                                line += buf;
                            }
                            std::fprintf(stderr, "[prof] t=%.0f total=%.0f%s\n",
                                         std::chrono::duration<double>(now - t0).count(), total, line.c_str());
                        } })
            .detach();
    }

    void startProfiler()
    {
        const char *e = std::getenv("BLACKKAT_PROF");
        if (!e || !*e)
            return;
        int start = 25, dur = 20;
        std::sscanf(e, "%d,%d", &start, &dur);
        struct sigaction sa{};
        sa.sa_sigaction = profHandler;
        sa.sa_flags = SA_SIGINFO | SA_RESTART;
        sigemptyset(&sa.sa_mask);
        {
            void *warm[4];
            backtrace(warm, 4); // load libgcc's unwinder outside the handler
        }
        sigaction(SIGPROF, &sa, nullptr);
        std::thread([start, dur]()
                    {
                        std::this_thread::sleep_for(std::chrono::seconds(start));
                        itimerval it{};
                        it.it_interval.tv_usec = 1000;
                        it.it_value.tv_usec = 1000;
                        g_profOn = true;
                        setitimer(ITIMER_PROF, &it, nullptr);
                        std::cerr << "[blackkat] profiler on for " << dur << "s" << std::endl;
                        std::this_thread::sleep_for(std::chrono::seconds(dur));
                        itimerval off{};
                        setitimer(ITIMER_PROF, &off, nullptr);
                        g_profOn = false;
                        const size_t n = std::min(g_profN.load(), kProfMax);
                        const uintptr_t base = exeBase();
                        if (FILE *f = std::fopen("blackkat_prof.txt", "w"))
                        {
                            for (size_t i = 0; i < n; ++i)
                            {
                                std::fprintf(f, "%u %llx %llx", g_profTid[i],
                                             static_cast<unsigned long long>(g_profRip[i] - base),
                                             static_cast<unsigned long long>(g_profRip[i]));
                                if (i < kProfStackMax)
                                    for (int k = 0; k < g_profStackN[i]; ++k)
                                        std::fprintf(f, " %llx", static_cast<unsigned long long>(
                                                                     reinterpret_cast<uintptr_t>(g_profStack[i][k])));
                                std::fputc('\n', f);
                            }
                            bkhost::writeMemoryMap("blackkat_prof_maps.txt");
                            std::fclose(f);
                        }
                        std::cerr << "[blackkat] profiler wrote " << n << " samples (base 0x" << std::hex << base
                                  << std::dec << ")" << std::endl;
                    })
            .detach();
    }

    // BLACKKAT_WATCH="guestStart,guestEnd[,seconds]": write-watch on guest RDRAM. The host pages
    // backing the range are made read-only; each write fault records the host RIP (offset from the
    // exe base, for addr2line -> generated FUN_xxx) plus the guest address, unprotects the page and
    // a helper thread re-protects every 2 ms. Writes blackkat_watch.txt after <seconds> (default 40).
    struct WatchHit { uint64_t rip; uint32_t guest; uint32_t ms; };
    constexpr size_t kWatchMax = 1u << 16;
    WatchHit g_watchHits[kWatchMax];
    std::atomic<size_t> g_watchN{0};
    uintptr_t g_watchLo = 0, g_watchHi = 0, g_watchRam = 0;
    struct sigaction g_watchPrev{};
    std::chrono::steady_clock::time_point g_watchT0;

    void watchHandler(int sig, siginfo_t *si, void *uc)
    {
        const uintptr_t a = reinterpret_cast<uintptr_t>(si->si_addr);
        if (a >= g_watchLo && a < g_watchHi)
        {
            const size_t i = g_watchN.fetch_add(1, std::memory_order_relaxed);
            if (i < kWatchMax)
            {
                g_watchHits[i].rip = bkhost::signalPc(uc);
                g_watchHits[i].guest = static_cast<uint32_t>(a - g_watchRam);
                g_watchHits[i].ms = static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                              std::chrono::steady_clock::now() - g_watchT0).count());
            }
            const uintptr_t page = bkhost::pageSize();
            mprotect(reinterpret_cast<void *>(a & ~(page - 1)), page, PROT_READ | PROT_WRITE);
            return;
        }
        if (g_watchPrev.sa_flags & SA_SIGINFO)
        {
            if (g_watchPrev.sa_sigaction) { g_watchPrev.sa_sigaction(sig, si, uc); return; }
        }
        else if (g_watchPrev.sa_handler != SIG_DFL && g_watchPrev.sa_handler != SIG_IGN && g_watchPrev.sa_handler)
        {
            g_watchPrev.sa_handler(sig);
            return;
        }
        signal(sig, SIG_DFL);
        raise(sig);
    }

    void startWatch(uint8_t *rdram)
    {
        const char *e = std::getenv("BLACKKAT_WATCH");
        if (!e || !*e)
            return;
        unsigned long gs = 0, ge = 0; int secs = 40;
        if (std::sscanf(e, "%lx,%lx,%d", &gs, &ge, &secs) < 2 || ge <= gs)
            return;
        g_watchRam = reinterpret_cast<uintptr_t>(rdram);
        // Whole host pages only (4 KiB on x86-64, 16 KiB on Apple Silicon).
        const uintptr_t page = bkhost::pageSize();
        g_watchLo = (g_watchRam + gs + page - 1) & ~(page - 1);
        g_watchHi = (g_watchRam + ge) & ~(page - 1);
        if (g_watchHi <= g_watchLo)
            return;
        g_watchT0 = std::chrono::steady_clock::now();
        struct sigaction sa{};
        sa.sa_sigaction = watchHandler;
        sa.sa_flags = SA_SIGINFO | SA_NODEFER;
        sigemptyset(&sa.sa_mask);
        sigaction(SIGSEGV, &sa, &g_watchPrev);
#if defined(__APPLE__)
        sigaction(SIGBUS, &sa, nullptr); // macOS delivers write-protection faults as SIGBUS
#endif
        std::cerr << "[blackkat] write-watch guest 0x" << std::hex << (g_watchLo - g_watchRam) << "-0x"
                  << (g_watchHi - g_watchRam) << std::dec << " for " << secs << "s" << std::endl;
        std::thread([secs]()
                    {
                        const auto end = g_watchT0 + std::chrono::seconds(secs);
                        while (std::chrono::steady_clock::now() < end)
                        {
                            mprotect(reinterpret_cast<void *>(g_watchLo), g_watchHi - g_watchLo, PROT_READ);
                            std::this_thread::sleep_for(std::chrono::milliseconds(2));
                        }
                        mprotect(reinterpret_cast<void *>(g_watchLo), g_watchHi - g_watchLo, PROT_READ | PROT_WRITE);
                        const size_t n = std::min(g_watchN.load(), kWatchMax);
                        const uintptr_t base = exeBase();
                        if (FILE *f = std::fopen("blackkat_watch.txt", "w"))
                        {
                            for (size_t i = 0; i < n; ++i)
                                std::fprintf(f, "%u %08x %llx\n", g_watchHits[i].ms, g_watchHits[i].guest,
                                             static_cast<unsigned long long>(g_watchHits[i].rip - base));
                            std::fclose(f);
                        }
                        std::cerr << "[blackkat] write-watch wrote " << n << " hits" << std::endl; })
            .detach();
    }
}

// Debug: BLACKKAT_FAKEKEY=="x,enter,down" synthesises real key events through
// raylib's own GLFW key callback (the exact path a physical key takes:
// GLFW -> raylib KeyCallback -> CORE key state -> IsKeyDown). One step every
// BLACKKAT_FAKEKEY_MS (default 1500), held BLACKKAT_FAKEKEY_HOLD_MS (150),
// first after BLACKKAT_FAKEKEY_DELAY_MS (7000); the list repeats.
extern "C"
{
    typedef void (*BlackkatGlfwKeyFun)(void *, int, int, int, int);
    BlackkatGlfwKeyFun glfwSetKeyCallback(void *window, BlackkatGlfwKeyFun cb);
}
void *ps2xGlfwWindow(); // ps2xRuntime (ps2_monitor.inl): the GLFWwindow*, also on macOS
// Debug: BLACKKAT_KEYSCRIPT="7000:x:200,8500:down:150,9000:x+e:300" presses key(s) at absolute
// times (ms since start), held for the given ms. Keys: x z c v enter up down left right space
// q e lshift rshift tab w a s d f8 f9 rctrl i j k l; '+' joins keys pressed together.
static int blackkatKeyCode(const std::string &t)
{
    static const std::pair<const char *, int> m[] = {{"x", 88}, {"z", 90}, {"c", 67}, {"v", 86}, {"enter", 257},
        {"up", 265}, {"down", 264}, {"left", 263}, {"right", 262}, {"space", 32}, {"q", 81}, {"e", 69},
        {"lshift", 340}, {"rshift", 344}, {"tab", 258}, {"w", 87}, {"a", 65}, {"s", 83}, {"d", 68},
        {"f1", 290}, {"f6", 295}, {"f8", 297}, {"f9", 298}, {"rctrl", 345}, {"r3", 345},
        {"i", 73}, {"j", 74}, {"k", 75}, {"l", 76}};
    for (const auto &kv : m)
        if (t == kv.first)
            return kv.second;
    return 0;
}
extern std::atomic<uint64_t> g_ps2xVsyncTick;

// In-game debug menu (F1): src/debug_menu.cpp draws it, the runtime calls it once per presented
// frame through its debug-UI hook. The menu itself does not see the runtime headers.
void ps2xPadSetKeyboardBlocked(bool blocked); // ps2xRuntime (ps2_pad.cpp)
static void blackkatInstallDebugMenu(PS2Runtime &runtime)
{
    if (!bkdebug::enabled())
        return;
    runtime.setDebugUiCallbacks(
        [](PS2Runtime &, void *) { bkdebug::init(); },
        [](PS2Runtime &rt, void *)
        {
            bkdebug::Host host;
            host.rdram = rt.memory().getRDRAM();
            host.ramSize = PS2_RAM_SIZE;
            host.vsync = g_ps2xVsyncTick.load(std::memory_order_relaxed);
            host.saveState = []() { ps2x_savestate::requestDump(); };
            host.loadState = []() { ps2x_savestate::requestLoad(); };
            bkdebug::draw(host);
            ps2xPadSetKeyboardBlocked(bkdebug::wantsKeyboard());
        },
        [](PS2Runtime &, void *) { bkdebug::shutdown(); },
        nullptr);
}
static void blackkatStartKeyScript()
{
    const char *e = std::getenv("BLACKKAT_KEYSCRIPT");
    if (!e || !e[0])
        return;
    struct Step { int at; std::vector<int> keys; int hold; bool vsync; };
    std::vector<Step> steps;
    std::stringstream ss(e);
    std::string item;
    while (std::getline(ss, item, ','))
    {
        const size_t a = item.find(':'), b = item.rfind(':');
        if (a == std::string::npos || b == a)
            continue;
        const bool vs = item[0] == 'v' || item[0] == 'V';
        Step st{std::atoi(item.substr(vs ? 1 : 0, a - (vs ? 1 : 0)).c_str()), {}, std::atoi(item.substr(b + 1).c_str()), vs};
        std::stringstream ks(item.substr(a + 1, b - a - 1));
        std::string k;
        while (std::getline(ks, k, '+'))
            if (int c = blackkatKeyCode(k))
                st.keys.push_back(c);
        if (!st.keys.empty())
            steps.push_back(st);
    }
    std::sort(steps.begin(), steps.end(), [](const Step &x, const Step &y) { return x.vsync != y.vsync ? x.vsync < y.vsync : x.at < y.at; });
    const auto t0 = std::chrono::steady_clock::now();
    std::thread([steps, t0]()
                {
        void *win = nullptr;
        for (int i = 0; i < 400 && !(win = ps2xGlfwWindow()); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        if (!win) { std::cerr << "[keyscript] no window" << std::endl; return; }
        BlackkatGlfwKeyFun cb = glfwSetKeyCallback(win, nullptr);
        glfwSetKeyCallback(win, cb);
        if (!cb) { std::cerr << "[keyscript] no raylib key callback" << std::endl; return; }
        // Wall-clock steps are scheduled at absolute times so holds can overlap
        // (a long 2000:e:15000 used to block later rctrl/stick steps until it ended).
        struct Ev { int t; int key; int delta; };
        std::vector<Ev> evs;
        std::vector<Step> vsSteps;
        for (const Step &st : steps)
        {
            if (st.vsync) { vsSteps.push_back(st); continue; }
            for (int k : st.keys)
            {
                evs.push_back({st.at, k, +1});
                evs.push_back({st.at + std::max(0, st.hold), k, -1});
            }
        }
        std::sort(evs.begin(), evs.end(), [](const Ev &a, const Ev &b) {
            return a.t != b.t ? a.t < b.t : a.delta > b.delta; // presses before releases at the same t
        });
        std::unordered_map<int, int> held;
        auto apply = [&](int key, int delta)
        {
            int &c = held[key];
            const int was = c;
            c += delta;
            if (c < 0) c = 0;
            if (was <= 0 && c > 0) cb(win, key, 0, 1, 0);
            else if (was > 0 && c == 0) cb(win, key, 0, 0, 0);
        };
        size_t i = 0;
        while (i < evs.size())
        {
            const int t = evs[i].t;
            std::this_thread::sleep_until(t0 + std::chrono::milliseconds(t));
            std::cerr << "[keyscript] t=" << t;
            while (i < evs.size() && evs[i].t == t)
            {
                std::cerr << (evs[i].delta > 0 ? " press" : " release") << " " << evs[i].key;
                apply(evs[i].key, evs[i].delta);
                ++i;
            }
            std::cerr << std::endl;
        }
        for (const Step &st : vsSteps)
        {
            while (g_ps2xVsyncTick.load(std::memory_order_relaxed) < static_cast<uint64_t>(st.at))
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            std::cerr << "[keyscript] vsync=" << g_ps2xVsyncTick.load(std::memory_order_relaxed) << " (target " << st.at << ") press";
            for (int k : st.keys) { std::cerr << " " << k; cb(win, k, 0, 1, 0); }
            std::cerr << std::endl;
            std::this_thread::sleep_for(std::chrono::milliseconds(st.hold));
            for (int k : st.keys) cb(win, k, 0, 0, 0);
        } })
        .detach();
}

// ---- Remote control ("virtual controller") --------------------------------------------------
// BLACKKAT_REMOTE=<dir>: a test driver steers the running game. blackkat reads command lines appended to
// <dir>/in.txt and appends one answer line per command to <dir>/out.txt ("<line number> ok ..." or
// "<line number> error ..."). Commands run in order:
//   down <key>... | up <key>...      press / release keys (names as in BLACKKAT_KEYSCRIPT)
//   tap <key>[+<key>...] [ms]        press, hold (default 150 ms), release
//   wait <ms>                        do nothing for a while (keys stay as they are)
//   shot <file.png>                  the game picture as it is shown now (path relative to <dir>)
//   peek <hex address> <u8|u16|u32|s32|f32|str> [count]     guest memory
//   poke <hex address> <u8|u16|u32|s32|f32> <value>
//   vsync                            the emulated vertical-blank counter
//   quit                             close the game
// The keys go through the same path as real key presses, so the keyboard bindings decide which pad input
// they are. The virtual pad below does not depend on the bindings (ps2x_pad_virtual in the runtime):
//   pad [button...]                  hold exactly these pad buttons (none: release all). Names: cross circle
//                                    square triangle l1 r1 l2 r2 l3 r3 start select up down left right
//   press <button>[+<button>...] [ms]   hold the buttons for a while (default 150 ms) on top of "pad"
//   stick <lx> <ly> [<rx> <ry>]      both analog sticks, -1..1 (x right, y down); "stick off" gives them back
//   state                            island, ship position, camera, game clock and frame timing in one line
//   waitfor <hex address> <u8|u16|u32|s32|f32> <==|!=|<|>> <value> [timeout ms]   wait for guest memory
//   sail <x> <z> [radius] [timeout ms]   at sea: set sail and steer the ship to a point (ship coordinates
//                                    as in "state"); answers with the distance left With no command for BLACKKAT_REMOTE_IDLE seconds (default 60) the game closes itself, so a
// driver that stops never leaves it running.
extern "C" void ps2x_request_shot(const char *path);
extern "C" unsigned ps2x_shots_done();
extern "C" void ps2x_pad_virtual(unsigned buttons, int sticksOn, unsigned rx, unsigned ry, unsigned lx, unsigned ly);
static unsigned blackkatPadButton(const std::string &name)
{
    static const std::pair<const char *, unsigned> kNames[] = {
        {"cross", 0x4000u}, {"x", 0x4000u}, {"circle", 0x2000u}, {"o", 0x2000u}, {"square", 0x8000u}, {"triangle", 0x1000u},
        {"l1", 0x0400u}, {"r1", 0x0800u}, {"l2", 0x0100u}, {"r2", 0x0200u}, {"l3", 0x0002u}, {"r3", 0x0004u},
        {"start", 0x0008u}, {"select", 0x0001u}, {"up", 0x0010u}, {"down", 0x0040u}, {"left", 0x0080u}, {"right", 0x0020u}};
    for (const auto &n : kNames)
        if (name == n.first)
            return n.second;
    return 0u;
}
extern "C" void glfwSetWindowShouldClose(void *window, int value);

static void blackkatStartRemote(uint8_t *rdram)
{
    const char *dirEnv = std::getenv("BLACKKAT_REMOTE");
    if (!dirEnv || !dirEnv[0])
        return;
    const std::string dir = dirEnv;
    int idle = 60;
    if (const char *e = std::getenv("BLACKKAT_REMOTE_IDLE"); e && e[0])
        idle = std::max(5, std::atoi(e));
    std::thread([dir, idle, rdram]()
                {
        void *win = nullptr;
        for (int i = 0; i < 400 && !(win = ps2xGlfwWindow()); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        if (!win) { std::cerr << "[remote] no window" << std::endl; return; }
        BlackkatGlfwKeyFun cb = glfwSetKeyCallback(win, nullptr);
        glfwSetKeyCallback(win, cb);
        if (!cb) { std::cerr << "[remote] no raylib key callback" << std::endl; return; }
        const std::string inPath = dir + "/in.txt", outPath = dir + "/out.txt";
        std::cerr << "[remote] reading " << inPath << " (closes after " << idle << " s without a command)" << std::endl;
        std::streamoff offset = 0;
        std::string partial;
        unsigned lineNo = 0;
        std::unordered_map<int, bool> held;
        auto last = std::chrono::steady_clock::now();
        auto say = [&](const std::string &text) {
            std::ofstream out(outPath, std::ios::app);
            out << lineNo << " " << text << "\n";
        };
        auto setKey = [&](int key, bool down) {
            bool &h = held[key];
            if (h == down)
                return;
            h = down;
            cb(win, key, 0, down ? 1 : 0, 0);
        };
        auto keysOf = [](const std::string &spec, std::vector<int> &keys) {
            std::stringstream ks(spec);
            std::string k;
            while (std::getline(ks, k, '+'))
            {
                const int c = blackkatKeyCode(k);
                if (!c)
                    return false;
                keys.push_back(c);
            }
            return !keys.empty();
        };
        // Virtual pad state: buttons held by "pad", sticks by "stick"; "press" and "sail" add buttons for a while.
        unsigned vpadButtons = 0u;
        bool vpadSticks = false;
        float vpadStick[4] = {0.0f, 0.0f, 0.0f, 0.0f}; // right x, y, left x, y
        auto vpadApply = [&](unsigned extra) {
            auto byteOf = [](float v) { return static_cast<unsigned>(std::clamp(128.0f + v * 127.0f, 0.0f, 255.0f)); };
            ps2x_pad_virtual(vpadButtons | extra, vpadSticks ? 1 : 0, byteOf(vpadStick[0]), byteOf(vpadStick[1]), byteOf(vpadStick[2]), byteOf(vpadStick[3]));
        };
        auto rdS32 = [&](uint32_t a) { int32_t v = 0; std::memcpy(&v, rdram + (a & 0x1FFFFFFFu), 4); return v; };
        auto rdF32 = [&](uint32_t a) { float v = 0.0f; std::memcpy(&v, rdram + (a & 0x1FFFFFFFu), 4); return v; };
        // The player's ship object (pointer at 0x4121D4, position at +0x1C); false when there is none.
        auto shipPos = [&](float out[3]) {
            const uint32_t s = static_cast<uint32_t>(rdS32(0x004121D4u)) & 0x1FFFFFFFu;
            if (s < 0x00100000u || s + 0x28u > PS2_RAM_SIZE)
                return false;
            std::memcpy(out, rdram + s + 0x1Cu, 12);
            return true;
        };
        bool quit = false;
        while (!quit)
        {
            std::ifstream in(inPath, std::ios::binary);
            std::string fresh;
            if (in)
            {
                in.seekg(0, std::ios::end);
                const std::streamoff size = in.tellg();
                if (size > offset)
                {
                    fresh.resize(static_cast<size_t>(size - offset));
                    in.seekg(offset);
                    in.read(fresh.data(), static_cast<std::streamsize>(fresh.size()));
                    offset = size;
                }
            }
            partial += fresh;
            size_t nl;
            bool any = false;
            while (!quit && (nl = partial.find('\n')) != std::string::npos)
            {
                std::string line = partial.substr(0, nl);
                partial.erase(0, nl + 1);
                if (!line.empty() && line.back() == '\r')
                    line.pop_back();
                if (line.empty() || line[0] == '#')
                    continue;
                ++lineNo;
                any = true;
                std::stringstream ls(line);
                std::string cmd;
                ls >> cmd;
                if (cmd == "down" || cmd == "up")
                {
                    std::string spec;
                    bool ok = true;
                    while (ls >> spec)
                    {
                        std::vector<int> keys;
                        ok = keysOf(spec, keys) && ok;
                        for (int k : keys)
                            setKey(k, cmd == "down");
                    }
                    say(ok ? "ok " + line : "error unknown key in: " + line);
                }
                else if (cmd == "tap")
                {
                    std::string spec;
                    int ms = 150;
                    ls >> spec >> ms;
                    std::vector<int> keys;
                    if (!keysOf(spec, keys))
                    {
                        say("error unknown key in: " + line);
                        continue;
                    }
                    for (int k : keys)
                        setKey(k, true);
                    std::this_thread::sleep_for(std::chrono::milliseconds(std::clamp(ms, 20, 60000)));
                    for (int k : keys)
                        setKey(k, false);
                    say("ok " + line);
                }
                else if (cmd == "wait")
                {
                    int ms = 0;
                    ls >> ms;
                    std::this_thread::sleep_for(std::chrono::milliseconds(std::clamp(ms, 0, 120000)));
                    say("ok " + line);
                }
                else if (cmd == "shot")
                {
                    std::string name;
                    ls >> name;
                    if (name.empty() || name.find("..") != std::string::npos || name[0] == '/')
                    {
                        say("error shot needs a file name inside the remote directory");
                        continue;
                    }
                    const unsigned before = ps2x_shots_done();
                    ps2x_request_shot((dir + "/" + name).c_str());
                    unsigned now = before;
                    for (int i = 0; i < 300 && (now = ps2x_shots_done()) == before; ++i)
                        std::this_thread::sleep_for(std::chrono::milliseconds(10));
                    say(now == before ? "error shot timed out" : ((now - before) & 0xFFFFu ? "ok shot " + name : "error shot failed " + name));
                }
                else if (cmd == "peek" || cmd == "poke")
                {
                    std::string addrText, type;
                    ls >> addrText >> type;
                    const uint32_t addr = static_cast<uint32_t>(std::strtoul(addrText.c_str(), nullptr, 16)) & 0x1FFFFFFFu;
                    const size_t width = type == "u8" ? 1u : type == "u16" ? 2u : (type == "u32" || type == "s32" || type == "f32") ? 4u : 0u;
                    if (cmd == "peek")
                    {
                        int count = 1;
                        ls >> count;
                        count = std::clamp(count, 1, 256);
                        std::ostringstream o;
                        o << "ok peek " << addrText << " " << type;
                        if (type == "str")
                        {
                            std::string s;
                            for (uint32_t a = addr; a < PS2_RAM_SIZE && s.size() < 200u && rdram[a]; ++a)
                                s += static_cast<char>(rdram[a]);
                            o << " " << s;
                        }
                        else if (width && static_cast<uint64_t>(addr) + width * static_cast<uint64_t>(count) <= PS2_RAM_SIZE)
                            for (int i = 0; i < count; ++i)
                            {
                                uint32_t v = 0;
                                std::memcpy(&v, rdram + addr + static_cast<size_t>(i) * width, width);
                                if (type == "f32") { float f; std::memcpy(&f, &v, 4); o << " " << f; }
                                else if (type == "s32") o << " " << static_cast<int32_t>(v);
                                else o << " " << v;
                            }
                        else
                        {
                            say("error peek <hex address> <u8|u16|u32|s32|f32|str> [count]");
                            continue;
                        }
                        say(o.str());
                    }
                    else
                    {
                        std::string value;
                        ls >> value;
                        if (!width || value.empty() || static_cast<uint64_t>(addr) + width > PS2_RAM_SIZE)
                        {
                            say("error poke <hex address> <u8|u16|u32|s32|f32> <value>");
                            continue;
                        }
                        uint32_t v = 0;
                        if (type == "f32") { const float f = std::strtof(value.c_str(), nullptr); std::memcpy(&v, &f, 4); }
                        else v = static_cast<uint32_t>(std::strtoll(value.c_str(), nullptr, 0));
                        std::memcpy(rdram + addr, &v, width);
                        say("ok " + line);
                    }
                }
                else if (cmd == "pad" || cmd == "press")
                {
                    unsigned mask = 0u;
                    bool ok = true;
                    int ms = 150;
                    std::string spec;
                    while (ls >> spec)
                    {
                        if (cmd == "press" && !spec.empty() && std::isdigit(static_cast<unsigned char>(spec[0])))
                        {
                            ms = std::atoi(spec.c_str());
                            continue;
                        }
                        std::stringstream bs(spec);
                        std::string b;
                        while (std::getline(bs, b, '+'))
                        {
                            const unsigned bit = blackkatPadButton(b);
                            ok = ok && bit != 0u;
                            mask |= bit;
                        }
                    }
                    if (!ok || (cmd == "press" && mask == 0u))
                    {
                        say("error unknown pad button in: " + line);
                        continue;
                    }
                    if (cmd == "pad")
                    {
                        vpadButtons = mask;
                        vpadApply(0u);
                    }
                    else
                    {
                        vpadApply(mask);
                        std::this_thread::sleep_for(std::chrono::milliseconds(std::clamp(ms, 20, 60000)));
                        vpadApply(0u);
                    }
                    say("ok " + line);
                }
                else if (cmd == "stick")
                {
                    std::string first;
                    ls >> first;
                    if (first == "off")
                        vpadSticks = false;
                    else
                    {
                        float v[4] = {std::strtof(first.c_str(), nullptr), 0.0f, 0.0f, 0.0f};
                        ls >> v[1] >> v[2] >> v[3];
                        vpadSticks = true;
                        vpadStick[2] = v[0]; vpadStick[3] = v[1]; // left x, y
                        vpadStick[0] = v[2]; vpadStick[1] = v[3]; // right x, y
                    }
                    vpadApply(0u);
                    say("ok " + line);
                }
                else if (cmd == "state")
                {
                    float ship[3] = {0.0f, 0.0f, 0.0f};
                    const bool haveShip = shipPos(ship);
                    std::ostringstream o;
                    o << "ok state island=" << rdS32(0x00411CF4u) << " ship=" << (haveShip ? 1 : 0);
                    if (haveShip)
                        o << " shippos=" << ship[0] << "," << ship[1] << "," << ship[2];
                    o << " cameye=" << rdF32(0x0030CD58u) << "," << rdF32(0x0030CD5Cu) << "," << rdF32(0x0030CD60u)
                      << " camat=" << rdF32(0x0030CD68u) << "," << rdF32(0x0030CD6Cu) << "," << rdF32(0x0030CD70u)
                      << " clock=" << (rdS32(0x00330D60u) / 100) << " fps=" << rdF32(0x00330D70u)
                      << " blanks=" << rdS32(0x00330D88u) << " step=" << rdF32(0x00723308u)
                      << " health=" << rdS32(0x00411CE4u) << " vsync=" << g_ps2xVsyncTick.load(std::memory_order_relaxed);
                    say(o.str());
                }
                else if (cmd == "waitfor")
                {
                    std::string addrText, type, op, value;
                    int timeoutMs = 10000;
                    ls >> addrText >> type >> op >> value;
                    if (std::string t; ls >> t)
                        timeoutMs = std::atoi(t.c_str());
                    const uint32_t addr = static_cast<uint32_t>(std::strtoul(addrText.c_str(), nullptr, 16)) & 0x1FFFFFFFu;
                    const size_t width = type == "u8" ? 1u : type == "u16" ? 2u : (type == "u32" || type == "s32" || type == "f32") ? 4u : 0u;
                    if (!width || value.empty() || static_cast<uint64_t>(addr) + width > PS2_RAM_SIZE || (op != "==" && op != "!=" && op != "<" && op != ">"))
                    {
                        say("error waitfor <hex address> <u8|u16|u32|s32|f32> <==|!=|<|>> <value> [timeout ms]");
                        continue;
                    }
                    const double want = std::strtod(value.c_str(), nullptr);
                    const auto t0 = std::chrono::steady_clock::now();
                    double have = 0.0;
                    bool hit = false;
                    for (;;)
                    {
                        uint32_t v = 0;
                        std::memcpy(&v, rdram + addr, width);
                        if (type == "f32") { float f; std::memcpy(&f, &v, 4); have = f; }
                        else if (type == "s32") have = static_cast<int32_t>(v);
                        else have = v;
                        hit = op == "==" ? have == want : op == "!=" ? have != want : op == "<" ? have < want : have > want;
                        const auto el = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
                        if (hit || el >= std::clamp(timeoutMs, 0, 600000))
                        {
                            std::ostringstream o;
                            o << (hit ? "ok" : "error timeout") << " waitfor " << addrText << " value " << have << " after " << el << " ms";
                            say(o.str());
                            break;
                        }
                        std::this_thread::sleep_for(std::chrono::milliseconds(10));
                    }
                }
                else if (cmd == "sail")
                {
                    float tx = 0.0f, tz = 0.0f, radius = 15.0f;
                    int timeoutMs = 60000;
                    ls >> tx >> tz;
                    if (std::string t; ls >> t)
                        radius = std::max(1.0f, std::strtof(t.c_str(), nullptr));
                    if (std::string t; ls >> t)
                        timeoutMs = std::atoi(t.c_str());
                    float p[3];
                    if (!shipPos(p))
                    {
                        say("error sail: no ship (not at sea)");
                        continue;
                    }
                    // Sails up (pad up), steer with pad left / right. The ship's heading is taken from its own
                    // movement. Pad right turns the heading (atan2 of z over x) down in this game; the first turn
                    // checks that, and swaps the two buttons once if the heading moves the other way.
                    constexpr float kPi = 3.14159265f;
                    auto wrap = [&](float a) { while (a > kPi) a -= 2.0f * kPi; while (a < -kPi) a += 2.0f * kPi; return a; };
                    const auto t0 = std::chrono::steady_clock::now();
                    float hx = p[0], hz = p[2];        // position the heading is measured from
                    auto ht = t0;
                    float heading = 0.0f;
                    bool haveHeading = false;
                    int rightTurns = -1;               // sign of the heading change while pad right is held
                    bool checked = false;
                    int held = 0;                      // -1 left, +1 right
                    float heldHeading0 = 0.0f;
                    auto heldSince = t0;
                    float sx = p[0], sz = p[2];        // stuck test
                    auto st = t0;
                    float dist = 0.0f;
                    const char *result = "error timeout";
                    for (;;)
                    {
                        if (!shipPos(p)) { result = "error no ship"; break; }
                        const auto now = std::chrono::steady_clock::now();
                        dist = std::hypot(tx - p[0], tz - p[2]);
                        if (dist <= radius) { result = "ok"; break; }
                        if (std::chrono::duration_cast<std::chrono::milliseconds>(now - t0).count() >= std::clamp(timeoutMs, 1000, 600000))
                            break;
                        if (std::chrono::duration<float>(now - st).count() > 6.0f)
                        {
                            if (std::hypot(p[0] - sx, p[2] - sz) < 1.5f) { result = "error stuck"; break; }
                            sx = p[0]; sz = p[2]; st = now;
                        }
                        const float moved = std::hypot(p[0] - hx, p[2] - hz);
                        if (moved > 0.8f || std::chrono::duration<float>(now - ht).count() > 1.0f)
                        {
                            if (moved > 0.25f)
                            {
                                heading = std::atan2(p[2] - hz, p[0] - hx);
                                haveHeading = true;
                            }
                            hx = p[0]; hz = p[2]; ht = now;
                        }
                        int want = 0;
                        if (haveHeading)
                        {
                            const float err = wrap(std::atan2(tz - p[2], tx - p[0]) - heading);
                            if (std::fabs(err) > 0.10f)
                                want = ((err > 0.0f) == (rightTurns > 0)) ? 1 : -1;
                            if (!checked && held != 0 && std::chrono::duration<float>(now - heldSince).count() > 1.5f)
                            {
                                const float turned = wrap(heading - heldHeading0);
                                if (std::fabs(turned) > 0.2f)
                                {
                                    checked = true;
                                    if ((turned > 0.0f) != (held * rightTurns > 0))
                                    {
                                        rightTurns = -rightTurns;
                                        want = -want;
                                    }
                                }
                            }
                        }
                        if (want != held)
                        {
                            held = want;
                            heldHeading0 = heading;
                            heldSince = now;
                        }
                        vpadApply(0x0010u | (held > 0 ? 0x0020u : held < 0 ? 0x0080u : 0u));
                        std::this_thread::sleep_for(std::chrono::milliseconds(50));
                    }
                    vpadApply(0u);
                    std::ostringstream o;
                    o << result << " sail distance " << dist << " pos " << p[0] << "," << p[2] << " after "
                      << std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count() << " ms"
                      << (rightTurns > 0 ? " (pad right raises the heading)" : "");
                    say(o.str());
                }
                else if (cmd == "vsync")
                    say("ok vsync " + std::to_string(g_ps2xVsyncTick.load(std::memory_order_relaxed)));
                else if (cmd == "quit")
                {
                    say("ok quit");
                    quit = true;
                }
                else
                    say("error unknown command: " + line);
            }
            const auto now = std::chrono::steady_clock::now();
            if (any)
                last = std::chrono::steady_clock::now();
            else if (now - last > std::chrono::seconds(idle))
            {
                ++lineNo;
                say("closing: no command for " + std::to_string(idle) + " s");
                quit = true;
            }
            if (!quit)
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        for (auto &kv : held)
            if (kv.second)
                cb(win, kv.first, 0, 0, 0);
        std::cerr << "[remote] closing the game" << std::endl;
        glfwSetWindowShouldClose(win, 1); })
        .detach();
}

static void blackkatStartFakeKeys()
{
    const char *e = std::getenv("BLACKKAT_FAKEKEY");
    if (!e || !e[0])
        return;
    auto num = [](const char *n, int d)
    { const char *v = std::getenv(n); return (v && v[0]) ? std::atoi(v) : d; };
    std::vector<int> keys;
    std::stringstream ss(e);
    std::string tok;
    while (std::getline(ss, tok, ','))
    {
        int k = 0;
        if (tok == "x") k = 88;
        else if (tok == "z") k = 90;
        else if (tok == "c") k = 67;
        else if (tok == "v") k = 86;
        else if (tok == "enter") k = 257;
        else if (tok == "up") k = 265;
        else if (tok == "down") k = 264;
        else if (tok == "left") k = 263;
        else if (tok == "right") k = 262;
        else if (tok == "space") k = 32;
        if (k) keys.push_back(k);
    }
    if (keys.empty())
        return;
    const int everyMs = num("BLACKKAT_FAKEKEY_MS", 1500);
    const int holdMs = num("BLACKKAT_FAKEKEY_HOLD_MS", 150);
    const int delayMs = num("BLACKKAT_FAKEKEY_DELAY_MS", 7000);
    std::thread([keys, everyMs, holdMs, delayMs]()
                {
        std::this_thread::sleep_for(std::chrono::milliseconds(delayMs));
        void *win = nullptr;
        for (int i = 0; i < 200 && !(win = ps2xGlfwWindow()); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        if (!win) { std::cerr << "[fakekey] no window" << std::endl; return; }
        BlackkatGlfwKeyFun cb = glfwSetKeyCallback(win, nullptr);
        glfwSetKeyCallback(win, cb);
        if (!cb) { std::cerr << "[fakekey] no raylib key callback" << std::endl; return; }
        std::cerr << "[fakekey] injecting via raylib KeyCallback" << std::endl;
        for (size_t i = 0;; ++i)
        {
            const int k = keys[i % keys.size()];
            std::cerr << "[fakekey] press key " << k << std::endl;
            cb(win, k, 0, 1 /*GLFW_PRESS*/, 0);
            std::this_thread::sleep_for(std::chrono::milliseconds(holdMs));
            cb(win, k, 0, 0 /*GLFW_RELEASE*/, 0);
            std::this_thread::sleep_for(std::chrono::milliseconds(everyMs > holdMs ? everyMs - holdMs : 1));
        } })
        .detach();
}

int main(int argc, char *argv[])
{
    setupTerminateLogger();
    installPgoSignalFlush();
    startProfiler();
    startThreadProf();

    try
    {
        // Command line:
        //   blackkat                      launcher (settings from ~/.config/blackkat/config.ini)
        //   blackkat --launcher [opts]    launcher, options pre-fill it
        //   blackkat --play [opts]        start with the saved settings, no launcher
        //   blackkat [elf] [iso]          classic: no launcher, no config file (env vars only)
        // opts: --iso P --elf P --gpu --cpu --scale N --fullscreen --windowed[=WxH] --audio --no-audio
        //       --movies --no-movies. Environment variables override all of these.
        std::filesystem::path cliElf, cliIso;
        {
            bool launcher = (argc <= 1), play = false, classic = false;
            bklaunch::Settings set;
            std::vector<std::string> opts(argv + 1, argv + argc);
            const bool anyDash = std::any_of(opts.begin(), opts.end(), [](const std::string &a) { return a.rfind("--", 0) == 0; });
            if (anyDash)
                bklaunch::loadSettings(set);
            for (size_t i = 0; i < opts.size(); ++i)
            {
                const std::string &a = opts[i];
                auto next = [&]() -> std::string { return i + 1 < opts.size() ? opts[++i] : std::string(); };
                if (a == "--launcher") launcher = true;
                else if (a == "--play") play = true;
                else if (a == "--iso") set.iso = next();
                else if (a == "--elf") set.elf = next();
                else if (a == "--gpu") set.gpu = true;
                else if (a == "--cpu") set.gpu = false;
                else if (a == "--vulkan") { set.gpu = true; set.vulkan = true; set.metal = false; }
                else if (a == "--opengl" || a == "--gl") { set.gpu = true; set.vulkan = false; set.metal = false; }
                else if (a == "--metal") { set.gpu = true; set.vulkan = false; set.metal = true; }
                else if (a == "--scale") set.scale = std::clamp(std::atoi(next().c_str()), 1, 4);
                else if (a == "--fullscreen") set.fullscreen = true;
                else if (a.rfind("--windowed", 0) == 0) { set.fullscreen = false; int w = 0, h = 0; if (std::sscanf(a.c_str(), "--windowed=%dx%d", &w, &h) == 2) { set.winW = w; set.winH = h; } }
                else if (a == "--monitor") set.monitor = next();
                else if (a == "--widescreen" || a == "--aspect=16:9") set.widescreen = true;
                else if (a == "--aspect=4:3") set.widescreen = false;
                else if (a.rfind("--monitor=", 0) == 0) set.monitor = a.substr(10);
                else if (a == "--audio") set.audio = true;
                else if (a == "--no-audio") set.audio = false;
                else if (a == "--movies") set.movies = true;
                else if (a == "--no-movies") set.movies = false;
                else if (a == "--help" || a == "-h")
                {
                    std::cout << "Usage: blackkat [--launcher|--play] [--iso P] [--elf P] [--gpu|--cpu] [--opengl|--metal|--vulkan] [--scale 1-4]\n"
                                 "                [--fullscreen|--windowed[=WxH]] [--monitor NAME|INDEX|primary]\n"
                                 "                [--widescreen|--aspect=4:3|--aspect=16:9]\n"
                                 "                [--audio|--no-audio] [--movies|--no-movies]\n"
                                 "       blackkat [path/to/SLUS_203.65] [path/to/disc.iso]   (classic, no launcher/config)\n"
                                 "Settings: " << bklaunch::configPath() << std::endl;
                    return 0;
                }
                else if (a.rfind("--", 0) == 0) { std::cerr << "blackkat: unknown option " << a << " (see --help)" << std::endl; return 1; }
                else classic = true;
            }
            if (!classic && (launcher || play || anyDash))
            {
                if (argc <= 1)
                    bklaunch::loadSettings(set);
                if (set.elf.empty())
                    set.elf = bklaunch::defaultElf(argv[0]);
                if (launcher && !play)
                {
                    if (!bklaunch::runLauncher(set, argv[0]))
                        return 0;
                }
                else
                {
                    const bklaunch::IsoCheck chk = bklaunch::checkIso(set.iso, &set);
                    if (!chk.ok())
                        std::cerr << "[blackkat] disc image check: " << chk.message << " (" << set.iso << ")" << std::endl;
                }
                bklaunch::applyToEnv(set);
                cliElf = set.elf.empty() ? std::filesystem::path("game") / "SLUS_203.65" : std::filesystem::path(set.elf);
                std::cerr << "[blackkat] launcher settings: iso=" << set.iso << " elf=" << set.elf << " gpu=" << set.gpu << " vulkan=" << set.vulkan << " metal=" << set.metal
                          << " scale=" << set.scale << " audio=" << set.audio << " movies=" << set.movies
                          << " fullscreen=" << set.fullscreen << " window=" << set.winW << "x" << set.winH
                          << " monitor=" << (set.monitor.empty() ? "primary" : set.monitor)
                          << " aspect=" << (set.widescreen ? "16:9" : "4:3") << " vu1_native=" << set.vu1Native << std::endl;
            }
        }
        const std::filesystem::path elfPath = cliElf.empty() ? guestElfPath(argc, argv) : cliElf;
        if (!std::filesystem::exists(elfPath))
        {
            std::cerr
                << "BlackKatRecomp: guest ELF not found: " << elfPath.string() << std::endl
                << "This repository does not include the game. Extract an NTSC-U disc you own:" << std::endl
                << "  tools/extract_iso.sh /path/to/your.iso" << std::endl
#if defined(__APPLE__)
                << "Then recompile with: cmake --build --preset macos-release --target recompile" << std::endl
#else
                << "Then recompile with: cmake --build --preset linux-release --target recompile" << std::endl
#endif
                << "Usage: blackkat [path/to/SLUS_203.65]" << std::endl;
            return 1;
        }

        PS2Runtime runtime;
        bkcontrols::load(); // controls.ini -> the runtime's key / button bindings
        blackkatInstallDebugMenu(runtime);
        constexpr const char *kWindowTitle =
            "BlackKatRecomp | Pirates: The Legend of Black Kat (NTSC-U SLUS-20365)";
        if (!runtime.initialize(kWindowTitle))
        {
            std::cerr << "Failed to initialize PS2 runtime" << std::endl;
            return 1;
        }

        if (!runtime.loadELF(elfPath.string()))
        {
            std::cerr << "Failed to load ELF: " << elfPath << std::endl;
            return 1;
        }
        blackkatInstallMapReveal(runtime); // extra island-map icons, switched from the debug menu
        BlackkatMemLog memLog(runtime); // BLACKKAT_MEMLOG=1: guest/host memory use while in play (src/mem_log.cpp)

        // Optional disc image for raw sceCdRead sector access:
        // blackkat [elf] [iso], or BLACKKAT_ISO=/path/to/game.iso
        {
            std::filesystem::path iso;
            if (cliElf.empty() && argc >= 3 && argv[2] != nullptr && argv[2][0] != '\0')
                iso = argv[2];
            else if (const char *env = std::getenv("BLACKKAT_ISO"); env && env[0])
                iso = env;
            if (!iso.empty())
            {
                if (!std::filesystem::exists(iso))
                {
                    std::cerr << "[blackkat] disc image not found: " << iso.string() << std::endl;
                    return 1;
                }
                PS2Runtime::IoPaths paths = PS2Runtime::getIoPaths();
                paths.cdImage = iso;
                PS2Runtime::setIoPaths(paths);
                // Hold the whole disc image in memory (PS2X_CD_IMAGE_IN_RAM=0 turns it off).
                ps2x_host::discImageLoad(PS2Runtime::getIoPaths().cdImage);
                std::cerr << "[blackkat] CD image: " << PS2Runtime::getIoPaths().cdImage.string() << std::endl;
            }
        }

        blackkatStartFakeKeys();
        blackkatStartKeyScript();
        blackkatStartRemote(runtime.memory().getRDRAM());
        startWatch(runtime.memory().getRDRAM());

        // Debug: BLACKKAT_RAMDUMP="20,50" writes guest RDRAM (32 MB) to
        // ramdump_<sec>.bin in the working directory after each delay.
        if (const char *dumpEnv = std::getenv("BLACKKAT_RAMDUMP"); dumpEnv && dumpEnv[0])
        {
            std::string spec(dumpEnv);
            std::thread([&runtime, spec]()
                        {
                            std::stringstream ss(spec);
                            std::string item;
                            int elapsed = 0;
                            while (std::getline(ss, item, ','))
                            {
                                const int at = std::atoi(item.c_str());
                                if (at > elapsed)
                                    std::this_thread::sleep_for(std::chrono::seconds(at - elapsed));
                                elapsed = at;
                                const std::string name = "ramdump_" + std::to_string(at) + ".bin";
                                if (FILE *f = std::fopen(name.c_str(), "wb"))
                                {
                                    std::fwrite(runtime.memory().getRDRAM(), 1, PS2_RAM_SIZE, f);
                                    std::fclose(f);
                                    std::cerr << "[blackkat] RAM dump written: " << name << std::endl;
                                }
                                const EeKernelSnapshot snap = runtime.eeScheduler().snapshot();
                                std::cerr << std::hex << "[blackkat] EE snapshot @" << std::dec << at
                                          << "s running=" << snap.runningThreadId << std::endl;
                                for (const EeThreadSnapshot &t : snap.threads)
                                {
                                    std::cerr << "[blackkat]   thread " << std::dec << t.id << std::hex
                                              << " pc=0x" << t.pc << " ra=0x" << t.ra << " sp=0x" << t.sp
                                              << " entry=0x" << t.entry << std::dec
                                              << " prio=" << t.currentPriority
                                              << " status=" << static_cast<int>(t.status)
                                              << " wait=" << static_cast<int>(t.waitReason)
                                              << " waitId=" << t.waitId
                                              << " invDepth=" << t.invocationDepth << std::endl;
                                }
                                for (const EeSemaphoreSnapshot &sm : snap.semaphores)
                                {
                                    std::cerr << "[blackkat]   sema " << sm.id << " count=" << sm.count
                                              << "/" << sm.maxCount << " waiters=" << sm.waiters << std::endl;
                                }
                            }
                        })
                .detach();
        }

        runtime.run();
        memLog.finish(); // std::_Exit below skips destructors
        writePgoProfile();
        std::cout.flush();
        std::cerr.flush();
        std::_Exit(0);
    }
    catch (const std::exception &e)
    {
        std::cerr << "[blackkat] fatal exception: " << e.what() << std::endl;
    }
    catch (...)
    {
        std::cerr << "[blackkat] fatal exception: unknown" << std::endl;
    }

    writePgoProfile();
    std::cout.flush();
    std::cerr.flush();
    std::_Exit(1);
}
