#include <arch/ia64/hardware/iosapic.h>
#include <arch/ia64/internal/asm_defs.h>
#include <common/hardware/io.h>
#include <common/init.h>
#include <common/log.h>
#include <lib/list.h>
#include <lib/types.h>
#include <memory/heap.h>
#include <memory/vma.h>
#include <memory/vmk.h>
#include <stddef.h>
#include <stdint.h>
#include <uacpi/acpi.h>
#include <uacpi/status.h>
#include <uacpi/tables.h>
#include <uacpi/uacpi.h>

/// I/O SAPIC register offsets
#define IOSAPIC_IOREGSEL 0x00
#define IOSAPIC_IOWIN 0x10
#define IOSAPIC_EOI_REG 0x40

/// I/O SAPIC indirect register indices
#define IOSAPIC_REG_VERSION 0x01
#define IOSAPIC_REG_RTE_BASE 0x10

/// I/O SAPIC redirection entry bits
#define IOSAPIC_RTE_VECTOR_MASK 0xff
#define IOSAPIC_RTE_DELIVERY_MODE 0x700
#define IOSAPIC_RTE_POLARITY_LOW 0x2000
#define IOSAPIC_RTE_TRIGGER_LEVEL 0x8000
#define IOSAPIC_RTE_MASKED 0x10000
#define IOSAPIC_RTE_EID_SHIFT 48
#define IOSAPIC_RTE_ID_SHIFT 56

/// Delivery mode fixed (000) for a normal interrupt
#define IOSAPIC_DELIVERY_FIXED 0x00

#define IOSAPIC_MMIO_SIZE 0x2000

typedef struct {
    uint8_t id;
    uint32_t gsi_base;
    uint32_t gsi_count;
    io_region_t io;

    list_node_t list_node;
} iosapic_t;

static list_t g_iosapics = LIST_INIT;
static bool g_iosapic_initialized;

typedef struct {
    uint8_t source;
    uint32_t gsi;
    uint16_t flags;
} iosapic_override_t;

static iosapic_override_t g_iosapic_overrides[16];
static size_t g_iosapic_override_count;

/// @brief iosapic responsible for each level triggered vector, or nullptr if not level triggered
static iosapic_t* g_level_vectors[256];

static uint32_t iosapic_read(const iosapic_t* iosapic, uint32_t reg) {
    io_write32(&iosapic->io, IOSAPIC_IOREGSEL, reg);
    return io_read32(&iosapic->io, IOSAPIC_IOWIN);
}

static void iosapic_write(const iosapic_t* iosapic, uint32_t reg, uint32_t value) {
    io_write32(&iosapic->io, IOSAPIC_IOREGSEL, reg);
    io_write32(&iosapic->io, IOSAPIC_IOWIN, value);
}

static uint64_t iosapic_read_rte(const iosapic_t* iosapic, uint32_t pin) {
    uint32_t reg = IOSAPIC_REG_RTE_BASE + pin * 2;
    uint64_t low = iosapic_read(iosapic, reg);
    uint64_t high = iosapic_read(iosapic, reg + 1);
    return low | (high << 32);
}

static void iosapic_write_rte(iosapic_t* iosapic, uint32_t pin, uint64_t rte) {
    uint32_t reg = IOSAPIC_REG_RTE_BASE + pin * 2;
    /// Keep the entry masked while the destination half is updated.
    iosapic_write(iosapic, reg, (uint32_t) rte | (uint32_t) IOSAPIC_RTE_MASKED);
    iosapic_write(iosapic, reg + 1, (uint32_t) (rte >> 32));
    iosapic_write(iosapic, reg, (uint32_t) rte);
}

static uacpi_iteration_decision iosapic_madt_entry(uacpi_handle handle, struct acpi_entry_hdr* hdr) {
    (void) handle;
    if(hdr->type == ACPI_MADT_ENTRY_TYPE_INTERRUPT_SOURCE_OVERRIDE) {
        if(hdr->length < sizeof(struct acpi_madt_interrupt_source_override)) {
            LOG_WARN("iosapic: truncated MADT interrupt source override\n");
            return UACPI_ITERATION_DECISION_CONTINUE;
        }
        if(g_iosapic_override_count >= sizeof(g_iosapic_overrides) / sizeof(g_iosapic_overrides[0])) {
            LOG_WARN("iosapic: too many MADT interrupt source overrides, ignoring remaining entries\n");
            return UACPI_ITERATION_DECISION_CONTINUE;
        }

        const struct acpi_madt_interrupt_source_override* entry = (const struct acpi_madt_interrupt_source_override*) hdr;
        iosapic_override_t* override = &g_iosapic_overrides[g_iosapic_override_count++];
        override->source = entry->source;
        override->gsi = entry->gsi;
        override->flags = entry->flags;
        return UACPI_ITERATION_DECISION_CONTINUE;
    }

    if(hdr->type != ACPI_MADT_ENTRY_TYPE_IOSAPIC) {
        return UACPI_ITERATION_DECISION_CONTINUE;
    }
    if(hdr->length < sizeof(struct acpi_madt_iosapic)) {
        LOG_WARN("iosapic: truncated MADT I/O SAPIC entry\n");
        return UACPI_ITERATION_DECISION_CONTINUE;
    }

    const struct acpi_madt_iosapic* entry = (const struct acpi_madt_iosapic*) hdr;
    uintptr_t phys = (uintptr_t) entry->address;
    uintptr_t phys_aligned = ALIGN_DOWN(phys, PAGE_SIZE_DEFAULT);
    size_t offset = phys - phys_aligned;
    size_t length = ALIGN_UP(offset + IOSAPIC_MMIO_SIZE, PAGE_SIZE_DEFAULT);

    virt_addr_t virt = (virt_addr_t) vmk_map_direct(VMA_NO_HINT, length, VMA_PROT_RW, VMA_CACHE_DISABLE, phys_aligned, VMA_FLAG_NO_PAGEDB);
    if(virt == 0) {
        LOG_WARN("iosapic: failed to map MMIO region at 0x%lx\n", (unsigned long) entry->address);
        return UACPI_ITERATION_DECISION_CONTINUE;
    }

    iosapic_t* iosapic = (iosapic_t*) heap_alloc(sizeof(iosapic_t));
    if(iosapic == nullptr) {
        LOG_WARN("iosapic: out of memory allocating I/O SAPIC\n");
        return UACPI_ITERATION_DECISION_CONTINUE;
    }

    iosapic->id = entry->id;
    iosapic->gsi_base = entry->gsi_base;
    iosapic->io = IO_REGION_MMIO(virt + offset);

    uint32_t version = iosapic_read(iosapic, IOSAPIC_REG_VERSION);
    iosapic->gsi_count = ((version >> 16) & 0xff) + 1;

    size_t index = g_iosapics.count;
    list_push_back(&g_iosapics, &iosapic->list_node);

    for(uint32_t pin = 0; pin < iosapic->gsi_count; pin++) {
        iosapic_write_rte(iosapic, pin, IOSAPIC_RTE_MASKED);
    }

    LOG_INFO("iosapic[%zu]: id %u, mmio 0x%lx -> 0x%lx, version 0x%08x, gsi range %u-%u\n", index, iosapic->id, (unsigned long) entry->address, (unsigned long) virt, version, iosapic->gsi_base, iosapic->gsi_base + iosapic->gsi_count - 1);

    return UACPI_ITERATION_DECISION_CONTINUE;
}

void arch_iosapic_init(void) {
    if(g_iosapic_initialized) {
        return;
    }
    g_iosapic_initialized = true;

    if(!g_init_boot_info->rdsp_physical || uacpi_get_current_init_level() < UACPI_INIT_LEVEL_SUBSYSTEM_INITIALIZED) {
        LOG_WARN("iosapic: ACPI tables are not available\n");
        return;
    }

    uacpi_table madt;
    if(uacpi_table_find_by_signature(ACPI_MADT_SIGNATURE, &madt) != UACPI_STATUS_OK) {
        LOG_WARN("iosapic: MADT not found\n");
        return;
    }

    uacpi_for_each_subtable(madt.hdr, sizeof(struct acpi_madt), iosapic_madt_entry, nullptr);
    uacpi_table_unref(&madt);

    if(g_iosapics.count == 0) {
        LOG_WARN("iosapic: MADT has no I/O SAPIC entries\n");
    } else {
        LOG_OKAY("iosapic: initialized %zu I/O SAPIC(s)\n", g_iosapics.count);
    }
}

static iosapic_t* iosapic_for_gsi(uint32_t gsi, uint32_t* pin_out) {
    LIST_FOR_EACH(&g_iosapics, iosapic_entry) {
        iosapic_t* iosapic = CONTAINER_OF(iosapic_entry, iosapic_t, list_node);
        if(gsi >= iosapic->gsi_base && gsi - iosapic->gsi_base < iosapic->gsi_count) {
            *pin_out = gsi - iosapic->gsi_base;
            return iosapic;
        }
    }
    return nullptr;
}

arch_iosapic_irq_config_t arch_iosapic_resolve_irq(uint32_t irq) {
    arch_iosapic_irq_config_t config = {
        .gsi = irq,
        .low_polarity = false,
        .trigger_edge = true,
    };

    const iosapic_override_t* override = nullptr;

    /// ACPI interrupt numbers below 16 may be legacy ISA IRQ sources
    for(size_t i = 0; irq < 16 && i < g_iosapic_override_count; i++) {
        if(g_iosapic_overrides[i].source == irq) {
            override = &g_iosapic_overrides[i];
            break;
        }
    }
    if(override == nullptr) {
        for(size_t i = 0; i < g_iosapic_override_count; i++) {
            if(g_iosapic_overrides[i].gsi == irq) {
                override = &g_iosapic_overrides[i];
                break;
            }
        }
    }

    if(override != nullptr) {
        config.gsi = override->gsi;

        switch(override->flags & ACPI_MADT_POLARITY_MASK) {
            case ACPI_MADT_POLARITY_ACTIVE_LOW:  config.low_polarity = true; break;
            case ACPI_MADT_POLARITY_ACTIVE_HIGH: config.low_polarity = false; break;
            default:                             break;
        }
        switch(override->flags & ACPI_MADT_TRIGGERING_MASK) {
            case ACPI_MADT_TRIGGERING_EDGE:  config.trigger_edge = true; break;
            case ACPI_MADT_TRIGGERING_LEVEL: config.trigger_edge = false; break;
            default:                         break;
        }
    }

    return config;
}

bool arch_iosapic_map_gsi(uint32_t gsi, uint64_t lid, bool low_polarity, bool trigger_mode, uint8_t vector) {
    assert(g_iosapic_initialized);

    uint32_t pin = 0;
    iosapic_t* iosapic = iosapic_for_gsi(gsi, &pin);
    if(iosapic == nullptr) {
        LOG_WARN("iosapic: no I/O SAPIC found for GSI %u\n", gsi);
        return false;
    }

    uint8_t id = (uint8_t) ((lid >> IA64_LID_ID_SHIFT) & IA64_LID_ID_MASK);
    uint8_t eid = (uint8_t) ((lid >> IA64_LID_EID_SHIFT) & IA64_LID_EID_MASK);

    uint64_t rte = (((uint64_t) vector) & IOSAPIC_RTE_VECTOR_MASK) | IOSAPIC_DELIVERY_FIXED;
    rte |= ((uint64_t) id) << IOSAPIC_RTE_ID_SHIFT;
    rte |= ((uint64_t) eid) << IOSAPIC_RTE_EID_SHIFT;
    if(!trigger_mode) {
        rte |= IOSAPIC_RTE_TRIGGER_LEVEL;
    }
    if(low_polarity) {
        rte |= IOSAPIC_RTE_POLARITY_LOW;
    }

    iosapic_write_rte(iosapic, pin, rte);
    g_level_vectors[vector] = !trigger_mode ? iosapic : nullptr;

    LOG_INFO("iosapic: routed GSI %u (pin %u) to vector %u on id %u eid %u (%s, %s)\n", gsi, pin, vector, id, eid, trigger_mode ? "edge" : "level", low_polarity ? "active low" : "active high");
    return true;
}

void arch_iosapic_mask_gsi(uint32_t gsi, bool masked) {
    uint32_t pin = 0;
    iosapic_t* iosapic = iosapic_for_gsi(gsi, &pin);
    if(iosapic == nullptr) {
        LOG_WARN("iosapic: no I/O SAPIC found for GSI %u\n", gsi);
        return;
    }

    uint64_t rte = iosapic_read_rte(iosapic, pin);
    if(masked) {
        rte |= IOSAPIC_RTE_MASKED;
    } else {
        rte &= ~IOSAPIC_RTE_MASKED;
    }
    iosapic_write_rte(iosapic, pin, rte);
}

void arch_iosapic_eoi(uint8_t vector) {
    iosapic_t* iosapic = g_level_vectors[vector];
    if(iosapic == nullptr) {
        return;
    }
    io_write32(&iosapic->io, IOSAPIC_EOI_REG, vector);
}
