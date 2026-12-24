#include "com_shims.h"
#include "fps_overlay.h"
#include "ghost_rider.h"
#include "game_state.h"
#include "render_backend.h"
#include "resolution.h"
#include "resolution_compat.h"
#include "sdl_input.h"
#include "stack_align.h"
#include "texture_combiner.h"

#include <SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

// Software Direct3D 9 implementation for the compatibility layer.
//
// The original engine uses the fixed-function D3D9 pipeline (FVF vertex
// buffers, D3D9 transforms, texture stage state, DrawPrimitive and
// DrawIndexedPrimitive).  This file keeps the COM object layout and resource
// semantics of a real D3D9 device, rasterizes into CPU-side surface memory,
// and presents the back buffer through an SDL2 window.

namespace
{
    constexpr int32_t S_OK = 0;
    constexpr int32_t E_NOINTERFACE = static_cast<int32_t>(0x80004002u);
    constexpr int32_t E_NOTIMPL = static_cast<int32_t>(0x80004001u);
    constexpr int32_t E_POINTER = static_cast<int32_t>(0x80004003u);
    constexpr int32_t D3DERR_INVALIDCALL = static_cast<int32_t>(0x8876086Cu);

    bool EnvFlag(const char* name)
    {
        const char* const value = std::getenv(name);
        return value && *value && std::strcmp(value, "0") != 0;
    }

    bool TraceEnabled()
    {
        static const bool enabled = EnvFlag("TOD_COMPAT_D3D9_TRACE");
        return enabled;
    }

    void TraceLog(const char* format, ...) __attribute__((format(printf, 1, 2)));
    void TraceLog(const char* format, ...)
    {
        if (!TraceEnabled())
            return;
        va_list args;
        va_start(args, format);
        std::vfprintf(stderr, format, args);
        va_end(args);
        std::fflush(stderr);
    }

    template <typename Function>
    void* FunctionAddress(Function function)
    {
        union
        {
            Function function;
            void* address;
        } value = { function };
        return value.address;
    }

    // ----- IIDs -------------------------------------------------------------
    // IID_IUnknown: {00000000-0000-0000-C000-000000000046}.
    const uint8_t kIidUnknown[16] = {
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46,
    };
    // IID_IDirect3D9: {81BDCBCA-64D4-426D-AE8D-AD0147F4275C}.
    const uint8_t kIidDirect3D9[16] = {
        0xCA, 0xCB, 0xBD, 0x81, 0xD4, 0x64, 0x6D, 0x42,
        0xAE, 0x8D, 0xAD, 0x01, 0x47, 0xF4, 0x27, 0x5C,
    };
    // IID_IDirect3DDevice9: {D0223B96-BF7A-43FD-92BD-A43B0D82B9EB}.
    const uint8_t kIidDirect3DDevice9[16] = {
        0x96, 0x3B, 0x22, 0xD0, 0x7A, 0xBF, 0xFD, 0x43,
        0x92, 0xBD, 0xA4, 0x3B, 0x0D, 0x82, 0xB9, 0xEB,
    };
    // IID_IDirect3DTexture9: {85C31227-3DE5-4F00-9B3A-F11AC38C18B5}.
    const uint8_t kIidDirect3DTexture9[16] = {
        0x27, 0x12, 0xC3, 0x85, 0xE5, 0x3D, 0x00, 0x4F,
        0x9B, 0x3A, 0xF1, 0x1A, 0xC3, 0x8C, 0x18, 0xB5,
    };
    // IID_IDirect3DSurface9: {0CFBAF3A-9FF6-429A-99B3-A2796AF8B89B}.
    const uint8_t kIidDirect3DSurface9[16] = {
        0x3A, 0xAF, 0xFB, 0x0C, 0xF6, 0x9F, 0x9A, 0x42,
        0x99, 0xB3, 0xA2, 0x79, 0x6A, 0xF8, 0xB8, 0x9B,
    };
    // IID_IDirect3DVertexBuffer9: {B64BB1B5-FD70-4DF6-BF91-19D0A12455E3}.
    const uint8_t kIidDirect3DVertexBuffer9[16] = {
        0xB5, 0xB1, 0x4B, 0xB6, 0x70, 0xFD, 0xF6, 0x4D,
        0xBF, 0x91, 0x19, 0xD0, 0xA1, 0x24, 0x55, 0xE3,
    };
    // IID_IDirect3DIndexBuffer9: {7C9DD65E-D3F7-4529-ACEE-785830ACDE35}.
    const uint8_t kIidDirect3DIndexBuffer9[16] = {
        0x5E, 0xD6, 0x9D, 0x7C, 0xF7, 0xD3, 0x29, 0x45,
        0xAC, 0xEE, 0x78, 0x58, 0x30, 0xAC, 0xDE, 0x35,
    };
    // IID_IDirect3DQuery9: {D9771460-A695-4F26-BBD3-27B840B541CC}.
    const uint8_t kIidDirect3DQuery9[16] = {
        0x60, 0x14, 0x77, 0xD9, 0x95, 0xA6, 0x26, 0x4F,
        0xBB, 0xD3, 0x27, 0xB8, 0x40, 0xB5, 0x41, 0xCC,
    };
    // IID_IDirect3DVertexDeclaration9: {DD13C59C-36FA-4098-A8FB-C7ED39DC8546}.
    const uint8_t kIidDirect3DVertexDeclaration9[16] = {
        0x9C, 0xC5, 0x13, 0xDD, 0xFA, 0x36, 0x98, 0x40,
        0xA8, 0xFB, 0xC7, 0xED, 0x39, 0xDC, 0x85, 0x46,
    };

    bool GuidEquals(const void* a, const uint8_t* b)
    {
        return a && std::memcmp(a, b, 16) == 0;
    }

    // ----- D3D types (32-bit Windows ABI) -----------------------------------
    struct D3DDisplayMode
    {
        uint32_t width;
        uint32_t height;
        uint32_t refreshRate;
        uint32_t format;
    };
    static_assert(sizeof(D3DDisplayMode) == 16, "D3DDISPLAYMODE size");

    struct D3DGuid
    {
        uint32_t data1;
        uint16_t data2;
        uint16_t data3;
        uint8_t data4[8];
    };

    struct D3DAdapterIdentifier9
    {
        char driver[512];
        char description[512];
        char deviceName[32];
        uint64_t driverVersion;
        uint32_t vendorId;
        uint32_t deviceId;
        uint32_t subSysId;
        uint32_t revision;
        D3DGuid deviceIdentifier;
        uint32_t whqlLevel;
    };
    static_assert(sizeof(D3DAdapterIdentifier9) == 1100,
                  "D3DADAPTER_IDENTIFIER9 size");

    struct D3DVshaderCaps20
    {
        uint32_t caps;
        int32_t dynamicFlowControlDepth;
        int32_t numTemps;
        int32_t staticFlowControlDepth;
    };

    struct D3DPshaderCaps20
    {
        uint32_t caps;
        int32_t dynamicFlowControlDepth;
        int32_t numTemps;
        int32_t staticFlowControlDepth;
        int32_t numInstructionSlots;
    };

    struct D3DCaps9
    {
        uint32_t deviceType;
        uint32_t adapterOrdinal;
        uint32_t caps;
        uint32_t caps2;
        uint32_t caps3;
        uint32_t presentationIntervals;
        uint32_t cursorCaps;
        uint32_t devCaps;
        uint32_t primitiveMiscCaps;
        uint32_t rasterCaps;
        uint32_t zCmpCaps;
        uint32_t srcBlendCaps;
        uint32_t destBlendCaps;
        uint32_t alphaCmpCaps;
        uint32_t shadeCaps;
        uint32_t textureCaps;
        uint32_t textureFilterCaps;
        uint32_t cubeTextureFilterCaps;
        uint32_t volumeTextureFilterCaps;
        uint32_t textureAddressCaps;
        uint32_t volumeTextureAddressCaps;
        uint32_t lineCaps;
        uint32_t maxTextureWidth;
        uint32_t maxTextureHeight;
        uint32_t maxVolumeExtent;
        uint32_t maxTextureRepeat;
        uint32_t maxTextureAspectRatio;
        uint32_t maxAnisotropy;
        float maxVertexW;
        float guardBandLeft;
        float guardBandTop;
        float guardBandRight;
        float guardBandBottom;
        float extentsAdjust;
        uint32_t stencilCaps;
        uint32_t fvfCaps;
        uint32_t textureOpCaps;
        uint32_t maxTextureBlendStages;
        uint32_t maxSimultaneousTextures;
        uint32_t vertexProcessingCaps;
        uint32_t maxActiveLights;
        uint32_t maxUserClipPlanes;
        uint32_t maxVertexBlendMatrices;
        uint32_t maxVertexBlendMatrixIndex;
        float maxPointSize;
        uint32_t maxPrimitiveCount;
        uint32_t maxVertexIndex;
        uint32_t maxStreams;
        uint32_t maxStreamStride;
        uint32_t vertexShaderVersion;
        uint32_t maxVertexShaderConst;
        uint32_t pixelShaderVersion;
        float pixelShader1xMaxValue;
        uint32_t devCaps2;
        float maxNpatchTessellationLevel;
        uint32_t reserved5;
        uint32_t masterAdapterOrdinal;
        uint32_t adapterOrdinalInGroup;
        uint32_t numberOfAdaptersInGroup;
        uint32_t declTypes;
        uint32_t numSimultaneousRTs;
        uint32_t stretchRectFilterCaps;
        D3DVshaderCaps20 vs20Caps;
        D3DPshaderCaps20 ps20Caps;
        uint32_t vertexTextureFilterCaps;
        uint32_t maxVShaderInstructionsExecuted;
        uint32_t maxPShaderInstructionsExecuted;
        uint32_t maxVertexShader30InstructionSlots;
        uint32_t maxPixelShader30InstructionSlots;
    };
    static_assert(sizeof(D3DCaps9) == 304, "D3DCAPS9 size");

    struct D3DPresentParameters
    {
        uint32_t backBufferWidth;
        uint32_t backBufferHeight;
        uint32_t backBufferFormat;
        uint32_t backBufferCount;
        uint32_t multiSampleType;
        uint32_t multiSampleQuality;
        uint32_t swapEffect;
        uint32_t hDeviceWindow;
        int32_t windowed;
        int32_t enableAutoDepthStencil;
        uint32_t autoDepthStencilFormat;
        uint32_t flags;
        uint32_t fullScreenRefreshRateInHz;
        uint32_t presentationInterval;
    };
    static_assert(sizeof(D3DPresentParameters) == 56,
                  "D3DPRESENT_PARAMETERS size");

    struct D3DSurfaceDesc
    {
        uint32_t format;
        uint32_t type;
        uint32_t usage;
        uint32_t pool;
        uint32_t multiSampleType;
        uint32_t multiSampleQuality;
        uint32_t width;
        uint32_t height;
    };
    static_assert(sizeof(D3DSurfaceDesc) == 32, "D3DSURFACE_DESC size");

    struct D3DViewport9
    {
        uint32_t x;
        uint32_t y;
        uint32_t width;
        uint32_t height;
        float minZ;
        float maxZ;
    };
    static_assert(sizeof(D3DViewport9) == 24, "D3DVIEWPORT9 size");

    struct D3DLockedRect
    {
        int32_t pitch;
        void* bits;
    };
    static_assert(sizeof(D3DLockedRect) == 8, "D3DLOCKED_RECT size");

    struct D3DDeviceCreationParameters
    {
        uint32_t adapterOrdinal;
        uint32_t deviceType;
        uint32_t hFocusWindow;
        uint32_t behaviorFlags;
    };
    static_assert(sizeof(D3DDeviceCreationParameters) == 16,
                  "D3DDEVICE_CREATION_PARAMETERS size");

    constexpr uint32_t kFormatR8G8B8 = 20;
    constexpr uint32_t kFormatX8R8G8B8 = 22;
    constexpr uint32_t kFormatA8R8G8B8 = 21;
    constexpr uint32_t kFormatR5G6B5 = 23;
    constexpr uint32_t kFormatX1R5G5B5 = 24;
    constexpr uint32_t kFormatA1R5G5B5 = 25;
    constexpr uint32_t kFormatA4R4G4B4 = 26;
    constexpr uint32_t kFormatA8 = 28;
    constexpr uint32_t kFormatP8 = 41;
    constexpr uint32_t kFormatDxt1 = 0x31545844u; // MAKEFOURCC('D','X','T','1')
    constexpr uint32_t kFormatDxt2 = 0x32545844u;
    constexpr uint32_t kFormatDxt3 = 0x33545844u;
    constexpr uint32_t kFormatDxt4 = 0x34545844u;
    constexpr uint32_t kFormatDxt5 = 0x35545844u;

    uint32_t BytesPerPixel(const uint32_t format)
    {
        if (format == kFormatDxt1 || format == kFormatDxt3 || format == kFormatDxt5 ||
            format == kFormatDxt2 || format == kFormatDxt4)
            return 0; // block-compressed
        if (format == kFormatR8G8B8)
            return 3;
        if (format == kFormatR5G6B5 || format == kFormatX1R5G5B5 ||
            format == kFormatA1R5G5B5 || format == kFormatA4R4G4B4)
            return 2;
        if (format == kFormatA8 || format == kFormatP8)
            return 1;
        return 4;
    }

    bool IsDxtFormat(const uint32_t format)
    {
        return format == kFormatDxt1 || format == kFormatDxt2 ||
               format == kFormatDxt3 || format == kFormatDxt4 ||
               format == kFormatDxt5;
    }

    uint32_t TexturePitch(const uint32_t width, const uint32_t format)
    {
        if (IsDxtFormat(format))
        {
            const uint32_t blockBytes = format == kFormatDxt1 ? 8u : 16u;
            return ((width + 3u) / 4u) * blockBytes;
        }
        return std::max(width, 1u) * BytesPerPixel(format);
    }

    // ----- COM base --------------------------------------------------------
    // Every emulated COM object starts with this header.  The vtable pointer
    // is always the first dword because that is what the original code loads.
    struct ComObject
    {
        void* vtable;
        uint32_t refCount;
        const uint8_t* iid;
    };

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Com_QueryInterface(
        void* object, const void* riid, void** out)
    {
        if (!out)
            return E_POINTER;
        ComObject* const base = static_cast<ComObject*>(object);
        if (GuidEquals(riid, kIidUnknown) ||
            (base->iid && GuidEquals(riid, base->iid)))
        {
            *out = object;
            ++base->refCount;
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }

    uint32_t __attribute__((stdcall, force_align_arg_pointer)) Com_AddRef(void* object)
    {
        return ++static_cast<ComObject*>(object)->refCount;
    }

    uint32_t __attribute__((stdcall, force_align_arg_pointer)) Com_Release(void* object)
    {
        ComObject* const base = static_cast<ComObject*>(object);
        if (base->refCount > 0)
            --base->refCount;
        // Intentionally not freed: the engine may keep raw pointers alive
        // past a Release and this layer only has to survive bring-up.
        return base->refCount;
    }

    // ----- Generic vtable bodies -------------------------------------------
    // stdcall callee-cleanup depends on the exact argument count, so each
    // arity needs its own function even when the body is a no-op.
    int32_t __attribute__((stdcall, force_align_arg_pointer)) Ok1(void*) { return S_OK; }
    int32_t __attribute__((stdcall, force_align_arg_pointer)) Ok2(void*, uint32_t) { return S_OK; }
    int32_t __attribute__((stdcall, force_align_arg_pointer)) Ok3(void*, uint32_t, uint32_t) { return S_OK; }
    int32_t __attribute__((stdcall, force_align_arg_pointer)) Ok4(void*, uint32_t, uint32_t, uint32_t) { return S_OK; }
    int32_t __attribute__((stdcall, force_align_arg_pointer)) Ok5(void*, uint32_t, uint32_t, uint32_t, uint32_t) { return S_OK; }
    int32_t __attribute__((stdcall, force_align_arg_pointer)) Ok6(void*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) { return S_OK; }
    int32_t __attribute__((stdcall, force_align_arg_pointer)) Ok7(void*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) { return S_OK; }

    void __attribute__((stdcall, force_align_arg_pointer)) Void1(void*) {}
    void __attribute__((stdcall, force_align_arg_pointer)) Void3(void*, uint32_t, uint32_t) {}
    void __attribute__((stdcall, force_align_arg_pointer)) Void4(void*, uint32_t, uint32_t, uint32_t) {}

    uint32_t __attribute__((stdcall, force_align_arg_pointer)) Uint1(void*) { return 1; }
    int32_t __attribute__((stdcall, force_align_arg_pointer)) Bool0_1(void*) { return 0; }
    int32_t __attribute__((stdcall, force_align_arg_pointer)) Bool0_2(void*, uint32_t) { return 0; }
    float __attribute__((stdcall, force_align_arg_pointer)) Float0_1(void*) { return 0.0f; }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) NotImplemented8(void*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) { return E_NOTIMPL; }
    int32_t __attribute__((stdcall, force_align_arg_pointer)) NotImplemented10(void*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) { return E_NOTIMPL; }

    // ----- Forward declarations --------------------------------------------
    struct Direct3D9;
    struct Direct3DDevice9;
    struct Surface9;
    struct Texture9;
    struct VertexBuffer9;
    struct IndexBuffer9;

    const void* SurfaceVtable();
    const void* TextureVtable();
    const void* DeviceVtable();
    Surface9* CreateSurface(Direct3DDevice9* device, uint32_t width,
                              uint32_t height, uint32_t format,
                              uint32_t usage);
    void EnsureSurfacePixels(Surface9* surface);
    void EnsureTexturePixels(Texture9* texture);

    // ----- Objects ----------------------------------------------------------
    struct Direct3D9
    {
        ComObject base;
    };

    struct Surface9
    {
        ComObject base;
        Direct3DDevice9* device;
        uint32_t width;
        uint32_t height;
        uint32_t format;
        uint32_t usage;
        std::vector<uint8_t> pixels;
        // When this surface is a view of a texture level, pixels live in the
        // texture so that rendering into the surface updates the texture.
        Texture9* ownerTexture = nullptr;
        // Software depth buffer for the surface (float depth per pixel).
        std::vector<float> depth;

        // GPU draw-path state (OpenGL or Vulkan backend).  A target is created
        // lazily the first time the surface is used as a render target.
        CompatGpuTarget* gpuTarget = nullptr;
        bool gpuTargetHasData = false;
        bool gpuTargetCpuDirty = false;
        uint32_t gpuTargetWidth = 0;
        uint32_t gpuTargetHeight = 0;
    };

    struct Texture9
    {
        ComObject base;
        Direct3DDevice9* device;
        uint32_t width;
        uint32_t height;
        uint32_t format;
        uint32_t levels;
        std::vector<uint8_t> pixels;
        Surface9* level0Surface;
        // Lazily decoded RGBA8 copy (width*height*4, R,G,B,A order).
        std::vector<uint8_t> rgba;
        bool rgbaValid = false;
        // Byte offset of each mip level inside `pixels`.
        std::vector<uint32_t> levelOffsets;
        // GPU sampler texture (OpenGL or Vulkan backend), lazily uploaded from
        // TextureRgba() whenever the CPU-side pixels change.
        CompatGpuTexture* gpuTexture = nullptr;
        bool gpuTextureValid = false;
        // Built-in Ghost Rider texture override state: 0 = unchecked,
        // 1 = checked without a match, 2 = overridden.
        uint8_t ghostRiderOverride = 0;
    };

    struct VertexBuffer9
    {
        ComObject base;
        Direct3DDevice9* device;
        uint32_t fvf;
        std::vector<uint8_t> data;
    };

    struct IndexBuffer9
    {
        ComObject base;
        Direct3DDevice9* device;
        uint32_t format;
        std::vector<uint8_t> data;
    };

    struct Query9
    {
        ComObject base;
        Direct3DDevice9* device;
        uint32_t type;
    };

    struct VertexDeclaration9
    {
        ComObject base;
        Direct3DDevice9* device;
    };

    constexpr uint32_t kMaxStages = 8;
    constexpr uint32_t kMaxStreams = 16;

    struct Direct3DDevice9
    {
        ComObject base;
        Direct3D9* d3d;
        uint32_t behaviorFlags;
        uint32_t hwnd;
        uint32_t backWidth;
        uint32_t backHeight;
        uint32_t backFormat;
        Surface9* backBuffer;
        Surface9* depthStencil;
        Surface9* depthSurface;

        // Render state, texture stage state, sampler state.
        uint32_t renderState[256];
        uint32_t texStageState[kMaxStages][36];
        uint32_t samplerState[kMaxStages][16];

        // Fixed-function transforms (4x4 row-major D3D matrices).
        float worldMatrix[16];
        float viewMatrix[16];
        float projectionMatrix[16];

        // Bound resources.
        Texture9* textures[kMaxStages];
        VertexBuffer9* streams[kMaxStreams];
        uint32_t streamOffsets[kMaxStreams];
        uint32_t streamStrides[kMaxStreams];
        uint32_t fvf;
        IndexBuffer9* indices;
        uint32_t baseVertexIndex;
        Surface9* renderTargets[4];
        uint32_t renderTargetCount;

        D3DViewport9 viewport;
        int32_t scissorRect[4];
        bool inScene;
    };

    // ----- D3D resource helpers --------------------------------------------
    void FillSurfaceDesc(const Surface9* surface, D3DSurfaceDesc* desc)
    {
        if (!desc)
            return;
        desc->format = surface->format;
        desc->type = 1; // D3DRTYPE_SURFACE
        desc->usage = surface->usage;
        desc->pool = 0; // D3DPOOL_DEFAULT
        desc->multiSampleType = 0;
        desc->multiSampleQuality = 0;
        desc->width = surface->width;
        desc->height = surface->height;
    }

    Surface9* CreateSurface(Direct3DDevice9* device, const uint32_t width,
                              const uint32_t height, const uint32_t format,
                              const uint32_t usage)
    {
        Surface9* const surface = new Surface9();
        surface->base.vtable = const_cast<void*>(SurfaceVtable());
        surface->base.refCount = 1;
        surface->base.iid = kIidDirect3DSurface9;
        surface->device = device;
        surface->width = width ? width : 1;
        surface->height = height ? height : 1;
        surface->format = format ? format : kFormatX8R8G8B8;
        surface->usage = usage;
        return surface;
    }

    std::vector<uint8_t>& SurfacePixels(Surface9* surface)
    {
        return surface->ownerTexture ? surface->ownerTexture->pixels
                                      : surface->pixels;
    }

    const std::vector<uint8_t>& SurfacePixels(const Surface9* surface)
    {
        return surface->ownerTexture ? surface->ownerTexture->pixels
                                      : surface->pixels;
    }

    void InvalidateTexture(Texture9* texture)
    {
        if (texture)
        {
            texture->rgbaValid = false;
            texture->gpuTextureValid = false;
        }
    }

    void ResetSurfaceContents(Surface9* surface, const uint32_t width,
                                const uint32_t height,
                                const uint32_t format)
    {
        if (!surface)
            return;
        surface->width = width ? width : 1;
        surface->height = height ? height : 1;
        surface->format = format ? format : kFormatX8R8G8B8;
        surface->pixels.clear();
        surface->depth.clear();
        surface->gpuTargetHasData = false;
        surface->gpuTargetCpuDirty = false;
        surface->gpuTargetWidth = 0;
        surface->gpuTargetHeight = 0;
        if (surface->ownerTexture)
            InvalidateTexture(surface->ownerTexture);
    }

    void EnsureSurfacePixels(Surface9* surface)
    {
        if (!surface)
            return;
        const size_t pitch = TexturePitch(surface->width, surface->format);
        const size_t needed = pitch * surface->height;
        std::vector<uint8_t>& pixels = SurfacePixels(surface);
        if (pixels.size() < needed)
        {
            pixels.resize(needed, 0);
            InvalidateTexture(surface->ownerTexture);
        }
    }

    void EnsureTexturePixels(Texture9* texture)
    {
        const size_t pitch = TexturePitch(texture->width, texture->format);
        const size_t needed = pitch * texture->height;
        if (texture->pixels.size() < needed)
        {
            texture->pixels.resize(needed, 0);
            texture->rgbaValid = false;
        }
    }

    void AllocateTextureLevels(Texture9* texture)
    {
        texture->levelOffsets.clear();
        if (texture->width == 0 || texture->height == 0)
            return;
        uint32_t levels = texture->levels;
        if (levels == 0)
        {
            uint32_t w = texture->width;
            uint32_t h = texture->height;
            levels = 1;
            while (w > 1 || h > 1)
            {
                w = std::max(1u, w >> 1);
                h = std::max(1u, h >> 1);
                ++levels;
            }
        }
        texture->levels = levels;
        uint32_t offset = 0;
        for (uint32_t level = 0; level < levels; ++level)
        {
            texture->levelOffsets.push_back(offset);
            const uint32_t w = std::max(1u, texture->width >> level);
            const uint32_t h = std::max(1u, texture->height >> level);
            offset += TexturePitch(w, texture->format) * h;
        }
        if (texture->pixels.size() < offset)
            texture->pixels.resize(offset, 0);
        texture->rgbaValid = false;
    }

    // ----- Pixel format conversion -------------------------------------------
    void UnpackPixel(const uint32_t format, const uint8_t* p, uint8_t* rgba)
    {
        uint8_t r = 0, g = 0, b = 0, a = 255;
        switch (format)
        {
        case kFormatA8R8G8B8:
            b = p[0]; g = p[1]; r = p[2]; a = p[3];
            break;
        case kFormatX8R8G8B8:
            b = p[0]; g = p[1]; r = p[2]; a = 255;
            break;
        case kFormatR8G8B8:
            r = p[0]; g = p[1]; b = p[2]; a = 255;
            break;
        case kFormatR5G6B5:
        {
            uint16_t v = 0;
            std::memcpy(&v, p, 2);
            const uint8_t r5 = static_cast<uint8_t>((v >> 11) & 0x1F);
            const uint8_t g6 = static_cast<uint8_t>((v >> 5) & 0x3F);
            const uint8_t b5 = static_cast<uint8_t>(v & 0x1F);
            r = static_cast<uint8_t>((r5 << 3) | (r5 >> 2));
            g = static_cast<uint8_t>((g6 << 2) | (g6 >> 4));
            b = static_cast<uint8_t>((b5 << 3) | (b5 >> 2));
            a = 255;
            break;
        }
        case kFormatX1R5G5B5:
        case kFormatA1R5G5B5:
        {
            uint16_t v = 0;
            std::memcpy(&v, p, 2);
            const uint8_t r5 = static_cast<uint8_t>((v >> 10) & 0x1F);
            const uint8_t g5 = static_cast<uint8_t>((v >> 5) & 0x1F);
            const uint8_t b5 = static_cast<uint8_t>(v & 0x1F);
            r = static_cast<uint8_t>((r5 << 3) | (r5 >> 2));
            g = static_cast<uint8_t>((g5 << 3) | (g5 >> 2));
            b = static_cast<uint8_t>((b5 << 3) | (b5 >> 2));
            a = (format == kFormatA1R5G5B5 && !(v & 0x8000)) ? 0 : 255;
            break;
        }
        case kFormatA4R4G4B4:
        {
            uint16_t v = 0;
            std::memcpy(&v, p, 2);
            r = static_cast<uint8_t>(((v >> 8) & 0xF) * 17);
            g = static_cast<uint8_t>(((v >> 4) & 0xF) * 17);
            b = static_cast<uint8_t>((v & 0xF) * 17);
            a = static_cast<uint8_t>(((v >> 12) & 0xF) * 17);
            break;
        }
        case kFormatA8:
            r = g = b = p[0];
            a = p[0];
            break;
        case kFormatP8:
            r = g = b = p[0];
            a = 255;
            break;
        default:
            b = p[0]; g = p[1]; r = p[2]; a = p[3];
            break;
        }
        rgba[0] = r; rgba[1] = g; rgba[2] = b; rgba[3] = a;
    }

    void PackPixel(const uint32_t format, uint8_t* p,
                    const uint8_t r, const uint8_t g, const uint8_t b,
                    const uint8_t a)
    {
        switch (format)
        {
        case kFormatR8G8B8:
            p[0] = r; p[1] = g; p[2] = b;
            break;
        case kFormatR5G6B5:
        {
            const uint16_t v = static_cast<uint16_t>(
                ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
            std::memcpy(p, &v, 2);
            break;
        }
        case kFormatX1R5G5B5:
        case kFormatA1R5G5B5:
        {
            uint16_t v = static_cast<uint16_t>(
                ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3));
            if (format == kFormatA1R5G5B5 && a >= 128)
                v |= 0x8000;
            std::memcpy(p, &v, 2);
            break;
        }
        case kFormatA4R4G4B4:
        {
            const uint16_t v = static_cast<uint16_t>(
                ((a >> 4) << 12) | ((r >> 4) << 8) | ((g >> 4) << 4) |
                (b >> 4));
            std::memcpy(p, &v, 2);
            break;
        }
        case kFormatA8:
            p[0] = a;
            break;
        case kFormatP8:
            p[0] = static_cast<uint8_t>((r * 30 + g * 59 + b * 11) / 100);
            break;
        case kFormatA8R8G8B8:
            p[0] = b; p[1] = g; p[2] = r; p[3] = a;
            break;
        case kFormatX8R8G8B8:
        default:
            p[0] = b; p[1] = g; p[2] = r; p[3] = 255;
            break;
        }
    }

    void Expand565(const uint16_t value, uint8_t& r, uint8_t& g, uint8_t& b)
    {
        const uint8_t r5 = static_cast<uint8_t>((value >> 11) & 0x1F);
        const uint8_t g6 = static_cast<uint8_t>((value >> 5) & 0x3F);
        const uint8_t b5 = static_cast<uint8_t>(value & 0x1F);
        r = static_cast<uint8_t>((r5 << 3) | (r5 >> 2));
        g = static_cast<uint8_t>((g6 << 2) | (g6 >> 4));
        b = static_cast<uint8_t>((b5 << 3) | (b5 >> 2));
    }

    void DecodeDxtColor(const uint8_t* block, uint8_t colors[4][4],
                         const bool dxt1)
    {
        uint16_t c0 = 0, c1 = 0;
        std::memcpy(&c0, block, 2);
        std::memcpy(&c1, block + 2, 2);
        Expand565(c0, colors[0][0], colors[0][1], colors[0][2]);
        Expand565(c1, colors[1][0], colors[1][1], colors[1][2]);
        colors[0][3] = 255;
        colors[1][3] = 255;
        if (!dxt1 || c0 > c1)
        {
            for (int i = 0; i < 3; ++i)
            {
                colors[2][i] = static_cast<uint8_t>(
                    (2 * colors[0][i] + colors[1][i]) / 3);
                colors[3][i] = static_cast<uint8_t>(
                    (colors[0][i] + 2 * colors[1][i]) / 3);
            }
            colors[2][3] = 255;
            colors[3][3] = 255;
        }
        else
        {
            for (int i = 0; i < 3; ++i)
                colors[2][i] = static_cast<uint8_t>(
                    (colors[0][i] + colors[1][i]) / 2);
            colors[3][0] = colors[3][1] = colors[3][2] = 0;
            colors[2][3] = 255;
            colors[3][3] = 0;
        }
    }

    void ReadTexel(const Texture9* texture, const uint32_t x, const uint32_t y,
                    uint8_t* rgba)
    {
        const uint32_t width = texture->width;
        const uint32_t height = texture->height;
        const uint32_t format = texture->format;
        const uint32_t cx = width ? (x % width) : 0;
        const uint32_t cy = height ? (y % height) : 0;
        const uint32_t pitch = TexturePitch(width, format);
        const uint8_t* const data = texture->pixels.data();

        if (format == kFormatDxt1 || format == kFormatDxt2 ||
            format == kFormatDxt3 || format == kFormatDxt4 ||
            format == kFormatDxt5)
        {
            const uint32_t blockBytes =
                (format == kFormatDxt1) ? 8u : 16u;
            const uint8_t* const block =
                data + (cy / 4u) * pitch + (cx / 4u) * blockBytes;
            const uint8_t* colorBlock = block;
            uint8_t alpha[16];
            for (int i = 0; i < 16; ++i)
                alpha[i] = 255;
            if (format == kFormatDxt3)
            {
                const uint64_t alphaBits =
                    static_cast<uint64_t>(block[0]) |
                    (static_cast<uint64_t>(block[1]) << 8) |
                    (static_cast<uint64_t>(block[2]) << 16) |
                    (static_cast<uint64_t>(block[3]) << 24) |
                    (static_cast<uint64_t>(block[4]) << 32) |
                    (static_cast<uint64_t>(block[5]) << 40) |
                    (static_cast<uint64_t>(block[6]) << 48) |
                    (static_cast<uint64_t>(block[7]) << 56);
                for (int i = 0; i < 16; ++i)
                    alpha[i] = static_cast<uint8_t>(
                        (((alphaBits >> (4 * i)) & 0xF) * 17));
                colorBlock = block + 8;
            }
            else if (format == kFormatDxt5 || format == kFormatDxt4)
            {
                const uint8_t a0 = block[0];
                const uint8_t a1 = block[1];
                uint8_t pal[8];
                pal[0] = a0;
                pal[1] = a1;
                if (a0 > a1)
                {
                    for (int i = 2; i < 8; ++i)
                        pal[i] = static_cast<uint8_t>(
                            ((8 - i) * a0 + (i - 1) * a1) / 7);
                }
                else
                {
                    for (int i = 2; i < 6; ++i)
                        pal[i] = static_cast<uint8_t>(
                            ((6 - i) * a0 + (i - 1) * a1) / 5);
                    pal[6] = 0;
                    pal[7] = 255;
                }
                uint64_t alphaBits = 0;
                for (int i = 0; i < 6; ++i)
                    alphaBits |= static_cast<uint64_t>(block[2 + i]) << (8 * i);
                for (int i = 0; i < 16; ++i)
                    alpha[i] = pal[(alphaBits >> (3 * i)) & 7];
                colorBlock = block + 8;
            }
            uint8_t colors[4][4];
            DecodeDxtColor(colorBlock, colors, format == kFormatDxt1);
            // The 4 bytes of color indices follow the two color words.
            uint32_t indexBits = 0;
            std::memcpy(&indexBits, colorBlock + 4, 4);
            const int tx = static_cast<int>(cx & 3u);
            const int ty = static_cast<int>(cy & 3u);
            const int code = static_cast<int>(
                (indexBits >> (2 * (ty * 4 + tx))) & 3u);
            rgba[0] = colors[code][0];
            rgba[1] = colors[code][1];
            rgba[2] = colors[code][2];
            rgba[3] = format == kFormatDxt1 || format == kFormatDxt2
                           ? colors[code][3]
                           : alpha[ty * 4 + tx];
            return;
        }

        const uint32_t bpp = BytesPerPixel(format);
        if (bpp == 0 || data == nullptr)
        {
            rgba[0] = rgba[1] = rgba[2] = rgba[3] = 255;
            return;
        }
        UnpackPixel(format, data + cy * pitch + cx * bpp, rgba);
    }

    const uint8_t* TextureRgba(Texture9* texture)
    {
        if (!texture)
            return nullptr;
        if (!texture->rgbaValid)
        {
            EnsureTexturePixels(texture);
            const size_t count =
                static_cast<size_t>(texture->width) * texture->height;
            texture->rgba.resize(count * 4);
            uint8_t* const out = texture->rgba.data();
            if (texture->format == kFormatA8R8G8B8 ||
                texture->format == kFormatX8R8G8B8)
            {
                const uint32_t pitch = TexturePitch(texture->width,
                                                     texture->format);
                const uint8_t* const data = texture->pixels.data();
                for (uint32_t y = 0; y < texture->height; ++y)
                {
                    const uint8_t* const row = data + y * pitch;
                    uint8_t* const dst = out + y * texture->width * 4;
                    for (uint32_t x = 0; x < texture->width; ++x)
                    {
                        dst[x * 4 + 0] = row[x * 4 + 2];
                        dst[x * 4 + 1] = row[x * 4 + 1];
                        dst[x * 4 + 2] = row[x * 4 + 0];
                        dst[x * 4 + 3] = texture->format == kFormatX8R8G8B8
                                              ? 255
                                              : row[x * 4 + 3];
                    }
                }
            }
            else
            {
                for (uint32_t y = 0; y < texture->height; ++y)
                    for (uint32_t x = 0; x < texture->width; ++x)
                        ReadTexel(texture, x, y,
                                   out + (y * texture->width + x) * 4);
            }
            texture->rgbaValid = true;
            if (texture->ghostRiderOverride == 0 &&
                CompatGhostRiderRequested())
            {
                const char* matchedName = nullptr;
                if (CompatGhostRiderOverrideTexture(
                        texture->width, texture->height, out, &matchedName))
                {
                    // 2 marks the player's textures, whose draws anchor the
                    // Hellfire overlay; 3 marks other (vehicle) overrides.
                    const bool playerTexture =
                        matchedName &&
                        std::strncmp(matchedName, "ram_", 4) == 0;
                    texture->ghostRiderOverride =
                        playerTexture ? 2u : 3u;
                }
                else
                {
                    texture->ghostRiderOverride = 1;
                }
            }
        }
        return texture->rgba.data();
    }

    // ----- SDL2 display ------------------------------------------------------
    struct DisplayBackend
    {
        bool attempted = false;
        bool ready = false;
        SDL_Window* window = nullptr;
        SDL_Renderer* renderer = nullptr;
        SDL_Texture* texture = nullptr;
        CompatHardwarePresenter* presenter = nullptr;
        CompatRendererKind requested = CompatRendererKind::Auto;
        CompatRendererKind active = CompatRendererKind::Software;
        uint32_t width = 0;
        uint32_t height = 0;
        uint64_t presents = 0;
        uint32_t screenshots = 0;
    };

    DisplayBackend g_Display;

    COMPAT_ALIGNED_STACK bool DisplayEnsure(const uint32_t width,
                                             const uint32_t height);

    bool g_GpuDrawDisabled = false;

    bool GpuDrawsAllowed()
    {
        static const bool disabled = EnvFlag("TOD_COMPAT_NO_GPU_DRAW");
        return !disabled && !g_GpuDrawDisabled;
    }

    bool GpuPresenterReady()
    {
        return (g_Display.active == CompatRendererKind::OpenGL ||
                g_Display.active == CompatRendererKind::Vulkan) &&
               g_Display.presenter != nullptr;
    }

    bool IsRenderableSurfaceFormat(const uint32_t format)
    {
        return format == kFormatA8R8G8B8 || format == kFormatX8R8G8B8;
    }

    // Initializes the display (and therefore the GPU presenter) on first
    // use, and reports whether the GPU draw path is available.
    bool EnsureGpuDrawAvailable(Direct3DDevice9* device)
    {
        if (!GpuDrawsAllowed())
            return false;
        if (GpuPresenterReady())
            return true;
        if (g_Display.attempted)
            return false;
        if (!device)
            return false;
        if (!DisplayEnsure(device->backWidth ? device->backWidth : 800u,
                            device->backHeight ? device->backHeight : 600u))
            return false;
        return GpuPresenterReady();
    }

    bool EnsureSurfaceGpuTarget(Surface9* surface)
    {
        if (!surface || !GpuPresenterReady())
            return false;
        const bool created = surface->gpuTarget == nullptr;
        if (created)
        {
            surface->gpuTarget = CompatGpuTargetCreate();
            if (!surface->gpuTarget)
                return false;
        }
        std::string error;
        if (!CompatGpuTargetEnsure(g_Display.presenter, surface->gpuTarget,
                                    surface->width, surface->height, &error))
        {
            static bool reported = false;
            if (!reported)
            {
                reported = true;
                std::fprintf(stderr,
                             "render: GPU target ensure failed (%s); using "
                             "software rasterizer\n",
                             error.empty() ? "unknown error" : error.c_str());
                std::fflush(stderr);
            }
            return false;
        }
        if (surface->gpuTargetWidth != surface->width ||
            surface->gpuTargetHeight != surface->height)
        {
            surface->gpuTargetWidth = surface->width;
            surface->gpuTargetHeight = surface->height;
            if (!SurfacePixels(surface).empty())
                surface->gpuTargetCpuDirty = true;
        }
        else if (created && !SurfacePixels(surface).empty())
        {
            surface->gpuTargetCpuDirty = true;
        }
        return true;
    }

    // Makes sure the target's GPU content reflects any pending CPU-side
    // writes.  Only A8R8G8B8/X8R8G8B8 targets are supported by the GPU path.
    bool PrepareSurfaceGpuTarget(Surface9* surface)
    {
        if (!surface || !EnsureSurfaceGpuTarget(surface))
            return false;
        if (surface->gpuTargetCpuDirty)
        {
            if (!IsRenderableSurfaceFormat(surface->format))
                return false;
            EnsureSurfacePixels(surface);
            const std::vector<uint8_t>& pixels = SurfacePixels(surface);
            if (pixels.empty())
            {
                surface->gpuTargetCpuDirty = false;
                return true;
            }
            const uint32_t pitch =
                TexturePitch(surface->width, surface->format);
            std::string error;
            if (!CompatGpuTargetUploadBgra(
                    g_Display.presenter, surface->gpuTarget, pixels.data(),
                    surface->width, surface->height, pitch, &error))
            {
                static bool reported = false;
                if (!reported)
                {
                    reported = true;
                    std::fprintf(stderr,
                                 "render: GPU target upload failed (%s)\n",
                                 error.empty() ? "unknown error"
                                                : error.c_str());
                    std::fflush(stderr);
                }
                return false;
            }
            surface->gpuTargetCpuDirty = false;
            surface->gpuTargetHasData = true;
        }
        return true;
    }

    void MarkSurfaceCpuDirty(Surface9* surface)
    {
        if (!surface)
            return;
        if (surface->gpuTarget)
            surface->gpuTargetCpuDirty = true;
        if (surface->ownerTexture)
        {
            InvalidateTexture(surface->ownerTexture);
            Surface9* const level0 = surface->ownerTexture->level0Surface;
            if (level0 && level0 != surface && level0->gpuTarget)
                level0->gpuTargetCpuDirty = true;
        }
    }

    void MarkTextureCpuDirty(Texture9* texture)
    {
        if (!texture)
            return;
        InvalidateTexture(texture);
        if (texture->level0Surface && texture->level0Surface->gpuTarget)
            texture->level0Surface->gpuTargetCpuDirty = true;
    }

    // Reads GPU-rendered target content back into the CPU surface pixels.
    bool SyncSurfaceFromGpu(Surface9* surface)
    {
        if (!surface || !GpuPresenterReady())
            return false;
        if (!surface->gpuTarget || !surface->gpuTargetHasData ||
            surface->gpuTargetCpuDirty)
            return false;
        if (!IsRenderableSurfaceFormat(surface->format))
            return false;
        EnsureSurfacePixels(surface);
        std::vector<uint8_t>& pixels = SurfacePixels(surface);
        const uint32_t pitch = TexturePitch(surface->width, surface->format);
        if (pixels.size() < static_cast<size_t>(pitch) * surface->height)
            return false;
        std::string error;
        if (!CompatGpuTargetReadBgra(g_Display.presenter, surface->gpuTarget,
                                      pixels.data(), surface->width,
                                      surface->height, pitch, &error))
        {
            static bool reported = false;
            if (!reported)
            {
                reported = true;
                std::fprintf(stderr,
                             "render: GPU readback failed (%s)\n",
                             error.empty() ? "unknown error" : error.c_str());
                std::fflush(stderr);
            }
            return false;
        }
        InvalidateTexture(surface->ownerTexture);
        return true;
    }

    CompatGpuTexture* GpuSamplerForTexture(Texture9* texture)
    {
        if (!texture || !GpuPresenterReady())
            return nullptr;
        // A texture used as a render target is sampled from its GPU color
        // texture so GPU-rendered content stays on the GPU.
        Surface9* const level0 = texture->level0Surface;
        if (level0 && level0->gpuTarget && level0->gpuTargetHasData)
        {
            if (!PrepareSurfaceGpuTarget(level0))
                return nullptr;
            return CompatGpuTargetTexture(level0->gpuTarget);
        }
        if (!texture->gpuTexture)
            texture->gpuTexture = CompatGpuTextureCreate();
        if (!texture->gpuTexture)
            return nullptr;
        if (!texture->gpuTextureValid)
        {
            const uint8_t* const rgba = TextureRgba(texture);
            if (!rgba)
                return nullptr;
            std::string error;
            if (!CompatGpuTextureUpload(g_Display.presenter,
                                         texture->gpuTexture, texture->width,
                                         texture->height, rgba, &error))
            {
                static bool reported = false;
                if (!reported)
                {
                    reported = true;
                    std::fprintf(stderr,
                                 "render: GPU texture upload failed (%s)\n",
                                 error.empty() ? "unknown error"
                                                : error.c_str());
                    std::fflush(stderr);
                }
                return nullptr;
            }
            texture->gpuTextureValid = true;
        }
        return texture->gpuTexture;
    }

    COMPAT_ALIGNED_STACK void SaveScreenshot(const Surface9* surface, const uint32_t index)
    {
        const char* const directory = std::getenv("TOD_COMPAT_SCREENSHOT_DIR");
        if (!directory || !*directory || !surface)
            return;
        if (surface->gpuTarget && surface->gpuTargetHasData)
            SyncSurfaceFromGpu(const_cast<Surface9*>(surface));
        char path[1024];
        std::snprintf(path, sizeof(path), "%s/frame-%04u.ppm", directory, index);
        FILE* const file = std::fopen(path, "wb");
        if (!file)
            return;
        const uint32_t pitch = TexturePitch(surface->width, surface->format);
        const uint32_t bpp = BytesPerPixel(surface->format);
        const std::vector<uint8_t>& pixels = SurfacePixels(surface);
        std::fprintf(file, "P6\n%u %u\n255\n", surface->width, surface->height);
        for (uint32_t y = 0; y < surface->height; ++y)
        {
            const uint8_t* const row = pixels.data() + y * pitch;
            for (uint32_t x = 0; x < surface->width; ++x)
            {
                uint8_t rgb[4] = { 0, 0, 0, 255 };
                if (bpp)
                    UnpackPixel(surface->format, row + x * bpp, rgb);
                const uint8_t out[3] = { rgb[0], rgb[1], rgb[2] };
                std::fwrite(out, 1, 3, file);
            }
        }
        std::fclose(file);
    }

    COMPAT_ALIGNED_STACK bool DisplayInitSoftware(const uint32_t width,
                                                   const uint32_t height)
    {
        TraceLog("d3d9: SDL_CreateWindow...\n");
        Uint32 flags = SDL_WINDOW_SHOWN;
        if (requestedFullscreen)
            flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
        else
            flags |= SDL_WINDOW_RESIZABLE;
        g_Display.window = SDL_CreateWindow(
            "Total Overdose", SDL_WINDOWPOS_UNDEFINED,
            SDL_WINDOWPOS_UNDEFINED, static_cast<int>(width),
            static_cast<int>(height), flags);
        TraceLog("d3d9: SDL_CreateWindow -> %p\n",
                 static_cast<void*>(g_Display.window));
        if (!g_Display.window)
            return false;
        g_Display.renderer = SDL_CreateRenderer(g_Display.window, -1, 0);
        if (!g_Display.renderer)
            g_Display.renderer = SDL_CreateRenderer(
                g_Display.window, -1, SDL_RENDERER_SOFTWARE);
        TraceLog("d3d9: SDL_CreateRenderer -> %p\n",
                 static_cast<void*>(g_Display.renderer));
        if (!g_Display.renderer)
            return false;
        TraceLog("d3d9: SDL_CreateTexture...\n");
        g_Display.texture = SDL_CreateTexture(
            g_Display.renderer, SDL_PIXELFORMAT_ARGB8888,
            SDL_TEXTUREACCESS_STREAMING, static_cast<int>(width),
            static_cast<int>(height));
        TraceLog("d3d9: SDL_CreateTexture -> %p\n",
                 static_cast<void*>(g_Display.texture));
        if (!g_Display.texture)
            return false;
        g_Display.width = width;
        g_Display.height = height;
        return true;
    }

    COMPAT_ALIGNED_STACK bool DisplayInitHardware(const CompatRendererKind kind,
                                                   const uint32_t width,
                                                   const uint32_t height,
                                                   std::string* error)
    {
        CompatRenderBackendPrepareWindow(kind);
        Uint32 flags = SDL_WINDOW_SHOWN;
        if (requestedFullscreen)
            flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
        else
            flags |= SDL_WINDOW_RESIZABLE;
        if (kind == CompatRendererKind::OpenGL)
            flags |= SDL_WINDOW_OPENGL;
        else if (kind == CompatRendererKind::Vulkan)
            flags |= SDL_WINDOW_VULKAN;
        g_Display.window = SDL_CreateWindow(
            "Total Overdose", SDL_WINDOWPOS_UNDEFINED,
            SDL_WINDOWPOS_UNDEFINED, static_cast<int>(width),
            static_cast<int>(height), flags);
        if (!g_Display.window)
        {
            if (error)
                *error = std::string("SDL_CreateWindow failed: ") +
                         SDL_GetError();
            return false;
        }
        g_Display.presenter =
            CompatHardwarePresenterCreate(kind, g_Display.window);
        if (!g_Display.presenter)
        {
            if (error)
                *error = "could not allocate presenter";
            SDL_DestroyWindow(g_Display.window);
            g_Display.window = nullptr;
            return false;
        }
        if (!CompatHardwarePresenterEnsure(g_Display.presenter, width, height,
                                            error))
        {
            CompatHardwarePresenterDestroy(g_Display.presenter);
            g_Display.presenter = nullptr;
            SDL_DestroyWindow(g_Display.window);
            g_Display.window = nullptr;
            return false;
        }
        g_Display.width = width;
        g_Display.height = height;
        return true;
    }

    // Tears down a failed/unusable hardware presenter and arranges for
    // DisplayEnsure to rebuild the display with the SDL2 software renderer.
    COMPAT_ALIGNED_STACK void DisplayFallbackToSoftware()
    {
        if (g_Display.presenter)
        {
            CompatHardwarePresenterDestroy(g_Display.presenter);
            g_Display.presenter = nullptr;
        }
        if (g_Display.window)
        {
            SDL_DestroyWindow(g_Display.window);
            g_Display.window = nullptr;
        }
        g_Display.renderer = nullptr;
        g_Display.texture = nullptr;
        g_Display.width = 0;
        g_Display.height = 0;
        g_Display.active = CompatRendererKind::Software;
        g_Display.requested = CompatRendererKind::Software;
        g_Display.ready = false;
        g_Display.attempted = false;
    }

    COMPAT_ALIGNED_STACK bool DisplayEnsure(const uint32_t width, const uint32_t height)
    {
        if (EnvFlag("TOD_COMPAT_DISABLE_DISPLAY"))
            return false;
        if (!g_Display.attempted)
        {
            g_Display.attempted = true;
            TraceLog("d3d9: SDL_InitSubSystem...\n");
            if (SDL_InitSubSystem(SDL_INIT_VIDEO) == 0)
            {
                TraceLog("d3d9: SDL video init ok driver=%s\n",
                         SDL_GetCurrentVideoDriver() ? SDL_GetCurrentVideoDriver()
                                                      : "none");
                SDL_ShowCursor(SDL_DISABLE);
                g_Display.requested = CompatRenderBackendRequested();
                std::vector<CompatRendererKind> candidates;
                switch (g_Display.requested)
                {
                case CompatRendererKind::OpenGL:
                    candidates = { CompatRendererKind::OpenGL,
                                    CompatRendererKind::Software };
                    break;
                case CompatRendererKind::Vulkan:
                    candidates = { CompatRendererKind::Vulkan,
                                    CompatRendererKind::Software };
                    break;
                case CompatRendererKind::Software:
                    candidates = { CompatRendererKind::Software };
                    break;
                case CompatRendererKind::Auto:
                default:
                    candidates = { CompatRendererKind::OpenGL,
                                    CompatRendererKind::Vulkan,
                                    CompatRendererKind::Software };
                    break;
                }
                for (const CompatRendererKind kind : candidates)
                {
                    std::string error;
                    bool ok = false;
                    if (kind == CompatRendererKind::Software)
                        ok = DisplayInitSoftware(width, height);
                    else
                        ok = DisplayInitHardware(kind, width, height, &error);
                    if (ok)
                    {
                        g_Display.active = kind;
                        g_Display.ready = true;
                        if (kind != CompatRendererKind::Software)
                        {
                            std::fprintf(
                                stderr,
                                "render: backend=%s (%s) (requested=%s)\n",
                                CompatRenderBackendName(kind),
                                CompatHardwarePresenterDescription(
                                    g_Display.presenter),
                                CompatRenderBackendName(g_Display.requested));
                            std::fflush(stderr);
                        }
                        break;
                    }
                    if (kind != CompatRendererKind::Software)
                    {
                        std::fprintf(
                            stderr,
                            "render: %s backend unavailable: %s\n",
                            CompatRenderBackendName(kind),
                            error.empty() ? "unknown error" : error.c_str());
                        std::fflush(stderr);
                    }
                }
            }
            TraceLog("d3d9: SDL display init: %s (%ux%u) driver=%s\n",
                     g_Display.ready ? "ok" : "unavailable", width, height,
                     SDL_GetCurrentVideoDriver() ? SDL_GetCurrentVideoDriver() : "none");
        }
        if (!g_Display.ready)
            return false;
        if (g_Display.width != width || g_Display.height != height)
        {
            if (g_Display.window && !requestedFullscreen)
                SDL_SetWindowSize(g_Display.window, static_cast<int>(width),
                                   static_cast<int>(height));
            if (g_Display.active == CompatRendererKind::Software)
            {
                if (!g_Display.renderer)
                {
                    g_Display.ready = false;
                    return false;
                }
                SDL_DestroyTexture(g_Display.texture);
                g_Display.texture = SDL_CreateTexture(
                    g_Display.renderer, SDL_PIXELFORMAT_ARGB8888,
                    SDL_TEXTUREACCESS_STREAMING, static_cast<int>(width),
                    static_cast<int>(height));
                g_Display.width = width;
                g_Display.height = height;
                if (!g_Display.texture)
                {
                    g_Display.ready = false;
                    return false;
                }
            }
            else
            {
                std::string error;
                if (!CompatHardwarePresenterEnsure(g_Display.presenter, width,
                                                    height, &error))
                {
                    std::fprintf(
                        stderr,
                        "render: %s backend resize to %ux%u failed (%s); "
                        "falling back to software\n",
                        CompatRenderBackendName(g_Display.active), width,
                        height,
                        error.empty() ? "unknown error" : error.c_str());
                    std::fflush(stderr);
                    DisplayFallbackToSoftware();
                    return DisplayEnsure(width, height);
                }
                g_Display.width = width;
                g_Display.height = height;
            }
        }
        return true;
    }

    COMPAT_ALIGNED_STACK bool DisplayPresentGpu(Surface9* surface,
                                                  const bool showFps,
                                                  const double currentFps,
                                                  std::string* error)
    {
        if (!GpuPresenterReady() || !surface ||
            !IsRenderableSurfaceFormat(surface->format))
            return false;
        if (!PrepareSurfaceGpuTarget(surface))
            return false;
        if (!surface->gpuTargetHasData)
        {
            if (!SurfacePixels(surface).empty())
            {
                surface->gpuTargetCpuDirty = true;
                if (!PrepareSurfaceGpuTarget(surface))
                    return false;
            }
            else
            {
                const uint32_t clearColor =
                    surface->format == kFormatX8R8G8B8 ? 0xFF000000u : 0u;
                if (!CompatGpuTargetClear(g_Display.presenter,
                                           surface->gpuTarget, true,
                                           clearColor, true, 1.0f, error))
                    return false;
                surface->gpuTargetHasData = true;
            }
        }
        const uint8_t* fpsRgba = nullptr;
        uint32_t fpsWidth = 0;
        uint32_t fpsHeight = 0;
        if (showFps)
        {
            // Filled in by the FPS overlay RGBA helper when available.
            if (!CompatFpsOverlayBuildRgba(surface->width, surface->height,
                                            currentFps, &fpsRgba,
                                            &fpsWidth, &fpsHeight))
            {
                fpsRgba = nullptr;
                fpsWidth = 0;
                fpsHeight = 0;
            }
        }

        const uint8_t* overlayRgba = nullptr;
        uint32_t overlayWidth = 0;
        uint32_t overlayHeight = 0;
        uint8_t* const ghostOverlay =
            CompatGhostRiderRequested()
                ? CompatGhostRiderBuildOverlay(surface->width,
                                                surface->height,
                                                &overlayWidth,
                                                &overlayHeight)
                : nullptr;
        if (ghostOverlay && overlayWidth && overlayHeight)
        {
            // Composite the small FPS overlay over the full-frame fire overlay.
            if (fpsRgba && fpsWidth && fpsHeight)
            {
                for (uint32_t y = 0; y < fpsHeight && y < overlayHeight; ++y)
                {
                    for (uint32_t x = 0; x < fpsWidth && x < overlayWidth; ++x)
                    {
                        const uint8_t* const sp =
                            fpsRgba + (static_cast<size_t>(y) * fpsWidth + x) * 4u;
                        uint8_t* const dp =
                            ghostOverlay +
                            (static_cast<size_t>(y) * overlayWidth + x) * 4u;
                        if (sp[3] == 0)
                            continue;
                        const float alpha =
                            static_cast<float>(sp[3]) / 255.0f;
                        const float inverse = 1.0f - alpha;
                        for (int c = 0; c < 3; ++c)
                        {
                            dp[c] = static_cast<uint8_t>(std::max(
                                0.0f, std::min(255.0f,
                                    static_cast<float>(sp[c]) * alpha +
                                    static_cast<float>(dp[c]) * inverse)));
                        }
                        dp[3] = static_cast<uint8_t>(std::max<int>(
                            dp[3], sp[3]));
                    }
                }
            }
            overlayRgba = ghostOverlay;
        }
        else if (fpsRgba && fpsWidth && fpsHeight)
        {
            overlayRgba = fpsRgba;
            overlayWidth = fpsWidth;
            overlayHeight = fpsHeight;
        }
        return CompatGpuPresent(g_Display.presenter, surface->gpuTarget,
                                 overlayRgba, overlayWidth, overlayHeight,
                                 error);
    }

    // Builds a BGRA/BGRX frame (with the optional FPS overlay) and presents it
    // through the active OpenGL or Vulkan presenter.
    COMPAT_ALIGNED_STACK bool DisplayPresentHardware(const Surface9* surface,
                                                      const bool showFps,
                                                      const double currentFps,
                                                      std::string* error)
    {
        const std::vector<uint8_t>& pixels = SurfacePixels(surface);
        if (surface->format == kFormatA8R8G8B8 ||
            surface->format == kFormatX8R8G8B8)
        {
            const uint32_t pitch =
                TexturePitch(surface->width, surface->format);
            if (showFps)
            {
                const size_t size =
                    static_cast<size_t>(pitch) * surface->height;
                std::vector<uint8_t> overlay(pixels.begin(),
                                              pixels.begin() + size);
                CompatFpsOverlayDrawArgb8888(
                    overlay.data(), surface->width, surface->height, pitch,
                    currentFps);
                return CompatHardwarePresenterPresent(
                    g_Display.presenter, overlay.data(), surface->width,
                    surface->height, pitch, error);
            }
            return CompatHardwarePresenterPresent(
                g_Display.presenter, pixels.data(), surface->width,
                surface->height, pitch, error);
        }
        const size_t frameSize =
            static_cast<size_t>(surface->width) * surface->height * 4;
        std::vector<uint8_t> converted(frameSize);
        const uint32_t pitch = TexturePitch(surface->width, surface->format);
        const uint32_t bpp = BytesPerPixel(surface->format);
        for (uint32_t y = 0; y < surface->height; ++y)
        {
            const uint8_t* const row = pixels.data() + y * pitch;
            for (uint32_t x = 0; x < surface->width; ++x)
            {
                uint8_t rgba[4] = { 0, 0, 0, 255 };
                if (bpp)
                    UnpackPixel(surface->format, row + x * bpp, rgba);
                uint8_t* const dst =
                    &converted[(static_cast<size_t>(y) * surface->width + x) *
                                4];
                dst[0] = rgba[2];
                dst[1] = rgba[1];
                dst[2] = rgba[0];
                dst[3] = rgba[3];
            }
        }
        if (showFps)
            CompatFpsOverlayDrawArgb8888(converted.data(), surface->width,
                                          surface->height,
                                          surface->width * 4, currentFps);
        return CompatHardwarePresenterPresent(
            g_Display.presenter, converted.data(), surface->width,
            surface->height, surface->width * 4, error);
    }

    COMPAT_ALIGNED_STACK void DisplayPresentSoftware(const Surface9* surface,
                                                      const bool showFps,
                                                      const double currentFps)
    {
        if (!g_Display.ready || !g_Display.texture)
            return;
        const std::vector<uint8_t>& pixels = SurfacePixels(surface);
        if (surface->format == kFormatA8R8G8B8 ||
            surface->format == kFormatX8R8G8B8)
        {
            const uint32_t pitch =
                TexturePitch(surface->width, surface->format);
            if (showFps)
            {
                // Draw the overlay into a scratch copy so the game's
                // render target is not modified.
                const size_t size =
                    static_cast<size_t>(pitch) * surface->height;
                std::vector<uint8_t> overlay(pixels.begin(),
                                              pixels.begin() + size);
                CompatFpsOverlayDrawArgb8888(
                    overlay.data(), surface->width, surface->height, pitch,
                    currentFps);
                SDL_UpdateTexture(g_Display.texture, nullptr, overlay.data(),
                                   static_cast<int>(pitch));
            }
            else
            {
                SDL_UpdateTexture(g_Display.texture, nullptr, pixels.data(),
                                   static_cast<int>(pitch));
            }
        }
        else
        {
            std::vector<uint8_t> converted(
                static_cast<size_t>(surface->width) * surface->height * 4);
            const uint32_t pitch =
                TexturePitch(surface->width, surface->format);
            const uint32_t bpp = BytesPerPixel(surface->format);
            for (uint32_t y = 0; y < surface->height; ++y)
            {
                const uint8_t* const row = pixels.data() + y * pitch;
                for (uint32_t x = 0; x < surface->width; ++x)
                {
                    uint8_t rgba[4] = { 0, 0, 0, 255 };
                    if (bpp)
                        UnpackPixel(surface->format, row + x * bpp, rgba);
                    uint8_t* const dst =
                        &converted[(static_cast<size_t>(y) *
                                         surface->width +
                                     x) *
                                    4];
                    dst[0] = rgba[2];
                    dst[1] = rgba[1];
                    dst[2] = rgba[0];
                    dst[3] = rgba[3];
                }
            }
            if (showFps)
                CompatFpsOverlayDrawArgb8888(converted.data(), surface->width,
                                              surface->height,
                                              surface->width * 4, currentFps);
            SDL_UpdateTexture(g_Display.texture, nullptr, converted.data(),
                               static_cast<int>(surface->width * 4));
        }
        SDL_RenderCopy(g_Display.renderer, g_Display.texture, nullptr, nullptr);
        SDL_RenderPresent(g_Display.renderer);
    }

    COMPAT_ALIGNED_STACK void DisplayPresent(const Surface9* surface)
    {
        if (!surface)
            return;
        Surface9* const mutableSurface =
            const_cast<Surface9*>(surface);
        // Count this present for FPS accounting (and periodic stderr logging)
        // even when no window/display is available, e.g. headless runs or
        // TOD_COMPAT_DISABLE_DISPLAY=1.
        CompatFpsOverlayOnPresent();
        const bool showFps = CompatFpsOverlayEnabled();
        const double currentFps = CompatFpsOverlayCurrentFps();
        EnsureSurfacePixels(const_cast<Surface9*>(surface));
        const bool displayReady =
            (!g_Display.attempted && DisplayEnsure(surface->width, surface->height)) ||
            (g_Display.attempted && g_Display.ready &&
             g_Display.width == surface->width &&
             g_Display.height == surface->height) ||
            (g_Display.attempted && g_Display.ready &&
             DisplayEnsure(surface->width, surface->height));

        if (displayReady)
        {
            // Pump SDL events for the DirectInput shims; SDL_QUIT is
            // deliberately ignored because the engine owns shutdown.
            CompatPumpSdlInput();

            bool presented = false;
            if (GpuPresenterReady() && GpuDrawsAllowed() &&
                mutableSurface->gpuTarget &&
                mutableSurface->gpuTargetHasData)
            {
                std::string error;
                if (DisplayPresentGpu(mutableSurface, showFps, currentFps,
                                       &error))
                {
                    presented = true;
                }
                else
                {
                    SyncSurfaceFromGpu(mutableSurface);
                    std::fprintf(
                        stderr,
                        "render: %s GPU present failed (%s); falling back "
                        "to software\n",
                        CompatRenderBackendName(g_Display.active),
                        error.empty() ? "unknown error" : error.c_str());
                    std::fflush(stderr);
                    DisplayFallbackToSoftware();
                    DisplayEnsure(surface->width, surface->height);
                }
            }
            else if (g_Display.active != CompatRendererKind::Software &&
                     g_Display.presenter)
            {
                std::string error;
                presented = DisplayPresentHardware(
                    surface, showFps, currentFps, &error);
                if (!presented)
                {
                    std::fprintf(
                        stderr,
                        "render: %s backend present failed (%s); falling back "
                        "to software\n",
                        CompatRenderBackendName(g_Display.active),
                        error.empty() ? "unknown error" : error.c_str());
                    std::fflush(stderr);
                    DisplayFallbackToSoftware();
                    DisplayEnsure(surface->width, surface->height);
                }
            }
            if (!presented &&
                g_Display.active == CompatRendererKind::Software &&
                g_Display.ready && g_Display.texture)
                DisplayPresentSoftware(surface, showFps, currentFps);
        }

        const char* const shotEvery =
            std::getenv("TOD_COMPAT_SCREENSHOT_EVERY");
        if (shotEvery && *shotEvery)
        {
            const uint64_t every =
                static_cast<uint64_t>(std::strtoull(shotEvery, nullptr, 10));
            if (every && g_Display.presents % every == 0)
                SaveScreenshot(surface, g_Display.screenshots++);
        }
        const char* const shotFirst =
            std::getenv("TOD_COMPAT_SCREENSHOT_FIRST");
        if (shotFirst && *shotFirst && g_Display.presents == 1)
            SaveScreenshot(surface, g_Display.screenshots++);
        ++g_Display.presents;
    }


    // ----- Surface/Texture/Query/VertexDeclaration vtables ------------------
    int32_t __attribute__((stdcall, force_align_arg_pointer)) Surface_GetDevice(Surface9* self, void** out)
    {
        if (!out)
            return E_POINTER;
        *out = self->device;
        if (self->device)
            ++self->device->base.refCount;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Surface_GetContainer(
        Surface9*, const void*, void** out)
    {
        if (out)
            *out = nullptr;
        return E_NOINTERFACE;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Surface_GetDesc(Surface9* self, D3DSurfaceDesc* desc)
    {
        if (!desc)
            return E_POINTER;
        FillSurfaceDesc(self, desc);
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Surface_LockRect(
        Surface9* self, D3DLockedRect* locked, const void*, uint32_t)
    {
        if (!locked)
            return E_POINTER;
        if (self->gpuTarget && self->gpuTargetHasData &&
            !self->gpuTargetCpuDirty)
            SyncSurfaceFromGpu(self);
        EnsureSurfacePixels(self);
        std::vector<uint8_t>& pixels = SurfacePixels(self);
        InvalidateTexture(self->ownerTexture);
        locked->pitch = static_cast<int32_t>(
            TexturePitch(self->width, self->format));
        locked->bits = pixels.empty() ? nullptr : pixels.data();
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Surface_UnlockRect(Surface9* self)
    {
        MarkSurfaceCpuDirty(self);
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Surface_GetDC(
        Surface9*, uint32_t* out)
    {
        if (out)
            *out = 0;
        return S_OK;
    }

    const void* SurfaceVtable()
    {
        static void* const vtable[] = {
            FunctionAddress(&Com_QueryInterface),      // 0 QueryInterface
            FunctionAddress(&Com_AddRef),              // 1 AddRef
            FunctionAddress(&Com_Release),             // 2 Release
            FunctionAddress(&Surface_GetDevice),        // 3 GetDevice
            FunctionAddress(&Ok5),                     // 4 SetPrivateData
            FunctionAddress(&Ok5),                     // 5 GetPrivateData
            FunctionAddress(&Ok2),                     // 6 FreePrivateData
            FunctionAddress(&Bool0_2),                 // 7 SetPriority
            FunctionAddress(&Bool0_1),                 // 8 GetPriority
            FunctionAddress(&Void1),                   // 9 PreLoad
            FunctionAddress(&Uint1),                   // 10 GetType -> SURFACE
            FunctionAddress(&Surface_GetContainer),     // 11 GetContainer
            FunctionAddress(&Surface_GetDesc),          // 12 GetDesc
            FunctionAddress(&Surface_LockRect),         // 13 LockRect
            FunctionAddress(&Surface_UnlockRect),       // 14 UnlockRect
            FunctionAddress(&Surface_GetDC),            // 15 GetDC
            FunctionAddress(&Ok2),                     // 16 ReleaseDC
        };
        return vtable;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Texture_GetDevice(Texture9* self, void** out)
    {
        if (!out)
            return E_POINTER;
        *out = self->device;
        if (self->device)
            ++self->device->base.refCount;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Texture_GetLevelDesc(
        Texture9* self, uint32_t level, D3DSurfaceDesc* desc)
    {
        if (!desc)
            return E_POINTER;
        const uint32_t shift = std::min(level, 31u);
        desc->format = self->format;
        desc->type = 3; // D3DRTYPE_TEXTURE
        desc->usage = 0;
        desc->pool = 1; // D3DPOOL_MANAGED
        desc->multiSampleType = 0;
        desc->multiSampleQuality = 0;
        desc->width = std::max(1u, self->width >> shift);
        desc->height = std::max(1u, self->height >> shift);
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Texture_GetSurfaceLevel(
        Texture9* self, uint32_t, Surface9** out)
    {
        if (!out)
            return E_POINTER;
        if (!self->level0Surface)
        {
            self->level0Surface = CreateSurface(
                self->device, self->width, self->height, self->format, 0);
            self->level0Surface->ownerTexture = self;
        }
        ++self->level0Surface->base.refCount;
        *out = self->level0Surface;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Texture_LockRect(
        Texture9* self, uint32_t level, D3DLockedRect* locked,
        const void*, uint32_t)
    {
        if (!locked)
            return E_POINTER;
        if (level == 0 && self->level0Surface)
            SyncSurfaceFromGpu(self->level0Surface);
        if (self->levelOffsets.empty())
            AllocateTextureLevels(self);
        EnsureTexturePixels(self);
        const uint32_t maxLevel =
            self->levelOffsets.empty()
                ? 0u
                : static_cast<uint32_t>(self->levelOffsets.size() - 1);
        const uint32_t lvl = std::min(level, maxLevel);
        const uint32_t levelWidth = std::max(1u, self->width >> lvl);
        const uint32_t offset =
            self->levelOffsets.empty() ? 0u : self->levelOffsets[lvl];
        locked->pitch = static_cast<int32_t>(
            TexturePitch(levelWidth, self->format));
        locked->bits = (self->pixels.empty() || offset >= self->pixels.size())
                            ? nullptr
                            : self->pixels.data() + offset;
        InvalidateTexture(self);
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Texture_UnlockRect(
        Texture9* self, uint32_t level)
    {
        if (level == 0)
            MarkTextureCpuDirty(self);
        else
            InvalidateTexture(self);
        return S_OK;
    }

    const void* TextureVtable()
    {
        static void* const vtable[] = {
            FunctionAddress(&Com_QueryInterface),      // 0 QueryInterface
            FunctionAddress(&Com_AddRef),              // 1 AddRef
            FunctionAddress(&Com_Release),             // 2 Release
            FunctionAddress(&Texture_GetDevice),        // 3 GetDevice
            FunctionAddress(&Ok5),                     // 4 SetPrivateData
            FunctionAddress(&Ok5),                     // 5 GetPrivateData
            FunctionAddress(&Ok2),                     // 6 FreePrivateData
            FunctionAddress(&Bool0_2),                 // 7 SetPriority
            FunctionAddress(&Bool0_1),                 // 8 GetPriority
            FunctionAddress(&Void1),                   // 9 PreLoad
            FunctionAddress(&Uint1),                   // 10 GetType -> TEXTURE
            FunctionAddress(&Bool0_2),                 // 11 SetLOD
            FunctionAddress(&Bool0_1),                 // 12 GetLOD
            FunctionAddress(&Uint1),                   // 13 GetLevelCount
            FunctionAddress(&Bool0_2),                 // 14 SetAutoGenFilterType
            FunctionAddress(&Bool0_1),                 // 15 GetAutoGenFilterType
            FunctionAddress(&Void1),                   // 16 GenerateMipSubLevels
            FunctionAddress(&Texture_GetLevelDesc),     // 17 GetLevelDesc
            FunctionAddress(&Texture_GetSurfaceLevel),  // 18 GetSurfaceLevel
            FunctionAddress(&Texture_LockRect),         // 19 LockRect
            FunctionAddress(&Texture_UnlockRect),       // 20 UnlockRect
            FunctionAddress(&Ok2),                     // 21 AddDirtyRect
        };
        return vtable;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Query_GetDevice(Query9* self, void** out)
    {
        if (!out)
            return E_POINTER;
        *out = self->device;
        if (self->device)
            ++self->device->base.refCount;
        return S_OK;
    }

    uint32_t __attribute__((stdcall, force_align_arg_pointer)) Query_GetType(Query9* self)
    {
        return self->type;
    }

    uint32_t __attribute__((stdcall, force_align_arg_pointer)) Query_GetDataSize(Query9*)
    {
        return 4;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Query_Issue(Query9*, uint32_t)
    {
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Query_GetData(
        Query9*, void* data, uint32_t size, uint32_t)
    {
        if (data && size >= 4)
            *static_cast<uint32_t*>(data) = 0;
        return S_OK;
    }

    const void* QueryVtable()
    {
        static void* const vtable[] = {
            FunctionAddress(&Com_QueryInterface),  // 0 QueryInterface
            FunctionAddress(&Com_AddRef),          // 1 AddRef
            FunctionAddress(&Com_Release),         // 2 Release
            FunctionAddress(&Query_GetDevice),     // 3 GetDevice
            FunctionAddress(&Query_GetType),       // 4 GetType
            FunctionAddress(&Query_GetDataSize),   // 5 GetDataSize
            FunctionAddress(&Query_Issue),         // 6 Issue
            FunctionAddress(&Query_GetData),       // 7 GetData
        };
        return vtable;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Decl_GetDevice(
        VertexDeclaration9* self, void** out)
    {
        if (!out)
            return E_POINTER;
        *out = self->device;
        if (self->device)
            ++self->device->base.refCount;
        return S_OK;
    }

    const void* VertexDeclarationVtable()
    {
        static void* const vtable[] = {
            FunctionAddress(&Com_QueryInterface),  // 0 QueryInterface
            FunctionAddress(&Com_AddRef),          // 1 AddRef
            FunctionAddress(&Com_Release),         // 2 Release
            FunctionAddress(&Decl_GetDevice),      // 3 GetDevice
            FunctionAddress(&Ok3),                 // 4 GetDeclaration
        };
        return vtable;
    }

    // ----- Vertex/index buffer vtables -------------------------------------
    int32_t __attribute__((stdcall, force_align_arg_pointer)) VB_GetDevice(
        VertexBuffer9* self, void** out)
    {
        if (!out)
            return E_POINTER;
        *out = self->device;
        if (self->device)
            ++self->device->base.refCount;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) VB_Lock(
        VertexBuffer9* self, uint32_t offset, uint32_t size,
        void** data, uint32_t)
    {
        if (!data)
            return E_POINTER;
        if (offset > self->data.size())
            self->data.resize(offset, 0);
        if (size && offset + size > self->data.size())
            self->data.resize(offset + size, 0);
        *data = self->data.empty() ? nullptr : self->data.data() + offset;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) VB_GetDesc(
        VertexBuffer9* self, void* desc)
    {
        if (!desc)
            return E_POINTER;
        uint32_t* const words = static_cast<uint32_t*>(desc);
        words[0] = 0; // Format
        words[1] = 6; // D3DRTYPE_VERTEXBUFFER
        words[2] = 0; // Usage
        words[3] = 0; // Pool
        words[4] = static_cast<uint32_t>(self->data.size());
        words[5] = self->fvf;
        return S_OK;
    }

    const void* VertexBufferVtable()
    {
        static void* const vtable[] = {
            FunctionAddress(&Com_QueryInterface),  // 0 QueryInterface
            FunctionAddress(&Com_AddRef),          // 1 AddRef
            FunctionAddress(&Com_Release),         // 2 Release
            FunctionAddress(&VB_GetDevice),        // 3 GetDevice
            FunctionAddress(&Ok5),                 // 4 SetPrivateData
            FunctionAddress(&Ok5),                 // 5 GetPrivateData
            FunctionAddress(&Ok2),                 // 6 FreePrivateData
            FunctionAddress(&Bool0_2),             // 7 SetPriority
            FunctionAddress(&Bool0_1),             // 8 GetPriority
            FunctionAddress(&Void1),               // 9 PreLoad
            FunctionAddress(&Uint1),               // 10 GetType -> VERTEXBUFFER
            FunctionAddress(&VB_Lock),             // 11 Lock
            FunctionAddress(&Ok1),                 // 12 Unlock
            FunctionAddress(&VB_GetDesc),          // 13 GetDesc
        };
        return vtable;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) IB_GetDevice(
        IndexBuffer9* self, void** out)
    {
        if (!out)
            return E_POINTER;
        *out = self->device;
        if (self->device)
            ++self->device->base.refCount;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) IB_Lock(
        IndexBuffer9* self, uint32_t offset, uint32_t size,
        void** data, uint32_t)
    {
        if (!data)
            return E_POINTER;
        if (offset > self->data.size())
            self->data.resize(offset, 0);
        if (size && offset + size > self->data.size())
            self->data.resize(offset + size, 0);
        *data = self->data.empty() ? nullptr : self->data.data() + offset;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) IB_GetDesc(
        IndexBuffer9* self, void* desc)
    {
        if (!desc)
            return E_POINTER;
        uint32_t* const words = static_cast<uint32_t*>(desc);
        words[0] = self->format;
        words[1] = 7; // D3DRTYPE_INDEXBUFFER
        words[2] = 0;
        words[3] = 0;
        words[4] = static_cast<uint32_t>(self->data.size());
        return S_OK;
    }

    const void* IndexBufferVtable()
    {
        static void* const vtable[] = {
            FunctionAddress(&Com_QueryInterface),  // 0 QueryInterface
            FunctionAddress(&Com_AddRef),          // 1 AddRef
            FunctionAddress(&Com_Release),         // 2 Release
            FunctionAddress(&IB_GetDevice),        // 3 GetDevice
            FunctionAddress(&Ok5),                 // 4 SetPrivateData
            FunctionAddress(&Ok5),                 // 5 GetPrivateData
            FunctionAddress(&Ok2),                 // 6 FreePrivateData
            FunctionAddress(&Bool0_2),             // 7 SetPriority
            FunctionAddress(&Bool0_1),             // 8 GetPriority
            FunctionAddress(&Void1),               // 9 PreLoad
            FunctionAddress(&Uint1),               // 10 GetType -> INDEXBUFFER
            FunctionAddress(&IB_Lock),             // 11 Lock
            FunctionAddress(&Ok1),                 // 12 Unlock
            FunctionAddress(&IB_GetDesc),          // 13 GetDesc
        };
        return vtable;
    }

    // ----- Device state ------------------------------------------------------
    constexpr uint32_t kRsZEnable = 7;
    constexpr uint32_t kRsZWriteEnable = 14;
    constexpr uint32_t kRsAlphaTestEnable = 15;
    constexpr uint32_t kRsSrcBlend = 19;
    constexpr uint32_t kRsDestBlend = 20;
    constexpr uint32_t kRsCullMode = 22;
    constexpr uint32_t kRsZFunc = 23;
    constexpr uint32_t kRsAlphaRef = 24;
    constexpr uint32_t kRsAlphaFunc = 25;
    constexpr uint32_t kRsAlphaBlendEnable = 27;
    constexpr uint32_t kRsFogEnable = 28;
    constexpr uint32_t kRsFogColor = 34;
    constexpr uint32_t kRsScissorTestEnable = 174;
    constexpr uint32_t kRsColorWriteEnable = 168;
    constexpr uint32_t kRsTextureFactor = 60;
    constexpr uint32_t kRsBlendOp = 171;
    constexpr uint32_t kRsSeparateAlphaBlendEnable = 206;
    constexpr uint32_t kRsSrcBlendAlpha = 207;
    constexpr uint32_t kRsDestBlendAlpha = 208;
    constexpr uint32_t kRsBlendOpAlpha = 209;

    constexpr uint32_t kTsColorOp = 1;
    constexpr uint32_t kTsColorArg1 = 2;
    constexpr uint32_t kTsColorArg2 = 3;
    constexpr uint32_t kTsAlphaOp = 4;
    constexpr uint32_t kTsAlphaArg1 = 5;
    constexpr uint32_t kTsAlphaArg2 = 6;
    constexpr uint32_t kTsTexCoordIndex = 11;
    constexpr uint32_t kTsColorArg0 = 26;
    constexpr uint32_t kTsAlphaArg0 = 27;
    constexpr uint32_t kTsConstant = 32;

    constexpr uint32_t kSampAddressU = 1;
    constexpr uint32_t kSampAddressV = 2;
    constexpr uint32_t kSampMagFilter = 5;
    constexpr uint32_t kSampMinFilter = 6;
    constexpr uint32_t kSampMipFilter = 7;

    void SetIdentityMatrix(float* m)
    {
        std::memset(m, 0, 16 * sizeof(float));
        m[0] = m[5] = m[10] = m[15] = 1.0f;
    }

    void InitDeviceState(Direct3DDevice9* device)
    {
        std::memset(device->renderState, 0, sizeof(device->renderState));
        device->renderState[kRsZEnable] = 1;
        device->renderState[8] = 3;  // FILLMODE = SOLID
        device->renderState[9] = 2;  // SHADEMODE = GOURAUD
        device->renderState[kRsZWriteEnable] = 1;
        device->renderState[16] = 1; // LASTPIXEL
        device->renderState[kRsSrcBlend] = 2; // ONE
        device->renderState[kRsDestBlend] = 1; // ZERO
        device->renderState[kRsCullMode] = 3; // CCW
        device->renderState[kRsZFunc] = 4; // LESS
        device->renderState[kRsAlphaFunc] = 8; // ALWAYS
        device->renderState[kRsColorWriteEnable] = 0x0F;
        device->renderState[kRsTextureFactor] = 0xFFFFFFFFu;
        device->renderState[171] = 1; // BLENDOP = ADD
        device->renderState[172] = 1; // ALPHABLENDOP = ADD

        for (uint32_t stage = 0; stage < kMaxStages; ++stage)
        {
            for (uint32_t state = 0; state < 36; ++state)
                device->texStageState[stage][state] = 0;
            device->texStageState[stage][kTsColorOp] =
                stage == 0 ? 5u : 1u; // MODULATE / DISABLE
            device->texStageState[stage][kTsColorArg0] = 1; // CURRENT
            device->texStageState[stage][kTsColorArg1] = 2; // TEXTURE
            device->texStageState[stage][kTsColorArg2] = 1; // CURRENT
            device->texStageState[stage][kTsAlphaOp] =
                stage == 0 ? 5u : 1u;
            device->texStageState[stage][kTsAlphaArg0] = 1; // CURRENT
            device->texStageState[stage][kTsAlphaArg1] = 2; // TEXTURE
            device->texStageState[stage][kTsAlphaArg2] = 1; // CURRENT
            device->texStageState[stage][kTsTexCoordIndex] = stage;

            for (uint32_t state = 0; state < 16; ++state)
                device->samplerState[stage][state] = 0;
            device->samplerState[stage][kSampAddressU] = 1; // WRAP
            device->samplerState[stage][kSampAddressV] = 1;
            device->samplerState[stage][kSampMagFilter] = 1; // POINT
            device->samplerState[stage][kSampMinFilter] = 1;
            device->samplerState[stage][kSampMipFilter] = 1;

            device->textures[stage] = nullptr;
        }

        SetIdentityMatrix(device->worldMatrix);
        SetIdentityMatrix(device->viewMatrix);
        SetIdentityMatrix(device->projectionMatrix);

        for (uint32_t stream = 0; stream < kMaxStreams; ++stream)
        {
            device->streams[stream] = nullptr;
            device->streamOffsets[stream] = 0;
            device->streamStrides[stream] = 0;
        }
        device->fvf = 0;
        device->indices = nullptr;
        device->baseVertexIndex = 0;
        device->renderTargets[0] = nullptr;
        device->renderTargetCount = 0;
        device->viewport.x = 0;
        device->viewport.y = 0;
        device->viewport.width = device->backWidth;
        device->viewport.height = device->backHeight;
        device->viewport.minZ = 0.0f;
        device->viewport.maxZ = 1.0f;
        device->scissorRect[0] = 0;
        device->scissorRect[1] = 0;
        device->scissorRect[2] = static_cast<int32_t>(device->backWidth);
        device->scissorRect[3] = static_cast<int32_t>(device->backHeight);
        device->inScene = false;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_SetRenderState(
        Direct3DDevice9* self, uint32_t state, uint32_t value)
    {
        if (state < 256)
            self->renderState[state] = value;
        TraceLog("d3d9: SetRenderState(%u, 0x%08X)\n", state, value);
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_SetTextureStageState(
        Direct3DDevice9* self, uint32_t stage, uint32_t state, uint32_t value)
    {
        if (stage < kMaxStages && state < 36)
            self->texStageState[stage][state] = value;
        TraceLog("d3d9: SetTextureStageState(%u, %u, 0x%08X)\n", stage, state,
                 value);
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_SetSamplerState(
        Direct3DDevice9* self, uint32_t stage, uint32_t state, uint32_t value)
    {
        if (stage < kMaxStages && state < 16)
            self->samplerState[stage][state] = value;
        TraceLog("d3d9: SetSamplerState(%u, %u, 0x%08X)\n", stage, state,
                 value);
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_SetTexture(
        Direct3DDevice9* self, uint32_t stage, Texture9* texture)
    {
        if (stage < kMaxStages)
            self->textures[stage] = texture;
        TraceLog("d3d9: SetTexture(%u, %p)\n", stage,
                 static_cast<void*>(texture));
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_SetFVF(
        Direct3DDevice9* self, uint32_t fvf)
    {
        self->fvf = fvf;
        TraceLog("d3d9: SetFVF(0x%08X)\n", fvf);
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_SetStreamSource(
        Direct3DDevice9* self, uint32_t stream, VertexBuffer9* buffer,
        uint32_t offset, uint32_t stride)
    {
        if (stream < kMaxStreams)
        {
            self->streams[stream] = buffer;
            self->streamOffsets[stream] = offset;
            self->streamStrides[stream] = stride;
        }
        TraceLog("d3d9: SetStreamSource(%u, %p, offset=%u, stride=%u)\n",
                 stream, static_cast<void*>(buffer), offset, stride);
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_SetIndices(
        Direct3DDevice9* self, IndexBuffer9* buffer)
    {
        self->indices = buffer;
        TraceLog("d3d9: SetIndices(%p)\n", static_cast<void*>(buffer));
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_SetTransform(
        Direct3DDevice9* self, uint32_t state, const float* matrix)
    {
        if (matrix)
        {
            if (state == 256)
                std::memcpy(self->worldMatrix, matrix, 16 * sizeof(float));
            else if (state == 2)
                std::memcpy(self->viewMatrix, matrix, 16 * sizeof(float));
            else if (state == 3)
                std::memcpy(self->projectionMatrix, matrix,
                             16 * sizeof(float));
        }
        TraceLog("d3d9: SetTransform(%u, %p)\n", state,
                 static_cast<const void*>(matrix));
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_SetViewport(
        Direct3DDevice9* self, const D3DViewport9* viewport)
    {
        if (viewport)
            self->viewport = *viewport;
        TraceLog("d3d9: SetViewport(%u,%u %ux%u z=%g..%g)\n",
                 viewport ? viewport->x : 0, viewport ? viewport->y : 0,
                 viewport ? viewport->width : 0,
                 viewport ? viewport->height : 0,
                 viewport ? viewport->minZ : 0.0f,
                 viewport ? viewport->maxZ : 0.0f);
        return S_OK;
    }

    // ----- Fixed-function software rasterizer -------------------------------
    struct VertexLayout
    {
        uint32_t stride;
        bool pretransformed;
        uint32_t positionOffset;
        int32_t diffuseOffset;
        int32_t specularOffset;
        int32_t texOffset[kMaxStages];
        uint32_t texDim[kMaxStages];
        bool valid;
    };

    VertexLayout BuildVertexLayout(const uint32_t fvf, const uint32_t strideOverride)
    {
        VertexLayout layout = {};
        layout.diffuseOffset = -1;
        layout.specularOffset = -1;
        for (uint32_t i = 0; i < kMaxStages; ++i)
        {
            layout.texOffset[i] = -1;
            layout.texDim[i] = 2;
        }
        layout.valid = false;

        const uint32_t posMask = fvf & 0x00Eu;
        uint32_t offset = 0;
        layout.positionOffset = 0;
        if (posMask == 0x002u) // D3DFVF_XYZ
        {
            layout.pretransformed = false;
            offset += 12;
        }
        else if (posMask == 0x004u) // D3DFVF_XYZRHW
        {
            layout.pretransformed = true;
            offset += 16;
        }
        else if (posMask >= 0x006u) // D3DFVF_XYZB1..XYZB5
        {
            layout.pretransformed = false;
            offset += 12;
            offset += ((posMask - 0x004u) / 2u) * 4u;
        }
        else
        {
            return layout;
        }

        if (fvf & 0x010u) // NORMAL
            offset += 12;
        if (fvf & 0x020u) // PSIZE
            offset += 4;
        if (fvf & 0x040u) // DIFFUSE
        {
            layout.diffuseOffset = static_cast<int32_t>(offset);
            offset += 4;
        }
        if (fvf & 0x080u) // SPECULAR
        {
            layout.specularOffset = static_cast<int32_t>(offset);
            offset += 4;
        }

        const uint32_t texCount = std::min((fvf >> 8) & 0x0Fu, kMaxStages);
        const uint32_t texSizes = fvf >> 16;
        for (uint32_t i = 0; i < texCount; ++i)
        {
            const uint32_t bits = (texSizes >> (3u * i)) & 0x07u;
            uint32_t dim = bits == 0 ? 2u : bits;
            if (dim > 4)
                dim = 2;
            layout.texOffset[i] = static_cast<int32_t>(offset);
            layout.texDim[i] = dim;
            offset += dim * 4u;
        }

        layout.stride = strideOverride ? strideOverride : offset;
        layout.valid = layout.stride > 0 && layout.stride >= offset;
        return layout;
    }

    struct RasterVertex
    {
        float sx;
        float sy;
        float sz;
        float invW;
        float diffuse[4];
        float specular[4];
        float texcoord[kMaxStages][2];
        bool visible;
    };

    void TransformPosition(const float* m, const float* in, float* out)
    {
        for (int j = 0; j < 4; ++j)
        {
            out[j] = in[0] * m[j] + in[1] * m[4 + j] +
                     in[2] * m[8 + j] + in[3] * m[12 + j];
        }
    }

    void DecodeColor(const uint32_t color, float* rgba)
    {
        rgba[0] = static_cast<float>((color >> 16) & 0xFFu) / 255.0f;
        rgba[1] = static_cast<float>((color >> 8) & 0xFFu) / 255.0f;
        rgba[2] = static_cast<float>(color & 0xFFu) / 255.0f;
        rgba[3] = static_cast<float>((color >> 24) & 0xFFu) / 255.0f;
    }

    void DecodeVertex(const Direct3DDevice9* device, const VertexLayout& layout,
                       const uint8_t* raw, RasterVertex& out)
    {
        out.visible = true;
        const float* const pos =
            reinterpret_cast<const float*>(raw + layout.positionOffset);
        if (layout.pretransformed)
        {
            out.sx = pos[0];
            out.sy = pos[1];
            out.sz = pos[2];
            out.invW = 1.0f;
        }
        else
        {
            const float input[4] = { pos[0], pos[1], pos[2], 1.0f };
            float world[4];
            float view[4];
            float clip[4];
            TransformPosition(device->worldMatrix, input, world);
            TransformPosition(device->viewMatrix, world, view);
            TransformPosition(device->projectionMatrix, view, clip);
            if (clip[3] <= 1.0e-6f)
            {
                out.visible = false;
                out.sx = 0.0f;
                out.sy = 0.0f;
                out.sz = 0.0f;
                out.invW = 1.0f;
            }
            else
            {
                const D3DViewport9& vp = device->viewport;
                const float invW = 1.0f / clip[3];
                const float vpWidth = vp.width ? static_cast<float>(vp.width)
                                                : static_cast<float>(device->backWidth);
                const float vpHeight = vp.height ? static_cast<float>(vp.height)
                                                  : static_cast<float>(device->backHeight);
                out.sx = (clip[0] * invW * 0.5f + 0.5f) * vpWidth +
                          static_cast<float>(vp.x);
                out.sy = (0.5f - clip[1] * invW * 0.5f) * vpHeight +
                          static_cast<float>(vp.y);
                out.sz = vp.minZ + clip[2] * invW * (vp.maxZ - vp.minZ);
                out.invW = invW;
            }
        }

        if (layout.diffuseOffset >= 0)
        {
            uint32_t color = 0;
            std::memcpy(&color, raw + layout.diffuseOffset, 4);
            DecodeColor(color, out.diffuse);
        }
        else
        {
            out.diffuse[0] = out.diffuse[1] = out.diffuse[2] = out.diffuse[3] = 1.0f;
        }
        if (layout.specularOffset >= 0)
        {
            uint32_t color = 0;
            std::memcpy(&color, raw + layout.specularOffset, 4);
            DecodeColor(color, out.specular);
        }
        else
        {
            out.specular[0] = out.specular[1] = out.specular[2] = out.specular[3] = 0.0f;
        }
        for (uint32_t stage = 0; stage < kMaxStages; ++stage)
        {
            out.texcoord[stage][0] = 0.0f;
            out.texcoord[stage][1] = 0.0f;
            if (layout.texOffset[stage] >= 0)
            {
                const float* const uv =
                    reinterpret_cast<const float*>(raw + layout.texOffset[stage]);
                out.texcoord[stage][0] = uv[0];
                out.texcoord[stage][1] = uv[1];
            }
        }
    }

    struct StageInfo
    {
        uint32_t colorOp;
        uint32_t colorArg0;
        uint32_t colorArg1;
        uint32_t colorArg2;
        uint32_t alphaOp;
        uint32_t alphaArg0;
        uint32_t alphaArg1;
        uint32_t alphaArg2;
        uint32_t coordSet;
        const uint8_t* rgba;
        uint32_t width;
        uint32_t height;
        uint32_t addressU;
        uint32_t addressV;
        bool linear;
        bool hasTexture;
    };

    uint32_t BuildStageInfo(const Direct3DDevice9* device, StageInfo* stages,
                             float* textureFactor)
    {
        const uint32_t tf = device->renderState[kRsTextureFactor];
        textureFactor[0] = static_cast<float>((tf >> 16) & 0xFFu) / 255.0f;
        textureFactor[1] = static_cast<float>((tf >> 8) & 0xFFu) / 255.0f;
        textureFactor[2] = static_cast<float>(tf & 0xFFu) / 255.0f;
        textureFactor[3] = static_cast<float>((tf >> 24) & 0xFFu) / 255.0f;

        uint32_t count = 0;
        for (uint32_t i = 0; i < kMaxStages; ++i)
        {
            StageInfo& stage = stages[i];
            std::memset(&stage, 0, sizeof(stage));
            stage.colorOp = device->texStageState[i][kTsColorOp];
            if (stage.colorOp == 0 || stage.colorOp == 1) // unset / DISABLE
                break;
            stage.colorArg0 = device->texStageState[i][kTsColorArg0];
            stage.colorArg1 = device->texStageState[i][kTsColorArg1];
            stage.colorArg2 = device->texStageState[i][kTsColorArg2];
            stage.alphaOp = device->texStageState[i][kTsAlphaOp];
            stage.alphaArg0 = device->texStageState[i][kTsAlphaArg0];
            stage.alphaArg1 = device->texStageState[i][kTsAlphaArg1];
            stage.alphaArg2 = device->texStageState[i][kTsAlphaArg2];
            stage.coordSet =
                device->texStageState[i][kTsTexCoordIndex] & 0xFFFFu;
            if (stage.coordSet >= kMaxStages)
                stage.coordSet = i;
            Texture9* const texture = device->textures[i];
            // D3D9: a stage whose COLORARG1 is D3DTA_TEXTURE but has no
            // texture bound is not processed (nor are later stages).
            if (!texture && (stage.colorArg1 & 0x0Fu) == 2u)
                break;
            if (texture)
            {
                stage.rgba = TextureRgba(texture);
                stage.width = texture->width;
                stage.height = texture->height;
                stage.hasTexture = stage.rgba != nullptr;
            }
            stage.addressU = device->samplerState[i][kSampAddressU];
            stage.addressV = device->samplerState[i][kSampAddressV];
            const uint32_t mag = device->samplerState[i][kSampMagFilter];
            const uint32_t min = device->samplerState[i][kSampMinFilter];
            stage.linear = mag >= 2u || min >= 2u;
            ++count;
        }
        return count;
    }

    inline void FetchTexel(const StageInfo& stage, int x, int y, float* out)
    {
        if (!stage.hasTexture || !stage.rgba || stage.width == 0 ||
            stage.height == 0)
        {
            out[0] = out[1] = out[2] = out[3] = 1.0f;
            return;
        }
        const int w = static_cast<int>(stage.width);
        const int h = static_cast<int>(stage.height);
        int cx = x;
        int cy = y;
        if (stage.addressU == 3u) // CLAMP
        {
            cx = std::clamp(cx, 0, w - 1);
        }
        else if (stage.addressU == 2u) // MIRROR
        {
            const int period = 2 * w;
            cx %= period;
            if (cx < 0)
                cx += period;
            if (cx >= w)
                cx = period - 1 - cx;
        }
        else // WRAP
        {
            cx %= w;
            if (cx < 0)
                cx += w;
        }
        if (stage.addressV == 3u)
        {
            cy = std::clamp(cy, 0, h - 1);
        }
        else if (stage.addressV == 2u)
        {
            const int period = 2 * h;
            cy %= period;
            if (cy < 0)
                cy += period;
            if (cy >= h)
                cy = period - 1 - cy;
        }
        else
        {
            cy %= h;
            if (cy < 0)
                cy += h;
        }
        const uint8_t* const p =
            stage.rgba + (static_cast<size_t>(cy) * stage.width +
                           static_cast<size_t>(cx)) * 4u;
        out[0] = static_cast<float>(p[0]) * (1.0f / 255.0f);
        out[1] = static_cast<float>(p[1]) * (1.0f / 255.0f);
        out[2] = static_cast<float>(p[2]) * (1.0f / 255.0f);
        out[3] = static_cast<float>(p[3]) * (1.0f / 255.0f);
    }

    inline void SampleTexture(const StageInfo& stage, const float u,
                               const float v, float* out)
    {
        if (!stage.hasTexture)
        {
            out[0] = out[1] = out[2] = out[3] = 1.0f;
            return;
        }
        const float fw = static_cast<float>(stage.width);
        const float fh = static_cast<float>(stage.height);
        if (!stage.linear)
        {
            const int x = static_cast<int>(std::floor(u * fw));
            const int y = static_cast<int>(std::floor(v * fh));
            FetchTexel(stage, x, y, out);
            return;
        }
        const float xf = u * fw - 0.5f;
        const float yf = v * fh - 0.5f;
        const float fx0 = std::floor(xf);
        const float fy0 = std::floor(yf);
        const float tx = xf - fx0;
        const float ty = yf - fy0;
        const int x0 = static_cast<int>(fx0);
        const int y0 = static_cast<int>(fy0);
        float c00[4];
        float c10[4];
        float c01[4];
        float c11[4];
        FetchTexel(stage, x0, y0, c00);
        FetchTexel(stage, x0 + 1, y0, c10);
        FetchTexel(stage, x0, y0 + 1, c01);
        FetchTexel(stage, x0 + 1, y0 + 1, c11);
        for (int i = 0; i < 4; ++i)
        {
            const float top = c00[i] + (c10[i] - c00[i]) * tx;
            const float bottom = c01[i] + (c11[i] - c01[i]) * tx;
            out[i] = top + (bottom - top) * ty;
        }
    }

    inline void EvaluatePixel(const StageInfo* const stages,
                               const uint32_t stageCount,
                               const float* const tfactor,
                               const float* const diffuse,
                               const float* const specular,
                               const float* const uvs, float* const result)
    {
        float current[4] = { diffuse[0], diffuse[1], diffuse[2], diffuse[3] };
        for (uint32_t i = 0; i < stageCount; ++i)
        {
            const StageInfo& stage = stages[i];
            float texture[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
            if (stage.hasTexture)
                SampleTexture(stage, uvs[i * 2u + 0u], uvs[i * 2u + 1u],
                               texture);
            float arg0[4];
            float arg1[4];
            float arg2[4];
            TextureCombinerGetArg(stage.colorArg0, diffuse, specular, texture, tfactor,
                        current, arg0);
            TextureCombinerGetArg(stage.colorArg1, diffuse, specular, texture, tfactor,
                        current, arg1);
            TextureCombinerGetArg(stage.colorArg2, diffuse, specular, texture, tfactor,
                        current, arg2);
            float color[3];
            TextureCombinerCombineColor(stage.colorOp, arg0, arg1, arg2, diffuse, texture,
                          current, tfactor, color);
            float alpha = current[3];
            if (stage.alphaOp != 0 && stage.alphaOp != 1)
            {
                float aarg0[4];
                float aarg1[4];
                float aarg2[4];
                TextureCombinerGetArg(stage.alphaArg0, diffuse, specular, texture,
                            tfactor, current, aarg0);
                TextureCombinerGetArg(stage.alphaArg1, diffuse, specular, texture,
                            tfactor, current, aarg1);
                TextureCombinerGetArg(stage.alphaArg2, diffuse, specular, texture,
                            tfactor, current, aarg2);
                alpha = TextureCombinerCombineAlpha(stage.alphaOp, aarg0[3], aarg1[3],
                                      aarg2[3], diffuse[3], texture[3],
                                      current[3], tfactor[3]);
            }
            current[0] = color[0];
            current[1] = color[1];
            current[2] = color[2];
            current[3] = alpha;
        }
        result[0] = current[0];
        result[1] = current[1];
        result[2] = current[2];
        result[3] = current[3];
    }

    inline bool CompareFunc(const uint32_t func, const float value,
                             const float reference)
    {
        switch (func)
        {
        case 1: return false;            // NEVER
        case 2: return value < reference;  // LESS
        case 3: return value == reference; // EQUAL
        case 4: return value <= reference; // LESSEQUAL
        case 5: return value > reference;  // GREATER
        case 6: return value != reference; // NOTEQUAL
        case 7: return value >= reference; // GREATEREQUAL
        case 8: return true;             // ALWAYS
        default: return true;
        }
    }

    inline float BlendFactor(const uint32_t mode, const int component,
                              const float* src, const float* dst,
                              const float* factor)
    {
        switch (mode)
        {
        case 1: return 0.0f;                  // ZERO
        case 2: return 1.0f;                  // ONE
        case 3: return src[component];        // SRCCOLOR
        case 4: return 1.0f - src[component]; // INVSRCCOLOR
        case 5: return src[3];                // SRCALPHA
        case 6: return 1.0f - src[3];         // INVSRCALPHA
        case 7: return dst[3];                // DESTALPHA
        case 8: return 1.0f - dst[3];         // INVDESTALPHA
        case 9: return dst[component];        // DESTCOLOR
        case 10: return 1.0f - dst[component]; // INVDESTCOLOR
        case 11: return std::min(src[3], 1.0f - dst[3]); // SRCALPHASAT
        case 14: return factor[component];    // BLENDFACTOR
        case 15: return 1.0f - factor[component]; // INVBLENDFACTOR
        default: return 1.0f;
        }
    }

    inline float BlendOperation(const uint32_t op, const float a, const float b)
    {
        switch (op)
        {
        case 2: return a - b; // SUBTRACT
        case 3: return b - a; // REVSUBTRACT
        case 4: return std::min(a, b);
        case 5: return std::max(a, b);
        case 1: // ADD
        default: return a + b;
        }
    }

    struct RasterContext
    {
        Surface9* target;
        uint32_t width;
        uint32_t height;
        uint32_t format;
        uint32_t pitch;
        std::vector<uint8_t>* pixels;
        std::vector<float>* depth;
        VertexLayout layout;
        StageInfo stages[kMaxStages];
        uint32_t stageCount;
        float tfactor[4];
        bool alphaTest;
        bool alphaBlend;
        bool zEnable;
        bool zWrite;
        bool separateAlphaBlend;
        uint32_t zFunc;
        uint32_t alphaFunc;
        uint32_t alphaRef;
        uint32_t srcBlend;
        uint32_t destBlend;
        uint32_t blendOp;
        uint32_t srcBlendAlpha;
        uint32_t destBlendAlpha;
        uint32_t blendOpAlpha;
        uint32_t cullMode;
        uint32_t colorWrite;
        int32_t clipMinX;
        int32_t clipMinY;
        int32_t clipMaxX;
        int32_t clipMaxY;
    };

    inline void ShadeFragment(const RasterContext& ctx, const int x,
                               const int y, const float z,
                               const float* const diffuse,
                               const float* const specular,
                               const float* const uvs)
    {
        float result[4];
        EvaluatePixel(ctx.stages, ctx.stageCount, ctx.tfactor, diffuse,
                       specular, uvs, result);
        for (int i = 0; i < 4; ++i)
            result[i] = std::clamp(result[i], 0.0f, 1.0f);

        if (ctx.alphaTest)
        {
            const float alpha = result[3] * 255.0f;
            if (!CompareFunc(ctx.alphaFunc, alpha,
                              static_cast<float>(ctx.alphaRef)))
                return;
        }

        const size_t pixelIndex =
            static_cast<size_t>(y) * ctx.width + static_cast<size_t>(x);
        if (ctx.zEnable)
        {
            const float depth = (*ctx.depth)[pixelIndex];
            if (!CompareFunc(ctx.zFunc, z, depth))
                return;
            if (ctx.zWrite)
                (*ctx.depth)[pixelIndex] = z;
        }

        const uint32_t bpp = BytesPerPixel(ctx.format);
        if (bpp == 0)
            return;
        uint8_t* const address =
            ctx.pixels->data() + static_cast<size_t>(y) * ctx.pitch +
            static_cast<size_t>(x) * bpp;
        uint8_t dstBytes[4] = { 0, 0, 0, 255 };
        UnpackPixel(ctx.format, address, dstBytes);
        float dst[4] = {
            static_cast<float>(dstBytes[0]) / 255.0f,
            static_cast<float>(dstBytes[1]) / 255.0f,
            static_cast<float>(dstBytes[2]) / 255.0f,
            static_cast<float>(dstBytes[3]) / 255.0f,
        };
        float out[4] = { result[0], result[1], result[2], result[3] };
        if (ctx.alphaBlend)
        {
            float factor[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
            for (int i = 0; i < 3; ++i)
            {
                const float srcFactor = BlendFactor(
                    ctx.srcBlend, i, result, dst, factor);
                const float dstFactor = BlendFactor(
                    ctx.destBlend, i, result, dst, factor);
                out[i] = BlendOperation(ctx.blendOp, srcFactor * result[i],
                                         dstFactor * dst[i]);
            }
            const uint32_t srcAlphaMode =
                ctx.separateAlphaBlend ? ctx.srcBlendAlpha : ctx.srcBlend;
            const uint32_t dstAlphaMode =
                ctx.separateAlphaBlend ? ctx.destBlendAlpha : ctx.destBlend;
            const uint32_t alphaOp =
                ctx.separateAlphaBlend ? ctx.blendOpAlpha : ctx.blendOp;
            const float srcFactor = BlendFactor(srcAlphaMode, 3, result, dst,
                                                 factor);
            const float dstFactor = BlendFactor(dstAlphaMode, 3, result, dst,
                                                 factor);
            out[3] = BlendOperation(alphaOp, srcFactor * result[3],
                                     dstFactor * dst[3]);
        }
        for (int i = 0; i < 4; ++i)
            out[i] = std::clamp(out[i], 0.0f, 1.0f);

        if (!(ctx.colorWrite & 1u))
            out[0] = dst[0];
        if (!(ctx.colorWrite & 2u))
            out[1] = dst[1];
        if (!(ctx.colorWrite & 4u))
            out[2] = dst[2];
        if (!(ctx.colorWrite & 8u))
            out[3] = dst[3];

        PackPixel(ctx.format, address,
                  static_cast<uint8_t>(out[0] * 255.0f + 0.5f),
                  static_cast<uint8_t>(out[1] * 255.0f + 0.5f),
                  static_cast<uint8_t>(out[2] * 255.0f + 0.5f),
                  static_cast<uint8_t>(out[3] * 255.0f + 0.5f));
    }

    inline float EdgeFunction(const RasterVertex& a, const RasterVertex& b,
                               const float px, const float py)
    {
        return (b.sx - a.sx) * (py - a.sy) - (b.sy - a.sy) * (px - a.sx);
    }

    // Specialized fixed-function path for the common 2D UI/movie case:
    // 32-bit render target, no depth test, one active texture stage (an
    // optional second stage is folded away when it is a pass-through), and
    // either no blending or classic SRCALPHA/INVSRCALPHA. Affine triangles
    // (the normal case for pretransformed 2D vertices) interpolate all
    // attributes incrementally, so the inner loop is a texel fetch, an
    // optional multiply/bi-linear filter and a store.
    enum FastColorMode
    {
        kFastColorTexture = 0,
        kFastColorDiffuse = 1,
        kFastColorModulateDiffuse = 2,
        kFastColorTFactor = 3,
        kFastColorModulateTFactor = 4,
    };

    enum FastAlphaMode
    {
        kFastAlphaDiffuse = 0,
        kFastAlphaTexture = 1,
        kFastAlphaModulateDiffuse = 2,
        kFastAlphaTFactor = 3,
        kFastAlphaModulateTFactor = 4,
    };

    struct FastConfig
    {
        uint32_t colorMode;
        uint32_t alphaMode;
        const uint8_t* texRgba;
        int texWidth;
        int texHeight;
        bool hasTexture;
        bool linear;
        bool clampU;
        bool clampV;
        bool alphaTest;
        uint32_t alphaFunc;
        float alphaRef;
        bool blend;
        float tfactor[4];
    };

    inline int FastArgSource(const uint32_t arg)
    {
        if ((arg & ~0x0Fu) != 0)
            return -1;
        switch (arg & 0x0Fu)
        {
        case 0: return 0; // diffuse
        case 2: return 1; // texture
        case 3: return 2; // tfactor
        default: return -1;
        }
    }

    inline bool ResolveFastColor(const uint32_t op, const uint32_t arg1,
                                  const uint32_t arg2, uint32_t& mode)
    {
        const int a = FastArgSource(arg1);
        const int b = FastArgSource(arg2);
        if (a < 0 || b < 0)
            return false;
        int source = -1;
        if (op == 2u) // SELECTARG1
            source = a;
        else if (op == 3u) // SELECTARG2
            source = b;
        else if (op == 4u) // MODULATE
        {
            if ((a == 0 && b == 1) || (a == 1 && b == 0))
            {
                mode = kFastColorModulateDiffuse;
                return true;
            }
            if ((a == 2 && b == 1) || (a == 1 && b == 2))
            {
                mode = kFastColorModulateTFactor;
                return true;
            }
            return false;
        }
        else
            return false;
        if (source == 0)
            mode = kFastColorDiffuse;
        else if (source == 1)
            mode = kFastColorTexture;
        else if (source == 2)
            mode = kFastColorTFactor;
        else
            return false;
        return true;
    }

    inline bool ResolveFastAlpha(const uint32_t op, const uint32_t arg1,
                                  const uint32_t arg2, uint32_t& mode)
    {
        const int a = FastArgSource(arg1);
        const int b = FastArgSource(arg2);
        if (a < 0 || b < 0)
            return false;
        int source = -1;
        if (op == 2u) // SELECTARG1
            source = a;
        else if (op == 3u) // SELECTARG2
            source = b;
        else if (op == 4u) // MODULATE
        {
            if ((a == 0 && b == 1) || (a == 1 && b == 0))
            {
                mode = kFastAlphaModulateDiffuse;
                return true;
            }
            if ((a == 2 && b == 1) || (a == 1 && b == 2))
            {
                mode = kFastAlphaModulateTFactor;
                return true;
            }
            return false;
        }
        else
            return false;
        if (source == 0)
            mode = kFastAlphaDiffuse;
        else if (source == 1)
            mode = kFastAlphaTexture;
        else if (source == 2)
            mode = kFastAlphaTFactor;
        else
            return false;
        return true;
    }

    bool PrepareFastConfig(const RasterContext& ctx, FastConfig& cfg)
    {
        if (ctx.format != kFormatA8R8G8B8 && ctx.format != kFormatX8R8G8B8)
            return false;
        if (ctx.zEnable || ctx.colorWrite != 0x0Fu)
            return false;
        if (ctx.alphaBlend &&
            !(ctx.blendOp == 1u && ctx.srcBlend == 5u &&
              ctx.destBlend == 6u && !ctx.separateAlphaBlend))
            return false;
        if (ctx.stageCount < 1u || ctx.stageCount > 2u)
            return false;
        const StageInfo& s0 = ctx.stages[0];
        if (!ResolveFastColor(s0.colorOp, s0.colorArg1, s0.colorArg2,
                               cfg.colorMode))
            return false;
        if (s0.alphaOp == 0u || s0.alphaOp == 1u)
            cfg.alphaMode = kFastAlphaDiffuse;
        else if (!ResolveFastAlpha(s0.alphaOp, s0.alphaArg1, s0.alphaArg2,
                                    cfg.alphaMode))
            return false;
        if (ctx.stageCount == 2u)
        {
            const StageInfo& s1 = ctx.stages[1];
            if (s1.hasTexture)
                return false;
            if (s1.alphaOp != 0u && s1.alphaOp != 1u)
                return false;
            const bool passThrough =
                (s1.colorOp == 25u && s1.colorArg1 == 2u &&
                 s1.colorArg2 == 1u) ||
                (s1.colorOp == 4u &&
                 ((s1.colorArg1 == 2u && s1.colorArg2 == 1u) ||
                  (s1.colorArg1 == 1u && s1.colorArg2 == 2u))) ||
                (s1.colorOp == 2u && s1.colorArg1 == 1u);
            if (!passThrough)
                return false;
        }

        cfg.texRgba = s0.rgba;
        cfg.texWidth = static_cast<int>(s0.width);
        cfg.texHeight = static_cast<int>(s0.height);
        cfg.hasTexture = s0.hasTexture && s0.width > 0 && s0.height > 0;
        cfg.linear = s0.linear;
        cfg.clampU = s0.addressU == 3u;
        cfg.clampV = s0.addressV == 3u;
        if ((!cfg.clampU && s0.addressU != 1u) ||
            (!cfg.clampV && s0.addressV != 1u))
            return false;
        cfg.alphaTest = ctx.alphaTest;
        cfg.alphaFunc = ctx.alphaFunc;
        cfg.alphaRef = static_cast<float>(ctx.alphaRef);
        cfg.blend = ctx.alphaBlend;
        for (int i = 0; i < 4; ++i)
            cfg.tfactor[i] = ctx.tfactor[i];
        return true;
    }

    inline __attribute__((always_inline)) int WrapFastCoord(int coord,
        const int size)
    {
        if (coord < 0)
            coord += size;
        else if (coord >= size)
            coord -= size;
        if (coord < 0 || coord >= size)
        {
            coord %= size;
            if (coord < 0)
                coord += size;
        }
        return coord;
    }

    inline __attribute__((always_inline)) void FetchFastTexel(
        const uint8_t* const rgba, const int width, const int height,
        const bool clampU, const bool clampV, int x, int y, float& r,
        float& g, float& b, float& a)
    {
        if (clampU)
            x = x < 0 ? 0 : (x >= width ? width - 1 : x);
        else
        {
            if (x < 0)
                x += width;
            else if (x >= width)
                x -= width;
            if (x < 0 || x >= width)
            {
                x %= width;
                if (x < 0)
                    x += width;
            }
        }
        if (clampV)
            y = y < 0 ? 0 : (y >= height ? height - 1 : y);
        else
        {
            if (y < 0)
                y += height;
            else if (y >= height)
                y -= height;
            if (y < 0 || y >= height)
            {
                y %= height;
                if (y < 0)
                    y += height;
            }
        }
        const uint8_t* const p =
            rgba + (static_cast<size_t>(y) * width + x) * 4u;
        r = static_cast<float>(p[0]) * (1.0f / 255.0f);
        g = static_cast<float>(p[1]) * (1.0f / 255.0f);
        b = static_cast<float>(p[2]) * (1.0f / 255.0f);
        a = static_cast<float>(p[3]) * (1.0f / 255.0f);
    }

    template <bool Linear>
    inline __attribute__((always_inline)) void SampleFastTexel(
        const FastConfig& cfg, const float u, const float v, float& r,
        float& g, float& b, float& a)
    {
        if (!cfg.hasTexture)
        {
            r = g = b = a = 1.0f;
            return;
        }
        const float fw = static_cast<float>(cfg.texWidth);
        const float fh = static_cast<float>(cfg.texHeight);
        if constexpr (!Linear)
        {
            FetchFastTexel(cfg.texRgba, cfg.texWidth, cfg.texHeight,
                            cfg.clampU, cfg.clampV,
                            static_cast<int>(std::floor(u * fw)),
                            static_cast<int>(std::floor(v * fh)), r, g, b,
                            a);
        }
        else
        {
            const float xf = u * fw - 0.5f;
            const float yf = v * fh - 0.5f;
            const float fx0 = std::floor(xf);
            const float fy0 = std::floor(yf);
            const int x0 = static_cast<int>(fx0);
            const int y0 = static_cast<int>(fy0);
            const int wx = static_cast<int>((xf - fx0) * 256.0f + 0.5f);
            const int wy = static_cast<int>((yf - fy0) * 256.0f + 0.5f);
            const int width = cfg.texWidth;
            const int height = cfg.texHeight;
            int ix0 = x0;
            int ix1 = x0 + 1;
            int iy0 = y0;
            int iy1 = y0 + 1;
            if (cfg.clampU)
            {
                ix0 = ix0 < 0 ? 0 : (ix0 >= width ? width - 1 : ix0);
                ix1 = ix1 < 0 ? 0 : (ix1 >= width ? width - 1 : ix1);
            }
            else
            {
                ix0 = WrapFastCoord(ix0, width);
                ix1 = WrapFastCoord(ix1, width);
            }
            if (cfg.clampV)
            {
                iy0 = iy0 < 0 ? 0 : (iy0 >= height ? height - 1 : iy0);
                iy1 = iy1 < 0 ? 0 : (iy1 >= height ? height - 1 : iy1);
            }
            else
            {
                iy0 = WrapFastCoord(iy0, height);
                iy1 = WrapFastCoord(iy1, height);
            }
            const uint8_t* const row0 =
                cfg.texRgba + static_cast<size_t>(iy0) * width * 4u;
            const uint8_t* const row1 =
                cfg.texRgba + static_cast<size_t>(iy1) * width * 4u;
            const uint8_t* const p00 = row0 + static_cast<size_t>(ix0) * 4u;
            const uint8_t* const p10 = row0 + static_cast<size_t>(ix1) * 4u;
            const uint8_t* const p01 = row1 + static_cast<size_t>(ix0) * 4u;
            const uint8_t* const p11 = row1 + static_cast<size_t>(ix1) * 4u;
            const int iw = 256 - wx;
            const int ih = 256 - wy;
            int top;
            int bot;
            top = p00[0] * iw + p10[0] * wx;
            bot = p01[0] * iw + p11[0] * wx;
            r = static_cast<float>((top * ih + bot * wy + 32768) >> 16) *
                (1.0f / 255.0f);
            top = p00[1] * iw + p10[1] * wx;
            bot = p01[1] * iw + p11[1] * wx;
            g = static_cast<float>((top * ih + bot * wy + 32768) >> 16) *
                (1.0f / 255.0f);
            top = p00[2] * iw + p10[2] * wx;
            bot = p01[2] * iw + p11[2] * wx;
            b = static_cast<float>((top * ih + bot * wy + 32768) >> 16) *
                (1.0f / 255.0f);
            top = p00[3] * iw + p10[3] * wx;
            bot = p01[3] * iw + p11[3] * wx;
            a = static_cast<float>((top * ih + bot * wy + 32768) >> 16) *
                (1.0f / 255.0f);
        }
    }

    inline __attribute__((always_inline)) uint8_t FastToByte(
        const float value)
    {
        const float clamped = value < 0.0f ? 0.0f
                             : (value > 1.0f ? 1.0f : value);
        return static_cast<uint8_t>(clamped * 255.0f + 0.5f);
    }

    template <bool Affine, bool Linear, bool Blend>
    __attribute__((noinline)) void RasterizeTriangleFastImpl(
        const RasterContext& ctx, const RasterVertex& a,
        const RasterVertex& b, const RasterVertex& c, const float area,
        const int minX, const int maxX, const int minY, const int maxY,
        const FastConfig& cfg)
    {
        const float invArea = 1.0f / area;
        uint8_t* const base = ctx.pixels->data();
        const size_t pitch = ctx.pitch;
        const bool writeAlpha = ctx.format == kFormatA8R8G8B8;
        const float e0StepX = -(c.sy - b.sy) * invArea;
        const float e1StepX = -(a.sy - c.sy) * invArea;
        const float e2StepX = -(b.sy - a.sy) * invArea;

        float du = 0.0f;
        float dv = 0.0f;
        float dd0 = 0.0f;
        float dd1 = 0.0f;
        float dd2 = 0.0f;
        float dd3 = 0.0f;
        if constexpr (Affine)
        {
            du = (b.texcoord[0][0] - a.texcoord[0][0]) * e1StepX +
                 (c.texcoord[0][0] - a.texcoord[0][0]) * e2StepX;
            dv = (b.texcoord[0][1] - a.texcoord[0][1]) * e1StepX +
                 (c.texcoord[0][1] - a.texcoord[0][1]) * e2StepX;
            dd0 = (b.diffuse[0] - a.diffuse[0]) * e1StepX +
                  (c.diffuse[0] - a.diffuse[0]) * e2StepX;
            dd1 = (b.diffuse[1] - a.diffuse[1]) * e1StepX +
                  (c.diffuse[1] - a.diffuse[1]) * e2StepX;
            dd2 = (b.diffuse[2] - a.diffuse[2]) * e1StepX +
                  (c.diffuse[2] - a.diffuse[2]) * e2StepX;
            dd3 = (b.diffuse[3] - a.diffuse[3]) * e1StepX +
                  (c.diffuse[3] - a.diffuse[3]) * e2StepX;
        }

        for (int y = minY; y <= maxY; ++y)
        {
            const float py = static_cast<float>(y) + 0.5f;
            const float px0 = static_cast<float>(minX) + 0.5f;
            float e0 = EdgeFunction(b, c, px0, py) * invArea;
            float e1 = EdgeFunction(c, a, px0, py) * invArea;
            float e2 = EdgeFunction(a, b, px0, py) * invArea;
            float u = 0.0f;
            float v = 0.0f;
            float d0 = 1.0f;
            float d1 = 1.0f;
            float d2 = 1.0f;
            float d3 = 1.0f;
            if constexpr (Affine)
            {
                u = a.texcoord[0][0] +
                    (b.texcoord[0][0] - a.texcoord[0][0]) * e1 +
                    (c.texcoord[0][0] - a.texcoord[0][0]) * e2;
                v = a.texcoord[0][1] +
                    (b.texcoord[0][1] - a.texcoord[0][1]) * e1 +
                    (c.texcoord[0][1] - a.texcoord[0][1]) * e2;
                d0 = a.diffuse[0] + (b.diffuse[0] - a.diffuse[0]) * e1 +
                     (c.diffuse[0] - a.diffuse[0]) * e2;
                d1 = a.diffuse[1] + (b.diffuse[1] - a.diffuse[1]) * e1 +
                     (c.diffuse[1] - a.diffuse[1]) * e2;
                d2 = a.diffuse[2] + (b.diffuse[2] - a.diffuse[2]) * e1 +
                     (c.diffuse[2] - a.diffuse[2]) * e2;
                d3 = a.diffuse[3] + (b.diffuse[3] - a.diffuse[3]) * e1 +
                     (c.diffuse[3] - a.diffuse[3]) * e2;
            }
            uint8_t* const row = base + static_cast<size_t>(y) * pitch;

            for (int x = minX; x <= maxX; ++x)
            {
                if (e0 >= 0.0f && e1 >= 0.0f && e2 >= 0.0f)
                {
                    float lu = u;
                    float lv = v;
                    float ld0 = d0;
                    float ld1 = d1;
                    float ld2 = d2;
                    float ld3 = d3;
                    if constexpr (!Affine)
                    {
                        const float invW =
                            e0 * a.invW + e1 * b.invW + e2 * c.invW;
                        const float correction =
                            std::fabs(invW) > 1.0e-12f ? 1.0f / invW : 1.0f;
                        const float w0 = e0 * a.invW * correction;
                        const float w1 = e1 * b.invW * correction;
                        const float w2 = e2 * c.invW * correction;
                        lu = w0 * a.texcoord[0][0] +
                             w1 * b.texcoord[0][0] +
                             w2 * c.texcoord[0][0];
                        lv = w0 * a.texcoord[0][1] +
                             w1 * b.texcoord[0][1] +
                             w2 * c.texcoord[0][1];
                        ld0 = w0 * a.diffuse[0] + w1 * b.diffuse[0] +
                              w2 * c.diffuse[0];
                        ld1 = w0 * a.diffuse[1] + w1 * b.diffuse[1] +
                              w2 * c.diffuse[1];
                        ld2 = w0 * a.diffuse[2] + w1 * b.diffuse[2] +
                              w2 * c.diffuse[2];
                        ld3 = w0 * a.diffuse[3] + w1 * b.diffuse[3] +
                              w2 * c.diffuse[3];
                    }

                    float tr, tg, tb, ta;
                    SampleFastTexel<Linear>(cfg, lu, lv, tr, tg, tb, ta);

                    float sr;
                    float sg;
                    float sb;
                    switch (cfg.colorMode)
                    {
                    case kFastColorTexture:
                        sr = tr; sg = tg; sb = tb;
                        break;
                    case kFastColorDiffuse:
                        sr = ld0; sg = ld1; sb = ld2;
                        break;
                    case kFastColorModulateDiffuse:
                        sr = tr * ld0; sg = tg * ld1; sb = tb * ld2;
                        break;
                    case kFastColorTFactor:
                        sr = cfg.tfactor[0]; sg = cfg.tfactor[1];
                        sb = cfg.tfactor[2];
                        break;
                    default:
                        sr = tr * cfg.tfactor[0];
                        sg = tg * cfg.tfactor[1];
                        sb = tb * cfg.tfactor[2];
                        break;
                    }

                    float sa;
                    switch (cfg.alphaMode)
                    {
                    case kFastAlphaDiffuse:
                        sa = ld3;
                        break;
                    case kFastAlphaTexture:
                        sa = ta;
                        break;
                    case kFastAlphaModulateDiffuse:
                        sa = ta * ld3;
                        break;
                    case kFastAlphaTFactor:
                        sa = cfg.tfactor[3];
                        break;
                    default:
                        sa = ta * cfg.tfactor[3];
                        break;
                    }

                    sr = sr < 0.0f ? 0.0f : (sr > 1.0f ? 1.0f : sr);
                    sg = sg < 0.0f ? 0.0f : (sg > 1.0f ? 1.0f : sg);
                    sb = sb < 0.0f ? 0.0f : (sb > 1.0f ? 1.0f : sb);
                    sa = sa < 0.0f ? 0.0f : (sa > 1.0f ? 1.0f : sa);

                    if (!cfg.alphaTest ||
                        CompareFunc(cfg.alphaFunc, sa * 255.0f,
                                     cfg.alphaRef))
                    {
                        uint8_t* const address =
                            row + static_cast<size_t>(x) * 4u;
                        float outR = sr;
                        float outG = sg;
                        float outB = sb;
                        float outA = sa;
                        if constexpr (Blend)
                        {
                            const float inv = 1.0f - sa;
                            const float dstR =
                                static_cast<float>(address[2]) *
                                (1.0f / 255.0f);
                            const float dstG =
                                static_cast<float>(address[1]) *
                                (1.0f / 255.0f);
                            const float dstB =
                                static_cast<float>(address[0]) *
                                (1.0f / 255.0f);
                            const float dstA = writeAlpha
                                ? static_cast<float>(address[3]) *
                                      (1.0f / 255.0f)
                                : 1.0f;
                            outR = sr * sa + dstR * inv;
                            outG = sg * sa + dstG * inv;
                            outB = sb * sa + dstB * inv;
                            outA = sa * sa + dstA * inv;
                        }
                        address[0] = FastToByte(outB);
                        address[1] = FastToByte(outG);
                        address[2] = FastToByte(outR);
                        address[3] = writeAlpha ? FastToByte(outA) : 255u;
                    }
                }

                e0 += e0StepX;
                e1 += e1StepX;
                e2 += e2StepX;
                if constexpr (Affine)
                {
                    u += du;
                    v += dv;
                    d0 += dd0;
                    d1 += dd1;
                    d2 += dd2;
                    d3 += dd3;
                }
            }
        }
    }

    template <bool Linear, bool Blend, uint32_t ColorMode, uint32_t AlphaMode>
    __attribute__((noinline)) void RasterizeTriangleFastConst(
        const RasterContext& ctx, const RasterVertex& a,
        const RasterVertex& b, const RasterVertex& c, const float area,
        const int minX, const int maxX, const int minY, const int maxY,
        const FastConfig& cfg, const float diffR, const float diffG,
        const float diffB, const float diffA)
    {
        const float invArea = 1.0f / area;
        uint8_t* const base = ctx.pixels->data();
        const size_t pitch = ctx.pitch;
        const bool writeAlpha = ctx.format == kFormatA8R8G8B8;
        const float e0StepX = -(c.sy - b.sy) * invArea;
        const float e1StepX = -(a.sy - c.sy) * invArea;
        const float e2StepX = -(b.sy - a.sy) * invArea;
        const float uA = a.texcoord[0][0];
        const float uB = b.texcoord[0][0] - uA;
        const float uC = c.texcoord[0][0] - uA;
        const float vA = a.texcoord[0][1];
        const float vB = b.texcoord[0][1] - vA;
        const float vC = c.texcoord[0][1] - vA;
        const float du = uB * e1StepX + uC * e2StepX;
        const float dv = vB * e1StepX + vC * e2StepX;
        const float tfA = cfg.tfactor[3];
        constexpr bool needsTexture =
            ColorMode == kFastColorTexture ||
            ColorMode == kFastColorModulateDiffuse ||
            AlphaMode == kFastAlphaTexture ||
            AlphaMode == kFastAlphaModulateDiffuse;

        for (int y = minY; y <= maxY; ++y)
        {
            const float py = static_cast<float>(y) + 0.5f;
            const float px0 = static_cast<float>(minX) + 0.5f;
            float e0 = EdgeFunction(b, c, px0, py) * invArea;
            float e1 = EdgeFunction(c, a, px0, py) * invArea;
            float e2 = EdgeFunction(a, b, px0, py) * invArea;
            float u = uA + uB * e1 + uC * e2;
            float v = vA + vB * e1 + vC * e2;
            uint8_t* const row = base + static_cast<size_t>(y) * pitch;
            for (int x = minX; x <= maxX; ++x)
            {
                if (e0 >= 0.0f && e1 >= 0.0f && e2 >= 0.0f)
                {
                    float tr = 1.0f;
                    float tg = 1.0f;
                    float tb = 1.0f;
                    float ta = 1.0f;
                    if constexpr (needsTexture)
                        SampleFastTexel<Linear>(cfg, u, v, tr, tg, tb, ta);

                    float sr;
                    float sg;
                    float sb;
                    if constexpr (ColorMode == kFastColorTexture)
                    {
                        sr = tr; sg = tg; sb = tb;
                    }
                    else if constexpr (ColorMode == kFastColorDiffuse)
                    {
                        sr = diffR; sg = diffG; sb = diffB;
                    }
                    else if constexpr (ColorMode == kFastColorModulateDiffuse)
                    {
                        sr = tr * diffR; sg = tg * diffG; sb = tb * diffB;
                    }
                    else if constexpr (ColorMode == kFastColorTFactor)
                    {
                        sr = cfg.tfactor[0]; sg = cfg.tfactor[1];
                        sb = cfg.tfactor[2];
                    }
                    else
                    {
                        sr = tr * cfg.tfactor[0];
                        sg = tg * cfg.tfactor[1];
                        sb = tb * cfg.tfactor[2];
                    }

                    float sa;
                    if constexpr (AlphaMode == kFastAlphaDiffuse)
                    {
                        sa = diffA;
                    }
                    else if constexpr (AlphaMode == kFastAlphaTexture)
                    {
                        sa = ta;
                    }
                    else if constexpr (AlphaMode == kFastAlphaModulateDiffuse)
                    {
                        sa = ta * diffA;
                    }
                    else if constexpr (AlphaMode == kFastAlphaTFactor)
                    {
                        sa = tfA;
                    }
                    else
                    {
                        sa = ta * tfA;
                    }

                    sr = sr < 0.0f ? 0.0f : (sr > 1.0f ? 1.0f : sr);
                    sg = sg < 0.0f ? 0.0f : (sg > 1.0f ? 1.0f : sg);
                    sb = sb < 0.0f ? 0.0f : (sb > 1.0f ? 1.0f : sb);
                    sa = sa < 0.0f ? 0.0f : (sa > 1.0f ? 1.0f : sa);

                    if (!cfg.alphaTest ||
                        CompareFunc(cfg.alphaFunc, sa * 255.0f,
                                     cfg.alphaRef))
                    {
                        uint8_t* const address =
                            row + static_cast<size_t>(x) * 4u;
                        float outR = sr;
                        float outG = sg;
                        float outB = sb;
                        float outA = sa;
                        if constexpr (Blend)
                        {
                            const float inv = 1.0f - sa;
                            const float dstR =
                                static_cast<float>(address[2]) *
                                (1.0f / 255.0f);
                            const float dstG =
                                static_cast<float>(address[1]) *
                                (1.0f / 255.0f);
                            const float dstB =
                                static_cast<float>(address[0]) *
                                (1.0f / 255.0f);
                            const float dstA = writeAlpha
                                ? static_cast<float>(address[3]) *
                                      (1.0f / 255.0f)
                                : 1.0f;
                            outR = sr * sa + dstR * inv;
                            outG = sg * sa + dstG * inv;
                            outB = sb * sa + dstB * inv;
                            outA = sa * sa + dstA * inv;
                        }
                        address[0] = FastToByte(outB);
                        address[1] = FastToByte(outG);
                        address[2] = FastToByte(outR);
                        address[3] = writeAlpha ? FastToByte(outA) : 255u;
                    }
                }

                e0 += e0StepX;
                e1 += e1StepX;
                e2 += e2StepX;
                u += du;
                v += dv;
            }
        }
    }

    template <bool Linear, bool Blend>
    bool TryRasterizeTriangleFastConst(
        const RasterContext& ctx, const RasterVertex& a,
        const RasterVertex& b, const RasterVertex& c, const float area,
        const int minX, const int maxX, const int minY, const int maxY,
        const FastConfig& cfg)
    {
        const float dr = a.diffuse[0];
        const float dg = a.diffuse[1];
        const float db = a.diffuse[2];
        const float da = a.diffuse[3];
        const bool texMod = cfg.colorMode == kFastColorModulateDiffuse;
        const bool texOnly = cfg.colorMode == kFastColorTexture;
        const bool diffOnly = cfg.colorMode == kFastColorDiffuse;
        const uint32_t alpha = cfg.alphaMode;
        if (texMod && alpha == kFastAlphaDiffuse)
        {
            RasterizeTriangleFastConst<Linear, Blend,
                kFastColorModulateDiffuse, kFastAlphaDiffuse>(
                    ctx, a, b, c, area, minX, maxX, minY, maxY, cfg, dr, dg,
                    db, da);
            return true;
        }
        if (texMod && alpha == kFastAlphaModulateDiffuse)
        {
            RasterizeTriangleFastConst<Linear, Blend,
                kFastColorModulateDiffuse, kFastAlphaModulateDiffuse>(
                    ctx, a, b, c, area, minX, maxX, minY, maxY, cfg, dr, dg,
                    db, da);
            return true;
        }
        if (texMod && alpha == kFastAlphaTexture)
        {
            RasterizeTriangleFastConst<Linear, Blend,
                kFastColorModulateDiffuse, kFastAlphaTexture>(
                    ctx, a, b, c, area, minX, maxX, minY, maxY, cfg, dr, dg,
                    db, da);
            return true;
        }
        if (texMod && alpha == kFastAlphaModulateTFactor)
        {
            RasterizeTriangleFastConst<Linear, Blend,
                kFastColorModulateDiffuse, kFastAlphaModulateTFactor>(
                    ctx, a, b, c, area, minX, maxX, minY, maxY, cfg, dr, dg,
                    db, da);
            return true;
        }
        if (texOnly && alpha == kFastAlphaTexture)
        {
            RasterizeTriangleFastConst<Linear, Blend, kFastColorTexture,
                kFastAlphaTexture>(
                    ctx, a, b, c, area, minX, maxX, minY, maxY, cfg, dr, dg,
                    db, da);
            return true;
        }
        if (diffOnly && alpha == kFastAlphaModulateTFactor)
        {
            RasterizeTriangleFastConst<Linear, Blend, kFastColorDiffuse,
                kFastAlphaModulateTFactor>(
                    ctx, a, b, c, area, minX, maxX, minY, maxY, cfg, dr, dg,
                    db, da);
            return true;
        }
        if (diffOnly && alpha == kFastAlphaDiffuse)
        {
            RasterizeTriangleFastConst<Linear, Blend, kFastColorDiffuse,
                kFastAlphaDiffuse>(
                    ctx, a, b, c, area, minX, maxX, minY, maxY, cfg, dr, dg,
                    db, da);
            return true;
        }
        return false;
    }

    void RasterizeTriangleFast(const RasterContext& ctx,
                                const RasterVertex& a,
                                const RasterVertex& b,
                                const RasterVertex& c, const float area,
                                const int minX, const int maxX,
                                const int minY, const int maxY,
                                const FastConfig& cfg)
    {
        const bool affine = a.invW == b.invW && b.invW == c.invW;
        const bool constDiffuse =
            a.diffuse[0] == b.diffuse[0] && a.diffuse[0] == c.diffuse[0] &&
            a.diffuse[1] == b.diffuse[1] && a.diffuse[1] == c.diffuse[1] &&
            a.diffuse[2] == b.diffuse[2] && a.diffuse[2] == c.diffuse[2] &&
            a.diffuse[3] == b.diffuse[3] && a.diffuse[3] == c.diffuse[3];
        if (affine && constDiffuse)
        {
            bool done = false;
            if (cfg.linear)
            {
                if (cfg.blend)
                    done = TryRasterizeTriangleFastConst<true, true>(
                        ctx, a, b, c, area, minX, maxX, minY, maxY, cfg);
                else
                    done = TryRasterizeTriangleFastConst<true, false>(
                        ctx, a, b, c, area, minX, maxX, minY, maxY, cfg);
            }
            else
            {
                if (cfg.blend)
                    done = TryRasterizeTriangleFastConst<false, true>(
                        ctx, a, b, c, area, minX, maxX, minY, maxY, cfg);
                else
                    done = TryRasterizeTriangleFastConst<false, false>(
                        ctx, a, b, c, area, minX, maxX, minY, maxY, cfg);
            }
            if (done)
                return;
        }
        if (cfg.linear)
        {
            if (cfg.blend)
            {
                if (affine)
                    RasterizeTriangleFastImpl<true, true, true>(
                        ctx, a, b, c, area, minX, maxX, minY, maxY, cfg);
                else
                    RasterizeTriangleFastImpl<false, true, true>(
                        ctx, a, b, c, area, minX, maxX, minY, maxY, cfg);
            }
            else
            {
                if (affine)
                    RasterizeTriangleFastImpl<true, true, false>(
                        ctx, a, b, c, area, minX, maxX, minY, maxY, cfg);
                else
                    RasterizeTriangleFastImpl<false, true, false>(
                        ctx, a, b, c, area, minX, maxX, minY, maxY, cfg);
            }
        }
        else
        {
            if (cfg.blend)
            {
                if (affine)
                    RasterizeTriangleFastImpl<true, false, true>(
                        ctx, a, b, c, area, minX, maxX, minY, maxY, cfg);
                else
                    RasterizeTriangleFastImpl<false, false, true>(
                        ctx, a, b, c, area, minX, maxX, minY, maxY, cfg);
            }
            else
            {
                if (affine)
                    RasterizeTriangleFastImpl<true, false, false>(
                        ctx, a, b, c, area, minX, maxX, minY, maxY, cfg);
                else
                    RasterizeTriangleFastImpl<false, false, false>(
                        ctx, a, b, c, area, minX, maxX, minY, maxY, cfg);
            }
        }
    }

    void RasterizeTriangle(const RasterContext& ctx, RasterVertex a,
                            RasterVertex b, RasterVertex c)
    {
        if (!a.visible || !b.visible || !c.visible)
            return;
        float area = EdgeFunction(a, b, c.sx, c.sy);
        if (std::fabs(area) < 1.0e-7f)
            return;

        const bool clockwise = area > 0.0f;
        if ((ctx.cullMode == 2u && clockwise) ||
            (ctx.cullMode == 3u && !clockwise))
            return;
        if (area < 0.0f)
        {
            std::swap(b, c);
            area = -area;
        }

        const float minXF = std::min({ a.sx, b.sx, c.sx });
        const float maxXF = std::max({ a.sx, b.sx, c.sx });
        const float minYF = std::min({ a.sy, b.sy, c.sy });
        const float maxYF = std::max({ a.sy, b.sy, c.sy });
        int minX = static_cast<int>(std::floor(minXF));
        int maxX = static_cast<int>(std::ceil(maxXF));
        int minY = static_cast<int>(std::floor(minYF));
        int maxY = static_cast<int>(std::ceil(maxYF));
        if (minX < ctx.clipMinX)
            minX = ctx.clipMinX;
        if (minY < ctx.clipMinY)
            minY = ctx.clipMinY;
        if (maxX > ctx.clipMaxX)
            maxX = ctx.clipMaxX;
        if (maxY > ctx.clipMaxY)
            maxY = ctx.clipMaxY;
        if (minX > maxX || minY > maxY)
            return;

        FastConfig fastConfig;
        if (PrepareFastConfig(ctx, fastConfig))
        {
            RasterizeTriangleFast(ctx, a, b, c, area, minX, maxX, minY,
                                   maxY, fastConfig);
            return;
        }

        const float invArea = 1.0f / area;
        const int stageCount = static_cast<int>(ctx.stageCount);
        for (int y = minY; y <= maxY; ++y)
        {
            const float py = static_cast<float>(y) + 0.5f;
            for (int x = minX; x <= maxX; ++x)
            {
                const float px = static_cast<float>(x) + 0.5f;
                const float e0 = EdgeFunction(b, c, px, py) * invArea;
                if (e0 < 0.0f)
                    continue;
                const float e1 = EdgeFunction(c, a, px, py) * invArea;
                if (e1 < 0.0f)
                    continue;
                const float e2 = EdgeFunction(a, b, px, py) * invArea;
                if (e2 < 0.0f)
                    continue;

                const float z = e0 * a.sz + e1 * b.sz + e2 * c.sz;
                const float invW = e0 * a.invW + e1 * b.invW + e2 * c.invW;
                const float correction =
                    std::fabs(invW) > 1.0e-12f ? 1.0f / invW : 1.0f;
                const float w0 = e0 * a.invW * correction;
                const float w1 = e1 * b.invW * correction;
                const float w2 = e2 * c.invW * correction;

                float diffuse[4];
                float specular[4];
                float uvs[kMaxStages * 2];
                for (int i = 0; i < 4; ++i)
                {
                    diffuse[i] = w0 * a.diffuse[i] + w1 * b.diffuse[i] +
                                  w2 * c.diffuse[i];
                    specular[i] = w0 * a.specular[i] + w1 * b.specular[i] +
                                   w2 * c.specular[i];
                }
                for (int stage = 0; stage < stageCount; ++stage)
                {
                    uvs[stage * 2 + 0] =
                        w0 * a.texcoord[stage][0] +
                        w1 * b.texcoord[stage][0] +
                        w2 * c.texcoord[stage][0];
                    uvs[stage * 2 + 1] =
                        w0 * a.texcoord[stage][1] +
                        w1 * b.texcoord[stage][1] +
                        w2 * c.texcoord[stage][1];
                }
                ShadeFragment(ctx, x, y, z, diffuse, specular, uvs);
            }
        }
    }

    void RasterizeLine(const RasterContext& ctx, const RasterVertex& a,
                        const RasterVertex& b)
    {
        if (!a.visible || !b.visible)
            return;
        const float dx = b.sx - a.sx;
        const float dy = b.sy - a.sy;
        const int steps = static_cast<int>(std::ceil(std::max(std::fabs(dx),
                                                               std::fabs(dy))));
        if (steps <= 0)
            return;
        const int stageCount = static_cast<int>(ctx.stageCount);
        for (int step = 0; step <= steps; ++step)
        {
            const float t = static_cast<float>(step) /
                             static_cast<float>(steps);
            const int x = static_cast<int>(std::floor(a.sx + dx * t));
            const int y = static_cast<int>(std::floor(a.sy + dy * t));
            if (x < ctx.clipMinX || x > ctx.clipMaxX ||
                y < ctx.clipMinY || y > ctx.clipMaxY)
                continue;
            float diffuse[4];
            float specular[4];
            float uvs[kMaxStages * 2];
            for (int i = 0; i < 4; ++i)
            {
                diffuse[i] = a.diffuse[i] + (b.diffuse[i] - a.diffuse[i]) * t;
                specular[i] = a.specular[i] +
                               (b.specular[i] - a.specular[i]) * t;
            }
            for (int stage = 0; stage < stageCount; ++stage)
            {
                uvs[stage * 2 + 0] =
                    a.texcoord[stage][0] +
                    (b.texcoord[stage][0] - a.texcoord[stage][0]) * t;
                uvs[stage * 2 + 1] =
                    a.texcoord[stage][1] +
                    (b.texcoord[stage][1] - a.texcoord[stage][1]) * t;
            }
            ShadeFragment(ctx, x, y, a.sz + (b.sz - a.sz) * t, diffuse,
                           specular, uvs);
        }
    }

    inline uint32_t ReadIndexValue(const uint8_t* const data,
                                    const uint32_t format, const uint32_t index)
    {
        if (format == 101u) // D3DFMT_INDEX16
        {
            uint16_t value = 0;
            std::memcpy(&value, data + static_cast<size_t>(index) * 2u, 2);
            return value;
        }
        uint32_t value = 0;
        std::memcpy(&value, data + static_cast<size_t>(index) * 4u, 4);
        return value;
    }

    Surface9* CurrentRenderTarget(Direct3DDevice9* device)
    {
        if (device->renderTargetCount && device->renderTargets[0])
            return device->renderTargets[0];
        if (!device->backBuffer)
            device->backBuffer = CreateSurface(device, device->backWidth,
                                                device->backHeight,
                                                device->backFormat, 0);
        return device->backBuffer;
    }

    std::vector<float>& EnsureSurfaceDepth(Surface9* surface)
    {
        const size_t needed =
            static_cast<size_t>(surface->width) * surface->height;
        if (surface->depth.size() != needed)
            surface->depth.resize(needed, 1.0f);
        return surface->depth;
    }

    uint32_t PrimitiveVertexCount(const uint32_t primitiveType,
                                    const uint32_t primitiveCount)
    {
        switch (primitiveType)
        {
        case 1: return primitiveCount;          // POINTLIST
        case 2: return primitiveCount * 2u;     // LINELIST
        case 3: return primitiveCount + 1u;     // LINESTRIP
        case 4: return primitiveCount * 3u;     // TRIANGLELIST
        case 5: return primitiveCount + 2u;     // TRIANGLESTRIP
        case 6: return primitiveCount + 2u;     // TRIANGLEFAN
        default: return 0;
        }
    }

    struct DrawStream
    {
        const uint8_t* data;
        uint32_t stride;
        size_t size;
    };

    void DecodeGpuVertex(const VertexLayout& layout, const uint8_t* raw,
                          CompatGpuVertex& out)
    {
        std::memset(&out, 0, sizeof(out));
        const float* const pos =
            reinterpret_cast<const float*>(raw + layout.positionOffset);
        out.position[0] = pos[0];
        out.position[1] = pos[1];
        out.position[2] = pos[2];
        if (layout.diffuseOffset >= 0)
        {
            uint32_t color = 0;
            std::memcpy(&color, raw + layout.diffuseOffset, 4);
            DecodeColor(color, out.diffuse);
        }
        else
        {
            out.diffuse[0] = out.diffuse[1] = out.diffuse[2] =
                out.diffuse[3] = 1.0f;
        }
        if (layout.specularOffset >= 0)
        {
            uint32_t color = 0;
            std::memcpy(&color, raw + layout.specularOffset, 4);
            DecodeColor(color, out.specular);
        }
        for (uint32_t stage = 0; stage < 2; ++stage)
        {
            if (layout.texOffset[stage] >= 0)
            {
                const float* const uv =
                    reinterpret_cast<const float*>(raw +
                                                    layout.texOffset[stage]);
                out.texcoord[stage][0] = uv[0];
                out.texcoord[stage][1] = uv[1];
            }
        }
    }

    bool TryGpuDraw(Direct3DDevice9* const device,
                     const uint32_t primitiveType,
                     const uint32_t primitiveCount,
                     const DrawStream& stream,
                     const uint8_t* const indexData,
                     const uint32_t indexFormat,
                     const uint32_t startIndex,
                     const uint32_t baseVertex,
                     const uint32_t firstVertex,
                     const VertexLayout& layout, Surface9* const target)
    {
        if (!target || !IsRenderableSurfaceFormat(target->format))
            return false;
        if (!EnsureGpuDrawAvailable(device))
            return false;
        if (!PrepareSurfaceGpuTarget(target))
            return false;
        const uint32_t totalVertices =
            PrimitiveVertexCount(primitiveType, primitiveCount);
        if (totalVertices == 0)
            return true;

        static std::vector<CompatGpuVertex> vertices;
        vertices.resize(totalVertices);
        for (uint32_t i = 0; i < totalVertices; ++i)
        {
            int64_t vertexIndex = 0;
            if (indexData)
            {
                vertexIndex =
                    static_cast<int64_t>(ReadIndexValue(indexData, indexFormat,
                                                         startIndex + i)) +
                    static_cast<int64_t>(baseVertex);
            }
            else
            {
                vertexIndex = static_cast<int64_t>(firstVertex) +
                               static_cast<int64_t>(i);
            }
            if (vertexIndex < 0)
                return true;
            const uint64_t offset =
                static_cast<uint64_t>(vertexIndex) *
                static_cast<uint64_t>(layout.stride);
            if (offset + layout.stride > stream.size)
                return true;
            DecodeGpuVertex(layout, stream.data + offset, vertices[i]);
        }

        CompatGpuDrawState state = {};
        state.primitiveType = primitiveType;
        state.pretransformed = layout.pretransformed;
        std::memcpy(state.world, device->worldMatrix, sizeof(state.world));
        std::memcpy(state.view, device->viewMatrix, sizeof(state.view));
        std::memcpy(state.projection, device->projectionMatrix,
                    sizeof(state.projection));

        const D3DViewport9& vp = device->viewport;
        if (vp.width == 0 || vp.height == 0)
        {
            state.viewportX = 0;
            state.viewportY = 0;
            state.viewportWidth = target->width;
            state.viewportHeight = target->height;
        }
        else
        {
            state.viewportX = vp.x;
            state.viewportY = vp.y;
            state.viewportWidth = vp.width;
            state.viewportHeight = vp.height;
        }
        state.minZ = vp.minZ;
        state.maxZ = vp.maxZ;
        if (state.maxZ <= state.minZ)
        {
            state.minZ = 0.0f;
            state.maxZ = 1.0f;
        }
        state.scissor = device->renderState[kRsScissorTestEnable] != 0;
        state.scissorX0 = device->scissorRect[0];
        state.scissorY0 = device->scissorRect[1];
        state.scissorX1 = device->scissorRect[2];
        state.scissorY1 = device->scissorRect[3];

        const uint32_t tf = device->renderState[kRsTextureFactor];
        state.textureFactor[0] =
            static_cast<float>((tf >> 16) & 0xFFu) / 255.0f;
        state.textureFactor[1] =
            static_cast<float>((tf >> 8) & 0xFFu) / 255.0f;
        state.textureFactor[2] =
            static_cast<float>(tf & 0xFFu) / 255.0f;
        state.textureFactor[3] =
            static_cast<float>((tf >> 24) & 0xFFu) / 255.0f;

        for (uint32_t i = 0; i < 2; ++i)
        {
            const uint32_t colorOp = device->texStageState[i][kTsColorOp];
            if (colorOp == 0 || colorOp == 1)
                break;
            CompatGpuStage& stage = state.stages[i];
            stage.colorOp = colorOp;
            stage.colorArg0 = device->texStageState[i][kTsColorArg0];
            stage.colorArg1 = device->texStageState[i][kTsColorArg1];
            stage.colorArg2 = device->texStageState[i][kTsColorArg2];
            stage.alphaOp = device->texStageState[i][kTsAlphaOp];
            stage.alphaArg0 = device->texStageState[i][kTsAlphaArg0];
            stage.alphaArg1 = device->texStageState[i][kTsAlphaArg1];
            stage.alphaArg2 = device->texStageState[i][kTsAlphaArg2];
            // Match the software rasterizer, which samples texture stage i
            // with texture coordinate set i.
            stage.coordSet = i;
            stage.addressU = device->samplerState[i][kSampAddressU];
            stage.addressV = device->samplerState[i][kSampAddressV];
            stage.magFilter = device->samplerState[i][kSampMagFilter];
            stage.minFilter = device->samplerState[i][kSampMinFilter];
            Texture9* const texture = device->textures[i];
            // D3D9: a stage whose COLORARG1 is D3DTA_TEXTURE but has no
            // texture bound is not processed (nor are later stages).
            if (!texture && (stage.colorArg1 & 0x0Fu) == 2u)
                break;
            CompatGpuTexture* const gpuTexture =
                texture ? GpuSamplerForTexture(texture) : nullptr;
            stage.hasTexture = gpuTexture != nullptr;
            stage.texture = gpuTexture;
            ++state.stageCount;
        }

        state.alphaTest = device->renderState[kRsAlphaTestEnable] != 0;
        state.alphaFunc = device->renderState[kRsAlphaFunc];
        state.alphaRef = device->renderState[kRsAlphaRef];
        state.alphaBlend = device->renderState[kRsAlphaBlendEnable] != 0;
        state.separateAlphaBlend =
            device->renderState[kRsSeparateAlphaBlendEnable] != 0;
        state.srcBlend = device->renderState[kRsSrcBlend];
        state.destBlend = device->renderState[kRsDestBlend];
        state.blendOp = device->renderState[kRsBlendOp];
        state.srcBlendAlpha = device->renderState[kRsSrcBlendAlpha];
        state.destBlendAlpha = device->renderState[kRsDestBlendAlpha];
        state.blendOpAlpha = device->renderState[kRsBlendOpAlpha];
        state.zEnable = device->renderState[kRsZEnable] != 0;
        state.zWrite = device->renderState[kRsZWriteEnable] != 0;
        state.zFunc = device->renderState[kRsZFunc];
        state.cullMode = device->renderState[kRsCullMode];
        state.colorWrite = device->renderState[kRsColorWriteEnable];

        std::string error;
        if (!CompatGpuDraw(g_Display.presenter, target->gpuTarget, &state,
                            vertices.data(), totalVertices, &error))
        {
            static bool reported = false;
            if (!reported)
            {
                reported = true;
                std::fprintf(stderr,
                             "render: GPU draw failed (%s); using software "
                             "rasterizer\\n",
                             error.empty() ? "unknown error" : error.c_str());
                std::fflush(stderr);
            }
            // Keep the CPU surface in sync with whatever was drawn on the GPU
            // so far, then permanently disable the GPU draw path so the
            // software rasterizer and the presenter stay consistent.
            if (target->gpuTargetHasData)
            {
                SyncSurfaceFromGpu(target);
                target->gpuTargetHasData = false;
            }
            g_GpuDrawDisabled = true;
            return false;
        }
        target->gpuTargetHasData = true;
        target->gpuTargetCpuDirty = false;
        if (target->ownerTexture)
            InvalidateTexture(target->ownerTexture);
        return true;
    }

    void TrackGhostRiderDraw(Direct3DDevice9* const device,
                              const uint32_t primitiveType,
                              const uint32_t primitiveCount,
                              const DrawStream& stream,
                              const uint8_t* const indexData,
                              const uint32_t indexFormat,
                              const uint32_t startIndex,
                              const uint32_t baseVertex,
                              const uint32_t firstVertex,
                              const VertexLayout& layout,
                              const Surface9* const target)
    {
        if (!CompatGhostRiderRequested() || !target)
            return;
        bool usesPlayerTexture = false;
        bool usesVehicleTexture = false;
        for (uint32_t i = 0; i < kMaxStages; ++i)
        {
            if (!device->textures[i])
                continue;
            if (device->textures[i]->ghostRiderOverride == 2u)
                usesPlayerTexture = true;
            else if (device->textures[i]->ghostRiderOverride == 3u)
                usesVehicleTexture = true;
        }
        if (!usesPlayerTexture && !usesVehicleTexture)
            return;
        const uint32_t totalVertices =
            PrimitiveVertexCount(primitiveType, primitiveCount);
        if (totalVertices == 0)
            return;
        float minX = 1.0e30f;
        float minY = 1.0e30f;
        float maxX = -1.0e30f;
        float maxY = -1.0e30f;
        bool any = false;
        for (uint32_t i = 0; i < totalVertices; ++i)
        {
            int64_t vertexIndex = 0;
            if (indexData)
            {
                vertexIndex =
                    static_cast<int64_t>(
                        ReadIndexValue(indexData, indexFormat,
                                        startIndex + i)) +
                    static_cast<int64_t>(baseVertex);
            }
            else
            {
                vertexIndex = static_cast<int64_t>(firstVertex) +
                               static_cast<int64_t>(i);
            }
            if (vertexIndex < 0)
                return;
            const uint64_t offset =
                static_cast<uint64_t>(vertexIndex) *
                static_cast<uint64_t>(layout.stride);
            if (offset + layout.stride > stream.size)
                return;
            RasterVertex vertex;
            DecodeVertex(device, layout, stream.data + offset, vertex);
            if (!vertex.visible)
                continue;
            if (vertex.sx < -4096.0f || vertex.sx > 16384.0f ||
                vertex.sy < -4096.0f || vertex.sy > 16384.0f)
                continue;
            minX = std::min(minX, vertex.sx);
            minY = std::min(minY, vertex.sy);
            maxX = std::max(maxX, vertex.sx);
            maxY = std::max(maxY, vertex.sy);
            any = true;
        }
        if (!any)
            return;
        if (usesPlayerTexture)
            CompatGhostRiderRecordScreenRect(minX, minY, maxX, maxY);
        if (usesVehicleTexture)
        {
            const float drawWidth = maxX - minX;
            const float drawHeight = maxY - minY;
            if (drawWidth >= 48.0f && drawHeight >= 24.0f)
                CompatGhostRiderRecordVehicleRect(minX, minY, maxX, maxY);
        }
    }

    void DrawPrimitives(Direct3DDevice9* const device,
                         const uint32_t primitiveType,
                         const uint32_t primitiveCount,
                         const DrawStream& stream,
                         const uint8_t* const indexData,
                         const uint32_t indexFormat,
                         const uint32_t startIndex,
                         const uint32_t baseVertex,
                         const uint32_t firstVertex)
    {
        static const bool skipRaster = EnvFlag("TOD_COMPAT_SKIP_RASTER");
        if (skipRaster)
            return;
        if (primitiveCount == 0 || !stream.data || stream.stride == 0)
            return;
        const VertexLayout layout =
            BuildVertexLayout(device->fvf, stream.stride);
        if (!layout.valid)
            return;

        Surface9* const target = CurrentRenderTarget(device);
        if (!target || target->width == 0 || target->height == 0)
            return;
        TrackGhostRiderDraw(device, primitiveType, primitiveCount, stream,
                             indexData, indexFormat, startIndex, baseVertex,
                             firstVertex, layout, target);
        if (TryGpuDraw(device, primitiveType, primitiveCount, stream,
                        indexData, indexFormat, startIndex, baseVertex,
                        firstVertex, layout, target))
            return;
        EnsureSurfacePixels(target);

        RasterContext ctx = {};
        ctx.target = target;
        ctx.width = target->width;
        ctx.height = target->height;
        ctx.format = target->format;
        ctx.pitch = TexturePitch(target->width, target->format);
        ctx.pixels = &SurfacePixels(target);
        ctx.depth = &EnsureSurfaceDepth(target);
        ctx.layout = layout;
        ctx.stageCount = BuildStageInfo(device, ctx.stages, ctx.tfactor);
        ctx.alphaTest = device->renderState[kRsAlphaTestEnable] != 0;
        ctx.alphaBlend = device->renderState[kRsAlphaBlendEnable] != 0;
        ctx.zEnable = device->renderState[kRsZEnable] != 0;
        ctx.zWrite = device->renderState[kRsZWriteEnable] != 0;
        ctx.separateAlphaBlend =
            device->renderState[kRsSeparateAlphaBlendEnable] != 0;
        ctx.zFunc = device->renderState[kRsZFunc];
        ctx.alphaFunc = device->renderState[kRsAlphaFunc];
        ctx.alphaRef = device->renderState[kRsAlphaRef];
        ctx.srcBlend = device->renderState[kRsSrcBlend];
        ctx.destBlend = device->renderState[kRsDestBlend];
        ctx.blendOp = device->renderState[kRsBlendOp];
        ctx.srcBlendAlpha = device->renderState[kRsSrcBlendAlpha];
        ctx.destBlendAlpha = device->renderState[kRsDestBlendAlpha];
        ctx.blendOpAlpha = device->renderState[kRsBlendOpAlpha];
        ctx.cullMode = device->renderState[kRsCullMode];
        ctx.colorWrite = device->renderState[kRsColorWriteEnable];

        int32_t clipX0 = static_cast<int32_t>(device->viewport.x);
        int32_t clipY0 = static_cast<int32_t>(device->viewport.y);
        int32_t clipX1 = clipX0 + static_cast<int32_t>(device->viewport.width);
        int32_t clipY1 = clipY0 + static_cast<int32_t>(device->viewport.height);
        if (device->viewport.width == 0 || device->viewport.height == 0)
        {
            clipX0 = 0;
            clipY0 = 0;
            clipX1 = static_cast<int32_t>(ctx.width);
            clipY1 = static_cast<int32_t>(ctx.height);
        }
        if (device->renderState[kRsScissorTestEnable] != 0)
        {
            clipX0 = std::max(clipX0, device->scissorRect[0]);
            clipY0 = std::max(clipY0, device->scissorRect[1]);
            clipX1 = std::min(clipX1, device->scissorRect[2]);
            clipY1 = std::min(clipY1, device->scissorRect[3]);
        }
        clipX0 = std::max(clipX0, 0);
        clipY0 = std::max(clipY0, 0);
        clipX1 = std::min(clipX1, static_cast<int32_t>(ctx.width));
        clipY1 = std::min(clipY1, static_cast<int32_t>(ctx.height));
        ctx.clipMinX = clipX0;
        ctx.clipMinY = clipY0;
        ctx.clipMaxX = clipX1 - 1;
        ctx.clipMaxY = clipY1 - 1;
        if (ctx.clipMinX > ctx.clipMaxX || ctx.clipMinY > ctx.clipMaxY)
            return;

        const uint32_t totalVertices =
            PrimitiveVertexCount(primitiveType, primitiveCount);
        if (totalVertices == 0)
            return;

        auto fetchVertex = [&](const uint32_t i, RasterVertex& out) -> bool
        {
            int64_t vertexIndex = 0;
            if (indexData)
            {
                vertexIndex =
                    static_cast<int64_t>(ReadIndexValue(indexData, indexFormat,
                                                         startIndex + i)) +
                    static_cast<int64_t>(baseVertex);
            }
            else
            {
                vertexIndex = static_cast<int64_t>(firstVertex) +
                               static_cast<int64_t>(i);
            }
            if (vertexIndex < 0)
                return false;
            const uint64_t offset =
                static_cast<uint64_t>(vertexIndex) *
                static_cast<uint64_t>(layout.stride);
            if (offset + layout.stride > stream.size)
                return false;
            DecodeVertex(device, layout, stream.data + offset, out);
            return true;
        };

        switch (primitiveType)
        {
        case 1: // POINTLIST
        {
            for (uint32_t i = 0; i < totalVertices; ++i)
            {
                RasterVertex v;
                if (!fetchVertex(i, v) || !v.visible)
                    continue;
                const int x = static_cast<int>(std::floor(v.sx));
                const int y = static_cast<int>(std::floor(v.sy));
                if (x < ctx.clipMinX || x > ctx.clipMaxX ||
                    y < ctx.clipMinY || y > ctx.clipMaxY)
                    continue;
                float uvs[kMaxStages * 2];
                for (uint32_t s = 0; s < kMaxStages; ++s)
                {
                    uvs[s * 2 + 0] = v.texcoord[s][0];
                    uvs[s * 2 + 1] = v.texcoord[s][1];
                }
                ShadeFragment(ctx, x, y, v.sz, v.diffuse, v.specular, uvs);
            }
            break;
        }
        case 2: // LINELIST
        {
            for (uint32_t i = 0; i + 1 < totalVertices; i += 2)
            {
                RasterVertex a;
                RasterVertex b;
                if (fetchVertex(i, a) && fetchVertex(i + 1, b))
                    RasterizeLine(ctx, a, b);
            }
            break;
        }
        case 3: // LINESTRIP
        {
            RasterVertex a;
            if (!fetchVertex(0, a))
                break;
            for (uint32_t i = 1; i < totalVertices; ++i)
            {
                RasterVertex b;
                if (!fetchVertex(i, b))
                    break;
                RasterizeLine(ctx, a, b);
                a = b;
            }
            break;
        }
        case 4: // TRIANGLELIST
        {
            for (uint32_t i = 0; i + 2 < totalVertices; i += 3)
            {
                RasterVertex a;
                RasterVertex b;
                RasterVertex c;
                if (fetchVertex(i, a) && fetchVertex(i + 1, b) &&
                    fetchVertex(i + 2, c))
                    RasterizeTriangle(ctx, a, b, c);
            }
            break;
        }
        case 5: // TRIANGLESTRIP
        {
            RasterVertex a;
            RasterVertex b;
            if (!fetchVertex(0, a) || !fetchVertex(1, b))
                break;
            for (uint32_t i = 2; i < totalVertices; ++i)
            {
                RasterVertex c;
                if (!fetchVertex(i, c))
                    break;
                if ((i & 1u) == 0u)
                    RasterizeTriangle(ctx, a, b, c);
                else
                    RasterizeTriangle(ctx, b, a, c);
                a = b;
                b = c;
            }
            break;
        }
        case 6: // TRIANGLEFAN
        {
            RasterVertex a;
            if (!fetchVertex(0, a))
                break;
            RasterVertex b;
            if (!fetchVertex(1, b))
                break;
            for (uint32_t i = 2; i < totalVertices; ++i)
            {
                RasterVertex c;
                if (!fetchVertex(i, c))
                    break;
                RasterizeTriangle(ctx, a, b, c);
                b = c;
            }
            break;
        }
        default:
            break;
        }
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_DrawPrimitive(
        Direct3DDevice9* self, uint32_t primitiveType, uint32_t startVertex,
        uint32_t primitiveCount)
    {
        TraceLog("d3d9: DrawPrimitive(type=%u, start=%u, count=%u) fvf=0x%08X\n",
                 primitiveType, startVertex, primitiveCount, self->fvf);
        VertexBuffer9* const buffer = self->streams[0];
        if (!buffer)
            return S_OK;
        const DrawStream stream = { buffer->data.data(), self->streamStrides[0],
                                     buffer->data.size() };
        DrawPrimitives(self, primitiveType, primitiveCount, stream, nullptr, 0,
                         0, 0, startVertex);
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_DrawIndexedPrimitive(
        Direct3DDevice9* self, uint32_t primitiveType, int32_t baseVertexIndex,
        uint32_t minVertexIndex, uint32_t numVertices,
        uint32_t startIndex, uint32_t primitiveCount)
    {
        TraceLog("d3d9: DrawIndexedPrimitive(type=%u, base=%d, min=%u, "
                 "num=%u, start=%u, count=%u) fvf=0x%08X\n",
                 primitiveType, baseVertexIndex, minVertexIndex, numVertices,
                 startIndex, primitiveCount, self->fvf);
        (void)minVertexIndex;
        (void)numVertices;
        VertexBuffer9* const buffer = self->streams[0];
        IndexBuffer9* const indices = self->indices;
        if (!buffer || !indices)
            return S_OK;
        const DrawStream stream = { buffer->data.data(), self->streamStrides[0],
                                     buffer->data.size() };
        DrawPrimitives(self, primitiveType, primitiveCount, stream,
                        indices->data.data(), indices->format, startIndex,
                        static_cast<uint32_t>(baseVertexIndex), 0);
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_DrawPrimitiveUP(
        Direct3DDevice9* self, uint32_t primitiveType, uint32_t primitiveCount,
        const void* vertexStream, uint32_t stride)
    {
        TraceLog("d3d9: DrawPrimitiveUP(type=%u, count=%u, stride=%u) "
                 "fvf=0x%08X\n",
                 primitiveType, primitiveCount, stride, self->fvf);
        if (!vertexStream)
            return S_OK;
        const uint32_t totalVertices =
            PrimitiveVertexCount(primitiveType, primitiveCount);
        const DrawStream stream = {
            static_cast<const uint8_t*>(vertexStream), stride,
            static_cast<size_t>(totalVertices) * stride
        };
        DrawPrimitives(self, primitiveType, primitiveCount, stream, nullptr, 0,
                         0, 0, 0);
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_DrawIndexedPrimitiveUP(
        Direct3DDevice9* self, uint32_t primitiveType, uint32_t minVertexIndex,
        uint32_t numVertices, uint32_t primitiveCount,
        const void* indexData, uint32_t indexFormat, const void* vertexStream,
        uint32_t stride)
    {
        TraceLog("d3d9: DrawIndexedPrimitiveUP(type=%u, min=%u, num=%u, "
                 "count=%u, fmt=%u, stride=%u) fvf=0x%08X\n",
                 primitiveType, minVertexIndex, numVertices, primitiveCount,
                 indexFormat, stride, self->fvf);
        (void)minVertexIndex;
        (void)numVertices;
        if (!vertexStream || !indexData)
            return S_OK;
        const uint32_t totalVertices =
            PrimitiveVertexCount(primitiveType, primitiveCount);
        const DrawStream stream = {
            static_cast<const uint8_t*>(vertexStream), stride,
            static_cast<size_t>(numVertices + 1) * stride
        };
        DrawPrimitives(self, primitiveType, primitiveCount, stream,
                        static_cast<const uint8_t*>(indexData), indexFormat, 0,
                        0, 0);
        (void)totalVertices;
        return S_OK;
    }

    // ----- D3D helper values ------------------------------------------------
    void FillDeviceCaps(D3DCaps9* caps)
    {
        if (!caps)
            return;
        std::memset(caps, 0, sizeof(*caps));
        caps->deviceType = 1; // D3DDEVTYPE_HAL
        caps->adapterOrdinal = 0;
        caps->presentationIntervals = 1u | 0x80000000u;
        caps->devCaps = 0x00010000u | 0x00000040u; // HWTRANSFORMANDLIGHT | TLVERTEXSYSTEMMEMORY
        caps->primitiveMiscCaps = 0x00020003u; // blend op, fog/spec alpha, range fog
        caps->rasterCaps = 0x00022001u; // separate alpha blend, lod bias, anisotropy
        caps->textureCaps = 0;
        caps->textureFilterCaps = 0;
        caps->maxTextureWidth = 4096;
        caps->maxTextureHeight = 4096;
        caps->maxVolumeExtent = 256;
        caps->maxTextureRepeat = 8192;
        caps->maxTextureAspectRatio = 8192;
        caps->maxAnisotropy = 16;
        caps->fvfCaps = 0x00080000u; // D3DFVFCAPS_DONOTSTRIPELEMENTS
        caps->textureOpCaps = 0xFFFFFFFFu;
        caps->maxTextureBlendStages = 8;
        caps->maxSimultaneousTextures = 8;
        caps->maxActiveLights = 8;
        caps->maxUserClipPlanes = 6;
        caps->maxVertexBlendMatrices = 4;
        caps->maxVertexBlendMatrixIndex = 255;
        caps->maxPointSize = 64.0f;
        caps->maxPrimitiveCount = 0xFFFFF;
        caps->maxVertexIndex = 0xFFFFF;
        caps->maxStreams = 16;
        caps->maxStreamStride = 255;
        caps->vertexShaderVersion = 0xFFFE0200u; // vs_2_0
        caps->maxVertexShaderConst = 256;
        caps->pixelShaderVersion = 0xFFFF0200u; // ps_2_0
        caps->pixelShader1xMaxValue = 8.0f;
        caps->maxNpatchTessellationLevel = 1.0f;
        caps->masterAdapterOrdinal = 0;
        caps->adapterOrdinalInGroup = 0;
        caps->numberOfAdaptersInGroup = 1;
        caps->declTypes = 0xFFFFFFFFu;
        caps->numSimultaneousRTs = 4;
        caps->stretchRectFilterCaps = 3;
        caps->vs20Caps.numTemps = 32;
        caps->vs20Caps.dynamicFlowControlDepth = 24;
        caps->vs20Caps.staticFlowControlDepth = 1;
        caps->ps20Caps.numTemps = 32;
        caps->ps20Caps.dynamicFlowControlDepth = 24;
        caps->ps20Caps.staticFlowControlDepth = 4;
        caps->ps20Caps.numInstructionSlots = 512;
        caps->maxVShaderInstructionsExecuted = 0xFFFF;
        caps->maxPShaderInstructionsExecuted = 0xFFFF;
    }

    constexpr uint32_t kModeCount = kSupportedResolutionCount;

    // ----- IDirect3D9 methods ----------------------------------------------
    uint32_t __attribute__((stdcall, force_align_arg_pointer)) D3D9_GetAdapterCount(Direct3D9*)
    {
        return 1;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) D3D9_GetAdapterIdentifier(
        Direct3D9*, uint32_t, uint32_t, D3DAdapterIdentifier9* identifier)
    {
        if (!identifier)
            return E_POINTER;
        std::memset(identifier, 0, sizeof(*identifier));
        std::strncpy(identifier->driver, "tod_compat", sizeof(identifier->driver) - 1);
        std::strncpy(identifier->description, "TOD Compatibility Adapter",
                      sizeof(identifier->description) - 1);
        std::strncpy(identifier->deviceName, "\\\\.\\DISPLAY1",
                      sizeof(identifier->deviceName) - 1);
        identifier->vendorId = 0x1002;
        identifier->deviceId = 0x4150;
        return S_OK;
    }

    uint32_t __attribute__((stdcall, force_align_arg_pointer)) D3D9_GetAdapterModeCount(
        Direct3D9*, uint32_t, uint32_t format)
    {
        if (format != kFormatX8R8G8B8 && format != kFormatA8R8G8B8)
            return 0;
        return kModeCount;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) D3D9_EnumAdapterModes(
        Direct3D9*, uint32_t, uint32_t format, uint32_t mode,
        D3DDisplayMode* out)
    {
        if (!out)
            return E_POINTER;
        if (format != kFormatX8R8G8B8 && format != kFormatA8R8G8B8)
            return D3DERR_INVALIDCALL;
        if (mode >= kModeCount)
            return D3DERR_INVALIDCALL;
        out->width = kSupportedResolutions[mode].width;
        out->height = kSupportedResolutions[mode].height;
        out->refreshRate = 60;
        out->format = kFormatX8R8G8B8;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) D3D9_GetAdapterDisplayMode(
        Direct3D9*, uint32_t, D3DDisplayMode* out)
    {
        if (!out)
            return E_POINTER;
        out->width = 1024;
        out->height = 768;
        out->refreshRate = 60;
        out->format = kFormatX8R8G8B8;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) D3D9_CheckDeviceMultiSampleType(
        Direct3D9*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t,
        uint32_t* qualityLevels)
    {
        if (qualityLevels)
            *qualityLevels = 1;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) D3D9_GetDeviceCaps(
        Direct3D9*, uint32_t, uint32_t, D3DCaps9* caps)
    {
        if (!caps)
            return E_POINTER;
        FillDeviceCaps(caps);
        std::fprintf(stderr,
                     "d3d9: GetDeviceCaps HAL: DevCaps=0x%08X VS=0x%08X PS=0x%08X\n",
                     caps->devCaps, caps->vertexShaderVersion,
                     caps->pixelShaderVersion);
        std::fflush(stderr);
        return S_OK;
    }

    uint32_t __attribute__((stdcall, force_align_arg_pointer)) D3D9_GetAdapterMonitor(Direct3D9*, uint32_t)
    {
        return 0x00010001u;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) D3D9_CreateDevice(
        Direct3D9* self, uint32_t, uint32_t deviceType, uint32_t hwnd,
        uint32_t behaviorFlags, D3DPresentParameters* params,
        Direct3DDevice9** out)
    {
        if (!out)
            return E_POINTER;
        Direct3DDevice9* const device = new Direct3DDevice9();
        device->base.vtable = const_cast<void*>(DeviceVtable());
        device->base.refCount = 1;
        device->base.iid = kIidDirect3DDevice9;
        device->d3d = self;
        device->behaviorFlags = behaviorFlags;
        device->hwnd = hwnd;
        if (params)
        {
            device->backWidth = params->backBufferWidth ? params->backBufferWidth : 800;
            device->backHeight = params->backBufferHeight ? params->backBufferHeight : 600;
            device->backFormat = params->backBufferFormat ? params->backBufferFormat
                                                          : kFormatX8R8G8B8;
        }
        else
        {
            device->backWidth = 800;
            device->backHeight = 600;
            device->backFormat = kFormatX8R8G8B8;
        }
        CompatResolutionSetAspect(device->backWidth, device->backHeight);
        device->backBuffer = nullptr;
        device->depthStencil = nullptr;
        device->backBuffer = CreateSurface(device, device->backWidth,
                                            device->backHeight,
                                            device->backFormat, 0);
        device->depthStencil = CreateSurface(device, device->backWidth,
                                              device->backHeight, 75, 2);
        InitDeviceState(device);
        *out = device;
        std::fprintf(stderr,
                     "d3d9: CreateDevice(adapter=0, type=%u, hwnd=0x%08X, "
                     "flags=0x%08X, %ux%u fmt=%u) -> %p\n",
                     deviceType, hwnd, behaviorFlags, device->backWidth,
                     device->backHeight, device->backFormat,
                     static_cast<void*>(device));
        std::fflush(stderr);
        return S_OK;
    }

    // ----- IDirect3DDevice9 methods ----------------------------------------
    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_GetDirect3D(
        Direct3DDevice9* self, Direct3D9** out)
    {
        if (!out)
            return E_POINTER;
        *out = self->d3d;
        if (self->d3d)
            ++self->d3d->base.refCount;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_GetDeviceCaps(
        Direct3DDevice9*, D3DCaps9* caps)
    {
        if (!caps)
            return E_POINTER;
        FillDeviceCaps(caps);
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_GetDisplayMode(
        Direct3DDevice9*, uint32_t, D3DDisplayMode* out)
    {
        if (!out)
            return E_POINTER;
        out->width = 1024;
        out->height = 768;
        out->refreshRate = 60;
        out->format = kFormatX8R8G8B8;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_GetCreationParameters(
        Direct3DDevice9* self, D3DDeviceCreationParameters* out)
    {
        if (!out)
            return E_POINTER;
        out->adapterOrdinal = 0;
        out->deviceType = 1;
        out->hFocusWindow = self->hwnd;
        out->behaviorFlags = self->behaviorFlags;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_Reset(
        Direct3DDevice9* self, D3DPresentParameters* params)
    {
        if (!self)
            return E_POINTER;
        const uint32_t previousWidth = self->backWidth;
        const uint32_t previousHeight = self->backHeight;
        const uint32_t previousFormat = self->backFormat;
        uint32_t width = self->backWidth ? self->backWidth : 800u;
        uint32_t height = self->backHeight ? self->backHeight : 600u;
        uint32_t format = self->backFormat ? self->backFormat
                                            : kFormatX8R8G8B8;
        if (params)
        {
            if (params->backBufferWidth)
                width = params->backBufferWidth;
            if (params->backBufferHeight)
                height = params->backBufferHeight;
            if (params->backBufferFormat)
                format = params->backBufferFormat;
        }
        if (width == 0)
            width = 800u;
        if (height == 0)
            height = 600u;
        if (previousWidth != width || previousHeight != height ||
            previousFormat != format)
        {
            std::fprintf(stderr,
                         "d3d9: Reset(%ux%u fmt=%u) -> %ux%u fmt=%u\n",
                         previousWidth, previousHeight, previousFormat, width,
                         height, format);
            std::fflush(stderr);
        }
        self->backWidth = width;
        self->backHeight = height;
        self->backFormat = format;
        CompatResolutionSetAspect(width, height);
        if (!self->backBuffer)
            self->backBuffer = CreateSurface(self, width, height, format, 0);
        else
            ResetSurfaceContents(self->backBuffer, width, height, format);
        if (!self->depthStencil)
            self->depthStencil = CreateSurface(self, width, height, 75, 2);
        else
            ResetSurfaceContents(self->depthStencil, width, height, 75);
        self->depthSurface = nullptr;
        for (uint32_t i = 1; i < 4; ++i)
            self->renderTargets[i] = nullptr;
        self->renderTargets[0] = self->backBuffer;
        self->renderTargetCount = 1;
        self->viewport.x = 0;
        self->viewport.y = 0;
        self->viewport.width = width;
        self->viewport.height = height;
        self->viewport.minZ = 0.0f;
        self->viewport.maxZ = 1.0f;
        self->scissorRect[0] = 0;
        self->scissorRect[1] = 0;
        self->scissorRect[2] = static_cast<int32_t>(width);
        self->scissorRect[3] = static_cast<int32_t>(height);
        if (g_Display.attempted && g_Display.ready)
        {
            std::string error;
            if (!DisplayEnsure(width, height))
            {
                std::fprintf(stderr,
                             "render: display resize to %ux%u failed (%s)\n",
                             width, height,
                             error.empty() ? "unknown error"
                                            : error.c_str());
                std::fflush(stderr);
            }
        }
        return S_OK;
    }

    struct D3DRect32
    {
        int32_t left;
        int32_t top;
        int32_t right;
        int32_t bottom;
    };

    struct D3DPoint32
    {
        int32_t x;
        int32_t y;
    };

    void BlitSurface(const Surface9* src, const D3DRect32* srcRect,
                      Surface9* dst, const D3DRect32* dstRect)
    {
        if (!src || !dst)
            return;
        Surface9* const mutableSrc = const_cast<Surface9*>(src);
        if (mutableSrc->gpuTarget && mutableSrc->gpuTargetHasData &&
            !mutableSrc->gpuTargetCpuDirty)
            SyncSurfaceFromGpu(mutableSrc);
        EnsureSurfacePixels(mutableSrc);
        EnsureSurfacePixels(dst);
        const std::vector<uint8_t>& srcPixels = SurfacePixels(src);
        std::vector<uint8_t>& dstPixels = SurfacePixels(dst);
        const uint32_t srcPitch = TexturePitch(src->width, src->format);
        const uint32_t dstPitch = TexturePitch(dst->width, dst->format);
        const uint32_t srcBpp = BytesPerPixel(src->format);
        const uint32_t dstBpp = BytesPerPixel(dst->format);
        if (srcBpp == 0 || dstBpp == 0)
            return;
        int32_t sx0 = srcRect ? srcRect->left : 0;
        int32_t sy0 = srcRect ? srcRect->top : 0;
        int32_t sx1 = srcRect ? srcRect->right : static_cast<int32_t>(src->width);
        int32_t sy1 = srcRect ? srcRect->bottom : static_cast<int32_t>(src->height);
        int32_t dx0 = dstRect ? dstRect->left : 0;
        int32_t dy0 = dstRect ? dstRect->top : 0;
        int32_t dx1 = dstRect ? dstRect->right : static_cast<int32_t>(dst->width);
        int32_t dy1 = dstRect ? dstRect->bottom : static_cast<int32_t>(dst->height);
        sx0 = std::clamp(sx0, 0, static_cast<int32_t>(src->width));
        sy0 = std::clamp(sy0, 0, static_cast<int32_t>(src->height));
        sx1 = std::clamp(sx1, 0, static_cast<int32_t>(src->width));
        sy1 = std::clamp(sy1, 0, static_cast<int32_t>(src->height));
        dx0 = std::clamp(dx0, 0, static_cast<int32_t>(dst->width));
        dy0 = std::clamp(dy0, 0, static_cast<int32_t>(dst->height));
        dx1 = std::clamp(dx1, 0, static_cast<int32_t>(dst->width));
        dy1 = std::clamp(dy1, 0, static_cast<int32_t>(dst->height));
        const int32_t srcW = sx1 - sx0;
        const int32_t srcH = sy1 - sy0;
        const int32_t dstW = dx1 - dx0;
        const int32_t dstH = dy1 - dy0;
        if (srcW <= 0 || srcH <= 0 || dstW <= 0 || dstH <= 0)
            return;
        if (src == dst && srcRect == nullptr && dstRect == nullptr)
            return;
        for (int32_t y = 0; y < dstH; ++y)
        {
            const int32_t sy =
                sy0 + static_cast<int32_t>(static_cast<int64_t>(y) * srcH / dstH);
            for (int32_t x = 0; x < dstW; ++x)
            {
                const int32_t sx = sx0 + static_cast<int32_t>(
                    static_cast<int64_t>(x) * srcW / dstW);
                uint8_t rgba[4] = { 0, 0, 0, 255 };
                UnpackPixel(src->format,
                             srcPixels.data() +
                                 static_cast<size_t>(sy) * srcPitch +
                                 static_cast<size_t>(sx) * srcBpp,
                             rgba);
                PackPixel(dst->format,
                           dstPixels.data() +
                               static_cast<size_t>(dy0 + y) * dstPitch +
                               static_cast<size_t>(dx0 + x) * dstBpp,
                           rgba[0], rgba[1], rgba[2], rgba[3]);
            }
        }
        MarkSurfaceCpuDirty(dst);
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_UpdateTexture(
        Direct3DDevice9*, Texture9* src, Texture9* dst)
    {
        if (!src || !dst)
            return D3DERR_INVALIDCALL;
        if (src->level0Surface && src->level0Surface->gpuTarget &&
            src->level0Surface->gpuTargetHasData &&
            !src->level0Surface->gpuTargetCpuDirty)
            SyncSurfaceFromGpu(src->level0Surface);
        EnsureTexturePixels(src);
        EnsureTexturePixels(dst);
        dst->pixels = src->pixels;
        MarkTextureCpuDirty(dst);
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_UpdateSurface(
        Direct3DDevice9*, Surface9* src, const D3DRect32* srcRect,
        Surface9* dst, const D3DPoint32* dstPoint)
    {
        if (!src || !dst)
            return D3DERR_INVALIDCALL;
        D3DRect32 dstRect = {};
        dstRect.left = dstPoint ? dstPoint->x : 0;
        dstRect.top = dstPoint ? dstPoint->y : 0;
        const int32_t w = srcRect ? (srcRect->right - srcRect->left)
                                   : static_cast<int32_t>(src->width);
        const int32_t h = srcRect ? (srcRect->bottom - srcRect->top)
                                   : static_cast<int32_t>(src->height);
        dstRect.right = dstRect.left + w;
        dstRect.bottom = dstRect.top + h;
        BlitSurface(src, srcRect, dst, &dstRect);
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_GetRenderTargetData(
        Direct3DDevice9*, Surface9* renderTarget, Surface9* dst)
    {
        if (!renderTarget || !dst)
            return D3DERR_INVALIDCALL;
        BlitSurface(renderTarget, nullptr, dst, nullptr);
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_StretchRect(
        Direct3DDevice9*, Surface9* src, const D3DRect32* srcRect,
        Surface9* dst, const D3DRect32* dstRect, uint32_t)
    {
        if (!src || !dst)
            return D3DERR_INVALIDCALL;
        BlitSurface(src, srcRect, dst, dstRect);
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_ColorFill(
        Direct3DDevice9*, Surface9* surface, const D3DRect32* rect,
        uint32_t color)
    {
        if (!surface)
            return D3DERR_INVALIDCALL;
        EnsureSurfacePixels(surface);
        std::vector<uint8_t>& pixels = SurfacePixels(surface);
        const uint32_t pitch = TexturePitch(surface->width, surface->format);
        const uint32_t bpp = BytesPerPixel(surface->format);
        if (bpp == 0)
            return S_OK;
        const int32_t x0 = rect ? rect->left : 0;
        const int32_t y0 = rect ? rect->top : 0;
        const int32_t x1 = rect ? rect->right
                                 : static_cast<int32_t>(surface->width);
        const int32_t y1 = rect ? rect->bottom
                                 : static_cast<int32_t>(surface->height);
        const uint8_t r = static_cast<uint8_t>((color >> 16) & 0xFFu);
        const uint8_t g = static_cast<uint8_t>((color >> 8) & 0xFFu);
        const uint8_t b = static_cast<uint8_t>(color & 0xFFu);
        const uint8_t a = static_cast<uint8_t>((color >> 24) & 0xFFu);
        for (int32_t y = std::max(0, y0);
             y < std::min(y1, static_cast<int32_t>(surface->height)); ++y)
        {
            for (int32_t x = std::max(0, x0);
                 x < std::min(x1, static_cast<int32_t>(surface->width)); ++x)
            {
                PackPixel(surface->format,
                           pixels.data() + static_cast<size_t>(y) * pitch +
                               static_cast<size_t>(x) * bpp,
                           r, g, b, a);
            }
        }
        MarkSurfaceCpuDirty(surface);
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_Present(
        Direct3DDevice9* self, uint32_t, uint32_t, uint32_t, uint32_t)
    {
        static uint32_t presentCount = 0;
        ++presentCount;
        const Surface9* const target = CurrentRenderTarget(self);
        DisplayPresent(target);
        CompatGameStateTraceFrame(CompatGhostRiderPlayerDrawn());
        CompatGhostRiderEndFrame();
        if (presentCount <= 3 || (presentCount % 1000u) == 0)
        {
            std::fprintf(stderr, "d3d9: Present #%u\n", presentCount);
            std::fflush(stderr);
        }
        TraceLog("d3d9: Present #%u\n", presentCount);
        return S_OK;
    }

    bool TryGpuClear(Direct3DDevice9* const device, const uint32_t flags,
                      const uint32_t color, const float z)
    {
        if (!EnsureGpuDrawAvailable(device))
            return false;
        Surface9* const target = CurrentRenderTarget(device);
        if (!target || !IsRenderableSurfaceFormat(target->format))
            return false;
        if (!PrepareSurfaceGpuTarget(target))
            return false;
        uint32_t clearColor = color;
        if (target->format == kFormatX8R8G8B8)
            clearColor |= 0xFF000000u;
        std::string error;
        if (!CompatGpuTargetClear(
                g_Display.presenter, target->gpuTarget, (flags & 1u) != 0,
                clearColor, (flags & 2u) != 0, z, &error))
        {
            static bool reported = false;
            if (!reported)
            {
                reported = true;
                std::fprintf(stderr,
                             "render: GPU clear failed (%s); using software "
                             "rasterizer\n",
                             error.empty() ? "unknown error" : error.c_str());
                std::fflush(stderr);
            }
            return false;
        }
        if (flags & 1u)
        {
            target->gpuTargetHasData = true;
            target->gpuTargetCpuDirty = false;
            if (target->ownerTexture)
                InvalidateTexture(target->ownerTexture);
        }
        return true;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_Clear(
        Direct3DDevice9* self, uint32_t count, const void* rects,
        uint32_t flags, uint32_t color, float z, uint32_t stencil)
    {
        TraceLog("d3d9: Clear(flags=0x%X, color=0x%08X, z=%g, stencil=%u, "
                 "rects=%u)\n",
                 flags, color, z, stencil, count);
        (void)rects;
        (void)stencil;
        if (TryGpuClear(self, flags, color, z))
            return S_OK;
        Surface9* const target = CurrentRenderTarget(self);
        if (!target)
            return S_OK;
        EnsureSurfacePixels(target);
        if (flags & 2u) // D3DCLEAR_ZBUFFER
        {
            std::vector<float>& depth = EnsureSurfaceDepth(target);
            std::fill(depth.begin(), depth.end(), z);
        }
        if (flags & 1u) // D3DCLEAR_TARGET
        {
            const uint8_t r = static_cast<uint8_t>((color >> 16) & 0xFFu);
            const uint8_t g = static_cast<uint8_t>((color >> 8) & 0xFFu);
            const uint8_t b = static_cast<uint8_t>(color & 0xFFu);
            const uint8_t a = static_cast<uint8_t>((color >> 24) & 0xFFu);
            std::vector<uint8_t>& pixels = SurfacePixels(target);
            const uint32_t pitch =
                TexturePitch(target->width, target->format);
            if (target->format == kFormatX8R8G8B8 ||
                target->format == kFormatA8R8G8B8)
            {
                const uint32_t pixel =
                    target->format == kFormatX8R8G8B8
                        ? (color | 0xFF000000u)
                        : color;
                for (uint32_t y = 0; y < target->height; ++y)
                {
                    uint32_t* const row = reinterpret_cast<uint32_t*>(
                        pixels.data() + static_cast<size_t>(y) * pitch);
                    for (uint32_t x = 0; x < target->width; ++x)
                        row[x] = pixel;
                }
            }
            else
            {
                const uint32_t bpp = BytesPerPixel(target->format);
                if (bpp)
                {
                    for (uint32_t y = 0; y < target->height; ++y)
                    {
                        uint8_t* const row =
                            pixels.data() + static_cast<size_t>(y) * pitch;
                        for (uint32_t x = 0; x < target->width; ++x)
                            PackPixel(target->format,
                                      row + static_cast<size_t>(x) * bpp, r,
                                      g, b, a);
                    }
                }
            }
            InvalidateTexture(target->ownerTexture);
        }
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_GetBackBuffer(
        Direct3DDevice9* self, uint32_t, uint32_t, uint32_t, Surface9** out)
    {
        if (!out)
            return E_POINTER;
        if (!self->backBuffer)
            self->backBuffer = CreateSurface(self, self->backWidth,
                                              self->backHeight,
                                              self->backFormat, 0);
        ++self->backBuffer->base.refCount;
        *out = self->backBuffer;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_GetRasterStatus(
        Direct3DDevice9*, uint32_t, uint32_t* out)
    {
        if (out)
        {
            out[0] = 0;
            out[1] = 0;
        }
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_CreateTexture(
        Direct3DDevice9* self, uint32_t width, uint32_t height,
        uint32_t levels, uint32_t usage, uint32_t format, uint32_t pool,
        Texture9** out, uint32_t*)
    {
        if (!out)
            return E_POINTER;
        Texture9* const texture = new Texture9();
        texture->base.vtable = const_cast<void*>(TextureVtable());
        texture->base.refCount = 1;
        texture->base.iid = kIidDirect3DTexture9;
        texture->device = self;
        texture->width = width ? width : 1;
        texture->height = height ? height : 1;
        texture->format = format ? format : kFormatX8R8G8B8;
        texture->levels = levels;
        texture->level0Surface = nullptr;
        AllocateTextureLevels(texture);
        *out = texture;
        TraceLog("d3d9: CreateTexture(%ux%u, levels=%u, usage=0x%X, "
                 "format=%u, pool=%u) -> %p\n",
                 texture->width, texture->height, texture->levels, usage,
                 texture->format, pool, static_cast<void*>(texture));
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_CreateVertexBuffer(
        Direct3DDevice9* self, uint32_t length, uint32_t, uint32_t fvf,
        uint32_t, VertexBuffer9** out, uint32_t*)
    {
        if (!out)
            return E_POINTER;
        VertexBuffer9* const buffer = new VertexBuffer9();
        buffer->base.vtable = const_cast<void*>(VertexBufferVtable());
        buffer->base.refCount = 1;
        buffer->base.iid = kIidDirect3DVertexBuffer9;
        buffer->device = self;
        buffer->fvf = fvf;
        buffer->data.resize(length, 0);
        *out = buffer;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_CreateIndexBuffer(
        Direct3DDevice9* self, uint32_t length, uint32_t, uint32_t format,
        uint32_t, IndexBuffer9** out, uint32_t*)
    {
        if (!out)
            return E_POINTER;
        IndexBuffer9* const buffer = new IndexBuffer9();
        buffer->base.vtable = const_cast<void*>(IndexBufferVtable());
        buffer->base.refCount = 1;
        buffer->base.iid = kIidDirect3DIndexBuffer9;
        buffer->device = self;
        buffer->format = format;
        buffer->data.resize(length, 0);
        *out = buffer;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_CreateRenderTarget(
        Direct3DDevice9* self, uint32_t width, uint32_t height,
        uint32_t format, uint32_t, uint32_t, uint32_t,
        Surface9** out, uint32_t*)
    {
        if (!out)
            return E_POINTER;
        *out = CreateSurface(self, width, height, format, 1);
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_CreateDepthStencilSurface(
        Direct3DDevice9* self, uint32_t width, uint32_t height,
        uint32_t format, uint32_t, uint32_t, uint32_t,
        Surface9** out, uint32_t*)
    {
        if (!out)
            return E_POINTER;
        *out = CreateSurface(self, width, height, format, 2);
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_CreateOffscreenPlainSurface(
        Direct3DDevice9* self, uint32_t width, uint32_t height,
        uint32_t format, uint32_t, Surface9** out, uint32_t*)
    {
        if (!out)
            return E_POINTER;
        *out = CreateSurface(self, width, height, format, 0);
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_SetRenderTarget(
        Direct3DDevice9* self, uint32_t index, Surface9* surface)
    {
        TraceLog("d3d9: SetRenderTarget(%u, %p)\n", index,
                 static_cast<void*>(surface));
        if (index >= 4)
            return D3DERR_INVALIDCALL;
        self->renderTargets[index] = surface;
        if (index == 0)
            self->renderTargetCount = surface ? 1u : 0u;
        if (surface)
            InvalidateTexture(surface->ownerTexture);
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_GetRenderTarget(
        Direct3DDevice9* self, uint32_t index, Surface9** out)
    {
        if (!out)
            return E_POINTER;
        if (index < 4 && self->renderTargets[index])
        {
            ++self->renderTargets[index]->base.refCount;
            *out = self->renderTargets[index];
            return S_OK;
        }
        if (!self->backBuffer)
            self->backBuffer = CreateSurface(self, self->backWidth,
                                              self->backHeight,
                                              self->backFormat, 0);
        ++self->backBuffer->base.refCount;
        *out = self->backBuffer;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_SetDepthStencilSurface(
        Direct3DDevice9* self, Surface9* surface)
    {
        TraceLog("d3d9: SetDepthStencilSurface(%p)\n",
                 static_cast<void*>(surface));
        self->depthSurface = surface;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_GetDepthStencilSurface(
        Direct3DDevice9* self, Surface9** out)
    {
        if (!out)
            return E_POINTER;
        Surface9* surface = self->depthSurface ? self->depthSurface
                                                : self->depthStencil;
        if (!surface)
        {
            self->depthStencil = CreateSurface(self, self->backWidth,
                                                self->backHeight, 75, 2);
            surface = self->depthStencil;
        }
        ++surface->base.refCount;
        *out = surface;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_BeginScene(Direct3DDevice9* self)
    {
        self->inScene = true;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_EndScene(Direct3DDevice9* self)
    {
        self->inScene = false;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_SetScissorRect(
        Direct3DDevice9* self, const int32_t* rect)
    {
        if (!rect)
            return E_POINTER;
        self->scissorRect[0] = rect[0];
        self->scissorRect[1] = rect[1];
        self->scissorRect[2] = rect[2];
        self->scissorRect[3] = rect[3];
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_GetScissorRect(
        Direct3DDevice9* self, uint32_t* rect)
    {
        if (!rect)
            return E_POINTER;
        rect[0] = static_cast<uint32_t>(self->scissorRect[0]);
        rect[1] = static_cast<uint32_t>(self->scissorRect[1]);
        rect[2] = static_cast<uint32_t>(self->scissorRect[2]);
        rect[3] = static_cast<uint32_t>(self->scissorRect[3]);
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_GetTransform(
        Direct3DDevice9* self, uint32_t state, void* matrix)
    {
        if (!matrix)
            return E_POINTER;
        const float* source = nullptr;
        if (state == 256)
            source = self->worldMatrix;
        else if (state == 2)
            source = self->viewMatrix;
        else if (state == 3)
            source = self->projectionMatrix;
        float* const m = static_cast<float*>(matrix);
        if (source)
        {
            std::memcpy(m, source, 16 * sizeof(float));
        }
        else
        {
            std::memset(m, 0, 16 * sizeof(float));
            m[0] = 1.0f;
            m[5] = 1.0f;
            m[10] = 1.0f;
            m[15] = 1.0f;
        }
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_GetViewport(
        Direct3DDevice9* self, D3DViewport9* out)
    {
        if (!out)
            return E_POINTER;
        *out = self->viewport;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_GetMaterial(
        Direct3DDevice9*, void* material)
    {
        if (!material)
            return E_POINTER;
        std::memset(material, 0, 68);
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_GetLight(
        Direct3DDevice9*, uint32_t, void* light)
    {
        if (!light)
            return E_POINTER;
        std::memset(light, 0, 104);
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_GetLightEnable(
        Direct3DDevice9*, uint32_t, int32_t* enable)
    {
        if (enable)
            *enable = 0;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_GetClipPlane(
        Direct3DDevice9*, uint32_t, float* plane)
    {
        if (plane)
            std::memset(plane, 0, 4 * sizeof(float));
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_GetRenderState(
        Direct3DDevice9* self, uint32_t state, uint32_t* value)
    {
        if (value)
            *value = state < 256 ? self->renderState[state] : 0;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_GetClipStatus(
        Direct3DDevice9*, void* status)
    {
        if (status)
            std::memset(status, 0, 8);
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_GetTexture(
        Direct3DDevice9* self, uint32_t stage, void** out)
    {
        if (out)
            *out = stage < kMaxStages ? static_cast<void*>(self->textures[stage])
                                       : nullptr;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_GetTextureStageState(
        Direct3DDevice9* self, uint32_t stage, uint32_t state, uint32_t* value)
    {
        if (value)
            *value = (stage < kMaxStages && state < 36)
                         ? self->texStageState[stage][state]
                         : 0;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_GetSamplerState(
        Direct3DDevice9* self, uint32_t stage, uint32_t state, uint32_t* value)
    {
        if (value)
            *value = (stage < kMaxStages && state < 16)
                         ? self->samplerState[stage][state]
                         : 0;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_ValidateDevice(
        Direct3DDevice9*, uint32_t* passes)
    {
        if (passes)
            *passes = 1;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_GetCurrentTexturePalette(
        Direct3DDevice9*, uint32_t* palette)
    {
        if (palette)
            *palette = 0;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_CreateVertexDeclaration(
        Direct3DDevice9* self, const void*, VertexDeclaration9** out)
    {
        if (!out)
            return E_POINTER;
        VertexDeclaration9* const declaration = new VertexDeclaration9();
        declaration->base.vtable =
            const_cast<void*>(VertexDeclarationVtable());
        declaration->base.refCount = 1;
        declaration->base.iid = kIidDirect3DVertexDeclaration9;
        declaration->device = self;
        *out = declaration;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_GetVertexDeclaration(
        Direct3DDevice9*, void** out)
    {
        if (out)
            *out = nullptr;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_GetFVF(
        Direct3DDevice9* self, uint32_t* fvf)
    {
        if (fvf)
            *fvf = self->fvf;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_GetStreamSource(
        Direct3DDevice9* self, uint32_t stream, void** out, uint32_t* offset,
        uint32_t* stride)
    {
        if (out)
            *out = stream < kMaxStreams
                       ? static_cast<void*>(self->streams[stream])
                       : nullptr;
        if (offset)
            *offset = stream < kMaxStreams ? self->streamOffsets[stream] : 0;
        if (stride)
            *stride = stream < kMaxStreams ? self->streamStrides[stream] : 0;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_GetStreamSourceFreq(
        Direct3DDevice9*, uint32_t, uint32_t* divider)
    {
        if (divider)
            *divider = 1;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_GetIndices(
        Direct3DDevice9* self, void** out)
    {
        if (out)
            *out = static_cast<void*>(self->indices);
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_GetVertexShader(
        Direct3DDevice9*, void** out)
    {
        if (out)
            *out = nullptr;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_GetPixelShader(
        Direct3DDevice9*, void** out)
    {
        if (out)
            *out = nullptr;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_CreateQuery(
        Direct3DDevice9* self, uint32_t type, Query9** out)
    {
        if (!out)
            return E_POINTER;
        Query9* const query = new Query9();
        query->base.vtable = const_cast<void*>(QueryVtable());
        query->base.refCount = 1;
        query->base.iid = kIidDirect3DQuery9;
        query->device = self;
        query->type = type;
        *out = query;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_CreateAdditionalSwapChain(
        Direct3DDevice9*, uint32_t, void** out)
    {
        if (out)
            *out = nullptr;
        return E_NOTIMPL;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_GetSwapChain(
        Direct3DDevice9*, uint32_t, void** out)
    {
        if (out)
            *out = nullptr;
        return E_NOTIMPL;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_CreateStateBlock(
        Direct3DDevice9*, uint32_t, void** out)
    {
        if (out)
            *out = nullptr;
        return E_NOTIMPL;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_EndStateBlock(
        Direct3DDevice9*, void** out)
    {
        if (out)
            *out = nullptr;
        return E_NOTIMPL;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_CreateVertexShader(
        Direct3DDevice9*, const void*, void** out)
    {
        if (out)
            *out = nullptr;
        return E_NOTIMPL;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) Dev_CreatePixelShader(
        Direct3DDevice9*, const void*, void** out)
    {
        if (out)
            *out = nullptr;
        return E_NOTIMPL;
    }

    const void* DeviceVtable()
    {
        static void* const vtable[] = {
            FunctionAddress(&Com_QueryInterface),          // 0 QueryInterface
            FunctionAddress(&Com_AddRef),                  // 1 AddRef
            FunctionAddress(&Com_Release),                 // 2 Release
            FunctionAddress(&Ok1),                         // 3 TestCooperativeLevel
            FunctionAddress(&Uint1),                       // 4 GetAvailableTextureMem
            FunctionAddress(&Ok1),                         // 5 EvictManagedResources
            FunctionAddress(&Dev_GetDirect3D),             // 6 GetDirect3D
            FunctionAddress(&Dev_GetDeviceCaps),           // 7 GetDeviceCaps
            FunctionAddress(&Dev_GetDisplayMode),          // 8 GetDisplayMode
            FunctionAddress(&Dev_GetCreationParameters),   // 9 GetCreationParameters
            FunctionAddress(&Ok4),                         // 10 SetCursorProperties
            FunctionAddress(&Void4),                       // 11 SetCursorPosition
            FunctionAddress(&Ok2),                         // 12 ShowCursor (BOOL)
            FunctionAddress(&Dev_CreateAdditionalSwapChain), // 13 CreateAdditionalSwapChain
            FunctionAddress(&Dev_GetSwapChain),            // 14 GetSwapChain
            FunctionAddress(&Uint1),                       // 15 GetNumberOfSwapChains
            FunctionAddress(&Dev_Reset),                   // 16 Reset
            FunctionAddress(&Dev_Present),                 // 17 Present
            FunctionAddress(&Dev_GetBackBuffer),           // 18 GetBackBuffer
            FunctionAddress(&Dev_GetRasterStatus),         // 19 GetRasterStatus
            FunctionAddress(&Ok2),                         // 20 SetDialogBoxMode
            FunctionAddress(&Void4),                       // 21 SetGammaRamp
            FunctionAddress(&Void3),                       // 22 GetGammaRamp
            FunctionAddress(&Dev_CreateTexture),           // 23 CreateTexture
            FunctionAddress(&NotImplemented10),            // 24 CreateVolumeTexture
            FunctionAddress(&NotImplemented8),             // 25 CreateCubeTexture
            FunctionAddress(&Dev_CreateVertexBuffer),      // 26 CreateVertexBuffer
            FunctionAddress(&Dev_CreateIndexBuffer),       // 27 CreateIndexBuffer
            FunctionAddress(&Dev_CreateRenderTarget),      // 28 CreateRenderTarget
            FunctionAddress(&Dev_CreateDepthStencilSurface), // 29 CreateDepthStencilSurface
            FunctionAddress(&Dev_UpdateSurface),           // 30 UpdateSurface
            FunctionAddress(&Dev_UpdateTexture),           // 31 UpdateTexture
            FunctionAddress(&Dev_GetRenderTargetData),     // 32 GetRenderTargetData
            FunctionAddress(&Ok3),                         // 33 GetFrontBufferData
            FunctionAddress(&Dev_StretchRect),             // 34 StretchRect
            FunctionAddress(&Dev_ColorFill),               // 35 ColorFill
            FunctionAddress(&Dev_CreateOffscreenPlainSurface), // 36 CreateOffscreenPlainSurface
            FunctionAddress(&Dev_SetRenderTarget),         // 37 SetRenderTarget
            FunctionAddress(&Dev_GetRenderTarget),         // 38 GetRenderTarget
            FunctionAddress(&Dev_SetDepthStencilSurface),  // 39 SetDepthStencilSurface
            FunctionAddress(&Dev_GetDepthStencilSurface),  // 40 GetDepthStencilSurface
            FunctionAddress(&Dev_BeginScene),              // 41 BeginScene
            FunctionAddress(&Dev_EndScene),                // 42 EndScene
            FunctionAddress(&Dev_Clear),                   // 43 Clear
            FunctionAddress(&Dev_SetTransform),            // 44 SetTransform
            FunctionAddress(&Dev_GetTransform),             // 45 GetTransform
            FunctionAddress(&Ok3),                         // 46 MultiplyTransform
            FunctionAddress(&Dev_SetViewport),             // 47 SetViewport
            FunctionAddress(&Dev_GetViewport),             // 48 GetViewport
            FunctionAddress(&Ok2),                         // 49 SetMaterial
            FunctionAddress(&Dev_GetMaterial),             // 50 GetMaterial
            FunctionAddress(&Ok3),                         // 51 SetLight
            FunctionAddress(&Dev_GetLight),                // 52 GetLight
            FunctionAddress(&Ok3),                         // 53 LightEnable
            FunctionAddress(&Dev_GetLightEnable),          // 54 GetLightEnable
            FunctionAddress(&Ok3),                         // 55 SetClipPlane
            FunctionAddress(&Dev_GetClipPlane),            // 56 GetClipPlane
            FunctionAddress(&Dev_SetRenderState),          // 57 SetRenderState
            FunctionAddress(&Dev_GetRenderState),          // 58 GetRenderState
            FunctionAddress(&Dev_CreateStateBlock),        // 59 CreateStateBlock
            FunctionAddress(&Ok1),                         // 60 BeginStateBlock
            FunctionAddress(&Dev_EndStateBlock),           // 61 EndStateBlock
            FunctionAddress(&Ok2),                         // 62 SetClipStatus
            FunctionAddress(&Dev_GetClipStatus),           // 63 GetClipStatus
            FunctionAddress(&Dev_GetTexture),               // 64 GetTexture
            FunctionAddress(&Dev_SetTexture),              // 65 SetTexture
            FunctionAddress(&Dev_GetTextureStageState),    // 66 GetTextureStageState
            FunctionAddress(&Dev_SetTextureStageState),    // 67 SetTextureStageState
            FunctionAddress(&Dev_GetSamplerState),         // 68 GetSamplerState
            FunctionAddress(&Dev_SetSamplerState),         // 69 SetSamplerState
            FunctionAddress(&Dev_ValidateDevice),          // 70 ValidateDevice
            FunctionAddress(&Ok3),                         // 71 SetPaletteEntries
            FunctionAddress(&Ok3),                         // 72 GetPaletteEntries
            FunctionAddress(&Ok2),                         // 73 SetCurrentTexturePalette
            FunctionAddress(&Dev_GetCurrentTexturePalette), // 74 GetCurrentTexturePalette
            FunctionAddress(&Dev_SetScissorRect),          // 75 SetScissorRect
            FunctionAddress(&Dev_GetScissorRect),          // 76 GetScissorRect
            FunctionAddress(&Ok2),                         // 77 SetSoftwareVertexProcessing
            FunctionAddress(&Bool0_1),                     // 78 GetSoftwareVertexProcessing
            FunctionAddress(&Ok2),                         // 79 SetNPatchMode
            FunctionAddress(&Float0_1),                    // 80 GetNPatchMode
            FunctionAddress(&Dev_DrawPrimitive),           // 81 DrawPrimitive
            FunctionAddress(&Dev_DrawIndexedPrimitive),    // 82 DrawIndexedPrimitive
            FunctionAddress(&Dev_DrawPrimitiveUP),         // 83 DrawPrimitiveUP
            FunctionAddress(&Dev_DrawIndexedPrimitiveUP),  // 84 DrawIndexedPrimitiveUP
            FunctionAddress(&Ok7),                         // 85 ProcessVertices
            FunctionAddress(&Dev_CreateVertexDeclaration),  // 86 CreateVertexDeclaration
            FunctionAddress(&Ok2),                         // 87 SetVertexDeclaration
            FunctionAddress(&Dev_GetVertexDeclaration),    // 88 GetVertexDeclaration
            FunctionAddress(&Dev_SetFVF),                  // 89 SetFVF
            FunctionAddress(&Dev_GetFVF),                  // 90 GetFVF
            FunctionAddress(&Dev_CreateVertexShader),      // 91 CreateVertexShader
            FunctionAddress(&Ok2),                         // 92 SetVertexShader
            FunctionAddress(&Dev_GetVertexShader),         // 93 GetVertexShader
            FunctionAddress(&Ok4),                         // 94 SetVertexShaderConstantF
            FunctionAddress(&Ok4),                         // 95 GetVertexShaderConstantF
            FunctionAddress(&Ok4),                         // 96 SetVertexShaderConstantI
            FunctionAddress(&Ok4),                         // 97 GetVertexShaderConstantI
            FunctionAddress(&Ok4),                         // 98 SetVertexShaderConstantB
            FunctionAddress(&Ok4),                         // 99 GetVertexShaderConstantB
            FunctionAddress(&Dev_SetStreamSource),         // 100 SetStreamSource
            FunctionAddress(&Dev_GetStreamSource),         // 101 GetStreamSource
            FunctionAddress(&Ok3),                         // 102 SetStreamSourceFreq
            FunctionAddress(&Dev_GetStreamSourceFreq),     // 103 GetStreamSourceFreq
            FunctionAddress(&Dev_SetIndices),              // 104 SetIndices
            FunctionAddress(&Dev_GetIndices),              // 105 GetIndices
            FunctionAddress(&Dev_CreatePixelShader),       // 106 CreatePixelShader
            FunctionAddress(&Ok2),                         // 107 SetPixelShader
            FunctionAddress(&Dev_GetPixelShader),          // 108 GetPixelShader
            FunctionAddress(&Ok4),                         // 109 SetPixelShaderConstantF
            FunctionAddress(&Ok4),                         // 110 GetPixelShaderConstantF
            FunctionAddress(&Ok4),                         // 111 SetPixelShaderConstantI
            FunctionAddress(&Ok4),                         // 112 GetPixelShaderConstantI
            FunctionAddress(&Ok4),                         // 113 SetPixelShaderConstantB
            FunctionAddress(&Ok4),                         // 114 GetPixelShaderConstantB
            FunctionAddress(&Ok4),                         // 115 DrawRectPatch
            FunctionAddress(&Ok4),                         // 116 DrawTriPatch
            FunctionAddress(&Ok2),                         // 117 DeletePatch
            FunctionAddress(&Dev_CreateQuery),             // 118 CreateQuery
        };
        static_assert(sizeof(vtable) / sizeof(vtable[0]) == 119,
                      "IDirect3DDevice9 vtable size");
        return vtable;
    }

    const void* Direct3D9Vtable()
    {
        static void* const vtable[] = {
            FunctionAddress(&Com_QueryInterface),          // 0 QueryInterface
            FunctionAddress(&Com_AddRef),                  // 1 AddRef
            FunctionAddress(&Com_Release),                 // 2 Release
            FunctionAddress(&Ok2),                         // 3 RegisterSoftwareDevice
            FunctionAddress(&D3D9_GetAdapterCount),        // 4 GetAdapterCount
            FunctionAddress(&D3D9_GetAdapterIdentifier),   // 5 GetAdapterIdentifier
            FunctionAddress(&D3D9_GetAdapterModeCount),    // 6 GetAdapterModeCount
            FunctionAddress(&D3D9_EnumAdapterModes),       // 7 EnumAdapterModes
            FunctionAddress(&D3D9_GetAdapterDisplayMode),  // 8 GetAdapterDisplayMode
            FunctionAddress(&Ok6),                         // 9 CheckDeviceType
            FunctionAddress(&Ok7),                         // 10 CheckDeviceFormat
            FunctionAddress(&D3D9_CheckDeviceMultiSampleType), // 11 CheckDeviceMultiSampleType
            FunctionAddress(&Ok6),                         // 12 CheckDepthStencilMatch
            FunctionAddress(&Ok5),                         // 13 CheckDeviceFormatConversion
            FunctionAddress(&D3D9_GetDeviceCaps),          // 14 GetDeviceCaps
            FunctionAddress(&D3D9_GetAdapterMonitor),      // 15 GetAdapterMonitor
            FunctionAddress(&D3D9_CreateDevice),           // 16 CreateDevice
        };
        static_assert(sizeof(vtable) / sizeof(vtable[0]) == 17,
                      "IDirect3D9 vtable size");
        return vtable;
    }

    // HRESULT WINAPI Direct3DCreate9(UINT SDKVersion).
    int32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_Direct3DCreate9(uint32_t sdkVersion)
    {
        Direct3D9* const object = new Direct3D9();
        object->base.vtable = const_cast<void*>(Direct3D9Vtable());
        object->base.refCount = 1;
        object->base.iid = kIidDirect3D9;
        std::fprintf(stderr,
                     "d3d9: Direct3DCreate9(0x%08X) -> %p\n",
                     sdkVersion, static_cast<void*>(object));
        std::fflush(stderr);
        return reinterpret_cast<int32_t>(object);
    }
}

void AddD3d9Shims(std::vector<Win32Shim>& shims)
{
    shims.push_back({ "d3d9.dll", "Direct3DCreate9",
                       FunctionAddress(&Shim_Direct3DCreate9), 0 });
}
