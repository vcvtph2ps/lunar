#pragma once

#define ARCH_SAL_STATE_OFF_ENTRY_VA 0
#define ARCH_SAL_STATE_OFF_GP 8
#define ARCH_SAL_STATE_SIZE 16

#ifndef __ASSEMBLER__

#include <stdint.h>

typedef struct {
    uint64_t entry_va;
    uint64_t gp;
} arch_sal_state_t;

#endif
