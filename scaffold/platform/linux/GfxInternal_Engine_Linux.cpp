// Linux engine-facing GfxInternal bridge.
// This preserves the decompiled class interface and forwards the supported
// window, render-state and framebuffer commands to the SDL2/OpenGL backend.
#include "GfxInternal.h"
#include "GfxInternal_OGL.h"
#include "Texture.h"
#include "Light.h"
#include "../../gfx/Texture_OGL.h"
#include "Timer.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <vector>

bool GfxInternal::WideScreen = false;
bool GfxInternal::FSAA = false;
float GfxInternal::RatioXY = 1.0f;
float GfxInternal::_A3A064 = 0.0f;
DirectX::XMMATRIX GfxInternal::_A3A268 = DirectX::XMMatrixIdentity();
GfxInternal* g_GfxInternal = nullptr;

namespace
{
    ScreenResolution EmptyResolution{0, 0};

    bool HasRenderer()
    {
        return g_GfxInternal_OGL && g_GfxInternal_OGL->Context();
    }

    // D3D9 FVF bits (the Linux shim does not define them).
    constexpr unsigned int kD3DFVF_XYZ     = 0x002u;
    constexpr unsigned int kD3DFVF_XYZRHW  = 0x004u;
    constexpr unsigned int kD3DFVF_NORMAL  = 0x010u;
    constexpr unsigned int kD3DFVF_DIFFUSE = 0x040u;
    constexpr unsigned int kD3DFVF_TEX1    = 0x100u;
    constexpr unsigned int kD3DFVF_TEX2    = 0x200u;

    // Linear reader for RenderList::m_ParamsArray. The upstream Pop* helpers
    // read from the tail of the buffer, which is inconsistent with the order
    // in which the Submit* helpers push parameters; this reader follows the
    // push order instead.
    struct RenderCursor
    {
        const int* params;
        unsigned int index;

        int Int() { return params[index++]; }
        unsigned int UInt() { return static_cast<unsigned int>(params[index++]); }
        float Float()
        {
            float value;
            std::memcpy(&value, &params[index], sizeof(value));
            ++index;
            return value;
        }
        bool Bool() { return params[index++] != 0; }
        Vector2f Vec2()
        {
            const float x = Float();
            const float y = Float();
            return Vector2f(x, y);
        }
        Vector3f Vec3()
        {
            const float x = Float();
            const float y = Float();
            const float z = Float();
            return Vector3f(x, y, z);
        }
        ColorRGB Color()
        {
            const float r = Float();
            const float g = Float();
            const float b = Float();
            const float a = Float();
            return ColorRGB(r, g, b, a);
        }
        void Skip(unsigned int count) { index += count; }
    };

    // ---- PUSH/POP render-state stack -------------------------------------
    // Push commands carry no parameters (except ENABLELIGHT's light pointer):
    // at replay time they snapshot live state and the matching pop restores
    // it. The Windows stack (g_RenderBuffer) is global for the whole pass, so
    // this one is too (CMD_CALL recursion must share it).
    struct RenderStateEntry
    {
        unsigned int command;
        int          ints[10];
        float        floats[8];
        float        matrix[16];
    };

    constexpr unsigned int kMaxRenderStateDepth = 128;
    RenderStateEntry g_RenderStateStack[kMaxRenderStateDepth];
    unsigned int g_RenderStateDepth = 0;

    void ResetRenderStateStack()
    {
        g_RenderStateDepth = 0;
    }

    // States with no OpenGL representation stay on the stack (push/pop remain
    // balanced) and are reported once per command instead of aborting the list.
    void LogNoOpStateOnce(RenderList::RenderCommand command)
    {
        static bool logged[RenderList::CMD_POP_PS2_SETGUARDBAND + 1] = {};
        const unsigned int index = static_cast<unsigned int>(command);
        if (index > RenderList::CMD_POP_PS2_SETGUARDBAND || logged[index])
            return;
        logged[index] = true;
        std::fprintf(stderr,
                     "[GfxInternal] render state command %u has no OpenGL representation; keeping the stack balanced\n",
                     index);
    }

    void CaptureRenderState(RenderList::RenderCommand command, RenderCursor& cursor)
    {
        if (g_RenderStateDepth >= kMaxRenderStateDepth)
        {
            std::fprintf(stderr, "[GfxInternal] render state stack overflow\n");
            return;
        }

        RenderStateEntry& entry = g_RenderStateStack[g_RenderStateDepth++];
        entry = RenderStateEntry{};
        entry.command = static_cast<unsigned int>(command);

        switch (command)
        {
        case RenderList::CMD_PUSH_MODELMATRIX:
            glGetFloatv(GL_MODELVIEW_MATRIX, entry.matrix);
            break;
        case RenderList::CMD_PUSH_TEXTURE:
            for (int stage = 0; stage < 2; ++stage)
            {
                glActiveTexture(GL_TEXTURE0 + stage);
                glGetIntegerv(GL_TEXTURE_BINDING_2D, &entry.ints[stage * 2]);
                entry.ints[stage * 2 + 1] = glIsEnabled(GL_TEXTURE_2D) ? 1 : 0;
            }
            glActiveTexture(GL_TEXTURE0);
            break;
        case RenderList::CMD_PUSH_ENABLELIGHTING:
            entry.ints[0] = glIsEnabled(GL_LIGHTING) ? 1 : 0;
            break;
        case RenderList::CMD_PUSH_ENABLELIGHT:
            // Light pointer is a render-list parameter; capture its status so
            // the pop can restore it (Dx9 pushes GetLightStatus()).
            entry.ints[0] = cursor.Int();
            entry.ints[1] = g_GfxInternal_OGL->GetLightStatus(
                reinterpret_cast<const Light_Properties*>(
                    static_cast<intptr_t>(entry.ints[0]))) ? 1 : 0;
            break;
        case RenderList::CMD_PUSH_ZWRITE:
            {
                GLboolean enabled = GL_TRUE;
                glGetBooleanv(GL_DEPTH_WRITEMASK, &enabled);
                entry.ints[0] = enabled;
            }
            break;
        case RenderList::CMD_PUSH_ZTEST:
            entry.ints[0] = glIsEnabled(GL_DEPTH_TEST) ? 1 : 0;
            break;
        case RenderList::CMD_PUSH_FOG:
            entry.ints[0] = glIsEnabled(GL_FOG) ? 1 : 0;
            break;
        case RenderList::CMD_PUSH_FOGPROPERTIES:
            glGetIntegerv(GL_FOG_MODE, &entry.ints[0]);
            glGetFloatv(GL_FOG_COLOR, entry.floats);
            glGetFloatv(GL_FOG_START, &entry.floats[4]);
            glGetFloatv(GL_FOG_END, &entry.floats[5]);
            glGetFloatv(GL_FOG_DENSITY, &entry.floats[6]);
            break;
        case RenderList::CMD_PUSH_FILTER:
            // Capture the backend's tracked stage state, not raw GL: the pop
            // must go back through the backend so both stay consistent.
            entry.ints[0] = static_cast<int>(g_GfxInternal_OGL->GetFilterMode());
            break;
        case RenderList::CMD_PUSH_CULLMODE:
            entry.ints[0] = glIsEnabled(GL_CULL_FACE) ? 1 : 0;
            glGetIntegerv(GL_CULL_FACE_MODE, &entry.ints[1]);
            break;
        case RenderList::CMD_PUSH_ZBIAS:
            entry.ints[0] = glIsEnabled(GL_POLYGON_OFFSET_FILL) ? 1 : 0;
            glGetFloatv(GL_POLYGON_OFFSET_FACTOR, &entry.floats[0]);
            glGetFloatv(GL_POLYGON_OFFSET_UNITS, &entry.floats[1]);
            break;
        case RenderList::CMD_PUSH_BLENDMODE:
            glGetIntegerv(GL_BLEND_SRC_RGB, &entry.ints[0]);
            glGetIntegerv(GL_BLEND_DST_RGB, &entry.ints[1]);
            glGetIntegerv(GL_BLEND_SRC_ALPHA, &entry.ints[2]);
            glGetIntegerv(GL_BLEND_DST_ALPHA, &entry.ints[3]);
            break;
        case RenderList::CMD_PUSH_VIEWPORT:
            glGetIntegerv(GL_VIEWPORT, entry.ints);
            break;
        case RenderList::CMD_PUSH_PROJECTION:
            glGetFloatv(GL_PROJECTION_MATRIX, entry.matrix);
            break;
        case RenderList::CMD_PUSH_MIPMAPBIAS:
            entry.floats[0] = g_GfxInternal_OGL->GetMipMapBias();
            break;
        case RenderList::CMD_PUSH_MIPMAPPING:
            entry.ints[0] = g_GfxInternal_OGL->GetMipMapping() ? 1 : 0;
            break;
        case RenderList::CMD_PUSH_TEXTUREADDRESSMODE:
            entry.ints[0] = static_cast<int>(g_GfxInternal_OGL->GetTextureAddressMode(0));
            entry.ints[1] = static_cast<int>(g_GfxInternal_OGL->GetTextureAddressMode(1));
            break;
        case RenderList::CMD_PUSH_ALPHACHANNEL:
            entry.ints[0] = glIsEnabled(GL_BLEND) ? 1 : 0;
            break;
        case RenderList::CMD_PUSH_SETALPHATESTTHRESHHOLD:
            glGetFloatv(GL_ALPHA_TEST_REF, &entry.floats[0]);
            break;
        case RenderList::CMD_PUSH_ENABLEALPHATEST:
            entry.ints[0] = glIsEnabled(GL_ALPHA_TEST) ? 1 : 0;
            break;
        case RenderList::CMD_PUSH_RENDERTARGET:
            glGetIntegerv(GL_FRAMEBUFFER_BINDING_EXT, &entry.ints[0]);
            glGetIntegerv(GL_VIEWPORT, &entry.ints[1]);
            entry.ints[5] = static_cast<int>(g_GfxInternal_OGL->m_ViewportResolution.x);
            entry.ints[6] = static_cast<int>(g_GfxInternal_OGL->m_ViewportResolution.y);
            break;
        case RenderList::CMD_PUSH_ENVIRONMENTMAP:
            entry.ints[0] = g_GfxInternal_OGL->GetEnvironmentMapEnabled() ? 1 : 0;
            break;
        case RenderList::CMD_PUSH_ENVIRONMENTMAPCOEF:
            entry.floats[0] = g_GfxInternal_OGL->GetEnvironmentMapCoefficient();
            break;
        case RenderList::CMD_PUSH_BRIGHTNESS:
        case RenderList::CMD_PUSH_OPACITY:
        case RenderList::CMD_PUSH_PS2_SETGUARDBAND:
        default:
            // No queryable OpenGL representation; the pop is a no-op.
            LogNoOpStateOnce(command);
            break;
        }
    }

    void ApplyRenderState(RenderList::RenderCommand command, RenderCursor& cursor)
    {
        if (g_RenderStateDepth == 0)
        {
            std::fprintf(stderr, "[GfxInternal] render state pop without push\n");
            if (command == RenderList::CMD_POP_ENABLELIGHT)
                cursor.Int();
            return;
        }

        const RenderStateEntry& entry = g_RenderStateStack[--g_RenderStateDepth];
        switch (command)
        {
        case RenderList::CMD_POP_MODELMATRIX:
            glMatrixMode(GL_MODELVIEW);
            glLoadMatrixf(entry.matrix);
            break;
        case RenderList::CMD_POP_TEXTURE:
            for (int stage = 0; stage < 2; ++stage)
            {
                glActiveTexture(GL_TEXTURE0 + stage);
                glBindTexture(GL_TEXTURE_2D, (GLuint)entry.ints[stage * 2]);
                if (entry.ints[stage * 2 + 1])
                    glEnable(GL_TEXTURE_2D);
                else
                    glDisable(GL_TEXTURE_2D);
            }
            glActiveTexture(GL_TEXTURE0);
            break;
        case RenderList::CMD_POP_ENABLELIGHTING:
            g_GfxInternal_OGL->EnableLighting(entry.ints[0] != 0);
            break;
        case RenderList::CMD_POP_ENABLELIGHT:
            {
                const auto* light = reinterpret_cast<const Light_Properties*>(
                    static_cast<intptr_t>(cursor.Int()));
                g_GfxInternal_OGL->ToggleLight(light, entry.ints[1] != 0);
            }
            break;
        case RenderList::CMD_POP_ZWRITE:
            g_GfxInternal_OGL->EnableZWrite(entry.ints[0] != 0);
            break;
        case RenderList::CMD_POP_ZTEST:
            g_GfxInternal_OGL->EnableZTest(entry.ints[0] != 0);
            break;
        case RenderList::CMD_POP_FOG:
            g_GfxInternal_OGL->EnableFog(entry.ints[0] != 0);
            break;
        case RenderList::CMD_POP_FOGPROPERTIES:
            g_GfxInternal_OGL->SetFogProperties(
                (unsigned int)entry.ints[0],
                ColorRGB(entry.floats[0], entry.floats[1], entry.floats[2], entry.floats[3]),
                entry.floats[4], entry.floats[5], entry.floats[6]);
            break;
        case RenderList::CMD_POP_FILTER:
            g_GfxInternal_OGL->SetFilterMode(static_cast<unsigned int>(entry.ints[0]));
            break;
        case RenderList::CMD_POP_CULLMODE:
            if (entry.ints[0])
                g_GfxInternal_OGL->SetCullMode(entry.ints[1] == GL_FRONT ? 2 : 1);
            else
                g_GfxInternal_OGL->SetCullMode(0);
            break;
        case RenderList::CMD_POP_ZBIAS:
            g_GfxInternal_OGL->SetZBias(
                entry.ints[0] ? (unsigned int)(-entry.floats[1]) : 0);
            break;
        case RenderList::CMD_POP_BLENDMODE:
            // glBlendFuncSeparate is not declared by this GL shim; the RGB
            // factors are the ones the backend's SetBlendMode sets.
            glBlendFunc((GLenum)entry.ints[0], (GLenum)entry.ints[1]);
            break;
        case RenderList::CMD_POP_VIEWPORT:
            g_GfxInternal_OGL->SetViewport(
                entry.ints[0], entry.ints[1], entry.ints[2], entry.ints[3]);
            break;
        case RenderList::CMD_POP_PROJECTION:
            glMatrixMode(GL_PROJECTION);
            glLoadMatrixf(entry.matrix);
            glMatrixMode(GL_MODELVIEW);
            break;
        case RenderList::CMD_POP_MIPMAPBIAS:
            g_GfxInternal_OGL->SetMipMapBias(entry.floats[0]);
            break;
        case RenderList::CMD_POP_MIPMAPPING:
            g_GfxInternal_OGL->SetMipMapping(entry.ints[0] != 0);
            break;
        case RenderList::CMD_POP_TEXTUREADDRESSMODE:
            // Dx9 pops in reverse push order: stage 1 first, then stage 0.
            g_GfxInternal_OGL->SetTextureAddressMode(
                static_cast<unsigned int>(entry.ints[1]), 1);
            g_GfxInternal_OGL->SetTextureAddressMode(
                static_cast<unsigned int>(entry.ints[0]), 0);
            break;
        case RenderList::CMD_POP_ALPHACHANNEL:
            g_GfxInternal_OGL->EnableAlphaChannel(entry.ints[0] != 0);
            break;
        case RenderList::CMD_POP_SETALPHATESTTHRESHHOLD:
            g_GfxInternal_OGL->SetAlphaTestThreshold(entry.floats[0]);
            break;
        case RenderList::CMD_POP_ENABLEALPHATEST:
            g_GfxInternal_OGL->EnableAlphaTest(entry.ints[0] != 0);
            break;
        case RenderList::CMD_POP_RENDERTARGET:
            glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, static_cast<GLuint>(entry.ints[0]));
            g_GfxInternal_OGL->SetViewport(
                entry.ints[1], entry.ints[2], entry.ints[3], entry.ints[4]);
            g_GfxInternal_OGL->m_ViewportResolution.x = static_cast<unsigned int>(entry.ints[5]);
            g_GfxInternal_OGL->m_ViewportResolution.y = static_cast<unsigned int>(entry.ints[6]);
            break;
        case RenderList::CMD_POP_ENVIRONMENTMAP:
            g_GfxInternal_OGL->ToggleEnvironmentMap(entry.ints[0] != 0);
            break;
        case RenderList::CMD_POP_ENVIRONMENTMAPCOEF:
            g_GfxInternal_OGL->SetEnvironmentMapCoef(entry.floats[0]);
            break;
        case RenderList::CMD_POP_BRIGHTNESS:
        case RenderList::CMD_POP_OPACITY:
        case RenderList::CMD_POP_PS2_SETGUARDBAND:
        default:
            LogNoOpStateOnce(command);
            break;
        }
    }

    DirectX::XMMATRIX ReadModelMatrix(RenderCursor& cursor)
    {
        // RenderList::PushModelMatrix writes 4 rows x 3 columns; reconstruct
        // the fourth column (0, 0, 0, 1) exactly as PopMatrix does.
        DirectX::XMFLOAT4X4 values{};
        for (unsigned int row = 0; row < 4; ++row)
        {
            values.m[row][0] = cursor.Float();
            values.m[row][1] = cursor.Float();
            values.m[row][2] = cursor.Float();
            values.m[row][3] = (row == 3) ? 1.0f : 0.0f;
        }
        return DirectX::XMLoadFloat4x4(&values);
    }

    void DrawMeshBuffer(const MeshBuffer* meshBuffer)
    {
        if (!meshBuffer || !g_GfxInternal_OGL)
            return;

        const VertexBuffer* vertexBuffer = meshBuffer->GetVertexBuffer();
        const IndexBuffer* indexBuffer = meshBuffer->GetIndexBuffer();
        if (!vertexBuffer || !indexBuffer || !vertexBuffer->m_BufferPtr || !indexBuffer->m_BufferPtr)
            return;

        g_GfxInternal_OGL->DrawIndexedMesh(
            vertexBuffer->m_BufferPtr,
            static_cast<unsigned int>(vertexBuffer->m_Stride),
            static_cast<unsigned int>(vertexBuffer->m_FVF),
            reinterpret_cast<const unsigned short*>(indexBuffer->m_BufferPtr),
            indexBuffer->m_TotalIndicies,
            indexBuffer->m_PrimitiveTypeIndex);
    }

    void DrawVertexBuffer(const VertexBuffer* vertexBuffer, unsigned int startVertex,
                          unsigned int primitiveCount)
    {
        if (!vertexBuffer || !vertexBuffer->m_BufferPtr || !g_GfxInternal_OGL)
            return;

        // GfxInternal_Dx9::RenderVertexBuffer draws a triangle list.
        const unsigned int stride = static_cast<unsigned int>(vertexBuffer->m_Stride);
        const char* base = vertexBuffer->m_BufferPtr + startVertex * stride;
        g_GfxInternal_OGL->DrawPrimitiveMesh(
            base, primitiveCount * 3u, stride,
            static_cast<unsigned int>(vertexBuffer->m_FVF), 1);
    }

    bool ExecuteRenderList(RenderList& list, int depth);
}

RenderLayer::RenderLayer(const Vector3f& bufferSize)
    : FrameResolution(bufferSize),
      FrameBufferPtr(nullptr),
      _f10(nullptr),
      _f14(1),
      ViewMatrix(DirectX::XMMatrixIdentity()),
      MatrixUnk(DirectX::XMMatrixIdentity()),
      _f98(0),
      MatrixUnk_1(DirectX::XMMatrixIdentity()),
      _fDC(0),
      ViewportResolution_1{0, 0},
      ViewportResolution_2{static_cast<unsigned int>(std::max(0.0f, bufferSize.x)),
                           static_cast<unsigned int>(std::max(0.0f, bufferSize.y))},
      ClearFlags(0),
      ClearColor(0.0f, 0.0f, 0.0f, 1.0f)
{
    ProjectionMatrixParams.Fov = 70.0f;
    ProjectionMatrixParams.XYRatio = 1.0f;
    ProjectionMatrixParams.NearClip = 1.0f;
    ProjectionMatrixParams.FarClip = 1000.0f;
}

GfxInternal::GfxInternal(const Vector2<unsigned int>& resolution,
                         unsigned int unused1, unsigned int unused2,
                         unsigned int fsaa, unsigned int buffersCount,
                         unsigned int unk1, const Vector3<float>* buffersDimens)
    : m_RenderBufferEmpty(false),
      m_CheckerboardTextures(),
      m_MeshBuffer(nullptr),
      m_Mesh(nullptr),
      m_RenderBufferTotal(buffersCount),
      field_20(static_cast<int>(unk1)),
      m_RenderLayers(nullptr),
      m_TimeDelta(0.0f),
      m_TimeStart(Timer::GetMilliseconds()),
      m_FramesRendered(0),
      field_34(0),
      field_35(1),
      m_Time_1(0.0f),
      m_SceneCallback(nullptr),
      m_FrameEndTime(static_cast<INT64>(__rdtsc()))
{
    const ScreenResolution renderSize = resolution.x && resolution.y ? resolution : ScreenResolution(800, 600);
    g_GfxInternal = this;
    g_GfxInternal_OGL = new GfxInternal_OGL(renderSize, unused1, unused2, fsaa, 0);

    if (buffersCount == 0)
        return;

    m_RenderLayers = std::allocator<RenderLayer>{}.allocate(buffersCount);
    for (unsigned int i = 0; i < buffersCount; ++i)
    {
        const Vector3f size = buffersDimens ? buffersDimens[i] : Vector3f(0.0f, 0.0f, 0.0f);
        ::new (static_cast<void*>(&m_RenderLayers[i])) RenderLayer(size);
        m_RenderLayers[i].ViewportResolution_2 = renderSize;
    }
}

GfxInternal::~GfxInternal()
{
    if (m_RenderLayers)
    {
        for (unsigned int i = 0; i < m_RenderBufferTotal; ++i)
            m_RenderLayers[i].~RenderLayer();
        std::allocator<RenderLayer>{}.deallocate(m_RenderLayers, m_RenderBufferTotal);
    }
    delete g_GfxInternal_OGL;
    if (g_GfxInternal == this)
        g_GfxInternal = nullptr;
}

void GfxInternal::Render(Surface*, const bool shouldRender, int first, int last)
{
    ++m_FramesRendered;
    if (!HasRenderer())
        return;

    g_GfxInternal_OGL->BeginScene();
    if (shouldRender && m_RenderBufferTotal != 0)
    {
        ResetRenderStateStack();
        const int begin = first < 0 ? 0 : first;
        const int end = last < 0 ? static_cast<int>(m_RenderBufferTotal) - 1 : last;
        ExecuteRenderBuffer(begin, end, 0);
    }
    CallSceneCallback();
    g_GfxInternal_OGL->Present();
    _41F950();
    m_TimeDelta = static_cast<float>(Timer::GetMilliseconds() - m_TimeStart) * 0.001f;
    m_TimeStart = Timer::GetMilliseconds();
}

void GfxInternal::CallSceneCallback()
{
    if (!m_SceneCallback)
        return;

    // Native @0x420BA0: pace the 60 Hz frame deadline from the previous
    // frame's end timestamp; the scene callback is pumped in phases
    // 0 (wait begins), 1 (pump; a non-zero result stops it) and 2 (wait ends).
    constexpr float FrameTimeMs = 16.666666f; // 1000 / 60 (@9B396C)

    const INT64 frameInterval =
        (INT64)((double)Timer::ClockGetCyclesMilliseconds() * FrameTimeMs);
    const INT64 callbackMargin =
        (INT64)((double)Timer::ClockGetCyclesMilliseconds() * m_Time_1);

    const INT64 startTime = (INT64)__rdtsc();
    INT64 nextFrameTime = frameInterval - (startTime - m_FrameEndTime);
    // Normalize to the next frame boundary; guards an uncalibrated timer.
    while (frameInterval > 0 && nextFrameTime < 0)
        nextFrameTime += frameInterval;
    nextFrameTime += startTime;

    INT64 currentTime = (INT64)__rdtsc();
    if (nextFrameTime - currentTime < callbackMargin)
        return;

    m_SceneCallback(0);

    currentTime = (INT64)__rdtsc();
    if (nextFrameTime - currentTime >= callbackMargin)
    {
        while (!m_SceneCallback(1))
        {
            currentTime = (INT64)__rdtsc();
            if (nextFrameTime - currentTime < callbackMargin)
                break;
        }
    }

    m_SceneCallback(2);
}

void GfxInternal::SetClearColorForBufferIndex(const ColorRGB& color, int index)
{
    if (!m_RenderLayers || m_RenderBufferTotal == 0)
        return;
    if (index >= 0 && static_cast<unsigned int>(index) < m_RenderBufferTotal)
        m_RenderLayers[index].ClearColor = color;
    else if (index == -1)
        for (unsigned int i = 0; i < m_RenderBufferTotal; ++i)
            m_RenderLayers[i].ClearColor = color;
}

void GfxInternal::SetClearFlagsForBufferIndex(unsigned int flags, int index)
{
    if (!m_RenderLayers || m_RenderBufferTotal == 0)
        return;
    if (index >= 0 && static_cast<unsigned int>(index) < m_RenderBufferTotal)
        m_RenderLayers[index].ClearFlags = flags;
    else if (index == -1)
        for (unsigned int i = 0; i < m_RenderBufferTotal; ++i)
            m_RenderLayers[i].ClearFlags = flags;
}

void GfxInternal::SetRenderBufferIsEmpty(bool empty)
{
    m_RenderBufferEmpty = empty;
}

void GfxInternal::PrepareForNewLevel()
{
    _41F950();
}

void GfxInternal::DumpScreenShot(Surface*) const
{
    // Screenshot readback is not implemented by the Linux backend yet.
}

ScreenResolution& GfxInternal::GetScreenResolution(ScreenResolution& resolution) const
{
    resolution = HasRenderer() ? g_GfxInternal_OGL->m_ViewportResolution : EmptyResolution;
    return resolution;
}

bool GfxInternal::IsScreenResolutionAvailable(unsigned int width, unsigned int height) const
{
    return width > 0 && height > 0;
}

void GfxInternal::SetBufferRenderBufferPointerByIndex(unsigned int index, FrameBuffer* buffer)
{
    if (m_RenderLayers && index < m_RenderBufferTotal)
        m_RenderLayers[index].FrameBufferPtr = buffer;
}

void GfxInternal::_41F950()
{
    if (!m_RenderLayers)
        return;
    for (unsigned int i = 0; i < m_RenderBufferTotal; ++i)
    {
        FrameBuffer* buffer = m_RenderLayers[i]._f10;
        //  Port-side cycle cap (upstream 3518d7643; ExecuteRenderBuffer
        //  chainGuard precedent): a malformed double-submit can self-loop
        //  a layer list; never spin forever here.
        unsigned int chainGuard = 0;
        while (buffer && chainGuard < 100000)
        {
            buffer->m_Flags.m_FlagBits._5 = false;
            buffer = buffer->field_58;
            ++chainGuard;
        }
        m_RenderLayers[i]._f10 = nullptr;
    }
}

void GfxInternal::ExecuteRenderBuffer(int first, int last, int)
{
    if (!HasRenderer() || !m_RenderLayers || first > last)
        return;

    const int begin = std::max(0, first);
    const int end = std::min(last, static_cast<int>(m_RenderBufferTotal) - 1);
    for (int i = begin; i <= end; ++i)
    {
        RenderLayer& layer = m_RenderLayers[i];
        if (!layer._f10 && !layer.ClearFlags)
            continue;

        const auto& origin = layer.ViewportResolution_1;
        const auto& size = layer.ViewportResolution_2;
        if (size.x > 0 && size.y > 0)
            g_GfxInternal_OGL->SetViewport(origin.x, origin.y, size.x, size.y);
        if (layer.ClearFlags)
            g_GfxInternal_OGL->Clear(static_cast<unsigned char>(layer.ClearFlags), layer.ClearColor);

        g_GfxInternal_OGL->SetViewMatrix(layer.ViewMatrix);
        g_GfxInternal_OGL->SetProjection(layer.ProjectionMatrixParams.Fov,
                                         layer.ProjectionMatrixParams.XYRatio,
                                         layer.ProjectionMatrixParams.NearClip,
                                         layer.ProjectionMatrixParams.FarClip);

        // Native @0x421530 executes the layer's registered command lists in
        // the order push-state (+0x18), draw-state (+0x2c), then the
        // framebuffer chain, then pop-state (+0x40).
        if (layer.FrameBufferPtr)
        {
            layer.FrameBufferPtr->ExecuteRenderCommand(layer.FrameBufferPtr->m_RenderBuffer[1]);
            layer.FrameBufferPtr->ExecuteRenderCommand(layer.FrameBufferPtr->m_RenderBuffer[0]);
        }

        if (field_35 && layer.FrameResolution.x == 2)
        {
            // Front-to-back by priority before drawing the chain.
            std::vector<FrameBuffer*> renderBuffers;
            for (FrameBuffer* buffer = layer._f10; buffer && renderBuffers.size() < 64;
                 buffer = buffer->field_58)
                renderBuffers.push_back(buffer);

            std::sort(renderBuffers.begin(), renderBuffers.end(),
                [](FrameBuffer* lhs, FrameBuffer* rhs) { return lhs->field_54 > rhs->field_54; });

            for (FrameBuffer* buffer : renderBuffers)
                buffer->CmdCall();
        }
        else
        {
            // GfxInternal::_41F8F0 links each new FrameBuffer in front of the
            // previous one (field_58), so render the newest buffer first.
            unsigned int chainGuard = 0;
            for (FrameBuffer* buffer = layer._f10; buffer && chainGuard < 64;
                 buffer = buffer->field_58, ++chainGuard)
                buffer->CmdCall();
        }

        if (layer.FrameBufferPtr)
            layer.FrameBufferPtr->ExecuteRenderCommand(layer.FrameBufferPtr->m_RenderBuffer[2]);
    }
}

namespace
{
    void DrawTextQuad(const Texture* texture, const Vector2f (&positions)[4],
                      const Vector2f (&uvs)[4], const ColorRGB& color)
    {
        if (!texture || !texture->m_Texture)
            return;

        // Glyphs are screen-space quads. Scene lighting must not dim them.
        const bool lightingEnabled = glIsEnabled(GL_LIGHTING) == GL_TRUE;
        if (lightingEnabled)
            glDisable(GL_LIGHTING);

        g_GfxInternal_OGL->RenderTexturedQuad2D(
            texture->m_Texture, positions[0], positions[1], positions[2], positions[3],
            uvs[0], uvs[1], uvs[2], uvs[3], color);

        if (lightingEnabled)
            glEnable(GL_LIGHTING);
    }

    // Env-gated render-command statistics (TOD_RENDER_TRACE=1). Counts every
    // command the engine submits so a capture can be matched against what the
    // OGL bridge actually received; printed once at exit.
    unsigned int s_RenderCmdCounts[128] = {};
    unsigned int s_QuadTotal = 0, s_QuadNoTextureObject = 0, s_QuadNoTextureData = 0, s_QuadDrawable = 0;
    bool s_RenderTraceEnabled = false;
    bool s_RenderTraceRegistered = false;

    // One-time dump of a bound texture's size and average colour, to tell a
    // missing draw apart from a black/empty texture upload.
    void LogTextureInfo(Texture_OGL* texture, const float left, const float top,
                        const float right, const float bottom)
    {
        static Texture_OGL* logged[12] = {};
        static unsigned int loggedCount = 0;
        for (unsigned int i = 0; i < loggedCount; ++i)
            if (logged[i] == texture)
                return;
        if (loggedCount >= 12)
            return;
        logged[loggedCount++] = texture;

        const unsigned int w = texture->Width(), h = texture->Height();
        if (!w || !h || static_cast<unsigned long long>(w) * h > 4u * 1024u * 1024u)
        {
            std::fprintf(stderr, "[render] tex %p %ux%u (readback skipped) quad=(%.0f,%.0f)-(%.0f,%.0f)\n",
                (void*)texture, w, h, left, top, right, bottom);
            return;
        }

        std::vector<unsigned char> pixels(static_cast<size_t>(w) * h * 4);
        glBindTexture(GL_TEXTURE_2D, texture->Handle());
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        unsigned long long r = 0, g = 0, b = 0, a = 0;
        for (size_t i = 0; i < pixels.size(); i += 4)
        {
            r += pixels[i]; g += pixels[i + 1]; b += pixels[i + 2]; a += pixels[i + 3];
        }
        const size_t n = pixels.size() / 4;
        std::fprintf(stderr,
            "[render] tex %p %ux%u avg=(%llu,%llu,%llu,%llu) quad=(%.0f,%.0f)-(%.0f,%.0f)\n",
            (void*)texture, w, h, r / n, g / n, b / n, a / n, left, top, right, bottom);
    }

    void DumpRenderCmdCounts()
    {
        for (int i = 0; i < 128; ++i)
            if (s_RenderCmdCounts[i])
                std::fprintf(stderr, "[render] cmd %d: %u\n", i, s_RenderCmdCounts[i]);
        std::fprintf(stderr,
            "[render] quad2d_3 total=%u noTexObj=%u noTexData=%u drawable=%u\n",
            s_QuadTotal, s_QuadNoTextureObject, s_QuadNoTextureData, s_QuadDrawable);
    }

    bool ExecuteRenderList(RenderList& list, int depth)
    {
        if (!g_GfxInternal_OGL || !list.m_ParamsArray || list.m_CurrentParamIndex == 0)
            return true;

        if (!s_RenderTraceRegistered)
        {
            s_RenderTraceRegistered = true;
            s_RenderTraceEnabled = std::getenv("TOD_RENDER_TRACE") != nullptr;
            if (s_RenderTraceEnabled)
                std::atexit(DumpRenderCmdCounts);
        }

        RenderCursor cursor{list.m_ParamsArray, 0};
        const unsigned int end = list.m_CurrentParamIndex;
        const Texture* textTexture = nullptr;
        const Texture* shadowTexture = nullptr;
        ColorRGB textColor{ 1.f, 1.f, 1.f, 1.f };

        while (true)
        {
            // A producer/consumer word-count mismatch shows up as the cursor
            // stepping past the end of the list. Stop instead of reading the
            // next buffer's words as a command.
            if (cursor.index == end)
                break;
            if (cursor.index > end)
            {
                std::fprintf(stderr,
                             "[GfxInternal] render command list overran its parameters (%u > %u)\n",
                             cursor.index, end);
                return false;
            }

            const unsigned int commandIndex = cursor.index;
            const RenderList::RenderCommand command =
                static_cast<RenderList::RenderCommand>(cursor.Int());
            if (s_RenderTraceEnabled)
                ++s_RenderCmdCounts[command < 128 ? command : 127];

            if (command >= RenderList::CMD_PUSH_MODELMATRIX &&
                command <= RenderList::CMD_PUSH_PS2_SETGUARDBAND)
            {
                CaptureRenderState(command, cursor);
                continue;
            }
            if (command >= RenderList::CMD_POP_MODELMATRIX &&
                command <= RenderList::CMD_POP_PS2_SETGUARDBAND)
            {
                ApplyRenderState(command, cursor);
                continue;
            }

            switch (command)
            {
            case RenderList::CMD_SETMODELMATRIX:
                g_GfxInternal_OGL->SetWorldMatrix(ReadModelMatrix(cursor));
                break;
            case RenderList::CMD_SETCURRENTTEXTURE:
                {
                    const auto* texture = reinterpret_cast<const Texture*>(static_cast<intptr_t>(cursor.Int()));
                    const unsigned int stage = cursor.UInt();
                    if (stage > 1)
                        break;
                    const auto* nativeTexture = texture
                        ? static_cast<const Texture_OGL*>(texture->m_Texture) : nullptr;
                    glActiveTexture(GL_TEXTURE0 + stage);
                    if (nativeTexture && nativeTexture->Handle())
                    {
                        nativeTexture->Bind();
                        // Stage 1 is the environment-map stage; it is enabled
                        // only for the duration of the mesh draw.
                        if (stage == 0)
                            glEnable(GL_TEXTURE_2D);
                    }
                    else
                    {
                        glBindTexture(GL_TEXTURE_2D, 0);
                        if (stage == 0)
                            glDisable(GL_TEXTURE_2D);
                    }
                    glActiveTexture(GL_TEXTURE0);
                }
                break;
            case RenderList::CMD_SETTEXTURESCROLL:
                {
                    // FrameBuffer::SubmitSetTextureScrollCommand(float, int).
                    const float scroll = cursor.Float();
                    cursor.Int(); // texture/stage selector
                    g_GfxInternal_OGL->SetTextureScroll(scroll);
                }
                break;
            case RenderList::CMD_ENABLEENVIRONMENTMAP:
                g_GfxInternal_OGL->ToggleEnvironmentMap(cursor.Bool());
                break;
            case RenderList::CMD_SETENVIRONMENTMAPCOEF:
                g_GfxInternal_OGL->SetEnvironmentMapCoef(cursor.Float());
                break;
            case RenderList::CMD_RENDERTRIANGLE:
                {
                    const Vector3f top = cursor.Vec3();
                    const Vector3f bottomLeft = cursor.Vec3();
                    const Vector3f bottomRight = cursor.Vec3();
                    const ColorRGB color = cursor.Color();
                    g_GfxInternal_OGL->RenderTriangle(top, bottomLeft, bottomRight, color);
                }
                break;
            case RenderList::CMD_RENDERTRIANGLE_2:
                {
                    const Vector3f top = cursor.Vec3();
                    const Vector3f bottomLeft = cursor.Vec3();
                    const Vector3f bottomRight = cursor.Vec3();
                    cursor.Skip(12); // three per-vertex colours (unused)
                    g_GfxInternal_OGL->RenderTriangle(top, bottomLeft, bottomRight,
                                                      ColorRGB(1.0f, 1.0f, 1.0f, 1.0f));
                }
                break;
            case RenderList::CMD_RENDERTEXTUREDTRIANGLE:
                {
                    const Texture* texture =
                        reinterpret_cast<const Texture*>(static_cast<intptr_t>(cursor.Int()));
                    const Vector3f top = cursor.Vec3();
                    const Vector3f bottomLeft = cursor.Vec3();
                    const Vector3f bottomRight = cursor.Vec3();
                    const Vector2f uvTop = cursor.Vec2();
                    const Vector2f uvBL = cursor.Vec2();
                    const Vector2f uvBR = cursor.Vec2();
                    const ColorRGB colorTop = cursor.Color();
                    const ColorRGB colorBL = cursor.Color();
                    const ColorRGB colorBR = cursor.Color();
                    g_GfxInternal_OGL->RenderTexturedTriangle3D(
                        texture ? texture->m_Texture : nullptr,
                        top, bottomLeft, bottomRight, uvTop, uvBL, uvBR,
                        colorTop, colorBL, colorBR);
                }
                break;
            case RenderList::CMD_RENDERQUAD:
                {
                    const Vector3f topLeft = cursor.Vec3();
                    const Vector3f bottomLeft = cursor.Vec3();
                    const Vector3f topRight = cursor.Vec3();
                    const Vector3f bottomRight = cursor.Vec3();
                    const ColorRGB color = cursor.Color();
                    g_GfxInternal_OGL->RenderQuad(topLeft, bottomLeft, topRight, bottomRight, color);
                }
                break;
            case RenderList::CMD_RENDERLINE:
                {
                    const Vector3f start = cursor.Vec3();
                    const Vector3f finish = cursor.Vec3();
                    const ColorRGB color = cursor.Color();
                    g_GfxInternal_OGL->RenderLine(start, finish, color);
                }
                break;
            case RenderList::CMD_RENDERLINE2D:
                {
                    const Vector2f start = cursor.Vec2();
                    const Vector2f finish = cursor.Vec2();
                    const ColorRGB color = cursor.Color();
                    g_GfxInternal_OGL->RenderLine2D(start, finish, color);
                }
                break;
            case RenderList::CMD_RENDERTRIANGLE2D:
                {
                    const Vector2f top = cursor.Vec2();
                    const Vector2f bottomLeft = cursor.Vec2();
                    const Vector2f bottomRight = cursor.Vec2();
                    const ColorRGB color = cursor.Color();
                    g_GfxInternal_OGL->RenderTriangle2D(top, bottomLeft, bottomRight, color);
                }
                break;
            case RenderList::CMD_RENDERQUAD2D:
                {
                    const Vector2f topLeft = cursor.Vec2();
                    const Vector2f bottomLeft = cursor.Vec2();
                    const Vector2f topRight = cursor.Vec2();
                    const Vector2f bottomRight = cursor.Vec2();
                    const ColorRGB color = cursor.Color();
                    g_GfxInternal_OGL->RenderQuad2D(topLeft, bottomLeft, topRight, bottomRight, color);
                }
                break;
            case RenderList::CMD_RENDERQUAD2D_2:
                cursor.Skip(24);
                break;
            case RenderList::CMD_RENDERTEXTUREDQUAD2D_1:
                cursor.Skip(9);
                break;
            case RenderList::CMD_RENDERTEXTUREDQUAD2D_2:
                cursor.Skip(13);
                break;
            case RenderList::CMD_RENDERTEXTUREDQUAD2D_3:
                {
                    const Texture* texture =
                        reinterpret_cast<const Texture*>(static_cast<intptr_t>(cursor.Int()));
                    const Vector2f tl = cursor.Vec2();
                    const Vector2f bl = cursor.Vec2();
                    const Vector2f tr = cursor.Vec2();
                    const Vector2f br = cursor.Vec2();
                    const Vector2f textl = cursor.Vec2();
                    const Vector2f texbl = cursor.Vec2();
                    const Vector2f textr = cursor.Vec2();
                    const Vector2f texbr = cursor.Vec2();
                    const ColorRGB color = cursor.Color();
                    if (s_RenderTraceEnabled)
                    {
                        ++s_QuadTotal;
                        if (!texture)
                            ++s_QuadNoTextureObject;
                        else if (!texture->m_Texture)
                            ++s_QuadNoTextureData;
                        else
                        {
                            ++s_QuadDrawable;
                            if (s_QuadDrawable <= 3)
                                std::fprintf(stderr,
                                    "[render] quad tex=%p tl=(%.1f,%.1f) br=(%.1f,%.1f) a=%.2f\n",
                                    (void*)texture->m_Texture, tl.x, tl.y, br.x, br.y, color.a);
                            LogTextureInfo(static_cast<Texture_OGL*>(texture->m_Texture),
                                           tl.x, tl.y, br.x, br.y);
                        }
                    }
                    g_GfxInternal_OGL->RenderTexturedQuad2D(
                        texture ? texture->m_Texture : nullptr,
                        tl, bl, tr, br, textl, texbl, textr, texbr, color);
                }
                break;
            case RenderList::CMD_RENDERFULLSCREENTEXTURE:
                {
                    // Native GfxInternal_Dx9::RenderFullscreenTexture @0x45D940
                    // builds a 4:3 rectangle from the display resolution and
                    // calls RenderTexturedQuad2D_1 with unit UVs.
                    const Texture* texture =
                        reinterpret_cast<const Texture*>(static_cast<intptr_t>(cursor.Int()));
                    const ScreenResolution& res = g_GfxInternal_OGL->m_ViewportResolution;
                    if (texture && texture->m_Texture && res.x && res.y)
                    {
                        const float scaleX = static_cast<float>(res.x) * 0.00125f;
                        const float scaleY = g_GfxInternal->WideScreen
                            ? static_cast<float>(res.y) * 0.0022222223f : scaleX;
                        const Vector2f size(scaleX * 800.f, scaleY * 600.f);
                        const Vector2f top((static_cast<float>(res.x) - size.x) * 0.5f,
                                           (static_cast<float>(res.y) - size.y) * 0.5f);
                        const Vector2f tl(top.x, top.y);
                        const Vector2f bl(top.x, top.y + size.y);
                        const Vector2f tr(top.x + size.x, top.y);
                        const Vector2f br(top.x + size.x, top.y + size.y);

                        // Native RenderTexturedQuad2D_2 @0x45C610 derives the
                        // UV scale from m_Resolution / m_SurfaceSize.y.
                        const float denom = texture->m_SurfaceSize.y
                            ? static_cast<float>(texture->m_SurfaceSize.y) : 1.f;
                        const Vector2f uv(static_cast<float>(texture->m_Resolution.x) / denom,
                                          static_cast<float>(texture->m_Resolution.y) / denom);
                        g_GfxInternal_OGL->RenderTexturedQuad2D(
                            texture->m_Texture, tl, bl, tr, br,
                            { 0.f, 0.f }, { 0.f, uv.y }, { uv.x, uv.y }, { uv.x, 0.f },
                            { 1.f, 1.f, 1.f, 1.f });
                    }
                }
                break;
            case RenderList::CMD_DRAWNOISE:
                {
                    const Texture* noise = reinterpret_cast<const Texture*>(
                        static_cast<intptr_t>(cursor.Int()));
                    const float opacity = cursor.Float();
                    const unsigned int blend = cursor.UInt();
                    g_GfxInternal_OGL->SetMipMapping(false);
                    g_GfxInternal_OGL->DrawNoise(
                        noise ? noise->m_Texture : nullptr, opacity, blend);
                    g_GfxInternal_OGL->SetMipMapping(true);
                }
                break;
            case RenderList::CMD_DRAWBRIGHTNESS:
                g_GfxInternal_OGL->SetMipMapping(false);
                g_GfxInternal_OGL->DrawBrightness(cursor.Float());
                g_GfxInternal_OGL->SetMipMapping(true);
                break;
            case RenderList::CMD_DRAWSATURATION:
                g_GfxInternal_OGL->SetMipMapping(false);
                g_GfxInternal_OGL->DrawSaturation(cursor.Float());
                g_GfxInternal_OGL->SetMipMapping(true);
                break;
            // The OGL backend has no light-bleeding or vignette pass yet, but
            // the native producer does emit both (FrameBuffer::Submit*Command
            // @0x434080 / @0x4340E0), so consume their exact parameter words
            // instead of aborting the rest of the frame.
            case RenderList::CMD_DRAWLIGHTBLEEDING:
                cursor.Float(); // light bleeding
                break;
            case RenderList::CMD_DRAWVIGNETTE:
                {
                    // Binary @0x4340E0 pushes: texture, intensity, colour
                    // (r,g,b), shape, size - seven words. The decompiled
                    // SubmitDrawVignetteCommand is missing the texture push.
                    cursor.Int();   // texture
                    cursor.Float(); // intensity
                    cursor.Skip(3); // colour r,g,b (not alpha)
                    cursor.Float(); // shape
                    cursor.Float(); // size
                }
                break;
            // TODO: CMD_DRAWVIGNETTE is not implemented; its native geometry
            // (PORT_NOTES section 131) is not reconstructed.
            case RenderList::CMD_RENDERVERTEXBUFFER:
                {
                    const VertexBuffer* vertexBuffer =
                        reinterpret_cast<const VertexBuffer*>(static_cast<intptr_t>(cursor.Int()));
                    const unsigned int startVertex = cursor.UInt();
                    const unsigned int primitiveCount = cursor.UInt();
                    DrawVertexBuffer(vertexBuffer, startVertex, primitiveCount);
                }
                break;
            case RenderList::CMD_RENDERMESHBUFFER:
                {
                    const MeshBuffer* meshBuffer =
                        reinterpret_cast<const MeshBuffer*>(static_cast<intptr_t>(cursor.Int()));
                    DrawMeshBuffer(meshBuffer);
                }
                break;
            case RenderList::CMD_RENDERMESHCOLORBUFFER:
                cursor.Skip(1);
                break;
            case RenderList::CMD_STARTCHARACTERRENDER:
            case RenderList::CMD_ENDCHARACTERRENDER:
                break;
            case RenderList::CMD_RENDERSKINNEDMESHBUFFER:
                {
                    const SkinnedMeshBuffer* skinned =
                        reinterpret_cast<const SkinnedMeshBuffer*>(static_cast<intptr_t>(cursor.Int()));
                    if (skinned)
                        DrawMeshBuffer(skinned->m_MeshBuffer);
                }
                break;
            case RenderList::CMD_SETBONEMATRIX:
                cursor.Skip(13);
                break;
            case RenderList::CMD_BEGINTEXT:
                {
                    cursor.Int(); // text length (unused by the OGL backend)
                    textTexture = reinterpret_cast<const Texture*>(
                        static_cast<intptr_t>(cursor.Int()));
                    textColor.r = cursor.Float();
                    textColor.g = cursor.Float();
                    textColor.b = cursor.Float();
                    textColor.a = cursor.Float();
                }
                break;
            case RenderList::CMD_RENDERTEXT:
                {
                    const Vector2f positions[] = {
                        cursor.Vec2(), cursor.Vec2(), cursor.Vec2(), cursor.Vec2()
                    };
                    const Vector2f uvs[] = { { 0.f, 0.f }, { 0.f, 1.f }, { 1.f, 0.f }, { 1.f, 1.f } };
                    cursor.Int(); // per-vertex colour flag
                    DrawTextQuad(textTexture, positions, uvs, textColor);
                }
                break;
            case RenderList::CMD_RENDERTEXT2:
                {
                    Vector2f pos[4];
                    Vector2f uv[4];
                    for (Vector2f& point : pos)
                        point = cursor.Vec2();
                    for (Vector2f& coord : uv)
                        coord = cursor.Vec2();
                    cursor.Int(); // per-vertex colour flag
                    DrawTextQuad(textTexture, pos, uv, textColor);
                }
                break;
            case RenderList::CMD_ENDTEXT:
                textTexture = nullptr;
                break;
            case RenderList::CMD_BEGINSHADOW:
                shadowTexture = reinterpret_cast<const Texture*>(
                    static_cast<intptr_t>(cursor.Int()));
                g_GfxInternal_OGL->SetMipMapping(false);
                break;
            case RenderList::CMD_RENDERSHADOW:
                {
                    const Vector3f top = cursor.Vec3();
                    const Vector3f bl = cursor.Vec3();
                    const Vector3f br = cursor.Vec3();
                    const Vector2f uvtl = cursor.Vec2();
                    const Vector2f uvbl = cursor.Vec2();
                    const Vector2f uvbr = cursor.Vec2();
                    // Native @0x453F20 packs each float into the alpha byte of
                    // a white vertex colour (D3DTA_DIFFUSE alpha).
                    auto alpha = [](float value)
                    {
                        return std::max(0.f, std::min(1.f, value));
                    };
                    const ColorRGB cTop{ 1.f, 1.f, 1.f, alpha(cursor.Float()) };
                    const ColorRGB cBL{ 1.f, 1.f, 1.f, alpha(cursor.Float()) };
                    const ColorRGB cBR{ 1.f, 1.f, 1.f, alpha(cursor.Float()) };
                    g_GfxInternal_OGL->RenderTexturedTriangle(
                        shadowTexture ? shadowTexture->m_Texture : nullptr,
                        top, bl, br, uvtl, uvbl, uvbr, cTop, cBL, cBR);
                }
                break;
            case RenderList::CMD_ENDSHADOW:
                shadowTexture = nullptr;
                g_GfxInternal_OGL->SetMipMapping(true);
                break;
            case RenderList::CMD_CALL:
                {
                    FrameBuffer* buffer =
                        reinterpret_cast<FrameBuffer*>(static_cast<intptr_t>(cursor.Int()));
                    if (buffer && depth < 8)
                        buffer->CmdCall();
                }
                break;
            case RenderList::CMD_ENABLELIGHTING:
                g_GfxInternal_OGL->EnableLighting(cursor.Bool());
                break;
            case RenderList::CMD_ENABLELIGHT:
                {
                    const Light_Properties* light = reinterpret_cast<const Light_Properties*>(
                        static_cast<intptr_t>(cursor.Int()));
                    const bool enabled = cursor.Bool();
                    g_GfxInternal_OGL->ToggleLight(light, enabled);
                }
                break;
            case RenderList::CMD_ENABLEZWRITE:
                g_GfxInternal_OGL->EnableZWrite(cursor.Bool());
                break;
            case RenderList::CMD_ENABLEZTEST:
                g_GfxInternal_OGL->EnableZTest(cursor.Bool());
                break;
            case RenderList::CMD_ENABLEFOG:
                g_GfxInternal_OGL->EnableFog(cursor.Bool());
                break;
            case RenderList::CMD_SETFOGPROPERTIES:
                {
                    const unsigned int mode = cursor.UInt();
                    const ColorRGB color = cursor.Color();
                    const float start = cursor.Float();
                    const float finish = cursor.Float();
                    g_GfxInternal_OGL->SetFogProperties(mode, color, start, finish, 0.0f);
                }
                break;
            case RenderList::CMD_SETFILTERMODE:
                g_GfxInternal_OGL->SetFilterMode(cursor.UInt());
                break;
            case RenderList::CMD_SETCULLMODE:
                g_GfxInternal_OGL->SetCullMode(cursor.UInt());
                break;
            case RenderList::CMD_SETZBIAS:
                g_GfxInternal_OGL->SetZBias(cursor.UInt());
                break;
            case RenderList::CMD_SETBLENDMODE:
                g_GfxInternal_OGL->SetBlendMode(cursor.UInt());
                break;
            case RenderList::CMD_SETOPACITY:
                cursor.Skip(1);
                break;
            case RenderList::CMD_SETVIEWPORT:
                {
                    const int x = cursor.Int();
                    const int y = cursor.Int();
                    const int width = cursor.Int();
                    const int height = cursor.Int();
                    g_GfxInternal_OGL->SetViewport(x, y, width, height);
                }
                break;
            case RenderList::CMD_SETPROJECTION:
                {
                    const float fov = cursor.Float();
                    const float aspect = cursor.Float();
                    const float nearPlane = cursor.Float();
                    const float farPlane = cursor.Float();
                    g_GfxInternal_OGL->SetProjection(fov, aspect, nearPlane, farPlane);
                }
                break;
            case RenderList::CMD_SETMIPMAPBIAS:
                g_GfxInternal_OGL->SetMipMapBias(cursor.Float());
                break;
            case RenderList::CMD_ENABLEMIPMAPPING:
                g_GfxInternal_OGL->SetMipMapping(cursor.Bool());
                break;
            case RenderList::CMD_SETTEXTUREADDRESSMODE:
                {
                    // SubmitSetTextureAddressModeCommand(a1, a2) pushes
                    // (a2, a1); the Dx9 executor calls
                    // SetTextureAddressMode(a2, a1) = (mode, stage index).
                    const unsigned int mode = cursor.UInt();
                    const unsigned int index = cursor.UInt();
                    g_GfxInternal_OGL->SetTextureAddressMode(mode, index);
                }
                break;
            case RenderList::CMD_SETRENDERTARGET:
                {
                    Texture* texture =
                        reinterpret_cast<Texture*>(static_cast<intptr_t>(cursor.Int()));
                    // Engine textures have no GL object on Linux; create the
                    // colour texture lazily the first time one is targeted.
                    if (texture && !texture->m_Texture &&
                        texture->m_SurfaceSize.x && texture->m_SurfaceSize.y)
                    {
                        auto* target = new Texture_OGL();
                        if (target->Create(texture->m_SurfaceSize.x,
                                           texture->m_SurfaceSize.y, nullptr))
                            texture->m_Texture = target;
                        else
                            delete target;
                    }
                    g_GfxInternal_OGL->SetRenderTarget(
                        texture ? texture->m_Texture : nullptr);
                }
                break;
            case RenderList::CMD_ENABLEALPHACHANNEL:
                g_GfxInternal_OGL->EnableAlphaChannel(cursor.Bool());
                break;
            case RenderList::CMD_SETALPHATESTTHRESHHOLD:
                g_GfxInternal_OGL->SetAlphaTestThreshold(cursor.Float());
                break;
            case RenderList::CMD_ENABLEALPHATEST:
                g_GfxInternal_OGL->EnableAlphaTest(cursor.Bool());
                break;
            // Particle commands: consume exactly the parameters the submit
            // helpers push so a particle list cannot abort the rest of the
            // frame. No OGL particle rendering exists yet (PORT_NOTES §154).
            case RenderList::CMD_SETAXISALIGN:
            case RenderList::CMD_SETPARTICLE:
            case RenderList::CMD_ENDPARTICLESYSTEM:
            case RenderList::CMD_SETPARTICLESIZE:
            case RenderList::CMD_SETPARTICLEALIGN:
            case RenderList::CMD_SETPARTICLECOLOR:
            case RenderList::CMD_SETPARTICLEOPACITY:
                cursor.Skip(1);
                break;
            case RenderList::CMD_BEGINPARTICLESYSTEM:
                break;
            case RenderList::CMD_SETPARTICLEORIENT:
                cursor.Skip(4);
                break;
            case RenderList::CMD_RENDERPARTICLE:
                cursor.Skip(3);
                break;
            default:
                std::fprintf(stderr,
                             "[GfxInternal] unsupported render command %u at index %u; stopping list\n",
                             static_cast<unsigned int>(command), commandIndex);
                return false;
            }
        }

        return true;
    }
}

void FrameBuffer::CmdCall()
{
    m_Flags.m_FlagBits._5 = 0;

    if (!HasRenderer())
        return;

    // A framebuffer starts without a material and keeps texture state across
    // its three lists. Restore the caller's texture state at the boundary.
    glPushAttrib(GL_TEXTURE_BIT);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glDisable(GL_TEXTURE_2D);
    ExecuteRenderCommand(m_RenderBuffer[1]);
    ExecuteRenderCommand(m_RenderBuffer[0]);
    ExecuteRenderCommand(m_RenderBuffer[2]);
    glPopAttrib();
}

void FrameBuffer::ExecuteRenderCommand(RenderList& buf) const
{
    ExecuteRenderList(buf, 0);
}

FrameBuffer* GfxInternal::_41F8F0(FrameBuffer* buffer, unsigned int index)
{
    if (!m_RenderLayers || index >= m_RenderBufferTotal)
        return nullptr;
    FrameBuffer* previous = m_RenderLayers[index]._f10;
    //  Port-side self-loop guard (upstream 3518d7643): resubmitting the
    //  current head would link it to itself and spin _41F950 forever.
    if (previous == buffer)
        return nullptr;
    m_RenderLayers[index]._f10 = buffer;
    return previous;
}

void GfxInternal::CreateCheckerboardTextures()
{
    // Texture fallback generation is deferred until the engine texture path is
    // wired to Texture_OGL.
}

void GfxInternal::GetRenderLayerViewMatrix(DirectX::XMMATRIX& matrix, unsigned int index) const
{
    matrix = m_RenderLayers && index < m_RenderBufferTotal
        ? m_RenderLayers[index].ViewMatrix
        : DirectX::XMMatrixIdentity();
}

void GfxInternal::_420390()
{
    // The original hidden mesh uses the D3D9 MeshBuffer path.
}

void GfxInternal::GetBackBufferResolution(ScreenResolution& resolution, unsigned int index) const
{
    if (m_RenderLayers && index < m_RenderBufferTotal)
        resolution = m_RenderLayers[index].ViewportResolution_1;
    else
        resolution = GetScreenResolution(resolution);
}

const ScreenResolution& GfxInternal::GetViewportResolution() const
{
    return HasRenderer() ? g_GfxInternal_OGL->m_ViewportResolution : EmptyResolution;
}

void GfxInternal::SetBufferProjectionMatrixParams(float fov, float ratio, float nearClip,
                                                  float farClip, int32_t index)
{
    if (!m_RenderLayers)
        return;
    const auto set = [&](RenderLayer& layer)
    {
        layer.ProjectionMatrixParamsVector = Vector4f(fov, ratio, nearClip, farClip);
    };
    if (index == -1)
        for (unsigned int i = 0; i < m_RenderBufferTotal; ++i)
            set(m_RenderLayers[i]);
    else if (index >= 0 && static_cast<unsigned int>(index) < m_RenderBufferTotal)
        set(m_RenderLayers[index]);
}

void GfxInternal::SetBufferViewMatrixByIndex(const DirectX::XMMATRIX& matrix, int32_t index)
{
    if (!m_RenderLayers)
        return;
    if (index == -1)
        for (unsigned int i = 0; i < m_RenderBufferTotal; ++i)
            m_RenderLayers[i].ViewMatrix = matrix;
    else if (index >= 0 && static_cast<unsigned int>(index) < m_RenderBufferTotal)
        m_RenderLayers[index].ViewMatrix = matrix;
}

void GfxInternal::SetGameCameraMatrix(CameraMatrix*)
{
    // OGL camera-matrix application is part of the scene renderer follow-up.
}

AssetManager::RegionCode GfxInternal::GetRegion()
{
    return AssetManager::REGION_EUROPE;
}

bool GfxInternal::IsWideScreen()
{
    return WideScreen;
}
