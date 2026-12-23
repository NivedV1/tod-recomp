#pragma once
#include <cstdint>

// Set when --mission=... was supplied on the command line.
inline bool g_CompatMissionRequested = false;
inline uint32_t g_CompatRequestedMission = 0;

// Install the Node::TriggerGlobalScript hook used to select a mission without
// going through New Game. Does nothing when no mission was requested or when
// game_trace has already hooked the same function (game_trace calls
// CompatMissionApply from its own hook).
void CompatMissionInstall(uint32_t imageBase);

// Writes the requested mission index into the MissionCtrl script's
// Start_Mission variable when its mission-start script (0x2ED) is triggered.
void CompatMissionApply(void* node, uint32_t scriptId);
