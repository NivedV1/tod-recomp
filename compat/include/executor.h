#pragma once

#include "pe_image.h"

#include <string>

// Map the image at its preferred base, resolve every import to a logging trap
// stub (or an implemented Win32 shim) and transfer control to the PE entry
// point. moduleName is the executable's file name, used by module lookup APIs.
// Returns only if the entry point returns; an unimplemented import exits the
// process after logging.
bool ExecuteImage(PeImage& image, const char* moduleName, std::string& error);

// Dynamic module loading used by the Win32 LoadLibraryA/GetProcAddress/
// GetModuleHandleA shims to load additional PE32 DLLs (for example
// DieselPowerImplementation.dll) into the same address space.
uint32_t CompatLoadLibraryA(const char* name);
uint32_t CompatGetProcAddress(uint32_t handle, const void* nameOrOrdinal);
uint32_t CompatGetModuleHandleA(const char* name);
int CompatFreeLibrary(uint32_t handle);

// Writes bytes into the loaded PE image (code or read-only data) by
// temporarily making the target pages writable and restoring the PE section
// protection afterwards. Used by runtime compatibility patches.
bool CompatWriteImageBytes(uint32_t address, const void* data, size_t size,
                           std::string* error = nullptr);

// A Windows TEB (installed on %fs) plus the GDT selector that addresses it.
// The main thread's TEB is created by ExecuteImage; threads created through
// the Win32 CreateThread shim get their own.
struct WindowsTeb
{
    void* storage = nullptr;
    uint32_t tebAddress = 0;
    uint32_t pebAddress = 0;
    uint16_t selector = 0;
};

// Reads/writes the current thread's %fs selector.
uint16_t CompatCurrentFsSelector();
void CompatSetFsSelector(uint16_t selector);

// Installs a fresh TEB for the calling thread, pointing at the process PEB.
// The caller must call CompatSetFsSelector(teb.selector) to activate it.
// The storage is intentionally kept mapped for the lifetime of the process.
bool CompatCreateThreadTeb(uint32_t threadId, WindowsTeb& teb, std::string& error);

// Returns the TEB self pointer (%fs:0x18) of the calling thread.
uint32_t CompatCurrentTebAddress();

// Returns the Win32 thread id stored in the current TEB (%fs:0x24).
uint32_t CompatCurrentThreadId();

// Platform bring-up probes used by the Android entry point (and available to
// desktop diagnostics). Each returns false and fills error on failure.
bool CompatSelfTestTeb(std::string& error);
bool CompatSelfTestExecutableMemory(std::string& error);
bool CompatSelfTestRwxMapping(std::string& error);
bool CompatSelfTestFixedImageMapping(std::string& error);
