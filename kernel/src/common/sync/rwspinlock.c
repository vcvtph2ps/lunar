#include <common/arch.h>
#include <common/assert.h>
#include <common/interrupts/interrupt.h>
#include <common/ipl.h>
#include <common/sync/rwspinlock.h>
#include <lib/helpers.h>
#include <stdatomic.h>
#include <stdint.h>

void rwspinlock_init(rwspinlock_t* lock) {
    lock->read_lock.inner = lock;
    lock->write_lock.inner = lock;
    ATOMIC_STORE(&lock->value, 0, ATOMIC_RELAXED);
}

rwspinlock_write_t* rwspinlock_lock_write(rwspinlock_t* lock) {
    ipl_t saved = ipl_ensure(IPL_DISPATCH);

    for(;;) {
        uint32_t expected = 0;

        if(ATOMIC_COMPARE_EXCHANGE_WEAK(&lock->value, &expected, UINT32_MAX, ATOMIC_ACQUIRE, ATOMIC_RELAXED)) {
            lock->write_lock.saved_ipl = saved;
            return &lock->write_lock;
        }

        arch_spin_hint();
    }
}

rwspinlock_read_t* rwspinlock_lock_read(rwspinlock_t* lock) {
    ipl_t saved = ipl_ensure(IPL_DISPATCH);
    uint32_t old = ATOMIC_LOAD(&lock->value, ATOMIC_RELAXED);

    for(;;) {
        if(old == UINT32_MAX) {
            old = ATOMIC_LOAD(&lock->value, ATOMIC_RELAXED);
            arch_spin_hint();
            continue;
        }


        if(ATOMIC_COMPARE_EXCHANGE_WEAK(&lock->value, &old, old + 1, ATOMIC_ACQUIRE, ATOMIC_RELAXED)) {
            lock->read_lock.saved_ipl = saved;
            return &lock->read_lock;
        }
    }
}

void rwspinlock_unlock_write(rwspinlock_write_t* lock) {
    ipl_t saved = lock->saved_ipl;
    ATOMIC_STORE(&lock->inner->value, 0, ATOMIC_RELEASE);
    ipl_lower(saved);
}

void rwspinlock_unlock_read(rwspinlock_read_t* lock) {
    ipl_t saved = lock->saved_ipl;
    uint32_t value = ATOMIC_LOAD_SUB(&lock->inner->value, 1, ATOMIC_RELEASE);
    (void) value;
    assert(value != 0);
    ipl_lower(saved);
}
