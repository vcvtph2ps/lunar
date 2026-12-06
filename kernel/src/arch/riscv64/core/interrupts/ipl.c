#include <arch/riscv64/hardware/plic.h>
#include <arch/riscv64/internal/csr.h>
#include <arch/riscv64/interrupts/interrupt.h>
#include <common/ipl.h>
#include <stdint.h>

ipl_t ipl_arch_vector_ipl(uint16_t vector) {
    /// Vectors at or above ARCH_INTERRUPT_PLIC_IRQ_BASE are a PLIC source
    if(vector >= ARCH_INTERRUPT_PLIC_IRQ_BASE) {
        uint32_t irq = vector - ARCH_INTERRUPT_PLIC_IRQ_BASE;
        uint32_t priority = arch_plic_get_priority(irq);
        if(priority == 0) {
            return IPL_DEVICE;
        }

        uint32_t level = (uint32_t) IPL_DEVICE + priority - 1;
        if(level > (uint32_t) IPL_HIGH_LEVEL) {
            level = (uint32_t) IPL_HIGH_LEVEL;
        }
        return (ipl_t) level;
    }

    /// Local interrupt causes have no priority of their own
    switch(vector) {
        case ARCH_INTERRUPT_CAUSE_SSI: [[fallthrough]];
        case ARCH_INTERRUPT_CAUSE_STI: [[fallthrough]];
        case ARCH_INTERRUPT_CAUSE_SEI: return IPL_DEVICE;
        default:                       return IPL_HIGH_LEVEL;
    }
}

void ipl_arch_set_hw(ipl_t ipl) {
    /// Local causes (timer/IPI) only exist at the device level, mask them once the level reaches it
    const uint64_t local_mask = ARCH_CSR_SIE_STIE | ARCH_CSR_SIE_SSIE;
    if((uint32_t) ipl < (uint32_t) IPL_DEVICE) {
        ARCH_CSR_SET_BITS(sie, local_mask);
    } else {
        ARCH_CSR_CLEAR_BITS(sie, local_mask);
    }

    /// Keep the global external enable on and mask individual sources through the PLIC threshold
    ARCH_CSR_SET_BITS(sie, ARCH_CSR_SIE_SEIE);

    uint32_t threshold;
    if((uint32_t) ipl >= (uint32_t) IPL_HIGH_LEVEL) {
        threshold = 0xFFFFFFFF;
    } else if((uint32_t) ipl >= (uint32_t) IPL_DEVICE) {
        threshold = (uint32_t) ipl - (uint32_t) IPL_DEVICE + 1;
    } else {
        threshold = 0;
    }

    arch_plic_set_threshold(threshold);
}
