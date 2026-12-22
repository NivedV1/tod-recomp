#pragma once

#include <cstdint>
#include <string>
#include <vector>

// One mapped PE section. Offsets are file offsets from the original raw image;
// addresses are RVAs in the mapped image buffer.
struct PeSection
{
    std::string name;
    uint32_t virtualAddress = 0;
    uint32_t virtualSize = 0;
    uint32_t rawOffset = 0;
    uint32_t rawSize = 0;
    uint32_t characteristics = 0;
};

// One imported symbol. By-ordinal imports have no name.
struct PeImport
{
    std::string module;
    std::string symbol;
    uint16_t ordinal = 0;
    bool byOrdinal = false;
    uint32_t iatRva = 0; // Import address table slot in the mapped image.
};

// One exported symbol. The RVA is relative to the mapped image base.
struct PeExport
{
    std::string name;
    uint16_t ordinal = 0;
    uint32_t rva = 0;
};

// A minimal PE32 reader used by the Linux compatibility layer. It maps headers
// and sections into an RVA-indexed buffer, but never executes the image.
class PeImage
{
public:
    bool LoadAndParse(const std::string& path, std::string& error);

    // Apply base relocations for a chosen load base. With the image's preferred
    // base this validates the blocks and counts the entries without changing
    // bytes. Returns false on a malformed relocation block.
    bool ApplyRelocations(uint32_t loadBase, std::string& error);

    const std::vector<uint8_t>& Mapped() const { return m_Mapped; }
    const std::vector<PeSection>& Sections() const { return m_Sections; }
    const std::vector<PeImport>& Imports() const { return m_Imports; }
    const std::vector<PeExport>& Exports() const { return m_Exports; }

    uint32_t ImageBase() const { return m_ImageBase; }
    uint32_t EntryPoint() const { return m_EntryPoint; }
    uint32_t SizeOfImage() const { return m_SizeOfImage; }
    uint32_t SizeOfHeaders() const { return m_SizeOfHeaders; }
    uint32_t RelocationBlocks() const { return m_RelocationBlocks; }
    uint32_t RelocationEntries() const { return m_RelocationEntries; }
    uint32_t AppliedRelocations() const { return m_AppliedRelocations; }

private:
    bool ParseHeaders(const std::vector<uint8_t>& raw, std::string& error);
    bool MapSections(const std::vector<uint8_t>& raw, std::string& error);
    bool ParseImports(std::string& error);
    bool ParseExports(std::string& error);

    uint32_t ReadU16(uint32_t rva) const;
    uint32_t ReadU32(uint32_t rva) const;
    const char* ReadString(uint32_t rva) const;
    bool InImage(uint32_t rva, uint32_t size) const;

    std::vector<uint8_t> m_Mapped;
    std::vector<PeSection> m_Sections;
    std::vector<PeImport> m_Imports;
    std::vector<PeExport> m_Exports;

    uint32_t m_ImageBase = 0;
    uint32_t m_EntryPoint = 0;
    uint32_t m_SizeOfImage = 0;
    uint32_t m_SizeOfHeaders = 0;
    uint32_t m_ImportRva = 0;
    uint32_t m_ImportSize = 0;
    uint32_t m_ExportRva = 0;
    uint32_t m_ExportSize = 0;
    uint32_t m_RelocationRva = 0;
    uint32_t m_RelocationSize = 0;

    uint32_t m_RelocationBlocks = 0;
    uint32_t m_RelocationEntries = 0;
    uint32_t m_AppliedRelocations = 0;
};
