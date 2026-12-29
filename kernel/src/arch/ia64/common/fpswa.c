#include <arch/ia64/fpswa.h>
#include <common/log.h>
#include <memory/ptm.h>
#include <memory/vma.h>
#include <memory/vmk.h>
#include <stddef.h>


/// @brief FP register state passed to FPSWA firmware handler
/// @note this struct is abi defined
typedef struct {
    /// @brief Bitmask for which floating point registers are present
    /// bit n set means f<n> is present (low 0-63, high 64-127)
    uint64_t bitmask_low64;
    uint64_t bitmask_high64;
    /// @brief f2-f5 (unused)
    void* low_preserved;
    /// @brief f6-f15
    void* low_volatile;
    /// @brief f16-f31 (unused)
    void* high_preserved;
    /// @brief f32-f127 (unused)
    void* high_volatile;
} fpswa_state_t;

/// @note err1, err2, and err3 are implementation defined
typedef struct {
    uint64_t status;
    uint64_t err1;
    uint64_t err2;
    uint64_t err3;
} fpswa_ret_t;

/// @brief FPSWA entry point, all register arguments are in/out, it reads the interrupted state and writes back the emulated state
typedef fpswa_ret_t (*fpswa_fn_t)(arch_fpswa_trap_type trap_type, void* target_bundle, uint64_t* ipsr, uint64_t* fpsr, uint64_t* isr, uint64_t* pr, uint64_t* ifs, fpswa_state_t* fp_state);

typedef struct {
    uint32_t revision;
    uint32_t reserved;
    fpswa_fn_t fpswa;
} fpswa_interface_t;

/// Bitmask selecting the f6-f15 registers saved in the interrupt frame
#define FPSWA_STATE_MASK_FRAME_SAVED 0xffc0

static fpswa_interface_t* g_fpswa_interface = nullptr;

static bool fpswa_map_runtime_regions(void) {
    size_t count = g_init_boot_info->ia64_runtime_region_count;
    bootinfo_runtime_region_t* regions = g_init_boot_info->ia64_runtime_regions;

    if(regions == nullptr || count == 0) {
        return false;
    }

    for(size_t i = 0; i < count; i++) {
        vma_protection_t prot = (regions[i].flags & BOOTINFO_SEGMENT_FLAG_EXECUTE) ? VMA_PROT_RWX : VMA_PROT_RW;

        void* mapping = vmk_map_direct((void*) (uintptr_t) regions[i].vaddr, regions[i].size, prot, VMA_CACHE_NORMAL, regions[i].paddr, VMA_FLAG_NO_PAGEDB | VMA_FLAG_FIXED);
        if(mapping == nullptr || (uintptr_t) mapping != regions[i].vaddr) {
            LOG_FAIL("FPSWA: failed to map runtime region %zu (paddr 0x%lx -> vaddr 0x%lx)\n", i, (unsigned long) regions[i].paddr, (unsigned long) regions[i].vaddr);
            return false;
        }
    }

    return true;
}

void arch_fpswa_init(uintptr_t fpswa_va) {
    if(fpswa_va == 0) {
        LOG_INFO("FPSWA: not provided by firmware\n");
        return;
    }

    if(!fpswa_map_runtime_regions()) {
        LOG_FAIL("FPSWA: runtime regions unavailable\n");
        return;
    }

    fpswa_interface_t* interface = (fpswa_interface_t*) fpswa_va;

    if(interface->fpswa == nullptr) {
        LOG_FAIL("FPSWA: interface at 0x%lx has no entry point\n", fpswa_va);
        return;
    }

    g_fpswa_interface = interface;

    LOG_INFO("FPSWA: initialized (revision %u) at va=0x%lx\n", interface->revision, fpswa_va);
}

bool arch_fpswa_available(void) {
    return g_fpswa_interface != nullptr && g_fpswa_interface->fpswa != nullptr;
}

bool arch_fpswa_handle_exception(arch_fpswa_request_t* request) {
    if(!arch_fpswa_available()) {
        LOG_FAIL("FPSWA: interface not available\n");
        return false;
    }

    fpswa_state_t fp_state = {
        .bitmask_low64 = FPSWA_STATE_MASK_FRAME_SAVED,
        .low_volatile = (void*) request->fp_scratch,
    };

    fpswa_ret_t ret = g_fpswa_interface->fpswa(request->trap_type, (void*) request->bundle, &request->ipsr, &request->fpsr, &request->isr, &request->preds, &request->ifs, &fp_state);
    if(ret.status != 0) {
        LOG_FAIL("FPSWA: emulation failed (status=0x%lx, err1=0x%lx, err2=0x%lx, err3=0x%lx)\n", ret.status, ret.err1, ret.err2, ret.err3);
        return false;
    }

    return true;
}
