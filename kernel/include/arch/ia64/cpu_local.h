#pragma once
#include <arch/ia64/sched/thread.h>
#include <common/interrupts/dpc.h>
#include <common/interrupts/ipi.h>
#include <common/ipl.h>
#include <common/sched/sched.h>
#include <common/sync/spinlock.h>
#include <common/time/time.h>
#include <lib/atomic_stack.h>
#include <lib/list.h>
#include <stddef.h>
#include <stdint.h>

typedef struct arch_cpu_local arch_cpu_local_t;
typedef struct arch_kvm_pvclock arch_kvm_pvclock_t; // NOLINT

/// @note Unlike other architectures, we must be able to access cpu local via a TR, meaning we must align to a page
struct [[gnu::aligned(4096)]] arch_cpu_local {
    arch_cpu_local_t* self;
    ia64_thread_t* current_thread;

    uint64_t syscall_scratch;

    /// Physical address of the top level page tables for the soft tlb handler
    ATOMIC uint64_t current_page_table_root;

    uint64_t kernel_gp;

    /// @brief The running thread's kernel stack top and RSE backing store base
    /// @note we store these here because interrupt entry can't take a tlb miss
    uint64_t current_kernel_stack_top;
    uint64_t current_rse_base;

    bool online;
    uint32_t core_id;
    uint16_t lsapic_id;

    dpc_queue_t dpc_queue;

    ipl_state_t ipl;

    /// @note TRs are per core and scarce
    struct {
        // allocation bitmap over the implemented DTRs
        uint64_t used;
        // DTR slot pinning the current kernel stack
        uint8_t stack_slot;
        // DTR slot pinning the DPC stack
        uint8_t dpc_stack_slot;
        // DTR slot pinning the current RSE backing store
        uint8_t rse_slot;
        // DTR slot pinning this core's cpu local block
        uint8_t cpu_local_slot;
    } tr;

    scheduler_t scheduler;

    struct {
        dpc_t* dpc_free_item;
        // ipis that we have yet to execute
        atomic_stack_t queue;
        // ipis that we have executed but haven't freed
        atomic_stack_t free_queue;
    } ipi;

    time_timer_t* kvm_pvclock;
};

uint16_t arch_cpu_local_get_core_lsapic_id(uint32_t core_id);

static inline arch_cpu_local_t* arch_cpu_local_get_self(void) {
    arch_cpu_local_t* self;
    asm volatile("mov %0 = r13" : "=r"(self));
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

#define CPU_LOCAL_GET_SELF() arch_cpu_local_get_self()
#define CPU_LOCAL_GET_CURRENT_THREAD() CPU_LOCAL_READ(current_thread)
// NOLINTEND
