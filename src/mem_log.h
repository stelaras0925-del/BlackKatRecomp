// SPDX-License-Identifier: GPL-3.0-only
//
// In-play memory logger (BLACKKAT_MEMLOG). Off unless the env var is set.
//   BLACKKAT_MEMLOG=1    one line every 5 s on stderr, plus a peak summary on exit
//   BLACKKAT_MEMLOG=N    (N >= 2) one line every N seconds
// See mem_log.cpp for what each field measures.

#pragma once

#include <memory>

class PS2Runtime;

// Starts the sampler thread when BLACKKAT_MEMLOG is set; otherwise does nothing.
// Declare it after the PS2Runtime it watches, so it stops before the runtime is destroyed.
class BlackkatMemLog
{
public:
    explicit BlackkatMemLog(PS2Runtime &runtime);
    ~BlackkatMemLog();
    // Stops the sampler and prints the PEAKS line. Runs once; the destructor calls it too.
    // Call it before std::_Exit, which skips destructors.
    void finish();
    BlackkatMemLog(const BlackkatMemLog &) = delete;
    BlackkatMemLog &operator=(const BlackkatMemLog &) = delete;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
