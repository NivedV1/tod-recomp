#include "executor.h"
#include "win32_shims.h"

#include <asm/ldt.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <vector>

namespace
{
    const std::vector<PeImport>* g_Imports = nullptr;

    // Reached from the generated import thunks. The thunk pushes the import
    // index and calls this function, so the index is its first cdecl argument.
    extern "C" void ImportTrap(const uint32_t index)
    {
        const PeImport* imported = nullptr;
        if (g_Imports && index < g_Imports->size())
            imported = &(*g_Imports)[index];

        if (imported && imported->byOrdinal)
            std::fprintf(stderr, "unimplemented import: %s!#%u (index %u)\n",
                         imported->module.c_str(), imported->ordinal, index);
        else if (imported)
            std::fprintf(stderr, "unimplemented import: %s!%s (index %u)\n",
                         imported->module.c_str(), imported->symbol.c_str(), index);
        else
            std::fprintf(stderr, "unimplemented import index %u\n", index);

        std::fflush(stderr);
        _exit(127);
    }

    void Write8(uint8_t* const data, const uint8_t value)
    {
        *data = value;
    }

    void Write32(uint8_t* const data, const uint32_t value)
    {
        std::memcpy(data, &value, sizeof(value));
    }

    void* FindShim(const PeImport& imported)
    {
        if (imported.byOrdinal)
            return nullptr;
        for (const Win32Shim& shim : GetWin32Shims())
            if (std::strcmp(shim.module, imported.module.c_str()) == 0 &&
                std::strcmp(shim.symbol, imported.symbol.c_str()) == 0)
                return shim.address;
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
        const uint32_t stack = CurrentStackPointer();

        // TEB (NT_TIB first, then the process/thread fields used by the CRT).
        Write32(teb + 0x00, 0xFFFFFFFFu); // ExceptionList: end of the SEH chain.
        Write32(teb + 0x04, stack + 0x100000u); // StackBase.
        Write32(teb + 0x08, stack - 0x100000u); // StackLimit.
        Write32(teb + 0x0C, 0);            // SubSystemTib.
        Write32(teb + 0x10, 0);            // FiberData.
        Write32(teb + 0x14, 0);            // ArbitraryUserPointer.
        Write32(teb + 0x18, tebWord);      // Self.
        Write32(teb + 0x1C, 0);            // EnvironmentPointer.
        Write32(teb + 0x20, static_cast<uint32_t>(getpid())); // ClientId.Process.
        Write32(teb + 0x24, static_cast<uint32_t>(getpid())); // ClientId.Thread.
        Write32(teb + 0x28, 0);            // ActiveRpcHandle.
        Write32(teb + 0x2C, 0);            // ThreadLocalStoragePointer.
        Write32(teb + 0x30, pebWord);      // ProcessEnvironmentBlock.
        Write32(teb + 0x34, 0);            // LastErrorValue.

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

        previousSelector = ReadFsSelector();
        WriteFsSelector(static_cast<uint16_t>((descriptor.entry_number << 3) | 3));
        tebAddress = tebWord;
        return true;
    }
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
    g_Imports = &imports;

    // One 11-byte thunk per import:
    //   push <index>
    //   call ImportTrap
    //   int3
    const size_t stubSize = 16;
    const size_t stubBytes = imports.size() * stubSize;
    void* const stubs = imports.empty() ? nullptr :
        mmap(nullptr, stubBytes, PROT_READ | PROT_WRITE | PROT_EXEC,
             MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (!imports.empty() && stubs == MAP_FAILED)
    {
        error = "cannot allocate import thunks";
        return false;
    }

    uint8_t* const stubBase = static_cast<uint8_t*>(stubs);
    for (size_t i = 0; i < imports.size(); ++i)
    {
        uint8_t* const stub = stubBase + i * stubSize;
        stub[0] = 0x68; // push imm32
        Write32(stub + 1, static_cast<uint32_t>(i));
        stub[5] = 0xE8; // call rel32
        const uintptr_t next = reinterpret_cast<uintptr_t>(stub + 10);
        const uintptr_t target = reinterpret_cast<uintptr_t>(&ImportTrap);
        Write32(stub + 6, static_cast<uint32_t>(target - next));
        stub[10] = 0xCC; // int3 if the trap ever returns

        uint8_t* const slot = static_cast<uint8_t*>(loaded) + imports[i].iatRva;
        void* const shim = FindShim(imports[i]);
        Write32(slot, static_cast<uint32_t>(reinterpret_cast<uintptr_t>(
            shim ? shim : static_cast<void*>(stub))));
    }

    SetWin32Runtime(base, moduleName);

    uint16_t previousFs = 0;
    uint32_t tebAddress = 0;
    if (!InstallWindowsTeb(base, previousFs, tebAddress, error))
        return false;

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
