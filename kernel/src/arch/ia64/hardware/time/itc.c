#include <arch/ia64/cpu_local.h>
#include <arch/ia64/hardware/itc.h>
#include <arch/ia64/hardware/time/itc.h>
#include <arch/ia64/machine.h>
#include <common/arch.h>
#include <common/assert.h>
#include <common/time/time.h>
#include <stdint.h>

#define MICROSECONDS_PER_SECOND 1000000ULL

static time_timer_t g_itc_timer;

/// @brief Scales value by the timebase frequency without overflowing a 64 bit integer
[[nodiscard]] static uint64_t itc_microseconds_to_ticks(uint64_t microseconds, uint64_t frequency) {
    return (microseconds / MICROSECONDS_PER_SECOND) * frequency + ((microseconds % MICROSECONDS_PER_SECOND) * frequency) / MICROSECONDS_PER_SECOND;
}

static void itc_sleep(time_timer_t* self, uint64_t microseconds) {
    (void) self;

    uint64_t frequency = arch_itc_frequency();
    assert(frequency != 0);

    uint64_t deadline = ia64_read_itc() + itc_microseconds_to_ticks(microseconds, frequency);

    while(ia64_read_itc() < deadline) {
        arch_spin_hint();
    }
}

static uint64_t itc_read_raw(time_timer_t* self) {
    (void) self;
    return ia64_read_itc();
}

static uint64_t itc_read_microseconds(time_timer_t* self) {
    (void) self;

    uint64_t frequency = arch_itc_frequency();
    assert(frequency != 0);

    uint64_t ticks = ia64_read_itc();
    return (ticks / frequency) * MICROSECONDS_PER_SECOND + ((ticks % frequency) * MICROSECONDS_PER_SECOND) / frequency;
}

time_timer_t* arch_itc_timer_init(void) {
    if(arch_itc_frequency() == 0) {
        return nullptr;
    }

    g_itc_timer = (time_timer_t) {
        .score = 50,
        .name = "itc",
        .sleep = itc_sleep,
        .read_raw = itc_read_raw,
        .read_microseconds = itc_read_microseconds,
        .exclusive = false,
        .private = nullptr,
    };

    return &g_itc_timer;
}
