#include "render_backend.h"
#include "stack_align.h"

#include <SDL.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <string>
#include <vector>

// SDL_vulkan.h defines VkInstance/VkSurfaceKHR unless VULKAN_H_ is defined.
// Define them here so the prototypes in SDL_vulkan.h use our 32-bit handles.
typedef struct VkInstance_T* VkInstance;
typedef uint64_t VkSurfaceKHR;
#define NO_SDL_VULKAN_TYPEDEFS 1
#include <SDL_vulkan.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"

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
    };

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
        gl.gl.Viewport(0, 0, drawableWidth, drawableHeight);
        gl.gl.ClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        gl.gl.Clear(kGlColorBufferBit);
        gl.gl.ActiveTexture(kGlTexture0);
        gl.gl.BindTexture(kGlTexture2D, gl.texture);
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
            if (gl.program)
                gl.gl.DeleteProgram(gl.program);
            SDL_GL_DeleteContext(gl.context);
            gl.context = nullptr;
        }
        gl.texture = 0;
        gl.vbo = 0;
        gl.program = 0;
        gl.description.clear();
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

        constexpr VkResult VK_SUCCESS = 0;
        constexpr VkResult VK_SUBOPTIMAL_KHR = 1000001003;
        constexpr VkResult VK_ERROR_OUT_OF_DATE_KHR = -1000001004;

        constexpr uint32_t VK_STRUCTURE_TYPE_APPLICATION_INFO = 0;
        constexpr uint32_t VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO = 1;
        constexpr uint32_t VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO = 2;
        constexpr uint32_t VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO = 3;
        constexpr uint32_t VK_STRUCTURE_TYPE_SUBMIT_INFO = 4;
        constexpr uint32_t VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO = 5;
        constexpr uint32_t VK_STRUCTURE_TYPE_FENCE_CREATE_INFO = 8;
        constexpr uint32_t VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO = 9;
        constexpr uint32_t VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO = 12;
        constexpr uint32_t VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO = 39;
        constexpr uint32_t VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO = 40;
        constexpr uint32_t VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO = 42;
        constexpr uint32_t VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER = 45;
        constexpr uint32_t VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR =
            1000001000;
        constexpr uint32_t VK_STRUCTURE_TYPE_PRESENT_INFO_KHR = 1000001001;

        constexpr uint32_t VK_QUEUE_GRAPHICS_BIT = 0x00000001;
        constexpr uint32_t VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU = 1;
        constexpr uint32_t VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU = 2;
        constexpr uint32_t VK_FORMAT_R8G8B8A8_UNORM = 37;
        constexpr uint32_t VK_FORMAT_B8G8R8A8_UNORM = 44;
        constexpr uint32_t VK_IMAGE_USAGE_TRANSFER_SRC_BIT = 0x00000001;
        constexpr uint32_t VK_IMAGE_USAGE_TRANSFER_DST_BIT = 0x00000002;
        constexpr uint32_t VK_BUFFER_USAGE_TRANSFER_SRC_BIT = 0x00000001;
        constexpr uint32_t VK_IMAGE_ASPECT_COLOR_BIT = 0x00000001;
        constexpr uint32_t VK_IMAGE_LAYOUT_UNDEFINED = 0;
        constexpr uint32_t VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL = 7;
        constexpr uint32_t VK_IMAGE_LAYOUT_PRESENT_SRC_KHR = 1000001002;
        constexpr uint32_t VK_ACCESS_TRANSFER_WRITE_BIT = 0x00001000;
        constexpr uint32_t VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT = 0x00000001;
        constexpr uint32_t VK_PIPELINE_STAGE_TRANSFER_BIT = 0x00001000;
        constexpr uint32_t VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT = 0x00002000;
        constexpr uint32_t VK_SHARING_MODE_EXCLUSIVE = 0;
        constexpr uint32_t VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR = 0x00000001;
        constexpr uint32_t VK_PRESENT_MODE_FIFO_KHR = 2;
        constexpr uint32_t VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT = 2;
        constexpr uint32_t VK_COMMAND_BUFFER_LEVEL_PRIMARY = 0;
        constexpr uint32_t VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT = 1;
        constexpr uint32_t VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT = 0x00000002;
        constexpr uint32_t VK_MEMORY_PROPERTY_HOST_COHERENT_BIT = 0x00000004;
        constexpr uint32_t VK_FENCE_CREATE_SIGNALED_BIT = 0x00000001;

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
        struct VkOffset3D
        {
            int32_t x;
            int32_t y;
            int32_t z;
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
            uint32_t padding;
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
    } // namespace vk

    struct VulkanPresenter
    {
        SDL_Window* window = nullptr;
        void* library = nullptr;
        vk::PFN_vkGetInstanceProcAddr getInstanceProcAddr = nullptr;
        vk::PFN_vkGetDeviceProcAddr getDeviceProcAddr = nullptr;

        VkInstance instance = nullptr;
        VkSurfaceKHR surface = 0;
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
        uint32_t requestedWidth = 0;
        uint32_t requestedHeight = 0;
        bool recreatePending = false;
        std::string description;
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

    void DestroyVulkanSwapchain(VulkanPresenter& v)
    {
        if (v.device)
        {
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
        v.swapchain = 0;
        v.swapchainImages.clear();
        v.swapchainWidth = 0;
        v.swapchainHeight = 0;
        v.recreatePending = false;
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
        bool foundFifo = false;
        for (const uint32_t mode : presentModes)
        {
            if (mode == vk::VK_PRESENT_MODE_FIFO_KHR)
            {
                presentMode = mode;
                foundFifo = true;
                break;
            }
        }
        if (!foundFifo && presentModeCount)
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
                     "render: vulkan swapchain %ux%u format=%u images=%u\n",
                     v.swapchainWidth, v.swapchainHeight, v.swapchainFormat,
                     imageCount);
        std::fflush(stderr);
        return true;
    }

    bool InitVulkanDevice(VulkanPresenter& v, std::string* error)
    {
        v.library = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
        if (!v.library)
            v.library = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
        if (!v.library)
            return SetVulkanError(error,
                                   "could not load libvulkan.so.1");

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
        return true;
    }

    void DestroyVulkan(VulkanPresenter& v);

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
        if (!v.swapchain || v.recreatePending || sizeChanged)
        {
            DestroyVulkanSwapchain(v);
            if (!CreateVulkanSwapchain(v, width, height, error))
            {
                DestroyVulkan(v);
                return false;
            }
        }
        return true;
    }

    bool PresentVulkan(VulkanPresenter& v, const uint8_t* bgra, uint32_t width,
                        uint32_t height, uint32_t pitch, std::string* error)
    {
        if (!EnsureVulkan(v, width, height, error))
            return false;

        vk::VkResult result = vk::VK_SUCCESS;
        uint32_t imageIndex = 0;
        result = v.acquireNextImageKHR(v.device, v.swapchain, 0xFFFFFFFFFFFFFFFFull,
                                        v.imageAvailable, 0, &imageIndex);
        if (result == vk::VK_ERROR_OUT_OF_DATE_KHR ||
            result == vk::VK_SUBOPTIMAL_KHR)
        {
            DestroyVulkanSwapchain(v);
            if (!CreateVulkanSwapchain(v, width, height, error))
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
            result == vk::VK_SUBOPTIMAL_KHR)
        {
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
