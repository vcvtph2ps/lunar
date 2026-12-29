#pragma once

#include <stdint.h>

#if defined(__x86_64__)
#define IPL_PENDING_VECTORS 256
#elif defined(__riscv) && __riscv_xlen == 64
#define IPL_PENDING_VECTORS 2048
#elif defined(__ia64__)
#define IPL_PENDING_VECTORS 256
#else
#error "Unknown architecture"
#endif

typedef enum {
    /// @brief Preemptable
    IPL_PASSIVE = 0,

    /// @brief Non-preemptable, DPCs are masked above, and are ran when lowering below this level
    IPL_DISPATCH = 2,

    /// @brief Lowest device/hardirq level. Device interrupts occupy the levels between IPL_DISPATCH and IPL_HIGH_LEVEL
    IPL_DEVICE = 3,

    /// @brief All interrupts are masked
    IPL_HIGH_LEVEL = 15
} ipl_t;

typedef struct {
    uint32_t current;
    uint32_t hw;
    bool dispatching;
    bool in_dpc;

    /// @brief Bitmap of interrupts that were taken while masked
    uint64_t pending[IPL_PENDING_VECTORS / 64];
} ipl_state_t;

struct arch_cpu_local;

/// @brief Raise the processor's IPL to new_ipl if it is higher than the current level. Returns the previous level
ipl_t ipl_raise(ipl_t new_ipl);

/// @brief Raise the processor's IPL to at least min_ipl, leaving it untouched if it is already higher, Returns the previous level
ipl_t ipl_ensure(ipl_t min_ipl);

/// @brief Lower the processor's IPL to old_ipl
/// @note Will execute defered work/interrupts if ipl is lowered below IPL_DISPATCH
void ipl_lower(ipl_t old_ipl);

/// @brief Reads and returns the current IPL
ipl_t ipl_read(void);

/// @brief Assert that the IPL is at least min_ipl
void ipl_assert_minimum(ipl_t min_ipl);

/// @brief Initialize the IPL state for the current CPU
void ipl_init(void);

/// @brief Record an interrupt that was taken while at or below the current IPL
void ipl_pending_add(uint16_t vector);

/// @brief Raise the hardware level up to the current software level
void ipl_hw_raise(void);

/// @brief Translate an interrupt vector into its IPL level
ipl_t ipl_arch_vector_ipl(uint16_t vector);

/// @brief Set the hardware ipl so that only interrupts above @p ipl may be delivered
void ipl_arch_set_hw(ipl_t ipl);

/// @brief Dispatch a previously deferred interrupt as if it had just been taken
void ipl_arch_dispatch(uint16_t vector);
