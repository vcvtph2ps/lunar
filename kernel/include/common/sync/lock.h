#pragma once

#include <common/sync/spinlock.h>
#include <common/sync/wait_obj.h>
#include <lib/list.h>

typedef struct thread thread_t;

#define LOCK_INIT ((lock_t) { .state = LOCK_STATE_UNLOCKED, .lock = SPINLOCK_NO_INT_INIT, .owner = nullptr, .wait_obj = WAIT_OBJ_INIT_SYNCHRONIZATION() })

typedef enum {
    LOCK_STATE_UNLOCKED,
    LOCK_STATE_LOCKED,
    LOCK_STATE_CONTESTED
} lock_state_t;

typedef struct {
    spinlock_no_int_t lock;
    lock_state_t state;

    ATOMIC thread_t* owner;
    ATOMIC size_t waiters;
    wait_obj_t wait_obj;
} lock_t;

/// @brief Checks whether a lock is held by the current thread
bool lock_is_held_by_current_thread(const lock_t* lock); // NOLINT

/// @brief Asserts that the current thread holds the given lock
#define assert_lock_held(lock) assert(lock_is_held_by_current_thread(lock)) // NOLINT

/**
 * @brief Acquire lock
 * @note This function will block the calling thread until the lock is acquired
 */
void lock_acquire(lock_t* lock);

/**
 * @brief Release lock
 * @note This function will wake up one of the threads waiting on the lock, if any
 */
void lock_release(lock_t* lock);
