#pragma once

// A portable 32-bit x86 guest CPU core.
//
// On an x86 Android device the original game code runs natively: the compat
// layer maps the PE image and jumps to it, and the same-ISA host executes it.
// On arm64 that is impossible, so the guest code has to be decoded and
// interpreted (or translated). This header is the interpreter's contract:
// guest register state, an abstract guest memory, one-instruction stepping and
// a decoder that the interpreter and the coverage scanner share, so the
// scanner cannot report a coverage the interpreter does not actually have.
//
// Deliberately free of host-ISA dependencies: the same translation unit builds
// for x86_64 desktop tests and for arm64-v8a Android.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace tod::guest
{
    // 32-bit general purpose register numbers as encoded in ModRM/opcodes.
    enum RegIndex : uint8_t
    {
        kEax = 0, kEcx = 1, kEdx = 2, kEbx = 3,
        kEsp = 4, kEbp = 5, kEsi = 6, kEdi = 7
    };

    // x86 EFLAGS bits used by the interpreter.
    enum FlagBit : uint32_t
    {
        kCf = 1u << 0,
        kPf = 1u << 2,
        kAf = 1u << 4,
        kZf = 1u << 6,
        kSf = 1u << 7,
        kTf = 1u << 8,
        kIf = 1u << 9,
        kDf = 1u << 10,
        kOf = 1u << 11
    };

    // The six conditition-code families x86 encodes everywhere (Jcc/SETcc/
    // CMOVcc). Values match the low nibble of those opcodes.
    enum Condition : uint8_t
    {
        kCondO = 0, kCondNo, kCondB, kCondAe, kCondE, kCondNe, kCondBe, kCondA,
        kCondS, kCondNs, kCondP, kCondNp, kCondL, kCondGe, kCondLe, kCondG
    };

    struct CpuState
    {
        uint32_t reg[8] = {};
        uint32_t eip = 0;
        uint32_t eflags = 0x202; // IF set, reserved bit 1 set
        uint32_t fsBase = 0;
        uint32_t gsBase = 0;
    };

    // Abstract guest memory. Addresses are 32-bit guest linear addresses; the
    // implementation decides how they map onto the host (the PE image is mapped
    // at its preferred base on both Android ABIs, so for the real game this is
    // a thin wrapper over the mapped image plus the guest heap).
    class Memory
    {
    public:
        virtual ~Memory() = default;
        // Return false on an unmapped/inaccessible access. Bytes touched count
        // is exact: partial accesses are not allowed (the interpreter always
        // asks for whole scalar/vector widths).
        virtual bool Read(uint32_t address, void* out, size_t length) = 0;
        virtual bool Write(uint32_t address, const void* in, size_t length) = 0;
        // True when the range is mapped and readable/writable. Needed for
        // push/ret probing and for the scanner's stack simulation.
        virtual bool IsReadable(uint32_t address, size_t length) = 0;
        virtual bool IsWritable(uint32_t address, size_t length) = 0;
    };

    // A flat RAM implementation for tests and for guest heaps.
    class FlatMemory : public Memory
    {
    public:
        FlatMemory(uint32_t base, size_t size);
        bool Read(uint32_t address, void* out, size_t length) override;
        bool Write(uint32_t address, const void* in, size_t length) override;
        bool IsReadable(uint32_t address, size_t length) override;
        bool IsWritable(uint32_t address, size_t length) override;
        uint8_t* Data() { return storage_.data(); }
        uint32_t Base() const { return base_; }
        size_t Size() const { return storage_.size(); }
    private:
        bool InRange(uint32_t address, size_t length) const;
        uint32_t base_;
        std::vector<uint8_t> storage_;
    };

    // ---------------------------------------------------------------------
    // Decoding
    // ---------------------------------------------------------------------

    // Mnemonic identifiers. The interpreter implements a subset; the scanner
    // reports exactly which ones appear in the shipped image and whether the
    // interpreter can execute them, so coverage is measurable rather than
    // assumed.
    enum class Mnemonic : uint16_t
    {
        kInvalid = 0,
        // data movement
        kMov, kMovzx, kMovsx, kLea, kXchg, kPush, kPop, kPusha, kPopa,
        kMovs, kStos, kLods, kCmps, kScas, kCmov, kSetcc, kBswap,
        // arithmetic / logic
        kAdd, kOr, kAdc, kSbb, kAnd, kSub, kXor, kCmp, kTest, kInc, kDec,
        kNeg, kNot, kMul, kImul, kDiv, kIdiv, kDaA, kDas, kAaA, kAaS,
        kShl, kShr, kSar, kRol, kRor, kRcl, kRcr, kShld, kShrd,
        // bit manipulation
        kBt, kBts, kBtr, kBtc, kBsf, kBsr,
        // control flow
        kCall, kJmp, kJcc, kRet, kLeave, kEnter, kLoop, kLoopz, kLoopnz,
        kInt3, kInt, kInto, kIret, kHlt, kNop,
        // flags / misc
        kPushf, kPopf, kLahf, kSahf, kClc, kStc, kCmc, kCld, kStd,
        kCdq, kCwde, kCwd, kCbw, kXadd, kCmpxchg, kRdtsc, kCpuid,
        kWait, kIn, kOut, kIns, kOuts, kLock, kPrefix,
        // SSE (scalar + packed)
        kMovss, kMovsd, kMovaps, kMovups, kMovapd, kMovupd, kMovd, kMovq,
        kMovlps, kMovhps,
        kAddss, kSubss, kMulss, kDivss, kMinss, kMaxss, kSqrtss, kRcpss,
        kRsqrttss, kAddps, kSubps, kMulps, kDivps, kMinps, kMaxps, kSqrtps,
        kAndps, kAndnps, kOrps, kXorps, kCmpps, kCmpss, kComiss, kUcomiss,
        kShufps, kUnpcklps, kUnpckhps, kCvtsi2ss, kCvttss2si, kCvtss2si,
        kCvtsi2sd, kCvttsd2si, kCvtsd2ss, kCvtss2sd, kMovmskps, kPxor,
        // SSE conversion set and the MXCSR control word.
        kCvtdq2ps, kCvtps2dq, kCvttps2dq, kCvtps2pd, kCvtpd2ps,
        kCvtps2pi, kCvttps2pi, kLdmxcsr, kStmxcsr,
        kAddsd, kSubsd, kMulsd, kDivsd, kMinsd, kMaxsd, kSqrtsd,
        kComisd, kUcomisd,
        kPand, kPor, kPaddd, kPsubd, kPmullw, kPshufd, kMovdqa, kMovdqu,
        kPunpckldq, kPcmpeqd, kPcmpgtd, kPandn, kEmmS, kUnsupportedSse,
        // MMX / SSE2 packed-integer group (same opcodes; the 66 prefix selects
        // the 128-bit XMM form, no prefix the 64-bit MMX form).
        kPunpcklbw, kPunpcklwd, kPunpckhbw, kPunpckhwd, kPunpckhdq,
        kPunpcklqdq, kPunpckhqdq, kPacksswb, kPackuswb, kPackssdw,
        kPcmpeqb, kPcmpeqw, kPcmpgtb, kPcmpgtw,
        kPaddb, kPaddw, kPaddq, kPsubb, kPsubw, kPsubq,
        kPaddsb, kPaddsw, kPaddusb, kPaddusw, kPsubsb, kPsubsw,
        kPsubusb, kPsubusw, kPmulhw, kPmulhuw, kPmaddwd, kPmuludq, kPsadbw,
        kPavgb, kPavgw, kPminub, kPmaxub, kPminsw, kPmaxsw,
        kPsllw, kPslld, kPsllq, kPsrlw, kPsrld, kPsrlq, kPsraw, kPsrad,
        kPshufw, kPmovmskb, kPinsrw, kPextrw,
        kMovntps, kMovntq, kSseFence,
        // 3DNow! (0F 0F / imm8) plus femms (0F 0E). The float forms pair MMX
        // lanes; the "Enhanced" conversions share the same encoding with a
        // different trailing opcode byte.
        kFemms, kPavgusb, kPmulhrw, kPswapd,
        kPi2fw, kPi2fd, kPf2iw, kPf2id,
        kPfadd, kPfsub, kPfsubr, kPfmul, kPfacc, kPfnacc, kPfpnacc,
        kPfcmpeq, kPfcmpge, kPfcmpgt, kPfmin, kPfmax,
        kPfrcp, kPfrsqrt, kPfrcpit1, kPfrcpit2, kPfrsqit1,
        // x87
        kFld, kFst, kFstp, kFild, kFist, kFistp, kFadd, kFsub, kFsubr,
        kFmul, kFdiv, kFdivr, kFchs, kFabs, kFsqrt, kFxch, kFcom, kFcomp,
        kFucom, kFucomp, kFucompp, kFcomi, kFcomip, kFucomi, kFucomip, kFldz, kFld1,
        kFldpi, kFaddp, kFsubp, kFsubrp, kFmulp, kFdivp, kFdivrp, kFldcw,
        kFnstcw, kFstcw, kFnstsw, kFstsw, kFinit, kFninit, kFfree, kFstswAx,
        kFsin, kFcos, kFsincos, kFptan, kFpatan, kF2xm1, kFyl2x, kFprem,
        kFnstenv, kFldenv, kFsave, kFrstor, kFnsave, kFincstp, kFdecstp, kFnop,
        kFcmov,
        kFcompp, kFtst, kFxam, kFprem1, kFxtract, kFrndint, kFscale,
        kFyl2xp1, kFldl2t, kFldl2e, kFldlg2, kFldln2, kFnclex,
        kFiadd, kFimul, kFicom, kFicomp, kFisub, kFisubr, kFidiv, kFidivr,
        kFbld, kFbstp, kFisttp,
        kUnsupportedX87,
        kCount
    };

    const char* MnemonicName(Mnemonic mnemonic);

    // The largest operand the interpreter touches, in bytes.
    constexpr size_t kMaxOperandSize = 16;
    constexpr int kX87Slots = 8;

    struct MemoryOperand
    {
        bool valid = false;
        uint8_t baseReg = 0;      // 0..7
        uint8_t indexReg = 0;     // 0..7
        uint8_t scale = 1;        // 1, 2, 4, 8
        bool hasBase = false;
        bool hasIndex = false;
        int32_t disp = 0;
        uint8_t segment = 0;      // 0 = default, 1 = fs, 2 = gs
        uint32_t addressSize = 32;
    };

    struct Instruction
    {
        Mnemonic mnemonic = Mnemonic::kInvalid;
        uint8_t opcode = 0;        // one-byte opcode (0x0f-prefixed uses 0x0f + second)
        uint8_t secondOpcode = 0;  // 0 when not two-byte
        uint8_t length = 0;        // total instruction length in bytes
        uint8_t operandSize = 0;   // bytes of the primary rm/reg operation
        uint8_t vectorSize = 0;    // bytes for SSE/MMX operations
        uint8_t vectorLane = 0;    // 0 = low qword/dword lane, 1 = high lane
        Condition condition = kCondO;
        bool lockPrefix = false;
        bool repPrefix = false;
        bool repnePrefix = false;
        // ModRM-decoded operands: `rm` is the r/m operand, `reg` the ModRM
        // register field (or an opcode-encoded register).
        MemoryOperand rm;
        MemoryOperand reg;
        uint8_t rmReg = 0;         // GPR index when rm is a register
        uint8_t regReg = 0;        // GPR index when reg is a register
        bool rmIsMemory = false;
        bool regIsMemory = false;
        int32_t immediate = 0;     // sign-extended when the encoding says so
        uint32_t immediateU = 0;
        bool hasImmediate = false;
        int32_t relative = 0;      // branch displacement, already sign-extended
        uint8_t group = 0;         // ModRM.reg extension field (0..7)
        // Encoding-shape flags the interpreter needs to know which operand is
        // the destination and how the immediate/count operand is supplied.
        bool resultInRm = false;         // rm is the destination (for the x87
                                         // register forms: st(i) is the
                                         // destination, i.e. DC/DE/DF groups)
        bool storeBackwards = false;     // SSE 0x11/0x29/0x7F store forms
        bool shiftByCl = false;          // shift count comes from CL
        bool mmx = false;                // operands are MMX registers, 64-bit
        bool gprOperand = false;         // movd/movq r/m side is a general register
        bool shiftImmediate = false;     // packed shift whose count is the imm8
        bool exchangeAccumulator = false; // xchg eax, reg
        bool accumulatorImmediate = false; // short form: eax/al, imm
    };

    // Decodes one instruction from `code`/`size` at `address` (the address is
    // only used for the scanner's reporting). Returns the number of bytes
    // consumed, or 0 when the encoding is not supported. A non-zero return with
    // Instruction::mnemonic == kInvalid means "decoded length, unsupported
    // semantics"; the interpreter refuses to execute those.
    size_t DecodeOne(const uint8_t* code, size_t size, uint32_t address, Instruction& out);

    // True when the interpreter can execute this mnemonic (and any extra
    // constraints the decoder already validated).
    bool IsExecutable(const Instruction& instruction);

    // ---------------------------------------------------------------------
    // Execution
    // ---------------------------------------------------------------------

    // Why a Step returned without necessarily progressing.
    enum class StopReason : uint8_t
    {
        kNone = 0,        // executed one instruction
        kFault,           // guest memory fault or invalid instruction
        kHalt,            // HLT/INT3/UD2 trap requested by the guest
        kImportCall,      // guest entered a Win32 import thunk (engine decides)
        kReturned         // guest executed RET with an empty stack (entry returned)
    };

    struct Trap
    {
        StopReason reason = StopReason::kNone;
        uint32_t address = 0;   // faulting/calling guest address
        uint32_t target = 0;    // call target for kImportCall
        std::string detail;     // human-readable description
    };

    // Hook the engine installs to service guest->host transitions. Called with
    // a fully decoded call/branch target; returning true means "handled, resume
    // guest execution at `resumeEip`" (the engine typically executes the Win32
    // shim and sets the resume address to the return address).
    using ImportHandler = std::function<bool(CpuState& cpu, uint32_t target, uint32_t& resumeEip, Trap& trap)>;

    class Interpreter
    {
    public:
        Interpreter(CpuState& cpu, Memory& memory);

        // Decode + execute exactly one instruction. Returns kNone on success.
        StopReason Step(Trap& trap);

        void SetImportHandler(ImportHandler handler) { importHandler_ = std::move(handler); }

        // Guest stack helpers used by the engine for entry/exit and by tests.
        bool Push32(uint32_t value);
        bool Pop32(uint32_t& value);
        // Extra state kept out of CpuState because the host does not need it.
        struct X87State
        {
            double st[kX87Slots] = {};
            uint16_t control = 0x037f;
            uint16_t status = 0;
            uint16_t tag = 0xffff;
            int top = 0;
        };
        X87State& X87() { return x87_; }
        const X87State& X87() const { return x87_; }
        // Vector register file (SSE): 8 x 128-bit registers on IA-32, plus the
        // eight 64-bit MMX registers. Real hardware aliases MMX onto the x87
        // stack; modelling them separately is equivalent for code that issues
        // EMMS between the two uses, which is what the image's MMX helpers do.
        struct VectorState
        {
            uint8_t xmm[8][16] = {};
            uint8_t mm[8][8] = {};
            // SSE control/status word. Nothing in the interpreter obeys the
            // rounding or exception masks (host doubles already round to
            // nearest), but ldmxcsr/stmxcsr have to round-trip the value.
            uint32_t mxcsr = 0x1F80;
        };
        VectorState& Vectors() { return vectors_; }
        const VectorState& Vectors() const { return vectors_; }

    private:
        bool ReadOperand(const Instruction& instruction, bool useRm, uint32_t& value,
                         uint32_t& address, size_t size, Trap& trap);
        bool WriteOperand(const Instruction& instruction, bool useRm, uint32_t value,
                          uint32_t address, size_t size, Trap& trap);
        bool ResolveAddress(const MemoryOperand& operand, uint32_t& address) const;
        bool ReadBytes(uint32_t address, void* out, size_t size, Trap& trap);
        bool WriteBytes(uint32_t address, const void* in, size_t size, Trap& trap);
        bool ReadVector(const Instruction& instruction, bool useRm, uint8_t* out,
                        size_t size, Trap& trap);
        uint8_t* VectorRegister(const Instruction& instruction, uint8_t index);
        bool ReadPacked(const Instruction& instruction, bool useRm, uint8_t* out,
                        size_t width, Trap& trap);
        bool WritePacked(const Instruction& instruction, bool useRm, const uint8_t* in,
                         size_t width, Trap& trap);
        bool WriteVector(const Instruction& instruction, bool useRm, const uint8_t* in,
                         size_t size, Trap& trap);
        uint32_t ReadReg(uint8_t index, uint8_t size) const;
        void WriteReg(uint8_t index, uint8_t size, uint32_t value);

        CpuState& cpu_;
        Memory& memory_;
        // Address of the instruction currently executing; memory faults report
        // it as the faulting address because eip already points past it.
        uint32_t currentInstruction_ = 0;
        X87State x87_;
        VectorState vectors_;
        ImportHandler importHandler_;
    };

    // Evaluates an x86 condition code against the CPU flags.
    bool EvaluateCondition(Condition condition, uint32_t eflags);
}
