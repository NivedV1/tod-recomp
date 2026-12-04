#pragma once

#include "Types.h"

#ifdef PLATFORM_LINUX
#include <SDL2/SDL.h>

// Native OpenGL replacement for the D3D9 GfxInternal backend. This first
// step owns an SDL2 window + GL context and exposes clear/swap/viewport;
// the full GfxInternal interface will be mapped onto it in later steps.
class GfxInternal_OGL
{
public:
    GfxInternal_OGL(const ScreenResolution& resolution,
                    unsigned int unused1, unsigned int unused2,
                    unsigned int FSAA, unsigned int unused3);
    ~GfxInternal_OGL();

    void Clear(float r, float g, float b, float a);
    void SwapBuffers();
    void SetViewport(int x, int y, int width, int height);
    void SetClearColor(float r, float g, float b, float a);

    // First render-state methods mirroring GfxInternal_Dx9.
    void EnableZTest(bool enabled);
    void EnableZWrite(bool enabled);
    void EnableAlphaChannel(bool enabled);
    void SetBlendMode(unsigned int mode);
    void EnableLighting(bool enabled);
    void SetCullMode(unsigned int mode);
    void SetRenderStateWireframe(bool enabled);
    void EndScene();

    // Convenience primitive for the smoke test; real meshes use MeshBuffer_OGL.
    void DrawTestTriangle();

    SDL_Window* Window() const { return m_Window; }
    SDL_GLContext Context() const { return m_Context; }

private:
    SDL_Window*   m_Window;
    SDL_GLContext m_Context;
    float         m_ClearR, m_ClearG, m_ClearB, m_ClearA;
};

extern GfxInternal_OGL* g_GfxInternal_OGL;
#endif
