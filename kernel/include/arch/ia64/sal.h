#pragma once
#include <lib/types.h>
#include <stdint.h>

#define ARCH_SAL_SET_VECTORS 0x01000000ULL
#define ARCH_SAL_VECTOR_OS_BOOT_RENDEZ 2

/// @brief Call a SAL procedure
int64_t arch_sal_call(uint64_t index, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6, uint64_t a7);

/// @brief Whether SAL was found and is callable
bool arch_sal_available(void);

/// @brief Map the SAL entry point and cache the entry VA and GP value from the boot info
void arch_sal_init(void);
