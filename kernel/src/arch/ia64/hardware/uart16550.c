#include <arch/ia64/hardware/iosapic.h>
#include <arch/ia64/interrupts/interrupt_alloc.h>
#include <arch/ia64/machine.h>
#include <common/arch.h>
#include <common/hardware/uart16550.h>
#include <common/init.h>
#include <common/interrupts/interrupt.h>
#include <common/log.h>
#include <lib/types.h>
#include <stddef.h>
#include <stdint.h>
#include <uacpi/acpi.h>
#include <uacpi/status.h>
#include <uacpi/tables.h>
#include <uacpi/uacpi.h>

typedef struct {
    uint32_t gsi;
    bool level_triggered;
    bool active_low;
} uart_irq_info_t;

static uart16550_t g_early_uart;

void uart16550_early_setup() {
    switch(g_init_boot_info->serial.type) {
        case BOOTINFO_SERIAL_TYPE_PIO:
            g_early_uart = (uart16550_t) {
                .io = IO_REGION_PORT(g_init_boot_info->serial.base),
                .irq = UART16550_IRQ_NONE,
            };
            break;
        case BOOTINFO_SERIAL_TYPE_MMIO:
            g_early_uart = (uart16550_t) {
                .io = IO_REGION_MMIO(g_init_boot_info->serial.base),
                .irq = UART16550_IRQ_NONE,
            };
            break;
        default: return;
    }

    if(!uart16550_init(&g_early_uart, UART16550_DIVISOR_115200)) {
        return;
    }

    uart16550_set_default(&g_early_uart);
    (void) uart16550_add_log_sink();
    g_uart16550_works = true;
}

static bool uart_gas_matches_bootinfo(const struct acpi_gas* gas) {
    bootinfo_serial_type_t type;
    if(gas->address_space_id == ACPI_AS_ID_SYS_MEM) {
        type = BOOTINFO_SERIAL_TYPE_MMIO;
    } else if(gas->address_space_id == ACPI_AS_ID_SYS_IO) {
        type = BOOTINFO_SERIAL_TYPE_PIO;
    } else {
        return false;
    }
    return type == g_init_boot_info->serial.type && gas->address == g_init_boot_info->serial.base;
}

[[nodiscard]] static bool uart_irq_from_hcdp(uart_irq_info_t* out) {
    if(!g_init_boot_info->rdsp_physical || uacpi_get_current_init_level() < UACPI_INIT_LEVEL_SUBSYSTEM_INITIALIZED) {
        return false;
    }

    uacpi_table table;
    if(uacpi_table_find_by_signature(ACPI_PCDP_SIGNATURE, &table) != UACPI_STATUS_OK) {
        return false;
    }

    bool found = false;
    const struct acpi_sdt_hdr* hdr = table.hdr;
    if(hdr->length >= sizeof(struct acpi_pcdp)) {
        const struct acpi_pcdp* pcdp = (const struct acpi_pcdp*) hdr;
        size_t max_entries = (hdr->length - sizeof(struct acpi_pcdp)) / sizeof(struct acpi_pcdp_uart);
        size_t count = pcdp->num_uart_entries < max_entries ? pcdp->num_uart_entries : max_entries;

        for(size_t i = 0; i < count; i++) {
            const struct acpi_pcdp_uart* uart = &pcdp->uart_entries[i];
            if(uart->type > ACPI_PCDP_ENTRY_TYPE_UART_DEBUG_PORT) {
                break;
            }
            if(!uart_gas_matches_bootinfo(&uart->base_address)) {
                continue;
            }
            if((uart->flags & ACPI_PCDP_UART_INTERRUPT) == 0) {
                continue;
            }

            *out = (uart_irq_info_t) {
                .gsi = uart->gsi,
                .level_triggered = (uart->flags & ACPI_PCDP_UART_INTERRUPT_EDGE) == 0,
                .active_low = (uart->flags & ACPI_PCDP_UART_INTERRUPT_ACTIVE_LOW) != 0,
            };
            found = true;
            break;
        }
    }

    uacpi_table_unref(&table);
    return found;
}

[[nodiscard]] static bool uart_irq_from_spcr(uart_irq_info_t* out) {
    if(!g_init_boot_info->rdsp_physical || uacpi_get_current_init_level() < UACPI_INIT_LEVEL_SUBSYSTEM_INITIALIZED) {
        return false;
    }

    uacpi_table table;
    if(uacpi_table_find_by_signature(ACPI_SPCR_SIGNATURE, &table) != UACPI_STATUS_OK) {
        return false;
    }

    bool found = false;
    const struct acpi_spcr* spcr = (const struct acpi_spcr*) table.hdr;
    if(table.hdr->length >= offsetof(struct acpi_spcr, gsi) + sizeof(spcr->gsi) && (spcr->interrupt_type & ACPI_SPCR_INTERRUPT_TYPE_IOSAPIC) != 0 && (spcr->base_address.address == 0 || uart_gas_matches_bootinfo(&spcr->base_address))) {
        // SPCR has no trigger/polarity fields; ACPI defaults to edge-triggered, active-high.
        *out = (uart_irq_info_t) {
            .gsi = spcr->gsi,
            .level_triggered = false,
            .active_low = false,
        };
        found = true;
    }

    uacpi_table_unref(&table);
    return found;
}

static void uart_interrupt_handler(arch_interrupt_frame_t* frame, void* ctx) {
    (void) frame;
    uart16550_handle_interrupt((uart16550_t*) ctx);
}

void uart16550_setup(void) {
    uart16550_t* uart = g_uart16550_default;
    if(uart == nullptr) {
        LOG_WARN("uart16550: no console UART to wire an interrupt for\n");
        return;
    }

    uart_irq_info_t irq;
    if(!uart_irq_from_hcdp(&irq) && !uart_irq_from_spcr(&irq)) {
        LOG_WARN("uart16550: no interrupt found for the console UART, receive will be unavailable\n");
        return;
    }

    uint8_t vector = arch_interrupt_alloc_allocate();
    if(vector == 0) {
        arch_panic("uart16550: failed to allocate interrupt vector\n");
    }

    uint64_t lid = ia64_read_lid();
    if(!arch_iosapic_map_gsi(irq.gsi, lid, irq.active_low, !irq.level_triggered, vector)) {
        LOG_WARN("uart16550: failed to route GSI %u to vector %u, receive will be unavailable\n", irq.gsi, vector);
        return;
    }

    uart->irq = irq.gsi;
    uart->irq_low_polarity = irq.active_low;
    uart->irq_edge_triggered = !irq.level_triggered;
    interrupt_set_hardirq_handler(vector, uart_interrupt_handler, uart);

    if(!uart16550_start_rx_worker()) {
        LOG_WARN("uart16550: failed to start receive worker\n");
    }

    uart16550_set_rx_interrupt(uart, true);
    LOG_OKAY("uart16550: receive enabled on GSI %u vector %u (%s, %s)\n", irq.gsi, vector, irq.level_triggered ? "level" : "edge", irq.active_low ? "active-low" : "active-high");
}
