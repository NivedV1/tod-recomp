#include "compat_run.h"
#include "audio_mixer.h"
#include "executor.h"
#include "mission.h"
#include "mission_compat.h"
#include "resolution.h"
#include "fps_overlay.h"
#include "pe_image.h"
#include "render_backend.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

int CompatRun(int argc, char** argv)
{
    bool runImage = false;
    bool showFps = false;
    const char* renderer = nullptr;
    bool rendererMissing = false;
    const char* imagePath = nullptr;
#ifdef __ANDROID__
    // Phones/tablets have no desktop window manager; default to borderless
    // fullscreen (immersive) unless the config explicitly asks for --windowed.
    requestedFullscreen = true;
#endif
    for (int i = 1; i < argc; ++i)
    {
        if (std::strcmp(argv[i], "--run") == 0)
            runImage = true;
        else if (std::strcmp(argv[i], "--show-fps") == 0)
            showFps = true;
        else if (std::strcmp(argv[i], "--fullscreen") == 0)
            requestedFullscreen = true;
        else if (std::strcmp(argv[i], "--windowed") == 0)
            requestedFullscreen = false;
        else if (std::strcmp(argv[i], "--no-touch") == 0)
            setenv("TOD_COMPAT_NO_TOUCH", "1", 1);
        else if (std::strcmp(argv[i], "--profile") == 0)
            setenv("TOD_COMPAT_PROFILE", "1", 1);
        else if (std::strcmp(argv[i], "--input-trace") == 0)
            setenv("TOD_COMPAT_INPUT_TRACE", "1", 1);
        else if (std::strcmp(argv[i], "--audio-trace") == 0)
        {
            CompatAudioMixerSetTrace(true);
        }
        else if (std::strcmp(argv[i], "--audio-driver") == 0)
        {
            if (i + 1 < argc)
                CompatAudioMixerSetDriver(argv[++i]);
            else
                rendererMissing = true;
        }
        else if (std::strncmp(argv[i], "--audio-driver=", 15) == 0)
        {
            CompatAudioMixerSetDriver(argv[i] + 15);
        }
        else if (std::strcmp(argv[i], "--screenshot-every") == 0 ||
                 std::strncmp(argv[i], "--screenshot-every=", 19) == 0)
        {
            const char* value = nullptr;
            if (argv[i][18] == '=')
                value = argv[i] + 19;
            else if (i + 1 < argc)
                value = argv[++i];
            if (!value)
            {
                std::fprintf(stderr, "--screenshot-every needs a number\n");
                return 2;
            }
            setenv("TOD_COMPAT_SCREENSHOT_EVERY", value, 1);
        }
        else if (std::strcmp(argv[i], "--screenshot-first") == 0)
            setenv("TOD_COMPAT_SCREENSHOT_FIRST", "1", 1);
        else if (std::strcmp(argv[i], "--renderer") == 0)
        {
            if (i + 1 < argc)
                renderer = argv[++i];
            else
                rendererMissing = true;
        }
        else if (std::strncmp(argv[i], "--renderer=", 11) == 0)
            renderer = argv[i] + 11;
        else if (std::strncmp(argv[i], "--resolution=", 13) == 0)
        {
            const char* value = argv[i] + 13;
            if (!CompatResolutionParse(value, &requestedMode))
            {
                std::fprintf(stderr,
                             "Unsupported resolution \"%s\" "
                             "(expected WIDTHxHEIGHT, e.g. 1366x768 or 1920x1080)\n",
                             value);
                return 2;
            }
        }
        else if (std::strncmp(argv[i], "--mission=", 10) == 0)
        {
            const char* value = argv[i] + 10;
            if (!CompatMissionParse(value, &g_CompatRequestedMission))
            {
                std::fprintf(stderr,
                             "Unsupported mission \"%s\" "
                             "(expected a mission name such as MM020_ContactMarco "
                             "or a numeric mission index)\n",
                             value);
                return 2;
            }
            g_CompatMissionRequested = true;
        }
        else if (!imagePath)
            imagePath = argv[i];
        else
            imagePath = nullptr;
    }

    if (!imagePath || rendererMissing)
    {
        std::fprintf(stderr,
                     "usage: %s [--run] [--show-fps] [--fullscreen|--windowed] "
                     "[--resolution=WIDTHxHEIGHT] "
                     "[--mission=NAME|INDEX] "
                     "[--renderer=auto|software|opengl|vulkan] "
                     "[--profile] [--input-trace] [--audio-trace] "
                     "[--audio-driver=NAME] [--screenshot-first] "
                     "[--screenshot-every=N] [--no-touch] <TOD.exe>\n",
                     argv[0]);
        return 2;
    }

    if (renderer)
    {
        CompatRendererKind kind = CompatRendererKind::Auto;
        if (!CompatRenderBackendParse(renderer, &kind))
        {
            std::fprintf(stderr,
                         "tod_compat: unknown renderer \"%s\" (expected "
                         "auto, software, opengl or vulkan)\n",
                         renderer);
            return 2;
        }
        CompatRenderBackendRequest(renderer);
    }

    if (showFps)
        CompatFpsOverlaySetEnabled(true);

    PeImage image;
    std::string error;
    if (!image.LoadAndParse(imagePath, error))
    {
        std::fprintf(stderr, "load failed: %s\n", error.c_str());
        return 1;
    }

    if (!image.ApplyRelocations(image.ImageBase(), error))
    {
        std::fprintf(stderr, "relocation failed: %s\n", error.c_str());
        return 1;
    }

    std::printf("image: %s\n", imagePath);
    std::printf("  base:        0x%08X\n", image.ImageBase());
    std::printf("  entry:       0x%08X\n", image.EntryPoint());
    std::printf("  size:        0x%08X\n", image.SizeOfImage());
    std::printf("  headers:     0x%08X\n", image.SizeOfHeaders());
    std::printf("  sections:    %u\n", static_cast<unsigned>(image.Sections().size()));
    std::printf("  imports:     %u\n", static_cast<unsigned>(image.Imports().size()));
    std::printf("  reloc blocks:%u\n", image.RelocationBlocks());
    std::printf("  reloc entries:%u\n", image.RelocationEntries());
    std::printf("  applied:     %u\n", image.AppliedRelocations());

    for (const PeSection& section : image.Sections())
    {
        std::printf("  section %-8s rva=0x%08X vsize=0x%08X raw=0x%08X/0x%08X flags=0x%08X\n",
                    section.name.c_str(), section.virtualAddress, section.virtualSize,
                    section.rawOffset, section.rawSize, section.characteristics);
    }

    unsigned shown = 0;
    for (const PeImport& imported : image.Imports())
    {
        if (shown++ >= 24)
        {
            std::printf("  ... %u more imports\n",
                        static_cast<unsigned>(image.Imports().size()) - shown + 1);
            break;
        }

        if (imported.byOrdinal)
            std::printf("  import %s!#%u\n", imported.module.c_str(), imported.ordinal);
        else
            std::printf("  import %s!%s\n", imported.module.c_str(), imported.symbol.c_str());
    }

    if (runImage)
    {
        std::fflush(stdout);

        if (!ExecuteImage(image, imagePath, error))
        {
            std::fprintf(stderr, "execution failed: %s\n", error.c_str());
            return 1;
        }
        std::printf("entry point returned.\n");
    }
    else
        std::printf("M1 loader completed without executing the image.\n");

    return 0;
}

#ifndef __ANDROID__
int main(int argc, char** argv)
{
    return CompatRun(argc, argv);
}
#endif
