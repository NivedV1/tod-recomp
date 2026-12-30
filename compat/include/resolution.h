#pragma once
#include <cstdint>
#include <cstdio>

struct Resolution
{
    uint32_t width, height;
};

// Explicit launch resolution from --resolution=WIDTHxHEIGHT.
inline Resolution requestedMode{};

// Launch the SDL window in borderless fullscreen desktop mode (--fullscreen).
inline bool requestedFullscreen = false;

// Supported back-buffer modes. The first five preserve the original game's
// display-mode indices; the rest are additional widescreen/high-resolution
// modes.
inline constexpr Resolution kSupportedResolutions[] = {
    { 640, 480 },
    { 800, 600 },
    { 1024, 768 },
    { 1280, 1024 },
    { 1600, 1200 },
    { 1280, 720 },
    { 1366, 768 },
    { 1440, 900 },
    { 1600, 900 },
    { 1920, 1080 },
    { 1920, 1200 },
    { 2560, 1440 },
};
inline constexpr uint32_t kSupportedResolutionCount =
    static_cast<uint32_t>(sizeof(kSupportedResolutions) /
                           sizeof(kSupportedResolutions[0]));

// The five modes exposed by the game's settings screen. Index 1 stays
// 800x600, the game's default resolution.
inline constexpr Resolution kUiResolutionDefaults[] = {
    { 640, 480 },
    { 800, 600 },
    { 1024, 768 },
    { 1366, 768 },
    { 1920, 1080 },
};
inline constexpr uint32_t kUiResolutionCount =
    static_cast<uint32_t>(sizeof(kUiResolutionDefaults) /
                           sizeof(kUiResolutionDefaults[0]));

inline bool CompatResolutionEqual(const Resolution& a, const Resolution& b)
{
    return a.width == b.width && a.height == b.height;
}

inline float CompatResolutionAspect(const uint32_t width,
                                     const uint32_t height)
{
    if (!width || !height)
        return 0.f;
    return static_cast<float>(width) / static_cast<float>(height);
}

inline bool CompatResolutionUsesWideHud(const uint32_t width,
                                         const uint32_t height)
{
    return CompatResolutionAspect(width, height) > 1.5f;
}

inline bool CompatResolutionIsSupported(const uint32_t width,
                                         const uint32_t height)
{
    if (!width || !height)
        return false;
    for (uint32_t i = 0; i < kSupportedResolutionCount; ++i)
        if (kSupportedResolutions[i].width == width &&
            kSupportedResolutions[i].height == height)
            return true;
    return false;
}

// Picks the best supported back-buffer mode for a display whose dimensions
// are given in either orientation.  Prefers the closest aspect ratio, then
// the largest mode that fits inside the display, so a 16:9 phone gets
// 1280x720/1920x1080 (wide HUD) instead of the 4:3 engine default.
inline bool CompatResolutionChooseForDisplay(const uint32_t displayWidth,
                                              const uint32_t displayHeight,
                                              Resolution* const out)
{
    if (!out || !displayWidth || !displayHeight)
        return false;
    const uint32_t width =
        displayWidth >= displayHeight ? displayWidth : displayHeight;
    const uint32_t height =
        displayWidth >= displayHeight ? displayHeight : displayWidth;
    const float displayAspect = CompatResolutionAspect(width, height);
    const Resolution* best = nullptr;
    float bestAspectDelta = 0.f;
    uint64_t bestArea = 0;
    for (uint32_t i = 0; i < kSupportedResolutionCount; ++i)
    {
        const Resolution& mode = kSupportedResolutions[i];
        if (mode.width > width || mode.height > height)
            continue;
        float delta = CompatResolutionAspect(mode.width, mode.height) -
                      displayAspect;
        if (delta < 0.f)
            delta = -delta;
        // Aspect is the primary key; ignore differences under 1% so a larger
        // exact-ish mode wins on area.
        const bool sameAspect = delta <= bestAspectDelta * 1.01f + 0.005f;
        const uint64_t area = static_cast<uint64_t>(mode.width) * mode.height;
        if (!best || (!sameAspect && delta < bestAspectDelta) ||
            (sameAspect && area > bestArea))
        {
            best = &mode;
            bestAspectDelta = delta;
            bestArea = area;
        }
    }
    if (!best)
        return false;
    *out = *best;
    return true;
}

inline bool CompatResolutionParse(const char* const text, Resolution* const out)
{
    if (!text || !out)
        return false;
    unsigned int width = 0;
    unsigned int height = 0;
    char trailing = 0;
    if (std::sscanf(text, "%ux%u%c", &width, &height, &trailing) != 2)
        return false;
    if (!CompatResolutionIsSupported(width, height))
        return false;
    out->width = width;
    out->height = height;
    return true;
}

// Map the game's original resolution text-slot ids (from HUD.fragment) to the
// corresponding settings-menu option index.
inline int CompatResolutionUiIndexForTextSlot(const int slot)
{
    switch (slot)
    {
    case 281: return 0;
    case 282: return 1;
    case 283: return 2;
    case 143: return 3;
    case 144: return 4;
    default: return -1;
    }
}
