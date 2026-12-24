#pragma once

#include <cstdint>

// Back Windows virtual-memory reservations with owned Linux mappings.
uint32_t CompatVirtualAlloc(uint32_t address, uint32_t size,
                            uint32_t allocationType, uint32_t protect);
bool CompatVirtualFree(uint32_t address, uint32_t size, uint32_t freeType);
