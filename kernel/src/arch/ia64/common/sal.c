#include <arch/ia64/internal/sal_state.h>
#include <arch/ia64/memory.h>
#include <arch/ia64/sal.h>
#include <common/init.h>
#include <common/log.h>
#include <lib/helpers.h>
#include <lib/types.h>
#include <memory/vma.h>
#include <memory/vmk.h>
#include <stddef.h>

arch_sal_state_t g_ia64_sal_state;

static_assert(offsetof(arch_sal_state_t, entry_va) == ARCH_SAL_STATE_OFF_ENTRY_VA, "SAL state entry_va offset mismatch");
static_assert(offsetof(arch_sal_state_t, gp) == ARCH_SAL_STATE_OFF_GP, "SAL state gp offset mismatch");
static_assert(sizeof(arch_sal_state_t) == ARCH_SAL_STATE_SIZE, "SAL state size mismatch");

bool arch_sal_available(void) {
    return g_ia64_sal_state.entry_va != 0;
}

void arch_sal_init(void) {
    if(g_ia64_sal_state.entry_va != 0)
        return;

    const uintptr_t entry = g_init_boot_info->ia64_sal_entry;
    if(entry == 0) {
        LOG_WARN("sal: no SAL entry point; SAL calls will fault\n");
        return;
    }

    const uintptr_t page = ALIGN_DOWN(entry, ARCH_PAGE_SIZE_4K);
    const uintptr_t page_offset = entry - page;

    void* mapping = vmk_map_direct(VMA_NO_HINT, ARCH_PAGE_SIZE_4K, VMA_PROT_RX, VMA_CACHE_NORMAL, page, VMA_FLAG_NO_PAGEDB);
    if(mapping == nullptr) {
        LOG_WARN("sal: failed to map SAL entry page (phys 0x%lx)\n", (uint64_t) page);
        return;
    }

    g_ia64_sal_state.entry_va = (uintptr_t) mapping + page_offset;
    g_ia64_sal_state.gp = g_init_boot_info->ia64_sal_gp;

    LOG_INFO("sal: entry=0x%lx va=0x%lx gp=0x%lx\n", (uint64_t) entry, (uint64_t) g_ia64_sal_state.entry_va, (uint64_t) g_ia64_sal_state.gp);
}
