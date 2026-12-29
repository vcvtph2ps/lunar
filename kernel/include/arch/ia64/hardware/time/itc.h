#pragma once
#include <common/time/time.h>

/**
 * @brief Creates the ia64 itc timer
 * @return The timer instance
 */
time_timer_t* arch_itc_timer_init(void);

/**
 * @brief Returns the itc timer instance for the current CPU
 */
time_timer_t* arch_itc_timer_get();
