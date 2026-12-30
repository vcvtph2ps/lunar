#pragma once
#include <arch/ia64/internal/asm_defs.h>
#include <stdint.h>

typedef struct {
    uint64_t iip;
    uint64_t ipsr;
    uint64_t ifs;
    uint64_t isr;
    uint64_t ifa;
    uint64_t iim;
    uint64_t iipa;
} arch_interrupt_control_t;

typedef struct {
    uint64_t r1, r2, r3, r4, r5, r6, r7, r8, r9, r10, r11, r12, r13, r14, r15;
    uint64_t pr;
    uint64_t b0, b1, b2, b3, b4, b5, b6, b7;
    uint64_t ar_pfs;
    uint64_t ar_unat;
    uint64_t ar_rsc;
    uint64_t ar_bspstore;
    uint64_t ar_rnat;

    arch_interrupt_control_t control;

    uint64_t new_rse_size;
} arch_interrupt_regs_t;

typedef struct {
    arch_interrupt_regs_t regs;
    uint64_t vector;
    uint64_t ar_ccv;

    /// RSE source address for the fork trampoline
    uint64_t fork_rse_src;
    union {
        /// RSE base used by ia64_userspace_return for ar.rsc/loadrs
        uint64_t load_base;
        /// Dirty partition size for the fork trampoline
        uint64_t fork_size;
    } rse;
    /// Saved r13
    uint64_t user_r13;

    bool is_user;
    uint64_t ar_lc;
    uint64_t r16, r17, r18, r19, r20, r21, r22, r23;
    uint64_t r24, r25, r26, r27, r28, r29, r30, r31;
    uint64_t fp_scratch[10][2];
    uint64_t ar_fpsr;
    uint64_t ar_unat_shadow;
} arch_interrupt_frame_t;

typedef struct {
    bool enabled;
} arch_interrupt_state_t;

/**
 * @brief Gets the userspace instruction pointer from an interrupt register frame
 * @return The userspace return instruction pointer
 * @note Only valid on syscall frames
 */
[[nodiscard]] static inline uint64_t arch_interrupt_regs_syscall_get_user_ip(arch_interrupt_regs_t* regs) {
    return regs->control.iip;
}

/**
 * @brief Gets the userspace global pointer from an interrupt register frame
 * @note Only valid on syscall frames
 */
[[nodiscard]] static inline uint64_t arch_interrupt_regs_syscall_get_user_gp(arch_interrupt_regs_t* regs) {
    return regs->r1;
}

/// @brief Gets the current interrupt state
[[nodiscard]] arch_interrupt_state_t arch_interrupt_get_state();

/// @brief Disables external interrupts and returns the previous state
[[nodiscard]] arch_interrupt_state_t arch_interrupt_disable();

/// @brief Enables external interrupts and returns the previous state
[[nodiscard]] arch_interrupt_state_t arch_interrupt_enable();

/// @brief Restores the external interrupt state
void arch_interrupt_restore(arch_interrupt_state_t state);
