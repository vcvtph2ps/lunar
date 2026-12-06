#include <arch/riscv64/internal/csr.h>
#include <arch/riscv64/interrupts/interrupt.h>
#include <common/arch.h>
#include <common/cpu_local.h>
#include <common/interrupts/interrupt.h>
#include <common/log.h>
#include <common/userspace/signal.h>
#include <stdint.h>

#define SCAUSE_INTERRUPT_BIT (1ull << 63)
#define SCAUSE_ECALL_FROM_USER 8

void riscv64_dispatch_interrupt(arch_interrupt_frame_t* frame);
void riscv64_dispatch_syscall(arch_interrupt_regs_t* regs);
void riscv64_dispatch_exception(arch_interrupt_frame_t* frame, uint64_t cause, bool is_user);

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wmissing-prototypes"

/// @brief Entry point for all traps and interrupts from the low level stub
void riscv64_trap_dispatch(arch_interrupt_frame_t* frame) {
    bool is_interrupt = (frame->scause & SCAUSE_INTERRUPT_BIT) != 0;
    uint64_t cause = frame->scause & ~SCAUSE_INTERRUPT_BIT;
    bool is_user = (frame->sstatus & ARCH_CSR_SSTATUS_SPP) == 0;

    if(is_interrupt) {
        riscv64_dispatch_interrupt(frame);
        return;
    }

    if(cause == SCAUSE_ECALL_FROM_USER && is_user) {
        riscv64_dispatch_syscall(frame);
        return;
    }

    riscv64_dispatch_exception(frame, cause, is_user);
}

#pragma clang diagnostic pop
