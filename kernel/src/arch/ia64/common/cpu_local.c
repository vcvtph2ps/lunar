#include <arch/ia64/cpu_local.h>
#include <arch/ia64/machine.h>
#include <common/cpu_local.h>
#include <common/ipl.h>
#include <memory/ptm.h>

arch_cpu_local_t* g_cpu_local_storage;

void cpu_local_init_bsp(uintptr_t cpu_local_ptr) {
    g_cpu_local_storage = (arch_cpu_local_t*) cpu_local_ptr;

    arch_cpu_local_t* cpu_local = &g_cpu_local_storage[0];
    cpu_local->self = cpu_local;
    cpu_local->core_id = 0;
    cpu_local->kernel_gp = ia64_read_gp();

    ia64_set_cpu_local_kr(PTM_FROM_HHDM(cpu_local));
    ia64_set_cpu_local_kr_virt((uintptr_t) cpu_local);

    ipl_init();
}

void cpu_local_init(uint32_t core_id) {
    arch_cpu_local_t* cpu_local = &g_cpu_local_storage[core_id];
    cpu_local->self = cpu_local;
    cpu_local->core_id = core_id;
    cpu_local->kernel_gp = ia64_read_gp();

    ia64_set_cpu_local_kr(PTM_FROM_HHDM(cpu_local));
    ia64_set_cpu_local_kr_virt((uintptr_t) cpu_local);

    ipl_init();
}

uint16_t arch_cpu_local_get_core_lsapic_id(uint32_t core_id) {
    return g_cpu_local_storage[core_id].lsapic_id;
}

arch_cpu_local_t* cpu_local_get_other(uint32_t core_id) {
    return &g_cpu_local_storage[core_id];
}
