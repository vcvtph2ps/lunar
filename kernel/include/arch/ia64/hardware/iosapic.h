#pragma once
#include <stdint.h>

/// @brief Initialize I/O SAPICs
void arch_iosapic_init(void);

typedef struct {
    uint32_t gsi;
    bool low_polarity;
    bool trigger_edge;
} arch_iosapic_irq_config_t;

/**
 * @brief Resolve an ACPI IRQ/GSI to its I/O SAPIC GSI and line configuration
 * @param irq ACPI interrupt number (legacy IRQ source or GSI)
 * @return The resolved GSI and trigger/polarity
 */
[[nodiscard]] arch_iosapic_irq_config_t arch_iosapic_resolve_irq(uint32_t irq);

/**
 * @brief Program an I/O SAPIC redirection entry for a global system interrupt
 * @param gsi Global system interrupt number
 * @param lid Physical local ID of the target processor
 * @param low_polarity True = low active, false = high active
 * @param trigger_mode True = edge sensitive, false = level sensitive
 * @param vector Interrupt vector to deliver
 * @return true if a redirection entry was programmed
 */
[[nodiscard]] bool arch_iosapic_map_gsi(uint32_t gsi, uint64_t lid, bool low_polarity, bool trigger_mode, uint8_t vector);

/**
 * @brief Mask or unmask a GSI
 * @param gsi GSI to mask/unmask
 * @param masked True = mask, false = unmask
 */
void arch_iosapic_mask_gsi(uint32_t gsi, bool masked);

/**
 * @brief Notify the originating I/O SAPIC that a level triggered vector was serviced
 * @param vector The vector previously read from cr.ivr
 * @note Must be issued after cr.eoi for level triggered vectors
 */
void arch_iosapic_eoi(uint8_t vector);
