#include "game_trace.h"
#include "inline_hook.h"
#include "resolution_compat.h"
#include "mission_compat.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <pthread.h>
#include <string>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wattributes"

namespace
{
    // TOD-GOG.exe / TOD.exe: TextBox::SetText @0x008FD8F0.  The first three
    // instructions are (9 bytes total):
    //   56                 push %esi
    //   8b f1              mov  %ecx,%esi
    //   8b 8e ac 00 00 00 mov  0xac(%esi),%ecx
    // followed by `test %ecx,%ecx` at 0x008FD8F9.
    constexpr uint32_t kTextBoxSetTextRva = 0x4FD8F0;
    constexpr uint32_t kTextBoxSetTextStolenBytes = 9;
    constexpr uint8_t kTextBoxSetTextPrologue[kTextBoxSetTextStolenBytes] = {
        0x56, 0x8B, 0xF1, 0x8B, 0x8E, 0xAC, 0x00, 0x00, 0x00,
    };

    // Control::GetStateInfo @0x00924B40 (Control.cpp).  The first three
    // instructions are (6 bytes total):
    //   56                 push %esi
    //   8b f1              mov  %ecx,%esi
    //   8b 46 58           mov  0x58(%esi),%eax
    // followed by `dec %eax` at 0x00924B46.
    constexpr uint32_t kControlGetStateInfoRva = 0x524B40;
    constexpr uint32_t kControlGetStateInfoStolenBytes = 6;
    constexpr uint8_t kControlGetStateInfoPrologue[kControlGetStateInfoStolenBytes] = {
        0x56, 0x8B, 0xF1, 0x8B, 0x46, 0x58,
    };

    // Bullet::Shoot_Impl @0x008CA120 (Bullet.cpp).  The first instruction is
    // (6 bytes): 81 ec 90 01 00 00  sub $0x190,%esp
    // followed by `mov 0x1ac(%esp),%eax` at 0x008CA126.
    constexpr uint32_t kBulletShootImplRva = 0x4CA120;
    constexpr uint32_t kBulletShootImplStolenBytes = 6;
    constexpr uint8_t kBulletShootImplPrologue[kBulletShootImplStolenBytes] = {
        0x81, 0xEC, 0x90, 0x01, 0x00, 0x00,
    };

    // TextBox::SetTextSlotIndex @0x0060FA50 (TextBox.cpp).  The first three
    // instructions are (6 bytes total):
    //   83 ec 0c           sub  $0xc,%esp
    //   56                 push %esi
    //   8b f1              mov  %ecx,%esi
    // followed by `movl $0x0,0x8(%esp)` at 0x0060FA56. The function ends
    // with `ret $0x4` (thiscall, one stack argument).
    constexpr uint32_t kTextBoxSetTextSlotIndexRva = 0x20FA50;
    constexpr uint32_t kTextBoxSetTextSlotIndexStolenBytes = 6;
    constexpr uint8_t kTextBoxSetTextSlotIndexPrologue[
        kTextBoxSetTextSlotIndexStolenBytes] = {
        0x83, 0xEC, 0x0C, 0x56, 0x8B, 0xF1,
    };

    // Node::CallPropertySetter @0x0086A6C0 (Node.h).  The first four
    // instructions are (7 bytes total):
    //   53                 push %ebx
    //   56                 push %esi
    //   8b d9              mov  %ecx,%ebx
    //   8b 73 04           mov  0x4(%ebx),%esi
    // followed by `mov 0x74(%esi),%al` at 0x0086A6C7.
    constexpr uint32_t kNodeCallPropertySetterRva = 0x46A6C0;
    constexpr uint32_t kNodeCallPropertySetterStolenBytes = 7;
    constexpr uint8_t kNodeCallPropertySetterPrologue[
        kNodeCallPropertySetterStolenBytes] = {
        0x53, 0x56, 0x8B, 0xD9, 0x8B, 0x73, 0x04,
    };

    // Node::TriggerScript @0x0086A2B0 (Node.h).  The first instructions are
    // (7 bytes total):
    //   53                 push %ebx
    //   57                 push %edi
    //   8b f9              mov  %ecx,%edi
    //   8b 57 04           mov  0x4(%edi),%edx
    // followed by `mov 0x74(%edx),%bl` at 0x0086A2B7.
    constexpr uint32_t kNodeTriggerScriptRva = 0x46A2B0;
    constexpr uint32_t kNodeTriggerScriptStolenBytes = 7;
    constexpr uint8_t kNodeTriggerScriptPrologue[
        kNodeTriggerScriptStolenBytes] = {
        0x53, 0x57, 0x8B, 0xF9, 0x8B, 0x57, 0x04,
    };

    using TextBoxSetTextFn = void (__attribute__((thiscall)) *)(void*, const char*);
    TextBoxSetTextFn g_TextBoxSetTextOriginal = nullptr;

    // Node::TriggerGlobalScript @0x0086A340 (Node.h).  The first
    // instructions are (6 bytes total):
    //   53                 push %ebx
    //   8b 5c 24 08        mov  0x8(%esp),%ebx
    //   55                 push %ebp
    // followed by `mov 0x10(%esp),%ebp` at 0x0086A346.
    constexpr uint32_t kNodeTriggerGlobalScriptRva = 0x46A340;
    constexpr uint32_t kNodeTriggerGlobalScriptStolenBytes = 6;
    constexpr uint8_t kNodeTriggerGlobalScriptPrologue[
        kNodeTriggerGlobalScriptStolenBytes] = {
        0x53, 0x8B, 0x5C, 0x24, 0x08, 0x55,
    };

    using NodeTriggerScriptFn = void (__attribute__((thiscall)) *)(
        void*, uint32_t, uint32_t, const uint8_t*);
    NodeTriggerScriptFn g_NodeTriggerScriptOriginal = nullptr;

    using NodeTriggerGlobalScriptFn = void (__attribute__((thiscall)) *)(
        void*, uint32_t, const uint8_t*);
    NodeTriggerGlobalScriptFn g_NodeTriggerGlobalScriptOriginal = nullptr;

    using TextBoxSetTextSlotIndexFn = void (__attribute__((thiscall)) *)(
        void*, int);
    TextBoxSetTextSlotIndexFn g_TextBoxSetTextSlotIndexOriginal = nullptr;

    using NodeCallPropertySetterFn = void (__attribute__((thiscall)) *)(
        void*, uint16_t, const void*);
    NodeCallPropertySetterFn g_NodeCallPropertySetterOriginal = nullptr;

    using ControlGetStateInfoFn = void (__attribute__((thiscall)) *)(
        void*, float*, float*, bool*, bool*);
    ControlGetStateInfoFn g_ControlGetStateInfoOriginal = nullptr;

    using BulletShootImplFn = void (__attribute__((thiscall)) *)(
        void*, const void*, const void*, void*, bool, bool, float, int, int,
        int, bool, float, void*);
    BulletShootImplFn g_BulletShootImplOriginal = nullptr;

    pthread_mutex_t g_TextBoxLogLock = PTHREAD_MUTEX_INITIALIZER;
    std::map<uint32_t, std::string> g_LastTextBoxText;
    std::map<uint64_t, int> g_LastMouseButtonState;
    pthread_mutex_t g_MouseButtonLogLock = PTHREAD_MUTEX_INITIALIZER;
    uint64_t g_BulletShotCount = 0;
    pthread_mutex_t g_BulletShotLogLock = PTHREAD_MUTEX_INITIALIZER;

    std::string SanitizeText(const char* const text)
    {
        if (!text)
            return "(null)";
        std::string result;
        result.reserve(64);
        constexpr size_t kMaxLength = 400;
        for (size_t i = 0; text[i] && i < kMaxLength; ++i)
        {
            const unsigned char c = static_cast<unsigned char>(text[i]);
            switch (c)
            {
            case '\n': result += "\\n"; break;
            case '\r': result += "\\r"; break;
            case '\t': result += "\\t"; break;
            default:
                if (c < 0x20)
                {
                    char escaped[8];
                    std::snprintf(escaped, sizeof(escaped), "\\x%02X", c);
                    result += escaped;
                }
                else
                {
                    result.push_back(static_cast<char>(c));
                }
                break;
            }
        }
        if (text[kMaxLength])
            result += "...";
        return result;
    }

    double NowSeconds()
    {
        struct timespec ts = {};
        clock_gettime(CLOCK_REALTIME, &ts);
        return static_cast<double>(ts.tv_sec) +
               static_cast<double>(ts.tv_nsec) / 1e9;
    }

    void LogTextBoxText(void* const self, const char* const text,
                         const void* const caller)
    {
        if (!self)
            return;
        const uint32_t key = static_cast<uint32_t>(
            reinterpret_cast<uintptr_t>(self));
        const uint32_t callerAddress = static_cast<uint32_t>(
            reinterpret_cast<uintptr_t>(caller));
        const std::string current = SanitizeText(text);

        pthread_mutex_lock(&g_TextBoxLogLock);
        auto found = g_LastTextBoxText.find(key);
        if (found != g_LastTextBoxText.end() && found->second == current)
        {
            pthread_mutex_unlock(&g_TextBoxLogLock);
            return;
        }
        std::string previous;
        const bool hasPrevious = found != g_LastTextBoxText.end();
        if (hasPrevious)
            previous = found->second;
        g_LastTextBoxText[key] = current;
        pthread_mutex_unlock(&g_TextBoxLogLock);

        if (hasPrevious)
            std::fprintf(stderr,
                         "game: [%.3f] TextBox::SetText 0x%08X "
                         "(caller 0x%08X): \"%s\" -> \"%s\"\n",
                         NowSeconds(), key, callerAddress, previous.c_str(),
                         current.c_str());
        else
            std::fprintf(stderr,
                         "game: [%.3f] TextBox::SetText 0x%08X "
                         "(caller 0x%08X): \"%s\"\n",
                         NowSeconds(), key, callerAddress, current.c_str());
        std::fflush(stderr);
    }

    void __attribute__((thiscall, force_align_arg_pointer))
    Hook_TextBoxSetText(void* const self, const char* const text)
    {
        const void* const caller = __builtin_return_address(0);
        // The game formats text through a shared scratch buffer, so copy the
        // string before calling the original (which may reuse that buffer).
        const std::string copy = text ? std::string(text) : std::string();
        if (g_TextBoxSetTextOriginal)
            g_TextBoxSetTextOriginal(self, text);
        LogTextBoxText(self, copy.c_str(), caller);
    }

    void __attribute__((thiscall, force_align_arg_pointer))
    Hook_TextBoxSetTextSlotIndex(void* const self, const int index)
    {
        const void* const caller = __builtin_return_address(0);
        if (g_TextBoxSetTextSlotIndexOriginal)
            g_TextBoxSetTextSlotIndexOriginal(self, index);
        if (self)
            CompatResolutionOverrideTextSlot(self, index);
        if (!self)
            return;
        const uint32_t key = static_cast<uint32_t>(
            reinterpret_cast<uintptr_t>(self));
        const uint32_t callerAddress = static_cast<uint32_t>(
            reinterpret_cast<uintptr_t>(caller));
        pthread_mutex_lock(&g_TextBoxLogLock);
        auto found = g_LastTextBoxText.find(key);
        const int previous = (found != g_LastTextBoxText.end() &&
                               found->second.rfind("slot:", 0) == 0)
                                  ? std::atoi(found->second.c_str() + 5)
                                  : -9999;
        if (previous == index)
        {
            pthread_mutex_unlock(&g_TextBoxLogLock);
            return;
        }
        found = g_LastTextBoxText.find(key);
        const bool hadText =
            found != g_LastTextBoxText.end() &&
            found->second.rfind("slot:", 0) != 0;
        const std::string previousText =
            hadText ? found->second : std::string();
        g_LastTextBoxText[key] = "slot:" + std::to_string(index);
        pthread_mutex_unlock(&g_TextBoxLogLock);
        if (hadText)
            std::fprintf(stderr,
                         "game: [%.3f] TextBox::SetTextSlotIndex 0x%08X "
                         "(caller 0x%08X): slot=%d (previous text \"%s\")\n",
                         NowSeconds(), key, callerAddress, index,
                         previousText.c_str());
        else
            std::fprintf(stderr,
                         "game: [%.3f] TextBox::SetTextSlotIndex 0x%08X "
                         "(caller 0x%08X): slot=%d\n",
                         NowSeconds(), key, callerAddress, index);
        std::fflush(stderr);
    }

    // Node layout (binary, 32-bit): Entity base is 0x24 bytes
    // (vtable 0, m_ScriptEntity 4, ...), then Node adds m_NodePosition 0x24,
    // m_Flags 0x28, ids 0x2c/0x2e, m_QuadTree 0x30, m_NextSibling 0x34,
    // m_Collision 0x38, m_Position 0x3c, m_Parent 0x40, m_FirstChild 0x44,
    // m_Fragment 0x48, m_Name 0x4c.
    const char* NodeName(const void* const self)
    {
        if (!self)
            return "(null)";
        const char* const rawName = *reinterpret_cast<const char* const*>(
            static_cast<const char*>(self) + 0x4C);
        return rawName ? rawName : "(null)";
    }

    void __attribute__((thiscall, force_align_arg_pointer))
    Hook_NodeTriggerScript(void* const self, const uint32_t scriptId,
                            const uint32_t scriptIdA,
                            const uint8_t* const params)
    {
        if (scriptId >= 0x100)
        {
            const char* name = NodeName(self);
            uint32_t p0 = 0, p1 = 0, p2 = 0;
            if (params)
            {
                const uint32_t* const words =
                    reinterpret_cast<const uint32_t*>(params);
                p0 = words[0];
                p1 = words[1];
                p2 = words[2];
            }
            std::fprintf(stderr,
                         "game: [%.3f] Node::TriggerScript node=0x%08X "
                         "name=\"%s\" scriptId=0x%X scriptIdA=0x%X "
                         "params=0x%08X words=(%u,0x%08X,%u)\n",
                         NowSeconds(),
                         static_cast<uint32_t>(reinterpret_cast<uintptr_t>(self)),
                         name, scriptId, scriptIdA,
                         static_cast<uint32_t>(
                             reinterpret_cast<uintptr_t>(params)),
                         p0, p1, p2);
            std::fflush(stderr);
        }
        if (g_NodeTriggerScriptOriginal)
            g_NodeTriggerScriptOriginal(self, scriptId, scriptIdA, params);
    }

    void __attribute__((thiscall, force_align_arg_pointer))
    Hook_NodeTriggerGlobalScript(void* const self, const uint32_t scriptId,
                                  const uint8_t* const params)
    {
        if (scriptId >= 0x100)
        {
            const char* name = NodeName(self);
            uint32_t p0 = 0, p1 = 0, p2 = 0;
            if (params)
            {
                const uint32_t* const words =
                    reinterpret_cast<const uint32_t*>(params);
                p0 = words[0];
                p1 = words[1];
                p2 = words[2];
            }
            std::fprintf(stderr,
                         "game: [%.3f] Node::TriggerGlobalScript node=0x%08X "
                         "name=\"%s\" scriptId=0x%X params=0x%08X "
                         "words=(%u,0x%08X,%u)\n",
                         NowSeconds(),
                         static_cast<uint32_t>(reinterpret_cast<uintptr_t>(self)),
                         name, scriptId,
                         static_cast<uint32_t>(
                             reinterpret_cast<uintptr_t>(params)),
                         p0, p1, p2);
            std::fflush(stderr);
        }
        CompatMissionApply(self, scriptId);
        if (g_NodeTriggerGlobalScriptOriginal)
            g_NodeTriggerGlobalScriptOriginal(self, scriptId, params);
    }

    void __attribute__((thiscall, force_align_arg_pointer))
    Hook_ControlGetStateInfo(void* const self, float* const pressure,
                              float* const realpressure, bool* const pressed,
                              bool* const released)
    {
        if (g_ControlGetStateInfoOriginal)
            g_ControlGetStateInfoOriginal(self, pressure, realpressure,
                                           pressed, released);
        if (!self || !pressure || !realpressure || !pressed || !released)
            return;
        const int32_t controlType = *reinterpret_cast<const int32_t*>(
            static_cast<const char*>(self) + 0x58);
        if (controlType != 3) // Control::MOUSE_BUTTON
            return;
        const int32_t key = *reinterpret_cast<const int32_t*>(
            static_cast<const char*>(self) + 0x50);
        const int state = (*pressure > 0.0f ? 1 : 0) |
                           (*pressed ? 2 : 0) | (*released ? 4 : 0);
        const uint64_t mapKey = (static_cast<uint64_t>(
            static_cast<uint32_t>(reinterpret_cast<uintptr_t>(self))) << 32) |
            static_cast<uint32_t>(key);
        pthread_mutex_lock(&g_MouseButtonLogLock);
        auto found = g_LastMouseButtonState.find(mapKey);
        const int previousState =
            found == g_LastMouseButtonState.end() ? -1 : found->second;
        if (previousState == state)
        {
            pthread_mutex_unlock(&g_MouseButtonLogLock);
            return;
        }
        g_LastMouseButtonState[mapKey] = state;
        pthread_mutex_unlock(&g_MouseButtonLogLock);
        std::fprintf(stderr,
                     "game: [%.3f] Control::GetStateInfo MOUSE_BUTTON[%d] "
                     "node=0x%08X pressure=%.1f pressed=%d released=%d\n",
                     NowSeconds(), key,
                     static_cast<uint32_t>(
                         reinterpret_cast<uintptr_t>(self)),
                     *pressure, *pressed ? 1 : 0, *released ? 1 : 0);
        std::fflush(stderr);
    }

    void __attribute__((thiscall, force_align_arg_pointer))
    Hook_NodeCallPropertySetter(void* const self, const uint16_t propertyId,
                                 const void* const data)
    {
        if (g_NodeCallPropertySetterOriginal)
            g_NodeCallPropertySetterOriginal(self, propertyId, data);
        // Only the tutorial completion flag (0x7C9 on tutorial_root) and the
        // tutorial trigger/state properties 0x5B3..0x5BF.
        if (propertyId == 0x7C9 ||
            (propertyId >= 0x5B3 && propertyId <= 0x5BF))
        {
            uint32_t value = 0;
            if (data)
                value = *static_cast<const uint32_t*>(data);
            std::fprintf(stderr,
                         "game: [%.3f] Node::CallPropertySetter node=0x%08X "
                         "prop=0x%X value=%u (0x%08X)\n",
                         NowSeconds(),
                         static_cast<uint32_t>(
                             reinterpret_cast<uintptr_t>(self)),
                         static_cast<unsigned>(propertyId), value, value);
            std::fflush(stderr);
        }
    }

    void __attribute__((thiscall, force_align_arg_pointer))
    Hook_BulletShootImpl(void* const self, const void* const start,
                          const void* const direction, void* const ignored1,
                          const bool a4, const bool a5, const float spread,
                          const int iterations, const int a8, const int a9,
                          const bool a10, const float speedMultiplier,
                          void* const ignored2)
    {
        uint64_t shot = 0;
        pthread_mutex_lock(&g_BulletShotLogLock);
        shot = ++g_BulletShotCount;
        pthread_mutex_unlock(&g_BulletShotLogLock);
        std::fprintf(stderr,
                     "game: [%.3f] Bullet::Shoot_Impl #%llu self=0x%08X "
                     "iterations=%d spread=%.3f speed=%.3f "
                     "start=(%.2f,%.2f,%.2f) dir=(%.2f,%.2f,%.2f)\n",
                     NowSeconds(), static_cast<unsigned long long>(shot),
                     static_cast<uint32_t>(reinterpret_cast<uintptr_t>(self)),
                     iterations, static_cast<double>(spread),
                     static_cast<double>(speedMultiplier),
                     start ? static_cast<const float*>(start)[0] : 0.0f,
                     start ? static_cast<const float*>(start)[1] : 0.0f,
                     start ? static_cast<const float*>(start)[2] : 0.0f,
                     direction ? static_cast<const float*>(direction)[0] : 0.0f,
                     direction ? static_cast<const float*>(direction)[1] : 0.0f,
                     direction ? static_cast<const float*>(direction)[2] : 0.0f);
        std::fflush(stderr);
        if (g_BulletShootImplOriginal)
            g_BulletShootImplOriginal(self, start, direction, ignored1, a4, a5,
                                       spread, iterations, a8, a9, a10,
                                       speedMultiplier, ignored2);
    }
}

bool CompatGameTraceEnabled()
{
    static const bool enabled = []
    {
        const char* const value = std::getenv("TOD_COMPAT_GAME_TRACE");
        return value && *value && std::strcmp(value, "0") != 0;
    }();
    return enabled;
}

void CompatInstallGameTrace(const uint32_t imageBase)
{
    if (!CompatGameTraceEnabled())
        return;
    if (!imageBase)
    {
        std::fprintf(stderr, "game: cannot install trace hooks without an image base\n");
        std::fflush(stderr);
        return;
    }

    const uint32_t target = imageBase + kTextBoxSetTextRva;
    const uint8_t* const code = reinterpret_cast<const uint8_t*>(
        static_cast<uintptr_t>(target));
    if (std::memcmp(code, kTextBoxSetTextPrologue,
                     kTextBoxSetTextStolenBytes) != 0)
    {
        std::fprintf(stderr,
                     "game: TextBox::SetText prologue mismatch at 0x%08X "
                     "(expected 56 8b f1 8b 8e ac 00 00 00)\n",
                     target);
        std::fflush(stderr);
        return;
    }

    uint32_t trampoline = 0;
    std::string error;
    const uint32_t replacement = static_cast<uint32_t>(
        reinterpret_cast<uintptr_t>(&Hook_TextBoxSetText));
    if (!CompatInstallInlineHook(target, replacement,
                                  kTextBoxSetTextStolenBytes, &trampoline,
                                  &error))
    {
        std::fprintf(stderr,
                     "game: failed to hook TextBox::SetText at 0x%08X: %s\n",
                     target, error.c_str());
        std::fflush(stderr);
        return;
    }

    g_TextBoxSetTextOriginal =
        reinterpret_cast<TextBoxSetTextFn>(static_cast<uintptr_t>(trampoline));
    std::fprintf(stderr,
                 "game: hooked TextBox::SetText at 0x%08X -> 0x%08X "
                 "(trampoline 0x%08X)\n",
                 target, replacement, trampoline);
    std::fflush(stderr);

    const uint32_t slotTarget = imageBase + kTextBoxSetTextSlotIndexRva;
    const uint8_t* const slotCode = reinterpret_cast<const uint8_t*>(
        static_cast<uintptr_t>(slotTarget));
    if (std::memcmp(slotCode, kTextBoxSetTextSlotIndexPrologue,
                     kTextBoxSetTextSlotIndexStolenBytes) != 0)
    {
        std::fprintf(stderr,
                     "game: TextBox::SetTextSlotIndex prologue mismatch at "
                     "0x%08X (expected 83 ec 0c 56 8b f1)\n",
                     slotTarget);
        std::fflush(stderr);
    }
    else
    {
        uint32_t slotTrampoline = 0;
        const uint32_t slotReplacement = static_cast<uint32_t>(
            reinterpret_cast<uintptr_t>(&Hook_TextBoxSetTextSlotIndex));
        if (!CompatInstallInlineHook(slotTarget, slotReplacement,
                                      kTextBoxSetTextSlotIndexStolenBytes,
                                      &slotTrampoline, &error))
        {
            std::fprintf(stderr,
                         "game: failed to hook TextBox::SetTextSlotIndex at "
                         "0x%08X: %s\n",
                         slotTarget, error.c_str());
            std::fflush(stderr);
        }
        else
        {
            g_TextBoxSetTextSlotIndexOriginal =
                reinterpret_cast<TextBoxSetTextSlotIndexFn>(
                    static_cast<uintptr_t>(slotTrampoline));
            std::fprintf(stderr,
                         "game: hooked TextBox::SetTextSlotIndex at 0x%08X "
                         "-> 0x%08X (trampoline 0x%08X)\n",
                         slotTarget, slotReplacement, slotTrampoline);
            std::fflush(stderr);
        }
    }

    const uint32_t controlTarget = imageBase + kControlGetStateInfoRva;
    const uint8_t* const controlCode = reinterpret_cast<const uint8_t*>(
        static_cast<uintptr_t>(controlTarget));
    if (std::memcmp(controlCode, kControlGetStateInfoPrologue,
                     kControlGetStateInfoStolenBytes) != 0)
    {
        std::fprintf(stderr,
                     "game: Control::GetStateInfo prologue mismatch at "
                     "0x%08X (expected 56 8b f1 8b 46 58)\n",
                     controlTarget);
        std::fflush(stderr);
        return;
    }

    uint32_t controlTrampoline = 0;
    const uint32_t controlReplacement = static_cast<uint32_t>(
        reinterpret_cast<uintptr_t>(&Hook_ControlGetStateInfo));
    if (!CompatInstallInlineHook(controlTarget, controlReplacement,
                                  kControlGetStateInfoStolenBytes,
                                  &controlTrampoline, &error))
    {
        std::fprintf(stderr,
                     "game: failed to hook Control::GetStateInfo at 0x%08X: "
                     "%s\n",
                     controlTarget, error.c_str());
        std::fflush(stderr);
        return;
    }

    g_ControlGetStateInfoOriginal =
        reinterpret_cast<ControlGetStateInfoFn>(
            static_cast<uintptr_t>(controlTrampoline));
    std::fprintf(stderr,
                 "game: hooked Control::GetStateInfo at 0x%08X -> 0x%08X "
                 "(trampoline 0x%08X)\n",
                 controlTarget, controlReplacement, controlTrampoline);
    std::fflush(stderr);

    const uint32_t setterTarget = imageBase + kNodeCallPropertySetterRva;
    const uint8_t* const setterCode = reinterpret_cast<const uint8_t*>(
        static_cast<uintptr_t>(setterTarget));
    if (std::memcmp(setterCode, kNodeCallPropertySetterPrologue,
                     kNodeCallPropertySetterStolenBytes) != 0)
    {
        std::fprintf(stderr,
                     "game: Node::CallPropertySetter prologue mismatch at "
                     "0x%08X (expected 53 56 8b d9 8b 73 04)\n",
                     setterTarget);
        std::fflush(stderr);
        return;
    }

    uint32_t setterTrampoline = 0;
    const uint32_t setterReplacement = static_cast<uint32_t>(
        reinterpret_cast<uintptr_t>(&Hook_NodeCallPropertySetter));
    if (!CompatInstallInlineHook(setterTarget, setterReplacement,
                                  kNodeCallPropertySetterStolenBytes,
                                  &setterTrampoline, &error))
    {
        std::fprintf(stderr,
                     "game: failed to hook Node::CallPropertySetter at "
                     "0x%08X: %s\n",
                     setterTarget, error.c_str());
        std::fflush(stderr);
        return;
    }

    g_NodeCallPropertySetterOriginal =
        reinterpret_cast<NodeCallPropertySetterFn>(
            static_cast<uintptr_t>(setterTrampoline));
    std::fprintf(stderr,
                 "game: hooked Node::CallPropertySetter at 0x%08X -> "
                 "0x%08X (trampoline 0x%08X)\n",
                 setterTarget, setterReplacement, setterTrampoline);
    std::fflush(stderr);

    const uint32_t triggerTarget = imageBase + kNodeTriggerScriptRva;
    const uint8_t* const triggerCode = reinterpret_cast<const uint8_t*>(
        static_cast<uintptr_t>(triggerTarget));
    if (std::memcmp(triggerCode, kNodeTriggerScriptPrologue,
                     kNodeTriggerScriptStolenBytes) != 0)
    {
        std::fprintf(stderr,
                     "game: Node::TriggerScript prologue mismatch at "
                     "0x%08X (expected 53 57 8b f9 8b 57 04)\n",
                     triggerTarget);
        std::fflush(stderr);
    }
    else
    {
        uint32_t triggerTrampoline = 0;
        const uint32_t triggerReplacement = static_cast<uint32_t>(
            reinterpret_cast<uintptr_t>(&Hook_NodeTriggerScript));
        if (!CompatInstallInlineHook(triggerTarget, triggerReplacement,
                                      kNodeTriggerScriptStolenBytes,
                                      &triggerTrampoline, &error))
        {
            std::fprintf(stderr,
                         "game: failed to hook Node::TriggerScript at "
                         "0x%08X: %s\n",
                         triggerTarget, error.c_str());
            std::fflush(stderr);
        }
        else
        {
            g_NodeTriggerScriptOriginal =
                reinterpret_cast<NodeTriggerScriptFn>(
                    static_cast<uintptr_t>(triggerTrampoline));
            std::fprintf(stderr,
                         "game: hooked Node::TriggerScript at 0x%08X -> "
                         "0x%08X (trampoline 0x%08X)\n",
                         triggerTarget, triggerReplacement, triggerTrampoline);
            std::fflush(stderr);
        }
    }

    const uint32_t globalTriggerTarget =
        imageBase + kNodeTriggerGlobalScriptRva;
    const uint8_t* const globalTriggerCode =
        reinterpret_cast<const uint8_t*>(
            static_cast<uintptr_t>(globalTriggerTarget));
    if (std::memcmp(globalTriggerCode,
                     kNodeTriggerGlobalScriptPrologue,
                     kNodeTriggerGlobalScriptStolenBytes) != 0)
    {
        std::fprintf(stderr,
                     "game: Node::TriggerGlobalScript prologue mismatch at "
                     "0x%08X (expected 53 8b 5c 24 08 55)\n",
                     globalTriggerTarget);
        std::fflush(stderr);
    }
    else
    {
        uint32_t globalTriggerTrampoline = 0;
        const uint32_t globalTriggerReplacement = static_cast<uint32_t>(
            reinterpret_cast<uintptr_t>(&Hook_NodeTriggerGlobalScript));
        if (!CompatInstallInlineHook(globalTriggerTarget,
                                      globalTriggerReplacement,
                                      kNodeTriggerGlobalScriptStolenBytes,
                                      &globalTriggerTrampoline, &error))
        {
            std::fprintf(stderr,
                         "game: failed to hook Node::TriggerGlobalScript at "
                         "0x%08X: %s\n",
                         globalTriggerTarget, error.c_str());
            std::fflush(stderr);
        }
        else
        {
            g_NodeTriggerGlobalScriptOriginal =
                reinterpret_cast<NodeTriggerGlobalScriptFn>(
                    static_cast<uintptr_t>(globalTriggerTrampoline));
            std::fprintf(stderr,
                         "game: hooked Node::TriggerGlobalScript at 0x%08X -> "
                         "0x%08X (trampoline 0x%08X)\n",
                         globalTriggerTarget, globalTriggerReplacement,
                         globalTriggerTrampoline);
            std::fflush(stderr);
        }
    }

    const uint32_t bulletTarget = imageBase + kBulletShootImplRva;
    const uint8_t* const bulletCode = reinterpret_cast<const uint8_t*>(
        static_cast<uintptr_t>(bulletTarget));
    if (std::memcmp(bulletCode, kBulletShootImplPrologue,
                     kBulletShootImplStolenBytes) != 0)
    {
        std::fprintf(stderr,
                     "game: Bullet::Shoot_Impl prologue mismatch at "
                     "0x%08X (expected 81 ec 90 01 00 00)\n",
                     bulletTarget);
        std::fflush(stderr);
        return;
    }

    uint32_t bulletTrampoline = 0;
    const uint32_t bulletReplacement = static_cast<uint32_t>(
        reinterpret_cast<uintptr_t>(&Hook_BulletShootImpl));
    if (!CompatInstallInlineHook(bulletTarget, bulletReplacement,
                                  kBulletShootImplStolenBytes,
                                  &bulletTrampoline, &error))
    {
        std::fprintf(stderr,
                     "game: failed to hook Bullet::Shoot_Impl at 0x%08X: "
                     "%s\n",
                     bulletTarget, error.c_str());
        std::fflush(stderr);
        return;
    }

    g_BulletShootImplOriginal =
        reinterpret_cast<BulletShootImplFn>(
            static_cast<uintptr_t>(bulletTrampoline));
    std::fprintf(stderr,
                 "game: hooked Bullet::Shoot_Impl at 0x%08X -> 0x%08X "
                 "(trampoline 0x%08X)\n",
                 bulletTarget, bulletReplacement, bulletTrampoline);
    std::fflush(stderr);
}

#pragma GCC diagnostic pop
