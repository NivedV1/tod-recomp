#include "sdl_input.h"
#include "host_fs.h"
#include "render_backend.h"
#include "stack_align.h"

#include <SDL.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <pthread.h>

namespace
{
    constexpr uint32_t kMaxQueuedEvents = 4096;

    pthread_mutex_t g_InputMutex = PTHREAD_MUTEX_INITIALIZER;
    uint8_t g_KeyboardState[256];
    uint8_t g_MouseButtons[8];
    int32_t g_MouseDeltaX = 0;
    int32_t g_MouseDeltaY = 0;
    int32_t g_MouseDeltaZ = 0;
    uint32_t g_Sequence = 0;
    std::deque<CompatInputEvent> g_KeyboardEvents;
    std::deque<CompatInputEvent> g_MouseEvents;
    bool g_MouseCaptured = false;
    bool g_RelativeMouseActive = false;
    bool g_WindowFocused = true;
    bool g_RelativeMouseErrorLogged = false;

    // ----- Touch layer state (A5) ----------------------------------------
    // Physical device state is kept separate from touch-held state so
    // releasing a touch button never clears a key the user is still holding
    // on a real keyboard (and vice versa).
    uint8_t g_PhysicalKeys[256];
    uint8_t g_PhysicalMouse[8];
    uint8_t g_TouchKeys[256];
    uint8_t g_TouchMouse[8];
    bool g_TouchButtonHeld[compat_touch::kButtonCount];
    bool g_TouchStickActive = false;
    float g_TouchStickX = 0.0f;
    float g_TouchStickY = 0.0f;
    uint32_t g_TouchStickMask = 0;
    bool g_TouchExplicitSet = false;
    bool g_TouchExplicitEnabled = false;
    uint32_t g_TouchSurfaceWidth = 0;
    uint32_t g_TouchSurfaceHeight = 0;
    bool g_TouchCursorValid = false;
    int32_t g_TouchCursorX = 0;
    int32_t g_TouchCursorY = 0;

    constexpr int kMaxTouchFingers = 16;
    struct TouchFingerInfo
    {
        bool active = false;
        long long id = 0;
        int role = 0; // 0 = none, 1 = stick, 2 = button, 3 = drag, 4 = tap
        int button = -1;
        float startX = 0.0f;
        float startY = 0.0f;
        float lastX = 0.0f;
        float lastY = 0.0f;
        uint32_t downTime = 0;
    };
    TouchFingerInfo g_TouchFingers[kMaxTouchFingers];

    bool TouchLayerEnabledUnlocked()
    {
        const char* const noTouch = std::getenv("TOD_COMPAT_NO_TOUCH");
        if (noTouch && *noTouch && std::strcmp(noTouch, "0") != 0)
            return false;
        if (g_TouchExplicitSet)
            return g_TouchExplicitEnabled;
#ifdef __ANDROID__
        return true;
#else
        return false;
#endif
    }

    void PushEvent(std::deque<CompatInputEvent>& queue, const uint32_t offset,
                   const int32_t data, const uint32_t timestamp);

    void RefreshKeyboardStateLocked(const uint8_t dik, const bool pushEvent,
                                    const uint32_t timestamp)
    {
        const uint8_t state =
            (g_PhysicalKeys[dik] || g_TouchKeys[dik]) ? 0x80u : 0x00u;
        const uint8_t previous = g_KeyboardState[dik];
        g_KeyboardState[dik] = state;
        if (pushEvent && previous != state)
            PushEvent(g_KeyboardEvents, dik, state == 0x80u ? 0x80 : 0x00,
                      timestamp);
    }

    void RefreshMouseButtonLocked(const int index, const bool pushEvent,
                                  const uint32_t timestamp)
    {
        if (index < 0 || index >= 8)
            return;
        const uint8_t state =
            (g_PhysicalMouse[index] || g_TouchMouse[index]) ? 0x80u : 0x00u;
        const uint8_t previous = g_MouseButtons[index];
        g_MouseButtons[index] = state;
        if (pushEvent && previous != state)
            PushEvent(g_MouseEvents, static_cast<uint32_t>(12 + index),
                      state == 0x80u ? 0x80 : 0x00, timestamp);
    }

    void SetTouchKeyLocked(const uint8_t dik, const bool held,
                           const uint32_t timestamp)
    {
        if (dik == 0)
            return;
        const uint8_t value = held ? 1 : 0;
        if (g_TouchKeys[dik] == value)
            return;
        g_TouchKeys[dik] = value;
        RefreshKeyboardStateLocked(dik, true, timestamp);
        if (CompatInputTraceEnabled())
        {
            std::fprintf(stderr, "input: touch key DIK=0x%02X %s\n", dik,
                         held ? "down" : "up");
            std::fflush(stderr);
        }
    }

    void SetTouchMouseLocked(const int index, const bool held,
                             const uint32_t timestamp)
    {
        if (index < 0 || index >= 8)
            return;
        const uint8_t value = held ? 1 : 0;
        if (g_TouchMouse[index] == value)
            return;
        g_TouchMouse[index] = value;
        RefreshMouseButtonLocked(index, true, timestamp);
        if (CompatInputTraceEnabled())
        {
            std::fprintf(stderr, "input: touch mouse button %d %s\n", index,
                         held ? "down" : "up");
            std::fflush(stderr);
        }
    }

    const compat_touch::TouchButton* FindTouchButton(const int id)
    {
        int count = 0;
        const compat_touch::TouchButton* const buttons =
            compat_touch::Buttons(&count);
        for (int i = 0; i < count; ++i)
            if (static_cast<int>(buttons[i].id) == id)
                return &buttons[i];
        return nullptr;
    }

    void UpdateTouchStickLocked(const float x, const float y,
                                const uint32_t timestamp)
    {
        const uint32_t width = g_TouchSurfaceWidth;
        const uint32_t height = g_TouchSurfaceHeight;
        if (!width || !height)
            return;
        float axisX = 0.0f;
        float axisY = 0.0f;
        compat_touch::StickAxes(x, y, width, height, &axisX, &axisY);
        g_TouchStickX = axisX;
        g_TouchStickY = axisY;
        const uint32_t mask = compat_touch::StickKeyMask(axisX, axisY);
        const uint32_t changed = mask ^ g_TouchStickMask;
        if (changed)
        {
            struct KeyBit
            {
                uint32_t bit;
                uint8_t dik;
            };
            static const KeyBit kBinds[4] = {
                { 1u << 0, compat_touch::kDikW },
                { 1u << 1, compat_touch::kDikS },
                { 1u << 2, compat_touch::kDikA },
                { 1u << 3, compat_touch::kDikD },
            };
            for (const KeyBit& bind : kBinds)
            {
                if (changed & bind.bit)
                    SetTouchKeyLocked(bind.dik, (mask & bind.bit) != 0,
                                      timestamp);
            }
            g_TouchStickMask = mask;
        }
    }

    void UpdateTouchCursorLocked(const float x, const float y)
    {
        if (!g_TouchSurfaceWidth || !g_TouchSurfaceHeight)
            return;
        const float clampedX = x < 0.0f ? 0.0f : x > 1.0f ? 1.0f : x;
        const float clampedY = y < 0.0f ? 0.0f : y > 1.0f ? 1.0f : y;
        g_TouchCursorX = static_cast<int32_t>(
            clampedX * static_cast<float>(g_TouchSurfaceWidth - 1));
        g_TouchCursorY = static_cast<int32_t>(
            clampedY * static_cast<float>(g_TouchSurfaceHeight - 1));
        g_TouchCursorValid = true;
    }

    void ReleaseAllTouchLocked(const uint32_t timestamp)
    {
        for (uint8_t dik = 1; dik < 0xFF; ++dik)
        {
            if (g_TouchKeys[dik])
            {
                g_TouchKeys[dik] = 0;
                RefreshKeyboardStateLocked(dik, true, timestamp);
            }
        }
        for (int index = 0; index < 8; ++index)
        {
            if (g_TouchMouse[index])
            {
                g_TouchMouse[index] = 0;
                RefreshMouseButtonLocked(index, true, timestamp);
            }
        }
        for (int i = 0; i < compat_touch::kButtonCount; ++i)
            g_TouchButtonHeld[i] = false;
        g_TouchStickMask = 0;
        g_TouchStickActive = false;
        g_TouchStickX = 0.0f;
        g_TouchStickY = 0.0f;
        for (TouchFingerInfo& finger : g_TouchFingers)
            finger = TouchFingerInfo();
    }

    TouchFingerInfo* FindTouchFinger(const long long id)
    {
        for (TouchFingerInfo& finger : g_TouchFingers)
            if (finger.active && finger.id == id)
                return &finger;
        return nullptr;
    }

    void ProcessFingerEvent(const SDL_Event& event)
    {
        if (!TouchLayerEnabledUnlocked())
            return;
        if (!g_TouchSurfaceWidth || !g_TouchSurfaceHeight)
            return;
        const long long id = static_cast<long long>(event.tfinger.fingerId);
        const float x = event.tfinger.x;
        const float y = event.tfinger.y;
        if (event.type == SDL_FINGERDOWN)
        {
            TouchFingerInfo* freeFinger = nullptr;
            for (TouchFingerInfo& finger : g_TouchFingers)
            {
                if (!finger.active)
                {
                    freeFinger = &finger;
                    break;
                }
            }
            if (!freeFinger)
                return;
            *freeFinger = TouchFingerInfo();
            freeFinger->active = true;
            freeFinger->id = id;
            freeFinger->startX = x;
            freeFinger->startY = y;
            freeFinger->lastX = x;
            freeFinger->lastY = y;
            freeFinger->downTime = event.tfinger.timestamp;
            const compat_touch::ButtonId hit = compat_touch::HitTest(
                x, y, g_TouchSurfaceWidth, g_TouchSurfaceHeight);
            if (hit == compat_touch::kButtonStick)
            {
                freeFinger->role = 1;
                g_TouchStickActive = true;
                UpdateTouchStickLocked(x, y, event.tfinger.timestamp);
            }
            else if (hit < compat_touch::kButtonCount)
            {
                freeFinger->role = 2;
                freeFinger->button = static_cast<int>(hit);
                const compat_touch::TouchButton* const button =
                    FindTouchButton(freeFinger->button);
                if (button && !g_TouchButtonHeld[hit])
                {
                    g_TouchButtonHeld[hit] = true;
                    if (button->kind == compat_touch::kActionMouseButton)
                        SetTouchMouseLocked(button->code, true,
                                            event.tfinger.timestamp);
                    else
                        SetTouchKeyLocked(button->code, true,
                                          event.tfinger.timestamp);
                }
            }
            else
            {
                freeFinger->role = x >= 0.5f ? 3 : 4;
                UpdateTouchCursorLocked(x, y);
            }
            if (CompatInputTraceEnabled())
            {
                std::fprintf(stderr,
                             "input: touch down id=%lld x=%.3f y=%.3f "
                             "role=%d hit=%d\n",
                             id, x, y, freeFinger->role,
                             static_cast<int>(hit));
                std::fflush(stderr);
            }
            return;
        }
        TouchFingerInfo* const finger = FindTouchFinger(id);
        if (!finger)
            return;
        if (event.type == SDL_FINGERMOTION)
        {
            const float prevX = finger->lastX;
            const float prevY = finger->lastY;
            finger->lastX = x;
            finger->lastY = y;
            if (finger->role == 1)
            {
                UpdateTouchStickLocked(x, y, event.tfinger.timestamp);
            }
            else if (finger->role == 3 || finger->role == 4)
            {
                UpdateTouchCursorLocked(x, y);
                if (finger->role == 3)
                {
                    const float dxPixels =
                        (x - prevX) * static_cast<float>(g_TouchSurfaceWidth);
                    const float dyPixels =
                        (y - prevY) * static_cast<float>(g_TouchSurfaceHeight);
                    int32_t dx = 0;
                    int32_t dy = 0;
                    compat_touch::DragDelta(dxPixels, dyPixels, &dx, &dy);
                    if (dx || dy)
                    {
                        g_MouseDeltaX += dx;
                        g_MouseDeltaY += dy;
                        if (CompatInputTraceEnabled())
                        {
                            std::fprintf(stderr,
                                         "input: touch drag dx=%d dy=%d\n",
                                         dx, dy);
                            std::fflush(stderr);
                        }
                    }
                }
            }
            return;
        }
        if (event.type == SDL_FINGERUP)
        {
            if (finger->role == 1)
            {
                if (g_TouchStickMask)
                {
                    struct KeyBit
                    {
                        uint32_t bit;
                        uint8_t dik;
                    };
                    static const KeyBit kBinds[4] = {
                        { 1u << 0, compat_touch::kDikW },
                        { 1u << 1, compat_touch::kDikS },
                        { 1u << 2, compat_touch::kDikA },
                        { 1u << 3, compat_touch::kDikD },
                    };
                    for (const KeyBit& bind : kBinds)
                        if (g_TouchStickMask & bind.bit)
                            SetTouchKeyLocked(bind.dik, false,
                                              event.tfinger.timestamp);
                    g_TouchStickMask = 0;
                }
                g_TouchStickActive = false;
                g_TouchStickX = 0.0f;
                g_TouchStickY = 0.0f;
            }
            else if (finger->role == 2 && finger->button >= 0 &&
                     finger->button < compat_touch::kButtonCount)
            {
                if (g_TouchButtonHeld[finger->button])
                {
                    g_TouchButtonHeld[finger->button] = false;
                    const compat_touch::TouchButton* const button =
                        FindTouchButton(finger->button);
                    if (button && button->kind ==
                                      compat_touch::kActionMouseButton)
                        SetTouchMouseLocked(button->code, false,
                                            event.tfinger.timestamp);
                    else if (button)
                        SetTouchKeyLocked(button->code, false,
                                          event.tfinger.timestamp);
                }
            }
            else if (finger->role == 4)
            {
                // Tap in the left half (not on a button): click the left
                // mouse button at the touch cursor, so menu sprites can be
                // clicked directly by touch.
                const float movedX =
                    (x - finger->startX) *
                    static_cast<float>(g_TouchSurfaceWidth);
                const float movedY =
                    (y - finger->startY) *
                    static_cast<float>(g_TouchSurfaceHeight);
                const bool smallMove =
                    movedX * movedX + movedY * movedY <= 20.0f * 20.0f;
                const uint32_t duration =
                    event.tfinger.timestamp - finger->downTime;
                UpdateTouchCursorLocked(x, y);
                if (smallMove && duration <= 500u)
                {
                    SetTouchMouseLocked(0, true, event.tfinger.timestamp);
                    SetTouchMouseLocked(0, false, event.tfinger.timestamp);
                }
            }
            if (CompatInputTraceEnabled())
            {
                std::fprintf(stderr, "input: touch up id=%lld role=%d\n", id,
                             finger->role);
                std::fflush(stderr);
            }
            *finger = TouchFingerInfo();
        }
    }

    // Caller must hold g_InputMutex.
    bool AnyTouchActiveUnlocked()
    {
        for (const TouchFingerInfo& finger : g_TouchFingers)
            if (finger.active)
                return true;
        for (const bool held : g_TouchButtonHeld)
            if (held)
                return true;
        for (const uint8_t key : g_TouchKeys)
            if (key)
                return true;
        for (const uint8_t button : g_TouchMouse)
            if (button)
                return true;
        return g_TouchStickActive || g_TouchStickMask != 0;
    }

    // Caller must hold g_InputMutex.
    void ApplyMouseCaptureLocked()
    {
        [[maybe_unused]] CompatHostFsScope hostFs;
        if (!(SDL_WasInit(SDL_INIT_VIDEO) & SDL_INIT_VIDEO))
            return;
        if (!g_MouseCaptured)
        {
            if (g_RelativeMouseActive)
            {
                SDL_SetRelativeMouseMode(SDL_FALSE);
                g_RelativeMouseActive = false;
                SDL_ShowCursor(SDL_ENABLE);
            }
            return;
        }
        if (g_RelativeMouseActive)
            return;
        if (SDL_SetRelativeMouseMode(SDL_TRUE) == 0)
        {
            g_RelativeMouseActive = true;
            g_RelativeMouseErrorLogged = false;
            SDL_ShowCursor(SDL_DISABLE);
            if (CompatInputTraceEnabled())
            {
                std::fprintf(stderr, "input: relative mouse capture enabled\n");
                std::fflush(stderr);
            }
        }
        else if (!g_RelativeMouseErrorLogged)
        {
            g_RelativeMouseErrorLogged = true;
            std::fprintf(stderr,
                         "input: relative mouse capture unavailable: %s\n",
                         SDL_GetError());
            std::fflush(stderr);
        }
    }

    void PushEvent(std::deque<CompatInputEvent>& queue, const uint32_t offset,
                    const int32_t data, const uint32_t timestamp)
    {
        if (queue.size() >= kMaxQueuedEvents)
            queue.pop_front();
        CompatInputEvent event;
        event.offset = offset;
        event.data = data;
        event.timestamp = timestamp;
        event.sequence = ++g_Sequence;
        queue.push_back(event);
    }

    // SDL_Scancode -> DirectInput keyboard scan code (set 1 make code).
    uint8_t SdlScancodeToDik(const SDL_Scancode code)
    {
        switch (code)
        {
        case SDL_SCANCODE_ESCAPE: return 0x01;
        case SDL_SCANCODE_AC_BACK: return 0x01;
        case SDL_SCANCODE_1: return 0x02;
        case SDL_SCANCODE_2: return 0x03;
        case SDL_SCANCODE_3: return 0x04;
        case SDL_SCANCODE_4: return 0x05;
        case SDL_SCANCODE_5: return 0x06;
        case SDL_SCANCODE_6: return 0x07;
        case SDL_SCANCODE_7: return 0x08;
        case SDL_SCANCODE_8: return 0x09;
        case SDL_SCANCODE_9: return 0x0A;
        case SDL_SCANCODE_0: return 0x0B;
        case SDL_SCANCODE_MINUS: return 0x0C;
        case SDL_SCANCODE_EQUALS: return 0x0D;
        case SDL_SCANCODE_BACKSPACE: return 0x0E;
        case SDL_SCANCODE_TAB: return 0x0F;
        case SDL_SCANCODE_Q: return 0x10;
        case SDL_SCANCODE_W: return 0x11;
        case SDL_SCANCODE_E: return 0x12;
        case SDL_SCANCODE_R: return 0x13;
        case SDL_SCANCODE_T: return 0x14;
        case SDL_SCANCODE_Y: return 0x15;
        case SDL_SCANCODE_U: return 0x16;
        case SDL_SCANCODE_I: return 0x17;
        case SDL_SCANCODE_O: return 0x18;
        case SDL_SCANCODE_P: return 0x19;
        case SDL_SCANCODE_LEFTBRACKET: return 0x1A;
        case SDL_SCANCODE_RIGHTBRACKET: return 0x1B;
        case SDL_SCANCODE_RETURN: return 0x1C;
        case SDL_SCANCODE_LCTRL: return 0x1D;
        case SDL_SCANCODE_A: return 0x1E;
        case SDL_SCANCODE_S: return 0x1F;
        case SDL_SCANCODE_D: return 0x20;
        case SDL_SCANCODE_F: return 0x21;
        case SDL_SCANCODE_G: return 0x22;
        case SDL_SCANCODE_H: return 0x23;
        case SDL_SCANCODE_J: return 0x24;
        case SDL_SCANCODE_K: return 0x25;
        case SDL_SCANCODE_L: return 0x26;
        case SDL_SCANCODE_SEMICOLON: return 0x27;
        case SDL_SCANCODE_APOSTROPHE: return 0x28;
        case SDL_SCANCODE_GRAVE: return 0x29;
        case SDL_SCANCODE_LSHIFT: return 0x2A;
        case SDL_SCANCODE_BACKSLASH: return 0x2B;
        case SDL_SCANCODE_Z: return 0x2C;
        case SDL_SCANCODE_X: return 0x2D;
        case SDL_SCANCODE_C: return 0x2E;
        case SDL_SCANCODE_V: return 0x2F;
        case SDL_SCANCODE_B: return 0x30;
        case SDL_SCANCODE_N: return 0x31;
        case SDL_SCANCODE_M: return 0x32;
        case SDL_SCANCODE_COMMA: return 0x33;
        case SDL_SCANCODE_PERIOD: return 0x34;
        case SDL_SCANCODE_SLASH: return 0x35;
        case SDL_SCANCODE_RSHIFT: return 0x36;
        case SDL_SCANCODE_KP_MULTIPLY: return 0x37;
        case SDL_SCANCODE_LALT: return 0x38;
        case SDL_SCANCODE_SPACE: return 0x39;
        case SDL_SCANCODE_CAPSLOCK: return 0x3A;
        case SDL_SCANCODE_F1: return 0x3B;
        case SDL_SCANCODE_F2: return 0x3C;
        case SDL_SCANCODE_F3: return 0x3D;
        case SDL_SCANCODE_F4: return 0x3E;
        case SDL_SCANCODE_F5: return 0x3F;
        case SDL_SCANCODE_F6: return 0x40;
        case SDL_SCANCODE_F7: return 0x41;
        case SDL_SCANCODE_F8: return 0x42;
        case SDL_SCANCODE_F9: return 0x43;
        case SDL_SCANCODE_F10: return 0x44;
        case SDL_SCANCODE_NUMLOCKCLEAR: return 0x45;
        case SDL_SCANCODE_SCROLLLOCK: return 0x46;
        case SDL_SCANCODE_KP_7: return 0x47;
        case SDL_SCANCODE_KP_8: return 0x48;
        case SDL_SCANCODE_KP_9: return 0x49;
        case SDL_SCANCODE_KP_MINUS: return 0x4A;
        case SDL_SCANCODE_KP_4: return 0x4B;
        case SDL_SCANCODE_KP_5: return 0x4C;
        case SDL_SCANCODE_KP_6: return 0x4D;
        case SDL_SCANCODE_KP_PLUS: return 0x4E;
        case SDL_SCANCODE_KP_1: return 0x4F;
        case SDL_SCANCODE_KP_2: return 0x50;
        case SDL_SCANCODE_KP_3: return 0x51;
        case SDL_SCANCODE_KP_0: return 0x52;
        case SDL_SCANCODE_KP_PERIOD: return 0x53;
        case SDL_SCANCODE_NONUSBACKSLASH: return 0x56;
        case SDL_SCANCODE_F11: return 0x57;
        case SDL_SCANCODE_F12: return 0x58;
        case SDL_SCANCODE_F13: return 0x64;
        case SDL_SCANCODE_F14: return 0x65;
        case SDL_SCANCODE_F15: return 0x66;
        case SDL_SCANCODE_KP_EQUALS: return 0x8D;
        case SDL_SCANCODE_KP_COMMA: return 0xB3;
        case SDL_SCANCODE_KP_ENTER: return 0x9C;
        case SDL_SCANCODE_RCTRL: return 0x9D;
        case SDL_SCANCODE_KP_DIVIDE: return 0xB5;
        case SDL_SCANCODE_PRINTSCREEN: return 0xB7;
        case SDL_SCANCODE_RALT: return 0xB8;
        case SDL_SCANCODE_PAUSE: return 0xC5;
        case SDL_SCANCODE_HOME: return 0xC7;
        case SDL_SCANCODE_UP: return 0xC8;
        case SDL_SCANCODE_PAGEUP: return 0xC9;
        case SDL_SCANCODE_LEFT: return 0xCB;
        case SDL_SCANCODE_RIGHT: return 0xCD;
        case SDL_SCANCODE_END: return 0xCF;
        case SDL_SCANCODE_DOWN: return 0xD0;
        case SDL_SCANCODE_PAGEDOWN: return 0xD1;
        case SDL_SCANCODE_INSERT: return 0xD2;
        case SDL_SCANCODE_DELETE: return 0xD3;
        case SDL_SCANCODE_LGUI: return 0xDB;
        case SDL_SCANCODE_RGUI: return 0xDC;
        case SDL_SCANCODE_APPLICATION: return 0xDD;
        default: return 0;
        }
    }

    // SDL mouse button -> DirectInput mouse button index (0 = left).
    int MouseButtonIndex(const uint8_t button)
    {
        switch (button)
        {
        case SDL_BUTTON_LEFT: return 0;
        case SDL_BUTTON_RIGHT: return 1;
        case SDL_BUTTON_MIDDLE: return 2;
        case SDL_BUTTON_X1: return 3;
        case SDL_BUTTON_X2: return 4;
        default: return -1;
        }
    }

    void ProcessSdlEvent(const SDL_Event& event)
    {
        switch (event.type)
        {
        case SDL_KEYDOWN:
        case SDL_KEYUP:
        {
            if (event.key.repeat)
                break;
            const uint8_t dik = SdlScancodeToDik(event.key.keysym.scancode);
            if (!dik)
                break;
            const bool down = event.type == SDL_KEYDOWN;
            g_PhysicalKeys[dik] = down ? 1 : 0;
            RefreshKeyboardStateLocked(dik, true, event.key.timestamp);
            if (CompatInputTraceEnabled())
            {
                std::fprintf(stderr,
                             "input: key scancode=%d DIK=0x%02X %s\n",
                             static_cast<int>(event.key.keysym.scancode), dik,
                             down ? "down" : "up");
                std::fflush(stderr);
            }
            break;
        }
        case SDL_MOUSEMOTION:
            if (event.motion.which == SDL_TOUCH_MOUSEID && TouchLayerEnabledUnlocked())
                break;
            g_MouseDeltaX += event.motion.xrel;
            g_MouseDeltaY += event.motion.yrel;
            if (CompatInputTraceEnabled() && (event.motion.xrel || event.motion.yrel))
            {
                std::fprintf(stderr, "input: mouse motion dx=%d dy=%d\n",
                             static_cast<int>(event.motion.xrel),
                             static_cast<int>(event.motion.yrel));
                std::fflush(stderr);
            }
            break;
        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEBUTTONUP:
        {
            if (event.button.which == SDL_TOUCH_MOUSEID && TouchLayerEnabledUnlocked())
                break;
            const int index = MouseButtonIndex(event.button.button);
            if (index < 0)
                break;
            const bool down = event.type == SDL_MOUSEBUTTONDOWN;
            if (index < 8)
            {
                g_PhysicalMouse[index] = down ? 1 : 0;
                RefreshMouseButtonLocked(index, true, event.button.timestamp);
            }
            else
            {
                // Data-format button objects start at offset 12 in c_dfDIMouse.
                PushEvent(g_MouseEvents, static_cast<uint32_t>(12 + index),
                          down ? 0x80 : 0x00, event.button.timestamp);
            }
            if (CompatInputTraceEnabled())
            {
                std::fprintf(stderr, "input: mouse button %d %s\n", index,
                             down ? "down" : "up");
                std::fflush(stderr);
            }
            break;
        }
        case SDL_FINGERDOWN:
        case SDL_FINGERMOTION:
        case SDL_FINGERUP:
            ProcessFingerEvent(event);
            break;
        case SDL_MOUSEWHEEL:
        {
            double wheel = static_cast<double>(event.wheel.y);
            if (wheel == 0.0)
                wheel = static_cast<double>(event.wheel.preciseY);
            const int32_t delta = wheel > 0.0 ? 120
                                 : wheel < 0.0 ? -120 : 0;
            if (delta)
            {
                g_MouseDeltaZ += delta;
                PushEvent(g_MouseEvents, 8, delta, event.wheel.timestamp);
                if (CompatInputTraceEnabled())
                {
                    std::fprintf(stderr, "input: mouse wheel %d\n", delta);
                    std::fflush(stderr);
                }
            }
            break;
        }
        case SDL_WINDOWEVENT:
            if (event.window.event == SDL_WINDOWEVENT_FOCUS_LOST)
            {
                g_WindowFocused = false;
                if (AnyTouchActiveUnlocked())
                    ReleaseAllTouchLocked(event.window.timestamp);
                if (g_RelativeMouseActive)
                {
                    SDL_SetRelativeMouseMode(SDL_FALSE);
                    g_RelativeMouseActive = false;
                    SDL_ShowCursor(SDL_ENABLE);
                }
            }
            else if (event.window.event == SDL_WINDOWEVENT_FOCUS_GAINED)
            {
                g_WindowFocused = true;
                ApplyMouseCaptureLocked();
            }
#if defined(SDL_VIDEO_DRIVER_ANDROID) || defined(__ANDROID__)
            else if (event.window.event == SDL_WINDOWEVENT_RESTORED)
            {
                // Android resumed from the background: the ANativeWindow was
                // recreated, so the Vulkan surface/swapchain must be rebuilt.
                CompatHardwarePresenterNotifyWindowRestored();
            }
#endif
            break;
        case SDL_APP_DIDENTERFOREGROUND:
#if defined(SDL_VIDEO_DRIVER_ANDROID) || defined(__ANDROID__)
            CompatHardwarePresenterNotifyWindowRestored();
#endif
            break;
        default:
            break;
        }
    }
}

bool CompatInputTraceEnabled()
{
    static const bool enabled = []
    {
        const char* const value = std::getenv("TOD_COMPAT_INPUT_TRACE");
        return value && *value && std::strcmp(value, "0") != 0;
    }();
    return enabled;
}

COMPAT_ALIGNED_STACK void CompatPumpSdlInput()
{
    [[maybe_unused]] CompatHostFsScope hostFs;
    if (!(SDL_WasInit(SDL_INIT_VIDEO) & SDL_INIT_VIDEO))
        return;
    pthread_mutex_lock(&g_InputMutex);
    SDL_Event event;
    while (SDL_PollEvent(&event))
        ProcessSdlEvent(event);
    if (g_MouseCaptured && g_WindowFocused && !g_RelativeMouseActive &&
        !TouchLayerEnabledUnlocked())
        ApplyMouseCaptureLocked();
    pthread_mutex_unlock(&g_InputMutex);
}

COMPAT_ALIGNED_STACK void CompatGetKeyboardState(uint8_t* out)
{
    if (!out)
        return;
    CompatPumpSdlInput();
    pthread_mutex_lock(&g_InputMutex);
    std::memcpy(out, g_KeyboardState, sizeof(g_KeyboardState));
    pthread_mutex_unlock(&g_InputMutex);
}

COMPAT_ALIGNED_STACK void CompatGetMouseState(int32_t* deltaX, int32_t* deltaY,
                                              int32_t* deltaZ,
                                              uint8_t* buttons4)
{
    CompatPumpSdlInput();
    pthread_mutex_lock(&g_InputMutex);
    if (deltaX)
        *deltaX = g_MouseDeltaX;
    if (deltaY)
        *deltaY = g_MouseDeltaY;
    if (deltaZ)
        *deltaZ = g_MouseDeltaZ;
    if (buttons4)
        std::memcpy(buttons4, g_MouseButtons, 4);
    g_MouseDeltaX = 0;
    g_MouseDeltaY = 0;
    g_MouseDeltaZ = 0;
    pthread_mutex_unlock(&g_InputMutex);
}

COMPAT_ALIGNED_STACK uint32_t CompatDrainKeyboardEvents(CompatInputEvent* out,
                                                         uint32_t maxCount)
{
    if (!out || !maxCount)
        return 0;
    CompatPumpSdlInput();
    pthread_mutex_lock(&g_InputMutex);
    uint32_t count = 0;
    while (count < maxCount && !g_KeyboardEvents.empty())
    {
        out[count++] = g_KeyboardEvents.front();
        g_KeyboardEvents.pop_front();
    }
    pthread_mutex_unlock(&g_InputMutex);
    return count;
}

COMPAT_ALIGNED_STACK uint32_t CompatDrainMouseEvents(CompatInputEvent* out,
                                                      uint32_t maxCount)
{
    if (!out || !maxCount)
        return 0;
    CompatPumpSdlInput();
    pthread_mutex_lock(&g_InputMutex);
    uint32_t count = 0;
    while (count < maxCount && !g_MouseEvents.empty())
    {
        out[count++] = g_MouseEvents.front();
        g_MouseEvents.pop_front();
    }
    pthread_mutex_unlock(&g_InputMutex);
    return count;
}

COMPAT_ALIGNED_STACK bool CompatGetSdlCursorPosition(int32_t* x, int32_t* y)
{
    [[maybe_unused]] CompatHostFsScope hostFs;
    pthread_mutex_lock(&g_InputMutex);
    const bool touchCursor =
        g_TouchCursorValid && TouchLayerEnabledUnlocked();
    const int32_t touchX = g_TouchCursorX;
    const int32_t touchY = g_TouchCursorY;
    pthread_mutex_unlock(&g_InputMutex);
    if (touchCursor)
    {
        // Touch drives the game cursor directly in client (render)
        // coordinates; the Win32 shims treat it as window-relative.
        if (x)
            *x = touchX;
        if (y)
            *y = touchY;
        return true;
    }
    if (!(SDL_WasInit(SDL_INIT_VIDEO) & SDL_INIT_VIDEO))
        return false;
    int mouseX = 0;
    int mouseY = 0;
    SDL_GetGlobalMouseState(&mouseX, &mouseY);
    if (x)
        *x = mouseX;
    if (y)
        *y = mouseY;
    return true;
}

COMPAT_ALIGNED_STACK bool CompatTouchEnabled()
{
    pthread_mutex_lock(&g_InputMutex);
    const bool enabled = TouchLayerEnabledUnlocked();
    pthread_mutex_unlock(&g_InputMutex);
    return enabled;
}

COMPAT_ALIGNED_STACK void CompatTouchSetEnabled(const bool enabled)
{
    pthread_mutex_lock(&g_InputMutex);
    g_TouchExplicitSet = true;
    g_TouchExplicitEnabled = enabled;
    if (!enabled)
        ReleaseAllTouchLocked(0);
    pthread_mutex_unlock(&g_InputMutex);
}

COMPAT_ALIGNED_STACK void CompatTouchPrepareSdlHints()
{
    // Always trap the hardware Back button so it arrives as
    // SDL_SCANCODE_AC_BACK (mapped to DIK Escape) instead of finishing the
    // activity, even when the touch layer itself is disabled.
    SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
    if (!CompatTouchEnabled())
        return;
    // Touch is handled directly from SDL_FINGER* events, so disable SDL's
    // synthetic mouse events from touches (they would double the input).
    SDL_SetHintWithPriority(SDL_HINT_TOUCH_MOUSE_EVENTS, "0",
                            SDL_HINT_OVERRIDE);
}

COMPAT_ALIGNED_STACK bool CompatTouchOverlayState(
    compat_touch::OverlayState* out)
{
    if (!out)
        return false;
    pthread_mutex_lock(&g_InputMutex);
    std::memset(out, 0, sizeof(*out));
    if (!TouchLayerEnabledUnlocked())
    {
        pthread_mutex_unlock(&g_InputMutex);
        return false;
    }
    for (int i = 0; i < compat_touch::kButtonCount; ++i)
        out->active[i] = g_TouchButtonHeld[i];
    out->stickActive = g_TouchStickActive;
    out->stickX = g_TouchStickX;
    out->stickY = g_TouchStickY;
    pthread_mutex_unlock(&g_InputMutex);
    return true;
}

COMPAT_ALIGNED_STACK bool CompatTouchGetCursor(int32_t* x, int32_t* y)
{
    pthread_mutex_lock(&g_InputMutex);
    const bool valid = g_TouchCursorValid && TouchLayerEnabledUnlocked();
    const int32_t cx = g_TouchCursorX;
    const int32_t cy = g_TouchCursorY;
    pthread_mutex_unlock(&g_InputMutex);
    if (!valid)
        return false;
    if (x)
        *x = cx;
    if (y)
        *y = cy;
    return true;
}

COMPAT_ALIGNED_STACK void CompatTouchSetSurfaceSize(const uint32_t width,
                                                    const uint32_t height)
{
    pthread_mutex_lock(&g_InputMutex);
    if (width == g_TouchSurfaceWidth && height == g_TouchSurfaceHeight)
    {
        pthread_mutex_unlock(&g_InputMutex);
        return;
    }
    g_TouchSurfaceWidth = width;
    g_TouchSurfaceHeight = height;
    // Finger coordinates are normalized; re-derive nothing here and clear
    // cursor validity so stale pixel coordinates are not reused.
    g_TouchCursorValid = false;
    pthread_mutex_unlock(&g_InputMutex);
}

COMPAT_ALIGNED_STACK void CompatSetMouseCapture(const bool captured)
{
    [[maybe_unused]] CompatHostFsScope hostFs;
    pthread_mutex_lock(&g_InputMutex);
    g_MouseCaptured = captured;
    if (!(SDL_WasInit(SDL_INIT_VIDEO) & SDL_INIT_VIDEO))
    {
        pthread_mutex_unlock(&g_InputMutex);
        return;
    }
    if (captured)
    {
        if (!TouchLayerEnabledUnlocked())
            ApplyMouseCaptureLocked();
    }
    else
    {
        if (g_RelativeMouseActive || SDL_GetRelativeMouseMode())
            SDL_SetRelativeMouseMode(SDL_FALSE);
        g_RelativeMouseActive = false;
        SDL_ShowCursor(SDL_ENABLE);
    }
    pthread_mutex_unlock(&g_InputMutex);
}

COMPAT_ALIGNED_STACK bool CompatGetMouseCapture()
{
    pthread_mutex_lock(&g_InputMutex);
    const bool captured = g_MouseCaptured;
    pthread_mutex_unlock(&g_InputMutex);
    return captured;
}
