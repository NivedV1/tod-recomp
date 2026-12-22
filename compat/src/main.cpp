#include "pe_image.h"

#include <cstdio>
#include <string>

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        std::fprintf(stderr, "usage: %s <TOD.exe>\n", argv[0]);
        return 2;
    }

    PeImage image;
    std::string error;
    if (!image.LoadAndParse(argv[1], error))
    {
        std::fprintf(stderr, "load failed: %s\n", error.c_str());
        return 1;
    }

    if (!image.ApplyRelocations(image.ImageBase(), error))
    {
        std::fprintf(stderr, "relocation failed: %s\n", error.c_str());
        return 1;
    }

    std::printf("image: %s\n", argv[1]);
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

    std::printf("M1 loader completed without executing the image.\n");
    return 0;
}
