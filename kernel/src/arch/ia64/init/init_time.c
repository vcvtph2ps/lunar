#include <arch/ia64/hardware/time/itc.h>
#include <common/arch.h>
#include <common/assert.h>
#include <common/cpu_local.h>
#include <common/init.h>
#include <common/interrupts/dpc.h>
#include <common/interrupts/interrupt.h>
#include <common/log.h>
#include <common/time/time.h>

void init_stage_time(uint32_t core_id) {
    if(INIT_CORE_IS_BSP(core_id)) {
        time_timer_t* timer = arch_itc_timer_init();
        assert(timer != nullptr);

        time_init(timer);
    }
}
