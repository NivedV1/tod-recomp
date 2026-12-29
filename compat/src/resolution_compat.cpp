#include "resolution_compat.h"
#include "executor.h"
#include "inline_hook.h"
#include "resolution.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wattributes"

namespace
{
    // Game addresses (image base is 0x00400000).
    constexpr uint32_t kEnumDisplayModesRva = 0x508F0;
    // The resolution-index mapper sits at a different RVA in the two known
    // executables: 0x0AB940 in TOD-GOG.exe and 0x546920 in
    // unpacked_no_dvd/TOD.exe.  Both share the same prologue, so the hook
    // installer probes the candidates in order and selects the first match.
    constexpr uint32_t kMapResolutionRvas[] = { 0xAB940, 0x546920 };
    constexpr uint32_t kTextBoxSetTextSlotIndexRva = 0x20FA50;
    constexpr uint32_t kTextBoxSetTextRva = 0x4FD8F0;
    constexpr uint32_t kTextBoxSetTextresModeRva = 0x4FFD70;
    constexpr uint32_t kBuiltinSetScreenResolutionRva = 0x853F0;
    // Camera::UpdateCameraMatrix reads the 4:3 constant at 0x009B38EC for
    // normal mode and the 16:9 constant at 0x009CC950 for WideScreen mode while
    // building the camera frustum used for model/character culling.  Both are
    // kept equal to the active back-buffer aspect so culling matches the
    // rendered viewport at every supported resolution.
    constexpr uint32_t kCameraAspectRva = 0x5B38EC; // 0x009B38EC
    constexpr uint32_t kWideCameraAspectRva = 0x5CC950; // 0x009CC950
    // Immediate operand of `push 0x3fe38e39` (16:9) at 0x0044E631 in
    // GfxInternal_Dx9::SetProjection.  WideScreen mode uses this aspect for
    // the D3D projection matrix; patch it so 16:10 (and other widescreen
    // modes) are not stretched when wide HUD layout is active.
    constexpr uint32_t kProjectionWideAspectRva = 0x4E632; // 0x0044E632
    constexpr uint32_t kWideScreenFlagRva = 0x639F12; // 0x00A39F12
    constexpr uint8_t kProjectionPushOpcode = 0x68;

    Resolution g_UiModes[kUiResolutionCount];
    uint32_t g_ImageBase = 0;
    float g_LastProjectionAspect = 0.f;
    uint8_t g_LastWideScreenFlag = 0;
    bool g_ProjectionAspectInitialized = false;
    bool g_WideScreenInitialized = false;
    bool g_ProjectionWidePatchReady = false;

    __attribute__((noinline)) uint32_t CallThiscall0Raw(const uint32_t fn,
                                                         const uint32_t self)
    {
        uint32_t result = 0;
        asm volatile(
            "call *%1\n\t"
            : "=a"(result)
            : "r"(fn), "c"(self)
            : "edx", "memory");
        return result;
    }

    __attribute__((noinline)) uint32_t CallThiscall1Raw(const uint32_t fn,
                                                         const uint32_t self,
                                                         const uint32_t arg)
    {
        uint32_t result = 0;
        asm volatile(
            "pushl %3\n\t"
            "call *%1\n\t"
            : "=a"(result)
            : "r"(fn), "c"(self), "r"(arg)
            : "edx", "memory");
        return result;
    }

    // Calls a function that takes one stack argument and cleans it itself
    // (`ret 4`).
    __attribute__((noinline)) uint32_t CallCalleeClean1Raw(const uint32_t fn,
                                                           const uint32_t arg)
    {
        uint32_t result = 0;
        asm volatile(
            "pushl %2\n\t"
            "call *%1\n\t"
            : "=a"(result)
            : "r"(fn), "r"(arg)
            : "ecx", "edx", "memory");
        return result;
    }

    void InitializeUiModes()
    {
        for (uint32_t i = 0; i < kUiResolutionCount; ++i)
            g_UiModes[i] = kUiResolutionDefaults[i];
        if (requestedMode.width && requestedMode.height)
        {
            bool present = false;
            for (uint32_t i = 0; i < kUiResolutionCount; ++i)
                if (CompatResolutionEqual(g_UiModes[i], requestedMode))
                    present = true;
            if (!present)
                g_UiModes[kUiResolutionCount - 1] = requestedMode;
        }
    }

    using EnumDisplayModesFn = void (__attribute__((thiscall)) *)(void*);
    EnumDisplayModesFn g_EnumDisplayModesOriginal = nullptr;

    void __attribute__((thiscall, force_align_arg_pointer))
    Hook_EnumDisplayModes(void* const self)
    {
        if (self)
        {
            uint8_t* const data = static_cast<uint8_t*>(self);
            uint32_t** const modes =
                *reinterpret_cast<uint32_t***>(data + 0x18);
            const uint32_t count =
                *reinterpret_cast<uint32_t*>(data + 0x1c);
            if (modes && count >= kUiResolutionCount)
            {
                for (uint32_t i = 0; i < kUiResolutionCount; ++i)
                {
                    uint32_t* const info = modes[i];
                    if (!info)
                        continue;
                    info[0] = g_UiModes[i].width;
                    info[1] = g_UiModes[i].height;
                    info[3] = 60;
                    info[4] = 22; // D3DFMT_X8R8G8B8
                }
            }
            if (requestedMode.width && requestedMode.height)
                *reinterpret_cast<Resolution*>(data + 0x328) = requestedMode;
        }

        if (g_EnumDisplayModesOriginal)
            CallThiscall0Raw(
                static_cast<uint32_t>(
                    reinterpret_cast<uintptr_t>(g_EnumDisplayModesOriginal)),
                static_cast<uint32_t>(reinterpret_cast<uintptr_t>(self)));

        // The original enumerator only marks entries that match the D3D adapter
        // list. Force the advertised compatibility modes to be available.
        if (self)
        {
            uint8_t* const data = static_cast<uint8_t*>(self);
            uint32_t** const modes =
                *reinterpret_cast<uint32_t***>(data + 0x18);
            const uint32_t count =
                *reinterpret_cast<uint32_t*>(data + 0x1c);
            if (modes && count >= kUiResolutionCount)
            {
                for (uint32_t i = 0; i < kUiResolutionCount; ++i)
                {
                    uint32_t* const info = modes[i];
                    if (!info)
                        continue;
                    info[0] = g_UiModes[i].width;
                    info[1] = g_UiModes[i].height;
                    info[2] = 1; // m_Available
                    info[3] = 60;
                    info[4] = 22;
                }
            }
        }
    }

    using SetTextSlotIndexFn = void (__attribute__((thiscall)) *)(void*, int);
    SetTextSlotIndexFn g_SetTextSlotIndexOriginal = nullptr;

    void __attribute__((thiscall, force_align_arg_pointer))
    Hook_TextBoxSetTextSlotIndex(void* const self, const int index)
    {
        if (g_SetTextSlotIndexOriginal)
            CallThiscall1Raw(
                static_cast<uint32_t>(
                    reinterpret_cast<uintptr_t>(g_SetTextSlotIndexOriginal)),
                static_cast<uint32_t>(reinterpret_cast<uintptr_t>(self)),
                static_cast<uint32_t>(index));
        CompatResolutionOverrideTextSlot(self, index);
    }

    using MapResolutionFn = uint32_t (__attribute__((cdecl)) *)(void*,
                                                                 const uint32_t*);

    uint32_t __attribute__((force_align_arg_pointer))
    Hook_MapResolution(void* const, const uint32_t* const indexPtr)
    {
        const uint32_t index = indexPtr ? *indexPtr : 0;
        Resolution mode{ 800, 600 };
        if (requestedMode.width && requestedMode.height)
            mode = requestedMode;
        else if (index < kUiResolutionCount)
            mode = g_UiModes[index];
        if (g_ImageBase)
        {
            int dimensions[2] = { static_cast<int>(mode.width),
                                   static_cast<int>(mode.height) };
            CallCalleeClean1Raw(g_ImageBase + kBuiltinSetScreenResolutionRva,
                                 static_cast<uint32_t>(
                                     reinterpret_cast<uintptr_t>(dimensions)));
        }
        return 0;
    }

    bool InstallHookFrom(const uint32_t imageBase, const uint32_t rva,
                          const uint8_t* const prologue,
                          const uint32_t stolenBytes,
                          const uint32_t replacement,
                          const char* const name,
                          uint32_t* const trampoline)
    {
        const uint32_t target = imageBase + rva;
        const uint8_t* const code =
            reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(target));
        if (std::memcmp(code, prologue, stolenBytes) != 0)
        {
            std::fprintf(stderr,
                         "resolution: %s prologue mismatch at 0x%08X\n",
                         name, target);
            std::fflush(stderr);
            return false;
        }
        std::string error;
        if (!CompatInstallInlineHook(target, replacement, stolenBytes,
                                      trampoline, &error))
        {
            std::fprintf(stderr, "resolution: %s hook failed: %s\n", name,
                         error.c_str());
            std::fflush(stderr);
            return false;
        }
        return true;
    }
}

void CompatResolutionSetAspect(const uint32_t width, const uint32_t height)
{
    if (!g_ImageBase || !width || !height)
        return;
    const float aspect = CompatResolutionAspect(width, height);
    const uint8_t wideScreen = CompatResolutionUsesWideHud(width, height) ? 1 : 0;

    if (!g_ProjectionAspectInitialized || aspect != g_LastProjectionAspect)
    {
        std::string patchError;
        CompatWriteImageBytes(g_ImageBase + kCameraAspectRva, &aspect,
                              sizeof(aspect), &patchError);
        CompatWriteImageBytes(g_ImageBase + kWideCameraAspectRva, &aspect,
                              sizeof(aspect), &patchError);

        // Only touch the projection instruction after confirming it is the
        // expected `push imm32` at 0x0044E631.
        if (!g_ProjectionWidePatchReady)
        {
            const uint8_t* const instruction =
                reinterpret_cast<const uint8_t*>(
                    static_cast<uintptr_t>(g_ImageBase +
                                            kProjectionWideAspectRva - 1));
            g_ProjectionWidePatchReady =
                instruction[0] == kProjectionPushOpcode;
        }
        if (g_ProjectionWidePatchReady)
        {
            CompatWriteImageBytes(g_ImageBase + kProjectionWideAspectRva,
                                  &aspect, sizeof(aspect), &patchError);
        }
        g_LastProjectionAspect = aspect;
        g_ProjectionAspectInitialized = true;
    }

    if (!g_WideScreenInitialized || wideScreen != g_LastWideScreenFlag)
    {
        std::string patchError;
        CompatWriteImageBytes(g_ImageBase + kWideScreenFlagRva, &wideScreen,
                              sizeof(wideScreen), &patchError);
        g_LastWideScreenFlag = wideScreen;
        g_WideScreenInitialized = true;
    }

    static uint32_t lastLoggedWidth = 0;
    static uint32_t lastLoggedHeight = 0;
    if (width != lastLoggedWidth || height != lastLoggedHeight)
    {
        lastLoggedWidth = width;
        lastLoggedHeight = height;
        std::fprintf(stderr,
                     "resolution: projection aspect %.6f (%ux%u), wide HUD %s\n",
                     static_cast<double>(aspect), width, height,
                     wideScreen ? "enabled" : "disabled");
        std::fflush(stderr);
    }
}

void CompatResolutionInstall(const uint32_t imageBase)
{
    g_ImageBase = imageBase;
    InitializeUiModes();
    if (!imageBase)
        return;

    {
        constexpr uint8_t prologue[7] = { 0x83, 0xEC, 0x18, 0x56,
                                            0x57, 0x8B, 0xF1 };
        uint32_t trampoline = 0;
        if (InstallHookFrom(
                imageBase, kEnumDisplayModesRva, prologue, sizeof(prologue),
                static_cast<uint32_t>(
                    reinterpret_cast<uintptr_t>(&Hook_EnumDisplayModes)),
                "EnumDisplayModes", &trampoline))
            g_EnumDisplayModesOriginal =
                reinterpret_cast<EnumDisplayModesFn>(
                    static_cast<uintptr_t>(trampoline));
    }

    {
        constexpr uint8_t prologue[9] = { 0x8B, 0x44, 0x24, 0x08, 0x8B,
                                            0x00, 0x83, 0xEC, 0x08 };
        for (const uint32_t candidate : kMapResolutionRvas)
        {
            const uint8_t* const code = reinterpret_cast<const uint8_t*>(
                static_cast<uintptr_t>(imageBase + candidate));
            if (std::memcmp(code, prologue, sizeof(prologue)) != 0)
                continue;
            uint32_t trampoline = 0;
            if (InstallHookFrom(
                    imageBase, candidate, prologue, sizeof(prologue),
                    static_cast<uint32_t>(
                        reinterpret_cast<uintptr_t>(&Hook_MapResolution)),
                    "MapResolution", &trampoline))
            {
                std::fprintf(stderr,
                             "resolution: MapResolution hook at RVA 0x%X\n",
                             candidate);
                std::fflush(stderr);
                break;
            }
        }
    }

    {
        constexpr uint8_t prologue[6] = { 0x83, 0xEC, 0x0C, 0x56,
                                            0x8B, 0xF1 };
        const uint32_t target = imageBase + kTextBoxSetTextSlotIndexRva;
        const uint8_t* const code =
            reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(target));
        if (std::memcmp(code, prologue, sizeof(prologue)) == 0)
        {
            uint32_t trampoline = 0;
            if (InstallHookFrom(
                    imageBase, kTextBoxSetTextSlotIndexRva, prologue,
                    sizeof(prologue),
                    static_cast<uint32_t>(reinterpret_cast<uintptr_t>(
                        &Hook_TextBoxSetTextSlotIndex)),
                    "TextBox::SetTextSlotIndex", &trampoline))
                g_SetTextSlotIndexOriginal =
                    reinterpret_cast<SetTextSlotIndexFn>(
                        static_cast<uintptr_t>(trampoline));
        }
        // Otherwise TOD_COMPAT_GAME_TRACE=1 has already installed its hook and
        // calls CompatResolutionOverrideTextSlot from there.
    }
}

bool CompatResolutionOverrideTextSlot(void* const textBox, const int slot)
{
    if (!textBox || !g_ImageBase)
        return false;
    const int index = CompatResolutionUiIndexForTextSlot(slot);
    if (index < 0)
        return false;
    Resolution mode = g_UiModes[index];
    if (requestedMode.width && requestedMode.height)
        mode = requestedMode;
    char label[32] = {};
    std::snprintf(label, sizeof(label), "%u X %u", mode.width, mode.height);
    // Text-boxes that display localized slot text have m_Text == nullptr; create
    // their plain-text buffer so the compatibility label can be shown.
    if (!*reinterpret_cast<void**>(static_cast<uint8_t*>(textBox) + 0xac))
        CallThiscall1Raw(g_ImageBase + kTextBoxSetTextresModeRva,
                          static_cast<uint32_t>(
                              reinterpret_cast<uintptr_t>(textBox)),
                          0);
    CallThiscall1Raw(
        g_ImageBase + kTextBoxSetTextRva,
        static_cast<uint32_t>(reinterpret_cast<uintptr_t>(textBox)),
        static_cast<uint32_t>(reinterpret_cast<uintptr_t>(label)));
    return true;
}

#pragma GCC diagnostic pop
