// Display refresh pacing (60 Hz native VSync or phase-locked 120 Hz ProMotion sleep/yield pacer).
#pragma once
#include "common.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>
#ifdef __APPLE__
#include <mach/mach_time.h>
#endif

struct FramePacer {
    bool cap60 = true;
    int hz = 60;
    double period = 1 / 60.0;
    double next = 0.0;
    double wakeMargin = .00018;

    void updatePeriod() {
        hz = GetMonitorRefreshRate(GetCurrentMonitor());
        if (hz <= 0) hz = 60;
        period = std::max(1L, lround(hz / 60.0)) / (double)hz;
    }
    bool nativeVSync() const { return !cap60 || (hz <= 65 && IsWindowState(FLAG_VSYNC_HINT)); }
    void waitSlot() {
        if (IsWindowResized()) updatePeriod();
        double now = GetTime();
        // On a 60 Hz display with VSync enabled, swap presentation already paces natively
        // at 60 fps without burning a CPU core in a software spin loop.
        if (nativeVSync()) { next = now; return; }
        next += period;
        // Keep the display cadence through small overruns. Reset after a
        // stall so the next frame never has to catch up a whole refresh.
        if (now >= next + period * .5) { next = now; return; }
        if (now >= next) return;
        if (next - now > wakeMargin) {
#ifdef __APPLE__
            static const mach_timebase_info_data_t tb = [] {
                mach_timebase_info_data_t info{};
                mach_timebase_info(&info);
                return info;
            }();
            double wake = next - wakeMargin;
            uint64_t ns = (uint64_t)std::max(0.0, (wake - now) * 1e9);
            uint64_t ticks = (uint64_t)(((__uint128_t)ns * tb.denom) / tb.numer);
            mach_wait_until(mach_absolute_time() + ticks);
            wakeMargin = std::clamp(std::max(wakeMargin * .95, GetTime() - wake + .00005), .00010, .00150);
#else
            double wake = next - wakeMargin;
            std::this_thread::sleep_for(std::chrono::duration<double>(wake - now));
            // Respond to scheduler jitter quickly, then taper the short spin window (<= 350 us).
            wakeMargin = std::clamp(std::max(wakeMargin * .95, GetTime() - wake + .00004), .00005, .00035);
#endif
        }
        while (GetTime() < next) {
#if defined(__x86_64__) || defined(_M_X64)
            __builtin_ia32_pause();
#elif defined(__aarch64__)
            asm volatile("yield");
#else
            std::this_thread::yield();
#endif
        }
    }
    void afterSwap() {
        if (nativeVSync()) return;
        double post = GetTime();
        double drift = post - next;
#ifdef __APPLE__
        // WindowServer composites tear-free without swapInterval=1; only resync on real hitches (> half period).
        if (fabs(drift) > period * 0.5) next = post;
#else
        // Gently phase-lock next to post-swap vblank so 120 Hz ProMotion VSync never beats into 25 ms stutters.
        if (fabs(drift) > period * 0.45) next = post;
        else next += drift * 0.25;
#endif
    }
};
