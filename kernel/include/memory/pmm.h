#pragma once
#include <stddef.h>
#include <stdint.h>

#define PMM_FLAG_NONE (0)
#define PMM_FLAG_ZERO (1 << 0) // If set, the allocation is zeroed out before being returned.
#define PMM_FLAG_PANIC (1 << 1) // If set, the function will panic if no free pages are available. If not set, the function will return 0 to indicate failure.

/// @brief Largest buddy order supported
#define PMM_MAX_ORDER 20

typedef uint8_t pmm_flag_t;

/**
 * @brief Named orders for the common allocation sizes
 * @note An order N block spans 2^N pages, so with the default 4 KiB page order 0 = 4 KiB, order 1 = 8 KiB, order 2 = 16 KiB, order 3 = 32 KiB, ...
 */
typedef enum {
    PMM_ORDER_1_PAGE = 0, // 4 KiB
    PMM_ORDER_4_PAGES = 2, // 16 KiB
    PMM_ORDER_16_PAGES = 4, // 64 KiB
    PMM_ORDER_64_PAGES = 6, // 256 KiB
} pmm_order_t;

/**
 * @brief Initializes the physical memory manager by populating the allocator with the usable memory regions provided by the prekernel
 */
void pmm_init(uint32_t core_id);

/**
 * @brief Allocates a single page of physical memory and returns its address
 * @param flags A bitfield of pmm_flag_t values that modify the behavior of the allocation
 * @return The physical address of the allocated page, or 0 if no free pages are available and PMM_FLAG_PANIC is not set
 */
[[nodiscard]] uintptr_t pmm_alloc_page(pmm_flag_t flags);

/**
 * @brief Allocates a power of two block of physical memory and returns its base address
 * @param order The buddy order of the block to allocate, e.g. one of @ref pmm_order_t or a value in [0, PMM_MAX_ORDER]
 * @param flags A bitfield of pmm_flag_t values that modify the behavior of the allocation
 * @return The physical base address of the allocated block, or 0 if no block was available and PMM_FLAG_PANIC is not set
 */
[[nodiscard]] uintptr_t pmm_alloc_pages(uint8_t order, pmm_flag_t flags);

/**
 * @brief Allocates a single page of physical memory from the low (<1 MiB) freelist
 * @param flags A bitfield of pmm_flag_t values that modify the behavior of the allocation
 * @return The physical address of the allocated page, or 0 if no free pages are available and PMM_FLAG_PANIC is not set
 * @note This memory is only intended for the real mode application processor trampoline
 */
[[nodiscard]] uintptr_t pmm_alloc_page_low(pmm_flag_t flags);

/**
 * @brief Frees a single page of physical memory at the given address, returning it to the allocator
 * @param addr The physical address of the page to free. Must be aligned to the page
 * @note If the page's reference count is greater than 0, the reference count will be decremented but the page will not be returned to the allocator
 */
void pmm_free_page(uintptr_t addr);

/**
 * @brief Frees a power-of-two block of physical memory at the given address, returning it to the allocator
 * @param addr The physical base address of the block. Must be aligned to the block size
 * @param order The buddy order of the block to free, must match the order used to allocate it
 * @note If the block's reference count is greater than 0, the reference count will be decremented but the block will not be returned to the allocator
 */
void pmm_free_pages(uintptr_t addr, uint8_t order);

/**
 * @brief Reclaims a region of physical memory, adding it to the allocator
 * @param addr The physical address to start of the region to reclaim. Must be aligned to the page
 * @param page_count The number of pages in the region to reclaim
 * @note This function ignores all pagedb state, do not use unless the page is being reclaimed from the bootloader, but the pages do need vaild pagedb entries
 */
void pmm_reclaim(uintptr_t addr, size_t page_count);
