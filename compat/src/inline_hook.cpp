#include "inline_hook.h"

#include <cstdio>
#include <cstring>
#include <sys/mman.h>
#include <unistd.h>

namespace
{
    // push imm32; ret -- jumps to an absolute 32-bit address without any
    // relative-displacement range restriction.
    constexpr uint32_t kJumpSize = 6;

    void WriteAbsoluteJump(uint8_t* const out, const uint32_t destination)
    {
        out[0] = 0x68; // push imm32
        std::memcpy(out + 1, &destination, sizeof(destination));
        out[5] = 0xC3; // ret
    }

    void SetError(std::string* const error, const char* const message)
    {
        if (error)
            *error = message;
    }
}

bool CompatInstallInlineHook(const uint32_t targetAddress,
                              const uint32_t replacementAddress,
                              const uint32_t stolenBytes,
                              uint32_t* const trampolineAddress,
                              std::string* const error)
{
    if (!targetAddress || !replacementAddress || !trampolineAddress)
    {
        SetError(error, "invalid inline hook arguments");
        return false;
    }
    if (stolenBytes < kJumpSize)
    {
        SetError(error, "stolen byte count is smaller than the jump");
        return false;
    }

    const long pageSize = sysconf(_SC_PAGESIZE);
    if (pageSize <= 0)
    {
        SetError(error, "cannot determine page size");
        return false;
    }

    // Allocate the trampoline writable, fill it, then switch it to
    // read+executable so no page is ever mapped W+X.
    void* const trampoline = mmap(nullptr, static_cast<size_t>(pageSize),
                                   PROT_READ | PROT_WRITE,
                                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (trampoline == MAP_FAILED)
    {
        SetError(error, "cannot allocate trampoline");
        return false;
    }

    uint8_t* const original =
        reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(targetAddress));
    uint8_t* const copy = static_cast<uint8_t*>(trampoline);

    // Relocated stolen prologue followed by a jump back to the next
    // instruction of the original function.
    uint8_t patch[64];
    if (stolenBytes > sizeof(patch))
    {
        munmap(trampoline, static_cast<size_t>(pageSize));
        SetError(error, "stolen byte count is too large");
        return false;
    }
    std::memcpy(copy, original, stolenBytes);
    WriteAbsoluteJump(copy + stolenBytes, targetAddress + stolenBytes);
    __builtin___clear_cache(reinterpret_cast<char*>(copy),
                             reinterpret_cast<char*>(copy + stolenBytes + kJumpSize));
    if (mprotect(trampoline, static_cast<size_t>(pageSize),
                  PROT_READ | PROT_EXEC) != 0)
    {
        munmap(trampoline, static_cast<size_t>(pageSize));
        SetError(error, "cannot make trampoline executable");
        return false;
    }

    // Temporarily make the target code page writable, patch it, then restore
    // read+executable permissions (never W+X).
    const uintptr_t pageMask = static_cast<uintptr_t>(pageSize) - 1;
    const uintptr_t pageStart =
        reinterpret_cast<uintptr_t>(original) & ~pageMask;
    const uintptr_t pageEnd = (reinterpret_cast<uintptr_t>(original) +
                                stolenBytes + pageMask) & ~pageMask;
    if (mprotect(reinterpret_cast<void*>(pageStart), pageEnd - pageStart,
                  PROT_READ | PROT_WRITE) != 0)
    {
        munmap(trampoline, static_cast<size_t>(pageSize));
        SetError(error, "cannot make target page writable");
        return false;
    }

    WriteAbsoluteJump(patch, replacementAddress);
    std::memset(patch + kJumpSize, 0x90, stolenBytes - kJumpSize);
    std::memcpy(original, patch, stolenBytes);
    __builtin___clear_cache(reinterpret_cast<char*>(original),
                             reinterpret_cast<char*>(original + stolenBytes));
    if (mprotect(reinterpret_cast<void*>(pageStart), pageEnd - pageStart,
                  PROT_READ | PROT_EXEC) != 0)
    {
        munmap(trampoline, static_cast<size_t>(pageSize));
        SetError(error, "cannot restore target page protection");
        return false;
    }

    *trampolineAddress =
        static_cast<uint32_t>(reinterpret_cast<uintptr_t>(trampoline));
    return true;
}
