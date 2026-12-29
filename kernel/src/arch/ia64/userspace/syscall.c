#include <arch/ia64/internal/asm_defs.h>
#include <arch/ia64/interrupts/interrupt.h>
#include <arch/ia64/userspace/syscall.h>
#include <common/assert.h>
#include <common/interrupts/interrupt.h>
#include <common/log.h>
#include <common/userspace/signal.h>
#include <common/userspace/syscall.h>
#include <lib/helpers.h>
#include <lib/types.h>

extern void ia64_userspace_return(arch_interrupt_frame_t* frame);

DIAG_PUSH
DIAG_IGNORE("-Wmissing-prototypes")

/// @note Syscalls are `break 0` instructions handled on the break vector
void arch_syscall_init() {}

DIAG_POP

#define IA64_SYSCALL_BREAK_IMMEDIATE 0

/// @note syscall number in r15, arguments in r6-r11, result in r14, error in r2
void arch_syscall_dispatch_break(arch_interrupt_frame_t* frame) {
    /// cr.iim holds the zero extended 21 bit break immediate
    const uint64_t immediate = frame->regs.control.iim;
    if(immediate != IA64_SYSCALL_BREAK_IMMEDIATE) {
        LOG_FAIL("Unexpected break immediate 0x%lx at 0x%lx\n", immediate, frame->regs.control.iip);
        arch_panic_int(frame);
    }

    /// cr.iip/cr.ipsr.ri identify the break slot and it has not retired
    /// Advance RI past the instruction, carry into IIP if needed
    uint64_t ri = (frame->regs.control.ipsr & IA64_IPSR_RI_MASK) >> IA64_IPSR_RI_SHIFT;
    ri += 1;
    if(ri >= 3) {
        ri = 0;
        frame->regs.control.iip += 16;
    }
    frame->regs.control.ipsr = (frame->regs.control.ipsr & ~IA64_IPSR_RI_MASK) | (ri << IA64_IPSR_RI_SHIFT);

    syscall_args_t args = {
        .args = {
            frame->regs.r6,
            frame->regs.r7,
            frame->regs.r8,
            frame->regs.r9,
            frame->regs.r10,
            frame->regs.r11,
        },
        .syscall_nr = frame->regs.r15,
        .user_rsp = frame->regs.r12,
        .regs = &frame->regs,
    };

    syscall_ret_t ret = syscall_dispatch(&args);

    /// Result in r14, error flag in r2, saved r13 restored on return
    frame->regs.r14 = ret.value;
    frame->regs.r2 = ret.is_error ? 1 : 0;

    /// Deliver any signal queued during the syscall before returning
    if(signal_userspace_prepare_return(frame)) {
        signal_arch_enter_handler(frame);
    }

    ia64_userspace_return(frame);
    ASSERT_UNREACHABLE();
}
