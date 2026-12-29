#include <common/arch.h>
#include <common/assert.h>
#include <common/cpu_local.h>
#include <common/hardware/uart16550.h>
#include <common/log.h>
#include <lib/helpers.h>

[[gnu::always_inline]] inline void arch_memory_fence(arch_memory_fence_type_t type) {
    switch(type) {
        case ARCH_MEMORY_FENCE_LOAD:   __asm__ volatile("mf" ::: "memory"); return;
        case ARCH_MEMORY_FENCE_STORE:  __asm__ volatile("fwb\nmf" ::: "memory"); return;
        case ARCH_MEMORY_FENCE_MEMORY: __asm__ volatile("fwb\nmf" ::: "memory"); return;
        case ARCH_MEMORY_FENCE_FULL:   __asm__ volatile("fwb\nmf.a\nmf" ::: "memory"); return;
    }
}


[[noreturn]] [[gnu::always_inline]] inline void arch_wait_for_interrupt() {
    while(1) {
        arch_spin_hint();
    }
}

[[noreturn]] void arch_shutdown_cpu() {
    (void) arch_interrupt_disable();
    ATOMIC_STORE(&CPU_LOCAL_GET_SELF()->online, false, ATOMIC_RELEASE);

    while(1) {
        arch_spin_hint();
    }
    __builtin_unreachable();
}

void arch_log_init() {
    uart16550_early_setup();
}

uint64_t arch_get_core_id() {
    return CPU_LOCAL_READ(core_id);
}
