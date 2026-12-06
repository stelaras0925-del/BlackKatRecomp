// SPDX-License-Identifier: GPL-3.0-only
//
// Host-OS helpers for the blackkat binary (launcher + debug tooling in main.cpp). Linux is the
// reference; macOS (Apple Silicon only) provides the same information through Mach / dyld.
// Header-only: included by main.cpp and launcher.cpp.
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <string>
#include <system_error>

#include <pthread.h>
#include <signal.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#include <mach/mach.h>
#include <sys/ucontext.h>
#else
#include <link.h>
#include <sys/syscall.h>
#include <ucontext.h>
#endif

namespace bkhost
{
// Absolute path of the running executable (empty when unknown).
inline std::filesystem::path executablePath()
{
    namespace fs = std::filesystem;
    std::error_code ec;
#if defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string buf(size, '\0');
    if (size == 0 || _NSGetExecutablePath(buf.data(), &size) != 0)
        return {};
    buf.resize(std::char_traits<char>::length(buf.c_str()));
    fs::path p = fs::weakly_canonical(fs::path(buf), ec);
    return ec ? fs::path(buf) : p;
#else
    fs::path p = fs::read_symlink("/proc/self/exe", ec);
    return ec ? fs::path() : p;
#endif
}

inline void setThreadName(const char *name)
{
#if defined(__APPLE__)
    pthread_setname_np(name);
#else
    pthread_setname_np(pthread_self(), name);
#endif
}

// Kernel thread id of the calling thread. Async-signal-safe on Linux; on macOS
// pthread_threadid_np only reads the thread's own TSD.
inline uint32_t threadId()
{
#if defined(__APPLE__)
    uint64_t tid = 0;
    pthread_threadid_np(nullptr, &tid);
    return static_cast<uint32_t>(tid);
#else
    return static_cast<uint32_t>(syscall(SYS_gettid));
#endif
}

// Program counter of the interrupted code in a SA_SIGINFO handler's third argument.
inline uint64_t signalPc(const void *uc)
{
    const auto *u = static_cast<const ucontext_t *>(uc);
#if defined(__APPLE__) && defined(__aarch64__)
    return static_cast<uint64_t>(__darwin_arm_thread_state64_get_pc(u->uc_mcontext->__ss));
#elif defined(__x86_64__)
    return static_cast<uint64_t>(u->uc_mcontext.gregs[REG_RIP]);
#elif defined(__aarch64__)
    return static_cast<uint64_t>(u->uc_mcontext.pc);
#else
    (void)u;
    return 0;
#endif
}

// Load address (ASLR slide base) of the main executable, for "address - base" offsets that
// addr2line / atos can resolve.
inline uintptr_t exeBase()
{
#if defined(__APPLE__)
    // Image 0 is the main executable; its Mach-O header is where the image is loaded.
    return reinterpret_cast<uintptr_t>(_dyld_get_image_header(0));
#else
    uintptr_t base = 0;
    dl_iterate_phdr([](dl_phdr_info *info, size_t, void *data) -> int
                    {
                        *static_cast<uintptr_t *>(data) = info->dlpi_addr;
                        return 1; // first entry = main executable
                    },
                    &base);
    return base;
#endif
}

// Host page size (4 KiB on x86-64 Linux, 16 KiB on Apple Silicon).
inline uintptr_t pageSize()
{
    static const uintptr_t sz = []() {
        const long v = sysconf(_SC_PAGESIZE);
        return v > 0 ? static_cast<uintptr_t>(v) : uintptr_t(4096);
    }();
    return sz;
}

// Calls fn(threadId, name, nanosecondsOnCpu) for every thread of this process.
// Linux: /proc/self/task/*/{schedstat,comm}. macOS: task_threads + thread_info.
inline void forEachThreadCpu(const std::function<void(int, const std::string &, uint64_t)> &fn)
{
#if defined(__APPLE__)
    thread_act_array_t threads = nullptr;
    mach_msg_type_number_t count = 0;
    if (task_threads(mach_task_self(), &threads, &count) != KERN_SUCCESS)
        return;
    for (mach_msg_type_number_t i = 0; i < count; ++i)
    {
        thread_basic_info_data_t bi{};
        mach_msg_type_number_t n = THREAD_BASIC_INFO_COUNT;
        uint64_t ns = 0;
        if (thread_info(threads[i], THREAD_BASIC_INFO, reinterpret_cast<thread_info_t>(&bi), &n) == KERN_SUCCESS)
            ns = (static_cast<uint64_t>(bi.user_time.seconds) + static_cast<uint64_t>(bi.system_time.seconds)) * 1000000000ull +
                 (static_cast<uint64_t>(bi.user_time.microseconds) + static_cast<uint64_t>(bi.system_time.microseconds)) * 1000ull;
        thread_identifier_info_data_t ii{};
        n = THREAD_IDENTIFIER_INFO_COUNT;
        int tid = static_cast<int>(threads[i]);
        if (thread_info(threads[i], THREAD_IDENTIFIER_INFO, reinterpret_cast<thread_info_t>(&ii), &n) == KERN_SUCCESS)
            tid = static_cast<int>(ii.thread_id);
        char name[64] = "?";
        if (pthread_t pt = pthread_from_mach_thread_np(threads[i]))
            if (pthread_getname_np(pt, name, sizeof(name)) != 0 || !name[0])
                std::snprintf(name, sizeof(name), "?");
        fn(tid, name, ns);
        mach_port_deallocate(mach_task_self(), threads[i]);
    }
    vm_deallocate(mach_task_self(), reinterpret_cast<vm_address_t>(threads), count * sizeof(thread_act_t));
#else
    std::error_code ec;
    for (const auto &de : std::filesystem::directory_iterator("/proc/self/task", ec))
    {
        const std::string dir = de.path().string();
        const int tid = std::atoi(de.path().filename().c_str());
        unsigned long long ns = 0;
        char name[64] = "?";
        if (FILE *f = std::fopen((dir + "/schedstat").c_str(), "r"))
        {
            if (std::fscanf(f, "%llu", &ns) != 1)
                ns = 0;
            std::fclose(f);
        }
        if (FILE *f = std::fopen((dir + "/comm").c_str(), "r"))
        {
            if (std::fgets(name, sizeof(name), f))
                name[strcspn(name, "\n")] = 0;
            std::fclose(f);
        }
        fn(tid, name, ns);
    }
#endif
}

// Writes the process memory map to `path` (Linux: a copy of /proc/self/maps; macOS: the list of
// loaded images with their load addresses, which is what the profiler offsets need).
inline void writeMemoryMap(const char *path)
{
    FILE *o = std::fopen(path, "w");
    if (!o)
        return;
#if defined(__APPLE__)
    const uint32_t n = _dyld_image_count();
    for (uint32_t i = 0; i < n; ++i)
        std::fprintf(o, "%llx %s\n",
                     static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(_dyld_get_image_header(i))),
                     _dyld_get_image_name(i));
#else
    if (FILE *m = std::fopen("/proc/self/maps", "r"))
    {
        char buf[4096];
        size_t r;
        while ((r = std::fread(buf, 1, sizeof buf, m)) > 0)
            std::fwrite(buf, 1, r, o);
        std::fclose(m);
    }
#endif
    std::fclose(o);
}
} // namespace bkhost
