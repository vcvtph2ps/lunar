#pragma once

#include <stddef.h>
#include <stdint.h>
#include <uapi/futex.h>

#define FUTEX_TIMEOUT_INFINITE UINT64_MAX

#define FUTEX_FLAG_MASK (UAPI_FUTEX_PRIVATE_FLAG)

typedef enum {
    /// The word changed and the waiter was released by futex_wake
    FUTEX_WAIT_OK = 0,
    /// The value at the address did not match expected when the call was made
    FUTEX_WAIT_AGAIN,
    /// The timeout elapsed before the word changed
    FUTEX_WAIT_TIMED_OUT,
    /// A signal interrupted the wait
    FUTEX_WAIT_INTERRUPTED,
    /// The address could not be read
    FUTEX_WAIT_FAULT,
    /// The arguments were invalid
    FUTEX_WAIT_INVALID,
    /// The kernel ran out of memory while registering the waiter
    FUTEX_WAIT_NOMEM,
} futex_wait_result_t;

typedef enum {
    FUTEX_WAKE_OK = 0,
    /// The arguments were invalid
    FUTEX_WAKE_INVALID,
} futex_wake_result_t;

/**
 * @brief Waits until the value at @p uaddr no longer equals @p expected
 * @param uaddr The user virtual address of the value to wait on
 * @param expected The value the word is expected to hold. If it does not, EAGAIN is returned
 * @param timeout_ns Relative timeout in nanoseconds, or FUTEX_TIMEOUT_INFINITE to wait forever
 * @param flags A bitfield of flags from FUTEX_FLAG_MASK
 * @note The wait is interruptible, a pending signal aborts it and returns FUTEX_WAIT_INTERRUPTED
 */
futex_wait_result_t futex_wait(uint32_t* uaddr, uint32_t expected, uint64_t timeout_ns, uint32_t flags);

/**
 * @brief Wakes up to @p count threads blocked in futex_wait on the word at @p uaddr
 * @param uaddr The user virtual address of the value to wake waiters of
 * @param count The maximum number of waiters to wake
 * @param flags A bitfield of flags from FUTEX_FLAG_MASK. Must match the flags the waiters used for the wake
 * @param out_woken Set to the number of waiters that were actually woken
 * @return FUTEX_WAKE_OK on success, or FUTEX_WAKE_INVALID if @p uaddr is not usable
 */
futex_wake_result_t futex_wake(uint32_t* uaddr, uint32_t count, uint32_t flags, size_t* out_woken);
