#include <stdint.h>
// We cannot use libgcc on itanium due to it potentially clobbering floating point registers

static inline uint64_t udivmod64(uint64_t dividend, uint64_t divisor, uint64_t* remainder_out) {
    if(divisor > dividend) {
        *remainder_out = dividend;
        return 0;
    }

    int shift = __builtin_clzll(divisor | 1) - __builtin_clzll(dividend | 1);
    uint64_t shifted_divisor = divisor << shift;
    uint64_t quotient = 0;

    do {
        uint64_t quotient_bit = (dividend >= shifted_divisor);
        dividend -= shifted_divisor & (0 - quotient_bit);
        quotient = (quotient << 1) | quotient_bit;
        shifted_divisor >>= 1;
    } while(shift-- != 0);

    *remainder_out = dividend;
    return quotient;
}

uint64_t __udivdi3(uint64_t dividend, uint64_t divisor); // NOLINT
uint64_t __udivdi3(uint64_t dividend, uint64_t divisor) {
    uint64_t remainder;
    return udivmod64(dividend, divisor, &remainder);
}

uint64_t __umoddi3(uint64_t dividend, uint64_t divisor); // NOLINT
uint64_t __umoddi3(uint64_t dividend, uint64_t divisor) {
    uint64_t remainder;
    udivmod64(dividend, divisor, &remainder);
    return remainder;
}
