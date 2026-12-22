#pragma once

#include <cstdint>
#include <string>

// Selectable present backends for the compatibility layer's Direct3D 9 shim.
//
// The software D3D9 rasterizer still produces a CPU-side BGRA surface; the
// present backend only decides how that surface reaches the window:
//   - software: SDL2 renderer/streaming texture (the original path)
//   - opengl:   OpenGL context (via SDL) and a fullscreen textured quad
//   - vulkan:   Vulkan swapchain (loaded with dlopen("libvulkan.so.1")) with a
//                staging-buffer copy into the acquired swapchain image
//
// Selection order: --renderer / --renderer=<name> command line option, then
// the TOD_COMPAT_RENDERER environment variable, then "auto" (try OpenGL,
// then Vulkan, then software).
enum class CompatRendererKind
{
    Auto,
    Software,
    OpenGL,
    Vulkan,
};

// Parses "auto", "software" (aliases: "sdl", "sdl2"), "opengl" (alias: "gl")
// or "vulkan" (alias: "vk"), case-insensitively.  Returns false for an
// unknown or empty name and leaves *out unchanged.
bool CompatRenderBackendParse(const char* name, CompatRendererKind* out);

// Records the --renderer command line override (nullptr clears it).
void CompatRenderBackendRequest(const char* name);

// Returns the requested backend (Auto when neither the CLI override nor
// TOD_COMPAT_RENDERER selects one).
CompatRendererKind CompatRenderBackendRequested();

// Human-readable name: "auto", "software", "opengl" or "vulkan".
const char* CompatRenderBackendName(CompatRendererKind kind);

// Sets SDL GL attributes required before SDL_CreateWindow when kind is
// OpenGL (no-op for other kinds).
void CompatRenderBackendPrepareWindow(CompatRendererKind kind);

// Opaque hardware presenter (OpenGL or Vulkan); created against an existing
// SDL_Window* (passed as void* so callers do not need SDL types here).
struct CompatHardwarePresenter;

// Creates a presenter for kind (Software returns nullptr).  The SDL window
// must have been created with SDL_WINDOW_OPENGL for OpenGL or
// SDL_WINDOW_VULKAN for Vulkan.
CompatHardwarePresenter* CompatHardwarePresenterCreate(
    CompatRendererKind kind, void* sdlWindow);

// (Re)creates the backend resources for a width x height frame.  Returns
// false and fills *error on failure.
bool CompatHardwarePresenterEnsure(CompatHardwarePresenter* presenter,
                                    uint32_t width, uint32_t height,
                                    std::string* error);

// Presents one tightly/pitch-strided BGRA frame (A8R8G8B8 byte order) taken
// from bgra.  Returns false and fills *error on failure.
bool CompatHardwarePresenterPresent(CompatHardwarePresenter* presenter,
                                     const uint8_t* bgra, uint32_t width,
                                     uint32_t height, uint32_t pitch,
                                     std::string* error);

// Releases all backend resources (the SDL window remains owned by the caller).
void CompatHardwarePresenterDestroy(CompatHardwarePresenter* presenter);

// Returns a description of the initialized backend, for example the OpenGL
// version/renderer or the Vulkan device name; empty before Ensure succeeds.
const char* CompatHardwarePresenterDescription(
    const CompatHardwarePresenter* presenter);

// Exposed for unit tests: converts BGRA rows (pitch in bytes) into a packed
// RGBA or BGRA buffer of dstWidth x dstHeight, nearest-neighbour scaling when
// the source dimensions differ.  targetFormatIsBgra selects BGRA output
// (otherwise RGBA); returns false on invalid arguments.
bool CompatConvertBgraFrame(const uint8_t* src, uint32_t srcWidth,
                             uint32_t srcHeight, uint32_t srcPitch,
                             uint8_t* dst, uint32_t dstWidth,
                             uint32_t dstHeight, bool targetFormatIsBgra);
