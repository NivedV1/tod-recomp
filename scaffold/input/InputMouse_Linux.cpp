// SDL2 implementation of the DirectInput mouse wrapper.
#include "InputMouse.h"
#include <SDL2/SDL.h>
#include <atomic>
#include <cstdlib>
#include <cstring>

Input::Mouse* g_InputMouse = nullptr;
//  Native table @43B440 (strings present in TODO.exe): Control::SetKeyStr
//  matches the database "keystr" values against these, so any other spelling
//  leaves the binding at ControlType NONE and the control can never fire.
const char* g_MouseButtons[] = {
    "MOUSE_BUTTON_0", "MOUSE_BUTTON_1", "MOUSE_BUTTON_2", "MOUSE_BUTTON_3",
    "MOUSE_BUTTON_4", "MOUSE_BUTTON_5", "MOUSE_BUTTON_6", "MOUSE_BUTTON_7",
    "MOUSE_BUTTON_WHEEL_UP", "MOUSE_BUTTON_WHEEL_DOWN"
};

namespace
{
    std::atomic<int> wheelDeltaThisFrame{0};

    //  Previous frame's button state, used to derive the release edge. SDL
    //  reports only the current state; the native device delivers per-button
    //  events that the original Process turns into an edge bit.
    unsigned char prevMouseButtons[INPUT_MOUSE_MAX_BUTTONS];

    int SDLCALL CaptureMouseWheel(void* userdata, SDL_Event* event)
    {
        if (userdata != g_InputMouse || !event || event->type != SDL_MOUSEWHEEL)
            return 1;
        const int delta = event->wheel.direction == SDL_MOUSEWHEEL_FLIPPED
                              ? -event->wheel.y
                              : event->wheel.y;
        wheelDeltaThisFrame.fetch_add(delta, std::memory_order_relaxed);
        return 1;
    }
}

Input::Mouse::Mouse()
    : m_Position_Z(0), m_FullscreenMousePosition{0, 0}, m_WindowedMousePosition{0, 0},
      m_Position_X(0), m_Position_Y(0), m_WindowsCaptured(0), m_ShouldBeProcessed(true),
      m_DirectInputInterface(nullptr), m_DirectInputDevice(nullptr),
      m_Acquired(false), m_Buffer(nullptr), m_BufferSize(0)
{
    std::memset(m_MouseButtons, 0, sizeof(m_MouseButtons));
    g_InputMouse = this;
    SDL_AddEventWatch(CaptureMouseWheel, this);
}

Input::Mouse::~Mouse()
{
    SDL_DelEventWatch(CaptureMouseWheel, this);
    if (g_InputMouse == this)
        g_InputMouse = nullptr;
}

void Input::Mouse::_Acquire() { m_Acquired = true; }

void Input::Mouse::UnacquireAndReset()
{
    m_Acquired = false;
    ResetButtonsState();
    std::memset(prevMouseButtons, 0, sizeof(prevMouseButtons));
}

void Input::Mouse::SetWindowCapture(HWND window)
{
    m_WindowsCaptured = window ? 1 : 0;
}

void Input::Mouse::ReleaseWindowCapture()
{
    m_WindowsCaptured = 0;
}

void Input::Mouse::ResetButtonsState()
{
    std::memset(m_MouseButtons, 0, sizeof(m_MouseButtons));
    m_Position_Z = 0;
}

void Input::Mouse::Process()
{
    int x = 0, y = 0;
    Uint32 buttons = SDL_GetMouseState(&x, &y);
#ifdef PLATFORM_LINUX
    //  Headless diagnostic injection (mirrors the keyboard injector in
    //  Scene.cpp): TOD_INJECT_MOUSE_X/Y pin the position;
    //  TOD_INJECT_MOUSE_SWEEP=1 sweeps an 8x6 grid (dwell 120 frames per
    //  cell) so sprite mouse-enter fires without a display/mouse.
    {
        static const char* injX = std::getenv("TOD_INJECT_MOUSE_X");
        static const char* injY = std::getenv("TOD_INJECT_MOUSE_Y");
        static const bool sweep = std::getenv("TOD_INJECT_MOUSE_SWEEP") != nullptr;
        static unsigned long sweepFrame = 0;
        if (sweep)
        {
            const unsigned long idx = (sweepFrame++ / 120) % 48;
            x = 50 + (int)(idx % 8) * 100;
            y = 50 + (int)(idx / 8) * 100;
        }
        else
        {
            if (injX) x = std::atoi(injX);
            if (injY) y = std::atoi(injY);
        }
        //  Button pulse: env value = start frame (Process calls ≈ frames);
        //  pressed for 3000 frames so press edges land after polls start.
        static unsigned long btnFrame = 0;
        btnFrame++;
        if (const char* btnStart = std::getenv("TOD_INJECT_MOUSE_BUTTON"))
        {
            const unsigned long start = (unsigned long)std::atoi(btnStart);
            //  TOD_INJECT_MOUSE_PULSE=<period>: emit a 3-frame press edge
            //  every period instead of one long hold, so edge-triggered
            //  menu clicks fire once per sweep cell.
            static const char* pulse = std::getenv("TOD_INJECT_MOUSE_PULSE");
            const bool pressed = pulse
                ? (btnFrame >= start && (btnFrame % (unsigned long)std::atoi(pulse)) < 3)
                : (btnFrame >= start && btnFrame < start + 3000);
            if (pressed)
                buttons |= SDL_BUTTON(SDL_BUTTON_LEFT);
        }
    }
#endif
    m_Position_X = x;
    m_Position_Y = y;
    m_WindowedMousePosition = { x, y };
    m_FullscreenMousePosition = { x, y };
    //  Native Process (@43B670) turns the device's button events into bit 0
    //  (held), bit 1 (press edge) and bit 2 (release edge); Control::
    //  GetStateInfo and ControlSetup::GetKeyPressedString_Impl read exactly
    //  those bits. SDL only exposes the current state, so the edges are
    //  derived against the previous frame.
    const Uint32 sdlButtons[5] = {
        SDL_BUTTON(SDL_BUTTON_LEFT), SDL_BUTTON(SDL_BUTTON_RIGHT),
        SDL_BUTTON(SDL_BUTTON_MIDDLE), SDL_BUTTON(SDL_BUTTON_X1),
        SDL_BUTTON(SDL_BUTTON_X2)
    };
    for (int i = 0; i < 5; i++)
    {
        const bool down = (buttons & sdlButtons[i]) != 0;
        const bool wasDown = prevMouseButtons[i] != 0;
        unsigned int state = down ? 1u : 0u;
        if (down && !wasDown)
            state |= 2u;
        else if (!down && wasDown)
            state |= 4u;
        m_MouseButtons[i] = state;
        prevMouseButtons[i] = down ? 1 : 0;
    }
    const int wheelDelta = wheelDeltaThisFrame.exchange(0, std::memory_order_relaxed);
    m_Position_Z = wheelDelta;
    //  Wheel steps arrive as one-shot events: the native code sets both the
    //  press and release bit for that single frame (@InputMouse.cpp:243).
    m_MouseButtons[MOUSE_BUTTON_WHEEL_UP] = wheelDelta > 0 ? 6 : 0;
    m_MouseButtons[MOUSE_BUTTON_WHEEL_DOWN] = wheelDelta < 0 ? 6 : 0;
}

const char* Input::Mouse::MouseButtonToStr(unsigned int button)
{
    if (button < 10)
        return g_MouseButtons[button];
    return "MOUSE_UNKNOWN";
}

const char* Input::Mouse::MousePositionTostr(unsigned int axis)
{
    if (axis == 0) return "MOUSE_POSITION_X";
    if (axis == 1) return "MOUSE_POSITION_Y";
    return nullptr;
}
