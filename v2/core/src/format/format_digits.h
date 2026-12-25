#pragma once
// (TRACE-3 rows 1 and 9): decimal digits written into the caller's buffer with 32-bit arithmetic.
// The same characters as std::to_string (and as snprintf "%u" / "%09u"); 64-bit arithmetic only splits a value
// above 2^32 - 1 into 9-digit blocks, one division per block (a 64-bit divide is a library call on the 32-bit and XP
// builds). Proof: midibn-ui-tests compares these against the former code (section "digits"), and
// `midibn-ui-tests --digits-exhaustive` does so for every 32-bit value.

#include <cstdint>

namespace midibn {
namespace format {
namespace digits {

// Two characters per value 0-99.
static const char kPairs[201] =
    "00010203040506070809101112131415161718192021222324252627282930313233343536373839"
    "40414243444546474849505152535455565758596061626364656667686970717273747576777879"
    "8081828384858687888990919293949596979899";

// value / 1,000,000,000, the quotient left in `value` and the remainder returned. A 32-bit ARM build divides a 64-bit
// number by calling a slow library routine, so there the quotient is made from 32 x 32-bit multiplications instead
// (multiply by 2^84 / 10^9 rounded up, after a shift by 9: the sequence 64-bit compilers emit).
inline uint32_t divide_1e9(uint64_t& value)
{
#if defined(__arm__)
    const uint64_t a = value >> 9;
    const uint32_t a0 = static_cast<uint32_t>(a), a1 = static_cast<uint32_t>(a >> 32);
    const uint32_t low = 0xA09B5A53u, b1 = 0x0044B82Fu;   // together 0x0044B82FA09B5A53
    const uint64_t p00 = static_cast<uint64_t>(a0) * low, p01 = static_cast<uint64_t>(a0) * b1;
    const uint64_t p10 = static_cast<uint64_t>(a1) * low, p11 = static_cast<uint64_t>(a1) * b1;
    const uint64_t middle = (p00 >> 32) + static_cast<uint32_t>(p01) + static_cast<uint32_t>(p10);
    const uint64_t quotient = (p11 + (p01 >> 32) + (p10 >> 32) + (middle >> 32)) >> 11;
#else
    const uint64_t quotient = value / 1000000000u;
#endif
    const uint32_t remainder = static_cast<uint32_t>(value) - static_cast<uint32_t>(quotient) * 1000000000u;
    value = quotient;
    return remainder;
}

// Writes `value`'s digits so that they end just before `end`; returns the first digit's position. No leading zeros
// ("0" for zero).
inline char* write_u32(char* end, uint32_t value)
{
    while (value >= 100) {
        const uint32_t pair = (value % 100) * 2;
        value /= 100;
        *--end = kPairs[pair + 1];
        *--end = kPairs[pair];
    }
    if (value >= 10) {
        *--end = kPairs[value * 2 + 1];
        *--end = kPairs[value * 2];
    }
    else *--end = static_cast<char>('0' + value);
    return end;
}

// Exactly 9 digits (leading zeros kept) of `value` < 1,000,000,000, ending just before `end`.
inline char* write_9(char* end, uint32_t value)
{
    for (int i = 0; i < 4; ++i) {
        const uint32_t pair = (value % 100) * 2;
        value /= 100;
        *--end = kPairs[pair + 1];
        *--end = kPairs[pair];
    }
    *--end = static_cast<char>('0' + value);
    return end;
}

// The same for a 64-bit value; at most 20 digits.
inline char* write_u64(char* end, uint64_t value)
{
    while (value > 0xFFFFFFFFull) {
        end = write_9(end, divide_1e9(value));
    }
    return write_u32(end, static_cast<uint32_t>(value));
}

// The magnitude of a signed value as unsigned (INT64_MIN included), as the former code computed it.
inline uint64_t magnitude(int64_t value)
{
    return value < 0 ? (~static_cast<uint64_t>(value) + 1) : static_cast<uint64_t>(value);
}

// The former display_format pad_int ("{0:00}"-style: "-" for a negative value, then the magnitude's digits with
// leading zeros up to `width` digits), written forward from `out`; returns the end. Writes at most
// 11 characters, or 1 + `width` when that is more.
inline char* put_padded(char* out, int32_t value, int width)
{
    char buffer[10];
    char* const end = buffer + sizeof buffer;
    const char* first = write_u32(end, static_cast<uint32_t>(magnitude(value)));
    if (value < 0) *out++ = '-';
    for (int count = static_cast<int>(end - first); count < width; ++count) *out++ = '0';
    while (first != end) *out++ = *first++;
    return out;
}

} // namespace digits
} // namespace format
} // namespace midibn
