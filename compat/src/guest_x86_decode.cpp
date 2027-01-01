// x86-32 instruction decoder.
//
// Shared by the interpreter and by the coverage scanner so the reported
// coverage is the coverage the interpreter actually has. Only 32-bit operand
// and address sizes are supported (the game is a 2005 PE32 image); 16-bit
// addressing is reported as unsupported rather than guessed at.

#include "guest_x86.h"

#include <cstring>

namespace tod::guest
{
    namespace
    {
        struct Cursor
        {
            const uint8_t* code;
            size_t size;
            size_t index = 0;
            uint32_t baseAddress;
            bool operand16 = false;
            bool address16 = false;
            uint8_t segment = 0;

            bool AtEnd() const { return index >= size; }
            bool Peek(uint8_t& value) const
            {
                if (AtEnd())
                    return false;
                value = code[index];
                return true;
            }
            bool Take(uint8_t& value)
            {
                if (!Peek(value))
                    return false;
                ++index;
                return true;
            }
            bool Take16(uint16_t& value)
            {
                if (index + 2 > size)
                    return false;
                value = static_cast<uint16_t>(code[index] | (code[index + 1] << 8));
                index += 2;
                return true;
            }
            bool Take32(uint32_t& value)
            {
                if (index + 4 > size)
                    return false;
                value = static_cast<uint32_t>(code[index]) |
                        (static_cast<uint32_t>(code[index + 1]) << 8) |
                        (static_cast<uint32_t>(code[index + 2]) << 16) |
                        (static_cast<uint32_t>(code[index + 3]) << 24);
                index += 4;
                return true;
            }
        };

        // Decodes the ModRM byte, its SIB byte and displacement into the
        // instruction's rm/reg operand descriptors.
        bool DecodeModRm(Cursor& cursor, Instruction& out, uint8_t& modField, uint8_t& regField,
                         uint8_t& rmField)
        {
            uint8_t modrm = 0;
            if (!cursor.Take(modrm))
                return false;
            modField = static_cast<uint8_t>(modrm >> 6);
            regField = static_cast<uint8_t>((modrm >> 3) & 7);
            rmField = static_cast<uint8_t>(modrm & 7);
            out.group = regField;
            out.regReg = regField;

            if (modField == 3)
            {
                out.rmIsMemory = false;
                out.rmReg = rmField;
                return true;
            }

            if (cursor.address16)
                return false; // 16-bit addressing is not used by the game image

            MemoryOperand memory;
            memory.valid = true;
            memory.addressSize = 32;
            memory.segment = cursor.segment;

            if (rmField == 4)
            {
                uint8_t sib = 0;
                if (!cursor.Take(sib))
                    return false;
                memory.scale = static_cast<uint8_t>(1u << (sib >> 6));
                const uint8_t indexBits = static_cast<uint8_t>((sib >> 3) & 7);
                const uint8_t baseBits = static_cast<uint8_t>(sib & 7);
                if (indexBits != 4)
                {
                    memory.hasIndex = true;
                    memory.indexReg = indexBits;
                }
                if (baseBits == 5 && modField == 0)
                {
                    uint32_t disp = 0;
                    if (!cursor.Take32(disp))
                        return false;
                    memory.disp = static_cast<int32_t>(disp);
                    memory.hasBase = false;
                }
                else
                {
                    memory.hasBase = true;
                    memory.baseReg = baseBits;
                }
            }
            else if (rmField == 5 && modField == 0)
            {
                uint32_t disp = 0;
                if (!cursor.Take32(disp))
                    return false;
                memory.disp = static_cast<int32_t>(disp);
                memory.hasBase = false;
            }
            else
            {
                memory.hasBase = true;
                memory.baseReg = rmField;
            }

            if (modField == 1)
            {
                uint8_t disp = 0;
                if (!cursor.Take(disp))
                    return false;
                memory.disp = static_cast<int8_t>(disp);
            }
            else if (modField == 2)
            {
                uint32_t disp = 0;
                if (!cursor.Take32(disp))
                    return false;
                memory.disp = static_cast<int32_t>(disp);
            }

            out.rm = memory;
            out.rmIsMemory = true;
            out.regIsMemory = false;
            return true;
        }

        bool TakeImmediate(Cursor& cursor, Instruction& out, uint8_t size, bool signExtend)
        {
            switch (size)
            {
            case 1:
            {
                uint8_t value = 0;
                if (!cursor.Take(value))
                    return false;
                out.immediate = signExtend ? static_cast<int8_t>(value) : value;
                out.immediateU = value;
                break;
            }
            case 2:
            {
                uint16_t value = 0;
                if (!cursor.Take16(value))
                    return false;
                out.immediate = signExtend ? static_cast<int16_t>(value) : value;
                out.immediateU = value;
                break;
            }
            case 4:
            {
                uint32_t value = 0;
                if (!cursor.Take32(value))
                    return false;
                out.immediate = static_cast<int32_t>(value);
                out.immediateU = value;
                break;
            }
            default:
                return false;
            }
            out.hasImmediate = true;
            return true;
        }

        Mnemonic ArithmeticMnemonic(uint8_t index)
        {
            switch (index)
            {
            case 0: return Mnemonic::kAdd;
            case 1: return Mnemonic::kOr;
            case 2: return Mnemonic::kAdc;
            case 3: return Mnemonic::kSbb;
            case 4: return Mnemonic::kAnd;
            case 5: return Mnemonic::kSub;
            case 6: return Mnemonic::kXor;
            default: return Mnemonic::kCmp;
            }
        }

        Mnemonic ShiftMnemonic(uint8_t group)
        {
            switch (group)
            {
            case 0: return Mnemonic::kRol;
            case 1: return Mnemonic::kRor;
            case 2: return Mnemonic::kRcl;
            case 3: return Mnemonic::kRcr;
            case 4: return Mnemonic::kShl;
            case 5: return Mnemonic::kShr;
            case 6: return Mnemonic::kShl; // undocumented alias
            default: return Mnemonic::kSar;
            }
        }

        // SSE opcodes whose meaning depends on the mandatory prefix. The
        // double-precision (F2) forms are not implemented in this slice, so
        // they map to kUnsupportedSse and are reported as gaps rather than
        // silently executed as single precision.
        Mnemonic SseArithmetic(uint8_t opcode, bool repneInfix, bool repeatInfix, uint8_t& vectorSize)
        {
            if (repneInfix)
            {
                // F2 selects the scalar double-precision form (addsd, ...).
                vectorSize = 8;
                switch (opcode)
                {
                case 0x58: return Mnemonic::kAddsd;
                case 0x59: return Mnemonic::kMulsd;
                case 0x5C: return Mnemonic::kSubsd;
                case 0x5E: return Mnemonic::kDivsd;
                case 0x5D: return Mnemonic::kMinsd;
                case 0x5F: return Mnemonic::kMaxsd;
                case 0x51: return Mnemonic::kSqrtsd;
                default: return Mnemonic::kUnsupportedSse;
                }
            }
            switch (opcode)
            {
            case 0x58: vectorSize = repeatInfix ? 4 : 16; return repeatInfix ? Mnemonic::kAddss : Mnemonic::kAddps;
            case 0x59: vectorSize = repeatInfix ? 4 : 16; return repeatInfix ? Mnemonic::kMulss : Mnemonic::kMulps;
            case 0x5C: vectorSize = repeatInfix ? 4 : 16; return repeatInfix ? Mnemonic::kSubss : Mnemonic::kSubps;
            case 0x5E: vectorSize = repeatInfix ? 4 : 16; return repeatInfix ? Mnemonic::kDivss : Mnemonic::kDivps;
            case 0x5D: vectorSize = repeatInfix ? 4 : 16; return repeatInfix ? Mnemonic::kMinss : Mnemonic::kMinps;
            case 0x5F: vectorSize = repeatInfix ? 4 : 16; return repeatInfix ? Mnemonic::kMaxss : Mnemonic::kMaxps;
            case 0x51: vectorSize = repeatInfix ? 4 : 16; return repeatInfix ? Mnemonic::kSqrtss : Mnemonic::kSqrtps;
            default: return Mnemonic::kInvalid;
            }
        }

        // Decodes the x87 escape opcodes (D8..DF).
        //
        // Every escape byte carries a ModRM byte whose reg field selects the
        // operation. Two shapes exist: with mod != 3 the operand is memory and
        // the reg field is an opcode extension; with mod == 3 both fields
        // address the register stack, and the mnemonics are selected by the
        // whole ModRM byte (fadd st(0),st(i) versus fadd st(i),st(0) are
        // different encodings of the same mnemonic family).
        void DecodeX87Memory(Instruction& out, uint8_t opcode, uint8_t regField)
        {
            out.operandSize = 4;
            switch (opcode)
            {
            case 0xD8:
                switch (regField)
                {
                case 0: out.mnemonic = Mnemonic::kFadd; break;
                case 1: out.mnemonic = Mnemonic::kFmul; break;
                case 2: out.mnemonic = Mnemonic::kFcom; break;
                case 3: out.mnemonic = Mnemonic::kFcomp; break;
                case 4: out.mnemonic = Mnemonic::kFsub; break;
                case 5: out.mnemonic = Mnemonic::kFsubr; break;
                case 6: out.mnemonic = Mnemonic::kFdiv; break;
                default: out.mnemonic = Mnemonic::kFdivr; break;
                }
                break;
            case 0xD9:
                switch (regField)
                {
                case 0: out.mnemonic = Mnemonic::kFld; break;
                case 2: out.mnemonic = Mnemonic::kFst; break;
                case 3: out.mnemonic = Mnemonic::kFstp; break;
                case 4: out.mnemonic = Mnemonic::kFldenv; out.operandSize = 28; break;
                case 5: out.mnemonic = Mnemonic::kFldcw; out.operandSize = 2; break;
                case 6: out.mnemonic = Mnemonic::kFnstenv; out.operandSize = 28; break;
                case 7: out.mnemonic = Mnemonic::kFnstcw; out.operandSize = 2; break;
                default: out.mnemonic = Mnemonic::kUnsupportedX87; break; // /1
                }
                break;
            case 0xDA:
                // Integer m32 arithmetic.
                switch (regField)
                {
                case 0: out.mnemonic = Mnemonic::kFiadd; break;
                case 1: out.mnemonic = Mnemonic::kFimul; break;
                case 2: out.mnemonic = Mnemonic::kFicom; break;
                case 3: out.mnemonic = Mnemonic::kFicomp; break;
                case 4: out.mnemonic = Mnemonic::kFisub; break;
                case 5: out.mnemonic = Mnemonic::kFisubr; break;
                case 6: out.mnemonic = Mnemonic::kFidiv; break;
                default: out.mnemonic = Mnemonic::kFidivr; break;
                }
                break;
            case 0xDB:
                switch (regField)
                {
                case 0: out.mnemonic = Mnemonic::kFild; break;
                case 1: out.mnemonic = Mnemonic::kFisttp; break;
                case 2: out.mnemonic = Mnemonic::kFist; break;
                case 3: out.mnemonic = Mnemonic::kFistp; break;
                case 5: out.mnemonic = Mnemonic::kFld; out.operandSize = 10; break;
                case 7: out.mnemonic = Mnemonic::kFstp; out.operandSize = 10; break;
                default: out.mnemonic = Mnemonic::kUnsupportedX87; break; // /4, /6
                }
                break;
            case 0xDC:
                out.operandSize = 8;
                switch (regField)
                {
                case 0: out.mnemonic = Mnemonic::kFadd; break;
                case 1: out.mnemonic = Mnemonic::kFmul; break;
                case 2: out.mnemonic = Mnemonic::kFcom; break;
                case 3: out.mnemonic = Mnemonic::kFcomp; break;
                case 4: out.mnemonic = Mnemonic::kFsub; break;
                case 5: out.mnemonic = Mnemonic::kFsubr; break;
                case 6: out.mnemonic = Mnemonic::kFdiv; break;
                default: out.mnemonic = Mnemonic::kFdivr; break;
                }
                break;
            case 0xDD:
                out.operandSize = 8;
                switch (regField)
                {
                case 0: out.mnemonic = Mnemonic::kFld; break;
                case 1: out.mnemonic = Mnemonic::kFisttp; break;
                case 2: out.mnemonic = Mnemonic::kFst; break;
                case 3: out.mnemonic = Mnemonic::kFstp; break;
                case 4: out.mnemonic = Mnemonic::kFrstor; out.operandSize = 108; break;
                case 6: out.mnemonic = Mnemonic::kFnsave; out.operandSize = 108; break;
                case 7: out.mnemonic = Mnemonic::kFnstsw; out.operandSize = 2; break;
                default: out.mnemonic = Mnemonic::kUnsupportedX87; break; // /5
                }
                break;
            case 0xDE:
                // Integer m16 arithmetic.
                out.operandSize = 2;
                switch (regField)
                {
                case 0: out.mnemonic = Mnemonic::kFadd; break;
                case 1: out.mnemonic = Mnemonic::kFmul; break;
                case 2: out.mnemonic = Mnemonic::kFcom; break;
                case 3: out.mnemonic = Mnemonic::kFcomp; break;
                case 4: out.mnemonic = Mnemonic::kFsub; break;
                case 5: out.mnemonic = Mnemonic::kFsubr; break;
                case 6: out.mnemonic = Mnemonic::kFdiv; break;
                default: out.mnemonic = Mnemonic::kFdivr; break;
                }
                break;
            case 0xDF:
                out.operandSize = 2;
                switch (regField)
                {
                case 0: out.mnemonic = Mnemonic::kFild; break;
                case 1: out.mnemonic = Mnemonic::kFisttp; break;
                case 2: out.mnemonic = Mnemonic::kFist; break;
                case 3: out.mnemonic = Mnemonic::kFistp; break;
                case 4: out.mnemonic = Mnemonic::kFbld; out.operandSize = 10; break;
                case 5: out.mnemonic = Mnemonic::kFild; out.operandSize = 8; break;
                case 6: out.mnemonic = Mnemonic::kFbstp; out.operandSize = 10; break;
                default: out.mnemonic = Mnemonic::kFistp; out.operandSize = 8; break;
                }
                break;
            default:
                out.mnemonic = Mnemonic::kUnsupportedX87;
                break;
            }
        }

        // Register (mod == 3) forms: the ModRM byte selects the operation.
        // `resultInRm` marks the groups whose destination is st(i) rather than
        // st(0); the interpreter uses it instead of re-reading the opcode.
        void DecodeX87Register(Instruction& out, uint8_t opcode, uint8_t modrm,
                               uint8_t regField)
        {
            out.operandSize = 4;
            // fsub/fsubr/fdiv/fdivr share one mnemonic family: the interpreter
            // computes `destination = operand <op> destination` for the "r"
            // forms, so the same mnemonic works for both operand directions.
            const auto arithmetic = [&](uint8_t group)
            {
                switch (group)
                {
                case 0: out.mnemonic = Mnemonic::kFadd; break;
                case 1: out.mnemonic = Mnemonic::kFmul; break;
                case 2: out.mnemonic = Mnemonic::kFcom; break;
                case 3: out.mnemonic = Mnemonic::kFcomp; break;
                case 4: out.mnemonic = Mnemonic::kFsub; break;
                case 5: out.mnemonic = Mnemonic::kFsubr; break;
                case 6: out.mnemonic = Mnemonic::kFdiv; break;
                default: out.mnemonic = Mnemonic::kFdivr; break;
                }
            };

            switch (opcode)
            {
            case 0xD8:
                // fadd st(0), st(i) family.
                arithmetic(regField);
                break;
            case 0xD9:
                if (modrm <= 0xC7)
                    out.mnemonic = Mnemonic::kFld;            // fld st(i)
                else if (modrm <= 0xCF)
                    out.mnemonic = Mnemonic::kFxch;           // fxch st(i)
                else switch (modrm)
                {
                case 0xD0: out.mnemonic = Mnemonic::kFnop; break;
                case 0xD8: case 0xD9: case 0xDA: case 0xDB:
                case 0xDC: case 0xDD: case 0xDE: case 0xDF:
                    out.mnemonic = Mnemonic::kFstp; break;     // undocumented
                case 0xE0: out.mnemonic = Mnemonic::kFchs; break;
                case 0xE1: out.mnemonic = Mnemonic::kFabs; break;
                case 0xE4: out.mnemonic = Mnemonic::kFtst; break;
                case 0xE5: out.mnemonic = Mnemonic::kFxam; break;
                case 0xE8: out.mnemonic = Mnemonic::kFld1; break;
                case 0xE9: out.mnemonic = Mnemonic::kFldl2t; break;
                case 0xEA: out.mnemonic = Mnemonic::kFldl2e; break;
                case 0xEB: out.mnemonic = Mnemonic::kFldpi; break;
                case 0xEC: out.mnemonic = Mnemonic::kFldlg2; break;
                case 0xED: out.mnemonic = Mnemonic::kFldln2; break;
                case 0xEE: out.mnemonic = Mnemonic::kFldz; break;
                case 0xF0: out.mnemonic = Mnemonic::kF2xm1; break;
                case 0xF1: out.mnemonic = Mnemonic::kFyl2x; break;
                case 0xF2: out.mnemonic = Mnemonic::kFptan; break;
                case 0xF3: out.mnemonic = Mnemonic::kFpatan; break;
                case 0xF4: out.mnemonic = Mnemonic::kFxtract; break;
                case 0xF5: out.mnemonic = Mnemonic::kFprem1; break;
                case 0xF6: out.mnemonic = Mnemonic::kFdecstp; break;
                case 0xF7: out.mnemonic = Mnemonic::kFincstp; break;
                case 0xF8: out.mnemonic = Mnemonic::kFprem; break;
                case 0xF9: out.mnemonic = Mnemonic::kFyl2xp1; break;
                case 0xFA: out.mnemonic = Mnemonic::kFsqrt; break;
                case 0xFB: out.mnemonic = Mnemonic::kFsincos; break;
                case 0xFC: out.mnemonic = Mnemonic::kFrndint; break;
                case 0xFD: out.mnemonic = Mnemonic::kFscale; break;
                case 0xFE: out.mnemonic = Mnemonic::kFsin; break;
                default: out.mnemonic = Mnemonic::kFcos; break;
                }
                break;
            case 0xDA:
                if (regField < 4)
                {
                    // fcmovb/fcmove/fcmovbe/fcmovu: the condition is the reg
                    // field, so they evaluate against the integer flags.
                    out.mnemonic = Mnemonic::kFcmov;
                    out.condition = regField == 0 ? kCondB
                                    : regField == 1 ? kCondE
                                    : regField == 2 ? kCondBe
                                                    : kCondP;
                }
                else if (modrm == 0xE9)
                    out.mnemonic = Mnemonic::kFucompp;
                else
                    out.mnemonic = Mnemonic::kUnsupportedX87;
                break;
            case 0xDB:
                if (regField < 4)
                {
                    out.mnemonic = Mnemonic::kFcmov;
                    out.condition = regField == 0 ? kCondAe
                                    : regField == 1 ? kCondNe
                                    : regField == 2 ? kCondA
                                                    : kCondNp;
                }
                else if (modrm == 0xE2)
                    out.mnemonic = Mnemonic::kFnclex;
                else if (modrm == 0xE3)
                    out.mnemonic = Mnemonic::kFninit;
                else if (regField == 5)
                    out.mnemonic = Mnemonic::kFucomi;         // fucomi st,st(i)
                else if (regField == 6)
                    out.mnemonic = Mnemonic::kFcomi;          // fcomi st,st(i)
                else
                    out.mnemonic = Mnemonic::kUnsupportedX87; // fneni/fndisi/fnsetpm
                break;
            case 0xDC:
                // fadd st(i), st(0) family: same mnemonics, other direction.
                arithmetic(regField);
                out.resultInRm = true;
                break;
            case 0xDD:
                switch (regField)
                {
                case 0: out.mnemonic = Mnemonic::kFfree; break;
                case 2: out.mnemonic = Mnemonic::kFst; break;
                case 3: out.mnemonic = Mnemonic::kFstp; break;
                case 4: out.mnemonic = Mnemonic::kFucom; break;
                case 5: out.mnemonic = Mnemonic::kFucomp; break;
                default: out.mnemonic = Mnemonic::kUnsupportedX87; break;
                }
                break;
            case 0xDE:
                // Pop forms: the result lands in st(i) and st(0) is popped.
                out.resultInRm = true;
                switch (regField)
                {
                case 0: out.mnemonic = Mnemonic::kFaddp; break;
                case 1: out.mnemonic = Mnemonic::kFmulp; break;
                case 3: out.mnemonic = modrm == 0xD9 ? Mnemonic::kFcompp
                                                    : Mnemonic::kUnsupportedX87;
                        break;
                case 4: out.mnemonic = Mnemonic::kFsubrp; break;
                case 5: out.mnemonic = Mnemonic::kFsubp; break;
                case 6: out.mnemonic = Mnemonic::kFdivrp; break;
                case 7: out.mnemonic = Mnemonic::kFdivp; break;
                default: out.mnemonic = Mnemonic::kUnsupportedX87; break;
                }
                break;
            case 0xDF:
                if (modrm == 0xE0)
                    out.mnemonic = Mnemonic::kFstswAx;        // fnstsw ax
                else if (regField == 5)
                    out.mnemonic = Mnemonic::kFucomip;        // fucomip st,st(i)
                else if (regField == 6)
                    out.mnemonic = Mnemonic::kFcomip;         // fcomip st,st(i)
                else
                    out.mnemonic = Mnemonic::kUnsupportedX87; // ffreep
                break;
            default:
                out.mnemonic = Mnemonic::kUnsupportedX87;
                break;
            }
        }

        void DecodeX87(Cursor& cursor, Instruction& out, uint8_t opcode)
        {
            uint8_t modrm = 0;
            if (!cursor.Take(modrm))
            {
                out.mnemonic = Mnemonic::kInvalid;
                return;
            }
            const uint8_t modField = static_cast<uint8_t>(modrm >> 6);
            const uint8_t regField = static_cast<uint8_t>((modrm >> 3) & 7);
            const uint8_t rmField = static_cast<uint8_t>(modrm & 7);
            out.group = regField;
            out.regReg = regField;
            out.rmReg = rmField;
            out.opcode = opcode;
            out.vectorSize = 0;
            out.operandSize = 4;

            if (modField == 3)
            {
                DecodeX87Register(out, opcode, modrm, regField);
            }
            else
            {
                // Re-decode the ModRM byte we already consumed so the
                // addressing bytes (SIB/displacement) are parsed as well.
                --cursor.index;
                uint8_t mod2 = 0, reg2 = 0, rm2 = 0;
                if (!DecodeModRm(cursor, out, mod2, reg2, rm2))
                {
                    out.mnemonic = Mnemonic::kInvalid;
                    return;
                }
                // fnstsw [mem] and fnstcw [mem] carry a 16-bit operand; the
                // env/save forms carry their whole frame, so the sizes the
                // memory decoder set have to survive.
                DecodeX87Memory(out, opcode, regField);
            }
            // Instruction length is what the cursor consumed either way.
            out.length = static_cast<uint8_t>(cursor.index);
        }

        // 3DNow! opcode byte (the one *after* the ModRM). The first 21 are the
        // original 3DNow! set, the rest are the "Enhanced" additions the image
        // also uses. Anything else is not a 3DNow! instruction, which matters
        // for the sweep: a stray `0F 0F` inside a data island still consumes
        // ModRM + opcode byte so the bytes after it stay in sync.
        Mnemonic ThreeDNowMnemonic(uint8_t opcodeByte)
        {
            switch (opcodeByte)
            {
            case 0x0C: return Mnemonic::kPi2fw;
            case 0x0D: return Mnemonic::kPi2fd;
            case 0x1C: return Mnemonic::kPf2iw;
            case 0x1D: return Mnemonic::kPf2id;
            case 0x8A: return Mnemonic::kPfnacc;
            case 0x8E: return Mnemonic::kPfpnacc;
            case 0x90: return Mnemonic::kPfcmpge;
            case 0x94: return Mnemonic::kPfmin;
            case 0x96: return Mnemonic::kPfrcp;
            case 0x97: return Mnemonic::kPfrsqrt;
            case 0x9A: return Mnemonic::kPfsub;
            case 0x9E: return Mnemonic::kPfadd;
            case 0xA0: return Mnemonic::kPfcmpgt;
            case 0xA4: return Mnemonic::kPfmax;
            case 0xA6: return Mnemonic::kPfrcpit1;
            case 0xA7: return Mnemonic::kPfrsqit1;
            case 0xAA: return Mnemonic::kPfsubr;
            case 0xAE: return Mnemonic::kPfacc;
            case 0xB0: return Mnemonic::kPfcmpeq;
            case 0xB4: return Mnemonic::kPfmul;
            case 0xB6: return Mnemonic::kPfrcpit2;
            case 0xB7: return Mnemonic::kPmulhrw;
            case 0xBB: return Mnemonic::kPswapd;
            case 0xBF: return Mnemonic::kPavgusb;
            default: return Mnemonic::kInvalid;
            }
        }

        void DecodeTwoByte(Cursor& cursor, Instruction& out, uint8_t secondOpcode)
        {
            out.secondOpcode = secondOpcode;

            const auto withModRm = [&](Mnemonic mnemonic, uint8_t operandSize, uint8_t vectorSize)
            {
                uint8_t mod = 0, reg = 0, rm = 0;
                if (!DecodeModRm(cursor, out, mod, reg, rm))
                {
                    out.mnemonic = Mnemonic::kInvalid;
                    return false;
                }
                out.mnemonic = mnemonic;
                out.operandSize = operandSize;
                out.vectorSize = vectorSize;
                return true;
            };

            // Packed-integer operand shape shared by the MMX/SSE2 groups: the
            // 66 prefix selects the 128-bit XMM form, otherwise the operands
            // are the 64-bit MMX registers. F2/F3 on these opcodes encode
            // SSE3/SSE4 instructions the image does not use, so they stay
            // unsupported (but still consume a ModRM so lengths stay right).
            const auto packedOp = [&](Mnemonic mnemonic)
            {
                const bool mm = !cursor.operand16;
                if (out.repPrefix || out.repnePrefix)
                {
                    withModRm(Mnemonic::kUnsupportedSse, 4, 0);
                    out.mnemonic = Mnemonic::kUnsupportedSse;
                    return;
                }
                if (!withModRm(mnemonic, 4, static_cast<uint8_t>(mm ? 8 : 16)))
                    return;
                out.mmx = mm;
            };

            switch (secondOpcode)
            {
            case 0x05: out.mnemonic = Mnemonic::kInvalid; break;     // syscall
            case 0x0B: out.mnemonic = Mnemonic::kHlt; break;         // ud2
            case 0x1F:
                // Multi-byte NOP: consume the ModRM to get the length right.
                withModRm(Mnemonic::kNop, 4, 0);
                break;
            case 0x0D: out.mnemonic = Mnemonic::kInvalid; break;     // prefetchw
            case 0x0E:
                // femms: no ModRM, no operands.
                out.mnemonic = Mnemonic::kFemms;
                break;
            case 0x0F:
            {
                // 3DNow!: 0F 0F /r ib — the ModRM (and any displacement) comes
                // first, then the operation selector. The operand shape is the
                // MMX pair unless the register form names the memory operand.
                uint8_t mod = 0, reg = 0, rm = 0;
                if (!DecodeModRm(cursor, out, mod, reg, rm))
                {
                    out.mnemonic = Mnemonic::kInvalid;
                    break;
                }
                uint8_t selector = 0;
                if (!cursor.Take(selector))
                {
                    out.mnemonic = Mnemonic::kInvalid;
                    break;
                }
                out.operandSize = 4;
                out.vectorSize = 8;
                out.mmx = true;
                out.group = reg;
                out.mnemonic = ThreeDNowMnemonic(selector);
                break;
            }
            case 0x10:
            case 0x11:
            {
                Mnemonic mnemonic = Mnemonic::kMovups;
                uint8_t vectorSize = 16;
                if (out.repPrefix)
                {
                    mnemonic = Mnemonic::kMovss;
                    vectorSize = 4;
                }
                else if (out.repnePrefix)
                {
                    mnemonic = Mnemonic::kMovsd;
                    vectorSize = 8;
                }
                else if (cursor.operand16)
                {
                    mnemonic = Mnemonic::kMovupd;
                    vectorSize = 16;
                }
                withModRm(mnemonic, 4, vectorSize);
                out.mnemonic = mnemonic;
                out.storeBackwards = secondOpcode == 0x11;
                break;
            }
            case 0x12: case 0x13: case 0x16: case 0x17:
            {
                // movlps/movhps move one 64-bit lane between an XMM register
                // and memory; the mod == 3 forms are the register-to-register
                // shuffles movhlps (0F 12) / movlhps (0F 16).
                const bool high = secondOpcode == 0x16 || secondOpcode == 0x17;
                const bool store = secondOpcode == 0x13 || secondOpcode == 0x17;
                const Mnemonic mnemonic = high ? Mnemonic::kMovhps : Mnemonic::kMovlps;
                withModRm(mnemonic, 4, 8);
                out.mnemonic = mnemonic;
                out.vectorLane = high ? 1 : 0;
                out.storeBackwards = store;
                break;
            }
            case 0x14: case 0x15:
                withModRm(secondOpcode == 0x14 ? Mnemonic::kUnpcklps : Mnemonic::kUnpckhps, 4, 16);
                out.mnemonic = secondOpcode == 0x14 ? Mnemonic::kUnpcklps : Mnemonic::kUnpckhps;
                break;
            case 0x28:
            case 0x29:
            {
                const Mnemonic mnemonic = cursor.operand16 ? Mnemonic::kMovapd : Mnemonic::kMovaps;
                out.storeBackwards = secondOpcode == 0x29;
                withModRm(mnemonic, 4, 16);
                out.mnemonic = mnemonic;
                break;
            }
            case 0x2A:
            case 0x2B:
            {
                if (secondOpcode == 0x2B && !out.repPrefix && !out.repnePrefix)
                {
                    // movntps/movntpd: a 16-byte non-temporal store. The hint
                    // is meaningless to a single-threaded guest, so it stores
                    // like any other 16-byte vector store.
                    withModRm(Mnemonic::kMovntps, 4, 16);
                    out.mnemonic = Mnemonic::kMovntps;
                    out.storeBackwards = true;
                    break;
                }
                const Mnemonic mnemonic = out.repPrefix ? Mnemonic::kCvtsi2ss
                                        : out.repnePrefix ? Mnemonic::kCvtsi2sd
                                        : Mnemonic::kUnsupportedSse; // 66: cvtpi2pd
                withModRm(mnemonic, 4, out.repnePrefix ? 8 : 4);
                out.mnemonic = mnemonic;
                out.storeBackwards = secondOpcode == 0x2B;
                break;
            }
            case 0x2C:
            case 0x2D:
            {
                // 66 form: cvttps2pi / cvtps2pi, whose destination is an MMX
                // register and whose source is an xmm register or m64.
                if (cursor.operand16 && !out.repPrefix && !out.repnePrefix)
                {
                    const Mnemonic mnemonic = secondOpcode == 0x2C ? Mnemonic::kCvttps2pi
                                                                  : Mnemonic::kCvtps2pi;
                    out.mmx = true;
                    withModRm(mnemonic, 4, 8);
                    out.mnemonic = mnemonic;
                    break;
                }
                const Mnemonic mnemonic = out.repPrefix ? Mnemonic::kCvttss2si
                                        : out.repnePrefix ? Mnemonic::kCvttsd2si
                                        : Mnemonic::kUnsupportedSse;
                withModRm(mnemonic, 4, out.repnePrefix ? 8 : 4);
                out.mnemonic = mnemonic;
                break;
            }
            case 0x2E:
            case 0x2F:
            {
                // 0F 2E/2F is the ordered/unordered compare; 66 selects the
                // scalar double form (ucomisd/comisd).
                const bool doubleForm = cursor.operand16;
                const Mnemonic mnemonic = (secondOpcode == 0x2E)
                                              ? (doubleForm ? Mnemonic::kUcomisd : Mnemonic::kUcomiss)
                                              : (doubleForm ? Mnemonic::kComisd : Mnemonic::kComiss);
                withModRm(mnemonic, 4, doubleForm ? 8 : 4);
                out.mnemonic = mnemonic;
                break;
            }
            case 0x31: out.mnemonic = Mnemonic::kRdtsc; break;
            case 0x40: case 0x41: case 0x42: case 0x43:
            case 0x44: case 0x45: case 0x46: case 0x47:
            case 0x48: case 0x49: case 0x4A: case 0x4B:
            case 0x4C: case 0x4D: case 0x4E: case 0x4F:
                out.condition = static_cast<Condition>(secondOpcode & 0x0F);
                withModRm(Mnemonic::kCmov, 4, 0);
                out.mnemonic = Mnemonic::kCmov;
                break;
            case 0x50:
                withModRm(Mnemonic::kMovmskps, 4, 16);
                out.mnemonic = Mnemonic::kMovmskps;
                break;
            case 0x51: case 0x52: case 0x53: case 0x54: case 0x55:
            case 0x56: case 0x57:
            {
                if (secondOpcode >= 0x54)
                {
                    // Bitwise packed ops; F3/F2 prefixes do not apply.
                    const Mnemonic mnemonic = (secondOpcode == 0x54) ? Mnemonic::kAndps
                                             : (secondOpcode == 0x55) ? Mnemonic::kAndnps
                                             : (secondOpcode == 0x56) ? Mnemonic::kOrps
                                             : (secondOpcode == 0x57) ? Mnemonic::kXorps
                                             : Mnemonic::kUnsupportedSse;
                    withModRm(mnemonic, 4, 16);
                    out.mnemonic = mnemonic;
                    break;
                }
                uint8_t vectorSize = 16;
                Mnemonic mnemonic = SseArithmetic(secondOpcode, out.repnePrefix, out.repPrefix, vectorSize);
                withModRm(mnemonic, 4, vectorSize);
                out.mnemonic = mnemonic;
                out.vectorSize = vectorSize;
                break;
            }
            case 0x58: case 0x59: case 0x5A: case 0x5B: case 0x5C: case 0x5D:
            case 0x5E: case 0x5F:
            {
                uint8_t vectorSize = 16;
                Mnemonic mnemonic = SseArithmetic(secondOpcode, out.repnePrefix, out.repPrefix, vectorSize);
                if (secondOpcode == 0x5A)
                {
                    // cvtps2pd (no prefix), cvtpd2ps (66) and the scalar
                    // cvtss2sd (F3) / cvtsd2ss (F2) forms.
                    if (out.repPrefix)
                        mnemonic = Mnemonic::kCvtss2sd;
                    else if (out.repnePrefix)
                        mnemonic = Mnemonic::kCvtsd2ss;
                    else if (cursor.operand16)
                        mnemonic = Mnemonic::kCvtpd2ps;
                    else
                        mnemonic = Mnemonic::kCvtps2pd;
                }
                if (secondOpcode == 0x5B)
                {
                    // cvtdq2ps (no prefix), cvtps2dq (66), cvttps2dq (F3).
                    mnemonic = out.repPrefix ? Mnemonic::kCvttps2dq
                             : out.repnePrefix ? Mnemonic::kUnsupportedSse
                             : cursor.operand16 ? Mnemonic::kCvtps2dq
                                                : Mnemonic::kCvtdq2ps;
                }
                withModRm(mnemonic, 4, vectorSize);
                out.mnemonic = mnemonic;
                break;
            }
            case 0x60: case 0x61: case 0x62: case 0x63:
            case 0x64: case 0x65: case 0x66: case 0x67:
            case 0x68: case 0x69: case 0x6A: case 0x6B:
            {
                static const Mnemonic packed[] = {
                    Mnemonic::kPunpcklbw, Mnemonic::kPunpcklwd,
                    Mnemonic::kPunpckldq, Mnemonic::kPacksswb,
                    Mnemonic::kPcmpgtb, Mnemonic::kPcmpgtw,
                    Mnemonic::kPcmpgtd, Mnemonic::kPackuswb,
                    Mnemonic::kPunpckhbw, Mnemonic::kPunpckhwd,
                    Mnemonic::kPunpckhdq, Mnemonic::kPackssdw };
                packedOp(packed[secondOpcode - 0x60]);
                break;
            }
            case 0x6C: case 0x6D:
                // punpcklqdq/punpckhqdq exist only in the 66 (XMM) form.
                if (!cursor.operand16)
                {
                    withModRm(Mnemonic::kInvalid, 4, 0);
                    break;
                }
                packedOp(secondOpcode == 0x6C ? Mnemonic::kPunpcklqdq
                                              : Mnemonic::kPunpckhqdq);
                break;
            case 0x6E:
            {
                // movd mm, r/m32 (no prefix) or movd xmm, r/m32 (66 0F 6E).
                if (!withModRm(Mnemonic::kMovd, 4, 4))
                    break;
                out.mnemonic = Mnemonic::kMovd;
                out.gprOperand = true;
                out.mmx = !cursor.operand16;
                break;
            }
            case 0x6F:
                if (!cursor.operand16)
                {
                    // 0F 6F: movq mm, mm/m64.
                    withModRm(Mnemonic::kMovq, 4, 8);
                    out.mnemonic = Mnemonic::kMovq;
                    out.mmx = true;
                    break;
                }
                withModRm(Mnemonic::kMovdqa, 4, 16);
                out.mnemonic = Mnemonic::kMovdqa;
                break;
            case 0x70:
                // pshufw mm, mm/m64, imm8 / pshufd xmm, xmm/m128, imm8.
                if (out.repPrefix || out.repnePrefix)
                {
                    // F3/F2 select pshufhw/pshuflw, which the image never uses.
                    withModRm(Mnemonic::kUnsupportedSse, 4, 16);
                    out.mnemonic = Mnemonic::kUnsupportedSse;
                    TakeImmediate(cursor, out, 1, false);
                    break;
                }
                packedOp(cursor.operand16 ? Mnemonic::kPshufd : Mnemonic::kPshufw);
                TakeImmediate(cursor, out, 1, false);
                break;
            case 0x71: case 0x72: case 0x73:
            {
                // Packed shift by immediate: the ModRM reg field selects the
                // operation and the r/m operand (always a register) is both
                // source and destination.
                uint8_t mod = 0, reg = 0, rm = 0;
                if (!DecodeModRm(cursor, out, mod, reg, rm))
                {
                    out.mnemonic = Mnemonic::kInvalid;
                    break;
                }
                Mnemonic mnemonic = Mnemonic::kUnsupportedSse;
                if (secondOpcode == 0x71)
                    mnemonic = reg == 2 ? Mnemonic::kPsrlw
                             : reg == 4 ? Mnemonic::kPsraw
                             : reg == 6 ? Mnemonic::kPsllw
                                        : Mnemonic::kInvalid;
                else if (secondOpcode == 0x72)
                    mnemonic = reg == 2 ? Mnemonic::kPsrld
                             : reg == 4 ? Mnemonic::kPsrad
                             : reg == 6 ? Mnemonic::kPslld
                                        : Mnemonic::kInvalid;
                else
                    mnemonic = reg == 2 ? Mnemonic::kPsrlq
                             : reg == 6 ? Mnemonic::kPsllq
                                        : Mnemonic::kInvalid; // psrldq/pslldq unused
                if (mod != 3 && mnemonic != Mnemonic::kInvalid)
                    mnemonic = Mnemonic::kInvalid;
                out.mnemonic = mnemonic;
                out.operandSize = 4;
                out.vectorSize = static_cast<uint8_t>(cursor.operand16 ? 16 : 8);
                out.mmx = !cursor.operand16;
                out.resultInRm = true;
                out.shiftImmediate = true;
                TakeImmediate(cursor, out, 1, false);
                break;
            }
            case 0x74: case 0x75: case 0x76:
                packedOp(secondOpcode == 0x74 ? Mnemonic::kPcmpeqb
                         : secondOpcode == 0x75 ? Mnemonic::kPcmpeqw
                                                : Mnemonic::kPcmpeqd);
                break;
            case 0x77: out.mnemonic = Mnemonic::kEmmS; break; // emms
            case 0x7E:
                if (out.repPrefix)
                {
                    // F3 0F 7E: movq xmm, xmm/m64 (load the low qword).
                    withModRm(Mnemonic::kMovq, 4, 8);
                    out.mnemonic = Mnemonic::kMovq;
                    break;
                }
                // movd r/m32, mm (no prefix) or movd r/m32, xmm (66 0F 7E).
                if (!withModRm(Mnemonic::kMovd, 4, 4))
                    break;
                out.mnemonic = Mnemonic::kMovd;
                out.storeBackwards = true;
                out.gprOperand = true;
                out.mmx = !cursor.operand16;
                break;
            case 0x7F:
                if (!cursor.operand16)
                {
                    // 0F 7F: movq mm/m64, mm.
                    withModRm(Mnemonic::kMovq, 4, 8);
                    out.mnemonic = Mnemonic::kMovq;
                    out.mmx = true;
                }
                else
                {
                    const Mnemonic mnemonic = (out.repPrefix || out.repnePrefix)
                                                  ? Mnemonic::kMovdqu
                                                  : Mnemonic::kMovdqa;
                    withModRm(mnemonic, 4, 16);
                    out.mnemonic = mnemonic;
                }
                out.storeBackwards = true;
                break;
            case 0x80: case 0x81: case 0x82: case 0x83:
            case 0x84: case 0x85: case 0x86: case 0x87:
            case 0x88: case 0x89: case 0x8A: case 0x8B:
            case 0x8C: case 0x8D: case 0x8E: case 0x8F:
            {
                out.condition = static_cast<Condition>(secondOpcode & 0x0F);
                uint32_t displacement = 0;
                if (!cursor.Take32(displacement))
                {
                    out.mnemonic = Mnemonic::kInvalid;
                    break;
                }
                out.relative = static_cast<int32_t>(displacement);
                out.mnemonic = Mnemonic::kJcc;
                break;
            }
            case 0x90: case 0x91: case 0x92: case 0x93:
            case 0x94: case 0x95: case 0x96: case 0x97:
            case 0x98: case 0x99: case 0x9A: case 0x9B:
            case 0x9C: case 0x9D: case 0x9E: case 0x9F:
            {
                out.condition = static_cast<Condition>(secondOpcode & 0x0F);
                uint8_t mod = 0, reg = 0, rm = 0;
                if (!DecodeModRm(cursor, out, mod, reg, rm))
                {
                    out.mnemonic = Mnemonic::kInvalid;
                    break;
                }
                out.mnemonic = Mnemonic::kSetcc;
                out.operandSize = 1;
                break;
            }
            case 0xA2: out.mnemonic = Mnemonic::kCpuid; break;
            case 0xA3: withModRm(Mnemonic::kBt, 4, 0); break;
            case 0xA4: case 0xA5:
                withModRm(Mnemonic::kShld, 4, 0);
                if (secondOpcode == 0xA4)
                    TakeImmediate(cursor, out, 1, false);
                break;
            case 0xAA: withModRm(Mnemonic::kUnsupportedSse, 4, 0); out.mnemonic = Mnemonic::kUnsupportedSse; break;
            case 0xAB: withModRm(Mnemonic::kBts, 4, 0); break;
            case 0xAC: case 0xAD:
                withModRm(Mnemonic::kShrd, 4, 0);
                if (secondOpcode == 0xAC)
                    TakeImmediate(cursor, out, 1, false);
                break;
            case 0xAE:
            {
                uint8_t mod = 0, reg = 0, rm = 0;
                if (!DecodeModRm(cursor, out, mod, reg, rm))
                {
                    out.mnemonic = Mnemonic::kInvalid;
                    break;
                }
                // lfence/mfence/sfence (/5, /6, /7) are ordering hints with no
                // effect on a single-threaded interpreter. ldmxcsr/stmxcsr
                // (/2, /3) only round-trip a control word the core stores but
                // does not obey. fxsave/fxrstor and clflush stay unsupported.
                out.mnemonic = reg == 2 ? Mnemonic::kLdmxcsr
                             : reg == 3 ? Mnemonic::kStmxcsr
                             : reg >= 5 ? Mnemonic::kSseFence
                                        : Mnemonic::kUnsupportedSse;
                out.operandSize = 4;
                break;
            }
            case 0xAF: withModRm(Mnemonic::kImul, 4, 0); break;
            case 0xB0: case 0xB1:
                withModRm(Mnemonic::kCmpxchg, secondOpcode == 0xB0 ? 1 : 4, 0);
                out.operandSize = secondOpcode == 0xB0 ? 1 : 4;
                break;
            case 0xB3: withModRm(Mnemonic::kBtr, 4, 0); break;
            case 0xB6: case 0xB7:
                withModRm(Mnemonic::kMovzx, secondOpcode == 0xB6 ? 1 : 2, 0);
                out.operandSize = secondOpcode == 0xB6 ? 1 : 2;
                break;
            case 0xBA:
            {
                uint8_t mod = 0, reg = 0, rm = 0;
                if (!DecodeModRm(cursor, out, mod, reg, rm))
                {
                    out.mnemonic = Mnemonic::kInvalid;
                    break;
                }
                out.mnemonic = (reg == 4) ? Mnemonic::kBt
                              : (reg == 5) ? Mnemonic::kBts
                              : (reg == 6) ? Mnemonic::kBtr
                              : (reg == 7) ? Mnemonic::kBtc
                              : Mnemonic::kInvalid;
                out.operandSize = 4;
                TakeImmediate(cursor, out, 1, false);
                break;
            }
            case 0xBB: withModRm(Mnemonic::kBtc, 4, 0); break;
            case 0xBC: withModRm(Mnemonic::kBsf, 4, 0); break;
            case 0xBD: withModRm(Mnemonic::kBsr, 4, 0); break;
            case 0xBE: case 0xBF:
                withModRm(Mnemonic::kMovsx, secondOpcode == 0xBE ? 1 : 2, 0);
                out.operandSize = secondOpcode == 0xBE ? 1 : 2;
                break;
            case 0xC0: case 0xC1:
                withModRm(Mnemonic::kXadd, secondOpcode == 0xC0 ? 1 : 4, 0);
                out.operandSize = secondOpcode == 0xC0 ? 1 : 4;
                break;
            case 0xC4: case 0xC5:
            {
                // pinsrw mm, r32/m16, imm8 / pextrw r32, mm, imm8 (and their
                // 66 XMM forms). The r/m side is a GPR or a 16-bit memory
                // operand, so the interpreter handles these operand widths
                // itself instead of the generic vector helpers.
                const Mnemonic mnemonic = (secondOpcode == 0xC4) ? Mnemonic::kPinsrw
                                                                : Mnemonic::kPextrw;
                const bool mm = !cursor.operand16;
                if (!withModRm(mnemonic, 4, static_cast<uint8_t>(mm ? 8 : 16)))
                    break;
                out.mnemonic = mnemonic;
                out.mmx = mm;
                TakeImmediate(cursor, out, 1, false);
                break;
            }
            case 0xC6:
                withModRm(Mnemonic::kShufps, 4, 16);
                TakeImmediate(cursor, out, 1, false);
                break;
            case 0xC7:
                withModRm(Mnemonic::kUnsupportedSse, 4, 0); // cmpxchg8b
                out.mnemonic = Mnemonic::kUnsupportedSse;
                break;
            case 0xD6:
                withModRm(Mnemonic::kMovq, 4, 8);
                out.storeBackwards = true;
                break;
            case 0xD1: case 0xD2: case 0xD3:
                packedOp(secondOpcode == 0xD1 ? Mnemonic::kPsrlw
                         : secondOpcode == 0xD2 ? Mnemonic::kPsrld
                                                : Mnemonic::kPsrlq);
                break;
            case 0xD4: packedOp(Mnemonic::kPaddq); break;
            case 0xD5: packedOp(Mnemonic::kPmullw); break;
            case 0xD7: packedOp(Mnemonic::kPmovmskb); break;
            case 0xD8: packedOp(Mnemonic::kPsubusb); break;
            case 0xD9: packedOp(Mnemonic::kPsubusw); break;
            case 0xDA: packedOp(Mnemonic::kPminub); break;
            case 0xDB: packedOp(Mnemonic::kPand); break;
            case 0xDC: packedOp(Mnemonic::kPaddusb); break;
            case 0xDD: packedOp(Mnemonic::kPaddusw); break;
            case 0xDE: packedOp(Mnemonic::kPmaxub); break;
            case 0xDF: packedOp(Mnemonic::kPandn); break;
            case 0xE0: packedOp(Mnemonic::kPavgb); break;
            case 0xE1: packedOp(Mnemonic::kPsraw); break;
            case 0xE2: packedOp(Mnemonic::kPsrad); break;
            case 0xE3: packedOp(Mnemonic::kPavgw); break;
            case 0xE4: packedOp(Mnemonic::kPmulhuw); break;
            case 0xE5: packedOp(Mnemonic::kPmulhw); break;
            case 0xE7:
                // movntq/movntdq: non-temporal store, stored normally here.
                if (!cursor.operand16)
                {
                    withModRm(Mnemonic::kMovntq, 4, 8);
                    out.mnemonic = Mnemonic::kMovntq;
                    out.mmx = true;
                }
                else
                {
                    withModRm(Mnemonic::kMovntq, 4, 16);
                    out.mnemonic = Mnemonic::kMovntq;
                }
                out.storeBackwards = true;
                break;
            case 0xE8: packedOp(Mnemonic::kPsubsb); break;
            case 0xE9: packedOp(Mnemonic::kPsubsw); break;
            case 0xEA: packedOp(Mnemonic::kPminsw); break;
            case 0xEB: packedOp(Mnemonic::kPor); break;
            case 0xEC: packedOp(Mnemonic::kPaddsb); break;
            case 0xED: packedOp(Mnemonic::kPaddsw); break;
            case 0xEE: packedOp(Mnemonic::kPmaxsw); break;
            case 0xEF: packedOp(Mnemonic::kPxor); break;
            case 0xF1: case 0xF2: case 0xF3:
                packedOp(secondOpcode == 0xF1 ? Mnemonic::kPsllw
                         : secondOpcode == 0xF2 ? Mnemonic::kPslld
                                                : Mnemonic::kPsllq);
                break;
            case 0xF4: packedOp(Mnemonic::kPmuludq); break;
            case 0xF5: packedOp(Mnemonic::kPmaddwd); break;
            case 0xF6: packedOp(Mnemonic::kPsadbw); break;
            case 0xF8: packedOp(Mnemonic::kPsubb); break;
            case 0xF9: packedOp(Mnemonic::kPsubw); break;
            case 0xFA: packedOp(Mnemonic::kPsubd); break;
            case 0xFB: packedOp(Mnemonic::kPsubq); break;
            case 0xFC: packedOp(Mnemonic::kPaddb); break;
            case 0xFD: packedOp(Mnemonic::kPaddw); break;
            case 0xFE: packedOp(Mnemonic::kPaddd); break;
            default:
                out.mnemonic = Mnemonic::kInvalid;
                break;
            }
        }
    }

    size_t DecodeOne(const uint8_t* code, size_t size, uint32_t address, Instruction& out)
    {
        if (!code || size == 0)
            return 0;

        out = Instruction{};
        Cursor cursor{code, size, 0, address};

        // Prefixes.
        while (!cursor.AtEnd())
        {
            const uint8_t byte = code[cursor.index];
            switch (byte)
            {
            case 0xF0: out.lockPrefix = true; ++cursor.index; continue;
            case 0xF2: out.repnePrefix = true; ++cursor.index; continue;
            case 0xF3: out.repPrefix = true; ++cursor.index; continue;
            case 0x66: cursor.operand16 = true; ++cursor.index; continue;
            case 0x67: cursor.address16 = true; ++cursor.index; continue;
            case 0x64: cursor.segment = 1; ++cursor.index; continue;
            case 0x65: cursor.segment = 2; ++cursor.index; continue;
            case 0x2E: case 0x36: case 0x3E: case 0x26:
                ++cursor.index;
                continue;
            default:
                break;
            }
            break;
        }

        uint8_t opcode = 0;
        if (!cursor.Take(opcode))
            return 0;

        out.opcode = opcode;
        out.operandSize = cursor.operand16 ? 2 : 4;

        // Two-byte opcodes.
        if (opcode == 0x0F)
        {
            uint8_t second = 0;
            if (!cursor.Take(second))
                return 0;
            DecodeTwoByte(cursor, out, second);
            out.length = static_cast<uint8_t>(cursor.index > 255 ? 255 : cursor.index);
            return cursor.index;
        }

        switch (opcode)
        {
        case 0x00: case 0x01: case 0x02: case 0x03:
        case 0x08: case 0x09: case 0x0A: case 0x0B:
        case 0x10: case 0x11: case 0x12: case 0x13:
        case 0x18: case 0x19: case 0x1A: case 0x1B:
        case 0x20: case 0x21: case 0x22: case 0x23:
        case 0x28: case 0x29: case 0x2A: case 0x2B:
        case 0x30: case 0x31: case 0x32: case 0x33:
        case 0x38: case 0x39: case 0x3A: case 0x3B:
        {
            const uint8_t family = static_cast<uint8_t>((opcode >> 3) & 7);
            const uint8_t form = static_cast<uint8_t>(opcode & 3);
            out.mnemonic = ArithmeticMnemonic(family);
            if (form == 0 || form == 1)
            {
                uint8_t mod = 0, reg = 0, rm = 0;
                if (!DecodeModRm(cursor, out, mod, reg, rm))
                    return 0;
                out.operandSize = (form == 0) ? 1 : (cursor.operand16 ? 2 : 4);
                // rm destination, reg source: mark operand direction.
                out.resultInRm = true;
            }
            else
            {
                uint8_t mod = 0, reg = 0, rm = 0;
                if (!DecodeModRm(cursor, out, mod, reg, rm))
                    return 0;
                out.operandSize = (form == 2) ? 1 : (cursor.operand16 ? 2 : 4);
                out.resultInRm = false;
            }
            break;
        }
        case 0x04: case 0x05: case 0x0C: case 0x0D:
        case 0x14: case 0x15: case 0x1C: case 0x1D:
        case 0x24: case 0x25: case 0x2C: case 0x2D:
        case 0x34: case 0x35: case 0x3C: case 0x3D:
        {
            out.mnemonic = ArithmeticMnemonic(static_cast<uint8_t>((opcode >> 3) & 7));
            const bool wide = (opcode & 1) != 0;
            out.operandSize = wide ? (cursor.operand16 ? 2 : 4) : 1;
            out.accumulatorImmediate = true;
            if (!TakeImmediate(cursor, out, static_cast<uint8_t>(wide ? (cursor.operand16 ? 2 : 4) : 1), wide))
                return 0;
            break;
        }
        case 0x40: case 0x41: case 0x42: case 0x43:
        case 0x44: case 0x45: case 0x46: case 0x47:
            out.mnemonic = Mnemonic::kInc;
            out.rmIsMemory = false;
            out.rmReg = static_cast<uint8_t>(opcode & 7);
            break;
        case 0x48: case 0x49: case 0x4A: case 0x4B:
        case 0x4C: case 0x4D: case 0x4E: case 0x4F:
            out.mnemonic = Mnemonic::kDec;
            out.rmIsMemory = false;
            out.rmReg = static_cast<uint8_t>(opcode & 7);
            break;
        case 0x50: case 0x51: case 0x52: case 0x53:
        case 0x54: case 0x55: case 0x56: case 0x57:
            out.mnemonic = Mnemonic::kPush;
            out.rmReg = static_cast<uint8_t>(opcode & 7);
            out.operandSize = cursor.operand16 ? 2 : 4;
            break;
        case 0x58: case 0x59: case 0x5A: case 0x5B:
        case 0x5C: case 0x5D: case 0x5E: case 0x5F:
            out.mnemonic = Mnemonic::kPop;
            out.rmReg = static_cast<uint8_t>(opcode & 7);
            out.operandSize = cursor.operand16 ? 2 : 4;
            break;
        case 0x60:
            out.mnemonic = Mnemonic::kPusha;
            out.operandSize = cursor.operand16 ? 2 : 4;
            break;
        case 0x61:
            out.mnemonic = Mnemonic::kPopa;
            out.operandSize = cursor.operand16 ? 2 : 4;
            break;
        case 0x68:
            out.mnemonic = Mnemonic::kPush;
            out.operandSize = cursor.operand16 ? 2 : 4;
            if (!TakeImmediate(cursor, out, static_cast<uint8_t>(out.operandSize), true))
                return 0;
            break;
        case 0x69: case 0x6B:
        {
            uint8_t mod = 0, reg = 0, rm = 0;
            out.mnemonic = Mnemonic::kImul;
            if (!DecodeModRm(cursor, out, mod, reg, rm))
                return 0;
            out.operandSize = cursor.operand16 ? 2 : 4;
            if (!TakeImmediate(cursor, out, opcode == 0x69 ? out.operandSize : 1, true))
                return 0;
            out.resultInRm = false;
            break;
        }
        case 0x6A:
            out.mnemonic = Mnemonic::kPush;
            if (!TakeImmediate(cursor, out, 1, true))
                return 0;
            out.operandSize = 4;
            break;
        case 0x70: case 0x71: case 0x72: case 0x73:
        case 0x74: case 0x75: case 0x76: case 0x77:
        case 0x78: case 0x79: case 0x7A: case 0x7B:
        case 0x7C: case 0x7D: case 0x7E: case 0x7F:
        {
            out.mnemonic = Mnemonic::kJcc;
            out.condition = static_cast<Condition>(opcode & 0x0F);
            uint8_t displacement = 0;
            if (!cursor.Take(displacement))
                return 0;
            out.relative = static_cast<int8_t>(displacement);
            break;
        }
        case 0x80: case 0x81: case 0x82: case 0x83:
        {
            uint8_t mod = 0, reg = 0, rm = 0;
            if (!DecodeModRm(cursor, out, mod, reg, rm))
                return 0;
            out.mnemonic = ArithmeticMnemonic(reg);
            out.operandSize = (opcode == 0x80 || opcode == 0x82) ? 1 : (cursor.operand16 ? 2 : 4);
            if (!TakeImmediate(cursor, out, (opcode == 0x81) ? static_cast<uint8_t>(out.operandSize) : 1, true))
                return 0;
            out.resultInRm = true;
            break;
        }
        case 0x84: case 0x85:
        {
            uint8_t mod = 0, reg = 0, rm = 0;
            out.mnemonic = Mnemonic::kTest;
            if (!DecodeModRm(cursor, out, mod, reg, rm))
                return 0;
            out.operandSize = (opcode == 0x84) ? 1 : (cursor.operand16 ? 2 : 4);
            break;
        }
        case 0x86: case 0x87:
        {
            uint8_t mod = 0, reg = 0, rm = 0;
            out.mnemonic = Mnemonic::kXchg;
            if (!DecodeModRm(cursor, out, mod, reg, rm))
                return 0;
            out.operandSize = (opcode == 0x86) ? 1 : (cursor.operand16 ? 2 : 4);
            break;
        }
        case 0x88: case 0x89: case 0x8A: case 0x8B:
        {
            uint8_t mod = 0, reg = 0, rm = 0;
            out.mnemonic = Mnemonic::kMov;
            if (!DecodeModRm(cursor, out, mod, reg, rm))
                return 0;
            out.operandSize = (opcode == 0x88 || opcode == 0x8A) ? 1 : (cursor.operand16 ? 2 : 4);
            out.resultInRm = (opcode == 0x88 || opcode == 0x89);
            break;
        }
        case 0x8C: case 0x8E:
        {
            // mov r/m, sreg: not used by the game image, but the length must be
            // right so the scanner does not desynchronise.
            uint8_t mod = 0, regField = 0, rm = 0;
            if (!DecodeModRm(cursor, out, mod, regField, rm))
                return 0;
            out.mnemonic = Mnemonic::kInvalid;
            break;
        }
        case 0x8D:
        {
            uint8_t mod = 0, reg = 0, rm = 0;
            if (!DecodeModRm(cursor, out, mod, reg, rm))
                return 0;
            if (!out.rmIsMemory)
                return 0;
            out.mnemonic = Mnemonic::kLea;
            out.operandSize = cursor.operand16 ? 2 : 4;
            out.resultInRm = false;
            break;
        }
        case 0x8F:
        {
            uint8_t mod = 0, reg = 0, rm = 0;
            if (!DecodeModRm(cursor, out, mod, reg, rm))
                return 0;
            out.mnemonic = Mnemonic::kPop;
            out.operandSize = cursor.operand16 ? 2 : 4;
            out.resultInRm = true;
            break;
        }
        case 0x90:
            out.mnemonic = Mnemonic::kNop;
            break;
        case 0x91: case 0x92: case 0x93:
        case 0x94: case 0x95: case 0x96: case 0x97:
            out.mnemonic = Mnemonic::kXchg;
            out.rmReg = static_cast<uint8_t>(opcode & 7);
            out.regReg = kEax;
            out.exchangeAccumulator = true;
            out.operandSize = cursor.operand16 ? 2 : 4;
            break;
        case 0x98:
            out.mnemonic = cursor.operand16 ? Mnemonic::kCbw : Mnemonic::kCwde;
            break;
        case 0x99:
            out.mnemonic = cursor.operand16 ? Mnemonic::kCwd : Mnemonic::kCdq;
            break;
        case 0x9B:
            out.mnemonic = Mnemonic::kWait;
            break;
        case 0x9C:
            out.mnemonic = Mnemonic::kPushf;
            break;
        case 0x9D:
            out.mnemonic = Mnemonic::kPopf;
            break;
        case 0x9E:
            out.mnemonic = Mnemonic::kSahf;
            break;
        case 0x9F:
            out.mnemonic = Mnemonic::kLahf;
            break;
        case 0xA0: case 0xA1: case 0xA2: case 0xA3:
        {
            // mov al/eax, moffs / mov moffs, al/eax: an absolute-address move.
            // The 0x67 prefix would make the offset 16 bits; the image never
            // uses 16-bit addressing, so that form stays unsupported.
            if (cursor.address16)
                return 0;
            uint32_t offset = 0;
            if (!cursor.Take32(offset))
                return 0;
            out.mnemonic = Mnemonic::kMov;
            out.operandSize = (opcode == 0xA0 || opcode == 0xA2)
                                  ? 1
                                  : (cursor.operand16 ? 2 : 4);
            out.rm.valid = true;
            out.rm.hasBase = false;
            out.rm.hasIndex = false;
            out.rm.disp = static_cast<int32_t>(offset);
            out.rm.segment = cursor.segment;
            out.rmIsMemory = true;
            out.regReg = kEax;
            out.resultInRm = (opcode == 0xA2 || opcode == 0xA3);
            break;
        }
        case 0xA4: case 0xA5:
            out.mnemonic = Mnemonic::kMovs;
            out.operandSize = (opcode == 0xA4) ? 1 : (cursor.operand16 ? 2 : 4);
            out.rm.segment = cursor.segment; // source segment override
            break;
        case 0xA6: case 0xA7:
            out.mnemonic = Mnemonic::kCmps;
            out.operandSize = (opcode == 0xA6) ? 1 : (cursor.operand16 ? 2 : 4);
            out.rm.segment = cursor.segment;
            break;
        case 0xA8: case 0xA9:
            out.mnemonic = Mnemonic::kTest;
            out.operandSize = (opcode == 0xA8) ? 1 : (cursor.operand16 ? 2 : 4);
            out.accumulatorImmediate = true;
            if (!TakeImmediate(cursor, out, out.operandSize, true))
                return 0;
            break;
        case 0xAA: case 0xAB:
            out.mnemonic = Mnemonic::kStos;
            out.operandSize = (opcode == 0xAA) ? 1 : (cursor.operand16 ? 2 : 4);
            break;
        case 0xAC: case 0xAD:
            out.mnemonic = Mnemonic::kLods;
            out.operandSize = (opcode == 0xAC) ? 1 : (cursor.operand16 ? 2 : 4);
            out.rm.segment = cursor.segment;
            break;
        case 0xAE: case 0xAF:
            out.mnemonic = Mnemonic::kScas;
            out.operandSize = (opcode == 0xAE) ? 1 : (cursor.operand16 ? 2 : 4);
            break;
        case 0xB0: case 0xB1: case 0xB2: case 0xB3:
        case 0xB4: case 0xB5: case 0xB6: case 0xB7:
            out.mnemonic = Mnemonic::kMov;
            out.operandSize = 1;
            out.rmReg = static_cast<uint8_t>(opcode & 7);
            out.resultInRm = true;
            if (!TakeImmediate(cursor, out, 1, false))
                return 0;
            break;
        case 0xB8: case 0xB9: case 0xBA: case 0xBB:
        case 0xBC: case 0xBD: case 0xBE: case 0xBF:
            out.mnemonic = Mnemonic::kMov;
            out.operandSize = cursor.operand16 ? 2 : 4;
            out.rmReg = static_cast<uint8_t>(opcode & 7);
            out.resultInRm = true;
            if (!TakeImmediate(cursor, out, out.operandSize, false))
                return 0;
            break;
        case 0xC0: case 0xC1: case 0xD0: case 0xD1:
        case 0xD2: case 0xD3:
        {
            uint8_t mod = 0, reg = 0, rm = 0;
            if (!DecodeModRm(cursor, out, mod, reg, rm))
                return 0;
            out.mnemonic = ShiftMnemonic(reg);
            out.operandSize = (opcode == 0xC0 || opcode == 0xD0 || opcode == 0xD2) ? 1
                            : (cursor.operand16 ? 2 : 4);
            if (opcode == 0xC0 || opcode == 0xC1)
            {
                if (!TakeImmediate(cursor, out, 1, false))
                    return 0;
            }
            else
            {
                // 0xD0/0xD1 are the implicit "shift by one" encodings.
                out.shiftByCl = (opcode == 0xD2 || opcode == 0xD3);
                if (opcode == 0xD0 || opcode == 0xD1)
                    out.immediateU = 1;
            }
            out.resultInRm = true;
            break;
        }
        case 0xC2:
        {
            out.mnemonic = Mnemonic::kRet;
            uint16_t imm = 0;
            if (!cursor.Take16(imm))
                return 0;
            out.immediateU = imm;
            out.hasImmediate = true;
            break;
        }
        case 0xC3:
            out.mnemonic = Mnemonic::kRet;
            break;
        case 0xC6: case 0xC7:
        {
            uint8_t mod = 0, reg = 0, rm = 0;
            if (!DecodeModRm(cursor, out, mod, reg, rm))
                return 0;
            out.mnemonic = Mnemonic::kMov;
            out.operandSize = (opcode == 0xC6) ? 1 : (cursor.operand16 ? 2 : 4);
            if (!TakeImmediate(cursor, out, (opcode == 0xC6) ? 1 : out.operandSize, true))
                return 0;
            out.resultInRm = true;
            break;
        }
        case 0xC8:
        {
            out.mnemonic = Mnemonic::kEnter;
            uint16_t frame = 0;
            uint8_t level = 0;
            if (!cursor.Take16(frame) || !cursor.Take(level))
                return 0;
            out.immediateU = frame;
            out.hasImmediate = true;
            out.group = level;
            break;
        }
        case 0xC9:
            out.mnemonic = Mnemonic::kLeave;
            break;
        case 0xCC:
            out.mnemonic = Mnemonic::kInt3;
            break;
        case 0xCD:
        {
            out.mnemonic = Mnemonic::kInt;
            uint8_t vector = 0;
            if (!cursor.Take(vector))
                return 0;
            out.immediateU = vector;
            out.hasImmediate = true;
            break;
        }
        case 0xCE:
            out.mnemonic = Mnemonic::kInto;
            break;
        case 0xCF:
            out.mnemonic = Mnemonic::kIret;
            break;
        case 0xD8: case 0xD9: case 0xDA: case 0xDB:
        case 0xDC: case 0xDD: case 0xDE: case 0xDF:
            DecodeX87(cursor, out, opcode);
            out.length = static_cast<uint8_t>(cursor.index);
            return cursor.index;
        case 0xE0: case 0xE1: case 0xE2: case 0xE3:
        {
            uint8_t displacement = 0;
            if (!cursor.Take(displacement))
                return 0;
            out.mnemonic = (opcode == 0xE0) ? Mnemonic::kLoopnz
                          : (opcode == 0xE1) ? Mnemonic::kLoopz
                          : (opcode == 0xE2) ? Mnemonic::kLoop
                          : Mnemonic::kJcc; // jecxz
            if (opcode == 0xE3)
                out.condition = kCondE; // uses ecx == 0, handled by the interpreter
            out.relative = static_cast<int8_t>(displacement);
            break;
        }
        case 0xE8:
        {
            uint32_t displacement = 0;
            if (!cursor.Take32(displacement))
                return 0;
            out.mnemonic = Mnemonic::kCall;
            out.relative = static_cast<int32_t>(displacement);
            break;
        }
        case 0xE9:
        {
            uint32_t displacement = 0;
            if (!cursor.Take32(displacement))
                return 0;
            out.mnemonic = Mnemonic::kJmp;
            out.relative = static_cast<int32_t>(displacement);
            break;
        }
        case 0xEB:
        {
            uint8_t displacement = 0;
            if (!cursor.Take(displacement))
                return 0;
            out.mnemonic = Mnemonic::kJmp;
            out.relative = static_cast<int8_t>(displacement);
            break;
        }
        case 0xF4:
            out.mnemonic = Mnemonic::kHlt;
            break;
        case 0xF5:
            out.mnemonic = Mnemonic::kCmc;
            break;
        case 0xF6: case 0xF7:
        {
            uint8_t mod = 0, reg = 0, rm = 0;
            if (!DecodeModRm(cursor, out, mod, reg, rm))
                return 0;
            out.operandSize = (opcode == 0xF6) ? 1 : (cursor.operand16 ? 2 : 4);
            switch (reg)
            {
            case 0: out.mnemonic = Mnemonic::kTest; break;
            case 2: out.mnemonic = Mnemonic::kNot; break;
            case 3: out.mnemonic = Mnemonic::kNeg; break;
            case 4: out.mnemonic = Mnemonic::kMul; break;
            case 5: out.mnemonic = Mnemonic::kImul; break;
            case 6: out.mnemonic = Mnemonic::kDiv; break;
            case 7: out.mnemonic = Mnemonic::kIdiv; break;
            default: out.mnemonic = Mnemonic::kInvalid; break;
            }
            if (reg == 0 && !TakeImmediate(cursor, out, out.operandSize, true))
                return 0;
            out.resultInRm = true;
            break;
        }
        case 0xF8:
            out.mnemonic = Mnemonic::kClc;
            break;
        case 0xF9:
            out.mnemonic = Mnemonic::kStc;
            break;
        case 0xFA:
            out.mnemonic = Mnemonic::kClc; // cli: IF handling is not modelled
            break;
        case 0xFB:
            out.mnemonic = Mnemonic::kStc; // sti
            break;
        case 0xFC:
            out.mnemonic = Mnemonic::kCld;
            break;
        case 0xFD:
            out.mnemonic = Mnemonic::kStd;
            break;
        case 0xFE:
        {
            uint8_t mod = 0, reg = 0, rm = 0;
            if (!DecodeModRm(cursor, out, mod, reg, rm))
                return 0;
            out.mnemonic = (reg == 0) ? Mnemonic::kInc : (reg == 1) ? Mnemonic::kDec : Mnemonic::kInvalid;
            out.operandSize = 1;
            out.resultInRm = true;
            break;
        }
        case 0xFF:
        {
            uint8_t mod = 0, reg = 0, rm = 0;
            if (!DecodeModRm(cursor, out, mod, reg, rm))
                return 0;
            out.operandSize = cursor.operand16 ? 2 : 4;
            switch (reg)
            {
            case 0: out.mnemonic = Mnemonic::kInc; out.resultInRm = true; break;
            case 1: out.mnemonic = Mnemonic::kDec; out.resultInRm = true; break;
            case 2: out.mnemonic = Mnemonic::kCall; out.resultInRm = true; break;
            case 3: out.mnemonic = Mnemonic::kUnsupportedSse; break; // callf
            case 4: out.mnemonic = Mnemonic::kJmp; out.resultInRm = true; break;
            case 5: out.mnemonic = Mnemonic::kUnsupportedSse; break; // jmpf
            case 6: out.mnemonic = Mnemonic::kPush; out.resultInRm = true; break;
            default: out.mnemonic = Mnemonic::kInvalid; break;
            }
            break;
        }
        default:
            out.mnemonic = Mnemonic::kInvalid;
            break;
        }

        out.length = static_cast<uint8_t>(cursor.index > 255 ? 255 : cursor.index);
        return cursor.index;
    }

    bool IsExecutable(const Instruction& instruction)
    {
        switch (instruction.mnemonic)
        {
        case Mnemonic::kInvalid:
        case Mnemonic::kUnsupportedSse:
        case Mnemonic::kUnsupportedX87:
        case Mnemonic::kIn:
        case Mnemonic::kOut:
        case Mnemonic::kIns:
        case Mnemonic::kOuts:
        case Mnemonic::kDaA:
        case Mnemonic::kDas:
        case Mnemonic::kAaA:
        case Mnemonic::kAaS:
        case Mnemonic::kFstsw:
        case Mnemonic::kBswap:
        case Mnemonic::kCmpps:
        case Mnemonic::kCmpss:
        case Mnemonic::kRcpss:
        case Mnemonic::kRsqrttss:
        case Mnemonic::kCvtss2si:
        case Mnemonic::kLock:
        case Mnemonic::kPrefix:
        case Mnemonic::kCount:
            return false;
        default:
            return true;
        }
    }

    const char* MnemonicName(Mnemonic mnemonic)
    {
        switch (mnemonic)
        {
        case Mnemonic::kInvalid: return "invalid";
        case Mnemonic::kMov: return "mov";
        case Mnemonic::kMovzx: return "movzx";
        case Mnemonic::kMovsx: return "movsx";
        case Mnemonic::kLea: return "lea";
        case Mnemonic::kXchg: return "xchg";
        case Mnemonic::kPush: return "push";
        case Mnemonic::kPop: return "pop";
        case Mnemonic::kPusha: return "pusha";
        case Mnemonic::kPopa: return "popa";
        case Mnemonic::kMovs: return "movs";
        case Mnemonic::kStos: return "stos";
        case Mnemonic::kLods: return "lods";
        case Mnemonic::kCmps: return "cmps";
        case Mnemonic::kScas: return "scas";
        case Mnemonic::kCmov: return "cmov";
        case Mnemonic::kSetcc: return "setcc";
        case Mnemonic::kBswap: return "bswap";
        case Mnemonic::kAdd: return "add";
        case Mnemonic::kOr: return "or";
        case Mnemonic::kAdc: return "adc";
        case Mnemonic::kSbb: return "sbb";
        case Mnemonic::kAnd: return "and";
        case Mnemonic::kSub: return "sub";
        case Mnemonic::kXor: return "xor";
        case Mnemonic::kCmp: return "cmp";
        case Mnemonic::kTest: return "test";
        case Mnemonic::kInc: return "inc";
        case Mnemonic::kDec: return "dec";
        case Mnemonic::kNeg: return "neg";
        case Mnemonic::kNot: return "not";
        case Mnemonic::kMul: return "mul";
        case Mnemonic::kImul: return "imul";
        case Mnemonic::kDiv: return "div";
        case Mnemonic::kIdiv: return "idiv";
        case Mnemonic::kDaA: return "daa";
        case Mnemonic::kDas: return "das";
        case Mnemonic::kAaA: return "aaa";
        case Mnemonic::kAaS: return "aas";
        case Mnemonic::kShl: return "shl";
        case Mnemonic::kShr: return "shr";
        case Mnemonic::kSar: return "sar";
        case Mnemonic::kRol: return "rol";
        case Mnemonic::kRor: return "ror";
        case Mnemonic::kRcl: return "rcl";
        case Mnemonic::kRcr: return "rcr";
        case Mnemonic::kShld: return "shld";
        case Mnemonic::kShrd: return "shrd";
        case Mnemonic::kBt: return "bt";
        case Mnemonic::kBts: return "bts";
        case Mnemonic::kBtr: return "btr";
        case Mnemonic::kBtc: return "btc";
        case Mnemonic::kBsf: return "bsf";
        case Mnemonic::kBsr: return "bsr";
        case Mnemonic::kCall: return "call";
        case Mnemonic::kJmp: return "jmp";
        case Mnemonic::kJcc: return "jcc";
        case Mnemonic::kRet: return "ret";
        case Mnemonic::kLeave: return "leave";
        case Mnemonic::kEnter: return "enter";
        case Mnemonic::kLoop: return "loop";
        case Mnemonic::kLoopz: return "loopz";
        case Mnemonic::kLoopnz: return "loopnz";
        case Mnemonic::kInt3: return "int3";
        case Mnemonic::kInt: return "int";
        case Mnemonic::kInto: return "into";
        case Mnemonic::kIret: return "iret";
        case Mnemonic::kHlt: return "hlt/ud2";
        case Mnemonic::kNop: return "nop";
        case Mnemonic::kPushf: return "pushfd";
        case Mnemonic::kPopf: return "popfd";
        case Mnemonic::kLahf: return "lahf";
        case Mnemonic::kSahf: return "sahf";
        case Mnemonic::kClc: return "clc/sti";
        case Mnemonic::kStc: return "stc/cli";
        case Mnemonic::kCmc: return "cmc";
        case Mnemonic::kCld: return "cld";
        case Mnemonic::kStd: return "std";
        case Mnemonic::kCdq: return "cdq";
        case Mnemonic::kCwde: return "cwde";
        case Mnemonic::kCwd: return "cwd";
        case Mnemonic::kCbw: return "cbw";
        case Mnemonic::kXadd: return "xadd";
        case Mnemonic::kCmpxchg: return "cmpxchg";
        case Mnemonic::kRdtsc: return "rdtsc";
        case Mnemonic::kCpuid: return "cpuid";
        case Mnemonic::kWait: return "wait";
        case Mnemonic::kLock: return "lock";
        case Mnemonic::kIn: return "in";
        case Mnemonic::kOut: return "out";
        case Mnemonic::kIns: return "ins";
        case Mnemonic::kOuts: return "outs";
        case Mnemonic::kPrefix: return "prefix";
        case Mnemonic::kMovss: return "movss";
        case Mnemonic::kMovsd: return "movsd";
        case Mnemonic::kMovaps: return "movaps";
        case Mnemonic::kMovups: return "movups";
        case Mnemonic::kMovapd: return "movapd";
        case Mnemonic::kMovupd: return "movupd";
        case Mnemonic::kMovd: return "movd";
        case Mnemonic::kMovq: return "movq";
        case Mnemonic::kMovlps: return "movlps";
        case Mnemonic::kMovhps: return "movhps";
        case Mnemonic::kAddss: return "addss";
        case Mnemonic::kSubss: return "subss";
        case Mnemonic::kMulss: return "mulss";
        case Mnemonic::kDivss: return "divss";
        case Mnemonic::kMinss: return "minss";
        case Mnemonic::kMaxss: return "maxss";
        case Mnemonic::kSqrtss: return "sqrtss";
        case Mnemonic::kAddsd: return "addsd";
        case Mnemonic::kSubsd: return "subsd";
        case Mnemonic::kMulsd: return "mulsd";
        case Mnemonic::kDivsd: return "divsd";
        case Mnemonic::kMinsd: return "minsd";
        case Mnemonic::kMaxsd: return "maxsd";
        case Mnemonic::kSqrtsd: return "sqrtsd";
        case Mnemonic::kComisd: return "comisd";
        case Mnemonic::kUcomisd: return "ucomisd";
        case Mnemonic::kRcpss: return "rcpss";
        case Mnemonic::kRsqrttss: return "rsqrtss";
        case Mnemonic::kAddps: return "addps";
        case Mnemonic::kSubps: return "subps";
        case Mnemonic::kMulps: return "mulps";
        case Mnemonic::kDivps: return "divps";
        case Mnemonic::kMinps: return "minps";
        case Mnemonic::kMaxps: return "maxps";
        case Mnemonic::kSqrtps: return "sqrtps";
        case Mnemonic::kAndps: return "andps";
        case Mnemonic::kAndnps: return "andnps";
        case Mnemonic::kOrps: return "orps";
        case Mnemonic::kXorps: return "xorps";
        case Mnemonic::kCmpps: return "cmpps";
        case Mnemonic::kCmpss: return "cmpss";
        case Mnemonic::kComiss: return "comiss";
        case Mnemonic::kUcomiss: return "ucomiss";
        case Mnemonic::kShufps: return "shufps";
        case Mnemonic::kUnpcklps: return "unpcklps";
        case Mnemonic::kUnpckhps: return "unpckhps";
        case Mnemonic::kCvtsi2ss: return "cvtsi2ss";
        case Mnemonic::kCvttss2si: return "cvttss2si";
        case Mnemonic::kCvtss2si: return "cvtss2si";
        case Mnemonic::kCvtsi2sd: return "cvtsi2sd";
        case Mnemonic::kCvttsd2si: return "cvttsd2si";
        case Mnemonic::kCvtsd2ss: return "cvtsd2ss";
        case Mnemonic::kCvtss2sd: return "cvtss2sd";
        case Mnemonic::kMovmskps: return "movmskps";
        case Mnemonic::kPxor: return "pxor";
        case Mnemonic::kPand: return "pand";
        case Mnemonic::kPor: return "por";
        case Mnemonic::kPaddd: return "paddd";
        case Mnemonic::kPsubd: return "psubd";
        case Mnemonic::kPmullw: return "pmullw";
        case Mnemonic::kPshufd: return "pshufd";
        case Mnemonic::kMovdqa: return "movdqa";
        case Mnemonic::kMovdqu: return "movdqu";
        case Mnemonic::kPunpckldq: return "punpckldq";
        case Mnemonic::kPcmpeqd: return "pcmpeqd";
        case Mnemonic::kPcmpgtd: return "pcmpgtd";
        case Mnemonic::kPandn: return "pandn";
        case Mnemonic::kEmmS: return "emms";
        case Mnemonic::kPunpcklbw: return "punpcklbw";
        case Mnemonic::kPunpcklwd: return "punpcklwd";
        case Mnemonic::kPunpckhbw: return "punpckhbw";
        case Mnemonic::kPunpckhwd: return "punpckhwd";
        case Mnemonic::kPunpckhdq: return "punpckhdq";
        case Mnemonic::kPunpcklqdq: return "punpcklqdq";
        case Mnemonic::kPunpckhqdq: return "punpckhqdq";
        case Mnemonic::kPacksswb: return "packsswb";
        case Mnemonic::kPackuswb: return "packuswb";
        case Mnemonic::kPackssdw: return "packssdw";
        case Mnemonic::kPcmpeqb: return "pcmpeqb";
        case Mnemonic::kPcmpeqw: return "pcmpeqw";
        case Mnemonic::kPcmpgtb: return "pcmpgtb";
        case Mnemonic::kPcmpgtw: return "pcmpgtw";
        case Mnemonic::kPaddb: return "paddb";
        case Mnemonic::kPaddw: return "paddw";
        case Mnemonic::kPaddq: return "paddq";
        case Mnemonic::kPsubb: return "psubb";
        case Mnemonic::kPsubw: return "psubw";
        case Mnemonic::kPsubq: return "psubq";
        case Mnemonic::kPaddsb: return "paddsb";
        case Mnemonic::kPaddsw: return "paddsw";
        case Mnemonic::kPaddusb: return "paddusb";
        case Mnemonic::kPaddusw: return "paddusw";
        case Mnemonic::kPsubsb: return "psubsb";
        case Mnemonic::kPsubsw: return "psubsw";
        case Mnemonic::kPsubusb: return "psubusb";
        case Mnemonic::kPsubusw: return "psubusw";
        case Mnemonic::kPmulhw: return "pmulhw";
        case Mnemonic::kPmulhuw: return "pmulhuw";
        case Mnemonic::kPmaddwd: return "pmaddwd";
        case Mnemonic::kPmuludq: return "pmuludq";
        case Mnemonic::kPsadbw: return "psadbw";
        case Mnemonic::kPavgb: return "pavgb";
        case Mnemonic::kPavgw: return "pavgw";
        case Mnemonic::kPminub: return "pminub";
        case Mnemonic::kPmaxub: return "pmaxub";
        case Mnemonic::kPminsw: return "pminsw";
        case Mnemonic::kPmaxsw: return "pmaxsw";
        case Mnemonic::kPsllw: return "psllw";
        case Mnemonic::kPslld: return "pslld";
        case Mnemonic::kPsllq: return "psllq";
        case Mnemonic::kPsrlw: return "psrlw";
        case Mnemonic::kPsrld: return "psrld";
        case Mnemonic::kPsrlq: return "psrlq";
        case Mnemonic::kPsraw: return "psraw";
        case Mnemonic::kPsrad: return "psrad";
        case Mnemonic::kPshufw: return "pshufw";
        case Mnemonic::kPmovmskb: return "pmovmskb";
        case Mnemonic::kPinsrw: return "pinsrw";
        case Mnemonic::kPextrw: return "pextrw";
        case Mnemonic::kMovntps: return "movntps";
        case Mnemonic::kMovntq: return "movntq";
        case Mnemonic::kSseFence: return "sse-fence";
        case Mnemonic::kFemms: return "femms";
        case Mnemonic::kPavgusb: return "pavgusb";
        case Mnemonic::kPmulhrw: return "pmulhrw";
        case Mnemonic::kPswapd: return "pswapd";
        case Mnemonic::kPi2fw: return "pi2fw";
        case Mnemonic::kPi2fd: return "pi2fd";
        case Mnemonic::kPf2iw: return "pf2iw";
        case Mnemonic::kPf2id: return "pf2id";
        case Mnemonic::kPfadd: return "pfadd";
        case Mnemonic::kPfsub: return "pfsub";
        case Mnemonic::kPfsubr: return "pfsubr";
        case Mnemonic::kPfmul: return "pfmul";
        case Mnemonic::kPfacc: return "pfacc";
        case Mnemonic::kPfnacc: return "pfnacc";
        case Mnemonic::kPfpnacc: return "pfpnacc";
        case Mnemonic::kPfcmpeq: return "pfcmpeq";
        case Mnemonic::kPfcmpge: return "pfcmpge";
        case Mnemonic::kPfcmpgt: return "pfcmpgt";
        case Mnemonic::kPfmin: return "pfmin";
        case Mnemonic::kPfmax: return "pfmax";
        case Mnemonic::kPfrcp: return "pfrcp";
        case Mnemonic::kPfrsqrt: return "pfrsqrt";
        case Mnemonic::kPfrcpit1: return "pfrcpit1";
        case Mnemonic::kPfrcpit2: return "pfrcpit2";
        case Mnemonic::kPfrsqit1: return "pfrsqit1";
        case Mnemonic::kUnsupportedSse: return "sse?";
        case Mnemonic::kFld: return "fld";
        case Mnemonic::kFst: return "fst";
        case Mnemonic::kFstp: return "fstp";
        case Mnemonic::kFild: return "fild";
        case Mnemonic::kFist: return "fist";
        case Mnemonic::kFistp: return "fistp";
        case Mnemonic::kFadd: return "fadd";
        case Mnemonic::kFsub: return "fsub";
        case Mnemonic::kFsubr: return "fsubr";
        case Mnemonic::kFmul: return "fmul";
        case Mnemonic::kFdiv: return "fdiv";
        case Mnemonic::kFdivr: return "fdivr";
        case Mnemonic::kFchs: return "fchs";
        case Mnemonic::kFabs: return "fabs";
        case Mnemonic::kFsqrt: return "fsqrt";
        case Mnemonic::kFxch: return "fxch";
        case Mnemonic::kFcom: return "fcom";
        case Mnemonic::kFcomp: return "fcomp";
        case Mnemonic::kFucom: return "fucom";
        case Mnemonic::kFucomp: return "fucomp";
        case Mnemonic::kFucompp: return "fucompp";
        case Mnemonic::kFcomi: return "fcomi";
        case Mnemonic::kFcomip: return "fcomip";
        case Mnemonic::kFucomi: return "fucomi";
        case Mnemonic::kFucomip: return "fucomip";
        case Mnemonic::kFldz: return "fldz";
        case Mnemonic::kFld1: return "fld1";
        case Mnemonic::kFldpi: return "fldpi";
        case Mnemonic::kFaddp: return "faddp";
        case Mnemonic::kFsubp: return "fsubp";
        case Mnemonic::kFsubrp: return "fsubrp";
        case Mnemonic::kFmulp: return "fmulp";
        case Mnemonic::kFdivp: return "fdivp";
        case Mnemonic::kFdivrp: return "fdivrp";
        case Mnemonic::kFldcw: return "fldcw";
        case Mnemonic::kFnstcw: return "fnstcw";
        case Mnemonic::kFstcw: return "fstcw";
        case Mnemonic::kFnstsw: return "fnstsw";
        case Mnemonic::kFstsw: return "fstsw";
        case Mnemonic::kFinit: return "finit";
        case Mnemonic::kFninit: return "fninit";
        case Mnemonic::kFfree: return "ffree";
        case Mnemonic::kFstswAx: return "fnstsw ax";
        case Mnemonic::kFsin: return "fsin";
        case Mnemonic::kFcos: return "fcos";
        case Mnemonic::kFsincos: return "fsincos";
        case Mnemonic::kFptan: return "fptan";
        case Mnemonic::kFpatan: return "fpatan";
        case Mnemonic::kF2xm1: return "f2xm1";
        case Mnemonic::kFyl2x: return "fyl2x";
        case Mnemonic::kFprem: return "fprem";
        case Mnemonic::kFnstenv: return "fnstenv";
        case Mnemonic::kFldenv: return "fldenv";
        case Mnemonic::kFsave: return "fsave";
        case Mnemonic::kFrstor: return "frstor";
        case Mnemonic::kFincstp: return "fincstp";
        case Mnemonic::kFdecstp: return "fdecstp";
        case Mnemonic::kFnop: return "fnop";
        case Mnemonic::kFnsave: return "fnsave";
        case Mnemonic::kFcmov: return "fcmov";
        case Mnemonic::kFcompp: return "fcompp";
        case Mnemonic::kFtst: return "ftst";
        case Mnemonic::kFxam: return "fxam";
        case Mnemonic::kFprem1: return "fprem1";
        case Mnemonic::kFxtract: return "fxtract";
        case Mnemonic::kFrndint: return "frndint";
        case Mnemonic::kFscale: return "fscale";
        case Mnemonic::kFyl2xp1: return "fyl2xp1";
        case Mnemonic::kFldl2t: return "fldl2t";
        case Mnemonic::kFldl2e: return "fldl2e";
        case Mnemonic::kFldlg2: return "fldlg2";
        case Mnemonic::kFldln2: return "fldln2";
        case Mnemonic::kFnclex: return "fnclex";
        case Mnemonic::kFiadd: return "fiadd";
        case Mnemonic::kFimul: return "fimul";
        case Mnemonic::kFicom: return "ficom";
        case Mnemonic::kFicomp: return "ficomp";
        case Mnemonic::kFisub: return "fisub";
        case Mnemonic::kFisubr: return "fisubr";
        case Mnemonic::kFidiv: return "fidiv";
        case Mnemonic::kFidivr: return "fidivr";
        case Mnemonic::kFbld: return "fbld";
        case Mnemonic::kFbstp: return "fbstp";
        case Mnemonic::kFisttp: return "fisttp";
        case Mnemonic::kCvtdq2ps: return "cvtdq2ps";
        case Mnemonic::kCvtps2dq: return "cvtps2dq";
        case Mnemonic::kCvttps2dq: return "cvttps2dq";
        case Mnemonic::kCvtps2pd: return "cvtps2pd";
        case Mnemonic::kCvtpd2ps: return "cvtpd2ps";
        case Mnemonic::kCvtps2pi: return "cvtps2pi";
        case Mnemonic::kCvttps2pi: return "cvttps2pi";
        case Mnemonic::kLdmxcsr: return "ldmxcsr";
        case Mnemonic::kStmxcsr: return "stmxcsr";
        case Mnemonic::kUnsupportedX87: return "x87?";
        case Mnemonic::kCount: return "count";
        }
        return "unknown";
    }
}
