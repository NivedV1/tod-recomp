#include "render_backend.h"
#include "stack_align.h"

#include <SDL.h>
#ifdef __ANDROID__
#include <SDL_syswm.h>
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <cstring>
#include <dlfcn.h>
#include <map>
#include <string>
#include <vector>

#include "vulkan_shaders.h"

// SDL_vulkan.h defines VkInstance/VkSurfaceKHR unless VULKAN_H_ is defined.
// Define them here so the prototypes in SDL_vulkan.h use our 32-bit handles.
typedef struct VkInstance_T* VkInstance;
typedef uint64_t VkSurfaceKHR;
#define NO_SDL_VULKAN_TYPEDEFS 1
#include <SDL_vulkan.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"

struct CompatGpuTexture
{
    uint32_t glTexture = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    bool uploaded = false;
    uint32_t glWrapS = 0xFFFFFFFFu;
    uint32_t glWrapT = 0xFFFFFFFFu;
    uint32_t glMagFilter = 0xFFFFFFFFu;
    uint32_t glMinFilter = 0xFFFFFFFFu;
    uint64_t vkImage = 0;
    uint64_t vkView = 0;
    uint64_t vkMemory = 0;
    uint32_t vkLayout = 0;
};

struct CompatGpuTarget
{
    CompatGpuTexture color;
    uint32_t fbo = 0;
    uint32_t depth = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint64_t vkDepthImage = 0;
    uint64_t vkDepthView = 0;
    uint64_t vkDepthMemory = 0;
    uint64_t vkFramebuffers[4] = { 0, 0, 0, 0 };
    uint32_t vkDepthLayout = 0;
};

namespace
{
    // ----- Renderer selection ----------------------------------------------
    const char* g_RequestedRenderer = nullptr;

    bool NameEquals(const char* a, const char* b)
    {
        if (!a || !b)
            return false;
        while (*a && *b)
        {
            const int ca = std::tolower(static_cast<unsigned char>(*a));
            const int cb = std::tolower(static_cast<unsigned char>(*b));
            if (ca != cb)
                return false;
            ++a;
            ++b;
        }
        return *a == '\0' && *b == '\0';
    }

    // ----- Optional stage profiling (TOD_COMPAT_PROFILE=1) ------------------
    // Accumulates wall-clock nanoseconds per named stage and logs a summary
    // once per second.  Disabled entirely unless the environment variable is
    // non-empty and not "0", so normal runs pay only one branch per stage.
    bool ProfileEnabled()
    {
        static const bool enabled = []
        {
            const char* const value = std::getenv("TOD_COMPAT_PROFILE");
            return value && *value && std::strcmp(value, "0") != 0;
        }();
        return enabled;
    }

    using ProfileClock = std::chrono::steady_clock;

    struct ProfileStage
    {
        const char* name = nullptr;
        uint64_t totalNs = 0;
        uint64_t maxNs = 0;
        uint64_t count = 0;
    };

    struct ProfileState
    {
        ProfileStage stages[16];
        uint32_t stageCount = 0;
        ProfileClock::time_point lastLog = ProfileClock::now();
    };

    ProfileState& Profile()
    {
        static ProfileState state;
        return state;
    }

    inline uint64_t ProfileNowNs()
    {
        return static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                ProfileClock::now().time_since_epoch())
                .count());
    }

    uint32_t ProfileStageIndex(const char* const name)
    {
        ProfileState& state = Profile();
        for (uint32_t i = 0; i < state.stageCount; ++i)
            if (state.stages[i].name == name)
                return i;
        if (state.stageCount >= 16)
            return 0;
        const uint32_t index = state.stageCount++;
        state.stages[index].name = name;
        return index;
    }

    void ProfileRecord(const uint32_t index, const uint64_t elapsedNs)
    {
        if (index >= 16)
            return;
        ProfileState& state = Profile();
        ProfileStage& stage = state.stages[index];
        stage.totalNs += elapsedNs;
        if (elapsedNs > stage.maxNs)
            stage.maxNs = elapsedNs;
        ++stage.count;
    }

    // Emits a one-line summary (avg/max per stage and per-second totals) and
    // resets the counters.  Called once per second from ProfileTick().
    void ProfileDump(const double window)
    {
        ProfileState& state = Profile();
        std::fprintf(stderr, "profile: window=%.2fs", window);
        for (uint32_t i = 0; i < state.stageCount; ++i)
        {
            ProfileStage& s = state.stages[i];
            if (!s.count)
                continue;
            const double totalMs = static_cast<double>(s.totalNs) / 1e6;
            std::fprintf(stderr, " %s=%.1fms avg=%.2f x%llu max=%.1fms",
                         s.name, totalMs,
                         totalMs / static_cast<double>(s.count),
                         static_cast<unsigned long long>(s.count),
                         static_cast<double>(s.maxNs) / 1e6);
            s.totalNs = 0;
            s.maxNs = 0;
            s.count = 0;
        }
        std::fprintf(stderr, "\n");
        std::fflush(stderr);
    }

    // Cheap per-present check: writes the summary once a second elapses even
    // when a stage (e.g. submit) is still inside a single long call.
    void ProfileTick()
    {
        if (!ProfileEnabled())
            return;
        ProfileState& state = Profile();
        const ProfileClock::time_point now = ProfileClock::now();
        const double window =
            std::chrono::duration<double>(now - state.lastLog).count();
        if (window < 1.0)
            return;
        state.lastLog = now;
        ProfileDump(window);
    }

    // RAII stage timer: records one sample when it goes out of scope.
    struct ProfileScope
    {
        uint32_t index = 0;
        uint64_t startNs = 0;
        explicit ProfileScope(const char* const name)
        {
            if (!ProfileEnabled())
                return;
            index = ProfileStageIndex(name);
            startNs = ProfileNowNs();
        }
        ~ProfileScope()
        {
            if (!ProfileEnabled() || !startNs)
                return;
            ProfileRecord(index, ProfileNowNs() - startNs);
        }
    };

    template <typename Fn>
    bool LoadAddress(void* address, Fn& out)
    {
        if (!address)
            return false;
        std::memcpy(&out, &address, sizeof(out));
        return true;
    }

    // ----- OpenGL present backend -------------------------------------------
    constexpr uint32_t kGlVersion = 0x1F02;
    constexpr uint32_t kGlRenderer = 0x1F01;
    constexpr uint32_t kGlVendor = 0x1F00;
    constexpr uint32_t kGlColorBufferBit = 0x00004000;
    constexpr uint32_t kGlTexture2D = 0x0DE1;
    constexpr uint32_t kGlTexture0 = 0x84C0;
    constexpr uint32_t kGlRgba = 0x1908;
    constexpr uint32_t kGlRgba8 = 0x8058;
    constexpr uint32_t kGlUnsignedByte = 0x1401;
    constexpr uint32_t kGlTextureMagFilter = 0x2800;
    constexpr uint32_t kGlTextureMinFilter = 0x2801;
    constexpr uint32_t kGlTextureWrapS = 0x2802;
    constexpr uint32_t kGlTextureWrapT = 0x2803;
    constexpr int32_t kGlLinear = 0x2601;
    constexpr int32_t kGlClampToEdge = 0x812F;
    constexpr uint32_t kGlEnableState = 0x0B71; // GL_DEPTH_TEST, reused below
    constexpr uint32_t kGlDepthTest = 0x0B71;
    constexpr uint32_t kGlAlphaTest = 0x0BC0;
    constexpr uint32_t kGlBlend = 0x0BE2;
    constexpr uint32_t kGlCullFace = 0x0B44;
    constexpr uint32_t kGlScissorTest = 0x0C11;
    constexpr uint32_t kGlDepthBufferBit = 0x00000100;
    constexpr uint32_t kGlNever = 0x0200;
    constexpr uint32_t kGlZero = 0;
    constexpr uint32_t kGlOne = 1;
    constexpr uint32_t kGlSrcColor = 0x0300;
    constexpr uint32_t kGlOneMinusSrcColor = 0x0301;
    constexpr uint32_t kGlSrcAlpha = 0x0302;
    constexpr uint32_t kGlOneMinusSrcAlpha = 0x0303;
    constexpr uint32_t kGlDstAlpha = 0x0304;
    constexpr uint32_t kGlOneMinusDstAlpha = 0x0305;
    constexpr uint32_t kGlDstColor = 0x0306;
    constexpr uint32_t kGlOneMinusDstColor = 0x0307;
    constexpr uint32_t kGlSrcAlphaSaturate = 0x0308;
    constexpr uint32_t kGlConstantColor = 0x8001;
    constexpr uint32_t kGlOneMinusConstantColor = 0x8002;
    constexpr uint32_t kGlConstantAlpha = 0x8003;
    constexpr uint32_t kGlOneMinusConstantAlpha = 0x8004;
    constexpr uint32_t kGlFuncAdd = 0x8006;
    constexpr uint32_t kGlFuncSubtract = 0x800A;
    constexpr uint32_t kGlFuncReverseSubtract = 0x800B;
    constexpr uint32_t kGlMin = 0x8007;
    constexpr uint32_t kGlMax = 0x8008;
    constexpr uint32_t kGlMinusOne = 0xFFFFFFFFu;
    constexpr uint32_t kGlCw = 0x0900;
    constexpr uint32_t kGlFront = 0x0404;
    constexpr uint32_t kGlBack = 0x0405;
    constexpr uint32_t kGlNearest = 0x2600;
    constexpr uint32_t kGlRepeat = 0x2901;
    constexpr uint32_t kGlMirroredRepeat = 0x8370;
    constexpr uint32_t kGlTexture1 = 0x84C1;
    constexpr uint32_t kGlStreamDraw = 0x88E0;
    constexpr uint32_t kGlFramebuffer = 0x8D40;
    constexpr uint32_t kGlColorAttachment0 = 0x8CE0;
    constexpr uint32_t kGlDepthAttachment = 0x8D00;
    constexpr uint32_t kGlRenderbuffer = 0x8D41;
    constexpr uint32_t kGlDepthComponent24 = 0x81A6;
    constexpr uint32_t kGlFramebufferComplete = 0x8CD5;
    constexpr uint32_t kGlPackAlignment = 0x0D05;
    constexpr uint32_t kGlUnpackAlignment = 0x0CF5;
    constexpr uint32_t kGlPoints = 0x0000;
    constexpr uint32_t kGlLines = 0x0001;
    constexpr uint32_t kGlLineStrip = 0x0003;
    constexpr uint32_t kGlTriangleStrip = 0x0005;
    constexpr uint32_t kGlTriangleFan = 0x0006;
    constexpr uint32_t kGlVertexShader = 0x8B31;
    constexpr uint32_t kGlFragmentShader = 0x8B30;
    constexpr uint32_t kGlCompileStatus = 0x8B81;
    constexpr uint32_t kGlLinkStatus = 0x8B82;
    constexpr uint32_t kGlArrayBuffer = 0x8892;
    constexpr uint32_t kGlStaticDraw = 0x88E4;
    constexpr uint32_t kGlFloat = 0x1406;
    constexpr uint32_t kGlTriangles = 0x0004;

    struct GlApi
    {
        void (*Viewport)(int32_t, int32_t, int32_t, int32_t) = nullptr;
        void (*ClearColor)(float, float, float, float) = nullptr;
        void (*Clear)(uint32_t) = nullptr;
        void (*BindTexture)(uint32_t, uint32_t) = nullptr;
        void (*GenTextures)(int32_t, uint32_t*) = nullptr;
        void (*DeleteTextures)(int32_t, const uint32_t*) = nullptr;
        void (*TexParameteri)(uint32_t, uint32_t, int32_t) = nullptr;
        void (*TexImage2D)(uint32_t, int32_t, int32_t, int32_t, int32_t,
                            int32_t, uint32_t, uint32_t, const void*) = nullptr;
        void (*TexSubImage2D)(uint32_t, int32_t, int32_t, int32_t, int32_t,
                               int32_t, uint32_t, uint32_t,
                               const void*) = nullptr;
        void (*ActiveTexture)(uint32_t) = nullptr;
        uint32_t (*CreateShader)(uint32_t) = nullptr;
        void (*ShaderSource)(uint32_t, int32_t, const char* const*,
                              const int32_t*) = nullptr;
        void (*CompileShader)(uint32_t) = nullptr;
        void (*GetShaderiv)(uint32_t, uint32_t, int32_t*) = nullptr;
        void (*GetShaderInfoLog)(uint32_t, int32_t, int32_t*, char*) = nullptr;
        void (*DeleteShader)(uint32_t) = nullptr;
        uint32_t (*CreateProgram)() = nullptr;
        void (*AttachShader)(uint32_t, uint32_t) = nullptr;
        void (*LinkProgram)(uint32_t) = nullptr;
        void (*GetProgramiv)(uint32_t, uint32_t, int32_t*) = nullptr;
        void (*GetProgramInfoLog)(uint32_t, int32_t, int32_t*, char*) = nullptr;
        void (*DeleteProgram)(uint32_t) = nullptr;
        void (*UseProgram)(uint32_t) = nullptr;
        int32_t (*GetUniformLocation)(uint32_t, const char*) = nullptr;
        int32_t (*GetAttribLocation)(uint32_t, const char*) = nullptr;
        void (*Uniform1i)(int32_t, int32_t) = nullptr;
        void (*GenBuffers)(int32_t, uint32_t*) = nullptr;
        void (*DeleteBuffers)(int32_t, const uint32_t*) = nullptr;
        void (*BindBuffer)(uint32_t, uint32_t) = nullptr;
        void (*BufferData)(uint32_t, intptr_t, const void*, uint32_t) = nullptr;
        void (*EnableVertexAttribArray)(uint32_t) = nullptr;
        void (*VertexAttribPointer)(uint32_t, int32_t, uint32_t, uint8_t,
                                     int32_t, const void*) = nullptr;
        void (*DrawArrays)(uint32_t, int32_t, int32_t) = nullptr;
        const uint8_t* (*GetString)(uint32_t) = nullptr;
        void (*Enable)(uint32_t) = nullptr;
        void (*Disable)(uint32_t) = nullptr;
        void (*DepthMask)(uint8_t) = nullptr;
        void (*DepthFunc)(uint32_t) = nullptr;
        void (*DepthRange)(double, double) = nullptr;
        void (*ColorMask)(uint8_t, uint8_t, uint8_t, uint8_t) = nullptr;
        void (*CullFace)(uint32_t) = nullptr;
        void (*FrontFace)(uint32_t) = nullptr;
        void (*BlendFunc)(uint32_t, uint32_t) = nullptr;
        void (*BlendFuncSeparate)(uint32_t, uint32_t, uint32_t, uint32_t) = nullptr;
        void (*BlendEquation)(uint32_t) = nullptr;
        void (*BlendEquationSeparate)(uint32_t, uint32_t) = nullptr;
        void (*BlendColor)(float, float, float, float) = nullptr;
        void (*AlphaFunc)(uint32_t, float) = nullptr;
        void (*Scissor)(int32_t, int32_t, int32_t, int32_t) = nullptr;
        void (*PixelStorei)(uint32_t, int32_t) = nullptr;
        void (*ReadPixels)(int32_t, int32_t, int32_t, int32_t, uint32_t,
                            uint32_t, void*) = nullptr;
        void (*GenFramebuffers)(int32_t, uint32_t*) = nullptr;
        void (*DeleteFramebuffers)(int32_t, const uint32_t*) = nullptr;
        void (*BindFramebuffer)(uint32_t, uint32_t) = nullptr;
        void (*FramebufferTexture2D)(uint32_t, uint32_t, uint32_t, uint32_t,
                                       int32_t) = nullptr;
        void (*GenRenderbuffers)(int32_t, uint32_t*) = nullptr;
        void (*DeleteRenderbuffers)(int32_t, const uint32_t*) = nullptr;
        void (*BindRenderbuffer)(uint32_t, uint32_t) = nullptr;
        void (*RenderbufferStorage)(uint32_t, uint32_t, int32_t,
                                      int32_t) = nullptr;
        void (*FramebufferRenderbuffer)(uint32_t, uint32_t, uint32_t,
                                          uint32_t) = nullptr;
        uint32_t (*CheckFramebufferStatus)(uint32_t) = nullptr;
        void (*UniformMatrix4fv)(int32_t, int32_t, uint8_t,
                                   const float*) = nullptr;
        void (*Uniform1f)(int32_t, float) = nullptr;
        void (*Uniform2f)(int32_t, float, float) = nullptr;
        void (*Uniform4f)(int32_t, float, float, float, float) = nullptr;
        void (*ClearDepth)(double) = nullptr;
        void (*DisableVertexAttribArray)(uint32_t) = nullptr;
    };

    struct GlDrawUniforms
    {
        int32_t wvp = -1;
        int32_t pretransformed = -1;
        int32_t targetSize = -1;
        int32_t tex0 = -1;
        int32_t tex1 = -1;
        int32_t hasTex0 = -1;
        int32_t hasTex1 = -1;
        int32_t stageCount = -1;
        int32_t coordSet[2] = { -1, -1 };
        int32_t colorOp[2] = { -1, -1 };
        int32_t colorArg0[2] = { -1, -1 };
        int32_t colorArg1[2] = { -1, -1 };
        int32_t colorArg2[2] = { -1, -1 };
        int32_t alphaOp[2] = { -1, -1 };
        int32_t alphaArg0[2] = { -1, -1 };
        int32_t alphaArg1[2] = { -1, -1 };
        int32_t alphaArg2[2] = { -1, -1 };
        int32_t tfactor = -1;
        int32_t alphaTest = -1;
        int32_t alphaFunc = -1;
        int32_t alphaRef = -1;
    };

    const char* const kGlVertexSource =
        "#version 120\n"
        "attribute vec2 aPos;\n"
        "attribute vec2 aTex;\n"
        "varying vec2 vTex;\n"
        "void main() {\n"
        "    vTex = aTex;\n"
        "    gl_Position = vec4(aPos, 0.0, 1.0);\n"
        "}\n";

    const char* const kGlFragmentSource =
        "#version 120\n"
        "uniform sampler2D uTex;\n"
        "varying vec2 vTex;\n"
        "void main() {\n"
        "    gl_FragColor = texture2D(uTex, vTex);\n"
        "}\n";

    // Fixed-function D3D9 draw path: vertices are normalized by the D3D9 shim
    // and transformed by the same world/view/projection matrices the software
    // rasterizer uses.  The Y axis is flipped when rendering into FBOs so
    // texture row 0 is the D3D top row for both sampling and presentation.
    const char* const kGlDrawVertexSource =
        "#version 120\n"
        "attribute vec3 aPos;\n"
        "attribute vec4 aDiffuse;\n"
        "attribute vec4 aSpecular;\n"
        "attribute vec2 aTex0;\n"
        "attribute vec2 aTex1;\n"
        "uniform mat4 uWVP;\n"
        "uniform int uPretransformed;\n"
        "uniform vec2 uTargetSize;\n"
        "varying vec4 vDiffuse;\n"
        "varying vec4 vSpecular;\n"
        "varying vec2 vTex0;\n"
        "varying vec2 vTex1;\n"
        "void main() {\n"
        "    vDiffuse = aDiffuse;\n"
        "    vSpecular = aSpecular;\n"
        "    vTex0 = aTex0;\n"
        "    vTex1 = aTex1;\n"
        "    if (uPretransformed != 0) {\n"
        "        vec2 ndc = vec2(aPos.x / uTargetSize.x * 2.0 - 1.0,\n"
        "                         aPos.y / uTargetSize.y * 2.0 - 1.0);\n"
        "        gl_Position = vec4(ndc, aPos.z * 2.0 - 1.0, 1.0);\n"
        "    } else {\n"
        "        vec4 clip = uWVP * vec4(aPos, 1.0);\n"
        "        gl_Position = vec4(clip.x, -clip.y,\n"
        "                            clip.z * 2.0 - clip.w, clip.w);\n"
        "    }\n"
        "}\n";

    const char* const kGlDrawFragmentSource =
        "#version 120\n"
        "uniform sampler2D uTex0;\n"
        "uniform sampler2D uTex1;\n"
        "uniform int uHasTex0;\n"
        "uniform int uHasTex1;\n"
        "uniform int uStageCount;\n"
        "uniform int uCoord0;\n"
        "uniform int uCoord1;\n"
        "uniform int uColorOp0;\n"
        "uniform int uColorArg00;\n"
        "uniform int uColorArg10;\n"
        "uniform int uColorArg20;\n"
        "uniform int uAlphaOp0;\n"
        "uniform int uAlphaArg00;\n"
        "uniform int uAlphaArg10;\n"
        "uniform int uAlphaArg20;\n"
        "uniform int uColorOp1;\n"
        "uniform int uColorArg01;\n"
        "uniform int uColorArg11;\n"
        "uniform int uColorArg21;\n"
        "uniform int uAlphaOp1;\n"
        "uniform int uAlphaArg01;\n"
        "uniform int uAlphaArg11;\n"
        "uniform int uAlphaArg21;\n"
        "uniform vec4 uTFactor;\n"
        "uniform int uAlphaTest;\n"
        "uniform int uAlphaFunc;\n"
        "uniform float uAlphaRef;\n"
        "varying vec4 vDiffuse;\n"
        "varying vec4 vSpecular;\n"
        "varying vec2 vTex0;\n"
        "varying vec2 vTex1;\n"
        "vec4 getArg(int code, vec4 diffuse, vec4 specular, vec4 texel,\n"
        "             vec4 tfactor, vec4 current) {\n"
        "    int src = code - (code / 16) * 16;\n"
        "    int complement = code / 16 - (code / 32) * 2;\n"
        "    int alphaRep = code / 32 - (code / 64) * 2;\n"
        "    vec4 v = current;\n"
        "    if (src == 0) v = diffuse;\n"
        "    else if (src == 1) v = current;\n"
        "    else if (src == 2) v = texel;\n"
        "    else if (src == 3) v = tfactor;\n"
        "    else if (src == 4) v = specular;\n"
        "    if (complement != 0) v = vec4(1.0) - v;\n"
        "    if (alphaRep != 0) v = vec4(v.a);\n"
        "    return v;\n"
        "}\n"
        "vec3 combineColor(int op, vec4 a0, vec4 a1, vec4 a2, vec4 diffuse,\n"
        "                   vec4 texel, vec4 current, vec4 tfactor) {\n"
        "    vec3 x = a1.rgb;\n"
        "    vec3 y = a2.rgb;\n"
        "    vec3 z = a0.rgb;\n"
        "    vec3 v = x * y;\n"
        "    if (op == 2) v = x;\n"
        "    else if (op == 3) v = y;\n"
        "    else if (op == 4) v = x * y;\n"
        "    else if (op == 5) v = 2.0 * x * y;\n"
        "    else if (op == 6) v = 4.0 * x * y;\n"
        "    else if (op == 7) v = x + y;\n"
        "    else if (op == 8) v = x + y - 0.5;\n"
        "    else if (op == 9) v = 2.0 * (x + y - 0.5);\n"
        "    else if (op == 10) v = x - y;\n"
        "    else if (op == 11) v = x + y - x * y;\n"
        "    else if (op == 12) v = x + (y - x) * diffuse.a;\n"
        "    else if (op == 13) v = x + (y - x) * texel.a;\n"
        "    else if (op == 14) v = x + (y - x) * tfactor.a;\n"
        "    else if (op == 15) v = x + y * (1.0 - texel.a);\n"
        "    else if (op == 16) v = x + (y - x) * current.a;\n"
        "    else if (op == 17) v = x * texel.a;\n"
        "    else if (op == 18) v = x + a1.a * y;\n"
        "    else if (op == 19) v = x * y + a1.a;\n"
        "    else if (op == 20) v = x + (1.0 - a1.a) * y;\n"
        "    else if (op == 21) v = (1.0 - x) * y + a1.a;\n"
        "    else if (op == 24) v = vec3(dot(a1.rgb - 0.5, a2.rgb - 0.5) * 4.0);\n"
        "    else if (op == 25) v = z + x * y;\n"
        "    else if (op == 26) v = z * x + (1.0 - z) * y;\n"
        "    return v;\n"
        "}\n"
        "float combineAlpha(int op, float a0, float a1, float a2, float dA, float tA,\n"
        "                    float cA, float fA) {\n"
        "    float v = a1 * a2;\n"
        "    if (op == 2) v = a1;\n"
        "    else if (op == 3) v = a2;\n"
        "    else if (op == 4) v = a1 * a2;\n"
        "    else if (op == 5) v = 2.0 * a1 * a2;\n"
        "    else if (op == 6) v = 4.0 * a1 * a2;\n"
        "    else if (op == 7) v = a1 + a2;\n"
        "    else if (op == 8) v = a1 + a2 - 0.5;\n"
        "    else if (op == 9) v = 2.0 * (a1 + a2 - 0.5);\n"
        "    else if (op == 10) v = a1 - a2;\n"
        "    else if (op == 11) v = a1 + a2 - a1 * a2;\n"
        "    else if (op == 12) v = a1 + (a2 - a1) * dA;\n"
        "    else if (op == 13) v = a1 + (a2 - a1) * tA;\n"
        "    else if (op == 14) v = a1 + (a2 - a1) * fA;\n"
        "    else if (op == 15) v = a1 + a2 * (1.0 - tA);\n"
        "    else if (op == 16) v = a1 + (a2 - a1) * cA;\n"
        "    else if (op == 17) v = a1 * tA;\n"
        "    else if (op == 25) v = a0 + a1 * a2;\n"
        "    else if (op == 26) v = a0 * a1 + (1.0 - a0) * a2;\n"
        "    return v;\n"
        "}\n"
        "bool compareFunc(int func, float value, float reference) {\n"
        "    if (func == 1) return false;\n"
        "    if (func == 2) return value < reference;\n"
        "    if (func == 3) return value == reference;\n"
        "    if (func == 4) return value <= reference;\n"
        "    if (func == 5) return value > reference;\n"
        "    if (func == 6) return value != reference;\n"
        "    if (func == 7) return value >= reference;\n"
        "    return true;\n"
        "}\n"
        "void main() {\n"
        "    vec4 diffuse = vDiffuse;\n"
        "    vec4 specular = vSpecular;\n"
        "    vec4 current = diffuse;\n"
        "    vec4 tex0 = vec4(1.0);\n"
        "    vec4 tex1 = vec4(1.0);\n"
        "    if (uHasTex0 != 0) {\n"
        "        vec2 uv = (uCoord0 == 0) ? vTex0 : vTex1;\n"
        "        tex0 = texture2D(uTex0, uv);\n"
        "    }\n"
        "    if (uHasTex1 != 0) {\n"
        "        vec2 uv = (uCoord1 == 0) ? vTex0 : vTex1;\n"
        "        tex1 = texture2D(uTex1, uv);\n"
        "    }\n"
        "    if (uStageCount > 0) {\n"
        "        vec4 a0 = getArg(uColorArg00, diffuse, specular, tex0,\n"
        "                         uTFactor, current);\n"
        "        vec4 a1 = getArg(uColorArg10, diffuse, specular, tex0,\n"
        "                         uTFactor, current);\n"
        "        vec4 a2 = getArg(uColorArg20, diffuse, specular, tex0,\n"
        "                         uTFactor, current);\n"
        "        vec3 color = combineColor(uColorOp0, a0, a1, a2, diffuse, tex0,\n"
        "                                   current, uTFactor);\n"
        "        float alpha = current.a;\n"
        "        if (uAlphaOp0 != 0 && uAlphaOp0 != 1) {\n"
        "            vec4 aa0 = getArg(uAlphaArg00, diffuse, specular, tex0,\n"
        "                              uTFactor, current);\n"
        "            vec4 aa1 = getArg(uAlphaArg10, diffuse, specular, tex0,\n"
        "                              uTFactor, current);\n"
        "            vec4 aa2 = getArg(uAlphaArg20, diffuse, specular, tex0,\n"
        "                              uTFactor, current);\n"
        "            alpha = combineAlpha(uAlphaOp0, aa0.a, aa1.a, aa2.a, diffuse.a,\n"
        "                                  tex0.a, current.a, uTFactor.a);\n"
        "        }\n"
        "        current = vec4(color, alpha);\n"
        "    }\n"
        "    if (uStageCount > 1) {\n"
        "        vec4 b0 = getArg(uColorArg01, diffuse, specular, tex1,\n"
        "                         uTFactor, current);\n"
        "        vec4 b1 = getArg(uColorArg11, diffuse, specular, tex1,\n"
        "                         uTFactor, current);\n"
        "        vec4 b2 = getArg(uColorArg21, diffuse, specular, tex1,\n"
        "                         uTFactor, current);\n"
        "        vec3 color = combineColor(uColorOp1, b0, b1, b2, diffuse, tex1,\n"
        "                                   current, uTFactor);\n"
        "        float alpha = current.a;\n"
        "        if (uAlphaOp1 != 0 && uAlphaOp1 != 1) {\n"
        "            vec4 ba0 = getArg(uAlphaArg01, diffuse, specular, tex1,\n"
        "                              uTFactor, current);\n"
        "            vec4 ba1 = getArg(uAlphaArg11, diffuse, specular, tex1,\n"
        "                              uTFactor, current);\n"
        "            vec4 ba2 = getArg(uAlphaArg21, diffuse, specular, tex1,\n"
        "                              uTFactor, current);\n"
        "            alpha = combineAlpha(uAlphaOp1, ba0.a, ba1.a, ba2.a, diffuse.a,\n"
        "                                  tex1.a, current.a, uTFactor.a);\n"
        "        }\n"
        "        current = vec4(color, alpha);\n"
        "    }\n"
        "    current = clamp(current, 0.0, 1.0);\n"
        "    if (uAlphaTest != 0 &&\n"
        "        !compareFunc(uAlphaFunc, current.a * 255.0, uAlphaRef))\n"
        "        discard;\n"
        "    gl_FragColor = current;\n"
        "}\n";

    struct GlPresenter
    {
        SDL_Window* window = nullptr;
        SDL_GLContext context = nullptr;
        GlApi gl;
        uint32_t program = 0;
        uint32_t texture = 0;
        uint32_t vbo = 0;
        int32_t attribPos = -1;
        int32_t attribTex = -1;
        int32_t uniformTex = -1;
        uint32_t width = 0;
        uint32_t height = 0;
        bool textureAllocated = false;
        std::vector<uint8_t> rgba;
        std::string description;

        // GPU D3D9 draw path resources.
        uint32_t drawProgram = 0;
        uint32_t drawVbo = 0;
        int32_t drawAttribPos = -1;
        int32_t drawAttribDiffuse = -1;
        int32_t drawAttribSpecular = -1;
        int32_t drawAttribTex0 = -1;
        int32_t drawAttribTex1 = -1;
        GlDrawUniforms drawU;
        uint32_t overlayTexture = 0;
        uint32_t overlayVbo = 0;
        uint32_t overlayWidth = 0;
        uint32_t overlayHeight = 0;

        bool drawAttribsConfigured = false;
        bool drawUniformsValid = false;
        uint32_t boundFramebuffer = 0xFFFFFFFFu;
        uint32_t boundTexture[2] = { 0xFFFFFFFFu, 0xFFFFFFFFu };
        uint32_t activeTexture = 0xFFFFFFFFu;

        struct GlDrawUniformCache
        {
            float wvp[16] = {};
            int32_t pretransformed = 0;
            float targetSize[2] = {};
            float tfactor[4] = {};
            int32_t alphaTest = 0;
            int32_t alphaFunc = 0;
            float alphaRef = 0.0f;
            int32_t stageCount = 0;
            int32_t tex0 = 0;
            int32_t tex1 = 1;
            int32_t hasTex0 = 0;
            int32_t hasTex1 = 0;
            int32_t coordSet[2] = {};
            int32_t colorOp[2] = {};
            int32_t colorArg0[2] = {};
            int32_t colorArg1[2] = {};
            int32_t colorArg2[2] = {};
            int32_t alphaOp[2] = {};
            int32_t alphaArg0[2] = {};
            int32_t alphaArg1[2] = {};
            int32_t alphaArg2[2] = {};
        } uniformCache;

        struct GlRenderStateCache
        {
            bool valid = false;
            bool depthTest = false;
            uint32_t depthFunc = 0;
            uint8_t depthMask = 2;
            double minZ = 0.0;
            double maxZ = -1.0;
            uint32_t colorMask = 0xFFFFFFFFu;
            bool cullEnabled = false;
            uint32_t frontFace = 0;
            uint32_t cullFace = 0;
            bool blendEnabled = false;
            uint32_t srcBlend = 0;
            uint32_t dstBlend = 0;
            uint32_t srcBlendAlpha = 0;
            uint32_t dstBlendAlpha = 0;
            uint32_t blendOp = 0;
            uint32_t blendOpAlpha = 0;
            bool blendColorSet = false;
            bool scissorEnabled = false;
            int32_t scissorX = 0;
            int32_t scissorY = 0;
            int32_t scissorW = 0;
            int32_t scissorH = 0;
        } renderStateCache;
    };

    void BindGlFramebuffer(GlPresenter& gl, uint32_t framebuffer);
    void InvalidateGlRenderState(GlPresenter& gl);
    void ActivateGlTexture(GlPresenter& gl, uint32_t unit);
    void BindGlTexture(GlPresenter& gl, uint32_t unit, uint32_t texture);
    void SetGlSamplerState(GlPresenter& gl, uint32_t unit,
                            CompatGpuTexture* texture, uint32_t addressU,
                            uint32_t addressV, uint32_t magFilter,
                            uint32_t minFilter);

    bool LoadGlApi(GlApi& gl, std::string* error)
    {
        struct Entry
        {
            const char* name;
            void* target;
        };
        // Load each pointer explicitly so a missing entry reports its name.
        bool ok = true;
        std::string missing;
        auto load = [&](auto& fn, const char* name)
        {
            void* const address = SDL_GL_GetProcAddress(name);
            if (!LoadAddress(address, fn))
            {
                ok = false;
                if (missing.empty())
                    missing = name;
            }
        };
        load(gl.Viewport, "glViewport");
        load(gl.ClearColor, "glClearColor");
        load(gl.Clear, "glClear");
        load(gl.BindTexture, "glBindTexture");
        load(gl.GenTextures, "glGenTextures");
        load(gl.DeleteTextures, "glDeleteTextures");
        load(gl.TexParameteri, "glTexParameteri");
        load(gl.TexImage2D, "glTexImage2D");
        load(gl.TexSubImage2D, "glTexSubImage2D");
        load(gl.ActiveTexture, "glActiveTexture");
        load(gl.CreateShader, "glCreateShader");
        load(gl.ShaderSource, "glShaderSource");
        load(gl.CompileShader, "glCompileShader");
        load(gl.GetShaderiv, "glGetShaderiv");
        load(gl.GetShaderInfoLog, "glGetShaderInfoLog");
        load(gl.DeleteShader, "glDeleteShader");
        load(gl.CreateProgram, "glCreateProgram");
        load(gl.AttachShader, "glAttachShader");
        load(gl.LinkProgram, "glLinkProgram");
        load(gl.GetProgramiv, "glGetProgramiv");
        load(gl.GetProgramInfoLog, "glGetProgramInfoLog");
        load(gl.DeleteProgram, "glDeleteProgram");
        load(gl.UseProgram, "glUseProgram");
        load(gl.GetUniformLocation, "glGetUniformLocation");
        load(gl.GetAttribLocation, "glGetAttribLocation");
        load(gl.Uniform1i, "glUniform1i");
        load(gl.GenBuffers, "glGenBuffers");
        load(gl.DeleteBuffers, "glDeleteBuffers");
        load(gl.BindBuffer, "glBindBuffer");
        load(gl.BufferData, "glBufferData");
        load(gl.EnableVertexAttribArray, "glEnableVertexAttribArray");
        load(gl.VertexAttribPointer, "glVertexAttribPointer");
        load(gl.DrawArrays, "glDrawArrays");
        load(gl.GetString, "glGetString");
        load(gl.Enable, "glEnable");
        load(gl.Disable, "glDisable");
        load(gl.DepthMask, "glDepthMask");
        load(gl.DepthFunc, "glDepthFunc");
        load(gl.DepthRange, "glDepthRange");
        load(gl.ColorMask, "glColorMask");
        load(gl.CullFace, "glCullFace");
        load(gl.FrontFace, "glFrontFace");
        load(gl.BlendFunc, "glBlendFunc");
        load(gl.BlendFuncSeparate, "glBlendFuncSeparate");
        load(gl.BlendEquation, "glBlendEquation");
        load(gl.BlendEquationSeparate, "glBlendEquationSeparate");
        load(gl.BlendColor, "glBlendColor");
        load(gl.AlphaFunc, "glAlphaFunc");
        load(gl.Scissor, "glScissor");
        load(gl.PixelStorei, "glPixelStorei");
        load(gl.ReadPixels, "glReadPixels");
        load(gl.GenFramebuffers, "glGenFramebuffers");
        load(gl.DeleteFramebuffers, "glDeleteFramebuffers");
        load(gl.BindFramebuffer, "glBindFramebuffer");
        load(gl.FramebufferTexture2D, "glFramebufferTexture2D");
        load(gl.GenRenderbuffers, "glGenRenderbuffers");
        load(gl.DeleteRenderbuffers, "glDeleteRenderbuffers");
        load(gl.BindRenderbuffer, "glBindRenderbuffer");
        load(gl.RenderbufferStorage, "glRenderbufferStorage");
        load(gl.FramebufferRenderbuffer, "glFramebufferRenderbuffer");
        load(gl.CheckFramebufferStatus, "glCheckFramebufferStatus");
        load(gl.UniformMatrix4fv, "glUniformMatrix4fv");
        load(gl.Uniform1f, "glUniform1f");
        load(gl.Uniform2f, "glUniform2f");
        load(gl.Uniform4f, "glUniform4f");
        load(gl.ClearDepth, "glClearDepth");
        load(gl.DisableVertexAttribArray, "glDisableVertexAttribArray");
        if (!ok && error)
            *error = "missing OpenGL entry point: " + missing;
        return ok;
    }

    bool CompileGlShader(GlPresenter& gl, const uint32_t type,
                          const char* const source, uint32_t* outShader,
                          std::string* error)
    {
        const uint32_t shader = gl.gl.CreateShader(type);
        if (!shader)
        {
            if (error)
                *error = "glCreateShader failed";
            return false;
        }
        gl.gl.ShaderSource(shader, 1, &source, nullptr);
        gl.gl.CompileShader(shader);
        int32_t status = 0;
        gl.gl.GetShaderiv(shader, kGlCompileStatus, &status);
        if (!status)
        {
            char log[512] = {};
            int32_t length = 0;
            gl.gl.GetShaderInfoLog(shader, sizeof(log), &length, log);
            if (error)
                *error = std::string("GLSL compile failed: ") + log;
            gl.gl.DeleteShader(shader);
            return false;
        }
        *outShader = shader;
        return true;
    }

    bool InitGlProgram(GlPresenter& gl, std::string* error)
    {
        if (gl.program)
            return true;
        uint32_t vert = 0;
        uint32_t frag = 0;
        if (!CompileGlShader(gl, kGlVertexShader, kGlVertexSource, &vert, error))
            return false;
        if (!CompileGlShader(gl, kGlFragmentShader, kGlFragmentSource, &frag,
                              error))
        {
            gl.gl.DeleteShader(vert);
            return false;
        }
        const uint32_t program = gl.gl.CreateProgram();
        if (!program)
        {
            gl.gl.DeleteShader(vert);
            gl.gl.DeleteShader(frag);
            if (error)
                *error = "glCreateProgram failed";
            return false;
        }
        gl.gl.AttachShader(program, vert);
        gl.gl.AttachShader(program, frag);
        gl.gl.LinkProgram(program);
        gl.gl.DeleteShader(vert);
        gl.gl.DeleteShader(frag);
        int32_t status = 0;
        gl.gl.GetProgramiv(program, kGlLinkStatus, &status);
        if (!status)
        {
            char log[512] = {};
            int32_t length = 0;
            gl.gl.GetProgramInfoLog(program, sizeof(log), &length, log);
            gl.gl.DeleteProgram(program);
            if (error)
                *error = std::string("GLSL link failed: ") + log;
            return false;
        }
        gl.program = program;
        gl.attribPos = gl.gl.GetAttribLocation(program, "aPos");
        gl.attribTex = gl.gl.GetAttribLocation(program, "aTex");
        gl.uniformTex = gl.gl.GetUniformLocation(program, "uTex");
        if (gl.attribPos < 0 || gl.attribTex < 0 || gl.uniformTex < 0)
        {
            if (error)
            {
                char detail[160];
                std::snprintf(detail, sizeof(detail),
                              "GLSL program is missing expected "
                              "attributes/uniform (aPos=%d aTex=%d uTex=%d)",
                              gl.attribPos, gl.attribTex, gl.uniformTex);
                *error = detail;
            }
            return false;
        }
        gl.gl.GenBuffers(1, &gl.vbo);
        // Two triangles covering clip space.  Row 0 of the uploaded frame is
        // the top of the image, so v=0 at the top edge.
        const float vertices[] = {
            -1.0f, -1.0f, 0.0f, 1.0f,
             1.0f, -1.0f, 1.0f, 1.0f,
             1.0f,  1.0f, 1.0f, 0.0f,
            -1.0f, -1.0f, 0.0f, 1.0f,
             1.0f,  1.0f, 1.0f, 0.0f,
            -1.0f,  1.0f, 0.0f, 0.0f,
        };
        gl.gl.BindBuffer(kGlArrayBuffer, gl.vbo);
        gl.gl.BufferData(kGlArrayBuffer, sizeof(vertices), vertices,
                          kGlStaticDraw);
        return true;
    }

    bool EnsureGl(GlPresenter& gl, uint32_t width, uint32_t height,
                   std::string* error)
    {
        if (width == 0 || height == 0)
        {
            if (error)
                *error = "invalid OpenGL target size";
            return false;
        }
        if (!gl.context)
        {
            gl.context = SDL_GL_CreateContext(gl.window);
            if (!gl.context)
            {
                if (error)
                    *error = std::string("SDL_GL_CreateContext failed: ") +
                             SDL_GetError();
                return false;
            }
            SDL_GL_MakeCurrent(gl.window, gl.context);
            SDL_GL_SetSwapInterval(0);
            if (!LoadGlApi(gl.gl, error))
                return false;
        }
        if (gl.width == width && gl.height == height && gl.textureAllocated &&
            gl.program)
            return true;
        if (!InitGlProgram(gl, error))
            return false;
        if (!gl.texture)
            gl.gl.GenTextures(1, &gl.texture);
        gl.gl.BindTexture(kGlTexture2D, gl.texture);
        gl.gl.TexParameteri(kGlTexture2D, kGlTextureMagFilter, kGlLinear);
        gl.gl.TexParameteri(kGlTexture2D, kGlTextureMinFilter, kGlLinear);
        gl.gl.TexParameteri(kGlTexture2D, kGlTextureWrapS, kGlClampToEdge);
        gl.gl.TexParameteri(kGlTexture2D, kGlTextureWrapT, kGlClampToEdge);
        gl.gl.TexImage2D(kGlTexture2D, 0, static_cast<int32_t>(kGlRgba8),
                          static_cast<int32_t>(width),
                          static_cast<int32_t>(height), 0, kGlRgba,
                          kGlUnsignedByte, nullptr);
        gl.width = width;
        gl.height = height;
        gl.textureAllocated = true;
        gl.rgba.resize(static_cast<size_t>(width) * height * 4);
        const uint8_t* const version = gl.gl.GetString(kGlVersion);
        const uint8_t* const renderer = gl.gl.GetString(kGlRenderer);
        const uint8_t* const vendor = gl.gl.GetString(kGlVendor);
        char text[512];
        std::snprintf(text, sizeof(text), "OpenGL %s | %s | %s",
                      version ? reinterpret_cast<const char*>(version) : "?",
                      renderer ? reinterpret_cast<const char*>(renderer) : "?",
                      vendor ? reinterpret_cast<const char*>(vendor) : "?");
        gl.description = text;
        std::fprintf(stderr, "render: opengl backend ready (%s) %ux%u\n",
                     gl.description.c_str(), width, height);
        std::fflush(stderr);
        return true;
    }

    bool PresentGl(GlPresenter& gl, const uint8_t* bgra, uint32_t width,
                    uint32_t height, uint32_t pitch, std::string* error)
    {
        if (!EnsureGl(gl, width, height, error))
            return false;
        if (!CompatConvertBgraFrame(bgra, width, height, pitch, gl.rgba.data(),
                                     width, height, false))
        {
            if (error)
                *error = "invalid OpenGL source frame";
            return false;
        }
        SDL_GL_MakeCurrent(gl.window, gl.context);
        int drawableWidth = static_cast<int>(width);
        int drawableHeight = static_cast<int>(height);
        SDL_GL_GetDrawableSize(gl.window, &drawableWidth, &drawableHeight);
        if (drawableWidth <= 0 || drawableHeight <= 0)
        {
            drawableWidth = static_cast<int>(width);
            drawableHeight = static_cast<int>(height);
        }
        BindGlFramebuffer(gl, 0);
        gl.gl.Viewport(0, 0, drawableWidth, drawableHeight);
        gl.gl.ClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        gl.gl.Clear(kGlColorBufferBit);
        gl.gl.ActiveTexture(kGlTexture0);
        gl.activeTexture = kGlTexture0;
        gl.gl.BindTexture(kGlTexture2D, gl.texture);
        gl.boundTexture[0] = gl.texture;
        gl.gl.TexSubImage2D(kGlTexture2D, 0, 0, 0,
                             static_cast<int32_t>(width),
                             static_cast<int32_t>(height), kGlRgba,
                             kGlUnsignedByte, gl.rgba.data());
        gl.gl.UseProgram(gl.program);
        gl.gl.Uniform1i(gl.uniformTex, 0);
        gl.gl.BindBuffer(kGlArrayBuffer, gl.vbo);
        gl.gl.EnableVertexAttribArray(static_cast<uint32_t>(gl.attribPos));
        gl.gl.VertexAttribPointer(static_cast<uint32_t>(gl.attribPos), 2,
                                   kGlFloat, 0, 16, nullptr);
        gl.gl.EnableVertexAttribArray(static_cast<uint32_t>(gl.attribTex));
        gl.gl.VertexAttribPointer(static_cast<uint32_t>(gl.attribTex), 2,
                                   kGlFloat, 0, 16,
                                   reinterpret_cast<const void*>(8));
        gl.gl.DrawArrays(kGlTriangles, 0, 6);
        gl.drawAttribsConfigured = false;
        InvalidateGlRenderState(gl);
        SDL_GL_SwapWindow(gl.window);
        return true;
    }

    void DestroyGl(GlPresenter& gl)
    {
        if (gl.context)
        {
            if (gl.texture)
                gl.gl.DeleteTextures(1, &gl.texture);
            if (gl.vbo)
                gl.gl.DeleteBuffers(1, &gl.vbo);
            if (gl.drawVbo)
                gl.gl.DeleteBuffers(1, &gl.drawVbo);
            if (gl.program)
                gl.gl.DeleteProgram(gl.program);
            if (gl.drawProgram)
                gl.gl.DeleteProgram(gl.drawProgram);
            SDL_GL_DeleteContext(gl.context);
            gl.context = nullptr;
        }
        gl.texture = 0;
        gl.vbo = 0;
        gl.drawVbo = 0;
        gl.program = 0;
        gl.drawProgram = 0;
        gl.description.clear();
    }

    // ----- GPU fixed-function draw path -------------------------------------
    bool InitGlDrawProgram(GlPresenter& gl, std::string* error)
    {
        if (gl.drawProgram)
            return true;
        uint32_t vert = 0;
        uint32_t frag = 0;
        if (!CompileGlShader(gl, kGlVertexShader, kGlDrawVertexSource, &vert,
                              error))
            return false;
        if (!CompileGlShader(gl, kGlFragmentShader, kGlDrawFragmentSource,
                              &frag, error))
        {
            gl.gl.DeleteShader(vert);
            return false;
        }
        const uint32_t program = gl.gl.CreateProgram();
        if (!program)
        {
            gl.gl.DeleteShader(vert);
            gl.gl.DeleteShader(frag);
            if (error)
                *error = "glCreateProgram failed for draw shader";
            return false;
        }
        gl.gl.AttachShader(program, vert);
        gl.gl.AttachShader(program, frag);
        gl.gl.LinkProgram(program);
        gl.gl.DeleteShader(vert);
        gl.gl.DeleteShader(frag);
        int32_t status = 0;
        gl.gl.GetProgramiv(program, kGlLinkStatus, &status);
        if (!status)
        {
            char log[512] = {};
            int32_t length = 0;
            gl.gl.GetProgramInfoLog(program, sizeof(log), &length, log);
            gl.gl.DeleteProgram(program);
            if (error)
                *error = std::string("GLSL draw link failed: ") + log;
            return false;
        }
        gl.drawProgram = program;
        gl.drawAttribPos =
            gl.gl.GetAttribLocation(program, "aPos");
        gl.drawAttribDiffuse =
            gl.gl.GetAttribLocation(program, "aDiffuse");
        gl.drawAttribSpecular =
            gl.gl.GetAttribLocation(program, "aSpecular");
        gl.drawAttribTex0 =
            gl.gl.GetAttribLocation(program, "aTex0");
        gl.drawAttribTex1 =
            gl.gl.GetAttribLocation(program, "aTex1");
        GlDrawUniforms& u = gl.drawU;
        u.wvp = gl.gl.GetUniformLocation(program, "uWVP");
        u.pretransformed =
            gl.gl.GetUniformLocation(program, "uPretransformed");
        u.targetSize = gl.gl.GetUniformLocation(program, "uTargetSize");
        u.tex0 = gl.gl.GetUniformLocation(program, "uTex0");
        u.tex1 = gl.gl.GetUniformLocation(program, "uTex1");
        u.hasTex0 = gl.gl.GetUniformLocation(program, "uHasTex0");
        u.hasTex1 = gl.gl.GetUniformLocation(program, "uHasTex1");
        u.stageCount = gl.gl.GetUniformLocation(program, "uStageCount");
        u.tfactor = gl.gl.GetUniformLocation(program, "uTFactor");
        u.alphaTest = gl.gl.GetUniformLocation(program, "uAlphaTest");
        u.alphaFunc = gl.gl.GetUniformLocation(program, "uAlphaFunc");
        u.alphaRef = gl.gl.GetUniformLocation(program, "uAlphaRef");
        const char* const names[2][9] = {
            { "uCoord0", "uColorOp0", "uColorArg00", "uColorArg10",
              "uColorArg20", "uAlphaOp0", "uAlphaArg00", "uAlphaArg10",
              "uAlphaArg20" },
            { "uCoord1", "uColorOp1", "uColorArg01", "uColorArg11",
              "uColorArg21", "uAlphaOp1", "uAlphaArg01", "uAlphaArg11",
              "uAlphaArg21" },
        };
        for (int i = 0; i < 2; ++i)
        {
            u.coordSet[i] = gl.gl.GetUniformLocation(program, names[i][0]);
            u.colorOp[i] = gl.gl.GetUniformLocation(program, names[i][1]);
            u.colorArg0[i] = gl.gl.GetUniformLocation(program, names[i][2]);
            u.colorArg1[i] = gl.gl.GetUniformLocation(program, names[i][3]);
            u.colorArg2[i] = gl.gl.GetUniformLocation(program, names[i][4]);
            u.alphaOp[i] = gl.gl.GetUniformLocation(program, names[i][5]);
            u.alphaArg0[i] = gl.gl.GetUniformLocation(program, names[i][6]);
            u.alphaArg1[i] = gl.gl.GetUniformLocation(program, names[i][7]);
            u.alphaArg2[i] = gl.gl.GetUniformLocation(program, names[i][8]);
        }
        if (gl.drawAttribPos < 0 || gl.drawAttribDiffuse < 0 ||
            gl.drawAttribSpecular < 0 || gl.drawAttribTex0 < 0 ||
            gl.drawAttribTex1 < 0 || u.wvp < 0 ||
            u.pretransformed < 0 || u.targetSize < 0 || u.tex0 < 0 ||
            u.tex1 < 0 || u.hasTex0 < 0 || u.hasTex1 < 0 ||
            u.stageCount < 0 || u.tfactor < 0 || u.alphaTest < 0 ||
            u.alphaFunc < 0 || u.alphaRef < 0)
        {
            if (error)
                *error = "draw shader is missing expected attributes/uniforms";
            return false;
        }
        for (int i = 0; i < 2; ++i)
        {
            if (u.coordSet[i] < 0 || u.colorOp[i] < 0 ||
                u.colorArg0[i] < 0 || u.colorArg1[i] < 0 ||
                u.colorArg2[i] < 0 || u.alphaOp[i] < 0 ||
                u.alphaArg0[i] < 0 || u.alphaArg1[i] < 0 ||
                u.alphaArg2[i] < 0)
            {
                if (error)
                    *error = "draw shader is missing stage uniforms";
                return false;
            }
        }
        gl.gl.GenBuffers(1, &gl.drawVbo);
        if (!gl.drawVbo)
        {
            if (error)
                *error = "glGenBuffers failed for draw VBO";
            return false;
        }
        gl.drawAttribsConfigured = false;
        gl.drawUniformsValid = false;
        return true;
    }

    void MultiplyMatrix(const float* a, const float* b, float* out)
    {
        float result[16];
        for (int i = 0; i < 4; ++i)
        {
            for (int j = 0; j < 4; ++j)
            {
                float sum = 0.0f;
                for (int k = 0; k < 4; ++k)
                    sum += a[i * 4 + k] * b[k * 4 + j];
                result[i * 4 + j] = sum;
            }
        }
        std::memcpy(out, result, sizeof(result));
    }

    uint32_t ToGlAddress(const uint32_t d3d)
    {
        if (d3d == 3u) // CLAMP
            return kGlClampToEdge;
        if (d3d == 2u) // MIRROR
            return kGlMirroredRepeat;
        return kGlRepeat;
    }

    uint32_t ToGlFilter(const uint32_t d3d)
    {
        return d3d == 1u ? kGlNearest : kGlLinear;
    }

    uint32_t ToGlBlend(const uint32_t d3d)
    {
        switch (d3d)
        {
        case 1: return kGlZero;
        case 2: return kGlOne;
        case 3: return kGlSrcColor;
        case 4: return kGlOneMinusSrcColor;
        case 5: return kGlSrcAlpha;
        case 6: return kGlOneMinusSrcAlpha;
        case 7: return kGlDstAlpha;
        case 8: return kGlOneMinusDstAlpha;
        case 9: return kGlDstColor;
        case 10: return kGlOneMinusDstColor;
        case 11: return kGlSrcAlphaSaturate;
        case 14: return kGlConstantColor;
        case 15: return kGlOneMinusConstantColor;
        default: return kGlOne;
        }
    }

    uint32_t ToGlBlendOp(const uint32_t d3d)
    {
        switch (d3d)
        {
        case 2: return kGlFuncSubtract;
        case 3: return kGlFuncReverseSubtract;
        case 4: return kGlMin;
        case 5: return kGlMax;
        case 1:
        default: return kGlFuncAdd;
        }
    }

    void BindGlFramebuffer(GlPresenter& gl, const uint32_t framebuffer)
    {
        if (gl.boundFramebuffer == framebuffer)
            return;
        gl.gl.BindFramebuffer(kGlFramebuffer, framebuffer);
        gl.boundFramebuffer = framebuffer;
    }

    void InvalidateGlRenderState(GlPresenter& gl)
    {
        gl.renderStateCache.valid = false;
    }

    void ActivateGlTexture(GlPresenter& gl, const uint32_t unit)
    {
        if (gl.activeTexture != unit)
        {
            gl.gl.ActiveTexture(unit);
            gl.activeTexture = unit;
        }
    }

    void BindGlTexture(GlPresenter& gl, const uint32_t unit,
                        const uint32_t texture)
    {
        const uint32_t index = unit == kGlTexture0 ? 0u : 1u;
        if (gl.boundTexture[index] == texture)
            return;
        ActivateGlTexture(gl, unit);
        gl.gl.BindTexture(kGlTexture2D, texture);
        gl.boundTexture[index] = texture;
    }

    void SetGlSamplerState(GlPresenter& gl, const uint32_t unit,
                            CompatGpuTexture* const texture,
                            const uint32_t addressU, const uint32_t addressV,
                            const uint32_t magFilter,
                            const uint32_t minFilter)
    {
        if (!texture)
            return;
        ActivateGlTexture(gl, unit);
        GlApi& g = gl.gl;
        const uint32_t wrapS = ToGlAddress(addressU);
        if (texture->glWrapS != wrapS)
        {
            g.TexParameteri(kGlTexture2D, kGlTextureWrapS,
                             static_cast<int32_t>(wrapS));
            texture->glWrapS = wrapS;
        }
        const uint32_t wrapT = ToGlAddress(addressV);
        if (texture->glWrapT != wrapT)
        {
            g.TexParameteri(kGlTexture2D, kGlTextureWrapT,
                             static_cast<int32_t>(wrapT));
            texture->glWrapT = wrapT;
        }
        const uint32_t mag = ToGlFilter(magFilter);
        if (texture->glMagFilter != mag)
        {
            g.TexParameteri(kGlTexture2D, kGlTextureMagFilter,
                             static_cast<int32_t>(mag));
            texture->glMagFilter = mag;
        }
        const uint32_t min = ToGlFilter(minFilter);
        if (texture->glMinFilter != min)
        {
            g.TexParameteri(kGlTexture2D, kGlTextureMinFilter,
                             static_cast<int32_t>(min));
            texture->glMinFilter = min;
        }
    }

    bool ConvertBgraToRgba(const uint8_t* bgra, uint32_t width,
                            uint32_t height, uint32_t pitch,
                            std::vector<uint8_t>& out)
    {
        if (!bgra || width == 0 || height == 0 ||
            pitch < static_cast<uint64_t>(width) * 4u)
            return false;
        out.resize(static_cast<size_t>(width) * height * 4u);
        for (uint32_t y = 0; y < height; ++y)
        {
            const uint8_t* const src =
                bgra + static_cast<size_t>(y) * pitch;
            uint8_t* const dst =
                out.data() + static_cast<size_t>(y) * width * 4u;
            for (uint32_t x = 0; x < width; ++x)
            {
                dst[x * 4 + 0] = src[x * 4 + 2];
                dst[x * 4 + 1] = src[x * 4 + 1];
                dst[x * 4 + 2] = src[x * 4 + 0];
                dst[x * 4 + 3] = src[x * 4 + 3];
            }
        }
        return true;
    }

    bool EnsureDrawTarget(GlPresenter& gl, CompatGpuTarget* target,
                           uint32_t width, uint32_t height,
                           std::string* error)
    {
        if (!target || width == 0 || height == 0)
        {
            if (error)
                *error = "invalid GPU target size";
            return false;
        }
        if (target->fbo && target->width == width && target->height == height)
            return true;
        if (target->fbo)
        {
            gl.gl.DeleteFramebuffers(1, &target->fbo);
            target->fbo = 0;
            gl.boundFramebuffer = 0xFFFFFFFFu;
        }
        if (target->depth)
        {
            gl.gl.DeleteRenderbuffers(1, &target->depth);
            target->depth = 0;
        }
        if (target->color.glTexture)
        {
            gl.gl.DeleteTextures(1, &target->color.glTexture);
            target->color.glTexture = 0;
        }
        target->color.glWrapS = 0xFFFFFFFFu;
        target->color.glWrapT = 0xFFFFFFFFu;
        target->color.glMagFilter = 0xFFFFFFFFu;
        target->color.glMinFilter = 0xFFFFFFFFu;
        gl.gl.GenTextures(1, &target->color.glTexture);
        if (!target->color.glTexture)
        {
            if (error)
                *error = "glGenTextures failed for GPU target";
            return false;
        }
        ActivateGlTexture(gl, kGlTexture0);
        gl.gl.BindTexture(kGlTexture2D, target->color.glTexture);
        gl.boundTexture[0] = target->color.glTexture;
        SetGlSamplerState(gl, kGlTexture0, &target->color, 3u, 3u, 1u, 1u);
        gl.gl.TexImage2D(kGlTexture2D, 0, static_cast<int32_t>(kGlRgba8),
                          static_cast<int32_t>(width),
                          static_cast<int32_t>(height), 0, kGlRgba,
                          kGlUnsignedByte, nullptr);
        gl.gl.GenFramebuffers(1, &target->fbo);
        if (!target->fbo)
        {
            if (error)
                *error = "glGenFramebuffers failed for GPU target";
            return false;
        }
        BindGlFramebuffer(gl, target->fbo);
        gl.gl.FramebufferTexture2D(kGlFramebuffer, kGlColorAttachment0,
                                    kGlTexture2D,
                                    target->color.glTexture, 0);
        gl.gl.GenRenderbuffers(1, &target->depth);
        if (!target->depth)
        {
            if (error)
                *error = "glGenRenderbuffers failed for GPU target";
            return false;
        }
        gl.gl.BindRenderbuffer(kGlRenderbuffer, target->depth);
        gl.gl.RenderbufferStorage(kGlRenderbuffer, kGlDepthComponent24,
                                   static_cast<int32_t>(width),
                                   static_cast<int32_t>(height));
        gl.gl.FramebufferRenderbuffer(kGlFramebuffer, kGlDepthAttachment,
                                       kGlRenderbuffer, target->depth);
        const uint32_t status = gl.gl.CheckFramebufferStatus(kGlFramebuffer);
        if (status != kGlFramebufferComplete)
        {
            if (error)
            {
                char text[96];
                std::snprintf(text, sizeof(text),
                              "GPU target framebuffer incomplete (0x%X)",
                              status);
                *error = text;
            }
            return false;
        }
        BindGlFramebuffer(gl, 0);
        target->width = width;
        target->height = height;
        target->color.width = width;
        target->color.height = height;
        target->color.uploaded = true;
        return true;
    }

    // ----- Fixed-function draw path public API ------------------------------
    bool EnsureDrawReady(GlPresenter& gl, std::string* error)
    {
        if (!gl.context)
        {
            if (error)
                *error = "no OpenGL context";
            return false;
        }
        SDL_GL_MakeCurrent(gl.window, gl.context);
        return InitGlDrawProgram(gl, error);
    }

    void DrawStateToGl(GlPresenter& gl, const CompatGpuDrawState* state,
                        const uint32_t targetHeight)
    {
        GlApi& g = gl.gl;
        GlPresenter::GlRenderStateCache& cache = gl.renderStateCache;
        const bool force = !cache.valid;

        // Depth test / write / range.
        if (state->zEnable)
        {
            if (force || !cache.depthTest)
            {
                g.Enable(kGlDepthTest);
                cache.depthTest = true;
            }
            const uint32_t zfunc =
                state->zFunc >= 1 && state->zFunc <= 8 ? state->zFunc : 4;
            const uint32_t depthFunc = 0x0200 + (zfunc - 1);
            if (force || cache.depthFunc != depthFunc)
            {
                g.DepthFunc(depthFunc);
                cache.depthFunc = depthFunc;
            }
            const uint8_t depthMask = state->zWrite ? 1 : 0;
            if (force || cache.depthMask != depthMask)
            {
                g.DepthMask(depthMask);
                cache.depthMask = depthMask;
            }
        }
        else
        {
            if (force || cache.depthTest)
            {
                g.Disable(kGlDepthTest);
                cache.depthTest = false;
            }
            if (force || cache.depthMask != 0)
            {
                g.DepthMask(0);
                cache.depthMask = 0;
            }
        }
        const double minZ = static_cast<double>(state->minZ);
        const double maxZ = static_cast<double>(state->maxZ);
        if (force || cache.minZ != minZ || cache.maxZ != maxZ)
        {
            g.DepthRange(minZ, maxZ);
            cache.minZ = minZ;
            cache.maxZ = maxZ;
        }

        // Color write mask: D3D bits are R=1, G=2, B=4, A=8.
        const uint32_t colorMask = state->colorWrite & 0x0Fu;
        if (force || cache.colorMask != colorMask)
        {
            g.ColorMask(colorMask & 1u, (colorMask >> 1) & 1u,
                         (colorMask >> 2) & 1u, (colorMask >> 3) & 1u);
            cache.colorMask = colorMask;
        }

        // Culling: the Y flip in the vertex shader maps D3D front faces
        // (clockwise in screen space) onto OpenGL front faces (CCW).
        if (state->cullMode == 1u) // D3DCULL_NONE
        {
            if (force || cache.cullEnabled)
            {
                g.Disable(kGlCullFace);
                cache.cullEnabled = false;
            }
        }
        else
        {
            if (force || !cache.cullEnabled)
            {
                g.Enable(kGlCullFace);
                cache.cullEnabled = true;
            }
            if (force || cache.frontFace != 0x0901u)
            {
                g.FrontFace(0x0901u); // GL_CCW
                cache.frontFace = 0x0901u;
            }
            const uint32_t cullFace =
                state->cullMode == 2u ? kGlFront : kGlBack;
            if (force || cache.cullFace != cullFace)
            {
                g.CullFace(cullFace);
                cache.cullFace = cullFace;
            }
        }

        // Alpha blending.
        if (state->alphaBlend)
        {
            if (force || !cache.blendEnabled)
            {
                g.Enable(kGlBlend);
                cache.blendEnabled = true;
            }
            if (force || !cache.blendColorSet)
            {
                g.BlendColor(1.0f, 1.0f, 1.0f, 1.0f);
                cache.blendColorSet = true;
            }
            if (state->separateAlphaBlend)
            {
                const uint32_t src = ToGlBlend(state->srcBlend);
                const uint32_t dst = ToGlBlend(state->destBlend);
                const uint32_t srcA = ToGlBlend(state->srcBlendAlpha);
                const uint32_t dstA = ToGlBlend(state->destBlendAlpha);
                if (force || cache.srcBlend != src || cache.dstBlend != dst ||
                    cache.srcBlendAlpha != srcA ||
                    cache.dstBlendAlpha != dstA)
                {
                    g.BlendFuncSeparate(src, dst, srcA, dstA);
                    cache.srcBlend = src;
                    cache.dstBlend = dst;
                    cache.srcBlendAlpha = srcA;
                    cache.dstBlendAlpha = dstA;
                }
                const uint32_t eq = ToGlBlendOp(state->blendOp);
                const uint32_t eqA = ToGlBlendOp(state->blendOpAlpha);
                if (force || cache.blendOp != eq || cache.blendOpAlpha != eqA)
                {
                    g.BlendEquationSeparate(eq, eqA);
                    cache.blendOp = eq;
                    cache.blendOpAlpha = eqA;
                }
            }
            else
            {
                const uint32_t src = ToGlBlend(state->srcBlend);
                const uint32_t dst = ToGlBlend(state->destBlend);
                if (force || cache.srcBlend != src || cache.dstBlend != dst)
                {
                    g.BlendFunc(src, dst);
                    cache.srcBlend = src;
                    cache.dstBlend = dst;
                }
                const uint32_t eq = ToGlBlendOp(state->blendOp);
                if (force || cache.blendOp != eq ||
                    cache.blendOpAlpha != eq)
                {
                    g.BlendEquation(eq);
                    cache.blendOp = eq;
                    cache.blendOpAlpha = eq;
                }
            }
        }
        else
        {
            if (force || cache.blendEnabled)
            {
                g.Disable(kGlBlend);
                cache.blendEnabled = false;
            }
        }

        if (state->scissor)
        {
            if (force || !cache.scissorEnabled)
            {
                g.Enable(kGlScissorTest);
                cache.scissorEnabled = true;
            }
            const int32_t x0 = state->scissorX0;
            const int32_t y0 = state->scissorY0;
            const int32_t x1 = state->scissorX1;
            const int32_t y1 = state->scissorY1;
            const int32_t w = x1 - x0;
            const int32_t h = y1 - y0;
            int32_t sx = 0;
            int32_t sy = 0;
            int32_t sw = 0;
            int32_t sh = 0;
            if (w > 0 && h > 0)
            {
                sx = x0;
                sy = static_cast<int32_t>(targetHeight) - y1;
                sw = w;
                sh = h;
            }
            if (force || cache.scissorX != sx || cache.scissorY != sy ||
                cache.scissorW != sw || cache.scissorH != sh)
            {
                g.Scissor(sx, sy, sw, sh);
                cache.scissorX = sx;
                cache.scissorY = sy;
                cache.scissorW = sw;
                cache.scissorH = sh;
            }
        }
        else
        {
            if (force || cache.scissorEnabled)
            {
                g.Disable(kGlScissorTest);
                cache.scissorEnabled = false;
            }
        }
        cache.valid = true;
    }

    // ----- Vulkan present backend -------------------------------------------
    // Minimal Vulkan 1.0 API subset.  The loader is opened with dlopen so the
    // build does not need Vulkan headers or a link-time libvulkan dependency.
    namespace vk
    {
        using VkBool32 = uint32_t;
        using VkFlags = uint32_t;
        using VkResult = int32_t;
        using VkPhysicalDevice = struct VkPhysicalDevice_T*;
        using VkDevice = struct VkDevice_T*;
        using VkQueue = struct VkQueue_T*;
        using VkCommandBuffer = struct VkCommandBuffer_T*;
        using VkSwapchainKHR = uint64_t;
        using VkSemaphore = uint64_t;
        using VkFence = uint64_t;
        using VkCommandPool = uint64_t;
        using VkBuffer = uint64_t;
        using VkDeviceMemory = uint64_t;
        using VkImage = uint64_t;
        using VkImageView = uint64_t;
        using VkSampler = uint64_t;
        using VkShaderModule = uint64_t;
        using VkDescriptorSetLayout = uint64_t;
        using VkPipelineLayout = uint64_t;
        using VkRenderPass = uint64_t;
        using VkFramebuffer = uint64_t;
        using VkDescriptorPool = uint64_t;
        using VkDescriptorSet = uint64_t;
        using VkPipeline = uint64_t;

        constexpr VkResult VK_SUCCESS = 0;
        constexpr VkResult VK_SUBOPTIMAL_KHR = 1000001003;
        constexpr VkResult VK_ERROR_OUT_OF_DATE_KHR = -1000001004;
        constexpr VkResult VK_ERROR_SURFACE_LOST_KHR = -1000000000;

        constexpr uint32_t VK_STRUCTURE_TYPE_APPLICATION_INFO = 0;
        constexpr uint32_t VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO = 1;
        constexpr uint32_t VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO = 2;
        constexpr uint32_t VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO = 3;
        constexpr uint32_t VK_STRUCTURE_TYPE_SUBMIT_INFO = 4;
        constexpr uint32_t VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO = 5;
        constexpr uint32_t VK_STRUCTURE_TYPE_FENCE_CREATE_INFO = 8;
        constexpr uint32_t VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO = 9;
        constexpr uint32_t VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO = 12;
        constexpr uint32_t VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO = 14;
        constexpr uint32_t VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO = 15;
        constexpr uint32_t VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO = 16;
        constexpr uint32_t VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO = 18;
        constexpr uint32_t VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO = 19;
        constexpr uint32_t VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO = 20;
        constexpr uint32_t VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO = 22;
        constexpr uint32_t VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO = 23;
        constexpr uint32_t VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO = 24;
        constexpr uint32_t VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO = 25;
        constexpr uint32_t VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO = 26;
        constexpr uint32_t VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO = 27;
        constexpr uint32_t VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO = 28;
        constexpr uint32_t VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO = 30;
        constexpr uint32_t VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO = 31;
        constexpr uint32_t VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO = 32;
        constexpr uint32_t VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO = 33;
        constexpr uint32_t VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO = 34;
        constexpr uint32_t VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET = 35;
        constexpr uint32_t VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO = 37;
        constexpr uint32_t VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO = 38;
        constexpr uint32_t VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO = 39;
        constexpr uint32_t VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO = 40;
        constexpr uint32_t VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO = 42;
        constexpr uint32_t VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO = 43;
        constexpr uint32_t VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER = 45;
        constexpr uint32_t VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR =
            1000001000;
        constexpr uint32_t VK_STRUCTURE_TYPE_PRESENT_INFO_KHR = 1000001001;
        constexpr uint32_t VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR =
            1000008000;
        struct VkAndroidSurfaceCreateInfoKHR
        {
            uint32_t sType;
            const void* pNext;
            uint32_t flags;
            void* window;
        };

        constexpr uint32_t VK_QUEUE_GRAPHICS_BIT = 0x00000001;
        constexpr uint32_t VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU = 1;
        constexpr uint32_t VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU = 2;
        constexpr uint32_t VK_FORMAT_R8G8B8A8_UNORM = 37;
        constexpr uint32_t VK_FORMAT_B8G8R8A8_UNORM = 44;
        constexpr uint32_t VK_FORMAT_R32G32_SFLOAT = 103;
        constexpr uint32_t VK_FORMAT_R32G32B32_SFLOAT = 106;
        constexpr uint32_t VK_FORMAT_R32G32B32A32_SFLOAT = 109;
        constexpr uint32_t VK_FORMAT_D32_SFLOAT = 126;
        constexpr uint32_t VK_IMAGE_USAGE_TRANSFER_SRC_BIT = 0x00000001;
        constexpr uint32_t VK_IMAGE_USAGE_TRANSFER_DST_BIT = 0x00000002;
        constexpr uint32_t VK_IMAGE_USAGE_SAMPLED_BIT = 0x00000004;
        constexpr uint32_t VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT = 0x00000010;
        constexpr uint32_t VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT = 0x00000020;
        constexpr uint32_t VK_BUFFER_USAGE_TRANSFER_SRC_BIT = 0x00000001;
        constexpr uint32_t VK_BUFFER_USAGE_TRANSFER_DST_BIT = 0x00000002;
        constexpr uint32_t VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT = 0x00000010;
        constexpr uint32_t VK_BUFFER_USAGE_VERTEX_BUFFER_BIT = 0x00000080;
        constexpr uint32_t VK_IMAGE_ASPECT_COLOR_BIT = 0x00000001;
        constexpr uint32_t VK_IMAGE_ASPECT_DEPTH_BIT = 0x00000002;
        constexpr uint32_t VK_IMAGE_LAYOUT_UNDEFINED = 0;
        constexpr uint32_t VK_IMAGE_LAYOUT_GENERAL = 1;
        constexpr uint32_t VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL = 2;
        constexpr uint32_t VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL = 3;
        constexpr uint32_t VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL = 5;
        constexpr uint32_t VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL = 6;
        constexpr uint32_t VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL = 7;
        constexpr uint32_t VK_IMAGE_LAYOUT_PRESENT_SRC_KHR = 1000001002;
        constexpr uint32_t VK_ACCESS_SHADER_READ_BIT = 0x00000020;
        constexpr uint32_t VK_ACCESS_COLOR_ATTACHMENT_READ_BIT = 0x00000080;
        constexpr uint32_t VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT = 0x00000100;
        constexpr uint32_t VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT = 0x00000010;
        constexpr uint32_t VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT = 0x00000200;
        constexpr uint32_t VK_ACCESS_TRANSFER_READ_BIT = 0x00000800;
        constexpr uint32_t VK_ACCESS_TRANSFER_WRITE_BIT = 0x00001000;
        constexpr uint32_t VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT = 0x00000001;
        constexpr uint32_t VK_PIPELINE_STAGE_VERTEX_INPUT_BIT = 0x00000004;
        constexpr uint32_t VK_PIPELINE_STAGE_VERTEX_SHADER_BIT = 0x00000008;
        constexpr uint32_t VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT = 0x00000080;
        constexpr uint32_t VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT = 0x00000100;
        constexpr uint32_t VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT = 0x00000200;
        constexpr uint32_t VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT = 0x00000400;
        constexpr uint32_t VK_PIPELINE_STAGE_TRANSFER_BIT = 0x00001000;
        constexpr uint32_t VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT = 0x00002000;
        constexpr uint32_t VK_PIPELINE_STAGE_ALL_COMMANDS_BIT = 0x00010000;
        constexpr uint32_t VK_SHARING_MODE_EXCLUSIVE = 0;
        constexpr uint32_t VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR = 0x00000001;
        constexpr uint32_t VK_PRESENT_MODE_IMMEDIATE_KHR = 0;
        constexpr uint32_t VK_PRESENT_MODE_MAILBOX_KHR = 1;
        constexpr uint32_t VK_PRESENT_MODE_FIFO_KHR = 2;
        constexpr uint32_t VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT = 2;
        constexpr uint32_t VK_COMMAND_BUFFER_LEVEL_PRIMARY = 0;
        constexpr uint32_t VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT = 1;
        constexpr uint32_t VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT = 0x00000001;
        constexpr uint32_t VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT = 0x00000002;
        constexpr uint32_t VK_MEMORY_PROPERTY_HOST_COHERENT_BIT = 0x00000004;
        constexpr uint32_t VK_FENCE_CREATE_SIGNALED_BIT = 0x00000001;

        constexpr uint32_t VK_IMAGE_TYPE_2D = 1;
        constexpr uint32_t VK_IMAGE_TILING_OPTIMAL = 0;
        constexpr uint32_t VK_IMAGE_VIEW_TYPE_2D = 1;
        constexpr uint32_t VK_SAMPLE_COUNT_1_BIT = 1;
        constexpr uint32_t VK_ATTACHMENT_LOAD_OP_LOAD = 0;
        constexpr uint32_t VK_ATTACHMENT_LOAD_OP_CLEAR = 1;
        constexpr uint32_t VK_ATTACHMENT_LOAD_OP_DONT_CARE = 2;
        constexpr uint32_t VK_ATTACHMENT_STORE_OP_STORE = 0;
        constexpr uint32_t VK_ATTACHMENT_STORE_OP_DONT_CARE = 1;
        constexpr uint32_t VK_PIPELINE_BIND_POINT_GRAPHICS = 0;
        constexpr uint32_t VK_SHADER_STAGE_VERTEX_BIT = 0x00000001;
        constexpr uint32_t VK_SHADER_STAGE_FRAGMENT_BIT = 0x00000010;
        constexpr uint32_t VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER = 1;
        constexpr uint32_t VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER = 6;
        constexpr uint32_t VK_DYNAMIC_STATE_VIEWPORT = 0;
        constexpr uint32_t VK_DYNAMIC_STATE_SCISSOR = 1;
        constexpr uint32_t VK_PRIMITIVE_TOPOLOGY_POINT_LIST = 0;
        constexpr uint32_t VK_PRIMITIVE_TOPOLOGY_LINE_LIST = 1;
        constexpr uint32_t VK_PRIMITIVE_TOPOLOGY_LINE_STRIP = 2;
        constexpr uint32_t VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST = 3;
        constexpr uint32_t VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP = 4;
        constexpr uint32_t VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN = 5;
        constexpr uint32_t VK_CULL_MODE_NONE = 0;
        constexpr uint32_t VK_CULL_MODE_FRONT_BIT = 0x00000001;
        constexpr uint32_t VK_CULL_MODE_BACK_BIT = 0x00000002;
        constexpr uint32_t VK_FRONT_FACE_COUNTER_CLOCKWISE = 0;
        constexpr uint32_t VK_FRONT_FACE_CLOCKWISE = 1;
        constexpr uint32_t VK_POLYGON_MODE_FILL = 0;
        constexpr uint32_t VK_COMPARE_OP_NEVER = 0;
        constexpr uint32_t VK_COMPARE_OP_LESS = 1;
        constexpr uint32_t VK_COMPARE_OP_EQUAL = 2;
        constexpr uint32_t VK_COMPARE_OP_LESS_OR_EQUAL = 3;
        constexpr uint32_t VK_COMPARE_OP_GREATER = 4;
        constexpr uint32_t VK_COMPARE_OP_NOT_EQUAL = 5;
        constexpr uint32_t VK_COMPARE_OP_GREATER_OR_EQUAL = 6;
        constexpr uint32_t VK_COMPARE_OP_ALWAYS = 7;
        constexpr uint32_t VK_BLEND_FACTOR_ZERO = 0;
        constexpr uint32_t VK_BLEND_FACTOR_ONE = 1;
        constexpr uint32_t VK_BLEND_FACTOR_SRC_COLOR = 2;
        constexpr uint32_t VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR = 3;
        constexpr uint32_t VK_BLEND_FACTOR_DST_COLOR = 4;
        constexpr uint32_t VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR = 5;
        constexpr uint32_t VK_BLEND_FACTOR_SRC_ALPHA = 6;
        constexpr uint32_t VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA = 7;
        constexpr uint32_t VK_BLEND_FACTOR_DST_ALPHA = 8;
        constexpr uint32_t VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA = 9;
        constexpr uint32_t VK_BLEND_FACTOR_CONSTANT_COLOR = 10;
        constexpr uint32_t VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR = 11;
        constexpr uint32_t VK_BLEND_FACTOR_SRC_ALPHA_SATURATE = 14;
        constexpr uint32_t VK_BLEND_OP_ADD = 0;
        constexpr uint32_t VK_BLEND_OP_SUBTRACT = 1;
        constexpr uint32_t VK_BLEND_OP_REVERSE_SUBTRACT = 2;
        constexpr uint32_t VK_BLEND_OP_MIN = 3;
        constexpr uint32_t VK_BLEND_OP_MAX = 4;
        constexpr uint32_t VK_COLOR_COMPONENT_R_BIT = 0x00000001;
        constexpr uint32_t VK_COLOR_COMPONENT_G_BIT = 0x00000002;
        constexpr uint32_t VK_COLOR_COMPONENT_B_BIT = 0x00000004;
        constexpr uint32_t VK_COLOR_COMPONENT_A_BIT = 0x00000008;
        constexpr uint32_t VK_FILTER_NEAREST = 0;
        constexpr uint32_t VK_FILTER_LINEAR = 1;
        constexpr uint32_t VK_SAMPLER_MIPMAP_MODE_NEAREST = 0;
        constexpr uint32_t VK_SAMPLER_ADDRESS_MODE_REPEAT = 0;
        constexpr uint32_t VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT = 1;
        constexpr uint32_t VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE = 2;
        constexpr uint32_t VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK = 0;
        constexpr uint32_t VK_COMPONENT_SWIZZLE_IDENTITY = 0;

        struct VkExtent2D
        {
            uint32_t width;
            uint32_t height;
        };
        struct VkExtent3D
        {
            uint32_t width;
            uint32_t height;
            uint32_t depth;
        };
        struct VkOffset2D
        {
            int32_t x;
            int32_t y;
        };
        struct VkOffset3D
        {
            int32_t x;
            int32_t y;
            int32_t z;
        };
        struct VkRect2D
        {
            VkOffset2D offset;
            VkExtent2D extent;
        };
        struct VkViewport
        {
            float x;
            float y;
            float width;
            float height;
            float minDepth;
            float maxDepth;
        };
        struct VkApplicationInfo
        {
            uint32_t sType;
            const void* pNext;
            const char* pApplicationName;
            uint32_t applicationVersion;
            const char* pEngineName;
            uint32_t engineVersion;
            uint32_t apiVersion;
        };
        struct VkInstanceCreateInfo
        {
            uint32_t sType;
            const void* pNext;
            uint32_t flags;
            const VkApplicationInfo* pApplicationInfo;
            uint32_t enabledLayerCount;
            const char* const* ppEnabledLayerNames;
            uint32_t enabledExtensionCount;
            const char* const* ppEnabledExtensionNames;
        };
        struct VkPhysicalDeviceProperties
        {
            uint32_t apiVersion;
            uint32_t driverVersion;
            uint32_t vendorID;
            uint32_t deviceID;
            uint32_t deviceType;
            char deviceName[256];
            uint8_t pipelineCacheUUID[16];
            uint8_t padding[2048 - (5 * 4 + 256 + 16)];
        };
        static_assert(sizeof(VkPhysicalDeviceProperties) == 2048,
                      "VkPhysicalDeviceProperties buffer size");
        struct VkQueueFamilyProperties
        {
            uint32_t queueFlags;
            uint32_t queueCount;
            uint32_t timestampValidBits;
            VkExtent3D minImageTransferGranularity;
        };
        static_assert(sizeof(VkQueueFamilyProperties) == 24,
                      "VkQueueFamilyProperties layout");
        struct VkSurfaceCapabilitiesKHR
        {
            uint32_t minImageCount;
            uint32_t maxImageCount;
            VkExtent2D currentExtent;
            VkExtent2D minImageExtent;
            VkExtent2D maxImageExtent;
            uint32_t maxImageArrayLayers;
            uint32_t supportedTransforms;
            uint32_t currentTransform;
            uint32_t supportedCompositeAlpha;
            uint32_t supportedUsageFlags;
        };
        struct VkSurfaceFormatKHR
        {
            uint32_t format;
            uint32_t colorSpace;
        };
        struct VkDeviceQueueCreateInfo
        {
            uint32_t sType;
            const void* pNext;
            uint32_t flags;
            uint32_t queueFamilyIndex;
            uint32_t queueCount;
            const float* pQueuePriorities;
        };
        struct VkDeviceCreateInfo
        {
            uint32_t sType;
            const void* pNext;
            uint32_t flags;
            uint32_t queueCreateInfoCount;
            const VkDeviceQueueCreateInfo* pQueueCreateInfos;
            uint32_t enabledLayerCount;
            const char* const* ppEnabledLayerNames;
            uint32_t enabledExtensionCount;
            const char* const* ppEnabledExtensionNames;
            const void* pEnabledFeatures;
        };
        struct VkSwapchainCreateInfoKHR
        {
            uint32_t sType;
            const void* pNext;
            uint32_t flags;
            VkSurfaceKHR surface;
            uint32_t minImageCount;
            uint32_t imageFormat;
            uint32_t imageColorSpace;
            VkExtent2D imageExtent;
            uint32_t imageArrayLayers;
            uint32_t imageUsage;
            uint32_t imageSharingMode;
            uint32_t queueFamilyIndexCount;
            const uint32_t* pQueueFamilyIndices;
            uint32_t preTransform;
            uint32_t compositeAlpha;
            uint32_t presentMode;
            VkBool32 clipped;
            VkSwapchainKHR oldSwapchain;
        };
        struct VkImageSubresourceRange
        {
            uint32_t aspectMask;
            uint32_t baseMipLevel;
            uint32_t levelCount;
            uint32_t baseArrayLayer;
            uint32_t layerCount;
        };
        struct VkImageMemoryBarrier
        {
            uint32_t sType;
            const void* pNext;
            uint32_t srcAccessMask;
            uint32_t dstAccessMask;
            uint32_t oldLayout;
            uint32_t newLayout;
            uint32_t srcQueueFamilyIndex;
            uint32_t dstQueueFamilyIndex;
            VkImage image;
            VkImageSubresourceRange subresourceRange;
        };
        struct VkImageSubresourceLayers
        {
            uint32_t aspectMask;
            uint32_t mipLevel;
            uint32_t baseArrayLayer;
            uint32_t layerCount;
        };
        struct VkBufferImageCopy
        {
            uint64_t bufferOffset;
            uint32_t bufferRowLength;
            uint32_t bufferImageHeight;
            VkImageSubresourceLayers imageSubresource;
            VkOffset3D imageOffset;
            VkExtent3D imageExtent;
        };
        struct VkBufferCreateInfo
        {
            uint32_t sType;
            const void* pNext;
            uint32_t flags;
            uint64_t size;
            uint32_t usage;
            uint32_t sharingMode;
            uint32_t queueFamilyIndexCount;
            const uint32_t* pQueueFamilyIndices;
        };
        struct VkMemoryRequirements
        {
            uint64_t size;
            uint64_t alignment;
            uint32_t memoryTypeBits;
        };
        struct VkMemoryAllocateInfo
        {
            uint32_t sType;
            const void* pNext;
            uint64_t allocationSize;
            uint32_t memoryTypeIndex;
        };
        struct VkMemoryType
        {
            uint32_t propertyFlags;
            uint32_t heapIndex;
        };
        struct VkMemoryHeap
        {
            uint64_t size;
            uint32_t flags;
        };
        struct VkPhysicalDeviceMemoryProperties
        {
            uint32_t memoryTypeCount;
            VkMemoryType memoryTypes[32];
            uint32_t memoryHeapCount;
            VkMemoryHeap memoryHeaps[16];
        };
        struct VkCommandPoolCreateInfo
        {
            uint32_t sType;
            const void* pNext;
            uint32_t flags;
            uint32_t queueFamilyIndex;
        };
        struct VkCommandBufferAllocateInfo
        {
            uint32_t sType;
            const void* pNext;
            VkCommandPool commandPool;
            uint32_t level;
            uint32_t commandBufferCount;
        };
        struct VkCommandBufferBeginInfo
        {
            uint32_t sType;
            const void* pNext;
            uint32_t flags;
            const void* pInheritanceInfo;
        };
        struct VkFenceCreateInfo
        {
            uint32_t sType;
            const void* pNext;
            uint32_t flags;
        };
        struct VkSemaphoreCreateInfo
        {
            uint32_t sType;
            const void* pNext;
            uint32_t flags;
        };
        struct VkSubmitInfo
        {
            uint32_t sType;
            const void* pNext;
            uint32_t waitSemaphoreCount;
            const VkSemaphore* pWaitSemaphores;
            const uint32_t* pWaitDstStageMask;
            uint32_t commandBufferCount;
            const VkCommandBuffer* pCommandBuffers;
            uint32_t signalSemaphoreCount;
            const VkSemaphore* pSignalSemaphores;
        };
        struct VkPresentInfoKHR
        {
            uint32_t sType;
            const void* pNext;
            uint32_t waitSemaphoreCount;
            const VkSemaphore* pWaitSemaphores;
            uint32_t swapchainCount;
            const VkSwapchainKHR* pSwapchains;
            const uint32_t* pImageIndices;
            VkResult* pResults;
        };
        struct VkComponentMapping
        {
            uint32_t r;
            uint32_t g;
            uint32_t b;
            uint32_t a;
        };
        struct VkImageCreateInfo
        {
            uint32_t sType;
            const void* pNext;
            uint32_t flags;
            uint32_t imageType;
            uint32_t format;
            VkExtent3D extent;
            uint32_t mipLevels;
            uint32_t arrayLayers;
            uint32_t samples;
            uint32_t tiling;
            uint32_t usage;
            uint32_t sharingMode;
            uint32_t queueFamilyIndexCount;
            const uint32_t* pQueueFamilyIndices;
            uint32_t initialLayout;
        };
        struct VkImageViewCreateInfo
        {
            uint32_t sType;
            const void* pNext;
            uint32_t flags;
            VkImage image;
            uint32_t viewType;
            uint32_t format;
            VkComponentMapping components;
            VkImageSubresourceRange subresourceRange;
        };
        struct VkSamplerCreateInfo
        {
            uint32_t sType;
            const void* pNext;
            uint32_t flags;
            uint32_t magFilter;
            uint32_t minFilter;
            uint32_t mipmapMode;
            uint32_t addressModeU;
            uint32_t addressModeV;
            uint32_t addressModeW;
            float mipLodBias;
            uint32_t anisotropyEnable;
            float maxAnisotropy;
            uint32_t compareEnable;
            uint32_t compareOp;
            float minLod;
            float maxLod;
            uint32_t borderColor;
            uint32_t unnormalizedCoordinates;
        };
        struct VkShaderModuleCreateInfo
        {
            uint32_t sType;
            const void* pNext;
            uint32_t flags;
            uint32_t codeSize;
            const uint32_t* pCode;
        };
        struct VkPipelineShaderStageCreateInfo
        {
            uint32_t sType;
            const void* pNext;
            uint32_t flags;
            uint32_t stage;
            VkShaderModule module;
            const char* pName;
            const void* pSpecializationInfo;
        };
        struct VkVertexInputBindingDescription
        {
            uint32_t binding;
            uint32_t stride;
            uint32_t inputRate;
        };
        struct VkVertexInputAttributeDescription
        {
            uint32_t location;
            uint32_t binding;
            uint32_t format;
            uint32_t offset;
        };
        struct VkPipelineVertexInputStateCreateInfo
        {
            uint32_t sType;
            const void* pNext;
            uint32_t flags;
            uint32_t vertexBindingDescriptionCount;
            const VkVertexInputBindingDescription* pVertexBindingDescriptions;
            uint32_t vertexAttributeDescriptionCount;
            const VkVertexInputAttributeDescription* pVertexAttributeDescriptions;
        };
        struct VkPipelineInputAssemblyStateCreateInfo
        {
            uint32_t sType;
            const void* pNext;
            uint32_t flags;
            uint32_t topology;
            uint32_t primitiveRestartEnable;
        };
        struct VkPipelineViewportStateCreateInfo
        {
            uint32_t sType;
            const void* pNext;
            uint32_t flags;
            uint32_t viewportCount;
            const VkViewport* pViewports;
            uint32_t scissorCount;
            const VkRect2D* pScissors;
        };
        struct VkPipelineRasterizationStateCreateInfo
        {
            uint32_t sType;
            const void* pNext;
            uint32_t flags;
            uint32_t depthClampEnable;
            uint32_t rasterizerDiscardEnable;
            uint32_t polygonMode;
            uint32_t cullMode;
            uint32_t frontFace;
            uint32_t depthBiasEnable;
            float depthBiasConstantFactor;
            float depthBiasClamp;
            float depthBiasSlopeFactor;
            float lineWidth;
        };
        struct VkPipelineMultisampleStateCreateInfo
        {
            uint32_t sType;
            const void* pNext;
            uint32_t flags;
            uint32_t rasterizationSamples;
            uint32_t sampleShadingEnable;
            float minSampleShading;
            const void* pSampleMask;
            uint32_t alphaToCoverageEnable;
            uint32_t alphaToOneEnable;
        };
        struct VkStencilOpState
        {
            uint32_t failOp;
            uint32_t passOp;
            uint32_t depthFailOp;
            uint32_t compareOp;
            uint32_t compareMask;
            uint32_t writeMask;
            uint32_t reference;
        };
        struct VkPipelineDepthStencilStateCreateInfo
        {
            uint32_t sType;
            const void* pNext;
            uint32_t flags;
            uint32_t depthTestEnable;
            uint32_t depthWriteEnable;
            uint32_t depthCompareOp;
            uint32_t depthBoundsTestEnable;
            uint32_t stencilTestEnable;
            VkStencilOpState front;
            VkStencilOpState back;
            float minDepthBounds;
            float maxDepthBounds;
        };
        struct VkPipelineColorBlendAttachmentState
        {
            uint32_t blendEnable;
            uint32_t srcColorBlendFactor;
            uint32_t dstColorBlendFactor;
            uint32_t colorBlendOp;
            uint32_t srcAlphaBlendFactor;
            uint32_t dstAlphaBlendFactor;
            uint32_t alphaBlendOp;
            uint32_t colorWriteMask;
        };
        struct VkPipelineColorBlendStateCreateInfo
        {
            uint32_t sType;
            const void* pNext;
            uint32_t flags;
            uint32_t logicOpEnable;
            uint32_t logicOp;
            uint32_t attachmentCount;
            const VkPipelineColorBlendAttachmentState* pAttachments;
            float blendConstants[4];
        };
        struct VkPipelineDynamicStateCreateInfo
        {
            uint32_t sType;
            const void* pNext;
            uint32_t flags;
            uint32_t dynamicStateCount;
            const uint32_t* pDynamicStates;
        };
        struct VkGraphicsPipelineCreateInfo
        {
            uint32_t sType;
            const void* pNext;
            uint32_t flags;
            uint32_t stageCount;
            const VkPipelineShaderStageCreateInfo* pStages;
            const VkPipelineVertexInputStateCreateInfo* pVertexInputState;
            const VkPipelineInputAssemblyStateCreateInfo* pInputAssemblyState;
            const void* pTessellationState;
            const VkPipelineViewportStateCreateInfo* pViewportState;
            const VkPipelineRasterizationStateCreateInfo* pRasterizationState;
            const VkPipelineMultisampleStateCreateInfo* pMultisampleState;
            const VkPipelineDepthStencilStateCreateInfo* pDepthStencilState;
            const VkPipelineColorBlendStateCreateInfo* pColorBlendState;
            const VkPipelineDynamicStateCreateInfo* pDynamicState;
            VkPipelineLayout layout;
            VkRenderPass renderPass;
            uint32_t subpass;
            VkPipeline basePipelineHandle;
            int32_t basePipelineIndex;
        };
        struct VkPipelineLayoutCreateInfo
        {
            uint32_t sType;
            const void* pNext;
            uint32_t flags;
            uint32_t setLayoutCount;
            const VkDescriptorSetLayout* pSetLayouts;
            uint32_t pushConstantRangeCount;
            const void* pPushConstantRanges;
        };
        struct VkDescriptorSetLayoutBinding
        {
            uint32_t binding;
            uint32_t descriptorType;
            uint32_t descriptorCount;
            uint32_t stageFlags;
            const VkSampler* pImmutableSamplers;
        };
        struct VkDescriptorSetLayoutCreateInfo
        {
            uint32_t sType;
            const void* pNext;
            uint32_t flags;
            uint32_t bindingCount;
            const VkDescriptorSetLayoutBinding* pBindings;
        };
        struct VkDescriptorPoolSize
        {
            uint32_t type;
            uint32_t descriptorCount;
        };
        struct VkDescriptorPoolCreateInfo
        {
            uint32_t sType;
            const void* pNext;
            uint32_t flags;
            uint32_t maxSets;
            uint32_t poolSizeCount;
            const VkDescriptorPoolSize* pPoolSizes;
        };
        struct VkDescriptorSetAllocateInfo
        {
            uint32_t sType;
            const void* pNext;
            VkDescriptorPool descriptorPool;
            uint32_t descriptorSetCount;
            const VkDescriptorSetLayout* pSetLayouts;
        };
        struct VkDescriptorImageInfo
        {
            VkSampler sampler;
            VkImageView imageView;
            uint32_t imageLayout;
        };
        struct VkDescriptorBufferInfo
        {
            VkBuffer buffer;
            uint64_t offset;
            uint64_t range;
        };
        struct VkWriteDescriptorSet
        {
            uint32_t sType;
            const void* pNext;
            VkDescriptorSet dstSet;
            uint32_t dstBinding;
            uint32_t dstArrayElement;
            uint32_t descriptorCount;
            uint32_t descriptorType;
            const VkDescriptorImageInfo* pImageInfo;
            const VkDescriptorBufferInfo* pBufferInfo;
            const void* pTexelBufferView;
        };
        struct VkAttachmentDescription
        {
            uint32_t flags;
            uint32_t format;
            uint32_t samples;
            uint32_t loadOp;
            uint32_t storeOp;
            uint32_t stencilLoadOp;
            uint32_t stencilStoreOp;
            uint32_t initialLayout;
            uint32_t finalLayout;
        };
        struct VkAttachmentReference
        {
            uint32_t attachment;
            uint32_t layout;
        };
        struct VkSubpassDescription
        {
            uint32_t flags;
            uint32_t pipelineBindPoint;
            uint32_t inputAttachmentCount;
            const void* pInputAttachments;
            uint32_t colorAttachmentCount;
            const VkAttachmentReference* pColorAttachments;
            const VkAttachmentReference* pResolveAttachments;
            const VkAttachmentReference* pDepthStencilAttachment;
            uint32_t preserveAttachmentCount;
            const uint32_t* pPreserveAttachments;
        };
        struct VkRenderPassCreateInfo
        {
            uint32_t sType;
            const void* pNext;
            uint32_t flags;
            uint32_t attachmentCount;
            const VkAttachmentDescription* pAttachments;
            uint32_t subpassCount;
            const VkSubpassDescription* pSubpasses;
            uint32_t dependencyCount;
            const void* pDependencies;
        };
        struct VkFramebufferCreateInfo
        {
            uint32_t sType;
            const void* pNext;
            uint32_t flags;
            VkRenderPass renderPass;
            uint32_t attachmentCount;
            const VkImageView* pAttachments;
            uint32_t width;
            uint32_t height;
            uint32_t layers;
        };
        union VkClearValue
        {
            struct
            {
                float r;
                float g;
                float b;
                float a;
            } color;
            struct
            {
                float depth;
                uint32_t stencil;
            } depthStencil;
        };
        struct VkRenderPassBeginInfo
        {
            uint32_t sType;
            const void* pNext;
            VkRenderPass renderPass;
            VkFramebuffer framebuffer;
            VkRect2D renderArea;
            uint32_t clearValueCount;
            const VkClearValue* pClearValues;
        };

        using PFN_vkGetInstanceProcAddr = void* (*)(VkInstance, const char*);
        using PFN_vkGetDeviceProcAddr = void* (*)(VkDevice, const char*);
        using PFN_vkCreateInstance = VkResult (*)(
            const VkInstanceCreateInfo*, const void*, VkInstance*);
        using PFN_vkDestroyInstance = void (*)(VkInstance, const void*);
        using PFN_vkEnumeratePhysicalDevices = VkResult (*)(
            VkInstance, uint32_t*, VkPhysicalDevice*);
        using PFN_vkGetPhysicalDeviceProperties = void (*)(
            VkPhysicalDevice, VkPhysicalDeviceProperties*);
        using PFN_vkGetPhysicalDeviceQueueFamilyProperties = void (*)(
            VkPhysicalDevice, uint32_t*, void*);
        using PFN_vkGetPhysicalDeviceSurfaceSupportKHR = VkResult (*)(
            VkPhysicalDevice, uint32_t, VkSurfaceKHR, VkBool32*);
        using PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR = VkResult (*)(
            VkPhysicalDevice, VkSurfaceKHR, VkSurfaceCapabilitiesKHR*);
        using PFN_vkGetPhysicalDeviceSurfaceFormatsKHR = VkResult (*)(
            VkPhysicalDevice, VkSurfaceKHR, uint32_t*, VkSurfaceFormatKHR*);
        using PFN_vkGetPhysicalDeviceSurfacePresentModesKHR = VkResult (*)(
            VkPhysicalDevice, VkSurfaceKHR, uint32_t*, uint32_t*);
        using PFN_vkGetPhysicalDeviceMemoryProperties = void (*)(
            VkPhysicalDevice, VkPhysicalDeviceMemoryProperties*);
        using PFN_vkCreateDevice = VkResult (*)(
            VkPhysicalDevice, const VkDeviceCreateInfo*, const void*,
            VkDevice*);
        using PFN_vkDestroyDevice = void (*)(VkDevice, const void*);
        using PFN_vkDestroySurfaceKHR = void (*)(VkInstance, VkSurfaceKHR,
                                                 const void*);
        using PFN_vkGetDeviceQueue = void (*)(VkDevice, uint32_t, uint32_t,
                                               VkQueue*);
        using PFN_vkCreateAndroidSurfaceKHR = VkResult (*)(
            VkInstance, const VkAndroidSurfaceCreateInfoKHR*, const void*,
            VkSurfaceKHR*);
        using PFN_vkCreateSwapchainKHR = VkResult (*)(
            VkDevice, const VkSwapchainCreateInfoKHR*, const void*,
            VkSwapchainKHR*);
        using PFN_vkDestroySwapchainKHR = void (*)(VkDevice, VkSwapchainKHR,
                                                    const void*);
        using PFN_vkGetSwapchainImagesKHR = VkResult (*)(
            VkDevice, VkSwapchainKHR, uint32_t*, VkImage*);
        using PFN_vkCreateBuffer = VkResult (*)(
            VkDevice, const VkBufferCreateInfo*, const void*, VkBuffer*);
        using PFN_vkDestroyBuffer = void (*)(VkDevice, VkBuffer, const void*);
        using PFN_vkGetBufferMemoryRequirements = void (*)(
            VkDevice, VkBuffer, VkMemoryRequirements*);
        using PFN_vkCreateImage = VkResult (*)(
            VkDevice, const VkImageCreateInfo*, const void*, VkImage*);
        using PFN_vkDestroyImage = void (*)(VkDevice, VkImage, const void*);
        using PFN_vkGetImageMemoryRequirements = void (*)(
            VkDevice, VkImage, VkMemoryRequirements*);
        using PFN_vkBindImageMemory = VkResult (*)(VkDevice, VkImage,
                                                    VkDeviceMemory, uint64_t);
        using PFN_vkCreateImageView = VkResult (*)(
            VkDevice, const VkImageViewCreateInfo*, const void*,
            VkImageView*);
        using PFN_vkDestroyImageView = void (*)(VkDevice, VkImageView,
                                                 const void*);
        using PFN_vkCreateSampler = VkResult (*)(
            VkDevice, const VkSamplerCreateInfo*, const void*, VkSampler*);
        using PFN_vkDestroySampler = void (*)(VkDevice, VkSampler,
                                               const void*);
        using PFN_vkCreateShaderModule = VkResult (*)(
            VkDevice, const VkShaderModuleCreateInfo*, const void*,
            VkShaderModule*);
        using PFN_vkDestroyShaderModule = void (*)(VkDevice, VkShaderModule,
                                                    const void*);
        using PFN_vkCreateDescriptorSetLayout = VkResult (*)(
            VkDevice, const VkDescriptorSetLayoutCreateInfo*, const void*,
            VkDescriptorSetLayout*);
        using PFN_vkDestroyDescriptorSetLayout = void (*)(
            VkDevice, VkDescriptorSetLayout, const void*);
        using PFN_vkCreatePipelineLayout = VkResult (*)(
            VkDevice, const VkPipelineLayoutCreateInfo*, const void*,
            VkPipelineLayout*);
        using PFN_vkDestroyPipelineLayout = void (*)(
            VkDevice, VkPipelineLayout, const void*);
        using PFN_vkCreateRenderPass = VkResult (*)(
            VkDevice, const VkRenderPassCreateInfo*, const void*,
            VkRenderPass*);
        using PFN_vkDestroyRenderPass = void (*)(VkDevice, VkRenderPass,
                                                  const void*);
        using PFN_vkCreateFramebuffer = VkResult (*)(
            VkDevice, const VkFramebufferCreateInfo*, const void*,
            VkFramebuffer*);
        using PFN_vkDestroyFramebuffer = void (*)(VkDevice, VkFramebuffer,
                                                   const void*);
        using PFN_vkCreateDescriptorPool = VkResult (*)(
            VkDevice, const VkDescriptorPoolCreateInfo*, const void*,
            VkDescriptorPool*);
        using PFN_vkDestroyDescriptorPool = void (*)(
            VkDevice, VkDescriptorPool, const void*);
        using PFN_vkResetDescriptorPool = VkResult (*)(
            VkDevice, VkDescriptorPool, uint32_t);
        using PFN_vkAllocateDescriptorSets = VkResult (*)(
            VkDevice, const VkDescriptorSetAllocateInfo*,
            VkDescriptorSet*);
        using PFN_vkUpdateDescriptorSets = void (*)(
            VkDevice, uint32_t, const VkWriteDescriptorSet*, uint32_t,
            const void*);
        using PFN_vkCreateGraphicsPipelines = VkResult (*)(
            VkDevice, uint64_t, uint32_t,
            const VkGraphicsPipelineCreateInfo*, const void*, VkPipeline*);
        using PFN_vkDestroyPipeline = void (*)(VkDevice, VkPipeline,
                                                const void*);
        using PFN_vkAllocateMemory = VkResult (*)(
            VkDevice, const VkMemoryAllocateInfo*, const void*,
            VkDeviceMemory*);
        using PFN_vkFreeMemory = void (*)(VkDevice, VkDeviceMemory,
                                           const void*);
        using PFN_vkBindBufferMemory = VkResult (*)(VkDevice, VkBuffer,
                                                     VkDeviceMemory, uint64_t);
        using PFN_vkMapMemory = VkResult (*)(VkDevice, VkDeviceMemory,
                                              uint64_t, uint64_t, uint32_t,
                                              void**);
        using PFN_vkUnmapMemory = void (*)(VkDevice, VkDeviceMemory);
        using PFN_vkCreateCommandPool = VkResult (*)(
            VkDevice, const VkCommandPoolCreateInfo*, const void*,
            VkCommandPool*);
        using PFN_vkDestroyCommandPool = void (*)(VkDevice, VkCommandPool,
                                                   const void*);
        using PFN_vkAllocateCommandBuffers = VkResult (*)(
            VkDevice, const VkCommandBufferAllocateInfo*, VkCommandBuffer*);
        using PFN_vkResetCommandBuffer = VkResult (*)(VkCommandBuffer,
                                                      uint32_t);
        using PFN_vkBeginCommandBuffer = VkResult (*)(
            VkCommandBuffer, const VkCommandBufferBeginInfo*);
        using PFN_vkEndCommandBuffer = VkResult (*)(VkCommandBuffer);
        using PFN_vkCreateSemaphore = VkResult (*)(
            VkDevice, const VkSemaphoreCreateInfo*, const void*,
            VkSemaphore*);
        using PFN_vkDestroySemaphore = void (*)(VkDevice, VkSemaphore,
                                                 const void*);
        using PFN_vkCreateFence = VkResult (*)(
            VkDevice, const VkFenceCreateInfo*, const void*, VkFence*);
        using PFN_vkDestroyFence = void (*)(VkDevice, VkFence, const void*);
        using PFN_vkResetFences = VkResult (*)(VkDevice, uint32_t,
                                                const VkFence*);
        using PFN_vkWaitForFences = VkResult (*)(VkDevice, uint32_t,
                                                  const VkFence*, VkBool32,
                                                  uint64_t);
        using PFN_vkQueueSubmit = VkResult (*)(VkQueue, uint32_t,
                                                const VkSubmitInfo*,
                                                VkFence);
        using PFN_vkQueueWaitIdle = VkResult (*)(VkQueue);
        using PFN_vkQueuePresentKHR = VkResult (*)(
            VkQueue, const VkPresentInfoKHR*);
        using PFN_vkAcquireNextImageKHR = VkResult (*)(
            VkDevice, VkSwapchainKHR, uint64_t, VkSemaphore, VkFence,
            uint32_t*);
        using PFN_vkCmdPipelineBarrier = void (*)(
            VkCommandBuffer, uint32_t, uint32_t, uint32_t, uint32_t,
            const void*, uint32_t, const void*, uint32_t,
            const VkImageMemoryBarrier*);
        using PFN_vkCmdCopyBufferToImage = void (*)(
            VkCommandBuffer, VkBuffer, VkImage, uint32_t, uint32_t,
            const VkBufferImageCopy*);
        using PFN_vkCmdCopyImageToBuffer = void (*)(
            VkCommandBuffer, VkImage, uint32_t, VkBuffer, uint32_t,
            const VkBufferImageCopy*);
        using PFN_vkCmdBindPipeline = void (*)(VkCommandBuffer, uint32_t,
                                                VkPipeline);
        using PFN_vkCmdBindDescriptorSets = void (*)(
            VkCommandBuffer, uint32_t, VkPipelineLayout, uint32_t,
            uint32_t, const VkDescriptorSet*, uint32_t, const uint32_t*);
        using PFN_vkCmdBindVertexBuffers = void (*)(
            VkCommandBuffer, uint32_t, uint32_t, const VkBuffer*,
            const uint64_t*);
        using PFN_vkCmdDraw = void (*)(VkCommandBuffer, uint32_t, uint32_t,
                                        uint32_t, uint32_t);
        using PFN_vkCmdSetViewport = void (*)(VkCommandBuffer, uint32_t,
                                               uint32_t, const VkViewport*);
        using PFN_vkCmdSetScissor = void (*)(VkCommandBuffer, uint32_t,
                                              uint32_t, const VkRect2D*);
        using PFN_vkCmdBeginRenderPass = void (*)(
            VkCommandBuffer, const VkRenderPassBeginInfo*, uint32_t);
        using PFN_vkCmdEndRenderPass = void (*)(VkCommandBuffer);
    } // namespace vk

    struct VulkanPresenter
    {
        SDL_Window* window = nullptr;
        void* library = nullptr;
        vk::PFN_vkGetInstanceProcAddr getInstanceProcAddr = nullptr;
        vk::PFN_vkGetDeviceProcAddr getDeviceProcAddr = nullptr;

        VkInstance instance = nullptr;
        VkSurfaceKHR surface = 0;
        // Android: the ANativeWindow behind the SDL window is destroyed when
        // the activity is backgrounded and a new one is created on resume.
        // The VkSurfaceKHR (and swapchain) then have to be recreated from
        // the new window while the VkDevice and all game textures stay
        // alive. surfaceNativeWindow records the window the current surface
        // was created from; surfaceDirty forces a recreation on the next
        // present.
        void* surfaceNativeWindow = nullptr;
        bool surfaceDirty = false;
        // Set when the last ensure/present failed only because the native
        // window was not available yet; the caller should skip the frame
        // instead of tearing the device down.
        bool surfaceTransient = false;
        vk::VkPhysicalDevice physicalDevice = nullptr;
        vk::VkDevice device = nullptr;
        vk::VkQueue queue = nullptr;
        uint32_t queueFamily = 0;

        vk::PFN_vkDestroyInstance destroyInstance = nullptr;
        vk::PFN_vkEnumeratePhysicalDevices enumeratePhysicalDevices = nullptr;
        vk::PFN_vkGetPhysicalDeviceProperties getPhysicalDeviceProperties =
            nullptr;
        vk::PFN_vkGetPhysicalDeviceQueueFamilyProperties
            getPhysicalDeviceQueueFamilyProperties = nullptr;
        vk::PFN_vkGetPhysicalDeviceSurfaceSupportKHR surfaceSupportKHR =
            nullptr;
        vk::PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR
            surfaceCapabilitiesKHR = nullptr;
        vk::PFN_vkGetPhysicalDeviceSurfaceFormatsKHR surfaceFormatsKHR =
            nullptr;
        vk::PFN_vkGetPhysicalDeviceSurfacePresentModesKHR
            surfacePresentModesKHR = nullptr;
        vk::PFN_vkGetPhysicalDeviceMemoryProperties
            getPhysicalDeviceMemoryProperties = nullptr;
        vk::PFN_vkCreateDevice createDevice = nullptr;
        vk::PFN_vkDestroyDevice destroyDevice = nullptr;
        vk::PFN_vkCreateAndroidSurfaceKHR createAndroidSurfaceKHR = nullptr;
        vk::PFN_vkDestroySurfaceKHR destroySurfaceKHR = nullptr;
        vk::PFN_vkGetDeviceQueue getDeviceQueue = nullptr;
        vk::PFN_vkCreateSwapchainKHR createSwapchainKHR = nullptr;
        vk::PFN_vkDestroySwapchainKHR destroySwapchainKHR = nullptr;
        vk::PFN_vkGetSwapchainImagesKHR getSwapchainImagesKHR = nullptr;
        vk::PFN_vkCreateBuffer createBuffer = nullptr;
        vk::PFN_vkDestroyBuffer destroyBuffer = nullptr;
        vk::PFN_vkGetBufferMemoryRequirements getBufferMemoryRequirements =
            nullptr;
        vk::PFN_vkAllocateMemory allocateMemory = nullptr;
        vk::PFN_vkFreeMemory freeMemory = nullptr;
        vk::PFN_vkBindBufferMemory bindBufferMemory = nullptr;
        vk::PFN_vkMapMemory mapMemory = nullptr;
        vk::PFN_vkUnmapMemory unmapMemory = nullptr;
        vk::PFN_vkCreateCommandPool createCommandPool = nullptr;
        vk::PFN_vkDestroyCommandPool destroyCommandPool = nullptr;
        vk::PFN_vkAllocateCommandBuffers allocateCommandBuffers = nullptr;
        vk::PFN_vkResetCommandBuffer resetCommandBuffer = nullptr;
        vk::PFN_vkBeginCommandBuffer beginCommandBuffer = nullptr;
        vk::PFN_vkEndCommandBuffer endCommandBuffer = nullptr;
        vk::PFN_vkCreateSemaphore createSemaphore = nullptr;
        vk::PFN_vkDestroySemaphore destroySemaphore = nullptr;
        vk::PFN_vkCreateFence createFence = nullptr;
        vk::PFN_vkDestroyFence destroyFence = nullptr;
        vk::PFN_vkResetFences resetFences = nullptr;
        vk::PFN_vkWaitForFences waitForFences = nullptr;
        vk::PFN_vkQueueSubmit queueSubmit = nullptr;
        vk::PFN_vkQueueWaitIdle queueWaitIdle = nullptr;
        vk::PFN_vkQueuePresentKHR queuePresentKHR = nullptr;
        vk::PFN_vkAcquireNextImageKHR acquireNextImageKHR = nullptr;
        vk::PFN_vkCmdPipelineBarrier cmdPipelineBarrier = nullptr;
        vk::PFN_vkCmdCopyBufferToImage cmdCopyBufferToImage = nullptr;

        vk::PFN_vkCreateImage createImage = nullptr;
        vk::PFN_vkDestroyImage destroyImage = nullptr;
        vk::PFN_vkGetImageMemoryRequirements getImageMemoryRequirements =
            nullptr;
        vk::PFN_vkBindImageMemory bindImageMemory = nullptr;
        vk::PFN_vkCreateImageView createImageView = nullptr;
        vk::PFN_vkDestroyImageView destroyImageView = nullptr;
        vk::PFN_vkCreateSampler createSampler = nullptr;
        vk::PFN_vkDestroySampler destroySampler = nullptr;
        vk::PFN_vkCreateShaderModule createShaderModule = nullptr;
        vk::PFN_vkDestroyShaderModule destroyShaderModule = nullptr;
        vk::PFN_vkCreateDescriptorSetLayout createDescriptorSetLayout =
            nullptr;
        vk::PFN_vkDestroyDescriptorSetLayout destroyDescriptorSetLayout =
            nullptr;
        vk::PFN_vkCreatePipelineLayout createPipelineLayout = nullptr;
        vk::PFN_vkDestroyPipelineLayout destroyPipelineLayout = nullptr;
        vk::PFN_vkCreateRenderPass createRenderPass = nullptr;
        vk::PFN_vkDestroyRenderPass destroyRenderPass = nullptr;
        vk::PFN_vkCreateFramebuffer createFramebuffer = nullptr;
        vk::PFN_vkDestroyFramebuffer destroyFramebuffer = nullptr;
        vk::PFN_vkCreateDescriptorPool createDescriptorPool = nullptr;
        vk::PFN_vkDestroyDescriptorPool destroyDescriptorPool = nullptr;
        vk::PFN_vkResetDescriptorPool resetDescriptorPool = nullptr;
        vk::PFN_vkAllocateDescriptorSets allocateDescriptorSets = nullptr;
        vk::PFN_vkUpdateDescriptorSets updateDescriptorSets = nullptr;
        vk::PFN_vkCreateGraphicsPipelines createGraphicsPipelines = nullptr;
        vk::PFN_vkDestroyPipeline destroyPipeline = nullptr;
        vk::PFN_vkCmdCopyImageToBuffer cmdCopyImageToBuffer = nullptr;
        vk::PFN_vkCmdBindPipeline cmdBindPipeline = nullptr;
        vk::PFN_vkCmdBindDescriptorSets cmdBindDescriptorSets = nullptr;
        vk::PFN_vkCmdBindVertexBuffers cmdBindVertexBuffers = nullptr;
        vk::PFN_vkCmdDraw cmdDraw = nullptr;
        vk::PFN_vkCmdSetViewport cmdSetViewport = nullptr;
        vk::PFN_vkCmdSetScissor cmdSetScissor = nullptr;
        vk::PFN_vkCmdBeginRenderPass cmdBeginRenderPass = nullptr;
        vk::PFN_vkCmdEndRenderPass cmdEndRenderPass = nullptr;

        vk::VkCommandPool commandPool = 0;
        vk::VkCommandBuffer commandBuffer = nullptr;
        vk::VkSwapchainKHR swapchain = 0;
        std::vector<vk::VkImage> swapchainImages;
        uint32_t swapchainFormat = 0;
        uint32_t swapchainWidth = 0;
        uint32_t swapchainHeight = 0;

        vk::VkBuffer stagingBuffer = 0;
        vk::VkDeviceMemory stagingMemory = 0;
        void* stagingMapped = nullptr;
        uint64_t stagingSize = 0;

        vk::VkSemaphore imageAvailable = 0;
        vk::VkSemaphore renderFinished = 0;
        std::vector<vk::VkSemaphore> renderFinishedSemaphores;
        uint32_t requestedWidth = 0;
        uint32_t requestedHeight = 0;
        bool recreatePending = false;
        std::string description;

        // GPU fixed-function draw resources (device lifetime).
        vk::VkShaderModule drawVertexModule = 0;
        vk::VkShaderModule drawFragmentModule = 0;
        vk::VkShaderModule presentVertexModule = 0;
        vk::VkShaderModule presentFragmentModule = 0;
        vk::VkDescriptorSetLayout drawSetLayout = 0;
        vk::VkPipelineLayout drawPipelineLayout = 0;
        vk::VkRenderPass targetDrawPass = 0;
        vk::VkRenderPass targetClearColorPass = 0;
        vk::VkRenderPass targetClearDepthPass = 0;
        vk::VkRenderPass targetClearBothPass = 0;
        vk::VkDescriptorSetLayout presentSetLayout = 0;
        vk::VkPipelineLayout presentPipelineLayout = 0;
        vk::VkDescriptorPool presentPool = 0;
        vk::VkDescriptorSet presentTargetSet = 0;
        vk::VkDescriptorSet presentOverlaySet = 0;
        vk::VkPipeline presentPipeline = 0;
        vk::VkPipeline presentOverlayPipeline = 0;
        vk::VkRenderPass swapchainRenderPass = 0;
        std::vector<vk::VkImageView> swapchainViews;
        std::vector<vk::VkFramebuffer> swapchainFramebuffers;
        bool swapchainSupportsColorAttachment = false;

        vk::VkBuffer uploadBuffer = 0;
        vk::VkDeviceMemory uploadMemory = 0;
        void* uploadMapped = nullptr;
        uint64_t uploadBufferSize = 0;
        vk::VkBuffer readbackBuffer = 0;
        vk::VkDeviceMemory readbackMemory = 0;
        void* readbackMapped = nullptr;
        uint64_t readbackBufferSize = 0;
        vk::VkBuffer presentVbo = 0;
        vk::VkDeviceMemory presentVboMemory = 0;
        void* presentVboMapped = nullptr;

        static constexpr uint32_t kBatchSlotCount = 2;
        struct VulkanBatchSlot
        {
            vk::VkCommandBuffer commandBuffer = nullptr;
            vk::VkDescriptorPool drawPool = 0;
            vk::VkBuffer vertexBuffer = 0;
            vk::VkDeviceMemory vertexMemory = 0;
            void* vertexMapped = nullptr;
            uint64_t vertexBufferSize = 0;
            vk::VkBuffer uniformBuffer = 0;
            vk::VkDeviceMemory uniformMemory = 0;
            void* uniformMapped = nullptr;
            uint64_t uniformBufferSize = 0;
            vk::VkSemaphore imageAvailable = 0;
            vk::VkSemaphore frameDone = 0;
            vk::VkFence fence = 0;
            bool busy = false;
            // Descriptor sets allocated in bulk because each individual
            // vkAllocateDescriptorSets call is a synchronous round trip to
            // the goldfish Vulkan host encoder on the Android emulator.
            std::vector<vk::VkDescriptorSet> cachedSets;
            uint32_t nextCachedSet = 0;
        };
        VulkanBatchSlot batchSlots[kBatchSlotCount];
        uint32_t batchSlotIndex = 0;
        uint32_t nextBatchSlot = 0;
        bool batchFrameOpen = false;
        int32_t lastSubmittedSlot = -1;

        bool batchRecording = false;
        bool batchRenderPassOpen = false;
        CompatGpuTarget* batchRenderTarget = nullptr;
        uint64_t batchVertexOffset = 0;
        uint64_t batchUniformOffset = 0;
        uint32_t batchDrawCount = 0;

        vk::VkImage dummyImage = 0;
        vk::VkDeviceMemory dummyMemory = 0;
        vk::VkImageView dummyView = 0;
        vk::VkImage overlayImage = 0;
        vk::VkDeviceMemory overlayMemory = 0;
        vk::VkImageView overlayView = 0;
        uint32_t overlayWidth = 0;
        uint32_t overlayHeight = 0;
        uint32_t overlayLayout = 0;

        struct SamplerEntry
        {
            uint32_t key;
            vk::VkSampler sampler;
        };
        std::vector<SamplerEntry> samplers;
        std::map<std::array<uint32_t, 13>, vk::VkPipeline> drawPipelines;
    };

    template <typename Fn>
    bool ResolveInstance(vk::PFN_vkGetInstanceProcAddr getProc,
                          VkInstance instance, const char* name, Fn& out)
    {
        return LoadAddress(getProc(instance, name), out);
    }

    template <typename Fn>
    bool ResolveDevice(vk::PFN_vkGetDeviceProcAddr getProc,
                        vk::VkDevice device, const char* name, Fn& out)
    {
        return LoadAddress(getProc(device, name), out);
    }

    bool SetVulkanError(std::string* error, const std::string& message)
    {
        if (error)
            *error = message;
        return false;
    }

    void DestroyVulkanSwapchainGpu(VulkanPresenter& v);

    uint32_t FindVulkanMemoryType(const VulkanPresenter& v,
                                    const uint32_t typeBits,
                                    const uint32_t requiredFlags)
    {
        vk::VkPhysicalDeviceMemoryProperties props{};
        v.getPhysicalDeviceMemoryProperties(v.physicalDevice, &props);
        for (uint32_t i = 0; i < props.memoryTypeCount; ++i)
        {
            if ((typeBits & (1u << i)) &&
                (props.memoryTypes[i].propertyFlags & requiredFlags) ==
                    requiredFlags)
                return i;
        }
        return 0xFFFFFFFFu;
    }

    bool CreateVkBuffer(VulkanPresenter& v, const uint64_t requestedSize,
                         const uint32_t usage, const uint32_t requiredFlags,
                         vk::VkBuffer* outBuffer,
                         vk::VkDeviceMemory* outMemory, void** outMapped,
                         std::string* error)
    {
        const uint64_t size = requestedSize ? requestedSize : 1;
        vk::VkBufferCreateInfo bufferInfo{};
        bufferInfo.sType = vk::VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bufferInfo.size = size;
        bufferInfo.usage = usage;
        bufferInfo.sharingMode = vk::VK_SHARING_MODE_EXCLUSIVE;
        vk::VkBuffer buffer = 0;
        vk::VkResult result =
            v.createBuffer(v.device, &bufferInfo, nullptr, &buffer);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkCreateBuffer failed (" +
                                              std::to_string(result) + ")");

        vk::VkMemoryRequirements requirements{};
        v.getBufferMemoryRequirements(v.device, buffer, &requirements);
        uint32_t memoryType =
            FindVulkanMemoryType(v, requirements.memoryTypeBits,
                                   requiredFlags);
        if (memoryType == 0xFFFFFFFFu)
            memoryType = FindVulkanMemoryType(
                v, requirements.memoryTypeBits,
                vk::VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
        if (memoryType == 0xFFFFFFFFu)
        {
            v.destroyBuffer(v.device, buffer, nullptr);
            return SetVulkanError(error,
                                   "no suitable Vulkan memory type for buffer");
        }

        vk::VkMemoryAllocateInfo allocate{};
        allocate.sType = vk::VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        allocate.allocationSize = requirements.size;
        allocate.memoryTypeIndex = memoryType;
        vk::VkDeviceMemory memory = 0;
        result = v.allocateMemory(v.device, &allocate, nullptr, &memory);
        if (result != vk::VK_SUCCESS)
        {
            v.destroyBuffer(v.device, buffer, nullptr);
            return SetVulkanError(error, "vkAllocateMemory failed (" +
                                              std::to_string(result) + ")");
        }
        result = v.bindBufferMemory(v.device, buffer, memory, 0);
        if (result != vk::VK_SUCCESS)
        {
            v.freeMemory(v.device, memory, nullptr);
            v.destroyBuffer(v.device, buffer, nullptr);
            return SetVulkanError(error, "vkBindBufferMemory failed (" +
                                              std::to_string(result) + ")");
        }
        if (outMapped)
        {
            result = v.mapMemory(v.device, memory, 0, requirements.size, 0,
                                  outMapped);
            if (result != vk::VK_SUCCESS)
            {
                v.freeMemory(v.device, memory, nullptr);
                v.destroyBuffer(v.device, buffer, nullptr);
                return SetVulkanError(error, "vkMapMemory failed (" +
                                                  std::to_string(result) +
                                                  ")");
            }
        }
        *outBuffer = buffer;
        *outMemory = memory;
        return true;
    }

    void DestroyVkBuffer(VulkanPresenter& v, vk::VkBuffer* buffer,
                          vk::VkDeviceMemory* memory, void** mapped)
    {
        if (v.device)
        {
            if (mapped && *mapped && memory && *memory)
                v.unmapMemory(v.device, *memory);
            if (buffer && *buffer)
                v.destroyBuffer(v.device, *buffer, nullptr);
            if (memory && *memory)
                v.freeMemory(v.device, *memory, nullptr);
        }
        if (buffer)
            *buffer = 0;
        if (memory)
            *memory = 0;
        if (mapped)
            *mapped = nullptr;
    }

    bool WaitForBatchSlotIdle(VulkanPresenter& v, const uint32_t index,
                               std::string* error)
    {
        if (index >= VulkanPresenter::kBatchSlotCount)
            return true;
        VulkanPresenter::VulkanBatchSlot& slot = v.batchSlots[index];
        if (!slot.busy)
            return true;
        vk::VkResult result = v.waitForFences(
            v.device, 1, &slot.fence, 1, 0xFFFFFFFFFFFFFFFFull);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkWaitForFences failed (" +
                                              std::to_string(result) + ")");
        result = v.resetFences(v.device, 1, &slot.fence);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkResetFences failed (" +
                                              std::to_string(result) + ")");
        slot.busy = false;
        return true;
    }

    bool WaitForAllBatchSlotsIdle(VulkanPresenter& v, std::string* error)
    {
        for (uint32_t i = 0; i < VulkanPresenter::kBatchSlotCount; ++i)
            if (!WaitForBatchSlotIdle(v, i, error))
                return false;
        return true;
    }

    bool CreateVkImage(VulkanPresenter& v, const uint32_t width,
                        const uint32_t height, const uint32_t format,
                        const uint32_t usage, vk::VkImage* outImage,
                        vk::VkDeviceMemory* outMemory,
                        vk::VkImageView* outView, std::string* error)
    {
        if (width == 0 || height == 0)
            return SetVulkanError(error, "invalid Vulkan image size");
        vk::VkImageCreateInfo imageInfo{};
        imageInfo.sType = vk::VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        imageInfo.imageType = vk::VK_IMAGE_TYPE_2D;
        imageInfo.format = format;
        imageInfo.extent = { width, height, 1 };
        imageInfo.mipLevels = 1;
        imageInfo.arrayLayers = 1;
        imageInfo.samples = vk::VK_SAMPLE_COUNT_1_BIT;
        imageInfo.tiling = vk::VK_IMAGE_TILING_OPTIMAL;
        imageInfo.usage = usage;
        imageInfo.sharingMode = vk::VK_SHARING_MODE_EXCLUSIVE;
        imageInfo.initialLayout = vk::VK_IMAGE_LAYOUT_UNDEFINED;
        vk::VkImage image = 0;
        vk::VkResult result =
            v.createImage(v.device, &imageInfo, nullptr, &image);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkCreateImage failed (" +
                                              std::to_string(result) + ")");

        vk::VkMemoryRequirements requirements{};
        v.getImageMemoryRequirements(v.device, image, &requirements);
        uint32_t memoryType = FindVulkanMemoryType(
            v, requirements.memoryTypeBits,
            vk::VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (memoryType == 0xFFFFFFFFu)
            memoryType = FindVulkanMemoryType(v, requirements.memoryTypeBits,
                                               0);
        if (memoryType == 0xFFFFFFFFu)
        {
            v.destroyImage(v.device, image, nullptr);
            return SetVulkanError(error,
                                   "no suitable Vulkan memory type for image");
        }
        vk::VkMemoryAllocateInfo allocate{};
        allocate.sType = vk::VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        allocate.allocationSize = requirements.size;
        allocate.memoryTypeIndex = memoryType;
        vk::VkDeviceMemory memory = 0;
        result = v.allocateMemory(v.device, &allocate, nullptr, &memory);
        if (result != vk::VK_SUCCESS)
        {
            v.destroyImage(v.device, image, nullptr);
            return SetVulkanError(error, "vkAllocateMemory failed (" +
                                              std::to_string(result) + ")");
        }
        result = v.bindImageMemory(v.device, image, memory, 0);
        if (result != vk::VK_SUCCESS)
        {
            v.freeMemory(v.device, memory, nullptr);
            v.destroyImage(v.device, image, nullptr);
            return SetVulkanError(error, "vkBindImageMemory failed (" +
                                              std::to_string(result) + ")");
        }

        vk::VkImageViewCreateInfo viewInfo{};
        viewInfo.sType = vk::VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        viewInfo.image = image;
        viewInfo.viewType = vk::VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = format;
        viewInfo.components = { vk::VK_COMPONENT_SWIZZLE_IDENTITY,
                                 vk::VK_COMPONENT_SWIZZLE_IDENTITY,
                                 vk::VK_COMPONENT_SWIZZLE_IDENTITY,
                                 vk::VK_COMPONENT_SWIZZLE_IDENTITY };
        viewInfo.subresourceRange.aspectMask =
            format == vk::VK_FORMAT_D32_SFLOAT
                ? vk::VK_IMAGE_ASPECT_DEPTH_BIT
                : vk::VK_IMAGE_ASPECT_COLOR_BIT;
        viewInfo.subresourceRange.levelCount = 1;
        viewInfo.subresourceRange.layerCount = 1;
        vk::VkImageView view = 0;
        result =
            v.createImageView(v.device, &viewInfo, nullptr, &view);
        if (result != vk::VK_SUCCESS)
        {
            v.freeMemory(v.device, memory, nullptr);
            v.destroyImage(v.device, image, nullptr);
            return SetVulkanError(error, "vkCreateImageView failed (" +
                                              std::to_string(result) + ")");
        }
        *outImage = image;
        *outMemory = memory;
        *outView = view;
        return true;
    }

    void DestroyVkImage(VulkanPresenter& v, vk::VkImage* image,
                         vk::VkDeviceMemory* memory, vk::VkImageView* view)
    {
        if (v.device)
        {
            if (view && *view)
                v.destroyImageView(v.device, *view, nullptr);
            if (image && *image)
                v.destroyImage(v.device, *image, nullptr);
            if (memory && *memory)
                v.freeMemory(v.device, *memory, nullptr);
        }
        if (image)
            *image = 0;
        if (memory)
            *memory = 0;
        if (view)
            *view = 0;
    }

    void CmdEnsureImageLayout(VulkanPresenter& v, vk::VkCommandBuffer cb,
                               const vk::VkImage image, uint32_t* layout,
                               const uint32_t newLayout,
                               const uint32_t aspectMask)
    {
        if (!cb || !image)
            return;
        const uint32_t oldLayout =
            layout ? *layout : vk::VK_IMAGE_LAYOUT_UNDEFINED;
        vk::VkImageMemoryBarrier barrier{};
        barrier.sType = vk::VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.srcAccessMask =
            oldLayout == vk::VK_IMAGE_LAYOUT_UNDEFINED
                ? 0u
                : (vk::VK_ACCESS_SHADER_READ_BIT |
                   vk::VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                   vk::VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                   vk::VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                   vk::VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                   vk::VK_ACCESS_TRANSFER_READ_BIT |
                   vk::VK_ACCESS_TRANSFER_WRITE_BIT);
        uint32_t dstStage = vk::VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        uint32_t dstAccess = 0;
        switch (newLayout)
        {
        case vk::VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
            dstStage = vk::VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
            dstAccess = vk::VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                         vk::VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            break;
        case vk::VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
            dstStage = vk::VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
            dstAccess = vk::VK_ACCESS_SHADER_READ_BIT;
            break;
        case vk::VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
            dstStage = vk::VK_PIPELINE_STAGE_TRANSFER_BIT;
            dstAccess = vk::VK_ACCESS_TRANSFER_WRITE_BIT;
            break;
        case vk::VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
            dstStage = vk::VK_PIPELINE_STAGE_TRANSFER_BIT;
            dstAccess = vk::VK_ACCESS_TRANSFER_READ_BIT;
            break;
        case vk::VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:
            dstStage = vk::VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                        vk::VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
            dstAccess = vk::VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                         vk::VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
            break;
        default:
            break;
        }
        barrier.dstAccessMask = dstAccess;
        barrier.oldLayout = oldLayout;
        barrier.newLayout = newLayout;
        barrier.srcQueueFamilyIndex = 0xFFFFFFFFu;
        barrier.dstQueueFamilyIndex = 0xFFFFFFFFu;
        barrier.image = image;
        barrier.subresourceRange.aspectMask = aspectMask;
        barrier.subresourceRange.levelCount = 1;
        barrier.subresourceRange.layerCount = 1;
        v.cmdPipelineBarrier(
            cb,
            oldLayout == vk::VK_IMAGE_LAYOUT_UNDEFINED
                ? vk::VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT
                : vk::VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            dstStage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        if (layout)
            *layout = newLayout;
    }
    void DestroyVulkanSwapchain(VulkanPresenter& v)
    {
        if (v.device && v.queue)
            v.queueWaitIdle(v.queue);
        if (v.device)
        {
            DestroyVulkanSwapchainGpu(v);
            for (const vk::VkSemaphore semaphore :
                 v.renderFinishedSemaphores)
            {
                if (semaphore && v.destroySemaphore)
                    v.destroySemaphore(v.device, semaphore, nullptr);
            }
            if (v.stagingBuffer && v.destroyBuffer)
            {
                if (v.stagingMapped && v.stagingMemory)
                    v.unmapMemory(v.device, v.stagingMemory);
                v.stagingMapped = nullptr;
                v.destroyBuffer(v.device, v.stagingBuffer, nullptr);
            }
            if (v.stagingMemory && v.freeMemory)
                v.freeMemory(v.device, v.stagingMemory, nullptr);
            if (v.swapchain && v.destroySwapchainKHR)
                v.destroySwapchainKHR(v.device, v.swapchain, nullptr);
        }
        v.stagingBuffer = 0;
        v.stagingMemory = 0;
        v.stagingMapped = nullptr;
        v.stagingSize = 0;
        v.renderFinishedSemaphores.clear();
        v.swapchain = 0;
        v.swapchainImages.clear();
        v.swapchainWidth = 0;
        v.swapchainHeight = 0;
        v.swapchainSupportsColorAttachment = false;
        v.recreatePending = false;
    }

    bool CreateVulkanSwapchain(VulkanPresenter& v, uint32_t width,
                                uint32_t height, std::string* error);

    // Set by CompatHardwarePresenterNotifyWindowRestored() (called from the
    // SDL event pump on SDL_WINDOWEVENT_RESTORED / app foreground) so the
    // next present rebuilds the Vulkan surface even if the new ANativeWindow
    // happens to reuse the same address as the destroyed one.
    bool g_VulkanSurfaceRecreateRequested = false;

    // Android: the ANativeWindow backing the SDL window is destroyed while
    // the activity is in the background and recreated on resume.  The
    // VkSurfaceKHR is bound to that window, so once the window changes the
    // surface (and its swapchain) must be rebuilt; the VkDevice and every
    // GPU texture/target allocated from it stay valid.  On other platforms
    // this is a no-op.
    bool VulkanAndroidSurfaceChanged(VulkanPresenter& v)
    {
#ifdef __ANDROID__
        if (g_VulkanSurfaceRecreateRequested)
            return true;
        if (!v.window)
            return false;
        SDL_SysWMinfo wmInfo;
        SDL_VERSION(&wmInfo.version);
        if (!SDL_GetWindowWMInfo(v.window, &wmInfo) ||
            wmInfo.subsystem != SDL_SYSWM_ANDROID)
            return false;
        return wmInfo.info.android.window != v.surfaceNativeWindow;
#else
        (void)v;
        return false;
#endif
    }

    bool RecreateVulkanSurface(VulkanPresenter& v, std::string* error)
    {
#ifdef __ANDROID__
        if (!v.window || !v.instance || !v.createAndroidSurfaceKHR ||
            !v.destroySurfaceKHR)
            return SetVulkanError(
                error, "cannot recreate the Android Vulkan surface");
        SDL_SysWMinfo wmInfo;
        SDL_VERSION(&wmInfo.version);
        if (!SDL_GetWindowWMInfo(v.window, &wmInfo) ||
            wmInfo.subsystem != SDL_SYSWM_ANDROID ||
            !wmInfo.info.android.window)
        {
            // No surface exists between surfaceDestroyed() and
            // surfaceCreated(); the frame is simply skipped.
            v.surfaceTransient = true;
            return SetVulkanError(
                error, "Android native window is not available yet");
        }
        if (v.queue)
            v.queueWaitIdle(v.queue);
        DestroyVulkanSwapchain(v);
        const VkInstance instance = v.instance;
        const VkSurfaceKHR oldSurface = v.surface;
        v.surface = 0;
        if (oldSurface)
            v.destroySurfaceKHR(instance, oldSurface, nullptr);
        vk::VkAndroidSurfaceCreateInfoKHR createInfo{};
        createInfo.sType =
            vk::VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
        createInfo.window = wmInfo.info.android.window;
        const vk::VkResult result = v.createAndroidSurfaceKHR(
            v.instance, &createInfo, nullptr, &v.surface);
        if (result != vk::VK_SUCCESS)
        {
            v.surface = 0;
            v.surfaceDirty = true;
            // The old window is gone and the new one was not ready for a
            // surface yet: skip frames and retry on the next present.
            v.surfaceTransient = true;
            return SetVulkanError(
                error, "vkCreateAndroidSurfaceKHR failed (" +
                           std::to_string(result) + ")");
        }
        v.surfaceNativeWindow = wmInfo.info.android.window;
        v.surfaceDirty = false;
        std::fprintf(stderr,
                     "render: vulkan surface recreated for new Android window "
                     "%p\n",
                     wmInfo.info.android.window);
        std::fflush(stderr);
        return true;
#else
        (void)v;
        (void)error;
        return false;
#endif
    }

    // Called when acquire/present reports OUT_OF_DATE, SUBOPTIMAL or
    // SURFACE_LOST: rebuild the surface (only when the Android window changed
    // or the surface was actually lost) and then the swapchain, without
    // touching the VkDevice.
    bool RecoverVulkanSurface(VulkanPresenter& v, const uint32_t width,
                               const uint32_t height,
                               const bool forceRecreateSurface,
                               std::string* error)
    {
        if (forceRecreateSurface || v.surfaceDirty ||
            VulkanAndroidSurfaceChanged(v))
        {
            if (!RecreateVulkanSurface(v, error))
                return false;
        }
        DestroyVulkanSwapchain(v);
        if (!CreateVulkanSwapchain(v, width, height, error))
        {
            // Keep the device alive; the new window may not accept a
            // swapchain until it has been fully (re)created.
            v.surfaceTransient = true;
            return false;
        }
        return true;
    }

    bool CreateVulkanSwapchain(VulkanPresenter& v, uint32_t width,
                                uint32_t height, std::string* error)
    {
        vk::VkSurfaceCapabilitiesKHR caps{};
        vk::VkResult result = v.surfaceCapabilitiesKHR(v.physicalDevice,
                                                        v.surface, &caps);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(
                error, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR failed (" +
                           std::to_string(result) + ")");
        if ((caps.supportedUsageFlags & vk::VK_IMAGE_USAGE_TRANSFER_DST_BIT) ==
            0)
            return SetVulkanError(
                error,
                "swapchain surface does not support TRANSFER_DST images");

        uint32_t formatCount = 0;
        v.surfaceFormatsKHR(v.physicalDevice, v.surface, &formatCount,
                             nullptr);
        if (!formatCount)
            return SetVulkanError(error, "surface reports no formats");
        std::vector<vk::VkSurfaceFormatKHR> formats(formatCount);
        v.surfaceFormatsKHR(v.physicalDevice, v.surface, &formatCount,
                             formats.data());

        uint32_t chosenFormat = 0;
        uint32_t chosenColorSpace = 0;
        bool found = false;
        for (const vk::VkSurfaceFormatKHR& f : formats)
        {
            if (f.format == vk::VK_FORMAT_B8G8R8A8_UNORM &&
                f.colorSpace == 0)
            {
                chosenFormat = f.format;
                chosenColorSpace = f.colorSpace;
                found = true;
                break;
            }
        }
        if (!found)
        {
            for (const vk::VkSurfaceFormatKHR& f : formats)
            {
                if (f.format == vk::VK_FORMAT_R8G8B8A8_UNORM &&
                    f.colorSpace == 0)
                {
                    chosenFormat = f.format;
                    chosenColorSpace = f.colorSpace;
                    found = true;
                    break;
                }
            }
        }
        if (!found)
            return SetVulkanError(
                error,
                "surface has neither B8G8R8A8_UNORM nor R8G8B8A8_UNORM format");

        v.swapchainSupportsColorAttachment =
            (caps.supportedUsageFlags &
             vk::VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) != 0;

        vk::VkExtent2D extent{};
        if (caps.currentExtent.width != 0xFFFFFFFFu)
        {
            extent = caps.currentExtent;
        }
        else
        {
            extent.width = std::max(caps.minImageExtent.width,
                                     std::min(caps.maxImageExtent.width,
                                              width));
            extent.height = std::max(caps.minImageExtent.height,
                                       std::min(caps.maxImageExtent.height,
                                                height));
        }
        if (extent.width == 0 || extent.height == 0)
            return SetVulkanError(error, "surface extent is zero");

        uint32_t presentModeCount = 0;
        v.surfacePresentModesKHR(v.physicalDevice, v.surface,
                                   &presentModeCount, nullptr);
        std::vector<uint32_t> presentModes(presentModeCount);
        if (presentModeCount)
            v.surfacePresentModesKHR(v.physicalDevice, v.surface,
                                       &presentModeCount, presentModes.data());
        uint32_t presentMode = vk::VK_PRESENT_MODE_FIFO_KHR;
        bool foundPreferred = false;
        for (const uint32_t preferred :
             { vk::VK_PRESENT_MODE_MAILBOX_KHR,
               vk::VK_PRESENT_MODE_IMMEDIATE_KHR,
               vk::VK_PRESENT_MODE_FIFO_KHR })
        {
            for (const uint32_t mode : presentModes)
            {
                if (mode == preferred)
                {
                    presentMode = mode;
                    foundPreferred = true;
                    break;
                }
            }
            if (foundPreferred)
                break;
        }
        if (!foundPreferred && presentModeCount)
            presentMode = presentModes[0];

        uint32_t compositeAlpha = vk::VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        if ((caps.supportedCompositeAlpha &
             vk::VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) == 0)
        {
            for (uint32_t bit = 1; bit && bit <= 0x10; bit <<= 1)
            {
                if (caps.supportedCompositeAlpha & bit)
                {
                    compositeAlpha = bit;
                    break;
                }
            }
        }

        vk::VkSwapchainCreateInfoKHR create{};
        create.sType = vk::VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
        create.surface = v.surface;
        create.minImageCount =
            caps.minImageCount ? caps.minImageCount : 2;
        if (caps.maxImageCount && create.minImageCount > caps.maxImageCount)
            create.minImageCount = caps.maxImageCount;
        create.imageFormat = chosenFormat;
        create.imageColorSpace = chosenColorSpace;
        create.imageExtent = extent;
        create.imageArrayLayers = 1;
        create.imageUsage = vk::VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        if (v.swapchainSupportsColorAttachment)
            create.imageUsage |= vk::VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        create.imageSharingMode = vk::VK_SHARING_MODE_EXCLUSIVE;
        create.preTransform = caps.currentTransform;
        create.compositeAlpha = compositeAlpha;
        create.presentMode = presentMode;
        create.clipped = 1;
        create.oldSwapchain = 0;

        vk::VkSwapchainKHR newSwapchain = 0;
        result = v.createSwapchainKHR(v.device, &create, nullptr,
                                       &newSwapchain);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error,
                                   "vkCreateSwapchainKHR failed (" +
                                       std::to_string(result) + ")");
        if (v.swapchain && v.destroySwapchainKHR)
            v.destroySwapchainKHR(v.device, v.swapchain, nullptr);
        v.swapchain = newSwapchain;
        v.swapchainFormat = chosenFormat;
        v.swapchainWidth = extent.width;
        v.swapchainHeight = extent.height;

        uint32_t imageCount = 0;
        v.getSwapchainImagesKHR(v.device, v.swapchain, &imageCount, nullptr);
        if (!imageCount)
            return SetVulkanError(error, "swapchain reports no images");
        v.swapchainImages.resize(imageCount);
        v.getSwapchainImagesKHR(v.device, v.swapchain, &imageCount,
                                  v.swapchainImages.data());
        v.swapchainImages.resize(imageCount);
        v.renderFinishedSemaphores.assign(imageCount, 0);
        for (uint32_t i = 0; i < imageCount; ++i)
        {
            vk::VkSemaphoreCreateInfo semaphoreInfo{};
            semaphoreInfo.sType =
                vk::VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
            result = v.createSemaphore(v.device, &semaphoreInfo, nullptr,
                                        &v.renderFinishedSemaphores[i]);
            if (result != vk::VK_SUCCESS)
                return SetVulkanError(error, "vkCreateSemaphore failed (" +
                                                  std::to_string(result) +
                                                  ")");
        }

        // Staging buffer with host-visible coherent memory.
        vk::VkBufferCreateInfo bufferInfo{};
        bufferInfo.sType = vk::VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bufferInfo.size =
            static_cast<uint64_t>(v.swapchainWidth) * v.swapchainHeight * 4;
        bufferInfo.usage = vk::VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        bufferInfo.sharingMode = vk::VK_SHARING_MODE_EXCLUSIVE;
        result = v.createBuffer(v.device, &bufferInfo, nullptr,
                                 &v.stagingBuffer);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkCreateBuffer failed (" +
                                              std::to_string(result) + ")");
        vk::VkMemoryRequirements requirements{};
        v.getBufferMemoryRequirements(v.device, v.stagingBuffer,
                                       &requirements);
        vk::VkPhysicalDeviceMemoryProperties memoryProperties{};
        v.getPhysicalDeviceMemoryProperties(v.physicalDevice,
                                             &memoryProperties);
        uint32_t memoryTypeIndex = 0xFFFFFFFFu;
        const uint32_t wanted = vk::VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                 vk::VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        for (uint32_t i = 0; i < memoryProperties.memoryTypeCount; ++i)
        {
            if ((requirements.memoryTypeBits & (1u << i)) &&
                (memoryProperties.memoryTypes[i].propertyFlags & wanted) ==
                    wanted)
            {
                memoryTypeIndex = i;
                break;
            }
        }
        if (memoryTypeIndex == 0xFFFFFFFFu)
            return SetVulkanError(
                error, "no host-visible coherent Vulkan memory type");
        vk::VkMemoryAllocateInfo allocate{};
        allocate.sType = vk::VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        allocate.allocationSize = requirements.size;
        allocate.memoryTypeIndex = memoryTypeIndex;
        result = v.allocateMemory(v.device, &allocate, nullptr,
                                   &v.stagingMemory);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkAllocateMemory failed (" +
                                              std::to_string(result) + ")");
        result = v.bindBufferMemory(v.device, v.stagingBuffer,
                                     v.stagingMemory, 0);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkBindBufferMemory failed (" +
                                              std::to_string(result) + ")");
        result = v.mapMemory(v.device, v.stagingMemory, 0, requirements.size,
                              0, &v.stagingMapped);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkMapMemory failed (" +
                                              std::to_string(result) + ")");
        v.stagingSize = requirements.size;
        std::fprintf(stderr,
                     "render: vulkan swapchain %ux%u format=%u images=%u "
                     "presentMode=%u\n",
                     v.swapchainWidth, v.swapchainHeight, v.swapchainFormat,
                     imageCount, presentMode);
        std::fflush(stderr);
        return true;
    }

    bool InitVulkanDevice(VulkanPresenter& v, std::string* error)
    {
#ifdef __ANDROID__
        // Android's NDK Vulkan loader is always libvulkan.so; older Android
        // releases may not ship the libvulkan.so.1 compatibility symlink.
        v.library = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
        if (!v.library)
            v.library = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
#else
        v.library = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
        if (!v.library)
            v.library = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
#endif
        if (!v.library)
            return SetVulkanError(error,
                                   "could not load libvulkan.so.1 or libvulkan.so");

        if (!LoadAddress(dlsym(v.library, "vkGetInstanceProcAddr"),
                          v.getInstanceProcAddr))
            return SetVulkanError(error,
                                   "missing vkGetInstanceProcAddr");

        vk::VkApplicationInfo app{};
        app.sType = vk::VK_STRUCTURE_TYPE_APPLICATION_INFO;
        app.pApplicationName = "TOD Compat";
        app.applicationVersion = 1;
        app.pEngineName = "TOD Compat";
        app.engineVersion = 1;
        app.apiVersion = (1u << 22); // Vulkan 1.0

        unsigned int extensionCount = 0;
        if (!SDL_Vulkan_GetInstanceExtensions(v.window, &extensionCount,
                                               nullptr))
            return SetVulkanError(
                error, std::string("SDL_Vulkan_GetInstanceExtensions failed: ") +
                           SDL_GetError());
        std::vector<const char*> extensions(extensionCount);
        if (!SDL_Vulkan_GetInstanceExtensions(v.window, &extensionCount,
                                               extensions.data()))
            return SetVulkanError(
                error, std::string("SDL_Vulkan_GetInstanceExtensions failed: ") +
                           SDL_GetError());

        vk::VkInstanceCreateInfo createInfo{};
        createInfo.sType = vk::VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        createInfo.pApplicationInfo = &app;
        createInfo.enabledExtensionCount = extensionCount;
        createInfo.ppEnabledExtensionNames =
            extensionCount ? extensions.data() : nullptr;

        vk::PFN_vkCreateInstance createInstance = nullptr;
        if (!LoadAddress(v.getInstanceProcAddr(nullptr, "vkCreateInstance"),
                          createInstance))
            return SetVulkanError(error, "missing vkCreateInstance");
        vk::VkResult result = createInstance(&createInfo, nullptr,
                                              &v.instance);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkCreateInstance failed (" +
                                              std::to_string(result) + ")");
        if (!SDL_Vulkan_CreateSurface(v.window, v.instance, &v.surface))
            return SetVulkanError(
                error, std::string("SDL_Vulkan_CreateSurface failed: ") +
                           SDL_GetError());
        v.surfaceNativeWindow = nullptr;
        v.surfaceDirty = false;
#ifdef __ANDROID__
        {
            SDL_SysWMinfo wmInfo;
            SDL_VERSION(&wmInfo.version);
            if (SDL_GetWindowWMInfo(v.window, &wmInfo) &&
                wmInfo.subsystem == SDL_SYSWM_ANDROID)
                v.surfaceNativeWindow = wmInfo.info.android.window;
        }
#endif

        bool ok = true;
        ok = ok && ResolveInstance(v.getInstanceProcAddr, v.instance,
                                    "vkDestroyInstance",
                                    v.destroyInstance);
        ok = ok && ResolveInstance(v.getInstanceProcAddr, v.instance,
                                    "vkEnumeratePhysicalDevices",
                                    v.enumeratePhysicalDevices);
        ok = ok && ResolveInstance(v.getInstanceProcAddr, v.instance,
                                    "vkGetPhysicalDeviceProperties",
                                    v.getPhysicalDeviceProperties);
        ok = ok && ResolveInstance(
                       v.getInstanceProcAddr, v.instance,
                       "vkGetPhysicalDeviceQueueFamilyProperties",
                       v.getPhysicalDeviceQueueFamilyProperties);
        ok = ok && ResolveInstance(v.getInstanceProcAddr, v.instance,
                                    "vkGetPhysicalDeviceSurfaceSupportKHR",
                                    v.surfaceSupportKHR);
        ok = ok && ResolveInstance(
                       v.getInstanceProcAddr, v.instance,
                       "vkGetPhysicalDeviceSurfaceCapabilitiesKHR",
                       v.surfaceCapabilitiesKHR);
        ok = ok && ResolveInstance(
                       v.getInstanceProcAddr, v.instance,
                       "vkGetPhysicalDeviceSurfaceFormatsKHR",
                       v.surfaceFormatsKHR);
        ok = ok && ResolveInstance(
                       v.getInstanceProcAddr, v.instance,
                       "vkGetPhysicalDeviceSurfacePresentModesKHR",
                       v.surfacePresentModesKHR);
        ok = ok && ResolveInstance(
                       v.getInstanceProcAddr, v.instance,
                       "vkGetPhysicalDeviceMemoryProperties",
                       v.getPhysicalDeviceMemoryProperties);
        ok = ok && ResolveInstance(v.getInstanceProcAddr, v.instance,
                                    "vkCreateDevice", v.createDevice);
#ifdef __ANDROID__
        // Optional: only needed to rebuild the surface when the ANativeWindow
        // changes (activity going to the background and back).
        ResolveInstance(v.getInstanceProcAddr, v.instance,
                        "vkCreateAndroidSurfaceKHR",
                        v.createAndroidSurfaceKHR);
#endif
        ok = ok && ResolveInstance(v.getInstanceProcAddr, v.instance,
                                    "vkDestroySurfaceKHR",
                                    v.destroySurfaceKHR);
        ok = ok && ResolveInstance(v.getInstanceProcAddr, v.instance,
                                    "vkGetDeviceProcAddr",
                                    v.getDeviceProcAddr);
        if (!ok)
            return SetVulkanError(error,
                                   "failed to resolve Vulkan instance functions");

        uint32_t deviceCount = 0;
        v.enumeratePhysicalDevices(v.instance, &deviceCount, nullptr);
        if (!deviceCount)
            return SetVulkanError(error, "no Vulkan physical devices");
        std::vector<vk::VkPhysicalDevice> devices(deviceCount);
        v.enumeratePhysicalDevices(v.instance, &deviceCount, devices.data());

        vk::VkPhysicalDevice chosen = nullptr;
        uint32_t chosenFamily = 0;
        int chosenScore = -1;
        for (const vk::VkPhysicalDevice device : devices)
        {
            vk::VkPhysicalDeviceProperties props{};
            v.getPhysicalDeviceProperties(device, &props);
            uint32_t familyCount = 0;
            v.getPhysicalDeviceQueueFamilyProperties(device, &familyCount,
                                                      nullptr);
            std::vector<vk::VkQueueFamilyProperties> families(familyCount);
            v.getPhysicalDeviceQueueFamilyProperties(
                device, &familyCount,
                families.empty() ? nullptr : families.data());
            uint32_t selectedFamily = 0xFFFFFFFFu;
            for (uint32_t i = 0; i < familyCount; ++i)
            {
                if ((families[i].queueFlags & vk::VK_QUEUE_GRAPHICS_BIT) == 0)
                    continue;
                vk::VkBool32 supported = 0;
                if (v.surfaceSupportKHR(device, i, v.surface, &supported) ==
                        vk::VK_SUCCESS &&
                    supported)
                {
                    selectedFamily = i;
                    break;
                }
            }
            if (selectedFamily == 0xFFFFFFFFu)
            {
                std::fprintf(stderr,
                             "render: vulkan device \"%s\" skipped (no "
                             "graphics+present queue)\n",
                             props.deviceName);
                continue;
            }
            vk::VkSurfaceCapabilitiesKHR caps{};
            if (v.surfaceCapabilitiesKHR(device, v.surface, &caps) !=
                    vk::VK_SUCCESS ||
                (caps.supportedUsageFlags &
                 vk::VK_IMAGE_USAGE_TRANSFER_DST_BIT) == 0)
            {
                std::fprintf(stderr,
                             "render: vulkan device \"%s\" skipped (no "
                             "transferable surface)\n",
                             props.deviceName);
                continue;
            }
            int score = 0;
            switch (props.deviceType)
            {
            case vk::VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:
                score = 40;
                break;
            case vk::VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU:
                score = 30;
                break;
            default:
                score = 10;
                break;
            }
            std::fprintf(stderr,
                         "render: vulkan candidate \"%s\" type=%u score=%d\n",
                         props.deviceName, props.deviceType, score);
            if (score > chosenScore)
            {
                chosen = device;
                chosenFamily = selectedFamily;
                chosenScore = score;
            }
        }
        if (!chosen)
            return SetVulkanError(error,
                                   "no usable Vulkan physical device");
        v.physicalDevice = chosen;
        v.queueFamily = chosenFamily;

        vk::VkPhysicalDeviceProperties props{};
        v.getPhysicalDeviceProperties(chosen, &props);
        char text[512];
        std::snprintf(text, sizeof(text), "Vulkan %s (%s)",
                      props.deviceName,
                      props.deviceType ==
                              vk::VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU
                          ? "discrete GPU"
                          : props.deviceType ==
                                    vk::VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU
                                ? "integrated GPU"
                                : "other");
        v.description = text;

        const float priority = 1.0f;
        vk::VkDeviceQueueCreateInfo queueInfo{};
        queueInfo.sType = vk::VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        queueInfo.queueFamilyIndex = chosenFamily;
        queueInfo.queueCount = 1;
        queueInfo.pQueuePriorities = &priority;
        const char* deviceExtensions[] = { "VK_KHR_swapchain" };
        vk::VkDeviceCreateInfo deviceInfo{};
        deviceInfo.sType = vk::VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        deviceInfo.queueCreateInfoCount = 1;
        deviceInfo.pQueueCreateInfos = &queueInfo;
        deviceInfo.enabledExtensionCount = 1;
        deviceInfo.ppEnabledExtensionNames = deviceExtensions;
        result = v.createDevice(chosen, &deviceInfo, nullptr, &v.device);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkCreateDevice failed (" +
                                              std::to_string(result) + ")");

        ok = true;
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkDestroyDevice", v.destroyDevice);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkGetDeviceQueue", v.getDeviceQueue);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkCreateSwapchainKHR",
                                  v.createSwapchainKHR);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkDestroySwapchainKHR",
                                  v.destroySwapchainKHR);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkGetSwapchainImagesKHR",
                                  v.getSwapchainImagesKHR);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkCreateBuffer", v.createBuffer);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkDestroyBuffer", v.destroyBuffer);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkGetBufferMemoryRequirements",
                                  v.getBufferMemoryRequirements);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkAllocateMemory", v.allocateMemory);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkFreeMemory", v.freeMemory);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkBindBufferMemory", v.bindBufferMemory);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkMapMemory", v.mapMemory);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkUnmapMemory", v.unmapMemory);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkCreateCommandPool", v.createCommandPool);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkDestroyCommandPool",
                                  v.destroyCommandPool);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkAllocateCommandBuffers",
                                  v.allocateCommandBuffers);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkResetCommandBuffer",
                                  v.resetCommandBuffer);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkBeginCommandBuffer",
                                  v.beginCommandBuffer);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkEndCommandBuffer", v.endCommandBuffer);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkCreateSemaphore", v.createSemaphore);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkDestroySemaphore",
                                  v.destroySemaphore);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkCreateFence", v.createFence);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkDestroyFence", v.destroyFence);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkResetFences", v.resetFences);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkWaitForFences", v.waitForFences);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkQueueSubmit", v.queueSubmit);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkQueueWaitIdle", v.queueWaitIdle);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkQueuePresentKHR", v.queuePresentKHR);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkAcquireNextImageKHR",
                                  v.acquireNextImageKHR);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkCmdPipelineBarrier",
                                  v.cmdPipelineBarrier);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkCmdCopyBufferToImage",
                                  v.cmdCopyBufferToImage);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkCreateImage", v.createImage);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkDestroyImage", v.destroyImage);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkGetImageMemoryRequirements",
                                  v.getImageMemoryRequirements);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkBindImageMemory", v.bindImageMemory);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkCreateImageView", v.createImageView);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkDestroyImageView", v.destroyImageView);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkCreateSampler", v.createSampler);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkDestroySampler", v.destroySampler);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkCreateShaderModule",
                                  v.createShaderModule);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkDestroyShaderModule",
                                  v.destroyShaderModule);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkCreateDescriptorSetLayout",
                                  v.createDescriptorSetLayout);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkDestroyDescriptorSetLayout",
                                  v.destroyDescriptorSetLayout);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkCreatePipelineLayout",
                                  v.createPipelineLayout);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkDestroyPipelineLayout",
                                  v.destroyPipelineLayout);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkCreateRenderPass", v.createRenderPass);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkDestroyRenderPass", v.destroyRenderPass);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkCreateFramebuffer",
                                  v.createFramebuffer);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkDestroyFramebuffer",
                                  v.destroyFramebuffer);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkCreateDescriptorPool",
                                  v.createDescriptorPool);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkDestroyDescriptorPool",
                                  v.destroyDescriptorPool);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkResetDescriptorPool",
                                  v.resetDescriptorPool);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkAllocateDescriptorSets",
                                  v.allocateDescriptorSets);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkUpdateDescriptorSets",
                                  v.updateDescriptorSets);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkCreateGraphicsPipelines",
                                  v.createGraphicsPipelines);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkDestroyPipeline", v.destroyPipeline);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkCmdCopyImageToBuffer",
                                  v.cmdCopyImageToBuffer);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkCmdBindPipeline", v.cmdBindPipeline);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkCmdBindDescriptorSets",
                                  v.cmdBindDescriptorSets);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkCmdBindVertexBuffers",
                                  v.cmdBindVertexBuffers);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkCmdDraw", v.cmdDraw);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkCmdSetViewport", v.cmdSetViewport);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkCmdSetScissor", v.cmdSetScissor);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkCmdBeginRenderPass",
                                  v.cmdBeginRenderPass);
        ok = ok && ResolveDevice(v.getDeviceProcAddr, v.device,
                                  "vkCmdEndRenderPass", v.cmdEndRenderPass);
        if (!ok)
            return SetVulkanError(error,
                                   "failed to resolve Vulkan device functions");

        v.getDeviceQueue(v.device, chosenFamily, 0, &v.queue);

        vk::VkCommandPoolCreateInfo poolInfo{};
        poolInfo.sType = vk::VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        poolInfo.flags =
            vk::VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        poolInfo.queueFamilyIndex = chosenFamily;
        result = v.createCommandPool(v.device, &poolInfo, nullptr,
                                      &v.commandPool);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkCreateCommandPool failed (" +
                                              std::to_string(result) + ")");
        vk::VkCommandBufferAllocateInfo allocInfo{};
        allocInfo.sType =
            vk::VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocInfo.commandPool = v.commandPool;
        allocInfo.level = vk::VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocInfo.commandBufferCount = 1;
        result = v.allocateCommandBuffers(v.device, &allocInfo,
                                           &v.commandBuffer);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(
                error, "vkAllocateCommandBuffers failed (" +
                           std::to_string(result) + ")");
        for (uint32_t i = 0; i < VulkanPresenter::kBatchSlotCount; ++i)
        {
            result = v.allocateCommandBuffers(
                v.device, &allocInfo, &v.batchSlots[i].commandBuffer);
            if (result != vk::VK_SUCCESS)
                return SetVulkanError(
                    error, "vkAllocateCommandBuffers failed (" +
                               std::to_string(result) + ")");
        }

        vk::VkSemaphoreCreateInfo semaphoreInfo{};
        semaphoreInfo.sType = vk::VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        result = v.createSemaphore(v.device, &semaphoreInfo, nullptr,
                                    &v.imageAvailable);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkCreateSemaphore failed (" +
                                              std::to_string(result) + ")");
        result = v.createSemaphore(v.device, &semaphoreInfo, nullptr,
                                    &v.renderFinished);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkCreateSemaphore failed (" +
                                              std::to_string(result) + ")");

        for (uint32_t i = 0; i < VulkanPresenter::kBatchSlotCount; ++i)
        {
            VulkanPresenter::VulkanBatchSlot& slot = v.batchSlots[i];
            result = v.createSemaphore(v.device, &semaphoreInfo, nullptr,
                                        &slot.imageAvailable);
            if (result != vk::VK_SUCCESS)
                return SetVulkanError(error, "vkCreateSemaphore failed (" +
                                                  std::to_string(result) + ")");
            result = v.createSemaphore(v.device, &semaphoreInfo, nullptr,
                                        &slot.frameDone);
            if (result != vk::VK_SUCCESS)
                return SetVulkanError(error, "vkCreateSemaphore failed (" +
                                                  std::to_string(result) + ")");
            vk::VkFenceCreateInfo fenceInfo{};
            fenceInfo.sType = vk::VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
            fenceInfo.flags = 0;
            result = v.createFence(v.device, &fenceInfo, nullptr,
                                    &slot.fence);
            if (result != vk::VK_SUCCESS)
                return SetVulkanError(error, "vkCreateFence failed (" +
                                                  std::to_string(result) + ")");
        }
        return true;
    }

    void DestroyVulkan(VulkanPresenter& v);
    bool FlushVulkanBatch(VulkanPresenter& v, std::string* error);

    bool EnsureVulkan(VulkanPresenter& v, uint32_t width, uint32_t height,
                       std::string* error)
    {
        if (width == 0 || height == 0)
            return SetVulkanError(error, "invalid Vulkan target size");
        if (!v.device)
        {
            if (!InitVulkanDevice(v, error))
            {
                DestroyVulkan(v);
                return false;
            }
        }
        const bool sizeChanged =
            v.swapchain && (v.requestedWidth != width ||
                             v.requestedHeight != height);
        v.requestedWidth = width;
        v.requestedHeight = height;
        // Android: a new ANativeWindow (resumed activity) invalidates the
        // VkSurfaceKHR even when the requested size did not change.
        v.surfaceTransient = false;
        bool recreatedSurface = false;
        if (v.surfaceDirty || (v.swapchain && VulkanAndroidSurfaceChanged(v)))
        {
            g_VulkanSurfaceRecreateRequested = false;
            if (!RecreateVulkanSurface(v, error))
            {
                // Retry the surface rebuild on the next present; frames in
                // between are skipped while the device stays alive.
                v.surfaceDirty = true;
                return false;
            }
            v.recreatePending = true;
            recreatedSurface = true;
        }
        if (!v.swapchain || v.recreatePending || sizeChanged)
        {
            DestroyVulkanSwapchain(v);
            if (!CreateVulkanSwapchain(v, width, height, error))
            {
                // After a surface recreation the new window may not be
                // ready for a swapchain yet; keep the VkDevice (and every
                // texture allocated from it) alive and retry next frame
                // instead of tearing everything down.
                if ((recreatedSurface || v.surfaceDirty ||
                     g_VulkanSurfaceRecreateRequested) &&
                    v.device)
                {
                    v.surfaceDirty = true;
                    v.surfaceTransient = true;
                    return false;
                }
                DestroyVulkan(v);
                return false;
            }
        }
        return true;
    }

    bool PresentVulkan(VulkanPresenter& v, const uint8_t* bgra, uint32_t width,
                        uint32_t height, uint32_t pitch, std::string* error)
    {
        if (!FlushVulkanBatch(v, error))
            return false;
        if (!EnsureVulkan(v, width, height, error))
            return false;

        vk::VkResult result = vk::VK_SUCCESS;
        uint32_t imageIndex = 0;
        result = v.acquireNextImageKHR(v.device, v.swapchain, 0xFFFFFFFFFFFFFFFFull,
                                        v.imageAvailable, 0, &imageIndex);
        if (result == vk::VK_ERROR_OUT_OF_DATE_KHR ||
            result == vk::VK_SUBOPTIMAL_KHR ||
            result == vk::VK_ERROR_SURFACE_LOST_KHR)
        {
            if (!RecoverVulkanSurface(
                    v, width, height,
                    result == vk::VK_ERROR_SURFACE_LOST_KHR, error))
                return false;
            result = v.acquireNextImageKHR(v.device, v.swapchain,
                                            0xFFFFFFFFFFFFFFFFull,
                                            v.imageAvailable, 0, &imageIndex);
        }
        if (result == vk::VK_SUBOPTIMAL_KHR)
            v.recreatePending = true;
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkAcquireNextImageKHR failed (" +
                                              std::to_string(result) + ")");

        const bool isBgra =
            v.swapchainFormat == vk::VK_FORMAT_B8G8R8A8_UNORM;
        if (!CompatConvertBgraFrame(bgra, width, height, pitch,
                                     static_cast<uint8_t*>(v.stagingMapped),
                                     v.swapchainWidth, v.swapchainHeight,
                                     isBgra))
            return SetVulkanError(error, "invalid Vulkan source frame");

        result = v.resetCommandBuffer(v.commandBuffer, 0);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkResetCommandBuffer failed (" +
                                              std::to_string(result) + ")");
        vk::VkCommandBufferBeginInfo beginInfo{};
        beginInfo.sType = vk::VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        beginInfo.flags = vk::VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        result = v.beginCommandBuffer(v.commandBuffer, &beginInfo);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkBeginCommandBuffer failed (" +
                                              std::to_string(result) + ")");

        vk::VkImageMemoryBarrier barrier{};
        barrier.sType = vk::VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.srcAccessMask = 0;
        barrier.dstAccessMask = vk::VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.oldLayout = vk::VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout = vk::VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.srcQueueFamilyIndex = 0xFFFFFFFFu;
        barrier.dstQueueFamilyIndex = 0xFFFFFFFFu;
        barrier.image = v.swapchainImages[imageIndex];
        barrier.subresourceRange.aspectMask = vk::VK_IMAGE_ASPECT_COLOR_BIT;
        barrier.subresourceRange.levelCount = 1;
        barrier.subresourceRange.layerCount = 1;
        v.cmdPipelineBarrier(v.commandBuffer,
                              vk::VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                              vk::VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                              nullptr, 0, nullptr, 1, &barrier);

        vk::VkBufferImageCopy region{};
        region.bufferOffset = 0;
        region.bufferRowLength = 0;
        region.bufferImageHeight = 0;
        region.imageSubresource.aspectMask = vk::VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.mipLevel = 0;
        region.imageSubresource.baseArrayLayer = 0;
        region.imageSubresource.layerCount = 1;
        region.imageOffset = { 0, 0, 0 };
        region.imageExtent = { v.swapchainWidth, v.swapchainHeight, 1 };
        v.cmdCopyBufferToImage(v.commandBuffer, v.stagingBuffer,
                                v.swapchainImages[imageIndex],
                                vk::VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                &region);

        barrier.srcAccessMask = vk::VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = 0;
        barrier.oldLayout = vk::VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = vk::VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        v.cmdPipelineBarrier(v.commandBuffer,
                              vk::VK_PIPELINE_STAGE_TRANSFER_BIT,
                              vk::VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0,
                              nullptr, 0, nullptr, 1, &barrier);

        result = v.endCommandBuffer(v.commandBuffer);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkEndCommandBuffer failed (" +
                                              std::to_string(result) + ")");

        const uint32_t waitStage = vk::VK_PIPELINE_STAGE_TRANSFER_BIT;
        vk::VkSubmitInfo submit{};
        submit.sType = vk::VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submit.waitSemaphoreCount = 1;
        submit.pWaitSemaphores = &v.imageAvailable;
        submit.pWaitDstStageMask = &waitStage;
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &v.commandBuffer;
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &v.renderFinished;
        result = v.queueSubmit(v.queue, 1, &submit, 0);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkQueueSubmit failed (" +
                                              std::to_string(result) + ")");

        vk::VkPresentInfoKHR present{};
        present.sType = vk::VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        present.waitSemaphoreCount = 1;
        present.pWaitSemaphores = &v.renderFinished;
        present.swapchainCount = 1;
        present.pSwapchains = &v.swapchain;
        present.pImageIndices = &imageIndex;
        result = v.queuePresentKHR(v.queue, &present);
        // Wait for the frame to finish so the command buffer and semaphores
        // can be reused on the next present.  This also keeps the software
        // rasterizer's frame pacing simple.
        v.queueWaitIdle(v.queue);
        if (result == vk::VK_ERROR_OUT_OF_DATE_KHR ||
            result == vk::VK_SUBOPTIMAL_KHR ||
            result == vk::VK_ERROR_SURFACE_LOST_KHR)
        {
            if (result == vk::VK_ERROR_SURFACE_LOST_KHR)
                v.surfaceDirty = true;
            v.recreatePending = true;
            return true;
        }
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkQueuePresentKHR failed (" +
                                              std::to_string(result) + ")");
        return true;
    }

    // ----- Vulkan GPU fixed-function draw path ----------------------------
    void CloseVulkanDrawPass(VulkanPresenter& v)
    {
        if (v.batchRenderPassOpen && v.batchRecording)
        {
            v.cmdEndRenderPass(
                v.batchSlots[v.batchSlotIndex].commandBuffer);
            v.batchRenderPassOpen = false;
            v.batchRenderTarget = nullptr;
        }
    }

    bool FlushVulkanBatch(VulkanPresenter& v, std::string* error)
    {
        {
            ProfileScope profileWait("vk_flush_wait");
            if (!WaitForAllBatchSlotsIdle(v, error))
                return false;
        }
        if (!v.batchRecording)
            return true;
        VulkanPresenter::VulkanBatchSlot& slot =
            v.batchSlots[v.batchSlotIndex];
        CloseVulkanDrawPass(v);
        vk::VkResult result = v.endCommandBuffer(slot.commandBuffer);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkEndCommandBuffer failed (" +
                                              std::to_string(result) + ")");
        vk::VkSubmitInfo submit{};
        submit.sType = vk::VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &slot.commandBuffer;
        {
            ProfileScope profileFlush("vk_flush_submit");
            result = v.queueSubmit(v.queue, 1, &submit, 0);
            if (result == vk::VK_SUCCESS)
                result = v.queueWaitIdle(v.queue);
        }
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkQueueWaitIdle failed (" +
                                              std::to_string(result) + ")");
        v.batchRecording = false;
        v.batchRenderPassOpen = false;
        v.batchRenderTarget = nullptr;
        v.batchVertexOffset = 0;
        v.batchUniformOffset = 0;
        v.batchDrawCount = 0;
        return true;
    }

    bool EnsureHostBuffer(VulkanPresenter& v, vk::VkBuffer* buffer,
                           vk::VkDeviceMemory* memory, void** mapped,
                           uint64_t* currentSize, const uint64_t needed,
                           const uint32_t usage, std::string* error)
    {
        if (*buffer && *currentSize >= needed)
            return true;
        if (v.device && v.queue)
        {
            if (!WaitForAllBatchSlotsIdle(v, error))
                return false;
        }
        DestroyVkBuffer(v, buffer, memory, mapped);
        *currentSize = 0;
        if (!CreateVkBuffer(v, needed, usage,
                             vk::VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                 vk::VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                             buffer, memory, mapped, error))
            return false;
        *currentSize = needed;
        return true;
    }

    bool SubmitOneTimeCommands(VulkanPresenter& v, std::string* error)
    {
        vk::VkResult result = v.endCommandBuffer(v.commandBuffer);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkEndCommandBuffer failed (" +
                                              std::to_string(result) + ")");
        vk::VkSubmitInfo submit{};
        submit.sType = vk::VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &v.commandBuffer;
        result = v.queueSubmit(v.queue, 1, &submit, 0);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkQueueSubmit failed (" +
                                              std::to_string(result) + ")");
        result = v.queueWaitIdle(v.queue);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkQueueWaitIdle failed (" +
                                              std::to_string(result) + ")");
        return true;
    }

    bool RecordUploadVulkanImageData(VulkanPresenter& v,
                                      const vk::VkCommandBuffer cb,
                                      const vk::VkImage image,
                                      uint32_t* layout, const uint32_t width,
                                      const uint32_t height,
                                      const uint8_t* rgba,
                                      std::string* error)
    {
        if (!image || !rgba || width == 0 || height == 0)
            return SetVulkanError(error, "invalid Vulkan image upload");
        const uint64_t bytes =
            static_cast<uint64_t>(width) * height * 4u;
        if (!EnsureHostBuffer(v, &v.uploadBuffer, &v.uploadMemory,
                               &v.uploadMapped, &v.uploadBufferSize, bytes,
                               vk::VK_BUFFER_USAGE_TRANSFER_SRC_BIT, error))
            return false;
        std::memcpy(v.uploadMapped, rgba, static_cast<size_t>(bytes));

        CmdEnsureImageLayout(v, cb, image, layout,
                               vk::VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                               vk::VK_IMAGE_ASPECT_COLOR_BIT);
        vk::VkBufferImageCopy region{};
        region.bufferOffset = 0;
        region.bufferRowLength = 0;
        region.bufferImageHeight = 0;
        region.imageSubresource.aspectMask = vk::VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.layerCount = 1;
        region.imageExtent = { width, height, 1 };
        v.cmdCopyBufferToImage(
            cb, v.uploadBuffer, image,
            vk::VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        CmdEnsureImageLayout(v, cb, image, layout,
                               vk::VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                               vk::VK_IMAGE_ASPECT_COLOR_BIT);
        return true;
    }

    bool UploadVulkanImageData(VulkanPresenter& v, const vk::VkImage image,
                                 uint32_t* layout, const uint32_t width,
                                 const uint32_t height, const uint8_t* rgba,
                                 std::string* error)
    {
        if (!image || !rgba || width == 0 || height == 0)
            return SetVulkanError(error, "invalid Vulkan image upload");
        if (!FlushVulkanBatch(v, error))
            return false;
        vk::VkResult result = v.resetCommandBuffer(v.commandBuffer, 0);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkResetCommandBuffer failed (" +
                                              std::to_string(result) + ")");
        vk::VkCommandBufferBeginInfo beginInfo{};
        beginInfo.sType = vk::VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        beginInfo.flags = vk::VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        result = v.beginCommandBuffer(v.commandBuffer, &beginInfo);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkBeginCommandBuffer failed (" +
                                              std::to_string(result) + ")");
        if (!RecordUploadVulkanImageData(v, v.commandBuffer, image, layout,
                                           width, height, rgba, error))
            return false;
        return SubmitOneTimeCommands(v, error);
    }

    uint32_t ToVkAddress(const uint32_t d3d)
    {
        if (d3d == 3u)
            return vk::VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if (d3d == 2u)
            return vk::VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
        return vk::VK_SAMPLER_ADDRESS_MODE_REPEAT;
    }

    uint32_t ToVkFilter(const uint32_t d3d)
    {
        return d3d == 1u ? vk::VK_FILTER_NEAREST : vk::VK_FILTER_LINEAR;
    }

    uint32_t ToVkBlend(const uint32_t d3d)
    {
        switch (d3d)
        {
        case 1: return vk::VK_BLEND_FACTOR_ZERO;
        case 2: return vk::VK_BLEND_FACTOR_ONE;
        case 3: return vk::VK_BLEND_FACTOR_SRC_COLOR;
        case 4: return vk::VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
        case 5: return vk::VK_BLEND_FACTOR_SRC_ALPHA;
        case 6: return vk::VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        case 7: return vk::VK_BLEND_FACTOR_DST_ALPHA;
        case 8: return vk::VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
        case 9: return vk::VK_BLEND_FACTOR_DST_COLOR;
        case 10: return vk::VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
        case 11: return vk::VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
        case 14: return vk::VK_BLEND_FACTOR_CONSTANT_COLOR;
        case 15: return vk::VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
        default: return vk::VK_BLEND_FACTOR_ONE;
        }
    }

    uint32_t ToVkBlendOp(const uint32_t d3d)
    {
        switch (d3d)
        {
        case 2: return vk::VK_BLEND_OP_SUBTRACT;
        case 3: return vk::VK_BLEND_OP_REVERSE_SUBTRACT;
        case 4: return vk::VK_BLEND_OP_MIN;
        case 5: return vk::VK_BLEND_OP_MAX;
        case 1:
        default: return vk::VK_BLEND_OP_ADD;
        }
    }

    vk::VkSampler GetVulkanSampler(VulkanPresenter& v, const uint32_t addressU,
                                     const uint32_t addressV,
                                     const uint32_t magFilter,
                                     const uint32_t minFilter)
    {
        const uint32_t au = ToVkAddress(addressU);
        const uint32_t av = ToVkAddress(addressV);
        const uint32_t mag = ToVkFilter(magFilter);
        const uint32_t min = ToVkFilter(minFilter);
        const uint32_t key =
            au | (av << 4) | (mag << 8) | (min << 12);
        for (const VulkanPresenter::SamplerEntry& entry : v.samplers)
        {
            if (entry.key == key)
                return entry.sampler;
        }
        vk::VkSamplerCreateInfo info{};
        info.sType = vk::VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        info.magFilter = mag;
        info.minFilter = min;
        info.mipmapMode = vk::VK_SAMPLER_MIPMAP_MODE_NEAREST;
        info.addressModeU = au;
        info.addressModeV = av;
        info.addressModeW = av;
        info.mipLodBias = 0.0f;
        info.anisotropyEnable = 0;
        info.maxAnisotropy = 1.0f;
        info.compareEnable = 0;
        info.compareOp = vk::VK_COMPARE_OP_ALWAYS;
        info.minLod = 0.0f;
        info.maxLod = 0.0f;
        info.borderColor = vk::VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
        info.unnormalizedCoordinates = 0;
        vk::VkSampler sampler = 0;
        if (v.createSampler(v.device, &info, nullptr, &sampler) !=
            vk::VK_SUCCESS)
            return 0;
        v.samplers.push_back({ key, sampler });
        return sampler;
    }

    bool CreateTargetRenderPass(VulkanPresenter& v, const bool clearColor,
                                  const bool clearDepth,
                                  vk::VkRenderPass* out,
                                  std::string* error)
    {
        vk::VkAttachmentDescription attachments[2]{};
        attachments[0].format = vk::VK_FORMAT_R8G8B8A8_UNORM;
        attachments[0].samples = vk::VK_SAMPLE_COUNT_1_BIT;
        attachments[0].loadOp = clearColor
                                     ? vk::VK_ATTACHMENT_LOAD_OP_CLEAR
                                     : vk::VK_ATTACHMENT_LOAD_OP_LOAD;
        attachments[0].storeOp = vk::VK_ATTACHMENT_STORE_OP_STORE;
        attachments[0].stencilLoadOp = vk::VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachments[0].stencilStoreOp = vk::VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachments[0].initialLayout =
            vk::VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        attachments[0].finalLayout =
            vk::VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

        attachments[1].format = vk::VK_FORMAT_D32_SFLOAT;
        attachments[1].samples = vk::VK_SAMPLE_COUNT_1_BIT;
        attachments[1].loadOp = clearDepth
                                     ? vk::VK_ATTACHMENT_LOAD_OP_CLEAR
                                     : vk::VK_ATTACHMENT_LOAD_OP_LOAD;
        attachments[1].storeOp = vk::VK_ATTACHMENT_STORE_OP_STORE;
        attachments[1].stencilLoadOp = vk::VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachments[1].stencilStoreOp = vk::VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachments[1].initialLayout =
            vk::VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        attachments[1].finalLayout =
            vk::VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

        vk::VkAttachmentReference colorRef{};
        colorRef.attachment = 0;
        colorRef.layout = vk::VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        vk::VkAttachmentReference depthRef{};
        depthRef.attachment = 1;
        depthRef.layout =
            vk::VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        vk::VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = vk::VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &colorRef;
        subpass.pDepthStencilAttachment = &depthRef;

        vk::VkRenderPassCreateInfo info{};
        info.sType = vk::VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        info.attachmentCount = 2;
        info.pAttachments = attachments;
        info.subpassCount = 1;
        info.pSubpasses = &subpass;
        const vk::VkResult result =
            v.createRenderPass(v.device, &info, nullptr, out);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkCreateRenderPass failed (" +
                                              std::to_string(result) + ")");
        return true;
    }

    bool CreateSwapchainRenderPass(VulkanPresenter& v,
                                    vk::VkRenderPass* out,
                                    std::string* error)
    {
        vk::VkAttachmentDescription attachment{};
        attachment.format = v.swapchainFormat;
        attachment.samples = vk::VK_SAMPLE_COUNT_1_BIT;
        attachment.loadOp = vk::VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachment.storeOp = vk::VK_ATTACHMENT_STORE_OP_STORE;
        attachment.stencilLoadOp = vk::VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachment.stencilStoreOp = vk::VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachment.initialLayout = vk::VK_IMAGE_LAYOUT_UNDEFINED;
        attachment.finalLayout = vk::VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        vk::VkAttachmentReference colorRef{};
        colorRef.attachment = 0;
        colorRef.layout = vk::VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        vk::VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = vk::VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &colorRef;
        vk::VkRenderPassCreateInfo info{};
        info.sType = vk::VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        info.attachmentCount = 1;
        info.pAttachments = &attachment;
        info.subpassCount = 1;
        info.pSubpasses = &subpass;
        const vk::VkResult result =
            v.createRenderPass(v.device, &info, nullptr, out);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkCreateRenderPass failed (" +
                                              std::to_string(result) + ")");
        return true;
    }

    bool CreateShaderModule(VulkanPresenter& v, const uint32_t* code,
                             const uint32_t size,
                             vk::VkShaderModule* out, std::string* error)
    {
        vk::VkShaderModuleCreateInfo info{};
        info.sType = vk::VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        info.codeSize = size;
        info.pCode = code;
        const vk::VkResult result =
            v.createShaderModule(v.device, &info, nullptr, out);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkCreateShaderModule failed (" +
                                              std::to_string(result) + ")");
        return true;
    }

    bool CreatePresentPipeline(VulkanPresenter& v, const bool blend,
                                 vk::VkPipeline* out, std::string* error)
    {
        vk::VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0].sType =
            vk::VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[0].stage = vk::VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = v.presentVertexModule;
        stages[0].pName = "main";
        stages[1].sType =
            vk::VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[1].stage = vk::VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = v.presentFragmentModule;
        stages[1].pName = "main";

        vk::VkVertexInputBindingDescription binding{};
        binding.binding = 0;
        binding.stride = 16;
        binding.inputRate = 0;
        vk::VkVertexInputAttributeDescription attributes[2]{};
        attributes[0] = { 0, 0, vk::VK_FORMAT_R32G32_SFLOAT, 0 };
        attributes[1] = { 1, 0, vk::VK_FORMAT_R32G32_SFLOAT, 8 };
        vk::VkPipelineVertexInputStateCreateInfo vertexInput{};
        vertexInput.sType = vk::VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        vertexInput.vertexBindingDescriptionCount = 1;
        vertexInput.pVertexBindingDescriptions = &binding;
        vertexInput.vertexAttributeDescriptionCount = 2;
        vertexInput.pVertexAttributeDescriptions = attributes;

        vk::VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
        inputAssembly.sType =
            vk::VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        inputAssembly.topology = vk::VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

        vk::VkPipelineViewportStateCreateInfo viewportState{};
        viewportState.sType =
            vk::VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        viewportState.viewportCount = 1;
        viewportState.scissorCount = 1;

        vk::VkPipelineRasterizationStateCreateInfo raster{};
        raster.sType =
            vk::VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        raster.polygonMode = vk::VK_POLYGON_MODE_FILL;
        raster.cullMode = vk::VK_CULL_MODE_NONE;
        raster.frontFace = vk::VK_FRONT_FACE_CLOCKWISE;
        raster.lineWidth = 1.0f;

        vk::VkPipelineMultisampleStateCreateInfo multisample{};
        multisample.sType =
            vk::VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        multisample.rasterizationSamples = vk::VK_SAMPLE_COUNT_1_BIT;

        vk::VkPipelineDepthStencilStateCreateInfo depthStencil{};
        depthStencil.sType =
            vk::VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
        depthStencil.depthTestEnable = 0;
        depthStencil.depthWriteEnable = 0;
        depthStencil.depthCompareOp = vk::VK_COMPARE_OP_ALWAYS;

        vk::VkPipelineColorBlendAttachmentState colorBlendAttachment{};
        colorBlendAttachment.blendEnable = blend ? 1u : 0u;
        colorBlendAttachment.srcColorBlendFactor =
            blend ? vk::VK_BLEND_FACTOR_SRC_ALPHA : vk::VK_BLEND_FACTOR_ONE;
        colorBlendAttachment.dstColorBlendFactor =
            blend ? vk::VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA
                  : vk::VK_BLEND_FACTOR_ZERO;
        colorBlendAttachment.colorBlendOp = vk::VK_BLEND_OP_ADD;
        colorBlendAttachment.srcAlphaBlendFactor =
            blend ? vk::VK_BLEND_FACTOR_SRC_ALPHA : vk::VK_BLEND_FACTOR_ONE;
        colorBlendAttachment.dstAlphaBlendFactor =
            blend ? vk::VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA
                  : vk::VK_BLEND_FACTOR_ZERO;
        colorBlendAttachment.alphaBlendOp = vk::VK_BLEND_OP_ADD;
        colorBlendAttachment.colorWriteMask =
            vk::VK_COLOR_COMPONENT_R_BIT | vk::VK_COLOR_COMPONENT_G_BIT |
            vk::VK_COLOR_COMPONENT_B_BIT | vk::VK_COLOR_COMPONENT_A_BIT;

        vk::VkPipelineColorBlendStateCreateInfo colorBlend{};
        colorBlend.sType =
            vk::VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        colorBlend.attachmentCount = 1;
        colorBlend.pAttachments = &colorBlendAttachment;
        colorBlend.blendConstants[0] = 1.0f;
        colorBlend.blendConstants[1] = 1.0f;
        colorBlend.blendConstants[2] = 1.0f;
        colorBlend.blendConstants[3] = 1.0f;

        const uint32_t dynamicStates[2] = { vk::VK_DYNAMIC_STATE_VIEWPORT,
                                             vk::VK_DYNAMIC_STATE_SCISSOR };
        vk::VkPipelineDynamicStateCreateInfo dynamicState{};
        dynamicState.sType =
            vk::VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        dynamicState.dynamicStateCount = 2;
        dynamicState.pDynamicStates = dynamicStates;

        vk::VkGraphicsPipelineCreateInfo pipelineInfo{};
        pipelineInfo.sType =
            vk::VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        pipelineInfo.stageCount = 2;
        pipelineInfo.pStages = stages;
        pipelineInfo.pVertexInputState = &vertexInput;
        pipelineInfo.pInputAssemblyState = &inputAssembly;
        pipelineInfo.pViewportState = &viewportState;
        pipelineInfo.pRasterizationState = &raster;
        pipelineInfo.pMultisampleState = &multisample;
        pipelineInfo.pDepthStencilState = &depthStencil;
        pipelineInfo.pColorBlendState = &colorBlend;
        pipelineInfo.pDynamicState = &dynamicState;
        pipelineInfo.layout = v.presentPipelineLayout;
        pipelineInfo.renderPass = v.swapchainRenderPass;
        pipelineInfo.subpass = 0;
        pipelineInfo.basePipelineHandle = 0;
        pipelineInfo.basePipelineIndex = -1;
        const vk::VkResult result = v.createGraphicsPipelines(
            v.device, 0, 1, &pipelineInfo, nullptr, out);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(
                error, "vkCreateGraphicsPipelines failed (" +
                           std::to_string(result) + ")");
        return true;
    }

    bool EnsureVulkanSwapchainGpu(VulkanPresenter& v, std::string* error)
    {
        if (v.swapchainRenderPass)
            return true;
        if (!v.swapchain || !v.swapchainSupportsColorAttachment)
            return SetVulkanError(
                error, "swapchain does not support color attachment usage");
        if (!CreateSwapchainRenderPass(v, &v.swapchainRenderPass, error))
            return false;
        v.swapchainViews.resize(v.swapchainImages.size());
        v.swapchainFramebuffers.resize(v.swapchainImages.size());
        for (size_t i = 0; i < v.swapchainImages.size(); ++i)
        {
            vk::VkImageViewCreateInfo viewInfo{};
            viewInfo.sType = vk::VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            viewInfo.image = v.swapchainImages[i];
            viewInfo.viewType = vk::VK_IMAGE_VIEW_TYPE_2D;
            viewInfo.format = v.swapchainFormat;
            viewInfo.components = { vk::VK_COMPONENT_SWIZZLE_IDENTITY,
                                     vk::VK_COMPONENT_SWIZZLE_IDENTITY,
                                     vk::VK_COMPONENT_SWIZZLE_IDENTITY,
                                     vk::VK_COMPONENT_SWIZZLE_IDENTITY };
            viewInfo.subresourceRange.aspectMask =
                vk::VK_IMAGE_ASPECT_COLOR_BIT;
            viewInfo.subresourceRange.levelCount = 1;
            viewInfo.subresourceRange.layerCount = 1;
            vk::VkResult result = v.createImageView(
                v.device, &viewInfo, nullptr, &v.swapchainViews[i]);
            if (result != vk::VK_SUCCESS)
                return SetVulkanError(
                    error, "vkCreateImageView failed (" +
                               std::to_string(result) + ")");
            vk::VkFramebufferCreateInfo fbInfo{};
            fbInfo.sType = vk::VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
            fbInfo.renderPass = v.swapchainRenderPass;
            fbInfo.attachmentCount = 1;
            fbInfo.pAttachments = &v.swapchainViews[i];
            fbInfo.width = v.swapchainWidth;
            fbInfo.height = v.swapchainHeight;
            fbInfo.layers = 1;
            result = v.createFramebuffer(v.device, &fbInfo, nullptr,
                                          &v.swapchainFramebuffers[i]);
            if (result != vk::VK_SUCCESS)
                return SetVulkanError(
                    error, "vkCreateFramebuffer failed (" +
                               std::to_string(result) + ")");
        }
        if (!CreatePresentPipeline(v, false, &v.presentPipeline, error))
            return false;
        if (!CreatePresentPipeline(v, true, &v.presentOverlayPipeline, error))
            return false;
        return true;
    }

    void DestroyVulkanSwapchainGpu(VulkanPresenter& v)
    {
        if (v.device)
        {
            if (v.presentOverlayPipeline && v.destroyPipeline)
                v.destroyPipeline(v.device, v.presentOverlayPipeline, nullptr);
            if (v.presentPipeline && v.destroyPipeline)
                v.destroyPipeline(v.device, v.presentPipeline, nullptr);
            for (const vk::VkFramebuffer framebuffer : v.swapchainFramebuffers)
            {
                if (framebuffer && v.destroyFramebuffer)
                    v.destroyFramebuffer(v.device, framebuffer, nullptr);
            }
            for (const vk::VkImageView view : v.swapchainViews)
            {
                if (view && v.destroyImageView)
                    v.destroyImageView(v.device, view, nullptr);
            }
            if (v.swapchainRenderPass)
                v.destroyRenderPass(v.device, v.swapchainRenderPass, nullptr);
        }
        v.presentOverlayPipeline = 0;
        v.presentPipeline = 0;
        v.swapchainFramebuffers.clear();
        v.swapchainViews.clear();
        v.swapchainRenderPass = 0;
    }

    bool InitVulkanGpu(VulkanPresenter& v, std::string* error)
    {
        if (v.targetDrawPass)
            return true;
        if (!v.device)
            return SetVulkanError(error, "Vulkan device is not initialized");
        if (!CreateShaderModule(v, kDrawVertexSpv, kDrawVertexSpvSize,
                                 &v.drawVertexModule, error) ||
            !CreateShaderModule(v, kDrawFragmentSpv, kDrawFragmentSpvSize,
                                 &v.drawFragmentModule, error) ||
            !CreateShaderModule(v, kPresentVertexSpv, kPresentVertexSpvSize,
                                 &v.presentVertexModule, error) ||
            !CreateShaderModule(v, kPresentFragmentSpv,
                                 kPresentFragmentSpvSize,
                                 &v.presentFragmentModule, error))
            return false;

        const vk::VkDescriptorSetLayoutBinding drawBindings[3] = {
            { 0, vk::VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
              vk::VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
            { 1, vk::VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
              vk::VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
            { 2, vk::VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
              vk::VK_SHADER_STAGE_VERTEX_BIT |
                  vk::VK_SHADER_STAGE_FRAGMENT_BIT,
              nullptr },
        };
        vk::VkDescriptorSetLayoutCreateInfo setLayoutInfo{};
        setLayoutInfo.sType =
            vk::VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        setLayoutInfo.bindingCount = 3;
        setLayoutInfo.pBindings = drawBindings;
        vk::VkResult result = v.createDescriptorSetLayout(
            v.device, &setLayoutInfo, nullptr, &v.drawSetLayout);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(
                error, "vkCreateDescriptorSetLayout failed (" +
                           std::to_string(result) + ")");

        vk::VkPipelineLayoutCreateInfo pipelineLayoutInfo{};
        pipelineLayoutInfo.sType =
            vk::VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        pipelineLayoutInfo.setLayoutCount = 1;
        pipelineLayoutInfo.pSetLayouts = &v.drawSetLayout;
        result = v.createPipelineLayout(v.device, &pipelineLayoutInfo,
                                         nullptr, &v.drawPipelineLayout);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error,
                                   "vkCreatePipelineLayout failed (" +
                                       std::to_string(result) + ")");

        const vk::VkDescriptorPoolSize drawPoolSizes[2] = {
            { vk::VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 32768u },
            { vk::VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 16384u },
        };
        vk::VkDescriptorPoolCreateInfo drawPoolInfo{};
        drawPoolInfo.sType =
            vk::VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        drawPoolInfo.maxSets = 16384u;
        drawPoolInfo.poolSizeCount = 2;
        drawPoolInfo.pPoolSizes = drawPoolSizes;
        for (uint32_t i = 0; i < VulkanPresenter::kBatchSlotCount; ++i)
        {
            result = v.createDescriptorPool(
                v.device, &drawPoolInfo, nullptr,
                &v.batchSlots[i].drawPool);
            if (result != vk::VK_SUCCESS)
                return SetVulkanError(
                    error, "vkCreateDescriptorPool failed (" +
                               std::to_string(result) + ")");
        }

        if (!CreateTargetRenderPass(v, false, false, &v.targetDrawPass,
                                     error) ||
            !CreateTargetRenderPass(v, true, false,
                                     &v.targetClearColorPass, error) ||
            !CreateTargetRenderPass(v, false, true,
                                     &v.targetClearDepthPass, error) ||
            !CreateTargetRenderPass(v, true, true,
                                     &v.targetClearBothPass, error))
            return false;

        const vk::VkDescriptorSetLayoutBinding presentBinding = {
            0, vk::VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
            vk::VK_SHADER_STAGE_FRAGMENT_BIT, nullptr
        };
        vk::VkDescriptorSetLayoutCreateInfo presentSetLayoutInfo{};
        presentSetLayoutInfo.sType =
            vk::VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        presentSetLayoutInfo.bindingCount = 1;
        presentSetLayoutInfo.pBindings = &presentBinding;
        result = v.createDescriptorSetLayout(v.device, &presentSetLayoutInfo,
                                              nullptr, &v.presentSetLayout);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error,
                                   "vkCreateDescriptorSetLayout failed (" +
                                       std::to_string(result) + ")");

        vk::VkPipelineLayoutCreateInfo presentPipelineLayoutInfo{};
        presentPipelineLayoutInfo.sType =
            vk::VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        presentPipelineLayoutInfo.setLayoutCount = 1;
        presentPipelineLayoutInfo.pSetLayouts = &v.presentSetLayout;
        result = v.createPipelineLayout(v.device,
                                         &presentPipelineLayoutInfo, nullptr,
                                         &v.presentPipelineLayout);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error,
                                   "vkCreatePipelineLayout failed (" +
                                       std::to_string(result) + ")");

        const vk::VkDescriptorPoolSize presentPoolSize = {
            vk::VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2u
        };
        vk::VkDescriptorPoolCreateInfo presentPoolInfo{};
        presentPoolInfo.sType =
            vk::VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        presentPoolInfo.maxSets = 2u;
        presentPoolInfo.poolSizeCount = 1;
        presentPoolInfo.pPoolSizes = &presentPoolSize;
        result = v.createDescriptorPool(v.device, &presentPoolInfo, nullptr,
                                         &v.presentPool);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkCreateDescriptorPool failed (" +
                                              std::to_string(result) + ")");

        vk::VkDescriptorSetLayout const layouts[2] = {
            v.presentSetLayout, v.presentSetLayout
        };
        vk::VkDescriptorSetAllocateInfo presentAlloc{};
        presentAlloc.sType =
            vk::VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        presentAlloc.descriptorPool = v.presentPool;
        presentAlloc.descriptorSetCount = 2;
        presentAlloc.pSetLayouts = layouts;
        vk::VkDescriptorSet presentSets[2] = { 0, 0 };
        result = v.allocateDescriptorSets(v.device, &presentAlloc,
                                           presentSets);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error,
                                   "vkAllocateDescriptorSets failed (" +
                                       std::to_string(result) + ")");
        v.presentTargetSet = presentSets[0];
        v.presentOverlaySet = presentSets[1];

        if (!CreateVkImage(v, 1, 1, vk::VK_FORMAT_R8G8B8A8_UNORM,
                            vk::VK_IMAGE_USAGE_SAMPLED_BIT |
                                vk::VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                            &v.dummyImage, &v.dummyMemory, &v.dummyView,
                            error))
            return false;
        uint32_t dummyLayout = vk::VK_IMAGE_LAYOUT_UNDEFINED;
        const uint8_t white[4] = { 255, 255, 255, 255 };
        if (!UploadVulkanImageData(v, v.dummyImage, &dummyLayout, 1, 1,
                                     white, error))
            return false;

        struct PresentVertex
        {
            float x;
            float y;
            float u;
            float v;
        };
        const PresentVertex quad[6] = {
            { -1.0f, -1.0f, 0.0f, 0.0f },
            { 1.0f, -1.0f, 1.0f, 0.0f },
            { 1.0f, 1.0f, 1.0f, 1.0f },
            { -1.0f, -1.0f, 0.0f, 0.0f },
            { 1.0f, 1.0f, 1.0f, 1.0f },
            { -1.0f, 1.0f, 0.0f, 1.0f },
        };
        if (!CreateVkBuffer(v, sizeof(quad),
                             vk::VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                             vk::VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                 vk::VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                             &v.presentVbo, &v.presentVboMemory,
                             &v.presentVboMapped, error))
            return false;
        std::memcpy(v.presentVboMapped, quad, sizeof(quad));
        return true;
    }

    bool EnsureVulkanGpu(VulkanPresenter& v, std::string* error)
    {
        if (!v.device)
        {
            if (!InitVulkanDevice(v, error))
            {
                DestroyVulkan(v);
                return false;
            }
        }
        return InitVulkanGpu(v, error);
    }

    void DestroyVulkanGpu(VulkanPresenter& v)
    {
        if (v.device)
        {
            for (auto& entry : v.drawPipelines)
            {
                if (entry.second)
                    v.destroyPipeline(v.device, entry.second, nullptr);
            }
            v.drawPipelines.clear();
            for (const VulkanPresenter::SamplerEntry& entry : v.samplers)
            {
                if (entry.sampler)
                    v.destroySampler(v.device, entry.sampler, nullptr);
            }
            v.samplers.clear();
            DestroyVkImage(v, &v.overlayImage, &v.overlayMemory,
                            &v.overlayView);
            DestroyVkImage(v, &v.dummyImage, &v.dummyMemory, &v.dummyView);
            DestroyVkBuffer(v, &v.presentVbo, &v.presentVboMemory,
                             &v.presentVboMapped);
            DestroyVkBuffer(v, &v.readbackBuffer, &v.readbackMemory,
                             &v.readbackMapped);
            DestroyVkBuffer(v, &v.uploadBuffer, &v.uploadMemory,
                             &v.uploadMapped);
            for (uint32_t i = 0;
                 i < VulkanPresenter::kBatchSlotCount; ++i)
            {
                VulkanPresenter::VulkanBatchSlot& slot = v.batchSlots[i];
                DestroyVkBuffer(v, &slot.uniformBuffer,
                                 &slot.uniformMemory, &slot.uniformMapped);
                DestroyVkBuffer(v, &slot.vertexBuffer, &slot.vertexMemory,
                                 &slot.vertexMapped);
                if (slot.drawPool)
                {
                    v.destroyDescriptorPool(v.device, slot.drawPool,
                                             nullptr);
                    slot.drawPool = 0;
                }
            }
            if (v.presentPool)
                v.destroyDescriptorPool(v.device, v.presentPool, nullptr);
            if (v.drawPipelineLayout)
                v.destroyPipelineLayout(v.device, v.drawPipelineLayout,
                                         nullptr);
            if (v.presentPipelineLayout)
                v.destroyPipelineLayout(v.device, v.presentPipelineLayout,
                                         nullptr);
            if (v.drawSetLayout)
                v.destroyDescriptorSetLayout(v.device, v.drawSetLayout,
                                              nullptr);
            if (v.presentSetLayout)
                v.destroyDescriptorSetLayout(v.device, v.presentSetLayout,
                                              nullptr);
            if (v.targetDrawPass)
                v.destroyRenderPass(v.device, v.targetDrawPass, nullptr);
            if (v.targetClearColorPass)
                v.destroyRenderPass(v.device, v.targetClearColorPass,
                                     nullptr);
            if (v.targetClearDepthPass)
                v.destroyRenderPass(v.device, v.targetClearDepthPass,
                                     nullptr);
            if (v.targetClearBothPass)
                v.destroyRenderPass(v.device, v.targetClearBothPass,
                                     nullptr);
            if (v.drawVertexModule)
                v.destroyShaderModule(v.device, v.drawVertexModule, nullptr);
            if (v.drawFragmentModule)
                v.destroyShaderModule(v.device, v.drawFragmentModule,
                                       nullptr);
            if (v.presentVertexModule)
                v.destroyShaderModule(v.device, v.presentVertexModule,
                                       nullptr);
            if (v.presentFragmentModule)
                v.destroyShaderModule(v.device, v.presentFragmentModule,
                                       nullptr);
        }
        v.presentTargetSet = 0;
        v.presentOverlaySet = 0;
        v.presentPool = 0;
        v.drawPipelineLayout = 0;
        v.presentPipelineLayout = 0;
        v.drawSetLayout = 0;
        v.presentSetLayout = 0;
        v.targetDrawPass = 0;
        v.targetClearColorPass = 0;
        v.targetClearDepthPass = 0;
        v.targetClearBothPass = 0;
        v.drawVertexModule = 0;
        v.drawFragmentModule = 0;
        v.presentVertexModule = 0;
        v.presentFragmentModule = 0;
        v.uploadBufferSize = 0;
        v.readbackBufferSize = 0;
        v.overlayWidth = 0;
        v.overlayHeight = 0;
        v.overlayLayout = 0;
        v.batchRecording = false;
        v.batchRenderPassOpen = false;
        v.batchRenderTarget = nullptr;
        v.batchVertexOffset = 0;
        v.batchUniformOffset = 0;
        v.batchDrawCount = 0;
        v.batchFrameOpen = false;
    }

    struct VkDrawUniforms
    {
        float wvp[16];
        float targetSize[2];
        int32_t pretransformed;
        int32_t hasTex0;
        int32_t hasTex1;
        int32_t stageCount;
        int32_t coord0;
        int32_t colorOp0;
        int32_t colorArg10;
        int32_t colorArg20;
        int32_t alphaOp0;
        int32_t alphaArg10;
        int32_t alphaArg20;
        int32_t coord1;
        int32_t colorOp1;
        int32_t colorArg11;
        int32_t colorArg21;
        int32_t alphaOp1;
        int32_t alphaArg11;
        int32_t alphaArg21;
        float tFactor[4];
        int32_t alphaTest;
        float alphaRef;
        int32_t alphaFunc;
        float minZ;
        float maxZ;
        int32_t colorArg00;
        int32_t alphaArg00;
        int32_t colorArg01;
        int32_t alphaArg01;
        uint32_t padding[3];
    };
    static_assert(sizeof(VkDrawUniforms) == 208, "VkDrawUniforms layout");

    bool EnsureDrawBatch(VulkanPresenter& v, std::string* error)
    {
        if (v.batchRecording)
            return true;
        if (!v.batchFrameOpen)
        {
            v.batchSlotIndex = v.nextBatchSlot;
            v.nextBatchSlot =
                (v.nextBatchSlot + 1u) % VulkanPresenter::kBatchSlotCount;
            v.batchFrameOpen = true;
        }
        VulkanPresenter::VulkanBatchSlot& slot =
            v.batchSlots[v.batchSlotIndex];
        if (!WaitForBatchSlotIdle(v, v.batchSlotIndex, error))
            return false;
        ProfileScope profileReset("vk_batch_reset");
        vk::VkResult result =
            v.resetDescriptorPool(v.device, slot.drawPool, 0);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkResetDescriptorPool failed (" +
                                              std::to_string(result) + ")");
        slot.cachedSets.clear();
        slot.nextCachedSet = 0;
        result = v.resetCommandBuffer(slot.commandBuffer, 0);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkResetCommandBuffer failed (" +
                                              std::to_string(result) + ")");
        vk::VkCommandBufferBeginInfo beginInfo{};
        beginInfo.sType = vk::VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        beginInfo.flags = vk::VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        result = v.beginCommandBuffer(slot.commandBuffer, &beginInfo);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkBeginCommandBuffer failed (" +
                                              std::to_string(result) + ")");
        v.batchRecording = true;
        v.batchRenderPassOpen = false;
        v.batchRenderTarget = nullptr;
        v.batchVertexOffset = 0;
        v.batchUniformOffset = 0;
        v.batchDrawCount = 0;
        return true;
    }

    void DestroyTargetGpu(VulkanPresenter& v, CompatGpuTarget* target)
    {
        if (!target)
            return;
        if (v.device)
        {
            for (uint32_t i = 0; i < 4; ++i)
            {
                if (target->vkFramebuffers[i] && v.destroyFramebuffer)
                    v.destroyFramebuffer(v.device, target->vkFramebuffers[i],
                                          nullptr);
                target->vkFramebuffers[i] = 0;
            }
            DestroyVkImage(v, &target->color.vkImage, &target->color.vkMemory,
                            &target->color.vkView);
            DestroyVkImage(v, &target->vkDepthImage, &target->vkDepthMemory,
                            &target->vkDepthView);
        }
        target->vkDepthImage = 0;
        target->vkDepthMemory = 0;
        target->vkDepthView = 0;
        target->color.vkImage = 0;
        target->color.vkMemory = 0;
        target->color.vkView = 0;
        target->color.vkLayout = vk::VK_IMAGE_LAYOUT_UNDEFINED;
        target->vkDepthLayout = vk::VK_IMAGE_LAYOUT_UNDEFINED;
        target->width = 0;
        target->height = 0;
        target->color.width = 0;
        target->color.height = 0;
        target->color.uploaded = false;
    }

    bool EnsureTargetGpu(VulkanPresenter& v, CompatGpuTarget* target,
                          const uint32_t width, const uint32_t height,
                          std::string* error)
    {
        if (!target || width == 0 || height == 0)
            return SetVulkanError(error, "invalid GPU target");
        if (!EnsureVulkanGpu(v, error))
            return false;
        if (target->color.vkImage && target->width == width &&
            target->height == height && target->vkFramebuffers[0])
            return true;
        if (!FlushVulkanBatch(v, error))
            return false;
        DestroyTargetGpu(v, target);
        if (!CreateVkImage(v, width, height, vk::VK_FORMAT_R8G8B8A8_UNORM,
                            vk::VK_IMAGE_USAGE_SAMPLED_BIT |
                                vk::VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                vk::VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                vk::VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                            &target->color.vkImage, &target->color.vkMemory,
                            &target->color.vkView, error))
            return false;
        if (!CreateVkImage(v, width, height, vk::VK_FORMAT_D32_SFLOAT,
                            vk::VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                            &target->vkDepthImage, &target->vkDepthMemory,
                            &target->vkDepthView, error))
        {
            DestroyTargetGpu(v, target);
            return false;
        }
        const vk::VkRenderPass passes[4] = {
            v.targetDrawPass, v.targetClearColorPass,
            v.targetClearDepthPass, v.targetClearBothPass
        };
        for (uint32_t i = 0; i < 4; ++i)
        {
            const vk::VkImageView attachments[2] = {
                target->color.vkView, target->vkDepthView
            };
            vk::VkFramebufferCreateInfo info{};
            info.sType = vk::VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
            info.renderPass = passes[i];
            info.attachmentCount = 2;
            info.pAttachments = attachments;
            info.width = width;
            info.height = height;
            info.layers = 1;
            const vk::VkResult result = v.createFramebuffer(
                v.device, &info, nullptr, &target->vkFramebuffers[i]);
            if (result != vk::VK_SUCCESS)
            {
                DestroyTargetGpu(v, target);
                return SetVulkanError(
                    error, "vkCreateFramebuffer failed (" +
                               std::to_string(result) + ")");
            }
        }
        target->width = width;
        target->height = height;
        target->color.width = width;
        target->color.height = height;
        target->color.uploaded = true;
        target->color.vkLayout = vk::VK_IMAGE_LAYOUT_UNDEFINED;
        target->vkDepthLayout = vk::VK_IMAGE_LAYOUT_UNDEFINED;
        return true;
    }

    bool EnsureTextureGpu(VulkanPresenter& v, CompatGpuTexture* texture,
                           const uint32_t width, const uint32_t height,
                           std::string* error)
    {
        if (!texture || width == 0 || height == 0)
            return SetVulkanError(error, "invalid GPU texture");
        if (!EnsureVulkanGpu(v, error))
            return false;
        if (texture->vkImage && texture->width == width &&
            texture->height == height)
            return true;
        if (!FlushVulkanBatch(v, error))
            return false;
        if (v.device)
            DestroyVkImage(v, &texture->vkImage, &texture->vkMemory,
                            &texture->vkView);
        texture->vkImage = 0;
        texture->vkMemory = 0;
        texture->vkView = 0;
        texture->vkLayout = vk::VK_IMAGE_LAYOUT_UNDEFINED;
        texture->width = 0;
        texture->height = 0;
        texture->uploaded = false;
        if (!CreateVkImage(v, width, height, vk::VK_FORMAT_R8G8B8A8_UNORM,
                            vk::VK_IMAGE_USAGE_SAMPLED_BIT |
                                vk::VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                vk::VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                            &texture->vkImage, &texture->vkMemory,
                            &texture->vkView, error))
            return false;
        texture->width = width;
        texture->height = height;
        texture->vkLayout = vk::VK_IMAGE_LAYOUT_UNDEFINED;
        return true;
    }

    bool ClearTargetGpu(VulkanPresenter& v, CompatGpuTarget* target,
                         const bool clearColor, const uint32_t color,
                         const bool clearDepth, const float depth,
                         std::string* error)
    {
        if (!target || !target->color.vkImage)
            return SetVulkanError(error, "GPU target is not initialized");
        if (!clearColor && !clearDepth)
            return true;
        if (!EnsureDrawBatch(v, error))
            return false;
        VulkanPresenter::VulkanBatchSlot& slot =
            v.batchSlots[v.batchSlotIndex];
        CloseVulkanDrawPass(v);
        CmdEnsureImageLayout(
            v, slot.commandBuffer, target->color.vkImage,
            &target->color.vkLayout,
            vk::VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            vk::VK_IMAGE_ASPECT_COLOR_BIT);
        CmdEnsureImageLayout(
            v, slot.commandBuffer, target->vkDepthImage,
            &target->vkDepthLayout,
            vk::VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
            vk::VK_IMAGE_ASPECT_DEPTH_BIT);
        uint32_t passIndex = 2;
        vk::VkRenderPass pass = v.targetClearDepthPass;
        if (clearColor && clearDepth)
        {
            passIndex = 3;
            pass = v.targetClearBothPass;
        }
        else if (clearColor)
        {
            passIndex = 1;
            pass = v.targetClearColorPass;
        }
        vk::VkClearValue clearValues[2]{};
        clearValues[0].color.r =
            static_cast<float>((color >> 16) & 0xFFu) / 255.0f;
        clearValues[0].color.g =
            static_cast<float>((color >> 8) & 0xFFu) / 255.0f;
        clearValues[0].color.b =
            static_cast<float>(color & 0xFFu) / 255.0f;
        clearValues[0].color.a =
            static_cast<float>((color >> 24) & 0xFFu) / 255.0f;
        clearValues[1].depthStencil.depth = depth;
        clearValues[1].depthStencil.stencil = 0;
        vk::VkRenderPassBeginInfo begin{};
        begin.sType = vk::VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        begin.renderPass = pass;
        begin.framebuffer = target->vkFramebuffers[passIndex];
        begin.renderArea.offset = { 0, 0 };
        begin.renderArea.extent = { target->width, target->height };
        begin.clearValueCount = 2;
        begin.pClearValues = clearValues;
        v.cmdBeginRenderPass(slot.commandBuffer, &begin, 0);
        v.cmdEndRenderPass(slot.commandBuffer);
        return true;
    }

    bool ReadTargetBgraGpu(VulkanPresenter& v, CompatGpuTarget* target,
                             uint8_t* bgra, const uint32_t width,
                             const uint32_t height, const uint32_t pitch,
                             std::string* error)
    {
        if (!target || !target->color.vkImage || !bgra || width == 0 ||
            height == 0 || pitch < width * 4u)
            return SetVulkanError(error, "invalid GPU readback arguments");
        if (target->width != width || target->height != height)
            return SetVulkanError(
                error, "GPU readback size does not match the render target");
        if (!FlushVulkanBatch(v, error))
            return false;
        const uint64_t bytes =
            static_cast<uint64_t>(width) * height * 4u;
        if (!EnsureHostBuffer(v, &v.readbackBuffer, &v.readbackMemory,
                               &v.readbackMapped, &v.readbackBufferSize,
                               bytes, vk::VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                               error))
            return false;
        vk::VkResult result = v.resetCommandBuffer(v.commandBuffer, 0);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkResetCommandBuffer failed (" +
                                              std::to_string(result) + ")");
        vk::VkCommandBufferBeginInfo beginInfo{};
        beginInfo.sType = vk::VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        beginInfo.flags = vk::VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        result = v.beginCommandBuffer(v.commandBuffer, &beginInfo);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkBeginCommandBuffer failed (" +
                                              std::to_string(result) + ")");
        CmdEnsureImageLayout(
            v, v.commandBuffer, target->color.vkImage,
            &target->color.vkLayout,
            vk::VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            vk::VK_IMAGE_ASPECT_COLOR_BIT);
        vk::VkBufferImageCopy region{};
        region.bufferOffset = 0;
        region.bufferRowLength = 0;
        region.bufferImageHeight = 0;
        region.imageSubresource.aspectMask = vk::VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.layerCount = 1;
        region.imageExtent = { width, height, 1 };
        v.cmdCopyImageToBuffer(
            v.commandBuffer, target->color.vkImage,
            vk::VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, v.readbackBuffer, 1,
            &region);
        CmdEnsureImageLayout(
            v, v.commandBuffer, target->color.vkImage,
            &target->color.vkLayout,
            vk::VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            vk::VK_IMAGE_ASPECT_COLOR_BIT);
        if (!SubmitOneTimeCommands(v, error))
            return false;
        const uint8_t* const src =
            static_cast<const uint8_t*>(v.readbackMapped);
        for (uint32_t y = 0; y < height; ++y)
        {
            const uint8_t* const srcRow =
                src + static_cast<size_t>(y) * width * 4u;
            uint8_t* const dst = bgra + static_cast<size_t>(y) * pitch;
            for (uint32_t x = 0; x < width; ++x)
            {
                dst[x * 4 + 0] = srcRow[x * 4 + 2];
                dst[x * 4 + 1] = srcRow[x * 4 + 1];
                dst[x * 4 + 2] = srcRow[x * 4 + 0];
                dst[x * 4 + 3] = srcRow[x * 4 + 3];
            }
        }
        return true;
    }

    bool GetVulkanDrawPipeline(VulkanPresenter& v,
                                 const CompatGpuDrawState* state,
                                 vk::VkPipeline* out,
                                 std::string* error)
    {
        uint32_t cullMode = vk::VK_CULL_MODE_BACK_BIT;
        if (state->cullMode == 1u) // D3DCULL_NONE
            cullMode = vk::VK_CULL_MODE_NONE;
        else if (state->cullMode == 2u) // D3DCULL_CW -> cull front
            cullMode = vk::VK_CULL_MODE_FRONT_BIT;
        const uint32_t depthTest = state->zEnable ? 1u : 0u;
        const uint32_t depthWrite = (state->zEnable && state->zWrite) ? 1u : 0u;
        const uint32_t zfunc =
            state->zFunc >= 1u && state->zFunc <= 8u ? state->zFunc : 4u;
        const uint32_t depthCompareOp = zfunc - 1u;
        const uint32_t blendEnable = state->alphaBlend ? 1u : 0u;
        const uint32_t srcColor =
            blendEnable ? ToVkBlend(state->srcBlend)
                         : vk::VK_BLEND_FACTOR_ONE;
        const uint32_t dstColor =
            blendEnable ? ToVkBlend(state->destBlend)
                         : vk::VK_BLEND_FACTOR_ZERO;
        const uint32_t colorBlendOp =
            blendEnable ? ToVkBlendOp(state->blendOp) : vk::VK_BLEND_OP_ADD;
        const uint32_t srcAlpha =
            blendEnable
                ? ToVkBlend(state->separateAlphaBlend
                                 ? state->srcBlendAlpha
                                 : state->srcBlend)
                : vk::VK_BLEND_FACTOR_ONE;
        const uint32_t dstAlpha =
            blendEnable
                ? ToVkBlend(state->separateAlphaBlend
                                 ? state->destBlendAlpha
                                 : state->destBlend)
                : vk::VK_BLEND_FACTOR_ZERO;
        const uint32_t alphaBlendOp =
            blendEnable
                ? ToVkBlendOp(state->separateAlphaBlend
                                   ? state->blendOpAlpha
                                   : state->blendOp)
                : vk::VK_BLEND_OP_ADD;
        const uint32_t colorWrite = state->colorWrite & 0xFu;

        const std::array<uint32_t, 13> key = {
            cullMode, depthTest, depthWrite, depthCompareOp, blendEnable,
            srcColor, dstColor, colorBlendOp, srcAlpha, dstAlpha,
            alphaBlendOp, colorWrite, state->primitiveType
        };
        const auto found = v.drawPipelines.find(key);
        if (found != v.drawPipelines.end())
        {
            *out = found->second;
            return true;
        }

        vk::VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0].sType =
            vk::VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[0].stage = vk::VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = v.drawVertexModule;
        stages[0].pName = "main";
        stages[1].sType =
            vk::VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[1].stage = vk::VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = v.drawFragmentModule;
        stages[1].pName = "main";

        vk::VkVertexInputBindingDescription binding{};
        binding.binding = 0;
        binding.stride = static_cast<uint32_t>(sizeof(CompatGpuVertex));
        binding.inputRate = 0;
        const vk::VkVertexInputAttributeDescription attributes[5] = {
            { 0, 0, vk::VK_FORMAT_R32G32B32_SFLOAT, 0 },
            { 1, 0, vk::VK_FORMAT_R32G32B32A32_SFLOAT, 12 },
            { 2, 0, vk::VK_FORMAT_R32G32B32A32_SFLOAT, 28 },
            { 3, 0, vk::VK_FORMAT_R32G32_SFLOAT, 44 },
            { 4, 0, vk::VK_FORMAT_R32G32_SFLOAT, 52 },
        };
        vk::VkPipelineVertexInputStateCreateInfo vertexInput{};
        vertexInput.sType =
            vk::VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        vertexInput.vertexBindingDescriptionCount = 1;
        vertexInput.pVertexBindingDescriptions = &binding;
        vertexInput.vertexAttributeDescriptionCount = 5;
        vertexInput.pVertexAttributeDescriptions = attributes;

        vk::VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
        inputAssembly.sType =
            vk::VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        inputAssembly.topology = state->primitiveType - 1u;
        inputAssembly.primitiveRestartEnable = 0;

        vk::VkPipelineViewportStateCreateInfo viewportState{};
        viewportState.sType =
            vk::VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        viewportState.viewportCount = 1;
        viewportState.scissorCount = 1;

        vk::VkPipelineRasterizationStateCreateInfo raster{};
        raster.sType =
            vk::VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        raster.depthClampEnable = 0;
        raster.rasterizerDiscardEnable = 0;
        raster.polygonMode = vk::VK_POLYGON_MODE_FILL;
        raster.cullMode = cullMode;
        raster.frontFace = vk::VK_FRONT_FACE_CLOCKWISE;
        raster.depthBiasEnable = 0;
        raster.lineWidth = 1.0f;

        vk::VkPipelineMultisampleStateCreateInfo multisample{};
        multisample.sType =
            vk::VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        multisample.rasterizationSamples = vk::VK_SAMPLE_COUNT_1_BIT;

        vk::VkPipelineDepthStencilStateCreateInfo depthStencil{};
        depthStencil.sType =
            vk::VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
        depthStencil.depthTestEnable = depthTest;
        depthStencil.depthWriteEnable = depthWrite;
        depthStencil.depthCompareOp =
            depthTest ? depthCompareOp : vk::VK_COMPARE_OP_ALWAYS;
        depthStencil.depthBoundsTestEnable = 0;
        depthStencil.stencilTestEnable = 0;

        vk::VkPipelineColorBlendAttachmentState blendAttachment{};
        blendAttachment.blendEnable = blendEnable;
        blendAttachment.srcColorBlendFactor = srcColor;
        blendAttachment.dstColorBlendFactor = dstColor;
        blendAttachment.colorBlendOp = colorBlendOp;
        blendAttachment.srcAlphaBlendFactor = srcAlpha;
        blendAttachment.dstAlphaBlendFactor = dstAlpha;
        blendAttachment.alphaBlendOp = alphaBlendOp;
        blendAttachment.colorWriteMask =
            ((colorWrite & 1u) ? vk::VK_COLOR_COMPONENT_R_BIT : 0u) |
            ((colorWrite & 2u) ? vk::VK_COLOR_COMPONENT_G_BIT : 0u) |
            ((colorWrite & 4u) ? vk::VK_COLOR_COMPONENT_B_BIT : 0u) |
            ((colorWrite & 8u) ? vk::VK_COLOR_COMPONENT_A_BIT : 0u);

        vk::VkPipelineColorBlendStateCreateInfo colorBlend{};
        colorBlend.sType =
            vk::VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        colorBlend.attachmentCount = 1;
        colorBlend.pAttachments = &blendAttachment;
        colorBlend.blendConstants[0] = 1.0f;
        colorBlend.blendConstants[1] = 1.0f;
        colorBlend.blendConstants[2] = 1.0f;
        colorBlend.blendConstants[3] = 1.0f;

        const uint32_t dynamicStates[2] = {
            vk::VK_DYNAMIC_STATE_VIEWPORT, vk::VK_DYNAMIC_STATE_SCISSOR
        };
        vk::VkPipelineDynamicStateCreateInfo dynamicState{};
        dynamicState.sType =
            vk::VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        dynamicState.dynamicStateCount = 2;
        dynamicState.pDynamicStates = dynamicStates;

        vk::VkGraphicsPipelineCreateInfo pipelineInfo{};
        pipelineInfo.sType =
            vk::VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        pipelineInfo.stageCount = 2;
        pipelineInfo.pStages = stages;
        pipelineInfo.pVertexInputState = &vertexInput;
        pipelineInfo.pInputAssemblyState = &inputAssembly;
        pipelineInfo.pViewportState = &viewportState;
        pipelineInfo.pRasterizationState = &raster;
        pipelineInfo.pMultisampleState = &multisample;
        pipelineInfo.pDepthStencilState = &depthStencil;
        pipelineInfo.pColorBlendState = &colorBlend;
        pipelineInfo.pDynamicState = &dynamicState;
        pipelineInfo.layout = v.drawPipelineLayout;
        pipelineInfo.renderPass = v.targetDrawPass;
        pipelineInfo.subpass = 0;
        pipelineInfo.basePipelineHandle = 0;
        pipelineInfo.basePipelineIndex = -1;

        vk::VkPipeline pipeline = 0;
        const vk::VkResult result = v.createGraphicsPipelines(
            v.device, 0, 1, &pipelineInfo, nullptr, &pipeline);
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(
                error, "vkCreateGraphicsPipelines failed (" +
                           std::to_string(result) + ")");
        v.drawPipelines[key] = pipeline;
        *out = pipeline;
        return true;
    }

    bool DrawGpuVulkan(VulkanPresenter& v, CompatGpuTarget* target,
                        const CompatGpuDrawState* state,
                        const CompatGpuVertex* vertices,
                        const uint32_t vertexCount, std::string* error)
    {
        if (!target || !target->color.vkImage || !state || !vertices ||
            vertexCount == 0)
            return SetVulkanError(error, "invalid GPU draw arguments");
        if (state->primitiveType < 1u || state->primitiveType > 6u)
            return SetVulkanError(error, "unsupported primitive type");
        ProfileScope profileDraw("vk_draw");
        if (!EnsureVulkanGpu(v, error))
            return false;

        vk::VkPipeline pipeline = 0;
        {
            ProfileScope profilePipeline("vk_pipeline");
            if (!GetVulkanDrawPipeline(v, state, &pipeline, error))
                return false;
        }

        const uint32_t stageCount =
            state->stageCount > 2 ? 2 : state->stageCount;
        vk::VkImageView texViews[2] = { v.dummyView, v.dummyView };
        vk::VkSampler texSamplers[2] = { 0, 0 };
        bool hasTex[2] = { false, false };
        for (uint32_t i = 0; i < 2; ++i)
        {
            const CompatGpuStage& stage = state->stages[i];
            const bool active = i < stageCount;
            hasTex[i] = active && stage.hasTexture && stage.texture &&
                         stage.texture->vkImage;
            if (hasTex[i])
            {
                texViews[i] = stage.texture->vkView;
                texSamplers[i] = GetVulkanSampler(
                    v, stage.addressU, stage.addressV, stage.magFilter,
                    stage.minFilter);
            }
            else
            {
                texSamplers[i] = GetVulkanSampler(v, 1, 1, 2, 2);
            }
            if (!texSamplers[i])
                return SetVulkanError(error, "vkCreateSampler failed");
        }

        if (!v.batchRecording)
        {
            if (!EnsureDrawBatch(v, error))
                return false;
        }
        VulkanPresenter::VulkanBatchSlot& slot =
            v.batchSlots[v.batchSlotIndex];

        const uint64_t vertexBytes =
            static_cast<uint64_t>(vertexCount) * sizeof(CompatGpuVertex);
        const uint64_t uniformStride = 256;
        if (v.batchVertexOffset + vertexBytes > slot.vertexBufferSize ||
            v.batchUniformOffset + uniformStride > slot.uniformBufferSize)
        {
            if (!FlushVulkanBatch(v, error))
                return false;
            if (!EnsureDrawBatch(v, error))
                return false;
        }
        {
            // Pre-size for a typical mission frame (roughly 100k vertices and
            // several hundred draws) so a frame is recorded in one batch.
            const uint64_t minVertex = 8u * 1024u * 1024u;
            const uint64_t neededVertex =
                std::max<uint64_t>(minVertex, vertexBytes);
            if (slot.vertexBufferSize < neededVertex)
            {
                const uint64_t wantV = std::max<uint64_t>(
                    slot.vertexBufferSize * 2u, neededVertex);
                if (!EnsureHostBuffer(
                        v, &slot.vertexBuffer, &slot.vertexMemory,
                        &slot.vertexMapped, &slot.vertexBufferSize, wantV,
                        vk::VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, error))
                    return false;
            }
            const uint64_t minUniform = uniformStride * 16384u;
            if (slot.uniformBufferSize < minUniform)
            {
                const uint64_t wantU = std::max<uint64_t>(
                    slot.uniformBufferSize * 2u, minUniform);
                if (!EnsureHostBuffer(
                        v, &slot.uniformBuffer, &slot.uniformMemory,
                        &slot.uniformMapped, &slot.uniformBufferSize, wantU,
                        vk::VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, error))
                    return false;
            }
        }

        constexpr uint32_t kDescriptorChunk = 1024u;
        auto allocateChunk = [&](VulkanPresenter::VulkanBatchSlot& s) {
            const size_t base = s.cachedSets.size();
            s.cachedSets.resize(base + kDescriptorChunk);
            std::vector<vk::VkDescriptorSetLayout> layouts(
                kDescriptorChunk, v.drawSetLayout);
            vk::VkDescriptorSetAllocateInfo alloc{};
            alloc.sType =
                vk::VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
            alloc.descriptorPool = s.drawPool;
            alloc.descriptorSetCount = kDescriptorChunk;
            alloc.pSetLayouts = layouts.data();
            const vk::VkResult r =
                v.allocateDescriptorSets(v.device, &alloc,
                                         &s.cachedSets[base]);
            if (r != vk::VK_SUCCESS)
                s.cachedSets.resize(base);
            return r;
        };
        if (slot.nextCachedSet >= slot.cachedSets.size())
        {
            vk::VkResult r = allocateChunk(slot);
            if (r != vk::VK_SUCCESS)
            {
                if (!FlushVulkanBatch(v, error))
                    return false;
                if (!EnsureDrawBatch(v, error))
                    return false;
                r = allocateChunk(slot);
                if (r != vk::VK_SUCCESS)
                    return SetVulkanError(
                        error, "vkAllocateDescriptorSets failed (" +
                                   std::to_string(r) + ")");
            }
        }
        vk::VkDescriptorSet set = slot.cachedSets[slot.nextCachedSet++];

        for (uint32_t i = 0; i < 2; ++i)
        {
            if (hasTex[i] && state->stages[i].texture != &target->color &&
                state->stages[i].texture->vkLayout !=
                    vk::VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            {
                CmdEnsureImageLayout(
                    v, slot.commandBuffer,
                    state->stages[i].texture->vkImage,
                    &state->stages[i].texture->vkLayout,
                    vk::VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    vk::VK_IMAGE_ASPECT_COLOR_BIT);
            }
        }

        const uint64_t vertexOffset = v.batchVertexOffset;
        const uint64_t uniformOffset = v.batchUniformOffset;
        std::memcpy(static_cast<uint8_t*>(slot.vertexMapped) + vertexOffset,
                     vertices, static_cast<size_t>(vertexBytes));

        VkDrawUniforms uniforms{};
        float wv[16];
        float wvp[16];
        MultiplyMatrix(state->world, state->view, wv);
        MultiplyMatrix(wv, state->projection, wvp);
        std::memcpy(uniforms.wvp, wvp, sizeof(wvp));
        uniforms.targetSize[0] = static_cast<float>(target->width);
        uniforms.targetSize[1] = static_cast<float>(target->height);
        uniforms.pretransformed = state->pretransformed ? 1 : 0;
        uniforms.hasTex0 = hasTex[0] ? 1 : 0;
        uniforms.hasTex1 = hasTex[1] ? 1 : 0;
        uniforms.stageCount = static_cast<int32_t>(stageCount);
        uniforms.coord0 = static_cast<int32_t>(state->stages[0].coordSet);
        uniforms.colorOp0 = static_cast<int32_t>(state->stages[0].colorOp);
        uniforms.colorArg10 =
            static_cast<int32_t>(state->stages[0].colorArg1);
        uniforms.colorArg20 =
            static_cast<int32_t>(state->stages[0].colorArg2);
        uniforms.alphaOp0 = static_cast<int32_t>(state->stages[0].alphaOp);
        uniforms.alphaArg10 =
            static_cast<int32_t>(state->stages[0].alphaArg1);
        uniforms.alphaArg20 =
            static_cast<int32_t>(state->stages[0].alphaArg2);
        uniforms.coord1 = static_cast<int32_t>(state->stages[1].coordSet);
        uniforms.colorOp1 = static_cast<int32_t>(state->stages[1].colorOp);
        uniforms.colorArg11 =
            static_cast<int32_t>(state->stages[1].colorArg1);
        uniforms.colorArg21 =
            static_cast<int32_t>(state->stages[1].colorArg2);
        uniforms.alphaOp1 = static_cast<int32_t>(state->stages[1].alphaOp);
        uniforms.alphaArg11 =
            static_cast<int32_t>(state->stages[1].alphaArg1);
        uniforms.alphaArg21 =
            static_cast<int32_t>(state->stages[1].alphaArg2);
        std::memcpy(uniforms.tFactor, state->textureFactor,
                    sizeof(uniforms.tFactor));
        uniforms.alphaTest = state->alphaTest ? 1 : 0;
        uniforms.alphaRef = state->alphaRef;
        uniforms.alphaFunc = static_cast<int32_t>(state->alphaFunc);
        uniforms.minZ = state->minZ;
        uniforms.maxZ = state->maxZ;
        uniforms.colorArg00 =
            static_cast<int32_t>(state->stages[0].colorArg0);
        uniforms.alphaArg00 =
            static_cast<int32_t>(state->stages[0].alphaArg0);
        uniforms.colorArg01 =
            static_cast<int32_t>(state->stages[1].colorArg0);
        uniforms.alphaArg01 =
            static_cast<int32_t>(state->stages[1].alphaArg0);
        std::memcpy(static_cast<uint8_t*>(slot.uniformMapped) + uniformOffset,
                     &uniforms, sizeof(uniforms));

        vk::VkDescriptorImageInfo imageInfos[2]{};
        for (uint32_t i = 0; i < 2; ++i)
        {
            imageInfos[i].sampler = texSamplers[i];
            imageInfos[i].imageView = texViews[i];
            imageInfos[i].imageLayout =
                vk::VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }
        vk::VkDescriptorBufferInfo bufferInfo{};
        bufferInfo.buffer = slot.uniformBuffer;
        bufferInfo.offset = uniformOffset;
        bufferInfo.range = sizeof(VkDrawUniforms);

        ProfileScope profileRecord("vk_record");
        vk::VkWriteDescriptorSet writes[3]{};
        writes[0].sType = vk::VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[0].dstSet = set;
        writes[0].dstBinding = 0;
        writes[0].descriptorCount = 1;
        writes[0].descriptorType =
            vk::VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[0].pImageInfo = &imageInfos[0];
        writes[1] = writes[0];
        writes[1].dstBinding = 1;
        writes[1].pImageInfo = &imageInfos[1];
        writes[2].sType = vk::VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[2].dstSet = set;
        writes[2].dstBinding = 2;
        writes[2].descriptorCount = 1;
        writes[2].descriptorType = vk::VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        writes[2].pBufferInfo = &bufferInfo;
        v.updateDescriptorSets(v.device, 3, writes, 0, nullptr);

        vk::VkViewport viewport{};
        if (state->pretransformed)
        {
            viewport.x = 0.0f;
            viewport.y = 0.0f;
            viewport.width = static_cast<float>(target->width);
            viewport.height = static_cast<float>(target->height);
        }
        else
        {
            const uint32_t vx = state->viewportX;
            const uint32_t vy = state->viewportY;
            const uint32_t vw =
                state->viewportWidth ? state->viewportWidth : target->width;
            const uint32_t vh = state->viewportHeight ? state->viewportHeight
                                                       : target->height;
            viewport.x = static_cast<float>(vx);
            viewport.y = static_cast<float>(vy);
            viewport.width = static_cast<float>(vw);
            viewport.height = static_cast<float>(vh);
        }
        viewport.minDepth = 0.0f;
        viewport.maxDepth = 1.0f;

        vk::VkRect2D scissor{};
        if (state->scissor)
        {
            const int32_t x0 = state->scissorX0;
            const int32_t y0 = state->scissorY0;
            const int32_t x1 = state->scissorX1;
            const int32_t y1 = state->scissorY1;
            const int32_t w = x1 - x0;
            const int32_t h = y1 - y0;
            if (w > 0 && h > 0)
            {
                scissor.offset = { x0, y0 };
                scissor.extent = { static_cast<uint32_t>(w),
                                    static_cast<uint32_t>(h) };
            }
            else
            {
                scissor.offset = { 0, 0 };
                scissor.extent = { 0, 0 };
            }
        }
        else
        {
            scissor.offset = { 0, 0 };
            scissor.extent = { target->width, target->height };
        }

        if (!v.batchRenderPassOpen ||
            v.batchRenderTarget != target)
        {
            CloseVulkanDrawPass(v);
            CmdEnsureImageLayout(
                v, slot.commandBuffer, target->color.vkImage,
                &target->color.vkLayout,
                vk::VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                vk::VK_IMAGE_ASPECT_COLOR_BIT);
            CmdEnsureImageLayout(
                v, slot.commandBuffer, target->vkDepthImage,
                &target->vkDepthLayout,
                vk::VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                vk::VK_IMAGE_ASPECT_DEPTH_BIT);
            vk::VkRenderPassBeginInfo begin{};
            begin.sType = vk::VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
            begin.renderPass = v.targetDrawPass;
            begin.framebuffer = target->vkFramebuffers[0];
            begin.renderArea.offset = { 0, 0 };
            begin.renderArea.extent = { target->width, target->height };
            v.cmdBeginRenderPass(slot.commandBuffer, &begin, 0);
            v.batchRenderPassOpen = true;
            v.batchRenderTarget = target;
        }
        v.cmdBindPipeline(slot.commandBuffer,
                           vk::VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        v.cmdBindDescriptorSets(
            slot.commandBuffer, vk::VK_PIPELINE_BIND_POINT_GRAPHICS,
            v.drawPipelineLayout, 0, 1, &set, 0, nullptr);
        const vk::VkBuffer vb = slot.vertexBuffer;
        v.cmdBindVertexBuffers(slot.commandBuffer, 0, 1, &vb,
                                 &vertexOffset);
        v.cmdSetViewport(slot.commandBuffer, 0, 1, &viewport);
        v.cmdSetScissor(slot.commandBuffer, 0, 1, &scissor);
        v.cmdDraw(slot.commandBuffer, vertexCount, 1, 0, 0);

        v.batchVertexOffset += vertexBytes;
        v.batchUniformOffset += uniformStride;
        ++v.batchDrawCount;
        return true;
    }

    bool PresentGpuVulkan(VulkanPresenter& v, CompatGpuTarget* target,
                           const uint8_t* overlayRgba,
                           const uint32_t overlayWidth,
                           const uint32_t overlayHeight,
                           std::string* error)
    {
        if (!target || !target->color.vkImage)
            return SetVulkanError(error, "GPU target is not initialized");
        ProfileTick();
        if (!EnsureVulkanGpu(v, error))
            return false;
        if (!EnsureVulkan(v, target->width, target->height, error))
            return false;
        if (!EnsureVulkanSwapchainGpu(v, error))
            return false;
        {
            ProfileScope profileEnsure("vk_ensure_batch");
            if (!EnsureDrawBatch(v, error))
                return false;
        }
        VulkanPresenter::VulkanBatchSlot& slot =
            v.batchSlots[v.batchSlotIndex];

        const bool hasOverlay = overlayRgba && overlayWidth && overlayHeight;
        if (hasOverlay)
        {
            if (!v.overlayImage || v.overlayWidth != overlayWidth ||
                v.overlayHeight != overlayHeight)
            {
                if (v.device)
                    DestroyVkImage(v, &v.overlayImage, &v.overlayMemory,
                                    &v.overlayView);
                v.overlayImage = 0;
                v.overlayMemory = 0;
                v.overlayView = 0;
                v.overlayLayout = vk::VK_IMAGE_LAYOUT_UNDEFINED;
                if (!CreateVkImage(
                        v, overlayWidth, overlayHeight,
                        vk::VK_FORMAT_R8G8B8A8_UNORM,
                        vk::VK_IMAGE_USAGE_SAMPLED_BIT |
                            vk::VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                        &v.overlayImage, &v.overlayMemory, &v.overlayView,
                        error))
                    return false;
                v.overlayWidth = overlayWidth;
                v.overlayHeight = overlayHeight;
            }
        }

        uint32_t imageIndex = 0;
        vk::VkResult result = vk::VK_SUCCESS;
        {
            ProfileScope profileAcquire("vk_acquire");
            result = v.acquireNextImageKHR(
                v.device, v.swapchain, 0xFFFFFFFFFFFFFFFFull,
                slot.imageAvailable, 0, &imageIndex);
        }
        if (result == vk::VK_ERROR_OUT_OF_DATE_KHR ||
            result == vk::VK_SUBOPTIMAL_KHR ||
            result == vk::VK_ERROR_SURFACE_LOST_KHR)
        {
            if (!RecoverVulkanSurface(
                    v, target->width, target->height,
                    result == vk::VK_ERROR_SURFACE_LOST_KHR, error))
                return false;
            if (!EnsureVulkanSwapchainGpu(v, error))
                return false;
            result = v.acquireNextImageKHR(
                v.device, v.swapchain, 0xFFFFFFFFFFFFFFFFull,
                slot.imageAvailable, 0, &imageIndex);
        }
        if (result == vk::VK_SUBOPTIMAL_KHR)
            v.recreatePending = true;
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkAcquireNextImageKHR failed (" +
                                              std::to_string(result) + ")");

        // Record the overlay upload and presentation in the same command
        // buffer as the frame's draw batch, so the whole frame is submitted
        // once.
        CloseVulkanDrawPass(v);
        auto resetBatch = [&v]() {
            v.batchRecording = false;
            v.batchRenderPassOpen = false;
            v.batchRenderTarget = nullptr;
            v.batchVertexOffset = 0;
            v.batchUniformOffset = 0;
            v.batchDrawCount = 0;
            v.batchFrameOpen = false;
        };

        if (hasOverlay)
        {
            if (!RecordUploadVulkanImageData(
                    v, slot.commandBuffer, v.overlayImage,
                    &v.overlayLayout, overlayWidth, overlayHeight, overlayRgba,
                    error))
            {
                resetBatch();
                return false;
            }
        }

        vk::VkSampler targetSampler = GetVulkanSampler(v, 3, 3, 2, 2);
        if (!targetSampler)
        {
            resetBatch();
            return SetVulkanError(error, "vkCreateSampler failed");
        }
        vk::VkDescriptorImageInfo targetInfo{};
        targetInfo.sampler = targetSampler;
        targetInfo.imageView = target->color.vkView;
        targetInfo.imageLayout = vk::VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        vk::VkWriteDescriptorSet write{};
        write.sType = vk::VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet = v.presentTargetSet;
        write.dstBinding = 0;
        write.descriptorCount = 1;
        write.descriptorType =
            vk::VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.pImageInfo = &targetInfo;
        v.updateDescriptorSets(v.device, 1, &write, 0, nullptr);
        if (hasOverlay)
        {
            vk::VkSampler overlaySampler = GetVulkanSampler(v, 3, 3, 1, 1);
            if (!overlaySampler)
            {
                resetBatch();
                return SetVulkanError(error, "vkCreateSampler failed");
            }
            vk::VkDescriptorImageInfo overlayInfo{};
            overlayInfo.sampler = overlaySampler;
            overlayInfo.imageView = v.overlayView;
            overlayInfo.imageLayout =
                vk::VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            write.dstSet = v.presentOverlaySet;
            write.pImageInfo = &overlayInfo;
            v.updateDescriptorSets(v.device, 1, &write, 0, nullptr);
        }

        CmdEnsureImageLayout(
            v, slot.commandBuffer, target->color.vkImage,
            &target->color.vkLayout,
            vk::VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            vk::VK_IMAGE_ASPECT_COLOR_BIT);

        vk::VkClearValue clear{};
        clear.color.r = 0.0f;
        clear.color.g = 0.0f;
        clear.color.b = 0.0f;
        clear.color.a = 1.0f;
        vk::VkRenderPassBeginInfo begin{};
        begin.sType = vk::VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        begin.renderPass = v.swapchainRenderPass;
        begin.framebuffer = v.swapchainFramebuffers[imageIndex];
        begin.renderArea.offset = { 0, 0 };
        begin.renderArea.extent = { v.swapchainWidth, v.swapchainHeight };
        begin.clearValueCount = 1;
        begin.pClearValues = &clear;
        v.cmdBeginRenderPass(slot.commandBuffer, &begin, 0);

        vk::VkViewport viewport{};
        viewport.x = 0.0f;
        viewport.y = 0.0f;
        viewport.width = static_cast<float>(v.swapchainWidth);
        viewport.height = static_cast<float>(v.swapchainHeight);
        viewport.minDepth = 0.0f;
        viewport.maxDepth = 1.0f;
        vk::VkRect2D scissor{};
        scissor.offset = { 0, 0 };
        scissor.extent = { v.swapchainWidth, v.swapchainHeight };
        v.cmdSetViewport(slot.commandBuffer, 0, 1, &viewport);
        v.cmdSetScissor(slot.commandBuffer, 0, 1, &scissor);
        v.cmdBindPipeline(slot.commandBuffer,
                           vk::VK_PIPELINE_BIND_POINT_GRAPHICS,
                           v.presentPipeline);
        const vk::VkBuffer vb = v.presentVbo;
        const uint64_t vbOffset = 0;
        v.cmdBindVertexBuffers(slot.commandBuffer, 0, 1, &vb, &vbOffset);
        v.cmdBindDescriptorSets(slot.commandBuffer,
                                 vk::VK_PIPELINE_BIND_POINT_GRAPHICS,
                                 v.presentPipelineLayout, 0, 1,
                                 &v.presentTargetSet, 0, nullptr);
        v.cmdDraw(slot.commandBuffer, 6, 1, 0, 0);

        if (hasOverlay)
        {
            vk::VkViewport overlayViewport{};
            overlayViewport.x = 0.0f;
            overlayViewport.y = 0.0f;
            overlayViewport.width = static_cast<float>(overlayWidth);
            overlayViewport.height = static_cast<float>(overlayHeight);
            overlayViewport.minDepth = 0.0f;
            overlayViewport.maxDepth = 1.0f;
            vk::VkRect2D overlayScissor{};
            overlayScissor.offset = { 0, 0 };
            overlayScissor.extent = { overlayWidth, overlayHeight };
            v.cmdSetViewport(slot.commandBuffer, 0, 1, &overlayViewport);
            v.cmdSetScissor(slot.commandBuffer, 0, 1, &overlayScissor);
            v.cmdBindPipeline(slot.commandBuffer,
                               vk::VK_PIPELINE_BIND_POINT_GRAPHICS,
                               v.presentOverlayPipeline);
            v.cmdBindDescriptorSets(
                slot.commandBuffer, vk::VK_PIPELINE_BIND_POINT_GRAPHICS,
                v.presentPipelineLayout, 0, 1, &v.presentOverlaySet, 0,
                nullptr);
            v.cmdDraw(slot.commandBuffer, 6, 1, 0, 0);
        }
        v.cmdEndRenderPass(slot.commandBuffer);

        result = v.endCommandBuffer(slot.commandBuffer);
        if (result != vk::VK_SUCCESS)
        {
            resetBatch();
            return SetVulkanError(error, "vkEndCommandBuffer failed (" +
                                              std::to_string(result) + ")");
        }

        vk::VkSemaphore waitSemaphores[2] = {};
        uint32_t waitStages[2] = {};
        uint32_t waitCount = 0;
        if (v.lastSubmittedSlot >= 0)
        {
            waitSemaphores[waitCount] =
                v.batchSlots[v.lastSubmittedSlot].frameDone;
            waitStages[waitCount] = vk::VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
            ++waitCount;
        }
        waitSemaphores[waitCount] = slot.imageAvailable;
        waitStages[waitCount] =
            vk::VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        ++waitCount;
        vk::VkSemaphore signalSemaphores[2] = {
            slot.frameDone,
            v.renderFinishedSemaphores[imageIndex]
        };
        vk::VkSubmitInfo submit{};
        submit.sType = vk::VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submit.waitSemaphoreCount = waitCount;
        submit.pWaitSemaphores = waitSemaphores;
        submit.pWaitDstStageMask = waitStages;
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &slot.commandBuffer;
        submit.signalSemaphoreCount = 2;
        submit.pSignalSemaphores = signalSemaphores;
        {
            ProfileScope profileSubmit("vk_submit");
            result = v.queueSubmit(v.queue, 1, &submit, slot.fence);
        }
        if (result != vk::VK_SUCCESS)
        {
            resetBatch();
            return SetVulkanError(error, "vkQueueSubmit failed (" +
                                              std::to_string(result) + ")");
        }
        slot.busy = true;
        v.lastSubmittedSlot = static_cast<int32_t>(v.batchSlotIndex);

        vk::VkPresentInfoKHR present{};
        present.sType = vk::VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        present.waitSemaphoreCount = 1;
        present.pWaitSemaphores = &v.renderFinishedSemaphores[imageIndex];
        present.swapchainCount = 1;
        present.pSwapchains = &v.swapchain;
        present.pImageIndices = &imageIndex;
        {
            ProfileScope profilePresent("vk_present");
            result = v.queuePresentKHR(v.queue, &present);
        }
        resetBatch();
        if (result == vk::VK_ERROR_OUT_OF_DATE_KHR ||
            result == vk::VK_SUBOPTIMAL_KHR ||
            result == vk::VK_ERROR_SURFACE_LOST_KHR)
        {
            if (result == vk::VK_ERROR_SURFACE_LOST_KHR)
                v.surfaceDirty = true;
            v.recreatePending = true;
            return true;
        }
        if (result != vk::VK_SUCCESS)
            return SetVulkanError(error, "vkQueuePresentKHR failed (" +
                                              std::to_string(result) + ")");
        return true;
    }

    void DestroyVulkan(VulkanPresenter& v)
    {
        if (v.device)
        {
            if (v.queue)
                v.queueWaitIdle(v.queue);
            DestroyVulkanSwapchain(v);
            DestroyVulkanGpu(v);
            for (uint32_t i = 0;
                 i < VulkanPresenter::kBatchSlotCount; ++i)
            {
                VulkanPresenter::VulkanBatchSlot& slot = v.batchSlots[i];
                if (slot.frameDone)
                    v.destroySemaphore(v.device, slot.frameDone, nullptr);
                if (slot.imageAvailable)
                    v.destroySemaphore(v.device, slot.imageAvailable, nullptr);
                if (slot.fence)
                    v.destroyFence(v.device, slot.fence, nullptr);
                slot.frameDone = 0;
                slot.imageAvailable = 0;
                slot.fence = 0;
                slot.busy = false;
            }
            if (v.renderFinished)
                v.destroySemaphore(v.device, v.renderFinished, nullptr);
            if (v.imageAvailable)
                v.destroySemaphore(v.device, v.imageAvailable, nullptr);
            if (v.commandPool)
                v.destroyCommandPool(v.device, v.commandPool, nullptr);
            if (v.destroyDevice)
                v.destroyDevice(v.device, nullptr);
        }
        if (v.instance && v.destroySurfaceKHR && v.surface)
            v.destroySurfaceKHR(v.instance, v.surface, nullptr);
        if (v.instance && v.destroyInstance)
            v.destroyInstance(v.instance, nullptr);
        if (v.library)
            dlclose(v.library);
        v.device = nullptr;
        v.instance = nullptr;
        v.surface = 0;
        v.surfaceNativeWindow = nullptr;
        v.surfaceDirty = false;
        v.surfaceTransient = false;
        g_VulkanSurfaceRecreateRequested = false;
        v.library = nullptr;
        v.description.clear();
        v.swapchainImages.clear();
    }
}

struct CompatHardwarePresenter
{
    CompatRendererKind kind = CompatRendererKind::Software;
    GlPresenter gl;
    VulkanPresenter vulkan;
};

COMPAT_ALIGNED_STACK CompatGpuTexture* CompatGpuTextureCreate()
{
    return new CompatGpuTexture();
}

COMPAT_ALIGNED_STACK CompatGpuTarget* CompatGpuTargetCreate()
{
    return new CompatGpuTarget();
}

COMPAT_ALIGNED_STACK CompatGpuTexture* CompatGpuTargetTexture(
    CompatGpuTarget* target)
{
    return target ? &target->color : nullptr;
}

COMPAT_ALIGNED_STACK bool CompatGpuTextureUpload(
    CompatHardwarePresenter* presenter, CompatGpuTexture* texture,
    const uint32_t width, const uint32_t height, const uint8_t* rgba,
    std::string* error)
{
    if (!presenter)
    {
        if (error)
            *error = "GPU presenter required for GPU texture upload";
        return false;
    }
    if (!texture || !rgba || width == 0 || height == 0)
    {
        if (error)
            *error = "invalid GPU texture upload arguments";
        return false;
    }
    if (presenter->kind == CompatRendererKind::Vulkan)
    {
        VulkanPresenter& vulkan = presenter->vulkan;
        if (!EnsureTextureGpu(vulkan, texture, width, height, error))
            return false;
        if (!UploadVulkanImageData(vulkan, texture->vkImage,
                                     &texture->vkLayout, width, height, rgba,
                                     error))
            return false;
        texture->width = width;
        texture->height = height;
        texture->uploaded = true;
        return true;
    }
    if (presenter->kind != CompatRendererKind::OpenGL)
    {
        if (error)
            *error = "OpenGL or Vulkan presenter required for GPU texture "
                     "upload";
        return false;
    }
    GlPresenter& gl = presenter->gl;
    if (!EnsureDrawReady(gl, error))
        return false;
    GlApi& g = gl.gl;
    if (!texture->glTexture)
        g.GenTextures(1, &texture->glTexture);
    if (!texture->glTexture)
    {
        if (error)
            *error = "glGenTextures failed for GPU sampler texture";
        return false;
    }
    g.ActiveTexture(kGlTexture0);
    gl.activeTexture = kGlTexture0;
    g.BindTexture(kGlTexture2D, texture->glTexture);
    gl.boundTexture[0] = texture->glTexture;
    g.PixelStorei(kGlUnpackAlignment, 1);
    if (texture->width == width && texture->height == height &&
        texture->uploaded)
    {
        g.TexSubImage2D(kGlTexture2D, 0, 0, 0, static_cast<int32_t>(width),
                         static_cast<int32_t>(height), kGlRgba,
                         kGlUnsignedByte, rgba);
    }
    else
    {
        g.TexImage2D(kGlTexture2D, 0, static_cast<int32_t>(kGlRgba8),
                      static_cast<int32_t>(width),
                      static_cast<int32_t>(height), 0, kGlRgba,
                      kGlUnsignedByte, rgba);
    }
    texture->width = width;
    texture->height = height;
    texture->uploaded = true;
    return true;
}

COMPAT_ALIGNED_STACK bool CompatGpuTargetEnsure(
    CompatHardwarePresenter* presenter, CompatGpuTarget* target,
    const uint32_t width, const uint32_t height, std::string* error)
{
    if (!presenter)
    {
        if (error)
            *error = "GPU presenter required for GPU target";
        return false;
    }
    if (!target || width == 0 || height == 0)
    {
        if (error)
            *error = "invalid GPU target";
        return false;
    }
    if (presenter->kind == CompatRendererKind::Vulkan)
        return EnsureTargetGpu(presenter->vulkan, target, width, height,
                                error);
    if (presenter->kind != CompatRendererKind::OpenGL)
    {
        if (error)
            *error = "OpenGL or Vulkan presenter required for GPU target";
        return false;
    }
    GlPresenter& gl = presenter->gl;
    if (!EnsureDrawReady(gl, error))
        return false;
    if (!EnsureDrawTarget(gl, target, width, height, error))
        return false;
    return true;
}

COMPAT_ALIGNED_STACK bool CompatGpuTargetUploadBgra(
    CompatHardwarePresenter* presenter, CompatGpuTarget* target,
    const uint8_t* bgra, const uint32_t width, const uint32_t height,
    const uint32_t pitch, std::string* error)
{
    if (!presenter)
    {
        if (error)
            *error = "GPU presenter required for GPU target upload";
        return false;
    }
    if (!target || !bgra || width == 0 || height == 0)
    {
        if (error)
            *error = "invalid GPU target upload arguments";
        return false;
    }
    if (presenter->kind == CompatRendererKind::Vulkan)
    {
        VulkanPresenter& vulkan = presenter->vulkan;
        if (!EnsureTargetGpu(vulkan, target, width, height, error))
            return false;
        std::vector<uint8_t> rgba;
        if (!ConvertBgraToRgba(bgra, width, height, pitch, rgba))
        {
            if (error)
                *error = "invalid BGRA source for GPU target upload";
            return false;
        }
        if (!UploadVulkanImageData(vulkan, target->color.vkImage,
                                     &target->color.vkLayout, width, height,
                                     rgba.data(), error))
            return false;
        target->color.uploaded = true;
        return true;
    }
    if (presenter->kind != CompatRendererKind::OpenGL)
    {
        if (error)
            *error = "OpenGL or Vulkan presenter required for GPU target "
                     "upload";
        return false;
    }
    GlPresenter& gl = presenter->gl;
    if (!EnsureDrawReady(gl, error))
        return false;
    if (!target->fbo || target->width != width || target->height != height)
    {
        if (!EnsureDrawTarget(gl, target, width, height, error))
            return false;
    }
    std::vector<uint8_t> rgba;
    if (!ConvertBgraToRgba(bgra, width, height, pitch, rgba))
    {
        if (error)
            *error = "invalid BGRA source for GPU target upload";
        return false;
    }
    gl.gl.ActiveTexture(kGlTexture0);
    gl.activeTexture = kGlTexture0;
    gl.gl.BindTexture(kGlTexture2D, target->color.glTexture);
    gl.boundTexture[0] = target->color.glTexture;
    gl.gl.PixelStorei(kGlUnpackAlignment, 1);
    gl.gl.TexSubImage2D(kGlTexture2D, 0, 0, 0, static_cast<int32_t>(width),
                         static_cast<int32_t>(height), kGlRgba,
                         kGlUnsignedByte, rgba.data());
    target->color.uploaded = true;
    return true;
}

COMPAT_ALIGNED_STACK bool CompatGpuTargetClear(
    CompatHardwarePresenter* presenter, CompatGpuTarget* target,
    const bool clearColor, const uint32_t color, const bool clearDepth,
    const float depth, std::string* error)
{
    if (!presenter)
    {
        if (error)
            *error = "GPU presenter required for GPU clear";
        return false;
    }
    if (!target)
    {
        if (error)
            *error = "GPU target is not initialized";
        return false;
    }
    if (presenter->kind == CompatRendererKind::Vulkan)
        return ClearTargetGpu(presenter->vulkan, target, clearColor, color,
                               clearDepth, depth, error);
    if (presenter->kind != CompatRendererKind::OpenGL)
    {
        if (error)
            *error = "OpenGL or Vulkan presenter required for GPU clear";
        return false;
    }
    if (!target->fbo)
    {
        if (error)
            *error = "GPU target is not initialized";
        return false;
    }
    GlPresenter& gl = presenter->gl;
    if (!EnsureDrawReady(gl, error))
        return false;
    GlApi& g = gl.gl;
    InvalidateGlRenderState(gl);
    BindGlFramebuffer(gl, target->fbo);
    g.Disable(kGlScissorTest);
    g.ColorMask(1, 1, 1, 1);
    g.DepthMask(clearDepth ? 1 : 0);
    if (clearColor)
    {
        g.ClearColor(static_cast<float>((color >> 16) & 0xFFu) / 255.0f,
                      static_cast<float>((color >> 8) & 0xFFu) / 255.0f,
                      static_cast<float>(color & 0xFFu) / 255.0f,
                      static_cast<float>((color >> 24) & 0xFFu) / 255.0f);
    }
    if (clearDepth)
        g.ClearDepth(static_cast<double>(depth));
    uint32_t mask = 0;
    if (clearColor)
        mask |= kGlColorBufferBit;
    if (clearDepth)
        mask |= kGlDepthBufferBit;
    if (mask)
        g.Clear(mask);
    BindGlFramebuffer(gl, 0);
    return true;
}

COMPAT_ALIGNED_STACK bool CompatGpuTargetReadBgra(
    CompatHardwarePresenter* presenter, const CompatGpuTarget* target,
    uint8_t* bgra, const uint32_t width, const uint32_t height,
    const uint32_t pitch, std::string* error)
{
    if (!presenter)
    {
        if (error)
            *error = "GPU presenter required for GPU readback";
        return false;
    }
    if (!target || !bgra || width == 0 || height == 0 ||
        pitch < width * 4u)
    {
        if (error)
            *error = "invalid GPU readback arguments";
        return false;
    }
    if (presenter->kind == CompatRendererKind::Vulkan)
        return ReadTargetBgraGpu(presenter->vulkan,
                                  const_cast<CompatGpuTarget*>(target), bgra,
                                  width, height, pitch, error);
    if (presenter->kind != CompatRendererKind::OpenGL)
    {
        if (error)
            *error = "OpenGL or Vulkan presenter required for GPU readback";
        return false;
    }
    if (!target->fbo)
    {
        if (error)
            *error = "GPU target is not initialized";
        return false;
    }
    if (target->width != width || target->height != height)
    {
        if (error)
            *error = "GPU readback size does not match the render target";
        return false;
    }
    GlPresenter& gl = presenter->gl;
    if (!gl.context)
    {
        if (error)
            *error = "no OpenGL context";
        return false;
    }
    SDL_GL_MakeCurrent(gl.window, gl.context);
    GlApi& g = gl.gl;
    std::vector<uint8_t> rgba(static_cast<size_t>(width) * height * 4u);
    BindGlFramebuffer(gl, target->fbo);
    g.PixelStorei(kGlPackAlignment, 1);
    g.ReadPixels(0, 0, static_cast<int32_t>(width),
                  static_cast<int32_t>(height), kGlRgba, kGlUnsignedByte,
                  rgba.data());
    BindGlFramebuffer(gl, 0);
    for (uint32_t y = 0; y < height; ++y)
    {
        const uint8_t* const src = rgba.data() +
                                    static_cast<size_t>(y) * width * 4u;
        uint8_t* const dst = bgra + static_cast<size_t>(y) * pitch;
        for (uint32_t x = 0; x < width; ++x)
        {
            dst[x * 4 + 0] = src[x * 4 + 2];
            dst[x * 4 + 1] = src[x * 4 + 1];
            dst[x * 4 + 2] = src[x * 4 + 0];
            dst[x * 4 + 3] = src[x * 4 + 3];
        }
    }
    return true;
}

COMPAT_ALIGNED_STACK bool CompatGpuDraw(
    CompatHardwarePresenter* presenter, CompatGpuTarget* target,
    const CompatGpuDrawState* state, const CompatGpuVertex* vertices,
    const uint32_t vertexCount, std::string* error)
{
    if (!presenter)
    {
        if (error)
            *error = "GPU presenter required for GPU draw";
        return false;
    }
    if (!target || !state || !vertices || vertexCount == 0)
    {
        if (error)
            *error = "invalid GPU draw arguments";
        return false;
    }
    if (presenter->kind == CompatRendererKind::Vulkan)
        return DrawGpuVulkan(presenter->vulkan, target, state, vertices,
                              vertexCount, error);
    if (presenter->kind != CompatRendererKind::OpenGL)
    {
        if (error)
            *error = "OpenGL or Vulkan presenter required for GPU draw";
        return false;
    }
    if (!target->fbo)
    {
        if (error)
            *error = "GPU target is not initialized";
        return false;
    }
    GlPresenter& gl = presenter->gl;
    if (!EnsureDrawReady(gl, error))
        return false;
    GlApi& g = gl.gl;

    uint32_t glPrimitive = kGlTriangles;
    switch (state->primitiveType)
    {
    case 1: glPrimitive = kGlPoints; break;
    case 2: glPrimitive = kGlLines; break;
    case 3: glPrimitive = kGlLineStrip; break;
    case 4: glPrimitive = kGlTriangles; break;
    case 5: glPrimitive = kGlTriangleStrip; break;
    case 6: glPrimitive = kGlTriangleFan; break;
    default:
        if (error)
            *error = "unsupported primitive type";
        return false;
    }

    BindGlFramebuffer(gl, target->fbo);
    if (state->pretransformed)
    {
        g.Viewport(0, 0, static_cast<int32_t>(target->width),
                    static_cast<int32_t>(target->height));
    }
    else
    {
        const uint32_t vx = state->viewportX;
        const uint32_t vy = state->viewportY;
        const uint32_t vw = state->viewportWidth ? state->viewportWidth
                                                 : target->width;
        const uint32_t vh = state->viewportHeight ? state->viewportHeight
                                                   : target->height;
        g.Viewport(static_cast<int32_t>(vx),
                    static_cast<int32_t>(target->height) -
                        static_cast<int32_t>(vy + vh),
                    static_cast<int32_t>(vw), static_cast<int32_t>(vh));
    }

    DrawStateToGl(gl, state, target->height);

    g.UseProgram(gl.drawProgram);
    const GlDrawUniforms& u = gl.drawU;
    GlPresenter::GlDrawUniformCache& uc = gl.uniformCache;
    const bool firstUniform = !gl.drawUniformsValid;
    auto setInt = [&](const int32_t location, int32_t& cached,
                       const int32_t value)
    {
        if (firstUniform || cached != value)
        {
            g.Uniform1i(location, value);
            cached = value;
        }
    };
    float wv[16];
    float wvp[16];
    MultiplyMatrix(state->world, state->view, wv);
    MultiplyMatrix(wv, state->projection, wvp);
    if (firstUniform || std::memcmp(wvp, uc.wvp, sizeof(wvp)) != 0)
    {
        g.UniformMatrix4fv(u.wvp, 1, 0, wvp);
        std::memcpy(uc.wvp, wvp, sizeof(wvp));
    }
    setInt(u.pretransformed, uc.pretransformed,
           state->pretransformed ? 1 : 0);
    const float targetWidth = static_cast<float>(target->width);
    const float targetHeight = static_cast<float>(target->height);
    if (firstUniform || uc.targetSize[0] != targetWidth ||
        uc.targetSize[1] != targetHeight)
    {
        g.Uniform2f(u.targetSize, targetWidth, targetHeight);
        uc.targetSize[0] = targetWidth;
        uc.targetSize[1] = targetHeight;
    }
    if (firstUniform ||
        std::memcmp(state->textureFactor, uc.tfactor,
                    sizeof(uc.tfactor)) != 0)
    {
        g.Uniform4f(u.tfactor, state->textureFactor[0],
                     state->textureFactor[1], state->textureFactor[2],
                     state->textureFactor[3]);
        std::memcpy(uc.tfactor, state->textureFactor,
                    sizeof(uc.tfactor));
    }
    setInt(u.alphaTest, uc.alphaTest, state->alphaTest ? 1 : 0);
    setInt(u.alphaFunc, uc.alphaFunc, static_cast<int32_t>(state->alphaFunc));
    const float alphaRef = static_cast<float>(state->alphaRef);
    if (firstUniform || uc.alphaRef != alphaRef)
    {
        g.Uniform1f(u.alphaRef, alphaRef);
        uc.alphaRef = alphaRef;
    }
    const uint32_t stageCount =
        state->stageCount > 2 ? 2 : state->stageCount;
    setInt(u.stageCount, uc.stageCount,
           static_cast<int32_t>(stageCount));

    for (uint32_t i = 0; i < 2; ++i)
    {
        const CompatGpuStage& stage = state->stages[i];
        const bool active = i < stageCount;
        const bool hasTex = active && stage.hasTexture && stage.texture;
        setInt(u.coordSet[i], uc.coordSet[i],
               static_cast<int32_t>(stage.coordSet));
        setInt(u.colorOp[i], uc.colorOp[i],
               static_cast<int32_t>(stage.colorOp));
        setInt(u.colorArg0[i], uc.colorArg0[i],
               static_cast<int32_t>(stage.colorArg0));
        setInt(u.colorArg1[i], uc.colorArg1[i],
               static_cast<int32_t>(stage.colorArg1));
        setInt(u.colorArg2[i], uc.colorArg2[i],
               static_cast<int32_t>(stage.colorArg2));
        setInt(u.alphaOp[i], uc.alphaOp[i],
               static_cast<int32_t>(stage.alphaOp));
        setInt(u.alphaArg0[i], uc.alphaArg0[i],
               static_cast<int32_t>(stage.alphaArg0));
        setInt(u.alphaArg1[i], uc.alphaArg1[i],
               static_cast<int32_t>(stage.alphaArg1));
        setInt(u.alphaArg2[i], uc.alphaArg2[i],
               static_cast<int32_t>(stage.alphaArg2));
        const uint32_t unit = i == 0 ? kGlTexture0 : kGlTexture1;
        if (hasTex)
        {
            BindGlTexture(gl, unit, stage.texture->glTexture);
            SetGlSamplerState(gl, unit, stage.texture, stage.addressU,
                               stage.addressV, stage.magFilter,
                               stage.minFilter);
        }
        else
        {
            BindGlTexture(gl, unit, 0);
        }
    }
    setInt(u.tex0, uc.tex0, 0);
    setInt(u.tex1, uc.tex1, 1);
    setInt(u.hasTex0, uc.hasTex0,
           (stageCount > 0 && state->stages[0].hasTexture &&
            state->stages[0].texture) ? 1 : 0);
    setInt(u.hasTex1, uc.hasTex1,
           (stageCount > 1 && state->stages[1].hasTexture &&
            state->stages[1].texture) ? 1 : 0);
    gl.drawUniformsValid = true;

    // Upload the expanded vertex stream.
    g.BindBuffer(kGlArrayBuffer, gl.drawVbo);
    g.BufferData(kGlArrayBuffer,
                  static_cast<intptr_t>(vertexCount *
                                         sizeof(CompatGpuVertex)),
                  vertices, kGlStreamDraw);
    if (!gl.drawAttribsConfigured)
    {
        for (int32_t attr = 0; attr < 8; ++attr)
            g.DisableVertexAttribArray(static_cast<uint32_t>(attr));
        const int32_t stride = static_cast<int32_t>(sizeof(CompatGpuVertex));
        g.EnableVertexAttribArray(static_cast<uint32_t>(gl.drawAttribPos));
        g.VertexAttribPointer(static_cast<uint32_t>(gl.drawAttribPos), 3,
                               kGlFloat, 0, stride, nullptr);
        g.EnableVertexAttribArray(
            static_cast<uint32_t>(gl.drawAttribDiffuse));
        g.VertexAttribPointer(static_cast<uint32_t>(gl.drawAttribDiffuse), 4,
                               kGlFloat, 0, stride,
                               reinterpret_cast<const void*>(12));
        g.EnableVertexAttribArray(
            static_cast<uint32_t>(gl.drawAttribSpecular));
        g.VertexAttribPointer(static_cast<uint32_t>(gl.drawAttribSpecular), 4,
                               kGlFloat, 0, stride,
                               reinterpret_cast<const void*>(28));
        g.EnableVertexAttribArray(static_cast<uint32_t>(gl.drawAttribTex0));
        g.VertexAttribPointer(static_cast<uint32_t>(gl.drawAttribTex0), 2,
                               kGlFloat, 0, stride,
                               reinterpret_cast<const void*>(44));
        g.EnableVertexAttribArray(static_cast<uint32_t>(gl.drawAttribTex1));
        g.VertexAttribPointer(static_cast<uint32_t>(gl.drawAttribTex1), 2,
                               kGlFloat, 0, stride,
                               reinterpret_cast<const void*>(52));
        gl.drawAttribsConfigured = true;
    }
    g.DrawArrays(glPrimitive, 0, static_cast<int32_t>(vertexCount));
    return true;
}

COMPAT_ALIGNED_STACK bool CompatGpuPresent(
    CompatHardwarePresenter* presenter, CompatGpuTarget* target,
    const uint8_t* overlayRgba, const uint32_t overlayWidth,
    const uint32_t overlayHeight, std::string* error)
{
    if (!presenter)
    {
        if (error)
            *error = "GPU presenter required for GPU present";
        return false;
    }
    if (presenter->kind == CompatRendererKind::Vulkan)
        return PresentGpuVulkan(presenter->vulkan, target, overlayRgba,
                                 overlayWidth, overlayHeight, error);
    if (presenter->kind != CompatRendererKind::OpenGL)
    {
        if (error)
            *error = "OpenGL or Vulkan presenter required for GPU present";
        return false;
    }
    if (!target || !target->fbo)
    {
        if (error)
            *error = "GPU target is not initialized";
        return false;
    }
    GlPresenter& gl = presenter->gl;
    if (!gl.context || !gl.program)
    {
        if (error)
            *error = "OpenGL presenter is not initialized";
        return false;
    }
    SDL_GL_MakeCurrent(gl.window, gl.context);
    GlApi& g = gl.gl;
    int drawableWidth = static_cast<int>(gl.width);
    int drawableHeight = static_cast<int>(gl.height);
    SDL_GL_GetDrawableSize(gl.window, &drawableWidth, &drawableHeight);
    if (drawableWidth <= 0 || drawableHeight <= 0)
    {
        drawableWidth = static_cast<int>(gl.width);
        drawableHeight = static_cast<int>(gl.height);
    }
    BindGlFramebuffer(gl, 0);
    g.Viewport(0, 0, drawableWidth, drawableHeight);
    g.Disable(kGlDepthTest);
    g.Disable(kGlBlend);
    g.Disable(kGlCullFace);
    g.Disable(kGlScissorTest);
    g.ColorMask(1, 1, 1, 1);
    g.DepthMask(0);
    g.ClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    g.Clear(kGlColorBufferBit);

    BindGlTexture(gl, kGlTexture0, target->color.glTexture);
    SetGlSamplerState(gl, kGlTexture0, &target->color, 3u, 3u, 2u, 2u);
    g.UseProgram(gl.program);
    g.Uniform1i(gl.uniformTex, 0);
    g.BindBuffer(kGlArrayBuffer, gl.vbo);
    for (int32_t attr = 0; attr < 8; ++attr)
        g.DisableVertexAttribArray(static_cast<uint32_t>(attr));
    g.EnableVertexAttribArray(static_cast<uint32_t>(gl.attribPos));
    g.VertexAttribPointer(static_cast<uint32_t>(gl.attribPos), 2, kGlFloat,
                           0, 16, nullptr);
    g.EnableVertexAttribArray(static_cast<uint32_t>(gl.attribTex));
    g.VertexAttribPointer(static_cast<uint32_t>(gl.attribTex), 2, kGlFloat,
                           0, 16, reinterpret_cast<const void*>(8));
    g.DrawArrays(kGlTriangles, 0, 6);

    if (overlayRgba && overlayWidth && overlayHeight)
    {
        if (!gl.overlayTexture)
            g.GenTextures(1, &gl.overlayTexture);
        BindGlTexture(gl, kGlTexture0, gl.overlayTexture);
        ActivateGlTexture(gl, kGlTexture0);
        g.PixelStorei(kGlUnpackAlignment, 1);
        if (gl.overlayWidth == overlayWidth &&
            gl.overlayHeight == overlayHeight)
        {
            g.TexSubImage2D(kGlTexture2D, 0, 0, 0,
                             static_cast<int32_t>(overlayWidth),
                             static_cast<int32_t>(overlayHeight), kGlRgba,
                             kGlUnsignedByte, overlayRgba);
        }
        else
        {
            g.TexImage2D(kGlTexture2D, 0, static_cast<int32_t>(kGlRgba8),
                          static_cast<int32_t>(overlayWidth),
                          static_cast<int32_t>(overlayHeight), 0, kGlRgba,
                          kGlUnsignedByte, overlayRgba);
            gl.overlayWidth = overlayWidth;
            gl.overlayHeight = overlayHeight;
        }
        g.TexParameteri(kGlTexture2D, kGlTextureMagFilter, kGlNearest);
        g.TexParameteri(kGlTexture2D, kGlTextureMinFilter, kGlNearest);
        g.TexParameteri(kGlTexture2D, kGlTextureWrapS, kGlClampToEdge);
        g.TexParameteri(kGlTexture2D, kGlTextureWrapT, kGlClampToEdge);
        if (!gl.overlayVbo)
            g.GenBuffers(1, &gl.overlayVbo);
        const float x0 = -1.0f;
        const float x1 = -1.0f + 2.0f * static_cast<float>(overlayWidth) /
                                       static_cast<float>(drawableWidth);
        const float y1 = 1.0f;
        const float y0 = 1.0f - 2.0f * static_cast<float>(overlayHeight) /
                                       static_cast<float>(drawableHeight);
        const float quad[] = {
            x0, y0, 0.0f, 1.0f,
            x1, y0, 1.0f, 1.0f,
            x1, y1, 1.0f, 0.0f,
            x0, y0, 0.0f, 1.0f,
            x1, y1, 1.0f, 0.0f,
            x0, y1, 0.0f, 0.0f,
        };
        g.BindBuffer(kGlArrayBuffer, gl.overlayVbo);
        g.BufferData(kGlArrayBuffer, sizeof(quad), quad, kGlStreamDraw);
        for (int32_t attr = 0; attr < 8; ++attr)
            g.DisableVertexAttribArray(static_cast<uint32_t>(attr));
        g.EnableVertexAttribArray(static_cast<uint32_t>(gl.attribPos));
        g.VertexAttribPointer(static_cast<uint32_t>(gl.attribPos), 2,
                               kGlFloat, 0, 16, nullptr);
        g.EnableVertexAttribArray(static_cast<uint32_t>(gl.attribTex));
        g.VertexAttribPointer(static_cast<uint32_t>(gl.attribTex), 2,
                               kGlFloat, 0, 16,
                               reinterpret_cast<const void*>(8));
        g.Enable(kGlBlend);
        g.BlendFunc(kGlSrcAlpha, kGlOneMinusSrcAlpha);
        g.DrawArrays(kGlTriangles, 0, 6);
        g.Disable(kGlBlend);
    }

    gl.drawAttribsConfigured = false;
    InvalidateGlRenderState(gl);
    SDL_GL_SwapWindow(gl.window);
    return true;
}

// Exposed for unit tests.
bool CompatConvertBgraFrame(const uint8_t* src, uint32_t srcWidth,
                             uint32_t srcHeight, uint32_t srcPitch,
                             uint8_t* dst, uint32_t dstWidth,
                             uint32_t dstHeight, bool targetFormatIsBgra)
{
    if (!src || !dst || srcWidth == 0 || srcHeight == 0 || dstWidth == 0 ||
        dstHeight == 0)
        return false;
    if (srcPitch < static_cast<uint64_t>(srcWidth) * 4)
        return false;
    for (uint32_t y = 0; y < dstHeight; ++y)
    {
        const uint32_t sy = static_cast<uint32_t>(
            (static_cast<uint64_t>(y) * srcHeight) / dstHeight);
        const uint8_t* const srcRow =
            src + static_cast<size_t>(sy) * srcPitch;
        uint8_t* const dstRow =
            dst + static_cast<size_t>(y) * dstWidth * 4;
        for (uint32_t x = 0; x < dstWidth; ++x)
        {
            const uint32_t sx = static_cast<uint32_t>(
                (static_cast<uint64_t>(x) * srcWidth) / dstWidth);
            const uint8_t* const s = srcRow + static_cast<size_t>(sx) * 4;
            uint8_t* const d = dstRow + static_cast<size_t>(x) * 4;
            if (targetFormatIsBgra)
            {
                d[0] = s[0];
                d[1] = s[1];
                d[2] = s[2];
            }
            else
            {
                d[0] = s[2];
                d[1] = s[1];
                d[2] = s[0];
            }
            d[3] = 255;
        }
    }
    return true;
}

bool CompatRenderBackendParse(const char* name, CompatRendererKind* out)
{
    if (!name || !out || !*name)
        return false;
    if (NameEquals(name, "auto"))
    {
        *out = CompatRendererKind::Auto;
        return true;
    }
    if (NameEquals(name, "software") || NameEquals(name, "sdl") ||
        NameEquals(name, "sdl2"))
    {
        *out = CompatRendererKind::Software;
        return true;
    }
    if (NameEquals(name, "opengl") || NameEquals(name, "gl"))
    {
        *out = CompatRendererKind::OpenGL;
        return true;
    }
    if (NameEquals(name, "vulkan") || NameEquals(name, "vk"))
    {
        *out = CompatRendererKind::Vulkan;
        return true;
    }
    return false;
}

void CompatRenderBackendRequest(const char* name)
{
    g_RequestedRenderer = (name && *name) ? name : nullptr;
}

CompatRendererKind CompatRenderBackendRequested()
{
    CompatRendererKind kind = CompatRendererKind::Auto;
    if (g_RequestedRenderer)
    {
        if (CompatRenderBackendParse(g_RequestedRenderer, &kind))
            return kind;
        std::fprintf(stderr,
                     "render: unknown renderer \"%s\" (use auto, software, "
                     "opengl or vulkan); using auto\n",
                     g_RequestedRenderer);
        return CompatRendererKind::Auto;
    }
    const char* const env = std::getenv("TOD_COMPAT_RENDERER");
    if (env && *env && !CompatRenderBackendParse(env, &kind))
    {
        std::fprintf(stderr,
                     "render: unknown TOD_COMPAT_RENDERER \"%s\" (use auto, "
                     "software, opengl or vulkan); using auto\n",
                     env);
        return CompatRendererKind::Auto;
    }
    return kind;
}

const char* CompatRenderBackendName(CompatRendererKind kind)
{
    switch (kind)
    {
    case CompatRendererKind::Auto:
        return "auto";
    case CompatRendererKind::Software:
        return "software";
    case CompatRendererKind::OpenGL:
        return "opengl";
    case CompatRendererKind::Vulkan:
        return "vulkan";
    }
    return "unknown";
}

void CompatRenderBackendPrepareWindow(CompatRendererKind kind)
{
    if (kind == CompatRendererKind::OpenGL)
    {
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
        SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
        SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
        SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0);
    }
}

COMPAT_ALIGNED_STACK CompatHardwarePresenter* CompatHardwarePresenterCreate(
    const CompatRendererKind kind, void* sdlWindow)
{
    if (kind == CompatRendererKind::Software)
        return nullptr;
    CompatHardwarePresenter* const presenter =
        new CompatHardwarePresenter();
    presenter->kind = kind;
    if (kind == CompatRendererKind::OpenGL)
        presenter->gl.window = static_cast<SDL_Window*>(sdlWindow);
    else if (kind == CompatRendererKind::Vulkan)
        presenter->vulkan.window = static_cast<SDL_Window*>(sdlWindow);
    return presenter;
}

COMPAT_ALIGNED_STACK bool CompatHardwarePresenterEnsure(
    CompatHardwarePresenter* presenter, const uint32_t width,
    const uint32_t height, std::string* error)
{
    if (!presenter)
        return false;
    if (presenter->kind == CompatRendererKind::OpenGL)
        return EnsureGl(presenter->gl, width, height, error);
    if (presenter->kind == CompatRendererKind::Vulkan)
        return EnsureVulkan(presenter->vulkan, width, height, error);
    return false;
}

COMPAT_ALIGNED_STACK bool CompatHardwarePresenterPresent(
    CompatHardwarePresenter* presenter, const uint8_t* bgra,
    const uint32_t width, const uint32_t height, const uint32_t pitch,
    std::string* error)
{
    if (!presenter)
        return false;
    if (presenter->kind == CompatRendererKind::OpenGL)
        return PresentGl(presenter->gl, bgra, width, height, pitch, error);
    if (presenter->kind == CompatRendererKind::Vulkan)
        return PresentVulkan(presenter->vulkan, bgra, width, height, pitch,
                              error);
    return false;
}

void CompatHardwarePresenterDestroy(CompatHardwarePresenter* presenter)
{
    if (!presenter)
        return;
    if (presenter->kind == CompatRendererKind::OpenGL)
        DestroyGl(presenter->gl);
    else if (presenter->kind == CompatRendererKind::Vulkan)
        DestroyVulkan(presenter->vulkan);
    delete presenter;
}

COMPAT_ALIGNED_STACK void CompatHardwarePresenterNotifyWindowRestored()
{
    g_VulkanSurfaceRecreateRequested = true;
}

COMPAT_ALIGNED_STACK bool CompatHardwarePresenterSurfaceTransient(
    const CompatHardwarePresenter* presenter)
{
    return presenter && presenter->kind == CompatRendererKind::Vulkan &&
           presenter->vulkan.surfaceTransient;
}

const char* CompatHardwarePresenterDescription(
    const CompatHardwarePresenter* presenter)
{
    if (!presenter)
        return "";
    if (presenter->kind == CompatRendererKind::OpenGL)
        return presenter->gl.description.c_str();
    if (presenter->kind == CompatRendererKind::Vulkan)
        return presenter->vulkan.description.c_str();
    return "";
}

#pragma GCC diagnostic pop
