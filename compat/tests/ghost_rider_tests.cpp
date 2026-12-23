#include "ghost_rider.h"

#include <cstdint>
#include <cstdio>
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
    check(!CompatGhostRiderRequested(), "ghost rider is off by default");
    CompatGhostRiderRequest();
    check(CompatGhostRiderRequested(), "request enables ghost rider");
    CompatGhostRiderInit();

    // No player draw recorded yet: no overlay.
    uint32_t width = 0, height = 0;
    check(CompatGhostRiderBuildOverlay(320, 240, &width, &height) == nullptr &&
              width == 0 && height == 0,
          "overlay is not built before a player draw");

    // A random texture must not match any target.
    std::vector<uint8_t> pixels(32 * 32 * 4, 0x5A);
    const char* matched = nullptr;
    check(!CompatGhostRiderOverrideTexture(32, 32, pixels.data(), &matched),
          "unrelated texture is not overridden");

    // Record a player rectangle and build the full-frame overlay.
    CompatGhostRiderRecordScreenRect(120.0f, 80.0f, 200.0f, 220.0f);
    uint8_t* overlay = CompatGhostRiderBuildOverlay(320, 240, &width, &height);
    check(overlay != nullptr, "overlay is built after recording a player draw");
    check(width == 320 && height == 240,
          "overlay covers the full frame");
    bool anyAlpha = false;
    bool outsideAlpha = false;
    bool nearPlayer = false;
    if (overlay)
    {
        for (uint32_t y = 0; y < height; ++y)
        {
            for (uint32_t x = 0; x < width; ++x)
            {
                const uint8_t alpha =
                    overlay[(static_cast<size_t>(y) * width + x) * 4u + 3u];
                if (alpha)
                    anyAlpha = true;
                if (alpha && x < 40 && y > 200)
                    outsideAlpha = true;
                if (alpha && x >= 100 && x <= 220 && y >= 20 && y <= 220)
                    nearPlayer = true;
            }
        }
    }
    check(anyAlpha, "overlay contains visible flame pixels");
    check(nearPlayer, "overlay flames are around the recorded player rect");
    check(!outsideAlpha,
          "overlay flames stay near the player rectangle");
    bool chainAlpha = false;
    if (overlay)
    {
        for (uint32_t y = 120; y <= 190 && !chainAlpha; ++y)
            for (uint32_t x = 210; x <= 270 && !chainAlpha; ++x)
                if (overlay[(static_cast<size_t>(y) * width + x) * 4u + 3u])
                    chainAlpha = true;
    }
    check(chainAlpha,
          "Flame Chain is drawn from the player toward its target");

    CompatGhostRiderEndFrame();
    check(CompatGhostRiderBuildOverlay(320, 240, &width, &height) == nullptr,
          "end of frame clears the recorded player rect");

    // Existing-vehicle Hellcycle overlay and fading fire trail.
    CompatGhostRiderRecordVehicleRect(60.0f, 100.0f, 140.0f, 160.0f);
    overlay = CompatGhostRiderBuildOverlay(320, 240, &width, &height);
    check(overlay != nullptr,
          "vehicle overlay is built after recording a vehicle draw");
    bool vehicleAlpha = false;
    if (overlay)
    {
        for (uint32_t y = 100; y <= 160 && !vehicleAlpha; ++y)
            for (uint32_t x = 60; x <= 140 && !vehicleAlpha; ++x)
                if (overlay[(static_cast<size_t>(y) * width + x) * 4u + 3u])
                    vehicleAlpha = true;
    }
    check(vehicleAlpha,
          "vehicle flames appear inside the recorded vehicle rect");

    CompatGhostRiderEndFrame();
    overlay = CompatGhostRiderBuildOverlay(320, 240, &width, &height);
    check(overlay != nullptr,
          "fire trail persists for a frame after the vehicle draw");
    for (int i = 0; i < 50; ++i)
        CompatGhostRiderEndFrame();
    check(CompatGhostRiderBuildOverlay(320, 240, &width, &height) == nullptr,
          "fire trail fades out");

    if (failures == 0)
        std::printf("all ghost rider tests passed\n");
    else
        std::printf("%d ghost rider test(s) failed\n", failures);
    return failures == 0 ? 0 : 1;
}
