#include "mission.h"

#include <cstdio>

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
    check(CompatMissionIndexByName("MM010_ErnestoCruz") == 0,
          "MM010_ErnestoCruz -> 0");
    check(CompatMissionIndexByName("mm010_ernestocruz") == 0,
          "mission lookup is case-insensitive");
    check(CompatMissionIndexByName("MM020_ContactMarco") == 3,
          "MM020_ContactMarco -> 3");
    check(CompatMissionIndexByName("InterMission_AFTER_Tommy") == 2,
          "InterMission_AFTER_Tommy -> 2");
    check(CompatMissionIndexByName("MM120_RunawayTrain") == 28,
          "MM120_RunawayTrain -> 28");
    check(CompatMissionIndexByName("ARCADE_CHALLENGE_01") == 64,
          "ARCADE_CHALLENGE_01 -> 64");
    check(CompatMissionIndexByName("Tutorial_01") == 70,
          "Tutorial_01 -> 70");
    check(CompatMissionIndexByName("NoSuchMission") == -1,
          "unknown mission name rejected");
    check(CompatMissionIndexByName("") == -1, "empty mission name rejected");
    check(CompatMissionIndexByName(nullptr) == -1,
          "null mission name rejected");

    check(CompatMissionNameByIndex(0) &&
              std::strcmp(CompatMissionNameByIndex(0), "MM010_ErnestoCruz") == 0,
          "index 0 name");
    check(CompatMissionNameByIndex(3) &&
              std::strcmp(CompatMissionNameByIndex(3), "MM020_ContactMarco") == 0,
          "index 3 name");
    check(CompatMissionNameByIndex(70) &&
              std::strcmp(CompatMissionNameByIndex(70), "Tutorial_01") == 0,
          "index 70 name");
    check(CompatMissionNameByIndex(9999) == nullptr,
          "unknown index has no name");

    uint32_t index = 999;
    check(CompatMissionParse("MM030_SmashTheStash", &index) && index == 5,
          "parse mission name");
    check(CompatMissionParse("mm030_smashTheStash", &index) && index == 5,
          "parse mission name case-insensitively");
    check(CompatMissionParse("16", &index) && index == 16,
          "parse numeric index");
    check(CompatMissionParse("3", &index) && index == 3,
          "parse numeric index 3");
    check(!CompatMissionParse("0x10", &index),
          "reject non-decimal index");
    check(!CompatMissionParse("70000", &index),
          "reject out-of-range index");
    check(!CompatMissionParse("Unknown", &index),
          "reject unknown mission name");
    check(!CompatMissionParse("", &index), "reject empty string");
    check(!CompatMissionParse(nullptr, &index), "reject null string");
    check(!CompatMissionParse("MM010_ErnestoCruz", nullptr),
          "reject null output");
    check(CompatMissionParse("MM020_ContactMarco", &index) && index == 3,
          "parse MM020_ContactMarco");

    // Every table entry must have a unique index and name.
    bool unique = true;
    for (uint32_t i = 0; i < kCompatMissionCount && unique; ++i)
    {
        for (uint32_t j = i + 1; j < kCompatMissionCount; ++j)
        {
            if (kCompatMissions[i].index == kCompatMissions[j].index ||
                CompatMissionNamesEqual(kCompatMissions[i].name,
                                         kCompatMissions[j].name))
                unique = false;
        }
    }
    check(unique, "mission table has unique names and indices");

    if (failures)
        std::printf("%d mission test(s) failed\n", failures);
    return failures == 0 ? 0 : 1;
}
