#include "executor.h"
#include "resolution.h"
#include "resolution_compat.h"
#include "mission_compat.h"
#include "inline_hook.h"
#include <cstdlib>
#include "game_trace.h"
#include "win32_shims.h"

#include <asm/ldt.h>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <pthread.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <vector>

#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif
#ifndef MAP_32BIT
#define MAP_32BIT 0x40
#endif

namespace
{
    std::mutex g_ImagePageProtectionMutex;
    std::map<uintptr_t, int> g_ImagePageProtections;

    // See PORT_NOTES §289. Keep the engine's allocation and count intact.
    using SetMode = uint32_t (__attribute__((thiscall)) *)(void*, uint32_t, uint32_t);
    SetMode setOriginal = nullptr;

    // The settings script reapplies its saved mode after the intro. Let the
    // engine update HUD metrics using the launch dimensions on every call.
    uint32_t __attribute__((thiscall, force_align_arg_pointer))
    SetLaunchMode(void* renderer, uint32_t width, uint32_t height)
    {
        if (width != requestedMode.width || height != requestedMode.height)
            std::fprintf(stderr, "Keeping --resolution=%ux%u over game request %ux%u\n",
                         requestedMode.width, requestedMode.height, width, height);
        return setOriginal(renderer, requestedMode.width, requestedMode.height);
    }

    bool InstallLaunchResolution(const PeImage& image, uint32_t base, std::string& error)
    {
        constexpr uint32_t setter = 0x5bf90;
        constexpr uint8_t setterSignature[] = {0x83,0xec,0x08,0x53,0x8b,0x5c,0x24,0x14};
        if (image.Mapped().size() < setter + sizeof(setterSignature) ||
            std::memcmp(image.Mapped().data() + setter, setterSignature, sizeof(setterSignature)))
        {
            error = "Unsupported executable for --resolution";
            return false;
        }
        uint32_t trampoline = 0;
        if (!CompatInstallInlineHook(base + setter, reinterpret_cast<uint32_t>(&SetLaunchMode),
                                     sizeof(setterSignature), &trampoline, &error))
            return false;
        setOriginal = reinterpret_cast<SetMode>(trampoline);
        return true;
    }

    // One entry per generated import thunk, in global thunk order. The thunk
    // pushes its index and calls ImportTrap, which reports the missing symbol.
    struct ImportRef
    {
        std::string module;
        std::string symbol;
        uint16_t ordinal = 0;
        bool byOrdinal = false;
    };

    std::vector<ImportRef>& ImportRefs()
    {
        static std::vector<ImportRef> refs;
        return refs;
    }

    // Reached from the generated import thunks. The thunk pushes the import
    // index and calls this function, so the index is its first cdecl argument.
    extern "C" void ImportTrap(const uint32_t index)
    {
        const std::vector<ImportRef>& refs = ImportRefs();
        if (index < refs.size())
        {
            const ImportRef& imported = refs[index];
            if (imported.byOrdinal)
                std::fprintf(stderr, "unimplemented import: %s!#%u (index %u)\n",
                             imported.module.c_str(), imported.ordinal, index);
            else
                std::fprintf(stderr, "unimplemented import: %s!%s (index %u)\n",
                             imported.module.c_str(), imported.symbol.c_str(), index);
        }
        else
        {
            std::fprintf(stderr, "unimplemented import index %u\n", index);
        }

        std::fflush(stderr);
        _exit(127);
    }

    void Write32(uint8_t* const data, const uint32_t value)
    {
        std::memcpy(data, &value, sizeof(value));
    }

    void* FindShim(const PeImport& imported)
    {
        for (const Win32Shim& shim : GetWin32Shims())
        {
            if (strcasecmp(shim.module, imported.module.c_str()) != 0)
                continue;
            if (imported.byOrdinal)
            {
                if (shim.ordinal != 0 && shim.ordinal == imported.ordinal)
                    return shim.address;
            }
            else if (std::strcmp(shim.symbol, imported.symbol.c_str()) == 0)
            {
                return shim.address;
            }
        }
        return nullptr;
    }

    // W^X helper: mappings are created writable and only switched to
    // executable after their code bytes are final. Android's SELinux policy
    // can reject PROT_WRITE|PROT_EXEC anonymous mappings.
    bool ProtectRange(void* const address, const size_t size,
                      const int protection, const char* const what,
                      std::string& error)
    {
        if (!size)
            return true;
        if (mprotect(address, size, protection) != 0)
        {
            error = std::string("mprotect(") + what + ") failed: " +
                    std::strerror(errno);
            return false;
        }
        return true;
    }

    bool ProtectExecutableRange(void* const address, const size_t size,
                                const char* const what, std::string& error)
    {
        const long pageSize = sysconf(_SC_PAGESIZE);
        if (pageSize <= 0)
        {
            error = "cannot determine page size";
            return false;
        }
        const size_t rounded =
            (size + static_cast<size_t>(pageSize) - 1) /
            static_cast<size_t>(pageSize) * static_cast<size_t>(pageSize);
        return ProtectRange(address, rounded, PROT_READ | PROT_EXEC, what, error);
    }

    // Allocates one 16-byte thunk per import in a single mapping:
    //   push <index>
    //   call ImportTrap
    //   int3
    // The mapping starts writable and is finalized read+executable once all
    // stubs have been written.
    uint8_t* AllocateThunks(const size_t count)
    {
        if (!count)
            return nullptr;
        const size_t stubSize = 16;
        void* const stubs = mmap(nullptr, count * stubSize,
                                  PROT_READ | PROT_WRITE,
                                  MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (stubs == MAP_FAILED)
            return nullptr;
        return static_cast<uint8_t*>(stubs);
    }

    bool FinalizeThunks(uint8_t* const thunks, const size_t count,
                        std::string& error)
    {
        if (!thunks || !count)
            return true;
        return ProtectExecutableRange(thunks, count * 16, "import thunks", error);
    }

    // Applies the PE section characteristics as page protections after all
    // loader writes (import patching, inline hooks) have finished. Code stays
    // read+executable and data stays read+write, so no page is ever W+X.
    bool ProtectImageSections(const PeImage& image, uint8_t* const loaded,
                              std::string& error)
    {
        const long pageSize = sysconf(_SC_PAGESIZE);
        if (pageSize <= 0)
        {
            error = "cannot determine page size";
            return false;
        }
        const uint32_t imageSize = image.SizeOfImage();
        const size_t pages =
            (static_cast<size_t>(imageSize) + pageSize - 1) / pageSize;
        std::vector<int> protections(pages, PROT_READ);

        constexpr uint32_t kRead = 0x40000000u;
        constexpr uint32_t kWrite = 0x80000000u;
        constexpr uint32_t kExecute = 0x20000000u;
        for (const PeSection& section : image.Sections())
        {
            if (section.virtualAddress >= imageSize)
                continue;
            const uint32_t span = std::max(section.virtualSize, section.rawSize);
            const uint64_t end = std::min<uint64_t>(
                imageSize, uint64_t(section.virtualAddress) + span);
            if (end <= section.virtualAddress)
                continue;
            int prot = 0;
            if (section.characteristics & kRead)
                prot |= PROT_READ;
            if (section.characteristics & kWrite)
                prot |= PROT_WRITE;
            if (section.characteristics & kExecute)
                prot |= PROT_EXEC;
            if (prot == 0)
                prot = PROT_READ;
            const size_t first =
                static_cast<size_t>(section.virtualAddress) /
                static_cast<size_t>(pageSize);
            const size_t last =
                (static_cast<size_t>(end) + static_cast<size_t>(pageSize) - 1) /
                static_cast<size_t>(pageSize);
            for (size_t page = first; page < last && page < pages; ++page)
                protections[page] |= prot;
        }

        size_t runStart = 0;
        while (runStart < pages)
        {
            if ((protections[runStart] & (PROT_WRITE | PROT_EXEC)) ==
                (PROT_WRITE | PROT_EXEC))
            {
                error = "image section layout requires a writable+executable page";
                return false;
            }
            size_t runEnd = runStart + 1;
            while (runEnd < pages &&
                   protections[runEnd] == protections[runStart])
                ++runEnd;
            if (!ProtectRange(loaded + runStart * static_cast<size_t>(pageSize),
                              (runEnd - runStart) * static_cast<size_t>(pageSize),
                              protections[runStart], "image section", error))
                return false;
            {
                std::lock_guard<std::mutex> lock(g_ImagePageProtectionMutex);
                for (size_t page = runStart; page < runEnd; ++page)
                {
                    const uintptr_t address =
                        reinterpret_cast<uintptr_t>(loaded) +
                        page * static_cast<size_t>(pageSize);
                    g_ImagePageProtections[address] = protections[runStart];
                }
            }
            runStart = runEnd;
        }
        return true;
    }

    void PatchImports(uint8_t* const loaded, const std::vector<PeImport>& imports,
                       const uint32_t thunkIndexBase, uint8_t* const thunks)
    {
        const size_t stubSize = 16;
        for (size_t i = 0; i < imports.size(); ++i)
        {
            const uint32_t globalIndex =
                thunkIndexBase + static_cast<uint32_t>(i);
            uint8_t* const stub = thunks + i * stubSize;
            stub[0] = 0x68; // push imm32
            Write32(stub + 1, globalIndex);
            stub[5] = 0xE8; // call rel32
            const uintptr_t next = reinterpret_cast<uintptr_t>(stub + 10);
            const uintptr_t target = reinterpret_cast<uintptr_t>(&ImportTrap);
            Write32(stub + 6, static_cast<uint32_t>(target - next));
            stub[10] = 0xCC; // int3 if the trap ever returns

            uint8_t* const slot = loaded + imports[i].iatRva;
            void* const shim = FindShim(imports[i]);
            Write32(slot, static_cast<uint32_t>(reinterpret_cast<uintptr_t>(
                shim ? shim : static_cast<void*>(stub))));
        }
    }

    // ----- Loaded module table --------------------------------------------
    struct LoadedModule
    {
        std::string name; // lower-case base name, e.g. "dieselpowerimplementation.dll"
        std::string path; // host path the image was read from
        uint32_t base = 0;
        uint32_t size = 0;
        std::vector<PeExport> exports;
    };

    std::vector<LoadedModule>& LoadedModules()
    {
        static std::vector<LoadedModule> modules;
        return modules;
    }

    std::string LowerBaseName(const char* path)
    {
        std::string name = path ? path : "";
        const size_t slash = name.find_last_of("\\/");
        if (slash != std::string::npos)
            name = name.substr(slash + 1);
        for (char& ch : name)
            ch = static_cast<char>(tolower(static_cast<unsigned char>(ch)));
        return name;
    }

    std::string ExecutableDirectory()
    {
        const std::string modulePath = Win32ModulePath();
        const size_t slash = modulePath.find_last_of("\\/");
        return slash == std::string::npos ? std::string()
                                           : modulePath.substr(0, slash);
    }

    bool FileExists(const std::string& path)
    {
        struct stat info = {};
        return stat(path.c_str(), &info) == 0 && S_ISREG(info.st_mode);
    }

    // Maps a Windows module name to a host path: absolute C:\ paths use the
    // same C:\ -> / convention as the Win32 file shims; bare names are looked
    // up next to the executable first, then in the current directory.
    std::string ResolveLibraryPath(const char* name)
    {
        if (!name || !*name)
            return std::string();
        std::string text = name;
        if (text.size() > 1 && text[1] == ':')
        {
            for (char& ch : text)
                if (ch == '\\')
                    ch = '/';
            if (text.size() >= 2 && tolower(
                    static_cast<unsigned char>(text[0])) == 'c')
                text = text.substr(2);
            return text;
        }
        for (char& ch : text)
            if (ch == '\\')
                ch = '/';
        if (text.find('/') != std::string::npos)
        {
            if (FileExists(text))
                return text;
            const std::string nextToExe = ExecutableDirectory() + "/" + text;
            if (FileExists(nextToExe))
                return nextToExe;
            return text;
        }
        const std::string nextToExe = ExecutableDirectory() + "/" + text;
        if (FileExists(nextToExe))
            return nextToExe;
        return text;
    }

    LoadedModule* FindLoadedModuleByBase(const uint32_t base)
    {
        for (LoadedModule& module : LoadedModules())
            if (module.base == base)
                return &module;
        return nullptr;
    }

    uint32_t CurrentStackPointer()
    {
        uintptr_t stack = 0;
        asm volatile("mov %%esp, %0" : "=r"(stack));
        return static_cast<uint32_t>(stack);
    }

    uint16_t ReadFsSelector()
    {
        uint16_t selector = 0;
        asm volatile("mov %%fs, %0" : "=r"(selector));
        return selector;
    }

    uint16_t ReadGsSelector()
    {
        uint16_t selector = 0;
        asm volatile("mov %%gs, %0" : "=r"(selector));
        return selector;
    }

    void WriteFsSelector(const uint16_t selector)
    {
        asm volatile("mov %0, %%fs" : : "r"(selector));
    }

    void Write8(uint8_t* const data, const uint8_t value)
    {
        *data = value;
    }

    // Process PEB shared by every thread's TEB.
    uint32_t g_ProcessPebAddress = 0;

    // Android's i386 kernel exposes three GDT TLS slots (12..14 when the
    // 32-bit process runs on an x86_64 kernel). The dynamic linker leaks its
    // temporary TLS slot (12), bionic uses %gs (13), and ART uses %fs (14) on
    // Java threads. Child threads also inherit the parent's tls_array, so the
    // allocate-a-free-slot form (entry_number = -1) can fail with ESRCH. We
    // explicitly reuse the linker's abandoned slot (12) for the Windows TEB
    // without touching bionic's or ART's selectors. modify_ldt is blocked by
    // Android's seccomp filter (SIGSYS), so it is only a desktop fallback.
    std::atomic<uint32_t> g_NextLdtEntry{0};
    std::atomic<uint16_t> g_HostFsSelector{0};
    std::atomic<uint16_t> g_TebSelector{0};
    constexpr uint32_t kLdtEntryCount = 8192;

    // Per-thread selectors used by CompatHostFsScope. Android's ART keeps its
    // thread state in %fs, so calls into SDL2/JNI must temporarily restore the
    // selector that was active before we installed the Windows TEB. These use
    // bionic %gs TLS (not %fs) and are safe while %fs points at our TEB.
    thread_local uint16_t g_ThreadHostFsSelector = 0;
    thread_local uint16_t g_ThreadTebSelector = 0;
    thread_local int g_HostFsDepth = 0;

    // Allocates a GDT (or desktop LDT) entry addressing the given TEB and
    // returns its selector.
    bool CreateTebSelector(const uint32_t tebWord, uint16_t& selector,
                            std::string& error)
    {
        struct user_desc descriptor = {};
        descriptor.entry_number = 0xFFFFFFFFu;
        descriptor.base_addr = tebWord;
        descriptor.limit = 0xFFFFFFFFu;
        descriptor.seg_32bit = 1;
        descriptor.contents = 0;
        descriptor.read_exec_only = 0;
        descriptor.limit_in_pages = 1;
        descriptor.seg_not_present = 0;
        descriptor.useable = 1;

        if (syscall(SYS_set_thread_area, &descriptor) == 0)
        {
            selector = static_cast<uint16_t>((descriptor.entry_number << 3) | 3);
            g_TebSelector.store(selector);
            return true;
        }

        const int gdtErrno = errno;
        std::string gdtError = "set_thread_area(-1) failed for the Windows TEB (errno " +
                               std::to_string(gdtErrno) + ": " +
                               std::strerror(gdtErrno) + ")";
        const uint16_t fsSelector = ReadFsSelector();
        const uint16_t gsSelector = ReadGsSelector();
        const uint16_t hostFs = g_HostFsSelector.load();
        const uint16_t tebSelector = g_TebSelector.load();

        // Reuse a fixed GDT TLS slot explicitly. Slot 12 is the linker's
        // abandoned temporary TLS entry on Android x86; 14 is the top TLS entry
        // on x86_64 kernels; 8/7/6 cover a true 32-bit kernel. Never overwrite
        // the selectors bionic uses for %gs or ART uses for %fs. A worker
        // thread may inherit our TEB selector from its parent; in that case
        // overwriting the same slot in the child's tls_array is intended.
        const uint32_t candidates[] = { 12, 14, 8, 7, 6 };
        for (const uint32_t entry : candidates)
        {
            const uint16_t candidateSelector =
                static_cast<uint16_t>((entry << 3) | 3);
            if (fsSelector != 0 && fsSelector == candidateSelector &&
                candidateSelector != tebSelector)
                continue;
            if ((gsSelector != 0 && gsSelector == candidateSelector) ||
                (hostFs != 0 && hostFs == candidateSelector))
                continue;
            descriptor.entry_number = entry;
            if (syscall(SYS_set_thread_area, &descriptor) == 0)
            {
                selector = candidateSelector;
                g_TebSelector.store(selector);
                std::fprintf(stderr,
                             "teb: %s; using explicit GDT entry %u selector 0x%04X (fs=0x%04X gs=0x%04X hostfs=0x%04X)\n",
                             gdtError.c_str(), entry, selector,
                             fsSelector, gsSelector, hostFs);
                std::fflush(stderr);
                return true;
            }
        }

#ifndef __ANDROID__
        const uint32_t slot = g_NextLdtEntry.fetch_add(1);
        if (slot >= kLdtEntryCount)
        {
            error = gdtError + "; no LDT entries remain";
            return false;
        }
        descriptor.entry_number = slot;
        if (syscall(SYS_modify_ldt, 1, &descriptor, sizeof(descriptor)) != 0)
        {
            const int ldtErrno = errno;
            error = gdtError + "; modify_ldt failed (errno " +
                    std::to_string(ldtErrno) + ": " +
                    std::strerror(ldtErrno) + ")";
            return false;
        }

        selector = static_cast<uint16_t>((slot << 3) | 4 | 3);
        std::fprintf(stderr,
                     "teb: %s; using LDT entry %u selector 0x%04X\n",
                     gdtError.c_str(), slot, selector);
        std::fflush(stderr);
        return true;
#else
        error = gdtError + "; no free GDT TLS entry (fs=" +
                std::to_string(ReadFsSelector()) + ", gs=" +
                std::to_string(gsSelector) + ")";
        return false;
#endif
    }

    // Fills a TEB page with the NT_TIB fields plus the process/thread fields
    // read by the MSVC CRT and the Win32 shims.
    void InitializeTeb(uint8_t* const teb, const uint32_t tebWord,
                        const uint32_t pebWord, const uint32_t threadId)
    {
        const uint32_t stack = CurrentStackPointer();
        Write32(teb + 0x00, 0xFFFFFFFFu); // ExceptionList: end of the SEH chain.
        Write32(teb + 0x04, stack + 0x100000u); // StackBase.
        Write32(teb + 0x08, stack - 0x100000u); // StackLimit.
        Write32(teb + 0x0C, 0);            // SubSystemTib.
        Write32(teb + 0x10, 0);            // FiberData.
        Write32(teb + 0x14, 0);            // ArbitraryUserPointer.
        Write32(teb + 0x18, tebWord);      // Self.
        Write32(teb + 0x1C, 0);            // EnvironmentPointer.
        Write32(teb + 0x20, static_cast<uint32_t>(getpid())); // ClientId.Process.
        Write32(teb + 0x24, threadId);     // ClientId.Thread.
        Write32(teb + 0x28, 0);            // ActiveRpcHandle.
        Write32(teb + 0x2C, 0);            // ThreadLocalStoragePointer.
        Write32(teb + 0x30, pebWord);      // ProcessEnvironmentBlock.
        Write32(teb + 0x34, 0);            // LastErrorValue.
    }

    // The original MSVC code addresses its thread environment block through
    // %fs: %fs:0 is the SEH chain and %fs:0x18 is the TEB self pointer. Linux
    // i386 keeps its own TLS in %gs, leaving %fs free for this Windows TEB.
    bool InstallWindowsTeb(const uint32_t imageBase, uint16_t& previousSelector,
                           uint32_t& tebAddress, std::string& error)
    {
        constexpr uint32_t page = 0x1000;
        void* const storage = mmap(nullptr, page * 2, PROT_READ | PROT_WRITE,
                                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (storage == MAP_FAILED)
        {
            error = "cannot allocate the TEB/PEB";
            return false;
        }

        uint8_t* const teb = static_cast<uint8_t*>(storage);
        uint8_t* const peb = teb + page;
        const uint32_t tebWord = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(teb));
        const uint32_t pebWord = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(peb));

        InitializeTeb(teb, tebWord, pebWord,
                       static_cast<uint32_t>(syscall(SYS_gettid)));

        // Minimal PEB. ImageBaseAddress and BeingDebugged are the fields the
        // CRT startup and error paths read before any Win32 shim is needed.
        Write8(peb + 0x00, 0);             // InheritedAddressSpace.
        Write8(peb + 0x01, 0);             // ReadImageFileExecOptions.
        Write8(peb + 0x02, 0);             // BeingDebugged.
        Write32(peb + 0x04, 0);            // Mutant.
        Write32(peb + 0x08, imageBase);    // ImageBaseAddress.
        Write32(peb + 0x0C, 0);            // Ldr.
        Write32(peb + 0x10, 0);            // ProcessParameters.
        Write32(peb + 0x14, 0);            // SubSystemData.
        Write32(peb + 0x18, 0);            // ProcessHeap.
        Write32(peb + 0x1C, 0);            // FastPebLock.
        Write32(peb + 0x20, 0);            // AtlThunkSListPtr.
        Write32(peb + 0x24, 0);            // IFEOKey.
        Write32(peb + 0xA4, 0x00000A00u);  // OS version 10.0 (major/minor packed).
        g_ProcessPebAddress = pebWord;

        previousSelector = ReadFsSelector();
        if (previousSelector != 0)
            g_HostFsSelector.store(previousSelector);

        uint16_t selector = 0;
        if (!CreateTebSelector(tebWord, selector, error))
            return false;

        g_ThreadHostFsSelector = previousSelector;
        g_ThreadTebSelector = selector;
        WriteFsSelector(selector);
        tebAddress = tebWord;
        return true;
    }
}

uint16_t CompatCurrentFsSelector()
{
    return ReadFsSelector();
}

void CompatSetFsSelector(const uint16_t selector)
{
    if (selector != 0)
    {
        // Remember whatever %fs was before the TEB became active so SDL/JNI
        // calls on this thread can temporarily restore it.
        const uint16_t current = ReadFsSelector();
        if (current != selector && g_ThreadHostFsSelector == 0)
            g_ThreadHostFsSelector = current;
        g_ThreadTebSelector = selector;
    }
    WriteFsSelector(selector);
}

#if defined(__ANDROID__) && defined(__i386__)
void CompatEnterHostFs()
{
    if (g_HostFsDepth++ != 0)
        return;
    if (g_ThreadTebSelector != 0 &&
        ReadFsSelector() == g_ThreadTebSelector &&
        g_ThreadHostFsSelector != 0 &&
        g_ThreadHostFsSelector != g_ThreadTebSelector)
    {
        WriteFsSelector(g_ThreadHostFsSelector);
    }
}

void CompatLeaveHostFs()
{
    if (--g_HostFsDepth > 0)
        return;
    if (g_ThreadTebSelector == 0)
        return;
    const uint16_t current = ReadFsSelector();
    if (current != g_ThreadTebSelector)
    {
        // SDL attached this thread to ART on its first JNI call; remember the
        // selector ART allocated so subsequent SDL calls run on ART TLS.
        if (g_ThreadHostFsSelector == 0 && current != 0)
            g_ThreadHostFsSelector = current;
        WriteFsSelector(g_ThreadTebSelector);
    }
}
#endif

uint32_t CompatCurrentTebAddress()
{
    uint32_t value = 0;
    asm volatile("movl %%fs:0x18, %0" : "=r"(value));
    return value;
}

uint32_t CompatCurrentThreadId()
{
    uint32_t value = 0;
    asm volatile("movl %%fs:0x24, %0" : "=r"(value));
    return value;
}

namespace
{
    struct TebTestArgs
    {
        WindowsTeb* teb = nullptr;
        uint32_t threadId = 0;
        bool ok = false;
        std::string error;
    };

    void* TebTestThread(void* raw)
    {
        TebTestArgs* const args = static_cast<TebTestArgs*>(raw);
        WindowsTeb teb;
        if (!CompatCreateThreadTeb(args->threadId, teb, args->error))
            return nullptr;
        CompatSetFsSelector(teb.selector);
        if (CompatCurrentTebAddress() != teb.tebAddress)
        {
            args->error = "worker %fs:0x18 TEB self pointer mismatch";
            return nullptr;
        }
        if (CompatCurrentThreadId() != args->threadId)
        {
            args->error = "worker %fs:0x24 thread id mismatch";
            return nullptr;
        }
        uint32_t peb = 0;
        asm volatile("movl %%fs:0x30, %0" : "=r"(peb));
        if (peb != teb.pebAddress)
        {
            args->error = "worker %fs:0x30 PEB pointer mismatch";
            return nullptr;
        }
        args->ok = true;
        return nullptr;
    }
}

bool CompatSelfTestTeb(std::string& error)
{
    uint16_t previousSelector = 0;
    uint32_t tebAddress = 0;
    if (!InstallWindowsTeb(0x400000, previousSelector, tebAddress, error))
        return false;

    bool ok = true;
    if (CompatCurrentTebAddress() != tebAddress)
    {
        error = "main %fs:0x18 TEB self pointer mismatch";
        ok = false;
    }
    (void)previousSelector;

    if (ok)
    {
        TebTestArgs args;
        args.threadId = 0x1234u;
        pthread_t thread;
        if (pthread_create(&thread, nullptr, &TebTestThread, &args) != 0)
        {
            error = "pthread_create failed during TEB probe";
            ok = false;
        }
        else
        {
            pthread_join(thread, nullptr);
            if (!args.ok)
            {
                error = args.error;
                ok = false;
            }
        }
    }

    WriteFsSelector(previousSelector);
    g_ThreadTebSelector = 0;
    g_ThreadHostFsSelector = previousSelector;
    return ok;
}

bool CompatSelfTestExecutableMemory(std::string& error)
{
    // mov eax, 42; ret
    constexpr uint8_t code[] = { 0xB8, 0x2A, 0x00, 0x00, 0x00, 0xC3 };
    void* const memory = mmap(nullptr, 0x1000, PROT_READ | PROT_WRITE,
                              MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (memory == MAP_FAILED)
    {
        error = "mmap for executable-memory probe failed";
        return false;
    }
    std::memcpy(memory, code, sizeof(code));
    if (mprotect(memory, 0x1000, PROT_READ | PROT_EXEC) != 0)
    {
        munmap(memory, 0x1000);
        error = "mprotect(PROT_READ|PROT_EXEC) failed";
        return false;
    }
    using Probe = int (*)();
    const int result = reinterpret_cast<Probe>(memory)();
    munmap(memory, 0x1000);
    if (result != 42)
    {
        error = "executable-memory probe returned the wrong value";
        return false;
    }
    return true;
}

bool CompatSelfTestRwxMapping(std::string& error)
{
    void* const memory = mmap(nullptr, 0x1000,
                              PROT_READ | PROT_WRITE | PROT_EXEC,
                              MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (memory == MAP_FAILED)
    {
        error = "anonymous RWX mmap failed";
        return false;
    }
    munmap(memory, 0x1000);
    return true;
}

bool CompatSelfTestFixedImageMapping(std::string& error)
{
    void* const preferred = reinterpret_cast<void*>(static_cast<uintptr_t>(0x400000u));
    void* const memory = mmap(preferred, 0x1000, PROT_READ | PROT_WRITE,
                              MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE,
                              -1, 0);
    if (memory == MAP_FAILED)
    {
        error = "fixed mmap at 0x400000 failed";
        return false;
    }
    if (memory != preferred)
    {
        munmap(memory, 0x1000);
        error = "fixed mmap at 0x400000 returned a different address";
        return false;
    }
    munmap(memory, 0x1000);
    return true;
}

bool CompatCreateThreadTeb(const uint32_t threadId, WindowsTeb& teb,
                             std::string& error)
{
    if (!g_ProcessPebAddress)
    {
        error = "the process PEB has not been installed";
        return false;
    }

    constexpr uint32_t page = 0x1000;
    void* const storage = mmap(nullptr, page, PROT_READ | PROT_WRITE,
                                MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (storage == MAP_FAILED)
    {
        error = "cannot allocate the thread TEB";
        return false;
    }

    const uint32_t tebWord =
        static_cast<uint32_t>(reinterpret_cast<uintptr_t>(storage));
    InitializeTeb(static_cast<uint8_t*>(storage), tebWord, g_ProcessPebAddress,
                   threadId);

    uint16_t selector = 0;
    if (!CreateTebSelector(tebWord, selector, error))
    {
        munmap(storage, page);
        return false;
    }

    teb.storage = storage;
    teb.tebAddress = tebWord;
    teb.pebAddress = g_ProcessPebAddress;
    teb.selector = selector;
    return true;
}

uint32_t CompatLoadLibraryA(const char* name)
{
    if (!name || !*name)
        return Win32ImageBase();

    const std::string wanted = LowerBaseName(name);
    for (const LoadedModule& module : LoadedModules())
        if (module.name == wanted)
            return module.base;

    const std::string path = ResolveLibraryPath(name);
    if (path.empty() || !FileExists(path))
    {
        std::fprintf(stderr, "LoadLibraryA: %s not found (looked at %s)\n",
                     name, path.c_str());
        std::fflush(stderr);
        return 0;
    }

    PeImage image;
    std::string error;
    if (!image.LoadAndParse(path, error))
    {
        std::fprintf(stderr, "LoadLibraryA: cannot load %s: %s\n",
                     name, error.c_str());
        std::fflush(stderr);
        return 0;
    }

    // Prefer the DLL's preferred base; fall back to any free 32-bit address
    // and apply the base relocations for the chosen base.
    uint32_t loadBase = image.ImageBase();
    void* loaded = mmap(reinterpret_cast<void*>(static_cast<uintptr_t>(loadBase)),
                         image.SizeOfImage(), PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE,
                         -1, 0);
    if (loaded == MAP_FAILED)
    {
        loaded = mmap(nullptr, image.SizeOfImage(),
                       PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (loaded == MAP_FAILED)
        {
            std::fprintf(stderr, "LoadLibraryA: cannot map %s\n", name);
            std::fflush(stderr);
            return 0;
        }
        loadBase = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(loaded));
        if (!image.ApplyRelocations(loadBase, error))
        {
            std::fprintf(stderr, "LoadLibraryA: relocation failed for %s: %s\n",
                         name, error.c_str());
            std::fflush(stderr);
            munmap(loaded, image.SizeOfImage());
            return 0;
        }
    }
    else if (!image.ApplyRelocations(loadBase, error))
    {
        std::fprintf(stderr, "LoadLibraryA: relocation validation failed for %s: %s\n",
                     name, error.c_str());
        std::fflush(stderr);
        munmap(loaded, image.SizeOfImage());
        return 0;
    }

    std::memcpy(loaded, image.Mapped().data(), image.SizeOfImage());

    const std::vector<PeImport>& imports = image.Imports();
    const uint32_t thunkIndexBase =
        static_cast<uint32_t>(ImportRefs().size());
    for (const PeImport& imported : imports)
    {
        ImportRef ref;
        ref.module = imported.module;
        ref.symbol = imported.symbol;
        ref.ordinal = imported.ordinal;
        ref.byOrdinal = imported.byOrdinal;
        ImportRefs().push_back(std::move(ref));
    }
    uint8_t* const thunks = AllocateThunks(imports.size());
    if (!imports.empty() && !thunks)
    {
        std::fprintf(stderr, "LoadLibraryA: cannot allocate import thunks for %s\n",
                     name);
        std::fflush(stderr);
        return 0;
    }
    PatchImports(static_cast<uint8_t*>(loaded), imports, thunkIndexBase, thunks);
    if (!FinalizeThunks(thunks, imports.size(), error) ||
        !ProtectImageSections(image, static_cast<uint8_t*>(loaded), error))
    {
        std::fprintf(stderr, "LoadLibraryA: cannot protect %s: %s\n",
                     name, error.c_str());
        std::fflush(stderr);
        return 0;
    }

    LoadedModule module;
    module.name = wanted;
    module.path = path;
    module.base = loadBase;
    module.size = image.SizeOfImage();
    module.exports = image.Exports();
    LoadedModules().push_back(module);

    std::fprintf(stderr,
                 "LoadLibraryA: %s -> 0x%08X (entry 0x%08X, %u exports, %u imports)\n",
                 name, loadBase, loadBase + image.EntryPoint(),
                 static_cast<unsigned>(module.exports.size()),
                 static_cast<unsigned>(imports.size()));
    std::fflush(stderr);

    if (image.EntryPoint())
    {
        using DllMain = int32_t (__attribute__((stdcall)) *)(
            uint32_t, uint32_t, uint32_t);
        DllMain const dllMain = reinterpret_cast<DllMain>(
            static_cast<uintptr_t>(loadBase + image.EntryPoint()));
        const int32_t result = dllMain(loadBase, 1 /* DLL_PROCESS_ATTACH */, 0);
        std::fprintf(stderr, "LoadLibraryA: DllMain(%s) -> %d\n",
                     name, result);
        std::fflush(stderr);
        if (result == 0)
            return 0;
    }

    return loadBase;
}

uint32_t CompatGetProcAddress(const uint32_t handle, const void* name)
{
    const LoadedModule* const module = FindLoadedModuleByBase(handle);
    if (!module)
        return 0;
    if (!name)
        return 0;

    if (reinterpret_cast<uintptr_t>(name) < 0x10000)
    {
        const uint16_t ordinal = static_cast<uint16_t>(
            reinterpret_cast<uintptr_t>(name));
        for (const PeExport& exported : module->exports)
            if (exported.ordinal == ordinal)
                return exported.rva ? module->base + exported.rva : 0;
        return 0;
    }

    const char* const symbol = static_cast<const char*>(name);
    for (const PeExport& exported : module->exports)
        if (exported.name == symbol)
            return exported.rva ? module->base + exported.rva : 0;
    return 0;
}

uint32_t CompatGetModuleHandleA(const char* name)
{
    if (!name || !*name)
        return Win32ImageBase();
    const std::string wanted = LowerBaseName(name);
    for (const LoadedModule& module : LoadedModules())
        if (module.name == wanted)
            return module.base;
    return 0;
}

int CompatFreeLibrary(const uint32_t)
{
    return 1;
}

bool CompatWriteImageBytes(const uint32_t address, const void* const data,
                           const size_t size, std::string* const error)
{
    if (!address || !data || !size)
    {
        if (error)
            *error = "invalid image patch arguments";
        return false;
    }
    const long pageSize = sysconf(_SC_PAGESIZE);
    if (pageSize <= 0)
    {
        if (error)
            *error = "cannot determine page size";
        return false;
    }
    const uintptr_t pageMask = static_cast<uintptr_t>(pageSize) - 1;
    const uintptr_t start = static_cast<uintptr_t>(address) & ~pageMask;
    const uintptr_t end =
        (static_cast<uintptr_t>(address) + size + pageMask) & ~pageMask;

    std::lock_guard<std::mutex> lock(g_ImagePageProtectionMutex);
    std::vector<int> saved;
    for (uintptr_t page = start; page < end; page += static_cast<uintptr_t>(pageSize))
    {
        const auto found = g_ImagePageProtections.find(page);
        if (found == g_ImagePageProtections.end())
        {
            if (error)
                *error = "patch target is not a loaded image page";
            for (size_t i = 0; i < saved.size(); ++i)
                mprotect(reinterpret_cast<void*>(start +
                             i * static_cast<uintptr_t>(pageSize)),
                         static_cast<size_t>(pageSize), saved[i]);
            return false;
        }
        saved.push_back(found->second);
        if (mprotect(reinterpret_cast<void*>(page), static_cast<size_t>(pageSize),
                     PROT_READ | PROT_WRITE) != 0)
        {
            if (error)
                *error = std::string("mprotect(image patch writable) failed: ") +
                         std::strerror(errno);
            for (size_t i = 0; i < saved.size() - 1; ++i)
                mprotect(reinterpret_cast<void*>(start +
                             i * static_cast<uintptr_t>(pageSize)),
                         static_cast<size_t>(pageSize), saved[i]);
            return false;
        }
    }

    std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(address)),
                data, size);
    __builtin___clear_cache(
        reinterpret_cast<char*>(static_cast<uintptr_t>(address)),
        reinterpret_cast<char*>(static_cast<uintptr_t>(address) + size));

    bool ok = true;
    for (size_t i = 0; i < saved.size(); ++i)
    {
        const uintptr_t page = start + i * static_cast<uintptr_t>(pageSize);
        if (mprotect(reinterpret_cast<void*>(page), static_cast<size_t>(pageSize),
                     saved[i]) != 0)
        {
            if (error)
                *error = std::string("mprotect(image patch restore) failed: ") +
                         std::strerror(errno);
            ok = false;
        }
    }
    return ok;
}

bool ExecuteImage(PeImage& image, const char* moduleName, std::string& error)
{
    uint32_t base = image.ImageBase();
    const uint32_t size = image.SizeOfImage();
    if (!base || !size)
    {
        error = "image has no load address";
        return false;
    }

    // Preferred-base mapping keeps the original image's absolute assumptions
    // intact. If that address is unavailable, map anywhere and relocate.
    // TOD_COMPAT_FORCE_RELOCATE lets diagnostics exercise the relocation path
    // even when 0x400000 is free.
    const bool forceRelocate =
        std::getenv("TOD_COMPAT_FORCE_RELOCATE") != nullptr;
    void* loaded = MAP_FAILED;
    if (!forceRelocate)
    {
        loaded = mmap(reinterpret_cast<void*>(static_cast<uintptr_t>(base)),
                      size, PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE,
                      -1, 0);
    }
    if (loaded == MAP_FAILED)
    {
        loaded = mmap(nullptr, size, PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (loaded == MAP_FAILED)
        {
            error = "cannot map the image";
            return false;
        }
        base = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(loaded));
        if (!image.ApplyRelocations(base, error))
        {
            munmap(loaded, size);
            error = "cannot relocate the image: " + error;
            return false;
        }
        std::fprintf(stderr,
                     "image: preferred base 0x%08X unavailable; loaded at 0x%08X\n",
                     image.ImageBase(), base);
        std::fflush(stderr);
    }

    std::memcpy(loaded, image.Mapped().data(), size);

    const std::vector<PeImport>& imports = image.Imports();

    // One 16-byte thunk per import.
    const uint32_t thunkIndexBase =
        static_cast<uint32_t>(ImportRefs().size());
    for (const PeImport& imported : imports)
    {
        ImportRef ref;
        ref.module = imported.module;
        ref.symbol = imported.symbol;
        ref.ordinal = imported.ordinal;
        ref.byOrdinal = imported.byOrdinal;
        ImportRefs().push_back(std::move(ref));
    }
    uint8_t* const thunks = AllocateThunks(imports.size());
    if (!imports.empty() && !thunks)
    {
        error = "cannot allocate import thunks";
        return false;
    }
    PatchImports(static_cast<uint8_t*>(loaded), imports, thunkIndexBase, thunks);
    if (!FinalizeThunks(thunks, imports.size(), error))
        return false;

    if (requestedMode.width && !InstallLaunchResolution(image, base, error))
        return false;
    SetWin32Runtime(base, moduleName);

    uint16_t previousFs = 0;
    uint32_t tebAddress = 0;
    if (!InstallWindowsTeb(base, previousFs, tebAddress, error))
        return false;

    CompatInstallGameTrace(base);
    CompatMissionInstall(base);
    CompatResolutionInstall(base);
    if (!ProtectImageSections(image, static_cast<uint8_t*>(loaded), error))
        return false;

    std::fprintf(stderr, "entry: 0x%08X, imports trapped: %u, TEB: 0x%08X\n",
                 image.EntryPoint(), static_cast<unsigned>(imports.size()), tebAddress);
    std::fflush(stderr);

    using EntryPoint = void (*)();
    EntryPoint const entry = reinterpret_cast<EntryPoint>(
        static_cast<uint8_t*>(loaded) + image.EntryPoint());
    entry();

    WriteFsSelector(previousFs);
    g_ThreadTebSelector = 0;
    g_ThreadHostFsSelector = previousFs;
    return true;
}
