#include "render_backend.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace
{
    int failures = 0;

    void check(const bool ok, const char* const what)
    {
        std::printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
        if (!ok)
            ++failures;
    }
}

int main()
{
    // ----- Parsing ---------------------------------------------------------
    CompatRendererKind kind = CompatRendererKind::Software;
    check(CompatRenderBackendParse("auto", &kind) &&
              kind == CompatRendererKind::Auto,
          "parse auto");
    check(CompatRenderBackendParse("software", &kind) &&
              kind == CompatRendererKind::Software,
          "parse software");
    check(CompatRenderBackendParse("SDL", &kind) &&
              kind == CompatRendererKind::Software,
          "parse SDL alias");
    check(CompatRenderBackendParse("sdl2", &kind) &&
              kind == CompatRendererKind::Software,
          "parse sdl2 alias");
    check(CompatRenderBackendParse("OpenGL", &kind) &&
              kind == CompatRendererKind::OpenGL,
          "parse OpenGL case-insensitively");
    check(CompatRenderBackendParse("gl", &kind) &&
              kind == CompatRendererKind::OpenGL,
          "parse gl alias");
    check(CompatRenderBackendParse("vulkan", &kind) &&
              kind == CompatRendererKind::Vulkan,
          "parse vulkan");
    check(CompatRenderBackendParse("VK", &kind) &&
              kind == CompatRendererKind::Vulkan,
          "parse VK alias");
    kind = CompatRendererKind::Vulkan;
    check(!CompatRenderBackendParse("metal", &kind) &&
              kind == CompatRendererKind::Vulkan,
          "unknown name rejected without modifying output");
    check(!CompatRenderBackendParse("", &kind), "empty name rejected");
    check(!CompatRenderBackendParse(nullptr, &kind), "null name rejected");
    check(!CompatRenderBackendParse("opengl", nullptr),
          "null output rejected");

    check(std::strcmp(CompatRenderBackendName(CompatRendererKind::Auto),
                       "auto") == 0,
          "name auto");
    check(std::strcmp(CompatRenderBackendName(CompatRendererKind::Software),
                       "software") == 0,
          "name software");
    check(std::strcmp(CompatRenderBackendName(CompatRendererKind::OpenGL),
                       "opengl") == 0,
          "name opengl");
    check(std::strcmp(CompatRenderBackendName(CompatRendererKind::Vulkan),
                       "vulkan") == 0,
          "name vulkan");

    // ----- Selection precedence (CLI request > env > auto) -----------------
    unsetenv("TOD_COMPAT_RENDERER");
    check(CompatRenderBackendRequested() == CompatRendererKind::Auto,
          "defaults to auto");
    setenv("TOD_COMPAT_RENDERER", "vulkan", 1);
    check(CompatRenderBackendRequested() == CompatRendererKind::Vulkan,
          "env selects vulkan");
    setenv("TOD_COMPAT_RENDERER", "opengl", 1);
    check(CompatRenderBackendRequested() == CompatRendererKind::OpenGL,
          "env selects opengl");
    setenv("TOD_COMPAT_RENDERER", "bogus", 1);
    check(CompatRenderBackendRequested() == CompatRendererKind::Auto,
          "unknown env falls back to auto");
    CompatRenderBackendRequest("software");
    check(CompatRenderBackendRequested() == CompatRendererKind::Software,
          "explicit request overrides env");
    CompatRenderBackendRequest(nullptr);
    check(CompatRenderBackendRequested() == CompatRendererKind::Auto,
          "clearing request returns to env/auto");
    unsetenv("TOD_COMPAT_RENDERER");

    // ----- Frame conversion ------------------------------------------------
    // 2x2 source with 12-byte pitch (4 bytes of padding per row).
    // BGRA bytes: (B,G,R,A).
    const uint8_t src[2 * 12] = {
        10, 20, 30, 40,  50, 60, 70, 80,  0xAA, 0xAA, 0xAA, 0xAA,
        90, 100, 110, 120, 130, 140, 150, 160, 0xAA, 0xAA, 0xAA, 0xAA,
    };
    uint8_t rgba[2 * 2 * 4] = {};
    check(CompatConvertBgraFrame(src, 2, 2, 12, rgba, 2, 2, false),
          "convert BGRA->RGBA with padded source pitch");
    check(rgba[0] == 30 && rgba[1] == 20 && rgba[2] == 10 &&
              rgba[3] == 255,
          "pixel (0,0) channel order R,G,B,A");
    check(rgba[4] == 70 && rgba[5] == 60 && rgba[6] == 50 &&
              rgba[7] == 255,
          "pixel (1,0) channel order R,G,B,A");
    check(rgba[8] == 110 && rgba[9] == 100 && rgba[10] == 90 &&
              rgba[11] == 255,
          "pixel (0,1) channel order R,G,B,A");
    check(rgba[12] == 150 && rgba[13] == 140 && rgba[14] == 130 &&
              rgba[15] == 255,
          "pixel (1,1) channel order R,G,B,A");

    uint8_t bgra[2 * 2 * 4] = {};
    check(CompatConvertBgraFrame(src, 2, 2, 12, bgra, 2, 2, true),
          "convert BGRA->BGRA");
    check(bgra[0] == 10 && bgra[1] == 20 && bgra[2] == 30 &&
              bgra[3] == 255,
          "BGRA output keeps channel order and sets opaque alpha");
    check(bgra[8] == 90 && bgra[9] == 100 && bgra[10] == 110,
          "BGRA second row starts after source padding");

    // 2x2 -> 4x4 nearest neighbour scaling.
    uint8_t scaled[4 * 4 * 4] = {};
    check(CompatConvertBgraFrame(src, 2, 2, 12, scaled, 4, 4, false),
          "scale 2x2 -> 4x4");
    // Source rows 0,1 -> dest rows 0,1 and 2,3; source cols 0,1 -> 0,1 and
    // 2,3.
    const uint8_t* const p = &scaled[(1 * 4 + 1) * 4];
    check(p[0] == 30 && p[1] == 20 && p[2] == 10,
          "scaled pixel (1,1) matches source (0,0)");
    const uint8_t* const q = &scaled[(3 * 4 + 3) * 4];
    check(q[0] == 150 && q[1] == 140 && q[2] == 130,
          "scaled pixel (3,3) matches source (1,1)");
    const uint8_t* const r = &scaled[(2 * 4 + 2) * 4];
    check(r[0] == 150 && r[1] == 140 && r[2] == 130,
          "scaled pixel (2,2) matches source (1,1)");

    // Validation errors.
    check(!CompatConvertBgraFrame(nullptr, 2, 2, 12, rgba, 2, 2, false),
          "null source rejected");
    check(!CompatConvertBgraFrame(src, 2, 2, 12, nullptr, 2, 2, false),
          "null destination rejected");
    check(!CompatConvertBgraFrame(src, 2, 2, 4, rgba, 2, 2, false),
          "too-small source pitch rejected");
    check(!CompatConvertBgraFrame(src, 0, 2, 12, rgba, 2, 2, false),
          "zero source width rejected");
    check(!CompatConvertBgraFrame(src, 2, 2, 12, rgba, 0, 2, false),
          "zero destination width rejected");

    // Fit 2x2 -> 1x1 picks the top-left source pixel.
    uint8_t tiny[4] = {};
    check(CompatConvertBgraFrame(src, 2, 2, 12, tiny, 1, 1, false),
          "downscale 2x2 -> 1x1");
    check(tiny[0] == 30 && tiny[1] == 20 && tiny[2] == 10 &&
              tiny[3] == 255,
          "downscaled pixel matches source (0,0)");

    // Presenter creation/destruction without a window (no SDL init needed).
    check(CompatHardwarePresenterCreate(CompatRendererKind::Software,
                                         nullptr) == nullptr,
          "software presenter is not a hardware object");
    CompatHardwarePresenter* const presenter =
        CompatHardwarePresenterCreate(CompatRendererKind::OpenGL, nullptr);
    check(presenter != nullptr, "OpenGL presenter object created");
    check(std::strcmp(CompatHardwarePresenterDescription(presenter), "") ==
              0,
          "presenter description empty before ensure");
    CompatHardwarePresenter* const vulkanPresenter =
        CompatHardwarePresenterCreate(CompatRendererKind::Vulkan, nullptr);
    check(vulkanPresenter != nullptr, "Vulkan presenter object created");
    check(std::strcmp(CompatHardwarePresenterDescription(vulkanPresenter),
                       "") == 0,
          "Vulkan presenter description empty before ensure");
    // GPU draw-path API validation (no GPU context required).
    CompatGpuTexture* const gpuTexture = CompatGpuTextureCreate();
    check(gpuTexture != nullptr, "GPU texture handle created");
    CompatGpuTarget* const gpuTarget = CompatGpuTargetCreate();
    check(gpuTarget != nullptr, "GPU target handle created");
    check(CompatGpuTargetTexture(gpuTarget) != nullptr,
          "GPU target exposes a sampler texture handle");
    check(CompatGpuTargetTexture(nullptr) == nullptr,
          "null GPU target has no sampler texture");

    std::string error;
    const uint8_t pixel[4] = {1, 2, 3, 255};
    check(!CompatGpuTextureUpload(nullptr, gpuTexture, 1, 1, pixel, &error),
          "GPU texture upload requires a GPU presenter");
    check(error.find("GPU presenter required") != std::string::npos,
          "GPU texture upload reports missing GPU presenter");
    check(!CompatGpuTextureUpload(
               presenter, nullptr, 1, 1, pixel, &error),
          "GPU texture upload rejects null texture");
    check(!CompatGpuTextureUpload(
               presenter, gpuTexture, 0, 1, pixel, &error),
          "GPU texture upload rejects zero width");
    check(!CompatGpuTextureUpload(
               presenter, gpuTexture, 1, 1, nullptr, &error),
          "GPU texture upload rejects null pixels");

    check(!CompatGpuTargetEnsure(nullptr, gpuTarget, 1, 1, &error),
          "GPU target ensure requires a GPU presenter");
    check(!CompatGpuTargetEnsure(presenter, nullptr, 1, 1, &error),
          "GPU target ensure rejects null target");
    check(!CompatGpuTargetUploadBgra(nullptr, gpuTarget, pixel, 1, 1, 4,
                                      &error),
          "GPU target upload requires a GPU presenter");
    check(!CompatGpuTargetClear(nullptr, gpuTarget, true, 0, true, 1.0f,
                                 &error),
          "GPU target clear requires a GPU presenter");
    uint8_t readback[4] = {};
    check(!CompatGpuTargetReadBgra(nullptr, gpuTarget, readback, 1, 1, 4,
                                    &error),
          "GPU target readback requires a GPU presenter");
    check(!CompatGpuPresent(nullptr, gpuTarget, nullptr, 0, 0, &error),
          "GPU present requires a GPU presenter");

    CompatGpuDrawState state = {};
    state.primitiveType = 4;
    state.viewportWidth = 1;
    state.viewportHeight = 1;
    CompatGpuVertex vertex = {};
    check(!CompatGpuDraw(nullptr, gpuTarget, &state, &vertex, 1, &error),
          "GPU draw requires a GPU presenter");
    check(!CompatGpuDraw(presenter, nullptr, &state, &vertex, 1, &error),
          "GPU draw rejects null target");
    check(!CompatGpuDraw(presenter, gpuTarget, nullptr, &vertex, 1, &error),
          "GPU draw rejects null state");
    check(!CompatGpuDraw(presenter, gpuTarget, &state, nullptr, 1, &error),
          "GPU draw rejects null vertex data");
    check(!CompatGpuDraw(presenter, gpuTarget, &state, &vertex, 0, &error),
          "GPU draw rejects zero vertex count");

    // Android surface-loss / window-restore helpers (A6): an uninitialised
    // presenter is not transient, and the restore notification is a no-op
    // that is safe to call without a window.
    check(!CompatHardwarePresenterSurfaceTransient(nullptr),
          "null presenter is not a transient surface failure");
    check(!CompatHardwarePresenterSurfaceTransient(vulkanPresenter),
          "fresh Vulkan presenter is not transient");
    check(!CompatHardwarePresenterSurfaceTransient(presenter),
          "fresh OpenGL presenter is not transient");
    CompatHardwarePresenterNotifyWindowRestored();
    check(!CompatHardwarePresenterSurfaceTransient(vulkanPresenter),
          "window-restore notification alone does not mark a failure");

    CompatHardwarePresenterDestroy(presenter);
    CompatHardwarePresenterDestroy(vulkanPresenter);
    CompatHardwarePresenterDestroy(nullptr);
    check(true, "presenter destroy is safe");

    std::printf("%s: %d failure(s)\n", failures ? "FAIL" : "PASS",
                 failures);
    return failures ? 1 : 0;
}
