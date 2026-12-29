#include <arch/ia64/cpu_local.h>
#include <arch/ia64/hardware/itc.h>
#include <arch/ia64/hardware/pib.h>
#include <arch/ia64/internal/asm_offsets.h>
#include <arch/ia64/machine.h>
#include <arch/ia64/memory.h>
#include <arch/ia64/memory/tr.h>
#include <arch/ia64/pal.h>
#include <common/arch.h>
#include <common/assert.h>
#include <common/cpu_local.h>
#include <common/init.h>
#include <common/interrupts/ipi.h>
#include <common/log.h>
#include <common/sched/sched.h>
#include <lib/helpers.h>
#include <lib/stack.h>
#include <lib/string.h>
#include <memory/pagedb.h>
#include <memory/pmm.h>
#include <memory/pt_radix.h>
#include <memory/ptm_internal.h>
#include <memory/vma.h>
#include <memory/vmk.h>
#include <protocol/bootinfo.h>

extern vma_address_space_t* g_vmk_global_address_space;

extern void ia64_switch_page_tables(uint64_t new_root_pa, uint64_t base, uint64_t count0, uint64_t count1, uint64_t stride0, uint64_t stride1);

extern uint64_t g_ia64_soft_tlb_refill_code;
extern uint64_t g_ia64_interrupt_entry_code;
extern uint64_t g_ia64_interrupt_entry_size;
extern uint64_t g_ia64_switch_page_tables_code;
extern uint64_t g_ia64_switch_page_tables_size;

static uint64_t g_ptce_base;
static uint32_t g_ptce_count[2];
static uint32_t g_ptce_stride[2];
static bool g_ptce_valid;

static inline void ia64_ptce(uint64_t addr) {
    __asm__ volatile("ptc.e %0;;" ::"r"(addr) : "memory");
}

static void ia64_ptce_init(void) {
    if(g_arch_pal_entry == 0) {
        return;
    }

    arch_pal_retval_t ret = arch_pal_call_static(ARCH_PAL_PTCE_INFO, 0, 0, 0);
    if(ret.status != 0) {
        LOG_WARN("pal: ARCH_PAL_PTCE_INFO failed (status=%ld)\n", (long) ret.status);
        return;
    }

    g_ptce_base = ret.v0;
    g_ptce_count[0] = (uint32_t) (ret.v1 >> 32);
    g_ptce_count[1] = (uint32_t) ret.v1;
    g_ptce_stride[0] = (uint32_t) (ret.v2 >> 32);
    g_ptce_stride[1] = (uint32_t) ret.v2;
    g_ptce_valid = true;
}

static void ia64_switch_address_space(uint64_t new_root_pa) {
    assert(g_ptce_valid);
    ia64_switch_page_tables(new_root_pa, g_ptce_base, g_ptce_count[0], g_ptce_count[1], g_ptce_stride[0], g_ptce_stride[1]);
}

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
            for(uint64_t i = 0; i < num_4k_pages; i++) pagedb_page_map((paddr >> IA64_PAGE_SHIFT_4K) + i);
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

static const uint8_t g_ia64_purge_shifts[] = { 32, 28, 26, 24, 22, 20, 18, 16, 14, 13, 12 };

static inline void ia64_ptcl(uintptr_t va, uint32_t shift) {
    uint64_t size = (uint64_t) shift << IA64_ITIR_PS_SHIFT;
    __asm__ volatile("ptc.l %0, %1;;" ::"r"((uint64_t) va), "r"(size) : "memory");
}

void ptm_flush_tlb(virt_addr_t vaddr, size_t length) {
    if(length == 0)
        return;

    uintptr_t end = vaddr + length;

    for(uintptr_t va = vaddr; va < end;) {
        uintptr_t remaining = end - va;
        uint32_t shift = IA64_PAGE_SHIFT_4K;
        for(size_t i = 0; i < (sizeof(g_ia64_purge_shifts) / sizeof(g_ia64_purge_shifts[0])); i++) {
            uintptr_t block = (uintptr_t) 1 << g_ia64_purge_shifts[i];
            if((va & (block - 1)) == 0 && remaining >= block) {
                shift = g_ia64_purge_shifts[i];
                break;
            }
        }
        ia64_ptcl(va, shift);
        va += (uintptr_t) 1 << shift;
    }

    ia64_srlz_i();
    ia64_srlz_d();
}

void ptm_flush_tlb_all(void) {
    assert(g_ptce_valid);

    uint64_t addr = g_ptce_base;
    for(uint32_t i = 0; i < g_ptce_count[0]; i++) {
        for(uint32_t j = 0; j < g_ptce_count[1]; j++) {
            ia64_ptce(addr);
            addr += g_ptce_stride[1];
        }
        addr += g_ptce_stride[0];
    }

    ia64_srlz_d();
    ia64_srlz_i();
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
        if(paddr % ARCH_PAGE_SIZE_1G == 0 && vaddr % ARCH_PAGE_SIZE_1G == 0 && length - i >= ARCH_PAGE_SIZE_1G)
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

        if(!pte_is_present(entry)) {
            i += ARCH_PAGE_SIZE_4K;
            continue;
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
    stack_t deferred_table_free = { .head = nullptr };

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
            for(uint64_t k = 0; k < num_4k_pages; k++) pagedb_page_unmap((paddr_unmap >> IA64_PAGE_SHIFT_4K) + k);
        }

        for(int d = (int) path.step_count - 2; d >= 0; d--) {
            pt_radix_walk_step_t* step = &path.steps[d];
            pt_radix_walk_step_t* child = &path.steps[d + 1];
            uint32_t old_count = ATOMIC_LOAD_SUB(&pagedb_get_page(pt_radix_table_pfn(child->table))->allocated.page_level_mapping_count, 1, ATOMIC_SEQ_CST);

            if(old_count != 1)
                break;

            ATOMIC_STORE(&step->table[step->index], 0, ATOMIC_SEQ_CST);
            stack_push(&deferred_table_free, (stack_node_t*) child->table);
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

    stack_node_t* deferred_node;
    while((deferred_node = stack_pop(&deferred_table_free)) != nullptr) {
        pmm_free_page((uintptr_t) PTM_FROM_HHDM(deferred_node));
    }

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

void ptm_load_address_space(vma_address_space_t* address_space) {
    assert(address_space != nullptr && "ptm: cannot load a null address space");
    assert(address_space->ptm.top_level_page_table != 0);

    /// Switch page tables in assembly, doing so from C could let the compiler touch memory while the cache is inconsistent
    ia64_switch_address_space(address_space->ptm.top_level_page_table);
}

static phys_addr_t boot_phys(uintptr_t va) {
    uintptr_t pa;
    __asm__ volatile("tpa %0 = %1" : "=r"(pa) : "r"(va));
    return pa & ~((phys_addr_t) ARCH_PAGE_SIZE_4K - 1u);
}

static void map_boot_range(uintptr_t va, size_t size, vma_protection_t prot) {
    for(size_t offset = 0; offset < size; offset += ARCH_PAGE_SIZE_4K) {
        ptm_map(g_vmk_global_address_space, va + offset, boot_phys(va + offset), ARCH_PAGE_SIZE_4K, prot, VMA_CACHE_NORMAL, VMA_PRIVILEGE_KERNEL, true, true);
    }
}

static void map_kernel(void) {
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

    if(g_init_boot_info->ia64_io_port_base != 0) {
        const phys_addr_t io_base = ALIGN_DOWN(g_init_boot_info->ia64_io_port_base, ARCH_PAGE_SIZE_4K);
        size_t io_size = 64 * 1024 * 1024;
        for(size_t i = 0; i < g_init_boot_info->mm_entry_count; i++) {
            bootinfo_mm_entry_t* entry = &g_init_boot_info->mm_entries[i];
            if(entry->phys_base <= io_base && io_base < entry->phys_base + entry->length) {
                io_size = ALIGN_UP(entry->phys_base + entry->length - io_base, ARCH_PAGE_SIZE_4K);
                break;
            }
        }
        ptm_map(g_vmk_global_address_space, (virt_addr_t) PTM_TO_HHDM(io_base), io_base, io_size, VMA_PROT_RW, VMA_CACHE_DISABLE, VMA_PRIVILEGE_KERNEL, true, true);
    }

    if(g_init_boot_info->ia64_pib_base != 0) {
        const phys_addr_t pib_base = ALIGN_DOWN(g_init_boot_info->ia64_pib_base, ARCH_PAGE_SIZE_4K);
        ptm_map(g_vmk_global_address_space, (virt_addr_t) PTM_TO_HHDM(pib_base), pib_base, ARCH_PIB_IPI_REGION_SIZE, VMA_PROT_RW, VMA_CACHE_DISABLE, VMA_PRIVILEGE_KERNEL, true, true);
        g_arch_pib_base = (uintptr_t) PTM_TO_HHDM(pib_base);
        LOG_KTRC("ptm: PIB mapped at 0x%lx (phys 0x%lx)\n", (uint64_t) g_arch_pib_base, (uint64_t) pib_base);
    }

    map_boot_range(g_init_boot_info->pfndb_bitmap_start, g_init_boot_info->pfndb_bitmap_size, VMA_PROT_RO);

    const uint8_t* pfndb_bitmap = (const uint8_t*) g_init_boot_info->pfndb_bitmap_start;
    size_t pfndb_pages = g_init_boot_info->pfndb_size / ARCH_PAGE_SIZE_4K;
    for(size_t page_index = 0; page_index < pfndb_pages; page_index++) {
        if((pfndb_bitmap[page_index / 8] & (uint8_t) (1u << (page_index % 8))) == 0)
            continue;
        uintptr_t va = g_init_boot_info->pfndb_start + page_index * ARCH_PAGE_SIZE_4K;
        ptm_map(g_vmk_global_address_space, va, boot_phys(va), ARCH_PAGE_SIZE_4K, VMA_PROT_RW, VMA_CACHE_NORMAL, VMA_PRIVILEGE_KERNEL, true, true);
    }
}

static bool ptm_make_cow_page_table(arch_pte_entry_t* new_page_table_base, arch_pte_entry_t* old_page_table_base, uint32_t level) {
    // Top level is indexed by VRN, regions 0-6 are private, region 7 (kernel) is shared and copied by the caller
    int entry_count = level == pte_top_level() ? (int) ARCH_MEM_KERNEL_REGION : 512;
    uint32_t present_count = 0;
    for(int i = 0; i < entry_count; i++) {
        if(!pte_is_present(old_page_table_base[i])) {
            continue;
        }
        present_count++;

        if(pte_is_leaf(old_page_table_base[i], level)) {
            uint64_t num_4k = pte_level_page_size(level) / ARCH_PAGE_SIZE_4K;
            uint64_t pfn_base = pte_get_leaf_phys(old_page_table_base[i], level) / ARCH_PAGE_SIZE_4K;

            new_page_table_base[i] = old_page_table_base[i] & ~ARCH_PTE_AR_WRITE;
            old_page_table_base[i] &= ~ARCH_PTE_AR_WRITE;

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

    uint64_t pfn = phys >> IA64_PAGE_SHIFT_4K;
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

    arch_pte_entry_t* user_root = (arch_pte_entry_t*) PTM_TO_HHDM(new_as->ptm.top_level_page_table);
    arch_pte_entry_t* kernel_root = (arch_pte_entry_t*) PTM_TO_HHDM(g_vmk_global_address_space->ptm.top_level_page_table);
    user_root[ARCH_MEM_KERNEL_REGION] = kernel_root[ARCH_MEM_KERNEL_REGION];

    ptm_flush_tlb_all();
    ipi_broadcast((ipi_message_t) {
        .type = IPI_TLB_FLUSH_ALL,
    });

    return true;
}

extern void ia64_enter_kernel_tables(uintptr_t ivt_va, uint64_t ivt_tc);

extern uint8_t g_ia64_ivt[];

void ptm_internal_ia64_ivt_translation_entry(vma_address_space_t* address_space, uintptr_t* out_ivt_va, uint64_t* out_ivt_tc) {
    arch_pte_entry_t* root = (arch_pte_entry_t*) PTM_TO_HHDM(address_space->ptm.top_level_page_table);
    uintptr_t ivt_va = (uintptr_t) g_ia64_ivt;
    uintptr_t handler_va = (uintptr_t) g_ia64_soft_tlb_refill_code;
    uintptr_t entry_va = (uintptr_t) g_ia64_interrupt_entry_code;
    uintptr_t entry_size = (uintptr_t) g_ia64_interrupt_entry_size;
    uintptr_t switch_va = (uintptr_t) g_ia64_switch_page_tables_code;
    uintptr_t switch_size = (uintptr_t) g_ia64_switch_page_tables_size;
    assertf(switch_size != 0 && switch_size <= 4 * ARCH_PAGE_SIZE_4K, "ptm: bad switch trampoline size 0x%lx\n", (uint64_t) switch_size);

    const uintptr_t window_size = IA64_PAGE_SIZE_64K;
    assertf(
        entry_va >= ivt_va && entry_va + entry_size <= ivt_va + window_size && handler_va >= ivt_va && handler_va < ivt_va + window_size && switch_va >= ivt_va && switch_va + switch_size <= ivt_va + window_size,
        "ptm: PSR.ic=0 code does not fit the IVT's 64 KiB window\n"
    );

    uintptr_t ivt_pa = 0;
    if(!internal_ptm_physical(root, ivt_va, &ivt_pa))
        arch_panic("ptm: IVT not mapped in kernel tables\n");
    assertf((ivt_va & (window_size - 1)) == 0 && (ivt_pa & (window_size - 1)) == 0, "ptm: IVT window is not 64 KiB aligned (va=0x%lx pa=0x%lx)\n", ivt_va, ivt_pa);

    *out_ivt_va = ivt_va;
    *out_ivt_tc = (ivt_pa & ARCH_PTE_ADDR_MASK) | ARCH_PTE_PRESENT | ARCH_PTE_ACCESSED | ARCH_PTE_DIRTY | ARCH_PTE_AR_RX;
}

static void ia64_init_soft_tlb(vma_address_space_t* address_space) {
    CPU_LOCAL_WRITE(current_page_table_root, (uint64_t) address_space->ptm.top_level_page_table);

    uintptr_t ivt_va;
    uint64_t ivt_tc;
    ptm_internal_ia64_ivt_translation_entry(address_space, &ivt_va, &ivt_tc);
    ia64_enter_kernel_tables(ivt_va, ivt_tc);
    ptm_flush_tlb_all();
}

void ptm_init_kernel(uint32_t core_id) {
    if(!INIT_CORE_IS_BSP(core_id)) {
        ia64_init_soft_tlb(g_vmk_global_address_space);
        return;
    }

    arch_pal_init();
    ia64_ptce_init();
    arch_itc_frequency_init();
    arch_tr_detect();

    g_vmk_global_address_space->ptm.top_level_page_table = pmm_alloc_page(PMM_FLAG_ZERO | PMM_FLAG_PANIC);
    ptm_internal_init_kernel_lock(&g_vmk_global_address_space->ptm);

    map_kernel();

    // @ia64-hack: should allocate virtual memory for this instead, but we cannot do that yet,
    if(g_init_boot_info->ia64_io_port_base != 0) {
        extern uintptr_t g_arch_io_port_base;
        g_arch_io_port_base = (uintptr_t) PTM_TO_HHDM(g_init_boot_info->ia64_io_port_base);
    }
    ia64_init_soft_tlb(g_vmk_global_address_space);

    LOG_OKAY("switched to kernel page tables\n");
    vmk_init();

    {
        extern uintptr_t g_arch_io_port_base;
        g_arch_io_port_base = (uintptr_t) vmk_map_direct(VMA_NO_HINT, (64 * 1024 * 1024), VMA_PROT_RW, VMA_CACHE_DISABLE, g_init_boot_info->ia64_io_port_base, VMA_FLAG_NO_PAGEDB);
    }


    for(size_t i = 0; i < g_init_boot_info->framebuffer_count; i++) {
        bootinfo_framebuffer_t framebuffer = g_init_boot_info->framebuffers[i];
        const phys_addr_t paddr = framebuffer.paddr;
        const phys_addr_t aligned_paddr = ALIGN_DOWN(paddr, ARCH_PAGE_SIZE_4K);
        const phys_addr_t align_diff = paddr - aligned_paddr;
        const size_t aligned_length = ALIGN_UP(framebuffer.size + align_diff, ARCH_PAGE_SIZE_4K);

        const void* new_vaddr = vmk_map_direct(VMA_NO_HINT, aligned_length, VMA_PROT_RW, VMA_CACHE_WRITE_COMBINE, aligned_paddr, VMA_FLAG_NO_PAGEDB);
        LOG_INFO("mapping framebuffer %zu, 0x%lx → 0x%lx (len 0x%lx)\n", i, paddr, (uintptr_t) new_vaddr, aligned_length);
        g_init_boot_info->framebuffers[i].vaddr = (void*) ((uintptr_t) new_vaddr + align_diff);
    }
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

    arch_pte_entry_t* user_root = (arch_pte_entry_t*) PTM_TO_HHDM(address_space->ptm.top_level_page_table);
    arch_pte_entry_t* kernel_root = (arch_pte_entry_t*) PTM_TO_HHDM(g_vmk_global_address_space->ptm.top_level_page_table);
    user_root[ARCH_MEM_KERNEL_REGION] = kernel_root[ARCH_MEM_KERNEL_REGION];

    return true;
}
