#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

struct CompatCharacterState
{
    uint32_t address = 0;
    // Node::GetPos coordinates. Parent/world transformation is not applied.
    float position[3] = {};
    bool player = false;
    float worldPosition[3] = {};
    bool worldPositionValid = false;
};

struct CompatGameSnapshot
{
    uint32_t player = 0;
    std::vector<CompatCharacterState> characters;
};

struct CompatPlayerNodeProbe
{
    uint32_t root = 0;
    uint32_t character = 0;
    uint32_t matches = 0;
    bool direct = false;
};

// Diagnostic only: locate the script's PLAYER_NODE and check scene-list
// membership or ancestry. A unique descendant is not proof of identity.
bool CompatProbePlayerNode(uint32_t commonSlot, uint32_t container,
                           CompatPlayerNodeProbe* out);

// GOG-specific, opt-in hooks. Call before entering the guest, on its thread.
bool CompatGameStateInstall(uint32_t imageBase);
void CompatGameStateTraceFrame(bool playerDrawn);

// Reads the verified {data, count, capacity} container; fails closed and clears
// output on malformed/unreadable input. Non-player entries are not enemies.
bool CompatReadCharacterSnapshot(uint32_t container, uint32_t capturedPlayer,
                                 CompatGameSnapshot* out, bool discoverPlayer = false,
                                 uint32_t scriptPlayer = 0);

// Read the cached world translation only when its owning node is clean.
bool CompatReadCachedWorldPosition(uint32_t node, float out[3]);

// Guest addresses are 32-bit. Failed reads leave the output unchanged.
bool CompatGuestIsReadable(uint32_t address, size_t size);
bool CompatGuestRead32(uint32_t address, uint32_t* out);
bool CompatGuestWrite32(uint32_t address, uint32_t value);
bool CompatGuestReadFloat(uint32_t address, float* out);
bool CompatGuestReadVec3(uint32_t address, float out[3]);

// D3D9 row-vector matrices and viewport coordinates. Rejects points outside
// the depth range or behind the camera; off-screen X/Y are valid results.
bool CompatProjectWorldToScreen(const float world[3], const float view[16],
                                const float projection[16], uint32_t vpX,
                                uint32_t vpY, uint32_t vpW, uint32_t vpH,
                                float* screenX, float* screenY);
