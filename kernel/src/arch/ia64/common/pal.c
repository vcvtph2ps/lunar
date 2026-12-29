#include <arch/ia64/hardware/itc.h>
#include <arch/ia64/pal.h>
#include <common/arch.h>
#include <common/init.h>
#include <common/log.h>
#include <stdint.h>

uintptr_t g_arch_pal_entry;

static uint64_t g_itc_frequency;

void arch_pal_init(void) {
    g_arch_pal_entry = g_init_boot_info->ia64_pal_entry;
    if(g_arch_pal_entry == 0) {
        LOG_WARN("pal: no PAL entry point; TLB purge will use the fallback sweep\n");
    }
}

void arch_itc_frequency_init(void) {
    if(g_arch_pal_entry == 0) {
        return;
    }

    arch_pal_retval_t base = arch_pal_call_static(ARCH_PAL_FREQ_BASE, 0, 0, 0);
    arch_pal_retval_t ratios = arch_pal_call_static(ARCH_PAL_FREQ_RATIOS, 0, 0, 0);
    if(base.status == 0 && ratios.status == 0) {
        uint64_t num = ratios.v2 >> 32;
        uint64_t den = ratios.v2 & 0xffffffff;
        if(base.v0 != 0 && den != 0) {
            g_itc_frequency = (base.v0 * num) / den;
        }
    }
    if(g_itc_frequency == 0) {
        arch_panic("pal: could not get itc frequency");
    }
    LOG_KTRC("pal: base_freq=%lu itc_freq=%lu\n", (unsigned long) base.v0, (unsigned long) g_itc_frequency);
}

uint64_t arch_itc_frequency(void) {
    return g_itc_frequency;
}
