#include "executor.h"
#include "ghost_rider.h"
#include "mission.h"
#include "mission_compat.h"
#include "mod_loader.h"
#include "resolution.h"
#include "fps_overlay.h"
#include "pe_image.h"
#include "render_backend.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <unistd.h>
#include <vector>

int main(int argc, char** argv)
{
    bool runImage = false;
    bool showFps = false;
    const char* renderer = nullptr;
    bool rendererMissing = false;
    bool optionMissingValue = false;
    std::string modDirectory;
    std::vector<std::string> modNames;
    const char* imagePath = nullptr;
    for (int i = 1; i < argc; ++i)
    {
        if (std::strcmp(argv[i], "--run") == 0)
            runImage = true;
        else if (std::strcmp(argv[i], "--show-fps") == 0)
            showFps = true;
        else if (std::strcmp(argv[i], "--fullscreen") == 0)
            requestedFullscreen = true;
        else if (std::strcmp(argv[i], "--ghost-rider") == 0)
            CompatGhostRiderRequest();
        else if (std::strcmp(argv[i], "--mode") == 0)
        {
            if (i + 1 < argc)
            {
                const char* const mode = argv[++i];
                if (std::strcmp(mode, "ghost-rider") == 0)
                    CompatGhostRiderRequest();
                else
                {
                    std::fprintf(stderr,
                                 "tod_compat: unknown mode \"%s\" "
                                 "(expected ghost-rider)\n",
                                 mode);
                    return 2;
                }
            }
            else
                optionMissingValue = true;
        }
        else if (std::strncmp(argv[i], "--mode=", 7) == 0)
        {
            const char* const mode = argv[i] + 7;
            if (std::strcmp(mode, "ghost-rider") == 0)
                CompatGhostRiderRequest();
            else
            {
                std::fprintf(stderr,
                             "tod_compat: unknown mode \"%s\" "
                             "(expected ghost-rider)\n",
                             mode);
                return 2;
            }
        }
        else if (std::strcmp(argv[i], "--mod-dir") == 0)
        {
            if (i + 1 < argc)
                modDirectory = argv[++i];
            else
                optionMissingValue = true;
        }
        else if (std::strncmp(argv[i], "--mod-dir=", 10) == 0)
            modDirectory = argv[i] + 10;
        else if (std::strcmp(argv[i], "--mod") == 0)
        {
            if (i + 1 < argc)
                modNames.emplace_back(argv[++i]);
            else
                optionMissingValue = true;
        }
        else if (std::strncmp(argv[i], "--mod=", 6) == 0)
            modNames.emplace_back(argv[i] + 6);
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

    if (!imagePath || rendererMissing || optionMissingValue)
    {
        std::fprintf(stderr,
                     "usage: %s [--run] [--show-fps] [--fullscreen] "
                     "[--ghost-rider] [--mode=ghost-rider] "
                     "[--resolution=WIDTHxHEIGHT] "
                     "[--mission=NAME|INDEX] [--mod-dir=DIR] [--mod=NAME] "
                     "[--renderer=auto|software|opengl|vulkan] <TOD.exe>\n",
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

    {
        char workingDirectory[4096] = {};
        if (!getcwd(workingDirectory, sizeof(workingDirectory)))
        {
            std::fprintf(stderr,
                         "tod_compat: cannot determine the game directory\n");
            return 1;
        }
        std::string modError;
        if (!CompatModsInit(workingDirectory, modDirectory, modNames,
                             &modError))
        {
            std::fprintf(stderr, "tod_compat: %s\n", modError.c_str());
            return 2;
        }
    }
    if (CompatGhostRiderRequested())
        CompatGhostRiderInit();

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
