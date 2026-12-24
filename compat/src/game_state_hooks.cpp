#include "game_state.h"
#include "inline_hook.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace
{
    uint32_t g_ImageBase = 0;
    uint32_t g_Player = 0;
    bool g_CommonLayoutVerified = false;
    using SetPlayerFn = void (__attribute__((thiscall)) *)(void*, uint32_t);
    using DestroyFn = void (__attribute__((thiscall)) *)(void*);
    SetPlayerFn g_SetPlayer = nullptr;
    DestroyFn g_Destroy = nullptr;

    void __attribute__((thiscall, force_align_arg_pointer))
    SetPlayer(void* self, uint32_t value)
    {
        g_SetPlayer(self, value);
        const auto address = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(self));
        if (value & 1u)
            g_Player = address;
        else if (g_Player == address)
            g_Player = 0;
    }

    void __attribute__((thiscall, force_align_arg_pointer)) Destroy(void* self)
    {
        if (g_Player == static_cast<uint32_t>(reinterpret_cast<uintptr_t>(self)))
            g_Player = 0;
        g_Destroy(self);
    }

    template<size_t N>
    bool Matches(uint32_t address, const uint8_t (&bytes)[N])
    {
        return CompatGuestIsReadable(address, N) &&
               std::memcmp(reinterpret_cast<const void*>(static_cast<uintptr_t>(address)),
                           bytes, N) == 0;
    }
}

bool CompatGameStateInstall(uint32_t imageBase)
{
    if (g_ImageBase)
        return imageBase == g_ImageBase;
    // Complete instructions with no PC-relative operands at each entry.
    // Static REA/GDB evidence is recorded in PORT_NOTES section 306.
    constexpr uint8_t setter[] = {0x0f,0xb6,0x44,0x24,0x04,0x8b,0x51,0x50};
    constexpr uint8_t destroy[] = {0x53,0x56,0x8b,0xf1,0x57,0x8b,0x7e,0x60};
    // Container use in Scene::InstantiateAssetsToLists, including scale=4.
    constexpr uint8_t listRead[] = {0x8b,0x15,0x5c,0xdd,0xa3,0x00,
                                   0xa1,0x60,0xdd,0xa3,0x00,0x8d,0x04,0x82};
    // Absolute data operands are verified for this image's preferred base.
    if (imageBase != 0x400000 ||
        !Matches(imageBase + 0x508160, setter) ||
        (!g_Destroy && !Matches(imageBase + 0x510da0, destroy)) ||
        !Matches(imageBase + 0x4968ce, listRead))
    {
        std::fprintf(stderr, "ghost-rider: game-state hooks disabled (unsupported image)\n");
        return false;
    }
    uint32_t trampoline = 0;
    std::string error;
    // Install lifecycle cleanup first. If the setter hook fails, cleanup is
    // harmless and no state sampling is enabled.
    if (!g_Destroy)
    {
        if (!CompatInstallInlineHook(imageBase + 0x510da0,
                static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&Destroy)),
                sizeof(destroy), &trampoline, &error))
        {
            std::fprintf(stderr, "ghost-rider: destructor hook failed: %s\n", error.c_str());
            return false;
        }
        g_Destroy = reinterpret_cast<DestroyFn>(static_cast<uintptr_t>(trampoline));
    }
    if (!CompatInstallInlineHook(imageBase + 0x508160,
            static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&SetPlayer)),
            sizeof(setter), &trampoline, &error))
    {
        std::fprintf(stderr, "ghost-rider: player hook failed: %s\n", error.c_str());
        return false;
    }
    g_SetPlayer = reinterpret_cast<SetPlayerFn>(static_cast<uintptr_t>(trampoline));
    constexpr uint8_t commonRead[] = {0x8b,0x15,0x90,0xb5,0xa3,0x00,0x8b,0x42,0x18,
        0x8b,0x51,0x04,0x3b,0x90,0x84,0x00,0x00,0x00};
    g_CommonLayoutVerified = Matches(imageBase + 0x3ffd8e, commonRead);
    g_ImageBase = imageBase;
    std::fprintf(stderr, "ghost-rider: player/lifecycle hooks installed\n");
    return true;
}

void CompatGameStateTraceFrame(bool playerDrawn)
{
    static const bool trace = [] {
        const char* value = std::getenv("TOD_COMPAT_GHOST_RIDER_TRACE");
        return value && std::strcmp(value, "1") == 0;
    }();
    if (!g_ImageBase || !trace)
        return;
    using Clock = std::chrono::steady_clock;
    static Clock::time_point next;
    const auto now = Clock::now();
    if (now < next)
        return;
    next = now + std::chrono::seconds(2);
    CompatPlayerNodeProbe probe;
    if (g_CommonLayoutVerified &&
        CompatProbePlayerNode(g_ImageBase + 0x63b590, g_ImageBase + 0x63dd5c, &probe))
        std::fprintf(stderr, "ghost-rider: PLAYER_NODE=0x%08X list-match=0x%08X matches=%u direct=%d\n",
                     probe.root, probe.character, probe.matches, probe.direct);
    CompatGameSnapshot snapshot;
    const uint32_t scriptPlayer = playerDrawn ? probe.character : 0;
    const bool valid = CompatReadCharacterSnapshot(g_ImageBase + 0x63dd5c,
                                                   g_Player, &snapshot, playerDrawn, scriptPlayer);
    if (scriptPlayer && snapshot.player == scriptPlayer)
    {
        CompatPlayerNodeProbe after;
        if (!CompatProbePlayerNode(g_ImageBase + 0x63b590, g_ImageBase + 0x63dd5c, &after) ||
            after.root != probe.root || after.character != scriptPlayer)
            snapshot = {};
    }
    uint32_t listCount = 0;
    CompatGuestRead32(g_ImageBase + 0x63dd60, &listCount);
    std::fprintf(stderr, "ghost-rider: state list=%s count=%u drawn=%d captured=0x%08X player=0x%08X characters=%zu\n",
                 valid ? "valid" : "unavailable", listCount, playerDrawn, g_Player, snapshot.player,
                 snapshot.characters.size());
    // Position tracing requires a resolved list member. Character entries
    // do not establish hostility, and this observation never enables damage.
    if (!snapshot.player)
        return;
    size_t candidates = 0;
    for (const auto& character : snapshot.characters)
    {
        if (!character.player && candidates++ >= 3)
            continue;
        std::fprintf(stderr, "ghost-rider: %s=0x%08X node-pos=(%.2f,%.2f,%.2f) world-valid=%d world-pos=(%.2f,%.2f,%.2f)\n",
                     character.player ? "player" : "candidate", character.address,
                     character.position[0], character.position[1], character.position[2],
                     character.worldPositionValid, character.worldPosition[0],
                     character.worldPosition[1], character.worldPosition[2]);
    }
    std::fflush(stderr);
}
