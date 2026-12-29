#include <arch/ia64/fpswa.h>
#include <arch/ia64/hardware/fpu.h>
#include <arch/ia64/interrupts/interrupt_alloc.h>
#include <arch/ia64/machine.h>
#include <arch/ia64/memory/tr.h>
#include <common/assert.h>
#include <common/cpu_local.h>
#include <common/init.h>
#include <common/interrupts/dpc.h>
#include <common/interrupts/interrupt.h>
#include <common/interrupts/ipi.h>
#include <lib/types.h>
#include <memory/ptm.h>


void init_stage_arch_cpu(uint32_t core_id) {
    if(core_id == 0) {
        arch_fpswa_init(g_init_boot_info->ia64_fpswa);
    }

    arch_fpu_init(core_id);
    ia64_select_bank1();

    IA64_WRITE_REG_SRLZ("cr.dcr", IA64_READ_REG("cr.dcr") | IA64_DCR_DEFER_SPECULATION);

    dpc_init(core_id);
    interrupt_init(core_id);
    ipi_init(core_id);

    arch_tr_init();
    const int stack_slot = arch_tr_alloc();
    assert(stack_slot >= 0);
    CPU_LOCAL_WRITE(tr.stack_slot, (uint8_t) stack_slot);

    const uintptr_t boot_sp = IA64_READ_REG("r12");
    const uintptr_t boot_base = ALIGN_DOWN(boot_sp, ARCH_THREAD_KERNEL_STACK_SIZE);
    arch_tr_set(stack_slot, boot_base, (phys_addr_t) PTM_FROM_HHDM(boot_base), ARCH_THREAD_KERNEL_STACK_SIZE);

    const int rse_slot = arch_tr_alloc();
    assert(rse_slot >= 0);
    CPU_LOCAL_WRITE(tr.rse_slot, (uint8_t) rse_slot);

    const uintptr_t dpc_top = CPU_LOCAL_GET_SELF()->dpc_queue.stack_pointer_top;
    const uintptr_t dpc_base = dpc_top - DPC_STACK_SIZE;
    const int dpc_slot = arch_tr_alloc();
    assert(dpc_slot >= 0);
    CPU_LOCAL_WRITE(tr.dpc_stack_slot, (uint8_t) dpc_slot);
    arch_tr_set(dpc_slot, dpc_base, (phys_addr_t) PTM_FROM_HHDM(dpc_base), DPC_STACK_SIZE);

    const int cpu_local_slot = arch_tr_alloc();
    assert(cpu_local_slot >= 0);
    CPU_LOCAL_WRITE(tr.cpu_local_slot, (uint8_t) cpu_local_slot);
    arch_cpu_local_t* cpu_local = CPU_LOCAL_GET_SELF();
    arch_tr_set(cpu_local_slot, (uintptr_t) cpu_local, (phys_addr_t) PTM_FROM_HHDM(cpu_local), ARCH_PAGE_SIZE_4K);

    (void) arch_interrupt_enable();
    CPU_LOCAL_WRITE(online, true);
}
