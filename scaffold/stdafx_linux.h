#pragma once

// Minimal Linux stand-in for the Win32/DirectX types pulled in by TOD1/stdafx.h.
// This is the first step of the PLATFORM_LINUX port; it is intentionally small.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <thread>
#include <strings.h>
#include <unistd.h>
#include <cctype>
#include <cstdarg>
#include <cmath>
#include <ctime>
#include <limits.h>
#include <list>
#include <xmmintrin.h>
#if defined(__i386__) || defined(__x86_64__)
#include <x86intrin.h>
#endif

using BYTE = uint8_t;
using WORD = uint16_t;
using DWORD = uint32_t;
using DWORD64 = uint64_t;
using UINT = uint32_t;
using UINT16 = uint16_t;
using UINT32 = uint32_t;
using UINT64 = uint64_t;
using INT64 = int64_t;
using WPARAM = uintptr_t;
using LPARAM = intptr_t;
using LRESULT = intptr_t;

struct tagPOINT { int32_t x; int32_t y; };
struct STICKYKEYS { DWORD cbSize; DWORD dwFlags; };
struct TOGGLEKEYS { DWORD cbSize; DWORD dwFlags; };
struct FILTERKEYS { DWORD cbSize; DWORD dwFlags; DWORD iWaitMSec; DWORD iDelayMSec; DWORD iRepeatMSec; DWORD iBounceMSec; };
using BOOL = int;
using HRESULT = long;
using LONG = int32_t;
using ULONG = uint32_t;

using HANDLE = void*;
using HWND = void*;
using HINSTANCE = void*;
using HMODULE = void*;
inline HMODULE LoadLibrary(const char*) { return nullptr; }
inline HMODULE LoadLibraryA(const char*) { return nullptr; }
inline BOOL FreeLibrary(HMODULE) { return 1; }
inline void* GetProcAddress(HMODULE, const char*) { return nullptr; }
#define MAKEINTRESOURCE(i) reinterpret_cast<char*>(static_cast<uintptr_t>(i))
#define sscanf_s sscanf
using HCURSOR = void*;
using HICON = void*;
using HDC = void*;
using LPVOID = void*;
using LPCVOID = const void*;
using LPSTR = char*;
using LPWSTR = wchar_t*;
using LPCSTR = const char*;
using LPUNKNOWN = void*;
using ATOM = uint16_t;
using LPDWORD = DWORD*;

// DirectSound types that occur in the headers of the game-facing sound
// classes. These are placeholders: no audio is produced through them. The
// working Linux audio path is Audio_Linux; these shims only let the classes
// parse so their DSound calls can be identified and replaced.
struct WAVEFORMATEX
{
    uint16_t wFormatTag;
    uint16_t nChannels;
    uint32_t nSamplesPerSec;
    uint32_t nAvgBytesPerSec;
    uint16_t nBlockAlign;
    uint16_t wBitsPerSample;
    uint16_t cbSize;
};
using LPWAVEFORMATEX = WAVEFORMATEX*;
constexpr uint16_t WAVE_FORMAT_PCM = 1;
struct IDirectSound {};
struct D3DVECTOR { float x, y, z; };
using D3DVALUE = float;
using LPLONG = long*;
#ifndef SUCCEEDED
#define SUCCEEDED(hr) ((HRESULT)(hr) >= 0)
#define FAILED(hr) ((HRESULT)(hr) < 0)
#endif
constexpr DWORD DS3D_DEFERRED = 1;
constexpr DWORD DS3DMODE_DISABLE = 2;
constexpr DWORD DSBLOCK_ENTIREBUFFER = 1;
constexpr DWORD LANG_USER_DEFAULT = 0;
// DirectSound objects are inert on Linux: the methods exist so the streaming
// code compiles, but no device is ever created.
struct IDirectSoundBuffer
{
    HRESULT SetFrequency(DWORD) { return 0; }
    HRESULT GetFrequency(DWORD*) { return 0; }
    HRESULT SetPan(LONG) { return 0; }
    HRESULT GetPan(LPLONG) { return 0; }
    HRESULT Lock(DWORD, DWORD, void**, DWORD, void*, void*, DWORD) { return 0; }
    HRESULT Unlock(void*, DWORD, void*, DWORD) { return 0; }
    HRESULT Play(DWORD, DWORD, DWORD) { return 0; }
    HRESULT Stop() { return 0; }
    HRESULT GetStatus(DWORD*) { return 0; }
    ULONG Release() { return 0; }
};
struct IDirectSound3DBuffer
{
    HRESULT GetMode(DWORD*) { return 0; }
    HRESULT SetPosition(float, float, float, DWORD) { return 0; }
    HRESULT SetVelocity(float, float, float, DWORD) { return 0; }
    HRESULT GetPosition(D3DVECTOR*) { return 0; }
    HRESULT SetMaxDistance(float, DWORD) { return 0; }
    HRESULT GetMaxDistance(D3DVALUE*) { return 0; }
    HRESULT SetMinDistance(float, DWORD) { return 0; }
    HRESULT GetMinDistance(D3DVALUE*) { return 0; }
    HRESULT GetConeOrientation(D3DVECTOR*) { return 0; }
    HRESULT SetConeOrientation(float, float, float, DWORD) { return 0; }
    ULONG Release() { return 0; }
};
using LPDIRECTSOUND = IDirectSound*;
using LPDIRECTSOUNDBUFFER = IDirectSoundBuffer*;
using LPDIRECTSOUND3DBUFFER = IDirectSound3DBuffer*;
struct DSBUFFERDESC
{
    uint32_t dwSize;
    uint32_t dwFlags;
    uint32_t dwBufferBytes;
    uint32_t dwReserved;
    LPWAVEFORMATEX lpwfxFormat;
};
enum { DSSCL_NORMAL = 1, DSSCL_PRIORITY = 2, DSSCL_EXCLUSIVE = 3, DSSCL_WRITEPRIMARY = 4 };
constexpr DWORD INFINITE = 0xFFFFFFFFu;

// The initializer only brackets setup with COM apartment calls; the Linux
// backend does not use COM.
inline HRESULT CoInitialize(LPUNKNOWN) { return 0; }
inline void CoUninitialize() {}

// Win32 semaphore calls used by SoundFile. The Linux port does not emulate
// these objects yet; the no-op shims keep the streaming code compilable.
inline DWORD WaitForSingleObject(HANDLE, DWORD) { return 0; }
inline BOOL ReleaseSemaphore(HANDLE, LONG, LONG*) { return 1; }
constexpr DWORD EVENT_MODIFY_STATE = 0x0002;
inline DWORD GetCurrentProcessId() { return static_cast<DWORD>(::getpid()); }
inline HANDLE OpenEvent(DWORD, BOOL, LPCSTR) { return nullptr; }
inline void CloseHandle(HANDLE) {}
inline HANDLE CreateEvent(void*, BOOL, BOOL, LPCSTR) { return nullptr; }
inline BOOL SetEvent(HANDLE) { return 1; }
inline BOOL ResetEvent(HANDLE) { return 1; }
inline DWORD GetExitCodeThread(HANDLE, DWORD* code) { if (code) *code = 0; return 1; }
constexpr DWORD STILL_ACTIVE = 259;
inline void Sleep(DWORD ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

// Win32's OutputDebugString is used by the engine logging code. Forward it to
// the engine's own debug() logger on Linux; debug() is declared later in
// stdafx.h, so repeat the declaration here.
void debug(char* message, ...);
inline void OutputDebugString(const char* text) { debug(const_cast<char*>(text)); }

// MSVC CRT helpers used by the decompiled sources.
inline int _stricmp(const char* lhs, const char* rhs) { return strcasecmp(lhs, rhs); }
#define strtok_s strtok_r

inline int strncpy_s(char* destination, std::size_t destinationSize,
                     const char* source, std::size_t count)
{
    if (!destination || !destinationSize)
        return 22;
    if (!source)
    {
        destination[0] = '\0';
        return 22;
    }
    const std::size_t limit = (count == static_cast<std::size_t>(-1) ||
                               count > destinationSize - 1)
                                  ? destinationSize - 1
                                  : count;
    std::size_t length = 0;
    while (length < limit && source[length])
        ++length;
    std::memcpy(destination, source, length);
    destination[length] = '\0';
    return 0;
}

template <std::size_t N>
inline int strncpy_s(char (&destination)[N], const char* source,
                     std::size_t count)
{
    return strncpy_s(destination, N, source, count);
}

struct IID { uint32_t Data1; uint16_t Data2, Data3; uint8_t Data4[8]; };
using GUID = IID;

// DirectInput types occurring in game-facing input headers. These are
// placeholders so the classes parse; the working input layer is SDL2.
struct IDirectInputEffect {};
struct DIDEVICEINSTANCE {};
using LPCDIDEVICEINSTANCE = const DIDEVICEINSTANCE*;
using LPDIENUMDEVICESCALLBACK = BOOL (*)(LPCDIDEVICEINSTANCE, LPVOID);

#ifndef CALLBACK
#ifndef UNREFERENCED_PARAMETER
#define UNREFERENCED_PARAMETER(x) ((void)(x))
#endif

#define CALLBACK
#endif
#ifndef WINAPI
#define WINAPI
#endif
#ifndef __stdcall
#define __stdcall
#endif
#ifndef __cdecl
#define __cdecl
#endif

#define TRUE 1
#define FALSE 0

// Windows-only structure and CRT shims needed by the decompiled code.
struct CRITICAL_SECTION { void* dummy; };
using RTL_CRITICAL_SECTION = CRITICAL_SECTION;
struct LARGE_INTEGER { INT64 QuadPart; };
struct ULARGE_INTEGER { uint32_t LowPart; uint32_t HighPart; uint64_t QuadPart; };
struct MEMORYSTATUSEX {
    uint32_t dwLength, dwMemoryLoad;
    uint64_t ullTotalPhys, ullAvailPhys, ullTotalPageFile, ullAvailPageFile;
    uint64_t ullTotalVirtual, ullAvailVirtual, ullAvailExtendedVirtual;
};
inline void GlobalMemoryStatusEx(MEMORYSTATUSEX* s) { if (s) { s->dwMemoryLoad = 0; s->ullTotalPhys = 0; s->ullAvailPhys = 0; } }
inline int strcpy_s(char* dst, size_t n, const char* src) { if (!dst || !src || !n) return 1; std::strncpy(dst, src, n); dst[n - 1] = '\0'; return 0; }
template <std::size_t N>
inline int strcpy_s(char (&dst)[N], const char* src)
{
    return strcpy_s(dst, N, src);
}
inline int strcat_s(char* dst, size_t n, const char* src) {
    if (!dst || !src || !n) return 1;
    const void* terminator = std::memchr(dst, '\0', n);
    if (!terminator) { dst[0] = '\0'; return 1; }
    const size_t dstLength = static_cast<const char*>(terminator) - dst;
    const size_t srcLength = std::strlen(src);
    if (srcLength > n - dstLength - 1) { dst[0] = '\0'; return 1; }
    std::memcpy(dst + dstLength, src, srcLength + 1);
    return 0;
}
inline int sprintf_s(char* dst, size_t n, const char* fmt, ...) {
    va_list args; va_start(args, fmt);
    int result = std::vsnprintf(dst, n, fmt, args);
    va_end(args);
    return result;
}

#define FORMAT_MESSAGE_ALLOCATE_BUFFER 0x0100
#define FORMAT_MESSAGE_FROM_SYSTEM 0x1000
#define FORMAT_MESSAGE_IGNORE_INSERTS 0x0200
#ifndef MAX_PATH
#ifdef PATH_MAX
#define MAX_PATH PATH_MAX
#else
#define MAX_PATH 4096
#endif
#endif
inline DWORD FormatMessage(DWORD, void*, DWORD, DWORD, char* dst, DWORD, void*) {
    if (dst) dst[0] = '\0';
    return 0;
}

using IDirectInput8 = void*;
using IDirectInputDevice8 = void*;
using LPDIRECTINPUT8 = void*;
using LPDIRECTINPUTDEVICE8 = void*;
using LPDIDEVICEOBJECTDATA = void*;
struct DIDEVICEOBJECTDATA { uint32_t dwOfs; uint32_t dwData; uint32_t dwTimeStamp; uint32_t dwSequence; };

using LPDIRECT3DTEXTURE9 = void*;
using LPDIRECT3DSURFACE9 = void*;
using LPDIRECT3DVERTEXBUFFER9 = void*;
using LPDIRECT3DVERTEXDECLARATION9 = void*;
using IDirect3DIndexBuffer9 = void*;
using D3DFORMAT = uint32_t;
using D3DPRIMITIVETYPE = uint32_t;
using D3DCOLOR = uint32_t;
struct D3DMATRIX { float m[4][4]; };

// Direct3D 9 constants used by the CPU-side buffer/index classes. The Linux
// backend keeps the CPU copy and leaves the device handles null.
#define D3DFVF_XYZ       0x002
#define D3DFVF_XYZRHW    0x004
#define D3DFVF_NORMAL    0x010
#define D3DFVF_DIFFUSE   0x040
#define D3DFVF_TEX1      0x100
#define D3DFVF_TEX2      0x200
#define D3DUSAGE_DYNAMIC 0x200
#define D3DUSAGE_WRITEONLY 0x8
#define D3DPOOL_DEFAULT  0
#define D3DFMT_INDEX16   101
#define D3DLOCK_DISCARD  0x2000
#define D3DLOCK_NOOVERWRITE 0x1000
#define D3DPT_POINTLIST    1
#define D3DPT_LINELIST     2
#define D3DPT_LINESTRIP    3
#define D3DPT_TRIANGLELIST 4
#define D3DPT_TRIANGLESTRIP 5
#define D3DPT_TRIANGLEFAN  6

#define ZeroMemory(dst, len) std::memset((dst), 0, (len))
#define ARRAYSIZE(a) (sizeof(a) / sizeof((a)[0]))

#define FILE_READ_DATA 0x0001
#define FILE_WRITE_DATA 0x0002
#define FILE_READ_EA 0x0008
#define OPEN_EXISTING 3
#define CREATE_ALWAYS 2
#define INVALID_HANDLE_VALUE reinterpret_cast<HANDLE>(-1)

inline void InitializeCriticalSection(CRITICAL_SECTION*) {}
inline void EnterCriticalSection(CRITICAL_SECTION*) {}
inline void LeaveCriticalSection(CRITICAL_SECTION*) {}
inline void DeleteCriticalSection(CRITICAL_SECTION*) {}
inline void* _aligned_offset_malloc_dbg(size_t size, size_t alignment, size_t offset, const char*, int) {
    void* p = nullptr;
    if (posix_memalign(&p, alignment, size + offset) != 0) return nullptr;
    return p;
}
inline void* _aligned_offset_malloc_dbg(size_t size, size_t alignment, const char*) {
    return _aligned_offset_malloc_dbg(size, alignment, 0, "", 0);
}
inline void* _aligned_malloc(size_t size, size_t alignment) {
    return _aligned_offset_malloc_dbg(size, alignment, 0, "", 0);
}
inline void _aligned_free(void* p) { std::free(p); }

using std::tolower;
#define _strdup strdup
