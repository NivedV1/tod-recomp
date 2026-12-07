#pragma once

#include "Types.h"

#ifdef PLATFORM_LINUX
#include <SDL2/SDL.h>

// Native OpenGL replacement for the D3D9 GfxInternal backend. This first
// step owns an SDL2 window + GL context and exposes clear/swap/viewport;
// the full GfxInternal interface will be mapped onto it in later steps.
// Engine headers can leave four-byte packing active. Keep the backend's
// layout and DirectXMath member alignment independent of include order.
#pragma pack(push)
#pragma pack()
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
    // Binds the FramebufferObject owned by a Texture_OGL (nullptr restores the
    // default framebuffer and the display viewport).
    void SetRenderTarget(void* textureObject);

    // Engine-facing viewport resolution, mirroring GfxInternal_Dx9's field.
    ScreenResolution m_ViewportResolution;
    // Real window/display size, kept separate from the viewport so a render
    // target can change the viewport without losing the display size.
    ScreenResolution m_DisplayResolution;
    bool             m_Windowed;
    void SetClearColor(float r, float g, float b, float a);

    // First render-state methods mirroring GfxInternal_Dx9.
    void EnableZTest(bool enabled);
    void EnableZWrite(bool enabled);
    void EnableAlphaChannel(bool enabled);
    void SetBlendMode(unsigned int mode);
    void EnableLighting(bool enabled);
    void ToggleLight(const struct Light_Properties* light, bool enabled);
    void ToggleEnvironmentMap(bool enabled);
    void SetEnvironmentMapCoef(float coefficient);
    void DrawNoise(void* textureObject, float opacity, unsigned int blend);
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
    void ApplyTextureStageState(unsigned int stage);
    // Sampler address mode per texture stage (0 = wrap, 1 = clamp,
    // 2 = mirror, 3 = border), mirroring GfxInternal_Dx9::SetTextureAddressMode.
    void SetTextureAddressMode(unsigned int mode, unsigned int index);
    unsigned int GetTextureAddressMode(unsigned int index) const;
    // Stage-0 texture-coordinate translation (D3D texture transform COUNT2).
    void SetTextureScroll(float scroll);
    bool GetMipMapping() const;
    unsigned int GetFilterMode() const;
    float GetMipMapBias() const;
    bool GetEnvironmentMapEnabled() const { return m_EnvironmentMapEnabled; }
    float GetEnvironmentMapCoefficient() const { return m_EnvironmentMapCoefficient; }
    // Scene-light registry mirroring GfxInternal_Dx9::GetLightStatus /
    // RemoveLightFromScene (keyed by the Light_Properties address submitted
    // with CMD_ENABLELIGHT).
    bool GetLightStatus(const struct Light_Properties* light) const;
    void RemoveLightFromScene(const struct Light_Properties* light);
    void RenderLine2D(const Vector2f& start, const Vector2f& end, const ColorRGB& color);
    void RenderTriangle2D(const Vector2f& top, const Vector2f& bottomLeft,
                          const Vector2f& bottomRight, const ColorRGB& color);
    void RenderQuad(const Vector3f& tl, const Vector3f& bl,
                    const Vector3f& tr, const Vector3f& br, const ColorRGB& color);
    void RenderQuad2D(const Vector2f& tl, const Vector2f& bl,
                      const Vector2f& tr, const Vector2f& br, const ColorRGB& color);
    // Pixel-space textured quad (D3D9 RenderTexturedQuad2D_3 equivalent). The
    // texture object is a Texture_OGL* stored in Texture::m_Texture; a null
    // object draws an untinted solid quad.
    void RenderTexturedQuad2D(void* textureObject,
                              const Vector2f& tl, const Vector2f& bl,
                              const Vector2f& tr, const Vector2f& br,
                              const Vector2f& textl, const Vector2f& texbl,
                              const Vector2f& textr, const Vector2f& texbr,
                              const ColorRGB& color);
    void RenderTriangle(const Vector3f& top, const Vector3f& bottomLeft,
                        const Vector3f& bottomRight, const ColorRGB& color);
    // Pixel-space textured triangle used by the CMD_RENDERSHADOW effect path.
    void RenderTexturedTriangle(void* textureObject,
                                const Vector3f& tl, const Vector3f& bl, const Vector3f& br,
                                const Vector2f& uvtl, const Vector2f& uvbl, const Vector2f& uvbr,
                                const ColorRGB& colorTop, const ColorRGB& colorBL,
                                const ColorRGB& colorBR);
    // 3D variant (CMD_RENDERTEXTUREDTRIANGLE): current modelview/projection,
    // stage-0 texture, per-vertex colour and UV, GL_TRIANGLE_FAN.
    void RenderTexturedTriangle3D(void* textureObject,
                                  const Vector3f& top, const Vector3f& bottomLeft,
                                  const Vector3f& bottomRight,
                                  const Vector2f& uvTop, const Vector2f& uvBL,
                                  const Vector2f& uvBR,
                                  const ColorRGB& colorTop, const ColorRGB& colorBL,
                                  const ColorRGB& colorBR);
    // Fullscreen post-process overlays (CMD_DRAWBRIGHTNESS / CMD_DRAWSATURATION).
    void DrawBrightness(float brightness);
    void DrawSaturation(float saturation);
    void RenderLine(const Vector3f& start, const Vector3f& end, const ColorRGB& color);

    // Camera matrices, source-derived from GfxInternal_Dx9. D3D9 stores
    // row-vector matrices; GL is fed the transposed equivalents.
    void SetWorldMatrix(const DirectX::XMMATRIX& matrix);
    void SetViewMatrix(const DirectX::XMMATRIX& matrix);
    void SetProjection(float fov, float aspectRatio, float nearPlane, float farPlane);

    // Fixed-function mesh draws used by the framebuffer command dispatcher.
    // `fvf` uses the D3DFVF bit values (XYZ=0x2, NORMAL=0x10, DIFFUSE=0x40,
    // TEX1=0x100, TEX2=0x200); `stride` is in bytes.
    void DrawIndexedMesh(const void* vertexData, unsigned int stride, unsigned int fvf,
                         const unsigned short* indices, unsigned int indexCount,
                         int primitiveTypeIndex);
    void DrawPrimitiveMesh(const void* vertexData, unsigned int vertexCount,
                           unsigned int stride, unsigned int fvf, int primitiveTypeIndex);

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
    bool          m_EnvironmentMapEnabled = false;
    float         m_EnvironmentMapCoefficient = 1.0f;
    float         m_NoiseScroll = 0.0f;

    DirectX::XMMATRIX m_WorldMatrix;
    DirectX::XMMATRIX m_ViewMatrix;
    DirectX::XMMATRIX m_ProjectionMatrix;
    unsigned int      m_ZBias;

    struct TextureStageState
    {
        bool mipMapping = false;
        unsigned int filterMode = 1;
        float mipMapBias = 0.0f;
    };
    TextureStageState m_TextureStageStates[8]{};
    unsigned int      m_TextureAddressModes[8]{};

    struct SceneLight
    {
        const struct Light_Properties* m_Properties = nullptr;
        unsigned int                   m_Slot = 0;
        bool                           m_Enabled = false;
        float                          m_Color[3] = { 0.0f, 0.0f, 0.0f };
    };
    SceneLight   m_SceneLights[8]{};
    unsigned int m_SceneLightCount = 0;

    void RecomputeAmbientLight();
    void ApplyModelView();
};
#pragma pack(pop)

extern GfxInternal_OGL* g_GfxInternal_OGL;
#endif
