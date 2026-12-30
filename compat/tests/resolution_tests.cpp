#include "resolution.h"

#include <cstdio>
#include <cstring>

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
    Resolution mode{};
    check(CompatResolutionParse("640x480", &mode) && mode.width == 640 &&
              mode.height == 480,
          "parse 640x480");
    check(CompatResolutionParse("800x600", &mode) && mode.width == 800 &&
              mode.height == 600,
          "parse 800x600");
    check(CompatResolutionParse("1366x768", &mode) && mode.width == 1366 &&
              mode.height == 768,
          "parse 1366x768");
    check(CompatResolutionParse("1920x1080", &mode) &&
              mode.width == 1920 && mode.height == 1080,
          "parse 1920x1080");
    check(CompatResolutionParse("2560x1440", &mode) &&
              mode.width == 2560 && mode.height == 1440,
          "parse 2560x1440");

    Resolution chosen{};
    check(CompatResolutionChooseForDisplay(1280, 720, &chosen) &&
              chosen.width == 1280 && chosen.height == 720,
          "default mode for 1280x720 display is 1280x720 (16:9)");
    check(CompatResolutionChooseForDisplay(1920, 1080, &chosen) &&
              chosen.width == 1920 && chosen.height == 1080,
          "default mode for 1920x1080 display is 1920x1080");
    check(CompatResolutionChooseForDisplay(800, 1280, &chosen) &&
              chosen.width == 1280 && chosen.height == 720,
          "portrait display is rotated before choosing a mode");
    check(CompatResolutionChooseForDisplay(720, 1280, &chosen) &&
              chosen.width == 1280 && chosen.height == 720,
          "720x1280 phone chooses 1280x720");
    check(CompatResolutionChooseForDisplay(2048, 1536, &chosen) &&
              chosen.width == 1600 && chosen.height == 1200,
          "4:3 tablet chooses the largest 4:3 mode that fits");
    check(CompatResolutionChooseForDisplay(1024, 600, &chosen) &&
              chosen.width == 800 && chosen.height == 600,
          "small 16:9 display falls back to the largest mode that fits");
    check(!CompatResolutionChooseForDisplay(320, 240, &chosen),
          "display smaller than every supported mode has no choice");

    check(CompatResolutionAspect(640, 480) == 640.0f / 480.0f,
          "aspect 640x480 is 4:3");
    check(CompatResolutionAspect(800, 600) == 800.0f / 600.0f,
          "aspect 800x600 is 4:3");
    check(CompatResolutionAspect(1366, 768) == 1366.0f / 768.0f,
          "aspect 1366x768 is its exact viewport ratio");
    check(CompatResolutionAspect(1920, 1080) == 1920.0f / 1080.0f,
          "aspect 1920x1080 is 16:9");
    check(CompatResolutionAspect(1920, 1200) == 1920.0f / 1200.0f,
          "aspect 1920x1200 is 16:10");
    check(CompatResolutionAspect(0, 1080) == 0.0f,
          "aspect rejects zero width");
    check(CompatResolutionAspect(1920, 0) == 0.0f,
          "aspect rejects zero height");

    check(!CompatResolutionUsesWideHud(640, 480),
          "640x480 keeps 4:3 HUD layout");
    check(!CompatResolutionUsesWideHud(800, 600),
          "800x600 keeps 4:3 HUD layout");
    check(!CompatResolutionUsesWideHud(1280, 1024),
          "1280x1024 keeps non-wide HUD layout");
    check(CompatResolutionUsesWideHud(1366, 768),
          "1366x768 enables wide HUD layout");
    check(CompatResolutionUsesWideHud(1920, 1080),
          "1920x1080 enables wide HUD layout");
    check(CompatResolutionUsesWideHud(1920, 1200),
          "1920x1200 enables wide HUD layout");
    check(!CompatResolutionUsesWideHud(0, 1080),
          "zero width does not enable wide HUD");

    check(!CompatResolutionParse("1025x700", &mode),
          "reject unsupported 1025x700");
    check(!CompatResolutionParse("1920X1080", &mode),
          "reject uppercase separator");
    check(!CompatResolutionParse("1920x1080x", &mode),
          "reject trailing characters");
    check(!CompatResolutionParse("1920", &mode), "reject missing height");
    check(!CompatResolutionParse("", &mode), "reject empty string");
    check(!CompatResolutionParse(nullptr, &mode), "reject null string");
    check(!CompatResolutionParse("1920x1080", nullptr),
          "reject null output");

    check(kUiResolutionCount == 5, "five settings-menu modes");
    check(kUiResolutionDefaults[1].width == 800 &&
              kUiResolutionDefaults[1].height == 600,
          "index 1 remains 800x600");
    bool has1366 = false;
    bool has1920 = false;
    for (uint32_t i = 0; i < kUiResolutionCount; ++i)
    {
        if (kUiResolutionDefaults[i].width == 1366 &&
            kUiResolutionDefaults[i].height == 768)
            has1366 = true;
        if (kUiResolutionDefaults[i].width == 1920 &&
            kUiResolutionDefaults[i].height == 1080)
            has1920 = true;
    }
    check(has1366, "UI modes include 1366x768");
    check(has1920, "UI modes include 1920x1080");

    check(CompatResolutionUiIndexForTextSlot(281) == 0,
          "text slot 281 -> index 0");
    check(CompatResolutionUiIndexForTextSlot(282) == 1,
          "text slot 282 -> index 1");
    check(CompatResolutionUiIndexForTextSlot(283) == 2,
          "text slot 283 -> index 2");
    check(CompatResolutionUiIndexForTextSlot(143) == 3,
          "text slot 143 -> index 3");
    check(CompatResolutionUiIndexForTextSlot(144) == 4,
          "text slot 144 -> index 4");
    check(CompatResolutionUiIndexForTextSlot(0) == -1,
          "unrelated text slot rejected");

    if (failures)
        std::printf("%d resolution test(s) failed\n", failures);
    return failures == 0 ? 0 : 1;
}
