#include <common/arch.h>
#include <common/assert.h>
#include <common/interrupts/interrupt.h>
#include <common/ipl.h>
#include <common/sched/sched.h>
#include <common/sched/thread.h>
#include <common/sync/lock.h>
#include <common/sync/spinlock.h>
#include <common/sync/wait_obj.h>
#include <lib/helpers.h>
#include <lib/types.h>

static bool try_acquire(lock_t* lock) {
    lock_state_t state = LOCK_STATE_UNLOCKED;
    return ATOMIC_COMPARE_EXCHANGE_STRONG(&lock->state, &state, LOCK_STATE_LOCKED, ATOMIC_ACQ_REL, ATOMIC_RELAXED);
}

bool lock_is_held_by_current_thread(const lock_t* lock) {
    return ATOMIC_LOAD(&lock->owner, ATOMIC_RELAXED) == sched_arch_thread_current();
}

void lock_acquire(lock_t* lock) {
    assert(ipl_read() == IPL_PASSIVE && "sleeping locks may only be acquired at IPL_PASSIVE");

    ipl_t ipl = ipl_ensure(IPL_DISPATCH);
    if(EXPECT_LIKELY(try_acquire(lock))) {
        ATOMIC_STORE(&lock->owner, sched_arch_thread_current(), ATOMIC_RELAXED);
        ipl_lower(ipl);
        return;
    }

    for(int i = 0; i < 50; i++) {
        if(EXPECT_LIKELY(try_acquire(lock))) {
            ATOMIC_STORE(&lock->owner, sched_arch_thread_current(), ATOMIC_RELAXED);
            ipl_lower(ipl);
            return;
        }
    }

    ipl_t interrupt_state = spinlock_noint_acquire(&lock->lock);
    if(EXPECT_LIKELY(ATOMIC_XCHG(&lock->state, LOCK_STATE_CONTESTED, ATOMIC_ACQ_REL) != LOCK_STATE_UNLOCKED)) {
        ATOMIC_LOAD_ADD(&lock->waiters, 1, ATOMIC_RELEASE);
        spinlock_noint_release(&lock->lock, interrupt_state);
        ipl_lower(ipl);

        sched_wait_single(&lock->wait_obj, UINT64_MAX);

        ipl = ipl_ensure(IPL_DISPATCH);
        interrupt_state = spinlock_noint_acquire(&lock->lock);
    } else {
        ATOMIC_STORE(&lock->state, LOCK_STATE_LOCKED, ATOMIC_RELEASE);
    }

    spinlock_noint_release(&lock->lock, interrupt_state);
    ipl_lower(ipl);
    ATOMIC_STORE(&lock->owner, sched_arch_thread_current(), ATOMIC_RELAXED);
}

void lock_release(lock_t* lock) {
    assert(lock_is_held_by_current_thread(lock) && "lock is not held by the current thread");
    assert(ipl_read() == IPL_PASSIVE && "sleeping locks may only be released at IPL_PASSIVE");
    ATOMIC_STORE(&lock->owner, nullptr, ATOMIC_RELAXED);

    ipl_t ipl = ipl_ensure(IPL_DISPATCH);
    lock_state_t state = LOCK_STATE_LOCKED;
    if(EXPECT_LIKELY(ATOMIC_COMPARE_EXCHANGE_STRONG(&lock->state, &state, LOCK_STATE_UNLOCKED, ATOMIC_ACQ_REL, ATOMIC_RELAXED))) {
        ipl_lower(ipl);
        return;
    }

    ipl_t interrupt_state = spinlock_noint_acquire(&lock->lock);
    assert(state == LOCK_STATE_CONTESTED);

    if(ATOMIC_LOAD_SUB(&lock->waiters, 1, ATOMIC_RELEASE) == 1) {
        ATOMIC_STORE(&lock->state, LOCK_STATE_LOCKED, ATOMIC_RELEASE);
    }

    wait_obj_signal(&lock->wait_obj, 1);

    spinlock_noint_release(&lock->lock, interrupt_state);
    ipl_lower(ipl);
}
