// x86-32 interpreter.
//
// Executes one decoded instruction at a time against a CpuState and an abstract
// Memory. Kept free of host-ISA assumptions: the same code runs on the x86_64
// desktop test binaries and on arm64-v8a Android, which is the point of the A8
// work — on arm64 the guest code cannot be executed natively.
//
// Not implemented yet (reported as faults, and counted by the coverage
// scanner): BCD adjust and the legacy port I/O instructions (in/out/ins/outs),
// which a user-mode image cannot use anyway, plus the reciprocal SSE
// estimates and mmx/xmm byte shuffles (pshufhw/pshuflw, psrldq/pslldq).

#include "guest_x86.h"

#include <atomic>
#include <cmath>
#include <cstring>
#include <limits>
#include <type_traits>

namespace tod::guest
{
    namespace
    {
        constexpr uint32_t kMask32 = 0xFFFFFFFFu;

        uint32_t WidthMask(uint8_t size)
        {
            switch (size)
            {
            case 1: return 0xFFu;
            case 2: return 0xFFFFu;
            default: return kMask32;
            }
        }

        uint32_t SignBit(uint8_t size)
        {
            return 1u << ((size * 8) - 1);
        }

        void SetFlag(CpuState& cpu, uint32_t bit, bool value)
        {
            if (value)
                cpu.eflags |= bit;
            else
                cpu.eflags &= ~bit;
        }

        bool Flag(const CpuState& cpu, uint32_t bit) { return (cpu.eflags & bit) != 0; }

        void SetParityZeroSign(CpuState& cpu, uint32_t result, uint8_t size)
        {
            result &= WidthMask(size);
            const auto low = static_cast<uint8_t>(result & 0xFF);
            uint8_t bits = 0;
            for (int i = 0; i < 8; ++i)
                bits = static_cast<uint8_t>(bits + ((low >> i) & 1));
            SetFlag(cpu, kPf, (bits & 1) == 0);
            SetFlag(cpu, kZf, result == 0);
            SetFlag(cpu, kSf, (result & SignBit(size)) != 0);
        }

        uint32_t DoAdd(CpuState& cpu, uint32_t lhs, uint32_t rhs, uint8_t size, bool carry = false)
        {
            const uint32_t mask = WidthMask(size);
            const uint32_t a = lhs & mask;
            const uint32_t b = rhs & mask;
            const uint64_t sum = static_cast<uint64_t>(a) + b + (carry ? 1u : 0u);
            const uint32_t result = static_cast<uint32_t>(sum) & mask;
            SetFlag(cpu, kCf, (sum >> (size * 8)) != 0);
            SetFlag(cpu, kOf, (((a ^ result) & (b ^ result)) & SignBit(size)) != 0);
            SetFlag(cpu, kAf, ((a ^ b ^ result) & 0x10) != 0);
            SetParityZeroSign(cpu, result, size);
            return result;
        }

        uint32_t DoSub(CpuState& cpu, uint32_t lhs, uint32_t rhs, uint8_t size, bool borrow = false)
        {
            const uint32_t mask = WidthMask(size);
            const uint32_t a = lhs & mask;
            const uint32_t b = rhs & mask;
            const uint64_t diff = static_cast<uint64_t>(a) - b - (borrow ? 1u : 0u);
            const uint32_t result = static_cast<uint32_t>(diff) & mask;
            SetFlag(cpu, kCf, static_cast<uint32_t>(a) < static_cast<uint32_t>(b + (borrow ? 1 : 0)));
            SetFlag(cpu, kOf, (((a ^ b) & (a ^ result)) & SignBit(size)) != 0);
            SetFlag(cpu, kAf, ((a ^ b ^ result) & 0x10) != 0);
            SetParityZeroSign(cpu, result, size);
            return result;
        }

        void SetLogicFlags(CpuState& cpu, uint32_t result, uint8_t size)
        {
            SetFlag(cpu, kCf, false);
            SetFlag(cpu, kOf, false);
            SetParityZeroSign(cpu, result, size);
        }

        float BitsToFloat(uint32_t bits)
        {
            float value = 0.0f;
            std::memcpy(&value, &bits, sizeof(value));
            return value;
        }

        uint32_t FloatToBits(float value)
        {
            uint32_t bits = 0;
            std::memcpy(&bits, &value, sizeof(bits));
            return bits;
        }

        // ------------------------------------------------------------------
        // 80-bit x87 extended-precision conversion. The host `long double` is
        // 80-bit on x86 but 128-bit IEEE quad on arm64, so a memcpy between the
        // guest image and a host long double is only correct on x86. Assembling
        // the fields explicitly keeps the core host independent.
        // ------------------------------------------------------------------
        double ExtendedToDouble(const uint8_t in[10])
        {
            uint64_t significand = 0;
            for (int i = 0; i < 8; ++i)
                significand |= static_cast<uint64_t>(in[i]) << (8 * i);
            const uint16_t signExponent = static_cast<uint16_t>(in[8] | (in[9] << 8));
            const bool negative = (signExponent & 0x8000u) != 0;
            const int exponent = signExponent & 0x7FFFu;

            uint64_t bits = 0;
            if (exponent == 0x7FFF)
            {
                bits = 0x7FF0000000000000ull;
                if (significand != 0x8000000000000000ull) // NaN, not infinity
                    bits |= 0x0008000000000000ull | ((significand >> 11) & 0xFFFFFFFFFFFFFull);
            }
            else if (exponent != 0 || significand != 0)
            {
                // Normal: significand * 2^(exponent-16383-63). The subnormal
                // and pseudo-denormal forms (exponent == 0) use the smallest
                // extended exponent, which is what ldexp below computes.
                const int scale = (exponent == 0 ? 1 : exponent) - 16383 - 63;
                const double magnitude = std::ldexp(static_cast<double>(significand), scale);
                std::memcpy(&bits, &magnitude, 8);
            }
            if (negative)
                bits |= 0x8000000000000000ull;
            double value = 0.0;
            std::memcpy(&value, &bits, 8);
            return value;
        }

        void DoubleToExtended(double value, uint8_t out[10])
        {
            uint64_t bits = 0;
            std::memcpy(&bits, &value, 8);
            const bool negative = (bits >> 63) != 0;
            const int biased = static_cast<int>((bits >> 52) & 0x7FF);
            const uint64_t fraction = bits & 0xFFFFFFFFFFFFFull;

            uint64_t significand = 0;
            uint16_t signExponent = 0;
            if (biased == 0x7FF)
            {
                signExponent = 0x7FFF;
                significand = fraction ? (0x8000000000000000ull | (fraction << 11))
                                       : 0x8000000000000000ull;
            }
            else if (biased != 0 || fraction != 0)
            {
                int exponent = 0;
                // frexp keeps the value exact: the mantissa carries at most 53
                // bits, so scaling it by 2^64 into a uint64 loses nothing.
                const double mantissa = std::frexp(std::fabs(value), &exponent);
                significand = static_cast<uint64_t>(std::ldexp(mantissa, 64));
                signExponent = static_cast<uint16_t>(exponent - 1 + 16383);
            }
            if (negative)
                signExponent |= 0x8000u;
            for (int i = 0; i < 8; ++i)
                out[i] = static_cast<uint8_t>((significand >> (8 * i)) & 0xFF);
            out[8] = static_cast<uint8_t>(signExponent & 0xFF);
            out[9] = static_cast<uint8_t>(signExponent >> 8);
        }

        // 18 packed BCD digits plus a sign byte, as used by fbld/fbstp.
        double BcdToDouble(const uint8_t in[10])
        {
            double value = 0.0;
            for (int i = 8; i >= 0; --i)
            {
                const int low = in[i] & 0x0F;
                const int high = (in[i] >> 4) & 0x0F;
                value = value * 100.0 + (high * 10 + low);
            }
            return (in[9] & 0x80) ? -value : value;
        }

        void DoubleToBcd(double value, uint8_t out[10])
        {
            std::memset(out, 0, 10);
            const bool negative = value < 0.0;
            if (negative)
                value = -value;
            // fbstp writes 18 digits, truncating toward zero.
            double remaining = std::trunc(value);
            for (int i = 0; i < 9; ++i)
            {
                const double chunk = std::fmod(remaining, 100.0);
                remaining = (remaining - chunk) / 100.0;
                const int pair = static_cast<int>(chunk);
                out[i] = static_cast<uint8_t>(((pair / 10) << 4) | (pair % 10));
            }
            if (negative)
                out[9] |= 0x80;
        }

        // ------------------------------------------------------------------
        // Packed-integer helpers (MMX/SSE2). Every operation works on a byte
        // buffer as wide as the operand (8 bytes for an MMX register, 16 for
        // an XMM register), so one implementation serves both encodings.
        // ------------------------------------------------------------------
        template <typename T>
        T LoadPacked(const uint8_t* bytes)
        {
            T value;
            std::memcpy(&value, bytes, sizeof(T));
            return value;
        }

        template <typename T>
        void StorePacked(uint8_t* bytes, T value)
        {
            std::memcpy(bytes, &value, sizeof(T));
        }

        // Clamps to the range of T; used for the saturating adds/subtracts and
        // for packss*/packus*.
        template <typename T, typename Wide>
        T SaturateSigned(const Wide value)
        {
            const Wide minimum = static_cast<Wide>(std::numeric_limits<T>::min());
            const Wide maximum = static_cast<Wide>(std::numeric_limits<T>::max());
            if (value < minimum)
                return std::numeric_limits<T>::min();
            if (value > maximum)
                return std::numeric_limits<T>::max();
            return static_cast<T>(value);
        }

        // punpck*: interleaves the low or high halves of both operands.
        void InterleavePacked(const uint8_t* lhs, const uint8_t* rhs, uint8_t* result,
                              size_t width, size_t element, bool high)
        {
            const size_t count = width / 2 / element;
            const size_t offset = high ? width / 2 : 0;
            for (size_t i = 0; i < count; ++i)
            {
                std::memcpy(result + i * element * 2, lhs + offset + i * element, element);
                std::memcpy(result + i * element * 2 + element, rhs + offset + i * element,
                            element);
            }
        }

        // packsswb/packuswb/packssdw: saturating narrowing of both operands.
        template <typename To, typename From>
        void PackPacked(const uint8_t* lhs, const uint8_t* rhs, uint8_t* result, size_t width)
        {
            const size_t half = width / 2 / sizeof(To);
            for (size_t i = 0; i < half; ++i)
            {
                StorePacked<To>(result + i * sizeof(To),
                                SaturateSigned<To, From>(LoadPacked<From>(lhs + i * sizeof(From))));
                StorePacked<To>(result + (half + i) * sizeof(To),
                                SaturateSigned<To, From>(LoadPacked<From>(rhs + i * sizeof(From))));
            }
        }

        // psll*/psrl*/psra*: kind 0 = logical left, 1 = logical right,
        // 2 = arithmetic right.
        template <typename T>
        void ShiftPacked(uint8_t* values, size_t width, unsigned count, int kind)
        {
            using Unsigned = typename std::make_unsigned<T>::type;
            constexpr unsigned kBits = static_cast<unsigned>(sizeof(T) * 8);
            for (size_t i = 0; i < width; i += sizeof(T))
            {
                const T value = LoadPacked<T>(values + i);
                T shifted = 0;
                if (count >= kBits)
                    shifted = (kind == 2 && value < 0) ? static_cast<T>(-1) : static_cast<T>(0);
                else if (kind == 0)
                    shifted = static_cast<T>(static_cast<Unsigned>(value) << count);
                else if (kind == 1)
                    shifted = static_cast<T>(static_cast<Unsigned>(value) >> count);
                else
                    shifted = static_cast<T>(value >> count);
                StorePacked<T>(values + i, shifted);
            }
        }

        void ApplyPackedShift(Mnemonic mnemonic, uint8_t* values, size_t width, unsigned count)
        {
            switch (mnemonic)
            {
            case Mnemonic::kPsllw: ShiftPacked<uint16_t>(values, width, count, 0); break;
            case Mnemonic::kPsrlw: ShiftPacked<uint16_t>(values, width, count, 1); break;
            case Mnemonic::kPsraw: ShiftPacked<int16_t>(values, width, count, 2); break;
            case Mnemonic::kPslld: ShiftPacked<uint32_t>(values, width, count, 0); break;
            case Mnemonic::kPsrld: ShiftPacked<uint32_t>(values, width, count, 1); break;
            case Mnemonic::kPsrad: ShiftPacked<int32_t>(values, width, count, 2); break;
            case Mnemonic::kPsllq: ShiftPacked<uint64_t>(values, width, count, 0); break;
            case Mnemonic::kPsrlq: ShiftPacked<uint64_t>(values, width, count, 1); break;
            default: break;
            }
        }

        // Executes one packed-integer operation: reads lhs/rhs, writes result.
        // Returns false for the mnemonics handled directly by Step (shifts,
        // shuffles, mask extraction, ...).
        bool ExecutePacked(Mnemonic mnemonic, const uint8_t* lhs, const uint8_t* rhs,
                           uint8_t* result, size_t width)
        {
            switch (mnemonic)
            {
            case Mnemonic::kPaddb: case Mnemonic::kPsubb:
                for (size_t i = 0; i < width; ++i)
                    result[i] = static_cast<uint8_t>(mnemonic == Mnemonic::kPaddb
                                                         ? lhs[i] + rhs[i]
                                                         : lhs[i] - rhs[i]);
                return true;
            case Mnemonic::kPaddw: case Mnemonic::kPsubw:
                for (size_t i = 0; i < width; i += 2)
                {
                    const uint16_t a = LoadPacked<uint16_t>(lhs + i);
                    const uint16_t b = LoadPacked<uint16_t>(rhs + i);
                    StorePacked<uint16_t>(result + i, static_cast<uint16_t>(
                        mnemonic == Mnemonic::kPaddw ? a + b : a - b));
                }
                return true;
            case Mnemonic::kPaddd: case Mnemonic::kPsubd:
                for (size_t i = 0; i < width; i += 4)
                {
                    const uint32_t a = LoadPacked<uint32_t>(lhs + i);
                    const uint32_t b = LoadPacked<uint32_t>(rhs + i);
                    StorePacked<uint32_t>(result + i, mnemonic == Mnemonic::kPaddd ? a + b : a - b);
                }
                return true;
            case Mnemonic::kPaddq: case Mnemonic::kPsubq:
                for (size_t i = 0; i < width; i += 8)
                {
                    const uint64_t a = LoadPacked<uint64_t>(lhs + i);
                    const uint64_t b = LoadPacked<uint64_t>(rhs + i);
                    StorePacked<uint64_t>(result + i, mnemonic == Mnemonic::kPaddq ? a + b : a - b);
                }
                return true;
            case Mnemonic::kPaddsb: case Mnemonic::kPsubsb:
                for (size_t i = 0; i < width; ++i)
                {
                    const int a = static_cast<int8_t>(lhs[i]);
                    const int b = static_cast<int8_t>(rhs[i]);
                    result[i] = static_cast<uint8_t>(
                        SaturateSigned<int8_t, int>(mnemonic == Mnemonic::kPaddsb ? a + b : a - b));
                }
                return true;
            case Mnemonic::kPaddsw: case Mnemonic::kPsubsw:
                for (size_t i = 0; i < width; i += 2)
                {
                    const int a = LoadPacked<int16_t>(lhs + i);
                    const int b = LoadPacked<int16_t>(rhs + i);
                    StorePacked<int16_t>(result + i,
                                         SaturateSigned<int16_t, int>(mnemonic == Mnemonic::kPaddsw
                                                                          ? a + b : a - b));
                }
                return true;
            case Mnemonic::kPaddusb: case Mnemonic::kPsubusb:
                for (size_t i = 0; i < width; ++i)
                {
                    const int a = lhs[i];
                    const int b = rhs[i];
                    result[i] = static_cast<uint8_t>(
                        SaturateSigned<uint8_t, int>(mnemonic == Mnemonic::kPaddusb ? a + b : a - b));
                }
                return true;
            case Mnemonic::kPaddusw: case Mnemonic::kPsubusw:
                for (size_t i = 0; i < width; i += 2)
                {
                    const int a = LoadPacked<uint16_t>(lhs + i);
                    const int b = LoadPacked<uint16_t>(rhs + i);
                    StorePacked<uint16_t>(result + i,
                                          SaturateSigned<uint16_t, int>(mnemonic == Mnemonic::kPaddusw
                                                                            ? a + b : a - b));
                }
                return true;
            case Mnemonic::kPavgb:
                for (size_t i = 0; i < width; ++i)
                    result[i] = static_cast<uint8_t>((static_cast<unsigned>(lhs[i]) + rhs[i] + 1) / 2);
                return true;
            case Mnemonic::kPavgw:
                for (size_t i = 0; i < width; i += 2)
                    StorePacked<uint16_t>(result + i, static_cast<uint16_t>(
                        (static_cast<unsigned>(LoadPacked<uint16_t>(lhs + i)) +
                         LoadPacked<uint16_t>(rhs + i) + 1) / 2));
                return true;
            case Mnemonic::kPminub: case Mnemonic::kPmaxub:
                for (size_t i = 0; i < width; ++i)
                    result[i] = mnemonic == Mnemonic::kPminub
                                    ? (lhs[i] < rhs[i] ? lhs[i] : rhs[i])
                                    : (lhs[i] > rhs[i] ? lhs[i] : rhs[i]);
                return true;
            case Mnemonic::kPminsw: case Mnemonic::kPmaxsw:
                for (size_t i = 0; i < width; i += 2)
                {
                    const int16_t a = LoadPacked<int16_t>(lhs + i);
                    const int16_t b = LoadPacked<int16_t>(rhs + i);
                    StorePacked<int16_t>(result + i, mnemonic == Mnemonic::kPminsw
                                                        ? (a < b ? a : b)
                                                        : (a > b ? a : b));
                }
                return true;
            case Mnemonic::kPcmpeqb: case Mnemonic::kPcmpgtb:
                for (size_t i = 0; i < width; ++i)
                {
                    const bool matched = mnemonic == Mnemonic::kPcmpeqb
                                             ? lhs[i] == rhs[i]
                                             : static_cast<int8_t>(lhs[i]) > static_cast<int8_t>(rhs[i]);
                    result[i] = matched ? 0xFF : 0x00;
                }
                return true;
            case Mnemonic::kPcmpeqw: case Mnemonic::kPcmpgtw:
                for (size_t i = 0; i < width; i += 2)
                {
                    const int16_t a = LoadPacked<int16_t>(lhs + i);
                    const int16_t b = LoadPacked<int16_t>(rhs + i);
                    const bool matched = mnemonic == Mnemonic::kPcmpeqw ? a == b : a > b;
                    StorePacked<uint16_t>(result + i, matched ? 0xFFFF : 0x0000);
                }
                return true;
            case Mnemonic::kPcmpeqd: case Mnemonic::kPcmpgtd:
                for (size_t i = 0; i < width; i += 4)
                {
                    const int32_t a = LoadPacked<int32_t>(lhs + i);
                    const int32_t b = LoadPacked<int32_t>(rhs + i);
                    const bool matched = mnemonic == Mnemonic::kPcmpeqd ? a == b : a > b;
                    StorePacked<uint32_t>(result + i, matched ? 0xFFFFFFFFu : 0u);
                }
                return true;
            case Mnemonic::kPand: case Mnemonic::kPandn:
            case Mnemonic::kPor: case Mnemonic::kPxor:
                for (size_t i = 0; i < width; ++i)
                {
                    switch (mnemonic)
                    {
                    case Mnemonic::kPand: result[i] = static_cast<uint8_t>(lhs[i] & rhs[i]); break;
                    case Mnemonic::kPandn:
                        result[i] = static_cast<uint8_t>(~lhs[i] & rhs[i]);
                        break;
                    case Mnemonic::kPor: result[i] = static_cast<uint8_t>(lhs[i] | rhs[i]); break;
                    default: result[i] = static_cast<uint8_t>(lhs[i] ^ rhs[i]); break;
                    }
                }
                return true;
            case Mnemonic::kPmullw:
                for (size_t i = 0; i < width; i += 2)
                {
                    const int32_t product = static_cast<int32_t>(LoadPacked<int16_t>(lhs + i)) *
                                            LoadPacked<int16_t>(rhs + i);
                    StorePacked<int16_t>(result + i, static_cast<int16_t>(product));
                }
                return true;
            case Mnemonic::kPmulhw:
                for (size_t i = 0; i < width; i += 2)
                {
                    const int32_t product = static_cast<int32_t>(LoadPacked<int16_t>(lhs + i)) *
                                            LoadPacked<int16_t>(rhs + i);
                    StorePacked<int16_t>(result + i, static_cast<int16_t>(product >> 16));
                }
                return true;
            case Mnemonic::kPmulhuw:
                for (size_t i = 0; i < width; i += 2)
                {
                    const uint32_t product = static_cast<uint32_t>(LoadPacked<uint16_t>(lhs + i)) *
                                             LoadPacked<uint16_t>(rhs + i);
                    StorePacked<uint16_t>(result + i, static_cast<uint16_t>(product >> 16));
                }
                return true;
            case Mnemonic::kPmuludq:
                // Multiplies the low dword of each 64-bit lane into a full
                // 64-bit product.
                for (size_t i = 0; i < width; i += 8)
                    StorePacked<uint64_t>(result + i,
                                          static_cast<uint64_t>(LoadPacked<uint32_t>(lhs + i)) *
                                              LoadPacked<uint32_t>(rhs + i));
                return true;
            case Mnemonic::kPmaddwd:
                for (size_t i = 0; i < width; i += 4)
                {
                    const int32_t sum = static_cast<int32_t>(LoadPacked<int16_t>(lhs + i)) *
                                            LoadPacked<int16_t>(rhs + i) +
                                        static_cast<int32_t>(LoadPacked<int16_t>(lhs + i + 2)) *
                                            LoadPacked<int16_t>(rhs + i + 2);
                    StorePacked<int32_t>(result + i, sum);
                }
                return true;
            case Mnemonic::kPsadbw:
                // Sum of absolute byte differences per 64-bit lane, written to
                // the lane's low word with the rest zeroed.
                for (size_t lane = 0; lane < width; lane += 8)
                {
                    uint32_t sum = 0;
                    for (size_t i = 0; i < 8; ++i)
                        sum += static_cast<uint32_t>(std::abs(static_cast<int>(lhs[lane + i]) -
                                                              static_cast<int>(rhs[lane + i])));
                    uint8_t laneBytes[8] = {};
                    StorePacked<uint16_t>(laneBytes, static_cast<uint16_t>(sum));
                    std::memcpy(result + lane, laneBytes, 8);
                }
                return true;
            case Mnemonic::kPunpcklbw: InterleavePacked(lhs, rhs, result, width, 1, false); return true;
            case Mnemonic::kPunpcklwd: InterleavePacked(lhs, rhs, result, width, 2, false); return true;
            case Mnemonic::kPunpckldq: InterleavePacked(lhs, rhs, result, width, 4, false); return true;
            case Mnemonic::kPunpcklqdq: InterleavePacked(lhs, rhs, result, width, 8, false); return true;
            case Mnemonic::kPunpckhbw: InterleavePacked(lhs, rhs, result, width, 1, true); return true;
            case Mnemonic::kPunpckhwd: InterleavePacked(lhs, rhs, result, width, 2, true); return true;
            case Mnemonic::kPunpckhdq: InterleavePacked(lhs, rhs, result, width, 4, true); return true;
            case Mnemonic::kPunpckhqdq: InterleavePacked(lhs, rhs, result, width, 8, true); return true;
            case Mnemonic::kPacksswb: PackPacked<int8_t, int16_t>(lhs, rhs, result, width); return true;
            case Mnemonic::kPackuswb: PackPacked<uint8_t, int16_t>(lhs, rhs, result, width); return true;
            case Mnemonic::kPackssdw: PackPacked<int16_t, int32_t>(lhs, rhs, result, width); return true;
            default:
                return false;
            }
        }

        // ------------------------------------------------------------------
        // 3DNow!. Every 0F 0F form is a 2 x f32 MMX operation: lane 0 lives in
        // the low dword of the destination/source pair, lane 1 in the high
        // dword. The conversions and the byte/word forms reuse the same
        // register file.
        // ------------------------------------------------------------------
        float LaneFloat(const uint8_t* bytes, size_t lane)
        {
            return BitsToFloat(LoadPacked<uint32_t>(bytes + lane * 4));
        }

        void StoreLaneFloat(uint8_t* bytes, size_t lane, float value)
        {
            StorePacked<uint32_t>(bytes + lane * 4, FloatToBits(value));
        }

        // AMD 21928 chapter 3 gives the numerical range of PFRCP/PFRSQRT: a
        // zero-exponent source maps to the largest normal with the source
        // sign, a result below the smallest normal is held to zero, and the
        // sign is the source sign (PFRSQRT keeps it even for the magnitude
        // form). The first lane of the operation is also the only one used.
        float ReciprocalEstimate(float source)
        {
            const uint32_t bits = FloatToBits(source);
            if ((bits & 0x7F800000u) == 0)
                return BitsToFloat((bits & 0x80000000u) | 0x7F7FFFFFu);
            const uint32_t magnitude = bits & 0x7FFFFFFFu;
            const float positive = std::fabs(1.0f / BitsToFloat(magnitude));
            uint32_t result = FloatToBits(positive);
            if ((result & 0x7F800000u) == 0)
                result = 0; // underflow to zero, sign added below
            return BitsToFloat(result | (bits & 0x80000000u));
        }

        float ReciprocalSqrt(float source)
        {
            const uint32_t bits = FloatToBits(source);
            if ((bits & 0x7F800000u) == 0)
                return BitsToFloat((bits & 0x80000000u) | 0x7F7FFFFFu);
            const float positive = std::fabs(1.0f / std::sqrt(BitsToFloat(bits & 0x7FFFFFFFu)));
            return BitsToFloat(FloatToBits(positive) | (bits & 0x80000000u));
        }

        template <typename To>
        To SaturateFloatToInteger(float value)
        {
            // Truncating conversion with saturation, matching the AMD/Bochner
            // PF2xx behaviour. Out-of-range and NaN clamp to the type limits.
            if (!(value == value))
                return std::numeric_limits<To>::min();
            if (value <= static_cast<float>(std::numeric_limits<To>::min()))
                return std::numeric_limits<To>::min();
            if (value >= static_cast<float>(std::numeric_limits<To>::max()))
                return std::numeric_limits<To>::max();
            return static_cast<To>(value);
        }

        void ExecuteThreeDNow(Mnemonic mnemonic, const uint8_t* lhs, const uint8_t* rhs,
                              uint8_t* result)
        {
            switch (mnemonic)
            {
            case Mnemonic::kPfadd: case Mnemonic::kPfsub: case Mnemonic::kPfsubr:
            case Mnemonic::kPfmul: case Mnemonic::kPfmin: case Mnemonic::kPfmax:
                for (size_t lane = 0; lane < 2; ++lane)
                {
                    const float a = LaneFloat(lhs, lane);
                    const float b = LaneFloat(rhs, lane);
                    float value = 0.0f;
                    switch (mnemonic)
                    {
                    case Mnemonic::kPfadd: value = a + b; break;
                    case Mnemonic::kPfsub: value = a - b; break;
                    case Mnemonic::kPfsubr: value = b - a; break;
                    case Mnemonic::kPfmul: value = a * b; break;
                    // 3DNow! pfmin/pfmax are plain ordered comparisons whose
                    // false branch keeps the source lane, which is what the
                    // scalar compare form below mirrors.
                    case Mnemonic::kPfmin: value = (a < b) ? a : b; break;
                    default: value = (a > b) ? a : b; break;
                    }
                    StoreLaneFloat(result, lane, value);
                }
                return;
            case Mnemonic::kPfcmpeq: case Mnemonic::kPfcmpge: case Mnemonic::kPfcmpgt:
                for (size_t lane = 0; lane < 2; ++lane)
                {
                    const float a = LaneFloat(lhs, lane);
                    const float b = LaneFloat(rhs, lane);
                    const bool matched = mnemonic == Mnemonic::kPfcmpeq ? a == b
                                       : mnemonic == Mnemonic::kPfcmpge ? a >= b
                                                                        : a > b;
                    StorePacked<uint32_t>(result + lane * 4, matched ? 0xFFFFFFFFu : 0u);
                }
                return;
            case Mnemonic::kPfacc: case Mnemonic::kPfnacc: case Mnemonic::kPfpnacc:
            {
                // Horizontal forms: lane 0 combines the destination pair, lane
                // 1 combines the source pair.
                const float d0 = LaneFloat(lhs, 0);
                const float d1 = LaneFloat(lhs, 1);
                const float s0 = LaneFloat(rhs, 0);
                const float s1 = LaneFloat(rhs, 1);
                StoreLaneFloat(result, 0, mnemonic == Mnemonic::kPfacc ? d0 + d1 : d0 - d1);
                StoreLaneFloat(result, 1, mnemonic == Mnemonic::kPfnacc ? s0 - s1 : s0 + s1);
                return;
            }
            case Mnemonic::kPfrcp: case Mnemonic::kPfrsqrt:
            {
                // Scalar: only the low lane is read, the result fills both.
                const float source = LaneFloat(rhs, 0);
                const float value = mnemonic == Mnemonic::kPfrcp ? ReciprocalEstimate(source)
                                                                 : ReciprocalSqrt(source);
                StoreLaneFloat(result, 0, value);
                StoreLaneFloat(result, 1, value);
                return;
            }
            case Mnemonic::kPfrcpit1: case Mnemonic::kPfrcpit2:
                // The first stage of both Newton-Raphson sequences only feeds
                // the second. Because Pfrcp/Pfrsqrt above return the full
                // 24-bit result instead of a 14-bit table estimate, the
                // refinement steps collapse to the identity that 86Box also
                // uses: the approximation pass-through.
                std::memcpy(result, rhs, 8);
                return;
            case Mnemonic::kPfrsqit1:
                // No-op: the reciprocal square root is already full precision.
                std::memcpy(result, lhs, 8);
                return;
            case Mnemonic::kPi2fw:
                for (size_t lane = 0; lane < 2; ++lane)
                    StoreLaneFloat(result, lane,
                                   static_cast<float>(LoadPacked<int16_t>(rhs + lane * 2)));
                return;
            case Mnemonic::kPi2fd:
                for (size_t lane = 0; lane < 2; ++lane)
                    StoreLaneFloat(result, lane,
                                   static_cast<float>(LoadPacked<int32_t>(rhs + lane * 4)));
                return;
            case Mnemonic::kPf2iw:
                for (size_t lane = 0; lane < 2; ++lane)
                    StorePacked<int32_t>(result + lane * 4,
                                         static_cast<int32_t>(SaturateFloatToInteger<int16_t>(
                                             LaneFloat(rhs, lane))));
                return;
            case Mnemonic::kPf2id:
                for (size_t lane = 0; lane < 2; ++lane)
                    StorePacked<int32_t>(result + lane * 4,
                                         SaturateFloatToInteger<int32_t>(LaneFloat(rhs, lane)));
                return;
            case Mnemonic::kPmulhrw:
                // Rounded high word of a signed 16 x 16 product.
                for (size_t lane = 0; lane < 4; ++lane)
                {
                    const int32_t a = LoadPacked<int16_t>(lhs + lane * 2);
                    const int32_t b = LoadPacked<int16_t>(rhs + lane * 2);
                    StorePacked<uint16_t>(result + lane * 2,
                                          static_cast<uint16_t>((a * b + 0x8000) >> 16));
                }
                return;
            case Mnemonic::kPavgusb:
                for (size_t i = 0; i < 8; ++i)
                    result[i] = static_cast<uint8_t>((lhs[i] + rhs[i] + 1) >> 1);
                return;
            case Mnemonic::kPswapd:
                StorePacked<uint32_t>(result, LoadPacked<uint32_t>(rhs + 4));
                StorePacked<uint32_t>(result + 4, LoadPacked<uint32_t>(rhs));
                return;
            default:
                std::memset(result, 0, 8);
                return;
            }
        }
    }

    bool EvaluateCondition(Condition condition, uint32_t eflags)
    {
        const bool cf = (eflags & kCf) != 0;
        const bool pf = (eflags & kPf) != 0;
        const bool zf = (eflags & kZf) != 0;
        const bool sf = (eflags & kSf) != 0;
        const bool of = (eflags & kOf) != 0;
        switch (condition)
        {
        case kCondO: return of;
        case kCondNo: return !of;
        case kCondB: return cf;
        case kCondAe: return !cf;
        case kCondE: return zf;
        case kCondNe: return !zf;
        case kCondBe: return cf || zf;
        case kCondA: return !cf && !zf;
        case kCondS: return sf;
        case kCondNs: return !sf;
        case kCondP: return pf;
        case kCondNp: return !pf;
        case kCondL: return sf != of;
        case kCondGe: return sf == of;
        case kCondLe: return zf || (sf != of);
        case kCondG: return !zf && (sf == of);
        }
        return false;
    }

    FlatMemory::FlatMemory(uint32_t base, size_t size)
        : base_(base), storage_(size, 0)
    {
    }

    bool FlatMemory::InRange(uint32_t address, size_t length) const
    {
        if (length == 0)
            return true;
        if (address < base_)
            return false;
        const size_t offset = static_cast<size_t>(address - base_);
        if (offset >= storage_.size())
            return false;
        return storage_.size() - offset >= length;
    }

    bool FlatMemory::Read(uint32_t address, void* out, size_t length)
    {
        if (!InRange(address, length))
            return false;
        std::memcpy(out, storage_.data() + (address - base_), length);
        return true;
    }

    bool FlatMemory::Write(uint32_t address, const void* in, size_t length)
    {
        if (!InRange(address, length))
            return false;
        std::memcpy(storage_.data() + (address - base_), in, length);
        return true;
    }

    bool FlatMemory::IsReadable(uint32_t address, size_t length) { return InRange(address, length); }
    bool FlatMemory::IsWritable(uint32_t address, size_t length) { return InRange(address, length); }

    Interpreter::Interpreter(CpuState& cpu, Memory& memory)
        : cpu_(cpu), memory_(memory)
    {
    }

    uint32_t Interpreter::ReadReg(uint8_t index, uint8_t size) const
    {
        if (size == 1)
        {
            if (index < 4)
                return cpu_.reg[index] & 0xFF;
            return (cpu_.reg[index - 4] >> 8) & 0xFF;
        }
        if (size == 2)
            return cpu_.reg[index] & 0xFFFF;
        return cpu_.reg[index];
    }

    void Interpreter::WriteReg(uint8_t index, uint8_t size, uint32_t value)
    {
        if (size == 1)
        {
            if (index < 4)
                cpu_.reg[index] = (cpu_.reg[index] & ~0xFFu) | (value & 0xFF);
            else
            {
                const uint8_t slot = static_cast<uint8_t>(index - 4);
                cpu_.reg[slot] = (cpu_.reg[slot] & ~0xFF00u) | ((value & 0xFF) << 8);
            }
            return;
        }
        if (size == 2)
        {
            cpu_.reg[index] = (cpu_.reg[index] & ~0xFFFFu) | (value & 0xFFFF);
            return;
        }
        cpu_.reg[index] = value;
    }

    bool Interpreter::ResolveAddress(const MemoryOperand& operand, uint32_t& address) const
    {
        uint32_t value = 0;
        if (operand.hasBase)
            value += cpu_.reg[operand.baseReg];
        if (operand.hasIndex)
            value += cpu_.reg[operand.indexReg] * operand.scale;
        value += static_cast<uint32_t>(operand.disp);
        if (operand.segment == 1)
            value += cpu_.fsBase;
        else if (operand.segment == 2)
            value += cpu_.gsBase;
        address = value;
        return true;
    }

    bool Interpreter::ReadBytes(uint32_t address, void* out, size_t size, Trap& trap)
    {
        if (!memory_.Read(address, out, size))
        {
            trap.reason = StopReason::kFault;
            trap.address = currentInstruction_;
            trap.detail = "guest read fault";
            return false;
        }
        return true;
    }

    bool Interpreter::WriteBytes(uint32_t address, const void* in, size_t size, Trap& trap)
    {
        if (!memory_.Write(address, in, size))
        {
            trap.reason = StopReason::kFault;
            trap.address = currentInstruction_;
            trap.detail = "guest write fault";
            return false;
        }
        return true;
    }

    bool Interpreter::ReadOperand(const Instruction& instruction, bool useRm, uint32_t& value,
                                  uint32_t& address, size_t size, Trap& trap)
    {
        const uint8_t regIndex = useRm ? instruction.rmReg : instruction.regReg;
        const bool memory = useRm ? instruction.rmIsMemory : instruction.regIsMemory;
        if (!memory)
        {
            value = ReadReg(regIndex, static_cast<uint8_t>(size));
            address = 0;
            return true;
        }
        const MemoryOperand& operand = useRm ? instruction.rm : instruction.reg;
        uint32_t resolved = 0;
        ResolveAddress(operand, resolved);
        address = resolved;
        uint8_t buffer[4] = {};
        if (size > sizeof(buffer))
        {
            trap.reason = StopReason::kFault;
            trap.detail = "scalar operand wider than 32 bits";
            return false;
        }
        if (!ReadBytes(resolved, buffer, size, trap))
            return false;
        value = static_cast<uint32_t>(buffer[0]) |
                (static_cast<uint32_t>(buffer[1]) << 8) |
                (static_cast<uint32_t>(buffer[2]) << 16) |
                (static_cast<uint32_t>(buffer[3]) << 24);
        if (size < 4)
            value &= WidthMask(static_cast<uint8_t>(size));
        return true;
    }

    bool Interpreter::WriteOperand(const Instruction& instruction, bool useRm, uint32_t value,
                                   uint32_t address, size_t size, Trap& trap)
    {
        const uint8_t regIndex = useRm ? instruction.rmReg : instruction.regReg;
        const bool memory = useRm ? instruction.rmIsMemory : instruction.regIsMemory;
        if (!memory)
        {
            WriteReg(regIndex, static_cast<uint8_t>(size), value);
            return true;
        }
        if (address == 0)
            ResolveAddress(useRm ? instruction.rm : instruction.reg, address);
        uint8_t buffer[4] = {};
        buffer[0] = static_cast<uint8_t>(value & 0xFF);
        buffer[1] = static_cast<uint8_t>((value >> 8) & 0xFF);
        buffer[2] = static_cast<uint8_t>((value >> 16) & 0xFF);
        buffer[3] = static_cast<uint8_t>((value >> 24) & 0xFF);
        if (size > sizeof(buffer))
        {
            trap.reason = StopReason::kFault;
            trap.detail = "scalar operand wider than 32 bits";
            return false;
        }
        return WriteBytes(address, buffer, size, trap);
    }

    uint8_t* Interpreter::VectorRegister(const Instruction& instruction, uint8_t index)
    {
        // MMX and XMM registers share an encoding: the 66 prefix picks XMM,
        // no prefix picks the 64-bit MMX register file.
        return instruction.mmx ? vectors_.mm[index & 7] : vectors_.xmm[index & 7];
    }

    bool Interpreter::ReadVector(const Instruction& instruction, bool useRm, uint8_t* out,
                                 size_t size, Trap& trap)
    {
        const uint8_t regIndex = useRm ? instruction.rmReg : instruction.regReg;
        const bool memory = useRm ? instruction.rmIsMemory : instruction.regIsMemory;
        if (!memory)
        {
            std::memcpy(out, VectorRegister(instruction, regIndex), size);
            return true;
        }
        uint32_t address = 0;
        ResolveAddress(useRm ? instruction.rm : instruction.reg, address);
        return ReadBytes(address, out, size, trap);
    }

    bool Interpreter::WriteVector(const Instruction& instruction, bool useRm, const uint8_t* in,
                                  size_t size, Trap& trap)
    {
        const uint8_t regIndex = useRm ? instruction.rmReg : instruction.regReg;
        const bool memory = useRm ? instruction.rmIsMemory : instruction.regIsMemory;
        if (!memory)
        {
            std::memcpy(VectorRegister(instruction, regIndex), in, size);
            return true;
        }
        uint32_t address = 0;
        ResolveAddress(useRm ? instruction.rm : instruction.reg, address);
        return WriteBytes(address, in, size, trap);
    }

    bool Interpreter::ReadPacked(const Instruction& instruction, bool useRm, uint8_t* out,
                                 size_t width, Trap& trap)
    {
        // The MMX/SSE2 0F 6E/7E forms move one dword between a general register
        // and a vector register, so their r/m operand is a GPR when mod == 3.
        const bool gprOperand = useRm ? instruction.gprOperand : false;
        if (gprOperand && !(useRm ? instruction.rmIsMemory : instruction.regIsMemory))
        {
            const uint8_t reg = useRm ? instruction.rmReg : instruction.regReg;
            std::memset(out, 0, width);
            std::memcpy(out, &cpu_.reg[reg], width < 4 ? width : 4);
            return true;
        }
        return ReadVector(instruction, useRm, out, width, trap);
    }

    bool Interpreter::WritePacked(const Instruction& instruction, bool useRm, const uint8_t* in,
                                  size_t width, Trap& trap)
    {
        const bool gprOperand = useRm ? instruction.gprOperand : false;
        if (gprOperand && !(useRm ? instruction.rmIsMemory : instruction.regIsMemory))
            return WriteOperand(instruction, useRm, LoadPacked<uint32_t>(in), 0, width, trap);
        return WriteVector(instruction, useRm, in, width, trap);
    }

    bool Interpreter::Push32(uint32_t value)
    {
        cpu_.reg[kEsp] -= 4;
        Trap trap;
        return WriteBytes(cpu_.reg[kEsp], &value, 4, trap);
    }

    bool Interpreter::Pop32(uint32_t& value)
    {
        Trap trap;
        if (!ReadBytes(cpu_.reg[kEsp], &value, 4, trap))
            return false;
        cpu_.reg[kEsp] += 4;
        return true;
    }

    StopReason Interpreter::Step(Trap& trap)
    {
        trap = Trap{};
        const uint32_t instructionAddress = cpu_.eip;
        currentInstruction_ = instructionAddress;

        // Guest code is fetched through the same memory interface so the
        // scanner and the engine agree on what is executable.
        uint8_t code[16] = {};
        size_t available = 0;
        while (available < sizeof(code) && memory_.Read(instructionAddress + available, &code[available], 1))
            ++available;
        if (available == 0)
        {
            trap.reason = StopReason::kFault;
            trap.address = instructionAddress;
            trap.detail = "instruction fetch fault";
            return StopReason::kFault;
        }

        Instruction instruction;
        const size_t length = DecodeOne(code, available, instructionAddress, instruction);
        if (length == 0)
        {
            trap.reason = StopReason::kFault;
            trap.address = instructionAddress;
            trap.detail = "undecodable instruction";
            return StopReason::kFault;
        }
        if (!IsExecutable(instruction))
        {
            trap.reason = StopReason::kFault;
            trap.address = instructionAddress;
            trap.detail = std::string("unsupported instruction: ") + MnemonicName(instruction.mnemonic);
            return StopReason::kFault;
        }

        const uint8_t size = instruction.operandSize ? instruction.operandSize : 4;
        uint32_t rmValue = 0, rmAddress = 0, regValue = 0, regAddress = 0;
        const auto readRm = [&]() { return ReadOperand(instruction, true, rmValue, rmAddress, size, trap); };
        const auto readReg = [&]() { return ReadOperand(instruction, false, regValue, regAddress, size, trap); };
        const auto writeRm = [&](uint32_t value)
        {
            if (instruction.rmIsMemory && rmAddress == 0)
                ResolveAddress(instruction.rm, rmAddress);
            return WriteOperand(instruction, true, value, rmAddress, size, trap);
        };
        const auto writeRegOperand = [&](uint32_t value)
        {
            return WriteOperand(instruction, false, value, 0, size, trap);
        };
        // Destination/source selection for the two-operand ALU forms.
        const bool destIsRm = instruction.resultInRm || instruction.accumulatorImmediate;
        const auto readDest = [&](uint32_t& value, uint32_t& address)
        {
            if (instruction.accumulatorImmediate)
            {
                value = ReadReg(kEax, size);
                address = 0;
                return true;
            }
            if (destIsRm)
                return ReadOperand(instruction, true, value, address, size, trap);
            return ReadOperand(instruction, false, value, address, size, trap);
        };
        const auto writeDest = [&](uint32_t value, uint32_t address)
        {
            if (instruction.accumulatorImmediate)
            {
                WriteReg(kEax, size, value);
                return true;
            }
            if (destIsRm)
                return WriteOperand(instruction, true, value, address, size, trap);
            return WriteOperand(instruction, false, value, 0, size, trap);
        };
        const auto readSource = [&](uint32_t& value)
        {
            // Both the accumulator short forms (opcode 0x04..0x3D, 0xA8/0xA9)
            // and the ModRM group-1/group-3 forms (0x80..0x83, 0xF6/0xF7 /0)
            // take the source from the immediate field, not from a register.
            if (instruction.accumulatorImmediate || (instruction.hasImmediate && destIsRm))
            {
                // The 0x83/0x6A forms carry a sign-extended imm8, so read the
                // signed field and truncate to the operand width.
                value = static_cast<uint32_t>(instruction.immediate) & WidthMask(size);
                return true;
            }
            if (destIsRm)
                return ReadOperand(instruction, false, value, regAddress, size, trap);
            return ReadOperand(instruction, true, value, rmAddress, size, trap);
        };

        cpu_.eip += static_cast<uint32_t>(length);
        StopReason reason = StopReason::kNone;

        switch (instruction.mnemonic)
        {
        case Mnemonic::kNop:
            break;

        case Mnemonic::kMov:
        {
            uint32_t value = 0;
            if (instruction.hasImmediate)
            {
                value = instruction.immediateU & WidthMask(size);
                if (destIsRm)
                {
                    if (!writeRm(value))
                        return trap.reason;
                }
                else if (!writeRegOperand(value))
                    return trap.reason;
                break;
            }
            if (destIsRm)
            {
                if (!readReg() || !writeRm(regValue))
                    return trap.reason;
            }
            else
            {
                if (!readRm() || !writeRegOperand(rmValue))
                    return trap.reason;
            }
            break;
        }

        case Mnemonic::kMovzx:
        case Mnemonic::kMovsx:
        {
            uint32_t value = 0;
            if (!ReadOperand(instruction, true, value, rmAddress, size, trap))
                return trap.reason;
            if (instruction.mnemonic == Mnemonic::kMovsx)
            {
                if (size == 1)
                    value = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(value)));
                else if (size == 2)
                    value = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(value)));
            }
            WriteReg(instruction.regReg, 4, value);
            break;
        }

        case Mnemonic::kLea:
        {
            uint32_t address = 0;
            ResolveAddress(instruction.rm, address);
            WriteReg(instruction.regReg, size, address);
            break;
        }

        case Mnemonic::kXchg:
        {
            uint32_t a = 0, b = 0;
            if (instruction.exchangeAccumulator)
            {
                a = ReadReg(kEax, size);
                b = ReadReg(instruction.rmReg, size);
                WriteReg(kEax, size, b);
                WriteReg(instruction.rmReg, size, a);
                break;
            }
            if (!readRm() || !readReg())
                return trap.reason;
            if (!writeRm(regValue) || !writeRegOperand(rmValue))
                return trap.reason;
            break;
        }

        case Mnemonic::kPush:
        {
            uint32_t value = 0;
            if (instruction.hasImmediate)
                value = static_cast<uint32_t>(instruction.immediate); // 0x6A sign-extends
            else if (instruction.rmIsMemory)
            {
                if (!readRm())
                    return trap.reason;
                value = rmValue;
            }
            else
                value = ReadReg(instruction.rmReg, 4);
            if (!Push32(value))
                return trap.reason;
            break;
        }

        case Mnemonic::kPop:
        {
            uint32_t value = 0;
            if (!Pop32(value))
                return trap.reason;
            if (instruction.rmIsMemory)
            {
                if (!writeRm(value))
                    return trap.reason;
            }
            else
                WriteReg(instruction.rmReg, 4, value);
            break;
        }

        case Mnemonic::kAdd: case Mnemonic::kAdc: case Mnemonic::kSub: case Mnemonic::kSbb:
        case Mnemonic::kAnd: case Mnemonic::kOr: case Mnemonic::kXor: case Mnemonic::kCmp:
        {
            uint32_t dest = 0, source = 0, destAddress = 0;
            if (!readDest(dest, destAddress) || !readSource(source))
                return trap.reason;
            uint32_t result = 0;
            switch (instruction.mnemonic)
            {
            case Mnemonic::kAdd: result = DoAdd(cpu_, dest, source, size); break;
            case Mnemonic::kAdc: result = DoAdd(cpu_, dest, source, size, Flag(cpu_, kCf)); break;
            case Mnemonic::kSub: result = DoSub(cpu_, dest, source, size); break;
            case Mnemonic::kSbb: result = DoSub(cpu_, dest, source, size, Flag(cpu_, kCf)); break;
            case Mnemonic::kAnd: result = dest & source; SetLogicFlags(cpu_, result, size); break;
            case Mnemonic::kOr: result = dest | source; SetLogicFlags(cpu_, result, size); break;
            case Mnemonic::kXor: result = dest ^ source; SetLogicFlags(cpu_, result, size); break;
            default: result = DoSub(cpu_, dest, source, size); break; // cmp
            }
            if (instruction.mnemonic != Mnemonic::kCmp)
            {
                if (!writeDest(result, destAddress))
                    return trap.reason;
            }
            break;
        }

        case Mnemonic::kTest:
        {
            uint32_t dest = 0, source = 0, destAddress = 0;
            if (!readDest(dest, destAddress) || !readSource(source))
                return trap.reason;
            SetLogicFlags(cpu_, dest & source, size);
            break;
        }

        case Mnemonic::kInc:
        case Mnemonic::kDec:
        {
            if (!readRm())
                return trap.reason;
            const bool carry = Flag(cpu_, kCf);
            uint32_t result = 0;
            if (instruction.mnemonic == Mnemonic::kInc)
                result = DoAdd(cpu_, rmValue, 1, size);
            else
                result = DoSub(cpu_, rmValue, 1, size);
            SetFlag(cpu_, kCf, carry); // inc/dec leave CF untouched
            if (!writeRm(result))
                return trap.reason;
            break;
        }

        case Mnemonic::kNeg:
        {
            if (!readRm())
                return trap.reason;
            const uint32_t result = DoSub(cpu_, 0, rmValue, size);
            SetFlag(cpu_, kCf, (rmValue & WidthMask(size)) != 0);
            if (!writeRm(result))
                return trap.reason;
            break;
        }

        case Mnemonic::kNot:
        {
            if (!readRm())
                return trap.reason;
            if (!writeRm(~rmValue & WidthMask(size)))
                return trap.reason;
            break;
        }

        case Mnemonic::kMul:
        {
            if (!readRm())
                return trap.reason;
            if (size == 1)
            {
                const uint16_t product = static_cast<uint16_t>((cpu_.reg[kEax] & 0xFF) * (rmValue & 0xFF));
                WriteReg(kEax, 2, product);
                SetFlag(cpu_, kCf, (product & 0xFF00) != 0);
                SetFlag(cpu_, kOf, (product & 0xFF00) != 0);
            }
            else
            {
                const uint64_t product = static_cast<uint64_t>(cpu_.reg[kEax]) * rmValue;
                WriteReg(kEax, 4, static_cast<uint32_t>(product));
                WriteReg(kEdx, 4, static_cast<uint32_t>(product >> 32));
                const bool overflow = (product >> 32) != 0;
                SetFlag(cpu_, kCf, overflow);
                SetFlag(cpu_, kOf, overflow);
            }
            break;
        }

        case Mnemonic::kImul:
        {
            if (instruction.hasImmediate)
            {
                // Three-operand form: reg = rm * imm.
                uint32_t source = 0;
                if (!readRm())
                    return trap.reason;
                source = rmValue;
                const uint32_t result = static_cast<uint32_t>(
                    static_cast<int64_t>(static_cast<int32_t>(source)) * instruction.immediate);
                WriteReg(instruction.regReg, size, result);
                break;
            }
            if (!readRm())
                return trap.reason;
            if (size == 1)
            {
                const int16_t product = static_cast<int16_t>(
                    static_cast<int8_t>(cpu_.reg[kEax]) * static_cast<int8_t>(rmValue));
                WriteReg(kEax, 2, static_cast<uint16_t>(product));
                SetFlag(cpu_, kCf, static_cast<int8_t>(product) != product);
                SetFlag(cpu_, kOf, static_cast<int8_t>(product) != product);
            }
            else
            {
                const int64_t product = static_cast<int64_t>(static_cast<int32_t>(cpu_.reg[kEax])) *
                                        static_cast<int32_t>(rmValue);
                WriteReg(kEax, 4, static_cast<uint32_t>(product));
                WriteReg(kEdx, 4, static_cast<uint32_t>(static_cast<uint64_t>(product) >> 32));
                SetFlag(cpu_, kCf, product != static_cast<int32_t>(product));
                SetFlag(cpu_, kOf, product != static_cast<int32_t>(product));
            }
            break;
        }

        case Mnemonic::kDiv:
        case Mnemonic::kIdiv:
        {
            if (!readRm())
                return trap.reason;
            if (rmValue == 0)
            {
                trap.reason = StopReason::kFault;
                trap.address = instructionAddress;
                trap.detail = "divide by zero";
                return StopReason::kFault;
            }
            if (instruction.mnemonic == Mnemonic::kDiv)
            {
                const uint64_t dividend = (static_cast<uint64_t>(cpu_.reg[kEdx]) << 32) | cpu_.reg[kEax];
                const uint64_t quotient = dividend / rmValue;
                const uint64_t remainder = dividend % rmValue;
                if (quotient > 0xFFFFFFFFull)
                    break; // #DE: leave state unchanged
                WriteReg(kEax, 4, static_cast<uint32_t>(quotient));
                WriteReg(kEdx, 4, static_cast<uint32_t>(remainder));
            }
            else
            {
                const int64_t dividend = static_cast<int64_t>(
                    (static_cast<uint64_t>(cpu_.reg[kEdx]) << 32) | cpu_.reg[kEax]);
                const int64_t divisor = static_cast<int32_t>(rmValue);
                WriteReg(kEax, 4, static_cast<uint32_t>(dividend / divisor));
                WriteReg(kEdx, 4, static_cast<uint32_t>(dividend % divisor));
            }
            break;
        }

        case Mnemonic::kShl: case Mnemonic::kShr: case Mnemonic::kSar:
        case Mnemonic::kRol: case Mnemonic::kRor:
        {
            if (!readRm())
                return trap.reason;
            uint32_t count = instruction.shiftByCl ? (cpu_.reg[kEcx] & 0xFF) : (instruction.immediateU & 0xFF);
            const uint32_t bits = static_cast<uint32_t>(size * 8);
            count &= 0x1F;
            if (count == 0)
                break;
            const uint32_t mask = WidthMask(size);
            const uint32_t value = rmValue & mask;
            uint32_t result = value;
            switch (instruction.mnemonic)
            {
            case Mnemonic::kShl:
                result = static_cast<uint32_t>((static_cast<uint64_t>(value) << count) & mask);
                SetFlag(cpu_, kCf, ((value << (count - 1)) & SignBit(size)) != 0);
                break;
            case Mnemonic::kShr:
                result = value >> count;
                SetFlag(cpu_, kCf, ((value >> (count - 1)) & 1) != 0);
                break;
            case Mnemonic::kSar:
            {
                const int32_t signedValue = size == 1 ? static_cast<int8_t>(value)
                                        : size == 2 ? static_cast<int16_t>(value)
                                        : static_cast<int32_t>(value);
                const int32_t shifted = signedValue >> count;
                result = static_cast<uint32_t>(shifted) & mask;
                SetFlag(cpu_, kCf, ((value >> (count - 1)) & 1) != 0);
                break;
            }
            case Mnemonic::kRol:
            {
                const uint32_t rotate = count % bits;
                result = rotate ? ((value << rotate) | (value >> (bits - rotate))) & mask : value;
                SetFlag(cpu_, kCf, (result & 1) != 0);
                break;
            }
            default:
            {
                const uint32_t rotate = count % bits;
                result = rotate ? ((value >> rotate) | (value << (bits - rotate))) & mask : value;
                SetFlag(cpu_, kCf, (result & SignBit(size)) != 0);
                break;
            }
            }
            SetParityZeroSign(cpu_, result, size);
            SetFlag(cpu_, kOf, false);
            if (!writeRm(result))
                return trap.reason;
            break;
        }

        case Mnemonic::kShld:
        case Mnemonic::kShrd:
        {
            uint32_t dest = 0, source = 0, destAddress = 0;
            if (!readDest(dest, destAddress) || !readSource(source))
                return trap.reason;
            const uint32_t count = ((instruction.hasImmediate ? instruction.immediateU : cpu_.reg[kEcx]) & 0x1F);
            if (count == 0)
                break;
            uint32_t result = dest;
            if (instruction.mnemonic == Mnemonic::kShld)
                result = (dest << count) | (source >> (32 - count));
            else
                result = (dest >> count) | (source << (32 - count));
            if (!writeDest(result, destAddress))
                return trap.reason;
            break;
        }

        case Mnemonic::kBt: case Mnemonic::kBts: case Mnemonic::kBtr: case Mnemonic::kBtc:
        {
            uint32_t dest = 0, source = 0, destAddress = 0;
            if (!readDest(dest, destAddress) || !readSource(source))
                return trap.reason;
            const uint32_t bit = source & 31;
            SetFlag(cpu_, kCf, ((dest >> bit) & 1) != 0);
            if (instruction.mnemonic == Mnemonic::kBt)
                break;
            uint32_t result = dest;
            if (instruction.mnemonic == Mnemonic::kBts)
                result |= (1u << bit);
            else if (instruction.mnemonic == Mnemonic::kBtr)
                result &= ~(1u << bit);
            else
                result ^= (1u << bit);
            if (!writeDest(result, destAddress))
                return trap.reason;
            break;
        }

        case Mnemonic::kBsf:
        case Mnemonic::kBsr:
        {
            if (!readRm())
                return trap.reason;
            const uint32_t value = rmValue;
            int index = -1;
            if (value != 0)
            {
                if (instruction.mnemonic == Mnemonic::kBsf)
                {
                    index = 0;
                    while (((value >> index) & 1) == 0)
                        ++index;
                }
                else
                {
                    index = 31;
                    while (((value >> index) & 1) == 0)
                        --index;
                }
            }
            SetFlag(cpu_, kZf, index < 0);
            WriteReg(instruction.regReg, size, static_cast<uint32_t>(index < 0 ? 0 : index));
            break;
        }

        case Mnemonic::kSetcc:
        {
            const bool taken = EvaluateCondition(instruction.condition, cpu_.eflags);
            if (!writeRm(taken ? 1u : 0u))
                return trap.reason;
            break;
        }

        case Mnemonic::kCmov:
        {
            if (EvaluateCondition(instruction.condition, cpu_.eflags))
            {
                if (!readRm())
                    return trap.reason;
                if (!writeRegOperand(rmValue))
                    return trap.reason;
            }
            break;
        }

        case Mnemonic::kJcc:
        {
            const bool taken = (instruction.opcode == 0xE3)
                             ? (cpu_.reg[kEcx] == 0)
                             : EvaluateCondition(instruction.condition, cpu_.eflags);
            if (taken)
                cpu_.eip = instructionAddress + length + static_cast<uint32_t>(instruction.relative);
            break;
        }

        case Mnemonic::kJmp:
        {
            uint32_t target = 0;
            if (instruction.rmIsMemory || (instruction.opcode == 0xFF))
            {
                if (!readRm())
                    return trap.reason;
                target = rmValue;
            }
            else
                target = instructionAddress + length + static_cast<uint32_t>(instruction.relative);
            cpu_.eip = target;
            break;
        }

        case Mnemonic::kCall:
        {
            uint32_t target = 0;
            bool indirect = false;
            if (instruction.opcode == 0xFF)
            {
                if (!readRm())
                    return trap.reason;
                target = rmValue;
                indirect = true;
            }
            else
                target = instructionAddress + length + static_cast<uint32_t>(instruction.relative);

            if (importHandler_ && importHandler_(cpu_, target, cpu_.eip, trap))
            {
                if (trap.reason != StopReason::kNone)
                    return trap.reason;
                break;
            }

            if (indirect && !memory_.IsReadable(target, 1))
            {
                trap.reason = StopReason::kFault;
                trap.address = instructionAddress;
                trap.target = target;
                trap.detail = "call to unmapped guest address";
                return StopReason::kFault;
            }

            const uint32_t returnAddress = cpu_.eip;
            if (!Push32(returnAddress))
                return trap.reason;
            cpu_.eip = target;
            break;
        }

        case Mnemonic::kRet:
        {
            uint32_t target = 0;
            if (!Pop32(target))
                return trap.reason;
            if (!memory_.IsReadable(target, 1))
            {
                trap.reason = StopReason::kReturned;
                trap.address = instructionAddress;
                trap.target = target;
                trap.detail = "return to unmapped address (entry returned)";
                return StopReason::kReturned;
            }
            cpu_.eip = target;
            if (instruction.hasImmediate)
                cpu_.reg[kEsp] += instruction.immediateU & 0xFFFF;
            break;
        }

        case Mnemonic::kLeave:
            cpu_.reg[kEsp] = cpu_.reg[kEbp];
            if (!Pop32(cpu_.reg[kEbp]))
                return trap.reason;
            break;

        case Mnemonic::kEnter:
        {
            const uint32_t frameSize = instruction.immediateU & 0xFFFF;
            Push32(cpu_.reg[kEbp]);
            const uint32_t frame = cpu_.reg[kEsp];
            cpu_.reg[kEbp] = frame;
            cpu_.reg[kEsp] -= frameSize;
            break;
        }

        case Mnemonic::kLoop: case Mnemonic::kLoopz: case Mnemonic::kLoopnz:
        {
            cpu_.reg[kEcx] -= 1;
            const bool zf = Flag(cpu_, kZf);
            bool taken = cpu_.reg[kEcx] != 0;
            if (instruction.mnemonic == Mnemonic::kLoopz)
                taken = taken && zf;
            else if (instruction.mnemonic == Mnemonic::kLoopnz)
                taken = taken && !zf;
            if (taken)
                cpu_.eip = instructionAddress + length + static_cast<uint32_t>(instruction.relative);
            break;
        }

        case Mnemonic::kInt3:
        {
            trap.reason = StopReason::kHalt;
            trap.address = instructionAddress;
            trap.detail = "int3";
            return StopReason::kHalt;
        }

        case Mnemonic::kInto:
        {
            // INTO traps on overflow only. There is no guest vector to
            // dispatch, so an overflow is reported as a halt the engine sees.
            if (!Flag(cpu_, kOf))
                break;
            trap.reason = StopReason::kHalt;
            trap.address = instructionAddress;
            trap.detail = "into (integer overflow trap)";
            return StopReason::kHalt;
        }

        case Mnemonic::kIret:
        {
            // Flat 32-bit model: pop eip, cs, eflags. A same-privilege return
            // does not pop esp/ss, which is the only shape a ring-3 image can
            // legitimately produce.
            uint32_t eip = 0, cs = 0, eflags = 0;
            if (!Pop32(eip) || !Pop32(cs) || !Pop32(eflags))
                return trap.reason;
            if ((cs & 3) != 3)
            {
                trap.reason = StopReason::kFault;
                trap.address = instructionAddress;
                trap.detail = "iret to a non-user code selector";
                return StopReason::kFault;
            }
            cpu_.eip = eip;
            cpu_.eflags = (eflags & 0x0FD5) | 0x2;
            break;
        }

        case Mnemonic::kCpuid:
        {
            // A synthetic Pentium-4-class identity: the feature words advertise
            // exactly the extensions this interpreter implements (FPU, TSC,
            // CX8, CMOV, MMX, FXSR/SSE, SSE2) so guest feature detection
            // selects the code paths the core can run.
            const uint32_t leaf = cpu_.reg[kEax];
            uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;
            if (leaf == 0)
            {
                eax = 1;             // highest basic leaf
                ebx = 0x756E6547u;   // "Genu"
                edx = 0x49656E69u;   // "ineI"
                ecx = 0x6C65746Eu;   // "ntel"
            }
            else if (leaf == 1)
            {
                eax = 0x00000F29u;   // family 6, model 2, stepping 9
                ebx = 0;             // brand/apic id unused
                ecx = 0;
                edx = (1u << 0) |    // fpu
                      (1u << 3) |    // pse
                      (1u << 4) |    // tsc
                      (1u << 5) |    // msr
                      (1u << 8) |    // cx8
                      (1u << 11) |   // sep
                      (1u << 15) |   // cmov
                      (1u << 19) |   // clflush
                      (1u << 23) |   // mmx
                      (1u << 24) |   // fxsr
                      (1u << 25) |   // sse
                      (1u << 26);    // sse2
            }
            cpu_.reg[kEax] = eax;
            cpu_.reg[kEbx] = ebx;
            cpu_.reg[kEcx] = ecx;
            cpu_.reg[kEdx] = edx;
            break;
        }

        case Mnemonic::kHlt:
        {
            trap.reason = StopReason::kHalt;
            trap.address = instructionAddress;
            trap.detail = "hlt/ud2";
            return StopReason::kHalt;
        }

        case Mnemonic::kPushf:
            if (!Push32(cpu_.eflags | 0x2))
                return trap.reason;
            break;

        case Mnemonic::kPopf:
        {
            uint32_t value = 0;
            if (!Pop32(value))
                return trap.reason;
            cpu_.eflags = (value & 0x0FD5) | 0x2; // arithmetic/status flags only
            break;
        }

        case Mnemonic::kClc:
            SetFlag(cpu_, kCf, false);
            break;

        case Mnemonic::kStc:
            SetFlag(cpu_, kCf, true);
            break;

        case Mnemonic::kCmc:
            SetFlag(cpu_, kCf, !Flag(cpu_, kCf));
            break;

        case Mnemonic::kCld:
            SetFlag(cpu_, kDf, false);
            break;

        case Mnemonic::kStd:
            SetFlag(cpu_, kDf, true);
            break;

        case Mnemonic::kWait:
            // fwait only synchronises the x87 exception state; the interpreter
            // executes x87 operations eagerly, so there is nothing to wait for.
            break;

        // ------------------------------------------------------------------
        // String primitives
        // ------------------------------------------------------------------
        case Mnemonic::kMovs:
        case Mnemonic::kStos:
        case Mnemonic::kLods:
        case Mnemonic::kCmps:
        case Mnemonic::kScas:
        {
            const bool repeating = instruction.repPrefix || instruction.repnePrefix;
            const bool compares = instruction.mnemonic == Mnemonic::kCmps ||
                                  instruction.mnemonic == Mnemonic::kScas;
            const int32_t signedStep = Flag(cpu_, kDf) ? -static_cast<int32_t>(size)
                                                       : static_cast<int32_t>(size);
            const uint32_t step = static_cast<uint32_t>(signedStep);
            // Only movs/lods/cmps read through ds:esi; a segment override (the
            // engine uses fs: for TLS copies) applies to that source only.
            const uint32_t sourceBase = (instruction.rm.segment == 1) ? cpu_.fsBase
                                      : (instruction.rm.segment == 2) ? cpu_.gsBase
                                                                      : 0;
            uint32_t iterations = repeating ? cpu_.reg[kEcx] : 1;
            while (iterations > 0)
            {
                uint8_t buffer[4] = {};
                uint32_t value = 0;
                switch (instruction.mnemonic)
                {
                case Mnemonic::kStos:
                {
                    value = ReadReg(kEax, size);
                    std::memcpy(buffer, &value, size);
                    if (!WriteBytes(cpu_.reg[kEdi], buffer, size, trap))
                        return trap.reason;
                    cpu_.reg[kEdi] += step;
                    break;
                }
                case Mnemonic::kLods:
                {
                    if (!ReadBytes(cpu_.reg[kEsi] + sourceBase, buffer, size, trap))
                        return trap.reason;
                    std::memcpy(&value, buffer, size);
                    WriteReg(kEax, size, value);
                    cpu_.reg[kEsi] += step;
                    break;
                }
                case Mnemonic::kMovs:
                {
                    if (!ReadBytes(cpu_.reg[kEsi] + sourceBase, buffer, size, trap))
                        return trap.reason;
                    if (!WriteBytes(cpu_.reg[kEdi], buffer, size, trap))
                        return trap.reason;
                    cpu_.reg[kEsi] += step;
                    cpu_.reg[kEdi] += step;
                    break;
                }
                case Mnemonic::kCmps:
                {
                    uint8_t destination[4] = {};
                    if (!ReadBytes(cpu_.reg[kEsi] + sourceBase, buffer, size, trap))
                        return trap.reason;
                    if (!ReadBytes(cpu_.reg[kEdi], destination, size, trap))
                        return trap.reason;
                    uint32_t sourceValue = 0, destinationValue = 0;
                    std::memcpy(&sourceValue, buffer, size);
                    std::memcpy(&destinationValue, destination, size);
                    DoSub(cpu_, sourceValue, destinationValue, size);
                    cpu_.reg[kEsi] += step;
                    cpu_.reg[kEdi] += step;
                    break;
                }
                default: // kScas: compares the accumulator with es:edi
                {
                    if (!ReadBytes(cpu_.reg[kEdi], buffer, size, trap))
                        return trap.reason;
                    std::memcpy(&value, buffer, size);
                    DoSub(cpu_, ReadReg(kEax, size), value, size);
                    cpu_.reg[kEdi] += step;
                    break;
                }
                }

                --iterations;
                if (!repeating)
                    break;
                cpu_.reg[kEcx] -= 1;
                if (cpu_.reg[kEcx] == 0)
                    break;
                if (compares)
                {
                    // rep (F3) repeats while equal, repne (F2) while different.
                    const bool equal = Flag(cpu_, kZf);
                    if (instruction.repnePrefix ? equal : !equal)
                        break;
                }
            }
            break;
        }

        case Mnemonic::kPusha:
        case Mnemonic::kPopa:
        {
            static const RegIndex order[8] = {kEax, kEcx, kEdx, kEbx,
                                              kEsp, kEbp, kEsi, kEdi};
            if (instruction.mnemonic == Mnemonic::kPusha)
            {
                const uint32_t savedEsp = cpu_.reg[kEsp];
                for (int i = 0; i < 8; ++i)
                {
                    const uint32_t value = (order[i] == kEsp) ? savedEsp : cpu_.reg[order[i]];
                    cpu_.reg[kEsp] -= size;
                    if (!WriteBytes(cpu_.reg[kEsp], &value, size, trap))
                        return trap.reason;
                }
            }
            else
            {
                for (int i = 7; i >= 0; --i)
                {
                    uint32_t value = 0;
                    if (!ReadBytes(cpu_.reg[kEsp], &value, size, trap))
                        return trap.reason;
                    cpu_.reg[kEsp] += size;
                    if (order[i] != kEsp) // the saved ESP slot is discarded
                        WriteReg(order[i], size, value);
                }
            }
            break;
        }

        case Mnemonic::kRcl:
        case Mnemonic::kRcr:
        {
            if (!readRm())
                return trap.reason;
            uint32_t count = instruction.shiftByCl ? (cpu_.reg[kEcx] & 0x1F)
                                                   : (instruction.immediateU & 0x1F);
            if (count == 0)
                break;
            const uint32_t mask = WidthMask(size);
            uint32_t value = rmValue & mask;
            bool carry = Flag(cpu_, kCf);
            for (uint32_t i = 0; i < count; ++i)
            {
                if (instruction.mnemonic == Mnemonic::kRcl)
                {
                    const bool topBit = (value & SignBit(size)) != 0;
                    value = ((value << 1) | (carry ? 1u : 0u)) & mask;
                    carry = topBit;
                }
                else
                {
                    const bool lowBit = (value & 1u) != 0;
                    value = (value >> 1) | (carry ? SignBit(size) : 0u);
                    carry = lowBit;
                }
            }
            SetFlag(cpu_, kCf, carry);
            if (count == 1)
                SetFlag(cpu_, kOf, ((value & SignBit(size)) != 0) != carry);
            if (!writeRm(value))
                return trap.reason;
            break;
        }

        case Mnemonic::kCdq:
            cpu_.reg[kEdx] = (cpu_.reg[kEax] & 0x80000000u) ? 0xFFFFFFFFu : 0;
            break;

        case Mnemonic::kCwde:
            cpu_.reg[kEax] = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(cpu_.reg[kEax])));
            break;

        case Mnemonic::kCwd:
            cpu_.reg[kEdx] = (cpu_.reg[kEax] & 0x8000u) ? 0xFFFFu : 0u;
            break;

        case Mnemonic::kCbw:
            cpu_.reg[kEax] = (cpu_.reg[kEax] & ~0xFFFFu) |
                             static_cast<uint32_t>(static_cast<uint16_t>(static_cast<int8_t>(cpu_.reg[kEax])));
            break;

        case Mnemonic::kSahf:
            cpu_.eflags = (cpu_.eflags & ~0xD5u) |
                          (cpu_.reg[kEax] & 0xFF);
            cpu_.eflags |= 0x2;
            break;

        case Mnemonic::kLahf:
            cpu_.reg[kEax] = (cpu_.reg[kEax] & ~0xFF00u) |
                             ((cpu_.eflags & 0xD7u) << 8) | 0x0200u;
            break;

        case Mnemonic::kXadd:
        {
            if (!readRm() || !readReg())
                return trap.reason;
            const uint32_t result = DoAdd(cpu_, rmValue, regValue, size);
            if (!writeRegOperand(rmValue))
                return trap.reason;
            if (!writeRm(result))
                return trap.reason;
            break;
        }

        case Mnemonic::kCmpxchg:
        {
            if (!readRm() || !readReg())
                return trap.reason;
            const uint32_t accumulator = ReadReg(kEax, size);
            if (accumulator == rmValue)
            {
                SetFlag(cpu_, kZf, true);
                if (!writeRm(regValue))
                    return trap.reason;
            }
            else
            {
                SetFlag(cpu_, kZf, false);
                DoSub(cpu_, accumulator, rmValue, size);
                WriteReg(kEax, size, rmValue);
            }
            break;
        }

        case Mnemonic::kEmmS:
            // emms restores the x87 tag word after MMX use. This core keeps the
            // MMX and x87 register files separate, so there is nothing to reset.
            break;

        case Mnemonic::kRdtsc:
        {
            // Deterministic virtual counter: monotonic and cheap, which is all
            // the engine uses it for (timing/hash seeds). It is a process-wide
            // atomic rather than thread_local so the core builds without a TLS
            // segment, which keeps the static test binaries runnable on hosts
            // whose TLS alignment differs (e.g. Android arm64 under qemu).
            static std::atomic<uint64_t> counter{0x1000};
            counter += 37;
            cpu_.reg[kEax] = static_cast<uint32_t>(counter);
            cpu_.reg[kEdx] = static_cast<uint32_t>(counter >> 32);
            break;
        }

        // ------------------------------------------------------------------
        // SSE
        // ------------------------------------------------------------------
        case Mnemonic::kMovd:
        case Mnemonic::kMovq:
        {
            // Two shapes share these mnemonics:
            //  * movd/movq between a general register or memory and the low
            //    lane of a vector register (0F 6E/7E, 66 0F 6E/7E) — the r/m
            //    operand is a GPR when mod == 3;
            //  * movq between a 64-bit vector lane and memory (F3 0F 7E load,
            //    66 0F D6 store) and the MMX movq (0F 6F/7F).
            const size_t width = (instruction.vectorSize != 0)
                                     ? instruction.vectorSize
                                     : (instruction.mnemonic == Mnemonic::kMovq ? 8 : 4);
            uint8_t lane[16] = {};
            if (!instruction.storeBackwards)
            {
                if (!ReadPacked(instruction, true, lane, width, trap))
                    return trap.reason;
                const uint8_t reg = instruction.regReg;
                // A vector destination is zero-extended: the upper lanes of the
                // MMX register and the rest of the XMM register become zero.
                std::memset(VectorRegister(instruction, reg), 0,
                            instruction.mmx ? 8 : 16);
                std::memcpy(VectorRegister(instruction, reg), lane, width);
                break;
            }
            if (!ReadVector(instruction, false, lane, width, trap))
                return trap.reason;
            if (!WritePacked(instruction, true, lane, width, trap))
                return trap.reason;
            break;
        }

        case Mnemonic::kMovss:
        case Mnemonic::kMovaps:
        case Mnemonic::kMovups:
        case Mnemonic::kMovdqa:
        case Mnemonic::kMovdqu:
        case Mnemonic::kMovntps:
        case Mnemonic::kMovntq:
        {
            const size_t vectorSize = instruction.vectorSize ? instruction.vectorSize : 4;
            uint8_t value[kMaxOperandSize] = {};
            if (instruction.storeBackwards)
            {
                // Store form: reg is the source (an XMM register), rm the dest.
                if (!ReadVector(instruction, false, value, vectorSize, trap))
                    return trap.reason;
                if (!WriteVector(instruction, true, value, vectorSize, trap))
                    return trap.reason;
            }
            else
            {
                if (!ReadVector(instruction, true, value, vectorSize, trap))
                    return trap.reason;
                if (!WriteVector(instruction, false, value, vectorSize, trap))
                    return trap.reason;
            }
            break;
        }

        case Mnemonic::kAddss: case Mnemonic::kSubss: case Mnemonic::kMulss: case Mnemonic::kDivss:
        case Mnemonic::kMinss: case Mnemonic::kMaxss: case Mnemonic::kSqrtss:
        {
            uint8_t lhsBytes[16] = {}, rhsBytes[16] = {};
            if (!ReadVector(instruction, false, lhsBytes, 4, trap))
                return trap.reason;
            float rhs = 0.0f;
            if (instruction.mnemonic == Mnemonic::kSqrtss)
            {
                if (!ReadVector(instruction, true, rhsBytes, 4, trap))
                    return trap.reason;
                rhs = BitsToFloat(static_cast<uint32_t>(rhsBytes[0]) |
                                  (static_cast<uint32_t>(rhsBytes[1]) << 8) |
                                  (static_cast<uint32_t>(rhsBytes[2]) << 16) |
                                  (static_cast<uint32_t>(rhsBytes[3]) << 24));
                const float result = std::sqrt(rhs);
                const uint32_t bits = FloatToBits(result);
                lhsBytes[0] = static_cast<uint8_t>(bits & 0xFF);
                lhsBytes[1] = static_cast<uint8_t>((bits >> 8) & 0xFF);
                lhsBytes[2] = static_cast<uint8_t>((bits >> 16) & 0xFF);
                lhsBytes[3] = static_cast<uint8_t>((bits >> 24) & 0xFF);
                if (!WriteVector(instruction, false, lhsBytes, 4, trap))
                    return trap.reason;
                break;
            }
            if (!ReadVector(instruction, true, rhsBytes, 4, trap))
                return trap.reason;
            rhs = BitsToFloat(static_cast<uint32_t>(rhsBytes[0]) |
                              (static_cast<uint32_t>(rhsBytes[1]) << 8) |
                              (static_cast<uint32_t>(rhsBytes[2]) << 16) |
                              (static_cast<uint32_t>(rhsBytes[3]) << 24));
            const float lhs = BitsToFloat(static_cast<uint32_t>(lhsBytes[0]) |
                                          (static_cast<uint32_t>(lhsBytes[1]) << 8) |
                                          (static_cast<uint32_t>(lhsBytes[2]) << 16) |
                                          (static_cast<uint32_t>(lhsBytes[3]) << 24));
            float result = lhs;
            switch (instruction.mnemonic)
            {
            case Mnemonic::kAddss: result = lhs + rhs; break;
            case Mnemonic::kSubss: result = lhs - rhs; break;
            case Mnemonic::kMulss: result = lhs * rhs; break;
            case Mnemonic::kDivss: result = lhs / rhs; break;
            case Mnemonic::kMinss: result = (lhs < rhs) ? lhs : rhs; break;
            default: result = (lhs > rhs) ? lhs : rhs; break;
            }
            const uint32_t bits = FloatToBits(result);
            lhsBytes[0] = static_cast<uint8_t>(bits & 0xFF);
            lhsBytes[1] = static_cast<uint8_t>((bits >> 8) & 0xFF);
            lhsBytes[2] = static_cast<uint8_t>((bits >> 16) & 0xFF);
            lhsBytes[3] = static_cast<uint8_t>((bits >> 24) & 0xFF);
            if (!WriteVector(instruction, false, lhsBytes, 4, trap))
                return trap.reason;
            break;
        }

        case Mnemonic::kAddps: case Mnemonic::kSubps: case Mnemonic::kMulps: case Mnemonic::kDivps:
        case Mnemonic::kMinps: case Mnemonic::kMaxps: case Mnemonic::kSqrtps:
        {
            uint8_t lhsBytes[16] = {}, rhsBytes[16] = {};
            if (!ReadVector(instruction, false, lhsBytes, 16, trap))
                return trap.reason;
            if (instruction.mnemonic != Mnemonic::kSqrtps)
            {
                if (!ReadVector(instruction, true, rhsBytes, 16, trap))
                    return trap.reason;
            }
            for (int lane = 0; lane < 4; ++lane)
            {
                const uint32_t offset = static_cast<uint32_t>(lane * 4);
                const auto readLane = [](const uint8_t* bytes, uint32_t at)
                {
                    return BitsToFloat(static_cast<uint32_t>(bytes[at]) |
                                       (static_cast<uint32_t>(bytes[at + 1]) << 8) |
                                       (static_cast<uint32_t>(bytes[at + 2]) << 16) |
                                       (static_cast<uint32_t>(bytes[at + 3]) << 24));
                };
                const float lhs = readLane(lhsBytes, offset);
                const float rhs = readLane(rhsBytes, offset);
                float result = lhs;
                switch (instruction.mnemonic)
                {
                case Mnemonic::kAddps: result = lhs + rhs; break;
                case Mnemonic::kSubps: result = lhs - rhs; break;
                case Mnemonic::kMulps: result = lhs * rhs; break;
                case Mnemonic::kDivps: result = lhs / rhs; break;
                case Mnemonic::kMinps: result = (lhs < rhs) ? lhs : rhs; break;
                case Mnemonic::kMaxps: result = (lhs > rhs) ? lhs : rhs; break;
                default: result = std::sqrt(lhs); break;
                }
                const uint32_t bits = FloatToBits(result);
                lhsBytes[offset] = static_cast<uint8_t>(bits & 0xFF);
                lhsBytes[offset + 1] = static_cast<uint8_t>((bits >> 8) & 0xFF);
                lhsBytes[offset + 2] = static_cast<uint8_t>((bits >> 16) & 0xFF);
                lhsBytes[offset + 3] = static_cast<uint8_t>((bits >> 24) & 0xFF);
            }
            if (!WriteVector(instruction, false, lhsBytes, 16, trap))
                return trap.reason;
            break;
        }

        // ------------------------------------------------------------------
        // MMX / SSE2 packed integers. The 66 prefix selects the XMM form, so
        // the width comes from the instruction and one implementation serves
        // both register files.
        // ------------------------------------------------------------------
        case Mnemonic::kPaddb: case Mnemonic::kPaddw: case Mnemonic::kPaddd:
        case Mnemonic::kPaddq: case Mnemonic::kPsubb: case Mnemonic::kPsubw:
        case Mnemonic::kPsubd: case Mnemonic::kPsubq:
        case Mnemonic::kPaddsb: case Mnemonic::kPaddsw:
        case Mnemonic::kPaddusb: case Mnemonic::kPaddusw:
        case Mnemonic::kPsubsb: case Mnemonic::kPsubsw:
        case Mnemonic::kPsubusb: case Mnemonic::kPsubusw:
        case Mnemonic::kPavgb: case Mnemonic::kPavgw:
        case Mnemonic::kPminub: case Mnemonic::kPmaxub:
        case Mnemonic::kPminsw: case Mnemonic::kPmaxsw:
        case Mnemonic::kPcmpeqb: case Mnemonic::kPcmpeqw: case Mnemonic::kPcmpeqd:
        case Mnemonic::kPcmpgtb: case Mnemonic::kPcmpgtw: case Mnemonic::kPcmpgtd:
        case Mnemonic::kPand: case Mnemonic::kPandn:
        case Mnemonic::kPor: case Mnemonic::kPxor:
        case Mnemonic::kPmullw: case Mnemonic::kPmulhw: case Mnemonic::kPmulhuw:
        case Mnemonic::kPmuludq: case Mnemonic::kPmaddwd: case Mnemonic::kPsadbw:
        case Mnemonic::kPunpcklbw: case Mnemonic::kPunpcklwd: case Mnemonic::kPunpckldq:
        case Mnemonic::kPunpckhbw: case Mnemonic::kPunpckhwd: case Mnemonic::kPunpckhdq:
        case Mnemonic::kPunpcklqdq: case Mnemonic::kPunpckhqdq:
        case Mnemonic::kPacksswb: case Mnemonic::kPackuswb: case Mnemonic::kPackssdw:
        {
            const size_t width = instruction.vectorSize ? instruction.vectorSize : 16;
            uint8_t lhs[16] = {}, rhs[16] = {}, result[16] = {};
            if (!ReadVector(instruction, false, lhs, width, trap))
                return trap.reason;
            if (!ReadVector(instruction, true, rhs, width, trap))
                return trap.reason;
            if (!ExecutePacked(instruction.mnemonic, lhs, rhs, result, width))
            {
                trap.reason = StopReason::kFault;
                trap.detail = "packed operation not implemented";
                return trap.reason;
            }
            if (!WriteVector(instruction, false, result, width, trap))
                return trap.reason;
            break;
        }

        case Mnemonic::kFemms:
            // femms is the 3DNow! form of emms: it marks the MMX register file
            // as no longer live. The files are separate here, so nothing to do.
            break;

        case Mnemonic::kPavgusb: case Mnemonic::kPmulhrw: case Mnemonic::kPswapd:
        case Mnemonic::kPi2fw: case Mnemonic::kPi2fd:
        case Mnemonic::kPf2iw: case Mnemonic::kPf2id:
        case Mnemonic::kPfadd: case Mnemonic::kPfsub: case Mnemonic::kPfsubr:
        case Mnemonic::kPfmul: case Mnemonic::kPfacc: case Mnemonic::kPfnacc:
        case Mnemonic::kPfpnacc:
        case Mnemonic::kPfcmpeq: case Mnemonic::kPfcmpge: case Mnemonic::kPfcmpgt:
        case Mnemonic::kPfmin: case Mnemonic::kPfmax:
        case Mnemonic::kPfrcp: case Mnemonic::kPfrsqrt:
        case Mnemonic::kPfrcpit1: case Mnemonic::kPfrcpit2: case Mnemonic::kPfrsqit1:
        {
            uint8_t lhs[8] = {}, rhs[8] = {}, result[8] = {};
            if (!ReadVector(instruction, false, lhs, 8, trap))
                return trap.reason;
            if (!ReadVector(instruction, true, rhs, 8, trap))
                return trap.reason;
            ExecuteThreeDNow(instruction.mnemonic, lhs, rhs, result);
            if (!WriteVector(instruction, false, result, 8, trap))
                return trap.reason;
            break;
        }

        case Mnemonic::kPsllw: case Mnemonic::kPslld: case Mnemonic::kPsllq:
        case Mnemonic::kPsrlw: case Mnemonic::kPsrld: case Mnemonic::kPsrlq:
        case Mnemonic::kPsraw: case Mnemonic::kPsrad:
        {
            // 0F 71/72/73 take the count as an immediate and use the r/m
            // register as both source and destination; the other forms count
            // with the low 64 bits of the r/m operand.
            const size_t width = instruction.vectorSize ? instruction.vectorSize : 16;
            uint8_t values[16] = {};
            if (instruction.shiftImmediate)
            {
                if (!ReadVector(instruction, true, values, width, trap))
                    return trap.reason;
                ApplyPackedShift(instruction.mnemonic, values, width,
                                 static_cast<unsigned>(instruction.immediateU & 0xFF));
                if (!WriteVector(instruction, true, values, width, trap))
                    return trap.reason;
                break;
            }
            uint8_t countBytes[16] = {};
            if (!ReadVector(instruction, true, countBytes, width, trap))
                return trap.reason;
            if (!ReadVector(instruction, false, values, width, trap))
                return trap.reason;
            ApplyPackedShift(instruction.mnemonic, values, width,
                             static_cast<unsigned>(LoadPacked<uint64_t>(countBytes) & 0xFF));
            if (!WriteVector(instruction, false, values, width, trap))
                return trap.reason;
            break;
        }

        case Mnemonic::kPshufd:
        case Mnemonic::kPshufw:
        {
            const size_t element = instruction.mnemonic == Mnemonic::kPshufd ? 4 : 2;
            const size_t width = instruction.vectorSize ? instruction.vectorSize : 16;
            uint8_t source[16] = {}, result[16] = {};
            if (!ReadVector(instruction, true, source, width, trap))
                return trap.reason;
            for (size_t i = 0; i < width / element; ++i)
            {
                const size_t pick = (instruction.immediateU >> (i * 2)) & 3;
                std::memcpy(result + i * element, source + pick * element, element);
            }
            if (!WriteVector(instruction, false, result, width, trap))
                return trap.reason;
            break;
        }

        case Mnemonic::kPmovmskb:
        {
            const size_t width = instruction.vectorSize ? instruction.vectorSize : 16;
            uint8_t source[16] = {};
            if (!ReadVector(instruction, true, source, width, trap))
                return trap.reason;
            uint32_t mask = 0;
            for (size_t i = 0; i < width; ++i)
                mask |= static_cast<uint32_t>((source[i] >> 7) & 1) << i;
            WriteReg(instruction.regReg, 4, mask);
            break;
        }

        case Mnemonic::kPinsrw:
        {
            // The r/m side is a general register or a 16-bit memory operand, so
            // this uses the scalar operand path, not the vector helpers.
            const size_t width = instruction.vectorSize ? instruction.vectorSize : 16;
            uint32_t value = 0, address = 0;
            if (!ReadOperand(instruction, true, value, address, 2, trap))
                return trap.reason;
            const uint8_t lane = static_cast<uint8_t>(
                width == 8 ? (instruction.immediateU & 3) : (instruction.immediateU & 7));
            uint8_t lanes[16] = {};
            if (!ReadVector(instruction, false, lanes, width, trap))
                return trap.reason;
            lanes[lane * 2] = static_cast<uint8_t>(value & 0xFF);
            lanes[lane * 2 + 1] = static_cast<uint8_t>((value >> 8) & 0xFF);
            if (!WriteVector(instruction, false, lanes, width, trap))
                return trap.reason;
            break;
        }

        case Mnemonic::kPextrw:
        {
            const size_t width = instruction.vectorSize ? instruction.vectorSize : 16;
            uint8_t lanes[16] = {};
            if (!ReadVector(instruction, true, lanes, width, trap))
                return trap.reason;
            const uint8_t lane = static_cast<uint8_t>(
                width == 8 ? (instruction.immediateU & 3) : (instruction.immediateU & 7));
            WriteReg(instruction.regReg, 4,
                     static_cast<uint32_t>(lanes[lane * 2]) |
                         (static_cast<uint32_t>(lanes[lane * 2 + 1]) << 8));
            break;
        }

        case Mnemonic::kSseFence:
            // lfence/mfence/sfence only order memory operations; the
            // interpreter is single-threaded and strictly sequential.
            break;

        case Mnemonic::kAndps: case Mnemonic::kAndnps: case Mnemonic::kOrps: case Mnemonic::kXorps:
        {
            uint8_t lhsBytes[16] = {}, rhsBytes[16] = {};
            if (!ReadVector(instruction, false, lhsBytes, 16, trap))
                return trap.reason;
            if (!ReadVector(instruction, true, rhsBytes, 16, trap))
                return trap.reason;
            for (int i = 0; i < 16; ++i)
            {
                switch (instruction.mnemonic)
                {
                case Mnemonic::kAndps: lhsBytes[i] &= rhsBytes[i]; break;
                case Mnemonic::kAndnps: lhsBytes[i] = static_cast<uint8_t>(~lhsBytes[i] & rhsBytes[i]); break;
                case Mnemonic::kOrps: lhsBytes[i] |= rhsBytes[i]; break;
                default: lhsBytes[i] ^= rhsBytes[i]; break;
                }
            }
            if (!WriteVector(instruction, false, lhsBytes, 16, trap))
                return trap.reason;
            break;
        }

        case Mnemonic::kComiss:
        case Mnemonic::kUcomiss:
        {
            uint8_t lhsBytes[16] = {}, rhsBytes[16] = {};
            if (!ReadVector(instruction, false, lhsBytes, 4, trap))
                return trap.reason;
            if (!ReadVector(instruction, true, rhsBytes, 4, trap))
                return trap.reason;
            const auto readLane = [](const uint8_t* bytes)
            {
                return BitsToFloat(static_cast<uint32_t>(bytes[0]) |
                                   (static_cast<uint32_t>(bytes[1]) << 8) |
                                   (static_cast<uint32_t>(bytes[2]) << 16) |
                                   (static_cast<uint32_t>(bytes[3]) << 24));
            };
            const float lhs = readLane(lhsBytes);
            const float rhs = readLane(rhsBytes);
            const bool unordered = std::isnan(lhs) || std::isnan(rhs);
            SetFlag(cpu_, kZf, unordered || lhs == rhs);
            SetFlag(cpu_, kPf, unordered);
            SetFlag(cpu_, kCf, !unordered && lhs < rhs);
            SetFlag(cpu_, kOf, false);
            SetFlag(cpu_, kSf, false);
            SetFlag(cpu_, kAf, false);
            break;
        }

        case Mnemonic::kCvtsi2ss:
        {
            if (!readRm())
                return trap.reason;
            const uint32_t source = rmValue;
            const float value = static_cast<float>(static_cast<int32_t>(source));
            const uint32_t bits = FloatToBits(value);
            uint8_t lane[16] = {};
            if (!ReadVector(instruction, false, lane, 16, trap))
                return trap.reason;
            lane[0] = static_cast<uint8_t>(bits & 0xFF);
            lane[1] = static_cast<uint8_t>((bits >> 8) & 0xFF);
            lane[2] = static_cast<uint8_t>((bits >> 16) & 0xFF);
            lane[3] = static_cast<uint8_t>((bits >> 24) & 0xFF);
            if (!WriteVector(instruction, false, lane, 16, trap))
                return trap.reason;
            break;
        }

        case Mnemonic::kCvttss2si:
        {
            uint8_t lane[16] = {};
            if (!ReadVector(instruction, true, lane, 4, trap))
                return trap.reason;
            const float value = BitsToFloat(static_cast<uint32_t>(lane[0]) |
                                            (static_cast<uint32_t>(lane[1]) << 8) |
                                            (static_cast<uint32_t>(lane[2]) << 16) |
                                            (static_cast<uint32_t>(lane[3]) << 24));
            WriteReg(instruction.regReg, 4, static_cast<uint32_t>(static_cast<int32_t>(value)));
            break;
        }

        case Mnemonic::kMovmskps:
        {
            uint8_t lane[16] = {};
            if (!ReadVector(instruction, true, lane, 16, trap))
                return trap.reason;
            uint32_t mask = 0;
            for (int i = 0; i < 4; ++i)
                mask |= static_cast<uint32_t>((lane[i * 4 + 3] >> 7) & 1) << i;
            WriteReg(instruction.regReg, 4, mask);
            break;
        }

        case Mnemonic::kShufps:
        {
            uint8_t lhs[16] = {}, rhs[16] = {}, result[16] = {};
            if (!ReadVector(instruction, false, lhs, 16, trap))
                return trap.reason;
            if (!ReadVector(instruction, true, rhs, 16, trap))
                return trap.reason;
            const uint8_t selector = static_cast<uint8_t>(instruction.immediateU);
            const uint8_t* sources[4] = {lhs, lhs, rhs, rhs};
            for (int lane = 0; lane < 4; ++lane)
            {
                const uint8_t pick = static_cast<uint8_t>((selector >> (lane * 2)) & 3);
                std::memcpy(result + lane * 4, sources[pick / 2] + (pick % 2) * 4, 4);
            }
            if (!WriteVector(instruction, false, result, 16, trap))
                return trap.reason;
            break;
        }

        case Mnemonic::kUnpcklps:
        case Mnemonic::kUnpckhps:
        {
            // unpcklps interleaves the low halves, unpckhps the high halves.
            const size_t offset = instruction.mnemonic == Mnemonic::kUnpcklps ? 0 : 8;
            uint8_t lhs[16] = {}, rhs[16] = {}, result[16] = {};
            if (!ReadVector(instruction, false, lhs, 16, trap))
                return trap.reason;
            if (!ReadVector(instruction, true, rhs, 16, trap))
                return trap.reason;
            std::memcpy(result, lhs + offset, 4);
            std::memcpy(result + 4, rhs + offset, 4);
            std::memcpy(result + 8, lhs + offset + 4, 4);
            std::memcpy(result + 12, rhs + offset + 4, 4);
            if (!WriteVector(instruction, false, result, 16, trap))
                return trap.reason;
            break;
        }

        case Mnemonic::kMovlps:
        case Mnemonic::kMovhps:
        {
            // movlps/movhps move a single 64-bit lane. Their mod == 3 forms
            // are movhlps/movlhps, which read the opposite lane of a register
            // source instead of memory.
            const size_t laneOffset = static_cast<size_t>(instruction.vectorLane ? 8 : 0);
            uint8_t value[8] = {};
            uint8_t destination[16] = {};
            if (instruction.storeBackwards)
            {
                // movlps/movhps store: reg is the source, rm the destination.
                uint8_t source[16] = {};
                if (!ReadVector(instruction, false, source, 16, trap))
                    return trap.reason;
                std::memcpy(value, source + laneOffset, 8);
                if (instruction.rmIsMemory)
                {
                    uint32_t address = 0;
                    ResolveAddress(instruction.rm, address);
                    if (!WriteBytes(address, value, 8, trap))
                        return trap.reason;
                }
                else
                    std::memcpy(vectors_.xmm[instruction.rmReg & 7] + laneOffset, value, 8);
                break;
            }
            if (instruction.rmIsMemory)
            {
                uint32_t address = 0;
                ResolveAddress(instruction.rm, address);
                if (!ReadBytes(address, value, 8, trap))
                    return trap.reason;
            }
            else
            {
                // Register form (movhlps/movlhps): the lane crosses over.
                const uint8_t* source = vectors_.xmm[instruction.rmReg & 7];
                std::memcpy(value, source + (laneOffset ? 0 : 8), 8);
            }
            std::memcpy(destination, vectors_.xmm[instruction.regReg & 7], 16);
            std::memcpy(destination + laneOffset, value, 8);
            std::memcpy(vectors_.xmm[instruction.regReg & 7], destination, 16);
            break;
        }

        // ------------------------------------------------------------------
        // SSE scalar double-precision (the F2 / 66 SSE2 forms)
        // ------------------------------------------------------------------
        case Mnemonic::kMovsd:
        case Mnemonic::kMovapd:
        case Mnemonic::kMovupd:
        {
            // Same shape as the single-precision moves: movsd only touches the
            // low 64-bit lane, the packed pd forms move all 16 bytes.
            const size_t vectorSize = instruction.vectorSize ? instruction.vectorSize : 16;
            uint8_t value[kMaxOperandSize] = {};
            if (instruction.storeBackwards)
            {
                if (!ReadVector(instruction, false, value, vectorSize, trap))
                    return trap.reason;
                if (!WriteVector(instruction, true, value, vectorSize, trap))
                    return trap.reason;
            }
            else
            {
                if (!ReadVector(instruction, true, value, vectorSize, trap))
                    return trap.reason;
                if (!WriteVector(instruction, false, value, vectorSize, trap))
                    return trap.reason;
            }
            break;
        }

        case Mnemonic::kAddsd: case Mnemonic::kSubsd: case Mnemonic::kMulsd:
        case Mnemonic::kDivsd: case Mnemonic::kMinsd: case Mnemonic::kMaxsd:
        case Mnemonic::kSqrtsd:
        {
            // Scalar double ops leave the upper lane of the destination alone.
            double lhs = 0.0, rhs = 0.0;
            uint8_t lane[16] = {};
            if (!ReadVector(instruction, false, lane, 8, trap))
                return trap.reason;
            std::memcpy(&lhs, lane, 8);
            if (!ReadVector(instruction, true, lane, 8, trap))
                return trap.reason;
            std::memcpy(&rhs, lane, 8);
            double result = lhs;
            switch (instruction.mnemonic)
            {
            case Mnemonic::kAddsd: result = lhs + rhs; break;
            case Mnemonic::kSubsd: result = lhs - rhs; break;
            case Mnemonic::kMulsd: result = lhs * rhs; break;
            case Mnemonic::kDivsd: result = lhs / rhs; break;
            case Mnemonic::kMinsd: result = (lhs < rhs) ? lhs : rhs; break;
            case Mnemonic::kMaxsd: result = (lhs > rhs) ? lhs : rhs; break;
            default: result = std::sqrt(rhs); break;
            }
            std::memcpy(lane, &result, 8);
            if (!WriteVector(instruction, false, lane, 8, trap))
                return trap.reason;
            break;
        }

        case Mnemonic::kComisd:
        case Mnemonic::kUcomisd:
        {
            double lhs = 0.0, rhs = 0.0;
            uint8_t lane[16] = {};
            if (!ReadVector(instruction, false, lane, 8, trap))
                return trap.reason;
            std::memcpy(&lhs, lane, 8);
            if (!ReadVector(instruction, true, lane, 8, trap))
                return trap.reason;
            std::memcpy(&rhs, lane, 8);
            const bool unordered = std::isnan(lhs) || std::isnan(rhs);
            SetFlag(cpu_, kZf, unordered || lhs == rhs);
            SetFlag(cpu_, kPf, unordered);
            SetFlag(cpu_, kCf, !unordered && lhs < rhs);
            SetFlag(cpu_, kOf, false);
            SetFlag(cpu_, kSf, false);
            SetFlag(cpu_, kAf, false);
            break;
        }

        case Mnemonic::kCvtsi2sd:
        {
            // cvtsi2sd xmm, r/m32 keeps the upper 64 bits of the destination.
            if (!readRm())
                return trap.reason;
            const double value = static_cast<double>(static_cast<int32_t>(rmValue));
            uint8_t lane[16] = {};
            if (!ReadVector(instruction, false, lane, 8, trap))
                return trap.reason;
            std::memcpy(lane, &value, 8);
            if (!WriteVector(instruction, false, lane, 8, trap))
                return trap.reason;
            break;
        }

        case Mnemonic::kCvttsd2si:
        {
            double value = 0.0;
            uint8_t lane[16] = {};
            if (!ReadVector(instruction, true, lane, 8, trap))
                return trap.reason;
            std::memcpy(&value, lane, 8);
            WriteReg(instruction.regReg, 4, static_cast<uint32_t>(static_cast<int32_t>(value)));
            break;
        }

        case Mnemonic::kCvtss2sd:
        {
            float source = 0.0f;
            uint8_t lane[16] = {};
            if (!ReadVector(instruction, true, lane, 4, trap))
                return trap.reason;
            std::memcpy(&source, lane, 4);
            const double converted = static_cast<double>(source);
            if (!ReadVector(instruction, false, lane, 8, trap))
                return trap.reason;
            std::memcpy(lane, &converted, 8);
            if (!WriteVector(instruction, false, lane, 8, trap))
                return trap.reason;
            break;
        }

        case Mnemonic::kCvtsd2ss:
        {
            double source = 0.0;
            uint8_t lane[16] = {};
            if (!ReadVector(instruction, true, lane, 8, trap))
                return trap.reason;
            std::memcpy(&source, lane, 8);
            const float converted = static_cast<float>(source);
            if (!ReadVector(instruction, false, lane, 8, trap))
                return trap.reason;
            std::memcpy(lane, &converted, 4);
            if (!WriteVector(instruction, false, lane, 8, trap))
                return trap.reason;
            break;
        }

        case Mnemonic::kCvtdq2ps:
        case Mnemonic::kCvtps2dq:
        case Mnemonic::kCvttps2dq:
        {
            // Whole-register integer<->float conversions. cvtps2dq rounds per
            // the MXCSR rounding mode (round-to-nearest here); cvttps2dq
            // truncates. A lane that is NaN or out of range becomes the
            // integer indefinite value, which is what hardware stores.
            uint8_t source[16] = {}, result[16] = {};
            if (!ReadVector(instruction, true, source, 16, trap))
                return trap.reason;
            const bool truncate = instruction.mnemonic == Mnemonic::kCvttps2dq;
            for (int lane = 0; lane < 4; ++lane)
            {
                if (instruction.mnemonic == Mnemonic::kCvtdq2ps)
                {
                    int32_t value = 0;
                    std::memcpy(&value, source + lane * 4, 4);
                    const float converted = static_cast<float>(value);
                    std::memcpy(result + lane * 4, &converted, 4);
                }
                else
                {
                    float value = 0.0f;
                    std::memcpy(&value, source + lane * 4, 4);
                    int32_t converted = 0x80000000u;
                    const double rounded = truncate ? std::trunc(value)
                                                    : std::nearbyint(static_cast<double>(value));
                    if (!std::isnan(value) && rounded >= -2147483648.0 && rounded < 2147483648.0)
                        converted = static_cast<int32_t>(rounded);
                    std::memcpy(result + lane * 4, &converted, 4);
                }
            }
            if (!WriteVector(instruction, false, result, 16, trap))
                return trap.reason;
            break;
        }

        case Mnemonic::kCvtps2pd:
        case Mnemonic::kCvtpd2ps:
        {
            // Narrowing/widening conversions only touch the lanes they need:
            // cvtps2pd doubles the low two floats, cvtpd2ps halves two doubles
            // and zeroes the upper 64 bits of the destination.
            uint8_t source[16] = {}, result[16] = {};
            if (!ReadVector(instruction, true, source, 16, trap))
                return trap.reason;
            if (!ReadVector(instruction, false, result, 16, trap))
                return trap.reason;
            if (instruction.mnemonic == Mnemonic::kCvtps2pd)
            {
                for (int lane = 0; lane < 2; ++lane)
                {
                    float value = 0.0f;
                    std::memcpy(&value, source + lane * 4, 4);
                    const double converted = static_cast<double>(value);
                    std::memcpy(result + lane * 8, &converted, 8);
                }
            }
            else
            {
                std::memset(result, 0, 16);
                for (int lane = 0; lane < 2; ++lane)
                {
                    double value = 0.0;
                    std::memcpy(&value, source + lane * 8, 8);
                    const float converted = static_cast<float>(value);
                    std::memcpy(result + lane * 4, &converted, 4);
                }
            }
            if (!WriteVector(instruction, false, result, 16, trap))
                return trap.reason;
            break;
        }

        case Mnemonic::kCvtps2pi:
        case Mnemonic::kCvttps2pi:
        {
            // SSE -> MMX: convert the low two floats into two signed dwords.
            // The destination is an MMX register but the source is an XMM
            // register, so ReadVector (which follows instruction.mmx) cannot be
            // used for the source.
            const bool truncate = instruction.mnemonic == Mnemonic::kCvttps2pi;
            uint8_t source[8] = {}, result[8] = {};
            if (instruction.rmIsMemory)
            {
                uint32_t address = 0;
                ResolveAddress(instruction.rm, address);
                if (!ReadBytes(address, source, 8, trap))
                    return trap.reason;
            }
            else
                std::memcpy(source, vectors_.xmm[instruction.rmReg & 7], 8);
            for (int lane = 0; lane < 2; ++lane)
            {
                float value = 0.0f;
                std::memcpy(&value, source + lane * 4, 4);
                int32_t converted = 0x80000000u;
                const double rounded = truncate ? std::trunc(value)
                                                : std::nearbyint(static_cast<double>(value));
                if (!std::isnan(value) && rounded >= -2147483648.0 && rounded < 2147483648.0)
                    converted = static_cast<int32_t>(rounded);
                std::memcpy(result + lane * 4, &converted, 4);
            }
            if (!WriteVector(instruction, false, result, 8, trap))
                return trap.reason;
            break;
        }

        case Mnemonic::kLdmxcsr:
        {
            uint32_t address = 0;
            ResolveAddress(instruction.rm, address);
            uint32_t value = 0;
            if (!ReadBytes(address, &value, 4, trap))
                return trap.reason;
            vectors_.mxcsr = value;
            break;
        }

        case Mnemonic::kStmxcsr:
        {
            uint32_t address = 0;
            ResolveAddress(instruction.rm, address);
            if (!WriteBytes(address, &vectors_.mxcsr, 4, trap))
                return trap.reason;
            break;
        }

        // ------------------------------------------------------------------
        // x87
        // ------------------------------------------------------------------
        default:
        {
            int top = x87_.top;
            const auto st = [&](int index) -> double& { return x87_.st[(top + index) & 7]; };
            const auto push = [&](double value) { top = (top - 1) & 7; x87_.top = top; x87_.st[top] = value; };
            const auto popStack = [&]() { top = (top + 1) & 7; x87_.top = top; };
            // x87 condition code bits: C3 = 0x4000, C2 = 0x0400, C1 = 0x0200,
            // C0 = 0x0100.
            const auto setConditionBits = [&](bool c3, bool c2, bool c1, bool c0)
            {
                x87_.status = static_cast<uint16_t>((x87_.status & ~0x4700u) |
                                                    (c3 ? 0x4000u : 0) |
                                                    (c2 ? 0x0400u : 0) |
                                                    (c1 ? 0x0200u : 0) |
                                                    (c0 ? 0x0100u : 0));
            };
            // Shared ordered/unordered comparison used by ftst and fcompp: C3
            // (ZF) = equal, C2 (PF) = unordered, C0 (CF) = less than.
            const auto compareConditionBits = [&](double left, double right)
            {
                const bool unordered = std::isnan(left) || std::isnan(right);
                const bool equal = !unordered && left == right;
                const bool less = !unordered && left < right;
                setConditionBits(equal, unordered, false, less);
            };

            switch (instruction.mnemonic)
            {
            case Mnemonic::kFld:
            {
                if (instruction.rmIsMemory)
                {
                    uint32_t address = 0;
                    ResolveAddress(instruction.rm, address);
                    if (instruction.operandSize == 4)
                    {
                        float value = 0.0f;
                        if (!ReadBytes(address, &value, 4, trap))
                            return trap.reason;
                        push(value);
                    }
                    else if (instruction.operandSize == 8)
                    {
                        double value = 0.0;
                        if (!ReadBytes(address, &value, 8, trap))
                            return trap.reason;
                        push(value);
                    }
                    else if (instruction.operandSize == 10)
                    {
                        uint8_t value[10] = {};
                        if (!ReadBytes(address, value, 10, trap))
                            return trap.reason;
                        push(ExtendedToDouble(value));
                    }
                    else
                    {
                        trap.reason = StopReason::kFault;
                        trap.detail = "fld operand size";
                        return StopReason::kFault;
                    }
                }
                else
                    push(st(instruction.rmReg & 7));
                break;
            }

            case Mnemonic::kFild:
            {
                uint32_t address = 0;
                ResolveAddress(instruction.rm, address);
                if (instruction.operandSize == 2)
                {
                    int16_t value = 0;
                    if (!ReadBytes(address, &value, 2, trap))
                        return trap.reason;
                    push(value);
                }
                else if (instruction.operandSize == 4)
                {
                    int32_t value = 0;
                    if (!ReadBytes(address, &value, 4, trap))
                        return trap.reason;
                    push(value);
                }
                else
                {
                    int64_t value = 0;
                    if (!ReadBytes(address, &value, 8, trap))
                        return trap.reason;
                    push(static_cast<double>(value));
                }
                break;
            }

            case Mnemonic::kFst:
            case Mnemonic::kFstp:
            case Mnemonic::kFist:
            case Mnemonic::kFistp:
            {
                double value = 0.0;
                // fst/fstp/fist/fistp all read st(0); the register forms
                // (fst st(i), fstp st(i)) copy it into st(i).
                value = st(0);
                const bool integer = instruction.mnemonic == Mnemonic::kFist ||
                                     instruction.mnemonic == Mnemonic::kFistp;
                if (instruction.rmIsMemory)
                {
                    uint32_t address = 0;
                    ResolveAddress(instruction.rm, address);
                    if (instruction.operandSize == 4)
                    {
                        if (integer)
                        {
                            const int32_t converted = static_cast<int32_t>(std::nearbyint(value));
                            if (!WriteBytes(address, &converted, 4, trap))
                                return trap.reason;
                        }
                        else
                        {
                            const float converted = static_cast<float>(value);
                            if (!WriteBytes(address, &converted, 4, trap))
                                return trap.reason;
                        }
                    }
                    else if (instruction.operandSize == 8)
                    {
                        if (integer)
                        {
                            const int64_t converted = static_cast<int64_t>(std::nearbyint(value));
                            if (!WriteBytes(address, &converted, 8, trap))
                                return trap.reason;
                        }
                        else
                        {
                            if (!WriteBytes(address, &value, 8, trap))
                                return trap.reason;
                        }
                    }
                    else if (instruction.operandSize == 2)
                    {
                        const int16_t converted = static_cast<int16_t>(std::nearbyint(value));
                        if (!WriteBytes(address, &converted, 2, trap))
                            return trap.reason;
                    }
                    else
                    {
                        trap.reason = StopReason::kFault;
                        trap.detail = "fst operand size";
                        return StopReason::kFault;
                    }
                }
                else
                    st(instruction.rmReg & 7) = value;
                if (instruction.mnemonic == Mnemonic::kFstp || instruction.mnemonic == Mnemonic::kFistp)
                    popStack();
                break;
            }

            case Mnemonic::kFadd: case Mnemonic::kFmul: case Mnemonic::kFsub:
            case Mnemonic::kFsubr: case Mnemonic::kFdiv: case Mnemonic::kFdivr:
            {
                double operand = 0.0;
                if (instruction.rmIsMemory)
                {
                    uint32_t address = 0;
                    ResolveAddress(instruction.rm, address);
                    if (instruction.operandSize == 4)
                    {
                        float value = 0.0f;
                        if (!ReadBytes(address, &value, 4, trap))
                            return trap.reason;
                        operand = value;
                    }
                    else if (instruction.operandSize == 8)
                    {
                        if (!ReadBytes(address, &operand, 8, trap))
                            return trap.reason;
                    }
                    else if (instruction.operandSize == 2)
                    {
                        int16_t value = 0;
                        if (!ReadBytes(address, &value, 2, trap))
                            return trap.reason;
                        operand = value;
                    }
                    else
                    {
                        trap.reason = StopReason::kFault;
                        trap.detail = "x87 arithmetic operand size";
                        return StopReason::kFault;
                    }
                }
                else
                    // DC register forms read st(0) as the operand and write
                    // st(i); the D8 forms read st(i) and write st(0).
                    operand = instruction.resultInRm ? st(0) : st(instruction.rmReg & 7);

                // Memory forms always target st(0). Register forms target st(i)
                // only in the DC group (fadd st(i), st(0)); the D8 group
                // (fadd st(0), st(i)) has st(0) as the destination, so the
                // decoder's resultInRm flag distinguishes them.
                double& destination = instruction.resultInRm ? st(instruction.rmReg & 7)
                                                            : st(0);
                switch (instruction.mnemonic)
                {
                case Mnemonic::kFadd: destination += operand; break;
                case Mnemonic::kFmul: destination *= operand; break;
                case Mnemonic::kFsub: destination -= operand; break;
                case Mnemonic::kFsubr: destination = operand - destination; break;
                case Mnemonic::kFdiv: destination /= operand; break;
                default: destination = operand / destination; break;
                }
                break;
            }

            case Mnemonic::kFaddp:
                st(instruction.rmReg & 7) += st(0);
                popStack();
                break;

            case Mnemonic::kFmulp:
                st(instruction.rmReg & 7) *= st(0);
                popStack();
                break;

            case Mnemonic::kFsubp:
                st(instruction.rmReg & 7) -= st(0);
                popStack();
                break;

            case Mnemonic::kFsubrp:
                st(instruction.rmReg & 7) = st(0) - st(instruction.rmReg & 7);
                popStack();
                break;

            case Mnemonic::kFdivp:
                st(instruction.rmReg & 7) /= st(0);
                popStack();
                break;

            case Mnemonic::kFdivrp:
                st(instruction.rmReg & 7) = st(0) / st(instruction.rmReg & 7);
                popStack();
                break;

            case Mnemonic::kFchs: st(0) = -st(0); break;
            case Mnemonic::kFabs: st(0) = std::fabs(st(0)); break;
            case Mnemonic::kFsqrt: st(0) = std::sqrt(st(0)); break;

            case Mnemonic::kFxch:
            {
                const int slot = instruction.rmReg & 7;
                const double temporary = st(0);
                st(0) = st(slot);
                st(slot) = temporary;
                break;
            }

            case Mnemonic::kFldz: push(0.0); break;
            case Mnemonic::kFld1: push(1.0); break;
            case Mnemonic::kFldpi: push(3.14159265358979323846); break;

            case Mnemonic::kFcom: case Mnemonic::kFcomp:
            case Mnemonic::kFucom: case Mnemonic::kFucomp:
            case Mnemonic::kFcomi: case Mnemonic::kFcomip:
            case Mnemonic::kFucomi: case Mnemonic::kFucomip:
            {
                double operand = 0.0;
                if (instruction.rmIsMemory)
                {
                    uint32_t address = 0;
                    ResolveAddress(instruction.rm, address);
                    if (instruction.operandSize == 8)
                    {
                        if (!ReadBytes(address, &operand, 8, trap))
                            return trap.reason;
                    }
                    else
                    {
                        float value = 0.0f;
                        if (!ReadBytes(address, &value, 4, trap))
                            return trap.reason;
                        operand = value;
                    }
                }
                else
                    operand = st(instruction.rmReg & 7);
                const double value = st(0);
                // x87 status word condition bits: C3 (ZF), C2 (PF), C0 (CF).
                const bool unordered = std::isnan(value) || std::isnan(operand);
                const bool less = !unordered && value < operand;
                const bool equal = !unordered && value == operand;
                x87_.status = static_cast<uint16_t>((x87_.status & ~0x4500u) |
                                                    (unordered ? 0x4500u : 0) |
                                                    (equal ? 0x4000u : 0) |
                                                    (less ? 0x0100u : 0));
                const bool setsIntegerFlags = instruction.mnemonic == Mnemonic::kFcomi ||
                                              instruction.mnemonic == Mnemonic::kFcomip ||
                                              instruction.mnemonic == Mnemonic::kFucomi ||
                                              instruction.mnemonic == Mnemonic::kFucomip;
                if (setsIntegerFlags)
                {
                    SetFlag(cpu_, kZf, equal);
                    SetFlag(cpu_, kPf, unordered);
                    SetFlag(cpu_, kCf, less);
                    SetFlag(cpu_, kOf, false);
                    SetFlag(cpu_, kSf, false);
                }
                if (instruction.mnemonic == Mnemonic::kFcomp ||
                    instruction.mnemonic == Mnemonic::kFucomp ||
                    instruction.mnemonic == Mnemonic::kFcomip ||
                    instruction.mnemonic == Mnemonic::kFucomip)
                    popStack();
                break;
            }

            case Mnemonic::kFucompp:
                popStack();
                popStack();
                break;

            case Mnemonic::kFldcw:
            {
                uint32_t address = 0;
                ResolveAddress(instruction.rm, address);
                uint16_t control = 0;
                if (!ReadBytes(address, &control, 2, trap))
                    return trap.reason;
                x87_.control = control;
                break;
            }

            case Mnemonic::kFnstcw:
            case Mnemonic::kFstcw:
            {
                uint32_t address = 0;
                ResolveAddress(instruction.rm, address);
                if (!WriteBytes(address, &x87_.control, 2, trap))
                    return trap.reason;
                break;
            }

            case Mnemonic::kFnstsw:
            {
                if (instruction.rmIsMemory)
                {
                    uint32_t address = 0;
                    ResolveAddress(instruction.rm, address);
                    if (!WriteBytes(address, &x87_.status, 2, trap))
                        return trap.reason;
                }
                else
                {
                    // fnstsw ax
                    cpu_.reg[kEax] = (cpu_.reg[kEax] & ~0xFFFFu) | x87_.status;
                }
                break;
            }

            case Mnemonic::kFstswAx:
                cpu_.reg[kEax] = (cpu_.reg[kEax] & ~0xFFFFu) | x87_.status;
                break;

            case Mnemonic::kFinit:
            case Mnemonic::kFninit:
                x87_ = X87State{};
                break;

            case Mnemonic::kFfree:
                x87_.tag = static_cast<uint16_t>(x87_.tag | (1u << (instruction.rmReg & 7)));
                break;

            case Mnemonic::kFnop:
                break;

            case Mnemonic::kFsin: st(0) = std::sin(st(0)); break;
            case Mnemonic::kFcos: st(0) = std::cos(st(0)); break;

            case Mnemonic::kFsincos:
            {
                const double angle = st(0);
                st(0) = std::sin(angle);
                push(std::cos(angle));
                break;
            }

            case Mnemonic::kFptan:
            {
                const double angle = st(0);
                st(0) = std::tan(angle);
                push(1.0);
                break;
            }

            case Mnemonic::kFpatan:
            {
                const double y = st(1);
                const double x = st(0);
                const double angle = std::atan2(y, x);
                popStack();
                st(0) = angle;
                break;
            }

            case Mnemonic::kF2xm1: st(0) = std::pow(2.0, st(0)) - 1.0; break;

            case Mnemonic::kFyl2x:
            {
                const double exponent = st(1) * std::log2(st(0));
                popStack();
                st(0) = exponent;
                break;
            }

            case Mnemonic::kFprem:
            {
                const double divisor = st(1);
                st(0) = std::fmod(st(0), divisor);
                x87_.status = static_cast<uint16_t>(x87_.status & ~0x0400u); // C2 = 0: complete
                break;
            }

            // ------------------------------------------------------------------
            // Integer (BCD/m16/m32/m64) memory forms and the transcendental /
            // constant group. All of these were confirmed against a real x87 on
            // this host before being modelled (see PORT_NOTES.md §317).
            // ------------------------------------------------------------------
            case Mnemonic::kFiadd: case Mnemonic::kFimul:
            case Mnemonic::kFisub: case Mnemonic::kFisubr:
            case Mnemonic::kFidiv: case Mnemonic::kFidivr:
            case Mnemonic::kFicom: case Mnemonic::kFicomp:
            {
                uint32_t address = 0;
                ResolveAddress(instruction.rm, address);
                double operand = 0.0;
                if (instruction.operandSize == 2)
                {
                    int16_t value = 0;
                    if (!ReadBytes(address, &value, 2, trap))
                        return trap.reason;
                    operand = value;
                }
                else if (instruction.operandSize == 8)
                {
                    int64_t value = 0;
                    if (!ReadBytes(address, &value, 8, trap))
                        return trap.reason;
                    operand = static_cast<double>(value);
                }
                else
                {
                    int32_t value = 0;
                    if (!ReadBytes(address, &value, 4, trap))
                        return trap.reason;
                    operand = value;
                }
                switch (instruction.mnemonic)
                {
                case Mnemonic::kFiadd: st(0) += operand; break;
                case Mnemonic::kFimul: st(0) *= operand; break;
                case Mnemonic::kFisub: st(0) -= operand; break;
                case Mnemonic::kFisubr: st(0) = operand - st(0); break;
                case Mnemonic::kFidiv: st(0) /= operand; break;
                case Mnemonic::kFidivr: st(0) = operand / st(0); break;
                case Mnemonic::kFicom: compareConditionBits(st(0), operand); break;
                default:
                    compareConditionBits(st(0), operand);
                    popStack();
                    break;
                }
                break;
            }

            case Mnemonic::kFisttp:
            {
                // Always truncates toward zero, then pops (SSE3 form; also the
                // DB /1 and DD /1 encodings).
                const double value = std::trunc(st(0));
                uint32_t address = 0;
                ResolveAddress(instruction.rm, address);
                if (instruction.operandSize == 2)
                {
                    const int16_t converted = static_cast<int16_t>(value);
                    if (!WriteBytes(address, &converted, 2, trap))
                        return trap.reason;
                }
                else if (instruction.operandSize == 8)
                {
                    const int64_t converted = static_cast<int64_t>(value);
                    if (!WriteBytes(address, &converted, 8, trap))
                        return trap.reason;
                }
                else
                {
                    const int32_t converted = static_cast<int32_t>(value);
                    if (!WriteBytes(address, &converted, 4, trap))
                        return trap.reason;
                }
                popStack();
                break;
            }

            case Mnemonic::kFbld:
            {
                uint32_t address = 0;
                ResolveAddress(instruction.rm, address);
                uint8_t packed[10] = {};
                if (!ReadBytes(address, packed, 10, trap))
                    return trap.reason;
                push(BcdToDouble(packed));
                break;
            }

            case Mnemonic::kFbstp:
            {
                uint8_t packed[10] = {};
                DoubleToBcd(st(0), packed);
                uint32_t address = 0;
                ResolveAddress(instruction.rm, address);
                if (!WriteBytes(address, packed, 10, trap))
                    return trap.reason;
                popStack();
                break;
            }

            case Mnemonic::kFcompp:
                compareConditionBits(st(0), st(1));
                popStack();
                popStack();
                break;

            case Mnemonic::kFtst:
                compareConditionBits(st(0), 0.0);
                break;

            case Mnemonic::kFxam:
            {
                // Class bits observed on this host's x87: zero -> C3, normal
                // and denormal -> C2, infinity -> C2|C0, NaN -> C0. C1 carries
                // the sign for every class.
                const double value = st(0);
                bool c3 = false, c2 = false, c0 = false;
                if (std::isnan(value))
                    c0 = true;
                else if (std::isinf(value))
                    c2 = true, c0 = true;
                else if (value == 0.0)
                    c3 = true;
                else
                    c2 = true;
                setConditionBits(c3, c2, std::signbit(value), c0);
                break;
            }

            case Mnemonic::kFnclex:
                // Clear the exception flags (bits 0-5) plus SF/ES (bits 6-7).
                x87_.status = static_cast<uint16_t>(x87_.status & ~0x00FFu);
                break;

            case Mnemonic::kFldl2t: push(3.32192809488736234787); break;  // log2(10)
            case Mnemonic::kFldl2e: push(1.44269504088896340736); break;  // log2(e)
            case Mnemonic::kFldlg2: push(0.30102999566398119521); break;  // log10(2)
            case Mnemonic::kFldln2: push(0.69314718055994530942); break;  // ln(2)

            case Mnemonic::kFxtract:
            {
                // st(0) := unbiased exponent, then push the significand, so
                // afterwards st(0) = significand and st(1) = exponent. The host
                // check (fxtract of 12.0) gave st(0)=1.5, st(1)=3.
                const double value = st(0);
                if (value == 0.0 || std::isnan(value) || std::isinf(value))
                {
                    st(0) = std::isnan(value) ? value
                          : value == 0.0 ? -std::numeric_limits<double>::infinity()
                                         : value;
                    push(std::isnan(value) || std::isinf(value) ? value : 0.0);
                }
                else
                {
                    int exponent = 0;
                    const double significand = std::frexp(value, &exponent);
                    st(0) = static_cast<double>(exponent - 1);
                    push(significand * 2.0);
                }
                break;
            }

            case Mnemonic::kFprem1:
            {
                // IEEE 754 remainder (round-to-nearest quotient); the host
                // check gave fprem1(10, 3) = 1 with C2 clear.
                st(0) = std::remainder(st(0), st(1));
                x87_.status = static_cast<uint16_t>(x87_.status & ~0x0400u); // C2 = 0: complete
                break;
            }

            case Mnemonic::kFrndint:
            {
                // Round per the control word RC field: 0 nearest-even,
                // 1 toward -inf, 2 toward +inf, 3 toward zero.
                const unsigned rounding = (x87_.control >> 10) & 3;
                if (rounding == 1)
                    st(0) = std::floor(st(0));
                else if (rounding == 2)
                    st(0) = std::ceil(st(0));
                else if (rounding == 3)
                    st(0) = std::trunc(st(0));
                else
                    st(0) = std::nearbyint(st(0));
                break;
            }

            case Mnemonic::kFscale:
            {
                // st(0) *= 2^trunc(st(1)); the host check gave 3 * 2^4 = 48.
                const double scale = std::trunc(st(1));
                if (scale > 4096.0)
                    st(0) = std::isnan(st(0)) ? st(0) : std::copysign(
                        std::numeric_limits<double>::infinity(), st(0));
                else if (scale < -4096.0)
                    st(0) = std::copysign(0.0, st(0));
                else
                    st(0) = std::ldexp(st(0), static_cast<int>(scale));
                break;
            }

            case Mnemonic::kFyl2xp1:
            {
                const double result = st(1) * std::log2(st(0) + 1.0);
                popStack();
                st(0) = result;
                break;
            }

            case Mnemonic::kFcmov:
            {
                // Conditional move st(0) <- st(i) on the integer flags, which
                // is what the DA/DB register forms encode in ModRM.reg.
                if (EvaluateCondition(instruction.condition, cpu_.eflags))
                    st(0) = st(instruction.rmReg & 7);
                break;
            }

            case Mnemonic::kFincstp:
                top = (top + 1) & 7;
                x87_.top = top;
                break;

            case Mnemonic::kFdecstp:
                top = (top - 1) & 7;
                x87_.top = top;
                break;

            case Mnemonic::kFnstenv:
            case Mnemonic::kFnsave:
            {
                // 32-bit protected-mode environment: FCW @0, FSW @4, tag @8,
                // instruction/data pointers @12..26. FNSAVE appends the eight
                // 80-bit registers at offset 28 and re-initialises the unit.
                const bool saveStack = instruction.mnemonic == Mnemonic::kFnsave;
                uint8_t buffer[108] = {};
                buffer[0] = static_cast<uint8_t>(x87_.control & 0xFF);
                buffer[1] = static_cast<uint8_t>(x87_.control >> 8);
                buffer[4] = static_cast<uint8_t>(x87_.status & 0xFF);
                buffer[5] = static_cast<uint8_t>(x87_.status >> 8);
                // The core does not model per-register validity, so only the
                // low tag byte that ffree maintains is round-tripped.
                buffer[8] = static_cast<uint8_t>(x87_.tag & 0xFF);
                if (saveStack)
                {
                    for (int i = 0; i < 8; ++i)
                        DoubleToExtended(st(i), buffer + 28 + i * 10);
                }
                uint32_t address = 0;
                ResolveAddress(instruction.rm, address);
                if (!WriteBytes(address, buffer, saveStack ? 108 : 28, trap))
                    return trap.reason;
                if (saveStack)
                {
                    x87_ = X87State{};
                    top = 0;
                    x87_.top = 0;
                }
                break;
            }

            case Mnemonic::kFldenv:
            case Mnemonic::kFrstor:
            {
                const bool restoreStack = instruction.mnemonic == Mnemonic::kFrstor;
                uint32_t address = 0;
                ResolveAddress(instruction.rm, address);
                uint8_t buffer[108] = {};
                if (!ReadBytes(address, buffer, restoreStack ? 108 : 28, trap))
                    return trap.reason;
                x87_.control = static_cast<uint16_t>(buffer[0] | (buffer[1] << 8));
                x87_.status = static_cast<uint16_t>(buffer[4] | (buffer[5] << 8));
                x87_.tag = buffer[8];
                top = 0;
                x87_.top = 0;
                if (restoreStack)
                {
                    for (int i = 0; i < 8; ++i)
                        x87_.st[i] = ExtendedToDouble(buffer + 28 + i * 10);
                }
                break;
            }

            default:
            {
                trap.reason = StopReason::kFault;
                trap.address = instructionAddress;
                trap.detail = std::string("unsupported instruction: ") +
                              MnemonicName(instruction.mnemonic);
                return StopReason::kFault;
            }
            }
            break;
        }
        }

        return reason;
    }
}
