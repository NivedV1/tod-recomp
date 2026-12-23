#include "sdl_input.h"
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

    // Caller must hold g_InputMutex.
    void ApplyMouseCaptureLocked()
    {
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
            g_KeyboardState[dik] = down ? 0x80u : 0x00u;
            PushEvent(g_KeyboardEvents, dik, down ? 0x80 : 0x00,
                      event.key.timestamp);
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
            const int index = MouseButtonIndex(event.button.button);
            if (index < 0)
                break;
            const bool down = event.type == SDL_MOUSEBUTTONDOWN;
            if (index < 8)
                g_MouseButtons[index] = down ? 0x80u : 0x00u;
            // Data-format button objects start at offset 12 in c_dfDIMouse.
            PushEvent(g_MouseEvents, static_cast<uint32_t>(12 + index),
                      down ? 0x80 : 0x00, event.button.timestamp);
            if (CompatInputTraceEnabled())
            {
                std::fprintf(stderr, "input: mouse button %d %s\n", index,
                             down ? "down" : "up");
                std::fflush(stderr);
            }
            break;
        }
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
    if (!(SDL_WasInit(SDL_INIT_VIDEO) & SDL_INIT_VIDEO))
        return;
    pthread_mutex_lock(&g_InputMutex);
    SDL_Event event;
    while (SDL_PollEvent(&event))
        ProcessSdlEvent(event);
    if (g_MouseCaptured && g_WindowFocused && !g_RelativeMouseActive)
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

COMPAT_ALIGNED_STACK bool CompatIsKeyDown(const uint8_t dik)
{
    CompatPumpSdlInput();
    pthread_mutex_lock(&g_InputMutex);
    const bool down = g_KeyboardState[dik & 0xFFu] != 0;
    pthread_mutex_unlock(&g_InputMutex);
    return down;
}

COMPAT_ALIGNED_STACK bool CompatIsMouseButtonDown(const uint8_t buttonIndex)
{
    CompatPumpSdlInput();
    pthread_mutex_lock(&g_InputMutex);
    const bool down = buttonIndex < 8 &&
                       g_MouseButtons[buttonIndex & 7u] != 0;
    pthread_mutex_unlock(&g_InputMutex);
    return down;
}

COMPAT_ALIGNED_STACK void CompatInjectMouseButton(const uint8_t buttonIndex,
                                                   const bool down)
{
    if (buttonIndex >= 8)
        return;
    pthread_mutex_lock(&g_InputMutex);
    g_MouseButtons[buttonIndex] = down ? 0x80u : 0x00u;
    PushEvent(g_MouseEvents, static_cast<uint32_t>(12 + buttonIndex),
              down ? 0x80 : 0x00, SDL_GetTicks());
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

COMPAT_ALIGNED_STACK void CompatSetMouseCapture(const bool captured)
{
    pthread_mutex_lock(&g_InputMutex);
    g_MouseCaptured = captured;
    if (!(SDL_WasInit(SDL_INIT_VIDEO) & SDL_INIT_VIDEO))
    {
        pthread_mutex_unlock(&g_InputMutex);
        return;
    }
    if (captured)
    {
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
