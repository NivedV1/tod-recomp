#pragma once

#include "win32_shims.h"

#include <vector>

// DirectX / COM entry points implemented by the compatibility layer.
// Each function appends its shims to the registry built by GetWin32Shims.
void AddDirectInputShims(std::vector<Win32Shim>& shims);
void AddDirectSoundShims(std::vector<Win32Shim>& shims);
void AddD3d9Shims(std::vector<Win32Shim>& shims);
void AddBinkShims(std::vector<Win32Shim>& shims);
