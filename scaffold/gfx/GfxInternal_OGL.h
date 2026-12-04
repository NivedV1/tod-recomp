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
    static void SetPlatformWindow(SDL_Window* window, SDL_GLContext context);

    void Clear(float r, float g, float b, float a);
    void SwapBuffers();
    void SetViewport(int x, int y, int width, int height);
    bool SetScreenResolution(unsigned int width, unsigned int height);

    // Engine-facing viewport resolution, mirroring GfxInternal_Dx9's field.
    ScreenResolution m_ViewportResolution;
    bool             m_Windowed;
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

    // Additional engine-facing methods mapped from GfxInternal_Dx9.
    bool BeginScene();
    void Present();
    void Clear(unsigned char flags, const ColorRGB& color);
    void EnableFog(bool enabled);
    void SetFogProperties(unsigned int mode, const ColorRGB& color,
                          float start, float end, float density);
    void EnableAlphaTest(bool enabled);
    void SetAlphaTestThreshold(float threshold);
    void SetZBias(unsigned int bias);
    void SetMipMapping(bool enabled);
    void SetFilterMode(unsigned int mode);
    void SetMipMapBias(float bias);
    void RenderLine2D(const Vector2f& start, const Vector2f& end, const ColorRGB& color);
    void RenderTriangle2D(const Vector2f& top, const Vector2f& bottomLeft,
                          const Vector2f& bottomRight, const ColorRGB& color);
    void RenderQuad(const Vector3f& tl, const Vector3f& bl,
                    const Vector3f& tr, const Vector3f& br, const ColorRGB& color);

    // Convenience primitive for the smoke test; real meshes use MeshBuffer_OGL.
    void DrawTestTriangle();

    SDL_Window* Window() const { return m_Window; }
    SDL_GLContext Context() const { return m_Context; }

private:
    SDL_Window*   m_Window;
    SDL_GLContext m_Context;
    bool          m_OwnsWindow;
    bool          m_OwnsContext;
    float         m_ClearR, m_ClearG, m_ClearB, m_ClearA;
};

extern GfxInternal_OGL* g_GfxInternal_OGL;
#endif
