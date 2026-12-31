/* Position-independent integer helpers for RV32 ELF modules. The SDK's libgcc
 * has fixed-address tables in some of these routines. Keep them private to
 * each module so it can also run on hosts with the original native ABI. */
#include <stdint.h>
#include <stdbool.h>

int __clzsi2(uint32_t value)
{
    int count = 32;
    while (value) {
        value >>= 1;
        --count;
    }
    return count;
}

int __ctzsi2(uint32_t value)
{
    if (!value) return 32;
    int count = 0;
    while (!(value & 1U)) {
        value >>= 1;
        ++count;
    }
    return count;
}

int __clzdi2(uint64_t value)
{
    uint32_t high = (uint32_t)(value >> 32);
    return high ? __clzsi2(high) : 32 + __clzsi2((uint32_t)value);
}

int __ctzdi2(uint64_t value)
{
    uint32_t low = (uint32_t)value;
    return low ? __ctzsi2(low) : 32 + __ctzsi2((uint32_t)(value >> 32));
}

static uint64_t divide_unsigned(uint64_t numerator, uint64_t denominator,
                                uint64_t *remainder)
{
    if (!denominator) __builtin_trap();
    uint64_t quotient = 0;
    uint64_t rest = 0;
    for (unsigned bit = 0; bit < 64; ++bit) {
        bool overflow = (rest >> 63) != 0;
        rest = (rest << 1) | (numerator >> 63);
        numerator <<= 1;
        quotient <<= 1;
        if (overflow || rest >= denominator) {
            rest -= denominator;
            quotient |= 1U;
        }
    }
    if (remainder) *remainder = rest;
    return quotient;
}

static uint64_t magnitude(int64_t value)
{
    return value < 0 ? 0U - (uint64_t)value : (uint64_t)value;
}

uint64_t __udivdi3(uint64_t numerator, uint64_t denominator)
{
    return divide_unsigned(numerator, denominator, 0);
}

uint64_t __umoddi3(uint64_t numerator, uint64_t denominator)
{
    uint64_t remainder;
    divide_unsigned(numerator, denominator, &remainder);
    return remainder;
}

int64_t __divdi3(int64_t numerator, int64_t denominator)
{
    uint64_t quotient = divide_unsigned(magnitude(numerator), magnitude(denominator), 0);
    return (int64_t)((numerator < 0) != (denominator < 0) ? 0U - quotient : quotient);
}

int64_t __moddi3(int64_t numerator, int64_t denominator)
{
    uint64_t remainder;
    divide_unsigned(magnitude(numerator), magnitude(denominator), &remainder);
    return (int64_t)(numerator < 0 ? 0U - remainder : remainder);
}

float __floatundisf(uint64_t value)
{
    if (value < (UINT64_C(1) << 24)) return (float)(uint32_t)value;
    unsigned shift = 0;
    uint64_t mantissa = value;
    bool guard = false;
    bool sticky = false;
    while (mantissa >= (UINT64_C(1) << 24)) {
        sticky |= guard;
        guard = (mantissa & 1U) != 0;
        mantissa >>= 1;
        ++shift;
    }
    if (guard && (sticky || (mantissa & 1U))) {
        if (++mantissa == (UINT64_C(1) << 24)) {
            mantissa >>= 1;
            ++shift;
        }
    }
    union { uint32_t bits; float value; } result = {
        .bits = ((127U + 23U + shift) << 23) | ((uint32_t)mantissa & 0x7fffffU),
    };
    return result.value;
}

float __floatdisf(int64_t value)
{
    float result = __floatundisf(magnitude(value));
    return value < 0 ? -result : result;
}
