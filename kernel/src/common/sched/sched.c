#include <common/assert.h>
#include <common/cpu_local.h>
#include <common/init.h>
#include <common/interrupts/dpc.h>
#include <common/interrupts/interrupt.h>
#include <common/log.h>
#include <common/sched/reaper.h>
#include <common/sched/sched.h>
#include <common/sched/thread.h>
#include <common/sched/timer_wait.h>
#include <common/sync/spinlock.h>
#include <common/time/time.h>
#include <lib/helpers.h>
#include <lib/list.h>
#include <memory/heap.h>

[[clang::always_inline]] void sched_preempt_disable() {
    assert(CPU_LOCAL_READ(scheduler.preempt_counter) < UINT32_MAX);
    CPU_LOCAL_INC(scheduler.preempt_counter);
}

[[clang::always_inline]] void sched_preempt_enable() {
    size_t count = CPU_LOCAL_READ(scheduler.preempt_counter);
    assert(count > 0);

    bool yield = false;
    if(count == 1 && CPU_LOCAL_READ(scheduler.yield_pending)) {
        // @hack: only allow yielding if interrupts are enabled
        if(arch_interrupt_get_state().enabled) {
            (void) CPU_LOCAL_EXCHANGE(scheduler.yield_pending, false);
            yield = true;
        }
    }

    CPU_LOCAL_DEC(scheduler.preempt_counter);

    if(yield)
        sched_yield();
}

[[noreturn]] static void idle_thread_entry() {
    while(1) {
        arch_wait_for_interrupt();
    }
}

/// @brief Marks a thread the scheduler is done with as terminated and hands it to the reaper
static void sched_thread_retire(thread_t* thread) {
    /// A dying thread can still be sitting in a run queue, @see sched_thread_kill. It has to come back out of it here
    scheduler_t* sched = ATOMIC_LOAD(&thread->sched.owner, ATOMIC_RELAXED);
    if(sched != nullptr) {
        spinlock_lock(&sched->lock);
        if(ATOMIC_LOAD(&thread->sched.in_run_queue, ATOMIC_RELAXED)) {
            list_node_delete(&sched->run_queue, &thread->sched.run_queue_node);
            ATOMIC_STORE(&thread->sched.in_run_queue, false, ATOMIC_RELAXED);
        }
        spinlock_unlock(&sched->lock);
    }

    ATOMIC_STORE(&thread->sched.state, THREAD_STATE_TERMINATED, ATOMIC_RELEASE);
    reaper_queue_thread(thread);
}

static thread_t* sched_next_thread(scheduler_t* sched) {
    while(true) {
        spinlock_lock(&sched->lock);
        list_node_t* node = list_pop(&sched->run_queue);
        thread_t* next = node != nullptr ? CONTAINER_OF(node, thread_t, sched.run_queue_node) : nullptr;

        /// The node is out of the list, the flag has to follow it or the retire path would try
        if(next != nullptr) {
            ATOMIC_STORE(&next->sched.in_run_queue, false, ATOMIC_RELAXED);
        }
        spinlock_unlock(&sched->lock);

        if(next == nullptr) {
            return nullptr;
        }

        /// A thread that was killed while it sat in the run queue must never run again, it is retired from here instead. @see sched_thread_kill
        thread_state_t state = ATOMIC_LOAD(&next->sched.state, ATOMIC_ACQUIRE);
        if(state == THREAD_STATE_DYING || state == THREAD_STATE_TERMINATED) {
            assert(next != sched->idle_thread);
            sched_thread_retire(next);
            continue;
        }

        return next;
    }
}

void sched_thread_schedule(thread_t* thread) {
    scheduler_t* sched = ATOMIC_LOAD(&thread->sched.owner, ATOMIC_RELAXED);
    spinlock_lock(&sched->lock);

    thread_state_t state = ATOMIC_LOAD(&thread->sched.state, ATOMIC_ACQUIRE);
    switch(state) {
        case THREAD_STATE_DYING:      [[fallthrough]];
        case THREAD_STATE_TERMINATED: spinlock_unlock(&sched->lock); return;

        case THREAD_STATE_RUNNING:         [[fallthrough]];
        case THREAD_STATE_WAITING_ABORTED: spinlock_unlock(&sched->lock); return;

        case THREAD_STATE_READY:               [[fallthrough]];
        case THREAD_STATE_WAITING_IN_PROGRESS: [[fallthrough]];
        case THREAD_STATE_WAITING:             break;
    }

    if(ATOMIC_XCHG(&thread->sched.in_run_queue, true, ATOMIC_ACQ_REL)) {
        spinlock_unlock(&sched->lock);
        return;
    }

    list_push_back(&sched->run_queue, &thread->sched.run_queue_node);
    spinlock_unlock(&sched->lock);
}

/// @brief Puts a thread that is on its way out back onto the run queue, so that it gets to run
/// one last time and can tear down whatever it was blocked on. @see sched_thread_kill
static void sched_thread_schedule_dying(thread_t* thread) {
    scheduler_t* sched = ATOMIC_LOAD(&thread->sched.owner, ATOMIC_RELAXED);
    spinlock_lock(&sched->lock);

    if(ATOMIC_XCHG(&thread->sched.in_run_queue, true, ATOMIC_ACQ_REL)) {
        spinlock_unlock(&sched->lock);
        return;
    }

    list_push_back(&sched->run_queue, &thread->sched.run_queue_node);
    spinlock_unlock(&sched->lock);
}

void sched_thread_kill(thread_t* thread) {
    if(thread == sched_arch_thread_current()) {
        sched_terminate_current_thread();
    }

    while(true) {
        thread_state_t state = ATOMIC_LOAD(&thread->sched.state, ATOMIC_ACQUIRE);
        if(state == THREAD_STATE_DYING || state == THREAD_STATE_TERMINATED) {
            return;
        }

        /// Once the state is dying the scheduler will not pick the thread up again and it will bail out of whatever it was doing on its next state transition
        thread_state_t expected = state;
        if(!ATOMIC_COMPARE_EXCHANGE_STRONG(&thread->sched.state, &expected, THREAD_STATE_DYING, ATOMIC_SEQ_CST, ATOMIC_SEQ_CST)) {
            arch_spin_hint();
            continue;
        }

        /// A thread that committed its wait is off the cpu, it has to be woken so that it can take its wait blocks down before it dies. Nobody else will ever wake it, wait signals
        if(state == THREAD_STATE_WAITING) {
            sched_thread_schedule_dying(thread);
        }

        return;
    }
}

void sched_thread_interrupt(thread_t* thread) {
    /// The current thread is running, it will notice the signal on its way back to userspace
    if(thread == sched_arch_thread_current()) {
        return;
    }

    ATOMIC_STORE(&thread->interrupted, true, ATOMIC_RELEASE);

    while(true) {
        thread_state_t state = ATOMIC_LOAD(&thread->sched.state, ATOMIC_ACQUIRE);

        /// The thread is not blocked, it will notice the signal on its way back to userspace
        if(state != THREAD_STATE_WAITING && state != THREAD_STATE_WAITING_IN_PROGRESS) {
            return;
        }

        /// Only userspace facing waits may be aborted by a signal. Kernel internal waits (lockes and the like) must run to completion, the signal is delivered once the thread returns.
        wait_entry_t* entry = thread->sched.wait_entry;
        if(entry == nullptr || !ATOMIC_LOAD(&entry->interruptible, ATOMIC_ACQUIRE)) {
            return;
        }

        /// The thread has committed its wait and is off the cpu, wake it so it can back out
        if(state == THREAD_STATE_WAITING) {
            sched_thread_schedule(thread);
            return;
        }

        /// The thread is still committing its wait, abort it so it backs out
        thread_state_t expected = state;
        if(ATOMIC_COMPARE_EXCHANGE_STRONG(&thread->sched.state, &expected, THREAD_STATE_WAITING_ABORTED, ATOMIC_ACQ_REL, ATOMIC_ACQUIRE)) {
            return;
        }

        arch_spin_hint();
    }
}

bool sched_thread_interrupted() {
    thread_t* thread = sched_arch_thread_current();
    return ATOMIC_XCHG(&thread->interrupted, false, ATOMIC_ACQ_REL);
}

void sched_arch_init(uint32_t core_id);

void sched_init(uint32_t core_id) {
    scheduler_t* sched = &CPU_LOCAL_GET_SELF()->scheduler;
    sched->run_queue = LIST_INIT;
    sched->lock = SPINLOCK_INIT;
    sched->idle_thread = sched_arch_create_kernel_thread((virt_addr_t) idle_thread_entry);
    sched_arch_init(core_id);

    if(INIT_CORE_IS_BSP(core_id)) {
        reaper_init();
    }
}

void sched_sleep(uint64_t msec) {
    timer_wait_t* timer = timer_wait_create(TIME_SOURCE_MONOTONIC, msec);
    sched_wait_single(&timer->obj, UINT64_MAX);
    timer_wait_free(timer);
}

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wmissing-prototypes"
void sched_yield_internal(thread_state_t yield_state) {
    (void) arch_interrupt_disable();
    thread_t* current = sched_arch_thread_current();

    /// The wait blocks live on the kernel stack of the thread and point at the wait entry of the thread, they have to come down no matter which state the thread ends up in
    bool wait_cleanup = yield_state == THREAD_STATE_WAITING;

    /// Being killed takes priority whatever the thread wanted to do
    if(ATOMIC_LOAD(&current->sched.state, ATOMIC_ACQUIRE) == THREAD_STATE_DYING)
        yield_state = THREAD_STATE_DYING;

    thread_t* next = sched_next_thread(&CPU_LOCAL_GET_SELF()->scheduler);

    if(next == current) {
        if(yield_state == THREAD_STATE_DYING) {
            next = nullptr;
        } else {
            /// The thread was woken before it yielded, it must continue running instead of switching to itself
            ATOMIC_STORE(&current->sched.state, THREAD_STATE_RUNNING, ATOMIC_SEQ_CST);
            next = nullptr;
        }
    }

    // If we have no next thread, and the current thread is ready to run, we can just continue running the current thread
    if(next == nullptr && current != CPU_LOCAL_READ(scheduler.idle_thread) && yield_state != THREAD_STATE_READY && (yield_state == THREAD_STATE_DYING || ATOMIC_LOAD(&current->sched.state, ATOMIC_ACQUIRE) != THREAD_STATE_RUNNING))
        next = CPU_LOCAL_READ(scheduler.idle_thread);
    if(next != nullptr) {
        assert(current != next);
        sched_arch_context_switch(current, next, yield_state);
    } else {
        assert(yield_state == THREAD_STATE_READY || (yield_state != THREAD_STATE_DYING && ATOMIC_LOAD(&current->sched.state, ATOMIC_ACQUIRE) == THREAD_STATE_RUNNING));
    }

    if(wait_cleanup) {
        assert(current->sched.wait_entry != nullptr);
        spinlock_lock(&current->sched.wait_entry->lock);
        while(true) {
            list_node_t* node = list_pop(&current->sched.wait_entry->wait_blocks_list);
            if(node == nullptr) {
                break;
            }
            wait_block_t* wb = CONTAINER_OF(node, wait_block_t, thread_node);
            spinlock_no_dpc_lock(&wb->obj->lock);
            list_node_delete(&wb->obj->wait_blocks, &wb->wait_object_node);
            spinlock_no_dpc_unlock(&wb->obj->lock);
            heap_free(wb, sizeof(wait_block_t));
        }
        spinlock_unlock(&current->sched.wait_entry->lock);
    }

    sched_arch_reset_preempt_timer();
    (void) arch_interrupt_enable();
}
#pragma clang diagnostic pop

void sched_yield() {
    arch_interrupt_state_t previous_state = arch_interrupt_disable();

    // @todo: figure out a cleaner way to do this, because this sucks
    assert(CPU_LOCAL_READ(scheduler.preempt_counter) == 0);
    assert(CPU_LOCAL_READ(dpc_queue.counter) == 0);
    assert(previous_state.enabled == true);

    sched_yield_internal(THREAD_STATE_READY);
}

[[noreturn]] void sched_terminate_current_thread() {
    (void) arch_interrupt_disable();

    CPU_LOCAL_WRITE(scheduler.preempt_counter, 0u);
    CPU_LOCAL_WRITE(dpc_queue.counter, 0u);
    sched_yield_internal(THREAD_STATE_DYING);
    ASSERT_UNREACHABLE();
}

void sched_thread_drop(thread_t* thread) {
    if(thread == ATOMIC_LOAD(&thread->sched.owner, ATOMIC_RELAXED)->idle_thread)
        return;

    thread_state_t state = ATOMIC_LOAD(&thread->sched.state, ATOMIC_ACQUIRE);
    switch(state) {
        case THREAD_STATE_READY: sched_thread_schedule(thread); return;

        case THREAD_STATE_WAITING: return;

        case THREAD_STATE_DYING:
        case THREAD_STATE_TERMINATED: sched_thread_retire(thread); return;

        default: assertf(false, "invalid state on drop %d", state);
    }
}

void sched_thread_init_common(thread_t* prev) {
    sched_thread_drop(prev);
    (void) arch_interrupt_enable();
    sched_arch_reset_preempt_timer();
}

[[noreturn]] void sched_thread_exit_kernel() {
    sched_terminate_current_thread();
}

[[noreturn]] void sched_arch_handoff() {
    LOG_OKAY("core %d handing off to scheduler\n", CPU_LOCAL_READ(core_id));
    thread_t* bsp_thread = sched_arch_create_kernel_thread(0);

    scheduler_t* sched = &CPU_LOCAL_READ(self)->scheduler;
    thread_t* idle_thread = sched->idle_thread;

    // @todo: probably shouldn't ifdef this
#if defined(__x86_64__)
    CPU_LOCAL_WRITE(current_thread, CONTAINER_OF(idle_thread, x86_64_thread_t, common));
#elif defined(__riscv) && __riscv_xlen == 64
    CPU_LOCAL_WRITE(current_thread, CONTAINER_OF(idle_thread, riscv64_thread_t, common));
#else
    arch_panic("unimplemented");
#endif

    CPU_LOCAL_WRITE(scheduler.threaded, true);

    CPU_LOCAL_WRITE(scheduler.preempt_counter, 0u);
    CPU_LOCAL_WRITE(dpc_queue.counter, 0u);

    assert(CPU_LOCAL_READ(scheduler.preempt_counter) == 0);
    assert(CPU_LOCAL_READ(dpc_queue.counter) == 0);

    sched_arch_context_switch(bsp_thread, idle_thread, THREAD_STATE_TERMINATED);
    while(1) {
        arch_spin_hint();
    }
}
