#pragma once
#include <arch/ia64/internal/asm_defs.h>
#include <stdint.h>

// NOLINTBEGIN

#define IA64_IVR_SPURIOUS 15

/// @brief Serialize instruction stream operations
#define ia64_srlz_i() __asm__ volatile("srlz.i;;" ::: "memory")

/// @brief Serialize data accesses
#define ia64_srlz_d() __asm__ volatile("srlz.d;;" ::: "memory")

/// @brief Read a system register
#define IA64_READ_REG(REG)                               \
    ({                                                   \
        uint64_t value;                                  \
        __asm__ volatile("mov %0 = " REG : "=r"(value)); \
        value;                                           \
    })

/// @brief Write a system register
#define IA64_WRITE_REG(REG, VALUE)                                      \
    do {                                                                \
        uint64_t value = (uint64_t) (VALUE);                            \
        __asm__ volatile("mov " REG " = %0;;" ::"r"(value) : "memory"); \
    } while(0)

/// @brief Write a system register and data serialize
#define IA64_WRITE_REG_SRLZ(REG, VALUE)                                             \
    do {                                                                            \
        uint64_t value = (uint64_t) (VALUE);                                        \
        __asm__ volatile("mov " REG " = %0;;\n\tsrlz.d;;" ::"r"(value) : "memory"); \
    } while(0)

/// @brief Read the processor status register
#define ia64_read_psr() IA64_READ_REG("psr")

/// @brief Read the pending external interrupt vector
/// @note clears the pending bit and marks the vector in-service
#define ia64_read_ivr() IA64_READ_REG("cr.ivr")

/// @brief Read the logical id register
/// @note id = bits 31:24, eid = bits 23:16
#define ia64_read_lid() IA64_READ_REG("cr.lid")

/// @brief Retire the highest priority in service external interrupt
#define ia64_write_eoi()                                                \
    do {                                                                \
        __asm__ volatile("mov cr.eoi = r0;;\n\tsrlz.d;;" ::: "memory"); \
    } while(0)

/// @brief Set the external interrupt priority mask (cr.tpr)
/// @note TPR.mic masks vectors whose class (vector >> 4) is <= mic
#define ia64_write_tpr(value) IA64_WRITE_REG_SRLZ("cr.tpr", value)

/// @note all kr* registers are accessible from userspace, sadly this is tradeoff we have to make

/// @brief Set the physical per cpu struct pointer
#define ia64_set_cpu_local_kr(value) IA64_WRITE_REG("ar.k7", value)

/// @brief Set the virtual per cpu struct pointer
#define ia64_set_cpu_local_kr_virt(value) IA64_WRITE_REG("ar.k6", value)

/// @brief All user and kernel code runs in register bank 1, so an interruption's forced switch to bank 0 gives 16 scratch registers
void ia64_select_bank1(void);

/// @brief Read the global pointer
#define ia64_read_gp() IA64_READ_REG("r1")

/// @brief Read the interval time counter
#define ia64_read_itc() IA64_READ_REG("ar.itc")

/// @brief Set the interval timer match
/// @note an Interval Timer interrupt is raised when ar.itc reaches the match value
#define ia64_set_itm(value) IA64_WRITE_REG_SRLZ("cr.itm", value)

/// @brief Set the interval timer vector
#define ia64_set_itv(value) IA64_WRITE_REG_SRLZ("cr.itv", value)

// NOLINTEND
