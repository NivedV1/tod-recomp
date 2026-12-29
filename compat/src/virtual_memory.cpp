#include "virtual_memory.h"

#include <cstddef>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <sys/mman.h>

#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif

namespace
{
constexpr uint32_t kCommit = 0x1000;
constexpr uint32_t kReserve = 0x2000;
constexpr uint32_t kDecommit = 0x4000;
constexpr uint32_t kRelease = 0x8000;
constexpr uint32_t kPageSize = 4096;
constexpr uint32_t kGranularity = 65536;

std::mutex reservationMutex;
std::map<uint32_t, size_t> reservations;

uint64_t RoundUp(uint64_t value, uint32_t alignment)
{
    return (value + alignment - 1) & ~uint64_t(alignment - 1);
}

void* Pointer(uint32_t address)
{
    return reinterpret_cast<void*>(static_cast<uintptr_t>(address));
}

int NativeProtection(uint32_t protect)
{
    switch (protect & 0xff)
    {
    case 0x01: return PROT_NONE;
    case 0x02: return PROT_READ;
    case 0x04:
    case 0x08: return PROT_READ | PROT_WRITE;
    case 0x10: return PROT_EXEC;
    case 0x20: return PROT_READ | PROT_EXEC;
    case 0x40:
    case 0x80: return PROT_READ | PROT_WRITE | PROT_EXEC;
    default: return -1;
    }
}

// Called under reservationMutex. All pages must belong to one reservation.
auto ContainingReservation(uint32_t start, uint64_t end)
{
    auto it = reservations.upper_bound(start);
    if (it == reservations.begin())
        return reservations.end();
    --it;
    if (end > uint64_t(it->first) + it->second)
        return reservations.end();
    return it;
}
}

uint32_t CompatVirtualAlloc(uint32_t address, uint32_t size,
                            uint32_t allocationType, uint32_t protect)
{
    if (!size || !(allocationType & (kReserve | kCommit)))
        return 0;
    const int protection = NativeProtection(protect);
    if (protection < 0)
        return 0;

    const bool reserve = !address || (allocationType & kReserve);
    const uint32_t alignment = reserve ? kGranularity : kPageSize;
    const uint32_t start = address & ~(alignment - 1);
    const uint64_t end = RoundUp(uint64_t(address) + size, kPageSize);
    const uint64_t length = end - start;
    if (end > UINT32_MAX || length > SIZE_MAX - kGranularity)
        return 0;

    std::lock_guard<std::mutex> lock(reservationMutex);
    if (!reserve)
    {
        if (ContainingReservation(start, end) == reservations.end())
            return 0;
        return mprotect(Pointer(start), length, protection) == 0 ? start : 0;
    }

    const int mapProtection = (allocationType & kCommit) ? protection : PROT_NONE;
    const int flags = MAP_PRIVATE | MAP_ANONYMOUS;
    void* memory;
    if (address)
    {
        memory = mmap(Pointer(start), length, mapProtection,
                      flags | MAP_FIXED_NOREPLACE, -1, 0);
        if (memory != MAP_FAILED && memory != Pointer(start))
        {
            munmap(memory, length);
            return 0;
        }
    }
    else
    {
        // Windows returns a 64 KiB-aligned reservation base; overmap and trim.
        memory = mmap(nullptr, length + kGranularity, mapProtection, flags, -1, 0);
        if (memory != MAP_FAILED)
        {
            const uintptr_t raw = reinterpret_cast<uintptr_t>(memory);
            const uintptr_t aligned = RoundUp(raw, kGranularity);
            const size_t prefix = aligned - raw;
            const size_t suffix = kGranularity - prefix;
            if (prefix)
                munmap(memory, prefix);
            munmap(reinterpret_cast<void*>(aligned + length), suffix);
            memory = reinterpret_cast<void*>(aligned);
        }
    }
    if (memory == MAP_FAILED)
        return 0;
    const uint32_t base = reinterpret_cast<uintptr_t>(memory);
    reservations.emplace(base, length);
    return base;
}

bool CompatVirtualFree(uint32_t address, uint32_t size, uint32_t freeType)
{
    std::lock_guard<std::mutex> lock(reservationMutex);
    if (freeType == kRelease)
    {
        auto it = reservations.find(address);
        if (size || it == reservations.end() || munmap(Pointer(address), it->second) != 0)
            return false;
        reservations.erase(it);
        return true;
    }
    if (freeType != kDecommit || !address)
        return false;

    const uint32_t start = address & ~(kPageSize - 1);
    uint64_t end = RoundUp(uint64_t(address) + size, kPageSize);
    auto it = ContainingReservation(start, end);
    if (it == reservations.end())
        return false;
    if (!size)
    {
        if (address != it->first)
            return false;
        end = uint64_t(it->first) + it->second;
    }

    // Replace only owned pages with zero-filled inaccessible pages. The
    // address range stays reserved and cannot be reused by another mmap.
    return mmap(Pointer(start), end - start, PROT_NONE,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) != MAP_FAILED;
}

bool CompatVirtualMemorySelfTest(std::string& error)
{
    constexpr uint32_t reserve = 0x2000, commit = 0x1000;
    constexpr uint32_t decommit = 0x4000, release = 0x8000;
    constexpr uint32_t readWrite = 4, region = 0x100000, chunk = 0x8000;
    const uint32_t base = CompatVirtualAlloc(0, region, reserve, readWrite);
    if (!base || base % 65536)
    {
        error = "reservation base is missing or not 64 KiB aligned";
        return false;
    }
    const uint32_t start = base + chunk;
    if (CompatVirtualAlloc(start, chunk, commit, readWrite) != start ||
        CompatVirtualAlloc(start + chunk, chunk, commit, readWrite) != start + chunk)
    {
        error = "commit inside reservation failed";
        return false;
    }
    auto* const bytes = reinterpret_cast<unsigned char*>(static_cast<uintptr_t>(start));
    std::memset(bytes, 0xab, chunk * 2);
    for (int cycle = 0; cycle < 100; ++cycle)
    {
        if (!CompatVirtualFree(start, chunk, decommit))
        {
            error = "decommit failed";
            return false;
        }
        void* const stolen = mmap(bytes, chunk, PROT_READ | PROT_WRITE,
                                  MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE,
                                  -1, 0);
        if (stolen != MAP_FAILED)
        {
            error = "unrelated mapping claimed a decommitted page";
            return false;
        }
        if (CompatVirtualAlloc(start, chunk, commit, readWrite) != start)
        {
            error = "recommit failed";
            return false;
        }
        for (uint32_t i = 0; i < chunk; ++i)
        {
            if (bytes[i] || bytes[chunk + i] != 0xab)
            {
                error = "recommit did not zero the page or clobbered its neighbour";
                return false;
            }
        }
        std::memset(bytes, 0xab, chunk);
    }
    if (CompatVirtualAlloc(start, chunk, commit, readWrite) != start || bytes[0] != 0xab)
    {
        error = "re-committing a committed page changed its contents";
        return false;
    }
    if (!CompatVirtualFree(base, 0, release))
    {
        error = "release failed";
        return false;
    }
    if (CompatVirtualAlloc(start, chunk, commit, readWrite))
    {
        error = "commit succeeded after release";
        return false;
    }
    void* const reclaimed = mmap(reinterpret_cast<void*>(static_cast<uintptr_t>(base)),
                                 region, PROT_NONE,
                                 MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE,
                                 -1, 0);
    if (reclaimed != reinterpret_cast<void*>(static_cast<uintptr_t>(base)))
    {
        error = "released range was not unmapped";
        return false;
    }
    munmap(reclaimed, region);
    return true;
}
