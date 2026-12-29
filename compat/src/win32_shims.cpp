#include "win32_shims.h"
#include "com_shims.h"
#include "executor.h"
#include "sdl_input.h"
#include "win32_paths.h"
#include "win32_file.h"
#include "virtual_memory.h"

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <dirent.h>
#include <pthread.h>
#include <map>
#include <mutex>
#include <string>
#include <strings.h>
#include <sys/mman.h>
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
    struct SyncObject;
    SyncObject* LookupSyncObject(uint32_t handle);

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
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_GetVersionExA(OsVersionInfoA* info)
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
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetModuleHandleA(const char* name)
    {
        if (!name || !*name)
            return g_ImageBase;

        const uint32_t handle = FindModuleHandle(NormalizeModule(name));
        if (handle)
            return handle;

        const uint32_t loaded = CompatGetModuleHandleA(name);
        if (loaded)
            return loaded;

        WriteLastError(126); // ERROR_MOD_NOT_FOUND
        return 0;
    }

    // FARPROC WINAPI GetProcAddress(HMODULE hModule, LPCSTR lpProcName).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetProcAddress(
        const uint32_t handle, const char* name)
    {
        // An ordinal name has its high word zero.
        if (!name)
        {
            WriteLastError(127); // ERROR_PROC_NOT_FOUND
            return 0;
        }

        // Dynamically loaded PE32 modules (for example
        // DieselPowerImplementation.dll) keep their own export tables.
        const uint32_t compat = CompatGetProcAddress(handle, name);
        if (compat)
            return compat;

        const char* const module = FindModuleName(handle);
        if (!module)
        {
            WriteLastError(127); // ERROR_PROC_NOT_FOUND
            return 0;
        }

        const bool byOrdinal = reinterpret_cast<uintptr_t>(name) < 0x10000;
        for (const Win32Shim& shim : GetWin32Shims())
        {
            if (strcasecmp(shim.module, module) != 0)
                continue;
            if (byOrdinal)
            {
                if (shim.ordinal != 0 &&
                    shim.ordinal == static_cast<uint16_t>(reinterpret_cast<uintptr_t>(name)))
                    return static_cast<uint32_t>(
                        reinterpret_cast<uintptr_t>(shim.address));
            }
            else if (std::strcmp(shim.symbol, name) == 0)
            {
                return static_cast<uint32_t>(
                    reinterpret_cast<uintptr_t>(shim.address));
            }
        }

        WriteLastError(127); // ERROR_PROC_NOT_FOUND
        return 0;
    }

    // DWORD WINAPI GetLastError(void).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetLastError()
    {
        return ReadLastError();
    }

    // void WINAPI SetLastError(DWORD dwErrCode).
    extern "C" void __attribute__((stdcall, force_align_arg_pointer)) Shim_SetLastError(const uint32_t code)
    {
        WriteLastError(code);
    }

    // --- Heap family -------------------------------------------------------
    // Each block carries a 16-byte header so HeapSize/HeapReAlloc work without
    // a side table and returned pointers stay 16-byte aligned. HeapReAlloc
    // keeps shrinking allocations in place (and grows in place when the
    // rounded capacity permits), matching Windows heap behaviour; the game
    // container code compares old/new pointers after HeapReAlloc.
    struct HeapHeader
    {
        uint32_t size;      // requested payload size
        uint32_t magic;
        uint32_t capacity;  // allocated payload capacity (>= size)
        uint32_t reserved;
    };
    static_assert(sizeof(HeapHeader) == 16, "HeapHeader layout");

    constexpr uint32_t kHeapMagic = 0x48454150u; // "HEAP"
    constexpr uint32_t kHeapGuardMagic = 0x47415244u; // "DRAG"
    constexpr uint32_t kHeapHandleMagic = 0x484E444Cu; // "HNDL"
    constexpr size_t kHeapGuardBytes = 16;
    constexpr uint32_t kHeapMaxSize = 0x7FFFFF00u;

    struct HeapState
    {
        uint32_t magic;
    };

    struct HeapAllocationRecord
    {
        uint32_t size;
        uint32_t thread;
    };

    std::mutex g_HeapDebugMutex;
    std::unordered_map<uint32_t, HeapAllocationRecord> g_HeapLiveAllocations;
    uint32_t g_HeapIssueLogs = 0;

    void HeapLogIssueLocked(const char* what, const uint32_t address,
                            const uint32_t size)
    {
        if (g_HeapIssueLogs >= 32)
            return;
        ++g_HeapIssueLogs;
        std::fprintf(stderr,
                     "heap: %s addr=0x%08X size=%u (thread %u)\n",
                     what, address, size, static_cast<uint32_t>(gettid()));
        std::fflush(stderr);
    }

    uint32_t RoundHeapCapacity(const uint32_t size)
    {
        uint32_t capacity = (size + 15u) & ~15u;
        if (capacity < 16u)
            capacity = 16u;
        return capacity;
    }

    void WriteHeapGuard(uint8_t* block, const uint32_t capacity)
    {
        uint32_t* const guard = reinterpret_cast<uint32_t*>(block + capacity);
        guard[0] = kHeapGuardMagic;
        guard[1] = kHeapGuardMagic;
        guard[2] = kHeapGuardMagic;
        guard[3] = kHeapGuardMagic;
    }

    bool CheckHeapGuard(const uint8_t* block, const uint32_t capacity)
    {
        const uint32_t* const guard =
            reinterpret_cast<const uint32_t*>(block + capacity);
        return guard[0] == kHeapGuardMagic && guard[1] == kHeapGuardMagic &&
               guard[2] == kHeapGuardMagic && guard[3] == kHeapGuardMagic;
    }

    HeapState* AsHeap(const uint32_t handle)
    {
        HeapState* const heap = reinterpret_cast<HeapState*>(static_cast<uintptr_t>(handle));
        if (!heap || heap->magic != kHeapHandleMagic)
            return nullptr;
        return heap;
    }

    // HANDLE WINAPI HeapCreate(DWORD flOptions, SIZE_T dwInitialSize, SIZE_T dwMaximumSize).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_HeapCreate(
        const uint32_t, const uint32_t, const uint32_t)
    {
        HeapState* const heap = new HeapState{ kHeapHandleMagic };
        return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(heap));
    }

    // BOOL WINAPI HeapDestroy(HANDLE hHeap).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_HeapDestroy(const uint32_t handle)
    {
        HeapState* const heap = AsHeap(handle);
        if (!heap)
            return 0;
        heap->magic = 0;
        delete heap;
        return 1;
    }

    // HANDLE WINAPI GetProcessHeap(void).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetProcessHeap()
    {
        static HeapState* const processHeap = new HeapState{ kHeapHandleMagic };
        return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(processHeap));
    }

    // LPVOID WINAPI HeapAlloc(HANDLE hHeap, DWORD dwFlags, SIZE_T dwBytes).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_HeapAlloc(
        const uint32_t handle, const uint32_t flags, const uint32_t bytes)
    {
        if (!AsHeap(handle) || bytes > kHeapMaxSize)
            return 0;

        const uint32_t capacity = RoundHeapCapacity(bytes);
        const size_t total = sizeof(HeapHeader) + capacity + kHeapGuardBytes;
        HeapHeader* const header =
            static_cast<HeapHeader*>(std::malloc(total));
        if (!header)
            return 0;
        header->size = bytes;
        header->magic = kHeapMagic;
        header->capacity = capacity;
        header->reserved = 0;
        uint8_t* const block = reinterpret_cast<uint8_t*>(header + 1);
        WriteHeapGuard(block, capacity);

        if (flags & 0x8) // HEAP_ZERO_MEMORY
            std::memset(block, 0, bytes);
        {
            std::lock_guard<std::mutex> lock(g_HeapDebugMutex);
            g_HeapLiveAllocations[static_cast<uint32_t>(
                reinterpret_cast<uintptr_t>(block))] = { bytes, static_cast<uint32_t>(gettid()) };
        }
        return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(block));
    }

    // BOOL WINAPI HeapFree(HANDLE hHeap, DWORD dwFlags, LPVOID lpMem).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_HeapFree(
        const uint32_t handle, const uint32_t, const uint32_t address)
    {
        if (!AsHeap(handle) || !address)
            return 0;

        HeapHeader* const header = reinterpret_cast<HeapHeader*>(
            static_cast<uintptr_t>(address)) - 1;
        if (header->magic != kHeapMagic)
            return 0;

        {
            std::lock_guard<std::mutex> lock(g_HeapDebugMutex);
            const auto found = g_HeapLiveAllocations.find(address);
            if (found == g_HeapLiveAllocations.end())
            {
                // A stale/second free of a block whose address was already
                // returned to malloc. Ignore instead of corrupting the host
                // allocator.
                HeapLogIssueLocked("free-unknown", address, header->size);
                header->magic = 0;
                return 0;
            }
            const uint32_t size = found->second.size;
            g_HeapLiveAllocations.erase(found);
            if (!CheckHeapGuard(reinterpret_cast<const uint8_t*>(
                                    static_cast<uintptr_t>(address)),
                                header->capacity))
            {
                HeapLogIssueLocked("free-guard-corrupt", address, size);
            }
        }
        header->magic = 0;
        std::free(header);
        return 1;
    }

    // LPVOID WINAPI HeapReAlloc(HANDLE hHeap, DWORD dwFlags, LPVOID lpMem, SIZE_T dwBytes).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_HeapReAlloc(
        const uint32_t handle, const uint32_t flags, const uint32_t address,
        const uint32_t bytes)
    {
        if (!AsHeap(handle) || !address || bytes > kHeapMaxSize)
            return 0;

        HeapHeader* const header = reinterpret_cast<HeapHeader*>(
            static_cast<uintptr_t>(address)) - 1;
        if (header->magic != kHeapMagic)
            return 0;

        const uint32_t oldSize = header->size;
        const uint32_t oldCapacity = header->capacity;
        uint8_t* const oldBlock =
            reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(address));

        if (bytes <= oldCapacity)
        {
            // Shrink (or grow within the rounded capacity) in place. This
            // keeps the returned pointer identical to the input pointer.
            if ((flags & 0x8) && bytes > oldSize) // HEAP_ZERO_MEMORY
                std::memset(oldBlock + oldSize, 0, bytes - oldSize);
            header->size = bytes;
            std::lock_guard<std::mutex> lock(g_HeapDebugMutex);
            const auto found = g_HeapLiveAllocations.find(address);
            if (found != g_HeapLiveAllocations.end())
                found->second.size = bytes;
            else
                g_HeapLiveAllocations[address] = { bytes, static_cast<uint32_t>(gettid()) };
            return address;
        }

        const uint32_t capacity = RoundHeapCapacity(bytes);
        const size_t total = sizeof(HeapHeader) + capacity + kHeapGuardBytes;
        HeapHeader* const grown = static_cast<HeapHeader*>(std::malloc(total));
        if (!grown)
            return 0;
        grown->size = bytes;
        grown->magic = kHeapMagic;
        grown->capacity = capacity;
        grown->reserved = 0;
        uint8_t* const newBlock = reinterpret_cast<uint8_t*>(grown + 1);
        std::memcpy(newBlock, oldBlock, oldSize);
        if (flags & 0x8) // HEAP_ZERO_MEMORY
            std::memset(newBlock + oldSize, 0, bytes - oldSize);
        WriteHeapGuard(newBlock, capacity);

        const uint32_t newAddress =
            static_cast<uint32_t>(reinterpret_cast<uintptr_t>(newBlock));
        {
            std::lock_guard<std::mutex> lock(g_HeapDebugMutex);
            g_HeapLiveAllocations.erase(address);
            g_HeapLiveAllocations[newAddress] = { bytes, static_cast<uint32_t>(gettid()) };
        }
        header->magic = 0;
        std::free(header);
        return newAddress;
    }

    // SIZE_T WINAPI HeapSize(HANDLE hHeap, DWORD dwFlags, LPCVOID lpMem).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_HeapSize(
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
    extern "C" void __attribute__((stdcall, force_align_arg_pointer)) Shim_InitializeCriticalSection(
        const uint32_t address)
    {
        InitCritSection(address, 0);
    }

    // BOOL WINAPI InitializeCriticalSectionAndSpinCount(LPCRITICAL_SECTION, DWORD).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_InitializeCriticalSectionAndSpinCount(
        const uint32_t address, const uint32_t spinCount)
    {
        return InitCritSection(address, spinCount) ? 1 : 0;
    }

    // void WINAPI EnterCriticalSection(LPCRITICAL_SECTION).
    extern "C" void __attribute__((stdcall, force_align_arg_pointer)) Shim_EnterCriticalSection(
        const uint32_t address)
    {
        CritSectionState* const state = CritState(address);
        if (!state)
            return;
        pthread_mutex_lock(&state->mutex);
        ++state->recursion;
    }

    // void WINAPI LeaveCriticalSection(LPCRITICAL_SECTION).
    extern "C" void __attribute__((stdcall, force_align_arg_pointer)) Shim_LeaveCriticalSection(
        const uint32_t address)
    {
        CritSectionState* const state = CritState(address);
        if (!state || !state->recursion)
            return;
        --state->recursion;
        pthread_mutex_unlock(&state->mutex);
    }

    // BOOL WINAPI TryEnterCriticalSection(LPCRITICAL_SECTION).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_TryEnterCriticalSection(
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
    extern "C" void __attribute__((stdcall, force_align_arg_pointer)) Shim_DeleteCriticalSection(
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
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_TlsAlloc()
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
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_TlsFree(const uint32_t index)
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
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_TlsGetValue(const uint32_t index)
    {
        std::vector<TlsSlot>& slots = TlsSlots();
        if (index >= slots.size() || !slots[index].used)
            return 0;
        return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(
            pthread_getspecific(slots[index].key)));
    }

    // BOOL WINAPI TlsSetValue(DWORD dwTlsIndex, LPVOID lpTlsValue).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_TlsSetValue(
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
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetCurrentThreadId()
    {
        const uint32_t id = CompatCurrentThreadId();
        return id ? id : static_cast<uint32_t>(syscall(SYS_gettid));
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
    extern "C" void __attribute__((stdcall, force_align_arg_pointer)) Shim_GetStartupInfoA(StartupInfoA* info)
    {
        if (!info)
            return;
        std::memset(info, 0, sizeof(StartupInfoA));
        info->cb = sizeof(StartupInfoA);
    }


    // --- Handles and standard streams --------------------------------------
    // Win32 HANDLEs are opaque integers. Two tables coexist: HandleTable maps
    // standard-stream and fd-backed handles, while OpenFiles holds files
    // opened through CreateFileA/W (which use FILE* for seek/size support).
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

    struct HostFile
    {
        FILE* file;
        bool writable;
    };
    std::map<uint32_t, HostFile>& OpenFiles()
    {
        static std::map<uint32_t, HostFile> files;
        return files;
    }

    // The sound/DieselPower threads open and read files through the same
    // shims as the main thread, so every access to OpenFiles is serialized.
    pthread_mutex_t g_OpenFilesLock = PTHREAD_MUTEX_INITIALIZER;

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
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetStdHandle(const int32_t which)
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
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_CloseHandle(const uint32_t handle)
    {
        // Sync/thread handles are kept alive for the process lifetime so a
        // waiter can never observe a freed object.
        if (LookupSyncObject(handle))
            return 1;

        pthread_mutex_lock(&g_OpenFilesLock);
        auto open = OpenFiles().find(handle);
        if (open != OpenFiles().end())
        {
            int result = 0;
            if (open->second.file)
                result = fclose(open->second.file) == 0 ? 1 : 0;
            OpenFiles().erase(open);
            pthread_mutex_unlock(&g_OpenFilesLock);
            return result;
        }
        pthread_mutex_unlock(&g_OpenFilesLock);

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
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_WriteFile(
        const uint32_t handle, const uint32_t buffer, const uint32_t length,
        const uint32_t written, const uint32_t)
    {
        pthread_mutex_lock(&g_OpenFilesLock);
        auto open = OpenFiles().find(handle);
        if (open != OpenFiles().end())
        {
            const size_t result = fwrite(
                reinterpret_cast<const void*>(static_cast<uintptr_t>(buffer)),
                1, length, open->second.file);
            if (written)
                *reinterpret_cast<uint32_t*>(static_cast<uintptr_t>(written))
                    = static_cast<uint32_t>(result);
            fflush(open->second.file);
            pthread_mutex_unlock(&g_OpenFilesLock);
            return 1;
        }
        pthread_mutex_unlock(&g_OpenFilesLock);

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
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_ReadFile(
        const uint32_t handle, const uint32_t buffer, const uint32_t length,
        const uint32_t readCount, const uint32_t)
    {
        pthread_mutex_lock(&g_OpenFilesLock);
        auto open = OpenFiles().find(handle);
        if (open != OpenFiles().end())
        {
            const size_t result = fread(
                reinterpret_cast<void*>(static_cast<uintptr_t>(buffer)),
                1, length, open->second.file);
            if (ferror(open->second.file))
            {
                pthread_mutex_unlock(&g_OpenFilesLock);
                return 0;
            }
            if (readCount)
                *reinterpret_cast<uint32_t*>(static_cast<uintptr_t>(readCount))
                    = static_cast<uint32_t>(result);
            pthread_mutex_unlock(&g_OpenFilesLock);
            return 1;
        }
        pthread_mutex_unlock(&g_OpenFilesLock);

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
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetFileType(const uint32_t handle)
    {
        pthread_mutex_lock(&g_OpenFilesLock);
        const bool isOpenFile = OpenFiles().find(handle) != OpenFiles().end();
        pthread_mutex_unlock(&g_OpenFilesLock);
        if (isOpenFile)
            return 1; // FILE_TYPE_DISK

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
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_SetHandleCount(const uint32_t count)
    {
        return count;
    }

    // LPSTR WINAPI GetCommandLineA(void).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetCommandLineA()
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
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetEnvironmentStringsW()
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
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetEnvironmentStrings()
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
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_FreeEnvironmentStringsW(
        const uint32_t block)
    {
        std::free(reinterpret_cast<void*>(static_cast<uintptr_t>(block)));
        return 1;
    }

    // BOOL WINAPI FreeEnvironmentStringsA(LPCH lpszEnvironmentBlock).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_FreeEnvironmentStringsA(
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
    extern "C" int32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_WideCharToMultiByte(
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
    extern "C" int32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_MultiByteToWideChar(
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
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetModuleFileNameA(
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
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_SetUnhandledExceptionFilter(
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
    extern "C" void __attribute__((stdcall, force_align_arg_pointer)) Shim_GetSystemTimeAsFileTime(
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
    extern "C" void __attribute__((stdcall, force_align_arg_pointer)) Shim_GetSystemTime(const uint32_t address)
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
    extern "C" void __attribute__((stdcall, force_align_arg_pointer)) Shim_GetLocalTime(const uint32_t address)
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
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetTickCount()
    {
        struct timespec now = {};
        clock_gettime(CLOCK_MONOTONIC, &now);
        return static_cast<uint32_t>(static_cast<uint64_t>(now.tv_sec) * 1000ull +
                                     static_cast<uint64_t>(now.tv_nsec) / 1000000ull);
    }

    // BOOL WINAPI QueryPerformanceCounter(LARGE_INTEGER* lpPerformanceCount).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_QueryPerformanceCounter(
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
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_QueryPerformanceFrequency(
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
    extern "C" void __attribute__((stdcall, force_align_arg_pointer)) Shim_Sleep(const uint32_t milliseconds)
    {
        struct timespec delay = {};
        delay.tv_sec = milliseconds / 1000;
        delay.tv_nsec = static_cast<long>(milliseconds % 1000) * 1000000L;
        while (nanosleep(&delay, &delay) != 0) {}
    }

    // DWORD WINAPI GetCurrentProcessId(void).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetCurrentProcessId()
    {
        return static_cast<uint32_t>(getpid());
    }

    // HANDLE WINAPI GetCurrentProcess(void).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetCurrentProcess()
    {
        return 0xFFFFFFFFu; // Pseudo-handle, as on Windows.
    }

    // BOOL WINAPI EnumProcesses(DWORD* pProcessIds, DWORD cb, DWORD* pBytesReturned).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_EnumProcesses(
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
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_OpenProcess(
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
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_EnumProcessModules(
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

    std::string HostToWindowsPath(const std::string& host)
    {
        return CompatHostToWindowsPath(host);
    }

    std::string WindowsToHostPath(const std::string& windows)
    {
        return CompatWindowsToHostPath(windows);
    }

    // UINT WINAPI SetErrorMode(UINT uMode).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_SetErrorMode(const uint32_t mode)
    {
        static uint32_t currentMode = 0;
        const uint32_t previous = currentMode;
        currentMode = mode;
        return previous;
    }

    // DWORD WINAPI GetLogicalDrives(void).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetLogicalDrives()
    {
        return 1u << 2; // Only C: exists.
    }

    // UINT WINAPI GetDriveTypeA(LPCSTR lpRootPathName).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetDriveTypeA(const char* root)
    {
        if (!root || !root[0] || root[1] != ':')
            return 1; // DRIVE_NO_ROOT_DIR
        const char drive = static_cast<char>(std::toupper(static_cast<unsigned char>(root[0])));
        return drive == 'C' ? 3 : 1; // DRIVE_FIXED for C:, otherwise no root.
    }

    // HRESULT WINAPI CoInitialize(LPVOID pvReserved).
    extern "C" int32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_CoInitialize(const uint32_t)
    {
        return 0; // S_OK
    }

    // HRESULT WINAPI CoInitializeEx(LPVOID pvReserved, DWORD dwCoInit).
    extern "C" int32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_CoInitializeEx(
        const uint32_t, const uint32_t)
    {
        return 0; // S_OK
    }

    // void WINAPI CoUninitialize(void).
    extern "C" void __attribute__((stdcall, force_align_arg_pointer)) Shim_CoUninitialize()
    {
    }

    // DWORD WINAPI GetFileAttributesA(LPCSTR lpFileName).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetFileAttributesA(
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

    // True when a debugger (ptrace tracer) is attached to this process.
    bool IsDebuggerAttached()
    {
        FILE* const status = std::fopen("/proc/self/status", "r");
        if (!status)
            return false;
        char line[256];
        bool attached = false;
        while (std::fgets(line, sizeof(line), status))
        {
            if (std::strncmp(line, "TracerPid:", 10) == 0)
            {
                attached = std::strtol(line + 10, nullptr, 10) != 0;
                break;
            }
        }
        std::fclose(status);
        return attached;
    }

    // OutputDebugString goes to an attached debugger on Windows; without one
    // the string is invisible.  Mirror that, and keep an explicit opt-in
    // (TOD_COMPAT_DEBUG_OUTPUT) so the engine's debug log can still be viewed.
    bool DebugOutputEnabled()
    {
        static const bool enabled = [] {
            const char* const value = std::getenv("TOD_COMPAT_DEBUG_OUTPUT");
            if (value && value[0] && std::strcmp(value, "0") != 0)
                return true;
            return IsDebuggerAttached();
        }();
        return enabled;
    }

    // void WINAPI OutputDebugStringA(LPCSTR lpOutputString).
    extern "C" void __attribute__((stdcall, force_align_arg_pointer)) Shim_OutputDebugStringA(const char* text)
    {
        if (!text)
            return;
        if (!DebugOutputEnabled())
            return;
        std::fputs(text, stderr);
        std::fflush(stderr);
    }

    // BOOL WINAPI IsDebuggerPresent(void).
    extern "C" int32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_IsDebuggerPresent()
    {
        return IsDebuggerAttached() ? 1 : 0;
    }

    // HICON WINAPI LoadIconA(HINSTANCE hInstance, LPCSTR lpIconName).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_LoadIconA(
        const uint32_t, const char*)
    {
        // No icon resources are exposed yet; a non-null pseudo handle keeps
        // window creation code moving.
        return 0x00010001u;
    }

    // HGDIOBJ WINAPI GetStockObject(int i).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetStockObject(const int32_t index)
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
        using WndProc = uint32_t (__attribute__((stdcall, force_align_arg_pointer)) *)(
            uint32_t, uint32_t, uint32_t, uint32_t);
        return reinterpret_cast<WndProc>(static_cast<uintptr_t>(proc))(
            hwnd, message, wParam, lParam);
    }

    // ATOM WINAPI RegisterClassA(const WNDCLASSA* lpWndClass).
    extern "C" uint16_t __attribute__((stdcall, force_align_arg_pointer)) Shim_RegisterClassA(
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
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_CreateWindowExA(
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
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_ShowWindow(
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
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_UpdateWindow(const uint32_t)
    {
        return 1;
    }

    // BOOL WINAPI DestroyWindow(HWND hWnd).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_DestroyWindow(const uint32_t handle)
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
    extern "C" void __attribute__((stdcall, force_align_arg_pointer)) Shim_PostQuitMessage(const int32_t)
    {
        g_QuitRequested = true;
    }

    // LRESULT WINAPI DefWindowProcA(HWND, UINT, WPARAM, LPARAM).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_DefWindowProcA(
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
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_GetClientRect(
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
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_GetWindowRect(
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
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_AdjustWindowRect(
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
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_PeekMessageA(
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
    extern "C" int32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetMessageA(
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
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_TranslateMessage(const uint32_t)
    {
        return 0;
    }

    // LRESULT WINAPI DispatchMessageA(const MSG* lpMsg).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_DispatchMessageA(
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
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_GlobalMemoryStatusEx(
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
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_SystemParametersInfoA(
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


    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_LoadCursorA(
        const uint32_t, const uint32_t)
    {
        return 0x00010002u;
    }

    // HCURSOR WINAPI SetCursor(HCURSOR hCursor).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_SetCursor(const uint32_t cursor)
    {
        static uint32_t current = 0;
        const uint32_t previous = current;
        current = cursor;
        return previous;
    }

    // int WINAPI ShowCursor(BOOL bShow).
    extern "C" int32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_ShowCursor(const int32_t show)
    {
        static int32_t count = 0;
        count += show ? 1 : -1;
        return count;
    }

    // HWND WINAPI SetFocus(HWND hWnd).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_SetFocus(const uint32_t hwnd)
    {
        static uint32_t focus = 0;
        const uint32_t previous = focus;
        focus = hwnd;
        return previous;
    }

    // HWND WINAPI GetFocus(void).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetFocus()
    {
        return 0;
    }

    // BOOL WINAPI SetForegroundWindow(HWND hWnd).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_SetForegroundWindow(const uint32_t)
    {
        return 1;
    }

    // BOOL WINAPI SetWindowTextA(HWND, LPCSTR).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_SetWindowTextA(
        const uint32_t handle, const char* text)
    {
        WindowInfo* const window = FindWindow(handle);
        if (!window)
            return 0;
        window->title = text ? text : "";
        return 1;
    }

    // int WINAPI GetSystemMetrics(int nIndex).
    extern "C" int32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetSystemMetrics(const int32_t index)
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
    extern "C" int32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_MessageBoxA(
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
    extern "C" int32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_RegOpenKeyExA(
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
    extern "C" int32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_RegCreateKeyExA(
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
    extern "C" int32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_RegCloseKey(const uint32_t key)
    {
        if (!RootName(key))
            delete reinterpret_cast<std::string*>(static_cast<uintptr_t>(key));
        return 0;
    }

    // LONG WINAPI RegQueryValueExA(HKEY, LPCSTR, LPDWORD, LPDWORD, LPBYTE,
    //                              LPDWORD).
    extern "C" int32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_RegQueryValueExA(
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
    extern "C" int32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_RegSetValueExA(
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
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetCurrentDirectoryA(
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
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetModuleBaseNameA(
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
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetModuleFileNameExA(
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
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetACP()
    {
        return 1252; // Windows-1252, the usual Western ANSI code page.
    }

    // UINT WINAPI GetOEMCP(void).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetOEMCP()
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
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_GetCPInfo(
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
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_GetStringTypeW(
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
    extern "C" int32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_LCMapStringW(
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

    // --- Additional USER32 helpers ----------------------------------------
    int32_t g_CursorX = 512;
    int32_t g_CursorY = 384;

    // BOOL WINAPI GetCursorPos(LPPOINT).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_GetCursorPos(int32_t* point)
    {
        if (!point)
            return 0;
        if (!CompatGetSdlCursorPosition(&point[0], &point[1]))
        {
            point[0] = g_CursorX;
            point[1] = g_CursorY;
        }
        return 1;
    }

    // BOOL WINAPI ScreenToClient(HWND, LPPOINT).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_ScreenToClient(
        const uint32_t handle, int32_t* point)
    {
        if (!point)
            return 0;
        const WindowInfo* const window = FindWindow(handle);
        if (window)
        {
            point[0] -= window->x;
            point[1] -= window->y;
        }
        return 1;
    }

    // BOOL WINAPI ClientToScreen(HWND, LPPOINT).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_ClientToScreen(
        const uint32_t handle, int32_t* point)
    {
        if (!point)
            return 0;
        const WindowInfo* const window = FindWindow(handle);
        if (window)
        {
            point[0] += window->x;
            point[1] += window->y;
        }
        return 1;
    }

    // HWND WINAPI SetCapture(HWND).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_SetCapture(const uint32_t)
    {
        return 0;
    }

    // BOOL WINAPI ReleaseCapture(void).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_ReleaseCapture()
    {
        return 1;
    }

    // BOOL WINAPI ClipCursor(const RECT*).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_ClipCursor(const uint32_t rect)
    {
        // The game clips the cursor to its window while the mouse is
        // captured (Platform::SetCursorReleased(false)) and passes NULL to
        // release it.  Map that to SDL relative mouse mode so mouselook gets
        // unbounded deltas instead of stopping at the screen/window edge.
        CompatSetMouseCapture(rect != 0);
        return 1;
    }

    // LONG WINAPI GetWindowLongA(HWND, int).
    extern "C" int32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetWindowLongA(
        const uint32_t handle, const int32_t index)
    {
        const WindowInfo* const window = FindWindow(handle);
        if (!window)
            return 0;
        switch (index)
        {
        case -16: return window->style;                  // GWL_STYLE
        case -20: return window->wndProc;                // GWL_WNDPROC
        case -21: return 0;                              // GWL_USERDATA
        case -6: case -4: return window->width;
        case -5: case -3: return window->height;
        default: return 0;
        }
    }

    // DWORD WINAPI GetClassLongA(HWND, int).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetClassLongA(
        const uint32_t handle, const int32_t index)
    {
        const WindowInfo* const window = FindWindow(handle);
        if (!window)
            return 0;
        const WindowClassInfo* const info = FindWindowClass(
            reinterpret_cast<uint32_t>(window->className.c_str()));
        if (!info)
            return 0;
        switch (index)
        {
        case -14: return info->wndProc;      // GCL_WNDPROC
        case -12: return info->background;  // GCL_HBRBACKGROUND
        case -13: return info->cursor;      // GCL_HCURSOR
        case -11: return info->icon;        // GCL_HICON
        default: return 0;
        }
    }

    // HMENU WINAPI GetMenu(HWND).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetMenu(const uint32_t)
    {
        return 0;
    }

    // BOOL WINAPI SetMenu(HWND, HMENU).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_SetMenu(const uint32_t, const uint32_t)
    {
        return 1;
    }

    // BOOL WINAPI SetWindowPos(HWND, HWND, int, int, int cx, int cy, UINT).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_SetWindowPos(
        const uint32_t handle, const uint32_t, const int32_t x, const int32_t y,
        const int32_t cx, const int32_t cy, const uint32_t flags)
    {
        WindowInfo* const window = FindWindow(handle);
        if (!window)
            return 0;
        if (!(flags & 0x0002)) // SWP_NOMOVE
        {
            window->x = x;
            window->y = y;
        }
        if (!(flags & 0x0001)) // SWP_NOSIZE
        {
            window->width = cx;
            window->height = cy;
        }
        return 1;
    }

    // BOOL WINAPI GetWindowPlacement(HWND, WINDOWPLACEMENT*).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_GetWindowPlacement(
        const uint32_t handle, uint32_t* placement)
    {
        if (!placement)
            return 0;
        WindowInfo* const window = FindWindow(handle);
        const uint32_t size = placement[0];
        placement[1] = 0; // flags
        placement[2] = 1; // showCmd = SW_SHOWNORMAL
        placement[3] = 0; // ptMinPosition
        placement[4] = 0;
        placement[5] = 0; // ptMaxPosition
        placement[6] = 0;
        placement[7] = window ? window->x : 0;
        placement[8] = window ? window->y : 0;
        placement[9] = window ? window->x + window->width : 1024;
        placement[10] = window ? window->y + window->height : 768;
        (void)size;
        return 1;
    }

    // LRESULT WINAPI SendMessageA(HWND, UINT, WPARAM, LPARAM).
    extern "C" int32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_SendMessageA(
        const uint32_t handle, const uint32_t message, const uint32_t wParam,
        const uint32_t lParam)
    {
        WindowInfo* const window = FindWindow(handle);
        if (!window || !window->wndProc)
            return 0;
        using WndProc = int32_t (__attribute__((stdcall, force_align_arg_pointer)) *)(
            uint32_t, uint32_t, uint32_t, uint32_t);
        WndProc const proc = reinterpret_cast<WndProc>(
            static_cast<uintptr_t>(window->wndProc));
        return proc(handle, message, wParam, lParam);
    }

    // BOOL WINAPI WaitMessage(void).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_WaitMessage()
    {
        return 1;
    }

    // HWND WINAPI SetActiveWindow(HWND).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_SetActiveWindow(const uint32_t)
    {
        return 0;
    }

    // Win32 ToUnicode helper for MessageBoxW.
    std::string WideToUtf8(const uint16_t* wide)
    {
        std::string out;
        if (!wide)
            return out;
        for (; *wide; ++wide)
        {
            if (*wide < 0x80)
                out.push_back(static_cast<char>(*wide));
            else
                out.push_back('?');
        }
        return out;
    }

    // int WINAPI MessageBoxW(HWND, LPCWSTR, LPCWSTR, UINT).
    extern "C" int32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_MessageBoxW(
        const uint32_t, const uint16_t* text, const uint16_t* caption,
        const uint32_t)
    {
        const std::string t = WideToUtf8(text);
        const std::string c = WideToUtf8(caption);
        std::fprintf(stderr, "MessageBox: [%s] %s\n", c.c_str(), t.c_str());
        std::fflush(stderr);
        return 1;
    }

    // --- WINMM -------------------------------------------------------------
    // DWORD WINAPI timeGetTime(void).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_timeGetTime()
    {
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        return static_cast<uint32_t>(
            static_cast<uint64_t>(now.tv_sec) * 1000u +
            static_cast<uint64_t>(now.tv_nsec) / 1000000u);
    }

    // --- SHELL32 -----------------------------------------------------------
    std::string FolderPathForCsidl(const int32_t csidl)
    {
        return CompatFolderPathForCsidl(csidl);
    }

    // HRESULT WINAPI SHGetFolderPathA(HWND, int csidl, HANDLE, DWORD,
    //                                  LPSTR pszPath).
    extern "C" int32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_SHGetFolderPathA(
        const uint32_t, const int32_t csidl, const uint32_t, const uint32_t,
        char* path)
    {
        if (!path)
            return static_cast<int32_t>(0x80004003u);
        const std::string folder = FolderPathForCsidl(csidl);
        std::memcpy(path, folder.c_str(), folder.size() + 1);
        return 0;
    }

    // --- GDI32 -------------------------------------------------------------
    // HDC WINAPI CreateCompatibleDC(HDC).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_CreateCompatibleDC(const uint32_t)
    {
        static uint32_t next = 0x00020000;
        return next++;
    }

    // BOOL WINAPI DeleteDC(HDC).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_DeleteDC(const uint32_t)
    {
        return 1;
    }

    // HBITMAP WINAPI CreateCompatibleBitmap(HDC, int, int).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_CreateCompatibleBitmap(
        const uint32_t, const int32_t, const int32_t)
    {
        static uint32_t next = 0x00030000;
        return next++;
    }

    // HGDIOBJ WINAPI SelectObject(HDC, HGDIOBJ).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_SelectObject(
        const uint32_t, const uint32_t object)
    {
        return object;
    }

    // BOOL WINAPI DeleteObject(HGDIOBJ).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_DeleteObject(const uint32_t)
    {
        return 1;
    }

    // HBRUSH WINAPI CreateSolidBrush(COLORREF).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_CreateSolidBrush(const uint32_t)
    {
        static uint32_t next = 0x00040000;
        return next++;
    }

    // BOOL WINAPI BitBlt(HDC, int, int, int, int, HDC, int, int, DWORD).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_BitBlt(
        const uint32_t, const int32_t, const int32_t, const int32_t, const int32_t,
        const uint32_t, const int32_t, const int32_t, const uint32_t)
    {
        return 1;
    }

    // int WINAPI GetObjectA(HGDIOBJ, int, LPVOID).
    extern "C" int32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetObjectA(
        const uint32_t, const int32_t size, void* object)
    {
        if (object && size > 0)
            std::memset(object, 0, static_cast<size_t>(size));
        return size;
    }

    // --- More KERNEL32 ----------------------------------------------------
    // HMODULE WINAPI LoadLibraryA(LPCSTR).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_LoadLibraryA(const char* name)
    {
        if (!name)
            return 0;
        const uint32_t module = FindModuleHandle(NormalizeModule(name));
        if (module)
            return module;
        const uint32_t loaded = CompatLoadLibraryA(name);
        if (!loaded)
            WriteLastError(126); // ERROR_MOD_NOT_FOUND
        return loaded;
    }

    // BOOL WINAPI FreeLibrary(HMODULE).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_FreeLibrary(const uint32_t handle)
    {
        return CompatFreeLibrary(handle);
    }

    // LPVOID WINAPI VirtualAlloc(LPVOID, SIZE_T, DWORD, DWORD).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_VirtualAlloc(
        const uint32_t address, const uint32_t size, const uint32_t allocationType,
        const uint32_t protect)
    {
        const uint32_t result = CompatVirtualAlloc(address, size, allocationType, protect);
        if (!result)
            WriteLastError(487); // ERROR_INVALID_ADDRESS
        return result;
    }

    // BOOL WINAPI VirtualFree(LPVOID, SIZE_T, DWORD).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_VirtualFree(
        const uint32_t address, const uint32_t size, const uint32_t freeType)
    {
        if (CompatVirtualFree(address, size, freeType))
            return 1;
        WriteLastError(487); // ERROR_INVALID_ADDRESS
        return 0;
    }

    // BOOL WINAPI VirtualProtect(LPVOID, SIZE_T, DWORD, LPDWORD).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_VirtualProtect(
        const uint32_t, const uint32_t, const uint32_t, uint32_t* oldProtect)
    {
        if (oldProtect)
            *oldProtect = 0x40; // PAGE_EXECUTE_READWRITE
        return 1;
    }

    // SIZE_T WINAPI VirtualQuery(LPCVOID, LPMEMORY_BASIC_INFORMATION, SIZE_T).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_VirtualQuery(
        const uint32_t address, uint32_t* info, const uint32_t size)
    {
        if (!info || size < 28)
            return 0;
        info[0] = address & ~0xFFFu;       // BaseAddress
        info[1] = address & ~0xFFFu;       // AllocationBase
        info[2] = 0x40;                    // AllocationProtect
        info[3] = 0x00100000;             // RegionSize
        info[4] = 0x1000;                  // State = MEM_COMMIT
        info[5] = 0x40;                    // Protect
        info[6] = 0x1000000;              // Type = MEM_IMAGE
        return 28;
    }

    // LONG WINAPI InterlockedExchange(LPLONG, LONG).
    extern "C" int32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_InterlockedExchange(
        volatile int32_t* target, const int32_t value)
    {
        const int32_t previous = *target;
        *target = value;
        return previous;
    }

    // BOOL WINAPI IsBadCodePtr(FARPROC).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_IsBadCodePtr(const uint32_t)
    {
        return 0;
    }

    // BOOL WINAPI IsBadReadPtr(const void*, UINT_PTR).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_IsBadReadPtr(
        const uint32_t, const uint32_t)
    {
        return 0;
    }

    // BOOL WINAPI IsBadWritePtr(LPVOID, UINT_PTR).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_IsBadWritePtr(
        const uint32_t, const uint32_t)
    {
        return 0;
    }

    // BOOL WINAPI IsProcessorFeaturePresent(DWORD).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_IsProcessorFeaturePresent(
        const uint32_t feature)
    {
        switch (feature)
        {
        case 0: return 1;  // PF_FLOATING_POINT_PRECISION_ERRATA
        case 6: return 1;  // PF_XMMI_INSTRUCTIONS_AVAILABLE (SSE)
        case 10: return 1; // PF_XMMI64_INSTRUCTIONS_AVAILABLE (SSE2)
        case 17: return 1; // PF_3DNOW_INSTRUCTIONS_AVAILABLE
        default: return 0;
        }
    }

    // void WINAPI GetSystemInfo(LPSYSTEM_INFO).
    extern "C" void __attribute__((stdcall, force_align_arg_pointer)) Shim_GetSystemInfo(uint32_t* info)
    {
        if (!info)
            return;
        info[0] = 0;         // wProcessorArchitecture = PROCESSOR_ARCHITECTURE_INTEL
        info[1] = 0;         // dwPageSize
        info[2] = 0x10000;   // lpMinimumApplicationAddress
        info[3] = 0x7FFEFFFF; // lpMaximumApplicationAddress
        info[4] = 1;         // dwActiveProcessorMask
        info[5] = 1;         // dwNumberOfProcessors
        info[6] = 586;       // dwProcessorType
        info[7] = 0x10000;   // dwAllocationGranularity
        info[8] = 0;         // wProcessorLevel
        info[9] = 0;         // wProcessorRevision
    }

    // void WINAPI GlobalMemoryStatus(LPMEMORYSTATUS).
    extern "C" void __attribute__((stdcall, force_align_arg_pointer)) Shim_GlobalMemoryStatus(uint32_t* status)
    {
        if (!status)
            return;
        struct sysinfo info;
        sysinfo(&info);
        const uint64_t total = static_cast<uint64_t>(info.totalram) * info.mem_unit;
        const uint64_t free = static_cast<uint64_t>(info.freeram) * info.mem_unit;
        status[0] = 32;
        status[1] = 50;
        status[2] = static_cast<uint32_t>(total);
        status[3] = static_cast<uint32_t>(free);
        status[4] = static_cast<uint32_t>(total);
        status[5] = static_cast<uint32_t>(free);
        status[6] = 0x7FFEFFFF;
        status[7] = 0x7FFEFFFF;
    }

    // LCID WINAPI GetUserDefaultLCID(void).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetUserDefaultLCID()
    {
        return 0x0409; // en-US
    }

    // BOOL WINAPI IsValidCodePage(UINT).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_IsValidCodePage(const uint32_t codePage)
    {
        return codePage == 0 || codePage == 437 || codePage == 1252 ||
               codePage == 65001 || codePage == 932 || codePage == 936 ||
               codePage == 949 || codePage == 950;
    }

    // BOOL WINAPI IsValidLocale(LCID, DWORD).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_IsValidLocale(
        const uint32_t, const uint32_t)
    {
        return 1;
    }

    // int WINAPI GetLocaleInfoA(LCID, LCTYPE, LPSTR, int).
    extern "C" int32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetLocaleInfoA(
        const uint32_t, const uint32_t type, const uint32_t buffer,
        const int32_t size)
    {
        const char* value = ".";
        switch (type & 0xFFFF)
        {
        case 0x0E: value = "."; break;        // LOCALE_SDECIMAL
        case 0x0F: value = ","; break;        // LOCALE_STHOUSAND
        case 0x10: value = "3;0"; break;      // LOCALE_SGROUPING
        case 0x0D: value = "-"; break;        // LOCALE_SNEGATIVESIGN
        case 0x0B: value = "0"; break;        // LOCALE_SNATIVEDIGITS
        default: value = "en-US"; break;
        }
        if (!size)
            return static_cast<int32_t>(std::strlen(value) + 1);
        if (!buffer)
            return 0;
        char* const out = reinterpret_cast<char*>(static_cast<uintptr_t>(buffer));
        const size_t length = std::strlen(value);
        if (static_cast<uint32_t>(size) <= length)
            return 0;
        std::memcpy(out, value, length + 1);
        return static_cast<int32_t>(length + 1);
    }

    // int WINAPI GetLocaleInfoW(LCID, LCTYPE, LPWSTR, int).
    extern "C" int32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetLocaleInfoW(
        const uint32_t lcid, const uint32_t type, const uint32_t buffer,
        const int32_t size)
    {
        char ascii[64];
        const int32_t length = Shim_GetLocaleInfoA(lcid, type, 0, 0);
        if (length <= 0 || length > static_cast<int32_t>(sizeof(ascii)))
            return 0;
        Shim_GetLocaleInfoA(lcid, type, static_cast<uint32_t>(
            reinterpret_cast<uintptr_t>(ascii)), length);
        if (!size)
            return length;
        if (!buffer)
            return 0;
        uint16_t* const out = reinterpret_cast<uint16_t*>(
            static_cast<uintptr_t>(buffer));
        for (int32_t i = 0; i < length; ++i)
            out[i] = static_cast<uint16_t>(ascii[i]);
        return length;
    }

    // int WINAPI LCMapStringA(LCID, DWORD, LPCSTR, int, LPSTR, int).
    extern "C" int32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_LCMapStringA(
        const uint32_t, const uint32_t flags, const char* source,
        const int32_t sourceCount, char* destination,
        const int32_t destinationCount)
    {
        if (!source || sourceCount == 0)
            return 0;
        int32_t length = sourceCount;
        if (length < 0)
            length = static_cast<int32_t>(std::strlen(source)) + 1;
        if (destinationCount == 0)
            return length;
        if (destinationCount < length)
        {
            WriteLastError(122);
            return 0;
        }
        for (int32_t i = 0; i < length; ++i)
        {
            char ch = source[i];
            if (flags & 0x0400) // LCMAP_UPPERCASE
                ch = static_cast<char>(toupper(static_cast<unsigned char>(ch)));
            else if (flags & 0x0100) // LCMAP_LOWERCASE
                ch = static_cast<char>(tolower(static_cast<unsigned char>(ch)));
            destination[i] = ch;
        }
        return length;
    }

    // int WINAPI CompareStringA(LCID, DWORD, LPCSTR, int, LPCSTR, int).
    extern "C" int32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_CompareStringA(
        const uint32_t, const uint32_t, const char* first, const int32_t firstCount,
        const char* second, const int32_t secondCount)
    {
        if (!first || !second)
            return 0;
        const size_t aLen = firstCount < 0
            ? std::strlen(first) : static_cast<size_t>(firstCount);
        const size_t bLen = secondCount < 0
            ? std::strlen(second) : static_cast<size_t>(secondCount);
        const size_t minLen = aLen < bLen ? aLen : bLen;
        const int result = std::memcmp(first, second, minLen);
        if (result != 0)
            return result < 0 ? 1 : 3; // CSTR_LESS_THAN / CSTR_GREATER_THAN
        return aLen == bLen ? 2 : (aLen < bLen ? 1 : 3);
    }

    // int WINAPI CompareStringW(LCID, DWORD, LPCWSTR, int, LPCWSTR, int).
    extern "C" int32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_CompareStringW(
        const uint32_t, const uint32_t, const uint16_t* first,
        const int32_t firstCount, const uint16_t* second,
        const int32_t secondCount)
    {
        if (!first || !second)
            return 0;
        int32_t aLen = firstCount;
        if (aLen < 0)
        {
            aLen = 0;
            while (first[aLen])
                ++aLen;
        }
        int32_t bLen = secondCount;
        if (bLen < 0)
        {
            bLen = 0;
            while (second[bLen])
                ++bLen;
        }
        const int32_t minLen = aLen < bLen ? aLen : bLen;
        for (int32_t i = 0; i < minLen; ++i)
        {
            if (first[i] != second[i])
                return first[i] < second[i] ? 1 : 3;
        }
        return aLen == bLen ? 2 : (aLen < bLen ? 1 : 3);
    }

    // BOOL WINAPI GetStringTypeA(LCID, DWORD, LPCSTR, int, LPWORD).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_GetStringTypeA(
        const uint32_t, const uint32_t infoType, const char* source,
        const int32_t sourceCount, uint16_t* charTypes)
    {
        if (!source || !charTypes)
            return 0;
        int32_t length = sourceCount;
        if (length < 0)
            length = static_cast<int32_t>(std::strlen(source));
        for (int32_t i = 0; i < length; ++i)
        {
            const wint_t ch = static_cast<unsigned char>(source[i]);
            uint16_t type = kC1Defined;
            if (isupper(ch)) type |= kC1Upper | kC1Alpha;
            if (islower(ch)) type |= kC1Lower | kC1Alpha;
            if (isdigit(ch)) type |= kC1Digit;
            if (isspace(ch)) type |= kC1Space;
            if (ispunct(ch)) type |= kC1Punct;
            if (iscntrl(ch)) type |= kC1Cntrl;
            if (ch == ' ' || ch == '\t') type |= kC1Blank;
            if (isxdigit(ch)) type |= kC1Xdigit;
            charTypes[i] = (infoType == 1) ? type : 0;
        }
        return 1;
    }

    // BOOL WINAPI GetTimeZoneInformation(LPTIME_ZONE_INFORMATION).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetTimeZoneInformation(
        uint32_t* info)
    {
        if (info)
        {
            std::memset(info, 0, 172);
            // "Eastern Standard Time" / "Eastern Daylight Time".
            const char* const standard = "Eastern Standard Time";
            const char* const daylight = "Eastern Daylight Time";
            uint16_t* const standardW = reinterpret_cast<uint16_t*>(info + 0);
            uint16_t* const daylightW = reinterpret_cast<uint16_t*>(info + 21);
            for (size_t i = 0; standard[i]; ++i)
                standardW[i] = static_cast<uint16_t>(standard[i]);
            for (size_t i = 0; daylight[i]; ++i)
                daylightW[i] = static_cast<uint16_t>(daylight[i]);
            info[42] = 300; // Bias
        }
        return 2; // TIME_ZONE_ID_STANDARD
    }

    // BOOL WINAPI FileTimeToSystemTime(const FILETIME*, LPSYSTEMTIME).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_FileTimeToSystemTime(
        const uint32_t fileTime, uint16_t* systemTime)
    {
        if (!fileTime || !systemTime)
            return 0;
        uint64_t value = 0;
        std::memcpy(&value, reinterpret_cast<const void*>(
            static_cast<uintptr_t>(fileTime)), sizeof(value));
        const uint64_t ticks = value / 10000ull; // milliseconds since 1601
        const uint64_t unixMs = ticks > 11644473600000ull
            ? ticks - 11644473600000ull : 0;
        const time_t seconds = static_cast<time_t>(unixMs / 1000ull);
        struct tm tmValue;
        gmtime_r(&seconds, &tmValue);
        systemTime[0] = static_cast<uint16_t>(tmValue.tm_year + 1900);
        systemTime[1] = static_cast<uint16_t>(tmValue.tm_mon + 1);
        systemTime[2] = static_cast<uint16_t>(tmValue.tm_wday);
        systemTime[3] = static_cast<uint16_t>(tmValue.tm_mday);
        systemTime[4] = static_cast<uint16_t>(tmValue.tm_hour);
        systemTime[5] = static_cast<uint16_t>(tmValue.tm_min);
        systemTime[6] = static_cast<uint16_t>(tmValue.tm_sec);
        systemTime[7] = static_cast<uint16_t>(unixMs % 1000ull);
        return 1;
    }

    // BOOL WINAPI FileTimeToLocalFileTime(const FILETIME*, LPFILETIME).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_FileTimeToLocalFileTime(
        const uint32_t source, const uint32_t destination)
    {
        if (!source || !destination)
            return 0;
        std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(destination)),
                    reinterpret_cast<const void*>(static_cast<uintptr_t>(source)),
                    sizeof(uint64_t));
        return 1;
    }

    // HANDLE WINAPI CreateFileA(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES,
    //                            DWORD, DWORD, HANDLE).
    uint32_t g_NextFileHandle = 0x10000100;

    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_CreateFileA(
        const char* name, const uint32_t access, const uint32_t,
        const uint32_t, const uint32_t creation, const uint32_t,
        const uint32_t)
    {
        if (!name)
            return 0xFFFFFFFFu;
        const std::string host = WindowsToHostPath(name);
        const bool writable = (access & 0x40000000u) != 0;
        uint32_t error = 0;
        FILE* file = CompatOpenFile(host.c_str(), access, creation, error);
        if (!file)
        {
            WriteLastError(error);
            return 0xFFFFFFFFu;
        }
        if (creation == 2 || creation == 4)
            WriteLastError(error);
        pthread_mutex_lock(&g_OpenFilesLock);
        const uint32_t handle = g_NextFileHandle++;
        OpenFiles()[handle] = { file, writable };
        pthread_mutex_unlock(&g_OpenFilesLock);
        return handle;
    }

    // HANDLE WINAPI CreateFileW(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES,
    //                            DWORD, DWORD, HANDLE).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_CreateFileW(
        const uint16_t* name, const uint32_t access, const uint32_t share,
        const uint32_t security, const uint32_t creation,
        const uint32_t flags, const uint32_t templateFile)
    {
        const std::string ascii = WideToUtf8(name);
        return Shim_CreateFileA(ascii.c_str(), access, share, security,
                                 creation, flags, templateFile);
    }

    // WIN32_FIND_DATAA as used by the engine's file timestamp code.
    struct Win32FindDataA
    {
        uint32_t attributes;
        uint32_t creationTime[2];
        uint32_t lastAccessTime[2];
        uint32_t lastWriteTime[2];
        uint32_t fileSizeHigh;
        uint32_t fileSizeLow;
        uint32_t reserved0;
        uint32_t reserved1;
        char fileName[260];
        char alternateFileName[14];
    };

    struct FindState
    {
        DIR* directory;
        std::string directoryPath;
        std::string pattern;
    };

    std::map<uint32_t, FindState> g_FindStates;
    uint32_t g_NextFindHandle = 0x20000000;
    pthread_mutex_t g_FindLock = PTHREAD_MUTEX_INITIALIZER;

    uint64_t UnixTimeToFileTime(const time_t value)
    {
        return (static_cast<uint64_t>(static_cast<int64_t>(value)) +
                11644473600ull) * 10000000ull;
    }

    void FillFindData(Win32FindDataA* const out, const char* const name,
                       const struct stat& info)
    {
        std::memset(out, 0, sizeof(*out));
        uint32_t attributes = 0;
        if (S_ISDIR(info.st_mode))
            attributes |= 0x10; // FILE_ATTRIBUTE_DIRECTORY
        else
            attributes |= 0x20; // FILE_ATTRIBUTE_ARCHIVE
        if (!(info.st_mode & S_IWUSR))
            attributes |= 0x01; // FILE_ATTRIBUTE_READONLY
        if (!attributes)
            attributes = 0x80; // FILE_ATTRIBUTE_NORMAL
        out->attributes = attributes;

        const uint64_t ft = UnixTimeToFileTime(info.st_mtime);
        out->creationTime[0] = static_cast<uint32_t>(ft);
        out->creationTime[1] = static_cast<uint32_t>(ft >> 32);
        out->lastAccessTime[0] = static_cast<uint32_t>(ft);
        out->lastAccessTime[1] = static_cast<uint32_t>(ft >> 32);
        out->lastWriteTime[0] = static_cast<uint32_t>(ft);
        out->lastWriteTime[1] = static_cast<uint32_t>(ft >> 32);
        const uint64_t size = static_cast<uint64_t>(info.st_size);
        out->fileSizeHigh = static_cast<uint32_t>(size >> 32);
        out->fileSizeLow = static_cast<uint32_t>(size);
        std::strncpy(out->fileName, name, sizeof(out->fileName) - 1);
    }

    bool WildcardMatch(const char* pattern, const char* name)
    {
        while (*pattern)
        {
            if (*pattern == '*')
            {
                while (*pattern == '*')
                    ++pattern;
                if (!*pattern)
                    return true;
                while (*name)
                {
                    if (WildcardMatch(pattern, name))
                        return true;
                    ++name;
                }
                return false;
            }
            if (!*name)
                return false;
            if (*pattern != '?' &&
                std::tolower(static_cast<unsigned char>(*pattern)) !=
                    std::tolower(static_cast<unsigned char>(*name)))
                return false;
            ++pattern;
            ++name;
        }
        return *name == '\0';
    }

    // BOOL WINAPI FindClose(HANDLE).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_FindClose(const uint32_t handle)
    {
        pthread_mutex_lock(&g_FindLock);
        auto it = g_FindStates.find(handle);
        if (it != g_FindStates.end())
        {
            if (it->second.directory)
                closedir(it->second.directory);
            g_FindStates.erase(it);
        }
        pthread_mutex_unlock(&g_FindLock);
        return 1;
    }

    // HANDLE WINAPI FindFirstFileA(LPCSTR, LPWIN32_FIND_DATAA).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_FindFirstFileA(
        const char* name, const uint32_t findDataAddress)
    {
        if (!name || !findDataAddress)
        {
            WriteLastError(2); // ERROR_FILE_NOT_FOUND
            return 0xFFFFFFFFu;
        }

        Win32FindDataA* const data = reinterpret_cast<Win32FindDataA*>(
            static_cast<uintptr_t>(findDataAddress));
        const std::string host = WindowsToHostPath(name);
        if (host.find_first_of("*?") == std::string::npos)
        {
            struct stat info = {};
            if (::stat(host.c_str(), &info) != 0)
            {
                WriteLastError(2); // ERROR_FILE_NOT_FOUND
                return 0xFFFFFFFFu;
            }
            const size_t slash = host.find_last_of('/');
            const char* const base = slash == std::string::npos
                ? host.c_str() : host.c_str() + slash + 1;
            FillFindData(data, base, info);

            FindState state = { nullptr, std::string(), std::string() };
            pthread_mutex_lock(&g_FindLock);
            const uint32_t handle = g_NextFindHandle++;
            g_FindStates[handle] = state;
            pthread_mutex_unlock(&g_FindLock);
            return handle;
        }

        const size_t slash = host.find_last_of('/');
        const std::string directory = slash == std::string::npos
            ? "." : (slash == 0 ? "/" : host.substr(0, slash));
        const std::string pattern = slash == std::string::npos
            ? host : host.substr(slash + 1);
        DIR* const dir = opendir(directory.c_str());
        if (!dir)
        {
            WriteLastError(2); // ERROR_FILE_NOT_FOUND
            return 0xFFFFFFFFu;
        }

        while (struct dirent* const entry = readdir(dir))
        {
            if (!WildcardMatch(pattern.c_str(), entry->d_name))
                continue;
            const std::string full = directory +
                (directory.empty() || directory.back() == '/' ? "" : "/") +
                entry->d_name;
            struct stat info = {};
            if (::stat(full.c_str(), &info) != 0)
                continue;
            FillFindData(data, entry->d_name, info);

            FindState state = { dir, directory, pattern };
            pthread_mutex_lock(&g_FindLock);
            const uint32_t handle = g_NextFindHandle++;
            g_FindStates[handle] = state;
            pthread_mutex_unlock(&g_FindLock);
            return handle;
        }

        closedir(dir);
        WriteLastError(2); // ERROR_FILE_NOT_FOUND
        return 0xFFFFFFFFu;
    }

    // BOOL WINAPI FindNextFileA(HANDLE, LPWIN32_FIND_DATAA).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_FindNextFileA(
        const uint32_t handle, const uint32_t findDataAddress)
    {
        if (!findDataAddress)
        {
            WriteLastError(18); // ERROR_NO_MORE_FILES
            return 0;
        }

        Win32FindDataA* const data = reinterpret_cast<Win32FindDataA*>(
            static_cast<uintptr_t>(findDataAddress));
        pthread_mutex_lock(&g_FindLock);
        auto it = g_FindStates.find(handle);
        if (it == g_FindStates.end() || !it->second.directory)
        {
            pthread_mutex_unlock(&g_FindLock);
            WriteLastError(18); // ERROR_NO_MORE_FILES
            return 0;
        }

        while (struct dirent* const entry = readdir(it->second.directory))
        {
            if (!WildcardMatch(it->second.pattern.c_str(), entry->d_name))
                continue;
            const std::string full = it->second.directoryPath +
                (it->second.directoryPath.empty() || it->second.directoryPath.back() == '/' ? "" : "/") +
                entry->d_name;
            struct stat info = {};
            if (::stat(full.c_str(), &info) != 0)
                continue;
            FillFindData(data, entry->d_name, info);
            pthread_mutex_unlock(&g_FindLock);
            return 1;
        }
        pthread_mutex_unlock(&g_FindLock);
        WriteLastError(18); // ERROR_NO_MORE_FILES
        return 0;
    }

    // DWORD WINAPI SetFilePointer(HANDLE, LONG, PLONG, DWORD).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_SetFilePointer(
        const uint32_t handle, const int32_t distance, int32_t* high,
        const uint32_t method)
    {
        pthread_mutex_lock(&g_OpenFilesLock);
        auto it = OpenFiles().find(handle);
        if (it == OpenFiles().end())
        {
            pthread_mutex_unlock(&g_OpenFilesLock);
            WriteLastError(6); // ERROR_INVALID_HANDLE
            return 0xFFFFFFFFu;
        }
        int origin = SEEK_SET;
        if (method == 1)
            origin = SEEK_CUR;
        else if (method == 2)
            origin = SEEK_END;
        long position = distance;
        if (high && origin == SEEK_SET)
            position = static_cast<long>(
                (static_cast<uint64_t>(static_cast<uint32_t>(*high)) << 32) |
                static_cast<uint32_t>(distance));
        fseek(it->second.file, position, origin);
        const long result = ftell(it->second.file);
        pthread_mutex_unlock(&g_OpenFilesLock);
        if (high)
            *high = 0;
        return static_cast<uint32_t>(result);
    }

    // DWORD WINAPI GetFileSize(HANDLE, LPDWORD).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetFileSize(
        const uint32_t handle, uint32_t* high)
    {
        pthread_mutex_lock(&g_OpenFilesLock);
        auto it = OpenFiles().find(handle);
        if (it == OpenFiles().end())
        {
            pthread_mutex_unlock(&g_OpenFilesLock);
            WriteLastError(6);
            return 0xFFFFFFFFu;
        }
        const long current = ftell(it->second.file);
        fseek(it->second.file, 0, SEEK_END);
        const long size = ftell(it->second.file);
        fseek(it->second.file, current, SEEK_SET);
        pthread_mutex_unlock(&g_OpenFilesLock);
        if (high)
            *high = 0;
        return static_cast<uint32_t>(size);
    }

    // BOOL WINAPI SetEndOfFile(HANDLE).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_SetEndOfFile(const uint32_t handle)
    {
        pthread_mutex_lock(&g_OpenFilesLock);
        auto it = OpenFiles().find(handle);
        if (it == OpenFiles().end())
        {
            pthread_mutex_unlock(&g_OpenFilesLock);
            return 0;
        }
        fflush(it->second.file);
        pthread_mutex_unlock(&g_OpenFilesLock);
        return 1;
    }

    // BOOL WINAPI FlushFileBuffers(HANDLE).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_FlushFileBuffers(const uint32_t handle)
    {
        pthread_mutex_lock(&g_OpenFilesLock);
        auto it = OpenFiles().find(handle);
        if (it != OpenFiles().end())
            fflush(it->second.file);
        pthread_mutex_unlock(&g_OpenFilesLock);
        return 1;
    }

    // BOOL WINAPI DeleteFileA(LPCSTR).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_DeleteFileA(const char* name)
    {
        if (!name)
            return 0;
        return unlink(WindowsToHostPath(name).c_str()) == 0 ? 1 : 0;
    }

    // BOOL WINAPI MoveFileExA(LPCSTR, LPCSTR, DWORD).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_MoveFileExA(
        const char* from, const char* to, const uint32_t)
    {
        if (!from || !to)
            return 0;
        return rename(WindowsToHostPath(from).c_str(),
                      WindowsToHostPath(to).c_str()) == 0 ? 1 : 0;
    }

    // BOOL WINAPI CreateDirectoryA(LPCSTR, LPSECURITY_ATTRIBUTES).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_CreateDirectoryA(
        const char* name, const uint32_t)
    {
        if (!name)
            return 0;
        return mkdir(WindowsToHostPath(name).c_str(), 0777) == 0 ? 1 : 0;
    }

    // BOOL WINAPI RemoveDirectoryA(LPCSTR).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_RemoveDirectoryA(const char* name)
    {
        if (!name)
            return 0;
        return rmdir(WindowsToHostPath(name).c_str()) == 0 ? 1 : 0;
    }

    // BOOL WINAPI CopyFileA(LPCSTR, LPCSTR, BOOL).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_CopyFileA(
        const char* from, const char* to, const int32_t)
    {
        if (!from || !to)
            return 0;
        FILE* input = fopen(WindowsToHostPath(from).c_str(), "rb");
        if (!input)
            return 0;
        FILE* output = fopen(WindowsToHostPath(to).c_str(), "wb");
        if (!output)
        {
            fclose(input);
            return 0;
        }
        char buffer[65536];
        size_t read = 0;
        while ((read = fread(buffer, 1, sizeof(buffer), input)) > 0)
            fwrite(buffer, 1, read, output);
        fclose(input);
        fclose(output);
        return 1;
    }

    // BOOL WINAPI SetFileAttributesA(LPCSTR, DWORD).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_SetFileAttributesA(
        const char*, const uint32_t)
    {
        return 1;
    }

    // BOOL WINAPI GetDiskFreeSpaceExA(LPCSTR, PULARGE_INTEGER,
    //                                 PULARGE_INTEGER, PULARGE_INTEGER).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_GetDiskFreeSpaceExA(
        const char*, uint64_t* available, uint64_t* total, uint64_t* free)
    {
        const uint64_t size = 64ull * 1024 * 1024 * 1024;
        if (available)
            *available = size;
        if (total)
            *total = size;
        if (free)
            *free = size;
        return 1;
    }

    // DWORD WINAPI FormatMessageA(DWORD, LPCVOID, DWORD, DWORD, LPSTR,
    //                              DWORD, va_list*).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_FormatMessageA(
        const uint32_t, const uint32_t, const uint32_t messageId,
        const uint32_t, char* buffer, const uint32_t size, const uint32_t)
    {
        if (!buffer || !size)
            return 0;
        const int written = snprintf(buffer, size, "error %u", messageId);
        return written > 0 ? static_cast<uint32_t>(written) : 0;
    }

    // HLOCAL WINAPI LocalFree(HLOCAL).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_LocalFree(const uint32_t)
    {
        return 0;
    }

    // --- Threads and synchronization objects --------------------------------
    // Win32 events, semaphores and threads share one handle table. Objects are
    // kept alive for the process lifetime so a waiter can never race a close.
    constexpr uint32_t kWaitObject0 = 0;
    constexpr uint32_t kWaitTimeout = 0x102;
    constexpr uint32_t kWaitFailed = 0xFFFFFFFFu;
    constexpr uint32_t kInfinite = 0xFFFFFFFFu;

    enum class SyncKind
    {
        Event,
        Semaphore,
        Thread
    };

    struct SyncObject
    {
        SyncKind kind = SyncKind::Event;
        pthread_mutex_t mutex;
        pthread_cond_t cond;
        bool manualReset = false;
        bool signaled = false;
        int32_t count = 0;
        int32_t maxCount = 0;
        std::string name;

        // Thread objects.
        pthread_t thread{};
        uint32_t threadId = 0;
        uint32_t start = 0;
        uint32_t parameter = 0;
        bool finished = false;
        bool suspended = false;
        uint32_t exitCode = 259; // STILL_ACTIVE
    };

    std::map<uint32_t, SyncObject*>& SyncObjects()
    {
        static std::map<uint32_t, SyncObject*> objects;
        return objects;
    }

    std::map<std::string, uint32_t>& NamedSyncObjects()
    {
        static std::map<std::string, uint32_t> objects;
        return objects;
    }

    pthread_mutex_t g_SyncTableLock = PTHREAD_MUTEX_INITIALIZER;
    uint32_t g_NextSyncHandle = 0x30000000;
    uint32_t g_NextThreadId = 0x10000;

    std::string LowerAscii(const char* text)
    {
        std::string result = text ? text : "";
        for (char& ch : result)
            ch = static_cast<char>(tolower(static_cast<unsigned char>(ch)));
        return result;
    }

    SyncObject* CreateSyncObject(const SyncKind kind)
    {
        SyncObject* const object = new SyncObject();
        object->kind = kind;
        pthread_mutex_init(&object->mutex, nullptr);
        pthread_cond_init(&object->cond, nullptr);
        return object;
    }

    uint32_t RegisterSyncObject(SyncObject* const object)
    {
        pthread_mutex_lock(&g_SyncTableLock);
        const uint32_t handle = g_NextSyncHandle++;
        SyncObjects()[handle] = object;
        if (!object->name.empty())
            NamedSyncObjects()[object->name] = handle;
        pthread_mutex_unlock(&g_SyncTableLock);
        return handle;
    }

    SyncObject* LookupSyncObject(const uint32_t handle)
    {
        pthread_mutex_lock(&g_SyncTableLock);
        auto it = SyncObjects().find(handle);
        SyncObject* const object = it == SyncObjects().end() ? nullptr : it->second;
        pthread_mutex_unlock(&g_SyncTableLock);
        return object;
    }

    SyncObject* LookupNamedSyncObject(const char* const name, const SyncKind kind)
    {
        if (!name || !*name)
            return nullptr;
        const std::string key = LowerAscii(name);
        pthread_mutex_lock(&g_SyncTableLock);
        auto named = NamedSyncObjects().find(key);
        SyncObject* object = nullptr;
        if (named != NamedSyncObjects().end())
        {
            auto it = SyncObjects().find(named->second);
            if (it != SyncObjects().end() && it->second->kind == kind)
                object = it->second;
        }
        pthread_mutex_unlock(&g_SyncTableLock);
        return object;
    }

    bool SyncIsReadyLocked(const SyncObject* const object)
    {
        if (object->kind == SyncKind::Event)
            return object->signaled;
        if (object->kind == SyncKind::Semaphore)
            return object->count > 0;
        return object->finished;
    }

    bool SyncIsReady(SyncObject* const object)
    {
        pthread_mutex_lock(&object->mutex);
        const bool ready = SyncIsReadyLocked(object);
        pthread_mutex_unlock(&object->mutex);
        return ready;
    }

    bool SyncConsumeLocked(SyncObject* const object)
    {
        if (!SyncIsReadyLocked(object))
            return false;
        if (object->kind == SyncKind::Event && !object->manualReset)
            object->signaled = false;
        else if (object->kind == SyncKind::Semaphore)
            --object->count;
        return true;
    }

    bool SyncConsume(SyncObject* const object)
    {
        pthread_mutex_lock(&object->mutex);
        const bool consumed = SyncConsumeLocked(object);
        pthread_mutex_unlock(&object->mutex);
        return consumed;
    }

    uint64_t MonotonicMilliseconds()
    {
        struct timespec now = {};
        clock_gettime(CLOCK_MONOTONIC, &now);
        return static_cast<uint64_t>(now.tv_sec) * 1000ull +
               static_cast<uint64_t>(now.tv_nsec) / 1000000ull;
    }

    void* CompatThreadEntry(void* argument)
    {
        SyncObject* const object = static_cast<SyncObject*>(argument);

        WindowsTeb teb;
        std::string error;
        if (!CompatCreateThreadTeb(object->threadId, teb, error))
        {
            std::fprintf(stderr, "CreateThread: TEB for thread %u failed: %s\n",
                         object->threadId, error.c_str());
            std::fflush(stderr);
        }
        else
        {
            CompatSetFsSelector(teb.selector);
        }

        pthread_mutex_lock(&object->mutex);
        while (object->suspended)
            pthread_cond_wait(&object->cond, &object->mutex);
        pthread_mutex_unlock(&object->mutex);

        using ThreadStart = uint32_t (__attribute__((stdcall, force_align_arg_pointer)) *)(uint32_t);
        ThreadStart const entry =
            reinterpret_cast<ThreadStart>(static_cast<uintptr_t>(object->start));
        const uint32_t exitCode = entry ? entry(object->parameter) : 0;

        pthread_mutex_lock(&object->mutex);
        object->exitCode = exitCode;
        object->finished = true;
        pthread_cond_broadcast(&object->cond);
        pthread_mutex_unlock(&object->mutex);
        return nullptr;
    }

    // HANDLE WINAPI CreateEventA(LPSECURITY_ATTRIBUTES, BOOL, BOOL, LPCSTR).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_CreateEventA(
        const uint32_t, const int32_t manualReset, const int32_t initialState,
        const char* name)
    {
        if (name && *name)
        {
            if (SyncObject* const existing =
                    LookupNamedSyncObject(name, SyncKind::Event))
                return RegisterSyncObject(existing);
        }
        SyncObject* const object = CreateSyncObject(SyncKind::Event);
        object->manualReset = manualReset != 0;
        object->signaled = initialState != 0;
        object->name = LowerAscii(name);
        const uint32_t handle = RegisterSyncObject(object);
        std::fprintf(stderr,
                     "CreateEventA('%s', manual=%d, initial=%d) -> 0x%08X\n",
                     name ? name : "", manualReset ? 1 : 0,
                     initialState ? 1 : 0, handle);
        std::fflush(stderr);
        return handle;
    }

    // HANDLE WINAPI OpenEventA(DWORD, BOOL, LPCSTR).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_OpenEventA(
        const uint32_t, const int32_t, const char* name)
    {
        SyncObject* const object = LookupNamedSyncObject(name, SyncKind::Event);
        if (!object)
            return 0;
        return RegisterSyncObject(object);
    }

    // BOOL WINAPI SetEvent(HANDLE).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_SetEvent(const uint32_t handle)
    {
        SyncObject* const object = LookupSyncObject(handle);
        if (!object)
            return 0;
        pthread_mutex_lock(&object->mutex);
        object->signaled = true;
        if (object->manualReset)
            pthread_cond_broadcast(&object->cond);
        else
            pthread_cond_signal(&object->cond);
        pthread_mutex_unlock(&object->mutex);
        return 1;
    }

    // BOOL WINAPI ResetEvent(HANDLE).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_ResetEvent(const uint32_t handle)
    {
        SyncObject* const object = LookupSyncObject(handle);
        if (!object)
            return 0;
        pthread_mutex_lock(&object->mutex);
        object->signaled = false;
        pthread_mutex_unlock(&object->mutex);
        return 1;
    }

    // HANDLE WINAPI CreateSemaphoreA(LPSECURITY_ATTRIBUTES, LONG, LONG, LPCSTR).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_CreateSemaphoreA(
        const uint32_t, const int32_t initialCount, const int32_t maximumCount,
        const char* name)
    {
        if (name && *name)
        {
            if (SyncObject* const existing =
                    LookupNamedSyncObject(name, SyncKind::Semaphore))
                return RegisterSyncObject(existing);
        }
        SyncObject* const object = CreateSyncObject(SyncKind::Semaphore);
        object->count = initialCount < 0 ? 0 : initialCount;
        object->maxCount = maximumCount > 0 ? maximumCount : object->count;
        object->name = LowerAscii(name);
        const uint32_t handle = RegisterSyncObject(object);
        std::fprintf(stderr,
                     "CreateSemaphoreA('%s', initial=%d, max=%d) -> 0x%08X\n",
                     name ? name : "", object->count, object->maxCount, handle);
        std::fflush(stderr);
        return handle;
    }

    // BOOL WINAPI ReleaseSemaphore(HANDLE, LONG, LPLONG).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_ReleaseSemaphore(
        const uint32_t handle, const int32_t releaseCount, int32_t* previous)
    {
        SyncObject* const object = LookupSyncObject(handle);
        if (!object || object->kind != SyncKind::Semaphore || releaseCount <= 0)
            return 0;
        pthread_mutex_lock(&object->mutex);
        if (object->count + releaseCount > object->maxCount)
        {
            pthread_mutex_unlock(&object->mutex);
            WriteLastError(298); // ERROR_TOO_MANY_POSTS
            return 0;
        }
        if (previous)
            *previous = object->count;
        object->count += releaseCount;
        pthread_cond_broadcast(&object->cond);
        pthread_mutex_unlock(&object->mutex);
        return 1;
    }

    // HANDLE WINAPI CreateThread(LPSECURITY_ATTRIBUTES, SIZE_T,
    //                             LPTHREAD_START_ROUTINE, LPVOID, DWORD,
    //                             LPDWORD).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_CreateThread(
        const uint32_t, const uint32_t, const uint32_t start, const uint32_t parameter,
        const uint32_t creationFlags, const uint32_t threadId)
    {
        if (!start)
        {
            WriteLastError(87); // ERROR_INVALID_PARAMETER
            return 0;
        }

        SyncObject* const object = CreateSyncObject(SyncKind::Thread);
        pthread_mutex_lock(&g_SyncTableLock);
        object->threadId = g_NextThreadId++;
        pthread_mutex_unlock(&g_SyncTableLock);
        object->start = start;
        object->parameter = parameter;
        object->suspended = (creationFlags & 0x4u) != 0; // CREATE_SUSPENDED
        const uint32_t handle = RegisterSyncObject(object);

        if (threadId)
            *reinterpret_cast<uint32_t*>(static_cast<uintptr_t>(threadId))
                = object->threadId;

        pthread_attr_t attributes;
        pthread_attr_init(&attributes);
        pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
        if (pthread_create(&object->thread, &attributes, &CompatThreadEntry,
                            object) != 0)
        {
            pthread_attr_destroy(&attributes);
            WriteLastError(8); // ERROR_NOT_ENOUGH_MEMORY
            return 0;
        }
        pthread_attr_destroy(&attributes);

        std::fprintf(stderr,
                     "CreateThread(start=%08X, param=%08X, flags=0x%X) -> "
                     "handle 0x%08X, thread %u\n",
                     start, parameter, creationFlags, handle, object->threadId);
        std::fflush(stderr);
        return handle;
    }

    // BOOL WINAPI GetExitCodeThread(HANDLE, LPDWORD).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_GetExitCodeThread(
        const uint32_t handle, uint32_t* code)
    {
        SyncObject* const object = LookupSyncObject(handle);
        if (object && object->kind == SyncKind::Thread)
        {
            pthread_mutex_lock(&object->mutex);
            if (code)
                *code = object->finished ? object->exitCode : 259u;
            pthread_mutex_unlock(&object->mutex);
            return 1;
        }
        if (code)
            *code = 0;
        return 1;
    }

    // HANDLE WINAPI CreateFileMappingA(HANDLE, LPSECURITY_ATTRIBUTES, DWORD,
    //                                   DWORD, DWORD, LPCSTR).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_CreateFileMappingA(
        const uint32_t, const uint32_t, const uint32_t, const uint32_t,
        const uint32_t, const char*)
    {
        static uint32_t next = 0x00070000;
        return next++;
    }

    // LPVOID WINAPI MapViewOfFile(HANDLE, DWORD, DWORD, DWORD, SIZE_T).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_MapViewOfFile(
        const uint32_t, const uint32_t, const uint32_t, const uint32_t,
        const uint32_t)
    {
        return 0;
    }

    // BOOL WINAPI UnmapViewOfFile(LPCVOID).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_UnmapViewOfFile(const uint32_t)
    {
        return 1;
    }

    // DWORD WINAPI WaitForSingleObject(HANDLE, DWORD).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_WaitForSingleObject(
        const uint32_t handle, const uint32_t milliseconds)
    {
        SyncObject* const object = LookupSyncObject(handle);
        if (!object)
            return kWaitFailed;

        const uint64_t deadline =
            milliseconds == kInfinite ? 0 : MonotonicMilliseconds() + milliseconds;

        pthread_mutex_lock(&object->mutex);
        while (true)
        {
            if (SyncConsumeLocked(object))
            {
                pthread_mutex_unlock(&object->mutex);
                return kWaitObject0;
            }
            if (milliseconds == 0)
            {
                pthread_mutex_unlock(&object->mutex);
                return kWaitTimeout;
            }
            if (milliseconds != kInfinite)
            {
                const uint64_t now = MonotonicMilliseconds();
                if (now >= deadline)
                {
                    pthread_mutex_unlock(&object->mutex);
                    return kWaitTimeout;
                }
                struct timespec abstime = {};
                clock_gettime(CLOCK_REALTIME, &abstime);
                const uint64_t remaining = deadline - now;
                abstime.tv_sec += static_cast<time_t>(remaining / 1000ull);
                abstime.tv_nsec += static_cast<long>((remaining % 1000ull) * 1000000ull);
                if (abstime.tv_nsec >= 1000000000L)
                {
                    ++abstime.tv_sec;
                    abstime.tv_nsec -= 1000000000L;
                }
                pthread_cond_timedwait(&object->cond, &object->mutex, &abstime);
            }
            else
            {
                pthread_cond_wait(&object->cond, &object->mutex);
            }
        }
    }

    // DWORD WINAPI WaitForMultipleObjects(DWORD, const HANDLE*, BOOL, DWORD).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_WaitForMultipleObjects(
        const uint32_t count, const uint32_t handles, const int32_t waitAll,
        const uint32_t milliseconds)
    {
        if (count == 0 || !handles)
            return kWaitFailed;

        std::vector<SyncObject*> objects;
        objects.reserve(count);
        for (uint32_t i = 0; i < count; ++i)
        {
            const uint32_t handle =
                reinterpret_cast<const uint32_t*>(static_cast<uintptr_t>(handles))[i];
            SyncObject* const object = LookupSyncObject(handle);
            if (!object)
                return kWaitFailed;
            objects.push_back(object);
        }

        const uint64_t deadline =
            milliseconds == kInfinite ? 0 : MonotonicMilliseconds() + milliseconds;
        while (true)
        {
            if (waitAll)
            {
                bool allReady = true;
                for (SyncObject* const object : objects)
                    if (!SyncIsReady(object))
                    {
                        allReady = false;
                        break;
                    }
                if (allReady)
                {
                    for (SyncObject* const object : objects)
                        SyncConsume(object);
                    return kWaitObject0;
                }
            }
            else
            {
                for (uint32_t i = 0; i < objects.size(); ++i)
                    if (SyncConsume(objects[i]))
                        return kWaitObject0 + i;
            }

            if (milliseconds == 0)
                return kWaitTimeout;
            if (milliseconds != kInfinite &&
                MonotonicMilliseconds() >= deadline)
                return kWaitTimeout;

            struct timespec pause = {};
            pause.tv_nsec = 1000000L; // 1 ms polling interval.
            nanosleep(&pause, nullptr);
        }
    }

    // BOOL WINAPI SetStdHandle(DWORD, HANDLE).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_SetStdHandle(
        const uint32_t, const uint32_t)
    {
        return 1;
    }

    // BOOL WINAPI SetEnvironmentVariableA(LPCSTR, LPCSTR).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_SetEnvironmentVariableA(
        const char* name, const char* value)
    {
        if (!name)
            return 0;
        if (value)
            setenv(name, value, 1);
        else
            unsetenv(name);
        return 1;
    }

    // HGLOBAL WINAPI LoadResource(HMODULE, HRSRC).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_LoadResource(
        const uint32_t, const uint32_t resource)
    {
        return resource;
    }

    // LPVOID WINAPI LockResource(HGLOBAL).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_LockResource(const uint32_t handle)
    {
        return handle;
    }

    // HRSRC WINAPI FindResourceExA(HMODULE, LPCSTR, LPCSTR, WORD).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_FindResourceExA(
        const uint32_t, const char*, const char*, const uint32_t)
    {
        return 0;
    }

    // VOID WINAPI ExitProcess(UINT uExitCode).
    extern "C" void __attribute__((stdcall, force_align_arg_pointer)) Shim_ExitProcess(const uint32_t code)
    {
        std::fflush(nullptr);
        _exit(static_cast<int>(code));
    }

    // BOOL WINAPI TerminateProcess(HANDLE, UINT).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_TerminateProcess(
        const uint32_t, const uint32_t code)
    {
        std::fflush(nullptr);
        _exit(static_cast<int>(code));
    }

    // DWORD WINAPI GetVersion(void).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_GetVersion()
    {
        // Windows XP, 5.1.2600: (build << 16) | (minor << 8) | major.
        return 0x0A280105u;
    }

    // LONG WINAPI InterlockedIncrement(LONG volatile*).
    extern "C" int32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_InterlockedIncrement(
        volatile int32_t* target)
    {
        return __sync_add_and_fetch(target, 1);
    }

    // LONG WINAPI InterlockedDecrement(LONG volatile*).
    extern "C" int32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_InterlockedDecrement(
        volatile int32_t* target)
    {
        return __sync_sub_and_fetch(target, 1);
    }

    // BOOL WINAPI TerminateThread(HANDLE, DWORD).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_TerminateThread(
        const uint32_t handle, const uint32_t exitCode)
    {
        SyncObject* const object = LookupSyncObject(handle);
        if (!object || object->kind != SyncKind::Thread)
            return 0;
        pthread_mutex_lock(&object->mutex);
        object->exitCode = exitCode;
        object->finished = true;
        pthread_cond_broadcast(&object->cond);
        pthread_mutex_unlock(&object->mutex);
        // The host thread is not forcefully cancelled; the object is marked
        // finished so WaitForSingleObject/GetExitCodeThread observe the state.
        return 1;
    }

    // BOOL WINAPI SetThreadPriority(HANDLE, int).
    extern "C" int __attribute__((stdcall, force_align_arg_pointer)) Shim_SetThreadPriority(
        const uint32_t, const int32_t)
    {
        return 1;
    }

    // DWORD WINAPI SuspendThread(HANDLE).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_SuspendThread(
        const uint32_t handle)
    {
        SyncObject* const object = LookupSyncObject(handle);
        if (!object || object->kind != SyncKind::Thread)
            return 0xFFFFFFFFu;
        pthread_mutex_lock(&object->mutex);
        const uint32_t previous = object->suspended ? 1u : 0u;
        object->suspended = true;
        pthread_mutex_unlock(&object->mutex);
        return previous;
    }

    // DWORD WINAPI ResumeThread(HANDLE).
    extern "C" uint32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_ResumeThread(
        const uint32_t handle)
    {
        SyncObject* const object = LookupSyncObject(handle);
        if (!object || object->kind != SyncKind::Thread)
            return 0xFFFFFFFFu;
        pthread_mutex_lock(&object->mutex);
        const uint32_t previous = object->suspended ? 1u : 0u;
        object->suspended = false;
        pthread_cond_broadcast(&object->cond);
        pthread_mutex_unlock(&object->mutex);
        return previous;
    }

    // VOID WINAPI RtlUnwind(PVOID, PVOID, PEXCEPTION_RECORD, PVOID).
    extern "C" void __attribute__((stdcall, force_align_arg_pointer)) Shim_RtlUnwind(
        const uint32_t, const uint32_t, const uint32_t, const uint32_t)
    {
    }

    // VOID WINAPI RaiseException(DWORD, DWORD, DWORD, const DWORD*).
    extern "C" void __attribute__((stdcall, force_align_arg_pointer)) Shim_RaiseException(
        const uint32_t code, const uint32_t flags, const uint32_t count,
        const uint32_t arguments)
    {
        std::fprintf(stderr,
                     "RaiseException(code=%08x, flags=%x, count=%u, args=%08x)\n",
                     code, flags, count, arguments);
        std::fflush(stderr);
    }

    // LONG WINAPI UnhandledExceptionFilter(EXCEPTION_POINTERS*).
    extern "C" int32_t __attribute__((stdcall, force_align_arg_pointer)) Shim_UnhandledExceptionFilter(
        const uint32_t)
    {
        return 1; // EXCEPTION_EXECUTE_HANDLER
    }
}

bool CompatReadFileHandle(const uint32_t handle, void* const buffer,
                            const size_t length, size_t* const bytesRead)
{
    if (!buffer)
        return false;
    pthread_mutex_lock(&g_OpenFilesLock);
    auto open = OpenFiles().find(handle);
    if (open == OpenFiles().end() || !open->second.file)
    {
        pthread_mutex_unlock(&g_OpenFilesLock);
        return false;
    }
    const size_t result = fread(buffer, 1, length, open->second.file);
    const bool ok = !ferror(open->second.file);
    pthread_mutex_unlock(&g_OpenFilesLock);
    if (bytesRead)
        *bytesRead = result;
    return ok;
}

bool CompatSeekFileHandle(const uint32_t handle, const int64_t offset,
                           const int origin, int64_t* const newPosition)
{
    pthread_mutex_lock(&g_OpenFilesLock);
    auto open = OpenFiles().find(handle);
    if (open == OpenFiles().end() || !open->second.file)
    {
        pthread_mutex_unlock(&g_OpenFilesLock);
        return false;
    }
    const int result = fseek(open->second.file, static_cast<long>(offset), origin);
    const long position = result == 0 ? ftell(open->second.file) : -1;
    pthread_mutex_unlock(&g_OpenFilesLock);
    if (result != 0 || position < 0)
        return false;
    if (newPosition)
        *newPosition = position;
    return true;
}

int64_t CompatGetFileSizeHandle(const uint32_t handle)
{
    pthread_mutex_lock(&g_OpenFilesLock);
    auto open = OpenFiles().find(handle);
    if (open == OpenFiles().end() || !open->second.file)
    {
        pthread_mutex_unlock(&g_OpenFilesLock);
        return -1;
    }
    const long current = ftell(open->second.file);
    fseek(open->second.file, 0, SEEK_END);
    const long size = ftell(open->second.file);
    fseek(open->second.file, current, SEEK_SET);
    pthread_mutex_unlock(&g_OpenFilesLock);
    return size;
}

int64_t CompatGetFilePositionHandle(const uint32_t handle)
{
    pthread_mutex_lock(&g_OpenFilesLock);
    auto open = OpenFiles().find(handle);
    if (open == OpenFiles().end() || !open->second.file)
    {
        pthread_mutex_unlock(&g_OpenFilesLock);
        return -1;
    }
    const long position = ftell(open->second.file);
    pthread_mutex_unlock(&g_OpenFilesLock);
    return position;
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

const char* Win32ModulePath()
{
    return g_ModulePath.c_str();
}

const std::vector<Win32Shim>& GetWin32Shims()
{
    static const std::vector<Win32Shim> shims = [] {
        std::vector<Win32Shim> list = {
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
        { "KERNEL32.dll", "IsDebuggerPresent", FunctionAddress(&Shim_IsDebuggerPresent) },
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
        { "USER32.dll", "GetCursorPos", FunctionAddress(&Shim_GetCursorPos) },
        { "USER32.dll", "ScreenToClient", FunctionAddress(&Shim_ScreenToClient) },
        { "USER32.dll", "ClientToScreen", FunctionAddress(&Shim_ClientToScreen) },
        { "USER32.dll", "SetCapture", FunctionAddress(&Shim_SetCapture) },
        { "USER32.dll", "ReleaseCapture", FunctionAddress(&Shim_ReleaseCapture) },
        { "USER32.dll", "ClipCursor", FunctionAddress(&Shim_ClipCursor) },
        { "USER32.dll", "GetWindowLongA", FunctionAddress(&Shim_GetWindowLongA) },
        { "USER32.dll", "GetClassLongA", FunctionAddress(&Shim_GetClassLongA) },
        { "USER32.dll", "GetMenu", FunctionAddress(&Shim_GetMenu) },
        { "USER32.dll", "SetMenu", FunctionAddress(&Shim_SetMenu) },
        { "USER32.dll", "SetWindowPos", FunctionAddress(&Shim_SetWindowPos) },
        { "USER32.dll", "GetWindowPlacement", FunctionAddress(&Shim_GetWindowPlacement) },
        { "USER32.dll", "SendMessageA", FunctionAddress(&Shim_SendMessageA) },
        { "USER32.dll", "WaitMessage", FunctionAddress(&Shim_WaitMessage) },
        { "USER32.dll", "SetActiveWindow", FunctionAddress(&Shim_SetActiveWindow) },
        { "USER32.dll", "MessageBoxW", FunctionAddress(&Shim_MessageBoxW) },
        { "WINMM.dll", "timeGetTime", FunctionAddress(&Shim_timeGetTime) },
        { "SHELL32.dll", "SHGetFolderPathA", FunctionAddress(&Shim_SHGetFolderPathA) },
        { "GDI32.dll", "CreateCompatibleDC", FunctionAddress(&Shim_CreateCompatibleDC) },
        { "GDI32.dll", "DeleteDC", FunctionAddress(&Shim_DeleteDC) },
        { "GDI32.dll", "CreateCompatibleBitmap", FunctionAddress(&Shim_CreateCompatibleBitmap) },
        { "GDI32.dll", "SelectObject", FunctionAddress(&Shim_SelectObject) },
        { "GDI32.dll", "DeleteObject", FunctionAddress(&Shim_DeleteObject) },
        { "GDI32.dll", "CreateSolidBrush", FunctionAddress(&Shim_CreateSolidBrush) },
        { "GDI32.dll", "BitBlt", FunctionAddress(&Shim_BitBlt) },
        { "GDI32.dll", "GetObjectA", FunctionAddress(&Shim_GetObjectA) },
        { "KERNEL32.dll", "LoadLibraryA", FunctionAddress(&Shim_LoadLibraryA) },
        { "KERNEL32.dll", "FreeLibrary", FunctionAddress(&Shim_FreeLibrary) },
        { "KERNEL32.dll", "VirtualAlloc", FunctionAddress(&Shim_VirtualAlloc) },
        { "KERNEL32.dll", "VirtualFree", FunctionAddress(&Shim_VirtualFree) },
        { "KERNEL32.dll", "VirtualProtect", FunctionAddress(&Shim_VirtualProtect) },
        { "KERNEL32.dll", "VirtualQuery", FunctionAddress(&Shim_VirtualQuery) },
        { "KERNEL32.dll", "InterlockedExchange", FunctionAddress(&Shim_InterlockedExchange) },
        { "KERNEL32.dll", "IsBadCodePtr", FunctionAddress(&Shim_IsBadCodePtr) },
        { "KERNEL32.dll", "IsBadReadPtr", FunctionAddress(&Shim_IsBadReadPtr) },
        { "KERNEL32.dll", "IsBadWritePtr", FunctionAddress(&Shim_IsBadWritePtr) },
        { "KERNEL32.dll", "IsProcessorFeaturePresent", FunctionAddress(&Shim_IsProcessorFeaturePresent) },
        { "KERNEL32.dll", "GetSystemInfo", FunctionAddress(&Shim_GetSystemInfo) },
        { "KERNEL32.dll", "GlobalMemoryStatus", FunctionAddress(&Shim_GlobalMemoryStatus) },
        { "KERNEL32.dll", "GetUserDefaultLCID", FunctionAddress(&Shim_GetUserDefaultLCID) },
        { "KERNEL32.dll", "IsValidCodePage", FunctionAddress(&Shim_IsValidCodePage) },
        { "KERNEL32.dll", "IsValidLocale", FunctionAddress(&Shim_IsValidLocale) },
        { "KERNEL32.dll", "GetLocaleInfoA", FunctionAddress(&Shim_GetLocaleInfoA) },
        { "KERNEL32.dll", "GetLocaleInfoW", FunctionAddress(&Shim_GetLocaleInfoW) },
        { "KERNEL32.dll", "LCMapStringA", FunctionAddress(&Shim_LCMapStringA) },
        { "KERNEL32.dll", "CompareStringA", FunctionAddress(&Shim_CompareStringA) },
        { "KERNEL32.dll", "CompareStringW", FunctionAddress(&Shim_CompareStringW) },
        { "KERNEL32.dll", "GetStringTypeA", FunctionAddress(&Shim_GetStringTypeA) },
        { "KERNEL32.dll", "GetTimeZoneInformation", FunctionAddress(&Shim_GetTimeZoneInformation) },
        { "KERNEL32.dll", "FileTimeToSystemTime", FunctionAddress(&Shim_FileTimeToSystemTime) },
        { "KERNEL32.dll", "FileTimeToLocalFileTime", FunctionAddress(&Shim_FileTimeToLocalFileTime) },
        { "KERNEL32.dll", "CreateFileA", FunctionAddress(&Shim_CreateFileA) },
        { "KERNEL32.dll", "CreateFileW", FunctionAddress(&Shim_CreateFileW) },
        { "KERNEL32.dll", "FindClose", FunctionAddress(&Shim_FindClose) },
        { "KERNEL32.dll", "FindFirstFileA", FunctionAddress(&Shim_FindFirstFileA) },
        { "KERNEL32.dll", "FindNextFileA", FunctionAddress(&Shim_FindNextFileA) },
        { "KERNEL32.dll", "SetFilePointer", FunctionAddress(&Shim_SetFilePointer) },
        { "KERNEL32.dll", "GetFileSize", FunctionAddress(&Shim_GetFileSize) },
        { "KERNEL32.dll", "SetEndOfFile", FunctionAddress(&Shim_SetEndOfFile) },
        { "KERNEL32.dll", "FlushFileBuffers", FunctionAddress(&Shim_FlushFileBuffers) },
        { "KERNEL32.dll", "DeleteFileA", FunctionAddress(&Shim_DeleteFileA) },
        { "KERNEL32.dll", "MoveFileExA", FunctionAddress(&Shim_MoveFileExA) },
        { "KERNEL32.dll", "CreateDirectoryA", FunctionAddress(&Shim_CreateDirectoryA) },
        { "KERNEL32.dll", "RemoveDirectoryA", FunctionAddress(&Shim_RemoveDirectoryA) },
        { "KERNEL32.dll", "CopyFileA", FunctionAddress(&Shim_CopyFileA) },
        { "KERNEL32.dll", "SetFileAttributesA", FunctionAddress(&Shim_SetFileAttributesA) },
        { "KERNEL32.dll", "GetDiskFreeSpaceExA", FunctionAddress(&Shim_GetDiskFreeSpaceExA) },
        { "KERNEL32.dll", "FormatMessageA", FunctionAddress(&Shim_FormatMessageA) },
        { "KERNEL32.dll", "LocalFree", FunctionAddress(&Shim_LocalFree) },
        { "KERNEL32.dll", "CreateEventA", FunctionAddress(&Shim_CreateEventA) },
        { "KERNEL32.dll", "OpenEventA", FunctionAddress(&Shim_OpenEventA) },
        { "KERNEL32.dll", "SetEvent", FunctionAddress(&Shim_SetEvent) },
        { "KERNEL32.dll", "ResetEvent", FunctionAddress(&Shim_ResetEvent) },
        { "KERNEL32.dll", "CreateSemaphoreA", FunctionAddress(&Shim_CreateSemaphoreA) },
        { "KERNEL32.dll", "ReleaseSemaphore", FunctionAddress(&Shim_ReleaseSemaphore) },
        { "KERNEL32.dll", "CreateThread", FunctionAddress(&Shim_CreateThread) },
        { "KERNEL32.dll", "GetExitCodeThread", FunctionAddress(&Shim_GetExitCodeThread) },
        { "KERNEL32.dll", "CreateFileMappingA", FunctionAddress(&Shim_CreateFileMappingA) },
        { "KERNEL32.dll", "MapViewOfFile", FunctionAddress(&Shim_MapViewOfFile) },
        { "KERNEL32.dll", "UnmapViewOfFile", FunctionAddress(&Shim_UnmapViewOfFile) },
        { "KERNEL32.dll", "WaitForSingleObject", FunctionAddress(&Shim_WaitForSingleObject) },
        { "KERNEL32.dll", "WaitForMultipleObjects", FunctionAddress(&Shim_WaitForMultipleObjects) },
        { "KERNEL32.dll", "SetStdHandle", FunctionAddress(&Shim_SetStdHandle) },
        { "KERNEL32.dll", "SetEnvironmentVariableA", FunctionAddress(&Shim_SetEnvironmentVariableA) },
        { "KERNEL32.dll", "LoadResource", FunctionAddress(&Shim_LoadResource) },
        { "KERNEL32.dll", "LockResource", FunctionAddress(&Shim_LockResource) },
        { "KERNEL32.dll", "FindResourceExA", FunctionAddress(&Shim_FindResourceExA) },
        { "KERNEL32.dll", "ExitProcess", FunctionAddress(&Shim_ExitProcess) },
        { "KERNEL32.dll", "TerminateProcess", FunctionAddress(&Shim_TerminateProcess) },
        { "KERNEL32.dll", "GetVersion", FunctionAddress(&Shim_GetVersion) },
        { "KERNEL32.dll", "InterlockedIncrement", FunctionAddress(&Shim_InterlockedIncrement) },
        { "KERNEL32.dll", "InterlockedDecrement", FunctionAddress(&Shim_InterlockedDecrement) },
        { "KERNEL32.dll", "TerminateThread", FunctionAddress(&Shim_TerminateThread) },
        { "KERNEL32.dll", "SetThreadPriority", FunctionAddress(&Shim_SetThreadPriority) },
        { "KERNEL32.dll", "SuspendThread", FunctionAddress(&Shim_SuspendThread) },
        { "KERNEL32.dll", "ResumeThread", FunctionAddress(&Shim_ResumeThread) },
        { "KERNEL32.dll", "RtlUnwind", FunctionAddress(&Shim_RtlUnwind) },
        { "KERNEL32.dll", "RaiseException", FunctionAddress(&Shim_RaiseException) },
        { "KERNEL32.dll", "UnhandledExceptionFilter", FunctionAddress(&Shim_UnhandledExceptionFilter) },
        };
        AddDirectInputShims(list);
        AddDirectSoundShims(list);
        AddD3d9Shims(list);
        AddBinkShims(list);
        return list;
    }();
    return shims;
}
