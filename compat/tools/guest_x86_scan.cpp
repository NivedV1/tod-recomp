// Coverage scanner for the portable x86-32 guest CPU core.
//
// Sweeps a raw code blob (a PE .text section dumped with objcopy) through the
// same decoder the interpreter uses and reports, per mnemonic, how many
// instructions the interpreter can actually execute. Because the decoder is
// shared, a mnemonic counted as "executable" here is one Interpreter::Step
// will run; a gap is a real gap.
//
// Usage: guest_x86_scan <code.bin> [base-hex] [--top N] [--json]
//
// The blob is read locally and only aggregate statistics are printed: no
// instruction bytes or strings from the image are copied into output.

#include "guest_x86.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <string>
#include <vector>

using namespace tod::guest;

namespace
{
    struct Bucket
    {
        uint64_t instructions = 0;
        bool executable = false;
        uint32_t exampleLength = 0;
    };

    std::string Hex(const uint32_t value)
    {
        char buffer[16];
        std::snprintf(buffer, sizeof(buffer), "0x%08X", value);
        return buffer;
    }
}

int main(const int argc, char** argv)
{
    if (argc < 2)
    {
        std::fprintf(stderr,
                     "usage: %s <code.bin> [base-hex] [--top N] [--json]\n", argv[0]);
        return 2;
    }

    uint32_t base = 0x401000;
    int top = 20;
    bool json = false;
    for (int i = 2; i < argc; ++i)
    {
        const std::string argument = argv[i];
        if (argument == "--json")
            json = true;
        else if (argument == "--top" && i + 1 < argc)
            top = std::atoi(argv[++i]);
        else
            base = static_cast<uint32_t>(std::strtoul(argument.c_str(), nullptr, 16));
    }

    std::ifstream file(argv[1], std::ios::binary);
    if (!file)
    {
        std::fprintf(stderr, "cannot open %s\n", argv[1]);
        return 1;
    }
    std::vector<uint8_t> code((std::istreambuf_iterator<char>(file)),
                              std::istreambuf_iterator<char>());
    if (code.empty())
    {
        std::fprintf(stderr, "%s is empty\n", argv[1]);
        return 1;
    }

    std::map<uint16_t, Bucket> buckets;
    uint64_t instructions = 0;
    uint64_t executable = 0;
    uint64_t decodedBytes = 0;
    uint64_t gaps = 0;
    uint64_t desyncBytes = 0;
    std::map<uint8_t, uint64_t> invalidOpcodes;

    size_t offset = 0;
    while (offset < code.size())
    {
        Instruction instruction;
        const size_t length = DecodeOne(code.data() + offset, code.size() - offset,
                                        base + static_cast<uint32_t>(offset), instruction);
        if (length == 0 || length > code.size() - offset)
        {
            // Undecodable byte: record the lead byte we choked on and slide by
            // one byte so a data island cannot hide the rest of the section.
            invalidOpcodes[code[offset]] += 1;
            ++gaps;
            ++desyncBytes;
            ++offset;
            continue;
        }

        ++instructions;
        decodedBytes += length;
        Bucket& bucket = buckets[static_cast<uint16_t>(instruction.mnemonic)];
        bucket.instructions += 1;
        bucket.executable = IsExecutable(instruction);
        if (bucket.exampleLength == 0)
            bucket.exampleLength = static_cast<uint32_t>(length);
        if (bucket.executable)
            ++executable;
        offset += length;
    }

    const uint64_t unsupported = instructions - executable;
    const double decodedPercent = 100.0 * static_cast<double>(decodedBytes) /
                                  static_cast<double>(code.size());
    const double executablePercent = instructions == 0
                                         ? 0.0
                                         : 100.0 * static_cast<double>(executable) /
                                               static_cast<double>(instructions);

    // Rank both the executable and the missing mnemonics by frequency.
    std::vector<std::pair<uint16_t, Bucket>> ranked;
    ranked.reserve(buckets.size());
    for (const auto& entry : buckets)
        ranked.push_back(entry);
    std::sort(ranked.begin(), ranked.end(),
              [](const std::pair<uint16_t, Bucket>& lhs,
                 const std::pair<uint16_t, Bucket>& rhs)
              {
                  if (lhs.second.executable != rhs.second.executable)
                      return !lhs.second.executable; // gaps first
                  return lhs.second.instructions > rhs.second.instructions;
              });

    if (json)
    {
        std::printf("{\n");
        std::printf("  \"bytes\": %zu,\n", code.size());
        std::printf("  \"decodedBytes\": %llu,\n", (unsigned long long)decodedBytes);
        std::printf("  \"instructions\": %llu,\n", (unsigned long long)instructions);
        std::printf("  \"executable\": %llu,\n", (unsigned long long)executable);
        std::printf("  \"unsupported\": %llu,\n", (unsigned long long)unsupported);
        std::printf("  \"desyncedBytes\": %llu,\n", (unsigned long long)desyncBytes);
        std::printf("  \"mnemonics\": %zu,\n", buckets.size());
        std::printf("  \"decodedPercent\": %.3f,\n", decodedPercent);
        std::printf("  \"executablePercent\": %.3f\n", executablePercent);
        std::printf("}\n");
        return 0;
    }

    std::printf("guest x86 coverage scan\n");
    std::printf("  base address        : %s\n", Hex(base).c_str());
    std::printf("  code bytes          : %llu\n", (unsigned long long)code.size());
    std::printf("  decoded bytes       : %llu (%.3f%%)\n",
                (unsigned long long)decodedBytes, decodedPercent);
    std::printf("  instructions        : %llu\n", (unsigned long long)instructions);
    std::printf("  executable          : %llu (%.3f%%)\n",
                (unsigned long long)executable, executablePercent);
    std::printf("  unsupported         : %llu\n", (unsigned long long)unsupported);
    std::printf("  desynced/gap bytes  : %llu\n", (unsigned long long)desyncBytes);
    std::printf("  distinct mnemonics  : %zu\n", buckets.size());

    std::printf("\nmost frequent gaps (mnemonic: count):\n");
    int shown = 0;
    for (const auto& entry : ranked)
    {
        if (entry.second.executable)
            continue;
        if (shown >= top)
            break;
        std::printf("  %-14s %8llu\n", MnemonicName(static_cast<Mnemonic>(entry.first)),
                    (unsigned long long)entry.second.instructions);
        ++shown;
    }
    if (shown == 0)
        std::printf("  (none)\n");

    std::printf("\nmost frequent mnemonics by opcode class:\n");
    shown = 0;
    for (const auto& entry : ranked)
    {
        if (shown >= top)
            break;
        std::printf("  %-14s %8llu %s\n", MnemonicName(static_cast<Mnemonic>(entry.first)),
                    (unsigned long long)entry.second.instructions,
                    entry.second.executable ? "ok" : "gap");
        ++shown;
    }

    if (!invalidOpcodes.empty())
    {
        std::printf("\nundecodable lead bytes: %zu distinct\n", invalidOpcodes.size());
        std::vector<std::pair<uint8_t, uint64_t>> opcodes(invalidOpcodes.begin(),
                                                          invalidOpcodes.end());
        std::sort(opcodes.begin(), opcodes.end(),
                  [](const auto& lhs, const auto& rhs) { return lhs.second > rhs.second; });
        int limit = top;
        for (const auto& entry : opcodes)
        {
            if (limit-- <= 0)
                break;
            std::printf("  %02X %8llu\n", entry.first, (unsigned long long)entry.second);
        }
    }

    return 0;
}
