#include <arch/ia64/cpu_local.h>
#include <arch/ia64/fpswa.h>
#include <arch/ia64/hardware/iosapic.h>
#include <arch/ia64/internal/asm_defs.h>
#include <arch/ia64/interrupts/interrupt.h>
#include <arch/ia64/machine.h>
#include <arch/ia64/userspace/syscall.h>
#include <common/arch.h>
#include <common/assert.h>
#include <common/cpu_local.h>
#include <common/interrupts/dpc.h>
#include <common/interrupts/interrupt.h>
#include <common/ipl.h>
#include <common/log.h>
#include <common/sched/sched.h>
#include <common/sync/spinlock.h>
#include <common/sync/wait_obj.h>
#include <common/userspace/signal.h>
#include <lib/helpers.h>
#include <memory/ptm.h>
#include <memory/vma.h>

#define IA64_FRAME_IS_USER(frame) ((((frame)->regs.control.ipsr) & IA64_PSR_CPL_MASK) != 0)

void ia64_handle_interrupt(arch_interrupt_frame_t* frame);

[[nodiscard]] arch_interrupt_state_t arch_interrupt_get_state() {
    return (arch_interrupt_state_t) { .enabled = (ia64_read_psr() & IA64_PSR_I) != 0 };
}

[[nodiscard]] arch_interrupt_state_t arch_interrupt_disable() {
    arch_interrupt_state_t state = arch_interrupt_get_state();
    __asm__ volatile("rsm psr.i;;" ::: "memory");
    return state;
}

[[nodiscard]] arch_interrupt_state_t arch_interrupt_enable() {
    arch_interrupt_state_t state = arch_interrupt_get_state();
    __asm__ volatile("ssm psr.i;;" ::: "memory");
    return state;
}

void arch_interrupt_restore(arch_interrupt_state_t state) {
    if(state.enabled) {
        __asm__ volatile("ssm psr.i;;" ::: "memory");
    } else {
        __asm__ volatile("rsm psr.i;;" ::: "memory");
    }
}

static spinlock_no_int_t g_interrupt_handler_lock = SPINLOCK_NO_INT_INIT;
interrupt_handler_fn_t g_handlers[256] = {};
void* g_handler_contexts[256] = {};

void interrupt_set_hardirq_handler(uint8_t vector, interrupt_handler_fn_t handler, void* ctx) {
    ipl_t state = spinlock_noint_acquire(&g_interrupt_handler_lock);
    assert(g_handlers[vector] == nullptr && "Interrupt handler already registered for vector");
    g_handlers[vector] = handler;
    g_handler_contexts[vector] = ctx;
    spinlock_noint_release(&g_interrupt_handler_lock, state);
}

static void softirq_handler(arch_interrupt_frame_t* frame, void* ctx) {
    (void) frame;
    dpc_queue(ctx);
}

void interrupt_set_softirq_handler(uint8_t vector, dpc_t* dpc) {
    ipl_t state = spinlock_noint_acquire(&g_interrupt_handler_lock);
    assert(g_handlers[vector] == nullptr && "Interrupt handler already registered for vector");
    g_handlers[vector] = softirq_handler;
    g_handler_contexts[vector] = dpc;
    spinlock_noint_release(&g_interrupt_handler_lock, state);
}

static void signal_wake_obj_handler_dpc(void* ctx) {
    wait_obj_signal(ctx, 1);
}

void interrupt_set_waitobj_handler(uint8_t vector, wait_obj_t* wait_obj) {
    if(wait_obj->type == WAIT_OBJ_SEMAPHORE) {
        ASSERT_TODO();
    }

    dpc_t* item = dpc_create(signal_wake_obj_handler_dpc, wait_obj);
    interrupt_set_softirq_handler(vector, item);
}

void interrupt_init(uint32_t core_id) {
    (void) core_id;
}

void interrupt_set_usermode_stack(uint64_t stack_pointer) {
    (void) stack_pointer;
}

static void ia64_run_handler(uint16_t vector, arch_interrupt_frame_t* frame) {
    if(g_handlers[vector] != nullptr) {
        g_handlers[vector](frame, g_handler_contexts[vector]);
    } else {
        LOG_WARN("No handler registered for interrupt vector 0x%02x\n", vector);
    }
}

static void ia64_handle_external(arch_interrupt_frame_t* frame) {
    uint64_t ivr = ia64_read_ivr();
    uint8_t vector = (uint8_t) (ivr & 0xff);

    if(vector == IA64_IVR_SPURIOUS) {
        return;
    }

    ipl_t level = ipl_arch_vector_ipl(vector);

    if((uint32_t) level <= (uint32_t) ipl_read()) {
        ipl_pending_add(vector);
        ipl_hw_raise();
        return;
    }

    ipl_t saved = ipl_raise(level);

    bool is_threaded = CPU_LOCAL_READ(scheduler.threaded);
    bool is_outmost = false;

    if(is_threaded) {
        is_outmost = !CPU_LOCAL_GET_CURRENT_THREAD()->common.in_interrupt_handler;
        if(is_outmost) {
            CPU_LOCAL_GET_CURRENT_THREAD()->common.in_interrupt_handler = true;
        }
        (void) arch_interrupt_enable();
    }

    ia64_run_handler(vector, frame);

    ia64_write_eoi();
    arch_iosapic_eoi(vector);

    if(is_threaded) {
        ipl_lower(saved);

        if(is_outmost) {
            CPU_LOCAL_GET_CURRENT_THREAD()->common.in_interrupt_handler = false;
        }

        if(frame->is_user) {
            (void) signal_userspace_prepare_return(frame);
        }
    } else {
        ipl_lower(saved);
    }
}

[[noreturn]] static void ia64_handle_break(arch_interrupt_frame_t* frame) {
    if(!frame->is_user) {
        uint64_t imm = frame->regs.control.iim;
        arch_panic("IA-64 break instruction in kernel mode (immediate 0x%lx) at 0x%lx\n", imm, frame->regs.control.iip);
        ASSERT_UNREACHABLE();
    }

    arch_syscall_dispatch_break(frame);
    ASSERT_UNREACHABLE();
}

/// @brief Handle a floating point fault or trap that cannot be emulated
static void ia64_fp_unemulatable(arch_interrupt_frame_t* frame) {
    if(!frame->is_user) {
        arch_panic_int(frame);
    }

    thread_t* thread = &CPU_LOCAL_GET_CURRENT_THREAD()->common;
    uapi_signal_info_t info = {
        .signal_number = UAPI_SIGNAL_FPE,
        .code = UAPI_SIGNAL_KERNEL,
        .addr = (void*) frame->regs.control.iip,
    };
    signal_thread(thread, UAPI_SIGNAL_FPE, &info);

    (void) signal_userspace_prepare_return(frame);
}

/// @brief Handle a floating point fault or trap by emulating it through FPSWA
static void ia64_handle_fp_exception(arch_interrupt_frame_t* frame, bool is_fault) {
    if(!arch_fpswa_available()) {
        LOG_FAIL("Floating point %s at 0x%lx but FPSWA is not available\n", is_fault ? "fault" : "trap", frame->regs.control.iip);
        ia64_fp_unemulatable(frame);
        return;
    }

    uintptr_t bundle = frame->regs.control.iip;
    if(!is_fault && ((frame->regs.control.ipsr & IA64_IPSR_RI_MASK) >> IA64_IPSR_RI_SHIFT) == 0) {
        bundle -= 16;
    }

    arch_fpswa_request_t request = {
        .trap_type = is_fault ? ARCH_FPSWA_TRAP_TYPE_FAULT : ARCH_FPSWA_TRAP_TYPE_TRAP,
        .bundle = bundle,
        .ipsr = frame->regs.control.ipsr,
        .fpsr = frame->ar_fpsr,
        .isr = frame->regs.control.isr,
        .preds = frame->regs.pr,
        .ifs = frame->regs.control.ifs,
        .fp_scratch = (uintptr_t) frame->fp_scratch,
    };

    if(!arch_fpswa_handle_exception(&request)) {
        LOG_FAIL("FPSWA could not emulate the floating point %s at 0x%lx\n", is_fault ? "fault" : "trap", bundle);
        ia64_fp_unemulatable(frame);
        return;
    }

    frame->regs.control.ipsr = request.ipsr;
    frame->regs.control.isr = request.isr;
    frame->regs.control.ifs = request.ifs;
    frame->regs.pr = request.preds;
    frame->ar_fpsr = request.fpsr;

    if(is_fault) {
        frame->regs.control.iip += 16;
    }

    LOG_DBGL("FPSWA: emulated floating point %s at 0x%lx\n", is_fault ? "fault" : "trap", bundle);
}

static void ia64_handle_page_fault(arch_interrupt_frame_t* frame) {
    if(!frame->is_user) {
        arch_panic_int(frame);
        return;
    }

    vma_fault_reason_t reason = VMA_FAULT_NOT_PRESENT;
    if(frame->regs.control.isr & IA64_ISR_W) {
        thread_t* thread = &CPU_LOCAL_GET_CURRENT_THREAD()->common;
        uintptr_t physical;
        if(thread->process != nullptr && ptm_physical(thread->process->address_space, frame->regs.control.ifa, &physical)) {
            reason = VMA_FAULT_WRITE_TO_RO;
        }
    }

    if(!vma_handle_page_fault(frame->regs.control.ifa, reason)) {
        arch_panic_int(frame);
        return;
    }

    (void) signal_userspace_prepare_return(frame);
}

#define IA64_VECTOR_BREAK 0x2c00
#define IA64_VECTOR_EXTERNAL 0x3000
#define IA64_VECTOR_VIRTUAL_EXTERNAL 0x3400
#define IA64_VECTOR_PAGE_NOT_PRESENT 0x5000
#define IA64_VECTOR_DATA_ACCESS_RIGHTS 0x5300
#define IA64_VECTOR_FP_FAULT 0x5c00
#define IA64_VECTOR_FP_TRAP 0x5d00

static void ia64_handle_fault(arch_interrupt_frame_t* frame) {
    // @todo: we only handle page faults and floating point faults/traps
    switch(frame->vector) {
        case IA64_VECTOR_PAGE_NOT_PRESENT:
        case IA64_VECTOR_DATA_ACCESS_RIGHTS: ia64_handle_page_fault(frame); return;
        case IA64_VECTOR_FP_FAULT:           ia64_handle_fp_exception(frame, true); return;
        case IA64_VECTOR_FP_TRAP:            ia64_handle_fp_exception(frame, false); return;
        default:                             break;
    }

    arch_panic_int(frame);
}

DIAG_PUSH
DIAG_IGNORE("-Wmissing-prototypes")

void ia64_handle_interrupt(arch_interrupt_frame_t* frame) {
    frame->is_user = IA64_FRAME_IS_USER(frame);


    switch(frame->vector) {
        case IA64_VECTOR_EXTERNAL:         [[fallthrough]];
        case IA64_VECTOR_VIRTUAL_EXTERNAL: ia64_handle_external(frame); return;
        case IA64_VECTOR_BREAK:            ia64_handle_break(frame); return;
        default:                           ia64_handle_fault(frame); return;
    }
}

void ipl_arch_dispatch(uint16_t vector) {
    bool is_threaded = CPU_LOCAL_READ(scheduler.threaded);
    bool is_outmost = false;

    if(is_threaded) {
        is_outmost = !CPU_LOCAL_GET_CURRENT_THREAD()->common.in_interrupt_handler;
        if(is_outmost) {
            CPU_LOCAL_GET_CURRENT_THREAD()->common.in_interrupt_handler = true;
        }
    }

    ia64_run_handler(vector, nullptr);
    ia64_write_eoi();
    arch_iosapic_eoi((uint8_t) vector);

    if(is_threaded && is_outmost) {
        CPU_LOCAL_GET_CURRENT_THREAD()->common.in_interrupt_handler = false;
    }
}

DIAG_POP
