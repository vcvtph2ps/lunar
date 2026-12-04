#pragma once
#include <common/sync/wait_obj.h>
#include <common/time/time.h>
#include <lib/list.h>
#include <stdint.h>


typedef struct timer_wait {
    wait_obj_t obj;
    time_source_t source;
    uint64_t deadline_ns;
    uint64_t started_ns;

    list_node_t list_node;

    ATOMIC bool pending;
} timer_wait_t;

/**
 * @brief Create a timer that will signal its wait object after the given number of milliseconds
 * @note The timer must be freed with timer_wait_free() once the wait it backs completes
 */
timer_wait_t* timer_wait_create(time_source_t source, uint64_t msec);

/**
 * @brief Create a timer that will signal its wait object after the given number of nanoseconds
 * @note The timer must be freed with timer_wait_free() once the wait it backs completes
 */
timer_wait_t* timer_wait_create_ns(time_source_t source, uint64_t nsec);

/**
 * @brief Remove a timer from the global timer list and free it
 */
void timer_wait_free(timer_wait_t* timer);

/**
 * @brief Fire any timers whose deadline has passed, signalling their wait objects
 */
void timer_wait_check();
