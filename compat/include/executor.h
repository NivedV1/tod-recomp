#pragma once

#include "pe_image.h"

#include <string>

// Map the image at its preferred base, resolve every import to a logging trap
// stub (or an implemented Win32 shim) and transfer control to the PE entry
// point. moduleName is the executable's file name, used by module lookup APIs.
// Returns only if the entry point returns; an unimplemented import exits the
// process after logging.
bool ExecuteImage(PeImage& image, const char* moduleName, std::string& error);
