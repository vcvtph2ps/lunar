#include <arch/x86_64/internal/cr.h>
#include <common/ipl.h>
#include <stdint.h>

ipl_t ipl_arch_vector_ipl(uint16_t vector) {
    if(vector < 0x20) {
        return IPL_HIGH_LEVEL;
    }

    uint32_t level = vector >> 4;
    if(level < (uint32_t) IPL_DEVICE) {
        level = (uint32_t) IPL_DEVICE;
    }
    if(level > (uint32_t) IPL_HIGH_LEVEL) {
        level = (uint32_t) IPL_HIGH_LEVEL;
    }
    return (ipl_t) level;
}

void ipl_arch_set_hw(ipl_t ipl) {
    arch_cr_write_cr8((uint64_t) (uint32_t) ipl);
}
