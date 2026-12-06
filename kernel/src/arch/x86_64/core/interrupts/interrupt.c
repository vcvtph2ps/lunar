#include <arch/x86_64/cpu_local.h>
#include <arch/x86_64/hardware/lapic.h>
#include <arch/x86_64/interrupts/interrupt.h>
#include <common/arch.h>
#include <common/assert.h>
#include <common/interrupts/dpc.h>
#include <common/interrupts/interrupt.h>
#include <common/ipl.h>
#include <common/log.h>
#include <common/sched/sched.h>
#include <common/sync/wait_obj.h>
#include <memory/heap.h>

[[nodiscard]] arch_interrupt_state_t arch_interrupt_get_state() {
    uint64_t rflags;
    __asm__ volatile("pushfq\n" "pop %0\n" : "=r"(rflags) : : "memory");
    bool enabled = (rflags & (1 << 9)) > 0;
    return (arch_interrupt_state_t) { .enabled = enabled };
}

[[nodiscard]] arch_interrupt_state_t arch_interrupt_disable() {
    uint64_t rflags;
    __asm__ volatile("pushfq\n" "pop %0\n" "cli\n" : "=r"(rflags) : : "memory");
    bool enabled = (rflags & (1 << 9)) > 0;
    return (arch_interrupt_state_t) { .enabled = enabled };
}

[[nodiscard]] arch_interrupt_state_t arch_interrupt_enable() {
    uint64_t rflags;
    __asm__ volatile("pushfq\n" "pop %0\n" "sti\n" : "=r"(rflags) : : "memory");
    bool enabled = (rflags & (1 << 9)) > 0;
    return (arch_interrupt_state_t) { .enabled = enabled };
}

void arch_interrupt_restore(arch_interrupt_state_t state) {
    if(state.enabled) {
        __asm__ volatile("sti" ::: "memory");
    } else {
        __asm__ volatile("cli" ::: "memory");
    }
}

spinlock_no_int_t g_interrupt_handler_lock = SPINLOCK_NO_INT_INIT;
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

extern void idt_init(uint32_t core_id);

extern void idt_set_usermode_stack(uint64_t stack_pointer);

void interrupt_init(uint32_t core_id) {
    idt_init(core_id);
}

void interrupt_set_usermode_stack(uint64_t stack_pointer) {
    idt_set_usermode_stack(stack_pointer);
}

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wmissing-prototypes"

void x86_64_dispatch_interrupt(arch_interrupt_frame_t* frame) {
    if((uint32_t) ipl_arch_vector_ipl(frame->vector) <= (uint32_t) ipl_read()) {
        ipl_pending_add((uint16_t) frame->vector);
        ipl_hw_raise();
        return;
    }

    ipl_t saved = ipl_raise(ipl_arch_vector_ipl(frame->vector));

    bool is_threaded = CPU_LOCAL_READ(scheduler.threaded);
    bool is_outmost_handler = false;

    if(is_threaded) {
        is_outmost_handler = !CPU_LOCAL_GET_CURRENT_THREAD()->common.in_interrupt_handler;
        if(is_outmost_handler) {
            CPU_LOCAL_GET_CURRENT_THREAD()->common.in_interrupt_handler = true;
        }

        (void) arch_interrupt_enable();
    }

    if(g_handlers[frame->vector] != nullptr) {
        g_handlers[frame->vector](frame, g_handler_contexts[frame->vector]);
    } else {
        LOG_WARN("No handler registered for interrupt vector 0x%02lx\n", frame->vector);
    }

    arch_lapic_eoi();

    if(is_threaded) {
        ipl_lower(saved);

        if(is_outmost_handler) {
            CPU_LOCAL_GET_CURRENT_THREAD()->common.in_interrupt_handler = false;
        }

        if(frame->is_user) {
            (void) signal_userspace_prepare_return(frame);
        }
    } else {
        ipl_lower(saved);
    }
}

void ipl_arch_dispatch(uint16_t vector) {
    bool is_threaded = CPU_LOCAL_READ(scheduler.threaded);
    bool is_outmost_handler = false;

    if(is_threaded) {
        is_outmost_handler = !CPU_LOCAL_GET_CURRENT_THREAD()->common.in_interrupt_handler;
        if(is_outmost_handler) {
            CPU_LOCAL_GET_CURRENT_THREAD()->common.in_interrupt_handler = true;
        }
    }

    if(g_handlers[vector] != nullptr) {
        g_handlers[vector](nullptr, g_handler_contexts[vector]);
    } else {
        LOG_WARN("No handler registered for replayed interrupt vector 0x%02x\n", vector);
    }
    arch_lapic_eoi();

    if(is_threaded && is_outmost_handler) {
        CPU_LOCAL_GET_CURRENT_THREAD()->common.in_interrupt_handler = false;
    }
}

#pragma clang diagnostic pop
