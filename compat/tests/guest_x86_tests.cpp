// Unit tests for the portable x86-32 guest CPU core.
//
// Everything here is hand-encoded machine code so the expectations are checked
// against the Intel encoding rather than against another implementation. Only
// instructions the interpreter claims to support (IsExecutable) are executed;
// the coverage scanner is what measures the shipped image.

#include "guest_x86.h"

#include <cmath>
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
    int failures = 0;

    void check(const bool ok, const char* const what)
    {
        std::printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
        if (!ok)
            ++failures;
    }

    constexpr uint32_t kCodeBase = 0x401000;
    constexpr uint32_t kStackTop = 0x408000;
    constexpr uint32_t kScratch = 0x407F00;

    struct Machine
    {
        FlatMemory memory{0x400000, 0x10000};
        CpuState cpu;
        Interpreter interpreter;

        Machine() : interpreter(cpu, memory)
        {
            cpu.reg[kEsp] = kStackTop;
            cpu.reg[kEbp] = kStackTop;
            cpu.eip = kCodeBase;
        }

        void LoadAt(const uint32_t address, const std::vector<uint8_t>& bytes)
        {
            uint32_t at = address;
            for (const uint8_t byte : bytes)
            {
                memory.Write(at, &byte, 1);
                ++at;
            }
        }
        void Load(const std::vector<uint8_t>& bytes) { LoadAt(kCodeBase, bytes); }

        StopReason Run(const int steps, Trap* const out = nullptr)
        {
            Trap trap;
            StopReason reason = StopReason::kNone;
            for (int i = 0; i < steps; ++i)
            {
                reason = interpreter.Step(trap);
                if (reason != StopReason::kNone)
                    break;
            }
            if (out)
                *out = trap;
            return reason;
        }

        bool ReadDword(const uint32_t address, uint32_t& value) const
        {
            return const_cast<FlatMemory&>(memory).Read(address, &value, 4);
        }
        bool ReadDouble(const uint32_t address, double& value) const
        {
            return const_cast<FlatMemory&>(memory).Read(address, &value, 8);
        }
        void SetXmmFloat(const int index, const float value)
        {
            std::memcpy(interpreter.Vectors().xmm[index], &value, 4);
        }
        float XmmFloat(const int index)
        {
            float value = 0.0f;
            std::memcpy(&value, interpreter.Vectors().xmm[index], 4);
            return value;
        }
        void SetXmmBytes(const int index, const std::vector<uint8_t>& bytes)
        {
            std::memset(interpreter.Vectors().xmm[index], 0, 16);
            std::memcpy(interpreter.Vectors().xmm[index], bytes.data(), bytes.size());
        }
        void SetXmmDwords(const int index, const uint32_t low, const uint32_t high)
        {
            std::memcpy(interpreter.Vectors().xmm[index], &low, 4);
            std::memcpy(interpreter.Vectors().xmm[index] + 4, &high, 4);
        }
        uint32_t XmmDword(const int index, const int lane) const
        {
            uint32_t value = 0;
            std::memcpy(&value, interpreter.Vectors().xmm[index] + lane * 4, 4);
            return value;
        }
        uint8_t XmmByte(const int index, const int offset) const
        {
            return interpreter.Vectors().xmm[index][offset];
        }
        void SetMmBytes(const int index, const std::vector<uint8_t>& bytes)
        {
            std::memset(interpreter.Vectors().mm[index], 0, 8);
            std::memcpy(interpreter.Vectors().mm[index], bytes.data(), bytes.size());
        }
        uint8_t MmByte(const int index, const int offset) const
        {
            return interpreter.Vectors().mm[index][offset];
        }
        uint32_t MmDword(const int index, const int lane) const
        {
            uint32_t value = 0;
            std::memcpy(&value, interpreter.Vectors().mm[index] + lane * 4, 4);
            return value;
        }
        void SetMmFloat(const int index, const int lane, const float value)
        {
            std::memcpy(interpreter.Vectors().mm[index] + lane * 4, &value, 4);
        }
        void SetMmDword(const int index, const int lane, const uint32_t value)
        {
            std::memcpy(interpreter.Vectors().mm[index] + lane * 4, &value, 4);
        }
        float MmFloat(const int index, const int lane) const
        {
            float value = 0.0f;
            std::memcpy(&value, interpreter.Vectors().mm[index] + lane * 4, 4);
            return value;
        }
        void SetMmWords(const int index, const std::vector<uint16_t>& words)
        {
            std::memset(interpreter.Vectors().mm[index], 0, 8);
            for (size_t i = 0; i < words.size(); ++i)
                std::memcpy(interpreter.Vectors().mm[index] + i * 2, &words[i], 2);
        }
        uint16_t MmWord(const int index, const int lane) const
        {
            uint16_t value = 0;
            std::memcpy(&value, interpreter.Vectors().mm[index] + lane * 2, 2);
            return value;
        }
    };

    bool FlagSet(const CpuState& cpu, const uint32_t bit) { return (cpu.eflags & bit) != 0; }

    std::vector<uint8_t> Bytes(std::initializer_list<uint8_t> list)
    {
        return std::vector<uint8_t>(list);
    }

    // -----------------------------------------------------------------
    // Decoder
    // -----------------------------------------------------------------
    void DecoderTests()
    {
        Instruction instruction;
        const std::vector<uint8_t> movEaxImm = Bytes({0xB8, 0x44, 0x33, 0x22, 0x11});
        check(DecodeOne(movEaxImm.data(), movEaxImm.size(), kCodeBase, instruction) == 5,
              "decoder: mov eax, imm32 is 5 bytes");
        check(instruction.mnemonic == Mnemonic::kMov && instruction.operandSize == 4 &&
                  instruction.immediateU == 0x11223344 && instruction.rmReg == kEax,
              "decoder: mov eax, 0x11223344 operands");

        const std::vector<uint8_t> addRmReg = Bytes({0x01, 0xC8});
        check(DecodeOne(addRmReg.data(), addRmReg.size(), kCodeBase, instruction) == 2 &&
                  instruction.mnemonic == Mnemonic::kAdd && instruction.resultInRm &&
                  instruction.rmReg == kEax && instruction.regReg == kEcx,
              "decoder: add eax, ecx is rm=eax reg=ecx, result in rm");

        const std::vector<uint8_t> movMemSib = Bytes({0x8B, 0x44, 0x8D, 0xF0});
        check(DecodeOne(movMemSib.data(), movMemSib.size(), kCodeBase, instruction) == 4 &&
                  instruction.rmIsMemory && instruction.rm.hasBase &&
                  instruction.rm.baseReg == kEbp && instruction.rm.hasIndex &&
                  instruction.rm.indexReg == kEcx && instruction.rm.scale == 4 &&
                  instruction.rm.disp == -16,
              "decoder: mov eax, [ebp+ecx*4-16] SIB/disp");

        const std::vector<uint8_t> jccShort = Bytes({0x74, 0xFE});
        check(DecodeOne(jccShort.data(), jccShort.size(), kCodeBase, instruction) == 2 &&
                  instruction.mnemonic == Mnemonic::kJcc && instruction.condition == kCondE &&
                  instruction.relative == -2,
              "decoder: je -2");

        const std::vector<uint8_t> movss = Bytes({0xF3, 0x0F, 0x10, 0xC1});
        check(DecodeOne(movss.data(), movss.size(), kCodeBase, instruction) == 4 &&
                  instruction.mnemonic == Mnemonic::kMovss && instruction.vectorSize == 4 &&
                  !instruction.storeBackwards && instruction.rmReg == 1 &&
                  instruction.regReg == 0,
              "decoder: movss xmm0, xmm1");

        const std::vector<uint8_t> movssStore = Bytes({0xF3, 0x0F, 0x11, 0x0D, 0x00, 0xF0, 0x40, 0x00});
        check(DecodeOne(movssStore.data(), movssStore.size(), kCodeBase, instruction) == 8 &&
                  instruction.mnemonic == Mnemonic::kMovss && instruction.storeBackwards &&
                  instruction.rmIsMemory && instruction.rm.disp == 0x40F000,
              "decoder: movss [0x40F000], xmm1");

        const std::vector<uint8_t> faddp = Bytes({0xDE, 0xC1});
        check(DecodeOne(faddp.data(), faddp.size(), kCodeBase, instruction) == 2 &&
                  instruction.mnemonic == Mnemonic::kFaddp && instruction.rmReg == 1,
              "decoder: faddp st(1), st");

        const std::vector<uint8_t> fldQword = Bytes({0xDD, 0x05, 0x00, 0xF0, 0x40, 0x00});
        check(DecodeOne(fldQword.data(), fldQword.size(), kCodeBase, instruction) == 6 &&
                  instruction.mnemonic == Mnemonic::kFld && instruction.operandSize == 8,
              "decoder: fld qword [0x40F000]");

        // Unsupported-but-length-known encodings must not desynchronise the
        // scanner: a non-zero length with kInvalid/kUnsupported* is the contract.
        const std::vector<uint8_t> movsSreg = Bytes({0x8C, 0xC0});
        check(DecodeOne(movsSreg.data(), movsSreg.size(), kCodeBase, instruction) == 2 &&
                  !IsExecutable(instruction),
              "decoder: mov eax, es reports a length but is not executable");

        const std::vector<uint8_t> movsdOpcode = Bytes({0xF2, 0x0F, 0x10, 0xC1});
        check(DecodeOne(movsdOpcode.data(), movsdOpcode.size(), kCodeBase, instruction) == 4 &&
                  instruction.mnemonic == Mnemonic::kMovsd && instruction.vectorSize == 8 &&
                  IsExecutable(instruction),
              "decoder: F2 0F 10 decodes as an executable scalar-double movsd");

        const std::vector<uint8_t> bswapOpcode = Bytes({0x0F, 0xC8});
        check(DecodeOne(bswapOpcode.data(), bswapOpcode.size(), kCodeBase, instruction) == 2 &&
                  instruction.mnemonic == Mnemonic::kInvalid,
              "decoder: bswap is not decoded");
    }

    // -----------------------------------------------------------------
    // Integer core
    // -----------------------------------------------------------------
    void IntegerTests()
    {
        {
            Machine m;
            m.Load(Bytes({0xB8, 0x44, 0x33, 0x22, 0x11,       // mov eax, 0x11223344
                          0x83, 0xC0, 0x05,                   // add eax, 5
                          0x3D, 0x49, 0x33, 0x22, 0x11}));    // cmp eax, 0x11223349
            check(m.Run(3) == StopReason::kNone, "arith: run completes");
            check(m.cpu.reg[kEax] == 0x11223349, "arith: add eax, 5");
            check(FlagSet(m.cpu, kZf) && !FlagSet(m.cpu, kCf) && !FlagSet(m.cpu, kSf),
                  "arith: cmp equal sets ZF only");
            check(m.cpu.eip == kCodeBase + 13, "arith: eip advanced by the decoded lengths");
        }
        {
            Machine m;
            m.Load(Bytes({0xB8, 0xFF, 0xFF, 0xFF, 0xFF,       // mov eax, -1
                          0x83, 0xC0, 0x01}));                // add eax, 1
            m.Run(2);
            check(m.cpu.reg[kEax] == 0 && FlagSet(m.cpu, kCf) && FlagSet(m.cpu, kZf),
                  "flags: -1 + 1 wraps with CF and ZF");
        }
        {
            Machine m;
            m.Load(Bytes({0xB8, 0xFF, 0xFF, 0xFF, 0x7F,       // mov eax, 0x7FFFFFFF
                          0x83, 0xC0, 0x01}));                // add eax, 1
            m.Run(2);
            check(m.cpu.reg[kEax] == 0x80000000u && FlagSet(m.cpu, kOf) &&
                      FlagSet(m.cpu, kSf) && !FlagSet(m.cpu, kCf),
                  "flags: INT32_MAX + 1 sets OF and SF without CF");
        }
        {
            Machine m;
            m.Load(Bytes({0xB8, 0x10, 0x00, 0x00, 0x00,       // mov eax, 16
                          0x83, 0xE8, 0x20}));                // sub eax, 32
            m.Run(2);
            check(m.cpu.reg[kEax] == 0xFFFFFFF0u && FlagSet(m.cpu, kCf) && FlagSet(m.cpu, kSf),
                  "flags: sub immediate sign-extends (16 - 32 borrows)");
        }
        {
            Machine m;
            m.Load(Bytes({0xB8, 0x00, 0x00, 0x00, 0x00,       // mov eax, 0
                          0x83, 0xC8, 0x06,                   // or eax, 6
                          0x83, 0xE0, 0x04}));                // and eax, 4
            m.Run(3);
            check(m.cpu.reg[kEax] == 4 && !FlagSet(m.cpu, kCf) && !FlagSet(m.cpu, kZf),
                  "logic: or/and clear CF and produce 4");
        }
        {
            Machine m;
            m.Load(Bytes({0x50 + kEbx,                          // push ebx
                          0x68, 0xEF, 0xBE, 0xAD, 0xDE,        // push 0xDEADBEEF
                          0x5B,                                // pop ebx
                          0x5A}));                             // pop edx
            m.cpu.reg[kEbx] = 0;
            m.Run(4);
            check(m.cpu.reg[kEbx] == 0xDEADBEEF, "stack: push imm32 then pop into ebx");
            check(m.cpu.reg[kEsp] == kStackTop, "stack: esp returns to its starting value");
            check(m.cpu.reg[kEdx] == 0, "stack: pop into edx restores the original ebx");
        }
        {
            Machine m;
            m.Load(Bytes({0x6A, 0xF8}));                        // push -8
            m.Run(1);
            uint32_t pushed = 0;
            check(m.ReadDword(kStackTop - 4, pushed) && pushed == 0xFFFFFFF8u,
                  "stack: push imm8 sign-extends to 32 bits");
        }
        {
            Machine m;
            m.LoadAt(kCodeBase, Bytes({0xE8, 0x05, 0x00, 0x00, 0x00, // call kCodeBase+10
                                       0xBB, 0x07, 0x00, 0x00, 0x00, // mov ebx, 7
                                       0xB8, 0x2A, 0x00, 0x00, 0x00, // mov eax, 42
                                       0xC3}));                      // ret
            check(m.Run(4) == StopReason::kNone, "call: call/ret round trip");
            check(m.cpu.reg[kEax] == 42 && m.cpu.reg[kEbx] == 7,
                  "call: callee ran before the caller continued");
            check(m.cpu.reg[kEsp] == kStackTop, "call: ret popped the return address");
            check(m.cpu.eip == kCodeBase + 10, "call: eip back after the call site");
        }
        {
            Machine m;
            m.Load(Bytes({0xB8, 0x05, 0x00, 0x00, 0x00,   // mov eax, 5
                          0x83, 0xF8, 0x05,               // cmp eax, 5
                          0x74, 0x05,                     // je +5
                          0xBB, 0x01, 0x00, 0x00, 0x00,   // mov ebx, 1   (skipped)
                          0xBB, 0x02, 0x00, 0x00, 0x00}));// mov ebx, 2
            m.Run(4);
            check(m.cpu.reg[kEbx] == 2, "jcc: taken je skips the intervening store");
        }
        {
            Machine m;
            m.Load(Bytes({0xB8, 0x05, 0x00, 0x00, 0x00,   // mov eax, 5
                          0x83, 0xF8, 0x04,               // cmp eax, 4
                          0x74, 0x05,                     // je +5 (not taken)
                          0xBB, 0x01, 0x00, 0x00, 0x00,   // mov ebx, 1
                          0xBB, 0x02, 0x00, 0x00, 0x00}));// mov ebx, 2
            m.Run(4);
            check(m.cpu.reg[kEbx] == 1, "jcc: untaken je falls through");
        }
        {
            Machine m;
            m.Load(Bytes({0xB8, 0x80, 0xFF, 0xFF, 0xFF,       // mov eax, 0xFFFFFF80
                          0x0F, 0xB6, 0xC8,                   // movzx ecx, al
                          0x0F, 0xBE, 0xD0}));                // movsx edx, al
            m.Run(3);
            check(m.cpu.reg[kEcx] == 0x80, "movzx: zero-extends al");
            check(m.cpu.reg[kEdx] == 0xFFFFFF80u, "movsx: sign-extends al");
        }
        {
            Machine m;
            m.Load(Bytes({0xB8, 0x78, 0x56, 0x34, 0x12,       // mov eax, 0x12345678
                          0xC1, 0xE0, 0x04,                   // shl eax, 4
                          0xC1, 0xE8, 0x04}));                // shr eax, 4
            m.Run(3);
            check(m.cpu.reg[kEax] == 0x02345678, "shifts: shl then shr");
        }
        {
            Machine m;
            m.Load(Bytes({0xB8, 0x00, 0x00, 0x00, 0x80,       // mov eax, 0x80000000
                          0xD1, 0xF8}));                      // sar eax, 1
            m.Run(2);
            check(m.cpu.reg[kEax] == 0xC0000000u && FlagSet(m.cpu, kSf),
                  "shifts: sar keeps the sign bit");
        }
        {
            Machine m;
            m.Load(Bytes({0xB9, 0x03, 0x00, 0x00, 0x00,       // mov ecx, 3
                          0xB8, 0x10, 0x00, 0x00, 0x00,       // mov eax, 16
                          0xD3, 0xE8}));                      // shr eax, cl
            m.Run(3);
            check(m.cpu.reg[kEax] == 2, "shifts: shr by cl");
        }
        {
            Machine m;
            m.Load(Bytes({0xB8, 0x07, 0x00, 0x00, 0x00,       // mov eax, 7
                          0xB9, 0x06, 0x00, 0x00, 0x00,       // mov ecx, 6
                          0x0F, 0xAF, 0xC1,                   // imul eax, ecx
                          0xBB, 0x05, 0x00, 0x00, 0x00,       // mov ebx, 5
                          0x6B, 0xD3, 0xFD}));                // imul edx, ebx, -3
            m.Run(5);
            check(m.cpu.reg[kEax] == 42, "imul: two-operand form");
            check(m.cpu.reg[kEdx] == 0xFFFFFFF1u, "imul: three-operand form with imm8");
        }
        {
            Machine m;
            m.Load(Bytes({0xB8, 0x64, 0x00, 0x00, 0x00,       // mov eax, 100
                          0x99,                               // cdq
                          0xB9, 0x07, 0x00, 0x00, 0x00,       // mov ecx, 7
                          0xF7, 0xF9}));                      // idiv ecx
            m.Run(4);
            check(m.cpu.reg[kEax] == 14 && m.cpu.reg[kEdx] == 2, "idiv: quotient and remainder");
        }
        {
            Machine m;
            m.Load(Bytes({0xF7, 0xF1}));                      // div ecx
            m.cpu.reg[kEax] = 100;
            m.cpu.reg[kEdx] = 0;
            m.cpu.reg[kEcx] = 7;
            m.Run(1);
            check(m.cpu.reg[kEax] == 14 && m.cpu.reg[kEdx] == 2, "div: unsigned quotient/remainder");
        }
        {
            Machine m;
            m.Load(Bytes({0x8D, 0x4D, 0xFC}));                // lea ecx, [ebp-4]
            m.Run(1);
            check(m.cpu.reg[kEcx] == kStackTop - 4 && m.cpu.reg[kEbp] == kStackTop,
                  "lea: computes the address without loading");
        }
        {
            Machine m;
            m.Load(Bytes({0x89, 0x45, 0xF8,                    // mov [ebp-8], eax
                          0x8B, 0x5D, 0xF8}));                // mov ebx, [ebp-8]
            m.cpu.reg[kEax] = 0xC0FFEE00u;
            m.Run(2);
            uint32_t stored = 0;
            check(m.ReadDword(kStackTop - 8, stored) && stored == 0xC0FFEE00u,
                  "memory: store through [ebp-8]");
            check(m.cpu.reg[kEbx] == 0xC0FFEE00u, "memory: load through [ebp-8]");
        }
        {
            Machine m;
            m.Load(Bytes({0xB8, 0x00, 0x01, 0x00, 0x00}));    // mov eax, 256
            Trap trap;
            m.Run(1, &trap);
            m.LoadAt(kCodeBase + 5, Bytes({0xB9, 0xFF, 0xFF, 0xFF, 0xFF})); // mov ecx, -1
            m.Run(1, &trap);
            m.LoadAt(kCodeBase + 10, Bytes({0x8B, 0x11}));    // mov edx, [ecx]
            const StopReason reason = m.Run(1, &trap);
            check(reason == StopReason::kFault && trap.address == kCodeBase + 10 &&
                      trap.detail.find("read fault") != std::string::npos,
                  "memory: unmapped read traps with the faulting address");
        }
        {
            Machine m;
            m.Load(Bytes({0xB8, 0x00, 0x00, 0x00, 0x00,       // mov eax, 0
                          0x83, 0xF8, 0x00,                   // cmp eax, 0
                          0x0F, 0x94, 0xC1,                   // sete cl
                          0xBB, 0x09, 0x00, 0x00, 0x00,       // mov ebx, 9
                          0x0F, 0x44, 0xD8}));                // cmove ebx, eax
            m.Run(5);
            check(m.cpu.reg[kEcx] == 1, "setcc: sete writes 1");
            check(m.cpu.reg[kEbx] == 0, "cmov: cmove copies eax when ZF is set");
        }
        {
            Machine m;
            m.Load(Bytes({0xF8,                               // clc
                          0x9C,                               // pushfd
                          0xF9,                               // stc
                          0x9D}));                            // popfd
            m.Run(4);
            check(!FlagSet(m.cpu, kCf), "flags: popfd restores the saved CF (0)");
        }
        {
            Machine m;
            m.Load(Bytes({0xC8, 0x10, 0x00, 0x00,             // enter 16, 0
                          0xC9}));                            // leave
            const uint32_t espBefore = m.cpu.reg[kEsp];
            m.Run(2);
            check(m.cpu.reg[kEsp] == espBefore && m.cpu.reg[kEbp] == espBefore,
                  "enter/leave: frame is balanced");
        }
        {
            // Import transition: a call whose target is outside guest code is
            // offered to the engine hook.
            Machine m;
            m.LoadAt(kCodeBase, Bytes({0xE8, 0xFB, 0x0F, 0x00, 0x00})); // call kCodeBase+0x1000
            uint32_t seenTarget = 0;
            m.interpreter.SetImportHandler(
                [&](CpuState& cpu, const uint32_t target, uint32_t& resumeEip, Trap& trap)
                {
                    (void)trap;
                    seenTarget = target;
                    cpu.reg[kEax] = 0x1234;
                    resumeEip += 1; // pretend the import consumed one more byte
                    return true;
                });
            const StopReason reason = m.Run(1);
            check(reason == StopReason::kNone && seenTarget == kCodeBase + 0x1000,
                  "imports: call to an unmapped target reaches the hook");
            check(m.cpu.reg[kEax] == 0x1234 && m.cpu.eip == kCodeBase + 6,
                  "imports: hook result and resume address are honoured");
        }
        {
            Machine m;
            m.Load(Bytes({0xF4}));                            // hlt
            const StopReason reason = m.Run(1);
            check(reason == StopReason::kHalt, "control: hlt stops the interpreter");
        }
    }

    // -----------------------------------------------------------------
    // SSE
    // -----------------------------------------------------------------
    void SseTests()
    {
        {
            Machine m;
            m.Load(Bytes({0xF3, 0x0F, 0x10, 0xC1}));          // movss xmm0, xmm1
            m.SetXmmFloat(1, 1.5f);
            m.Run(1);
            check(m.XmmFloat(0) == 1.5f, "sse: movss xmm0, xmm1");
        }
        {
            Machine m;
            m.Load(Bytes({0xF3, 0x0F, 0x58, 0xC1}));          // addss xmm0, xmm1
            m.SetXmmFloat(0, 2.0f);
            m.SetXmmFloat(1, 1.5f);
            m.Run(1);
            check(m.XmmFloat(0) == 3.5f, "sse: addss xmm0, xmm1");
        }
        {
            Machine m;
            // mulss then divss then sqrtss, all register forms.
            m.Load(Bytes({0xF3, 0x0F, 0x59, 0xC1,              // mulss xmm0, xmm1
                          0xF3, 0x0F, 0x5E, 0xC1,              // divss xmm0, xmm1
                          0xF3, 0x0F, 0x51, 0xC1}));           // sqrtss xmm0, xmm1
            m.SetXmmFloat(0, 4.0f);
            m.SetXmmFloat(1, 4.0f);
            m.Run(3);
            check(m.XmmFloat(0) == 2.0f, "sse: mulss/divss/sqrtss chain");
        }
        {
            Machine m;
            m.Load(Bytes({0x0F, 0x57, 0xC1}));                // xorps xmm0, xmm1
            m.SetXmmFloat(0, 1.0f);
            m.SetXmmFloat(1, 1.0f);
            m.Run(1);
            check(m.XmmFloat(0) == 0.0f, "sse: xorps xmm0, xmm1 clears the lane");
            bool zero = true;
            for (int i = 4; i < 16; ++i)
                zero = zero && m.interpreter.Vectors().xmm[0][i] == 0;
            check(zero, "sse: xorps cleared the whole register");
        }
        {
            Machine m;
            m.Load(Bytes({0x0F, 0x28, 0xD0}));                // movaps xmm2, xmm0
            m.SetXmmFloat(0, 9.0f);
            m.Run(1);
            float copy = 0.0f;
            std::memcpy(&copy, m.interpreter.Vectors().xmm[2], 4);
            check(copy == 9.0f, "sse: movaps xmm2, xmm0");
        }
        {
            Machine m;
            m.Load(Bytes({0xF3, 0x0F, 0x11, 0x0D, 0x00, 0xFF, 0x40, 0x00, // movss [0x40FF00], xmm1
                          0xF3, 0x0F, 0x10, 0x15, 0x00, 0xFF, 0x40, 0x00})); // movss xmm2, [0x40FF00]
            m.SetXmmFloat(1, -2.25f);
            m.Run(2);
            float loaded = 0.0f;
            m.memory.Read(0x40FF00, &loaded, 4);
            check(loaded == -2.25f, "sse: movss store to memory");
            float lane2 = 0.0f;
            std::memcpy(&lane2, m.interpreter.Vectors().xmm[2], 4);
            check(lane2 == -2.25f, "sse: movss load from memory");
        }
        {
            Machine m;
            m.Load(Bytes({0xF3, 0x0F, 0x2A, 0xC0}));          // cvtsi2ss xmm0, eax
            m.cpu.reg[kEax] = -7;
            m.Run(1);
            check(m.XmmFloat(0) == -7.0f, "sse: cvtsi2ss of a negative integer");
        }
        {
            Machine m;
            m.Load(Bytes({0xF3, 0x0F, 0x2C, 0xC8}));          // cvttss2si ecx, xmm0
            m.SetXmmFloat(0, 3.75f);
            m.Run(1);
            check(m.cpu.reg[kEcx] == 3, "sse: cvttss2si truncates");
        }
        {
            Machine m;
            m.Load(Bytes({0x0F, 0x2F, 0xC1}));                // comiss xmm0, xmm1
            m.SetXmmFloat(0, 1.0f);
            m.SetXmmFloat(1, 2.0f);
            m.Run(1);
            check(FlagSet(m.cpu, kCf) && !FlagSet(m.cpu, kZf),
                  "sse: comiss sets CF when xmm0 < xmm1");
        }
        {
            Machine m;
            m.Load(Bytes({0x66, 0x0F, 0x6E, 0xC0,              // movd xmm0, eax
                          0x66, 0x0F, 0x7E, 0xC3}));          // movd ebx, xmm0
            m.cpu.reg[kEax] = 0xAABBCCDDu;
            check(m.Run(1) == StopReason::kNone, "sse: movd xmm0, eax executes");
            m.Run(1);
            check(m.cpu.reg[kEbx] == 0xAABBCCDDu, "sse: movd GPR -> xmm -> GPR");
        }
        {
            Machine m;
            m.Load(Bytes({0x66, 0x0F, 0x6F, 0xC1,              // movdqa xmm0, xmm1
                          0x0F, 0x77}));                      // emms
            for (int i = 0; i < 16; ++i)
                m.interpreter.Vectors().xmm[1][i] = static_cast<uint8_t>(0x10 + i);
            check(m.Run(2) == StopReason::kNone, "sse: movdqa and emms execute");
            bool same = true;
            for (int i = 0; i < 16; ++i)
                same = same && m.interpreter.Vectors().xmm[0][i] ==
                                   m.interpreter.Vectors().xmm[1][i];
            check(same, "sse: movdqa copied all 16 bytes");
        }
        {
            Machine m;
            m.Load(Bytes({0x0F, 0x50, 0xC8}));                // movmskps ecx, xmm0
            m.interpreter.Vectors().xmm[0][3] = 0x80;         // lane 0 negative
            m.interpreter.Vectors().xmm[0][11] = 0x80;        // lane 2 negative
            m.Run(1);
            check(m.cpu.reg[kEcx] == 0x5, "sse: movmskps collects the sign bits");
        }
    }

    // -----------------------------------------------------------------
    // MMX / SSE2 packed integers
    // -----------------------------------------------------------------
    void PackedTests()
    {
        {
            // 66 0F FC C1: paddb xmm0, xmm1 -- byte lanes wrap, no saturation.
            Machine m;
            m.Load(Bytes({0x66, 0x0F, 0xFC, 0xC1}));
            m.SetXmmBytes(0, {0xF0, 0x7F, 0x01, 0x00, 0x10, 0x20, 0x30, 0x40,
                              0x50, 0x60, 0x70, 0x80, 0x90, 0xA0, 0xB0, 0xC0});
            m.SetXmmBytes(1, {0x20, 0x01, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00,
                              0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00});
            m.Run(1);
            check(m.XmmByte(0, 0) == 0x10, "packed: paddb wraps the low byte (0xF0 + 0x20)");
            check(m.XmmByte(0, 1) == 0x80, "packed: paddb 0x7F + 0x01 wraps to 0x80");
            check(m.XmmByte(0, 2) == 0x00, "packed: paddb 0x01 + 0xFF wraps to 0x00");
        }
        {
            // 66 0F EC C1: paddsb xmm0, xmm1 -- signed saturation stops at 0x7F.
            Machine m;
            m.Load(Bytes({0x66, 0x0F, 0xEC, 0xC1}));
            m.SetXmmBytes(0, {0x7F, 0x80, 0x40, 0xFF});
            m.SetXmmBytes(1, {0x01, 0x80, 0x40, 0x01});
            m.Run(1);
            check(m.XmmByte(0, 0) == 0x7F, "packed: paddsb saturates 0x7F + 1 to 0x7F");
            check(m.XmmByte(0, 1) == 0x80, "packed: paddsb saturates 0x80 + 0x80 to 0x80");
            check(m.XmmByte(0, 2) == 0x7F, "packed: paddsb saturates 0x40 + 0x40 to 0x7F");
            check(m.XmmByte(0, 3) == 0x00, "packed: paddsb 0xFF(-1) + 1 is 0");
        }
        {
            // 66 0F D8 C1: psubusb xmm0, xmm1 -- unsigned saturating subtract.
            Machine m;
            m.Load(Bytes({0x66, 0x0F, 0xD8, 0xC1}));
            m.SetXmmBytes(0, {0x10, 0x80, 0xFF});
            m.SetXmmBytes(1, {0x20, 0x01, 0x01});
            m.Run(1);
            check(m.XmmByte(0, 0) == 0x00, "packed: psubusb clamps 0x10 - 0x20 to 0");
            check(m.XmmByte(0, 1) == 0x7F, "packed: psubusb 0x80 - 0x01 is 0x7F");
            check(m.XmmByte(0, 2) == 0xFE, "packed: psubusb 0xFF - 0x01 is 0xFE");
        }
        {
            // 66 0F D5 C1: pmullw keeps the low word, 66 0F E5 C1: pmulhw the high.
            Machine m;
            m.Load(Bytes({0x66, 0x0F, 0xD5, 0xC1,              // pmullw xmm0, xmm1
                          0x66, 0x0F, 0xE5, 0xC2}));           // pmulhw xmm0, xmm2
            m.SetXmmDwords(0, 0x00030004u, 0xFFFF0100u);       // words 4, 3, 0x0100, -1
            m.SetXmmDwords(1, 0x00050006u, 0x00010001u);       // words 6, 5, 1, 1
            m.SetXmmDwords(2, 0x00050006u, 0x00010001u);
            m.Run(1);
            check(m.XmmDword(0, 0) == 0x000F0018u, "packed: pmullw keeps the low 16 bits");
            check(m.XmmDword(0, 1) == 0xFFFF0100u,
                  "packed: pmullw keeps the low word of 0x0100 * 1");
            m.Run(1);
            check(m.XmmDword(0, 0) == 0x00000000u,
                  "packed: pmulhw keeps the high 16 bits (4*6, 3*5 both < 0x10000)");
            check(m.XmmDword(0, 1) == 0xFFFF0000u,
                  "packed: pmulhw of 0x0100 * 1 is 0 and -1 * 1 is -1");
            check(static_cast<int16_t>(m.XmmDword(0, 1) >> 16) == -1,
                  "packed: pmulhw sign-extends the high word");
        }
        {
            // 66 0F 74 C1: pcmpeqb -> 0xFF per matching byte; 66 0F D7 C1:
            // pmovmskb collects the sign bits into eax.
            Machine m;
            m.Load(Bytes({0x66, 0x0F, 0x74, 0xC1,              // pcmpeqb xmm0, xmm1
                          0x66, 0x0F, 0xD7, 0xC8}));           // pmovmskb ecx, xmm0
            m.SetXmmBytes(0, {0x01, 0x02, 0x03, 0x04});
            m.SetXmmBytes(1, {0x01, 0xFF, 0x03, 0x00});
            m.Run(2);
            check(m.XmmByte(0, 0) == 0xFF && m.XmmByte(0, 1) == 0x00 &&
                      m.XmmByte(0, 2) == 0xFF && m.XmmByte(0, 3) == 0x00,
                  "packed: pcmpeqb sets 0xFF per equal byte");
            // Bytes 4..15 are zero in both operands, so they compare equal as
            // well and contribute 0xFF to the mask.
            check(m.cpu.reg[kEcx] == 0xFFF5u, "packed: pmovmskb collects the sign bits");
        }
        {
            // 66 0F 70 C1 1B: pshufd xmm0, xmm1, 0x1B reverses the four dwords.
            Machine m;
            m.Load(Bytes({0x66, 0x0F, 0x70, 0xC1, 0x1B}));
            m.SetXmmDwords(1, 0x11111111u, 0x22222222u);
            std::memcpy(m.interpreter.Vectors().xmm[1] + 8, "\x33\x33\x33\x33\x44\x44\x44\x44", 8);
            m.Run(1);
            check(m.XmmDword(0, 0) == 0x44444444u && m.XmmDword(0, 1) == 0x33333333u &&
                      m.XmmDword(0, 2) == 0x22222222u && m.XmmDword(0, 3) == 0x11111111u,
                  "packed: pshufd 0x1B reverses the dword lanes");
        }
        {
            // 66 0F 71 F1 04: psllw xmm1, 4 (ModRM /6 puts the target in r/m).
            Machine m;
            m.Load(Bytes({0x66, 0x0F, 0x71, 0xF1, 0x04}));
            m.SetXmmDwords(1, 0x00010002u, 0x8000FFFFu);
            m.Run(1);
            check(m.XmmDword(1, 0) == 0x00100020u, "packed: psllw shifts each word left");
            check(m.XmmDword(1, 1) == 0x0000FFF0u,
                  "packed: psllw drops the bits shifted out of each word");
        }
        {
            // 66 0F D2 C1: psrld xmm0, xmm1 -- the count is the low qword of xmm1.
            Machine m;
            m.Load(Bytes({0x66, 0x0F, 0xD2, 0xC1}));
            m.SetXmmDwords(0, 0x80000000u, 0x0000F000u);
            m.SetXmmDwords(1, 4, 0);
            m.Run(1);
            check(m.XmmDword(0, 0) == 0x08000000u && m.XmmDword(0, 1) == 0x00000F00u,
                  "packed: psrld shifts logically by the count operand");
        }
        {
            // 66 0F E1 C1: psraw xmm0, xmm1 -- arithmetic, sign bits fill in.
            Machine m;
            m.Load(Bytes({0x66, 0x0F, 0xE1, 0xC1}));
            m.SetXmmDwords(0, 0x8000FFFFu, 0x0000);
            m.SetXmmDwords(1, 42, 0);   // any count >= 16 saturates
            m.Run(1);
            check(m.XmmDword(0, 0) == 0xFFFFFFFFu,
                  "packed: psraw with a large count fills with the sign bit");
        }
        {
            // 66 0F 60 C1: punpcklbw interleaves the low bytes.
            Machine m;
            m.Load(Bytes({0x66, 0x0F, 0x60, 0xC1}));
            m.SetXmmBytes(0, {0xAA, 0xBB, 0xCC, 0xDD});
            m.SetXmmBytes(1, {0x11, 0x22, 0x33, 0x44});
            m.Run(1);
            check(m.XmmByte(0, 0) == 0xAA && m.XmmByte(0, 1) == 0x11 &&
                      m.XmmByte(0, 2) == 0xBB && m.XmmByte(0, 3) == 0x22 &&
                      m.XmmByte(0, 6) == 0xDD && m.XmmByte(0, 7) == 0x44 &&
                      m.XmmByte(0, 8) == 0x00, // only the low half is interleaved
                  "packed: punpcklbw interleaves the low bytes");
        }
        {
            // 66 0F 6B C1: packssdw saturates two dword vectors into words.
            Machine m;
            m.Load(Bytes({0x66, 0x0F, 0x6B, 0xC1}));
            m.SetXmmDwords(0, 0x00010000u, 0x80000000u);   // 65536, -2147483648
            m.SetXmmDwords(1, 0xFFFFFFFFu, 0x00000007u);   // -1, 7
            m.Run(1);
            check(m.XmmDword(0, 0) == 0x80007FFFu,
                  "packed: packssdw saturates 65536 to 0x7FFF and -2^31 to 0x8000");
            check(m.XmmDword(0, 1) == 0x00000000u,
                  "packed: packssdw packs the high dwords of the first operand next");
            check(m.XmmDword(0, 2) == 0x0007FFFFu,
                  "packed: packssdw packs the second operand after it (0xFFFF, 0x0007)");
        }
        {
            // 66 0F F5 C1: pmaddwd -- pairs of words multiply and add into dwords.
            Machine m;
            m.Load(Bytes({0x66, 0x0F, 0xF5, 0xC1}));
            m.SetXmmDwords(0, 0x00030002u, 0xFFFFFFFFu);   // words 2,3,-1,-1
            m.SetXmmDwords(1, 0x00050004u, 0x00020002u);   // words 4,5,2,2
            m.Run(1);
            check(m.XmmDword(0, 0) == 23u, "packed: pmaddwd 2*4 + 3*5 = 23");
            check(m.XmmDword(0, 1) == 0xFFFFFFFCu, "packed: pmaddwd -1*2 + -1*2 = -4");
        }
        {
            // 66 0F F6 C1: psadbw sums absolute byte differences per qword.
            Machine m;
            m.Load(Bytes({0x66, 0x0F, 0xF6, 0xC1}));
            m.SetXmmBytes(0, {0x10, 0x08, 0x00});
            m.SetXmmBytes(1, {0x00, 0x00, 0x04});
            m.Run(1);
            check(m.XmmDword(0, 0) == 0x10 + 0x08 + 0x04 && m.XmmDword(0, 1) == 0,
                  "packed: psadbw sums the absolute byte differences");
            check(m.XmmDword(0, 2) == 0, "packed: psadbw zeroes the high lanes");
        }
        {
            // 0F FC C1: paddb mm0, mm1 -- the no-prefix form uses the MMX file.
            Machine m;
            m.Load(Bytes({0x0F, 0xFC, 0xC1,                    // paddb mm0, mm1
                          0x0F, 0x7E, 0xC8}));                 // movd eax, mm1
            m.SetMmBytes(0, {0x01, 0x02});
            m.SetMmBytes(1, {0xFF, 0x01, 0x00, 0x00});
            m.Run(2);
            check(m.MmByte(0, 0) == 0x00 && m.MmByte(0, 1) == 0x03,
                  "packed: paddb on MMX registers");
            check(m.cpu.reg[kEax] == 0x000001FFu, "packed: movd eax, mm1 reads the MMX file");
        }
        {
            // 0F 6F / 0F 7F move whole qwords between MMX registers and memory.
            Machine m;
            m.LoadAt(kScratch, {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88});
            m.Load(Bytes({0x0F, 0x6F, 0x05, 0x00, 0x7F, 0x40, 0x00,  // movq mm0, [0x407F00]
                          0x0F, 0x7F, 0xC1}));                     // movq mm1, mm0
            m.Run(2);
            check(m.MmByte(1, 0) == 0x11 && m.MmByte(1, 7) == 0x88,
                  "packed: movq mm0, [mem] / movq mm1, mm0");
        }
        {
            // 66 0F 6E C0 / 66 0F 7E C8: movd across the GPR/vector boundary.
            Machine m;
            m.Load(Bytes({0x66, 0x0F, 0x6E, 0xC0,              // movd xmm0, eax
                          0x66, 0x0F, 0x7E, 0xC8}));           // movd eax, xmm1
            m.cpu.reg[kEax] = 0xDEADBEEFu;
            m.SetXmmDwords(1, 0x12345678u, 0xFFFFFFFFu);
            m.Run(2);
            check(m.cpu.reg[kEax] == 0x12345678u, "packed: movd copies dwords both ways");
            check(m.XmmByte(0, 0) == 0xEF && m.XmmByte(0, 4) == 0x00,
                  "packed: movd zero-extends the destination register");
        }
        {
            // 66 0F C4 C1 02 / 66 0F C5 C3 01: pinsrw/pextrw move one word.
            Machine m;
            m.Load(Bytes({0x66, 0x0F, 0xC4, 0xC1, 0x02,        // pinsrw xmm0, ecx, 2
                          0x66, 0x0F, 0xC5, 0xD8, 0x02}));     // pextrw ebx, xmm0, 2
            m.cpu.reg[kEcx] = 0x0000ABCDu;
            m.Run(2);
            check(m.XmmByte(0, 4) == 0xCD && m.XmmByte(0, 5) == 0xAB,
                  "packed: pinsrw writes the selected word");
            check(m.cpu.reg[kEbx] == 0x0000ABCDu, "packed: pextrw reads the selected word");
        }
        {
            // 66 0F 29 / 0F E7: movaps and movntdq both store 16 bytes.
            Machine m;
            m.LoadAt(kScratch, std::vector<uint8_t>(32, 0));
            m.Load(Bytes({0x66, 0x0F, 0x29, 0x05, 0x00, 0x7F, 0x40, 0x00,  // movaps [0x407F00], xmm0
                          0x66, 0x0F, 0xE7, 0x0D, 0x10, 0x7F, 0x40, 0x00})); // movntdq [0x407F10], xmm1
            m.SetXmmDwords(0, 0xAABBCCDDu, 0x11223344u);
            m.SetXmmDwords(1, 0x01020304u, 0x05060708u);
            m.Run(2);
            uint32_t first = 0, second = 0;
            m.ReadDword(kScratch, first);
            m.ReadDword(kScratch + 0x10, second);
            check(first == 0xAABBCCDDu, "packed: movaps stores 16 bytes");
            check(second == 0x01020304u, "packed: movntdq stores like a normal store");
        }
        {
            // 0F AE E8: lfence is an ordering hint the interpreter no-ops.
            Machine m;
            m.Load(Bytes({0x0F, 0xAE, 0xE8}));
            const StopReason reason = m.Run(1);
            check(reason == StopReason::kNone && m.cpu.eip == kCodeBase + 3,
                  "packed: lfence executes as a no-op");
        }
        {
            // 66 0F D9 C1: psubusw, and 66 0F DA C1: pminub.
            Machine m;
            m.Load(Bytes({0x66, 0x0F, 0xD9, 0xC1,              // psubusw xmm0, xmm1
                          0x66, 0x0F, 0xDA, 0xC2}));           // pminub xmm0, xmm2
            m.SetXmmDwords(0, 0x00010002u, 0x00050000u);       // words 2, 1, 0, 5
            m.SetXmmDwords(1, 0x00040000u, 0x00010000u);       // words 0, 4, 0, 1
            m.SetXmmDwords(2, 0x000000FFu, 0x00000000u);
            m.Run(1);
            check(m.XmmDword(0, 0) == 0x00000002u,
                  "packed: psubusw clamps 1 - 4 to 0 and keeps 2 - 0");
            m.Run(1);
            check(m.XmmDword(0, 0) == 0x00000002u,
                  "packed: pminub keeps the smaller bytes");
        }
    }

    // -----------------------------------------------------------------
    // x87
    // -----------------------------------------------------------------
    void X87Tests()
    {
        {
            Machine m;
            m.Load(Bytes({0xD9, 0xE8,                          // fld1
                          0xD9, 0xE8,                          // fld1
                          0xDE, 0xC1}));                      // faddp st(1), st
            check(m.Run(3) == StopReason::kNone, "x87: fld1/faddp execute");
            check(m.interpreter.X87().st[m.interpreter.X87().top] == 2.0,
                  "x87: faddp sums the top two slots");
        }
        {
            Machine m;
            m.Load(Bytes({0xD9, 0xE8,                          // fld1
                          0xDD, 0x5D, 0xF8,                    // fstp qword [ebp-8]
                          0xDD, 0x45, 0xF8,                    // fld qword [ebp-8]
                          0xD9, 0xE0}));                       // fchs
            m.Run(4);
            double stored = 0.0;
            check(m.ReadDouble(kStackTop - 8, stored) && stored == 1.0,
                  "x87: fstp qword writes 1.0 and pops");
            check(m.interpreter.X87().st[m.interpreter.X87().top] == -1.0,
                  "x87: fld qword + fchs gives -1.0");
        }
        {
            Machine m;
            m.Load(Bytes({0xDB, 0x45, 0xF0}));                // fild dword [ebp-16]
            const int32_t value = -12345;
            m.memory.Write(kStackTop - 16, &value, 4);
            m.Run(1);
            check(m.interpreter.X87().st[m.interpreter.X87().top] == -12345.0,
                  "x87: fild reads a signed dword");
        }
        {
            Machine m;
            // fld1; fld1; fld1; faddp; faddp -> 3.0
            m.Load(Bytes({0xD9, 0xE8, 0xD9, 0xE8, 0xD9, 0xE8, 0xDE, 0xC1, 0xDE, 0xC1}));
            m.Run(5);
            check(m.interpreter.X87().st[m.interpreter.X87().top] == 3.0,
                  "x87: stacked faddp accumulates 1+1+1");
        }
        {
            Machine m;
            m.Load(Bytes({0xD9, 0xE8,                          // fld1
                          0xD9, 0xE8,                          // fld1  (st0=1, st1=1)
                          0xDB, 0xF1}));                      // fcomi st(0), st(1)
            m.Run(3);
            check(FlagSet(m.cpu, kZf) && !FlagSet(m.cpu, kCf),
                  "x87: fcomi of equal values sets ZF only");
        }
        {
            Machine m;
            m.Load(Bytes({0xD9, 0x7D, 0xF8,                    // fnstcw [ebp-8]
                          0xD9, 0x6D, 0xF8}));                // fldcw [ebp-8]
            check(m.Run(2) == StopReason::kNone, "x87: fnstcw/fldcw execute");
            check(m.interpreter.X87().control == 0x037F, "x87: default control word round trips");
        }
        {
            Machine m;
            m.Load(Bytes({0xD9, 0xE8,                          // fld1
                          0xD9, 0xE8,                          // fld1
                          0xD8, 0xC9}));                      // fmul st(0), st(1)
            m.Run(2);
            check(m.interpreter.X87().st[m.interpreter.X87().top] == 1.0,
                  "x87: register fmul uses st(0) as destination");
        }
    }

    // -----------------------------------------------------------------
    // Slice 3: cpuid/into/iret, the SSE control word, the SSE conversion
    // set, the x87 environment forms, the integer memory arithmetic and the
    // transcendental / constant group.
    // -----------------------------------------------------------------
    double X87Top(const Machine& m) { return m.interpreter.X87().st[m.interpreter.X87().top]; }
    double X87St(const Machine& m, const int index)
    {
        return m.interpreter.X87().st[(m.interpreter.X87().top + index) & 7];
    }
    bool X87C3(const Machine& m) { return (m.interpreter.X87().status & 0x4000u) != 0; }
    bool X87C2(const Machine& m) { return (m.interpreter.X87().status & 0x0400u) != 0; }
    bool X87C1(const Machine& m) { return (m.interpreter.X87().status & 0x0200u) != 0; }
    bool X87C0(const Machine& m) { return (m.interpreter.X87().status & 0x0100u) != 0; }
    void SetDouble(Machine& m, const uint32_t address, const double value)
    {
        m.memory.Write(address, &value, 8);
    }
    double ReadXmmDouble(const Machine& m, const int index, const int lane)
    {
        double value = 0.0;
        std::memcpy(&value, m.interpreter.Vectors().xmm[index] + lane * 8, 8);
        return value;
    }
    float ReadXmmFloat(const Machine& m, const int index, const int lane)
    {
        float value = 0.0f;
        std::memcpy(&value, m.interpreter.Vectors().xmm[index] + lane * 4, 4);
        return value;
    }

    void ControlTests()
    {
        {
            // cpuid leaf 0 reports the vendor string and the highest leaf.
            Machine m;
            m.Load(Bytes({0xB8, 0x00, 0x00, 0x00, 0x00,   // mov eax, 0
                          0x0F, 0xA2}));                  // cpuid
            check(m.Run(2) == StopReason::kNone, "cpuid: executes");
            check(m.cpu.reg[kEax] == 1 && m.cpu.reg[kEbx] == 0x756E6547u &&
                      m.cpu.reg[kEdx] == 0x49656E69u && m.cpu.reg[kEcx] == 0x6C65746Eu,
                  "cpuid: leaf 0 reports GenuineIntel and one basic leaf");
        }
        {
            // cpuid leaf 1 advertises exactly the extensions the core runs.
            Machine m;
            m.Load(Bytes({0xB8, 0x01, 0x00, 0x00, 0x00, 0x0F, 0xA2}));
            m.Run(2);
            const uint32_t edx = m.cpu.reg[kEdx];
            check((edx & (1u << 0)) && (edx & (1u << 4)) && (edx & (1u << 15)) &&
                      (edx & (1u << 23)) && (edx & (1u << 24)) && (edx & (1u << 25)) &&
                      (edx & (1u << 26)),
                  "cpuid: leaf 1 sets fpu/tsc/cmov/mmx/fxsr/sse/sse2");
            check(m.cpu.reg[kEcx] == 0, "cpuid: leaf 1 leaves ecx clear");
        }
        {
            // into is a no-op when OF is clear and a trap when it is set.
            Machine m;
            m.Load(Bytes({0xCE}));                          // into
            check(m.Run(1) == StopReason::kNone, "into: no trap without overflow");
            Machine n;
            n.Load(Bytes({0xCE}));
            n.cpu.eflags |= kOf;
            check(n.Run(1) == StopReason::kHalt, "into: traps when OF is set");
        }
        {
            // iret returns to the eip on the stack and restores eflags.
            Machine m;
            m.LoadAt(kStackTop - 12, Bytes({0x00, 0x20, 0x40, 0x00,    // eip = 0x402000
                                            0x1B, 0x00, 0x00, 0x00,    // cs = 0x1B
                                            0x02, 0x00, 0x00, 0x00})); // eflags
            m.cpu.reg[kEsp] = kStackTop - 12;
            m.Load(Bytes({0xCF}));                          // iret
            check(m.Run(1) == StopReason::kNone, "iret: executes");
            check(m.cpu.eip == 0x402000 && m.cpu.reg[kEsp] == kStackTop,
                  "iret: pops eip/cs/eflags and returns to the frame");
        }
        {
            // ldmxcsr/stmxcsr round trip the SSE control word.
            Machine m;
            const uint32_t mxcsr = 0x1F80u;
            m.memory.Write(kStackTop - 8, &mxcsr, 4);
            m.Load(Bytes({0x0F, 0xAE, 0x55, 0xF8,           // ldmxcsr [ebp-8]
                          0x0F, 0xAE, 0x5D, 0xF0}));        // stmxcsr [ebp-16]
            check(m.Run(2) == StopReason::kNone, "mxcsr: ldmxcsr/stmxcsr execute");
            uint32_t stored = 0;
            check(m.ReadDword(kStackTop - 16, stored) && stored == mxcsr,
                  "mxcsr: the control word round trips");
        }
    }

    void SseConversionTests()
    {
        {
            // cvtdq2ps: four int32 lanes become four floats.
            Machine m;
            const int32_t lanes[4] = {-1, 2, 3, 4};
            std::memcpy(m.interpreter.Vectors().xmm[1], lanes, 16);
            m.Load(Bytes({0x0F, 0x5B, 0xC1}));
            m.Run(1);
            check(ReadXmmFloat(m, 0, 0) == -1.0f && ReadXmmFloat(m, 0, 1) == 2.0f &&
                      ReadXmmFloat(m, 0, 2) == 3.0f && ReadXmmFloat(m, 0, 3) == 4.0f,
                  "cvtdq2ps: converts four dwords");
        }
        {
            // cvtps2dq rounds per MXCSR (nearest-even); cvttps2dq truncates.
            const float lanes[4] = {1.6f, -1.6f, 2.5f, 3.5f};
            Machine m;
            std::memcpy(m.interpreter.Vectors().xmm[1], lanes, 16);
            m.Load(Bytes({0x66, 0x0F, 0x5B, 0xC1}));
            m.Run(1);
            check(m.XmmDword(0, 0) == 2 && static_cast<int32_t>(m.XmmDword(0, 1)) == -2 &&
                      m.XmmDword(0, 2) == 2 && m.XmmDword(0, 3) == 4,
                  "cvtps2dq: rounds to nearest even");

            Machine n;
            std::memcpy(n.interpreter.Vectors().xmm[1], lanes, 16);
            n.Load(Bytes({0xF3, 0x0F, 0x5B, 0xC1}));
            n.Run(1);
            check(n.XmmDword(0, 0) == 1 && static_cast<int32_t>(n.XmmDword(0, 1)) == -1 &&
                      n.XmmDword(0, 2) == 2 && n.XmmDword(0, 3) == 3,
                  "cvttps2dq: truncates toward zero");
        }
        {
            // cvtps2pd widens the low two floats; cvtpd2ps narrows and zeroes.
            Machine m;
            const float lanes[4] = {1.5f, -2.5f, 0.0f, 0.0f};
            std::memcpy(m.interpreter.Vectors().xmm[1], lanes, 16);
            m.Load(Bytes({0x0F, 0x5A, 0xC1}));
            m.Run(1);
            check(ReadXmmDouble(m, 0, 0) == 1.5 && ReadXmmDouble(m, 0, 1) == -2.5,
                  "cvtps2pd: widens the low two floats");

            Machine n;
            SetDouble(n, kScratch, 1.5);
            SetDouble(n, kScratch + 8, -2.5);
            n.memory.Read(kScratch, n.interpreter.Vectors().xmm[1], 16);
            n.Load(Bytes({0x66, 0x0F, 0x5A, 0xC1}));
            n.Run(1);
            check(ReadXmmFloat(n, 0, 0) == 1.5f && ReadXmmFloat(n, 0, 1) == -2.5f &&
                      n.XmmDword(0, 2) == 0 && n.XmmDword(0, 3) == 0,
                  "cvtpd2ps: narrows two doubles and zeroes the upper half");
        }
        {
            // cvtps2pi / cvttps2pi produce MMX results from the low two floats.
            const float lanes[4] = {1.6f, -1.6f, 0.0f, 0.0f};
            Machine m;
            std::memcpy(m.interpreter.Vectors().xmm[1], lanes, 16);
            m.Load(Bytes({0x66, 0x0F, 0x2D, 0xC1}));
            check(m.Run(1) == StopReason::kNone, "cvtps2pi: executes");
            check(m.MmDword(0, 0) == 2 && static_cast<int32_t>(m.MmDword(0, 1)) == -2,
                  "cvtps2pi: rounds the low two floats into mm");

            Machine n;
            std::memcpy(n.interpreter.Vectors().xmm[1], lanes, 16);
            n.Load(Bytes({0x66, 0x0F, 0x2C, 0xC1}));
            n.Run(1);
            check(n.MmDword(0, 0) == 1 && static_cast<int32_t>(n.MmDword(0, 1)) == -1,
                  "cvttps2pi: truncates the low two floats into mm");
        }
    }

    void ThreeDNowTests()
    {
        {
            // femms (0F 0E) is the 3DNow! form of emms: two bytes, no operands.
            Machine m;
            m.Load(Bytes({0x0F, 0x0E, 0x90}));
            check(m.Run(2) == StopReason::kNone, "femms: executes");
            check(m.cpu.eip == kCodeBase + 3, "femms: length is 2 bytes");
        }
        {
            // 0F 0F C1 9E: pfadd mm0, mm1 -- both f32 lanes add.
            Machine m;
            m.Load(Bytes({0x0F, 0x0F, 0xC1, 0x9E, 0x90}));
            m.SetMmFloat(0, 0, 1.5f);
            m.SetMmFloat(0, 1, -3.0f);
            m.SetMmFloat(1, 0, 2.25f);
            m.SetMmFloat(1, 1, 0.5f);
            check(m.Run(2) == StopReason::kNone, "pfadd: executes");
            check(m.cpu.eip == kCodeBase + 5, "pfadd: length is 4 bytes");
            check(m.MmFloat(0, 0) == 3.75f && m.MmFloat(0, 1) == -2.5f,
                  "pfadd: adds both lanes");
        }
        {
            // 9A pfsub, AA pfsubr, B4 pfmul.
            Machine m;
            m.Load(Bytes({0x0F, 0x0F, 0xC1, 0x9A,
                          0x0F, 0x0F, 0xC1, 0xAA,
                          0x0F, 0x0F, 0xC1, 0xB4}));
            m.SetMmFloat(0, 0, 5.0f);
            m.SetMmFloat(0, 1, -2.0f);
            m.SetMmFloat(1, 0, 2.0f);
            m.SetMmFloat(1, 1, 0.5f);
            m.Run(1);
            check(m.MmFloat(0, 0) == 3.0f && m.MmFloat(0, 1) == -2.5f,
                  "pfsub: subtracts the source lanes from the destination lanes");
            m.SetMmFloat(0, 0, 5.0f);
            m.SetMmFloat(0, 1, -2.0f);
            m.Run(1);
            check(m.MmFloat(0, 0) == -3.0f && m.MmFloat(0, 1) == 2.5f,
                  "pfsubr: subtracts the destination lanes from the source lanes");
            m.SetMmFloat(0, 0, 5.0f);
            m.SetMmFloat(0, 1, -2.0f);
            m.Run(1);
            check(m.MmFloat(0, 0) == 10.0f && m.MmFloat(0, 1) == -1.0f,
                  "pfmul: multiplies both lanes");
        }
        {
            // AE pfacc adds horizontally, 8A pfnacc subtracts, 8E pfpnacc mixes.
            Machine m;
            m.Load(Bytes({0x0F, 0x0F, 0xC1, 0xAE,
                          0x0F, 0x0F, 0xC1, 0x8A,
                          0x0F, 0x0F, 0xC1, 0x8E}));
            m.SetMmFloat(0, 0, 1.0f);
            m.SetMmFloat(0, 1, 2.0f);
            m.SetMmFloat(1, 0, 3.0f);
            m.SetMmFloat(1, 1, 4.0f);
            m.Run(1);
            check(m.MmFloat(0, 0) == 3.0f && m.MmFloat(0, 1) == 7.0f,
                  "pfacc: adds the destination pair into lane 0 and the source pair into lane 1");
            m.SetMmFloat(0, 0, 1.0f);
            m.SetMmFloat(0, 1, 2.0f);
            m.Run(1);
            check(m.MmFloat(0, 0) == -1.0f && m.MmFloat(0, 1) == -1.0f,
                  "pfnacc: subtracts both pairs");
            m.SetMmFloat(0, 0, 1.0f);
            m.SetMmFloat(0, 1, 2.0f);
            m.Run(1);
            check(m.MmFloat(0, 0) == -1.0f && m.MmFloat(0, 1) == 7.0f,
                  "pfpnacc: destination pair subtracts, source pair adds");
        }
        {
            // 94 pfmin, A4 pfmax.
            Machine m;
            m.Load(Bytes({0x0F, 0x0F, 0xC1, 0x94,
                          0x0F, 0x0F, 0xC1, 0xA4}));
            m.SetMmFloat(0, 0, 1.0f);
            m.SetMmFloat(0, 1, 9.0f);
            m.SetMmFloat(1, 0, 2.0f);
            m.SetMmFloat(1, 1, 0.5f);
            m.Run(1);
            check(m.MmFloat(0, 0) == 1.0f && m.MmFloat(0, 1) == 0.5f,
                  "pfmin: keeps the smaller lane");
            m.SetMmFloat(0, 0, 1.0f);
            m.SetMmFloat(0, 1, 9.0f);
            m.Run(1);
            check(m.MmFloat(0, 0) == 2.0f && m.MmFloat(0, 1) == 9.0f,
                  "pfmax: keeps the larger lane");
        }
        {
            // 90 pfcmpge, A0 pfcmpgt, B0 pfcmpeq produce all-ones masks.
            Machine m;
            m.Load(Bytes({0x0F, 0x0F, 0xC1, 0x90,
                          0x0F, 0x0F, 0xC1, 0xA0,
                          0x0F, 0x0F, 0xC1, 0xB0}));
            m.SetMmFloat(0, 0, 2.0f);
            m.SetMmFloat(0, 1, 2.0f);
            m.SetMmFloat(1, 0, 2.0f);
            m.SetMmFloat(1, 1, 3.0f);
            m.Run(1);
            check(m.MmDword(0, 0) == 0xFFFFFFFFu && m.MmDword(0, 1) == 0,
                  "pfcmpge: sets 0xFFFFFFFF for >= only");
            m.SetMmFloat(0, 0, 2.0f);
            m.SetMmFloat(0, 1, 2.0f);
            m.Run(1);
            check(m.MmDword(0, 0) == 0 && m.MmDword(0, 1) == 0,
                  "pfcmpgt: equal lanes do not match");
            m.SetMmFloat(0, 0, 2.0f);
            m.SetMmFloat(0, 1, 2.0f);
            m.Run(1);
            check(m.MmDword(0, 0) == 0xFFFFFFFFu && m.MmDword(0, 1) == 0,
                  "pfcmpeq: sets 0xFFFFFFFF for equal lanes only");
        }
        {
            // 96 pfrcp: the low lane is inverted and duplicated.
            Machine m;
            m.Load(Bytes({0x0F, 0x0F, 0xC1, 0x96}));
            m.SetMmFloat(1, 0, 4.0f);
            m.SetMmFloat(1, 1, 99.0f); // must be ignored
            check(m.Run(1) == StopReason::kNone, "pfrcp: executes");
            check(m.MmFloat(0, 0) == 0.25f && m.MmFloat(0, 1) == 0.25f,
                  "pfrcp: duplicates the low-lane reciprocal");
            // AMD 21928 table 14: a zero exponent yields the largest normal
            // with the source sign.
            Machine z;
            z.Load(Bytes({0x0F, 0x0F, 0xC1, 0x96}));
            z.SetMmDword(1, 0, 0x00000000u);
            z.Run(1);
            check(z.MmDword(0, 0) == 0x7F7FFFFFu, "pfrcp: zero maps to the largest normal");
            Machine n;
            n.Load(Bytes({0x0F, 0x0F, 0xC1, 0x96}));
            n.SetMmDword(1, 0, 0x80000000u);
            n.Run(1);
            check(n.MmDword(0, 0) == 0xFF7FFFFFu,
                  "pfrcp: negative zero keeps the sign on the largest normal");
        }
        {
            // 97 pfrsqrt: |x| square rooted, result inverted, sign preserved.
            Machine m;
            m.Load(Bytes({0x0F, 0x0F, 0xC1, 0x97}));
            m.SetMmFloat(1, 0, 4.0f);
            check(m.Run(1) == StopReason::kNone, "pfrsqrt: executes");
            check(m.MmFloat(0, 0) == 0.5f && m.MmFloat(0, 1) == 0.5f,
                  "pfrsqrt: 1/sqrt(4) duplicated in both lanes");
            Machine n;
            n.Load(Bytes({0x0F, 0x0F, 0xC1, 0x97}));
            n.SetMmFloat(1, 0, -9.0f);
            n.Run(1);
            check(n.MmFloat(0, 0) == -1.0f / 3.0f,
                  "pfrsqrt: a negative source keeps its sign (magnitude rooted)");
            Machine z;
            z.Load(Bytes({0x0F, 0x0F, 0xC1, 0x97}));
            z.SetMmDword(1, 0, 0);
            z.Run(1);
            check(z.MmDword(0, 0) == 0x7F7FFFFFu, "pfrsqrt: zero maps to the largest normal");
        }
        {
            // A6 pfrcpit1 and B6 pfrcpit2 pass the approximation through,
            // A7 pfrsqit1 leaves the destination untouched: Pfrcp/Pfrsqrt
            // already return the full-precision result.
            Machine m;
            m.Load(Bytes({0x0F, 0x0F, 0xC1, 0xA6,
                          0x0F, 0x0F, 0xC1, 0xB6}));
            m.SetMmFloat(0, 0, 7.0f);
            m.SetMmFloat(0, 1, 7.0f);
            m.SetMmFloat(1, 0, 0.5f);
            m.SetMmFloat(1, 1, 0.5f);
            m.Run(1);
            check(m.MmFloat(0, 0) == 0.5f && m.MmFloat(0, 1) == 0.5f,
                  "pfrcpit1: passes the second operand through");
            m.SetMmFloat(0, 0, 7.0f);
            m.SetMmFloat(0, 1, 7.0f);
            m.Run(1);
            check(m.MmFloat(0, 0) == 0.5f && m.MmFloat(0, 1) == 0.5f,
                  "pfrcpit2: passes the second operand through");

            Machine n;
            n.Load(Bytes({0x0F, 0x0F, 0xC1, 0xA7}));
            n.SetMmFloat(0, 0, 3.0f);
            n.SetMmFloat(0, 1, 3.0f);
            n.SetMmFloat(1, 0, 8.0f);
            n.SetMmFloat(1, 1, 8.0f);
            n.Run(1);
            check(n.MmFloat(0, 0) == 3.0f && n.MmFloat(0, 1) == 3.0f,
                  "pfrsqit1: leaves the destination unchanged");
        }
        {
            // The AMD 21928 division sequence (PFRCP, PFRCPIT1, PFRCPIT2,
            // PFMUL) must still produce a/b: 10 / 4 = 2.5. As in the manual the
            // destination of the two iteration steps holds the denominator and
            // the source holds the reciprocal estimate.
            Machine m;
            m.Load(Bytes({0x0F, 0x0F, 0xC8, 0x96,              // pfrcp    mm1, mm0  (1/b)
                          0x0F, 0x0F, 0xC1, 0xA6,              // pfrcpit1 mm0, mm1
                          0x0F, 0x0F, 0xC1, 0xB6,              // pfrcpit2 mm0, mm1
                          0x0F, 0x0F, 0xC2, 0xB4}));           // pfmul    mm0, mm2  (a)
            m.SetMmFloat(0, 0, 4.0f);
            m.SetMmFloat(0, 1, 4.0f);
            m.SetMmFloat(2, 0, 10.0f);
            m.SetMmFloat(2, 1, 10.0f);
            m.Run(4);
            check(m.MmFloat(0, 0) == 2.5f && m.MmFloat(0, 1) == 2.5f,
                  "3dnow division sequence: the documented steps still yield a/b");
        }
        {
            // 0C pi2fw sign-extends words, 0D pi2fd converts dwords.
            Machine m;
            m.Load(Bytes({0x0F, 0x0F, 0xC1, 0x0C,
                          0x0F, 0x0F, 0xC1, 0x0D}));
            m.SetMmWords(1, {0xFFFF, 0x0002, 0, 0});
            m.Run(1);
            check(m.MmFloat(0, 0) == -1.0f && m.MmFloat(0, 1) == 2.0f,
                  "pi2fw: converts the two signed words");
            m.SetMmDword(1, 0, 0xFFFFFFFFu);                 // -1
            m.SetMmDword(1, 1, 5);
            m.Run(1);
            check(m.MmFloat(0, 0) == -1.0f && m.MmFloat(0, 1) == 5.0f,
                  "pi2fd: converts the two signed dwords");
        }
        {
            // 1C pf2iw saturates to a signed word and sign-extends, 1D pf2id
            // saturates to a signed dword; both truncate.
            Machine m;
            m.Load(Bytes({0x0F, 0x0F, 0xC1, 0x1C,
                          0x0F, 0x0F, 0xC1, 0x1D}));
            m.SetMmFloat(1, 0, -40000.0f);
            m.SetMmFloat(1, 1, 3.9f);
            m.Run(1);
            check(static_cast<int32_t>(m.MmDword(0, 0)) == -32768,
                  "pf2iw: saturates -40000 to the minimum word");
            check(static_cast<int32_t>(m.MmDword(0, 1)) == 3,
                  "pf2iw: truncates 3.9 to 3");
            Machine big;
            big.Load(Bytes({0x0F, 0x0F, 0xC1, 0x1C}));
            big.SetMmFloat(1, 0, 40000.0f);
            big.Run(1);
            check(static_cast<int32_t>(big.MmDword(0, 0)) == 32767,
                  "pf2iw: saturates 40000 to the maximum word");
            m.SetMmFloat(1, 0, -5.9f);
            m.SetMmFloat(1, 1, 2.9f);
            m.Run(1);
            check(static_cast<int32_t>(m.MmDword(0, 0)) == -5 &&
                      static_cast<int32_t>(m.MmDword(0, 1)) == 2,
                  "pf2id: truncates toward zero");
        }
        {
            // B7 pmulhrw: (a*b + 0x8000) >> 16 per signed word.
            Machine m;
            m.Load(Bytes({0x0F, 0x0F, 0xC1, 0xB7}));
            m.SetMmWords(0, {0x0100, 0x0001, 0x0000, 0x0000});
            m.SetMmWords(1, {0x0100, 0x8000, 0x0000, 0x0000});
            m.Run(1);
            check(m.MmWord(0, 0) == 1, "pmulhrw: 0x0100 * 0x0100 rounds to 1");
            check(m.MmWord(0, 1) == 0, "pmulhrw: 1 * -32768 rounds to 0");
        }
        {
            // BF pavgusb rounds the unsigned byte average up.
            Machine m;
            m.Load(Bytes({0x0F, 0x0F, 0xC1, 0xBF}));
            m.SetMmBytes(0, {0xFF, 0x01, 0x10, 0x00});
            m.SetMmBytes(1, {0x01, 0x01, 0x10, 0x01});
            m.Run(1);
            check(m.MmByte(0, 0) == 0x80, "pavgusb: (0xFF + 0x01 + 1) / 2 rounds to 0x80");
            check(m.MmByte(0, 1) == 0x01, "pavgusb: (1 + 1 + 1) / 2 rounds down to 1");
            check(m.MmByte(0, 2) == 0x10, "pavgusb: equal bytes average to themselves");
            check(m.MmByte(0, 3) == 0x01, "pavgusb: (0 + 1 + 1) / 2 is 1");
        }
        {
            // BB pswapd swaps the two dwords.
            Machine m;
            m.Load(Bytes({0x0F, 0x0F, 0xC1, 0xBB}));
            m.SetMmDword(1, 0, 0x11223344u);
            m.SetMmDword(1, 1, 0x55667788u);
            m.Run(1);
            check(m.MmDword(0, 0) == 0x55667788u && m.MmDword(0, 1) == 0x11223344u,
                  "pswapd: swaps the dword lanes");
        }
        {
            // Memory operands: 0F 0F 06 9E is pfadd mm0, [esi].
            Machine m;
            const float lanes[2] = {0.25f, 0.5f};
            m.memory.Write(0x402000, lanes, 8);
            m.Load(Bytes({0x0F, 0x0F, 0x06, 0x9E, 0x90}));
            m.cpu.reg[kEsi] = 0x402000;
            m.SetMmFloat(0, 0, 1.0f);
            m.SetMmFloat(0, 1, 1.0f);
            check(m.Run(2) == StopReason::kNone, "pfadd: memory operand executes");
            check(m.MmFloat(0, 0) == 1.25f && m.MmFloat(0, 1) == 1.5f,
                  "pfadd: reads the qword memory operand");
            check(m.cpu.eip == kCodeBase + 5, "pfadd: memory form length is 4 bytes");

            // 0F 0F 45 08 9E is pfadd mm0, [ebp+8]: the selector follows the
            // displacement.
            Machine n;
            n.memory.Write(0x402010, lanes, 8);
            n.Load(Bytes({0x0F, 0x0F, 0x45, 0x08, 0x9E, 0x90}));
            n.cpu.reg[kEbp] = 0x402008;
            check(n.Run(1) == StopReason::kNone,
                  "pfadd: displacement form executes");
            check(n.MmFloat(0, 0) == 0.25f && n.MmFloat(0, 1) == 0.5f,
                  "pfadd: the selector byte follows the ModRM displacement");
            check(n.cpu.eip == kCodeBase + 5, "pfadd: displacement form length is 5 bytes");
        }
        {
            // An unknown selector is not a 3DNow! instruction, but it still
            // consumes ModRM + selector so the byte stream stays in sync.
            const std::vector<uint8_t> bytes = Bytes({0x0F, 0x0F, 0xC1, 0x42, 0x90});
            Instruction instruction;
            check(DecodeOne(bytes.data(), bytes.size(), kCodeBase, instruction) == 4 &&
                      instruction.mnemonic == Mnemonic::kInvalid,
                  "3dnow: an undefined selector is invalid but keeps the 4-byte length");
        }
    }

    void X87SliceThreeTests()
    {
        {
            // fadd st(i), st(0) (DC form) accumulates into st(i), not st(0).
            Machine m;
            m.Load(Bytes({0xD9, 0xE8,                          // fld1
                          0xDD, 0x45, 0xF8,                    // fld qword [ebp-8]
                          0xDC, 0xC1}));                      // fadd st(1), st(0)
            SetDouble(m, kStackTop - 8, 2.0);
            m.Run(3);
            check(X87Top(m) == 2.0, "x87: DC fadd leaves st(0) untouched");
            check(X87St(m, 1) == 3.0, "x87: DC fadd accumulates into st(1)");
        }
        {
            // fsubr st(i), st(0) computes st(0) - st(i).
            Machine m;
            m.Load(Bytes({0xD9, 0xE8,                          // fld1
                          0xDD, 0x45, 0xF8,                    // fld qword [ebp-8]
                          0xDC, 0xE9}));                      // fsubr st(1), st(0)
            SetDouble(m, kStackTop - 8, 5.0);
            m.Run(3);
            check(X87St(m, 1) == 4.0, "x87: fsubr st(1), st(0) computes st(0) - st(1)");
        }
        {
            // fiadd / fisubr m32int.
            Machine m;
            m.Load(Bytes({0xD9, 0xE8,                          // fld1
                          0xDA, 0x45, 0xF0}));                // fiadd dword [ebp-16]
            const int32_t value = 7;
            m.memory.Write(kStackTop - 16, &value, 4);
            m.Run(2);
            check(X87Top(m) == 8.0, "x87: fiadd adds a signed dword");

            Machine n;
            n.Load(Bytes({0xD9, 0xE8,                          // fld1
                          0xDA, 0x6D, 0xF0}));                // fisubr dword [ebp-16]
            const int32_t operand = 9;
            n.memory.Write(kStackTop - 16, &operand, 4);
            n.Run(2);
            check(X87Top(n) == 8.0, "x87: fisubr computes m32 - st(0)");
        }
        {
            // fcompp compares st(0) with st(1) and drops both.
            Machine m;
            m.Load(Bytes({0xD9, 0xE8, 0xD9, 0xE8, 0xDE, 0xD9}));  // fld1, fld1, fcompp
            check(m.Run(3) == StopReason::kNone, "x87: fcompp executes");
            check(X87C3(m), "x87: fcompp of equal values sets C3");
            // top starts at 0; two pushes move it to 6 and two pops back to 0.
            check(m.interpreter.X87().top == 0, "x87: fcompp pops two slots");
        }
        {
            // ftst against zero, then against a negative value.
            Machine m;
            m.Load(Bytes({0xD9, 0xEE, 0xD9, 0xE4}));           // fldz, ftst
            m.Run(2);
            check(X87C3(m) && !X87C0(m), "x87: ftst of zero sets C3");

            Machine n;
            n.Load(Bytes({0xD9, 0xE8, 0xD9, 0xE0, 0xD9, 0xE4})); // fld1, fchs, ftst
            n.Run(3);
            check(!X87C3(n) && X87C0(n), "x87: ftst of -1 sets C0");
        }
        {
            // fxam class bits, matching this host's x87.
            Machine m;
            m.Load(Bytes({0xD9, 0xEE, 0xD9, 0xE5}));           // fldz, fxam
            m.Run(2);
            check(X87C3(m) && !X87C2(m) && !X87C1(m) && !X87C0(m),
                  "x87: fxam of +0 sets C3 only");

            Machine n;
            n.Load(Bytes({0xD9, 0xE8, 0xD9, 0xE5}));           // fld1, fxam
            n.Run(2);
            check(!X87C3(n) && X87C2(n) && !X87C1(n) && !X87C0(n),
                  "x87: fxam of a positive normal sets C2 only");
        }
        {
            // fnstenv writes the environment; fninit resets it; fldenv
            // restores the saved control word.
            Machine m;
            const uint16_t control = 0x077Fu;
            m.memory.Write(kStackTop - 8, &control, 2);
            m.Load(Bytes({0xD9, 0x6D, 0xF8,                    // fldcw [ebp-8]
                          0xD9, 0x75, 0xE0,                    // fnstenv [ebp-32]
                          0xDB, 0xE3,                          // fninit
                          0xD9, 0x65, 0xE0}));                 // fldenv [ebp-32]
            m.Run(2);
            check(m.interpreter.X87().control == 0x077F, "x87: fldcw sets the control word");
            uint16_t saved = 0;
            check(m.memory.Read(kStackTop - 32, &saved, 2) && saved == 0x077F,
                  "x87: fnstenv writes the control word at offset 0");
            m.Run(1);
            check(m.interpreter.X87().control == 0x037F, "x87: fninit restores the default word");
            m.Run(1);
            check(m.interpreter.X87().control == 0x077F,
                  "x87: fldenv restores the saved control word");
        }
        {
            // fnsave re-initialises the unit; frstor restores the whole stack.
            Machine m;
            const uint16_t control = 0x077Fu;
            m.memory.Write(kStackTop - 8, &control, 2);
            SetDouble(m, kStackTop - 16, 2.5);
            m.Load(Bytes({0xD9, 0x6D, 0xF8,                    // fldcw [ebp-8]
                          0xD9, 0xE8,                          // fld1
                          0xDD, 0x45, 0xF0,                    // fld qword [ebp-16]
                          0xDD, 0x75, 0x80,                    // fnsave [ebp-128]
                          0xDD, 0x65, 0x80}));                 // frstor [ebp-128]
            m.Run(4);
            check(m.interpreter.X87().top == 0 && m.interpreter.X87().control == 0x037F,
                  "x87: fnsave re-initialises the unit");
            m.Run(1);
            check(X87Top(m) == 2.5 && X87St(m, 1) == 1.0 &&
                      m.interpreter.X87().control == 0x077F,
                  "x87: frstor restores the stack and the control word");
        }
        {
            // fcmovb moves st(1) into st(0) only when CF is set.
            Machine m;
            m.Load(Bytes({0xD9, 0xE8,                          // fld1
                          0xDD, 0x45, 0xF8,                    // fld qword [ebp-8]
                          0xDA, 0xC1}));                      // fcmovb st(0), st(1)
            SetDouble(m, kStackTop - 8, 2.0);
            m.cpu.eflags |= kCf;
            m.Run(3);
            check(X87Top(m) == 1.0, "x87: fcmovb copies st(1) when CF is set");

            Machine n;
            n.Load(Bytes({0xD9, 0xE8, 0xDD, 0x45, 0xF8, 0xDA, 0xC1}));
            SetDouble(n, kStackTop - 8, 2.0);
            n.Run(3);
            check(X87Top(n) == 2.0, "x87: fcmovb leaves st(0) alone when CF is clear");
        }
        {
            // fxtract splits 12.0 into significand 1.5 and exponent 3.
            Machine m;
            m.Load(Bytes({0xDD, 0x45, 0xF8,                    // fld qword [ebp-8]
                          0xD9, 0xF4}));                      // fxtract
            SetDouble(m, kStackTop - 8, 12.0);
            m.Run(2);
            check(X87Top(m) == 1.5 && X87St(m, 1) == 3.0,
                  "x87: fxtract gives st(0)=1.5 and st(1)=3");
        }
        {
            // fprem1 (IEEE remainder), matching the host x87.
            Machine m;
            m.Load(Bytes({0xDD, 0x45, 0xF8,                    // fld qword [ebp-8]  (3.0)
                          0xDD, 0x45, 0xF0,                    // fld qword [ebp-16] (10.0)
                          0xD9, 0xF5}));                      // fprem1
            SetDouble(m, kStackTop - 8, 3.0);
            SetDouble(m, kStackTop - 16, 10.0);
            m.Run(3);
            check(X87Top(m) == 1.0 && !X87C2(m),
                  "x87: fprem1(10, 3) leaves 1.0 with C2 clear");
        }
        {
            // frndint rounds per the control word; fscale multiplies by 2^n.
            Machine m;
            m.Load(Bytes({0xDD, 0x45, 0xF8,                    // fld qword [ebp-8] (2.5)
                          0xD9, 0xFC}));                      // frndint
            SetDouble(m, kStackTop - 8, 2.5);
            m.Run(2);
            check(X87Top(m) == 2.0, "x87: frndint rounds 2.5 to 2 (nearest even)");

            Machine n;
            SetDouble(n, kStackTop - 8, 4.0);
            SetDouble(n, kStackTop - 16, 3.0);
            n.Load(Bytes({0xDD, 0x45, 0xF8,                    // fld qword [ebp-8]  (st(1) = 4)
                          0xDD, 0x45, 0xF0,                    // fld qword [ebp-16] (st(0) = 3)
                          0xD9, 0xFD}));                      // fscale
            n.Run(3);
            check(X87Top(n) == 48.0, "x87: fscale computes 3 * 2^4");
        }
        {
            // The transcendental constants and fyl2xp1.
            Machine m;
            m.Load(Bytes({0xD9, 0xE9}));                       // fldl2t
            m.Run(1);
            check(std::fabs(X87Top(m) - 3.32192809488736234787) < 1e-12,
                  "x87: fldl2t loads log2(10)");
            Machine n;
            n.Load(Bytes({0xD9, 0xED}));                       // fldln2
            n.Run(1);
            check(std::fabs(X87Top(n) - 0.69314718055994530942) < 1e-12,
                  "x87: fldln2 loads ln(2)");

            Machine p;
            SetDouble(p, kStackTop - 8, 1.0);
            SetDouble(p, kStackTop - 16, 3.0);
            p.Load(Bytes({0xDD, 0x45, 0xF8,                    // fld qword [ebp-8]  (st(1) = 1)
                          0xDD, 0x45, 0xF0,                    // fld qword [ebp-16] (st(0) = 3)
                          0xD9, 0xF9}));                      // fyl2xp1
            p.Run(3);
            // top starts at 0; two pushes move it to 6 and one pop leaves 7.
            check(X87Top(p) == 2.0 && p.interpreter.X87().top == 7,
                  "x87: fyl2xp1 computes st(1)*log2(st(0)+1) and pops");
        }
        {
            // fbld / fbstp round trip a packed BCD value.
            Machine m;
            const uint8_t packed[10] = {0x56, 0x34, 0x12, 0, 0, 0, 0, 0, 0, 0x00};
            m.memory.Write(kStackTop - 32, packed, 10);
            m.Load(Bytes({0xDF, 0x65, 0xE0}));                 // fbld [ebp-32]
            m.Run(1);
            check(X87Top(m) == 123456.0, "x87: fbld loads 123456 from packed BCD");

            m.LoadAt(kCodeBase, Bytes({0xDF, 0x75, 0xE0}));    // fbstp [ebp-32]
            m.cpu.eip = kCodeBase;
            m.Run(1);
            uint8_t out[10] = {};
            check(m.memory.Read(kStackTop - 32, out, 10) && out[0] == 0x56 &&
                      out[1] == 0x34 && out[2] == 0x12 && out[9] == 0x00,
                  "x87: fbstp writes packed BCD and pops");
            check(m.interpreter.X87().top == 0, "x87: fbstp pops one slot");
        }
        {
            // fisttp truncates instead of rounding, then pops.
            Machine m;
            m.Load(Bytes({0xDD, 0x45, 0xF8,                    // fld qword [ebp-8]
                          0xDB, 0x4D, 0xF0}));                // fisttp dword [ebp-16]
            SetDouble(m, kStackTop - 8, 2.7);
            m.Run(2);
            int32_t stored = 0;
            check(m.memory.Read(kStackTop - 16, &stored, 4) && stored == 2,
                  "x87: fisttp truncates 2.7 to 2");
            check(m.interpreter.X87().top == 0, "x87: fisttp pops");
        }
        {
            // fnclex clears the exception flags but keeps the condition bits.
            Machine m;
            m.Load(Bytes({0xD9, 0xEE, 0xD9, 0xE4,              // fldz, ftst
                          0xDB, 0xE2}));                      // fnclex
            m.interpreter.X87().status = static_cast<uint16_t>(m.interpreter.X87().status | 0x0005);
            m.Run(3);
            check((m.interpreter.X87().status & 0x00FF) == 0,
                  "x87: fnclex clears the exception bits");
            check(X87C3(m), "x87: fnclex leaves the condition bits alone");
        }
    }
}

    // -----------------------------------------------------------------
    // String primitives, absolute-address moves and stack-image forms
    // -----------------------------------------------------------------
    void StringAndMiscTests()
    {
        {
            // mov eax, moffs32 (A1) and mov moffs32, eax (A3)
            Machine m;
            m.Load(Bytes({0xA1, 0x00, 0x30, 0x40, 0x00,      // mov eax, [0x403000]
                          0xA3, 0x04, 0x30, 0x40, 0x00}));   // mov [0x403004], eax
            const uint32_t value = 0xDEADBEEF;
            m.memory.Write(0x403000, &value, 4);
            check(m.Run(2) == StopReason::kNone, "moffs: A1/A3 execute");
            check(m.cpu.reg[kEax] == 0xDEADBEEF, "moffs: A1 loads eax from an absolute address");
            uint32_t stored = 0;
            check(m.ReadDword(0x403004, stored) && stored == 0xDEADBEEF,
                  "moffs: A3 stores eax to an absolute address");
        }
        {
            // mov al, moffs8 (A0) / mov moffs8, al (A2) keep the rest of eax
            Machine m;
            m.Load(Bytes({0xA0, 0x00, 0x30, 0x40, 0x00,      // mov al, [0x403000]
                          0xA2, 0x01, 0x30, 0x40, 0x00}));   // mov [0x403001], al
            const uint8_t byte = 0x5A;
            m.memory.Write(0x403000, &byte, 1);
            check(m.Run(2) == StopReason::kNone, "moffs: A0/A2 execute");
            check(m.cpu.reg[kEax] == 0x5A, "moffs: A0 loads al only");
            uint8_t copied = 0;
            m.memory.Read(0x403001, &copied, 1);
            check(copied == 0x5A, "moffs: A2 stores al only");
        }
        {
            // rep movsd copies ECX dwords upwards and advances both pointers.
            Machine m;
            m.Load(Bytes({0xF3, 0xA5}));                      // rep movsd
            const uint32_t words[2] = {0x11111111, 0x22222222};
            m.memory.Write(0x403000, words, 8);
            m.cpu.reg[kEsi] = 0x403000;
            m.cpu.reg[kEdi] = 0x403100;
            m.cpu.reg[kEcx] = 2;
            check(m.Run(1) == StopReason::kNone, "string: rep movsd executes");
            uint32_t first = 0, second = 0;
            m.ReadDword(0x403100, first);
            m.ReadDword(0x403104, second);
            check(first == 0x11111111 && second == 0x22222222,
                  "string: rep movsd copies both dwords");
            check(m.cpu.reg[kEcx] == 0 && m.cpu.reg[kEsi] == 0x403008 &&
                      m.cpu.reg[kEdi] == 0x403108,
                  "string: rep movsd leaves ecx = 0 and advances esi/edi by 2*4");
        }
        {
            // A rep prefix with ECX = 0 must not touch memory.
            Machine m;
            m.Load(Bytes({0xF3, 0xA4}));                      // rep movsb
            m.cpu.reg[kEsi] = 0x403000;
            m.cpu.reg[kEdi] = 0x403100;
            m.cpu.reg[kEcx] = 0;
            const uint8_t marker = 0x77;
            m.memory.Write(0x403100, &marker, 1);
            check(m.Run(1) == StopReason::kNone, "string: rep movsb with ecx = 0 executes");
            uint8_t leaked = 0;
            m.memory.Read(0x403100, &leaked, 1);
            check(leaked == 0x77, "string: rep with ecx = 0 is a no-op");
        }
        {
            // The direction flag makes the string primitives walk backwards.
            Machine m;
            m.Load(Bytes({0xFD, 0xA4}));                      // std; movsb
            const uint8_t bytes[2] = {0xAA, 0xBB};
            m.memory.Write(0x403000, bytes, 2);
            m.cpu.reg[kEsi] = 0x403001;
            m.cpu.reg[kEdi] = 0x403101;
            check(m.Run(2) == StopReason::kNone, "string: std; movsb executes");
            check(m.cpu.reg[kEsi] == 0x403000 && m.cpu.reg[kEdi] == 0x403100,
                  "string: DF makes movsb decrement esi/edi");
            uint8_t copied = 0;
            m.memory.Read(0x403101, &copied, 1);
            check(copied == 0xBB, "string: movsb with DF copies the byte at esi");
        }
        {
            // rep stosd fills the destination with eax.
            Machine m;
            m.Load(Bytes({0xF3, 0xAB}));                      // rep stosd
            m.cpu.reg[kEax] = 0xAABBCCDD;
            m.cpu.reg[kEdi] = 0x403200;
            m.cpu.reg[kEcx] = 3;
            check(m.Run(1) == StopReason::kNone, "string: rep stosd executes");
            uint32_t first = 0, last = 0;
            m.ReadDword(0x403200, first);
            m.ReadDword(0x403208, last);
            check(first == 0xAABBCCDD && last == 0xAABBCCDD,
                  "string: rep stosd writes ecx dwords");
            check(m.cpu.reg[kEdi] == 0x40320C && m.cpu.reg[kEcx] == 0,
                  "string: rep stosd advances edi and clears ecx");
        }
        {
            // repne scasb scans for a byte and stops just past it.
            Machine m;
            m.Load(Bytes({0xF2, 0xAE}));                      // repne scasb
            const uint8_t buffer[5] = {1, 2, 3, 4, 5};
            m.memory.Write(0x403300, buffer, 5);
            m.cpu.reg[kEdi] = 0x403300;
            m.cpu.reg[kEcx] = 5;
            m.cpu.reg[kEax] = 3;
            check(m.Run(1) == StopReason::kNone, "string: repne scasb executes");
            check(FlagSet(m.cpu, kZf), "string: repne scasb sets ZF on a match");
            check(m.cpu.reg[kEdi] == 0x403303, "string: repne scasb stops past the match");
            check(m.cpu.reg[kEcx] == 2, "string: repne scasb leaves the remaining count");
        }
        {
            // repne scasb runs to the end (exhausting ecx) when nothing matches.
            Machine m;
            m.Load(Bytes({0xF2, 0xAE}));                      // repne scasb
            const uint8_t buffer[3] = {7, 7, 7};
            m.memory.Write(0x403300, buffer, 3);
            m.cpu.reg[kEdi] = 0x403300;
            m.cpu.reg[kEcx] = 3;
            m.cpu.reg[kEax] = 9;
            m.Run(1);
            check(!FlagSet(m.cpu, kZf) && m.cpu.reg[kEcx] == 0 &&
                      m.cpu.reg[kEdi] == 0x403303,
                  "string: repne scasb exhausts ecx when nothing matches");
        }
        {
            // rep (F3) scasb stops at the first byte that differs.
            Machine m;
            m.Load(Bytes({0xF3, 0xAE}));                      // rep scasb
            const uint8_t buffer[3] = {7, 9, 7};
            m.memory.Write(0x403300, buffer, 3);
            m.cpu.reg[kEdi] = 0x403300;
            m.cpu.reg[kEcx] = 3;
            m.cpu.reg[kEax] = 7;
            m.Run(1);
            check(!FlagSet(m.cpu, kZf) && m.cpu.reg[kEcx] == 1 &&
                      m.cpu.reg[kEdi] == 0x403302,
                  "string: rep scasb stops at the first difference");
        }
        {
            // cmpsb compares DS:ESI with ES:EDI.
            Machine m;
            m.Load(Bytes({0xA6}));
            const uint8_t lhs = 0x10, rhs = 0x10;
            m.memory.Write(0x403000, &lhs, 1);
            m.memory.Write(0x403100, &rhs, 1);
            m.cpu.reg[kEsi] = 0x403000;
            m.cpu.reg[kEdi] = 0x403100;
            check(m.Run(1) == StopReason::kNone, "string: cmpsb executes");
            check(FlagSet(m.cpu, kZf) && m.cpu.reg[kEsi] == 0x403001 &&
                      m.cpu.reg[kEdi] == 0x403101,
                  "string: cmpsb of equal bytes sets ZF and advances both pointers");

            Machine n;
            n.Load(Bytes({0xA6}));
            const uint8_t bigger = 0x20;
            n.memory.Write(0x403000, &bigger, 1);
            n.memory.Write(0x403100, &lhs, 1);
            n.cpu.reg[kEsi] = 0x403000;
            n.cpu.reg[kEdi] = 0x403100;
            n.Run(1);
            check(!FlagSet(n.cpu, kZf) && !FlagSet(n.cpu, kCf),
                  "string: cmpsb of larger source clears ZF and CF");
        }
        {
            // pusha/popa round trip every GPR, including the saved ESP slot.
            Machine m;
            m.Load(Bytes({0x60,                           // pusha
                          0x61}));                        // popa
            const uint32_t values[8] = {0x1000, 0xC001, 0xD002, 0xB003,
                                        0, 0xB004, 0x5005, 0xD006};
            for (int i = 0; i < 8; ++i)
                if (i != kEsp)
                    m.cpu.reg[i] = values[i];
            const uint32_t esp = m.cpu.reg[kEsp];
            check(m.Run(1) == StopReason::kNone, "stack image: pusha executes");
            // Clobber everything the stack image saved, then unwind it.
            for (int i = 0; i < 8; ++i)
                if (i != kEsp)
                    m.cpu.reg[i] = 0xFFFFFFFF;
            check(m.Run(1) == StopReason::kNone, "stack image: popa executes");
            bool restored = true;
            for (int i = 0; i < 8; ++i)
                if (i != kEsp && m.cpu.reg[i] != values[i])
                    restored = false;
            check(restored, "stack image: popa restores eax/ecx/edx/ebx/ebp/esi/edi");
            check(m.cpu.reg[kEsp] == esp, "stack image: pusha/popa leaves esp unchanged");
        }
        {
            // rcl al, 1 rotates through the carry flag.
            Machine m;
            m.Load(Bytes({0xD0, 0xD0}));                      // rcl al, 1
            m.cpu.reg[kEax] = 0x80;
            m.cpu.eflags |= kCf;
            check(m.Run(1) == StopReason::kNone, "rcl: rcl al, 1 executes");
            check((m.cpu.reg[kEax] & 0xFF) == 0x01 && FlagSet(m.cpu, kCf),
                  "rcl: msb leaves through CF and the old CF enters bit 0");
        }
        {
            // rcr al, 1
            Machine m;
            m.Load(Bytes({0xD0, 0xD8}));                      // rcr al, 1
            m.cpu.reg[kEax] = 0x01;
            m.cpu.eflags &= ~kCf;
            check(m.Run(1) == StopReason::kNone, "rcr: rcr al, 1 executes");
            check((m.cpu.reg[kEax] & 0xFF) == 0x00 && FlagSet(m.cpu, kCf),
                  "rcr: lsb leaves through CF and the old CF enters bit 7");
        }
        {
            // wait is a no-op for the interpreter.
            Machine m;
            m.Load(Bytes({0x9B}));
            m.cpu.reg[kEax] = 0x1234;
            check(m.Run(1) == StopReason::kNone, "wait: executes as a no-op");
            check(m.cpu.reg[kEax] == 0x1234, "wait: leaves the registers alone");
        }
    }

    // -----------------------------------------------------------------
    // Opt-in round-trip sweep over a real code blob.
    //
    // Every instruction the scanner counts as executable is decoded and then
    // executed once; the check is that the interpreter consumes exactly the
    // length the decoder reported, i.e. the two views of the encoding agree.
    // This is what the coverage number actually means, and running it on arm64
    // proves the interpreter executes the image on a host that cannot run the
    // guest code natively.
    // -----------------------------------------------------------------
    bool IsControlFlow(const Mnemonic mnemonic)
    {
        switch (mnemonic)
        {
        case Mnemonic::kCall:
        case Mnemonic::kJmp:
        case Mnemonic::kJcc:
        case Mnemonic::kRet:
        case Mnemonic::kLeave:
        case Mnemonic::kLoop:
        case Mnemonic::kLoopz:
        case Mnemonic::kLoopnz:
            return true;
        default:
            return false;
        }
    }

    int RoundTripSweep(const char* const path, const uint32_t base)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file)
        {
            std::printf("FAIL: roundtrip: cannot open %s\n", path);
            return 1;
        }
        const std::vector<uint8_t> code((std::istreambuf_iterator<char>(file)),
                                        std::istreambuf_iterator<char>());

        // The interpreter re-decodes from guest memory, so the blob has to be
        // present there. The region is one page larger than the blob so the
        // scratch stack sits above the code and writes from POP/PUSH cannot
        // mutate the bytes being swept.
        const uint32_t regionSize = static_cast<uint32_t>(code.size()) + 0x2000;
        FlatMemory memory(base, regionSize);
        for (size_t i = 0; i < code.size(); ++i)
            memory.Write(base + static_cast<uint32_t>(i), &code[i], 1);
        CpuState cpu;
        Interpreter interpreter(cpu, memory);
        const uint32_t stackTop = base + regionSize - 0x100;

        uint64_t executed = 0;
        uint64_t lengthMismatch = 0;
        uint64_t trapped = 0;
        uint64_t faults = 0;
        uint64_t halts = 0;
        std::map<std::string, uint64_t> mismatches;

        size_t offset = 0;
        while (offset < code.size())
        {
            Instruction instruction;
            const size_t length = DecodeOne(code.data() + offset, code.size() - offset,
                                            base + static_cast<uint32_t>(offset), instruction);
            if (length == 0 || length > code.size() - offset)
            {
                ++offset;
                continue;
            }
            if (IsExecutable(instruction))
            {
                // Point every general register at a writable scratch area so
                // ordinary memory operands resolve instead of faulting, give
                // ECX a count of one for the REP forms, and run one step.
                for (int i = 0; i < 8; ++i)
                    cpu.reg[i] = stackTop - 0x40;
                cpu.reg[kEsp] = stackTop;
                cpu.reg[kEbp] = stackTop;
                cpu.reg[kEcx] = 1;
                cpu.eip = base + static_cast<uint32_t>(offset);
                Trap trap;
                const StopReason reason = interpreter.Step(trap);
                ++executed;
                if (reason != StopReason::kNone)
                {
                    ++trapped;
                    if (reason == StopReason::kHalt)
                        ++halts;
                    else if (reason == StopReason::kFault)
                        ++faults;
                }
                // Branches, calls, returns and loops legitimately leave EIP
                // somewhere else; everything else that did not trap must
                // consume exactly the length the decoder reported.
                else if (!IsControlFlow(instruction.mnemonic) &&
                         cpu.eip != base + static_cast<uint32_t>(offset + length))
                {
                    ++lengthMismatch;
                    mismatches[MnemonicName(instruction.mnemonic)] += 1;
                    if (std::getenv("GUEST_ROUNDTRIP_VERBOSE") && lengthMismatch <= 20)
                    {
                        std::printf("    off=%zu len=%zu m=%s eip=0x%08X bytes=",
                                    offset, length, MnemonicName(instruction.mnemonic),
                                    cpu.eip);
                        for (size_t b = 0; b < length; ++b)
                            std::printf(" %02X", code[offset + b]);
                        std::printf("\n");
                    }
                }
            }
            offset += length;
        }

        std::printf("guest x86 round-trip sweep\n");
        std::printf("  code bytes          : %zu\n", code.size());
        std::printf("  executed            : %llu\n", static_cast<unsigned long long>(executed));
        std::printf("  trapped             : %llu (faults %llu, halts %llu)\n",
                    static_cast<unsigned long long>(trapped),
                    static_cast<unsigned long long>(faults),
                    static_cast<unsigned long long>(halts));
        std::printf("  length mismatches   : %llu\n", static_cast<unsigned long long>(lengthMismatch));
        for (const auto& entry : mismatches)
            std::printf("    %-16s %llu\n", entry.first.c_str(),
                        static_cast<unsigned long long>(entry.second));
        // Traps are expected: memory operands point at addresses the sweep does
        // not populate, and divide-by-zero is legitimate with zeroed registers.
        return lengthMismatch == 0 ? 0 : 1;
    }

int main(const int argc, char** argv)
{
    if (argc >= 3 && std::strcmp(argv[1], "--roundtrip") == 0)
    {
        uint32_t base = 0x00401000;
        if (argc >= 4)
            base = static_cast<uint32_t>(std::strtoul(argv[3], nullptr, 0));
        return RoundTripSweep(argv[2], base);
    }

    DecoderTests();
    IntegerTests();
    SseTests();
    PackedTests();
    X87Tests();
    ControlTests();
    SseConversionTests();
    X87SliceThreeTests();
    ThreeDNowTests();
    StringAndMiscTests();

    if (failures)
        std::printf("%d guest x86 test(s) failed\n", failures);
    else
        std::printf("all guest x86 tests passed\n");
    return failures == 0 ? 0 : 1;
}
