#include <arch/ia64/hardware/iosapic.h>
#include <common/assert.h>
#include <common/console.h>
#include <common/framebuffer.h>
#include <common/hardware/pci.h>
#include <common/hardware/uart16550.h>
#include <common/init.h>
#include <common/log.h>
#include <lib/helpers.h>
#include <memory/heap.h>
#include <memory/pagedb.h>
#include <memory/pmm.h>
#include <memory/ptm.h>
#include <memory/slab.h>
#include <uacpi/event.h>
#include <uacpi/status.h>
#include <uacpi/uacpi.h>
#include <uacpi/utilities.h>

void init_stage_acpi_early(uint32_t core_id) {
    if(INIT_CORE_IS_BSP(core_id) && g_init_boot_info->rdsp_physical) {
        uacpi_status status = uacpi_initialize(UACPI_FLAG_BAD_CSUM_FATAL);
        if(uacpi_unlikely_error(status)) {
            LOG_FAIL("ACPI: early initialization failed uacpi_initialize, %s\n", uacpi_status_to_string(status));
        }
        pci_early_init();
    }
}

void init_stage_platform_early(uint32_t core_id) {
    if(INIT_CORE_IS_BSP(core_id)) {
        arch_iosapic_init();
    }
}

void uacpi_create_kernel_thread();

void init_stage_acpi(uint32_t core_id) {
    if(INIT_CORE_IS_BSP(core_id)) {
        uacpi_create_kernel_thread();

        uacpi_status status = uacpi_namespace_load();
        if(uacpi_unlikely_error(status)) {
            arch_panic("ACPI: initialization failed uacpi_namespace_load, %s\n", uacpi_status_to_string(status));
        }

        status = uacpi_set_interrupt_model(UACPI_INTERRUPT_MODEL_IOSAPIC);
        if(uacpi_unlikely_error(status)) {
            arch_panic("ACPI: initialization failed uacpi_set_interrupt_model, %s\n", uacpi_status_to_string(status));
        }

        status = uacpi_namespace_initialize();
        if(uacpi_unlikely_error(status)) {
            arch_panic("ACPI: initialization failed uacpi_namespace_initialize, %s\n", uacpi_status_to_string(status));
        }

        status = uacpi_finalize_gpe_initialization();
        if(uacpi_unlikely_error(status)) {
            arch_panic("ACPI: initialization failed uacpi_finalize_gpe_initialization, %s\n", uacpi_status_to_string(status));
        }
    }
}

void init_stage_platform(uint32_t core_id) {
    if(INIT_CORE_IS_BSP(core_id)) {
        uart16550_setup();

        bool pci = pci_init();
        assert(pci && "PCI: Failed to initialize PCI from ACPI");
    }
}
