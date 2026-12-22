#include "win32_shims.h"

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <pthread.h>
#include <map>
#include <string>
#include <strings.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysinfo.h>
#include <unistd.h>
#include <time.h>
#include <unordered_map>
#include <vector>
#include <wctype.h>

extern char** environ;

namespace
{
    uint32_t g_ImageBase = 0;
    std::string g_ModuleName;
    std::string g_ModulePath;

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

    struct OsVersionInfoA
    {
        uint32_t size;
        uint32_t major;
        uint32_t minor;
        uint32_t build;
        uint32_t platform;
        char servicePack[128];
    };

    // The Windows TEB lives at %fs in this process, so the Win32 last-error
    // slot (TEB offset 0x34) is directly readable/writable.
    uint32_t ReadLastError()
    {
        uint32_t value = 0;
        asm volatile("movl %%fs:0x34, %0" : "=r"(value));
        return value;
    }

    void WriteLastError(const uint32_t value)
    {
        asm volatile("movl %0, %%fs:0x34" : : "r"(value));
    }

    const char* BaseName(const char* path)
    {
        if (!path)
            return "";
        const char* slash = std::strrchr(path, '\\');
        const char* fslash = std::strrchr(path, '/');
        const char* base = path;
        if (slash)
            base = slash + 1;
        if (fslash && fslash + 1 > base)
            base = fslash + 1;
        return base;
    }

    // BOOL WINAPI GetVersionExA(LPOSVERSIONINFOA).
    extern "C" int __attribute__((stdcall)) Shim_GetVersionExA(OsVersionInfoA* info)
    {
        if (!info)
            return 0;

        // OSVERSIONINFOA is 148 bytes; OSVERSIONINFOEXA is larger. Only the
        // common prefix is filled.
        if (info->size < sizeof(OsVersionInfoA))
            return 0;

        info->major = 5;      // Windows XP
        info->minor = 1;
        info->build = 2600;
        info->platform = 2;   // VER_PLATFORM_WIN32_NT
        info->servicePack[0] = 0;
        return 1;
    }

    // --- Module registry ---------------------------------------------------
    // The compatibility layer has no real Windows loader, so system modules
    // get stable fake base addresses. They are only ever used as opaque
    // handles by GetModuleHandleA/GetProcAddress.
    struct ModuleEntry
    {
        const char* name;
        uint32_t handle;
    };

    std::string NormalizeModule(const char* name)
    {
        std::string normalized = BaseName(name);
        for (char& ch : normalized)
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (!normalized.empty() && normalized.find('.') == std::string::npos)
            normalized += ".dll";
        return normalized;
    }

    const std::vector<ModuleEntry>& Modules()
    {
        static const std::vector<ModuleEntry> modules = {
            { "kernel32.dll", 0x7C800000u },
            { "user32.dll",   0x77D40000u },
            { "gdi32.dll",    0x77F10000u },
            { "advapi32.dll", 0x77DD0000u },
            { "d3d9.dll",     0x6D9A0000u },
            { "dsound.dll",   0x73F10000u },
            { "dinput8.dll",  0x6CE70000u },
            { "winmm.dll",    0x76B40000u },
            { "ole32.dll",    0x774E0000u },
            { "shell32.dll",  0x7C9C0000u },
            { "comctl32.dll", 0x773D0000u },
            { "version.dll",  0x77C00000u },
            { "ws2_32.dll",   0x71AB0000u },
        };
        return modules;
    }

    uint32_t FindModuleHandle(const std::string& normalized)
    {
        if (normalized == NormalizeModule(g_ModuleName.c_str()))
            return g_ImageBase;
        for (const ModuleEntry& module : Modules())
            if (normalized == module.name)
                return module.handle;
        return 0;
    }

    const char* FindModuleName(const uint32_t handle)
    {
        if (handle == g_ImageBase)
            return g_ModuleName.c_str();
        for (const ModuleEntry& module : Modules())
            if (handle == module.handle)
                return module.name;
        return nullptr;
    }

    // HMODULE WINAPI GetModuleHandleA(LPCSTR lpModuleName).
    extern "C" uint32_t __attribute__((stdcall)) Shim_GetModuleHandleA(const char* name)
    {
        if (!name || !*name)
            return g_ImageBase;

        const uint32_t handle = FindModuleHandle(NormalizeModule(name));
        if (handle)
            return handle;

        WriteLastError(126); // ERROR_MOD_NOT_FOUND
        return 0;
    }

    // FARPROC WINAPI GetProcAddress(HMODULE hModule, LPCSTR lpProcName).
    extern "C" uint32_t __attribute__((stdcall)) Shim_GetProcAddress(
        const uint32_t handle, const char* name)
    {
        const char* const module = FindModuleName(handle);
        // An ordinal name has its high word zero; none are exported yet.
        if (!module || !name || reinterpret_cast<uintptr_t>(name) < 0x10000)
        {
            WriteLastError(127); // ERROR_PROC_NOT_FOUND
            return 0;
        }

        for (const Win32Shim& shim : GetWin32Shims())
            if (strcasecmp(shim.module, module) == 0 &&
                std::strcmp(shim.symbol, name) == 0)
                return static_cast<uint32_t>(
                    reinterpret_cast<uintptr_t>(shim.address));

        WriteLastError(127); // ERROR_PROC_NOT_FOUND
        return 0;
    }

    // DWORD WINAPI GetLastError(void).
    extern "C" uint32_t __attribute__((stdcall)) Shim_GetLastError()
    {
        return ReadLastError();
    }

    // void WINAPI SetLastError(DWORD dwErrCode).
    extern "C" void __attribute__((stdcall)) Shim_SetLastError(const uint32_t code)
    {
        WriteLastError(code);
    }

    // --- Heap family -------------------------------------------------------
    // Each HeapAlloc block carries an 8-byte header so HeapSize and HeapFree
    // work without a side table, and returned pointers stay 8-byte aligned.
    struct HeapHeader
    {
        uint32_t size;
        uint32_t magic;
    };

    constexpr uint32_t kHeapMagic = 0x48454150u; // "HEAP"
    constexpr uint32_t kHeapHandleMagic = 0x484E444Cu; // "HNDL"

    struct HeapState
    {
        uint32_t magic;
    };

    HeapState* AsHeap(const uint32_t handle)
    {
        HeapState* const heap = reinterpret_cast<HeapState*>(static_cast<uintptr_t>(handle));
        if (!heap || heap->magic != kHeapHandleMagic)
            return nullptr;
        return heap;
    }

    // HANDLE WINAPI HeapCreate(DWORD flOptions, SIZE_T dwInitialSize, SIZE_T dwMaximumSize).
    extern "C" uint32_t __attribute__((stdcall)) Shim_HeapCreate(
        const uint32_t, const uint32_t, const uint32_t)
    {
        HeapState* const heap = new HeapState{ kHeapHandleMagic };
        return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(heap));
    }

    // BOOL WINAPI HeapDestroy(HANDLE hHeap).
    extern "C" int __attribute__((stdcall)) Shim_HeapDestroy(const uint32_t handle)
    {
        HeapState* const heap = AsHeap(handle);
        if (!heap)
            return 0;
        heap->magic = 0;
        delete heap;
        return 1;
    }

    // HANDLE WINAPI GetProcessHeap(void).
    extern "C" uint32_t __attribute__((stdcall)) Shim_GetProcessHeap()
    {
        static HeapState* const processHeap = new HeapState{ kHeapHandleMagic };
        return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(processHeap));
    }

    // LPVOID WINAPI HeapAlloc(HANDLE hHeap, DWORD dwFlags, SIZE_T dwBytes).
    extern "C" uint32_t __attribute__((stdcall)) Shim_HeapAlloc(
        const uint32_t handle, const uint32_t flags, const uint32_t bytes)
    {
        if (!AsHeap(handle))
            return 0;

        const uint32_t size = bytes ? bytes : 1;
        HeapHeader* const header = static_cast<HeapHeader*>(
            std::malloc(sizeof(HeapHeader) + size));
        if (!header)
            return 0;
        header->size = bytes;
        header->magic = kHeapMagic;

        void* const block = header + 1;
        if (flags & 0x8) // HEAP_ZERO_MEMORY
            std::memset(block, 0, size);
        return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(block));
    }

    // BOOL WINAPI HeapFree(HANDLE hHeap, DWORD dwFlags, LPVOID lpMem).
    extern "C" int __attribute__((stdcall)) Shim_HeapFree(
        const uint32_t handle, const uint32_t, const uint32_t address)
    {
        if (!AsHeap(handle) || !address)
            return 0;

        HeapHeader* const header = reinterpret_cast<HeapHeader*>(
            static_cast<uintptr_t>(address)) - 1;
        if (header->magic != kHeapMagic)
            return 0;
        header->magic = 0;
        std::free(header);
        return 1;
    }

    // LPVOID WINAPI HeapReAlloc(HANDLE hHeap, DWORD dwFlags, LPVOID lpMem, SIZE_T dwBytes).
    extern "C" uint32_t __attribute__((stdcall)) Shim_HeapReAlloc(
        const uint32_t handle, const uint32_t flags, const uint32_t address,
        const uint32_t bytes)
    {
        if (!AsHeap(handle) || !address)
            return 0;

        HeapHeader* const header = reinterpret_cast<HeapHeader*>(
            static_cast<uintptr_t>(address)) - 1;
        if (header->magic != kHeapMagic)
            return 0;

        const uint32_t oldSize = header->size;
        const uint32_t size = bytes ? bytes : 1;
        HeapHeader* const grown = static_cast<HeapHeader*>(
            std::realloc(header, sizeof(HeapHeader) + size));
        if (!grown)
            return 0;
        grown->size = bytes;
        grown->magic = kHeapMagic;

        void* const block = grown + 1;
        if ((flags & 0x8) && bytes > oldSize) // HEAP_ZERO_MEMORY
            std::memset(static_cast<uint8_t*>(block) + oldSize, 0, bytes - oldSize);
        return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(block));
    }

    // SIZE_T WINAPI HeapSize(HANDLE hHeap, DWORD dwFlags, LPCVOID lpMem).
    extern "C" uint32_t __attribute__((stdcall)) Shim_HeapSize(
        const uint32_t handle, const uint32_t, const uint32_t address)
    {
        if (!AsHeap(handle) || !address)
            return 0xFFFFFFFFu;

        const HeapHeader* const header = reinterpret_cast<const HeapHeader*>(
            static_cast<uintptr_t>(address)) - 1;
        if (header->magic != kHeapMagic)
            return 0xFFFFFFFFu;
        return header->size;
    }

    // --- Critical sections ------------------------------------------------
    // A Win32 CRITICAL_SECTION is 24 bytes of caller-owned storage. The host
    // pthread mutex lives in a side allocation whose pointer is kept in the
    // LockSemaphore slot (offset 0x10); the visible fields are maintained for
    // code that inspects them.
    struct CritSectionState
    {
        pthread_mutex_t mutex;
        uint32_t recursion;
    };

    CritSectionState* CritState(const uint32_t address)
    {
        if (!address)
            return nullptr;
        uint32_t stored = 0;
        std::memcpy(&stored, reinterpret_cast<void*>(static_cast<uintptr_t>(address) + 0x10),
                    sizeof(stored));
        return reinterpret_cast<CritSectionState*>(static_cast<uintptr_t>(stored));
    }

    bool InitCritSection(const uint32_t address, const uint32_t spinCount)
    {
        if (!address)
            return false;

        CritSectionState* const state = new CritSectionState();
        pthread_mutexattr_t attributes;
        pthread_mutexattr_init(&attributes);
        pthread_mutexattr_settype(&attributes, PTHREAD_MUTEX_RECURSIVE);
        const int created = pthread_mutex_init(&state->mutex, &attributes);
        pthread_mutexattr_destroy(&attributes);
        if (created != 0)
        {
            delete state;
            return false;
        }
        state->recursion = 0;

        uint8_t* const section = reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(address));
        std::memset(section, 0, 24);
        const int32_t lockCount = -1;
        std::memcpy(section + 0x04, &lockCount, sizeof(lockCount)); // LockCount.
        const uint32_t stateWord = static_cast<uint32_t>(
            reinterpret_cast<uintptr_t>(state));
        std::memcpy(section + 0x10, &stateWord, sizeof(stateWord)); // LockSemaphore.
        std::memcpy(section + 0x14, &spinCount, sizeof(spinCount)); // SpinCount.
        return true;
    }

    // void WINAPI InitializeCriticalSection(LPCRITICAL_SECTION).
    extern "C" void __attribute__((stdcall)) Shim_InitializeCriticalSection(
        const uint32_t address)
    {
        InitCritSection(address, 0);
    }

    // BOOL WINAPI InitializeCriticalSectionAndSpinCount(LPCRITICAL_SECTION, DWORD).
    extern "C" int __attribute__((stdcall)) Shim_InitializeCriticalSectionAndSpinCount(
        const uint32_t address, const uint32_t spinCount)
    {
        return InitCritSection(address, spinCount) ? 1 : 0;
    }

    // void WINAPI EnterCriticalSection(LPCRITICAL_SECTION).
    extern "C" void __attribute__((stdcall)) Shim_EnterCriticalSection(
        const uint32_t address)
    {
        CritSectionState* const state = CritState(address);
        if (!state)
            return;
        pthread_mutex_lock(&state->mutex);
        ++state->recursion;
    }

    // void WINAPI LeaveCriticalSection(LPCRITICAL_SECTION).
    extern "C" void __attribute__((stdcall)) Shim_LeaveCriticalSection(
        const uint32_t address)
    {
        CritSectionState* const state = CritState(address);
        if (!state || !state->recursion)
            return;
        --state->recursion;
        pthread_mutex_unlock(&state->mutex);
    }

    // BOOL WINAPI TryEnterCriticalSection(LPCRITICAL_SECTION).
    extern "C" int __attribute__((stdcall)) Shim_TryEnterCriticalSection(
        const uint32_t address)
    {
        CritSectionState* const state = CritState(address);
        if (!state)
            return 0;
        if (pthread_mutex_trylock(&state->mutex) != 0)
            return 0;
        ++state->recursion;
        return 1;
    }

    // void WINAPI DeleteCriticalSection(LPCRITICAL_SECTION).
    extern "C" void __attribute__((stdcall)) Shim_DeleteCriticalSection(
        const uint32_t address)
    {
        CritSectionState* const state = CritState(address);
        if (!state)
            return;
        pthread_mutex_destroy(&state->mutex);
        delete state;
        std::memset(reinterpret_cast<void*>(static_cast<uintptr_t>(address)), 0, 24);
    }


    // --- TLS --------------------------------------------------------------
    // Win32 TLS slots map onto pthread keys. Indexes are small integers, as on
    // Windows, so the game's TLS bookkeeping behaves the same.
    constexpr uint32_t kTlsOutOfIndexes = 0xFFFFFFFFu;

    struct TlsSlot
    {
        pthread_key_t key;
        bool used;
    };

    std::vector<TlsSlot>& TlsSlots()
    {
        static std::vector<TlsSlot> slots;
        return slots;
    }

    pthread_mutex_t g_TlsLock = PTHREAD_MUTEX_INITIALIZER;

    // DWORD WINAPI TlsAlloc(void).
    extern "C" uint32_t __attribute__((stdcall)) Shim_TlsAlloc()
    {
        pthread_mutex_lock(&g_TlsLock);
        std::vector<TlsSlot>& slots = TlsSlots();
        uint32_t index = 0;
        for (; index < slots.size(); ++index)
            if (!slots[index].used)
                break;
        if (index == slots.size())
            slots.push_back(TlsSlot{ 0, false });

        uint32_t result = kTlsOutOfIndexes;
        if (pthread_key_create(&slots[index].key, nullptr) == 0)
        {
            slots[index].used = true;
            result = index;
        }
        pthread_mutex_unlock(&g_TlsLock);
        return result;
    }

    // BOOL WINAPI TlsFree(DWORD dwTlsIndex).
    extern "C" int __attribute__((stdcall)) Shim_TlsFree(const uint32_t index)
    {
        pthread_mutex_lock(&g_TlsLock);
        std::vector<TlsSlot>& slots = TlsSlots();
        int result = 0;
        if (index < slots.size() && slots[index].used)
        {
            pthread_key_delete(slots[index].key);
            slots[index].used = false;
            result = 1;
        }
        pthread_mutex_unlock(&g_TlsLock);
        return result;
    }

    // LPVOID WINAPI TlsGetValue(DWORD dwTlsIndex).
    extern "C" uint32_t __attribute__((stdcall)) Shim_TlsGetValue(const uint32_t index)
    {
        std::vector<TlsSlot>& slots = TlsSlots();
        if (index >= slots.size() || !slots[index].used)
            return 0;
        return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(
            pthread_getspecific(slots[index].key)));
    }

    // BOOL WINAPI TlsSetValue(DWORD dwTlsIndex, LPVOID lpTlsValue).
    extern "C" int __attribute__((stdcall)) Shim_TlsSetValue(
        const uint32_t index, const uint32_t value)
    {
        std::vector<TlsSlot>& slots = TlsSlots();
        if (index >= slots.size() || !slots[index].used)
            return 0;
        return pthread_setspecific(
            slots[index].key,
            reinterpret_cast<void*>(static_cast<uintptr_t>(value))) == 0 ? 1 : 0;
    }

    // DWORD WINAPI GetCurrentThreadId(void).
    extern "C" uint32_t __attribute__((stdcall)) Shim_GetCurrentThreadId()
    {
        return static_cast<uint32_t>(syscall(SYS_gettid));
    }

    // --- Process startup ---------------------------------------------------
    struct StartupInfoA
    {
        uint32_t cb;
        uint32_t reserved;
        uint32_t desktop;
        uint32_t title;
        uint32_t x;
        uint32_t y;
        uint32_t xSize;
        uint32_t ySize;
        uint32_t xCountChars;
        uint32_t yCountChars;
        uint32_t fillAttribute;
        uint32_t flags;
        uint16_t showWindow;
        uint16_t reserved2Size;
        uint32_t reserved2;
        uint32_t stdInput;
        uint32_t stdOutput;
        uint32_t stdError;
    };

    // void WINAPI GetStartupInfoA(LPSTARTUPINFOA lpStartupInfo).
    extern "C" void __attribute__((stdcall)) Shim_GetStartupInfoA(StartupInfoA* info)
    {
        if (!info)
            return;
        std::memset(info, 0, sizeof(StartupInfoA));
        info->cb = sizeof(StartupInfoA);
    }


    // --- Handles and standard streams --------------------------------------
    // Win32 HANDLEs are opaque integers. The table maps them to host file
    // descriptors; standard streams are pre-registered and never closed.
    struct HandleEntry
    {
        int fd;
        bool owned;
    };

    std::unordered_map<uint32_t, HandleEntry>& HandleTable()
    {
        static std::unordered_map<uint32_t, HandleEntry> table;
        return table;
    }

    pthread_mutex_t g_HandleLock = PTHREAD_MUTEX_INITIALIZER;
    uint32_t g_NextHandle = 0x100;

    uint32_t AllocateHandle(const int fd, const bool owned)
    {
        pthread_mutex_lock(&g_HandleLock);
        const uint32_t handle = g_NextHandle++;
        HandleTable()[handle] = HandleEntry{ fd, owned };
        pthread_mutex_unlock(&g_HandleLock);
        return handle;
    }

    HandleEntry* LookupHandle(const uint32_t handle)
    {
        auto& table = HandleTable();
        auto it = table.find(handle);
        return it == table.end() ? nullptr : &it->second;
    }

    constexpr uint32_t kInvalidHandle = 0xFFFFFFFFu;
    constexpr int32_t kStdInputHandle = -10;
    constexpr int32_t kStdOutputHandle = -11;
    constexpr int32_t kStdErrorHandle = -12;

    // HANDLE WINAPI GetStdHandle(DWORD nStdHandle).
    extern "C" uint32_t __attribute__((stdcall)) Shim_GetStdHandle(const int32_t which)
    {
        static uint32_t stdHandles[3] = { 0, 0, 0 };
        int slot = -1;
        int fd = -1;
        if (which == kStdInputHandle) { slot = 0; fd = 0; }
        else if (which == kStdOutputHandle) { slot = 1; fd = 1; }
        else if (which == kStdErrorHandle) { slot = 2; fd = 2; }
        else return kInvalidHandle;

        if (!stdHandles[slot])
            stdHandles[slot] = AllocateHandle(fd, false);
        return stdHandles[slot];
    }

    // BOOL WINAPI CloseHandle(HANDLE hObject).
    extern "C" int __attribute__((stdcall)) Shim_CloseHandle(const uint32_t handle)
    {
        pthread_mutex_lock(&g_HandleLock);
        auto& table = HandleTable();
        auto it = table.find(handle);
        int result = 0;
        if (it != table.end())
        {
            if (it->second.owned)
                result = close(it->second.fd) == 0 ? 1 : 0;
            else
                result = 1;
            table.erase(it);
        }
        pthread_mutex_unlock(&g_HandleLock);
        return result;
    }

    // BOOL WINAPI WriteFile(HANDLE, LPCVOID, DWORD, LPDWORD, LPOVERLAPPED).
    extern "C" int __attribute__((stdcall)) Shim_WriteFile(
        const uint32_t handle, const uint32_t buffer, const uint32_t length,
        const uint32_t written, const uint32_t)
    {
        HandleEntry* const entry = LookupHandle(handle);
        if (!entry)
            return 0;

        const ssize_t result = write(entry->fd,
            reinterpret_cast<const void*>(static_cast<uintptr_t>(buffer)), length);
        if (result < 0)
            return 0;
        if (written)
            *reinterpret_cast<uint32_t*>(static_cast<uintptr_t>(written))
                = static_cast<uint32_t>(result);
        return 1;
    }

    // BOOL WINAPI ReadFile(HANDLE, LPVOID, DWORD, LPDWORD, LPOVERLAPPED).
    extern "C" int __attribute__((stdcall)) Shim_ReadFile(
        const uint32_t handle, const uint32_t buffer, const uint32_t length,
        const uint32_t readCount, const uint32_t)
    {
        HandleEntry* const entry = LookupHandle(handle);
        if (!entry)
            return 0;

        const ssize_t result = read(entry->fd,
            reinterpret_cast<void*>(static_cast<uintptr_t>(buffer)), length);
        if (result < 0)
            return 0;
        if (readCount)
            *reinterpret_cast<uint32_t*>(static_cast<uintptr_t>(readCount))
                = static_cast<uint32_t>(result);
        return 1;
    }


    // DWORD WINAPI GetFileType(HANDLE hFile).
    extern "C" uint32_t __attribute__((stdcall)) Shim_GetFileType(const uint32_t handle)
    {
        HandleEntry* const entry = LookupHandle(handle);
        if (!entry)
            return 0; // FILE_TYPE_UNKNOWN

        struct stat info = {};
        if (fstat(entry->fd, &info) != 0)
            return 0;
        if (S_ISCHR(info.st_mode))
            return 2; // FILE_TYPE_CHAR
        if (S_ISFIFO(info.st_mode) || S_ISSOCK(info.st_mode))
            return 3; // FILE_TYPE_PIPE
        if (S_ISREG(info.st_mode))
            return 1; // FILE_TYPE_DISK
        return 0;
    }


    // UINT WINAPI SetHandleCount(UINT uNumber).
    extern "C" uint32_t __attribute__((stdcall)) Shim_SetHandleCount(const uint32_t count)
    {
        return count;
    }

    // LPSTR WINAPI GetCommandLineA(void).
    extern "C" uint32_t __attribute__((stdcall)) Shim_GetCommandLineA()
    {
        static std::string commandLine;
        if (commandLine.empty())
            commandLine = std::string("\"") + g_ModulePath + "\"";
        return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(
            const_cast<char*>(commandLine.c_str())));
    }

    // The host environment is exposed verbatim as NAME=VALUE entries. The
    // Windows block is a sequence of NUL-terminated strings ending in an
    // extra NUL (UTF-16 for the W variant).

    const std::vector<std::string>& EnvironmentEntries()
    {
        static std::vector<std::string> entries;
        if (!entries.empty())
            return entries;
        for (char** item = environ; item && *item; ++item)
            entries.push_back(*item);
        return entries;
    }

    // LPWCH WINAPI GetEnvironmentStringsW(void).
    extern "C" uint32_t __attribute__((stdcall)) Shim_GetEnvironmentStringsW()
    {
        std::vector<uint16_t> block;
        for (const std::string& entry : EnvironmentEntries())
        {
            for (const char ch : entry)
                block.push_back(static_cast<uint8_t>(ch));
            block.push_back(0);
        }
        block.push_back(0);
        if (block.size() < 2)
            block.push_back(0);

        const size_t bytes = block.size() * sizeof(uint16_t);
        void* const memory = std::malloc(bytes);
        if (!memory)
            return 0;
        std::memcpy(memory, block.data(), bytes);
        return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(memory));
    }

    // LPCH WINAPI GetEnvironmentStrings(void).
    extern "C" uint32_t __attribute__((stdcall)) Shim_GetEnvironmentStrings()
    {
        std::string block;
        for (const std::string& entry : EnvironmentEntries())
        {
            block += entry;
            block.push_back('\0');
        }
        block.push_back('\0');

        void* const memory = std::malloc(block.size());
        if (!memory)
            return 0;
        std::memcpy(memory, block.data(), block.size());
        return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(memory));
    }

    // BOOL WINAPI FreeEnvironmentStringsW(LPWCH lpszEnvironmentBlock).
    extern "C" int __attribute__((stdcall)) Shim_FreeEnvironmentStringsW(
        const uint32_t block)
    {
        std::free(reinterpret_cast<void*>(static_cast<uintptr_t>(block)));
        return 1;
    }

    // BOOL WINAPI FreeEnvironmentStringsA(LPCH lpszEnvironmentBlock).
    extern "C" int __attribute__((stdcall)) Shim_FreeEnvironmentStringsA(
        const uint32_t block)
    {
        std::free(reinterpret_cast<void*>(static_cast<uintptr_t>(block)));
        return 1;
    }

    // --- String conversion -------------------------------------------------
    // Win32 wide strings are UTF-16; the host uses UTF-8. Code pages collapse
    // to UTF-8 here, which is exact for the ASCII names the CRT deals with.

    void AppendUtf8(std::string& out, uint32_t code)
    {
        if (code < 0x80)
            out.push_back(static_cast<char>(code));
        else if (code < 0x800)
        {
            out.push_back(static_cast<char>(0xC0 | (code >> 6)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        }
        else if (code < 0x10000)
        {
            out.push_back(static_cast<char>(0xE0 | (code >> 12)));
            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        }
        else
        {
            out.push_back(static_cast<char>(0xF0 | (code >> 18)));
            out.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        }
    }

    std::string Utf16ToUtf8(const uint16_t* source, const int32_t count)
    {
        std::string out;
        int32_t index = 0;
        while (count < 0 ? source[index] != 0 : index < count)
        {
            uint32_t code = source[index++];
            if (code >= 0xD800 && code <= 0xDBFF &&
                (count < 0 ? source[index] != 0 : index < count))
            {
                const uint32_t low = source[index];
                if (low >= 0xDC00 && low <= 0xDFFF)
                {
                    ++index;
                    code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                }
            }
            AppendUtf8(out, code);
        }
        if (count < 0)
            out.push_back('\0');
        return out;
    }

    // int WINAPI WideCharToMultiByte(UINT, DWORD, LPCWSTR, int, LPSTR, int,
    //                               LPCSTR, LPBOOL).
    extern "C" int32_t __attribute__((stdcall)) Shim_WideCharToMultiByte(
        const uint32_t, const uint32_t, const uint32_t source, const int32_t sourceCount,
        const uint32_t destination, const int32_t destinationCount,
        const uint32_t, const uint32_t usedDefault)
    {
        if (!source || sourceCount == 0)
            return 0;

        const std::string converted = Utf16ToUtf8(
            reinterpret_cast<const uint16_t*>(static_cast<uintptr_t>(source)),
            sourceCount);
        if (usedDefault)
            *reinterpret_cast<uint32_t*>(static_cast<uintptr_t>(usedDefault)) = 0;

        if (destinationCount == 0)
            return static_cast<int32_t>(converted.size());
        if (destinationCount < static_cast<int32_t>(converted.size()))
        {
            WriteLastError(122); // ERROR_INSUFFICIENT_BUFFER
            return 0;
        }

        std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(destination)),
                    converted.data(), converted.size());
        return static_cast<int32_t>(converted.size());
    }

    // int WINAPI MultiByteToWideChar(UINT, DWORD, LPCSTR, int, LPWSTR, int).
    extern "C" int32_t __attribute__((stdcall)) Shim_MultiByteToWideChar(
        const uint32_t, const uint32_t, const uint32_t source, const int32_t sourceCount,
        const uint32_t destination, const int32_t destinationCount)
    {
        if (!source || sourceCount == 0)
            return 0;

        const char* const bytes = reinterpret_cast<const char*>(static_cast<uintptr_t>(source));
        const int32_t length = sourceCount < 0
            ? static_cast<int32_t>(std::strlen(bytes)) + 1 : sourceCount;

        std::vector<uint16_t> wide;
        for (int32_t i = 0; i < length;)
        {
            const uint8_t first = static_cast<uint8_t>(bytes[i]);
            uint32_t code = first;
            int extra = 0;
            if ((first & 0xE0) == 0xC0) { code = first & 0x1F; extra = 1; }
            else if ((first & 0xF0) == 0xE0) { code = first & 0x0F; extra = 2; }
            else if ((first & 0xF8) == 0xF0) { code = first & 0x07; extra = 3; }
            ++i;
            for (int j = 0; j < extra && i < length; ++j, ++i)
            {
                if (bytes[i] == 0)
                    break;
                code = (code << 6) | (static_cast<uint8_t>(bytes[i]) & 0x3F);
            }
            if (code < 0x10000)
                wide.push_back(static_cast<uint16_t>(code));
            else
            {
                code -= 0x10000;
                wide.push_back(static_cast<uint16_t>(0xD800 + (code >> 10)));
                wide.push_back(static_cast<uint16_t>(0xDC00 + (code & 0x3FF)));
            }
        }

        const int32_t needed = static_cast<int32_t>(wide.size());
        if (destinationCount == 0)
            return needed;
        if (destinationCount < needed)
        {
            WriteLastError(122); // ERROR_INSUFFICIENT_BUFFER
            return 0;
        }
        std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(destination)),
                    wide.data(), wide.size() * sizeof(uint16_t));
        return needed;
    }


    // DWORD WINAPI GetModuleFileNameA(HMODULE hModule, LPSTR lpFilename,
    //                                  DWORD nSize).
    extern "C" uint32_t __attribute__((stdcall)) Shim_GetModuleFileNameA(
        const uint32_t module, const uint32_t filename, const uint32_t size)
    {
        if (!filename || !size)
            return 0;

        std::string path;
        if (!module || module == g_ImageBase)
            path = g_ModulePath;
        else
        {
            const char* const name = FindModuleName(module);
            if (!name)
            {
                WriteLastError(126); // ERROR_MOD_NOT_FOUND
                return 0;
            }
            path = std::string("C:\\WINDOWS\\system32\\") + name;
        }
        for (char& ch : path)
            if (ch == '/')
                ch = '\\';

        char* const out = reinterpret_cast<char*>(static_cast<uintptr_t>(filename));
        if (path.size() >= size)
        {
            std::memcpy(out, path.data(), size - 1);
            out[size - 1] = 0;
            WriteLastError(122); // ERROR_INSUFFICIENT_BUFFER
            return size;
        }
        std::memcpy(out, path.data(), path.size());
        out[path.size()] = 0;
        return static_cast<uint32_t>(path.size());
    }

    // LPTOP_LEVEL_EXCEPTION_FILTER WINAPI
    //   SetUnhandledExceptionFilter(LPTOP_LEVEL_EXCEPTION_FILTER lpFilter).
    extern "C" uint32_t __attribute__((stdcall)) Shim_SetUnhandledExceptionFilter(
        const uint32_t filter)
    {
        static uint32_t currentFilter = 0;
        const uint32_t previous = currentFilter;
        currentFilter = filter;
        return previous;
    }

    // --- Time --------------------------------------------------------------
    constexpr uint64_t kWindowsEpochOffset = 11644473600ull; // 1601 -> 1970.

    uint64_t FileTimeNow()
    {
        struct timespec now = {};
        clock_gettime(CLOCK_REALTIME, &now);
        const uint64_t seconds = static_cast<uint64_t>(now.tv_sec) + kWindowsEpochOffset;
        return seconds * 10000000ull + static_cast<uint64_t>(now.tv_nsec) / 100;
    }

    // void WINAPI GetSystemTimeAsFileTime(LPFILETIME lpSystemTimeAsFileTime).
    extern "C" void __attribute__((stdcall)) Shim_GetSystemTimeAsFileTime(
        const uint32_t fileTime)
    {
        if (!fileTime)
            return;
        const uint64_t value = FileTimeNow();
        std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(fileTime)),
                    &value, sizeof(value));
    }

    struct SystemTime
    {
        uint16_t year;
        uint16_t month;
        uint16_t dayOfWeek;
        uint16_t day;
        uint16_t hour;
        uint16_t minute;
        uint16_t second;
        uint16_t milliseconds;
    };

    void FillSystemTime(SystemTime* const out, const struct tm& value,
                       const uint16_t milliseconds)
    {
        out->year = static_cast<uint16_t>(value.tm_year + 1900);
        out->month = static_cast<uint16_t>(value.tm_mon + 1);
        out->dayOfWeek = static_cast<uint16_t>(value.tm_wday);
        out->day = static_cast<uint16_t>(value.tm_mday);
        out->hour = static_cast<uint16_t>(value.tm_hour);
        out->minute = static_cast<uint16_t>(value.tm_min);
        out->second = static_cast<uint16_t>(value.tm_sec);
        out->milliseconds = milliseconds;
    }

    // void WINAPI GetSystemTime(LPSYSTEMTIME lpSystemTime).
    extern "C" void __attribute__((stdcall)) Shim_GetSystemTime(const uint32_t address)
    {
        if (!address)
            return;
        struct timespec now = {};
        clock_gettime(CLOCK_REALTIME, &now);
        const time_t seconds = now.tv_sec;
        struct tm value = {};
        gmtime_r(&seconds, &value);
        FillSystemTime(reinterpret_cast<SystemTime*>(static_cast<uintptr_t>(address)),
                       value, static_cast<uint16_t>(now.tv_nsec / 1000000));
    }

    // void WINAPI GetLocalTime(LPSYSTEMTIME lpSystemTime).
    extern "C" void __attribute__((stdcall)) Shim_GetLocalTime(const uint32_t address)
    {
        if (!address)
            return;
        struct timespec now = {};
        clock_gettime(CLOCK_REALTIME, &now);
        const time_t seconds = now.tv_sec;
        struct tm value = {};
        localtime_r(&seconds, &value);
        FillSystemTime(reinterpret_cast<SystemTime*>(static_cast<uintptr_t>(address)),
                       value, static_cast<uint16_t>(now.tv_nsec / 1000000));
    }

    // DWORD WINAPI GetTickCount(void).
    extern "C" uint32_t __attribute__((stdcall)) Shim_GetTickCount()
    {
        struct timespec now = {};
        clock_gettime(CLOCK_MONOTONIC, &now);
        return static_cast<uint32_t>(static_cast<uint64_t>(now.tv_sec) * 1000ull +
                                     static_cast<uint64_t>(now.tv_nsec) / 1000000ull);
    }

    // BOOL WINAPI QueryPerformanceCounter(LARGE_INTEGER* lpPerformanceCount).
    extern "C" int __attribute__((stdcall)) Shim_QueryPerformanceCounter(
        const uint32_t counter)
    {
        if (!counter)
            return 0;
        struct timespec now = {};
        clock_gettime(CLOCK_MONOTONIC, &now);
        const uint64_t value = static_cast<uint64_t>(now.tv_sec) * 1000000000ull +
                               static_cast<uint64_t>(now.tv_nsec);
        std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(counter)),
                    &value, sizeof(value));
        return 1;
    }

    // BOOL WINAPI QueryPerformanceFrequency(LARGE_INTEGER* lpFrequency).
    extern "C" int __attribute__((stdcall)) Shim_QueryPerformanceFrequency(
        const uint32_t frequency)
    {
        if (!frequency)
            return 0;
        const uint64_t value = 1000000000ull; // nanoseconds per second.
        std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(frequency)),
                    &value, sizeof(value));
        return 1;
    }

    // void WINAPI Sleep(DWORD dwMilliseconds).
    extern "C" void __attribute__((stdcall)) Shim_Sleep(const uint32_t milliseconds)
    {
        struct timespec delay = {};
        delay.tv_sec = milliseconds / 1000;
        delay.tv_nsec = static_cast<long>(milliseconds % 1000) * 1000000L;
        while (nanosleep(&delay, &delay) != 0) {}
    }

    // DWORD WINAPI GetCurrentProcessId(void).
    extern "C" uint32_t __attribute__((stdcall)) Shim_GetCurrentProcessId()
    {
        return static_cast<uint32_t>(getpid());
    }

    // HANDLE WINAPI GetCurrentProcess(void).
    extern "C" uint32_t __attribute__((stdcall)) Shim_GetCurrentProcess()
    {
        return 0xFFFFFFFFu; // Pseudo-handle, as on Windows.
    }

    // BOOL WINAPI EnumProcesses(DWORD* pProcessIds, DWORD cb, DWORD* pBytesReturned).
    extern "C" int __attribute__((stdcall)) Shim_EnumProcesses(
        const uint32_t processIds, const uint32_t byteCount, const uint32_t returned)
    {
        if (!processIds || !returned)
            return 0;

        uint32_t *const bytes = reinterpret_cast<uint32_t*>(
            static_cast<uintptr_t>(returned));
        if (byteCount < sizeof(uint32_t))
        {
            *bytes = 0;
            return 1;
        }
        *reinterpret_cast<uint32_t*>(static_cast<uintptr_t>(processIds))
            = static_cast<uint32_t>(getpid());
        *bytes = sizeof(uint32_t);
        return 1;
    }

    // HANDLE WINAPI OpenProcess(DWORD dwDesiredAccess, BOOL bInheritHandle,
    //                          DWORD dwProcessId).
    extern "C" uint32_t __attribute__((stdcall)) Shim_OpenProcess(
        const uint32_t, const int32_t, const uint32_t processId)
    {
        if (processId != static_cast<uint32_t>(getpid()))
        {
            WriteLastError(87); // ERROR_INVALID_PARAMETER
            return 0;
        }
        // Not backed by a host file descriptor; CloseHandle still accepts it.
        return AllocateHandle(-1, false);
    }

    // BOOL WINAPI EnumProcessModules(HANDLE hProcess, HMODULE* lphModule,
    //                                DWORD cb, LPDWORD lpcbNeeded).
    extern "C" int __attribute__((stdcall)) Shim_EnumProcessModules(
        const uint32_t, const uint32_t modules, const uint32_t byteCount,
        const uint32_t needed)
    {
        if (!needed)
            return 0;

        uint32_t* const bytes = reinterpret_cast<uint32_t*>(
            static_cast<uintptr_t>(needed));
        if (modules && byteCount >= sizeof(uint32_t))
        {
            *reinterpret_cast<uint32_t*>(static_cast<uintptr_t>(modules))
                = g_ImageBase;
            *bytes = sizeof(uint32_t);
        }
        else
            *bytes = 0;
        return 1;
    }

    uint32_t CopyString(const std::string& text, const uint32_t destination,
                        const uint32_t size)
    {
        if (!destination || !size)
            return 0;
        char* const out = reinterpret_cast<char*>(static_cast<uintptr_t>(destination));
        const size_t copied = text.size() < size - 1 ? text.size() : size - 1;
        std::memcpy(out, text.data(), copied);
        out[copied] = 0;
        return static_cast<uint32_t>(copied);
    }

    // The compatibility layer presents the host filesystem as drive C:, so a
    // Windows path and a host path differ only by the prefix and separators.
    std::string HostToWindowsPath(const std::string& host)
    {
        std::string path = "C:";
        for (const char ch : host)
            path.push_back(ch == '/' ? '\\' : ch);
        return path;
    }

    std::string WindowsToHostPath(const std::string& windows)
    {
        std::string path = windows;
        if (path.size() >= 2 && path[1] == ':')
            path.erase(0, 2);
        for (char& ch : path)
            if (ch == '\\')
                ch = '/';
        return path.empty() ? "/" : path;
    }

    // UINT WINAPI SetErrorMode(UINT uMode).
    extern "C" uint32_t __attribute__((stdcall)) Shim_SetErrorMode(const uint32_t mode)
    {
        static uint32_t currentMode = 0;
        const uint32_t previous = currentMode;
        currentMode = mode;
        return previous;
    }

    // DWORD WINAPI GetLogicalDrives(void).
    extern "C" uint32_t __attribute__((stdcall)) Shim_GetLogicalDrives()
    {
        return 1u << 2; // Only C: exists.
    }

    // UINT WINAPI GetDriveTypeA(LPCSTR lpRootPathName).
    extern "C" uint32_t __attribute__((stdcall)) Shim_GetDriveTypeA(const char* root)
    {
        if (!root || !root[0] || root[1] != ':')
            return 1; // DRIVE_NO_ROOT_DIR
        const char drive = static_cast<char>(std::toupper(static_cast<unsigned char>(root[0])));
        return drive == 'C' ? 3 : 1; // DRIVE_FIXED for C:, otherwise no root.
    }

    // HRESULT WINAPI CoInitialize(LPVOID pvReserved).
    extern "C" int32_t __attribute__((stdcall)) Shim_CoInitialize(const uint32_t)
    {
        return 0; // S_OK
    }

    // HRESULT WINAPI CoInitializeEx(LPVOID pvReserved, DWORD dwCoInit).
    extern "C" int32_t __attribute__((stdcall)) Shim_CoInitializeEx(
        const uint32_t, const uint32_t)
    {
        return 0; // S_OK
    }

    // void WINAPI CoUninitialize(void).
    extern "C" void __attribute__((stdcall)) Shim_CoUninitialize()
    {
    }

    // DWORD WINAPI GetFileAttributesA(LPCSTR lpFileName).
    extern "C" uint32_t __attribute__((stdcall)) Shim_GetFileAttributesA(
        const char* name)
    {
        if (!name)
            return 0xFFFFFFFFu;

        const std::string host = WindowsToHostPath(name);
        struct stat info = {};
        if (stat(host.c_str(), &info) != 0)
            return 0xFFFFFFFFu; // INVALID_FILE_ATTRIBUTES

        uint32_t attributes = 0;
        if (S_ISDIR(info.st_mode))
            attributes |= 0x10; // FILE_ATTRIBUTE_DIRECTORY
        else
            attributes |= 0x20; // FILE_ATTRIBUTE_ARCHIVE
        if (!(info.st_mode & S_IWUSR))
            attributes |= 0x01; // FILE_ATTRIBUTE_READONLY
        if (!attributes)
            attributes = 0x80; // FILE_ATTRIBUTE_NORMAL
        return attributes;
    }

    // void WINAPI OutputDebugStringA(LPCSTR lpOutputString).
    extern "C" void __attribute__((stdcall)) Shim_OutputDebugStringA(const char* text)
    {
        if (!text)
            return;
        std::fputs(text, stderr);
        std::fflush(stderr);
    }

    // HICON WINAPI LoadIconA(HINSTANCE hInstance, LPCSTR lpIconName).
    extern "C" uint32_t __attribute__((stdcall)) Shim_LoadIconA(
        const uint32_t, const char*)
    {
        // No icon resources are exposed yet; a non-null pseudo handle keeps
        // window creation code moving.
        return 0x00010001u;
    }

    // HGDIOBJ WINAPI GetStockObject(int i).
    extern "C" uint32_t __attribute__((stdcall)) Shim_GetStockObject(const int32_t index)
    {
        // Stock objects are opaque; distinct non-null values are enough until
        // GDI drawing is actually needed.
        return 0x00100000u + static_cast<uint32_t>(index);
    }

    // --- Windows and messages ---------------------------------------------
    // Windows are bookkeeping-only objects here: the original game code gets
    // stable HWNDs, its window procedures are called, and a synthetic message
    // pump keeps its main loop running. Actual presentation will go through
    // the Direct3D layer.
    struct WindowClassInfo
    {
        std::string name;
        uint32_t wndProc;
        uint32_t instance;
        uint32_t cursor;
        uint32_t icon;
        uint32_t background;
        uint16_t atom;
    };

    struct WindowInfo
    {
        uint32_t handle;
        uint32_t wndProc;
        std::string className;
        std::string title;
        int32_t x, y, width, height;
        uint32_t style;
        bool visible;
    };

    struct WinMessage
    {
        uint32_t hwnd;
        uint32_t message;
        uint32_t wParam;
        uint32_t lParam;
        uint32_t time;
        int32_t x, y;
    };

    std::vector<WindowClassInfo>& WindowClasses()
    {
        static std::vector<WindowClassInfo> classes;
        return classes;
    }

    std::vector<WindowInfo>& Windows()
    {
        static std::vector<WindowInfo> windows;
        return windows;
    }

    std::deque<WinMessage>& MessageQueue()
    {
        static std::deque<WinMessage> queue;
        return queue;
    }

    uint32_t g_NextAtom = 0xC000;
    uint32_t g_NextWindow = 0x00010000;
    bool g_QuitRequested = false;

    WindowClassInfo* FindWindowClass(const uint32_t name)
    {
        for (WindowClassInfo& info : WindowClasses())
        {
            if (name < 0x10000)
            {
                if (info.atom == name)
                    return &info;
            }
            else if (strcasecmp(info.name.c_str(),
                               reinterpret_cast<const char*>(static_cast<uintptr_t>(name))) == 0)
                return &info;
        }
        return nullptr;
    }

    WindowInfo* FindWindow(const uint32_t handle)
    {
        for (WindowInfo& window : Windows())
            if (window.handle == handle)
                return &window;
        return nullptr;
    }

    uint32_t CallWindowProc(const uint32_t proc, const uint32_t hwnd,
                            const uint32_t message, const uint32_t wParam,
                            const uint32_t lParam)
    {
        if (!proc)
            return 0;
        using WndProc = uint32_t (__attribute__((stdcall)) *)(
            uint32_t, uint32_t, uint32_t, uint32_t);
        return reinterpret_cast<WndProc>(static_cast<uintptr_t>(proc))(
            hwnd, message, wParam, lParam);
    }

    // ATOM WINAPI RegisterClassA(const WNDCLASSA* lpWndClass).
    extern "C" uint16_t __attribute__((stdcall)) Shim_RegisterClassA(
        const uint32_t address)
    {
        if (!address)
            return 0;
        const uint8_t* const data = reinterpret_cast<const uint8_t*>(
            static_cast<uintptr_t>(address));
        WindowClassInfo info;
        info.name = reinterpret_cast<const char*>(
            static_cast<uintptr_t>(*reinterpret_cast<const uint32_t*>(data + 36)));
        info.wndProc = *reinterpret_cast<const uint32_t*>(data + 4);
        info.instance = *reinterpret_cast<const uint32_t*>(data + 16);
        info.icon = *reinterpret_cast<const uint32_t*>(data + 20);
        info.cursor = *reinterpret_cast<const uint32_t*>(data + 24);
        info.background = *reinterpret_cast<const uint32_t*>(data + 28);
        info.atom = static_cast<uint16_t>(g_NextAtom++);
        WindowClasses().push_back(info);
        return info.atom;
    }

    // HWND WINAPI CreateWindowExA(DWORD, LPCSTR, LPCSTR, DWORD, int, int, int,
    //   int, HWND, HMENU, HINSTANCE, LPVOID).
    extern "C" uint32_t __attribute__((stdcall)) Shim_CreateWindowExA(
        const uint32_t exStyle, const uint32_t className, const uint32_t windowName,
        const uint32_t style, const int32_t x, const int32_t y,
        const int32_t width, const int32_t height, const uint32_t parent,
        const uint32_t menu, const uint32_t instance, const uint32_t param)
    {
        WindowClassInfo* const windowClass = FindWindowClass(className);
        if (!windowClass)
        {
            WriteLastError(1410); // ERROR_CLASS_DOES_NOT_EXIST
            return 0;
        }

        WindowInfo window;
        window.handle = g_NextWindow++;
        window.wndProc = windowClass->wndProc;
        window.className = windowClass->name;
        window.title = windowName
            ? reinterpret_cast<const char*>(static_cast<uintptr_t>(windowName))
            : std::string();
        window.x = x;
        window.y = y;
        window.width = width;
        window.height = height;
        window.style = style;
        window.visible = false;
        Windows().push_back(window);

        // Real Windows sends WM_NCCREATE and WM_CREATE before returning. The
        // engine's window procedure expects that, so recreate a CREATESTRUCTA
        // on our stack and dispatch it.
        if (window.wndProc)
        {
            struct CreateStructA
            {
                uint32_t createParams;
                uint32_t instance;
                uint32_t menu;
                uint32_t parent;
                int32_t height;
                int32_t width;
                int32_t y;
                int32_t x;
                uint32_t style;
                uint32_t name;
                uint32_t className;
                uint32_t exStyle;
            } create = {};
            create.createParams = param;
            create.instance = instance;
            create.menu = menu;
            create.parent = parent;
            create.height = height;
            create.width = width;
            create.y = y;
            create.x = x;
            create.style = style;
            create.name = windowName;
            create.className = className;
            create.exStyle = exStyle;

            const uint32_t result = CallWindowProc(window.wndProc, window.handle,
                0x0001 /* WM_CREATE */, 0,
                static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&create)));
            if (static_cast<int32_t>(result) == -1)
            {
                Windows().pop_back();
                return 0;
            }
        }

        return window.handle;
    }

    // BOOL WINAPI ShowWindow(HWND hWnd, int nCmdShow).
    extern "C" int __attribute__((stdcall)) Shim_ShowWindow(
        const uint32_t handle, const int32_t command)
    {
        WindowInfo* const window = FindWindow(handle);
        if (!window)
            return 0;
        const bool previous = window->visible;
        window->visible = command != 0; // SW_HIDE == 0
        return previous ? 1 : 0;
    }

    // BOOL WINAPI UpdateWindow(HWND hWnd).
    extern "C" int __attribute__((stdcall)) Shim_UpdateWindow(const uint32_t)
    {
        return 1;
    }

    // BOOL WINAPI DestroyWindow(HWND hWnd).
    extern "C" int __attribute__((stdcall)) Shim_DestroyWindow(const uint32_t handle)
    {
        std::vector<WindowInfo>& windows = Windows();
        for (auto it = windows.begin(); it != windows.end(); ++it)
        {
            if (it->handle == handle)
            {
                const uint32_t proc = it->wndProc;
                windows.erase(it);
                CallWindowProc(proc, handle, 0x0002 /* WM_DESTROY */, 0, 0);
                return 1;
            }
        }
        return 0;
    }

    // void WINAPI PostQuitMessage(int nExitCode).
    extern "C" void __attribute__((stdcall)) Shim_PostQuitMessage(const int32_t)
    {
        g_QuitRequested = true;
    }

    // LRESULT WINAPI DefWindowProcA(HWND, UINT, WPARAM, LPARAM).
    extern "C" uint32_t __attribute__((stdcall)) Shim_DefWindowProcA(
        const uint32_t hwnd, const uint32_t message, const uint32_t,
        const uint32_t)
    {
        switch (message)
        {
        case 0x0010: // WM_CLOSE
            Shim_DestroyWindow(hwnd);
            break;
        case 0x0002: // WM_DESTROY
            Shim_PostQuitMessage(0);
            break;
        default:
            break;
        }
        return 0;
    }

    // BOOL WINAPI GetClientRect(HWND hWnd, LPRECT lpRect).
    extern "C" int __attribute__((stdcall)) Shim_GetClientRect(
        const uint32_t handle, const uint32_t rect)
    {
        const WindowInfo* const window = FindWindow(handle);
        if (!window || !rect)
            return 0;
        int32_t* const out = reinterpret_cast<int32_t*>(static_cast<uintptr_t>(rect));
        out[0] = 0;
        out[1] = 0;
        out[2] = window->width;
        out[3] = window->height;
        return 1;
    }

    // BOOL WINAPI GetWindowRect(HWND hWnd, LPRECT lpRect).
    extern "C" int __attribute__((stdcall)) Shim_GetWindowRect(
        const uint32_t handle, const uint32_t rect)
    {
        const WindowInfo* const window = FindWindow(handle);
        if (!window || !rect)
            return 0;
        int32_t* const out = reinterpret_cast<int32_t*>(static_cast<uintptr_t>(rect));
        out[0] = window->x;
        out[1] = window->y;
        out[2] = window->x + window->width;
        out[3] = window->y + window->height;
        return 1;
    }

    // BOOL WINAPI AdjustWindowRect(LPRECT lpRect, DWORD dwStyle, BOOL bMenu).
    extern "C" int __attribute__((stdcall)) Shim_AdjustWindowRect(
        const uint32_t rect, const uint32_t, const int32_t)
    {
        if (!rect)
            return 0;
        int32_t* const out = reinterpret_cast<int32_t*>(static_cast<uintptr_t>(rect));
        const int32_t border = 4;
        out[0] -= border;
        out[1] -= border + 19;
        out[2] += border;
        out[3] += border;
        return 1;
    }

    // BOOL WINAPI PeekMessageA(LPMSG lpMsg, HWND hWnd, UINT wMsgFilterMin,
    //                          UINT wMsgFilterMax, UINT wRemoveMsg).
    extern "C" int __attribute__((stdcall)) Shim_PeekMessageA(
        const uint32_t message, const uint32_t, const uint32_t,
        const uint32_t, const uint32_t)
    {
        if (!message)
            return 0;
        std::deque<WinMessage>& queue = MessageQueue();
        if (queue.empty())
        {
            if (g_QuitRequested)
            {
                g_QuitRequested = false;
                WinMessage quit = {};
                quit.message = 0x0012; // WM_QUIT
                queue.push_back(quit);
            }
            else
                return 0;
        }

        const WinMessage& front = queue.front();
        std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(message)),
                    &front, sizeof(front));
        queue.pop_front();
        return 1;
    }

    // BOOL WINAPI GetMessageA(LPMSG, HWND, UINT, UINT).
    extern "C" int32_t __attribute__((stdcall)) Shim_GetMessageA(
        const uint32_t message, const uint32_t, const uint32_t, const uint32_t)
    {
        if (!message)
            return -1;
        std::deque<WinMessage>& queue = MessageQueue();
        if (queue.empty())
        {
            if (g_QuitRequested)
            {
                g_QuitRequested = false;
                WinMessage quit = {};
                quit.message = 0x0012; // WM_QUIT
                queue.push_back(quit);
            }
            else
            {
                // Keep the loop alive instead of blocking: deliver a no-op
                // message for the first window, or wait if there is none.
                const std::vector<WindowInfo>& windows = Windows();
                if (windows.empty())
                    return 0;
                WinMessage idle = {};
                idle.hwnd = windows.front().handle;
                idle.message = 0x0000; // WM_NULL
                queue.push_back(idle);
            }
        }

        const WinMessage& front = queue.front();
        std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(message)),
                    &front, sizeof(front));
        const bool quit = front.message == 0x0012;
        queue.pop_front();
        return quit ? 0 : 1;
    }

    // BOOL WINAPI TranslateMessage(const MSG* lpMsg).
    extern "C" int __attribute__((stdcall)) Shim_TranslateMessage(const uint32_t)
    {
        return 0;
    }

    // LRESULT WINAPI DispatchMessageA(const MSG* lpMsg).
    extern "C" uint32_t __attribute__((stdcall)) Shim_DispatchMessageA(
        const uint32_t address)
    {
        if (!address)
            return 0;
        const WinMessage* const message = reinterpret_cast<const WinMessage*>(
            static_cast<uintptr_t>(address));
        const WindowInfo* const window = FindWindow(message->hwnd);
        if (window)
            return CallWindowProc(window->wndProc, message->hwnd, message->message,
                                  message->wParam, message->lParam);
        return Shim_DefWindowProcA(message->hwnd, message->message,
                                   message->wParam, message->lParam);
    }

    // BOOL WINAPI GlobalMemoryStatusEx(LPMEMORYSTATUSEX lpBuffer).
    extern "C" int __attribute__((stdcall)) Shim_GlobalMemoryStatusEx(
        const uint32_t address)
    {
        if (!address)
            return 0;
        uint8_t* const out = reinterpret_cast<uint8_t*>(
            static_cast<uintptr_t>(address));
        const uint32_t length = *reinterpret_cast<uint32_t*>(out);
        if (length < 64)
            return 0;

        struct sysinfo info = {};
        sysinfo(&info);
        const uint64_t unit = info.mem_unit ? info.mem_unit : 1;
        const uint64_t total = static_cast<uint64_t>(info.totalram) * unit;
        const uint64_t available = static_cast<uint64_t>(info.freeram) * unit;

        const uint32_t load = total
            ? static_cast<uint32_t>((total - available) * 100 / total) : 0;
        const uint64_t totalVirtual = 0x7FFFFFFFull;
        const uint64_t availableVirtual = 0x7FFFFFFFull;

        std::memcpy(out + 4, &load, sizeof(load));
        std::memcpy(out + 8, &total, sizeof(total));                 // ullTotalPhys
        std::memcpy(out + 16, &available, sizeof(available));        // ullAvailPhys
        std::memcpy(out + 24, &total, sizeof(total));                // ullTotalPageFile
        std::memcpy(out + 32, &available, sizeof(available));        // ullAvailPageFile
        std::memcpy(out + 40, &totalVirtual, sizeof(totalVirtual));  // ullTotalVirtual
        std::memcpy(out + 48, &availableVirtual, sizeof(availableVirtual));
        const uint64_t extended = 0;
        std::memcpy(out + 56, &extended, sizeof(extended));
        return 1;
    }


    //                                   PVOID pvParam, UINT fWinIni).
    extern "C" int __attribute__((stdcall)) Shim_SystemParametersInfoA(
        const uint32_t action, const uint32_t param, const uint32_t value,
        const uint32_t)
    {
        if (action == 0x0030 && value) // SPI_GETWORKAREA
        {
            int32_t* const rect = reinterpret_cast<int32_t*>(
                static_cast<uintptr_t>(value));
            rect[0] = 0;
            rect[1] = 0;
            rect[2] = 1024;
            rect[3] = 768;
            return 1;
        }
        // Getters fill caller-sized buffers; zeroing them avoids handing the
        // engine uninitialised stack data. Setters are accepted silently.
        if (action < 0x1000 && value && param && param <= 1024)
            std::memset(reinterpret_cast<void*>(static_cast<uintptr_t>(value)), 0, param);
        return 1;
    }


    extern "C" uint32_t __attribute__((stdcall)) Shim_LoadCursorA(
        const uint32_t, const uint32_t)
    {
        return 0x00010002u;
    }

    // HCURSOR WINAPI SetCursor(HCURSOR hCursor).
    extern "C" uint32_t __attribute__((stdcall)) Shim_SetCursor(const uint32_t cursor)
    {
        static uint32_t current = 0;
        const uint32_t previous = current;
        current = cursor;
        return previous;
    }

    // int WINAPI ShowCursor(BOOL bShow).
    extern "C" int32_t __attribute__((stdcall)) Shim_ShowCursor(const int32_t show)
    {
        static int32_t count = 0;
        count += show ? 1 : -1;
        return count;
    }

    // HWND WINAPI SetFocus(HWND hWnd).
    extern "C" uint32_t __attribute__((stdcall)) Shim_SetFocus(const uint32_t hwnd)
    {
        static uint32_t focus = 0;
        const uint32_t previous = focus;
        focus = hwnd;
        return previous;
    }

    // HWND WINAPI GetFocus(void).
    extern "C" uint32_t __attribute__((stdcall)) Shim_GetFocus()
    {
        return 0;
    }

    // BOOL WINAPI SetForegroundWindow(HWND hWnd).
    extern "C" int __attribute__((stdcall)) Shim_SetForegroundWindow(const uint32_t)
    {
        return 1;
    }

    // BOOL WINAPI SetWindowTextA(HWND, LPCSTR).
    extern "C" int __attribute__((stdcall)) Shim_SetWindowTextA(
        const uint32_t handle, const char* text)
    {
        WindowInfo* const window = FindWindow(handle);
        if (!window)
            return 0;
        window->title = text ? text : "";
        return 1;
    }

    // int WINAPI GetSystemMetrics(int nIndex).
    extern "C" int32_t __attribute__((stdcall)) Shim_GetSystemMetrics(const int32_t index)
    {
        switch (index)
        {
        case 0: return 1024;  // SM_CXSCREEN
        case 1: return 768;   // SM_CYSCREEN
        case 4: return 19;    // SM_CYCAPTION
        case 11: return 32;   // SM_CXICON
        case 12: return 32;   // SM_CYICON
        case 13: return 32;   // SM_CXCURSOR
        case 14: return 32;   // SM_CYCURSOR
        case 15: return 19;   // SM_CYMENU
        case 16: return 1024; // SM_CXFULLSCREEN
        case 17: return 768;  // SM_CYFULLSCREEN
        case 19: return 1;    // SM_MOUSEPRESENT
        case 2: case 3: case 9: case 10: case 20: case 21: return 17; // scrollbars
        default: return 0;
        }
    }

    // int WINAPI MessageBoxA(HWND, LPCSTR, LPCSTR, UINT).
    extern "C" int32_t __attribute__((stdcall)) Shim_MessageBoxA(
        const uint32_t, const char* text, const char* caption, const uint32_t)
    {
        std::fprintf(stderr, "MessageBox: [%s] %s\n", caption ? caption : "",
                     text ? text : "");
        std::fflush(stderr);
        return 1; // IDOK
    }

    // --- Registry ----------------------------------------------------------
    // A tiny in-memory registry. Keys are identified by full path strings;
    // handles are pointers to those strings, while the predefined root keys
    // keep their Windows constant values.
    struct RegValue
    {
        uint32_t type;
        std::vector<uint8_t> data;
    };

    using RegKey = std::map<std::string, RegValue>;
    std::map<std::string, RegKey>& Registry()
    {
        static std::map<std::string, RegKey> registry;
        return registry;
    }

    const char* RootName(const uint32_t key)
    {
        switch (key)
        {
        case 0x80000000u: return "HKEY_CLASSES_ROOT";
        case 0x80000001u: return "HKEY_CURRENT_USER";
        case 0x80000002u: return "HKEY_LOCAL_MACHINE";
        case 0x80000003u: return "HKEY_USERS";
        case 0x80000004u: return "HKEY_PERFORMANCE_DATA";
        case 0x80000005u: return "HKEY_CURRENT_CONFIG";
        default: return nullptr;
        }
    }

    std::string KeyPath(const uint32_t key)
    {
        if (const char* const root = RootName(key))
            return root;
        const std::string* const path = reinterpret_cast<const std::string*>(
            static_cast<uintptr_t>(key));
        return path ? *path : std::string();
    }

    // LONG WINAPI RegOpenKeyExA(HKEY, LPCSTR, DWORD, REGSAM, PHKEY).
    extern "C" int32_t __attribute__((stdcall)) Shim_RegOpenKeyExA(
        const uint32_t key, const char* subKey, const uint32_t, const uint32_t,
        const uint32_t result)
    {
        if (!result)
            return 87; // ERROR_INVALID_PARAMETER

        std::string path = KeyPath(key);
        if (subKey && *subKey)
            path += std::string("\\") + subKey;

        std::string* const handle = new std::string(path);
        *reinterpret_cast<uint32_t*>(static_cast<uintptr_t>(result))
            = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(handle));
        return 0; // ERROR_SUCCESS
    }

    // LONG WINAPI RegCreateKeyExA(HKEY, LPCSTR, DWORD, LPSTR, DWORD, REGSAM,
    //                             LPSECURITY_ATTRIBUTES, PHKEY, LPDWORD).
    extern "C" int32_t __attribute__((stdcall)) Shim_RegCreateKeyExA(
        const uint32_t key, const char* subKey, const uint32_t, const char*,
        const uint32_t, const uint32_t, const uint32_t, const uint32_t result,
        const uint32_t disposition)
    {
        if (!result)
            return 87; // ERROR_INVALID_PARAMETER

        std::string path = KeyPath(key);
        if (subKey && *subKey)
            path += std::string("\\") + subKey;

        const bool existed = Registry().count(path) != 0;
        Registry()[path];

        std::string* const handle = new std::string(path);
        *reinterpret_cast<uint32_t*>(static_cast<uintptr_t>(result))
            = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(handle));
        if (disposition)
            *reinterpret_cast<uint32_t*>(static_cast<uintptr_t>(disposition))
                = existed ? 2 : 1; // REG_OPENED_EXISTING_KEY : REG_CREATED_NEW_KEY
        return 0; // ERROR_SUCCESS
    }

    // LONG WINAPI RegCloseKey(HKEY hKey).
    extern "C" int32_t __attribute__((stdcall)) Shim_RegCloseKey(const uint32_t key)
    {
        if (!RootName(key))
            delete reinterpret_cast<std::string*>(static_cast<uintptr_t>(key));
        return 0;
    }

    // LONG WINAPI RegQueryValueExA(HKEY, LPCSTR, LPDWORD, LPDWORD, LPBYTE,
    //                              LPDWORD).
    extern "C" int32_t __attribute__((stdcall)) Shim_RegQueryValueExA(
        const uint32_t key, const char* valueName, const uint32_t,
        const uint32_t type, const uint32_t data, const uint32_t size)
    {
        const std::string path = KeyPath(key);
        auto keyIt = Registry().find(path);
        if (keyIt == Registry().end())
            return 2; // ERROR_FILE_NOT_FOUND

        const std::string name = valueName ? valueName : std::string();
        auto valueIt = keyIt->second.find(name);
        if (valueIt == keyIt->second.end())
            return 2; // ERROR_FILE_NOT_FOUND

        const RegValue& value = valueIt->second;
        if (type)
            *reinterpret_cast<uint32_t*>(static_cast<uintptr_t>(type)) = value.type;
        if (size)
        {
            uint32_t* const length = reinterpret_cast<uint32_t*>(
                static_cast<uintptr_t>(size));
            if (!data)
            {
                *length = static_cast<uint32_t>(value.data.size());
                return 0;
            }
            if (*length < value.data.size())
            {
                *length = static_cast<uint32_t>(value.data.size());
                return 234; // ERROR_MORE_DATA
            }
            std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(data)),
                        value.data.data(), value.data.size());
            *length = static_cast<uint32_t>(value.data.size());
        }
        return 0;
    }

    // LONG WINAPI RegSetValueExA(HKEY, LPCSTR, DWORD, DWORD, const BYTE*, DWORD).
    extern "C" int32_t __attribute__((stdcall)) Shim_RegSetValueExA(
        const uint32_t key, const char* valueName, const uint32_t,
        const uint32_t type, const uint32_t data, const uint32_t size)
    {
        const std::string path = KeyPath(key);
        RegValue& value = Registry()[path][valueName ? valueName : std::string()];
        value.type = type;
        value.data.assign(
            reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(data)),
            reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(data)) + size);
        return 0;
    }

    // DWORD WINAPI GetCurrentDirectoryA(DWORD nBufferLength, LPSTR lpBuffer).
    extern "C" uint32_t __attribute__((stdcall)) Shim_GetCurrentDirectoryA(
        const uint32_t length, const uint32_t buffer)
    {
        char host[4096];
        if (!getcwd(host, sizeof(host)))
            return 0;

        const std::string path = HostToWindowsPath(host);
        const uint32_t needed = static_cast<uint32_t>(path.size() + 1);
        if (!buffer || length < needed)
            return needed;

        char* const out = reinterpret_cast<char*>(static_cast<uintptr_t>(buffer));
        std::memcpy(out, path.data(), path.size());
        out[path.size()] = 0;
        return static_cast<uint32_t>(path.size());
    }

    // DWORD WINAPI GetModuleBaseNameA(HANDLE, HMODULE, LPSTR, DWORD).
    extern "C" uint32_t __attribute__((stdcall)) Shim_GetModuleBaseNameA(
        const uint32_t, const uint32_t module, const uint32_t name,
        const uint32_t size)
    {
        const char* const moduleName = FindModuleName(module);
        if (!moduleName)
        {
            WriteLastError(87); // ERROR_INVALID_PARAMETER
            return 0;
        }
        return CopyString(moduleName, name, size);
    }

    // DWORD WINAPI GetModuleFileNameExA(HANDLE, HMODULE, LPSTR, DWORD).
    extern "C" uint32_t __attribute__((stdcall)) Shim_GetModuleFileNameExA(
        const uint32_t, const uint32_t module, const uint32_t name,
        const uint32_t size)
    {
        std::string path;
        if (!module || module == g_ImageBase)
            path = g_ModulePath;
        else
        {
            const char* const moduleName = FindModuleName(module);
            if (!moduleName)
            {
                WriteLastError(87); // ERROR_INVALID_PARAMETER
                return 0;
            }
            path = std::string("C:\\WINDOWS\\system32\\") + moduleName;
        }
        for (char& ch : path)
            if (ch == '/')
                ch = '\\';
        return CopyString(path, name, size);
    }

    // UINT WINAPI GetACP(void).
    extern "C" uint32_t __attribute__((stdcall)) Shim_GetACP()
    {
        return 1252; // Windows-1252, the usual Western ANSI code page.
    }

    // UINT WINAPI GetOEMCP(void).
    extern "C" uint32_t __attribute__((stdcall)) Shim_GetOEMCP()
    {
        return 437;
    }

    struct CpInfo
    {
        uint32_t maxCharSize;
        uint8_t defaultChar[2];
        uint8_t leadByte[12];
    };

    // BOOL WINAPI GetCPInfo(UINT CodePage, LPCPINFO lpCPInfo).
    extern "C" int __attribute__((stdcall)) Shim_GetCPInfo(
        const uint32_t codePage, CpInfo* info)
    {
        if (!info)
            return 0;

        std::memset(info, 0, sizeof(CpInfo));
        if (codePage == 65001) // CP_UTF8
            info->maxCharSize = 4;
        else if (codePage == 932 || codePage == 936 || codePage == 949 ||
                 codePage == 950)
            info->maxCharSize = 2;
        else
            info->maxCharSize = 1;
        info->defaultChar[0] = '?';
        return 1;
    }

    // Character-type bit flags from Winnls.h (CT_CTYPE1).
    constexpr uint16_t kC1Upper = 0x0001;
    constexpr uint16_t kC1Lower = 0x0002;
    constexpr uint16_t kC1Digit = 0x0004;
    constexpr uint16_t kC1Space = 0x0008;
    constexpr uint16_t kC1Punct = 0x0010;
    constexpr uint16_t kC1Cntrl = 0x0020;
    constexpr uint16_t kC1Blank = 0x0040;
    constexpr uint16_t kC1Xdigit = 0x0080;
    constexpr uint16_t kC1Alpha = 0x0100;
    constexpr uint16_t kC1Defined = 0x0200;

    uint16_t ClassifyWide(const uint16_t code)
    {
        const wint_t ch = static_cast<wint_t>(code);
        uint16_t type = kC1Defined;
        if (iswupper(ch)) type |= kC1Upper | kC1Alpha;
        if (iswlower(ch)) type |= kC1Lower | kC1Alpha;
        if (iswdigit(ch)) type |= kC1Digit;
        if (iswspace(ch)) type |= kC1Space;
        if (iswpunct(ch)) type |= kC1Punct;
        if (iswcntrl(ch)) type |= kC1Cntrl;
        if (code == ' ' || code == '\t') type |= kC1Blank;
        if (iswxdigit(ch)) type |= kC1Xdigit;
        return type;
    }

    // BOOL WINAPI GetStringTypeW(DWORD dwInfoType, LPCWSTR lpSrcStr,
    //                            int cchSrc, LPWORD lpCharType).
    extern "C" int __attribute__((stdcall)) Shim_GetStringTypeW(
        const uint32_t infoType, const uint32_t source, const int32_t sourceCount,
        const uint32_t charTypes)
    {
        if (!source || !charTypes)
            return 0;

        const uint16_t* const text = reinterpret_cast<const uint16_t*>(
            static_cast<uintptr_t>(source));
        uint16_t* const types = reinterpret_cast<uint16_t*>(
            static_cast<uintptr_t>(charTypes));
        const int32_t length = sourceCount < 0
            ? [&] { int32_t n = 0; while (text[n]) ++n; return n; }()
            : sourceCount;

        for (int32_t i = 0; i < length; ++i)
        {
            if (infoType == 1) // CT_CTYPE1
                types[i] = ClassifyWide(text[i]);
            else
                types[i] = 0;
        }
        return 1;
    }

    // int WINAPI LCMapStringW(LCID, DWORD dwMapFlags, LPCWSTR, int,
    //                         LPWSTR, int).
    extern "C" int32_t __attribute__((stdcall)) Shim_LCMapStringW(
        const uint32_t, const uint32_t flags, const uint32_t source,
        const int32_t sourceCount, const uint32_t destination,
        const int32_t destinationCount)
    {
        if (!source || sourceCount == 0)
            return 0;

        const uint16_t* const text = reinterpret_cast<const uint16_t*>(
            static_cast<uintptr_t>(source));
        int32_t length = sourceCount;
        if (length < 0)
        {
            length = 0;
            while (text[length])
                ++length;
            ++length; // include the terminator, as Windows does
        }

        std::vector<uint16_t> mapped(static_cast<size_t>(length));
        for (int32_t i = 0; i < length; ++i)
        {
            if (text[i] == 0)
                mapped[i] = 0;
            else if (flags & 0x0400) // LCMAP_UPPERCASE
                mapped[i] = static_cast<uint16_t>(towupper(text[i]));
            else if (flags & 0x0100) // LCMAP_LOWERCASE
                mapped[i] = static_cast<uint16_t>(towlower(text[i]));
            else
                mapped[i] = text[i];
        }

        if (destinationCount == 0)
            return length;
        if (destinationCount < length)
        {
            WriteLastError(122); // ERROR_INSUFFICIENT_BUFFER
            return 0;
        }
        std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(destination)),
                    mapped.data(), mapped.size() * sizeof(uint16_t));
        return length;
    }
}

void SetWin32Runtime(const uint32_t imageBase, const char* moduleName)
{
    g_ImageBase = imageBase;
    g_ModulePath = moduleName ? moduleName : "";
    const char* const base = BaseName(g_ModulePath.c_str());
    g_ModuleName = base;
}

uint32_t Win32ImageBase()
{
    return g_ImageBase;
}

const char* Win32ModuleName()
{
    return g_ModuleName.c_str();
}

const std::vector<Win32Shim>& GetWin32Shims()
{
    static const std::vector<Win32Shim> shims = {
        { "KERNEL32.dll", "GetVersionExA", FunctionAddress(&Shim_GetVersionExA) },
        { "KERNEL32.dll", "GetModuleHandleA", FunctionAddress(&Shim_GetModuleHandleA) },
        { "KERNEL32.dll", "GetModuleFileNameA", FunctionAddress(&Shim_GetModuleFileNameA) },
        { "KERNEL32.dll", "GetProcAddress", FunctionAddress(&Shim_GetProcAddress) },
        { "KERNEL32.dll", "GetLastError", FunctionAddress(&Shim_GetLastError) },
        { "KERNEL32.dll", "SetLastError", FunctionAddress(&Shim_SetLastError) },
        { "KERNEL32.dll", "TlsAlloc", FunctionAddress(&Shim_TlsAlloc) },
        { "KERNEL32.dll", "TlsFree", FunctionAddress(&Shim_TlsFree) },
        { "KERNEL32.dll", "TlsGetValue", FunctionAddress(&Shim_TlsGetValue) },
        { "KERNEL32.dll", "TlsSetValue", FunctionAddress(&Shim_TlsSetValue) },
        { "KERNEL32.dll", "GetCurrentThreadId", FunctionAddress(&Shim_GetCurrentThreadId) },
        { "KERNEL32.dll", "GetStartupInfoA", FunctionAddress(&Shim_GetStartupInfoA) },
        { "KERNEL32.dll", "HeapCreate", FunctionAddress(&Shim_HeapCreate) },
        { "KERNEL32.dll", "HeapDestroy", FunctionAddress(&Shim_HeapDestroy) },
        { "KERNEL32.dll", "GetProcessHeap", FunctionAddress(&Shim_GetProcessHeap) },
        { "KERNEL32.dll", "HeapAlloc", FunctionAddress(&Shim_HeapAlloc) },
        { "KERNEL32.dll", "HeapFree", FunctionAddress(&Shim_HeapFree) },
        { "KERNEL32.dll", "HeapReAlloc", FunctionAddress(&Shim_HeapReAlloc) },
        { "KERNEL32.dll", "HeapSize", FunctionAddress(&Shim_HeapSize) },
        { "KERNEL32.dll", "InitializeCriticalSection", FunctionAddress(&Shim_InitializeCriticalSection) },
        { "KERNEL32.dll", "InitializeCriticalSectionAndSpinCount", FunctionAddress(&Shim_InitializeCriticalSectionAndSpinCount) },
        { "KERNEL32.dll", "EnterCriticalSection", FunctionAddress(&Shim_EnterCriticalSection) },
        { "KERNEL32.dll", "LeaveCriticalSection", FunctionAddress(&Shim_LeaveCriticalSection) },
        { "KERNEL32.dll", "TryEnterCriticalSection", FunctionAddress(&Shim_TryEnterCriticalSection) },
        { "KERNEL32.dll", "DeleteCriticalSection", FunctionAddress(&Shim_DeleteCriticalSection) },
        { "KERNEL32.dll", "GetStdHandle", FunctionAddress(&Shim_GetStdHandle) },
        { "KERNEL32.dll", "CloseHandle", FunctionAddress(&Shim_CloseHandle) },
        { "KERNEL32.dll", "WriteFile", FunctionAddress(&Shim_WriteFile) },
        { "KERNEL32.dll", "ReadFile", FunctionAddress(&Shim_ReadFile) },
        { "KERNEL32.dll", "GetFileType", FunctionAddress(&Shim_GetFileType) },
        { "KERNEL32.dll", "SetHandleCount", FunctionAddress(&Shim_SetHandleCount) },
        { "KERNEL32.dll", "GetCommandLineA", FunctionAddress(&Shim_GetCommandLineA) },
        { "KERNEL32.dll", "GetEnvironmentStringsW", FunctionAddress(&Shim_GetEnvironmentStringsW) },
        { "KERNEL32.dll", "GetEnvironmentStrings", FunctionAddress(&Shim_GetEnvironmentStrings) },
        { "KERNEL32.dll", "FreeEnvironmentStringsW", FunctionAddress(&Shim_FreeEnvironmentStringsW) },
        { "KERNEL32.dll", "FreeEnvironmentStringsA", FunctionAddress(&Shim_FreeEnvironmentStringsA) },
        { "KERNEL32.dll", "WideCharToMultiByte", FunctionAddress(&Shim_WideCharToMultiByte) },
        { "KERNEL32.dll", "MultiByteToWideChar", FunctionAddress(&Shim_MultiByteToWideChar) },
        { "KERNEL32.dll", "GetACP", FunctionAddress(&Shim_GetACP) },
        { "KERNEL32.dll", "GetOEMCP", FunctionAddress(&Shim_GetOEMCP) },
        { "KERNEL32.dll", "GetCPInfo", FunctionAddress(&Shim_GetCPInfo) },
        { "KERNEL32.dll", "GetStringTypeW", FunctionAddress(&Shim_GetStringTypeW) },
        { "KERNEL32.dll", "LCMapStringW", FunctionAddress(&Shim_LCMapStringW) },
        { "KERNEL32.dll", "SetUnhandledExceptionFilter", FunctionAddress(&Shim_SetUnhandledExceptionFilter) },
        { "KERNEL32.dll", "GetSystemTimeAsFileTime", FunctionAddress(&Shim_GetSystemTimeAsFileTime) },
        { "KERNEL32.dll", "GetSystemTime", FunctionAddress(&Shim_GetSystemTime) },
        { "KERNEL32.dll", "GetLocalTime", FunctionAddress(&Shim_GetLocalTime) },
        { "KERNEL32.dll", "GetTickCount", FunctionAddress(&Shim_GetTickCount) },
        { "KERNEL32.dll", "QueryPerformanceCounter", FunctionAddress(&Shim_QueryPerformanceCounter) },
        { "KERNEL32.dll", "QueryPerformanceFrequency", FunctionAddress(&Shim_QueryPerformanceFrequency) },
        { "KERNEL32.dll", "Sleep", FunctionAddress(&Shim_Sleep) },
        { "KERNEL32.dll", "GetCurrentProcessId", FunctionAddress(&Shim_GetCurrentProcessId) },
        { "KERNEL32.dll", "GetCurrentProcess", FunctionAddress(&Shim_GetCurrentProcess) },
        { "KERNEL32.dll", "GetCurrentDirectoryA", FunctionAddress(&Shim_GetCurrentDirectoryA) },
        { "KERNEL32.dll", "SetErrorMode", FunctionAddress(&Shim_SetErrorMode) },
        { "KERNEL32.dll", "GetLogicalDrives", FunctionAddress(&Shim_GetLogicalDrives) },
        { "KERNEL32.dll", "GetDriveTypeA", FunctionAddress(&Shim_GetDriveTypeA) },
        { "KERNEL32.dll", "GlobalMemoryStatusEx", FunctionAddress(&Shim_GlobalMemoryStatusEx) },
        { "ole32.dll", "CoInitialize", FunctionAddress(&Shim_CoInitialize) },
        { "ole32.dll", "CoInitializeEx", FunctionAddress(&Shim_CoInitializeEx) },
        { "ole32.dll", "CoUninitialize", FunctionAddress(&Shim_CoUninitialize) },
        { "KERNEL32.dll", "GetFileAttributesA", FunctionAddress(&Shim_GetFileAttributesA) },
        { "ADVAPI32.dll", "RegOpenKeyExA", FunctionAddress(&Shim_RegOpenKeyExA) },
        { "ADVAPI32.dll", "RegCreateKeyExA", FunctionAddress(&Shim_RegCreateKeyExA) },
        { "ADVAPI32.dll", "RegCloseKey", FunctionAddress(&Shim_RegCloseKey) },
        { "ADVAPI32.dll", "RegQueryValueExA", FunctionAddress(&Shim_RegQueryValueExA) },
        { "ADVAPI32.dll", "RegSetValueExA", FunctionAddress(&Shim_RegSetValueExA) },
        { "KERNEL32.dll", "OutputDebugStringA", FunctionAddress(&Shim_OutputDebugStringA) },
        { "USER32.dll", "LoadIconA", FunctionAddress(&Shim_LoadIconA) },
        { "GDI32.dll", "GetStockObject", FunctionAddress(&Shim_GetStockObject) },
        { "USER32.dll", "RegisterClassA", FunctionAddress(&Shim_RegisterClassA) },
        { "USER32.dll", "CreateWindowExA", FunctionAddress(&Shim_CreateWindowExA) },
        { "USER32.dll", "ShowWindow", FunctionAddress(&Shim_ShowWindow) },
        { "USER32.dll", "UpdateWindow", FunctionAddress(&Shim_UpdateWindow) },
        { "USER32.dll", "DestroyWindow", FunctionAddress(&Shim_DestroyWindow) },
        { "USER32.dll", "PostQuitMessage", FunctionAddress(&Shim_PostQuitMessage) },
        { "USER32.dll", "DefWindowProcA", FunctionAddress(&Shim_DefWindowProcA) },
        { "USER32.dll", "GetClientRect", FunctionAddress(&Shim_GetClientRect) },
        { "USER32.dll", "GetWindowRect", FunctionAddress(&Shim_GetWindowRect) },
        { "USER32.dll", "AdjustWindowRect", FunctionAddress(&Shim_AdjustWindowRect) },
        { "USER32.dll", "PeekMessageA", FunctionAddress(&Shim_PeekMessageA) },
        { "USER32.dll", "GetMessageA", FunctionAddress(&Shim_GetMessageA) },
        { "USER32.dll", "TranslateMessage", FunctionAddress(&Shim_TranslateMessage) },
        { "USER32.dll", "DispatchMessageA", FunctionAddress(&Shim_DispatchMessageA) },
        { "USER32.dll", "LoadCursorA", FunctionAddress(&Shim_LoadCursorA) },
        { "USER32.dll", "SetCursor", FunctionAddress(&Shim_SetCursor) },
        { "USER32.dll", "ShowCursor", FunctionAddress(&Shim_ShowCursor) },
        { "USER32.dll", "SetFocus", FunctionAddress(&Shim_SetFocus) },
        { "USER32.dll", "GetFocus", FunctionAddress(&Shim_GetFocus) },
        { "USER32.dll", "SetForegroundWindow", FunctionAddress(&Shim_SetForegroundWindow) },
        { "USER32.dll", "SetWindowTextA", FunctionAddress(&Shim_SetWindowTextA) },
        { "USER32.dll", "GetSystemMetrics", FunctionAddress(&Shim_GetSystemMetrics) },
        { "USER32.dll", "MessageBoxA", FunctionAddress(&Shim_MessageBoxA) },
        { "USER32.dll", "SystemParametersInfoA", FunctionAddress(&Shim_SystemParametersInfoA) },
        { "PSAPI.DLL", "EnumProcesses", FunctionAddress(&Shim_EnumProcesses) },
        { "KERNEL32.dll", "OpenProcess", FunctionAddress(&Shim_OpenProcess) },
        { "PSAPI.DLL", "EnumProcessModules", FunctionAddress(&Shim_EnumProcessModules) },
        { "PSAPI.DLL", "GetModuleBaseNameA", FunctionAddress(&Shim_GetModuleBaseNameA) },
        { "PSAPI.DLL", "GetModuleFileNameExA", FunctionAddress(&Shim_GetModuleFileNameExA) },
    };
    return shims;
}
