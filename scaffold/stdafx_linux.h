#pragma once

// Minimal Linux stand-in for the Win32/DirectX types pulled in by TOD1/stdafx.h.
// This is the first step of the PLATFORM_LINUX port; it is intentionally small.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <cstdarg>
#include <cmath>
#include <ctime>
#include <list>
#include <xmmintrin.h>

using BYTE = uint8_t;
using WORD = uint16_t;
using DWORD = uint32_t;
using BOOL = int;
using HRESULT = long;
using LONG = int32_t;
using ULONG = uint32_t;

using HANDLE = void*;
using HWND = void*;
using HINSTANCE = void*;
using HMODULE = void*;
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

struct IID { uint32_t Data1; uint16_t Data2, Data3; uint8_t Data4[8]; };

#ifndef CALLBACK
#define CALLBACK
#endif
#ifndef WINAPI
#define WINAPI
#endif
#ifndef __stdcall
#define __stdcall
#endif

#define TRUE 1
#define FALSE 0

// Windows-only structure and CRT shims needed by the decompiled code.
struct CRITICAL_SECTION { void* dummy; };
using RTL_CRITICAL_SECTION = CRITICAL_SECTION;
struct ULARGE_INTEGER { uint32_t LowPart; uint32_t HighPart; uint64_t QuadPart; };
struct MEMORYSTATUSEX {
    uint32_t dwLength, dwMemoryLoad;
    uint64_t ullTotalPhys, ullAvailPhys, ullTotalPageFile, ullAvailPageFile;
    uint64_t ullTotalVirtual, ullAvailVirtual, ullAvailExtendedVirtual;
};
inline void GlobalMemoryStatusEx(MEMORYSTATUSEX* s) { if (s) { s->dwMemoryLoad = 0; s->ullTotalPhys = 0; s->ullAvailPhys = 0; } }
inline int strcpy_s(char* dst, size_t n, const char* src) { if (!dst || !src || !n) return 1; std::strncpy(dst, src, n); dst[n - 1] = '\0'; return 0; }
inline int strcat_s(char* dst, size_t n, const char* src) { if (!dst || !src || !n) return 1; std::strncat(dst, src, n - std::strlen(dst) - 1); return 0; }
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
