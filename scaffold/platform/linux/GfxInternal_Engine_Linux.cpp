// Linux engine-facing GfxInternal bridge.
// This preserves the decompiled class interface and forwards the supported
// window/render-state operations to the SDL2/OpenGL backend. Frame-buffer
// command execution and effects remain unimplemented.
#include "GfxInternal.h"
#include "GfxInternal_OGL.h"
#include "MemoryManager.h"
#include "Timer.h"

#include <algorithm>
#include <new>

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
    g_GfxInternal = this;
    g_GfxInternal_OGL = new GfxInternal_OGL(resolution, unused1, unused2, fsaa, 0);

    if (buffersCount == 0)
        return;

    m_RenderLayers = static_cast<RenderLayer*>(
        MemoryManager::AllocatorsList[DEFAULT]->Allocate_A(
            sizeof(RenderLayer) * buffersCount, __FILE__, __LINE__));
    for (unsigned int i = 0; i < buffersCount; ++i)
    {
        const Vector3f size = buffersDimens ? buffersDimens[i] : Vector3f(0.0f, 0.0f, 0.0f);
        ::new (static_cast<void*>(&m_RenderLayers[i])) RenderLayer(size);
        m_RenderLayers[i].ViewportResolution_2 = resolution;
    }
}

GfxInternal::~GfxInternal()
{
    if (m_RenderLayers)
    {
        for (unsigned int i = 0; i < m_RenderBufferTotal; ++i)
            m_RenderLayers[i].~RenderLayer();
        MemoryManager::ReleaseMemory(m_RenderLayers, false);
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
        const int begin = first < 0 ? 0 : first;
        const int end = last < 0 ? static_cast<int>(m_RenderBufferTotal) - 1 : last;
        ExecuteRenderBuffer(begin, end, 0);
    }
    g_GfxInternal_OGL->Present();
    m_TimeDelta = static_cast<float>(Timer::GetMilliseconds() - m_TimeStart) * 0.001f;
    m_TimeStart = Timer::GetMilliseconds();
}

void GfxInternal::CallSceneCallback()
{
    // The existing decompiled implementation does not call the callback.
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
        m_RenderLayers[i]._f10 = nullptr;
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
        const auto& origin = layer.ViewportResolution_1;
        const auto& size = layer.ViewportResolution_2;
        if (size.x > 0 && size.y > 0)
            g_GfxInternal_OGL->SetViewport(origin.x, origin.y, size.x, size.y);
        if (layer.ClearFlags)
            g_GfxInternal_OGL->Clear(static_cast<unsigned char>(layer.ClearFlags), layer.ClearColor);
    }
}

FrameBuffer* GfxInternal::_41F8F0(FrameBuffer* buffer, unsigned int index)
{
    if (!m_RenderLayers || index >= m_RenderBufferTotal)
        return nullptr;
    FrameBuffer* previous = m_RenderLayers[index]._f10;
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
