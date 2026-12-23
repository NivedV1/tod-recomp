#include "mission_compat.h"
#include "inline_hook.h"
#include "mission.h"

#include <cstdio>
#include <cstring>
#include <string>

namespace
{
    constexpr uint32_t kNodeTriggerGlobalScriptRva = 0x46A340;
    constexpr uint32_t kNodeStartScriptId = 0x2ED;
    constexpr uint32_t kStartMissionFallbackOffset = 23;

    // Node::TriggerGlobalScript @0x0086A340 (first 6 bytes):
    //   53                 push %ebx
    //   8b 5c 24 08        mov  0x8(%esp),%ebx
    //   55                 push %ebp
    constexpr uint8_t kNodeTriggerGlobalScriptPrologue[6] = {
        0x53, 0x8B, 0x5C, 0x24, 0x08, 0x55,
    };

    using TriggerGlobalScriptFn =
        void (__attribute__((thiscall)) *)(void*, uint32_t, const uint8_t*);
    TriggerGlobalScriptFn g_TriggerGlobalScriptOriginal = nullptr;

    bool IsReadablePointer(const uint32_t value)
    {
        return value >= 0x10000u;
    }

    // Finds the script variable's word offset in Node::m_Parameters by
    // walking the Scriptbaked property list attached to the node's script.
    uint32_t FindScriptPropertyOffset(void* const node,
                                       const char* const propertyName)
    {
        if (!node || !propertyName)
            return 0xFFFFFFFFu;
        const char* const base = static_cast<const char*>(node);
        uint32_t scriptEntity = 0;
        std::memcpy(&scriptEntity, base + 4, 4);
        if (!IsReadablePointer(scriptEntity))
            return 0xFFFFFFFFu;
        uint32_t script = 0;
        std::memcpy(&script,
                     reinterpret_cast<const char*>(
                         static_cast<uintptr_t>(scriptEntity)) + 0x28,
                     4);
        if (!IsReadablePointer(script))
            return 0xFFFFFFFFu;
        const char* const scriptBase =
            reinterpret_cast<const char*>(static_cast<uintptr_t>(script));
        uint32_t propsBegin = 0;
        uint32_t propsCount = 0;
        std::memcpy(&propsBegin, scriptBase, 4);
        std::memcpy(&propsCount, scriptBase + 4, 4);
        if (!IsReadablePointer(propsBegin) || propsCount == 0 ||
            propsCount >= 0x1000u)
            return 0xFFFFFFFFu;
        for (uint32_t i = 0; i < propsCount; ++i)
        {
            const char* const entry = reinterpret_cast<const char*>(
                static_cast<uintptr_t>(propsBegin + i * 16u));
            uint32_t info = 0;
            uint32_t offset = 0;
            std::memcpy(&info, entry, 4);
            std::memcpy(&offset, entry + 4, 4);
            if (!IsReadablePointer(info))
                continue;
            uint32_t namePtr = 0;
            std::memcpy(&namePtr,
                         reinterpret_cast<const char*>(
                             static_cast<uintptr_t>(info)) + 4,
                         4);
            if (!IsReadablePointer(namePtr))
                continue;
            const char* const name =
                reinterpret_cast<const char*>(static_cast<uintptr_t>(namePtr));
            if (std::strcmp(name, propertyName) == 0)
                return offset;
        }
        return 0xFFFFFFFFu;
    }

    void __attribute__((thiscall, force_align_arg_pointer))
    Hook_NodeTriggerGlobalScript(void* const self, const uint32_t scriptId,
                                  const uint8_t* const params)
    {
        CompatMissionApply(self, scriptId);
        if (g_TriggerGlobalScriptOriginal)
            g_TriggerGlobalScriptOriginal(self, scriptId, params);
    }
}

void CompatMissionApply(void* const node, const uint32_t scriptId)
{
    if (!g_CompatMissionRequested || !node || scriptId != kNodeStartScriptId)
        return;
    const char* const nodeName = *reinterpret_cast<const char* const*>(
        static_cast<const char*>(node) + 0x4C);
    if (!nodeName || std::strcmp(nodeName, "MissionCtrl") != 0)
        return;

    uint32_t paramsPtr = 0;
    std::memcpy(&paramsPtr, static_cast<const char*>(node) + 0x18, 4);
    if (!IsReadablePointer(paramsPtr))
        return;

    uint32_t offset = FindScriptPropertyOffset(node, "Start_Mission");
    if (offset == 0xFFFFFFFFu)
        offset = kStartMissionFallbackOffset;

    std::memcpy(
        reinterpret_cast<char*>(static_cast<uintptr_t>(paramsPtr)) +
            offset * 4u,
        &g_CompatRequestedMission, sizeof(g_CompatRequestedMission));

    static bool logged = false;
    if (!logged)
    {
        logged = true;
        const char* const missionName =
            CompatMissionNameByIndex(g_CompatRequestedMission);
        std::fprintf(stderr,
                     "mission: selecting %s (Start_Mission=%u, offset=%u)\n",
                     missionName ? missionName : "(custom)",
                     g_CompatRequestedMission, offset);
        std::fflush(stderr);
    }
}

void CompatMissionInstall(const uint32_t imageBase)
{
    if (!g_CompatMissionRequested || !imageBase)
        return;
    const uint32_t target = imageBase + kNodeTriggerGlobalScriptRva;
    const uint8_t* const code =
        reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(target));
    if (std::memcmp(code, kNodeTriggerGlobalScriptPrologue,
                    sizeof(kNodeTriggerGlobalScriptPrologue)) != 0)
    {
        // game_trace already hooked this function; its hook calls
        // CompatMissionApply.
        return;
    }
    uint32_t trampoline = 0;
    std::string error;
    if (!CompatInstallInlineHook(
            target,
            static_cast<uint32_t>(
                reinterpret_cast<uintptr_t>(&Hook_NodeTriggerGlobalScript)),
            sizeof(kNodeTriggerGlobalScriptPrologue), &trampoline, &error))
    {
        std::fprintf(stderr,
                     "mission: failed to hook Node::TriggerGlobalScript at "
                     "0x%08X: %s\n",
                     target, error.c_str());
        std::fflush(stderr);
        return;
    }
    g_TriggerGlobalScriptOriginal =
        reinterpret_cast<TriggerGlobalScriptFn>(
            static_cast<uintptr_t>(trampoline));
}
