#include "GfxInternal_OGL.h"

#ifdef PLATFORM_LINUX
#include <GL/gl.h>
#include <cstdio>

GfxInternal_OGL* g_GfxInternal_OGL = nullptr;

GfxInternal_OGL::GfxInternal_OGL(const ScreenResolution& resolution,
                                 unsigned int, unsigned int,
                                 unsigned int FSAA, unsigned int)
    : m_Window(nullptr), m_Context(nullptr),
      m_ClearR(0.0f), m_ClearG(0.0f), m_ClearB(0.0f), m_ClearA(1.0f)
{
    if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0)
    {
        std::fprintf(stderr, "[GfxInternal_OGL] SDL video init failed: %s\n", SDL_GetError());
        return;
    }

    if (FSAA > 0)
        SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, 1);
    if (FSAA > 1)
        SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, static_cast<int>(FSAA));
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);

    m_Window = SDL_CreateWindow("Total Overdose",
                                SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                static_cast<int>(resolution.x), static_cast<int>(resolution.y),
                                SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN);
    if (!m_Window)
    {
        std::fprintf(stderr, "[GfxInternal_OGL] window failed: %s\n", SDL_GetError());
        return;
    }

    m_Context = SDL_GL_CreateContext(m_Window);
    if (!m_Context)
        std::fprintf(stderr, "[GfxInternal_OGL] GL context failed: %s\n", SDL_GetError());

    SetViewport(0, 0, static_cast<int>(resolution.x), static_cast<int>(resolution.y));
    g_GfxInternal_OGL = this;
}

GfxInternal_OGL::~GfxInternal_OGL()
{
    if (m_Context)
        SDL_GL_DeleteContext(m_Context);
    if (m_Window)
        SDL_DestroyWindow(m_Window);
    if (g_GfxInternal_OGL == this)
        g_GfxInternal_OGL = nullptr;
}

void GfxInternal_OGL::SetClearColor(float r, float g, float b, float a)
{
    m_ClearR = r; m_ClearG = g; m_ClearB = b; m_ClearA = a;
}

void GfxInternal_OGL::Clear(float r, float g, float b, float a)
{
    SetClearColor(r, g, b, a);
    glClearColor(m_ClearR, m_ClearG, m_ClearB, m_ClearA);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

void GfxInternal_OGL::SwapBuffers()
{
    if (m_Window)
        SDL_GL_SwapWindow(m_Window);
}

void GfxInternal_OGL::SetViewport(int x, int y, int width, int height)
{
    glViewport(x, y, width, height);
}

void GfxInternal_OGL::EnableZTest(bool enabled)
{
    if (enabled) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
}

void GfxInternal_OGL::EnableZWrite(bool enabled)
{
    glDepthMask(enabled ? GL_TRUE : GL_FALSE);
}

void GfxInternal_OGL::EnableAlphaChannel(bool enabled)
{
    if (enabled) glEnable(GL_BLEND); else glDisable(GL_BLEND);
}

void GfxInternal_OGL::SetBlendMode(unsigned int mode)
{
    // 0 = opaque, 1 = src-alpha/one-minus-src-alpha, 2 = additive.
    if (mode == 2)
        glBlendFunc(GL_SRC_ALPHA, GL_ONE);
    else
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

void GfxInternal_OGL::EnableLighting(bool enabled)
{
    if (enabled) glEnable(GL_LIGHTING); else glDisable(GL_LIGHTING);
}

void GfxInternal_OGL::SetCullMode(unsigned int mode)
{
    // 0 = none, 1 = back-face culling.
    if (mode == 0) { glDisable(GL_CULL_FACE); return; }
    glEnable(GL_CULL_FACE);
    glCullFace(mode == 2 ? GL_FRONT : GL_BACK);
}

void GfxInternal_OGL::SetRenderStateWireframe(bool enabled)
{
    glPolygonMode(GL_FRONT_AND_BACK, enabled ? GL_LINE : GL_FILL);
}

void GfxInternal_OGL::EndScene()
{
    SwapBuffers();
}

void GfxInternal_OGL::DrawTestTriangle()
{
    glBegin(GL_TRIANGLES);
    glColor3f(1.0f, 0.2f, 0.2f);
    glVertex3f(-0.5f, -0.5f, 0.0f);
    glColor3f(0.2f, 1.0f, 0.2f);
    glVertex3f(0.5f, -0.5f, 0.0f);
    glColor3f(0.2f, 0.2f, 1.0f);
    glVertex3f(0.0f, 0.5f, 0.0f);
    glEnd();
}
#endif
