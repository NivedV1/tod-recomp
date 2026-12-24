#pragma once

#include <algorithm>
#include <cstdint>

// Bink's decoder must consume inter-frame dependencies in order. Select the
// most recent frame due on the playback clock and discard only its predecessors
// from presentation. Frame numbers follow the shim's zero-based convention.
inline uint32_t CompatBinkDueFrame(uint32_t current, uint32_t frames,
                                   uint64_t elapsedUs, double rate)
{
    if (!frames || current >= frames || rate <= 0.0)
        return current;
    const double due = static_cast<double>(elapsedUs) * rate / 1000000.0;
    const uint32_t bounded = static_cast<uint32_t>(
        std::min(due, static_cast<double>(frames - 1)));
    return std::max(current, bounded);
}
