#pragma once
#include <stdint.h>

typedef struct {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rbp, rdi, rsi, rdx, rcx, rbx, rax;
} arch_interrupt_regs_t;

typedef struct {
    uint64_t rip, cs, rflags, rsp, ss;
} arch_interrupt_sregs_t;

typedef struct {
    uint64_t vector, error, interrupt_data;
    arch_interrupt_regs_t* regs;
    arch_interrupt_sregs_t* state;
    bool is_user;
} arch_interrupt_frame_t;

typedef struct {
    arch_interrupt_regs_t regs;
    uint64_t vector, error;
    arch_interrupt_sregs_t state;
} arch_interrupt_idt_frame_t;

typedef struct {
    bool enabled;
} arch_interrupt_state_t;

/**
 * @brief Gets the userspace instruction pointer from an interrupt register frame
 * @return The userspace instruction pointer
 * @note Only valid on syscall frames
 */
[[nodiscard]] static inline uint64_t arch_interrupt_regs_syscall_get_user_ip(arch_interrupt_regs_t* regs) {
    return regs->rcx;
}

/**
 * @brief Gets the userspace global pointer from an interrupt register frame
 */
[[nodiscard]] static inline uint64_t arch_interrupt_regs_syscall_get_user_gp(arch_interrupt_regs_t* regs) {
    (void) regs;
    return 0;
}

/**
 * @brief Gets the current interrupt state
 * @return The current interrupt state
 */
[[nodiscard]] arch_interrupt_state_t arch_interrupt_get_state();

/**
 * @brief Disables interrupts and returns the previous interrupt state
 * @return The previous interrupt state before disabling
 */
[[nodiscard]] arch_interrupt_state_t arch_interrupt_disable();

/**
 * @brief Enables interrupts and returns the previous interrupt state
 * @return The previous interrupt state before enabling
 */
[[nodiscard]] arch_interrupt_state_t arch_interrupt_enable();

/**
 * @brief Restores the interrupt state to the given state
 */
void arch_interrupt_restore(arch_interrupt_state_t state);
