#include "Platform_Linux.h"

#include <cstdlib>
#include <cstring>

Platform_Linux::Platform_Linux(const char* title, int width, int height)
    : m_Window(nullptr), m_GLContext(nullptr), m_Title(title ? title : "Total Overdose"),
      m_Width(width), m_Height(height), m_QuitRequested(false)
{
}

Platform_Linux::~Platform_Linux()
{
    if (m_GLContext)
        SDL_GL_DeleteContext(m_GLContext);
    if (m_Window)
        SDL_DestroyWindow(m_Window);
}

bool Platform_Linux::CreateWindow()
{
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_AUDIO) != 0)
        return false;

    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);

    const char* driver = std::getenv("SDL_VIDEODRIVER");
    Uint32 flags = SDL_WINDOW_SHOWN;
    if (!driver || std::strcmp(driver, "dummy") != 0)
        flags |= SDL_WINDOW_OPENGL;

    m_Window = SDL_CreateWindow(m_Title.c_str(),
                                SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                m_Width, m_Height, flags);
    if (!m_Window)
        return false;

    // The smoke test does not need a GL context; headless CI uses the dummy
    // video driver, which has no OpenGL. The renderer target will require one.
    m_GLContext = SDL_GL_CreateContext(m_Window);
    return true;
}

bool Platform_Linux::ProcessEvents()
{
    SDL_Event event;
    while (SDL_PollEvent(&event))
    {
        if (event.type == SDL_QUIT)
            m_QuitRequested = true;
        else if (event.type == SDL_KEYDOWN && event.key.keysym.sym == SDLK_ESCAPE)
            m_QuitRequested = true;
    }
    return !m_QuitRequested;
}

void Platform_Linux::SetTitle(const char* title)
{
    m_Title = title ? title : "";
    if (m_Window)
        SDL_SetWindowTitle(m_Window, m_Title.c_str());
}

void Platform_Linux::SwapBuffers()
{
    if (m_Window)
        SDL_GL_SwapWindow(m_Window);
}

std::string Platform_Linux::ConfigPath() const
{
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    if (xdg && *xdg)
        return std::string(xdg) + "/total-overdose";
    const char* home = std::getenv("HOME");
    if (home && *home)
        return std::string(home) + "/.config/total-overdose";
    return ".config/total-overdose";
}

bool Platform_Linux::IsKeyPressed(SDL_Scancode key) const
{
    const Uint8* keys = SDL_GetKeyboardState(nullptr);
    return keys && keys[key] != 0;
}
