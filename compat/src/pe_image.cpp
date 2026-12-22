#include "pe_image.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <limits>

namespace
{
    constexpr uint32_t kDosHeaderSize = 0x40;
    constexpr uint16_t kPe32Magic = 0x10B;
    constexpr uint16_t kMachineI386 = 0x14C;
    constexpr uint32_t kExportDirectoryIndex = 0;
    constexpr uint32_t kImportDirectoryIndex = 1;
    constexpr uint32_t kRelocationDirectoryIndex = 5;

    uint16_t Read16(const uint8_t* data)
    {
        uint16_t value = 0;
        std::memcpy(&value, data, sizeof(value));
        return value;
    }

    uint32_t Read32(const uint8_t* data)
    {
        uint32_t value = 0;
        std::memcpy(&value, data, sizeof(value));
        return value;
    }

    void Write32(uint8_t* data, const uint32_t value)
    {
        std::memcpy(data, &value, sizeof(value));
    }
}

bool PeImage::InImage(const uint32_t rva, const uint32_t size) const
{
    return rva < m_Mapped.size() && size <= m_Mapped.size() - rva;
}

uint32_t PeImage::ReadU16(const uint32_t rva) const
{
    return InImage(rva, 2) ? Read16(m_Mapped.data() + rva) : 0;
}

uint32_t PeImage::ReadU32(const uint32_t rva) const
{
    return InImage(rva, 4) ? Read32(m_Mapped.data() + rva) : 0;
}

const char* PeImage::ReadString(const uint32_t rva) const
{
    if (rva >= m_Mapped.size())
        return nullptr;

    const char* const text = reinterpret_cast<const char*>(m_Mapped.data() + rva);
    const size_t remaining = m_Mapped.size() - rva;
    return std::memchr(text, 0, remaining) ? text : nullptr;
}

bool PeImage::LoadAndParse(const std::string& path, std::string& error)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
    {
        error = "cannot open " + path;
        return false;
    }

    file.seekg(0, std::ios::end);
    const std::streamoff length = file.tellg();
    file.seekg(0, std::ios::beg);
    if (length <= 0)
    {
        error = "empty input";
        return false;
    }

    std::vector<uint8_t> raw(static_cast<size_t>(length));
    if (!file.read(reinterpret_cast<char*>(raw.data()), length))
    {
        error = "short read";
        return false;
    }

    m_Sections.clear();
    m_Imports.clear();
    m_Exports.clear();
    m_Mapped.clear();
    m_RelocationBlocks = 0;
    m_RelocationEntries = 0;
    m_AppliedRelocations = 0;

    if (!ParseHeaders(raw, error) || !MapSections(raw, error) ||
        !ParseImports(error) || !ParseExports(error))
        return false;

    return true;
}

bool PeImage::ParseHeaders(const std::vector<uint8_t>& raw, std::string& error)
{
    if (raw.size() < kDosHeaderSize || raw[0] != 'M' || raw[1] != 'Z')
    {
        error = "missing DOS header";
        return false;
    }

    const uint32_t ntOffset = Read32(raw.data() + 0x3C);
    if (ntOffset < kDosHeaderSize || ntOffset > raw.size() - 24 ||
        std::memcmp(raw.data() + ntOffset, "PE\0\0", 4) != 0)
    {
        error = "missing NT header";
        return false;
    }

    const uint8_t* const fileHeader = raw.data() + ntOffset + 4;
    const uint8_t* const optional = fileHeader + 20;
    const uint16_t machine = Read16(fileHeader);
    const uint16_t sectionCount = Read16(fileHeader + 2);
    const uint16_t optionalSize = Read16(fileHeader + 16);

    if (machine != kMachineI386)
    {
        error = "not an i386 image";
        return false;
    }
    if (optionalSize < 96 || optional + optionalSize > raw.data() + raw.size())
    {
        error = "truncated optional header";
        return false;
    }
    if (Read16(optional) != kPe32Magic)
    {
        error = "not a PE32 image";
        return false;
    }

    m_EntryPoint = Read32(optional + 16);
    m_ImageBase = Read32(optional + 28);
    m_SizeOfImage = Read32(optional + 56);
    m_SizeOfHeaders = Read32(optional + 60);

    if (!m_SizeOfImage || m_SizeOfImage > (256u << 20))
    {
        error = "implausible image size";
        return false;
    }

    const uint32_t directoryCount = Read32(optional + 92);
    const uint8_t* const directories = optional + 96;
    const uint32_t directoryLimit = std::min<uint32_t>(directoryCount, 16);
    const uint32_t tableBytes = directoryLimit * 8;
    if (optional + 96 + tableBytes > optional + optionalSize)
    {
        error = "truncated data directory";
        return false;
    }

    if (directoryLimit > kExportDirectoryIndex)
    {
        m_ExportRva = Read32(directories + kExportDirectoryIndex * 8);
        m_ExportSize = Read32(directories + kExportDirectoryIndex * 8 + 4);
    }
    if (directoryLimit > kImportDirectoryIndex)
    {
        m_ImportRva = Read32(directories + kImportDirectoryIndex * 8);
        m_ImportSize = Read32(directories + kImportDirectoryIndex * 8 + 4);
    }
    if (directoryLimit > kRelocationDirectoryIndex)
    {
        m_RelocationRva = Read32(directories + kRelocationDirectoryIndex * 8);
        m_RelocationSize = Read32(directories + kRelocationDirectoryIndex * 8 + 4);
    }

    // Section headers follow the optional header.
    const uint8_t* sectionHeader = optional + optionalSize;
    if (sectionHeader + sectionCount * 40u > raw.data() + raw.size())
    {
        error = "truncated section table";
        return false;
    }

    for (uint16_t i = 0; i < sectionCount; ++i, sectionHeader += 40)
    {
        PeSection section;
        char name[9] = {};
        std::memcpy(name, sectionHeader, 8);
        section.name = name;
        section.virtualSize = Read32(sectionHeader + 8);
        section.virtualAddress = Read32(sectionHeader + 12);
        section.rawSize = Read32(sectionHeader + 16);
        section.rawOffset = Read32(sectionHeader + 20);
        section.characteristics = Read32(sectionHeader + 36);

        if (section.virtualAddress >= m_SizeOfImage ||
            section.virtualSize > m_SizeOfImage - section.virtualAddress)
        {
            error = "section outside the image";
            return false;
        }
        m_Sections.push_back(std::move(section));
    }

    return true;
}

bool PeImage::MapSections(const std::vector<uint8_t>& raw, std::string& error)
{
    m_Mapped.assign(m_SizeOfImage, 0);

    const size_t headerBytes = std::min<size_t>(
        { m_SizeOfHeaders, raw.size(), m_Mapped.size() });
    std::memcpy(m_Mapped.data(), raw.data(), headerBytes);

    for (const PeSection& section : m_Sections)
    {
        if (!section.rawSize)
            continue;

        const uint32_t span = section.virtualSize ? section.virtualSize : section.rawSize;
        const uint32_t copySize = std::min(section.rawSize, span);
        if (!copySize)
            continue;

        if (section.rawOffset > raw.size() || copySize > raw.size() - section.rawOffset ||
            copySize > m_Mapped.size() - section.virtualAddress)
        {
            error = "section data outside the file or image";
            return false;
        }

        std::memcpy(m_Mapped.data() + section.virtualAddress,
                    raw.data() + section.rawOffset, copySize);
    }

    return true;
}

bool PeImage::ParseImports(std::string& error)
{
    if (!m_ImportRva || !m_ImportSize)
        return true;

    if (!InImage(m_ImportRva, std::min<uint32_t>(m_ImportSize, 20)))
    {
        error = "import directory outside the image";
        return false;
    }

    const uint32_t descriptorCount = std::max<uint32_t>(m_ImportSize / 20, 1);
    for (uint32_t descriptor = 0; descriptor < descriptorCount; ++descriptor)
    {
        const uint32_t at = m_ImportRva + descriptor * 20;
        if (!InImage(at, 20))
            break;

        const uint32_t originalFirstThunk = ReadU32(at);
        const uint32_t nameRva = ReadU32(at + 12);
        const uint32_t firstThunk = ReadU32(at + 16);
        if (!originalFirstThunk && !nameRva && !firstThunk)
            break;

        const char* const moduleName = ReadString(nameRva);
        if (!moduleName)
        {
            error = "invalid import module name";
            return false;
        }

        const uint32_t thunkRva = originalFirstThunk ? originalFirstThunk : firstThunk;
        const uint32_t iatBase = firstThunk ? firstThunk : thunkRva;
        if (thunkRva && !InImage(thunkRva, 4))
        {
            error = "import thunk outside the image";
            return false;
        }

        for (uint32_t index = 0; thunkRva && index < 65536; ++index)
        {
            const uint32_t thunkAt = thunkRva + index * 4;
            if (!InImage(thunkAt, 4) || !InImage(iatBase + index * 4, 4))
            {
                error = "truncated import thunk table";
                return false;
            }

            const uint32_t thunk = ReadU32(thunkAt);
            if (!thunk)
                break;

            PeImport imported;
            imported.module = moduleName;
            imported.iatRva = iatBase + index * 4;
            if (thunk & 0x80000000u)
            {
                imported.byOrdinal = true;
                imported.ordinal = static_cast<uint16_t>(thunk & 0xFFFFu);
            }
            else
            {
                const uint32_t hintNameRva = thunk & 0x7FFFFFFFu;
                const char* const symbol = ReadString(hintNameRva + 2);
                if (!symbol)
                {
                    error = "invalid import symbol name";
                    return false;
                }
                imported.symbol = symbol;
            }
            m_Imports.push_back(std::move(imported));
        }
    }

    return true;
}

bool PeImage::ParseExports(std::string& error)
{
    if (!m_ExportRva || !m_ExportSize)
        return true;

    if (!InImage(m_ExportRva, 40))
    {
        error = "export directory outside the image";
        return false;
    }

    const uint32_t ordinalBase = ReadU32(m_ExportRva + 16);
    const uint32_t functionCount = ReadU32(m_ExportRva + 20);
    const uint32_t nameCount = ReadU32(m_ExportRva + 24);
    const uint32_t functionTable = ReadU32(m_ExportRva + 28);
    const uint32_t nameTable = ReadU32(m_ExportRva + 32);
    const uint32_t ordinalTable = ReadU32(m_ExportRva + 36);

    if (nameCount > 65536 || functionCount > 65536)
    {
        error = "implausible export table size";
        return false;
    }

    for (uint32_t i = 0; i < nameCount; ++i)
    {
        if (!InImage(nameTable + i * 4, 4) || !InImage(ordinalTable + i * 2, 2))
        {
            error = "truncated export name table";
            return false;
        }

        const uint32_t nameRva = ReadU32(nameTable + i * 4);
        const uint32_t ordinalIndex = ReadU16(ordinalTable + i * 2);
        if (ordinalIndex >= functionCount)
        {
            error = "export ordinal outside the function table";
            return false;
        }

        const uint32_t functionRva = ReadU32(functionTable + ordinalIndex * 4);
        const char* const name = ReadString(nameRva);
        if (!name)
        {
            error = "invalid export name";
            return false;
        }

        PeExport exported;
        exported.name = name;
        exported.ordinal = static_cast<uint16_t>(ordinalBase + ordinalIndex);
        exported.rva = functionRva;
        m_Exports.push_back(std::move(exported));
    }

    return true;
}

bool PeImage::ApplyRelocations(const uint32_t loadBase, std::string& error)
{
    m_RelocationBlocks = 0;
    m_RelocationEntries = 0;
    m_AppliedRelocations = 0;

    if (!m_RelocationRva || !m_RelocationSize)
        return true;

    if (!InImage(m_RelocationRva, std::min<uint32_t>(m_RelocationSize, 8)))
    {
        error = "relocation directory outside the image";
        return false;
    }

    const int64_t delta = static_cast<int64_t>(loadBase) - static_cast<int64_t>(m_ImageBase);
    uint32_t offset = 0;
    while (offset + 8 <= m_RelocationSize)
    {
        const uint32_t blockAt = m_RelocationRva + offset;
        if (!InImage(blockAt, 8))
        {
            error = "truncated relocation block";
            return false;
        }

        const uint32_t pageRva = ReadU32(blockAt);
        const uint32_t blockSize = ReadU32(blockAt + 4);
        if (blockSize < 8 || blockSize > m_RelocationSize - offset)
        {
            error = "invalid relocation block size";
            return false;
        }
        if (!InImage(blockAt, blockSize))
        {
            error = "relocation block outside the image";
            return false;
        }

        ++m_RelocationBlocks;
        for (uint32_t entryOffset = 8; entryOffset + 2 <= blockSize; entryOffset += 2)
        {
            const uint16_t entry = static_cast<uint16_t>(ReadU16(blockAt + entryOffset));
            const uint16_t type = entry >> 12;
            const uint16_t withinPage = entry & 0x0FFF;
            if (type == 0) // IMAGE_REL_BASED_ABSOLUTE padding
                continue;

            ++m_RelocationEntries;
            if (type != 3) // IMAGE_REL_BASED_HIGHLOW
                continue;

            const uint32_t target = pageRva + withinPage;
            if (!InImage(target, 4))
            {
                error = "relocation target outside the image";
                return false;
            }
            if (delta != 0)
            {
                const uint32_t oldValue = ReadU32(target);
                Write32(m_Mapped.data() + target,
                        static_cast<uint32_t>(static_cast<int64_t>(oldValue) + delta));
            }
            ++m_AppliedRelocations;
        }

        offset += blockSize;
    }

    if (offset != m_RelocationSize)
    {
        error = "trailing bytes in relocation directory";
        return false;
    }

    return true;
}
