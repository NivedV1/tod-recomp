#include "GfxInternal_OGL.h"

#ifdef PLATFORM_LINUX
#include <GL/gl.h>
#include <cstdio>

GfxInternal_OGL* g_GfxInternal_OGL = nullptr;
static SDL_Window* platformWindow = nullptr;
static SDL_GLContext platformContext = nullptr;

void GfxInternal_OGL::SetPlatformWindow(SDL_Window* window, SDL_GLContext context)
{
    platformWindow = window;
    platformContext = context;
}

GfxInternal_OGL::GfxInternal_OGL(const ScreenResolution& resolution,
                                 unsigned int, unsigned int,
                                 unsigned int FSAA, unsigned int)
    : m_Window(nullptr), m_Context(nullptr), m_OwnsWindow(false), m_OwnsContext(false),
      m_ClearR(0.0f), m_ClearG(0.0f), m_ClearB(0.0f), m_ClearA(1.0f),
      m_ViewportResolution(resolution), m_Windowed(true)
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

    m_Window = platformWindow;
    m_Context = platformContext;
    if (!m_Window)
    {
        m_Window = SDL_CreateWindow("Total Overdose",
                                    SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                    static_cast<int>(resolution.x), static_cast<int>(resolution.y),
                                    SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN);
        m_OwnsWindow = m_Window != nullptr;
    }
    if (!m_Window)
    {
        std::fprintf(stderr, "[GfxInternal_OGL] window failed: %s\n", SDL_GetError());
        return;
    }

    if (!m_Context)
    {
        m_Context = SDL_GL_CreateContext(m_Window);
        m_OwnsContext = m_Context != nullptr;
    }
    if (!m_Context)
    {
        std::fprintf(stderr, "[GfxInternal_OGL] GL context failed: %s\n", SDL_GetError());
        return;
    }

    SDL_GL_MakeCurrent(m_Window, m_Context);
    SDL_SetWindowSize(m_Window, static_cast<int>(resolution.x), static_cast<int>(resolution.y));
    SetViewport(0, 0, static_cast<int>(resolution.x), static_cast<int>(resolution.y));
    g_GfxInternal_OGL = this;
}

GfxInternal_OGL::~GfxInternal_OGL()
{
    if (m_Context && m_OwnsContext)
        SDL_GL_DeleteContext(m_Context);
    if (m_Window && m_OwnsWindow)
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
    if (!m_Context) return;
    SetClearColor(r, g, b, a);
    glClearColor(m_ClearR, m_ClearG, m_ClearB, m_ClearA);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

void GfxInternal_OGL::SwapBuffers()
{
    if (m_Window && m_Context)
        SDL_GL_SwapWindow(m_Window);
}

void GfxInternal_OGL::SetViewport(int x, int y, int width, int height)
{
    if (m_Context)
        glViewport(x, y, width, height);
    if (width > 0 && height > 0)
    {
        m_ViewportResolution.x = static_cast<unsigned int>(width);
        m_ViewportResolution.y = static_cast<unsigned int>(height);
    }
}

bool GfxInternal_OGL::SetScreenResolution(unsigned int width, unsigned int height)
{
    if (!m_Window || !width || !height)
        return false;
    SDL_SetWindowSize(m_Window, static_cast<int>(width), static_cast<int>(height));
    m_ViewportResolution.x = width;
    m_ViewportResolution.y = height;
    SetViewport(0, 0, static_cast<int>(width), static_cast<int>(height));
    return true;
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

bool GfxInternal_OGL::BeginScene()
{
    // The D3D9 method only resets error state; the GL backend has no
    // equivalent operation, so return success unconditionally.
    return true;
}

void GfxInternal_OGL::Present()
{
    SwapBuffers();
}

void GfxInternal_OGL::Clear(unsigned char flags, const ColorRGB& color)
{
    // REA @0x44f9d0: D3DCLEAR_TARGET (1) maps to the colour buffer and
    // D3DCLEAR_ZBUFFER (2) additionally enables the depth/stencil buffers.
    GLbitfield bits = 0;
    if (flags & 1)
    {
        SetClearColor(color.r, color.g, color.b, color.a);
        glClearColor(color.r, color.g, color.b, color.a);
        bits |= GL_COLOR_BUFFER_BIT;
    }
    if (flags & 2)
        bits |= GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT;
    if (bits)
        glClear(bits);
}

void GfxInternal_OGL::EnableFog(bool enabled)
{
    // REA @0x44da50 sets D3DRS_FOGENABLE (0x1c).
    if (enabled) glEnable(GL_FOG); else glDisable(GL_FOG);
}

void GfxInternal_OGL::SetFogProperties(unsigned int mode, const ColorRGB& color,
                                       float start, float end, float density)
{
    GLint fogMode = GL_EXP2;
    if (mode == 1) fogMode = GL_EXP;
    else if (mode == 2) fogMode = GL_LINEAR;
    glFogi(GL_FOG_MODE, fogMode);
    const GLfloat fogColor[4] = { color.r, color.g, color.b, 1.0f };
    glFogfv(GL_FOG_COLOR, fogColor);
    glFogf(GL_FOG_START, start);
    glFogf(GL_FOG_END, end);
    glFogf(GL_FOG_DENSITY, density);
}

void GfxInternal_OGL::EnableAlphaTest(bool enabled)
{
    // REA @0x44e1a0 sets D3DRS_ALPHATESTENABLE (0x0f).
    if (enabled) glEnable(GL_ALPHA_TEST); else glDisable(GL_ALPHA_TEST);
}

void GfxInternal_OGL::SetAlphaTestThreshold(float threshold)
{
    // REA @0x44e1e0 sets D3DRS_ALPHAREF (0x18) from a float input.
    glAlphaFunc(GL_GREATER, threshold);
}

void GfxInternal_OGL::SetZBias(unsigned int bias)
{
    if (bias == 0)
    {
        glDisable(GL_POLYGON_OFFSET_FILL);
        return;
    }
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(-1.0f, -static_cast<float>(bias));
}

void GfxInternal_OGL::SetMipMapping(bool enabled)
{
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER,
                    enabled ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
}

void GfxInternal_OGL::SetFilterMode(unsigned int mode)
{
    const GLint filter = mode ? GL_LINEAR : GL_NEAREST;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
}

void GfxInternal_OGL::SetMipMapBias(float bias)
{
    glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_LOD_BIAS, bias);
}

void GfxInternal_OGL::RenderLine2D(const Vector2f& start, const Vector2f& end,
                                   const ColorRGB& color)
{
    glColor4f(color.r, color.g, color.b, color.a);
    glBegin(GL_LINES);
    glVertex2f(start.x, start.y);
    glVertex2f(end.x, end.y);
    glEnd();
}

void GfxInternal_OGL::RenderTriangle2D(const Vector2f& top, const Vector2f& bottomLeft,
                                       const Vector2f& bottomRight, const ColorRGB& color)
{
    glColor4f(color.r, color.g, color.b, color.a);
    glBegin(GL_TRIANGLES);
    glVertex2f(top.x, top.y);
    glVertex2f(bottomLeft.x, bottomLeft.y);
    glVertex2f(bottomRight.x, bottomRight.y);
    glEnd();
}

void GfxInternal_OGL::RenderQuad(const Vector3f& tl, const Vector3f& bl,
                                 const Vector3f& tr, const Vector3f& br,
                                 const ColorRGB& color)
{
    glColor4f(color.r, color.g, color.b, color.a);
    glBegin(GL_QUADS);
    glVertex3f(tl.x, tl.y, tl.z);
    glVertex3f(bl.x, bl.y, bl.z);
    glVertex3f(tr.x, tr.y, tr.z);
    glVertex3f(br.x, br.y, br.z);
    glEnd();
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
