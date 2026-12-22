#include "pe_image.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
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

    void Put16(std::vector<uint8_t>& data, const size_t offset, const uint16_t value)
    {
        std::memcpy(data.data() + offset, &value, sizeof(value));
    }

    void Put32(std::vector<uint8_t>& data, const size_t offset, const uint32_t value)
    {
        std::memcpy(data.data() + offset, &value, sizeof(value));
    }

    uint32_t Get32(const std::vector<uint8_t>& data, const size_t offset)
    {
        uint32_t value = 0;
        std::memcpy(&value, data.data() + offset, sizeof(value));
        return value;
    }

    // One-section PE32 fixture with one named import and one HIGHLOW relocation.
    std::vector<uint8_t> BuildFixture()
    {
        std::vector<uint8_t> data(0x400, 0);
        data[0] = 'M';
        data[1] = 'Z';
        Put32(data, 0x3C, 0x40);

        std::memcpy(data.data() + 0x40, "PE\0\0", 4);
        const size_t fileHeader = 0x44;
        Put16(data, fileHeader + 0, 0x14C);   // i386
        Put16(data, fileHeader + 2, 1);       // one section
        Put16(data, fileHeader + 16, 0xE0);   // PE32 optional header
        Put16(data, fileHeader + 18, 0x0102);

        const size_t optional = fileHeader + 20;
        Put16(data, optional + 0, 0x10B);
        Put32(data, optional + 16, 0x1000);   // entry point
        Put32(data, optional + 28, 0x400000); // image base
        Put32(data, optional + 32, 0x1000);   // section alignment
        Put32(data, optional + 36, 0x200);    // file alignment
        Put32(data, optional + 56, 0x2000);   // size of image
        Put32(data, optional + 60, 0x200);    // size of headers
        Put32(data, optional + 92, 16);       // data directories
        Put32(data, optional + 96 + 1 * 8, 0x1100); // imports
        Put32(data, optional + 96 + 1 * 8 + 4, 0x28);
        Put32(data, optional + 96 + 5 * 8, 0x1180); // relocations
        Put32(data, optional + 96 + 5 * 8 + 4, 0x0C);

        const size_t section = optional + 0xE0;
        std::memcpy(data.data() + section, ".text", 5);
        Put32(data, section + 8, 0x1000);     // virtual size
        Put32(data, section + 12, 0x1000);    // virtual address
        Put32(data, section + 16, 0x200);     // raw size
        Put32(data, section + 20, 0x200);     // raw offset
        Put32(data, section + 36, 0x60000020);

        // Section RVA 0x1000 maps to file offset 0x200.
        const auto rva = [](const uint32_t value) { return 0x200u + (value - 0x1000u); };

        const uint32_t importDescriptor = rva(0x1100);
        Put32(data, importDescriptor + 0, 0x1140);  // OriginalFirstThunk
        Put32(data, importDescriptor + 12, 0x1160); // Name
        Put32(data, importDescriptor + 16, 0x1150); // FirstThunk

        Put32(data, rva(0x1140), 0x1170); // INT entry
        Put32(data, rva(0x1150), 0x1170); // IAT entry
        std::memcpy(data.data() + rva(0x1160), "TEST.dll", 9);
        Put16(data, rva(0x1170), 0);
        std::memcpy(data.data() + rva(0x1172), "Foo", 4);

        Put32(data, rva(0x1180), 0x1000); // relocation page RVA
        Put32(data, rva(0x1184), 0x0C);   // block size
        Put16(data, rva(0x1188), 0x3010); // HIGHLOW at +0x10
        Put16(data, rva(0x118A), 0x0000); // ABSOLUTE padding
        Put32(data, rva(0x1010), 0x401234);

        return data;
    }
}

int main()
{
    const std::string path = "pe_loader_test_fixture.exe";
    const std::vector<uint8_t> fixture = BuildFixture();
    {
        std::ofstream file(path, std::ios::binary);
        file.write(reinterpret_cast<const char*>(fixture.data()), fixture.size());
    }

    PeImage image;
    std::string error;
    const bool loaded = image.LoadAndParse(path, error);
    check(loaded, "PE32 fixture loads");
    if (!loaded)
        std::printf("  error: %s\n", error.c_str());

    check(loaded && image.ImageBase() == 0x400000, "image base retained");
    check(loaded && image.EntryPoint() == 0x1000, "entry point retained");
    check(loaded && image.SizeOfImage() == 0x2000, "image size retained");
    check(loaded && image.Sections().size() == 1 &&
          image.Sections()[0].name == ".text", "section mapped");

    check(loaded && image.Imports().size() == 1, "one import found");
    if (loaded && image.Imports().size() == 1)
    {
        const PeImport& imported = image.Imports()[0];
        check(imported.module == "TEST.dll" && !imported.byOrdinal &&
              imported.symbol == "Foo", "import name resolved");
        check(imported.iatRva == 0x1150, "import IAT slot retained");
    }

    error.clear();
    const bool relocated = image.ApplyRelocations(0x500000, error);
    check(relocated, "relocation pass succeeds");
    if (!relocated)
        std::printf("  error: %s\n", error.c_str());
    check(image.RelocationBlocks() == 1 && image.RelocationEntries() == 1 &&
          image.AppliedRelocations() == 1, "HIGHLOW relocation counted");
    check(relocated && Get32(image.Mapped(), 0x1010) == 0x501234,
          "HIGHLOW relocation applied at the new load base");

    std::remove(path.c_str());
    std::printf("pe_loader_tests: %d failure(s)\n", failures);
    return failures ? 1 : 0;
}
