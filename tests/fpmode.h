// The thread's floating-point mode for a test run of the SP-16 object, from CORTEX_FP_MODE: `ftz` is the mode DriftOS
// sets its audio thread to (rounding to nearest, denormals flushed to zero), the one in which the engine takes its
// NEON step; `rz` is the same rounding towards zero, which no host is known to use, and anything else leaves the
// thread as it started (rounding to nearest, denormals kept): in both of those the engine keeps to its scalar step.
// Nothing happens on any other processor.
#pragma once

#include <cstdint>
#include <cstdlib>
#include <cstring>

inline void setTestFpMode()
{
#if defined(__arm__) && ! defined(__aarch64__)
    const char* mode = std::getenv ("CORTEX_FP_MODE");
    if (mode == nullptr)
        return;
    uint32_t fpscr;
    __asm__ volatile ("vmrs %0, fpscr" : "=r" (fpscr));
    fpscr &= ~((3u << 22) | (1u << 24));
    if (std::strcmp (mode, "ftz") == 0)
        fpscr |= 1u << 24;
    else if (std::strcmp (mode, "rz") == 0)
        fpscr |= (1u << 24) | (3u << 22);
    __asm__ volatile ("vmsr fpscr, %0" : : "r" (fpscr));
#endif
}
