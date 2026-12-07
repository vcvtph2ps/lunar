#include <common/arch.h>
#include <common/assert.h>
#include <common/cpu_local.h>
#include <common/interrupts/dpc.h>
#include <common/log.h>
#include <common/sched/process.h>
#include <common/sched/sched.h>
#include <common/sync/spinlock.h>
#include <lib/helpers.h>
#include <lib/list.h>
#include <lib/math.h>
#include <lib/rb.h>
#include <lib/string.h>
#include <memory/heap.h>
#include <memory/page_cache.h>
#include <memory/pagedb.h>
#include <memory/pmm.h>
#include <memory/ptm.h>
#include <memory/vma.h>
#include <memory/vmk.h>
#include <uapi/signal.h>

#include "common/ipl.h"

static spinlock_t g_vmk_address_space_lock;
static vma_address_space_t g_vmk_address_space;
static vma_region_t g_kernel_region;
static vma_region_t g_hhdm_region;
static vma_region_t g_pfndb_region;
static vma_region_t g_pfndb_bitmap_region;
static spinlock_t g_region_cache_lock = SPINLOCK_INIT;
static list_t g_region_cache = LIST_INIT;

/// @note: this should **never** be exposed in a public header file, when needed it's grabbed via extern in the c file
vma_address_space_t* g_vmk_global_address_space = &g_vmk_address_space;

static ipl_t vmk_lock(vma_address_space_t* address_space) {
    (void) address_space;
    return spinlock_acquire(&g_vmk_address_space_lock);
}

static void vmk_unlock(vma_address_space_t* address_space, ipl_t ipl) {
    (void) address_space;
    spinlock_release(&g_vmk_address_space_lock, ipl);
}

static bool vmk_is_locked(vma_address_space_t* address_space) {
    (void) address_space;
    return spinlock_is_held_by_self(&g_vmk_address_space_lock);
}

static vma_fault_result_t vmk_fix_page(vma_address_space_t* address_space, vma_fault_reason_t reason, uintptr_t vaddr) {
    (void) address_space;
    (void) reason;
    (void) vaddr;
    return VMA_FAULT_UNRESOLVED;
}

static vma_region_t* vmk_allocate_region() {
    // @note: this sucks, vma_rewrite_common() allocates regions while already holding the address space lock, which in our case, is the global address space
    ipl_t ipl = ipl_raise(IPL_DISPATCH);
    bool lock_already_held = spinlock_is_held_by_self(&g_vmk_address_space_lock);
    if(!lock_already_held)
        spinlock_acquire_at_dpc_level(&g_vmk_address_space_lock);
    spinlock_acquire_at_dpc_level(&g_region_cache_lock);
    if(g_region_cache.count == 0) {
        spinlock_release_from_dpc_level(&g_region_cache_lock);

        phys_addr_t page = pmm_alloc_page(PMM_FLAG_ZERO | PMM_FLAG_PANIC);

        uintptr_t address;
        if(!vma_find_hole(&g_vmk_address_space, VMA_NO_HINT, PAGE_SIZE_DEFAULT, PAGE_SIZE_DEFAULT, &address)) {
            arch_panic("vm: out of global address space\n");
        }

        if(!ptm_map(&g_vmk_address_space, address, page, PAGE_SIZE_DEFAULT, VMA_PROT_RW, VMA_CACHE_NORMAL, VMA_PRIVILEGE_KERNEL, true, false)) {
            arch_panic("failed to map region cache page\n");
        }

        vma_region_t* region = (vma_region_t*) address;
        region[0].address_space = &g_vmk_address_space;
        region[0].type = VMA_REGION_TYPE_ANON;
        region[0].base = address;
        region[0].length = PAGE_SIZE_DEFAULT;
        region[0].protection = VMA_PROT_RW;
        region[0].cache = VMA_CACHE_NORMAL;
        region[0].dynamically_backed = false;

        vma_region_insert(&g_vmk_address_space, &region[0]);

        spinlock_acquire_at_dpc_level(&g_region_cache_lock);
        for(unsigned int i = 1; i < PAGE_SIZE_DEFAULT / sizeof(vma_region_t); i++) list_push(&g_region_cache, &region[i].region_cache_node);
    }

    list_node_t* node = list_pop(&g_region_cache);
    spinlock_release_from_dpc_level(&g_region_cache_lock);
    if(!lock_already_held)
        spinlock_release_from_dpc_level(&g_vmk_address_space_lock);
    ipl_lower(ipl);
    return CONTAINER_OF(node, vma_region_t, region_cache_node);
}

static void vmk_free_region(vma_region_t* region) {
    ipl_t ipl = spinlock_acquire(&g_region_cache_lock);
    list_push(&g_region_cache, &region->region_cache_node);
    spinlock_release(&g_region_cache_lock, ipl);
}

void vmk_init() {
    g_vmk_address_space_lock = SPINLOCK_INIT;

    g_vmk_address_space.lock = vmk_lock;
    g_vmk_address_space.unlock = vmk_unlock;
    g_vmk_address_space.is_locked = vmk_is_locked;
    g_vmk_address_space.allocate_region = vmk_allocate_region;
    g_vmk_address_space.free_region = vmk_free_region;
    g_vmk_address_space.fix_page = vmk_fix_page;

    g_vmk_address_space.regions_tree = vma_create_regions();
    g_vmk_address_space.start = MEMORY_KERNELSPACE_START;
    g_vmk_address_space.end = MEMORY_KERNELSPACE_END;

    extern char kernel_start[];
    extern char kernel_end[];

    virt_addr_t kernel_virt = (virt_addr_t) kernel_start;
    virt_addr_t kernel_size = ((virt_addr_t) kernel_end) - ((virt_addr_t) kernel_start);

    g_kernel_region.address_space = &g_vmk_address_space;
    g_kernel_region.base = kernel_virt;
    g_kernel_region.length = kernel_size;
    g_kernel_region.protection = VMA_PROT_RX;
    g_kernel_region.cache = VMA_CACHE_NORMAL;
    g_kernel_region.dynamically_backed = false;
    g_kernel_region.type = VMA_REGION_TYPE_DIRECT;
    g_kernel_region.type_data.direct.physical_address = 0;

    g_hhdm_region.address_space = &g_vmk_address_space;
    g_hhdm_region.base = g_init_boot_info->hhdm_offset;
    g_hhdm_region.length = g_init_boot_info->hhdm_size;
    g_hhdm_region.protection = VMA_PROT_RW;
    g_hhdm_region.cache = VMA_CACHE_NORMAL;
    g_hhdm_region.dynamically_backed = false;
    g_hhdm_region.type = VMA_REGION_TYPE_DIRECT;
    g_hhdm_region.type_data.direct.physical_address = 0;

    g_pfndb_region.address_space = &g_vmk_address_space;
    g_pfndb_region.base = g_init_boot_info->pfndb_start;
    g_pfndb_region.length = g_init_boot_info->pfndb_size;
    g_pfndb_region.protection = VMA_PROT_RW;
    g_pfndb_region.cache = VMA_CACHE_NORMAL;
    g_pfndb_region.dynamically_backed = false;
    g_pfndb_region.type = VMA_REGION_TYPE_ANON;

    g_pfndb_bitmap_region.address_space = &g_vmk_address_space;
    g_pfndb_bitmap_region.base = g_init_boot_info->pfndb_bitmap_start;
    g_pfndb_bitmap_region.length = g_init_boot_info->pfndb_bitmap_size;
    g_pfndb_bitmap_region.protection = VMA_PROT_RO;
    g_pfndb_bitmap_region.cache = VMA_CACHE_NORMAL;
    g_pfndb_bitmap_region.dynamically_backed = false;
    g_pfndb_bitmap_region.type = VMA_REGION_TYPE_ANON;

    rb_insert(&g_vmk_address_space.regions_tree, &g_kernel_region.region_tree_node);
    rb_insert(&g_vmk_address_space.regions_tree, &g_hhdm_region.region_tree_node);
    rb_insert(&g_vmk_address_space.regions_tree, &g_pfndb_region.region_tree_node);
    rb_insert(&g_vmk_address_space.regions_tree, &g_pfndb_bitmap_region.region_tree_node);
}

void* vmk_map_anon(void* hint, size_t length, vma_protection_t prot, vma_cache_t cache, vma_flags_t flags) {
    void* address;
    if(vma_map_common(&g_vmk_address_space, hint, length, PAGE_SIZE_DEFAULT, prot, cache, flags, VMA_REGION_TYPE_ANON, 0, nullptr, 0, &address) != VMA_OK)
        return nullptr;
    return address;
}

void* vmk_map_anon_aligned(void* hint, size_t length, size_t align, vma_protection_t prot, vma_cache_t cache, vma_flags_t flags) {
    void* address;
    if(vma_map_common(&g_vmk_address_space, hint, length, align, prot, cache, flags, VMA_REGION_TYPE_ANON, 0, nullptr, 0, &address) != VMA_OK)
        return nullptr;
    return address;
}

void* vmk_map_direct(void* hint, size_t length, vma_protection_t prot, vma_cache_t cache, uintptr_t physical_address, vma_flags_t flags) {
    void* address;
    if(vma_map_common(&g_vmk_address_space, hint, length, PAGE_SIZE_DEFAULT, prot, cache, flags, VMA_REGION_TYPE_DIRECT, physical_address, nullptr, 0, &address) != VMA_OK)
        return nullptr;
    return address;
}

void vmk_unmap(void* address, size_t length) {
    vma_rewrite_common(&g_vmk_address_space, address, length, VMA_REWRITE_TYPE_DELETE, (vma_protection_t) {}, VMA_CACHE_NORMAL);
}

void vmk_rewrite_prot(void* address, size_t length, vma_protection_t prot) {
    vma_rewrite_common(&g_vmk_address_space, address, length, VMA_REWRITE_TYPE_PROTECTION, prot, VMA_CACHE_NORMAL);
}

void vmk_rewrite_cache(void* address, size_t length, vma_cache_t cache) {
    vma_rewrite_common(&g_vmk_address_space, address, length, VMA_REWRITE_TYPE_CACHE, (vma_protection_t) {}, cache);
}
