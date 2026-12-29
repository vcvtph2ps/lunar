#pragma once

static inline unsigned int __ia64_nofp_clz64(unsigned long long x) { // NOLINT
    unsigned int n = 0;

    if(x == 0) {
        return 64;
    }
    if((x & 0xffffffff00000000ULL) == 0) {
        n += 32;
        x <<= 32;
    }
    if((x & 0xffff000000000000ULL) == 0) {
        n += 16;
        x <<= 16;
    }
    if((x & 0xff00000000000000ULL) == 0) {
        n += 8;
        x <<= 8;
    }
    if((x & 0xf000000000000000ULL) == 0) {
        n += 4;
        x <<= 4;
    }
    if((x & 0xc000000000000000ULL) == 0) {
        n += 2;
        x <<= 2;
    }
    if((x & 0x8000000000000000ULL) == 0) {
        n += 1;
    }

    return n;
}

static inline unsigned int __ia64_nofp_clz32(unsigned int x) { // NOLINT
    return __ia64_nofp_clz64((unsigned long long) x) - 32;
}

#define __builtin_clz(x) __ia64_nofp_clz32((unsigned int) (x)) // NOLINT
#define __builtin_clzl(x) __ia64_nofp_clz64((unsigned long long) (x)) // NOLINT
#define __builtin_clzll(x) __ia64_nofp_clz64((unsigned long long) (x)) // NOLINT
