#include <arch/ia64/cpu_local.h>
#include <arch/ia64/hardware/itc.h>
#include <arch/ia64/hardware/pib.h>
#include <arch/ia64/internal/ap_boot.h>
#include <arch/ia64/machine.h>
#include <arch/ia64/sal.h>
#include <common/arch.h>
#include <common/assert.h>
#include <common/cpu_local.h>
#include <common/init.h>
#include <common/log.h>
#include <lib/helpers.h>
#include <lib/string.h>
#include <lib/types.h>
#include <memory/pmm.h>
#include <memory/ptm.h>
#include <memory/ptm_internal.h>
#include <memory/vmk.h>
#include <protocol/bootinfo.h>
#include <stddef.h>
#include <stdint.h>

extern vma_address_space_t* g_vmk_global_address_space;

#define AP_STACK_ORDER ((uint8_t) (COUNT_TRAILING_ZEROS(ARCH_THREAD_KERNEL_STACK_SIZE) - COUNT_TRAILING_ZEROS(ARCH_PAGE_SIZE_DEFAULT)))

extern uint64_t g_ia64_ap_rendezvous_code;
extern uint64_t g_ia64_ap_rendezvous_size;
extern uint64_t g_ia64_ap_rendezvous_blob_size;
static arch_ap_boot_t* g_ia64_ap_boot;

void arch_start_aps(void) {
    uint64_t core_count = g_init_boot_info->core_count;
    if(core_count <= 1) {
        return;
    }

    arch_sal_init();

    bool sal_available = arch_sal_available();
    if(!sal_available || g_init_boot_info->ia64_ap_wake_vector == 0 || g_init_boot_info->ia64_pib_base == 0) {
        LOG_WARN("smp: SAL available=%d, wake_vector=0x%lx, pib=0x%lx, cannot start APs\n", sal_available, (uint64_t) g_init_boot_info->ia64_ap_wake_vector, (uint64_t) g_init_boot_info->ia64_pib_base);
        return;
    }

    for(uint64_t i = 0; i < core_count; i++) {
        cpu_local_get_other((uint32_t) i)->lsapic_id = (uint16_t) g_init_boot_info->cpus[i].arch_id;
    }

    uintptr_t trampoline_code_size = (uintptr_t) g_ia64_ap_rendezvous_size;
    uintptr_t trampoline_copy_size = (uintptr_t) g_ia64_ap_rendezvous_blob_size;
    if(trampoline_copy_size > PAGE_SIZE_DEFAULT) {
        arch_panic("smp: AP trampoline does not fit in a single page (size 0x%lx)\n", (uint64_t) trampoline_copy_size);
    }

    phys_addr_t trampoline_phys = pmm_alloc_page(PMM_FLAG_ZERO | PMM_FLAG_PANIC);
    void* trampoline_virt = PTM_TO_HHDM(trampoline_phys);
    memory_copy(trampoline_virt, (void*) g_ia64_ap_rendezvous_code, trampoline_copy_size);

    g_ia64_ap_boot = (arch_ap_boot_t*) ((uintptr_t) trampoline_virt + trampoline_code_size);

    uintptr_t trampoline_len_aligned = ALIGN_UP(trampoline_code_size, 16);

    uintptr_t kernel_gp = ia64_read_gp();

    g_ia64_ap_boot->ivt_va = 0;
    g_ia64_ap_boot->ivt_tc = 0;
    g_ia64_ap_boot->root_pa = g_vmk_global_address_space->ptm.top_level_page_table;
    ptm_internal_ia64_ivt_translation_entry(g_vmk_global_address_space, &g_ia64_ap_boot->ivt_va, &g_ia64_ap_boot->ivt_tc);

    LOG_INFO("smp: starting %lu application processor(s)\n", core_count - 1);

    int64_t sal_status = arch_sal_call(ARCH_SAL_SET_VECTORS, ARCH_SAL_VECTOR_OS_BOOT_RENDEZ, trampoline_phys, kernel_gp, trampoline_len_aligned, 0, 0, 0);
    if(sal_status != 0) {
        arch_panic("smp: SAL_SET_VECTORS failed (status=%ld)\n", (long) sal_status);
    }

    uint8_t wake_vector = (uint8_t) g_init_boot_info->ia64_ap_wake_vector;
    for(uint64_t i = 1; i < core_count; i++) {
        uintptr_t stack_phys = pmm_alloc_pages(AP_STACK_ORDER, PMM_FLAG_ZERO | PMM_FLAG_PANIC);
        uintptr_t stack_virt = (uintptr_t) PTM_TO_HHDM(stack_phys);
        if(stack_virt == 0) {
            arch_panic("smp: failed to allocate stack for core %lu\n", i);
        }

        uintptr_t cpu_local_virt = (uintptr_t) cpu_local_get_other((uint32_t) i);
        uintptr_t cpu_local_phys = (uintptr_t) PTM_FROM_HHDM(cpu_local_get_other((uint32_t) i));

        g_ia64_ap_boot->lid_key = (uint64_t) g_init_boot_info->cpus[i].arch_id;
        g_ia64_ap_boot->core_id = i;
        g_ia64_ap_boot->stack_top = stack_virt + ARCH_THREAD_KERNEL_STACK_SIZE;
        g_ia64_ap_boot->stack_rbs = stack_virt;
        g_ia64_ap_boot->cpu_local_virt = cpu_local_virt;
        g_ia64_ap_boot->cpu_local_phys = cpu_local_phys;
        ATOMIC_STORE(&g_ia64_ap_boot->ack, 0, ATOMIC_RELEASE);

        arch_pib_send_ipi(g_arch_pib_base, g_ia64_ap_boot->lid_key, wake_vector);

        while(ATOMIC_LOAD(&g_ia64_ap_boot->ack, ATOMIC_ACQUIRE) == 0) {
            arch_spin_hint();
        }

        LOG_OKAY("smp: core %lu began execution\n", i);
    }

    LOG_OKAY("smp: all %lu application processors booted\n", core_count - 1);
}
