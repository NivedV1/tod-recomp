#include "Timer.h"

#include <chrono>
#include <limits>

namespace
{
    using Clock = std::chrono::steady_clock;

    template <typename Unit>
    INT64 ClockCount()
    {
        return std::chrono::duration_cast<Unit>(Clock::now().time_since_epoch()).count();
    }
}

INT64 Timer::ClockCycles = 0;
INT64 Timer::TimeInitialSeconds = -1;
INT64 Timer::ClockCyclesInitial = 0;

DWORD Timer::GetMilliseconds()
{
    return static_cast<DWORD>(ClockCount<std::chrono::milliseconds>());
}

INT64 Timer::GetSeconds()
{
    // The engine time base is microseconds.
    return ClockCount<std::chrono::microseconds>();
}

INT64 Timer::ClockGetCycles()
{
    return ClockCycles;
}

INT64 Timer::ClockGetCyclesMilliseconds()
{
    return ClockCycles / 1000;
}

void Timer::Init()
{
    TimeInitialSeconds = GetSeconds();
    ClockCyclesInitial = __rdtsc();
}

void Timer::Calculate()
{
    if (TimeInitialSeconds < 0)
        return;

    const INT64 elapsedMicroseconds = GetSeconds() - TimeInitialSeconds;
    const INT64 currentCycles = __rdtsc();
    if (elapsedMicroseconds <= 0 || currentCycles <= ClockCyclesInitial)
        return;

    // Other engine callers time work directly with RDTSC.
    const long double cyclesPerSecond =
        (currentCycles - ClockCyclesInitial) * 1000000.0L / elapsedMicroseconds;
    if (cyclesPerSecond <= std::numeric_limits<INT64>::max())
        ClockCycles = static_cast<INT64>(cyclesPerSecond);
}
