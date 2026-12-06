#pragma once
#include <arch/riscv64/sched/thread.h>
#include <common/interrupts/dpc.h>
#include <common/interrupts/ipi.h>
#include <common/ipl.h>
#include <common/sched/sched.h>
#include <lib/atomic_stack.h>
#include <lib/list.h>
#include <memory/pmm.h>
#include <stddef.h>
#include <stdint.h>

typedef struct arch_cpu_local arch_cpu_local_t;

struct [[gnu::aligned(64)]] arch_cpu_local {
    arch_cpu_local_t* self;
    riscv64_thread_t* current_thread;

    uint64_t trap_scratch;
    uint64_t trap_scratch2;
    uint64_t trap_scratch3;

    bool online;
    uint32_t core_id;
    uint32_t hart_id;

    dpc_queue_t dpc_queue;

    ipl_state_t ipl;

    bool panic_ipi_pending;

    pmm_t pmm;

    scheduler_t scheduler;

    struct {
        dpc_t* dpc_free_item;
        // ipis that we have yet to execute
        atomic_stack_t queue;
        // ipis that we have executed but haven't freed
        atomic_stack_t free_queue;
    } ipi;

    uint64_t timebase_frequency;
};

uint32_t arch_cpu_local_get_core_hart_id(uint32_t core_id);

static inline arch_cpu_local_t* arch_cpu_local_get_self(void) {
    arch_cpu_local_t* self;
    asm volatile("csrr %0, sscratch" : "=r"(self));
    return self;
}

// NOLINTBEGIN
#define CPU_LOCAL_READ(field) (__atomic_load_n(&arch_cpu_local_get_self()->field, __ATOMIC_SEQ_CST))

#define CPU_LOCAL_WRITE(field, value)                                                                                                                              \
    ({                                                                                                                                                             \
        static_assert(__builtin_types_compatible_p(typeof(((arch_cpu_local_t*) nullptr)->field), typeof(value)), "member type and value type are not compatible"); \
        typeof(((arch_cpu_local_t*) nullptr)->field) __v = (value);                                                                                                \
        __atomic_store_n(&arch_cpu_local_get_self()->field, __v, __ATOMIC_SEQ_CST);                                                                                \
    })

#define CPU_LOCAL_EXCHANGE(FIELD, VALUE)                                                                                                                           \
    ({                                                                                                                                                             \
        static_assert(__builtin_types_compatible_p(typeof(((arch_cpu_local_t*) nullptr)->FIELD), typeof(VALUE)), "member type and value type are not compatible"); \
        typeof(((arch_cpu_local_t*) nullptr)->FIELD) __v = (VALUE);                                                                                                \
        __atomic_exchange_n(&arch_cpu_local_get_self()->FIELD, __v, __ATOMIC_SEQ_CST);                                                                             \
    })

#define CPU_LOCAL_INC(FIELD) ({ __atomic_fetch_add(&arch_cpu_local_get_self()->FIELD, 1, __ATOMIC_SEQ_CST); })
#define CPU_LOCAL_DEC(FIELD) ({ __atomic_fetch_sub(&arch_cpu_local_get_self()->FIELD, 1, __ATOMIC_SEQ_CST); })

#define CPU_LOCAL_GET_SELF() CPU_LOCAL_READ(self)
#define CPU_LOCAL_GET_CURRENT_THREAD() CPU_LOCAL_READ(current_thread)
// NOLINTEND
