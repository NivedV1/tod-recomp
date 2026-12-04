#include "InputGamepad_Linux.h"

#include <cstring>

InputGamepad_Linux::InputGamepad_Linux()
    : m_Controller(nullptr), m_Buttons{}, m_Axes{}
{
}

InputGamepad_Linux::~InputGamepad_Linux()
{
    Close();
}

bool InputGamepad_Linux::Open(int index)
{
    Close();
    if (index < 0 || index >= SDL_NumJoysticks())
        return false;
    if (!SDL_IsGameController(index))
        return false;
    m_Controller = SDL_GameControllerOpen(index);
    return m_Controller != nullptr;
}

void InputGamepad_Linux::Close()
{
    if (m_Controller)
    {
        SDL_GameControllerClose(m_Controller);
        m_Controller = nullptr;
    }
    std::memset(m_Buttons, 0, sizeof(m_Buttons));
    std::memset(m_Axes, 0, sizeof(m_Axes));
}

void InputGamepad_Linux::Process()
{
    if (!m_Controller)
        return;

    SDL_GameControllerUpdate();
    for (int i = 0; i < 16; ++i)
    {
        const SDL_GameControllerButton button =
            static_cast<SDL_GameControllerButton>(SDL_CONTROLLER_BUTTON_A + i);
        m_Buttons[i] = SDL_GameControllerGetButton(m_Controller, button) != 0;
    }
    const SDL_GameControllerAxis axes[4] = {
        SDL_CONTROLLER_AXIS_LEFTX, SDL_CONTROLLER_AXIS_LEFTY,
        SDL_CONTROLLER_AXIS_RIGHTX, SDL_CONTROLLER_AXIS_RIGHTY,
    };
    for (int i = 0; i < 4; ++i)
    {
        const Sint16 value = SDL_GameControllerGetAxis(m_Controller, axes[i]);
        m_Axes[i] = value < 0 ? static_cast<float>(value) / 32768.0f
                              : static_cast<float>(value) / 32767.0f;
    }
}

bool InputGamepad_Linux::IsButtonDown(int button) const
{
    return button >= 0 && button < 16 && m_Buttons[button];
}

float InputGamepad_Linux::Axis(int axis) const
{
    return axis >= 0 && axis < 4 ? m_Axes[axis] : 0.0f;
}

const char* InputGamepad_Linux::Name() const
{
    return m_Controller ? SDL_GameControllerName(m_Controller) : nullptr;
}

int InputGamepad_Linux::ConnectedCount()
{
    return SDL_NumJoysticks();
}
