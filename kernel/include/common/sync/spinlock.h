#pragma once
#include <common/arch.h>
#include <common/assert.h>
#include <common/interrupts/interrupt.h>
#include <common/ipl.h>
#include <lib/helpers.h>
#include <stdint.h>

/// @brief Owner value used when a spinlock is not held
#define SPINLOCK_OWNER_NONE 0

/// @brief Checks whether a spinlock is held by the current CPU
#define spinlock_is_held_by_self(lock) (ATOMIC_LOAD(&(lock)->owner, ATOMIC_RELAXED) == (uint32_t) arch_get_core_id() + 1) // NOLINT

/// @brief Asserts that the current CPU holds the given spinlock
#define assert_spinlock_held(lock) assert(spinlock_is_held_by_self(lock)) // NOLINT

/**
 * @brief A spinlock that raises the IPL to at least IPL_DISPATCH on acquire
 * @note This is identical to @ref spinlock_t, the types are kept apart to document intent
 */
typedef struct {
    ATOMIC uint32_t lock;
    ATOMIC uint32_t owner;
} spinlock_t;

/**
 * @brief A spinlock that raises the IPL to IPL_HIGH_LEVEL on acquire and restores it on release
 * @note These should only be used when the lock could be grabbed from a hardirq context
 */
typedef struct {
    ATOMIC uint32_t lock;
    ATOMIC uint32_t owner;
} spinlock_no_int_t;

#define SPINLOCK_INIT ((spinlock_t) { 0 })
#define SPINLOCK_NO_INT_INIT ((spinlock_no_int_t) { 0 })

/**
 * @brief Acquires a spinlock and raises the IPL to at least IPL_DISPATCH
 */
[[nodiscard]] ipl_t spinlock_acquire(spinlock_t* lock);

/**
 * @brief Releases a spinlock and restores the IPL to @p ipl
 */
void spinlock_release(spinlock_t* lock, ipl_t ipl);

/**
 * @brief Acquires a spinlock
 * @note Required to be called at or above IPL_DISPATCH
 */
void spinlock_acquire_at_dpc_level(spinlock_t* lock);

/**
 * @brief Releases a spinlock
 * @note Required to be called at or above IPL_DISPATCH
 */
void spinlock_release_from_dpc_level(spinlock_t* lock);

/**
 * @brief Acquires a spinlock and raises the IPL to IPL_HIGH_LEVEL
 * @return The IPL in effect before the lock was acquired
 */
[[nodiscard]] ipl_t spinlock_noint_acquire(spinlock_no_int_t* lock);

/**
 * @brief Releases a spinlock and restores the IPL to @p ipl
 */
void spinlock_noint_release(spinlock_no_int_t* lock, ipl_t ipl);
