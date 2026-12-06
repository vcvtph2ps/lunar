#include <arch/x86_64/interrupts/interrupt.h>
#include <common/arch.h>
#include <common/cpu_local.h>
#include <common/interrupts/interrupt.h>
#include <common/sched/thread.h>
#include <common/userspace/signal.h>
#include <uapi/signal.h>

extern interrupt_handler_fn_t g_handlers[256];
extern void* g_handler_contexts[256];

/// @brief Convert an exception vector to the signal it raises on the faulting thread
/// @return The signal number, or -1 if the exception is fatal
static int exception_vector_to_signal(uint64_t vector) {
    switch(vector) {
        case 0x00: return UAPI_SIGNAL_FPE; // #DE divide error
        case 0x01: return UAPI_SIGNAL_TRAP; // #DB debug exception
        case 0x03: return UAPI_SIGNAL_TRAP; // #BP breakpoint
        case 0x04: return UAPI_SIGNAL_SEGV; // #OF overflow
        case 0x05: return UAPI_SIGNAL_SEGV; // #BR bound range exceeded
        case 0x06: return UAPI_SIGNAL_ILL; // #UD undefined opcode
        case 0x07: return UAPI_SIGNAL_ILL; // #NM device not available
        case 0x09: return UAPI_SIGNAL_FPE; // coprocessor segment overrun
        case 0x0A: return UAPI_SIGNAL_SEGV; // #TS invalid TSS
        case 0x0B: return UAPI_SIGNAL_BUS; // #NP segment not present
        case 0x0C: return UAPI_SIGNAL_BUS; // #SS stack segment fault
        case 0x0D: return UAPI_SIGNAL_SEGV; // #GP general protection fault
        case 0x10: return UAPI_SIGNAL_FPE; // #MF x87 floating point error
        case 0x11: return UAPI_SIGNAL_BUS; // #AC alignment check
        case 0x13: return UAPI_SIGNAL_FPE; // #XM SIMD floating point exception
        case 0x14: return UAPI_SIGNAL_SEGV; // #VE virtualization exception
        case 0x15: return UAPI_SIGNAL_SEGV; // #CP control protection exception
        default:   return -1; // #NMI, #DF, #MC and friends are unrecoverable
    }
}

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wmissing-prototypes"

void x86_64_dispatch_exception(arch_interrupt_frame_t* frame) {
    /// A kernel mode exception is always fatal
    if(!frame->is_user) {
        arch_panic_int(frame);
    }

    /// Exceptions run at the IPL of the code we interrupted,
    (void) arch_interrupt_enable();

    if(g_handlers[frame->vector] != nullptr) {
        g_handlers[frame->vector](frame, g_handler_contexts[frame->vector]);
    } else {
        int signal_number = exception_vector_to_signal(frame->vector);
        if(signal_number < 0) {
            arch_panic_int(frame);
        }

        thread_t* thread = &CPU_LOCAL_GET_CURRENT_THREAD()->common;
        uapi_signal_info_t info = { .signal_number = signal_number, .code = UAPI_SIGNAL_KERNEL, .addr = (void*) frame->state->rip };
        signal_thread(thread, signal_number, &info);
    }

    /// On the way back to userspace, complete any pending page fault fix up and deliver any queued signal
    (void) signal_userspace_prepare_return(frame);
}

#pragma clang diagnostic pop
