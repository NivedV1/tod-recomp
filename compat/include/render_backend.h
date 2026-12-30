#pragma once

#include <cstdint>
#include <string>

// Selectable rendering/present backends for the compatibility layer's
// Direct3D 9 shim.
//
// The software D3D9 rasterizer produces a CPU-side BGRA surface; the present
// backend decides how that surface reaches the window:
//   - software: SDL2 renderer/streaming texture (the original path)
//   - opengl:   OpenGL context (via SDL); D3D9 draws run on the GPU through
//                an FBO/GLSL fixed-function path and a fullscreen textured quad
//   - vulkan:   Vulkan swapchain (loaded with dlopen("libvulkan.so.1"));
//                D3D9 draws run on the GPU through Vulkan images/render passes
//                and embedded SPIR-V shaders, then a fullscreen quad presents
//                the target into the swapchain image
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

// Android: called when the window is restored / the app returns to the
// foreground so the Vulkan presenter rebuilds its VkSurfaceKHR and swapchain
// from the new ANativeWindow without destroying the VkDevice.
void CompatHardwarePresenterNotifyWindowRestored();

// True when the last Ensure/Present failure was transient because the native
// window was not available yet (activity between surfaceDestroyed and
// surfaceCreated).  The caller should skip the frame and keep the presenter
// (and its GPU resources) alive instead of falling back to software.
bool CompatHardwarePresenterSurfaceTransient(
    const CompatHardwarePresenter* presenter);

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

// ----- GPU D3D9 draw path (OpenGL and Vulkan backends) ---------------------
//
// The D3D9 shim keeps its COM/state machine and can either rasterize on the
// CPU (software) or feed normalized vertices and render state to the OpenGL
// or Vulkan backend below.  GPU render targets are RGBA8 textures with an
// attached depth attachment; textures are RGBA8 and are sampled by the fixed
// function shader.  Handles are opaque to the D3D9 shim and owned by the
// presenter.
struct CompatGpuTexture;
struct CompatGpuTarget;

struct CompatGpuVertex
{
    float position[3];
    float diffuse[4];
    float specular[4];
    float texcoord[2][2];
};

struct CompatGpuStage
{
    uint32_t colorOp;
    uint32_t colorArg0;
    uint32_t colorArg1;
    uint32_t colorArg2;
    uint32_t alphaOp;
    uint32_t alphaArg0;
    uint32_t alphaArg1;
    uint32_t alphaArg2;
    uint32_t coordSet;
    uint32_t addressU;
    uint32_t addressV;
    uint32_t magFilter;
    uint32_t minFilter;
    bool hasTexture;
    CompatGpuTexture* texture;
};

struct CompatGpuDrawState
{
    uint32_t primitiveType; // D3DPRIMITIVETYPE (1..6)
    bool pretransformed;
    float world[16];
    float view[16];
    float projection[16];
    uint32_t viewportX;
    uint32_t viewportY;
    uint32_t viewportWidth;
    uint32_t viewportHeight;
    float minZ;
    float maxZ;
    bool scissor;
    int32_t scissorX0;
    int32_t scissorY0;
    int32_t scissorX1;
    int32_t scissorY1;
    uint32_t stageCount;
    CompatGpuStage stages[2];
    float textureFactor[4];
    bool alphaTest;
    uint32_t alphaFunc;
    uint32_t alphaRef;
    bool alphaBlend;
    bool separateAlphaBlend;
    uint32_t srcBlend;
    uint32_t destBlend;
    uint32_t blendOp;
    uint32_t srcBlendAlpha;
    uint32_t destBlendAlpha;
    uint32_t blendOpAlpha;
    bool zEnable;
    bool zWrite;
    uint32_t zFunc;
    uint32_t cullMode;
    uint32_t colorWrite;
};

// Allocates a GPU sampler texture handle (no GPU object until uploaded).
CompatGpuTexture* CompatGpuTextureCreate();
// Uploads a tightly packed RGBA8 image of width x height.  Returns false and
// fills *error on failure.
bool CompatGpuTextureUpload(CompatHardwarePresenter* presenter,
                             CompatGpuTexture* texture, uint32_t width,
                             uint32_t height, const uint8_t* rgba,
                             std::string* error);
// Allocates a GPU render target handle (no GPU object until ensured).
CompatGpuTarget* CompatGpuTargetCreate();
// Returns the sampler view of a render target's color attachment.  It is
// valid once CompatGpuTargetEnsure has succeeded.
CompatGpuTexture* CompatGpuTargetTexture(CompatGpuTarget* target);
// (Re)creates the color image/FBO + depth attachment for a target.
// The initial content is undefined; call Clear or UploadBgra before drawing.
bool CompatGpuTargetEnsure(CompatHardwarePresenter* presenter,
                            CompatGpuTarget* target, uint32_t width,
                            uint32_t height, std::string* error);
// Uploads BGRA/BGRX rows (the D3D9 surface layout) into a target's color
// texture, converting to RGBA8.
bool CompatGpuTargetUploadBgra(CompatHardwarePresenter* presenter,
                                CompatGpuTarget* target,
                                const uint8_t* bgra, uint32_t width,
                                uint32_t height, uint32_t pitch,
                                std::string* error);
// Clears a target.  color is a D3DCOLOR (0xAARRGGBB).
bool CompatGpuTargetClear(CompatHardwarePresenter* presenter,
                           CompatGpuTarget* target, bool clearColor,
                           uint32_t color, bool clearDepth, float depth,
                           std::string* error);
// Reads a target back as BGRA rows (top row first).
bool CompatGpuTargetReadBgra(CompatHardwarePresenter* presenter,
                              const CompatGpuTarget* target, uint8_t* bgra,
                              uint32_t width, uint32_t height, uint32_t pitch,
                              std::string* error);
// Issues one GPU draw into target.  vertices must contain the already
// expanded vertex sequence for primitiveType.
bool CompatGpuDraw(CompatHardwarePresenter* presenter,
                    CompatGpuTarget* target, const CompatGpuDrawState* state,
                    const CompatGpuVertex* vertices, uint32_t vertexCount,
                    std::string* error);
// Presents a GPU render target to the window (full-window textured quad).
// overlayRgba, when non-null, is a tightly packed RGBA8 overlay of
// overlayWidth x overlayHeight pixels composited over the top-left corner.
bool CompatGpuPresent(CompatHardwarePresenter* presenter,
                       CompatGpuTarget* target, const uint8_t* overlayRgba,
                       uint32_t overlayWidth, uint32_t overlayHeight,
                       std::string* error);
