#include <arch/ia64/cpu_local.h>
#include <arch/ia64/machine.h>
#include <arch/ia64/memory/pte.h>
#include <arch/ia64/memory/tr.h>
#include <arch/ia64/pal.h>
#include <common/assert.h>
#include <common/log.h>
#include <lib/helpers.h>
#include <lib/types.h>

#define PAL_VM_SUMMARY 8
#define PAL_VM_SUMMARY_MAX_DTR_SHIFT 32

extern void ia64_tr_insert_raw(uint64_t slot, uint64_t entry, uint64_t vaddr, uint64_t itir);

static uint32_t g_tr_count;

static inline uint64_t tr_itir(size_t size) {
    return (uint64_t) COUNT_TRAILING_ZEROS(size) << IA64_ITIR_PS_SHIFT;
}

void arch_tr_detect(void) {
    arch_pal_retval_t vm = arch_pal_call_static(PAL_VM_SUMMARY, 0, 0, 0);
    if(vm.status != 0) {
        arch_panic("tr: PAL_VM_SUMMARY failed (%ld)\n", (long) vm.status);
    }

    g_tr_count = (uint32_t) ((vm.v0 >> PAL_VM_SUMMARY_MAX_DTR_SHIFT) & 0xff) + 1;
    assert(g_tr_count <= 64);

    LOG_KTRC("tr: %u data TR slots\n", g_tr_count);
}

void arch_tr_init(void) {
    assert(g_tr_count != 0);
    CPU_LOCAL_WRITE(tr.used, (uint64_t) 0);
}

int arch_tr_alloc(void) {
    const uint64_t used = CPU_LOCAL_READ(tr.used);
    for(uint32_t i = 0; i < g_tr_count; i++) {
        if((used & ((uint64_t) 1 << i)) == 0) {
            CPU_LOCAL_WRITE(tr.used, (uint64_t) (used | ((uint64_t) 1 << i)));
            return (int) i;
        }
    }
    return -1;
}

void arch_tr_set(int slot, uintptr_t vaddr, phys_addr_t paddr, size_t size) {
    assert(slot >= 0 && (uint32_t) slot < g_tr_count);
    assert(IS_POWER_OF_TWO(size) && size >= PAGE_SIZE_DEFAULT);
    assert((vaddr & (size - 1)) == 0);
    assert((paddr & (size - 1)) == 0);

    const uint64_t entry = ARCH_PTE_PRESENT | ARCH_PTE_ACCESSED | ARCH_PTE_DIRTY | ARCH_PTE_AR_RW | (paddr & ARCH_PTE_ADDR_MASK);
    ia64_tr_insert_raw((uint64_t) slot, entry, vaddr, tr_itir(size));
}
