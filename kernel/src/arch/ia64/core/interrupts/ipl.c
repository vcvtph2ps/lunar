#include <arch/ia64/machine.h>
#include <common/ipl.h>
#include <stdint.h>

ipl_t ipl_arch_vector_ipl(uint16_t vector) {
    if(vector < 16) {
        return IPL_HIGH_LEVEL;
    }

    uint32_t level = (uint32_t) vector >> 4;
    if(level < (uint32_t) IPL_DEVICE) {
        level = (uint32_t) IPL_DEVICE;
    }
    if(level > (uint32_t) IPL_HIGH_LEVEL) {
        level = (uint32_t) IPL_HIGH_LEVEL;
    }
    return (ipl_t) level;
}

void ipl_arch_set_hw(ipl_t ipl) {
    uint64_t tpr = ((uint64_t) (uint32_t) ipl & 0xf) << 4;
    ia64_write_tpr(tpr);
}
