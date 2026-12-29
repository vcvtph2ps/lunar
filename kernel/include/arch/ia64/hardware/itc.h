#pragma once
#include <stdint.h>

/// @brief Query and cache the interval time counter rate from PAL
void arch_itc_frequency_init(void);

/// @brief Interval time counter rate in ticks per second
uint64_t arch_itc_frequency(void);
