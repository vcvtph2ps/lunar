#pragma once
#include <arch/ia64/internal/asm_defs.h>
#include <lib/types.h>
#include <stdint.h>


/// Virtual base of the Processor Interrupt Block
extern uintptr_t g_arch_pib_base;
#define ARCH_PIB_IPI_REGION_SIZE ((size_t) 1 << 20)
#define ARCH_PIB_IPI_ID_SHIFT 12
#define ARCH_PIB_IPI_EID_SHIFT 4

/// @brief Address of the IPI register of the processor with the given LID key
/// @param pib_base Virtual base of the mapped Processor Interrupt Block
/// @param lid_key (eid << 8) | id
static inline uintptr_t arch_pib_ipi_address(uintptr_t pib_base, uint64_t lid_key) {
    uint64_t id = lid_key & IA64_LID_ID_MASK;
    uint64_t eid = (lid_key >> IA64_LID_KEY_EID_SHIFT) & IA64_LID_EID_MASK;
    return pib_base | (id << ARCH_PIB_IPI_ID_SHIFT) | (eid << ARCH_PIB_IPI_EID_SHIFT);
}

/// @brief Send a INT delivery mode IPI on the target processor
static inline void arch_pib_send_ipi(uintptr_t pib_base, uint64_t lid_key, uint8_t vector) {
    uintptr_t address = arch_pib_ipi_address(pib_base, lid_key);
    __asm__ volatile("st8.rel [%0] = %1" ::"r"(address), "r"((uint64_t) vector) : "memory");
}
