// SDL2 implementation of the DirectInput mouse wrapper.
#include "InputMouse.h"
#include <SDL2/SDL.h>
#include <atomic>
#include <cstring>

Input::Mouse* g_InputMouse = nullptr;
const char* g_MouseButtons[] = {
    "LEFT", "RIGHT", "MIDDLE", "X1", "X2", "MOUSE_5", "MOUSE_6", "MOUSE_7",
    "WHEEL_UP", "WHEEL_DOWN"
};

namespace
{
    std::atomic<int> wheelDeltaThisFrame{0};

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
      m_Position_X(0), m_Position_Y(0), m_WindowsCaptured(0), m_ShouldBeProcessed(false),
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
            if (btnFrame >= start && btnFrame < start + 3000)
                buttons |= SDL_BUTTON(SDL_BUTTON_LEFT);
        }
    }
#endif
    m_Position_X = x;
    m_Position_Y = y;
    m_WindowedMousePosition = { x, y };
    m_FullscreenMousePosition = { x, y };
    m_MouseButtons[0] = (buttons & SDL_BUTTON(SDL_BUTTON_LEFT)) ? 0x80 : 0;
    m_MouseButtons[1] = (buttons & SDL_BUTTON(SDL_BUTTON_RIGHT)) ? 0x80 : 0;
    m_MouseButtons[2] = (buttons & SDL_BUTTON(SDL_BUTTON_MIDDLE)) ? 0x80 : 0;
    m_MouseButtons[3] = (buttons & SDL_BUTTON(SDL_BUTTON_X1)) ? 0x80 : 0;
    m_MouseButtons[4] = (buttons & SDL_BUTTON(SDL_BUTTON_X2)) ? 0x80 : 0;
    const int wheelDelta = wheelDeltaThisFrame.exchange(0, std::memory_order_relaxed);
    m_Position_Z = wheelDelta;
    m_MouseButtons[8] = wheelDelta > 0 ? 0x80 : 0;
    m_MouseButtons[9] = wheelDelta < 0 ? 0x80 : 0;
}

const char* Input::Mouse::MouseButtonToStr(unsigned int button)
{
    if (button < 10)
        return g_MouseButtons[button];
    return "MOUSE_UNKNOWN";
}

const char* Input::Mouse::MousePositionTostr(unsigned int axis)
{
    if (axis == 0) return "X";
    if (axis == 1) return "Y";
    if (axis == 2) return "Z";
    return "AXIS_UNKNOWN";
}
