#include <common/arch.h>
#include <common/assert.h>
#include <common/cpu_local.h>
#include <common/interrupts/interrupt.h>
#include <common/ipl.h>
#include <common/sync/spinlock.h>
#include <lib/helpers.h>
#include <stdint.h>

[[nodiscard]] static inline bool spinlock_try_lock(ATOMIC_PARAM uint32_t* lock) {
    return !ATOMIC_XCHG(lock, 1, ATOMIC_ACQUIRE);
}

static inline void spinlock_release_raw(ATOMIC_PARAM uint32_t* lock) {
    ATOMIC_STORE(lock, 0, ATOMIC_RELEASE);
}

static inline void spinlock_acquire_raw(ATOMIC_PARAM uint32_t* lock) {
    while(true) {
        if(spinlock_try_lock(lock))
            return;
        while(ATOMIC_LOAD(lock, ATOMIC_RELAXED)) {
            arch_spin_hint();
        }
    }
}

#define SPINLOCK_MARK_ACQUIRED(lock)                                                                                                   \
    do {                                                                                                                               \
        assert(ATOMIC_LOAD(&(lock)->owner, ATOMIC_RELAXED) == SPINLOCK_OWNER_NONE && "spinlock owner was not cleared before acquire"); \
        assert(ATOMIC_LOAD(&(lock)->owner, ATOMIC_RELAXED) != ((uint32_t) arch_get_core_id() + 1) && "current core owns spinlock");    \
        ATOMIC_STORE(&(lock)->owner, ((uint32_t) arch_get_core_id() + 1), ATOMIC_RELAXED);                                             \
    } while(0)

#define SPINLOCK_MARK_RELEASED(lock)                                                         \
    do {                                                                                     \
        assert(spinlock_is_held_by_self(lock) && "spinlock is not held by the current CPU"); \
        ATOMIC_STORE(&(lock)->owner, SPINLOCK_OWNER_NONE, ATOMIC_RELAXED);                   \
    } while(0)

ipl_t spinlock_acquire(spinlock_t* lock) {
    assert(ipl_read() < IPL_DEVICE && "spinlock_t cannot be used from interrupt context");

    ipl_t saved = ipl_raise(IPL_DISPATCH);
    spinlock_acquire_raw(&lock->lock);
    SPINLOCK_MARK_ACQUIRED(lock);
    return saved;
}

void spinlock_release(spinlock_t* lock, ipl_t ipl) {
    assert(ipl < IPL_DEVICE && "spinlock_t cannot be used from interrupt context");

    SPINLOCK_MARK_RELEASED(lock);
    spinlock_release_raw(&lock->lock);
    ipl_lower(ipl);
}

void spinlock_acquire_at_dpc_level(spinlock_t* lock) {
    assert(ipl_read() == IPL_DISPATCH && "at dpc level spinlock_t functions cannot be used outside of IPL_DISPATCH");
    spinlock_acquire_raw(&lock->lock);
    SPINLOCK_MARK_ACQUIRED(lock);
}

void spinlock_release_from_dpc_level(spinlock_t* lock) {
    assert(ipl_read() == IPL_DISPATCH && "at dpc level spinlock_t functions cannot be used outside of IPL_DISPATCH");
    SPINLOCK_MARK_RELEASED(lock);
    spinlock_release_raw(&lock->lock);
}

[[nodiscard]] ipl_t spinlock_noint_acquire(spinlock_no_int_t* lock) {
    ipl_t saved = ipl_raise(IPL_HIGH_LEVEL);
    spinlock_acquire_raw(&lock->lock);
    SPINLOCK_MARK_ACQUIRED(lock);
    return saved;
}

void spinlock_noint_release(spinlock_no_int_t* lock, ipl_t ipl) {
    SPINLOCK_MARK_RELEASED(lock);
    spinlock_release_raw(&lock->lock);
    ipl_lower(ipl);
}
