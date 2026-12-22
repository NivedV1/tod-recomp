#pragma once

#include <cstdint>
#include <vector>

// One implemented Win32 entry point. Imports not present here keep the logging
// trap stub, so the first missing API is reported instead of corrupting the
// stack.
struct Win32Shim
{
    const char* module;
    const char* symbol;
    void* address;
    uint16_t ordinal = 0; // non-zero for imports resolved by ordinal
};

const std::vector<Win32Shim>& GetWin32Shims();

// Process-wide state the shims need: the loaded image base and its module file
// name (for example "TOD.exe"). Set once before the entry point runs.
void SetWin32Runtime(uint32_t imageBase, const char* moduleName);
uint32_t Win32ImageBase();
const char* Win32ModuleName();
const char* Win32ModulePath();

// Access to file handles opened through the Win32 file shims. Used by the
// Bink Video shim, which receives the archive file handle positioned at the
// start of a .bik stream. `origin` uses the standard SEEK_SET/SEEK_CUR/
// SEEK_END values.
bool CompatReadFileHandle(uint32_t handle, void* buffer, size_t length,
                            size_t* bytesRead);
bool CompatSeekFileHandle(uint32_t handle, int64_t offset, int origin,
                            int64_t* newPosition);
int64_t CompatGetFileSizeHandle(uint32_t handle);
int64_t CompatGetFilePositionHandle(uint32_t handle);
