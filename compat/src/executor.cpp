#include "executor.h"
#include "resolution.h"
#include "inline_hook.h"
#include <cstdlib>
#include "game_trace.h"
#include "win32_shims.h"

#include <asm/ldt.h>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <vector>

namespace
{
    // See PORT_NOTES §289. Keep the engine's allocation and count intact.
    using EnumModes = void (__attribute__((thiscall)) *)(void*);
    EnumModes enumerateOriginal = nullptr;

    void __attribute__((thiscall, force_align_arg_pointer)) EnumerateWide(void* renderer)
    {
        auto* data = static_cast<uint8_t*>(renderer);
        auto** modes = *reinterpret_cast<Resolution***>(data + 0x18);
        if (*reinterpret_cast<uint32_t*>(data + 0x1c) != 5 || !modes ||
            !modes[4] || modes[4]->width != 1600 || modes[4]->height != 1200)
        {
            std::fprintf(stderr, "Unexpected display mode list, cannot apply resolution\n");
            std::exit(1);
        }
        *modes[4] = requestedMode;
        std::memcpy(data + 0x328, &requestedMode, sizeof(requestedMode));
        enumerateOriginal(renderer);
    }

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

    bool InstallResolution(const PeImage& image, uint32_t base, std::string& error)
    {
        constexpr uint32_t offset = 0x508f0;
        constexpr uint8_t signature[] = {0x83,0xec,0x18,0x56,0x57,0x8b,0xf1,0x8b,0x46,0x40};
        constexpr uint32_t setter = 0x5bf90;
        constexpr uint8_t setterSignature[] = {0x83,0xec,0x08,0x53,0x8b,0x5c,0x24,0x14};
        if (image.Mapped().size() < setter + sizeof(setterSignature) ||
            std::memcmp(image.Mapped().data() + setter, setterSignature, sizeof(setterSignature)) ||
            std::memcmp(image.Mapped().data() + offset, signature, sizeof(signature)))
        {
            error = "Unsupported executable for --resolution";
            return false;
        }
        uint32_t trampoline = 0;
        if (!CompatInstallInlineHook(base + offset, reinterpret_cast<uint32_t>(&EnumerateWide),
                                     7, &trampoline, &error))
            return false;
        enumerateOriginal = reinterpret_cast<EnumModes>(trampoline);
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

    // Allocates one 16-byte thunk per import in a single executable mapping:
    //   push <index>
    //   call ImportTrap
    //   int3
    uint8_t* AllocateThunks(const size_t count)
    {
        if (!count)
            return nullptr;
        const size_t stubSize = 16;
        void* const stubs = mmap(nullptr, count * stubSize,
                                  PROT_READ | PROT_WRITE | PROT_EXEC,
                                  MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (stubs == MAP_FAILED)
            return nullptr;
        return static_cast<uint8_t*>(stubs);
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

    // Allocates a GDT entry addressing the given TEB and returns its selector.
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

        if (syscall(SYS_set_thread_area, &descriptor) != 0)
        {
            error = "set_thread_area failed for the Windows TEB";
            return false;
        }

        selector = static_cast<uint16_t>((descriptor.entry_number << 3) | 3);
        return true;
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

        uint16_t selector = 0;
        if (!CreateTebSelector(tebWord, selector, error))
            return false;

        previousSelector = ReadFsSelector();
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
    WriteFsSelector(selector);
}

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
                         image.SizeOfImage(), PROT_READ | PROT_WRITE | PROT_EXEC,
                         MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE,
                         -1, 0);
    if (loaded == MAP_FAILED)
    {
        loaded = mmap(nullptr, image.SizeOfImage(),
                       PROT_READ | PROT_WRITE | PROT_EXEC,
                       MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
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
            return 0;
        }
    }
    else
    {
        image.ApplyRelocations(loadBase, error);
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

bool ExecuteImage(PeImage& image, const char* moduleName, std::string& error)
{
    const uint32_t base = image.ImageBase();
    const uint32_t size = image.SizeOfImage();
    if (!base || !size)
    {
        error = "image has no load address";
        return false;
    }

    // Preferred-base mapping keeps the original image's absolute assumptions
    // intact while the loader is being brought up.
    void* const loaded = mmap(reinterpret_cast<void*>(static_cast<uintptr_t>(base)),
                              size, PROT_READ | PROT_WRITE | PROT_EXEC,
                              MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE,
                              -1, 0);
    if (loaded == MAP_FAILED)
    {
        error = "cannot map the image at its preferred base";
        return false;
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

    if (requestedMode.width && !InstallResolution(image, base, error))
        return false;
    SetWin32Runtime(base, moduleName);

    uint16_t previousFs = 0;
    uint32_t tebAddress = 0;
    if (!InstallWindowsTeb(base, previousFs, tebAddress, error))
        return false;

    CompatInstallGameTrace(base);

    std::fprintf(stderr, "entry: 0x%08X, imports trapped: %u, TEB: 0x%08X\n",
                 image.EntryPoint(), static_cast<unsigned>(imports.size()), tebAddress);
    std::fflush(stderr);

    using EntryPoint = void (*)();
    EntryPoint const entry = reinterpret_cast<EntryPoint>(
        static_cast<uint8_t*>(loaded) + image.EntryPoint());
    entry();

    WriteFsSelector(previousFs);
    return true;
}
