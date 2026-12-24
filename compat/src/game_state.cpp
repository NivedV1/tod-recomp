#include "game_state.h"

#include <cmath>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <sys/uio.h>
#include <unistd.h>

namespace
{
    bool ValidRange(uint32_t address, size_t size)
    {
        return address >= 0x10000 && size != 0 &&
               size <= uint64_t{0x100000000ULL} - address;
    }

    bool ReadBytes(uint32_t address, void* out, size_t size)
    {
        if (!out || !ValidRange(address, size))
            return false;
        iovec local{out, size};
        iovec remote{reinterpret_cast<void*>(static_cast<uintptr_t>(address)), size};
        // The kernel validates the current mapping, including page boundaries.
        return process_vm_readv(getpid(), &local, 1, &remote, 1, 0) ==
               static_cast<ssize_t>(size);
    }

    void Transform(const float in[4], const float matrix[16], float out[4])
    {
        for (int i = 0; i < 4; ++i)
            out[i] = in[0] * matrix[i] + in[1] * matrix[4 + i] +
                     in[2] * matrix[8 + i] + in[3] * matrix[12 + i];
    }
}

bool CompatGuestIsReadable(uint32_t address, size_t size)
{
    if (!ValidRange(address, size))
        return false;
    FILE* maps = std::fopen("/proc/self/maps", "r");
    if (!maps)
        return false;
    uint64_t cursor = address;
    const uint64_t end = cursor + size;
    char line[512];
    while (cursor < end && std::fgets(line, sizeof(line), maps))
    {
        unsigned long long start, stop;
        char perms[5];
        if (std::sscanf(line, "%llx-%llx %4s", &start, &stop, perms) != 3 || stop <= cursor)
            continue;
        if (start > cursor || perms[0] != 'r')
            break;
        cursor = stop;
    }
    std::fclose(maps);
    return cursor >= end;
}

bool CompatGuestRead32(uint32_t address, uint32_t* out)
{
    uint32_t value;
    if (!out || !ReadBytes(address, &value, sizeof(value)))
        return false;
    *out = value;
    return true;
}

bool CompatGuestWrite32(uint32_t address, uint32_t value)
{
    if (!ValidRange(address, sizeof(value)) || address % alignof(uint32_t) != 0)
        return false;
    iovec local{&value, sizeof(value)};
    iovec remote{reinterpret_cast<void*>(static_cast<uintptr_t>(address)), sizeof(value)};
    return process_vm_writev(getpid(), &local, 1, &remote, 1, 0) == sizeof(value);
}

bool CompatGuestReadFloat(uint32_t address, float* out)
{
    float value;
    if (!out || !ReadBytes(address, &value, sizeof(value)))
        return false;
    *out = value;
    return true;
}

bool CompatGuestReadVec3(uint32_t address, float out[3])
{
    float value[3];
    if (!out || !ReadBytes(address, value, sizeof(value)))
        return false;
    std::memcpy(out, value, sizeof(value));
    return true;
}

bool CompatReadCharacterSnapshot(uint32_t container, uint32_t capturedPlayer,
                                 CompatGameSnapshot* out, bool discoverPlayer)
{
    if (!out)
        return false;
    *out = {};
    uint32_t header[3];
    if (!ReadBytes(container, header, sizeof(header)))
        return false;
    const uint32_t data = header[0], count = header[1], capacity = header[2];
    // The engine uses signed counts; cap work and allocation even on corrupt
    // scene data. Empty lists may retain their allocation.
    if (count > capacity || capacity > 4096 ||
        (count && (data % 4 || !ValidRange(data, count * sizeof(uint32_t)))))
        return false;
    std::vector<uint32_t> pointers(count);
    if (count && !ReadBytes(data, pointers.data(), count * sizeof(uint32_t)))
        return false;
    // Prefer the setter observation, but allow a read-only discovery pass
    // when player geometry is visible. Serialized flags can bypass setters.
    uint32_t playerFlags = 0;
    if (!ValidRange(capturedPlayer, 0x54) ||
        std::find(pointers.begin(), pointers.end(), capturedPlayer) == pointers.end() ||
        !CompatGuestRead32(capturedPlayer + 0x50, &playerFlags) ||
        !(playerFlags & (1u << 23)))
    {
        capturedPlayer = 0;
        if (!discoverPlayer)
            return true;
        for (const uint32_t address : pointers)
        {
            uint32_t flags;
            if (!ValidRange(address, 0x54) || address % 4 ||
                !CompatGuestRead32(address + 0x50, &flags) || !(flags & (1u << 23)))
                continue;
            if (capturedPlayer && capturedPlayer != address)
                return true; // ambiguous player identity
            capturedPlayer = address;
        }
        if (!capturedPlayer)
            return true;
    }
    CompatGameSnapshot snapshot;
    for (const uint32_t address : pointers)
    {
        if (!ValidRange(address, 0x54) || address % 4)
            continue;
        uint32_t flags, matrix;
        if (!CompatGuestRead32(address + 0x50, &flags) ||
            !CompatGuestRead32(address + 0x3c, &matrix) ||
            !ValidRange(matrix, 0x1c))
            continue;
        CompatCharacterState character;
        character.address = address;
        character.player = (flags & (1u << 23)) != 0;
        if (!CompatGuestReadVec3(matrix + 0x10, character.position))
            continue;
        bool finite = true;
        for (const float value : character.position)
            finite = finite && std::isfinite(value);
        if (!finite)
            continue;
        if (address == capturedPlayer && character.player)
            snapshot.player = address;
        snapshot.characters.push_back(character);
    }
    // Reallocation/rebuild during a read invalidates this entire observation.
    uint32_t after[3];
    if (!ReadBytes(container, after, sizeof(after)) ||
        std::memcmp(header, after, sizeof(header)) != 0)
        return false;
    if (snapshot.player)
        *out = std::move(snapshot);
    return true;
}

bool CompatProjectWorldToScreen(const float world[3], const float view[16],
                                const float projection[16], uint32_t vpX,
                                uint32_t vpY, uint32_t vpW, uint32_t vpH,
                                float* screenX, float* screenY)
{
    if (!world || !view || !projection || !screenX || !screenY || !vpW || !vpH)
        return false;
    const float position[4] = {world[0], world[1], world[2], 1.0f};
    float camera[4], clip[4];
    Transform(position, view, camera);
    Transform(camera, projection, clip);
    for (float value : clip)
        if (!std::isfinite(value))
            return false;
    if (clip[3] <= 1e-6f || clip[2] < 0 || clip[2] > clip[3])
        return false;
    const float x = (clip[0] / clip[3] * 0.5f + 0.5f) * vpW + vpX;
    const float y = (0.5f - clip[1] / clip[3] * 0.5f) * vpH + vpY;
    if (!std::isfinite(x) || !std::isfinite(y))
        return false;
    *screenX = x;
    *screenY = y;
    return true;
}
