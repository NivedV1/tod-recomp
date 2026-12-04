// SDL2 implementation of the DirectInput keyboard wrapper.
#include "InputKeyboard.h"
#include <SDL2/SDL.h>
#include <cstring>

Input::Keyboard* g_InputKeyboard = nullptr;

const char* Input::Keyboard::KeyboardButtons[] = {
    "KEY_0", "KEY_1", "KEY_2", "KEY_3", "KEY_4", "KEY_5", "KEY_6", "KEY_7",
    "KEY_8", "KEY_9", "KEY_A", "KEY_B", "KEY_C", "KEY_D", "KEY_E", "KEY_F",
};

Input::Keyboard::Keyboard()
    : m_Acquired(false), m_DirectInputDeviceInterface(nullptr),
      m_DirectInputDevice(nullptr), m_DataBuffer(nullptr), m_DataBufferSize(0)
{
    std::memset(m_ButtonStates, 0, sizeof(m_ButtonStates));
    std::memset(m_ButtonStates_1, 0, sizeof(m_ButtonStates_1));
    g_InputKeyboard = this;
}

Input::Keyboard::~Keyboard()
{
    if (g_InputKeyboard == this)
        g_InputKeyboard = nullptr;
}

void Input::Keyboard::Process()
{
    const Uint8* keys = SDL_GetKeyboardState(nullptr);
    if (!keys)
        return;
    for (unsigned int i = 0; i < 256; ++i)
        m_ButtonStates[i] = keys[i] ? 0x80 : 0;
}

void Input::Keyboard::Reset()
{
    ResetKeyboardButtons();
}

void Input::Keyboard::ResetKeyboardButtons()
{
    std::memset(m_ButtonStates, 0, sizeof(m_ButtonStates));
    std::memset(m_ButtonStates_1, 0, sizeof(m_ButtonStates_1));
}

void Input::Keyboard::UnacquireAndResetKeyboard()
{
    m_Acquired = false;
    ResetKeyboardButtons();
}

const char* Input::Keyboard::KeyboardButtonToStr(int keyCode)
{
    if (keyCode >= 0 && keyCode < 16)
        return KeyboardButtons[keyCode];
    return "KEY_UNKNOWN";
}
