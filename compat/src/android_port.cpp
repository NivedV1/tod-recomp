// Android entry point and platform bring-up for the Option B compatibility
// layer. This file is only compiled into the Android build (see the ANDROID
// branch in compat/CMakeLists.txt).

#include "android_paths.h"
#include "compat_run.h"
#include "executor.h"
#include "render_backend.h"
#include "resolution.h"
#include "sdl_input.h"
#include "virtual_memory.h"

#include <SDL.h>
#include <SDL_system.h>
#include <android/log.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <pthread.h>
#include <string>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <vector>

namespace
{
    constexpr const char* kLogTag = "TODCompat";

    void LogInfo(const char* message)
    {
        __android_log_print(ANDROID_LOG_INFO, kLogTag, "%s", message);
    }

    void LogError(const char* message)
    {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag, "%s", message);
    }

    void LogErrorString(const std::string& context, const std::string& error)
    {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag, "%s: %s",
                            context.c_str(), error.c_str());
    }

    void* LogReaderThread(void* rawFd)
    {
        const int fd = static_cast<int>(reinterpret_cast<intptr_t>(rawFd));
        char buffer[512];
        std::string line;
        for (;;)
        {
            const ssize_t count = read(fd, buffer, sizeof(buffer));
            if (count <= 0)
                break;
            for (ssize_t i = 0; i < count; ++i)
            {
                const char ch = buffer[i];
                if (ch == '\n')
                {
                    if (!line.empty())
                        __android_log_print(ANDROID_LOG_INFO, kLogTag, "%s",
                                            line.c_str());
                    line.clear();
                }
                else if (ch != '\r')
                {
                    line.push_back(ch);
                    if (line.size() >= 900)
                    {
                        __android_log_print(ANDROID_LOG_INFO, kLogTag, "%s",
                                            line.c_str());
                        line.clear();
                    }
                }
            }
        }
        if (!line.empty())
            __android_log_print(ANDROID_LOG_INFO, kLogTag, "%s", line.c_str());
        close(fd);
        return nullptr;
    }

    // Route stdout/stderr through a pipe to logcat so every existing
    // fprintf/printf diagnostic from the compatibility layer is visible in
    // `adb logcat`.
    void SetupLogcatRedirect()
    {
        int pipes[2] = { -1, -1 };
        if (pipe(pipes) != 0)
        {
            __android_log_print(ANDROID_LOG_WARN, kLogTag,
                                "cannot create log pipe: %s", std::strerror(errno));
            return;
        }
        pthread_t thread;
        void* const readFd = reinterpret_cast<void*>(
            static_cast<intptr_t>(pipes[0]));
        if (pthread_create(&thread, nullptr, &LogReaderThread, readFd) != 0)
        {
            close(pipes[0]);
            close(pipes[1]);
            __android_log_print(ANDROID_LOG_WARN, kLogTag,
                                "cannot create log reader thread");
            return;
        }
        pthread_detach(thread);
        dup2(pipes[1], STDOUT_FILENO);
        dup2(pipes[1], STDERR_FILENO);
        close(pipes[1]);
        setvbuf(stdout, nullptr, _IOLBF, 0);
        setvbuf(stderr, nullptr, _IOLBF, 0);
    }

    bool FileExists(const std::string& path)
    {
        return compat_android::PathIsRegularFile(path);
    }

    bool DirectoryExists(const std::string& path)
    {
        return compat_android::PathIsDirectory(path);
    }

    void EnsureDirectory(const std::string& path)
    {
        std::string error;
        if (!compat_android::MakeDirectoryRecursive(path, 0700, &error) &&
            !error.empty())
        {
            __android_log_print(ANDROID_LOG_WARN, kLogTag,
                                "mkdir(%s) failed: %s", path.c_str(),
                                error.c_str());
        }
    }

    std::string DirectoryOf(const std::string& path)
    {
        const size_t slash = path.find_last_of('/');
        if (slash == std::string::npos)
            return ".";
        if (slash == 0)
            return "/";
        return path.substr(0, slash);
    }

    bool ArgIsOptionWithSeparateValue(const char* arg)
    {
        return arg &&
               (std::strcmp(arg, "--renderer") == 0 ||
                std::strcmp(arg, "--audio-driver") == 0 ||
                std::strcmp(arg, "--screenshot-every") == 0);
    }

    // Reads whitespace-separated tokens from a config file. Double quotes group
    // tokens containing spaces; '#' and ';' start comments. This lets the
    // Android launcher pass the same options as the desktop CLI without a
    // shell.
    std::vector<std::string> ReadConfigTokens(const std::string& path)
    {
        std::vector<std::string> tokens;
        FILE* const file = std::fopen(path.c_str(), "r");
        if (!file)
            return tokens;
        std::string line;
        int ch = 0;
        while ((ch = std::fgetc(file)) != EOF)
        {
            if (ch == '\n')
            {
                // Tokenize the completed line.
                std::string token;
                bool inQuotes = false;
                for (size_t i = 0; i < line.size(); ++i)
                {
                    const char c = line[i];
                    if (c == '"')
                    {
                        inQuotes = !inQuotes;
                        continue;
                    }
                    if (!inQuotes && (c == '#' || c == ';'))
                        break;
                    if (!inQuotes && (c == ' ' || c == '\t' || c == '\r'))
                    {
                        if (!token.empty())
                        {
                            tokens.push_back(token);
                            token.clear();
                        }
                        continue;
                    }
                    token.push_back(c);
                }
                if (!token.empty())
                    tokens.push_back(token);
                line.clear();
            }
            else
            {
                line.push_back(static_cast<char>(ch));
            }
        }
        if (!line.empty())
        {
            std::string token;
            bool inQuotes = false;
            for (size_t i = 0; i < line.size(); ++i)
            {
                const char c = line[i];
                if (c == '"')
                {
                    inQuotes = !inQuotes;
                    continue;
                }
                if (!inQuotes && (c == '#' || c == ';'))
                    break;
                if (!inQuotes && (c == ' ' || c == '\t' || c == '\r'))
                {
                    if (!token.empty())
                    {
                        tokens.push_back(token);
                        token.clear();
                    }
                    continue;
                }
                token.push_back(c);
            }
            if (!token.empty())
                tokens.push_back(token);
        }
        std::fclose(file);
        return tokens;
    }

    // Android display width/height from SDL's Android video data (filled by
    // Android_SetScreenResolution before SDL_main).  Falls back to the SDL
    // desktop display mode once SDL video is up.
    bool QueryAndroidDisplaySize(uint32_t* width, uint32_t* height)
    {
        if (!width || !height)
            return false;
        // The Android display mode is only populated after SDL's video
        // subsystem is initialised; DisplayEnsure would do this later, and
        // SDL_InitSubSystem is idempotent.
        if (!SDL_WasInit(SDL_INIT_VIDEO))
        {
            CompatTouchPrepareSdlHints();
            if (SDL_InitSubSystem(SDL_INIT_VIDEO) != 0)
                return false;
        }
        SDL_DisplayMode mode{};
        if (SDL_GetCurrentDisplayMode(0, &mode) != 0 || mode.w <= 0 ||
            mode.h <= 0)
            return false;
        *width = static_cast<uint32_t>(mode.w);
        *height = static_cast<uint32_t>(mode.h);
        return true;
    }

    // Mirrors the --no-touch handling in main.cpp: the SDL hints must agree
    // with the touch layer flag before SDL video initialises.
    void ApplyNoTouchArgument(int argc, char** argv)
    {
        for (int i = 1; i < argc; ++i)
        {
            if (argv[i] && std::strcmp(argv[i], "--no-touch") == 0)
            {
                setenv("TOD_COMPAT_NO_TOUCH", "1", 1);
                return;
            }
        }
    }

    bool HasResolutionArgument(int argc, char** argv)
    {
        for (int i = 1; i < argc; ++i)
        {
            if (!argv[i])
                continue;
            if (std::strncmp(argv[i], "--resolution", 12) == 0)
                return true;
        }
        return false;
    }

    bool HasImageArgument(int argc, char** argv)
    {
        bool skipNext = false;
        for (int i = 1; i < argc; ++i)
        {
            if (skipNext)
            {
                skipNext = false;
                continue;
            }
            if (ArgIsOptionWithSeparateValue(argv[i]))
            {
                skipNext = true;
                continue;
            }
            if (argv[i][0] == '-')
                continue;
            return true;
        }
        return false;
    }

    compat_android::StorageLayout PrepareEnvironment()
    {
        const char* const internal = SDL_AndroidGetInternalStoragePath();
        const char* const external = SDL_AndroidGetExternalStoragePath();
        compat_android::StorageLayout layout = compat_android::MakeStorageLayout(
            internal ? internal : "", external ? external : "");

        __android_log_print(ANDROID_LOG_INFO, kLogTag,
                            "storage internal=%s external=%s",
                            layout.internal.empty() ? "(none)" : layout.internal.c_str(),
                            layout.external.empty() ? "(none)" : layout.external.c_str());

        std::string error;
        if (!compat_android::PrepareStorageDirectories(layout, &error))
        {
            __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                                "storage setup failed: %s", error.c_str());
        }
        if (!layout.home.empty())
        {
            setenv("HOME", layout.home.c_str(), 1);
            setenv("TMPDIR", layout.internal.c_str(), 0);
        }

        if (!layout.internal.empty())
        {
            const unsigned launchCount =
                compat_android::IncrementLaunchMarker(layout.internal);
            std::string probeError;
            const bool writable =
                compat_android::ProbeDirectoryWritable(layout.saveGames,
                                                       &probeError);
            __android_log_print(ANDROID_LOG_INFO, kLogTag,
                                "storage check: launch=%u savegames=%s writable=%s%s%s",
                                launchCount, layout.saveGames.c_str(),
                                writable ? "yes" : "no",
                                probeError.empty() ? "" : " (",
                                probeError.empty() ? "" : probeError.c_str());
            if (!probeError.empty())
                __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                                    "storage check error: %s)", probeError.c_str());
        }

        // Keep the full engine debug log visible in logcat unless the caller
        // explicitly overrode it.
        setenv("TOD_COMPAT_DEBUG_OUTPUT", "1", 0);
        // Vulkan is the primary Android backend; the desktop OpenGL path uses
        // GLSL 120 and is not available on GLES.
        setenv("TOD_COMPAT_RENDERER", "vulkan", 0);

        // Android port A4 diagnostics: optional frame capture on device. The
        // defaults point at the app-internal files directory, which is always
        // writable for the app and reachable with `adb shell run-as`/root.
        // Both are off unless explicitly requested (setenv keeps caller
        // values, including empty strings to disable them).
        if (!layout.internal.empty())
        {
            std::string dirError;
            if (!compat_android::MakeDirectoryRecursive(
                    layout.internal + "/screenshots", 0700, &dirError))
                __android_log_print(ANDROID_LOG_WARN, kLogTag,
                                    "screenshots dir: %s", dirError.c_str());
        }
        setenv("TOD_COMPAT_SCREENSHOT_DIR",
               (layout.internal + "/screenshots").c_str(), 0);
        setenv("TOD_COMPAT_SCREENSHOT_FIRST", "0", 0);
        setenv("TOD_COMPAT_SCREENSHOT_EVERY", "0", 0);
        return layout;
    }

    bool RunSelfTest(const char* name, bool (*test)(std::string&))
    {
        std::string error;
        const bool ok = test(error);
        if (ok)
            __android_log_print(ANDROID_LOG_INFO, kLogTag,
                                "selftest %s: PASS", name);
        else
            __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                                "selftest %s: FAIL (%s)", name, error.c_str());
        return ok;
    }

    std::string g_SaveDirectoryForTest;

    bool SelfTestAndroidSaveFiles(std::string& error)
    {
        if (g_SaveDirectoryForTest.empty())
        {
            error = "no save directory available";
            return false;
        }
        return compat_android::ProbeSaveFileSemantics(g_SaveDirectoryForTest,
                                                      &error);
    }

    void RunPlatformSelfTests(const compat_android::StorageLayout& layout)
    {
        RunSelfTest("teb-fs", &CompatSelfTestTeb);
        RunSelfTest("exec-memory-rw-to-rx", &CompatSelfTestExecutableMemory);
        RunSelfTest("exec-memory-rwx", &CompatSelfTestRwxMapping);
        RunSelfTest("fixed-mmap-0x400000", &CompatSelfTestFixedImageMapping);
        RunSelfTest("virtual-memory", &CompatVirtualMemorySelfTest);
        g_SaveDirectoryForTest = layout.saveGames;
        RunSelfTest("android-save-file", &SelfTestAndroidSaveFiles);
        g_SaveDirectoryForTest.clear();
    }

    // A minimal Vulkan render/present smoke test used before game data is
    // available (A0/A1 bring-up). It exercises SDL's Android window, the
    // Vulkan swapchain, offscreen target clear and present.
    void RunRenderProbe()
    {
        CompatTouchPrepareSdlHints();
        if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) != 0)
        {
            __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                                "render probe SDL_Init failed: %s", SDL_GetError());
            return;
        }
        const char* const driver = SDL_GetCurrentVideoDriver();
        __android_log_print(ANDROID_LOG_INFO, kLogTag,
                            "render probe video driver=%s",
                            driver ? driver : "(unknown)");
        SDL_Window* const window = SDL_CreateWindow(
            "TODCompat Vulkan probe", 0, 0, 640, 360,
            SDL_WINDOW_SHOWN | SDL_WINDOW_VULKAN | SDL_WINDOW_FULLSCREEN_DESKTOP);
        if (!window)
        {
            __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                                "render probe SDL_CreateWindow(Vulkan) failed: %s",
                                SDL_GetError());
            SDL_Quit();
            return;
        }

        CompatHardwarePresenter* const presenter =
            CompatHardwarePresenterCreate(CompatRendererKind::Vulkan, window);
        std::string error;
        if (!presenter ||
            !CompatHardwarePresenterEnsure(presenter, 640, 360, &error))
        {
            LogErrorString("render probe Vulkan ensure failed", error);
        }
        else
        {
            __android_log_print(ANDROID_LOG_INFO, kLogTag,
                                "render probe Vulkan device: %s",
                                CompatHardwarePresenterDescription(presenter));
            CompatGpuTarget* const target = CompatGpuTargetCreate();
            if (!target ||
                !CompatGpuTargetEnsure(presenter, target, 640, 360, &error) ||
                !CompatGpuTargetClear(presenter, target, true, 0xFF204080u,
                                      true, 1.0f, &error))
            {
                LogErrorString("render probe Vulkan ensure/clear failed", error);
            }
            else
            {
                // A4: verify the GPU->CPU readback path (CompatGpuTargetReadBgra)
                // returns the cleared colour in BGRA order.
                std::vector<uint8_t> pixels(640u * 360u * 4u, 0);
                if (!CompatGpuTargetReadBgra(presenter, target, pixels.data(),
                                             640, 360, 640 * 4, &error))
                {
                    LogErrorString("render probe Vulkan readback failed", error);
                }
                else
                {
                    const uint8_t* const p = pixels.data() +
                        (180u * 640u + 320u) * 4u;
                    if (p[0] == 0x80u && p[1] == 0x40u && p[2] == 0x20u &&
                        p[3] == 0xFFu)
                        LogInfo("render probe Vulkan readback: PASS");
                    else
                        __android_log_print(
                            ANDROID_LOG_ERROR, kLogTag,
                            "render probe Vulkan readback: FAIL (BGRA %02X %02X %02X %02X)",
                            p[0], p[1], p[2], p[3]);
                }
                if (!CompatGpuPresent(presenter, target, nullptr, 0, 0,
                                       &error))
                    LogErrorString("render probe Vulkan present failed", error);
                else
                    LogInfo("render probe Vulkan clear+present: PASS");
            }
        }

        const uint32_t deadline = SDL_GetTicks() + 1500;
        while (SDL_GetTicks() < deadline)
        {
            SDL_Event event;
            while (SDL_PollEvent(&event))
            {
                if (event.type == SDL_QUIT)
                    break;
            }
            SDL_Delay(16);
        }
        CompatHardwarePresenterDestroy(presenter);
        SDL_DestroyWindow(window);
        SDL_Quit();
    }
}

extern "C" int SDL_main(int argc, char** argv)
{
    SetupLogcatRedirect();
    LogInfo("android entry: SDL_main");

    const compat_android::StorageLayout paths = PrepareEnvironment();
    RunPlatformSelfTests(paths);

    std::vector<std::string> configTokens;
    const std::string configPath = compat_android::FindConfigFile(paths);
    if (!configPath.empty())
    {
        configTokens = ReadConfigTokens(configPath);
        __android_log_print(ANDROID_LOG_INFO, kLogTag,
                            "loaded config %s (%u tokens)", configPath.c_str(),
                            static_cast<unsigned>(configTokens.size()));
    }

    std::vector<std::string> argumentStrings;
    argumentStrings.reserve(static_cast<size_t>(argc) + configTokens.size() + 2);
    for (int i = 0; i < argc; ++i)
        argumentStrings.push_back(argv[i]);
    for (const std::string& token : configTokens)
        argumentStrings.push_back(token);

    {
        std::vector<char*> hintArgs;
        hintArgs.reserve(argumentStrings.size() + 1);
        for (std::string& value : argumentStrings)
            hintArgs.push_back(const_cast<char*>(value.c_str()));
        ApplyNoTouchArgument(static_cast<int>(hintArgs.size()),
                             hintArgs.data());
    }

    // Android has no shell command line: launching the APK always means
    // "run the game", unlike the desktop CLI where --run is opt-in.
    bool hasRunFlag = false;
    for (size_t i = 1; i < argumentStrings.size(); ++i)
        if (argumentStrings[i] == "--run")
            hasRunFlag = true;
    if (!hasRunFlag)
        argumentStrings.insert(argumentStrings.begin() + 1, "--run");

    // Android: pick a default back-buffer mode matching the display aspect
    // ratio (16:9 phones/tablets otherwise get the 4:3 800x600 default
    // stretched to the screen) unless config/args already chose one.
    {
        std::vector<char*> probeArgs;
        probeArgs.reserve(argumentStrings.size() + 1);
        for (std::string& value : argumentStrings)
            probeArgs.push_back(const_cast<char*>(value.c_str()));
        if (!HasResolutionArgument(static_cast<int>(probeArgs.size()),
                                   probeArgs.data()))
        {
            uint32_t displayWidth = 0;
            uint32_t displayHeight = 0;
            Resolution chosen{};
            if (QueryAndroidDisplaySize(&displayWidth, &displayHeight) &&
                CompatResolutionChooseForDisplay(displayWidth, displayHeight,
                                                 &chosen) &&
                (chosen.width != 800 || chosen.height != 600))
            {
                char mode[32] = {};
                std::snprintf(mode, sizeof(mode), "--resolution=%ux%u",
                              chosen.width, chosen.height);
                argumentStrings.push_back(mode);
                __android_log_print(ANDROID_LOG_INFO, kLogTag,
                                    "default resolution %ux%u for display %ux%u",
                                    chosen.width, chosen.height, displayWidth,
                                    displayHeight);
            }
        }
    }

    std::vector<char*> arguments;
    arguments.reserve(argumentStrings.size() + 1);
    for (std::string& value : argumentStrings)
        arguments.push_back(const_cast<char*>(value.c_str()));

    std::string gamePath;
    if (!HasImageArgument(static_cast<int>(arguments.size()), arguments.data()))
    {
        gamePath = compat_android::FindDefaultGameImage(paths);
        if (gamePath.empty())
        {
            LogError("no game image path supplied and no app storage path available");
            return 2;
        }
        argumentStrings.push_back(gamePath);
        arguments.clear();
        for (std::string& value : argumentStrings)
            arguments.push_back(const_cast<char*>(value.c_str()));
        __android_log_print(ANDROID_LOG_INFO, kLogTag,
                            "using default game image: %s", gamePath.c_str());
    }
    else
    {
        for (size_t i = 1; i < arguments.size(); ++i)
        {
            if (!arguments[i] || arguments[i][0] == '-')
                continue;
            if (i > 1 && ArgIsOptionWithSeparateValue(arguments[i - 1]))
                continue;
            gamePath = arguments[i];
            break;
        }
    }

    const std::string gameDirectory = DirectoryOf(gamePath);
    if (!gameDirectory.empty())
    {
        if (chdir(gameDirectory.c_str()) != 0)
            __android_log_print(ANDROID_LOG_WARN, kLogTag,
                                "chdir(%s) failed: %s", gameDirectory.c_str(),
                                std::strerror(errno));
    }

    if (!FileExists(gamePath))
    {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                            "game image missing at %s; running render probe",
                            gamePath.c_str());
        RunRenderProbe();
        return 0;
    }

    __android_log_print(ANDROID_LOG_INFO, kLogTag,
                        "starting game image: %s (cwd %s)", gamePath.c_str(),
                        gameDirectory.c_str());
    const int result = CompatRun(static_cast<int>(arguments.size()),
                                 arguments.data());
    __android_log_print(ANDROID_LOG_INFO, kLogTag,
                        "CompatRun returned %d", result);
    return result;
}
