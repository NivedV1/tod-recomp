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
