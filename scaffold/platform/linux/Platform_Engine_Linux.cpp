// Native implementations of the original Platform class API declared in
// TOD1/Platform.h. The Win32 WindowProc/registry paths are replaced by the
// SDL2-backed Platform_Linux object.
#include "Platform.h"
#include "Platform_Linux.h"
#include "GfxInternal_OGL.h"
#include "InputKeyboard.h"
#include "InputMouse.h"
#include "InputGameController.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

Platform* g_Platform = nullptr;

unsigned int Platform::MessageBoxType[] = { 0, 0, 0, 0, 0, 0, 0 };
const char Platform::RegistryKey[] = "Software\\Eidos\\Total Overdose";
HINSTANCE Platform::WindowInstanceHandle = nullptr;
LPSTR Platform::CmdLine = nullptr;
STICKYKEYS Platform::StickyKeysFeature = { 0, 0 };
TOGGLEKEYS Platform::ToggleKeysFeature = { 0, 0 };
FILTERKEYS Platform::FilterKeysFeature = { 0, 0, 0, 0, 0, 0 };

static Platform_Linux* g_LinuxWindow = nullptr;

void Platform::QuitGame()
{
    m_QuitRequested = true;
}

bool Platform::ProcessMessages()
{
    if (!g_LinuxWindow)
        return !m_QuitRequested;

    if (!g_LinuxWindow->ProcessEvents())
    {
        m_QuitRequested = true;
        return false;
    }
    return true;
}

void Platform::SetMenuClickCallback(MenuItemClickCallback callback)
{
    m_MenuItemClickCallback = callback;
}

void Platform::SetWindowResolutionRaw(const Vector2<unsigned int>& resolution)
{
    if (g_LinuxWindow && g_LinuxWindow->Window())
        SDL_SetWindowSize(g_LinuxWindow->Window(), resolution.x, resolution.y);
}

void Platform::SetWindowResolutionDontMove(const Vector2<unsigned int>& resolution)
{
    SetWindowResolutionRaw(resolution);
}

void Platform::GetWindowTopPosition(Vector2<LONG>& outRect)
{
    outRect = { 0, 0 };
}

void Platform::GetTopCorner(Vector2<LONG>& outRect) const
{
    outRect = { m_WindowLeft, m_WindowTop };
}

void Platform::GetWindowCenterRelative(Vector2<LONG>& outRect) const
{
    outRect = { m_WindowLeft, m_WindowTop };
}

void Platform::GetClientCenterRelative(Vector2<LONG>& outRect) const
{
    outRect = { m_WindowLeft, m_WindowTop };
}

void Platform::SetWindowPositionNative(const Vector2<int>& pos)
{
    m_WindowLeft = pos.x;
    m_WindowTop = pos.y;
    if (g_LinuxWindow && g_LinuxWindow->Window())
        SDL_SetWindowPosition(g_LinuxWindow->Window(), pos.x, pos.y);
}

void Platform::SetWindowPosNoCopyBits(const tagPOINT& newPos)
{
    SetWindowPositionNative({ newPos.x, newPos.y });
}

void Platform::UpdateVisibility()
{
    if (g_LinuxWindow && g_LinuxWindow->Window())
        m_Visible = SDL_GetWindowFlags(g_LinuxWindow->Window()) & SDL_WINDOW_SHOWN;
}

void Platform::SetCursorReleased(bool bReleased)
{
    m_CursorReleased = bReleased;
    SDL_ShowCursor(bReleased ? SDL_ENABLE : SDL_DISABLE);
}

int Platform::GetMessageBoxResultButton(LPCSTR lpText, LPCSTR lpCaption, int)
{
    std::fprintf(stderr, "[Platform] %s: %s\n", lpCaption ? lpCaption : "message", lpText ? lpText : "");
    return 1; // IDOK
}

int Platform::GetCoverdemoPlayMode()
{
    return 0;
}

int Platform::GetCoverdemoInactiveTimeoutSec() const
{
    return 30;
}

int Platform::GetCoverdemoGameplayTimeoutSec() const
{
    return 60;
}

void Platform::CreateWindowInstance(UINT16)
{
    if (!g_LinuxWindow)
        g_LinuxWindow = new Platform_Linux(m_WindowTitle.m_Str, 800, 600);
    if (!g_LinuxWindow->Window() && !g_LinuxWindow->CreateWindow())
    {
        std::fprintf(stderr, "[Platform] SDL window creation failed: %s\n", SDL_GetError());
        return;
    }
    m_WindowHandle = reinterpret_cast<HWND>(g_LinuxWindow->Window());
    m_Visible = true;
    GfxInternal_OGL::SetPlatformWindow(g_LinuxWindow->Window(), g_LinuxWindow->GLContext());
}

void Platform::Process(GameLoopCallback callback)
{
    // Mirrors the Win32 loop (@Platform.cpp:528): pump input before the game
    // callback and clear the per-frame edge state afterwards.
    while (ProcessMessages())
    {
        if (g_InputMouse)
            g_InputMouse->Process();

        if (g_InputKeyboard)
            g_InputKeyboard->Process();

        Input::Gamepad::Process();

        if (callback && !callback())
            break;

        if (g_InputMouse)
            g_InputMouse->ResetButtonsState();

        if (g_InputKeyboard)
            g_InputKeyboard->Reset();
    }
}

ATOM Platform::RegisterWindowClass(UINT16, UINT16)
{
    return 0;
}

BOOL Platform::SetWindowTitle(LPCSTR lpString)
{
    m_WindowTitle = lpString ? lpString : "";
    if (g_LinuxWindow)
        g_LinuxWindow->SetTitle(m_WindowTitle.m_Str);
    return TRUE;
}

void Platform::SetDesktopDirectory(LPCSTR pDesktopPath)
{
    m_UserDesktopPath = pDesktopPath ? pDesktopPath : "";
}

Platform::Platform(const char* wndClassName, int flags, UINT16, char*, UINT16)
    : m_WindowTitle(wndClassName ? wndClassName : "Total Overdose"),
      m_Flags(flags), m_Visible(false), m_CursorReleased(true),
      m_QuitRequested(false), m_Cursor(nullptr), field_34(0), field_38(0),
      m_WindowLeft(0), m_WindowTop(0)
{
    g_Platform = this;
    CreateWindowInstance(0);
}

Platform::~Platform()
{
    if (g_Platform == this)
        g_Platform = nullptr;
    if (g_LinuxWindow)
    {
        GfxInternal_OGL::SetPlatformWindow(nullptr, nullptr);
        delete g_LinuxWindow;
        g_LinuxWindow = nullptr;
    }
}

void SetGlobalInstanceHandle(HINSTANCE h)
{
    Platform::WindowInstanceHandle = h;
}

void SetGlobalCmdLinePtr(LPSTR cmd)
{
    Platform::CmdLine = cmd;
}

LanguageCode CALLBACK GetSystemLanguageCode()
{
    const char* lang = std::getenv("LANG");
    if (lang)
    {
        if (!std::strncmp(lang, "fr", 2)) return LANGCODE_FRENCH;
        if (!std::strncmp(lang, "it", 2)) return LANGCODE_ITALIAN;
        if (!std::strncmp(lang, "de", 2)) return LANGCODE_GERMAN;
        if (!std::strncmp(lang, "es", 2)) return LANGCODE_SPANISH;
    }
    return LANGCODE_ENGLISH;
}

void IncompatibleMachineParameterError(ErrorMessageId messageID, char)
{
    std::fprintf(stderr, "[Platform] Incompatible machine parameter: %d\n", messageID);
}

LRESULT CALLBACK WindowProc(HWND, UINT Msg, WPARAM wParam, LPARAM)
{
    if (Msg == 0x0010) // WM_QUIT equivalent
        return 0;
    return static_cast<LRESULT>(wParam);
}

void GetUserDocumentsDir(String& outString)
{
    const char* home = std::getenv("HOME");
    outString = home ? home : ".";
}
