#pragma once
#include <stdint.h>

typedef enum {
    ARCH_FPSWA_TRAP_TYPE_TRAP = 0,
    ARCH_FPSWA_TRAP_TYPE_FAULT = 1
} arch_fpswa_trap_type;

/// FPSWA emulation request and result state
/// Register fields are updated in place by FPSWA and must outlive the call
typedef struct {
    arch_fpswa_trap_type trap_type;

    /// Address of the instruction bundle to decode
    uintptr_t bundle;

    uint64_t ipsr;
    uint64_t fpsr;
    uint64_t isr;
    uint64_t preds;
    uint64_t ifs;

    /// Base of the interrupt frame's saved FP registers f6-f15
    uintptr_t fp_scratch;
} arch_fpswa_request_t;

/// @brief Initialize FPSWA from the physical address the prekernel discovered
/// @param fpswa_phys Physical address of the interface, or 0 if unavailable
void arch_fpswa_init(uintptr_t fpswa_phys);

/// @return true if an FPSWA interface was found and is usable
bool arch_fpswa_available(void);

/// @brief Emulate one floating point operation through FPSWA
/// @return true if FPSWA emulation succeeded
bool arch_fpswa_handle_exception(arch_fpswa_request_t* request);
