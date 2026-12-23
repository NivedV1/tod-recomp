#include "sdl_input.h"

#include <SDL.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace
{
    int failures = 0;

    void check(const bool ok, const char* const what)
    {
        std::printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
        if (!ok)
            ++failures;
    }

    void PushMotion(const int32_t dx, const int32_t dy)
    {
        SDL_Event event;
        std::memset(&event, 0, sizeof(event));
        event.type = SDL_MOUSEMOTION;
        event.motion.xrel = dx;
        event.motion.yrel = dy;
        SDL_PushEvent(&event);
    }
}

int main()
{
    setenv("SDL_VIDEODRIVER", "dummy", 1);
    setenv("SDL_AUDIODRIVER", "dummy", 1);
    if (SDL_Init(SDL_INIT_VIDEO) != 0)
    {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Window* const window = SDL_CreateWindow(
        "input_tests", 0, 0, 320, 200, SDL_WINDOW_HIDDEN);
    check(window != nullptr, "SDL dummy window created");

    // ----- Relative mouse capture ----------------------------------------
    CompatSetMouseCapture(true);
    check(CompatGetMouseCapture(), "capture request is remembered");
    CompatPumpSdlInput();
    check(SDL_GetRelativeMouseMode() == SDL_TRUE,
          "capture enables SDL relative mouse mode");
    check(CompatGetMouseCapture(), "capture remains requested after pump");

    // Losing focus releases the mouse; regaining it restores relative mode.
    {
        SDL_Event event;
        std::memset(&event, 0, sizeof(event));
        event.type = SDL_WINDOWEVENT;
        event.window.event = SDL_WINDOWEVENT_FOCUS_LOST;
        SDL_PushEvent(&event);
        CompatPumpSdlInput();
        check(SDL_GetRelativeMouseMode() == SDL_FALSE,
              "focus loss releases relative mouse mode");
        check(CompatGetMouseCapture(),
              "focus loss keeps the capture request");
        event.window.event = SDL_WINDOWEVENT_FOCUS_GAINED;
        SDL_PushEvent(&event);
        CompatPumpSdlInput();
        check(SDL_GetRelativeMouseMode() == SDL_TRUE,
              "focus gain restores relative mouse mode");
    }

    CompatSetMouseCapture(false);
    CompatPumpSdlInput();
    check(!CompatGetMouseCapture(), "capture can be released");
    check(SDL_GetRelativeMouseMode() == SDL_FALSE,
          "release disables SDL relative mouse mode");

    // ----- Mouse deltas accumulate without clamping ----------------------
    {
        for (int i = 0; i < 100; ++i)
            PushMotion(100, -50);
        CompatPumpSdlInput();
        int32_t dx = 0, dy = 0, dz = 0;
        uint8_t buttons[4] = {};
        CompatGetMouseState(&dx, &dy, &dz, buttons);
        check(dx == 10000 && dy == -5000 && dz == 0,
              "large accumulated mouse deltas are preserved");
        CompatGetMouseState(&dx, &dy, &dz, buttons);
        check(dx == 0 && dy == 0 && dz == 0,
              "mouse deltas are reset after being read");
    }

    // ----- Mouse buttons and buffered events -----------------------------
    {
        SDL_Event event;
        std::memset(&event, 0, sizeof(event));
        event.type = SDL_MOUSEBUTTONDOWN;
        event.button.button = SDL_BUTTON_LEFT;
        event.button.timestamp = 7;
        SDL_PushEvent(&event);
        CompatPumpSdlInput();
        int32_t dx = 0, dy = 0, dz = 0;
        uint8_t buttons[4] = {};
        CompatGetMouseState(&dx, &dy, &dz, buttons);
        check(buttons[0] == 0x80, "left mouse button is reported as held");

        CompatInputEvent events[4] = {};
        const uint32_t count = CompatDrainMouseEvents(events, 4);
        check(count == 1 && events[0].offset == 12 &&
                  events[0].data == 0x80,
              "mouse button event is queued at DIMOUSESTATE button offset");

        std::memset(&event, 0, sizeof(event));
        event.type = SDL_MOUSEBUTTONUP;
        event.button.button = SDL_BUTTON_LEFT;
        SDL_PushEvent(&event);
        CompatPumpSdlInput();
        CompatGetMouseState(&dx, &dy, &dz, buttons);
        check(buttons[0] == 0, "left mouse button release clears state");
        CompatDrainMouseEvents(events, 4);

        std::memset(&event, 0, sizeof(event));
        event.type = SDL_MOUSEWHEEL;
        event.wheel.y = 1;
        SDL_PushEvent(&event);
        CompatPumpSdlInput();
        CompatGetMouseState(&dx, &dy, &dz, buttons);
        check(dz == 120, "mouse wheel up produces +120");
        const uint32_t wheelCount = CompatDrainMouseEvents(events, 4);
        check(wheelCount == 1 && events[0].offset == 8 &&
                  events[0].data == 120,
              "mouse wheel event is queued at the Z axis offset");
    }

    // ----- Keyboard state and events -------------------------------------
    {
        SDL_Event event;
        std::memset(&event, 0, sizeof(event));
        event.type = SDL_KEYDOWN;
        event.key.keysym.scancode = SDL_SCANCODE_W;
        SDL_PushEvent(&event);
        CompatPumpSdlInput();
        uint8_t keyState[256] = {};
        CompatGetKeyboardState(keyState);
        check(keyState[0x11] == 0x80,
              "W key is reported as DIK_W (0x11) held");
        check(CompatIsKeyDown(0x11),
              "non-destructive key query reports W held");

        CompatInputEvent events[4] = {};
        const uint32_t count = CompatDrainKeyboardEvents(events, 4);
        check(count == 1 && events[0].offset == 0x11 &&
                  events[0].data == 0x80,
              "W key down is queued as a DirectInput event");

        std::memset(&event, 0, sizeof(event));
        event.type = SDL_KEYUP;
        event.key.keysym.scancode = SDL_SCANCODE_W;
        SDL_PushEvent(&event);
        CompatPumpSdlInput();
        CompatGetKeyboardState(keyState);
        check(keyState[0x11] == 0,
              "W key release clears the DirectInput state");
        check(!CompatIsKeyDown(0x11),
              "non-destructive key query reports W released");
        CompatDrainKeyboardEvents(events, 4);
        check(CompatDrainKeyboardEvents(events, 4) == 0,
              "keyboard event queue drains");
    }

    // ----- Synthetic mouse injection --------------------------------------
    {
        CompatDrainMouseEvents(nullptr, 0);
        CompatInjectMouseButton(0, true);
        check(CompatIsMouseButtonDown(0),
              "injected left mouse button is reported as held");
        CompatInputEvent events[4] = {};
        uint32_t count = CompatDrainMouseEvents(events, 4);
        check(count == 1 && events[0].offset == 12 && events[0].data == 0x80,
              "injected left mouse down is queued as a DirectInput event");

        CompatInjectMouseButton(0, false);
        check(!CompatIsMouseButtonDown(0),
              "injected left mouse release clears the state");
        count = CompatDrainMouseEvents(events, 4);
        check(count == 1 && events[0].offset == 12 && events[0].data == 0,
              "injected left mouse up is queued as a DirectInput event");

        CompatInjectMouseButton(2, true);
        check(CompatIsMouseButtonDown(2),
              "injected middle mouse button is reported as held");
        CompatDrainMouseEvents(events, 4);
        CompatInjectMouseButton(2, false);
        CompatDrainMouseEvents(events, 4);
    }

    if (window)
        SDL_DestroyWindow(window);
    SDL_Quit();
    if (failures == 0)
        std::printf("all input tests passed\n");
    else
        std::printf("%d input test(s) failed\n", failures);
    return failures == 0 ? 0 : 1;
}
