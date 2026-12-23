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
