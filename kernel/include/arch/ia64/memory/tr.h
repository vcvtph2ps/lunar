#pragma once
#include <lib/types.h>
#include <stddef.h>
#include <stdint.h>

/// @brief Read the implemented data TR count from PAL and cache it
/// @note Must run once before the kernel switches to its own page tables
void arch_tr_detect(void);

/// @brief Reset this core's TR slot allocator, Call once per core before ia64_tr_alloc()
void arch_tr_init(void);

/// @brief Reserve a free data TR slot on this core
/// @return The slot index, or -1 if every slot is in use
int arch_tr_alloc(void);

/// @brief Point @p slot at [vaddr, vaddr + size) -> [paddr, paddr + size), replacing whatever the slot mapped before
/// @param vaddr Virtual base, aligned to @p size
/// @param paddr Physical base, aligned to @p size, the range must be contiguous
/// @param size Mapping size, a power of two and at least the base page size
void arch_tr_set(int slot, uintptr_t vaddr, phys_addr_t paddr, size_t size);
