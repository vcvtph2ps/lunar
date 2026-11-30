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
#include <memory/vm.h>
#include <uapi/signal.h>

vm_address_space_t* g_vm_global_address_space;

typedef enum {
    REWRITE_TYPE_DELETE,
    REWRITE_TYPE_PROTECTION,
    REWRITE_TYPE_CACHE
} rewrite_type_t;

static size_t vm_value_of_node(rb_node_t* node) {
    return CONTAINER_OF(node, vm_region_t, region_tree_node)->base;
}

static spinlock_no_dpc_t g_region_cache_lock = SPINLOCK_NO_DPC_INIT;
static list_t g_region_cache = LIST_INIT;

[[clang::always_inline]] static bool address_in_bounds(virt_addr_t address, virt_addr_t start, virt_addr_t end) {
    return (address >= start) && (address < end);
}

[[clang::always_inline]] static bool segment_in_bounds(virt_addr_t base, size_t length, virt_addr_t start, virt_addr_t end) {
    return (address_in_bounds(base, start, end) && (end - base) >= length);
}

[[clang::always_inline]] static bool address_in_segment(virt_addr_t address, virt_addr_t base, size_t length) {
    return (address >= base && address < (base + length));
}

[[clang::always_inline]] static bool prot_equals(const vm_protection_t p1, const vm_protection_t p2) {
    return p1.read == p2.read && p1.write == p2.write && p1.execute == p2.execute;
}

static vm_region_t* region_insert(vm_address_space_t* address_space, vm_region_t* region);
static void region_unmap(vm_region_t* region, uintptr_t address, uintptr_t length);

/// Find last region within a segment.
static vm_region_t* find_region(vm_address_space_t* address_space, uintptr_t address, size_t length) {
    rb_node_t* node = rb_find(&address_space->regions_tree, address + length, RB_SEARCH_TYPE_NEAREST_LT);
    if(node == nullptr)
        return nullptr;

    vm_region_t* region = CONTAINER_OF(node, vm_region_t, region_tree_node);
    if(region->base + region->length > address)
        return region;

    return nullptr;
}


/**
 * @brief Find a hole (free space) in an address space satisfying the given alignment
 * @param align Required alignment (must be a power of two and a multiple of PAGE_SIZE_DEFAULT)
 * @return true = hole found, false = not found
 * @warning Assumes address space lock is acquired
 */
static bool find_hole_aligned(vm_address_space_t* address_space, uintptr_t address, size_t length, size_t align, uintptr_t* hole) {
    assert_spinlock_held(&address_space->lock);

    uintptr_t aligned = ALIGN_UP(address, align);
    if(segment_in_bounds(aligned, length, address_space->start, address_space->end) && find_region(address_space, aligned, length) == nullptr) {
        *hole = aligned;
        return true;
    }

    address = ALIGN_UP(address_space->start, align);
    while(true) {
        if(!segment_in_bounds(address, length, address_space->start, address_space->end))
            return false;

        vm_region_t* region = find_region(address_space, address, length);
        if(region == nullptr) {
            *hole = address;
            return true;
        }

        address = ALIGN_UP(region->base + region->length, align);
    }
    return false;
}

/**
 * @brief Find a hole (free space) in an address space satisfying the given alignment
 * @param align Required alignment (must be a power of two and a multiple of PAGE_SIZE_DEFAULT)
 * @return true = hole found, false = not found
 * @note Prefers a hole aligned to 2MB or 1GB so the ptm and use large mappings
 * @warning Assumes address space lock is acquired
 */
static bool find_hole(vm_address_space_t* address_space, uintptr_t address, size_t length, size_t align, uintptr_t* hole) {
    assert_spinlock_held(&address_space->lock);

    size_t candidates[3];
    size_t count = 0;

    if(align <= PAGE_SIZE_HUGE)
        candidates[count++] = PAGE_SIZE_HUGE;
    if(align <= PAGE_SIZE_LARGE)
        candidates[count++] = PAGE_SIZE_LARGE;
    if(count == 0 || candidates[count - 1] != align)
        candidates[count++] = align;

    for(size_t i = 0; i < count; ++i) {
        if(find_hole_aligned(address_space, address, length, candidates[i], hole))
            return true;
    }
    return false;
}

static bool region_map(vm_region_t* region, uintptr_t address, uintptr_t length) {
    assert(address % PAGE_SIZE_DEFAULT == 0 && length % PAGE_SIZE_DEFAULT == 0);
    assert(address < region->base || address + length >= region->base);

    bool is_global = region->address_space == g_vm_global_address_space;
    switch(region->type) {
        case VM_REGION_TYPE_ANON:
            for(size_t i = 0; i < length; i += PAGE_SIZE_DEFAULT) {
                uintptr_t virtual_address = address + i;
                uintptr_t physical_address = pmm_alloc_page(region->type_data.anon.back_zeroed ? PMM_FLAG_ZERO : PMM_FLAG_NONE);
                if(physical_address == 0) {
                    region_unmap(region, address, i);
                    return false;
                }

                if(!ptm_map(region->address_space, virtual_address, physical_address, PAGE_SIZE_DEFAULT, region->protection, region->cache, is_global ? VM_PRIVILEGE_KERNEL : VM_PRIVILEGE_USER, is_global, false)) {
                    pmm_free_page(physical_address);
                    region_unmap(region, address, i);
                    return false;
                }
            }
            break;
        case VM_REGION_TYPE_DIRECT:
            if(!ptm_map(
                   region->address_space,
                   address,
                   region->type_data.direct.physical_address + (address - region->base),
                   length,
                   region->protection,
                   region->cache,
                   is_global ? VM_PRIVILEGE_KERNEL : VM_PRIVILEGE_USER,
                   is_global,
                   region->no_pagedb
               ))
                return false;
            break;
        case VM_REGION_TYPE_FILE:
            /// File backed regions are always populated on demand via the page cache
            ASSERT_UNREACHABLE();
    }
    return true;
}

/// @brief Unmaps a range of a file backed region, freeing any private copy on write pages it owns
static void region_unmap_file(vm_region_t* region, uintptr_t address, uintptr_t length) {
    enum {
        UNMAP_BATCH_PAGES = 32
    };
    uintptr_t batch_phys[UNMAP_BATCH_PAGES];

    vfs_page_cache_object_t* object = region->type_data.file.object;
    size_t file_offset = region->type_data.file.offset;

    size_t i = 0;
    while(i < length) {
        size_t batch_start = i;
        size_t phys_count = 0;

        for(; i < length && (i - batch_start) / PAGE_SIZE_DEFAULT < UNMAP_BATCH_PAGES; i += PAGE_SIZE_DEFAULT) {
            uintptr_t phys;
            if(!ptm_physical(region->address_space, address + i, &phys))
                continue;

            /// If the mapped frame is the page cache's page for this offset, it is owned by the cache and must not be freed
            uint64_t index = (file_offset + (address + i - region->base)) / PAGE_SIZE_DEFAULT;
            page_cache_page_t* cache_page = page_cache_peek(object, index);
            if(cache_page != nullptr && cache_page->physical == phys)
                continue;

            pagedb_page_t* page = pagedb_get_page(phys / ARCH_PAGE_SIZE_4K);
            if(page != nullptr && ATOMIC_LOAD(&page->allocated.map_count, ATOMIC_RELAXED) == 1) {
                batch_phys[phys_count++] = phys;
            }
        }

        ptm_unmap(region->address_space, address + batch_start, i - batch_start, region->no_pagedb);

        for(size_t k = 0; k < phys_count; k++) {
            pmm_free_page(batch_phys[k]);
        }
    }
}

static void region_unmap(vm_region_t* region, uintptr_t address, uintptr_t length) {
    assert(address % PAGE_SIZE_DEFAULT == 0 && length % PAGE_SIZE_DEFAULT == 0);
    assert(address >= region->base && address + length <= region->base + region->length);

    if(region->type == VM_REGION_TYPE_ANON) {
        enum {
            UNMAP_BATCH_PAGES = 32
        };
        uintptr_t batch_phys[UNMAP_BATCH_PAGES];

        size_t i = 0;
        while(i < length) {
            size_t batch_start = i;
            size_t phys_count = 0;

            for(; i < length && (i - batch_start) / PAGE_SIZE_DEFAULT < UNMAP_BATCH_PAGES; i += PAGE_SIZE_DEFAULT) {
                uintptr_t phys;
                if(!ptm_physical(region->address_space, address + i, &phys))
                    continue;

                pagedb_page_t* page = pagedb_get_page(phys / ARCH_PAGE_SIZE_4K);
                if(page != nullptr && ATOMIC_LOAD(&page->allocated.map_count, ATOMIC_RELAXED) == 1) {
                    batch_phys[phys_count++] = phys;
                }
            }

            ptm_unmap(region->address_space, address + batch_start, i - batch_start, region->no_pagedb);

            for(size_t k = 0; k < phys_count; k++) {
                pmm_free_page(batch_phys[k]);
            }
        }
        return;
    }

    if(region->type == VM_REGION_TYPE_FILE) {
        region_unmap_file(region, address, length);
        return;
    }

    ptm_unmap(region->address_space, address, length, region->no_pagedb);
}


/// Check whether the flags of a region are compatible with each other.
static bool regions_mergeable(vm_region_t* left, vm_region_t* right) {
    if(left->type != right->type)
        return false;
    if(left->base + left->length != right->base)
        return false;
    if(!prot_equals(left->protection, right->protection))
        return false;
    if(left->cache != right->cache)
        return false;
    if(left->dynamically_backed != right->dynamically_backed)
        return false;
    if(left->no_pagedb != right->no_pagedb)
        return false;

    switch(left->type) {
        case VM_REGION_TYPE_ANON:
            if(left->type_data.anon.back_zeroed != right->type_data.anon.back_zeroed)
                return false;
            break;
        case VM_REGION_TYPE_DIRECT:
            if(!segment_in_bounds(left->type_data.direct.physical_address, left->length, 0, ARCH_MEM_PHYS_MAX))
                return false;
            if(left->type_data.direct.physical_address + left->length != right->type_data.direct.physical_address)
                return false;
            break;
        case VM_REGION_TYPE_FILE:
            if(left->type_data.file.object != right->type_data.file.object)
                return false;
            if(left->type_data.file.offset + left->length != right->type_data.file.offset)
                return false;
            break;
    }

    return true;
}

/// Allocate a region from the internal vm region pool.
static vm_region_t* region_alloc(bool global_lock_acquired) {
    sched_preempt_disable();
    dpc_disable();
    spinlock_no_dpc_lock(&g_region_cache_lock);
    if(g_region_cache.count == 0) {
        spinlock_no_dpc_unlock(&g_region_cache_lock);

        phys_addr_t page = pmm_alloc_page(PMM_FLAG_ZERO | PMM_FLAG_PANIC);
        if(!global_lock_acquired) {
            spinlock_no_dpc_lock(&g_vm_global_address_space->lock);
        }

        uintptr_t address;
        if(!find_hole(g_vm_global_address_space, VM_NO_HINT, PAGE_SIZE_DEFAULT, PAGE_SIZE_DEFAULT, &address)) {
            arch_panic("vm: out of global address space\n");
        }

        if(!ptm_map(g_vm_global_address_space, address, page, PAGE_SIZE_DEFAULT, VM_PROT_RW, VM_CACHE_NORMAL, VM_PRIVILEGE_KERNEL, true, false)) {
            arch_panic("failed to map region cache page\n");
        }

        vm_region_t* region = (vm_region_t*) address;
        region[0].address_space = g_vm_global_address_space;
        region[0].type = VM_REGION_TYPE_ANON;
        region[0].base = address;
        region[0].length = PAGE_SIZE_DEFAULT;
        region[0].protection = VM_PROT_RW;
        region[0].cache = VM_CACHE_NORMAL;
        region[0].dynamically_backed = false;

        region_insert(g_vm_global_address_space, &region[0]);
        if(!global_lock_acquired)
            spinlock_no_dpc_unlock(&g_vm_global_address_space->lock);

        spinlock_no_dpc_lock(&g_region_cache_lock);
        for(unsigned int i = 1; i < PAGE_SIZE_DEFAULT / sizeof(vm_region_t); i++) list_push(&g_region_cache, &region[i].region_cache_node);
    }

    list_node_t* node = list_pop(&g_region_cache);
    spinlock_no_dpc_unlock(&g_region_cache_lock);
    dpc_enable();
    sched_preempt_enable();
    return CONTAINER_OF(node, vm_region_t, region_cache_node);
}

/// Free region into the internal vm region pool.
static void region_free(vm_region_t* region) {
    spinlock_no_dpc_lock(&g_region_cache_lock);
    list_push(&g_region_cache, &region->region_cache_node);
    spinlock_no_dpc_unlock(&g_region_cache_lock);
}

/// Create a region by cloning another to a new region.
static vm_region_t* clone_to(bool global_lock_acquired, uintptr_t base, size_t length, vm_region_t* from) {
    vm_region_t* region = region_alloc(global_lock_acquired);
    region->type = from->type;
    region->address_space = from->address_space;
    region->cache = from->cache;
    region->protection = from->protection;
    region->dynamically_backed = from->dynamically_backed;
    region->no_pagedb = from->no_pagedb;

    switch(from->type) {
        case VM_REGION_TYPE_ANON: region->type_data.anon.back_zeroed = from->type_data.anon.back_zeroed; break;
        case VM_REGION_TYPE_DIRECT:
            uintptr_t new_physical_address = from->type_data.direct.physical_address;
            if(base > from->base) {
                assert(UINTPTR_MAX - new_physical_address > base - from->base);
                new_physical_address += base - from->base;
            } else {
                assert(new_physical_address > from->base - base);
                new_physical_address -= from->base - base;
            }
            region->type_data.direct.physical_address = new_physical_address;
            break;
        case VM_REGION_TYPE_FILE:
            region->type_data.file.object = from->type_data.file.object;
            if(base > from->base) {
                assert(UINTPTR_MAX - region->type_data.file.offset > base - from->base);
                region->type_data.file.offset += base - from->base;
            } else {
                assert(region->type_data.file.offset >= from->base - base);
                region->type_data.file.offset -= from->base - base;
            }
            break;
    }

    region->base = base;
    region->length = length;
    return region;
}

static vm_region_t* region_insert(vm_address_space_t* address_space, vm_region_t* region) {
    rb_node_t* right_node = rb_find(&address_space->regions_tree, region->base, RB_SEARCH_TYPE_NEAREST_GT);
    if(right_node != nullptr) {
        vm_region_t* right = CONTAINER_OF(right_node, vm_region_t, region_tree_node);
        if(regions_mergeable(region, right)) {
            region->length += right->length;
            rb_remove(&address_space->regions_tree, &right->region_tree_node);
            region_free(right);
        }
    }
    rb_insert(&address_space->regions_tree, &region->region_tree_node);

    rb_node_t* left_node = rb_find(&address_space->regions_tree, region->base, RB_SEARCH_TYPE_NEAREST_LT);
    if(left_node != nullptr) {
        vm_region_t* left = CONTAINER_OF(left_node, vm_region_t, region_tree_node);
        if(regions_mergeable(left, region)) {
            left->length += region->length;
            rb_remove(&address_space->regions_tree, &region->region_tree_node);
            region_free(region);
            return left;
        }
    }

    return region;
}

static vm_region_t* addr_to_region(vm_address_space_t* address_space, uintptr_t address) {
    if(!address_in_bounds(address, address_space->start, address_space->end))
        return nullptr;

    rb_node_t* node = rb_find(&address_space->regions_tree, address, RB_SEARCH_TYPE_NEAREST_LTE);
    if(node == nullptr)
        return nullptr;

    vm_region_t* region = CONTAINER_OF(node, vm_region_t, region_tree_node);
    if(!address_in_segment(address, region->base, region->length))
        return nullptr;

    return region;
}

/// @brief Resolves the file byte offset a virtual address maps to, reporting a bus error when it is past the end of the file
static bool file_offset_of(vm_region_t* region, uintptr_t vaddr, uint64_t* out_index, vm_fault_result_t* out_result) {
    uintptr_t page_address = MATH_FLOOR(vaddr, PAGE_SIZE_DEFAULT);
    size_t offset = region->type_data.file.offset + (page_address - region->base);

    if(offset >= region->type_data.file.object->size) {
        *out_result = VM_FAULT_FILE;
        return false;
    }

    *out_index = offset / PAGE_SIZE_DEFAULT;
    return true;
}

/// @brief Maps the page cache page backing a file region at `vaddr`
static vm_fault_result_t file_map_cache_page(vm_region_t* region, uintptr_t vaddr, vm_protection_t prot, bool mark_dirty) {
    uintptr_t page_address = MATH_FLOOR(vaddr, PAGE_SIZE_DEFAULT);

    uint64_t index;
    vm_fault_result_t result;
    if(!file_offset_of(region, vaddr, &index, &result))
        return result;

    page_cache_page_t* cache_page = page_cache_get(region->type_data.file.object, index);
    if(cache_page == nullptr)
        return VM_FAULT_UNRESOLVED;

    bool is_global = region->address_space == g_vm_global_address_space;
    bool mapped = ptm_map(region->address_space, page_address, cache_page->physical, PAGE_SIZE_DEFAULT, prot, region->cache, is_global ? VM_PRIVILEGE_KERNEL : VM_PRIVILEGE_USER, is_global, false);

    if(mapped && mark_dirty)
        page_cache_mark_dirty(cache_page);

    page_cache_put(cache_page);
    return mapped ? VM_FAULT_RESOLVED : VM_FAULT_UNRESOLVED;
}

/// @brief Faults a file page in
/// The first access is always mapped read only.
/// For shared mappings: a later write causes the page to remaped as read write, and dirtied in the page cache
/// For private mappings: the page is copied on write
static vm_fault_result_t file_region_fault(vm_region_t* region, uintptr_t vaddr) {
    vm_protection_t prot = region->protection;
    prot.write = false;
    return file_map_cache_page(region, vaddr, prot, false);
}

/// @brief Handles a write fault on a shared writable file mapping
static vm_fault_result_t file_shared_write_fault(vm_region_t* region, uintptr_t vaddr) {
    return file_map_cache_page(region, vaddr, region->protection, true);
}

/// @brief Handles a write fault on a private writable file mapping by copying the page
static vm_fault_result_t file_cow_fault(vm_region_t* region, uintptr_t vaddr) {
    uintptr_t page_address = MATH_FLOOR(vaddr, PAGE_SIZE_DEFAULT);

    uint64_t index;
    vm_fault_result_t result;
    if(!file_offset_of(region, vaddr, &index, &result))
        return result;

    page_cache_page_t* cache_page = page_cache_get(region->type_data.file.object, index);
    if(cache_page == nullptr)
        return VM_FAULT_UNRESOLVED;

    uintptr_t new_physical = pmm_alloc_page(PMM_FLAG_NONE);
    if(new_physical == 0) {
        page_cache_put(cache_page);
        return VM_FAULT_UNRESOLVED;
    }

    memory_copy((void*) PTM_TO_HHDM(new_physical), (void*) PTM_TO_HHDM(cache_page->physical), PAGE_SIZE_DEFAULT);
    page_cache_put(cache_page);

    bool is_global = region->address_space == g_vm_global_address_space;
    ptm_unmap(region->address_space, page_address, PAGE_SIZE_DEFAULT, region->no_pagedb);

    if(!ptm_map(region->address_space, page_address, new_physical, PAGE_SIZE_DEFAULT, region->protection, region->cache, is_global ? VM_PRIVILEGE_KERNEL : VM_PRIVILEGE_USER, is_global, false)) {
        pmm_free_page(new_physical);
        return VM_FAULT_UNRESOLVED;
    }

    return VM_FAULT_RESOLVED;
}

static vm_fault_result_t address_space_fix_page(vm_address_space_t* address_space, vm_fault_reason_t reason, uintptr_t vaddr) {
    vm_region_t* region = addr_to_region(address_space, vaddr);
    if(region == nullptr)
        return VM_FAULT_UNRESOLVED;

    if(region->type == VM_REGION_TYPE_FILE) {
        if(reason == VM_FAULT_NOT_PRESENT)
            return file_region_fault(region, vaddr);

        if(reason == VM_FAULT_WRITE_TO_RO) {
            if(!region->protection.write)
                return VM_FAULT_UNRESOLVED;
            if(region->shared)
                return file_shared_write_fault(region, vaddr);
            return file_cow_fault(region, vaddr);
        }

        return VM_FAULT_UNRESOLVED;
    }

    if(reason == VM_FAULT_NOT_PRESENT) {
        if(!region->dynamically_backed)
            return VM_FAULT_UNRESOLVED;
        return region_map(region, MATH_FLOOR(vaddr, PAGE_SIZE_DEFAULT), PAGE_SIZE_DEFAULT) ? VM_FAULT_RESOLVED : VM_FAULT_UNRESOLVED;
    } else if(reason == VM_FAULT_WRITE_TO_RO) {
        if(!region->protection.write)
            return VM_FAULT_UNRESOLVED;
        return ptm_cow_fault(address_space, vaddr, region->protection, region->cache, region->address_space == g_vm_global_address_space) ? VM_FAULT_RESOLVED : VM_FAULT_UNRESOLVED;
    }

    ASSERT_UNREACHABLE();
}

vm_fault_result_t vm_fault_address(vm_address_space_t* address_space, vm_fault_reason_t reason, uintptr_t vaddr) {
    return address_space_fix_page(address_space, reason, vaddr);
}

static bool memory_exists(vm_address_space_t* address_space, uintptr_t address, size_t length) {
    if(!address_in_bounds(address, address_space->start, address_space->end) || !address_in_bounds(address + length, address_space->start, address_space->end))
        return false;

    uintptr_t top = address + length;
    while(top > address) {
        rb_node_t* node = rb_find(&address_space->regions_tree, top, RB_SEARCH_TYPE_NEAREST_LT);
        if(node == nullptr)
            return false;

        vm_region_t* region = CONTAINER_OF(node, vm_region_t, region_tree_node);
        if(region->base + region->length < top)
            return false;

        top = region->base;
    }
    return true;
}

static void rewrite_common(vm_address_space_t* address_space, void* address, size_t length, rewrite_type_t type, vm_protection_t prot, vm_cache_t cache) {
    if(length == 0)
        return;

    assert((uintptr_t) address % PAGE_SIZE_DEFAULT == 0);
    assert(length % PAGE_SIZE_DEFAULT == 0);
    assert(segment_in_bounds((uintptr_t) address, length, address_space->start, address_space->end));

    spinlock_no_dpc_lock(&address_space->lock);

    uintptr_t current_address = (uintptr_t) address;

    rb_node_t* node = rb_find(&address_space->regions_tree, current_address, RB_SEARCH_TYPE_NEAREST_LTE);
    if(node != nullptr) {
        vm_region_t* split_region = CONTAINER_OF(node, vm_region_t, region_tree_node);
        if(split_region->base + split_region->length > current_address) {
            uintptr_t split_base = current_address;
            size_t split_length = (split_region->base + split_region->length) - split_base;
            if(split_length > length)
                split_length = length;

            switch(type) {
                case REWRITE_TYPE_DELETE: region_unmap(split_region, split_base, split_length); goto l_no_clone;
                case REWRITE_TYPE_CACHE:
                    if(split_region->cache == cache)
                        goto l_skip;
                    break;
                case REWRITE_TYPE_PROTECTION:
                    if(prot_equals(split_region->protection, prot))
                        goto l_skip;
                    break;
            }

            vm_region_t* region = clone_to(address_space == g_vm_global_address_space, split_base, split_length, split_region);

        l_no_clone:

            if(split_region->base + split_region->length > split_base + split_length) {
                uintptr_t new_base = split_base + split_length;
                size_t new_length = (split_region->base + split_region->length) - (split_base + split_length);
                rb_insert(&address_space->regions_tree, &clone_to(address_space == g_vm_global_address_space, new_base, new_length, split_region)->region_tree_node);
            }

            if(split_base > split_region->base) {
                split_region->length = split_base - split_region->base;
            } else {
                rb_remove(&address_space->regions_tree, &split_region->region_tree_node);
                region_free(split_region);
            }

            switch(type) {
                case REWRITE_TYPE_DELETE:     goto l_skip;
                case REWRITE_TYPE_CACHE:      region->cache = cache; break;
                case REWRITE_TYPE_PROTECTION: region->protection = prot; break;
            }

            region = region_insert(address_space, region);

            bool is_global = region->address_space == g_vm_global_address_space;
            ptm_rewrite(region->address_space, split_base, split_length, region->protection, region->cache, is_global ? VM_PRIVILEGE_KERNEL : VM_PRIVILEGE_USER, is_global);

        l_skip:

            current_address = split_base + split_length;
        }
    }

    while(current_address < ((uintptr_t) address + length)) {
        node = rb_find(&address_space->regions_tree, current_address, RB_SEARCH_TYPE_NEAREST_GTE);
        if(node == nullptr)
            break;

        vm_region_t* split_region = CONTAINER_OF(node, vm_region_t, region_tree_node);

        if(split_region->base >= ((uintptr_t) address + length))
            break;

        current_address = split_region->base + split_region->length;

        size_t split_length = ((uintptr_t) address + length) - split_region->base;
        if(split_length > split_region->length)
            split_length = split_region->length;
        uintptr_t split_base = split_region->base;

        switch(type) {
            case REWRITE_TYPE_DELETE: region_unmap(split_region, split_region->base, split_length); goto r_no_clone;
            case REWRITE_TYPE_CACHE:
                if(split_region->cache == cache)
                    goto r_skip;
                break;
            case REWRITE_TYPE_PROTECTION:
                if(prot_equals(split_region->protection, prot))
                    goto r_skip;
                break;
        }

        vm_region_t* region = clone_to(address_space == g_vm_global_address_space, split_base, split_length, split_region);

    r_no_clone:

        if(split_region->length > split_length) {
            uintptr_t new_base = split_base + split_length;
            size_t new_length = split_region->length - split_length;
            rb_insert(&address_space->regions_tree, &clone_to(address_space == g_vm_global_address_space, new_base, new_length, split_region)->region_tree_node);
        }
        rb_remove(&address_space->regions_tree, &split_region->region_tree_node);
        region_free(split_region);

        switch(type) {
            case REWRITE_TYPE_DELETE:     goto r_skip;
            case REWRITE_TYPE_CACHE:      region->cache = cache; break;
            case REWRITE_TYPE_PROTECTION: region->protection = prot; break;
        }

        region = region_insert(address_space, region);

        bool is_global = region->address_space == g_vm_global_address_space;
        ptm_rewrite(region->address_space, split_base, split_length, region->protection, region->cache, is_global ? VM_PRIVILEGE_KERNEL : VM_PRIVILEGE_USER, is_global);

    r_skip:
    }
    spinlock_no_dpc_unlock(&address_space->lock);
}


static void* map_common(
    vm_address_space_t* address_space,
    void* hint,
    size_t length,
    size_t align,
    vm_protection_t prot,
    vm_cache_t cache,
    vm_flags_t flags,
    vm_region_type_t type,
    uintptr_t direct_physical_address,
    vfs_page_cache_object_t* file_object,
    size_t file_offset
) {
    assert(IS_POWER_OF_TWO(align) && align % PAGE_SIZE_DEFAULT == 0);

    uintptr_t address = (uintptr_t) hint;
    assert(address_space != nullptr);
    if((flags & VM_FLAG_FIXED) && address % align != 0) {
        assert(false && "hint must be aligned to the requested alignment when VM_FLAG_FIXED is set");
        return nullptr;
    }
    if(length == 0 || length % PAGE_SIZE_DEFAULT != 0) {
        assertf(false, "length must be non-zero and page aligned %zu", length);
        return nullptr;
    }
    if(address % align != 0) {
        address = ALIGN_UP(address, align);
    }

    if(flags & VM_FLAG_FIXED) {
        rewrite_common(address_space, (void*) address, length, REWRITE_TYPE_DELETE, (vm_protection_t) {}, VM_CACHE_NORMAL);
    }

    vm_region_t* region = region_alloc(false);
    spinlock_no_dpc_lock(&address_space->lock);

    if(!(flags & VM_FLAG_FIXED)) {
        bool result = find_hole(address_space, address, length, align, &address);
        if(!result) {
            region_free(region);
            spinlock_no_dpc_unlock(&address_space->lock);
            return nullptr;
        }
    }

    assert(segment_in_bounds(address, length, address_space->start, address_space->end));
    assert(address % align == 0 && length % PAGE_SIZE_DEFAULT == 0);

    region->address_space = address_space;
    region->type = type;
    region->base = address;
    region->length = length;
    region->protection = prot;
    region->cache = cache;
    region->dynamically_backed = (flags & VM_FLAG_DYNAMICALLY_BACKED) != 0;
    region->shared = (flags & VM_FLAG_SHARED) != 0;
    region->no_pagedb = (flags & VM_FLAG_NO_PAGEDB) != 0;

    switch(region->type) {
        case VM_REGION_TYPE_ANON: region->type_data.anon.back_zeroed = (flags & VM_FLAG_ZERO) != 0; break;
        case VM_REGION_TYPE_DIRECT:
            assert(direct_physical_address % PAGE_SIZE_DEFAULT == 0);
            region->type_data.direct.physical_address = direct_physical_address;
            break;
        case VM_REGION_TYPE_FILE:
            assert(file_object != nullptr);
            assert(file_offset % PAGE_SIZE_DEFAULT == 0);
            region->type_data.file.object = file_object;
            region->type_data.file.offset = file_offset;
            /// File regions are always populated dynamically
            region->dynamically_backed = true;
            break;
    }

    if(!region->dynamically_backed) {
        if(!region_map(region, region->base, region->length)) {
            region_free(region);
            spinlock_no_dpc_unlock(&address_space->lock);
            return nullptr;
        }
    }

    region_insert(address_space, region);
    spinlock_no_dpc_unlock(&address_space->lock);
    return (void*) address;
}

void* vm_map_anon(vm_address_space_t* address_space, void* hint, size_t length, vm_protection_t prot, vm_cache_t cache, vm_flags_t flags) {
    return map_common(address_space, hint, length, PAGE_SIZE_DEFAULT, prot, cache, flags, VM_REGION_TYPE_ANON, 0, nullptr, 0);
}

void* vm_map_anon_aligned(vm_address_space_t* address_space, void* hint, size_t length, size_t align, vm_protection_t prot, vm_cache_t cache, vm_flags_t flags) {
    return map_common(address_space, hint, length, align, prot, cache, flags, VM_REGION_TYPE_ANON, 0, nullptr, 0);
}

void* vm_map_direct(vm_address_space_t* address_space, void* hint, size_t length, vm_protection_t prot, vm_cache_t cache, uintptr_t physical_address, vm_flags_t flags) {
    return map_common(address_space, hint, length, PAGE_SIZE_DEFAULT, prot, cache, flags, VM_REGION_TYPE_DIRECT, physical_address, nullptr, 0);
}

void* vm_map_file(vm_address_space_t* address_space, void* hint, size_t length, vm_protection_t prot, vm_cache_t cache, vm_flags_t flags, vfs_page_cache_object_t* object, size_t offset) {
    return map_common(address_space, hint, length, PAGE_SIZE_DEFAULT, prot, cache, flags | VM_FLAG_DYNAMICALLY_BACKED, VM_REGION_TYPE_FILE, 0, object, offset);
}

void vm_unmap(vm_address_space_t* address_space, void* address, size_t length) {
    rewrite_common(address_space, address, length, REWRITE_TYPE_DELETE, (vm_protection_t) {}, VM_CACHE_NORMAL);
}

/// @brief Unmaps the tail of every file region of `object` in one address space, starting at the page aligned file offset `offset`
static void unmap_object_in_address_space(vm_address_space_t* address_space, vfs_page_cache_object_t* object, size_t offset) {
    if(address_space == nullptr)
        return;

    spinlock_no_dpc_lock(&address_space->lock);

    rb_node_t* node = rb_find_first(&address_space->regions_tree);
    while(node != nullptr) {
        vm_region_t* region = CONTAINER_OF(node, vm_region_t, region_tree_node);
        node = rb_find_next(&address_space->regions_tree, node);

        if(region->type != VM_REGION_TYPE_FILE || region->type_data.file.object != object)
            continue;

        size_t region_start = region->type_data.file.offset;
        size_t region_end = region_start + region->length;
        if(region_end <= offset)
            continue;

        size_t unmap_start = math_max(region_start, offset);
        uintptr_t vaddr = region->base + (unmap_start - region_start);
        region_unmap(region, vaddr, region_end - unmap_start);
    }

    spinlock_no_dpc_unlock(&address_space->lock);
}

void vm_unmap_file_range(vfs_page_cache_object_t* object, size_t offset) {
    if(object == nullptr)
        return;

    assert(offset % PAGE_SIZE_DEFAULT == 0);

    /// Holding the process list lock keeps every listed process (and its address space) alive while we walk it.
    spinlock_lock(&g_process_list_lock);
    LIST_FOR_EACH(&g_process_list, node) {
        process_t* process = CONTAINER_OF(node, process_t, list_node_global);
        unmap_object_in_address_space(process->address_space, object, offset);
    }
    spinlock_unlock(&g_process_list_lock);
}

void vm_rewrite_prot(vm_address_space_t* address_space, void* address, size_t length, vm_protection_t prot) {
    rewrite_common(address_space, address, length, REWRITE_TYPE_PROTECTION, prot, VM_CACHE_NORMAL);
}

void vm_rewrite_cache(vm_address_space_t* address_space, void* address, size_t length, vm_cache_t cache) {
    rewrite_common(address_space, address, length, REWRITE_TYPE_CACHE, (vm_protection_t) {}, cache);
}

size_t vm_copy_to(vm_address_space_t* dest_as, uintptr_t dest_addr, const void* src, size_t count) {
    if(!memory_exists(dest_as, dest_addr, count))
        return 0;
    size_t i = 0;

    uintptr_t src_ptr = (uintptr_t) src;
    while(i < count) {
        size_t offset = (dest_addr + i) % PAGE_SIZE_DEFAULT;
        uintptr_t phys;
        if(!ptm_physical(dest_as, dest_addr + i, &phys)) {
            if(address_space_fix_page(dest_as, VM_FAULT_NOT_PRESENT, dest_addr + i) != VM_FAULT_RESOLVED)
                return i;
            bool success = ptm_physical(dest_as, dest_addr + i, &phys);
            assert(success);
        }

        size_t len = math_min(count - i, PAGE_SIZE_DEFAULT - offset);
        memory_copy((void*) PTM_TO_HHDM(phys), (void*) src_ptr, len);
        i += len;
        src_ptr += len;
    }
    return i;
}

size_t vm_copy_from(void* dest, vm_address_space_t* src_as, uintptr_t src_addr, size_t count) {
    if(!memory_exists(src_as, src_addr, count))
        return 0;
    size_t i = 0;

    uintptr_t dest_ptr = (uintptr_t) dest;
    while(i < count) {
        size_t offset = (src_addr + i) % PAGE_SIZE_DEFAULT;
        uintptr_t phys;
        if(!ptm_physical(src_as, src_addr + i, &phys)) {
            if(address_space_fix_page(src_as, VM_FAULT_NOT_PRESENT, src_addr + i) != VM_FAULT_RESOLVED)
                return i;
            bool success = ptm_physical(src_as, src_addr + i, &phys);
            assert(success);
        }

        size_t len = math_min(count - i, PAGE_SIZE_DEFAULT - offset);
        memory_copy((void*) dest_ptr, (void*) PTM_TO_HHDM(phys), len);
        i += len;
        dest_ptr += len;
    }
    return i;
}

bool vm_validate_buffer(vm_address_space_t* target_as, virt_addr_t addr, size_t size) {
    if(addr < target_as->start || addr + size > target_as->end) {
        return false;
    }

    for(virt_addr_t i = addr; i < addr + size; i += PAGE_SIZE_DEFAULT) {
        phys_addr_t phys;
        if(!ptm_physical(target_as, i, &phys)) {
            if(address_space_fix_page(target_as, VM_FAULT_NOT_PRESENT, i) != VM_FAULT_RESOLVED)
                return false;
            bool success = ptm_physical(target_as, i, &phys);
            assert(success);
        }
    }

    return true;
}

rb_tree_t vm_create_regions() {
    return ((rb_tree_t) { .value_of_node = vm_value_of_node, .root = nullptr });
}

static vm_region_t g_kernel_region;
static vm_region_t g_hhdm_region;
static vm_region_t g_pfndb_region;
static vm_region_t g_pfndb_bitmap_region;

void vm_init_kernel() {
    extern char kernel_start[];
    extern char kernel_end[];

    virt_addr_t kernel_virt = (virt_addr_t) kernel_start;
    virt_addr_t kernel_size = ((virt_addr_t) kernel_end) - ((virt_addr_t) kernel_start);

    g_kernel_region.address_space = g_vm_global_address_space;
    g_kernel_region.base = kernel_virt;
    g_kernel_region.length = kernel_size;
    g_kernel_region.protection = VM_PROT_RX;
    g_kernel_region.cache = VM_CACHE_NORMAL;
    g_kernel_region.dynamically_backed = false;
    g_kernel_region.type = VM_REGION_TYPE_DIRECT;
    g_kernel_region.type_data.direct.physical_address = 0;

    g_hhdm_region.address_space = g_vm_global_address_space;
    g_hhdm_region.base = g_init_boot_info->hhdm_offset;
    g_hhdm_region.length = g_init_boot_info->hhdm_size;
    g_hhdm_region.protection = VM_PROT_RW;
    g_hhdm_region.cache = VM_CACHE_NORMAL;
    g_hhdm_region.dynamically_backed = false;
    g_hhdm_region.type = VM_REGION_TYPE_DIRECT;
    g_hhdm_region.type_data.direct.physical_address = 0;

    g_pfndb_region.address_space = g_vm_global_address_space;
    g_pfndb_region.base = g_init_boot_info->pfndb_start;
    g_pfndb_region.length = g_init_boot_info->pfndb_size;
    g_pfndb_region.protection = VM_PROT_RW;
    g_pfndb_region.cache = VM_CACHE_NORMAL;
    g_pfndb_region.dynamically_backed = false;
    g_pfndb_region.type = VM_REGION_TYPE_ANON;

    g_pfndb_bitmap_region.address_space = g_vm_global_address_space;
    g_pfndb_bitmap_region.base = g_init_boot_info->pfndb_bitmap_start;
    g_pfndb_bitmap_region.length = g_init_boot_info->pfndb_bitmap_size;
    g_pfndb_bitmap_region.protection = VM_PROT_RO;
    g_pfndb_bitmap_region.cache = VM_CACHE_NORMAL;
    g_pfndb_bitmap_region.dynamically_backed = false;
    g_pfndb_bitmap_region.type = VM_REGION_TYPE_ANON;

    rb_insert(&g_vm_global_address_space->regions_tree, &g_kernel_region.region_tree_node);
    rb_insert(&g_vm_global_address_space->regions_tree, &g_hhdm_region.region_tree_node);
    rb_insert(&g_vm_global_address_space->regions_tree, &g_pfndb_region.region_tree_node);
    rb_insert(&g_vm_global_address_space->regions_tree, &g_pfndb_bitmap_region.region_tree_node);
}

void vm_fault_process_pending() {
    thread_t* current_thread = &CPU_LOCAL_GET_CURRENT_THREAD()->common;
    process_t* current_process = current_thread->process;
    typeof(current_thread->vm_fault)* vm_fault = &current_thread->vm_fault;

    if(!current_thread->vm_fault.pending) {
        return;
    }

    current_thread->vm_fault.pending = false;

    vm_fault_result_t result = address_space_fix_page(current_process->address_space, vm_fault->reason, vm_fault->address);
    if(EXPECT_UNLIKELY(result != VM_FAULT_RESOLVED)) {
        /// A file mapping accessed past the end of the file is a bus error, anything else is a segmentation fault.
        uapi_signal_t signal = result == VM_FAULT_FILE ? UAPI_SIGNAL_BUS : UAPI_SIGNAL_SEGV;
        LOG_WARN("page fault at 0x%lx in process %d couldn't be fixed, signalling %s\n", vm_fault->address, current_process->process_id, signal == UAPI_SIGNAL_BUS ? "SIGBUS" : "SIGSEGV");
        uapi_signal_info_t info = { .signal_number = signal, .code = UAPI_SIGNAL_KERNEL, .addr = (void*) vm_fault->address };
        signal_thread(current_thread, signal, &info);
    }
}

bool vm_handle_page_fault(uintptr_t address, vm_fault_reason_t fault) {
    if(fault == VM_FAULT_UKKNOWN)
        return false;

    if(address_in_bounds(address, g_vm_global_address_space->start, g_vm_global_address_space->end))
        return false;

    thread_t* current_thread = &CPU_LOCAL_GET_CURRENT_THREAD()->common;
    assert(!current_thread->vm_fault.pending);
    assert(current_thread->process != nullptr);

    process_t* process = current_thread->process;
    if(process == nullptr)
        return false;

    current_thread->vm_fault.pending = true;
    current_thread->vm_fault.reason = fault;
    current_thread->vm_fault.address = address;
    return true;
}

vm_address_space_t* vm_fork(vm_address_space_t* parent_as) {
    vm_address_space_t* new_as = heap_zalloc(sizeof(vm_address_space_t));
    new_as->lock = SPINLOCK_NO_DPC_INIT;

    spinlock_no_dpc_lock(&parent_as->lock);

    new_as->start = parent_as->start;
    new_as->end = parent_as->end;
    new_as->is_user = parent_as->is_user;
    new_as->regions_tree = vm_create_regions();

    rb_node_t* node = rb_find_first(&parent_as->regions_tree);
    while(true) {
        if(node == nullptr) {
            break;
        }
        vm_region_t* parent_region = CONTAINER_OF(node, vm_region_t, region_tree_node);
        vm_region_t* new_region = region_alloc(false);

        memory_copy(new_region, parent_region, sizeof(vm_region_t));

        new_region->address_space = new_as;
        memory_zero(&new_region->region_tree_node, sizeof(rb_node_t));
        memory_zero(&new_region->region_cache_node, sizeof(list_node_t));

        rb_insert(&new_as->regions_tree, &new_region->region_tree_node);

        node = rb_find_next(&parent_as->regions_tree, node);
    }

    ptm_fork_user(new_as, parent_as);

    spinlock_no_dpc_unlock(&parent_as->lock);
    return new_as;
}

void vm_address_space_destroy(vm_address_space_t* address_space) {
    assert(address_space != nullptr);
    assert(address_space != g_vm_global_address_space);

    spinlock_no_dpc_lock(&address_space->lock);

    rb_node_t* node;
    while((node = rb_find_first(&address_space->regions_tree)) != nullptr) {
        vm_region_t* region = CONTAINER_OF(node, vm_region_t, region_tree_node);
        rb_remove(&address_space->regions_tree, &region->region_tree_node);
        region_unmap(region, region->base, region->length);
        region_free(region);
    }

    spinlock_no_dpc_unlock(&address_space->lock);

    /// @note: We **shouldn't** leak any memory from the page tables here since it *should* all be freed when we free the regions
    // I fucking hope
    pmm_free_page(address_space->ptm.top_level_page_table);
    heap_free(address_space, sizeof(vm_address_space_t));
}
