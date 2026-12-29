#include <common/arch.h>
#include <common/assert.h>
#include <common/cpu_local.h>
#include <common/init.h>
#include <common/interrupts/dpc.h>
#include <common/interrupts/interrupt.h>
#include <common/ipl.h>
#include <common/sync/spinlock.h>
#include <lib/helpers.h>
#include <lib/list.h>
#include <memory/pmm.h>
#include <memory/ptm.h>
#include <memory/slab.h>

static slab_cache_t* g_dpc_cache;

#define DPC_STACK_ORDER ((uint8_t) (COUNT_TRAILING_ZEROS(DPC_STACK_SIZE) - COUNT_TRAILING_ZEROS(PAGE_SIZE_DEFAULT)))

void dpc_init(uint32_t core_id) {
    if(INIT_CORE_IS_BSP(core_id)) {
        g_dpc_cache = slab_cache_create("dpc_cache", sizeof(dpc_t), alignof(dpc_t));
    }

#if defined(__ia64__)
    /// All kernel mode stacks must be pinned by a TR so this must be contiguous
    const uintptr_t dpc_stack_phys = pmm_alloc_pages(DPC_STACK_ORDER, PMM_FLAG_ZERO | PMM_FLAG_PANIC);
    CPU_LOCAL_GET_SELF()->dpc_queue.stack_pointer_top = (uintptr_t) PTM_TO_HHDM(dpc_stack_phys) + DPC_STACK_SIZE;
#else
    CPU_LOCAL_GET_SELF()->dpc_queue.stack_pointer_top = (uintptr_t) vmk_map_anon(VMA_NO_HINT, DPC_STACK_SIZE, VMA_PROT_RW, VMA_CACHE_NORMAL, true) + DPC_STACK_SIZE;
#endif
    CPU_LOCAL_GET_SELF()->dpc_queue.queue = LIST_INIT;
    CPU_LOCAL_GET_SELF()->dpc_queue.queue_lock = SPINLOCK_NO_INT_INIT;
}

dpc_t* dpc_create(dpc_function_t fn, void* data) {
    dpc_t* item = slab_cache_alloc(g_dpc_cache);
    item->fn = fn;
    item->data = data;
    item->target_core_id = UINT64_MAX;
    ATOMIC_STORE(&item->queue, nullptr, ATOMIC_SEQ_CST);
    return item;
}

bool dpc_has_pending() {
    return CPU_LOCAL_READ(dpc_queue.queue.count) != 0;
}

bool dpc_queue(dpc_t* item) {
    ipl_t ipl = ipl_raise(IPL_HIGH_LEVEL);

    arch_cpu_local_t* cpu_local;
    if(item->target_core_id != UINT64_MAX) {
        cpu_local = cpu_local_get_other(item->target_core_id);
    } else {
        cpu_local = CPU_LOCAL_GET_SELF();
    }

    /// If we know the item is enqueued no point in trying to grab the lock of the target queue just to fail CAS
    if(ATOMIC_LOAD(&item->queue, ATOMIC_ACQUIRE) != nullptr) {
        ipl_lower(ipl);
        return false;
    }

    dpc_queue_t* excepted = nullptr;
    if(ATOMIC_COMPARE_EXCHANGE_STRONG(&item->queue, &excepted, &cpu_local->dpc_queue, ATOMIC_ACQ_REL, ATOMIC_ACQUIRE)) {
        ipl_t state = spinlock_noint_acquire(&cpu_local->dpc_queue.queue_lock);
        list_push(&cpu_local->dpc_queue.queue, &item->list_node);
        spinlock_noint_release(&cpu_local->dpc_queue.queue_lock, state);
    }

    ipl_lower(ipl);
    return true;
}

void dpc_set_target_core(dpc_t* dpc, uint32_t target_core) {
    // @todo: assertions
    dpc->target_core_id = target_core;
}

#if defined(__ia64__)
extern void dpc_execute_on_stack(uintptr_t fn, uintptr_t data, uintptr_t stack, uintptr_t rse);
#else
extern void dpc_execute_on_stack(uintptr_t fn, uintptr_t data, uintptr_t stack);
#endif

void dpc_process() {
    arch_cpu_local_t* local = CPU_LOCAL_GET_SELF();
    ipl_t saved = ipl_raise(IPL_DISPATCH);

    local->ipl.in_dpc = true;

    while(local->dpc_queue.queue.count != 0) {
        ipl_t state = spinlock_noint_acquire(&local->dpc_queue.queue_lock);
        dpc_t* dpc = CONTAINER_OF(list_pop_front(&local->dpc_queue.queue), dpc_t, list_node);
        spinlock_noint_release(&local->dpc_queue.queue_lock, state);

        dpc_function_t fn = ATOMIC_LOAD(&dpc->fn, ATOMIC_ACQUIRE);
        void* data = ATOMIC_LOAD(&dpc->data, ATOMIC_ACQUIRE);

        ATOMIC_STORE(&dpc->queue, nullptr, ATOMIC_RELEASE);

#if defined(__ia64__)
        dpc_execute_on_stack((uintptr_t) fn, (uintptr_t) data, local->dpc_queue.stack_pointer_top, local->dpc_queue.stack_pointer_top - DPC_STACK_SIZE);
#else
        dpc_execute_on_stack((uintptr_t) fn, (uintptr_t) data, local->dpc_queue.stack_pointer_top);
#endif
    }

    local->ipl.in_dpc = false;

    ipl_lower(saved);
}
