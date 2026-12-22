#include "com_shims.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

// Minimal software stand-in for Direct3D 9.  The compatibility layer does not
// render anything yet: the objects only need to exist with the right COM
// vtable layouts, the right memory sizes and coherent enough return values
// for the original engine to finish its startup and enter its main loop.

namespace
{
    constexpr int32_t S_OK = 0;
    constexpr int32_t E_NOINTERFACE = static_cast<int32_t>(0x80004002u);
    constexpr int32_t E_NOTIMPL = static_cast<int32_t>(0x80004001u);
    constexpr int32_t E_POINTER = static_cast<int32_t>(0x80004003u);
    constexpr int32_t D3DERR_INVALIDCALL = static_cast<int32_t>(0x8876086Cu);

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

    constexpr uint32_t kFormatX8R8G8B8 = 22;
    constexpr uint32_t kFormatA8R8G8B8 = 21;
    constexpr uint32_t kFormatDxt1 = 0x31545844u; // MAKEFOURCC('D','X','T','1')
    constexpr uint32_t kFormatDxt3 = 0x33545844u;
    constexpr uint32_t kFormatDxt5 = 0x35545844u;

    uint32_t BytesPerPixel(const uint32_t format)
    {
        if (format == kFormatDxt1)
            return 0; // handled as 8 bytes per 4x4 block
        if (format == kFormatDxt3 || format == kFormatDxt5)
            return 0;
        return 4;
    }

    uint32_t TexturePitch(const uint32_t width, const uint32_t format)
    {
        if (format == kFormatDxt1 || format == kFormatDxt3 || format == kFormatDxt5)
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

    int32_t __attribute__((stdcall)) Com_QueryInterface(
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

    uint32_t __attribute__((stdcall)) Com_AddRef(void* object)
    {
        return ++static_cast<ComObject*>(object)->refCount;
    }

    uint32_t __attribute__((stdcall)) Com_Release(void* object)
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
    int32_t __attribute__((stdcall)) Ok1(void*) { return S_OK; }
    int32_t __attribute__((stdcall)) Ok2(void*, uint32_t) { return S_OK; }
    int32_t __attribute__((stdcall)) Ok3(void*, uint32_t, uint32_t) { return S_OK; }
    int32_t __attribute__((stdcall)) Ok4(void*, uint32_t, uint32_t, uint32_t) { return S_OK; }
    int32_t __attribute__((stdcall)) Ok5(void*, uint32_t, uint32_t, uint32_t, uint32_t) { return S_OK; }
    int32_t __attribute__((stdcall)) Ok6(void*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) { return S_OK; }
    int32_t __attribute__((stdcall)) Ok7(void*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) { return S_OK; }
    int32_t __attribute__((stdcall)) Ok9(void*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) { return S_OK; }

    void __attribute__((stdcall)) Void1(void*) {}
    void __attribute__((stdcall)) Void3(void*, uint32_t, uint32_t) {}
    void __attribute__((stdcall)) Void4(void*, uint32_t, uint32_t, uint32_t) {}

    uint32_t __attribute__((stdcall)) Uint1(void*) { return 1; }
    int32_t __attribute__((stdcall)) Bool0_1(void*) { return 0; }
    int32_t __attribute__((stdcall)) Bool0_2(void*, uint32_t) { return 0; }
    float __attribute__((stdcall)) Float0_1(void*) { return 0.0f; }

    int32_t __attribute__((stdcall)) NotImplemented8(void*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) { return E_NOTIMPL; }
    int32_t __attribute__((stdcall)) NotImplemented10(void*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) { return E_NOTIMPL; }

    // ----- Forward declarations --------------------------------------------
    struct Direct3D9;
    struct Direct3DDevice9;
    struct Surface9;
    struct Texture9;

    const void* SurfaceVtable();
    const void* TextureVtable();
    const void* DeviceVtable();
    Surface9* CreateSurface(Direct3DDevice9* device, uint32_t width,
                              uint32_t height, uint32_t format,
                              uint32_t usage);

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

    void EnsureSurfacePixels(Surface9* surface)
    {
        const size_t pitch = TexturePitch(surface->width, surface->format);
        const size_t needed = pitch * surface->height;
        if (surface->pixels.size() < needed)
            surface->pixels.resize(needed, 0);
    }

    void EnsureTexturePixels(Texture9* texture)
    {
        const size_t pitch = TexturePitch(texture->width, texture->format);
        const size_t needed = pitch * texture->height;
        if (texture->pixels.size() < needed)
            texture->pixels.resize(needed, 0);
    }

    // ----- Surface/Texture/Query/VertexDeclaration vtables ------------------
    int32_t __attribute__((stdcall)) Surface_GetDevice(Surface9* self, void** out)
    {
        if (!out)
            return E_POINTER;
        *out = self->device;
        if (self->device)
            ++self->device->base.refCount;
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Surface_GetContainer(
        Surface9*, const void*, void** out)
    {
        if (out)
            *out = nullptr;
        return E_NOINTERFACE;
    }

    int32_t __attribute__((stdcall)) Surface_GetDesc(Surface9* self, D3DSurfaceDesc* desc)
    {
        if (!desc)
            return E_POINTER;
        FillSurfaceDesc(self, desc);
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Surface_LockRect(
        Surface9* self, D3DLockedRect* locked, const void*, uint32_t)
    {
        if (!locked)
            return E_POINTER;
        EnsureSurfacePixels(self);
        locked->pitch = static_cast<int32_t>(
            TexturePitch(self->width, self->format));
        locked->bits = self->pixels.empty() ? nullptr : self->pixels.data();
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Surface_GetDC(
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
            FunctionAddress(&Ok1),                     // 14 UnlockRect
            FunctionAddress(&Surface_GetDC),            // 15 GetDC
            FunctionAddress(&Ok2),                     // 16 ReleaseDC
        };
        return vtable;
    }

    int32_t __attribute__((stdcall)) Texture_GetDevice(Texture9* self, void** out)
    {
        if (!out)
            return E_POINTER;
        *out = self->device;
        if (self->device)
            ++self->device->base.refCount;
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Texture_GetLevelDesc(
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

    int32_t __attribute__((stdcall)) Texture_GetSurfaceLevel(
        Texture9* self, uint32_t, Surface9** out)
    {
        if (!out)
            return E_POINTER;
        if (!self->level0Surface)
            self->level0Surface = CreateSurface(
                self->device, self->width, self->height, self->format, 0);
        ++self->level0Surface->base.refCount;
        *out = self->level0Surface;
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Texture_LockRect(
        Texture9* self, uint32_t level, D3DLockedRect* locked,
        const void*, uint32_t)
    {
        if (!locked)
            return E_POINTER;
        EnsureTexturePixels(self);
        const uint32_t shift = std::min(level, 31u);
        const uint32_t levelWidth = std::max(1u, self->width >> shift);
        locked->pitch = static_cast<int32_t>(
            TexturePitch(levelWidth, self->format));
        locked->bits = self->pixels.empty() ? nullptr : self->pixels.data();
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
            FunctionAddress(&Ok2),                     // 20 UnlockRect
            FunctionAddress(&Ok2),                     // 21 AddDirtyRect
        };
        return vtable;
    }

    int32_t __attribute__((stdcall)) Query_GetDevice(Query9* self, void** out)
    {
        if (!out)
            return E_POINTER;
        *out = self->device;
        if (self->device)
            ++self->device->base.refCount;
        return S_OK;
    }

    uint32_t __attribute__((stdcall)) Query_GetType(Query9* self)
    {
        return self->type;
    }

    uint32_t __attribute__((stdcall)) Query_GetDataSize(Query9*)
    {
        return 4;
    }

    int32_t __attribute__((stdcall)) Query_Issue(Query9*, uint32_t)
    {
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Query_GetData(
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

    int32_t __attribute__((stdcall)) Decl_GetDevice(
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
    int32_t __attribute__((stdcall)) VB_GetDevice(
        VertexBuffer9* self, void** out)
    {
        if (!out)
            return E_POINTER;
        *out = self->device;
        if (self->device)
            ++self->device->base.refCount;
        return S_OK;
    }

    int32_t __attribute__((stdcall)) VB_Lock(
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

    int32_t __attribute__((stdcall)) VB_GetDesc(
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

    int32_t __attribute__((stdcall)) IB_GetDevice(
        IndexBuffer9* self, void** out)
    {
        if (!out)
            return E_POINTER;
        *out = self->device;
        if (self->device)
            ++self->device->base.refCount;
        return S_OK;
    }

    int32_t __attribute__((stdcall)) IB_Lock(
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

    int32_t __attribute__((stdcall)) IB_GetDesc(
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

    struct ModeEntry
    {
        uint32_t width;
        uint32_t height;
    };

    const ModeEntry kModes[] = {
        { 640, 480 },
        { 800, 600 },
        { 1024, 768 },
        { 1280, 1024 },
        { 1600, 1200 },
    };
    constexpr uint32_t kModeCount =
        static_cast<uint32_t>(sizeof(kModes) / sizeof(kModes[0]));

    // ----- IDirect3D9 methods ----------------------------------------------
    uint32_t __attribute__((stdcall)) D3D9_GetAdapterCount(Direct3D9*)
    {
        return 1;
    }

    int32_t __attribute__((stdcall)) D3D9_GetAdapterIdentifier(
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

    uint32_t __attribute__((stdcall)) D3D9_GetAdapterModeCount(
        Direct3D9*, uint32_t, uint32_t format)
    {
        if (format != kFormatX8R8G8B8 && format != kFormatA8R8G8B8)
            return 0;
        return kModeCount;
    }

    int32_t __attribute__((stdcall)) D3D9_EnumAdapterModes(
        Direct3D9*, uint32_t, uint32_t format, uint32_t mode,
        D3DDisplayMode* out)
    {
        if (!out)
            return E_POINTER;
        if (format != kFormatX8R8G8B8 && format != kFormatA8R8G8B8)
            return D3DERR_INVALIDCALL;
        if (mode >= kModeCount)
            return D3DERR_INVALIDCALL;
        out->width = kModes[mode].width;
        out->height = kModes[mode].height;
        out->refreshRate = 60;
        out->format = kFormatX8R8G8B8;
        return S_OK;
    }

    int32_t __attribute__((stdcall)) D3D9_GetAdapterDisplayMode(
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

    int32_t __attribute__((stdcall)) D3D9_CheckDeviceMultiSampleType(
        Direct3D9*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t,
        uint32_t* qualityLevels)
    {
        if (qualityLevels)
            *qualityLevels = 1;
        return S_OK;
    }

    int32_t __attribute__((stdcall)) D3D9_GetDeviceCaps(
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

    uint32_t __attribute__((stdcall)) D3D9_GetAdapterMonitor(Direct3D9*, uint32_t)
    {
        return 0x00010001u;
    }

    int32_t __attribute__((stdcall)) D3D9_CreateDevice(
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
        device->backBuffer = nullptr;
        device->depthStencil = nullptr;
        device->backBuffer = CreateSurface(device, device->backWidth,
                                            device->backHeight,
                                            device->backFormat, 0);
        device->depthStencil = CreateSurface(device, device->backWidth,
                                              device->backHeight, 75, 2);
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
    int32_t __attribute__((stdcall)) Dev_GetDirect3D(
        Direct3DDevice9* self, Direct3D9** out)
    {
        if (!out)
            return E_POINTER;
        *out = self->d3d;
        if (self->d3d)
            ++self->d3d->base.refCount;
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Dev_GetDeviceCaps(
        Direct3DDevice9*, D3DCaps9* caps)
    {
        if (!caps)
            return E_POINTER;
        FillDeviceCaps(caps);
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Dev_GetDisplayMode(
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

    int32_t __attribute__((stdcall)) Dev_GetCreationParameters(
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

    int32_t __attribute__((stdcall)) Dev_Reset(
        Direct3DDevice9* self, D3DPresentParameters* params)
    {
        if (params)
        {
            if (params->backBufferWidth)
                self->backWidth = params->backBufferWidth;
            if (params->backBufferHeight)
                self->backHeight = params->backBufferHeight;
            if (params->backBufferFormat)
                self->backFormat = params->backBufferFormat;
        }
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Dev_Present(
        Direct3DDevice9*, uint32_t, uint32_t, uint32_t, uint32_t)
    {
        static uint32_t presentCount = 0;
        ++presentCount;
        if (presentCount <= 3 || (presentCount % 1000u) == 0)
        {
            std::fprintf(stderr, "d3d9: Present #%u\n", presentCount);
            std::fflush(stderr);
        }
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Dev_GetBackBuffer(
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

    int32_t __attribute__((stdcall)) Dev_GetRasterStatus(
        Direct3DDevice9*, uint32_t, uint32_t* out)
    {
        if (out)
        {
            out[0] = 0;
            out[1] = 0;
        }
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Dev_CreateTexture(
        Direct3DDevice9* self, uint32_t width, uint32_t height,
        uint32_t levels, uint32_t, uint32_t format, uint32_t,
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
        texture->levels = levels ? levels : 1;
        texture->level0Surface = nullptr;
        *out = texture;
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Dev_CreateVertexBuffer(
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

    int32_t __attribute__((stdcall)) Dev_CreateIndexBuffer(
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

    int32_t __attribute__((stdcall)) Dev_CreateRenderTarget(
        Direct3DDevice9* self, uint32_t width, uint32_t height,
        uint32_t format, uint32_t, uint32_t, uint32_t,
        Surface9** out, uint32_t*)
    {
        if (!out)
            return E_POINTER;
        *out = CreateSurface(self, width, height, format, 1);
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Dev_CreateDepthStencilSurface(
        Direct3DDevice9* self, uint32_t width, uint32_t height,
        uint32_t format, uint32_t, uint32_t, uint32_t,
        Surface9** out, uint32_t*)
    {
        if (!out)
            return E_POINTER;
        *out = CreateSurface(self, width, height, format, 2);
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Dev_CreateOffscreenPlainSurface(
        Direct3DDevice9* self, uint32_t width, uint32_t height,
        uint32_t format, uint32_t, Surface9** out, uint32_t*)
    {
        if (!out)
            return E_POINTER;
        *out = CreateSurface(self, width, height, format, 0);
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Dev_GetRenderTarget(
        Direct3DDevice9* self, uint32_t, Surface9** out)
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

    int32_t __attribute__((stdcall)) Dev_GetDepthStencilSurface(
        Direct3DDevice9* self, Surface9** out)
    {
        if (!out)
            return E_POINTER;
        if (!self->depthStencil)
            self->depthStencil = CreateSurface(self, self->backWidth,
                                                self->backHeight, 75, 2);
        ++self->depthStencil->base.refCount;
        *out = self->depthStencil;
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Dev_GetTransform(
        Direct3DDevice9*, uint32_t, void* matrix)
    {
        if (!matrix)
            return E_POINTER;
        std::memset(matrix, 0, 16 * sizeof(float));
        float* const m = static_cast<float*>(matrix);
        m[0] = 1.0f;
        m[5] = 1.0f;
        m[10] = 1.0f;
        m[15] = 1.0f;
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Dev_GetViewport(
        Direct3DDevice9* self, D3DViewport9* out)
    {
        if (!out)
            return E_POINTER;
        out->x = 0;
        out->y = 0;
        out->width = self->backWidth;
        out->height = self->backHeight;
        out->minZ = 0.0f;
        out->maxZ = 1.0f;
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Dev_GetMaterial(
        Direct3DDevice9*, void* material)
    {
        if (!material)
            return E_POINTER;
        std::memset(material, 0, 68);
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Dev_GetLight(
        Direct3DDevice9*, uint32_t, void* light)
    {
        if (!light)
            return E_POINTER;
        std::memset(light, 0, 104);
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Dev_GetLightEnable(
        Direct3DDevice9*, uint32_t, int32_t* enable)
    {
        if (enable)
            *enable = 0;
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Dev_GetClipPlane(
        Direct3DDevice9*, uint32_t, float* plane)
    {
        if (plane)
            std::memset(plane, 0, 4 * sizeof(float));
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Dev_GetRenderState(
        Direct3DDevice9*, uint32_t, uint32_t* value)
    {
        if (value)
            *value = 0;
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Dev_GetClipStatus(
        Direct3DDevice9*, void* status)
    {
        if (status)
            std::memset(status, 0, 8);
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Dev_GetTexture(
        Direct3DDevice9*, uint32_t, void** out)
    {
        if (out)
            *out = nullptr;
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Dev_GetTextureStageState(
        Direct3DDevice9*, uint32_t, uint32_t, uint32_t* value)
    {
        if (value)
            *value = 0;
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Dev_GetSamplerState(
        Direct3DDevice9*, uint32_t, uint32_t, uint32_t* value)
    {
        if (value)
            *value = 0;
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Dev_ValidateDevice(
        Direct3DDevice9*, uint32_t* passes)
    {
        if (passes)
            *passes = 1;
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Dev_GetCurrentTexturePalette(
        Direct3DDevice9*, uint32_t* palette)
    {
        if (palette)
            *palette = 0;
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Dev_GetScissorRect(
        Direct3DDevice9* self, uint32_t* rect)
    {
        if (rect)
        {
            rect[0] = 0;
            rect[1] = 0;
            rect[2] = self->backWidth;
            rect[3] = self->backHeight;
        }
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Dev_CreateVertexDeclaration(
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

    int32_t __attribute__((stdcall)) Dev_GetVertexDeclaration(
        Direct3DDevice9*, void** out)
    {
        if (out)
            *out = nullptr;
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Dev_GetFVF(
        Direct3DDevice9*, uint32_t* fvf)
    {
        if (fvf)
            *fvf = 0;
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Dev_GetStreamSource(
        Direct3DDevice9*, uint32_t, void** stream, uint32_t* offset,
        uint32_t* stride)
    {
        if (stream)
            *stream = nullptr;
        if (offset)
            *offset = 0;
        if (stride)
            *stride = 0;
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Dev_GetStreamSourceFreq(
        Direct3DDevice9*, uint32_t, uint32_t* divider)
    {
        if (divider)
            *divider = 1;
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Dev_GetIndices(
        Direct3DDevice9*, void** out)
    {
        if (out)
            *out = nullptr;
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Dev_GetVertexShader(
        Direct3DDevice9*, void** out)
    {
        if (out)
            *out = nullptr;
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Dev_GetPixelShader(
        Direct3DDevice9*, void** out)
    {
        if (out)
            *out = nullptr;
        return S_OK;
    }

    int32_t __attribute__((stdcall)) Dev_CreateQuery(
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

    int32_t __attribute__((stdcall)) Dev_CreateAdditionalSwapChain(
        Direct3DDevice9*, uint32_t, void** out)
    {
        if (out)
            *out = nullptr;
        return E_NOTIMPL;
    }

    int32_t __attribute__((stdcall)) Dev_GetSwapChain(
        Direct3DDevice9*, uint32_t, void** out)
    {
        if (out)
            *out = nullptr;
        return E_NOTIMPL;
    }

    int32_t __attribute__((stdcall)) Dev_CreateStateBlock(
        Direct3DDevice9*, uint32_t, void** out)
    {
        if (out)
            *out = nullptr;
        return E_NOTIMPL;
    }

    int32_t __attribute__((stdcall)) Dev_EndStateBlock(
        Direct3DDevice9*, void** out)
    {
        if (out)
            *out = nullptr;
        return E_NOTIMPL;
    }

    int32_t __attribute__((stdcall)) Dev_CreateVertexShader(
        Direct3DDevice9*, const void*, void** out)
    {
        if (out)
            *out = nullptr;
        return E_NOTIMPL;
    }

    int32_t __attribute__((stdcall)) Dev_CreatePixelShader(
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
            FunctionAddress(&Ok5),                         // 30 UpdateSurface
            FunctionAddress(&Ok3),                         // 31 UpdateTexture
            FunctionAddress(&Ok3),                         // 32 GetRenderTargetData
            FunctionAddress(&Ok3),                         // 33 GetFrontBufferData
            FunctionAddress(&Ok6),                         // 34 StretchRect
            FunctionAddress(&Ok4),                         // 35 ColorFill
            FunctionAddress(&Dev_CreateOffscreenPlainSurface), // 36 CreateOffscreenPlainSurface
            FunctionAddress(&Ok3),                         // 37 SetRenderTarget
            FunctionAddress(&Dev_GetRenderTarget),         // 38 GetRenderTarget
            FunctionAddress(&Ok2),                         // 39 SetDepthStencilSurface
            FunctionAddress(&Dev_GetDepthStencilSurface),  // 40 GetDepthStencilSurface
            FunctionAddress(&Ok1),                         // 41 BeginScene
            FunctionAddress(&Ok1),                         // 42 EndScene
            FunctionAddress(&Ok7),                         // 43 Clear
            FunctionAddress(&Ok3),                         // 44 SetTransform
            FunctionAddress(&Dev_GetTransform),             // 45 GetTransform
            FunctionAddress(&Ok3),                         // 46 MultiplyTransform
            FunctionAddress(&Ok2),                         // 47 SetViewport
            FunctionAddress(&Dev_GetViewport),             // 48 GetViewport
            FunctionAddress(&Ok2),                         // 49 SetMaterial
            FunctionAddress(&Dev_GetMaterial),             // 50 GetMaterial
            FunctionAddress(&Ok3),                         // 51 SetLight
            FunctionAddress(&Dev_GetLight),                // 52 GetLight
            FunctionAddress(&Ok3),                         // 53 LightEnable
            FunctionAddress(&Dev_GetLightEnable),          // 54 GetLightEnable
            FunctionAddress(&Ok3),                         // 55 SetClipPlane
            FunctionAddress(&Dev_GetClipPlane),            // 56 GetClipPlane
            FunctionAddress(&Ok3),                         // 57 SetRenderState
            FunctionAddress(&Dev_GetRenderState),          // 58 GetRenderState
            FunctionAddress(&Dev_CreateStateBlock),        // 59 CreateStateBlock
            FunctionAddress(&Ok1),                         // 60 BeginStateBlock
            FunctionAddress(&Dev_EndStateBlock),           // 61 EndStateBlock
            FunctionAddress(&Ok2),                         // 62 SetClipStatus
            FunctionAddress(&Dev_GetClipStatus),           // 63 GetClipStatus
            FunctionAddress(&Dev_GetTexture),               // 64 GetTexture
            FunctionAddress(&Ok3),                         // 65 SetTexture
            FunctionAddress(&Dev_GetTextureStageState),    // 66 GetTextureStageState
            FunctionAddress(&Ok4),                         // 67 SetTextureStageState
            FunctionAddress(&Dev_GetSamplerState),         // 68 GetSamplerState
            FunctionAddress(&Ok4),                         // 69 SetSamplerState
            FunctionAddress(&Dev_ValidateDevice),          // 70 ValidateDevice
            FunctionAddress(&Ok3),                         // 71 SetPaletteEntries
            FunctionAddress(&Ok3),                         // 72 GetPaletteEntries
            FunctionAddress(&Ok2),                         // 73 SetCurrentTexturePalette
            FunctionAddress(&Dev_GetCurrentTexturePalette), // 74 GetCurrentTexturePalette
            FunctionAddress(&Ok2),                         // 75 SetScissorRect
            FunctionAddress(&Dev_GetScissorRect),          // 76 GetScissorRect
            FunctionAddress(&Ok2),                         // 77 SetSoftwareVertexProcessing
            FunctionAddress(&Bool0_1),                     // 78 GetSoftwareVertexProcessing
            FunctionAddress(&Ok2),                         // 79 SetNPatchMode
            FunctionAddress(&Float0_1),                    // 80 GetNPatchMode
            FunctionAddress(&Ok4),                         // 81 DrawPrimitive
            FunctionAddress(&Ok7),                         // 82 DrawIndexedPrimitive
            FunctionAddress(&Ok5),                         // 83 DrawPrimitiveUP
            FunctionAddress(&Ok9),                         // 84 DrawIndexedPrimitiveUP
            FunctionAddress(&Ok7),                         // 85 ProcessVertices
            FunctionAddress(&Dev_CreateVertexDeclaration),  // 86 CreateVertexDeclaration
            FunctionAddress(&Ok2),                         // 87 SetVertexDeclaration
            FunctionAddress(&Dev_GetVertexDeclaration),    // 88 GetVertexDeclaration
            FunctionAddress(&Ok2),                         // 89 SetFVF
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
            FunctionAddress(&Ok5),                         // 100 SetStreamSource
            FunctionAddress(&Dev_GetStreamSource),         // 101 GetStreamSource
            FunctionAddress(&Ok3),                         // 102 SetStreamSourceFreq
            FunctionAddress(&Dev_GetStreamSourceFreq),     // 103 GetStreamSourceFreq
            FunctionAddress(&Ok2),                         // 104 SetIndices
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
    int32_t __attribute__((stdcall)) Shim_Direct3DCreate9(uint32_t sdkVersion)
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
