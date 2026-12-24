#include "game_state.h"

#include <cmath>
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
