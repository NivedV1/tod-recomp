#include "Timer.h"

#include <chrono>
#include <cstdio>
#include <thread>

int main()
{
    Timer::Calculate();
    if (Timer::ClockGetCycles() != 0)
    {
        std::fputs("Timer calibrated before initialization\n", stderr);
        return 1;
    }

    Timer::Init();
    const INT64 beforeMilliseconds = Timer::GetSeconds();
    const DWORD milliseconds = Timer::GetMilliseconds();
    const INT64 startMicroseconds = Timer::GetSeconds();
    const DWORD earliest = static_cast<DWORD>(beforeMilliseconds / 1000);
    const DWORD latest = static_cast<DWORD>(startMicroseconds / 1000);
    if (milliseconds - earliest > latest - earliest)
    {
        std::fputs("Millisecond and microsecond clocks disagree\n", stderr);
        return 1;
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    const INT64 elapsedMicroseconds = Timer::GetSeconds() - startMicroseconds;
    if (elapsedMicroseconds < 19000)
    {
        std::fputs("Unexpected elapsed time or timer units\n", stderr);
        return 1;
    }

    Timer::Calculate();
    const INT64 cyclesPerSecond = Timer::ClockGetCycles();
    const INT64 cyclesPerMillisecond = Timer::ClockGetCyclesMilliseconds();
    if (cyclesPerMillisecond <= 0 || cyclesPerMillisecond != cyclesPerSecond / 1000)
    {
        std::fputs("Invalid cycle calibration\n", stderr);
        return 1;
    }

    const INT64 comparisonStart = Timer::GetSeconds();
    const UINT64 startCycles = __rdtsc();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    const UINT64 endCycles = __rdtsc();
    const INT64 comparisonElapsed = Timer::GetSeconds() - comparisonStart;
    if (endCycles <= startCycles || comparisonElapsed <= 0)
    {
        std::fputs("Cycle counter failed to advance\n", stderr);
        return 1;
    }

    const long double measuredRate = (endCycles - startCycles) * 1000000.0L / comparisonElapsed;
    if (measuredRate < cyclesPerSecond / 2.0L || measuredRate > cyclesPerSecond * 2.0L)
    {
        std::fputs("Calibration disagrees with the engine cycle counter\n", stderr);
        return 1;
    }

    std::printf("Timer ready: %lld us elapsed, %lld cycles/ms\n",
                static_cast<long long>(elapsedMicroseconds),
                static_cast<long long>(cyclesPerMillisecond));
    return 0;
}
