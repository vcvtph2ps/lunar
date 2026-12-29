#include <arch/ia64/cpu_local.h>
#include <arch/ia64/hardware/pib.h>
#include <arch/ia64/interrupts/interrupt.h>
#include <arch/ia64/interrupts/interrupt_alloc.h>
#include <arch/ia64/machine.h>
#include <common/arch.h>
#include <common/assert.h>
#include <common/init.h>
#include <common/interrupts/dpc.h>
#include <common/interrupts/interrupt.h>
#include <common/interrupts/ipi.h>
#include <common/log.h>
#include <lib/helpers.h>

uint8_t g_ipi_vector = 0;
uint8_t g_panic_ipi_vector = 0;

static void ipi_handle_deferred(void* ctx) {
    (void) ctx;
    ipi_reclaim();
}

static void ipi_interrupt_handler(arch_interrupt_frame_t* frame, void* ctx) {
    (void) ctx;
    (void) frame;
    ipi_handle();
    dpc_queue(CPU_LOCAL_GET_SELF()->ipi.dpc_free_item);
}

[[noreturn]] static void ipi_panic_interrupt_handler(arch_interrupt_frame_t* frame, void* ctx) {
    (void) ctx;
    (void) frame;

    ia64_write_eoi();
    ipi_handle_panic();
}

void ipi_init(uint32_t core_id) {
    if(INIT_CORE_IS_BSP(core_id)) {
        g_ipi_vector = arch_interrupt_alloc_allocate();
        g_panic_ipi_vector = arch_interrupt_alloc_allocate();
        assertf(g_ipi_vector != 0 && g_panic_ipi_vector != 0, "ipi: no interrupt vectors left\n");
        interrupt_set_hardirq_handler(g_ipi_vector, ipi_interrupt_handler, nullptr);
        interrupt_set_hardirq_handler(g_panic_ipi_vector, ipi_panic_interrupt_handler, nullptr);
    }
    CPU_LOCAL_GET_SELF()->ipi.dpc_free_item = dpc_create(ipi_handle_deferred, nullptr);
}

void arch_send_ipi(uint32_t core_id) {
    if(g_ipi_vector == 0 || g_arch_pib_base == 0) {
        LOG_WARN("IPI to core %d unavailable (vector=%u, pib=0x%lx)\n", core_id, g_ipi_vector, g_arch_pib_base);
        return;
    }
    arch_pib_send_ipi(g_arch_pib_base, arch_cpu_local_get_core_lsapic_id(core_id), g_ipi_vector);
}

void arch_send_panic_ipi(uint32_t core_id) {
    if(g_panic_ipi_vector == 0 || g_arch_pib_base == 0) {
        return;
    }
    arch_pib_send_ipi(g_arch_pib_base, arch_cpu_local_get_core_lsapic_id(core_id), g_panic_ipi_vector);
}
