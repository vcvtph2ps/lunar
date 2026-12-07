/// UserMode Virtual Memory implementation
#pragma once
#include <common/assert.h>
#include <common/sync/lock.h>
#include <common/sync/spinlock.h>
#include <lib/list.h>
#include <lib/rb.h>
#include <lib/types.h>
#include <memory/vmk.h>
#include <stddef.h>

typedef struct {
    vma_address_space_t address_space;
    lock_t lock;
    lock_t ptm_lock;
} vmu_address_space_t;

/**
 * @brief Creates a new, empty, User address space
 */
vma_address_space_t* vmu_new();

/**
 * @brief Maps a new region of memory into the given address space, returning the base virtual address of the new mapping. If hint is not VMA_NO_HINT, the kernel will attempt to place the mapping at the given virtual address, but may choose a
 * different address if that one is unavailable or if VMA_FLAG_FIXED is not set
 * @param hint The desired page aligned virtual address to place the mapping at, or VMA_NO_HINT to allow the kernel to choose the virtual address freely
 * @param length The length of the mapping, in bytes. Must be greater than 0 and page-aligned
 * @param prot The desired protection flags. File mappings are currently read-only
 * @param cache The desired caching behavior for the mapping
 * @param flags Additional flags for the mapping. See VMA_FLAG_* constants for possible values
 * @param out_address Set to the base virtual address of the new mapping on VMA_OK
 * @return VMA_OK on success, VMA_ERR_INVAL for invalid arguments, or VMA_ERR_NOMEM if no virtual address space is available
 */
vma_result_t vmu_map_anon(vma_address_space_t* address_space, void* hint, size_t length, vma_protection_t prot, vma_cache_t cache, vma_flags_t flags, void** out_address);

/**
 * @brief Same as vma_map_anon, but allows specifying an alignment for the mapping. The kernel will attempt to place the mapping at a virtual address that is a multiple of align, but may choose a different aligned address if that one is unavailable
 * or if VMA_FLAG_FIXED is not set
 * @param hint The desired page aligned virtual address to place the mapping at, or VMA_NO_HINT to allow the kernel to choose the virtual address freely
 * @param length The length of the mapping, in bytes. Must be greater than 0 and page-aligned
 * @param align The desired alignment for the mapping, in bytes. Must be a power of two and at least the page size
 * @param prot The desired protection flags. File mappings are currently read-only
 * @param cache The desired caching behavior for the mapping
 * @param flags Additional flags for the mapping. See VMA_FLAG_* constants for possible values
 * @param out_address Set to the base virtual address of the new mapping on VMA_OK
 * @return VMA_OK on success, VMA_ERR_INVAL for invalid arguments, or VMA_ERR_NOMEM if no virtual address space is available
 */
vma_result_t vmu_map_anon_aligned(vma_address_space_t* address_space, void* hint, size_t length, size_t align, vma_protection_t prot, vma_cache_t cache, vma_flags_t flags, void** out_address);

/**
 * @brief Maps a physical address directly to a virtual allocation. The kernel will attempt to place the mapping at a virtual address that is a multiple of align, but may choose a different aligned address if that one is unavailable or
 * if VMA_FLAG_FIXED is not set
 * @param hint The desired page aligned virtual address to place the mapping at, or VMA_NO_HINT to allow the kernel to choose the virtual address freely
 * @param length The length of the mapping, in bytes. Must be greater than 0
 * @param prot The desired protection flags. File mappings are currently read-only
 * @param cache The desired caching behavior for the mapping
 * @param physical_address The physical address to map. Must be page-aligned
 * @param flags Additional flags for the mapping. See VMA_FLAG_* constants for possible values
 * @param out_address Set to the base virtual address of the new mapping on VMA_OK
 * @return VMA_OK on success, VMA_ERR_INVAL for invalid arguments, or VMA_ERR_NOMEM if no virtual address space is available
 */
vma_result_t vmu_map_direct(vma_address_space_t* address_space, void* hint, size_t length, vma_protection_t prot, vma_cache_t cache, uintptr_t physical_address, vma_flags_t flags, void** out_address);

/**
 * @brief Maps a file's contents into an address space, backed on demand by the page cache
 * @param address_space The address space to map into
 * @param hint The desired page aligned virtual address to place the mapping at, or VMA_NO_HINT to allow the kernel to choose the virtual address freely
 * @param length The length of the mapping, in bytes. Must be page-aligned
 * @param prot The desired protection flags. File mappings are currently read-only
 * @param cache The desired caching behavior for the mapping
 * @param flags Additional flags. VMA_FLAG_DYNAMICALLY_BACKED is implied
 * @param object The page cache object backing the file
 * @param offset The byte offset into the object that the mapping starts at. Must be page-aligned
 * @param out_address Set to the base virtual address of the new mapping on VMA_OK
 * @return VMA_OK on success, VMA_ERR_INVAL for invalid arguments, or VMA_ERR_NOMEM if no virtual address space is available
 */
vma_result_t vmu_map_file(vma_address_space_t* address_space, void* hint, size_t length, vma_protection_t prot, vma_cache_t cache, vma_flags_t flags, vfs_page_cache_object_t* object, size_t offset, void** out_address);

/**
 * @brief Unmaps a region of memory previously mapped into the given address space. The region to unmap is specified by the starting virtual address and length, and must be fully contained within an existing mapping in the address space
 * @param address The starting virtual address of the region to unmap. Must be page-aligned and within the address space
 * @param length The length of the region to unmap, in bytes. Must be greater than 0, page-aligned, and the region specified by address and length must be fully contained within an existing mapping in the address space
 * @return VMA_OK on success or VMA_ERR_INVAL for invalid arguments
 */
vma_result_t vmu_unmap(vma_address_space_t* address_space, void* address, size_t length);

/**
 * @brief Changes the protection flags of an existing mapping in the given address space. The region to change is specified by the starting virtual address and length, and must be fully contained within an existing mapping in the address space
 * @param address The starting virtual address of the region to change. Must be page-aligned
 * @param length The length of the region to change, in bytes. Must be greater than 0, page-aligned, and the region specified by address and length must be fully contained within an existing mapping in the address space
 * @param prot The new protection flags for the mapping
 * @return VMA_OK on success or VMA_ERR_INVAL for invalid arguments
 */
vma_result_t vmu_rewrite_prot(vma_address_space_t* address_space, void* address, size_t length, vma_protection_t prot);

/**
 * @brief Changes the cache flags of an existing mapping in the given address space. The region to change is specified by the starting virtual address and length, and must be fully contained within an existing mapping in the address space
 * @param address The starting virtual address of the region to change. Must be page-aligned
 * @param length The length of the region to change, in bytes. Must be greater than 0, page-aligned, and the region specified by address and length must be fully contained within an existing mapping in the address space
 * @param cache The new cache flags for the mapping
 * @return VMA_OK on success or VMA_ERR_INVAL for invalid arguments
 */
vma_result_t vmu_rewrite_cache(vma_address_space_t* address_space, void* address, size_t length, vma_cache_t cache);

/**
 * @brief Process any pending vm faults for the current thread
 */
void vmu_fault_process_pending();

/**
 * @brief Create a clone of a target address space
 */
vma_address_space_t* vmu_fork(vma_address_space_t* parent_address_space);

/**
 * @brief Tears down an address space, unmapping every region, freeing the underlying physical memory and page tables, and finally the address space object itself
 * @param address_space The address space to destroy. It must not be the global kernel address space and must not be in use by any thread
 */
void vmu_address_space_destroy(vma_address_space_t* address_space);
