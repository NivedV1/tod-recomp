// SDL2 implementation of the DirectInput mouse wrapper.
#include "InputMouse.h"
#include <SDL2/SDL.h>
#include <cstring>

Input::Mouse* g_InputMouse = nullptr;
const char* g_MouseButtons[] = { "LEFT", "RIGHT", "MIDDLE", "X1", "X2", "WHEEL_UP", "WHEEL_DOWN" };

Input::Mouse::Mouse()
    : m_Position_Z(0), m_FullscreenMousePosition{0, 0}, m_WindowedMousePosition{0, 0},
      m_Position_X(0), m_Position_Y(0), m_WindowsCaptured(0), m_ShouldBeProcessed(false),
      m_DirectInputInterface(nullptr), m_DirectInputDevice(nullptr),
      m_Acquired(false), m_Buffer(nullptr), m_BufferSize(0)
{
    std::memset(m_MouseButtons, 0, sizeof(m_MouseButtons));
    g_InputMouse = this;
}

Input::Mouse::~Mouse()
{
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
}

void Input::Mouse::Process()
{
    int x = 0, y = 0;
    Uint32 buttons = SDL_GetMouseState(&x, &y);
    m_Position_X = x;
    m_Position_Y = y;
    m_WindowedMousePosition = { x, y };
    m_FullscreenMousePosition = { x, y };
    m_MouseButtons[0] = (buttons & SDL_BUTTON(SDL_BUTTON_LEFT)) ? 0x80 : 0;
    m_MouseButtons[1] = (buttons & SDL_BUTTON(SDL_BUTTON_RIGHT)) ? 0x80 : 0;
    m_MouseButtons[2] = (buttons & SDL_BUTTON(SDL_BUTTON_MIDDLE)) ? 0x80 : 0;
}

const char* Input::Mouse::MouseButtonToStr(unsigned int button)
{
    if (button < 7)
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
