#pragma once
#include <3ds.h>

// How long to wait for a background thread before giving up on it (an SD write can stall for over 10 s)
constexpr u64 kThreadStopTimeoutNs = 30000000000ULL;

// True only once the thread has really ended. threadJoin reports a timeout as a positive
// (R_SUCCEEDED) code, so the result must be compared with 0.
inline bool threadEnded(Thread t, u64 timeoutNs) {
    return !t || threadJoin(t, timeoutNs) == 0;
}

// Last resort when a thread never ends: returning from main would unmap the heap it still uses.
// svcExitProcess stops every thread before the memory goes away.
[[noreturn]] inline void exitProcessNow() {
    aptExit();
    svcExitProcess();
    __builtin_unreachable();
}
