#pragma once
#include <stdint.h>

#define ARCH_PAL_PTCE_INFO 6
#define ARCH_PAL_FREQ_BASE 13
#define ARCH_PAL_FREQ_RATIOS 14

typedef struct {
    int64_t status;
    uint64_t v0;
    uint64_t v1;
    uint64_t v2;
} arch_pal_retval_t;

extern uintptr_t g_arch_pal_entry;

/// @brief Call PAL with static calling convention
arch_pal_retval_t arch_pal_call_static(uint64_t index, uint64_t a1, uint64_t a2, uint64_t a3);

/// @brief setup the platform pal entry point
void arch_pal_init(void);
