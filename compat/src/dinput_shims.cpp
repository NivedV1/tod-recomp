#include "com_shims.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace
{
    constexpr int32_t S_OK = 0;
    constexpr int32_t E_NOINTERFACE = static_cast<int32_t>(0x80004002u);
    constexpr int32_t E_NOTIMPL = static_cast<int32_t>(0x80004001u);
    constexpr int32_t E_POINTER = static_cast<int32_t>(0x80004003u);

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

    // IID_IUnknown: {00000000-0000-0000-C000-000000000046}.
    const uint8_t kIidUnknown[16] = {
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46,
    };

    // IID_IDirectInput8A: {BF798030-483A-4DA2-AA99-5D64ED369700}.
    const uint8_t kIidDirectInput8A[16] = {
        0x30, 0x80, 0x79, 0xBF, 0x3A, 0x48, 0xA2, 0x4D,
        0xAA, 0x99, 0x5D, 0x64, 0xED, 0x36, 0x97, 0x00,
    };

    // IID_IDirectInputDevice8A: {54D41080-DC15-4833-A41B-748F73A38179}.
    const uint8_t kIidDirectInputDevice8A[16] = {
        0x80, 0x10, 0xD4, 0x54, 0x15, 0xDC, 0x33, 0x48,
        0xA4, 0x1B, 0x74, 0x8F, 0x73, 0xA3, 0x81, 0x79,
    };

    bool GuidEquals(const void* a, const uint8_t* b)
    {
        return a && std::memcmp(a, b, 16) == 0;
    }

    // --- IDirectInput8A ----------------------------------------------------
    struct DirectInput8
    {
        void* vtable;
        uint32_t refCount;
    };

    // --- IDirectInputDevice8A ----------------------------------------------
    struct DirectInputDevice8
    {
        void* vtable;
        uint32_t refCount;
        uint32_t acquired;
        uint32_t dataFormat;
        uint32_t cooperativeHwnd;
        uint32_t cooperativeFlags;
        uint32_t bufferSize;
    };

    int32_t StubNotImplemented(const char* name)
    {
        std::fprintf(stderr, "unimplemented DirectInput method: %s\n", name);
        std::fflush(stderr);
        return E_NOTIMPL;
    }

    void AttachVtable(DirectInputDevice8* device);

    // ----- IDirectInput8A methods ------------------------------------------
    int32_t __attribute__((stdcall, force_align_arg_pointer)) DI8_QueryInterface(
        DirectInput8* self, const void* riid, void** out)
    {
        if (!out)
            return E_POINTER;
        if (GuidEquals(riid, kIidUnknown) || GuidEquals(riid, kIidDirectInput8A))
        {
            *out = self;
            ++self->refCount;
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }

    uint32_t __attribute__((stdcall, force_align_arg_pointer)) DI8_AddRef(DirectInput8* self)
    {
        return ++self->refCount;
    }

    uint32_t __attribute__((stdcall, force_align_arg_pointer)) DI8_Release(DirectInput8* self)
    {
        if (--self->refCount == 0)
        {
            delete self;
            return 0;
        }
        return self->refCount;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DI8_CreateDevice(
        DirectInput8*, const void* guid, void** out, uint32_t)
    {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        if (!guid)
            return static_cast<int32_t>(0x80070057u); // E_INVALIDARG

        DirectInputDevice8* const device = new DirectInputDevice8();
        std::memset(device, 0, sizeof(*device));
        AttachVtable(device);
        device->refCount = 1;
        *out = device;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DI8_EnumDevices(
        DirectInput8*, uint32_t, uint32_t, uint32_t, uint32_t)
    {
        // No devices are enumerated; the engine creates GUID_SysMouse directly.
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DI8_GetDeviceStatus(DirectInput8*, const void*)
    {
        return static_cast<int32_t>(0x8007001Eu); // DIERR_INPUTLOST
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DI8_RunControlPanel(
        DirectInput8*, uint32_t, uint32_t)
    {
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DI8_Initialize(
        DirectInput8*, uint32_t, uint32_t)
    {
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DI8_FindDevice(
        DirectInput8*, const void*, const char*, void*)
    {
        return E_NOTIMPL;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DI8_EnumDevicesBySemantics(
        DirectInput8*, const char*, uint32_t, uint32_t, uint32_t, uint32_t)
    {
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DI8_ConfigureDevices(
        DirectInput8*, uint32_t, uint32_t, uint32_t, uint32_t)
    {
        return S_OK;
    }

    struct IDirectInput8AVtable
    {
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *QueryInterface)(DirectInput8*, const void*, void**);
        uint32_t (__attribute__((stdcall, force_align_arg_pointer)) *AddRef)(DirectInput8*);
        uint32_t (__attribute__((stdcall, force_align_arg_pointer)) *Release)(DirectInput8*);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *CreateDevice)(DirectInput8*, const void*, void**, uint32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *EnumDevices)(DirectInput8*, uint32_t, uint32_t, uint32_t, uint32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *GetDeviceStatus)(DirectInput8*, const void*);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *RunControlPanel)(DirectInput8*, uint32_t, uint32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *Initialize)(DirectInput8*, uint32_t, uint32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *FindDevice)(DirectInput8*, const void*, const char*, void*);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *EnumDevicesBySemantics)(DirectInput8*, const char*, uint32_t, uint32_t, uint32_t, uint32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *ConfigureDevices)(DirectInput8*, uint32_t, uint32_t, uint32_t, uint32_t);
    };

    const IDirectInput8AVtable g_DirectInput8AVtable = {
        &DI8_QueryInterface,
        &DI8_AddRef,
        &DI8_Release,
        &DI8_CreateDevice,
        &DI8_EnumDevices,
        &DI8_GetDeviceStatus,
        &DI8_RunControlPanel,
        &DI8_Initialize,
        &DI8_FindDevice,
        &DI8_EnumDevicesBySemantics,
        &DI8_ConfigureDevices,
    };

    // ----- IDirectInputDevice8A methods ------------------------------------
    int32_t __attribute__((stdcall, force_align_arg_pointer)) DID8_QueryInterface(
        DirectInputDevice8* self, const void* riid, void** out)
    {
        if (!out)
            return E_POINTER;
        if (GuidEquals(riid, kIidUnknown) || GuidEquals(riid, kIidDirectInputDevice8A))
        {
            *out = self;
            ++self->refCount;
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }

    uint32_t __attribute__((stdcall, force_align_arg_pointer)) DID8_AddRef(DirectInputDevice8* self)
    {
        return ++self->refCount;
    }

    uint32_t __attribute__((stdcall, force_align_arg_pointer)) DID8_Release(DirectInputDevice8* self)
    {
        if (--self->refCount == 0)
        {
            delete self;
            return 0;
        }
        return self->refCount;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DID8_GetCapabilities(
        DirectInputDevice8*, void* caps)
    {
        if (!caps)
            return E_POINTER;
        // DIDEVCAPS: dwSize, dwFlags, dwDevType, dwAxes, dwButtons, dwPOVs,
        // then the newer fields. Fill a mouse-like device.
        uint32_t* const words = reinterpret_cast<uint32_t*>(caps);
        const uint32_t size = words[0];
        if (size < 24)
            return static_cast<int32_t>(0x80070057u); // E_INVALIDARG
        words[1] = 0x00000001u | 0x00000002u; // DIDC_ATTACHED | DIDC_POLLEDDEVICE
        words[2] = 0x00000112u; // DI8DEVTYPE_MOUSE | DI8DEVTYPEMOUSE_UNKNOWN
        words[3] = 3;           // axes: X, Y, Z
        words[4] = 4;           // buttons
        words[5] = 0;           // POVs
        for (uint32_t i = 6; i * 4 < size; ++i)
            words[i] = 0;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DID8_EnumObjects(
        DirectInputDevice8*, uint32_t, uint32_t, uint32_t)
    {
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DID8_GetProperty(
        DirectInputDevice8*, const void* guid, void* header)
    {
        if (!header)
            return E_POINTER;
        // DIPROPHEADER: dwSize, dwHeaderSize, dwObj, dwHow, then data.
        uint32_t* const words = reinterpret_cast<uint32_t*>(header);
        const uint32_t headerSize = words[1];
        const uint32_t size = words[0];
        if (headerSize >= 16u && size > headerSize)
            std::memset(reinterpret_cast<uint8_t*>(header) + headerSize, 0,
                        size - headerSize);
        (void)guid;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DID8_SetProperty(
        DirectInputDevice8* self, const void* guid, const void* header)
    {
        if (!header)
            return E_POINTER;
        const uint32_t* const words = reinterpret_cast<const uint32_t*>(header);
        // DIPROP_BUFFERSIZE == MAKEDIPROP(1).
        if (guid && reinterpret_cast<uintptr_t>(guid) == 1 &&
            words[0] >= 20 && words[1] >= 16)
            self->bufferSize = words[4];
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DID8_Acquire(DirectInputDevice8* self)
    {
        self->acquired = 1;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DID8_Unacquire(DirectInputDevice8* self)
    {
        self->acquired = 0;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DID8_GetDeviceState(
        DirectInputDevice8*, uint32_t size, void* data)
    {
        if (!data)
            return E_POINTER;
        if (!size)
            return static_cast<int32_t>(0x80070057u); // E_INVALIDARG
        // No input is fed in yet: report all buttons released and zero axes.
        std::memset(data, 0, size);
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DID8_GetDeviceData(
        DirectInputDevice8*, uint32_t, void*, uint32_t* count, uint32_t)
    {
        if (count)
            *count = 0;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DID8_SetDataFormat(
        DirectInputDevice8* self, uint32_t format)
    {
        self->dataFormat = format;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DID8_SetEventNotification(
        DirectInputDevice8*, uint32_t)
    {
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DID8_SetCooperativeLevel(
        DirectInputDevice8* self, uint32_t hwnd, uint32_t flags)
    {
        self->cooperativeHwnd = hwnd;
        self->cooperativeFlags = flags;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DID8_GetObjectInfo(
        DirectInputDevice8*, uint32_t, uint32_t, uint32_t)
    {
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DID8_GetDeviceInfo(
        DirectInputDevice8*, void* info)
    {
        if (!info)
            return E_POINTER;
        // DIDEVICEINSTANCEA: dwSize, guidInstance, guidProduct, dwDevType,
        // tszInstanceName[260], tszProductName[260].
        uint8_t* const bytes = static_cast<uint8_t*>(info);
        uint32_t size = 0;
        std::memcpy(&size, bytes, sizeof(size));
        if (size < 16)
            return static_cast<int32_t>(0x80070057u);
        std::memset(bytes + 4, 0, size - 4);
        const uint32_t devType = 0x00000112u; // DI8DEVTYPE_MOUSE
        std::memcpy(bytes + 36, &devType, sizeof(devType));
        std::strcpy(reinterpret_cast<char*>(bytes + 40), "System Mouse");
        std::strcpy(reinterpret_cast<char*>(bytes + 300), "System Mouse");
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DID8_RunControlPanel(
        DirectInputDevice8*, uint32_t, uint32_t)
    {
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DID8_Initialize(
        DirectInputDevice8*, uint32_t, uint32_t, const void*)
    {
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DID8_CreateEffect(
        DirectInputDevice8*, const void*, uint32_t, uint32_t, uint32_t)
    {
        return StubNotImplemented("IDirectInputDevice8A::CreateEffect");
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DID8_EnumEffects(
        DirectInputDevice8*, uint32_t, uint32_t, uint32_t)
    {
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DID8_GetEffectInfo(
        DirectInputDevice8*, uint32_t, const void*)
    {
        return E_NOTIMPL;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DID8_GetForceFeedbackState(
        DirectInputDevice8*, uint32_t* out)
    {
        if (out)
            *out = 0;
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DID8_SendForceFeedbackCommand(
        DirectInputDevice8*, uint32_t)
    {
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DID8_EnumCreatedEffectObjects(
        DirectInputDevice8*, uint32_t, uint32_t, uint32_t)
    {
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DID8_Escape(DirectInputDevice8*, uint32_t)
    {
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DID8_Poll(DirectInputDevice8*)
    {
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DID8_SendDeviceData(
        DirectInputDevice8*, uint32_t, uint32_t, uint32_t, uint32_t)
    {
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DID8_EnumEffectsInFile(
        DirectInputDevice8*, uint32_t, uint32_t, uint32_t, uint32_t)
    {
        return S_OK;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DID8_WriteEffectToFile(
        DirectInputDevice8*, uint32_t, uint32_t, uint32_t, uint32_t)
    {
        return E_NOTIMPL;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DID8_BuildActionMap(
        DirectInputDevice8*, uint32_t, uint32_t, uint32_t)
    {
        return E_NOTIMPL;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DID8_SetActionMap(
        DirectInputDevice8*, uint32_t, uint32_t, uint32_t)
    {
        return E_NOTIMPL;
    }

    int32_t __attribute__((stdcall, force_align_arg_pointer)) DID8_GetImageInfo(
        DirectInputDevice8*, uint32_t)
    {
        return E_NOTIMPL;
    }

    struct IDirectInputDevice8AVtable
    {
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *QueryInterface)(DirectInputDevice8*, const void*, void**);
        uint32_t (__attribute__((stdcall, force_align_arg_pointer)) *AddRef)(DirectInputDevice8*);
        uint32_t (__attribute__((stdcall, force_align_arg_pointer)) *Release)(DirectInputDevice8*);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *GetCapabilities)(DirectInputDevice8*, void*);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *EnumObjects)(DirectInputDevice8*, uint32_t, uint32_t, uint32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *GetProperty)(DirectInputDevice8*, const void*, void*);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *SetProperty)(DirectInputDevice8*, const void*, const void*);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *Acquire)(DirectInputDevice8*);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *Unacquire)(DirectInputDevice8*);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *GetDeviceState)(DirectInputDevice8*, uint32_t, void*);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *GetDeviceData)(DirectInputDevice8*, uint32_t, void*, uint32_t*, uint32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *SetDataFormat)(DirectInputDevice8*, uint32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *SetEventNotification)(DirectInputDevice8*, uint32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *SetCooperativeLevel)(DirectInputDevice8*, uint32_t, uint32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *GetObjectInfo)(DirectInputDevice8*, uint32_t, uint32_t, uint32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *GetDeviceInfo)(DirectInputDevice8*, void*);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *RunControlPanel)(DirectInputDevice8*, uint32_t, uint32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *Initialize)(DirectInputDevice8*, uint32_t, uint32_t, const void*);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *CreateEffect)(DirectInputDevice8*, const void*, uint32_t, uint32_t, uint32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *EnumEffects)(DirectInputDevice8*, uint32_t, uint32_t, uint32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *GetEffectInfo)(DirectInputDevice8*, uint32_t, const void*);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *GetForceFeedbackState)(DirectInputDevice8*, uint32_t*);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *SendForceFeedbackCommand)(DirectInputDevice8*, uint32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *EnumCreatedEffectObjects)(DirectInputDevice8*, uint32_t, uint32_t, uint32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *Escape)(DirectInputDevice8*, uint32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *Poll)(DirectInputDevice8*);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *SendDeviceData)(DirectInputDevice8*, uint32_t, uint32_t, uint32_t, uint32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *EnumEffectsInFile)(DirectInputDevice8*, uint32_t, uint32_t, uint32_t, uint32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *WriteEffectToFile)(DirectInputDevice8*, uint32_t, uint32_t, uint32_t, uint32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *BuildActionMap)(DirectInputDevice8*, uint32_t, uint32_t, uint32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *SetActionMap)(DirectInputDevice8*, uint32_t, uint32_t, uint32_t);
        int32_t (__attribute__((stdcall, force_align_arg_pointer)) *GetImageInfo)(DirectInputDevice8*, uint32_t);
    };

    const IDirectInputDevice8AVtable g_DirectInputDevice8AVtable = {
        &DID8_QueryInterface,
        &DID8_AddRef,
        &DID8_Release,
        &DID8_GetCapabilities,
        &DID8_EnumObjects,
        &DID8_GetProperty,
        &DID8_SetProperty,
        &DID8_Acquire,
        &DID8_Unacquire,
        &DID8_GetDeviceState,
        &DID8_GetDeviceData,
        &DID8_SetDataFormat,
        &DID8_SetEventNotification,
        &DID8_SetCooperativeLevel,
        &DID8_GetObjectInfo,
        &DID8_GetDeviceInfo,
        &DID8_RunControlPanel,
        &DID8_Initialize,
        &DID8_CreateEffect,
        &DID8_EnumEffects,
        &DID8_GetEffectInfo,
        &DID8_GetForceFeedbackState,
        &DID8_SendForceFeedbackCommand,
        &DID8_EnumCreatedEffectObjects,
        &DID8_Escape,
        &DID8_Poll,
        &DID8_SendDeviceData,
        &DID8_EnumEffectsInFile,
        &DID8_WriteEffectToFile,
        &DID8_BuildActionMap,
        &DID8_SetActionMap,
        &DID8_GetImageInfo,
    };

    // The vtable pointers are shared by every instance of each interface.
    void AttachVtable(DirectInputDevice8* const device)
    {
        device->vtable = const_cast<IDirectInputDevice8AVtable*>(
            &g_DirectInputDevice8AVtable);
    }

    // HRESULT WINAPI DirectInput8Create(HINSTANCE hinst, DWORD dwVersion,
    //   REFIID riidltf, LPVOID *ppvOut, LPUNKNOWN punkOuter).
    int32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_DirectInput8Create(
        const uint32_t, const uint32_t, const void* riid,
        void** out, const uint32_t)
    {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        if (riid && !GuidEquals(riid, kIidDirectInput8A) &&
            !GuidEquals(riid, kIidUnknown))
            return E_NOINTERFACE;

        DirectInput8* const object = new DirectInput8();
        object->vtable = const_cast<IDirectInput8AVtable*>(&g_DirectInput8AVtable);
        object->refCount = 1;
        *out = object;
        std::fprintf(stderr, "dinput: DirectInput8Create -> %p\n", static_cast<void*>(object));
        std::fflush(stderr);
        return S_OK;
    }
}

void AddDirectInputShims(std::vector<Win32Shim>& shims)
{
    shims.push_back({ "DINPUT8.dll", "DirectInput8Create",
                       FunctionAddress(&Shim_DirectInput8Create) });
}
