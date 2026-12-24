#include "bink_timing.h"

#include <cstdio>

int main()
{
    constexpr uint32_t frames = 647;
    if (CompatBinkDueFrame(0, frames, 0, 30.0) != 0 ||
        CompatBinkDueFrame(1, frames, 33334, 30.0) != 1 ||
        CompatBinkDueFrame(5, frames, 100000, 30.0) != 5 ||
        CompatBinkDueFrame(1, frames, 125000, 30.0) != 3 ||
        CompatBinkDueFrame(10, frames, 10000000, 30.0) != 300 ||
        CompatBinkDueFrame(600, frames, 30000000, 30.0) != 646 ||
        CompatBinkDueFrame(frames, frames, 30000000, 30.0) != frames ||
        CompatBinkDueFrame(0, frames, 1000000, 30000.0 / 1001.0) != 29)
        return 1;

    // A renderer presenting at 8 FPS should reach a 30 FPS movie's end in
    // about its authored duration rather than taking nearly four times longer.
    uint32_t current = 0;
    uint64_t elapsed = 0;
    while (current < frames)
    {
        current = CompatBinkDueFrame(current, frames, elapsed, 30.0) + 1;
        elapsed += 125000;
    }
    if (elapsed < 21500000 || elapsed > 21800000)
        return 2;
    std::puts("PASS: Bink playback catches up with the real-time clock");
    return 0;
}
