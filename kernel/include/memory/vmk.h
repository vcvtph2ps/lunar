/// KernelMode Virtual Memory implementation
#pragma once
#include <common/assert.h>
#include <common/sync/spinlock.h>
#include <lib/list.h>
#include <lib/rb.h>
#include <lib/types.h>
#include <memory/vma.h>
#include <stddef.h>

/**
 * @brief Initializes kernel vm regions
 */
void vmk_init();

/**
 * @brief Maps a new region of memory into the given address space, returning the base virtual address of the new mapping. If hint is not VMA_NO_HINT, the kernel will attempt to place the mapping at the given virtual address, but may choose a
 * different address if that one is unavailable or if VMA_FLAG_FIXED is not set
 * @param hint The desired page aligned virtual address to place the mapping at, or VMA_NO_HINT to allow the kernel to choose the virtual address freely
 * @param length The length of the mapping, in bytes. Must be greater than 0 and page-aligned
 * @param prot The desired protection flags. File mappings are currently read-only
 * @param cache The desired caching behavior for the mapping
 * @param flags Additional flags for the mapping. See VMA_FLAG_* constants for possible values
 * @return The base virtual address of the new mapping, or NULL if the mapping failed (e.g. due to invalid parameters or lack of available virtual address space). Note that the kernel may choose a different virtual address than the one specified by
 */
void* vmk_map_anon(void* hint, size_t length, vma_protection_t prot, vma_cache_t cache, vma_flags_t flags);

/**
 * @brief Same as vma_map_anon, but allows specifying an alignment for the mapping. The kernel will attempt to place the mapping at a virtual address that is a multiple of align, but may choose a different aligned address if that one is unavailable
 * or if VMA_FLAG_FIXED is not set
 * @param hint The desired page aligned virtual address to place the mapping at, or VMA_NO_HINT to allow the kernel to choose the virtual address freely
 * @param length The length of the mapping, in bytes. Must be greater than 0 and page-aligned
 * @param align The desired alignment for the mapping, in bytes. Must be a power of two and at least the page size
 * @param prot The desired protection flags. File mappings are currently read-only
 * @param cache The desired caching behavior for the mapping
 * @param flags Additional flags for the mapping. See VMA_FLAG_* constants for possible values
 * @return The base virtual address of the new mapping, or NULL if the mapping failed (e.g. due to invalid parameters or lack of available virtual address space). Note that the kernel may choose a different virtual address than the one specified by
 */
void* vmk_map_anon_aligned(void* hint, size_t length, size_t align, vma_protection_t prot, vma_cache_t cache, vma_flags_t flags);

/**
 * @brief Maps a physical address directly to a virtual allocation. The kernel will attempt to place the mapping at a virtual address that is a multiple of align, but may choose a different aligned address if that one is unavailable or
 * if VMA_FLAG_FIXED is not set
 * @param hint The desired page aligned virtual address to place the mapping at, or VMA_NO_HINT to allow the kernel to choose the virtual address freely
 * @param length The length of the mapping, in bytes. Must be greater than 0
 * @param prot The desired protection flags. File mappings are currently read-only
 * @param cache The desired caching behavior for the mapping
 * @param physical_address The physical address to map. Must be page-aligned
 * @param flags Additional flags for the mapping. See VMA_FLAG_* constants for possible values
 * @return The base virtual address of the new mapping, or NULL if the mapping failed (e.g. due to invalid parameters or lack of available virtual address space). Note that the kernel may choose a different virtual address than the one specified by
 * hint, if the requested address is unavailable
 */
void* vmk_map_direct(void* hint, size_t length, vma_protection_t prot, vma_cache_t cache, uintptr_t physical_address, vma_flags_t flags);

/**
 * @brief Unmaps a region of memory previously mapped into the given address space. The region to unmap is specified by the starting virtual address and length, and must be fully contained within an existing mapping in the address space
 * @param address The starting virtual address of the region to unmap. Must be page-aligned and within the address space
 * @param length The length of the region to unmap, in bytes. Must be greater than 0, page-aligned, and the region specified by address and length must be fully contained within an existing mapping in the address space
 */
void vmk_unmap(void* address, size_t length);

/**
 * @brief Changes the protection flags of an existing mapping in the given address space. The region to change is specified by the starting virtual address and length, and must be fully contained within an existing mapping in the address space
 * @param address The starting virtual address of the region to change. Must be page-aligned
 * @param length The length of the region to change, in bytes. Must be greater than 0, page-aligned, and the region specified by address and length must be fully contained within an existing mapping in the address space
 * @param prot The new protection flags for the mapping
 */
void vmk_rewrite_prot(void* address, size_t length, vma_protection_t prot);

/**
 * @brief Changes the cache flags of an existing mapping in the given address space. The region to change is specified by the starting virtual address and length, and must be fully contained within an existing mapping in the address space
 * @param address The starting virtual address of the region to change. Must be page-aligned
 * @param length The length of the region to change, in bytes. Must be greater than 0, page-aligned, and the region specified by address and length must be fully contained within an existing mapping in the address space
 * @param cache The new cache flags for the mapping
 */
void vmk_rewrite_cache(void* address, size_t length, vma_cache_t cache);
