#pragma once
#include <common/assert.h>
#include <common/sync/lock.h>
#include <common/sync/spinlock.h>
#include <lib/list.h>
#include <lib/math.h>
#include <lib/rb.h>
#include <lib/types.h>
#include <stddef.h>

typedef struct vfs_page_cache_object vfs_page_cache_object_t; // NOLINT

typedef enum {
    VMA_REGION_TYPE_ANON,
    VMA_REGION_TYPE_DIRECT,
    VMA_REGION_TYPE_FILE
} vma_region_type_t;

typedef enum {
    VMA_FAULT_UKKNOWN = 0,
    VMA_FAULT_NOT_PRESENT,
    VMA_FAULT_WRITE_TO_RO
} vma_fault_reason_t;

/// @brief The outcome of trying to resolve a page fault
typedef enum {
    /// The fault was resolved, the faulting access can be retried.
    VMA_FAULT_RESOLVED,
    /// The fault could not be resolved for a generic reason
    VMA_FAULT_UNRESOLVED,
    /// The access was to a file backed page past the end of the file
    VMA_FAULT_FILE
} vma_fault_result_t;

/// @brief Convert a vma fault reason into a string
static inline const char* vma_fault_reason_to_string(vma_fault_reason_t reason) {
    switch(reason) {
        case VMA_FAULT_UKKNOWN:     return "VMA_FAULT_UKKNOWN";
        case VMA_FAULT_NOT_PRESENT: return "VMA_FAULT_NOT_PRESENT";
        case VMA_FAULT_WRITE_TO_RO: return "VMA_FAULT_WRITE_TO_RO";
        default:                    ASSERT_UNREACHABLE();
    }
}

typedef struct {
    bool read    : 1;
    bool write   : 1;
    bool execute : 1;
} vma_protection_t;

#define VMA_PROT_NO_ACCESS ((vma_protection_t) { .read = 0, .write = 0, .execute = 0 })
#define VMA_PROT_RO ((vma_protection_t) { .read = 1, .write = 0, .execute = 0 })
#define VMA_PROT_RW ((vma_protection_t) { .read = 1, .write = 1, .execute = 0 })
#define VMA_PROT_RX ((vma_protection_t) { .read = 1, .write = 0, .execute = 1 })
#define VMA_PROT_RWX ((vma_protection_t) { .read = 1, .write = 1, .execute = 1 })

typedef enum {
    VMA_PRIVILEGE_KERNEL,
    VMA_PRIVILEGE_USER,
} vma_privilege_t;

typedef enum {
    VMA_CACHE_NORMAL,
    VMA_CACHE_DISABLE,
    VMA_CACHE_WRITE_THROUGH,
    VMA_CACHE_WRITE_COMBINE
} vma_cache_t;

#define VMA_FLAG_NONE 0
#define VMA_FLAG_FIXED (1 << 1)
#define VMA_FLAG_DYNAMICALLY_BACKED (1 << 2)
#define VMA_FLAG_NO_PAGEDB (1 << 3) /* don't track this mapping in the pagedb (e.g. device memory, kernel direct maps) */
#define VMA_FLAG_SHARED (1 << 4)
#define VMA_FLAG_ZERO (1 << 10) /* only applies to anonymous mappings */

typedef uint64_t vma_flags_t;

#define VMA_NO_HINT 0

/// @brief Outcome of a VM mapping / rewrite operation
typedef enum {
    VMA_OK = 0,
    /// The arguments were invalid (bad address, length, alignment, or flags)
    VMA_ERR_INVAL,
    /// No suitable virtual address hole or physical memory was available
    VMA_ERR_NOMEM,
} vma_result_t;

typedef struct vma_address_space vma_address_space_t;

typedef struct {
    vma_address_space_t* address_space;

    uintptr_t base;
    size_t length;

    vma_region_type_t type;
    vma_cache_t cache;

    vma_protection_t protection;
    bool dynamically_backed : 1;
    bool shared             : 1;
    bool no_pagedb          : 1;

    rb_node_t region_tree_node;
    list_node_t region_cache_node;

    union {
        struct {
            bool back_zeroed;
        } anon;
        struct {
            uintptr_t physical_address;
        } direct;
        struct {
            vfs_page_cache_object_t* object;
            size_t offset;
        } file;
    } type_data;
} vma_region_t;

typedef struct vma_ptm vma_ptm_t;

typedef ipl_t (*vma_ptm_lock_callback)(vma_ptm_t* ptm);
typedef void (*vma_ptm_unlock_callback)(vma_ptm_t* ptm, ipl_t previous_ipl);
typedef bool (*vma_ptm_is_locked_callback)(vma_ptm_t* ptm);

struct vma_ptm {
    vma_ptm_lock_callback lock;
    vma_ptm_unlock_callback unlock;
    vma_ptm_is_locked_callback is_locked;

    phys_addr_t top_level_page_table;
};

typedef ipl_t (*vma_lock_callback)(vma_address_space_t* as);
typedef void (*vma_unlock_callback)(vma_address_space_t* as, ipl_t previous_ipl);
typedef bool (*vma_is_locked_callback)(vma_address_space_t* as);
typedef vma_region_t* (*vma_allocate_region_callback)();
typedef void (*vma_free_region_callback)(vma_region_t* region);
typedef vma_fault_result_t (*vma_fix_page_callback)(vma_address_space_t* as, vma_fault_reason_t reason, uintptr_t vaddr);

struct vma_address_space {
    vma_lock_callback lock;
    vma_unlock_callback unlock;
    vma_is_locked_callback is_locked;
    vma_allocate_region_callback allocate_region;
    vma_free_region_callback free_region;
    vma_fix_page_callback fix_page;

    bool is_user;
    vma_ptm_t ptm;

    virt_addr_t start, end;
    rb_tree_t regions_tree;
};

typedef enum {
    VMA_REWRITE_TYPE_DELETE,
    VMA_REWRITE_TYPE_PROTECTION,
    VMA_REWRITE_TYPE_CACHE
} vma_rewrite_type_t;

/**
 * @brief Maps a new region into an address space using the common VM mapping path
 * @param address_space The address space to map into
 * @param hint Desired page aligned virtual address, or VMA_NO_HINT to let the VM choose. With VMA_FLAG_FIXED, this must be aligned to `align`
 * @param length Length of the mapping in bytes. Must be non zero and page aligned
 * @param align Required virtual address alignment in bytes. Must be a power of two and a multiple of PAGE_SIZE_DEFAULT
 * @param prot Protection flags for the mapping
 * @param cache Cache flags for the mapping
 * @param flags Mapping flags. VMA_FLAG_FIXED replaces any existing mappings in the range, VMA_FLAG_DYNAMICALLY_BACKED defers page population until fault/use, VMA_FLAG_ZERO zeroes anonymous pages, VMA_FLAG_NO_PAGEDB disables pagedb tracking,
 * VMA_FLAG_SHARED marks the mapping as shared
 * @param type Region type, anonymous, direct physical, or file backed
 * @param direct_physical_address Page aligned physical base for VMA_REGION_TYPE_DIRECT mappings, ignored for other types
 * @param file_object Page cache object backing a VMA_REGION_TYPE_FILE mapping, must be non-null for file mappings
 * @param file_offset Page aligned byte offset into `file_object` for a VMA_REGION_TYPE_FILE mapping
 * @param out_address Set to the base virtual address of the mapped region on VMA_OK
 * @return VMA_OK on success, VMA_ERR_INVAL for invalid arguments, or VMA_ERR_NOMEM if a suitable hole could not be found or eager population failed
 * @note File mappings are always treated as dynamically backed, Non dynamically backed mappings are populated immediately, on population failure the region is freed and VMA_ERR_NOMEM is returned
 */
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
);

/**
 * @brief Rewrites an existing mapped range in an address space
 * @param address_space The address space containing the range
 * @param address Page aligned start of the range to rewrite
 * @param length Length of the range in bytes. Must be page aligned, length 0 is a no-op
 * @param type Rewrite operation: VMA_REWRITE_TYPE_DELETE unmaps the range, VMA_REWRITE_TYPE_PROTECTION changes protection, VMA_REWRITE_TYPE_CACHE changes cache policy
 * @param prot New protection flags, used when `type` is VMA_REWRITE_TYPE_PROTECTION
 * @param cache New cache policy, used when `type` is VMA_REWRITE_TYPE_CACHE
 * @return VMA_OK on success or VMA_ERR_INVAL for invalid arguments (out of bounds / unaligned)
 * @note The range must be within the address space bounds. Overlapping regions are split as needed, affected mappings are updated / unmapped, and compatible adjacent regions may be merged back together
 */
vma_result_t vma_rewrite_common(vma_address_space_t* address_space, void* address, size_t length, vma_rewrite_type_t type, vma_protection_t prot, vma_cache_t cache);

/**
 * @brief Unmaps every file-backed page of the given page cache object that lies at or past `offset`, in every user address space
 * @param object The page cache object backing the file
 * @param offset The page-aligned file offset from which mappings should be dropped
 * @note Used on truncate: pages wholly past the new end of the file are unmapped so their frames stop pinning
 * the cache. A subsequent access faults and, because the page is now out of range, the fault fails
 */
void vma_unmap_file_range(vfs_page_cache_object_t* object, size_t offset);

/**
 * @brief Resolves a page fault against the regions of an address space
 * @param address_space The address space the fault occurred in
 * @param reason Why the fault occurred
 * @param vaddr The faulting virtual address
 * @return VMA_FAULT_RESOLVED if the fault was handled, otherwise why it could not be, so the caller can pick the right signal
 * @note This is the generic region-backed implementation. Owners install it as the address space's `fix_page` callback when their regions can be populated on demand.
 */
vma_fault_result_t vma_fix_page(vma_address_space_t* address_space, vma_fault_reason_t reason, uintptr_t vaddr);

/**
 * @brief Records a page fault for the current user thread so it can be resolved before returning to userspace
 * @param address The faulting virtual address
 * @param fault Why the fault occurred
 * @return true if the fault was recorded, false if it cannot be handled (unknown reason, kernel thread, or an address space without a fault handler)
 */
bool vma_handle_page_fault(uintptr_t address, vma_fault_reason_t fault);

/**
 * @brief Copies data from the global address space into the specified address space, resolving faults as needed
 * @param dest_as The address space to copy into
 * @param dest_addr The virtual address in dest_as to copy into
 * @param src The source buffer in the global address space to copy from
 * @param count The number of bytes to copy
 * @return The number of bytes successfully copied. This may be less than count if a fault could not be resolved
 */
size_t vma_copy_to(vma_address_space_t* dest_as, uintptr_t dest_addr, const void* src, size_t count);

/**
 * @brief Copies data to the global address space from the specified address space, resolving faults as needed
 * @param dest The destination buffer in the global address space to copy into
 * @param src_as The address space to copy from
 * @param src_addr The virtual address in src_as to copy from
 * @param count The number of bytes to copy
 * @return The number of bytes successfully copied. This may be less than count if a fault could not be resolved
 */
size_t vma_copy_from(void* dest, vma_address_space_t* src_as, uintptr_t src_addr, size_t count);

/**
 * @brief Validates that the given buffer is a readable mapping of the specified size in the given address space
 * @param target_as The address space to validate against
 * @param buf The virtual address of the start of the buffer
 * @param count The size of the buffer in bytes
 */
bool vma_validate_buffer(vma_address_space_t* target_as, virt_addr_t buf, size_t count);

/**
 * @brief Looks up the protection flags of the region containing a virtual address
 * @param address_space The address space to query
 * @param address The virtual address to look up
 * @param out_protection Set to the region's protection flags on success
 * @return true if a region covering @p address exists, false otherwise
 */
bool vma_get_protection(vma_address_space_t* address_space, uintptr_t address, vma_protection_t* out_protection);

/**
 * @brief Creates and initializes a new rb tree to be used for managing vma_region_t structures in an address space
 * @return A new rb_tree_t instance that is ready to be used for managing vma_region_t structures in an address space
 */
rb_tree_t vma_create_regions();

/**
 * @brief Find a hole (free space) in an address space satisfying the given alignment
 * @param align Required alignment (must be a power of two and a multiple of PAGE_SIZE_DEFAULT)
 * @return true = hole found, false = not found
 * @note Prefers a hole aligned to 2MB or 1GB so the ptm and use large mappings
 * @warning Assumes address space lock is acquired
 */
bool vma_find_hole(vma_address_space_t* address_space, uintptr_t address, size_t length, size_t align, uintptr_t* hole);

/**
 * @brief Inserts a region into an address space and merges it with adjacent compatible regions
 * @param address_space The address space to insert the region into
 * @param region The fully initialized region to insert. Its base, length, type, protection, cache, flags, and type-specific data must already be set
 * @return The region representing the inserted range after merging. This may be `region`, or an adjacent region it was merged into
 * @note Adjacent regions are merged when their type, protection, cache, backing flags, and type specific backing continuity make them representable as one region
 * @warning Assumes the address space lock is acquired
 */
vma_region_t* vma_region_insert(vma_address_space_t* address_space, vma_region_t* region);
