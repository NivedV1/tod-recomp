#include "virtual_memory.h"

#include <cstdio>
#include <cstring>
#include <sys/mman.h>

int main()
{
    constexpr uint32_t reserve = 0x2000, commit = 0x1000;
    constexpr uint32_t decommit = 0x4000, release = 0x8000;
    constexpr uint32_t readWrite = 4, region = 0x100000, chunk = 0x8000;
    const uint32_t base = CompatVirtualAlloc(0, region, reserve, readWrite);
    if (!base || base % 65536)
        return 1;
    const uint32_t start = base + chunk;
    if (CompatVirtualAlloc(start, chunk, commit, readWrite) != start ||
        CompatVirtualAlloc(start + chunk, chunk, commit, readWrite) != start + chunk)
        return 2;
    auto* bytes = reinterpret_cast<unsigned char*>(start);
    std::memset(bytes, 0xab, chunk * 2);
    for (int cycle = 0; cycle < 100; ++cycle)
    {
        if (!CompatVirtualFree(start, chunk, decommit))
            return 3;
        // A different host allocation must never be able to claim the hole.
        void* stolen = mmap(bytes, chunk, PROT_READ | PROT_WRITE,
                            MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        if (stolen != MAP_FAILED)
            return 4;
        if (CompatVirtualAlloc(start, chunk, commit, readWrite) != start)
            return 5;
        for (uint32_t i = 0; i < chunk; ++i)
            if (bytes[i] || bytes[chunk + i] != 0xab)
                return 6;
        std::memset(bytes, 0xab, chunk);
    }
    // Committing an already committed page must preserve its data.
    if (CompatVirtualAlloc(start, chunk, commit, readWrite) != start || bytes[0] != 0xab)
        return 7;
    if (!CompatVirtualFree(base, 0, release))
        return 8;
    if (CompatVirtualAlloc(start, chunk, commit, readWrite))
        return 9;
    void* reclaimed = mmap(reinterpret_cast<void*>(base), region, PROT_NONE,
                           MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (reclaimed != reinterpret_cast<void*>(base))
        return 10;
    munmap(reclaimed, region);
    std::puts("PASS: reservation, decommit/recommit and release semantics");
    return 0;
}
