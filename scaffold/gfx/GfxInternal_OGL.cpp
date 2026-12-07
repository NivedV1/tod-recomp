#include "GfxInternal_OGL.h"

#ifdef PLATFORM_LINUX
#ifndef GL_GLEXT_PROTOTYPES
#define GL_GLEXT_PROTOTYPES
#endif
#include <GL/gl.h>
#include <GL/glext.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <map>
#include <vector>

#include "Texture_OGL.h"

GfxInternal_OGL* g_GfxInternal_OGL = nullptr;
static SDL_Window* platformWindow = nullptr;
static SDL_GLContext platformContext = nullptr;

namespace
{
    constexpr unsigned int kFvfXyz     = 0x002u;
    constexpr unsigned int kFvfXyzRhw  = 0x004u;
    constexpr unsigned int kFvfNormal  = 0x010u;
    constexpr unsigned int kFvfDiffuse = 0x040u;
    constexpr unsigned int kFvfTex1    = 0x100u;
    constexpr unsigned int kFvfTex2    = 0x200u;

    // D3D9 draws 2D primitives with pre-transformed (XYZRHW) vertices: pixel
    // coordinates, origin top-left. Swap the engine's perspective projection
    // for a matching ortho while a 2D primitive is emitted.
    struct PixelSpaceOrtho
    {
        GLint viewport[4] = {};

        PixelSpaceOrtho()
        {
            glGetIntegerv(GL_VIEWPORT, viewport);
            glMatrixMode(GL_PROJECTION);
            glPushMatrix();
            glLoadIdentity();
            glOrtho(0.0, (double)viewport[2], (double)viewport[3], 0.0, -1.0, 1.0);
            glMatrixMode(GL_MODELVIEW);
            glPushMatrix();
            glLoadIdentity();
        }

        ~PixelSpaceOrtho()
        {
            glMatrixMode(GL_PROJECTION);
            glPopMatrix();
            glMatrixMode(GL_MODELVIEW);
            glPopMatrix();
        }
    };

    GLenum PrimitiveMode(int primitiveTypeIndex)
    {
        // IndexBuffer::PrimitiveTypes order.
        switch (primitiveTypeIndex)
        {
        case 0:  return GL_TRIANGLE_STRIP;
        case 2:  return GL_TRIANGLE_FAN;
        case 3:  return GL_POINTS;
        case 4:  return GL_LINES;
        case 5:  return GL_LINE_STRIP;
        default: return GL_TRIANGLES;
        }
    }

    struct MeshArrayState
    {
        bool normal;
        bool color;
        bool tex0;
        bool tex1;
    };

    // Binds client-side arrays for the D3D FVF layout emitted by
    // MeshBuffer::FillFromMesh: position, optional normal, optional diffuse,
    // optional UV pairs. `stride` is in bytes.
    MeshArrayState BindMeshArrays(const char* base, unsigned int stride, unsigned int fvf)
    {
        MeshArrayState state{false, false, false, false};
        unsigned int offset = 0;

        const unsigned int positionFloats = (fvf & kFvfXyzRhw) ? 4u : 3u;
        glEnableClientState(GL_VERTEX_ARRAY);
        glVertexPointer(static_cast<GLint>(positionFloats), GL_FLOAT,
                        static_cast<GLsizei>(stride), base + offset);
        offset += positionFloats * sizeof(float);

        if (fvf & kFvfNormal)
        {
            glEnableClientState(GL_NORMAL_ARRAY);
            glNormalPointer(GL_FLOAT, static_cast<GLsizei>(stride), base + offset);
            state.normal = true;
            offset += 3 * sizeof(float);
        }
        if (fvf & kFvfDiffuse)
        {
            glEnableClientState(GL_COLOR_ARRAY);
            glColorPointer(GL_BGRA, GL_UNSIGNED_BYTE, static_cast<GLsizei>(stride), base + offset);
            state.color = true;
            offset += sizeof(unsigned int);
        }
        if (fvf & kFvfTex1)
        {
            glEnableClientState(GL_TEXTURE_COORD_ARRAY);
            glTexCoordPointer(2, GL_FLOAT, static_cast<GLsizei>(stride), base + offset);
            state.tex0 = true;
            offset += 2 * sizeof(float);
        }
        if (fvf & kFvfTex2)
        {
            glClientActiveTexture(GL_TEXTURE1);
            glEnableClientState(GL_TEXTURE_COORD_ARRAY);
            glTexCoordPointer(2, GL_FLOAT, static_cast<GLsizei>(stride), base + offset);
            glClientActiveTexture(GL_TEXTURE0);
            state.tex1 = true;
        }

        return state;
    }

    void UnbindMeshArrays(const MeshArrayState& state)
    {
        glDisableClientState(GL_VERTEX_ARRAY);
        if (state.normal) glDisableClientState(GL_NORMAL_ARRAY);
        if (state.color)  glDisableClientState(GL_COLOR_ARRAY);
        if (state.tex0)   glDisableClientState(GL_TEXTURE_COORD_ARRAY);
        if (state.tex1)
        {
            glClientActiveTexture(GL_TEXTURE1);
            glDisableClientState(GL_TEXTURE_COORD_ARRAY);
            glClientActiveTexture(GL_TEXTURE0);
        }
    }

    void LoadGlMatrix(GLenum mode, const DirectX::XMMATRIX& matrix)
    {
        // DirectXMath stores row-vector matrices in row-major order. OpenGL
        // reads glLoadMatrixf as column-major and multiplies column vectors, so
        // loading the row-major array directly makes GL use the transpose --
        // exactly the change of convention required (v*M == M^T*v).
        glMatrixMode(mode);
        glLoadMatrixf(reinterpret_cast<const GLfloat*>(&matrix));
    }

    unsigned int ActiveTextureStage()
    {
        GLint activeTexture = GL_TEXTURE0;
        glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTexture);
        if (activeTexture < GL_TEXTURE0 || activeTexture >= GL_TEXTURE0 + 8)
            return 0;
        return static_cast<unsigned int>(activeTexture - GL_TEXTURE0);
    }
}

void GfxInternal_OGL::SetPlatformWindow(SDL_Window* window, SDL_GLContext context)
{
    platformWindow = window;
    platformContext = context;
}

GfxInternal_OGL::GfxInternal_OGL(const ScreenResolution& resolution,
                                 unsigned int, unsigned int,
                                 unsigned int FSAA, unsigned int)
    : m_ViewportResolution(resolution), m_DisplayResolution(resolution), m_Windowed(true),
      m_Window(nullptr), m_Context(nullptr), m_OwnsWindow(false), m_OwnsContext(false),
      m_ClearR(0.0f), m_ClearG(0.0f), m_ClearB(0.0f), m_ClearA(1.0f),
      m_WorldMatrix(DirectX::XMMatrixIdentity()),
      m_ViewMatrix(DirectX::XMMatrixIdentity()),
      m_ProjectionMatrix(DirectX::XMMatrixIdentity()),
      m_ZBias(0)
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
    m_DisplayResolution.x = width;
    m_DisplayResolution.y = height;
    m_ViewportResolution.x = width;
    m_ViewportResolution.y = height;
    SetViewport(0, 0, static_cast<int>(width), static_cast<int>(height));
    return true;
}

void GfxInternal_OGL::SetRenderTarget(void* textureObject)
{
    if (!m_Context)
        return;

    if (!textureObject)
    {
        glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
        m_ViewportResolution = m_DisplayResolution;
        glViewport(0, 0, static_cast<GLsizei>(m_DisplayResolution.x),
                   static_cast<GLsizei>(m_DisplayResolution.y));
        return;
    }

    // TODO: GL textures are bottom-left origin while D3D render targets are
    // top-left. Do not flip the projection/UVs until a render-target capture
    // has been validated against the reference.
    Texture_OGL* target = static_cast<Texture_OGL*>(textureObject);
    if (target->BindAsRenderTarget())
    {
        m_ViewportResolution = { target->Width(), target->Height() };
        glViewport(0, 0, static_cast<GLsizei>(target->Width()),
                   static_cast<GLsizei>(target->Height()));
    }
    else
    {
        glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
        m_ViewportResolution = m_DisplayResolution;
        glViewport(0, 0, static_cast<GLsizei>(m_DisplayResolution.x),
                   static_cast<GLsizei>(m_DisplayResolution.y));
    }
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
    if (enabled)
    {
        glEnable(GL_LIGHTING);
        glColorMaterial(GL_FRONT_AND_BACK, GL_DIFFUSE);
        glEnable(GL_COLOR_MATERIAL);
    }
    else
    {
        glDisable(GL_COLOR_MATERIAL);
        glDisable(GL_LIGHTING);
    }
}

namespace
{
    // Mirror of TOD1/Light.h's Light_Properties layout; the gfx target does
    // not depend on the scene-graph headers.
    struct LightPropertiesMirror
    {
        uint32_t m_Color;
        float    m_Position[3];
        float    m_Direction[3];
        float    m_Range;
        float    m_Brightness;
        uint32_t m_Flags;
    };
    static_assert(sizeof(LightPropertiesMirror) == 40, "Light_Properties layout changed");
}

void GfxInternal_OGL::ToggleLight(const Light_Properties* light, bool enabled)
{
    if (!light || !m_Context)
        return;

    const auto* props = reinterpret_cast<const LightPropertiesMirror*>(light);
    const unsigned int type = props->m_Flags & 0x1f;
    const float brightness = props->m_Brightness > 0.f ? props->m_Brightness : 1.f;
    const float color[4] = {
        static_cast<float>((props->m_Color >> 16) & 0xFF) / 255.f * brightness,
        static_cast<float>((props->m_Color >> 8) & 0xFF) / 255.f * brightness,
        static_cast<float>(props->m_Color & 0xFF) / 255.f * brightness,
        1.f
    };

    unsigned int index = m_SceneLightCount;
    for (unsigned int i = 0; i < m_SceneLightCount; ++i)
        if (m_SceneLights[i].m_Properties == light)
        {
            index = i;
            break;
        }

    if (!enabled)
    {
        if (index == m_SceneLightCount)
            return;
        if (m_SceneLights[index].m_Slot != 0)
            glDisable(static_cast<GLenum>(GL_LIGHT0 + m_SceneLights[index].m_Slot));
        m_SceneLights[index] = m_SceneLights[--m_SceneLightCount];
        RecomputeAmbientLight();
        return;
    }

    // Idempotent enable: an already-registered light keeps its slot.
    if (index != m_SceneLightCount || m_SceneLightCount >= 8)
        return;

    SceneLight& entry = m_SceneLights[m_SceneLightCount];
    entry.m_Properties = light;
    entry.m_Enabled = true;
    entry.m_Color[0] = color[0];
    entry.m_Color[1] = color[1];
    entry.m_Color[2] = color[2];

    // Native @0x45DBA0 folds ambient (type 0) and point (type 3) lights into
    // the scene's ambient term; directional (type 2) lights get device slots.
    if (type == 0 || type == 3)
    {
        entry.m_Slot = 0;
    }
    else if (type == 2)
    {
        unsigned int slot = 1;
        for (; slot < 8; ++slot)
        {
            bool taken = false;
            for (unsigned int i = 0; i < m_SceneLightCount; ++i)
                if (m_SceneLights[i].m_Slot == slot)
                {
                    taken = true;
                    break;
                }
            if (!taken)
                break;
        }
        if (slot >= 8)
            return;
        entry.m_Slot = slot;

        const GLenum glLight = static_cast<GLenum>(GL_LIGHT0 + slot);
        const float position[4] = {
            -props->m_Direction[0], -props->m_Direction[1], -props->m_Direction[2], 0.f
        };
        // Preserve the previous port behaviour (ambient == diffuse == colour):
        // the Dx9 ToggleLight is an empty TODO stub, so there is no reference
        // to arbitrate between ambient-only and diffuse-only.
        glLightfv(glLight, GL_AMBIENT, color);
        glLightfv(glLight, GL_DIFFUSE, color);
        glLightfv(glLight, GL_POSITION, position);
        glEnable(glLight);
    }
    else
    {
        return;
    }

    ++m_SceneLightCount;
    RecomputeAmbientLight();
}

void GfxInternal_OGL::RecomputeAmbientLight()
{
    if (!m_Context)
        return;

    float ambient[3] = { 0.f, 0.f, 0.f };
    bool anyAmbient = false;
    for (unsigned int i = 0; i < m_SceneLightCount; ++i)
    {
        if (m_SceneLights[i].m_Slot != 0 || !m_SceneLights[i].m_Enabled)
            continue;
        anyAmbient = true;
        for (unsigned int c = 0; c < 3; ++c)
            ambient[c] += m_SceneLights[i].m_Color[c];
    }
    for (float& value : ambient)
        value = std::max(0.f, std::min(1.f, value));

    const float ambient4[4] = { ambient[0], ambient[1], ambient[2], 1.f };
    const float black[4] = { 0.f, 0.f, 0.f, 1.f };
    glLightfv(GL_LIGHT0, GL_AMBIENT, ambient4);
    glLightfv(GL_LIGHT0, GL_DIFFUSE, black);
    glLightfv(GL_LIGHT0, GL_POSITION, black);
    if (anyAmbient)
        glEnable(GL_LIGHT0);
    else
        glDisable(GL_LIGHT0);
}

bool GfxInternal_OGL::GetLightStatus(const Light_Properties* light) const
{
    for (unsigned int i = 0; i < m_SceneLightCount; ++i)
        if (m_SceneLights[i].m_Properties == light)
            return m_SceneLights[i].m_Enabled;
    return false;
}

void GfxInternal_OGL::RemoveLightFromScene(const Light_Properties* light)
{
    // ToggleLight(false) removes the entry by swapping in the last one, so
    // re-check the same index instead of advancing.
    for (unsigned int i = 0; i < m_SceneLightCount; )
    {
        if (m_SceneLights[i].m_Properties == light)
            ToggleLight(light, false);
        else
            ++i;
    }
}

void GfxInternal_OGL::ToggleEnvironmentMap(bool enabled)
{
    m_EnvironmentMapEnabled = enabled;
}

void GfxInternal_OGL::SetEnvironmentMapCoef(float coefficient)
{
    m_EnvironmentMapCoefficient = coefficient;
}

void GfxInternal_OGL::DrawNoise(void* textureObject, float opacity, unsigned int blend)
{
    if (!m_Context || !m_ViewportResolution.x || !m_ViewportResolution.y)
        return;

    // Native @0x45C330 scrolls the noise UVs by a time accumulator and draws
    // a fullscreen quad with alpha = opacity. Blend 0 is additive, 1 alpha.
    m_NoiseScroll += 0.01f;
    if (m_NoiseScroll >= 1.f)
        m_NoiseScroll -= 1.f;

    const float width = static_cast<float>(m_ViewportResolution.x);
    const float height = static_cast<float>(m_ViewportResolution.y);
    const Vector2f tl(0.f, 0.f), bl(0.f, height), tr(width, 0.f), br(width, height);
    const Vector2f uvtl(m_NoiseScroll, m_NoiseScroll);
    const Vector2f uvbl(m_NoiseScroll, m_NoiseScroll + 1.f);
    const Vector2f uvtr(m_NoiseScroll + 1.f, m_NoiseScroll);
    const Vector2f uvbr(m_NoiseScroll + 1.f, m_NoiseScroll + 1.f);

    GLint src = GL_ONE, dst = GL_ZERO;
    glGetIntegerv(GL_BLEND_SRC, &src);
    glGetIntegerv(GL_BLEND_DST, &dst);
    const bool wasEnabled = glIsEnabled(GL_BLEND) == GL_TRUE;
    glEnable(GL_BLEND);
    if (blend == 0)
        glBlendFunc(GL_ONE, GL_ONE);
    else
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    const float alpha = std::max(0.f, std::min(1.f, opacity));
    RenderTexturedQuad2D(textureObject, tl, bl, tr, br,
                         uvtl, uvbl, uvtr, uvbr, ColorRGB{1.f, 1.f, 1.f, alpha});

    if (wasEnabled)
        glBlendFunc(static_cast<GLenum>(src), static_cast<GLenum>(dst));
    else
        glDisable(GL_BLEND);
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
    // D3D9 callers present separately after EndScene; swapping here would
    // consume two back buffers per frame.
}

bool GfxInternal_OGL::BeginScene()
{
    // The D3D9 method only resets error state; the GL backend has no
    // equivalent operation, so return success unconditionally.
    return true;
}

void GfxInternal_OGL::Present()
{
#ifdef PLATFORM_LINUX
    // Headless verification helper: TOD_SCREENSHOT=<path.ppm> writes one frame
    // at TOD_SCREENSHOT_FRAME (default 60); TOD_SCREENSHOT_2 does the same at
    // TOD_SCREENSHOT_FRAME_2 (default 300), so a single run can prove motion.
    // Capture before SwapBuffers: the back buffer holds the frame we just
    // rendered, whereas after the swap its contents are undefined.
    auto writeFrame = [](const char* path)
    {
        GLint viewport[4] = {};
        glGetIntegerv(GL_VIEWPORT, viewport);
        const int width = viewport[2];
        const int height = viewport[3];
        if (width <= 0 || height <= 0)
            return;

        std::vector<unsigned char> pixels(
            static_cast<std::size_t>(width) * height * 3);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, width, height, GL_RGB, GL_UNSIGNED_BYTE,
                     pixels.data());

        if (FILE* file = std::fopen(path, "wb"))
        {
            std::fprintf(file, "P6\n%d %d\n255\n", width, height);
            for (int y = height - 1; y >= 0; --y)
                std::fwrite(pixels.data() +
                                static_cast<std::size_t>(y) * width * 3,
                            1, static_cast<std::size_t>(width) * 3, file);
            std::fclose(file);
            std::fprintf(stderr, "[GfxInternal_OGL] wrote %s (%dx%d)\n",
                         path, width, height);
        }
    };

    static unsigned int frameNumber = 0;
    ++frameNumber;

    const char* frameEnv = std::getenv("TOD_SCREENSHOT_FRAME");
    const char* frameEnv2 = std::getenv("TOD_SCREENSHOT_FRAME_2");
    const unsigned int firstFrame = frameEnv ? (unsigned int)std::atoi(frameEnv) : 60u;
    const unsigned int secondFrame = frameEnv2 ? (unsigned int)std::atoi(frameEnv2) : 300u;

    if (frameNumber == firstFrame)
    {
        const char* path = std::getenv("TOD_SCREENSHOT");
        if (path && *path)
            writeFrame(path);
    }
    if (frameNumber == secondFrame)
    {
        const char* path = std::getenv("TOD_SCREENSHOT_2");
        if (path && *path)
            writeFrame(path);
    }
#endif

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
    m_ZBias = bias;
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
    const unsigned int stage = ActiveTextureStage();
    m_TextureStageStates[stage].mipMapping = enabled;
    ApplyTextureStageState(stage);
}

void GfxInternal_OGL::SetFilterMode(unsigned int mode)
{
    const unsigned int stage = ActiveTextureStage();
    m_TextureStageStates[stage].filterMode = mode ? 1u : 0u;
    ApplyTextureStageState(stage);
}

void GfxInternal_OGL::SetMipMapBias(float bias)
{
    const unsigned int stage = ActiveTextureStage();
    m_TextureStageStates[stage].mipMapBias = bias;
    ApplyTextureStageState(stage);
}

void GfxInternal_OGL::ApplyTextureStageState(unsigned int stage)
{
    if (stage >= 8)
        return;

    GLint previousActiveTexture = GL_TEXTURE0;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &previousActiveTexture);
    glActiveTexture(GL_TEXTURE0 + stage);

    const auto& state = m_TextureStageStates[stage];
    const GLint baseFilter = state.filterMode ? GL_LINEAR : GL_NEAREST;
    const GLint minFilter = !state.mipMapping ? baseFilter :
        (state.filterMode ? GL_LINEAR_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, baseFilter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, minFilter);
    glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_LOD_BIAS, state.mipMapBias);

    glActiveTexture(static_cast<GLenum>(previousActiveTexture));
}

void GfxInternal_OGL::SetTextureAddressMode(unsigned int mode, unsigned int index)
{
    if (index >= 8)
        return;

    m_TextureAddressModes[index] = mode;

    GLenum wrap = GL_REPEAT;
    switch (mode)
    {
    case 1: wrap = GL_CLAMP_TO_EDGE; break;
    case 2: wrap = GL_MIRRORED_REPEAT; break;
    case 3: wrap = GL_CLAMP_TO_BORDER; break;
    default: break;
    }

    GLint previousActiveTexture = GL_TEXTURE0;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &previousActiveTexture);
    glActiveTexture(GL_TEXTURE0 + index);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, static_cast<GLint>(wrap));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, static_cast<GLint>(wrap));
    glActiveTexture(static_cast<GLenum>(previousActiveTexture));
}

unsigned int GfxInternal_OGL::GetTextureAddressMode(unsigned int index) const
{
    return index < 8 ? m_TextureAddressModes[index] : 0;
}

void GfxInternal_OGL::SetTextureScroll(float scroll)
{
    if (!m_Context)
        return;

    GLint previousActiveTexture = GL_TEXTURE0;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &previousActiveTexture);
    glActiveTexture(GL_TEXTURE0);
    // D3D9 COUNT2 texture transform: a translation in the V coordinate.
    glMatrixMode(GL_TEXTURE);
    glLoadIdentity();
    if (scroll != 0.f)
        glTranslatef(0.f, scroll, 0.f);
    glMatrixMode(GL_MODELVIEW);
    glActiveTexture(static_cast<GLenum>(previousActiveTexture));
}

bool GfxInternal_OGL::GetMipMapping() const
{
    return m_TextureStageStates[ActiveTextureStage()].mipMapping;
}

unsigned int GfxInternal_OGL::GetFilterMode() const
{
    return m_TextureStageStates[ActiveTextureStage()].filterMode;
}

float GfxInternal_OGL::GetMipMapBias() const
{
    return m_TextureStageStates[ActiveTextureStage()].mipMapBias;
}

void GfxInternal_OGL::RenderLine2D(const Vector2f& start, const Vector2f& end,
                                   const ColorRGB& color)
{
    PixelSpaceOrtho ortho;
    glColor4f(color.r, color.g, color.b, color.a);
    glBegin(GL_LINES);
    glVertex2f(start.x, start.y);
    glVertex2f(end.x, end.y);
    glEnd();
}

void GfxInternal_OGL::RenderTriangle2D(const Vector2f& top, const Vector2f& bottomLeft,
                                       const Vector2f& bottomRight, const ColorRGB& color)
{
    PixelSpaceOrtho ortho;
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
    glVertex3f(br.x, br.y, br.z);
    glVertex3f(tr.x, tr.y, tr.z);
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

void GfxInternal_OGL::RenderQuad2D(const Vector2f& tl, const Vector2f& bl,
                                   const Vector2f& tr, const Vector2f& br,
                                   const ColorRGB& color)
{
    PixelSpaceOrtho ortho;
    glColor4f(color.r, color.g, color.b, color.a);
    glBegin(GL_QUADS);
    glVertex2f(tl.x, tl.y);
    glVertex2f(bl.x, bl.y);
    glVertex2f(br.x, br.y);
    glVertex2f(tr.x, tr.y);
    glEnd();
}

void GfxInternal_OGL::RenderTexturedQuad2D(void* textureObject,
                                           const Vector2f& tl, const Vector2f& bl,
                                           const Vector2f& tr, const Vector2f& br,
                                           const Vector2f& textl, const Vector2f& texbl,
                                           const Vector2f& textr, const Vector2f& texbr,
                                           const ColorRGB& color)
{
    if (!m_Context)
        return;

    auto* texture = static_cast<Texture_OGL*>(textureObject);

    // D3D9's RenderTexturedQuad2D_3 draws pre-transformed vertices in pixel
    // space with the origin at the top-left.
    PixelSpaceOrtho ortho;

    const bool depthWasEnabled = glIsEnabled(GL_DEPTH_TEST) == GL_TRUE;
    glDisable(GL_DEPTH_TEST);

    if (texture)
    {
        glEnable(GL_TEXTURE_2D);
        texture->Bind(0);
    }
    else
        glDisable(GL_TEXTURE_2D);

    glColor4f(color.r, color.g, color.b, color.a);
    glBegin(GL_QUADS);
    glTexCoord2f(textl.x, textl.y); glVertex2f(tl.x, tl.y);
    glTexCoord2f(texbl.x, texbl.y); glVertex2f(bl.x, bl.y);
    glTexCoord2f(texbr.x, texbr.y); glVertex2f(br.x, br.y);
    glTexCoord2f(textr.x, textr.y); glVertex2f(tr.x, tr.y);
    glEnd();

    glDisable(GL_TEXTURE_2D);

    if (depthWasEnabled)
        glEnable(GL_DEPTH_TEST);
}

void GfxInternal_OGL::RenderTexturedTriangle(void* textureObject,
                                             const Vector3f& tl, const Vector3f& bl,
                                             const Vector3f& br,
                                             const Vector2f& uvtl, const Vector2f& uvbl,
                                             const Vector2f& uvbr,
                                             const ColorRGB& colorTop,
                                             const ColorRGB& colorBL,
                                             const ColorRGB& colorBR)
{
    if (!m_Context)
        return;

    auto* texture = static_cast<Texture_OGL*>(textureObject);
    PixelSpaceOrtho ortho;
    const bool depthWasEnabled = glIsEnabled(GL_DEPTH_TEST) == GL_TRUE;
    const bool textureWasEnabled = glIsEnabled(GL_TEXTURE_2D) == GL_TRUE;
    const bool blendWasEnabled = glIsEnabled(GL_BLEND) == GL_TRUE;
    GLint blendSrc = GL_ONE, blendDst = GL_ZERO;
    glGetIntegerv(GL_BLEND_SRC, &blendSrc);
    glGetIntegerv(GL_BLEND_DST, &blendDst);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    if (texture)
    {
        glEnable(GL_TEXTURE_2D);
        texture->Bind(0);
    }
    else
        glDisable(GL_TEXTURE_2D);

    glBegin(GL_TRIANGLES);
    glColor4f(colorTop.r, colorTop.g, colorTop.b, colorTop.a);
    glTexCoord2f(uvtl.x, uvtl.y); glVertex2f(tl.x, tl.y);
    glColor4f(colorBL.r, colorBL.g, colorBL.b, colorBL.a);
    glTexCoord2f(uvbl.x, uvbl.y); glVertex2f(bl.x, bl.y);
    glColor4f(colorBR.r, colorBR.g, colorBR.b, colorBR.a);
    glTexCoord2f(uvbr.x, uvbr.y); glVertex2f(br.x, br.y);
    glEnd();

    glDisable(GL_TEXTURE_2D);
    if (textureWasEnabled)
        glEnable(GL_TEXTURE_2D);
    if (blendWasEnabled)
        glBlendFunc(static_cast<GLenum>(blendSrc), static_cast<GLenum>(blendDst));
    else
        glDisable(GL_BLEND);
    if (depthWasEnabled)
        glEnable(GL_DEPTH_TEST);
}

void GfxInternal_OGL::RenderTexturedTriangle3D(void* textureObject,
                                               const Vector3f& top, const Vector3f& bottomLeft,
                                               const Vector3f& bottomRight,
                                               const Vector2f& uvTop, const Vector2f& uvBL,
                                               const Vector2f& uvBR,
                                               const ColorRGB& colorTop, const ColorRGB& colorBL,
                                               const ColorRGB& colorBR)
{
    if (!m_Context)
        return;

    auto* texture = static_cast<Texture_OGL*>(textureObject);

    GLint previousActiveTexture = GL_TEXTURE0;
    GLint previousTexture = 0;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &previousActiveTexture);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousTexture);
    const bool textureWasEnabled = glIsEnabled(GL_TEXTURE_2D) == GL_TRUE;

    if (texture)
    {
        glEnable(GL_TEXTURE_2D);
        texture->Bind(0);
    }
    else
        glDisable(GL_TEXTURE_2D);

    // The D3D9 reference draws this with D3DPT_TRIANGLEFAN, top vertex first.
    glBegin(GL_TRIANGLE_FAN);
    glColor4f(colorTop.r, colorTop.g, colorTop.b, colorTop.a);
    glTexCoord2f(uvTop.x, uvTop.y); glVertex3f(top.x, top.y, top.z);
    glColor4f(colorBL.r, colorBL.g, colorBL.b, colorBL.a);
    glTexCoord2f(uvBL.x, uvBL.y); glVertex3f(bottomLeft.x, bottomLeft.y, bottomLeft.z);
    glColor4f(colorBR.r, colorBR.g, colorBR.b, colorBR.a);
    glTexCoord2f(uvBR.x, uvBR.y); glVertex3f(bottomRight.x, bottomRight.y, bottomRight.z);
    glEnd();

    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previousTexture));
    if (textureWasEnabled)
        glEnable(GL_TEXTURE_2D);
    else
        glDisable(GL_TEXTURE_2D);
    glActiveTexture(static_cast<GLenum>(previousActiveTexture));
}

void GfxInternal_OGL::DrawBrightness(float brightness)
{
    if (!m_Context || brightness == 1.0f)
        return;

    // Save the live pipeline state; the overlay must leave it untouched.
    GLint blendEquation = GL_FUNC_ADD;
    GLint blendSrc = GL_ONE, blendDst = GL_ZERO;
    glGetIntegerv(GL_BLEND_EQUATION, &blendEquation);
    glGetIntegerv(GL_BLEND_SRC, &blendSrc);
    glGetIntegerv(GL_BLEND_DST, &blendDst);
    const bool blendWasEnabled = glIsEnabled(GL_BLEND) == GL_TRUE;
    const bool depthWasEnabled = glIsEnabled(GL_DEPTH_TEST) == GL_TRUE;
    const bool lightingWasEnabled = glIsEnabled(GL_LIGHTING) == GL_TRUE;
    const bool textureWasEnabled = glIsEnabled(GL_TEXTURE_2D) == GL_TRUE;

    glDisable(GL_LIGHTING);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_TEXTURE_2D);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);

    const float width = static_cast<float>(m_ViewportResolution.x);
    const float height = static_cast<float>(m_ViewportResolution.y);
    if (brightness < 1.0f)
    {
        glBlendEquation(GL_FUNC_REVERSE_SUBTRACT);
        const float value = 1.0f - brightness;
        const ColorRGB color(value, value, value, 1.0f);
        RenderTriangle2D(Vector2f(0.0f, 0.0f), Vector2f(0.0f, height), Vector2f(width, height), color);
        RenderTriangle2D(Vector2f(0.0f, 0.0f), Vector2f(width, height), Vector2f(width, 0.0f), color);
    }
    else
    {
        glBlendEquation(GL_FUNC_ADD);
        const float value = brightness - 1.0f;
        const ColorRGB color(value, value, value, 1.0f);
        RenderTriangle2D(Vector2f(0.0f, 0.0f), Vector2f(0.0f, height), Vector2f(width, height), color);
        RenderTriangle2D(Vector2f(0.0f, 0.0f), Vector2f(width, height), Vector2f(width, 0.0f), color);
    }

    glBlendEquation(static_cast<GLenum>(blendEquation));
    glBlendFunc(static_cast<GLenum>(blendSrc), static_cast<GLenum>(blendDst));
    if (!blendWasEnabled)
        glDisable(GL_BLEND);
    if (depthWasEnabled)
        glEnable(GL_DEPTH_TEST);
    if (lightingWasEnabled)
        glEnable(GL_LIGHTING);
    if (textureWasEnabled)
        glEnable(GL_TEXTURE_2D);
}

void GfxInternal_OGL::DrawSaturation(float saturation)
{
    // Native @0x45AC00 guards with `sat != 1 && (sat > 1 || m_BlendOP)`.
    // OpenGL always provides the blend equation, so only 1.0 skips here.
    if (!m_Context || saturation == 1.0f)
        return;

    GLint blendEquation = GL_FUNC_ADD;
    GLint blendSrc = GL_ONE, blendDst = GL_ZERO;
    glGetIntegerv(GL_BLEND_EQUATION, &blendEquation);
    glGetIntegerv(GL_BLEND_SRC, &blendSrc);
    glGetIntegerv(GL_BLEND_DST, &blendDst);
    const bool blendWasEnabled = glIsEnabled(GL_BLEND) == GL_TRUE;
    const bool depthWasEnabled = glIsEnabled(GL_DEPTH_TEST) == GL_TRUE;
    const bool lightingWasEnabled = glIsEnabled(GL_LIGHTING) == GL_TRUE;
    const bool textureWasEnabled = glIsEnabled(GL_TEXTURE_2D) == GL_TRUE;

    glDisable(GL_LIGHTING);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_TEXTURE_2D);
    glEnable(GL_BLEND);
    glBlendFunc(GL_DST_COLOR, GL_ONE);

    const float width = static_cast<float>(m_ViewportResolution.x);
    const float height = static_cast<float>(m_ViewportResolution.y);
    const float value = 1.0f - saturation;
    const ColorRGB color(value, value, value, 1.0f);

    if (saturation <= 1.0f)
        glBlendEquation(GL_FUNC_REVERSE_SUBTRACT);
    else
        glBlendEquation(GL_FUNC_ADD);
    RenderTriangle2D(Vector2f(0.0f, 0.0f), Vector2f(0.0f, height), Vector2f(width, height), color);
    RenderTriangle2D(Vector2f(0.0f, 0.0f), Vector2f(width, height), Vector2f(width, 0.0f), color);

    glBlendEquation(static_cast<GLenum>(blendEquation));
    glBlendFunc(static_cast<GLenum>(blendSrc), static_cast<GLenum>(blendDst));
    if (!blendWasEnabled)
        glDisable(GL_BLEND);
    if (depthWasEnabled)
        glEnable(GL_DEPTH_TEST);
    if (lightingWasEnabled)
        glEnable(GL_LIGHTING);
    if (textureWasEnabled)
        glEnable(GL_TEXTURE_2D);
}

void GfxInternal_OGL::RenderTriangle(const Vector3f& top, const Vector3f& bottomLeft,
                                     const Vector3f& bottomRight, const ColorRGB& color)
{
    glColor4f(color.r, color.g, color.b, color.a);
    glBegin(GL_TRIANGLES);
    glVertex3f(top.x, top.y, top.z);
    glVertex3f(bottomLeft.x, bottomLeft.y, bottomLeft.z);
    glVertex3f(bottomRight.x, bottomRight.y, bottomRight.z);
    glEnd();
}

void GfxInternal_OGL::RenderLine(const Vector3f& start, const Vector3f& end,
                                 const ColorRGB& color)
{
    glColor4f(color.r, color.g, color.b, color.a);
    glBegin(GL_LINES);
    glVertex3f(start.x, start.y, start.z);
    glVertex3f(end.x, end.y, end.z);
    glEnd();
}

void GfxInternal_OGL::ApplyModelView()
{
    if (!m_Context)
        return;
    // D3D row-vector composition: world transform first, then view transform.
    const DirectX::XMMATRIX modelView = DirectX::XMMatrixMultiply(m_WorldMatrix, m_ViewMatrix);
    LoadGlMatrix(GL_MODELVIEW, modelView);
}

void GfxInternal_OGL::SetWorldMatrix(const DirectX::XMMATRIX& matrix)
{
    m_WorldMatrix = matrix;
    ApplyModelView();
}

void GfxInternal_OGL::SetViewMatrix(const DirectX::XMMATRIX& matrix)
{
    m_ViewMatrix = matrix;
    ApplyModelView();
}

void GfxInternal_OGL::SetProjection(float fov, float aspectRatio, float nearPlane,
                                    float farPlane)
{
    if (!m_Context)
        return;

    // Source-derived from GfxInternal_Dx9::SetProjection: the engine applies a
    // 0.75 scale to the vertical FOV and offsets the near plane by the Z bias.
    const float fovRadians = static_cast<float>(
        std::atan2(std::tan(0.017453292f * fov * 0.5f * 0.75f), 1.0f)) * 2.0f;
    const float adjustedNear = (static_cast<float>(m_ZBias) * 0.001f + 1.0f) * nearPlane;
    const float viewportAspect = m_ViewportResolution.y != 0
        ? (static_cast<float>(m_ViewportResolution.x) / static_cast<float>(m_ViewportResolution.y))
        : 1.0f;
    const float aspect = aspectRatio != 0.0f ? viewportAspect / aspectRatio : viewportAspect;

    m_ProjectionMatrix = DirectX::XMMatrixPerspectiveFovLH(fovRadians, aspect,
                                                           adjustedNear, farPlane);
    LoadGlMatrix(GL_PROJECTION, m_ProjectionMatrix);
}

void GfxInternal_OGL::DrawIndexedMesh(const void* vertexData, unsigned int stride,
                                      unsigned int fvf, const unsigned short* indices,
                                      unsigned int indexCount, int primitiveTypeIndex)
{
    if (!m_Context || !vertexData || !indices || indexCount == 0)
        return;

    const MeshArrayState state =
        BindMeshArrays(static_cast<const char*>(vertexData), stride, fvf);

    // Until the fixed-function light rig is ported the submitted meshes carry
    // no usable per-vertex colour, so draw them with the engine's current
    // colour (white) instead of an unlit black.
    // Environment-map coefficient folds into the mesh tint (native sets the
    // D3D texture factor to coef for the reflection stage).
    const float tint = m_EnvironmentMapEnabled
        ? std::max(0.f, std::min(1.f, m_EnvironmentMapCoefficient)) : 1.f;
    // CmdCall pushes/pops GL_TEXTURE_BIT, so stage state set by the envmap
    // commands does not survive to draw time. Apply the stored coefficient
    // here; disable the vertex colour array so glColor is not overridden.
    if (m_EnvironmentMapEnabled && state.color)
        glDisableClientState(GL_COLOR_ARRAY);
    glColor4f(tint, tint, tint, 1.f);

    // Environment map: stage 1 samples the reflection vector generated in eye
    // space (D3D9 uses TCI_CAMERASPACEREFLECTIONVECTOR with a texture matrix).
    // The enable bits are not covered by CmdCall's glPushAttrib(GL_TEXTURE_BIT),
    // so scope them to this draw and restore them afterwards.
    bool stagedEnvMap = false;
    bool texGenSWasEnabled = false;
    bool texGenTWasEnabled = false;
    bool stage1TextureWasEnabled = false;
    if (m_EnvironmentMapEnabled)
    {
        GLint stage1Texture = 0;
        glActiveTexture(GL_TEXTURE1);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &stage1Texture);
        if (stage1Texture != 0)
        {
            stagedEnvMap = true;
            texGenSWasEnabled = glIsEnabled(GL_TEXTURE_GEN_S) == GL_TRUE;
            texGenTWasEnabled = glIsEnabled(GL_TEXTURE_GEN_T) == GL_TRUE;
            stage1TextureWasEnabled = glIsEnabled(GL_TEXTURE_2D) == GL_TRUE;
            glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
            glTexGeni(GL_S, GL_TEXTURE_GEN_MODE, GL_REFLECTION_MAP);
            glTexGeni(GL_T, GL_TEXTURE_GEN_MODE, GL_REFLECTION_MAP);
            glEnable(GL_TEXTURE_GEN_S);
            glEnable(GL_TEXTURE_GEN_T);
            glEnable(GL_TEXTURE_2D);
        }
        glActiveTexture(GL_TEXTURE0);
    }

    glDrawElements(PrimitiveMode(primitiveTypeIndex), static_cast<GLsizei>(indexCount),
                   GL_UNSIGNED_SHORT, indices);
    UnbindMeshArrays(state);

    if (stagedEnvMap)
    {
        glActiveTexture(GL_TEXTURE1);
        if (!texGenTWasEnabled)
            glDisable(GL_TEXTURE_GEN_T);
        if (!texGenSWasEnabled)
            glDisable(GL_TEXTURE_GEN_S);
        if (!stage1TextureWasEnabled)
            glDisable(GL_TEXTURE_2D);
        glActiveTexture(GL_TEXTURE0);
    }

#ifdef PLATFORM_LINUX
    if (std::getenv("TOD_RENDER_DEBUG"))
    {
        static int traces = 0;
        if (traces++ < 6)
            std::fprintf(stderr, "[ogl] DrawIndexed count=%u prim=%d err=0x%x\n",
                         indexCount, primitiveTypeIndex, glGetError());
    }
#endif
}

void GfxInternal_OGL::DrawPrimitiveMesh(const void* vertexData, unsigned int vertexCount,
                                        unsigned int stride, unsigned int fvf,
                                        int primitiveTypeIndex)
{
    if (!m_Context || !vertexData || vertexCount == 0)
        return;

    const MeshArrayState state =
        BindMeshArrays(static_cast<const char*>(vertexData), stride, fvf);
    glDrawArrays(PrimitiveMode(primitiveTypeIndex), 0, static_cast<GLsizei>(vertexCount));
    UnbindMeshArrays(state);
}
#endif
