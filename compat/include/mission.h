#pragma once
#include <cctype>
#include <cstdint>
#include <cstring>

// Direct mission selection (--mission=NAME|INDEX). The index is the value
// stored in the Missions.fragment mission node property 0xB43, which the
// MissionCtrl script uses as its Start_Mission variable. Names come from
// /data/Overdose_THE_GAME/Missions/Missions.fragment.
struct CompatMissionEntry
{
    const char* name;
    uint32_t index;
};

inline constexpr CompatMissionEntry kCompatMissions[] = {
    { "MM010_ErnestoCruz", 0 },
    { "MM013_TommyCruz", 1 },
    { "InterMission_AFTER_Tommy", 2 },
    { "MM020_ContactMarco", 3 },
    { "InterMission_AFTER_Marco", 4 },
    { "MM030_SmashTheStash", 5 },
    { "MM032_GetTheCar", 6 },
    { "InterMission_AFTER_GetTheCar", 7 },
    { "MM040_GetTheTrucks", 8 },
    { "InterMission_AFTER_GetTheTrucks", 9 },
    { "MM050_EscortTheTrucks", 10 },
    { "MM055_Ambush", 11 },
    { "MM058_Escape", 12 },
    { "InterMission_AFTER_Escape", 13 },
    { "MM061_ElMachoBarMeeting", 14 },
    { "MM066_BrakeIntoSafe", 16 },
    { "InterMission_AFTER_BreakIntoSafe", 17 },
    { "MM070_ElvezCardealer", 18 },
    { "InterMission_AFTER_Elvez", 19 },
    { "MM075_Hacienda", 20 },
    { "MM080_HighwayBridge", 21 },
    { "InterMission_AFTER_Bridge", 22 },
    { "MM090_GetMilitaryInfo", 23 },
    { "MM092_EscapeJungle", 24 },
    { "InterMission_AFTER_Jungle", 25 },
    { "MM100_GetToTheDEAHQ", 26 },
    { "MM110_DEAHQVault", 27 },
    { "MM120_RunawayTrain", 28 },
    { "ARCADE_CHALLENGE_02", 30 },
    { "ARCADE_CHALLENGE_03", 33 },
    { "ARCADE_CHALLENGE_04", 55 },
    { "ARCADE_CHALLENGE_05", 35 },
    { "ARCADE_CHALLENGE_06", 38 },
    { "ARCADE_CHALLENGE_07", 59 },
    { "ARCADE_CHALLENGE_08", 31 },
    { "ARCADE_CHALLENGE_09", 37 },
    { "ARCADE_CHALLENGE_10", 60 },
    { "ARCADE_CHALLENGE_11", 44 },
    { "ARCADE_CHALLENGE_12", 41 },
    { "ARCADE_CHALLENGE_13", 39 },
    { "ARCADE_CHALLENGE_14", 67 },
    { "ARCADE_CHALLENGE_15", 36 },
    { "ARCADE_CHALLENGE_16", 58 },
    { "ARCADE_CHALLENGE_17", 49 },
    { "ARCADE_CHALLENGE_18", 68 },
    { "ARCADE_CHALLENGE_19", 63 },
    { "ARCADE_CHALLENGE_20", 47 },
    { "ARCADE_CHALLENGE_21", 46 },
    { "ARCADE_CHALLENGE_22", 32 },
    { "ARCADE_CHALLENGE_23", 45 },
    { "ARCADE_CHALLENGE_24", 56 },
    { "ARCADE_CHALLENGE_25", 65 },
    { "ARCADE_CHALLENGE_26", 50 },
    { "ARCADE_CHALLENGE_27", 54 },
    { "ARCADE_CHALLENGE_28", 66 },
    { "ARCADE_CHALLENGE_29", 34 },
    { "ARCADE_CHALLENGE_30", 42 },
    { "ARCADE_CHALLENGE_31", 62 },
    { "ARCADE_CHALLENGE_32", 40 },
    { "ARCADE_CHALLENGE_33", 48 },
    { "ARCADE_CHALLENGE_34", 69 },
    { "ARCADE_CHALLENGE_01", 64 },
    { "Tutorial_01", 70 },
};

inline constexpr uint32_t kCompatMissionCount =
    static_cast<uint32_t>(sizeof(kCompatMissions) /
                           sizeof(kCompatMissions[0]));

inline bool CompatMissionNamesEqual(const char* a, const char* b)
{
    if (!a || !b)
        return false;
    while (*a && *b)
    {
        const int ca = std::tolower(static_cast<unsigned char>(*a));
        const int cb = std::tolower(static_cast<unsigned char>(*b));
        if (ca != cb)
            return false;
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

// Returns the mission index for a mission name (case-insensitive), or -1.
inline int CompatMissionIndexByName(const char* name)
{
    if (!name || !*name)
        return -1;
    for (uint32_t i = 0; i < kCompatMissionCount; ++i)
    {
        if (CompatMissionNamesEqual(kCompatMissions[i].name, name))
            return static_cast<int>(kCompatMissions[i].index);
    }
    return -1;
}

// Returns the mission name for an index, or nullptr when unknown.
inline const char* CompatMissionNameByIndex(const uint32_t index)
{
    for (uint32_t i = 0; i < kCompatMissionCount; ++i)
    {
        if (kCompatMissions[i].index == index)
            return kCompatMissions[i].name;
    }
    return nullptr;
}

// Parses "NAME" or a decimal index. Returns false on invalid input.
inline bool CompatMissionParse(const char* text, uint32_t* outIndex)
{
    if (!text || !*text || !outIndex)
        return false;
    bool allDigits = true;
    for (const char* p = text; *p; ++p)
    {
        if (!std::isdigit(static_cast<unsigned char>(*p)))
        {
            allDigits = false;
            break;
        }
    }
    if (allDigits)
    {
        uint64_t value = 0;
        for (const char* p = text; *p; ++p)
        {
            value = value * 10 + static_cast<uint64_t>(*p - '0');
            if (value > 0xFFFFu)
                return false;
        }
        *outIndex = static_cast<uint32_t>(value);
        return true;
    }
    const int index = CompatMissionIndexByName(text);
    if (index < 0)
        return false;
    *outIndex = static_cast<uint32_t>(index);
    return true;
}
