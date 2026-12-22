#include "fps_overlay.h"

#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <vector>

namespace
{
    int failures = 0;

    void check(const bool ok, const char* const what)
    {
        std::printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
        if (!ok)
            ++failures;
    }
}

int main()
{
    // Environment flag: unset means disabled, non-empty/non-"0" enables it.
    unsetenv("TOD_COMPAT_SHOW_FPS");
    check(!CompatFpsOverlayEnabled(), "disabled when env unset");
    setenv("TOD_COMPAT_SHOW_FPS", "0", 1);
    check(!CompatFpsOverlayEnabled(), "disabled when env is 0");
    setenv("TOD_COMPAT_SHOW_FPS", "1", 1);
    check(CompatFpsOverlayEnabled(), "enabled when env is 1");
    unsetenv("TOD_COMPAT_SHOW_FPS");
    check(!CompatFpsOverlayEnabled(), "disabled again when env unset");
    CompatFpsOverlaySetEnabled(true);
    check(CompatFpsOverlayEnabled(),
          "explicit API enables without env (--show-fps)");
    setenv("TOD_COMPAT_SHOW_FPS", "1", 1);
    CompatFpsOverlaySetEnabled(false);
    check(CompatFpsOverlayEnabled(), "env and explicit flag are ORed");
    unsetenv("TOD_COMPAT_SHOW_FPS");
    CompatFpsOverlaySetEnabled(false);
    check(!CompatFpsOverlayEnabled(), "explicit disable with env unset");

    char text[64] = {};
    size_t length = CompatFpsOverlayFormatText(text, sizeof(text), 123.4);
    check(length == 10 && std::strcmp(text, "FPS: 123.4") == 0,
          "format 123.4");
    length = CompatFpsOverlayFormatText(text, sizeof(text), 59.94);
    check(length == 9 && std::strcmp(text, "FPS: 59.9") == 0,
          "format 59.94");
    length = CompatFpsOverlayFormatText(text, sizeof(text), 0.0);
    check(length == 8 && std::strcmp(text, "FPS: 0.0") == 0,
          "format 0.0");
    char tiny[5] = {};
    length = CompatFpsOverlayFormatText(tiny, sizeof(tiny), 123.4);
    check(length == 4 && std::strcmp(tiny, "FPS:") == 0,
          "format truncates to buffer size");
    check(CompatFpsOverlayFormatText(nullptr, 10, 1.0) == 0,
          "format rejects null buffer");
    check(CompatFpsOverlayFormatText(text, 0, 1.0) == 0,
          "format rejects zero size");

    // Draw into a small ARGB8888 surface with a guard area after the pixels.
    const uint32_t width = 64;
    const uint32_t height = 32;
    const uint32_t pitch = width * 4;
    const size_t imageSize = static_cast<size_t>(pitch) * height;
    const size_t guardSize = 64;
    std::vector<uint8_t> buffer(imageSize + guardSize, 0x40);
    std::memset(buffer.data() + imageSize, 0xAB, guardSize);

    CompatFpsOverlayDrawArgb8888(buffer.data(), width, height, pitch, 123.4);

    bool guardIntact = true;
    for (size_t i = 0; i < guardSize; ++i)
    {
        if (buffer[imageSize + i] != 0xAB)
            guardIntact = false;
    }
    check(guardIntact, "draw leaves trailing guard bytes untouched");

    // Top-left background was darkened from 0x40 to ~0x17.
    const uint8_t background = buffer[3 * pitch + 3 * 4];
    check(background < 0x40 && background > 0,
          "draw darkens background behind overlay");

    // The text region must contain some fully white glyph pixels.
    bool foundWhite = false;
    for (uint32_t y = 0; y < 24 && !foundWhite; ++y)
    {
        for (uint32_t x = 0; x < width; ++x)
        {
            const uint8_t* const p =
                buffer.data() + static_cast<size_t>(y) * pitch + x * 4;
            if (p[0] == 255 && p[1] == 255 && p[2] == 255)
            {
                foundWhite = true;
                break;
            }
        }
    }
    check(foundWhite, "draw writes white text pixels");

    // Far corner outside the overlay must be untouched.
    bool farUntouched = true;
    for (uint32_t y = height - 4; y < height; ++y)
    {
        for (uint32_t x = width - 4; x < width; ++x)
        {
            const uint8_t* const p =
                buffer.data() + static_cast<size_t>(y) * pitch + x * 4;
            if (p[0] != 0x40 || p[1] != 0x40 || p[2] != 0x40)
                farUntouched = false;
        }
    }
    check(farUntouched, "draw leaves pixels outside overlay untouched");

    // Padded pitch and tiny clipped surfaces must not write out of bounds.
    const uint32_t paddedPitch = 40 * 4 + 32;
    const size_t paddedSize =
        static_cast<size_t>(paddedPitch) * 8;
    std::vector<uint8_t> padded(paddedSize + guardSize, 0x55);
    std::memset(padded.data() + paddedSize, 0xAB, guardSize);
    CompatFpsOverlayDrawArgb8888(padded.data(), 40, 8, paddedPitch, 123.4);
    bool paddedGuardIntact = true;
    for (size_t i = 0; i < guardSize; ++i)
    {
        if (padded[paddedSize + i] != 0xAB)
            paddedGuardIntact = false;
    }
    check(paddedGuardIntact, "draw clips to tiny surface with padded pitch");

    // Invalid arguments must be ignored.
    CompatFpsOverlayDrawArgb8888(nullptr, width, height, pitch, 1.0);
    CompatFpsOverlayDrawArgb8888(buffer.data(), 0, height, pitch, 1.0);
    CompatFpsOverlayDrawArgb8888(buffer.data(), width, height, 4, 1.0);
    check(true, "draw ignores invalid arguments");

    // GPU-compositable RGBA8 overlay.
    const uint8_t* rgba = nullptr;
    uint32_t rgbaWidth = 0;
    uint32_t rgbaHeight = 0;
    check(CompatFpsOverlayBuildRgba(320, 240, 123.4, &rgba, &rgbaWidth,
                                     &rgbaHeight),
          "rgba build succeeds");
    // "FPS: 123.4" is 10 chars; at scale 2:
    // text = 10*10 + 9*2 = 118, box = 118+8 x 14+8 = 126x22,
    // image = box + 3px border on each side = 132x28.
    check(rgba != nullptr && rgbaWidth == 132 && rgbaHeight == 28,
          "rgba dimensions match scale-2 layout plus border");

    bool borderTransparent = rgba != nullptr;
    if (rgba)
    {
        for (uint32_t x = 0; x < rgbaWidth; ++x)
        {
            for (uint32_t y = 0; y < rgbaHeight; ++y)
            {
                const bool onBorder =
                    x < 3 || y < 3 || x >= rgbaWidth - 3 ||
                    y >= rgbaHeight - 3;
                if (!onBorder)
                    continue;
                const uint8_t* const p =
                    rgba + (static_cast<size_t>(y) * rgbaWidth + x) * 4;
                if (p[0] != 0 || p[1] != 0 || p[2] != 0 || p[3] != 0)
                    borderTransparent = false;
            }
        }
    }
    check(borderTransparent, "rgba image has transparent border");

    bool boxPixelOk = false;
    if (rgba)
    {
        const uint8_t* const p =
            rgba + (3 * static_cast<size_t>(rgbaWidth) + 3) * 4;
        boxPixelOk = p[0] == 0 && p[1] == 0 && p[2] == 0 && p[3] == 160;
    }
    check(boxPixelOk, "rgba dark box starts at (3,3) with alpha 160");

    bool foundOpaqueWhite = false;
    if (rgba)
    {
        for (uint32_t y = 3; y < rgbaHeight - 3 && !foundOpaqueWhite; ++y)
        {
            for (uint32_t x = 3; x < rgbaWidth - 3; ++x)
            {
                const uint8_t* const p =
                    rgba + (static_cast<size_t>(y) * rgbaWidth + x) * 4;
                if (p[0] == 255 && p[1] == 255 && p[2] == 255 &&
                    p[3] == 255)
                {
                    foundOpaqueWhite = true;
                    break;
                }
            }
        }
    }
    check(foundOpaqueWhite, "rgba image contains opaque white glyphs");

    std::vector<uint8_t> firstImage;
    if (rgba)
        firstImage.assign(rgba, rgba + static_cast<size_t>(rgbaWidth) *
                                            rgbaHeight * 4);
    const uint8_t* changedRgba = nullptr;
    uint32_t changedWidth = 0;
    uint32_t changedHeight = 0;
    check(CompatFpsOverlayBuildRgba(320, 240, 999.9, &changedRgba,
                                     &changedWidth, &changedHeight),
          "rgba rebuild with different fps succeeds");
    bool imageChanged = changedRgba != nullptr &&
                         changedWidth == rgbaWidth &&
                         changedHeight == rgbaHeight &&
                         firstImage.size() ==
                             static_cast<size_t>(changedWidth) *
                                 changedHeight * 4;
    if (imageChanged)
    {
        bool different = false;
        for (size_t i = 0; i < firstImage.size(); ++i)
        {
            if (firstImage[i] != changedRgba[i])
            {
                different = true;
                break;
            }
        }
        imageChanged = different;
    }
    check(imageChanged, "rgba image changes with fps text");

    const uint8_t* smallRgba = nullptr;
    uint32_t smallWidth = 0;
    uint32_t smallHeight = 0;
    check(CompatFpsOverlayBuildRgba(320, 239, 123.4, &smallRgba,
                                     &smallWidth, &smallHeight),
          "rgba build with height below 240 succeeds");
    // At scale 1: text = 10*5 + 9*1 = 59, box = 67x15, image = 73x21.
    check(smallRgba != nullptr && smallWidth == 73 && smallHeight == 21,
          "rgba dimensions follow scale rule at height 239");

    const uint8_t* sentinel =
        reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(1));
    const uint8_t* invalidRgba = sentinel;
    uint32_t invalidWidth = 7;
    uint32_t invalidHeight = 7;
    check(!CompatFpsOverlayBuildRgba(320, 240, 123.4, nullptr,
                                      &invalidWidth, &invalidHeight) &&
              invalidWidth == 0 && invalidHeight == 0,
          "rgba rejects null pixels and zeroes outputs");
    invalidRgba = sentinel;
    invalidHeight = 7;
    check(!CompatFpsOverlayBuildRgba(320, 240, 123.4, &invalidRgba,
                                      nullptr, &invalidHeight) &&
              invalidRgba == nullptr && invalidHeight == 0,
          "rgba rejects null width and zeroes outputs");
    invalidRgba = sentinel;
    invalidWidth = 7;
    check(!CompatFpsOverlayBuildRgba(320, 240, 123.4, &invalidRgba,
                                      &invalidWidth, nullptr) &&
              invalidRgba == nullptr && invalidWidth == 0,
          "rgba rejects null height and zeroes outputs");
    invalidRgba = sentinel;
    invalidWidth = 7;
    invalidHeight = 7;
    check(!CompatFpsOverlayBuildRgba(0, 240, 123.4, &invalidRgba,
                                      &invalidWidth, &invalidHeight) &&
              invalidRgba == nullptr && invalidWidth == 0 &&
              invalidHeight == 0,
          "rgba rejects zero frame width");
    invalidRgba = sentinel;
    invalidWidth = 7;
    invalidHeight = 7;
    check(!CompatFpsOverlayBuildRgba(320, 0, 123.4, &invalidRgba,
                                      &invalidWidth, &invalidHeight) &&
              invalidRgba == nullptr && invalidWidth == 0 &&
              invalidHeight == 0,
          "rgba rejects zero frame height");

    return failures == 0 ? 0 : 1;
}
