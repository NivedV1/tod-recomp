// SDL2 implementation of the original Input::Gamepad class. The DirectInput
// device fields are unused on Linux; controller state comes from the SDL
// game-controller API through InputGamepad_Linux.
#include "InputGameController.h"
#include "InputGamepad_Linux.h"

#include <cstring>

namespace
{
    InputGamepad_Linux g_LinuxGamepads[INPUT_GAMEPAD_MAX_GAMEPADS];
    bool g_LinuxGamepadOpen[INPUT_GAMEPAD_MAX_GAMEPADS] = {};

    int IndexOf(const Input::Gamepad* gamepad)
    {
        for (int i = 0; i < INPUT_GAMEPAD_MAX_GAMEPADS; ++i)
        {
            if (g_InputGamepad[i] == gamepad)
                return i;
        }
        return -1;
    }
}

Input::Gamepad* g_InputGamepad[INPUT_GAMEPAD_MAX_GAMEPADS] = {};

const char* g_GamepadButtons[INPUT_GAMEPAD_MAX_BUTTONS] = {
    "A", "B", "X", "Y",
    "LB", "RB", "Back", "Start",
    "LeftThumb", "RightThumb", "DPadUp", "DPadDown",
    "DPadLeft", "DPadRight", "Guide", "Unknown",
};

namespace Input
{
    unsigned int Gamepad::ControllersCreated = 0;
    LPDIENUMDEVICESCALLBACK Gamepad::EnumCallback = nullptr;
    int Gamepad::DirectInputGamepadsFound = -1;
    Gamepad** Gamepad::GamepadsArray = nullptr;
    LPDIRECTINPUT8 Gamepad::DirectInput8Interface = nullptr;
    unsigned int Gamepad::GamepadNormalButtons[] = { 8, 9, 10, 11 };
    unsigned int Gamepad::SmartJoyButtons[] = { 9, 10, 11, 8 };

    Gamepad::Gamepad(int controllerIndex, int unk1)
    {
        MESSAGE_CLASS_CREATED(Gamepad);

        field_B4 = unk1;
        m_ForceFeedbackAvailable = false;
        m_IsVibrating = false;
        field_E1 = NULL;
        m_DirectInputEffect = nullptr;
        field_D4 = NULL;
        m_VibrationForceDefault = 0.0f;
        m_VibrationForce = 0.0f;
        m_DirectInputDevice = nullptr;
        m_SmartJoyGamepad = 0;
        field_CD = NULL;
        field_CE[0] = field_CE[1] = NULL;
        field_E2 = field_E3 = NULL;
        std::memset(m_ButtonsStates, 0, sizeof(m_ButtonsStates));
        m_AxisPosition = Vector4f(0.0f, 0.0f, 0.0f, 0.0f);
        m_AxisRotation = Orientation(0.0f, 0.0f, 0.0f, 0.0f);

        if (controllerIndex >= 0 && controllerIndex < INPUT_GAMEPAD_MAX_GAMEPADS)
        {
            g_InputGamepad[controllerIndex] = this;
            if (!g_LinuxGamepadOpen[controllerIndex])
                g_LinuxGamepadOpen[controllerIndex] = g_LinuxGamepads[controllerIndex].Open(controllerIndex);
            if (g_LinuxGamepadOpen[controllerIndex])
                m_DirectInputDevice = reinterpret_cast<IDirectInputDevice8*>(&g_LinuxGamepads[controllerIndex]);
        }

        ++ControllersCreated;
    }

    Gamepad::~Gamepad()
    {
        MESSAGE_CLASS_DESTROYED(Gamepad);

        const int index = IndexOf(this);
        if (index >= 0)
        {
            g_InputGamepad[index] = nullptr;
            if (g_LinuxGamepadOpen[index])
            {
                g_LinuxGamepads[index].Close();
                g_LinuxGamepadOpen[index] = false;
            }
        }

        if (ControllersCreated)
            --ControllersCreated;
    }

    Gamepad* Gamepad::GetGameControllerByIndex(signed int controllerIndex)
    {
        if (controllerIndex < 0 || controllerIndex >= INPUT_GAMEPAD_MAX_GAMEPADS)
            return nullptr;
        return g_InputGamepad[controllerIndex];
    }

    const char* Gamepad::GamepadButtonToString(int buttonNumber)
    {
        if (buttonNumber >= 0 && buttonNumber < INPUT_GAMEPAD_MAX_BUTTONS)
            return g_GamepadButtons[buttonNumber];
        return "Unknown";
    }

    void Gamepad::_Acquire()
    {
        const int index = IndexOf(this);
        if (index >= 0 && g_LinuxGamepadOpen[index])
            m_DirectInputDevice = reinterpret_cast<IDirectInputDevice8*>(&g_LinuxGamepads[index]);
    }

    void Gamepad::_Unacquire()
    {
        m_DirectInputDevice = nullptr;
    }

    Vector4f* Gamepad::GetAxisPosition(Vector4f* outPos, int axisNumber) const
    {
        if (!m_DirectInputDevice)
        {
            outPos->x = outPos->y = outPos->z = outPos->a = 0.0f;
            return outPos;
        }

        if (axisNumber == 1)
        {
            outPos->x = m_AxisPosition.z;
            outPos->y = m_AxisRotation.z;
        }
        else
        {
            outPos->x = m_AxisPosition.x;
            outPos->y = m_AxisPosition.y;
        }

        outPos->z = 0.0f;
        outPos->a = 0.0f;
        return outPos;
    }

    Orientation* Gamepad::GetAxisRotation(Orientation* outRot, int)
    {
        if (!m_DirectInputDevice)
        {
            outRot->x = outRot->y = outRot->z = outRot->w = 0.0f;
            return outRot;
        }

        *outRot = m_AxisRotation;
        return outRot;
    }

    bool Gamepad::KeyPressed(const unsigned int button)
    {
        if (!m_DirectInputDevice || button >= 32)
            return false;
        return (m_ButtonsStates[button] & 1) != 0;
    }

    bool Gamepad::IsReleased(int button)
    {
        if (!m_DirectInputDevice || button < 0 || button >= 32)
            return false;
        return (m_ButtonsStates[button] & 1) == 0;
    }

    char Gamepad::IsButtonPressed(int button)
    {
        if (!m_DirectInputDevice || button < 0 || button >= 32)
            return NULL;
        return (m_ButtonsStates[button] & 1) != 0;
    }

    double Gamepad::GetPressure(int button)
    {
        return IsButtonPressed(button) ? 1.0 : 0.0;
    }

    bool Gamepad::IsDInputDeviceFound()
    {
        return m_DirectInputDevice != nullptr;
    }

    bool Gamepad::IsControllerPresent(signed int controllerIndex)
    {
        if (controllerIndex < 0 || controllerIndex >= INPUT_GAMEPAD_MAX_GAMEPADS)
            return false;
        return g_InputGamepad[controllerIndex] &&
               g_InputGamepad[controllerIndex]->m_DirectInputDevice;
    }

    void Gamepad::SetControllerVibration(signed int controllerIndex, float force)
    {
        if (controllerIndex == 1)
            m_VibrationForce = force;
        else if (!controllerIndex)
            m_VibrationForceDefault = force;

        m_IsVibrating = (m_VibrationForce != 0.0f || m_VibrationForceDefault != 0.0f);
    }

    double Gamepad::GetControllerVibration(int unk1)
    {
        if (!unk1)
            return m_VibrationForceDefault;
        if (unk1 == 1)
            return m_VibrationForce;
        return 0.0;
    }

    void Gamepad::StartRumbleEffect()
    {
        // SDL rumble requires a controller handle and a newer SDL2; state is
        // kept so the game-side effect logic still sees the request.
        m_IsVibrating = true;
    }

    const char* Gamepad::GetModelNameString() const
    {
        return m_ModelName.m_Str;
    }

    void Gamepad::ProcessController()
    {
        const int index = IndexOf(this);
        if (index < 0 || !g_LinuxGamepadOpen[index])
            return;

        InputGamepad_Linux& device = g_LinuxGamepads[index];
        device.Process();

        for (int i = 0; i < 32; ++i)
        {
            const bool down = i < 16 && device.IsButtonDown(i);
            m_ButtonsStates[i] = down ? 1 : 0;
        }

        m_AxisPosition.x = device.Axis(0);
        m_AxisPosition.y = device.Axis(1);
        m_AxisPosition.z = device.Axis(2);
        m_AxisPosition.a = device.Axis(3);
        m_AxisRotation = Orientation(0.0f, 0.0f, 0.0f, 0.0f);
    }

    void Gamepad::Process()
    {
        for (int i = 0; i < INPUT_GAMEPAD_MAX_GAMEPADS; ++i)
        {
            if (g_InputGamepad[i])
                g_InputGamepad[i]->ProcessController();
        }
    }
}
