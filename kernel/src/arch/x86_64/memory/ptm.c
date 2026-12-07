#include <arch/x86_64/internal/cpuid.h>
#include <arch/x86_64/internal/cr.h>
#include <arch/x86_64/internal/msr.h>
#include <arch/x86_64/interrupts/interrupt.h>
#include <arch/x86_64/memory.h>
#include <arch/x86_64/memory/pte.h>
#include <common/arch.h>
#include <common/assert.h>
#include <common/init.h>
#include <common/interrupts/ipi.h>
#include <common/log.h>
#include <common/sync/spinlock.h>
#include <common/userspace/userspace.h>
#include <lib/helpers.h>
#include <lib/math.h>
#include <lib/string.h>
#include <lib/types.h>
#include <memory/pagedb.h>
#include <memory/pmm.h>
#include <memory/pt_radix.h>
#include <memory/ptm_internal.h>
#include <memory/vmk.h>
#include <protocol/bootinfo.h>

bool g_arch_pte_la57_enabled = false;
static bool g_pat_supported = false;
static bool g_huge_pages_support = false;
extern vma_address_space_t* g_vmk_global_address_space;
/// @brief: We need to keep the page tables below 4 gigabytes for ap init, or else we cannot load them in protected mode, leading to a triple fault
uintptr_t g_ptm_4g_reserved_page = 0;

static bool map_page(arch_pte_entry_t* top_level_page_table, uintptr_t vaddr, uintptr_t paddr, page_size_t page_size, vma_protection_t prot, vma_cache_t cache, vma_privilege_t privilege, bool global, bool no_pagedb) {
    uint32_t target_level = pte_page_size_to_level(page_size);

    pt_radix_walk_path_t path;
    pt_radix_walk_result_t res = pt_radix_walk(top_level_page_table, vaddr, target_level, true, true, prot, privilege, &path);
    if(res != PT_RADIX_WALK_OK)
        return false;

    pt_radix_walk_step_t* leaf = &path.steps[path.step_count - 1];
    arch_pte_entry_t* table = leaf->table;
    uint32_t index = leaf->index;
    uint32_t level = leaf->level;

    arch_pte_entry_t prev = table[index];
    arch_pte_entry_t entry = pte_make_leaf_entry(paddr, prot, cache, privilege, level, global);
    ATOMIC_STORE(&table[index], entry, ATOMIC_SEQ_CST);

    if(!pte_is_present(prev)) {
        ATOMIC_LOAD_ADD(&pagedb_get_page(pt_radix_table_pfn(table))->allocated.page_level_mapping_count, 1, ATOMIC_SEQ_CST);

        if(!no_pagedb) {
            uint64_t num_4k_pages = pte_level_page_size(level) / ARCH_PAGE_SIZE_4K;
            for(uint64_t i = 0; i < num_4k_pages; i++) pagedb_page_map((paddr >> 12) + i);
        }
    }

    return true;
}

static bool internal_ptm_physical(arch_pte_entry_t* top_level_page_table, uintptr_t vaddr, uintptr_t* paddr) {
    pt_radix_walk_path_t path;
    pt_radix_walk_result_t res = pt_radix_walk(top_level_page_table, vaddr, 1, false, false, VMA_PROT_RO, VMA_PRIVILEGE_KERNEL, &path);
    if(res == PT_RADIX_WALK_NOMEM)
        return false;

    pt_radix_walk_step_t* last = &path.steps[path.step_count - 1];
    arch_pte_entry_t entry = last->table[last->index];
    uint32_t level = last->level;

    if(!pte_is_present(entry))
        return false;

    *paddr = pte_get_leaf_phys(entry, level) | (vaddr & (pte_level_page_size(level) - 1u));
    return true;
}

void ptm_flush_tlb(virt_addr_t vaddr, size_t length) {
    if(length >= 64 * ARCH_PAGE_SIZE_4K) {
        ptm_flush_tlb_all();
        return;
    }
    for(; length > 0; length -= ARCH_PAGE_SIZE_4K, vaddr += ARCH_PAGE_SIZE_4K) asm volatile("invlpg (%0)" ::"r"(vaddr) : "memory");
}

void ptm_flush_tlb_all(void) {
    arch_cr_write_cr3(arch_cr_read_cr3());
}

static bool ptm_map_internal(vma_address_space_t* address_space, virt_addr_t vaddr, phys_addr_t paddr, size_t length, vma_protection_t prot, vma_cache_t cache, vma_privilege_t privilege, bool global, bool no_pagedb) {
    assert(vaddr % ARCH_PAGE_SIZE_4K == 0);
    assert(paddr % ARCH_PAGE_SIZE_4K == 0);
    assert(length % ARCH_PAGE_SIZE_4K == 0);

    if(!prot.read)
        LOG_WARN("Mapping with no read permission is not supported, ignoring\n");
    ipl_t ipl = ptm_internal_acquire_lock(&address_space->ptm);

    arch_pte_entry_t* top = (arch_pte_entry_t*) PTM_TO_HHDM(address_space->ptm.top_level_page_table);
    for(size_t i = 0; i < length;) {
        page_size_t cursize = ARCH_PAGE_SIZE_4K;
        if(paddr % ARCH_PAGE_SIZE_2M == 0 && vaddr % ARCH_PAGE_SIZE_2M == 0 && length - i >= ARCH_PAGE_SIZE_2M)
            cursize = ARCH_PAGE_SIZE_2M;
        if(g_huge_pages_support && paddr % ARCH_PAGE_SIZE_1G == 0 && vaddr % ARCH_PAGE_SIZE_1G == 0 && length - i >= ARCH_PAGE_SIZE_1G)
            cursize = ARCH_PAGE_SIZE_1G;

        if(!map_page(top, vaddr + i, paddr + i, cursize, prot, cache, privilege, global, no_pagedb)) {
            ptm_internal_release_lock(&address_space->ptm, ipl);
            return false;
        }
        i += cursize;
    }

    ptm_flush_tlb(vaddr, length);
    ptm_internal_release_lock(&address_space->ptm, ipl);
    return true;
}

bool ptm_map(vma_address_space_t* address_space, virt_addr_t vaddr, phys_addr_t paddr, size_t length, vma_protection_t prot, vma_cache_t cache, vma_privilege_t privilege, bool global, bool no_pagedb) {
    ptm_assert_address_range(privilege, vaddr, length);
    return ptm_map_internal(address_space, vaddr, paddr, length, prot, cache, privilege, global, no_pagedb);
}

bool ptm_map_identity(vma_address_space_t* address_space, phys_addr_t paddr, size_t length, vma_protection_t prot, vma_cache_t cache) {
    assert(address_space != nullptr && !address_space->is_user);
    assert(paddr % ARCH_PAGE_SIZE_4K == 0);
    assert(length % ARCH_PAGE_SIZE_4K == 0);
    assertf(paddr < MEMORY_KERNELSPACE_START && length <= MEMORY_KERNELSPACE_START - paddr, "ptm: identity mapping 0x%016lx is not in the lower half\n", (uint64_t) paddr);
    return ptm_map_internal(address_space, paddr, paddr, length, prot, cache, VMA_PRIVILEGE_KERNEL, true, true);
}

bool ptm_rewrite(vma_address_space_t* address_space, uintptr_t vaddr, size_t length, vma_protection_t prot, vma_cache_t cache, vma_privilege_t privilege, bool global) {
    assert(vaddr % ARCH_PAGE_SIZE_4K == 0);
    assert(length % ARCH_PAGE_SIZE_4K == 0);
    ptm_assert_address_range(privilege, vaddr, length);

    if(!prot.read)
        LOG_FAIL("No-read mapping is not supported on x86_64\n");
    ipl_t ipl = ptm_internal_acquire_lock(&address_space->ptm);

    for(size_t i = 0; i < length;) {
        arch_pte_entry_t* top = (arch_pte_entry_t*) PTM_TO_HHDM(address_space->ptm.top_level_page_table);

        pt_radix_walk_path_t path;
        pt_radix_walk_result_t res = pt_radix_walk(top, vaddr + i, 1, false, false, prot, privilege, &path);
        if(res == PT_RADIX_WALK_NOT_FOUND) {
            i += ARCH_PAGE_SIZE_4K;
            continue;
        }

        pt_radix_walk_step_t* last = &path.steps[path.step_count - 1];
        arch_pte_entry_t* table = last->table;
        uint32_t index = last->index;
        uint32_t level = last->level;
        arch_pte_entry_t entry = table[index];

        // Widen intermediate entries.
        for(uint32_t step = 0; step + 1 < path.step_count; step++) {
            arch_pte_entry_t* itable = path.steps[step].table;
            arch_pte_entry_t ientry = itable[path.steps[step].index];
            itable[path.steps[step].index] = pte_widen_table_entry(ientry, prot, privilege);
        }

        if(pte_is_large(entry, level)) {
            size_t ps = pte_level_page_size(level);
            if((vaddr + i) % ps != 0 || length - i < ps) {
                entry = pt_radix_break_large(table, index, level);
                if(entry == 0) {
                    ptm_internal_release_lock(&address_space->ptm, ipl);
                    return false;
                }
                continue;
            }
        }

        arch_pte_entry_t new_entry = pte_rewrite_leaf_entry(entry, prot, cache, privilege, level, global);
        ATOMIC_STORE(&table[index], new_entry, ATOMIC_SEQ_CST);

        i += pte_level_page_size(level);
    }

    ptm_flush_tlb(vaddr, length);
    ipi_broadcast((ipi_message_t) {
        .type = IPI_TLB_FLUSH,
        .tlb_flush = { .vaddr = vaddr, .length = length },
    });
    ptm_internal_release_lock(&address_space->ptm, ipl);
    return true;
}

void ptm_unmap(vma_address_space_t* address_space, uintptr_t vaddr, size_t length, bool no_pagedb) {
    assert(vaddr % ARCH_PAGE_SIZE_4K == 0);
    assert(length % ARCH_PAGE_SIZE_4K == 0);
    ptm_assert_address_range(address_space->is_user ? VMA_PRIVILEGE_USER : VMA_PRIVILEGE_KERNEL, vaddr, length);

    ipl_t ipl = ptm_internal_acquire_lock(&address_space->ptm);

    for(size_t i = 0; i < length;) {
        arch_pte_entry_t* top = (arch_pte_entry_t*) PTM_TO_HHDM(address_space->ptm.top_level_page_table);
        pt_radix_walk_path_t path;

        pt_radix_walk_result_t res = pt_radix_walk(top, vaddr + i, 1, false, false, VMA_PROT_RW, VMA_PRIVILEGE_KERNEL, &path);
        if(res == PT_RADIX_WALK_NOT_FOUND) {
            i += ARCH_PAGE_SIZE_4K;
            continue;
        }

        pt_radix_walk_step_t* last = &path.steps[path.step_count - 1];
        arch_pte_entry_t* table = last->table;
        uint32_t index = last->index;
        uint32_t level = last->level;
        arch_pte_entry_t entry = table[index];

        if(!pte_is_present(entry)) {
            i += pte_level_page_size(level);
            continue;
        }

        if(pte_is_large(entry, level)) {
            size_t ps = pte_level_page_size(level);
            if((vaddr + i) % ps != 0 || length - i < ps) {
                entry = pt_radix_break_large(table, index, level);
                if(entry == 0)
                    goto skip;
                continue;
            }
        }

        ATOMIC_STORE(&table[index], 0, ATOMIC_SEQ_CST);

        if(!no_pagedb) {
            uint64_t num_4k_pages = pte_level_page_size(level) / ARCH_PAGE_SIZE_4K;
            uintptr_t paddr_unmap = pte_get_leaf_phys(entry, level);
            for(uint64_t k = 0; k < num_4k_pages; k++) pagedb_page_unmap((paddr_unmap >> 12) + k);
        }

        for(int d = (int) path.step_count - 2; d >= 0; d--) {
            pt_radix_walk_step_t* step = &path.steps[d];
            pt_radix_walk_step_t* child = &path.steps[d + 1];
            uint32_t old_count = ATOMIC_LOAD_SUB(&pagedb_get_page(pt_radix_table_pfn(child->table))->allocated.page_level_mapping_count, 1, ATOMIC_SEQ_CST);

            if(old_count != 1)
                break;

            ATOMIC_STORE(&step->table[step->index], 0, ATOMIC_SEQ_CST);
            pmm_free_page((uintptr_t) PTM_FROM_HHDM(child->table));
        }

        i += pte_level_page_size(level);
        continue;

    skip:
        i += pte_level_page_size(level);
    }

    ptm_flush_tlb(vaddr, length);
    ipi_broadcast((ipi_message_t) {
        .type = IPI_TLB_FLUSH,
        .tlb_flush = { .vaddr = vaddr, .length = length },
    });
    ptm_internal_release_lock(&address_space->ptm, ipl);
}

bool ptm_physical(vma_address_space_t* address_space, uintptr_t vaddr, uintptr_t* paddr) {
    assert(address_space != nullptr);
    ptm_assert_address_range(address_space->is_user ? VMA_PRIVILEGE_USER : VMA_PRIVILEGE_KERNEL, vaddr, 1);

    ipl_t ipl = ptm_internal_acquire_lock(&address_space->ptm);

    arch_pte_entry_t* top = (arch_pte_entry_t*) PTM_TO_HHDM(address_space->ptm.top_level_page_table);
    bool result = internal_ptm_physical(top, vaddr, paddr);

    ptm_internal_release_lock(&address_space->ptm, ipl);
    return result;
}

bool ptm_is_writable(vma_address_space_t* address_space, uintptr_t vaddr) {
    assert(address_space != nullptr);
    ptm_assert_address_range(address_space->is_user ? VMA_PRIVILEGE_USER : VMA_PRIVILEGE_KERNEL, vaddr, 1);

    ipl_t ipl = ptm_internal_acquire_lock(&address_space->ptm);

    arch_pte_entry_t* top = (arch_pte_entry_t*) PTM_TO_HHDM(address_space->ptm.top_level_page_table);
    pt_radix_walk_path_t path;
    pt_radix_walk_result_t res = pt_radix_walk(top, vaddr, 1, false, false, VMA_PROT_RW, VMA_PRIVILEGE_KERNEL, &path);

    bool writable = false;
    if(res != PT_RADIX_WALK_NOMEM) {
        pt_radix_walk_step_t* last = &path.steps[path.step_count - 1];
        arch_pte_entry_t entry = last->table[last->index];
        writable = pte_is_present(entry) && (entry & ARCH_PTE_RW) != 0u;
    }

    ptm_internal_release_lock(&address_space->ptm, ipl);
    return writable;
}

void ptm_load_address_space(vma_address_space_t* address_space) {
    assert(address_space != nullptr && "ptm: cannot load a null address space");
    assert(address_space->ptm.top_level_page_table != 0);
    arch_cr_write_cr3(address_space->ptm.top_level_page_table);
}

static void map_kernel() {
    // @note: Slightly cursed, we pass no_pagedb=true to all of these to bypass the pagedb
    for(size_t i = 0; i < g_init_boot_info->kernel_segment_count; i++) {
        bootinfo_segment_t* seg = &g_init_boot_info->kernel_segments[i];

        vma_protection_t prot = {
            .read = (seg->flags & BOOTINFO_SEGMENT_FLAG_READ) != 0,
            .write = (seg->flags & BOOTINFO_SEGMENT_FLAG_WRITE) != 0,
            .execute = (seg->flags & BOOTINFO_SEGMENT_FLAG_EXECUTE) != 0,
        };

        const phys_addr_t aligned_paddr = ALIGN_DOWN(seg->paddr, ARCH_PAGE_SIZE_4K);
        const virt_addr_t aligned_vaddr = ALIGN_DOWN(seg->vaddr, ARCH_PAGE_SIZE_4K);
        const size_t align_diff = seg->paddr - aligned_paddr;
        const size_t aligned_length = ALIGN_UP(seg->size + align_diff, ARCH_PAGE_SIZE_4K);

        ptm_map(g_vmk_global_address_space, aligned_vaddr, aligned_paddr, aligned_length, prot, VMA_CACHE_NORMAL, VMA_PRIVILEGE_KERNEL, true, true);
    }

    for(size_t i = 0; i < g_init_boot_info->mm_entry_count; i++) {
        bootinfo_mm_entry_t* entry = &g_init_boot_info->mm_entries[i];
        if(entry->type == BOOTINFO_MM_TYPE_RESERVED || entry->type == BOOTINFO_MM_TYPE_BAD)
            continue;

        const phys_addr_t aligned_paddr = ALIGN_DOWN(entry->phys_base, ARCH_PAGE_SIZE_4K);
        const virt_addr_t aligned_vaddr = (virt_addr_t) PTM_TO_HHDM(aligned_paddr);
        const size_t align_diff = entry->phys_base - aligned_paddr;
        const size_t aligned_length = ALIGN_UP(entry->length + align_diff, ARCH_PAGE_SIZE_4K);

        ptm_map(g_vmk_global_address_space, aligned_vaddr, aligned_paddr, aligned_length, VMA_PROT_RW, VMA_CACHE_NORMAL, VMA_PRIVILEGE_KERNEL, true, true);
    }

    arch_pte_entry_t* boot_top = (arch_pte_entry_t*) PTM_TO_HHDM(arch_cr_read_cr3() & ARCH_PTE_ADDR_MASK);

    for(uintptr_t offset = 0; offset < g_init_boot_info->pfndb_bitmap_size; offset += ARCH_PAGE_SIZE_4K) {
        uintptr_t va = g_init_boot_info->pfndb_bitmap_start + offset;
        uintptr_t pa;
        bool mapped = internal_ptm_physical(boot_top, va, &pa);
        assert(mapped);
        ptm_map(g_vmk_global_address_space, va, pa, ARCH_PAGE_SIZE_4K, VMA_PROT_RO, VMA_CACHE_NORMAL, VMA_PRIVILEGE_KERNEL, true, true);
    }

    for(uintptr_t va = g_init_boot_info->pfndb_start; va < g_init_boot_info->pfndb_start + g_init_boot_info->pfndb_size; va += ARCH_PAGE_SIZE_4K) {
        uintptr_t pa;
        if(internal_ptm_physical(boot_top, va, &pa))
            ptm_map(g_vmk_global_address_space, va, pa, ARCH_PAGE_SIZE_4K, VMA_PROT_RW, VMA_CACHE_NORMAL, VMA_PRIVILEGE_KERNEL, true, true);
    }
}

static void page_fault_handler(arch_interrupt_frame_t* frame, void* ctx) {
    (void) ctx;
    if(!frame->is_user) {
        arch_panic_int(frame);
    }
    vma_fault_reason_t reason = VMA_FAULT_UKKNOWN;
    if((frame->error & (1 << 0)) == 0) {
        reason = VMA_FAULT_NOT_PRESENT;
    } else if((frame->error & (1 << 1)) != 0) {
        reason = VMA_FAULT_WRITE_TO_RO;
    }
    LOG_UTRC("addr=0x%016lx, type=%s\n", frame->interrupt_data, vma_fault_reason_to_string(reason));
    if(!vma_handle_page_fault(frame->interrupt_data, reason)) {
        // @todo: SIGSEGV
        user_assert(false && "SIGSEGV unimplemented");
        return;
    }
}


#define PAT_UNCACHEABLE 0ULL
#define PAT_WRITE_COMBINING 1ULL
#define PAT_WRITE_THROUGH 4ULL
#define PAT_WRITE_PROTECT 5ULL
#define PAT_WRITE_BACK 6ULL
#define PAT_UNCACHED 7ULL

static void setup_pat(void) {
    uint8_t pat0 = PAT_WRITE_BACK;
    uint8_t pat1 = PAT_WRITE_THROUGH;
    uint8_t pat2 = PAT_UNCACHED;
    uint8_t pat3 = PAT_UNCACHEABLE;
    uint8_t pat4 = PAT_WRITE_COMBINING;
    uint8_t pat5 = PAT_UNCACHEABLE; // UNUSED
    uint8_t pat6 = PAT_UNCACHEABLE; // UNUSED
    uint8_t pat7 = PAT_UNCACHEABLE; // UNUSED
    uint64_t pat = pat0 | ((uint64_t) pat1 << 8) | ((uint64_t) pat2 << 16) | ((uint64_t) pat3 << 24) | ((uint64_t) pat4 << 32) | ((uint64_t) pat5 << 40) | ((uint64_t) pat6 << 48) | ((uint64_t) pat7 << 56);
    arch_msr_write(ARCH_MSR_PAT, pat);
}

void ptm_init_kernel(uint32_t core_id) {
    if(arch_cpuid_is_feature_supported(ARCH_CPUID_FEATURE_PAT)) {
        setup_pat();
    }

    if(!INIT_CORE_IS_BSP(core_id)) {
        ptm_load_address_space(g_vmk_global_address_space);
        return;
    }

    memory_zero((void*) PTM_TO_HHDM(g_ptm_4g_reserved_page), PAGE_SIZE_DEFAULT);

    g_vmk_global_address_space->ptm.top_level_page_table = g_ptm_4g_reserved_page;
    ptm_internal_init_kernel_lock(&g_vmk_global_address_space->ptm);

    g_pat_supported = arch_cpuid_is_feature_supported(ARCH_CPUID_FEATURE_PAT);
    g_huge_pages_support = arch_cpuid_is_feature_supported(ARCH_CPUID_FEATURE_PDPE1GB_PAGES);
    g_arch_pte_la57_enabled = (arch_cr_read_cr4() & (1u << 12)) != 0; /* CR4.LA57 */

    arch_pte_entry_t* pml4 = (arch_pte_entry_t*) PTM_TO_HHDM(g_vmk_global_address_space->ptm.top_level_page_table);
    for(int i = 256; i < 512; i++) {
        pml4[i] = ARCH_PTE_PRESENT | ARCH_PTE_RW | (pmm_alloc_page(PMM_FLAG_ZERO | PMM_FLAG_PANIC) & ARCH_PTE_ADDR_MASK);
    }

    map_kernel();

    ptm_load_address_space(g_vmk_global_address_space);
    LOG_OKAY("switched to kernel page tables :33\n");
    vmk_init();

    for(size_t i = 0; i < g_init_boot_info->framebuffer_count; i++) {
        bootinfo_framebuffer_t framebuffer = g_init_boot_info->framebuffers[i];
        const phys_addr_t paddr = framebuffer.paddr;
        const phys_addr_t aligned_paddr = ALIGN_DOWN(paddr, ARCH_PAGE_SIZE_4K);
        const phys_addr_t align_diff = paddr - aligned_paddr;
        const size_t aligned_length = ALIGN_UP(framebuffer.size + align_diff, ARCH_PAGE_SIZE_4K);

        const void* new_vaddr = vmk_map_direct(VMA_NO_HINT, aligned_length, VMA_PROT_RW, VMA_CACHE_WRITE_COMBINE, aligned_paddr, VMA_FLAG_NO_PAGEDB);
        LOG_INFO("mapping framebuffer %zu, 0x%lx, 0x%lx, 0x%lx, 0x%lx, 0x%lx\n", i, paddr, aligned_paddr, align_diff, aligned_length, (uintptr_t) new_vaddr);
        g_init_boot_info->framebuffers[i].vaddr = (void*) ((uintptr_t) new_vaddr + align_diff);
    }

    interrupt_set_hardirq_handler(0x0E, page_fault_handler, nullptr);
}

bool ptm_init_user(vma_address_space_t* address_space) {
    assert(address_space != nullptr);

    address_space->ptm.top_level_page_table = pmm_alloc_page(PMM_FLAG_ZERO);
    if(address_space->ptm.top_level_page_table == 0)
        return false;

    address_space->is_user = true;
    ptm_internal_user_lock(&address_space->ptm);
    address_space->regions_tree = vma_create_regions();
    address_space->start = MEMORY_USERSPACE_START;
    address_space->end = MEMORY_USERSPACE_END;

    arch_pte_entry_t* user_pml4 = (arch_pte_entry_t*) PTM_TO_HHDM(address_space->ptm.top_level_page_table);
    arch_pte_entry_t* kernel_pml4 = (arch_pte_entry_t*) PTM_TO_HHDM(g_vmk_global_address_space->ptm.top_level_page_table);
    for(int i = 256; i < 512; i++) user_pml4[i] = kernel_pml4[i];

    return true;
}

static bool ptm_make_cow_page_table(arch_pte_entry_t* new_page_table_base, arch_pte_entry_t* old_page_table_base, uint32_t level) {
    int entry_count = level == pte_top_level() ? 256 : 512;
    uint32_t present_count = 0;
    for(int i = 0; i < entry_count; i++) {
        if(!pte_is_present(old_page_table_base[i])) {
            continue;
        }
        present_count++;

        if(pte_is_leaf(old_page_table_base[i], level)) {
            uint64_t num_4k = pte_level_page_size(level) / ARCH_PAGE_SIZE_4K;
            uint64_t pfn_base = pte_get_leaf_phys(old_page_table_base[i], level) / ARCH_PAGE_SIZE_4K;

            new_page_table_base[i] = old_page_table_base[i];
            new_page_table_base[i] &= ~ARCH_PTE_RW;
            old_page_table_base[i] &= ~ARCH_PTE_RW;

            for(uint64_t j = 0; j < num_4k; j++) {
                pagedb_page_map(pfn_base + j);
            }
            continue;
        }

        uintptr_t new_pt_level = pmm_alloc_page(PMM_FLAG_ZERO);
        if(new_pt_level == 0)
            return false;
        new_page_table_base[i] = pte_clone_table(new_pt_level, old_page_table_base[i]);
        bool success = ptm_make_cow_page_table((arch_pte_entry_t*) PTM_TO_HHDM(new_pt_level), (arch_pte_entry_t*) PTM_TO_HHDM(pte_get_table_phys(old_page_table_base[i])), level - 1);
        if(!success) {
            return false;
        }
    }

    ATOMIC_STORE(&pagedb_get_page(pt_radix_table_pfn(new_page_table_base))->allocated.page_level_mapping_count, present_count, ATOMIC_RELAXED);
    return true;
}

bool ptm_cow_fault(vma_address_space_t* address_space, uintptr_t vaddr, vma_protection_t prot, vma_cache_t cache, bool global) {
    virt_addr_t page_addr = ALIGN_DOWN(vaddr, ARCH_PAGE_SIZE_4K);

    uintptr_t phys;
    if(!ptm_physical(address_space, page_addr, &phys))
        return false;

    uint64_t pfn = phys >> 12;
    pagedb_page_t* page = pagedb_get_page(pfn);
    if(page == nullptr)
        return false;

    uint32_t map_count = ATOMIC_LOAD(&page->allocated.map_count, ATOMIC_RELAXED);
    vma_privilege_t priv = global ? VMA_PRIVILEGE_KERNEL : VMA_PRIVILEGE_USER;

    LOG_UTRC("cow fault vaddr=0x%lx, map_count=%u\n", vaddr, map_count);
    if(map_count == 1) {
        return ptm_rewrite(address_space, page_addr, ARCH_PAGE_SIZE_4K, prot, cache, priv, global);
    }

    uintptr_t new_phys = pmm_alloc_page(PMM_FLAG_NONE);
    if(new_phys == 0)
        return false;

    memory_copy((void*) PTM_TO_HHDM(new_phys), (void*) PTM_TO_HHDM(phys), ARCH_PAGE_SIZE_4K);

    ptm_unmap(address_space, page_addr, ARCH_PAGE_SIZE_4K, false);

    if(!ptm_map(address_space, page_addr, new_phys, ARCH_PAGE_SIZE_4K, prot, cache, priv, global, false)) {
        pmm_free_page(new_phys);
        return false;
    }

    return true;
}

bool ptm_fork_user(vma_address_space_t* new_as, vma_address_space_t* parent_as) {
    assert(new_as != nullptr && parent_as != nullptr);
    assert(parent_as->is_user);

    new_as->ptm.top_level_page_table = pmm_alloc_page(PMM_FLAG_ZERO);
    if(new_as->ptm.top_level_page_table == 0)
        return false;

    new_as->is_user = true;
    ptm_internal_user_lock(&new_as->ptm);

    ipl_t parent_ipl = ptm_internal_acquire_lock(&parent_as->ptm);
    bool success = ptm_make_cow_page_table((arch_pte_entry_t*) PTM_TO_HHDM(new_as->ptm.top_level_page_table), (arch_pte_entry_t*) PTM_TO_HHDM(parent_as->ptm.top_level_page_table), pte_top_level());
    if(!success) {
        arch_panic("ptm: failed to fork page tables\n");
    }
    ptm_internal_release_lock(&parent_as->ptm, parent_ipl);

    arch_pte_entry_t* user_pml4 = (arch_pte_entry_t*) PTM_TO_HHDM(new_as->ptm.top_level_page_table);
    arch_pte_entry_t* kernel_pml4 = (arch_pte_entry_t*) PTM_TO_HHDM(g_vmk_global_address_space->ptm.top_level_page_table);
    for(int i = 256; i < 512; i++) user_pml4[i] = kernel_pml4[i];

    // @note: Ugh this sucks
    ptm_flush_tlb_all();
    ipi_broadcast((ipi_message_t) {
        .type = IPI_TLB_FLUSH_ALL,
    });

    return true;
}
