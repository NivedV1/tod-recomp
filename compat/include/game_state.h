#pragma once

#include <cstddef>
#include <cstdint>

// Guest addresses are 32-bit. Failed reads leave the output unchanged.
bool CompatGuestIsReadable(uint32_t address, size_t size);
bool CompatGuestRead32(uint32_t address, uint32_t* out);
bool CompatGuestWrite32(uint32_t address, uint32_t value);
bool CompatGuestReadFloat(uint32_t address, float* out);
bool CompatGuestReadVec3(uint32_t address, float out[3]);

// D3D9 row-vector matrices and viewport coordinates. Rejects points outside
// the depth range or behind the camera; off-screen X/Y are valid results.
bool CompatProjectWorldToScreen(const float world[3], const float view[16],
                                const float projection[16], uint32_t vpX,
                                uint32_t vpY, uint32_t vpW, uint32_t vpH,
                                float* screenX, float* screenY);
