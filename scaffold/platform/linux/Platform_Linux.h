#pragma once

#include <SDL2/SDL.h>
#include <string>

// First Linux replacement for the Win32 Platform class. It deliberately uses
// SDL2 rather than emulating HWND/WindowProc, so the native build has no
// Windows dependency. Game-engine Platform methods will be mapped onto this
// class in later steps.
class Platform_Linux
{
public:
    Platform_Linux(const char* title, int width, int height);
    ~Platform_Linux();

    bool CreateWindow();
    bool ProcessEvents();          // false when the user requested quit
    void SetTitle(const char* title);
    void SwapBuffers();

    std::string ConfigPath() const;
    bool IsKeyPressed(SDL_Scancode key) const;
    SDL_Window* Window() const { return m_Window; }
    SDL_GLContext GLContext() const { return m_GLContext; }

private:
    SDL_Window*   m_Window;
    SDL_GLContext m_GLContext;
    std::string   m_Title;
    int           m_Width;
    int           m_Height;
    bool          m_QuitRequested;
};
