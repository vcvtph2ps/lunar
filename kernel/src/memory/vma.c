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

#define VMA_ASSERT(address_space, ...)   \
    do {                                 \
        if(!(address_space)->is_user)    \
            assertf(false, __VA_ARGS__); \
        return VMA_ERR_INVAL;            \
    } while(0)

static size_t vma_value_of_node(rb_node_t* node) {
    return CONTAINER_OF(node, vma_region_t, region_tree_node)->base;
}

[[gnu::always_inline]] static inline bool address_in_bounds(virt_addr_t address, virt_addr_t start, virt_addr_t end) {
    return (address >= start) && (address < end);
}

[[gnu::always_inline]] static inline bool segment_in_bounds(virt_addr_t base, size_t length, virt_addr_t start, virt_addr_t end) {
    return (address_in_bounds(base, start, end) && (end - base) >= length);
}

[[gnu::always_inline]] static inline bool prot_equals(const vma_protection_t p1, const vma_protection_t p2) {
    return p1.read == p2.read && p1.write == p2.write && p1.execute == p2.execute;
}

static void region_unmap(vma_region_t* region, uintptr_t address, uintptr_t length);

/// Find last region within a segment.
static vma_region_t* find_region(vma_address_space_t* address_space, uintptr_t address, size_t length) {
    rb_node_t* node = rb_find(&address_space->regions_tree, address + length, RB_SEARCH_TYPE_NEAREST_LT);
    if(node == nullptr)
        return nullptr;

    vma_region_t* region = CONTAINER_OF(node, vma_region_t, region_tree_node);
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
static bool find_hole_aligned(vma_address_space_t* address_space, uintptr_t address, size_t length, size_t align, uintptr_t* hole) {
    assert(address_space->is_locked(address_space));

    uintptr_t aligned = ALIGN_UP(address, align);
    if(segment_in_bounds(aligned, length, address_space->start, address_space->end) && find_region(address_space, aligned, length) == nullptr) {
        *hole = aligned;
        return true;
    }

    address = ALIGN_UP(address_space->start, align);
    while(true) {
        if(!segment_in_bounds(address, length, address_space->start, address_space->end))
            return false;

        vma_region_t* region = find_region(address_space, address, length);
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
bool vma_find_hole(vma_address_space_t* address_space, uintptr_t address, size_t length, size_t align, uintptr_t* hole) {
    assert(address_space->is_locked(address_space));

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

static bool region_map(vma_region_t* region, uintptr_t address, uintptr_t length) {
    assert(address % PAGE_SIZE_DEFAULT == 0 && length % PAGE_SIZE_DEFAULT == 0);
    assert(address < region->base || address + length >= region->base);

    bool is_global = !region->address_space->is_user;
    switch(region->type) {
        case VMA_REGION_TYPE_ANON:
            for(size_t i = 0; i < length; i += PAGE_SIZE_DEFAULT) {
                uintptr_t virtual_address = address + i;
                uintptr_t physical_address = pmm_alloc_page(region->type_data.anon.back_zeroed ? PMM_FLAG_ZERO : PMM_FLAG_NONE);
                if(physical_address == 0) {
                    region_unmap(region, address, i);
                    return false;
                }

                if(!ptm_map(region->address_space, virtual_address, physical_address, PAGE_SIZE_DEFAULT, region->protection, region->cache, is_global ? VMA_PRIVILEGE_KERNEL : VMA_PRIVILEGE_USER, is_global, false)) {
                    pmm_free_page(physical_address);
                    region_unmap(region, address, i);
                    return false;
                }
            }
            break;
        case VMA_REGION_TYPE_DIRECT:
            if(!ptm_map(
                   region->address_space,
                   address,
                   region->type_data.direct.physical_address + (address - region->base),
                   length,
                   region->protection,
                   region->cache,
                   is_global ? VMA_PRIVILEGE_KERNEL : VMA_PRIVILEGE_USER,
                   is_global,
                   region->no_pagedb
               ))
                return false;
            break;
        case VMA_REGION_TYPE_FILE:
            /// File backed regions are always populated on demand via the page cache
            ASSERT_UNREACHABLE();
    }
    return true;
}

/// @brief Unmaps a range of a file backed region, freeing any private copy on write pages it owns
static void region_unmap_file(vma_region_t* region, uintptr_t address, uintptr_t length) {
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

static void region_unmap(vma_region_t* region, uintptr_t address, uintptr_t length) {
    assert(address % PAGE_SIZE_DEFAULT == 0 && length % PAGE_SIZE_DEFAULT == 0);
    assert(address >= region->base && address + length <= region->base + region->length);

    if(region->type == VMA_REGION_TYPE_ANON) {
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

    if(region->type == VMA_REGION_TYPE_FILE) {
        region_unmap_file(region, address, length);
        return;
    }

    ptm_unmap(region->address_space, address, length, region->no_pagedb);
}


/// Check whether the flags of a region are compatible with each other.
static bool regions_mergeable(vma_region_t* left, vma_region_t* right) {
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
        case VMA_REGION_TYPE_ANON:
            if(left->type_data.anon.back_zeroed != right->type_data.anon.back_zeroed)
                return false;
            break;
        case VMA_REGION_TYPE_DIRECT:
            if(!segment_in_bounds(left->type_data.direct.physical_address, left->length, 0, ARCH_MEM_PHYS_MAX))
                return false;
            if(left->type_data.direct.physical_address + left->length != right->type_data.direct.physical_address)
                return false;
            break;
        case VMA_REGION_TYPE_FILE:
            if(left->type_data.file.object != right->type_data.file.object)
                return false;
            if(left->type_data.file.offset + left->length != right->type_data.file.offset)
                return false;
            break;
    }

    return true;
}

/// Create a region by cloning another to a new region.
static vma_region_t* clone_to(bool global_lock_acquired, uintptr_t base, size_t length, vma_region_t* from) {
    (void) global_lock_acquired;
    vma_region_t* region = from->address_space->allocate_region();
    region->type = from->type;
    region->address_space = from->address_space;
    region->cache = from->cache;
    region->protection = from->protection;
    region->dynamically_backed = from->dynamically_backed;
    region->shared = from->shared;
    region->no_pagedb = from->no_pagedb;

    switch(from->type) {
        case VMA_REGION_TYPE_ANON: region->type_data.anon.back_zeroed = from->type_data.anon.back_zeroed; break;
        case VMA_REGION_TYPE_DIRECT:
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
        case VMA_REGION_TYPE_FILE:
            region->type_data.file.object = from->type_data.file.object;
            if(base > from->base) {
                assert(UINTPTR_MAX - from->type_data.file.offset > base - from->base);
                region->type_data.file.offset = from->type_data.file.offset + (base - from->base);
            } else {
                assert(from->type_data.file.offset >= from->base - base);
                region->type_data.file.offset = from->type_data.file.offset - (from->base - base);
            }
            break;
    }

    region->base = base;
    region->length = length;
    return region;
}

vma_region_t* vma_region_insert(vma_address_space_t* address_space, vma_region_t* region) {
    rb_node_t* right_node = rb_find(&address_space->regions_tree, region->base, RB_SEARCH_TYPE_NEAREST_GT);
    if(right_node != nullptr) {
        vma_region_t* right = CONTAINER_OF(right_node, vma_region_t, region_tree_node);
        if(regions_mergeable(region, right)) {
            region->length += right->length;
            rb_remove(&address_space->regions_tree, &right->region_tree_node);
            address_space->free_region(right);
        }
    }
    rb_insert(&address_space->regions_tree, &region->region_tree_node);

    rb_node_t* left_node = rb_find(&address_space->regions_tree, region->base, RB_SEARCH_TYPE_NEAREST_LT);
    if(left_node != nullptr) {
        vma_region_t* left = CONTAINER_OF(left_node, vma_region_t, region_tree_node);
        if(regions_mergeable(left, region)) {
            left->length += region->length;
            rb_remove(&address_space->regions_tree, &region->region_tree_node);
            address_space->free_region(region);
            return left;
        }
    }

    return region;
}

static vma_result_t vma_rewrite_common_locked(vma_address_space_t* address_space, void* address, size_t length, vma_rewrite_type_t type, vma_protection_t prot, vma_cache_t cache) {
    uintptr_t current_address = (uintptr_t) address;

    rb_node_t* node = rb_find(&address_space->regions_tree, current_address, RB_SEARCH_TYPE_NEAREST_LTE);
    if(node != nullptr) {
        vma_region_t* split_region = CONTAINER_OF(node, vma_region_t, region_tree_node);
        if(split_region->base + split_region->length > current_address) {
            uintptr_t split_base = current_address;
            size_t split_length = (split_region->base + split_region->length) - split_base;
            if(split_length > length)
                split_length = length;

            switch(type) {
                case VMA_REWRITE_TYPE_DELETE: region_unmap(split_region, split_base, split_length); goto l_no_clone;
                case VMA_REWRITE_TYPE_CACHE:
                    if(split_region->cache == cache)
                        goto l_skip;
                    break;
                case VMA_REWRITE_TYPE_PROTECTION:
                    if(prot_equals(split_region->protection, prot))
                        goto l_skip;
                    break;
            }

            vma_region_t* region = clone_to(address_space->is_user, split_base, split_length, split_region);

        l_no_clone:

            if(split_region->base + split_region->length > split_base + split_length) {
                uintptr_t new_base = split_base + split_length;
                size_t new_length = (split_region->base + split_region->length) - (split_base + split_length);
                rb_insert(&address_space->regions_tree, &clone_to(address_space->is_user, new_base, new_length, split_region)->region_tree_node);
            }

            if(split_base > split_region->base) {
                split_region->length = split_base - split_region->base;
            } else {
                rb_remove(&address_space->regions_tree, &split_region->region_tree_node);
                address_space->free_region(split_region);
            }

            switch(type) {
                case VMA_REWRITE_TYPE_DELETE:     goto l_skip;
                case VMA_REWRITE_TYPE_CACHE:      region->cache = cache; break;
                case VMA_REWRITE_TYPE_PROTECTION: region->protection = prot; break;
            }

            region = vma_region_insert(address_space, region);

            bool is_global = !region->address_space->is_user;
            ptm_rewrite(region->address_space, split_base, split_length, region->protection, region->cache, is_global ? VMA_PRIVILEGE_KERNEL : VMA_PRIVILEGE_USER, is_global);

        l_skip:

            current_address = split_base + split_length;
        }
    }

    while(current_address < ((uintptr_t) address + length)) {
        node = rb_find(&address_space->regions_tree, current_address, RB_SEARCH_TYPE_NEAREST_GTE);
        if(node == nullptr)
            break;

        vma_region_t* split_region = CONTAINER_OF(node, vma_region_t, region_tree_node);

        if(split_region->base >= ((uintptr_t) address + length))
            break;

        current_address = split_region->base + split_region->length;

        size_t split_length = ((uintptr_t) address + length) - split_region->base;
        if(split_length > split_region->length)
            split_length = split_region->length;
        uintptr_t split_base = split_region->base;

        switch(type) {
            case VMA_REWRITE_TYPE_DELETE: region_unmap(split_region, split_region->base, split_length); goto r_no_clone;
            case VMA_REWRITE_TYPE_CACHE:
                if(split_region->cache == cache)
                    goto r_skip;
                break;
            case VMA_REWRITE_TYPE_PROTECTION:
                if(prot_equals(split_region->protection, prot))
                    goto r_skip;
                break;
        }

        vma_region_t* region = clone_to(address_space->is_user, split_base, split_length, split_region);

    r_no_clone:

        if(split_region->length > split_length) {
            uintptr_t new_base = split_base + split_length;
            size_t new_length = split_region->length - split_length;
            rb_insert(&address_space->regions_tree, &clone_to(address_space->is_user, new_base, new_length, split_region)->region_tree_node);
        }
        rb_remove(&address_space->regions_tree, &split_region->region_tree_node);
        address_space->free_region(split_region);

        switch(type) {
            case VMA_REWRITE_TYPE_DELETE:     goto r_skip;
            case VMA_REWRITE_TYPE_CACHE:      region->cache = cache; break;
            case VMA_REWRITE_TYPE_PROTECTION: region->protection = prot; break;
        }

        region = vma_region_insert(address_space, region);

        bool is_global = !region->address_space->is_user;
        ptm_rewrite(region->address_space, split_base, split_length, region->protection, region->cache, is_global ? VMA_PRIVILEGE_KERNEL : VMA_PRIVILEGE_USER, is_global);

    r_skip:
    }
    return VMA_OK;
}

vma_result_t vma_rewrite_common(vma_address_space_t* address_space, void* address, size_t length, vma_rewrite_type_t type, vma_protection_t prot, vma_cache_t cache) {
    if(length == 0)
        return VMA_OK;

    if((uintptr_t) address % PAGE_SIZE_DEFAULT != 0 || length % PAGE_SIZE_DEFAULT != 0)
        VMA_ASSERT(address_space, "address and length must be page aligned (address=%#lx, length=%zu)", (uintptr_t) address, length);
    if(!segment_in_bounds((uintptr_t) address, length, address_space->start, address_space->end))
        VMA_ASSERT(address_space, "range [%#lx, %#lx) is outside the address space", (uintptr_t) address, (uintptr_t) address + length);

    ipl_t ipl = address_space->lock(address_space);
    vma_result_t result = vma_rewrite_common_locked(address_space, address, length, type, prot, cache);
    address_space->unlock(address_space, ipl);
    return result;
}

vma_result_t vma_map_common(
    vma_address_space_t* address_space,
    void* hint,
    size_t length,
    size_t align,
    vma_protection_t prot,
    vma_cache_t cache,
    vma_flags_t flags,
    vma_region_type_t type,
    uintptr_t direct_physical_address,
    vfs_page_cache_object_t* file_object,
    size_t file_offset,
    void** out_address
) {
    assert(address_space != nullptr);

    uintptr_t address = (uintptr_t) hint;
    if(!IS_POWER_OF_TWO(align) || align % PAGE_SIZE_DEFAULT != 0)
        VMA_ASSERT(address_space, "alignment must be a power of two and a multiple of the page size (%zu)", align);
    if((flags & VMA_FLAG_FIXED) && address % align != 0)
        VMA_ASSERT(address_space, "hint must be aligned to the requested alignment (%zu) when VMA_FLAG_FIXED is set", align);
    if(length == 0 || length % PAGE_SIZE_DEFAULT != 0)
        VMA_ASSERT(address_space, "length must be non-zero and page aligned (%zu)", length);
    if(address % align != 0) {
        address = ALIGN_UP(address, align);
    }

    if(flags & VMA_FLAG_FIXED) {
        if(!segment_in_bounds(address, length, address_space->start, address_space->end))
            VMA_ASSERT(address_space, "mapping [%#lx, %#lx) is outside the address space", address, address + length);
    }

    vma_region_t* region = address_space->allocate_region();
    ipl_t ipl = address_space->lock(address_space);

    if(flags & VMA_FLAG_FIXED) {
        vma_result_t rewrite_result = vma_rewrite_common_locked(address_space, (void*) address, length, VMA_REWRITE_TYPE_DELETE, (vma_protection_t) {}, VMA_CACHE_NORMAL);
        if(rewrite_result != VMA_OK) {
            address_space->free_region(region);
            address_space->unlock(address_space, ipl);
            return rewrite_result;
        }
    }

    if(!(flags & VMA_FLAG_FIXED)) {
        bool result = vma_find_hole(address_space, address, length, align, &address);
        if(!result) {
            address_space->free_region(region);
            address_space->unlock(address_space, ipl);
            return VMA_ERR_NOMEM;
        }
    }

    if(!segment_in_bounds(address, length, address_space->start, address_space->end))
        VMA_ASSERT(address_space, "mapping [%#lx, %#lx) is outside the address space", address, address + length);
    assert(address % align == 0 && length % PAGE_SIZE_DEFAULT == 0);

    region->address_space = address_space;
    region->type = type;
    region->base = address;
    region->length = length;
    region->protection = prot;
    region->cache = cache;
    region->dynamically_backed = (flags & VMA_FLAG_DYNAMICALLY_BACKED) != 0;
    region->shared = (flags & VMA_FLAG_SHARED) != 0;
    region->no_pagedb = (flags & VMA_FLAG_NO_PAGEDB) != 0;

    switch(region->type) {
        case VMA_REGION_TYPE_ANON: region->type_data.anon.back_zeroed = (flags & VMA_FLAG_ZERO) != 0; break;
        case VMA_REGION_TYPE_DIRECT:
            assert(direct_physical_address % PAGE_SIZE_DEFAULT == 0);
            region->type_data.direct.physical_address = direct_physical_address;
            break;
        case VMA_REGION_TYPE_FILE:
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
            address_space->free_region(region);
            address_space->unlock(address_space, ipl);
            return VMA_ERR_NOMEM;
        }
    }

    vma_region_insert(address_space, region);
    address_space->unlock(address_space, ipl);
    *out_address = (void*) address;
    return VMA_OK;
}

/// @brief Unmaps the tail of every file region of `object` in one address space, starting at the page aligned file offset `offset`
static void unmap_object_in_address_space(vma_address_space_t* address_space, vfs_page_cache_object_t* object, size_t offset) {
    if(address_space == nullptr)
        return;

    ipl_t ipl = address_space->lock(address_space);

    rb_node_t* node = rb_find_first(&address_space->regions_tree);
    while(node != nullptr) {
        vma_region_t* region = CONTAINER_OF(node, vma_region_t, region_tree_node);
        node = rb_find_next(&address_space->regions_tree, node);

        if(region->type != VMA_REGION_TYPE_FILE || region->type_data.file.object != object)
            continue;

        size_t region_start = region->type_data.file.offset;
        size_t region_end = region_start + region->length;
        if(region_end <= offset)
            continue;

        size_t unmap_start = math_max(region_start, offset);
        uintptr_t vaddr = region->base + (unmap_start - region_start);
        region_unmap(region, vaddr, region_end - unmap_start);
    }

    address_space->unlock(address_space, ipl);
}

void vma_unmap_file_range(vfs_page_cache_object_t* object, size_t offset) {
    if(object == nullptr)
        return;

    assert(offset % PAGE_SIZE_DEFAULT == 0);

    /// An address space lock can sleep, so we must not hold the process list lock while taking it
    size_t count = 0;
    size_t capacity = 8;
    process_t** processes = heap_alloc(capacity * sizeof(process_t*));
    if(processes == nullptr) {
        return;
    }

    ipl_t ipl = spinlock_acquire(&g_process_list_lock);
    LIST_FOR_EACH(&g_process_list, node) {
        process_t* process = CONTAINER_OF(node, process_t, list_node_global);
        process_t* ref = process_try_ref(process);
        if(ref == nullptr) {
            continue;
        }

        if(count == capacity) {
            process_t** grown = heap_realloc(processes, capacity * sizeof(process_t*), capacity * 2 * sizeof(process_t*));
            if(grown == nullptr) {
                process_deref(ref);
                break;
            }
            processes = grown;
            capacity *= 2;
        }

        processes[count++] = ref;
    }
    spinlock_release(&g_process_list_lock, ipl);

    for(size_t i = 0; i < count; i++) {
        unmap_object_in_address_space(processes[i]->address_space, object, offset);
        process_deref(processes[i]);
    }

    heap_free(processes, capacity * sizeof(process_t*));
}


rb_tree_t vma_create_regions() {
    return ((rb_tree_t) { .value_of_node = vma_value_of_node, .root = nullptr });
}

[[gnu::always_inline]] static inline bool address_in_segment(virt_addr_t address, virt_addr_t base, size_t length) {
    return (address >= base && address < (base + length));
}

static vma_region_t* addr_to_region(vma_address_space_t* address_space, uintptr_t address) {
    if(!address_in_bounds(address, address_space->start, address_space->end))
        return nullptr;

    rb_node_t* node = rb_find(&address_space->regions_tree, address, RB_SEARCH_TYPE_NEAREST_LTE);
    if(node == nullptr)
        return nullptr;

    vma_region_t* region = CONTAINER_OF(node, vma_region_t, region_tree_node);
    if(!address_in_segment(address, region->base, region->length))
        return nullptr;

    return region;
}

bool vma_get_protection(vma_address_space_t* address_space, uintptr_t address, vma_protection_t* out_protection) {
    if(address_space == nullptr || out_protection == nullptr)
        return false;

    vma_region_t* region = addr_to_region(address_space, address);
    if(region == nullptr)
        return false;

    *out_protection = region->protection;
    return true;
}

/// @brief Resolves the file byte offset a virtual address maps to, reporting a bus error when it is past the end of the file
static bool file_offset_of(vma_region_t* region, uintptr_t vaddr, uint64_t* out_index, vma_fault_result_t* out_result) {
    uintptr_t page_address = MATH_FLOOR(vaddr, PAGE_SIZE_DEFAULT);
    size_t offset = region->type_data.file.offset + (page_address - region->base);

    if(offset >= region->type_data.file.object->size) {
        *out_result = VMA_FAULT_FILE;
        return false;
    }

    *out_index = offset / PAGE_SIZE_DEFAULT;
    return true;
}

/// @brief Maps the page cache page backing a file region at `vaddr`
static vma_fault_result_t file_map_cache_page(vma_region_t* region, uintptr_t vaddr, vma_protection_t prot, bool mark_dirty) {
    uintptr_t page_address = MATH_FLOOR(vaddr, PAGE_SIZE_DEFAULT);

    uint64_t index;
    vma_fault_result_t result;
    if(!file_offset_of(region, vaddr, &index, &result))
        return result;

    page_cache_page_t* cache_page = page_cache_get(region->type_data.file.object, index);
    if(cache_page == nullptr)
        return VMA_FAULT_UNRESOLVED;

    bool is_global = !region->address_space->is_user;
    bool mapped = ptm_map(region->address_space, page_address, cache_page->physical, PAGE_SIZE_DEFAULT, prot, region->cache, is_global ? VMA_PRIVILEGE_KERNEL : VMA_PRIVILEGE_USER, is_global, false);

    if(mapped && mark_dirty)
        page_cache_mark_dirty(cache_page);

    page_cache_put(cache_page);
    return mapped ? VMA_FAULT_RESOLVED : VMA_FAULT_UNRESOLVED;
}

/// @brief Handles a write fault on a private writable file mapping by copying the page
static vma_fault_result_t file_cow_fault(vma_region_t* region, uintptr_t vaddr) {
    uintptr_t page_address = MATH_FLOOR(vaddr, PAGE_SIZE_DEFAULT);

    uint64_t index;
    vma_fault_result_t result;
    if(!file_offset_of(region, vaddr, &index, &result))
        return result;

    page_cache_page_t* cache_page = page_cache_get(region->type_data.file.object, index);
    if(cache_page == nullptr)
        return VMA_FAULT_UNRESOLVED;

    uintptr_t new_physical = pmm_alloc_page(PMM_FLAG_NONE);
    if(new_physical == 0) {
        page_cache_put(cache_page);
        return VMA_FAULT_UNRESOLVED;
    }

    memory_copy((void*) PTM_TO_HHDM(new_physical), (void*) PTM_TO_HHDM(cache_page->physical), PAGE_SIZE_DEFAULT);
    page_cache_put(cache_page);

    bool is_global = !region->address_space->is_user;
    ptm_unmap(region->address_space, page_address, PAGE_SIZE_DEFAULT, region->no_pagedb);
    if(!ptm_map(region->address_space, page_address, new_physical, PAGE_SIZE_DEFAULT, region->protection, region->cache, is_global ? VMA_PRIVILEGE_KERNEL : VMA_PRIVILEGE_USER, is_global, false)) {
        pmm_free_page(new_physical);
        return VMA_FAULT_UNRESOLVED;
    }

    return VMA_FAULT_RESOLVED;
}

vma_fault_result_t vma_fix_page(vma_address_space_t* address_space, vma_fault_reason_t reason, uintptr_t vaddr) {
    if(reason == VMA_FAULT_UKKNOWN) {
        return VMA_FAULT_UNRESOLVED;
    }

    vma_region_t* region = addr_to_region(address_space, vaddr);
    if(region == nullptr)
        return VMA_FAULT_UNRESOLVED;

    if(region->type == VMA_REGION_TYPE_FILE) {
        if(reason == VMA_FAULT_NOT_PRESENT) {
            /// The first access to a file page is always read-only, even when the mapping is writable
            vma_protection_t prot = region->protection;
            prot.write = false;
            return file_map_cache_page(region, vaddr, prot, false);
        }

        if(reason == VMA_FAULT_WRITE_TO_RO) {
            if(!region->protection.write)
                return VMA_FAULT_UNRESOLVED;
            if(region->shared)
                return file_map_cache_page(region, vaddr, region->protection, true);
            return file_cow_fault(region, vaddr);
        }

        return VMA_FAULT_UNRESOLVED;
    }

    if(reason == VMA_FAULT_NOT_PRESENT) {
        if(!region->dynamically_backed)
            return VMA_FAULT_UNRESOLVED;
        return region_map(region, MATH_FLOOR(vaddr, PAGE_SIZE_DEFAULT), PAGE_SIZE_DEFAULT) ? VMA_FAULT_RESOLVED : VMA_FAULT_UNRESOLVED;
    }

    if(reason == VMA_FAULT_WRITE_TO_RO) {
        if(!region->protection.write)
            return VMA_FAULT_UNRESOLVED;
        bool is_global = !region->address_space->is_user;

        if(region->shared)
            return ptm_rewrite(region->address_space, MATH_FLOOR(vaddr, PAGE_SIZE_DEFAULT), PAGE_SIZE_DEFAULT, region->protection, region->cache, is_global ? VMA_PRIVILEGE_KERNEL : VMA_PRIVILEGE_USER, is_global) ? VMA_FAULT_RESOLVED
                                                                                                                                                                                                                    : VMA_FAULT_UNRESOLVED;
        return ptm_cow_fault(region->address_space, MATH_FLOOR(vaddr, PAGE_SIZE_DEFAULT), region->protection, region->cache, is_global) ? VMA_FAULT_RESOLVED : VMA_FAULT_UNRESOLVED;
    }

    ASSERT_UNREACHABLE();
}

bool vma_handle_page_fault(uintptr_t address, vma_fault_reason_t fault) {
    thread_t* thread = &CPU_LOCAL_GET_CURRENT_THREAD()->common;
    if(thread->process == nullptr || thread->process->address_space == nullptr)
        return false;

    vma_address_space_t* address_space = thread->process->address_space;
    if(address_space->fix_page == nullptr)
        return false;

    assert(!thread->vma_fault.pending && "vm: page fault while another fault is pending");
    thread->vma_fault.pending = true;
    thread->vma_fault.reason = fault;
    thread->vma_fault.address = address;
    return true;
}

static bool memory_exists(vma_address_space_t* address_space, uintptr_t address, size_t length) {
    if(!segment_in_bounds(address, length, address_space->start, address_space->end))
        return false;

    uintptr_t top = address + length;
    while(top > address) {
        rb_node_t* node = rb_find(&address_space->regions_tree, top, RB_SEARCH_TYPE_NEAREST_LT);
        if(node == nullptr)
            return false;

        vma_region_t* region = CONTAINER_OF(node, vma_region_t, region_tree_node);
        if(region->base + region->length < top)
            return false;

        top = region->base;
    }
    return true;
}

bool vma_validate_buffer(vma_address_space_t* target_as, virt_addr_t buf, size_t count) {
    if(target_as == nullptr || target_as->fix_page == nullptr || !memory_exists(target_as, buf, count))
        return false;

    for(virt_addr_t i = buf; i < buf + count; i += PAGE_SIZE_DEFAULT) {
        phys_addr_t phys;
        if(!ptm_physical(target_as, i, &phys) && target_as->fix_page(target_as, VMA_FAULT_NOT_PRESENT, i) != VMA_FAULT_RESOLVED)
            return false;
    }

    return true;
}

size_t vma_copy_to(vma_address_space_t* dest_as, uintptr_t dest_addr, const void* src, size_t count) {
    if(dest_as == nullptr || dest_as->fix_page == nullptr || !memory_exists(dest_as, dest_addr, count))
        return 0;

    size_t i = 0;
    uintptr_t src_ptr = (uintptr_t) src;
    while(i < count) {
        size_t offset = (dest_addr + i) % PAGE_SIZE_DEFAULT;
        uintptr_t phys;
        if(!ptm_physical(dest_as, dest_addr + i, &phys)) {
            if(dest_as->fix_page(dest_as, VMA_FAULT_NOT_PRESENT, dest_addr + i) != VMA_FAULT_RESOLVED)
                return i;
            bool success = ptm_physical(dest_as, dest_addr + i, &phys);
            assert(success);
        }

        size_t len = MATH_MIN(count - i, PAGE_SIZE_DEFAULT - offset);
        memory_copy((void*) PTM_TO_HHDM(phys), (void*) src_ptr, len);
        i += len;
        src_ptr += len;
    }
    return i;
}

size_t vma_copy_from(void* dest, vma_address_space_t* src_as, uintptr_t src_addr, size_t count) {
    if(src_as == nullptr || src_as->fix_page == nullptr || !memory_exists(src_as, src_addr, count))
        return 0;

    size_t i = 0;
    uintptr_t dest_ptr = (uintptr_t) dest;
    while(i < count) {
        size_t offset = (src_addr + i) % PAGE_SIZE_DEFAULT;
        uintptr_t phys;
        if(!ptm_physical(src_as, src_addr + i, &phys)) {
            if(src_as->fix_page(src_as, VMA_FAULT_NOT_PRESENT, src_addr + i) != VMA_FAULT_RESOLVED)
                return i;
            bool success = ptm_physical(src_as, src_addr + i, &phys);
            assert(success);
        }

        size_t len = MATH_MIN(count - i, PAGE_SIZE_DEFAULT - offset);
        memory_copy((void*) dest_ptr, (void*) PTM_TO_HHDM(phys), len);
        i += len;
        dest_ptr += len;
    }
    return i;
}
