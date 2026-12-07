#pragma once
#include <common/assert.h>
#include <common/init.h>
#include <common/sync/lock.h>
#include <common/sync/spinlock.h>
#include <lib/types.h>
#include <memory/vmk.h>

#define PTM_TO_HHDM(x) ((void*) ((uintptr_t) (x) + g_init_boot_info->hhdm_offset))
#define PTM_FROM_HHDM(x) ((phys_addr_t) ((uintptr_t) (x) - g_init_boot_info->hhdm_offset))

static inline void ptm_assert_user_address_range(uintptr_t vaddr, size_t length) {
    assertf(vaddr >= MEMORY_USERSPACE_START && vaddr < MEMORY_USERSPACE_END && length <= MEMORY_USERSPACE_END - vaddr, "ptm: user range 0x%016lx..0x%016lx leaves the lower half\n", (uint64_t) vaddr, (uint64_t) (vaddr + length));
}

static inline void ptm_assert_kernel_address_range(uintptr_t vaddr, size_t length) {
    assertf(vaddr >= MEMORY_KERNELSPACE_START && vaddr < MEMORY_KERNELSPACE_END && length <= MEMORY_KERNELSPACE_END - vaddr, "ptm: kernel range 0x%016lx..0x%016lx is not in the higher half\n", (uint64_t) vaddr, (uint64_t) (vaddr + length));
}

static inline void ptm_assert_address_range(vma_privilege_t privilege, uintptr_t vaddr, size_t length) {
    if(privilege == VMA_PRIVILEGE_USER)
        ptm_assert_user_address_range(vaddr, length);
    else
        ptm_assert_kernel_address_range(vaddr, length);
}

/**
 * @brief Initializes the paging and virtual memory system for the current core
 */
void ptm_init_kernel(uint32_t core_id);

/**
 * @brief Initializes the paging system for a user address space
 * @param address_space The user address space to initialize
 * @return true if the initialization was successful, false if it failed (e.g. out of memory)
 */
bool ptm_init_user(vma_address_space_t* address_space);

/**
 * @brief Maps a range of virtual addresses to physical addresses in the specified address space
 * @param address_space The address space to modify
 * @param vaddr The starting virtual address to map. Must be page-aligned
 * @param paddr The starting physical address to map to. Must be page-aligned
 * @param length The length of the mapping in bytes. Must be a multiple of the page size
 * @param prot The memory protection flags for the mapping
 * @param cache The caching behavior for the mapping
 * @param privilege The privilege level required to access the mapping
 * @param global Whether the mapping should flushed on context switch or not (false means it will be flushed, true means it will not be flushed)
 * @param no_pagedb When set, pagedb map_count tracking is skipped for all covered frames
 * @return true if the mapping was successful, false if the mapping failed (e.g. out of memory)
 */
bool ptm_map(vma_address_space_t* address_space, virt_addr_t vaddr, phys_addr_t paddr, size_t length, vma_protection_t prot, vma_cache_t cache, vma_privilege_t privilege, bool global, bool no_pagedb);

/**
 * @brief Identity maps a low physical range into the kernel page tables
 * @note This is the only supported lower half kernel mapping
 * @param address_space The kernel address space to modify
 * @param paddr The physical (and virtual) address to map. Must be below the higher half and page aligned
 * @param length The length of the mapping in bytes. Must be a multiple of the page size
 * @param prot The memory protection flags for the mapping
 * @param cache The caching behavior for the mapping
 */
bool ptm_map_identity(vma_address_space_t* address_space, phys_addr_t paddr, size_t length, vma_protection_t prot, vma_cache_t cache);

/**
 * @brief Changes the properties of an existing mapping in the specified address space
 * @param address_space The address space to modify
 * @param vaddr The starting virtual address of the mapping to modify. Must be page-aligned
 * @param length The length of the mapping to modify in bytes. Must be a multiple of the page size
 * @param prot The new memory protection flags for the mapping
 * @param cache The new caching behavior for the mapping
 * @param privilege The new privilege level required to access the mapping
 * @param global Whether the mapping should flushed on context switch or not (false means it will be flushed, true means it will not be flushed)
 * @return true if the rewrite was successful, false if the rewrite failed (e.g. out of memory)
 */
bool ptm_rewrite(vma_address_space_t* address_space, uintptr_t vaddr, size_t length, vma_protection_t prot, vma_cache_t cache, vma_privilege_t privilege, bool global);

/**
 * @brief Unmaps a range of virtual addresses in the specified address space
 * @param address_space The address space to modify
 * @param vaddr The starting virtual address to unmap. Must be page-aligned
 * @param length The length of the mapping to unmap in bytes. Must be a multiple of the page size
 * @param no_pagedb When set, pagedb unmap tracking is skipped
 */
void ptm_unmap(vma_address_space_t* address_space, uintptr_t vaddr, size_t length, bool no_pagedb);

/**
 * @brief Translates a virtual address to a physical address in the specified address space
 * @param address_space The address space to query
 * @param vaddr The virtual address to translate
 * @param paddr Output parameter to receive the translated physical address
 * @return true if the translation was successful, false if the virtual address is not mapped
 */
bool ptm_physical(vma_address_space_t* address_space, uintptr_t vaddr, uintptr_t* paddr);

/**
 * @brief Checks whether the page covering the given address is mapped writable
 * @param address_space The address space to query
 * @param vaddr The virtual address to query
 * @return true if the address is mapped and writable, false if it is unmapped or mapped read-only
 */
bool ptm_is_writable(vma_address_space_t* address_space, uintptr_t vaddr);

/**
 * @brief Flushes the TLB entries for a range of virtual addresses in the specified address space
 * @param vaddr The starting virtual address to flush. Must be page-aligned
 * @param length The length of the range to flush in bytes. Must be a multiple of the page size
 * @note This does not dispatch TLB flushes across cores
 */
void ptm_flush_tlb(virt_addr_t vaddr, size_t length);

/**
 * @brief Flushes every TLB entry for the current address space
 * @note This does not dispatch TLB flushes across cores
 */
void ptm_flush_tlb_all(void);

/**
 * @brief Loads the page tables for the specified address space into the CPU's mmu
 * @param address_space The address space to load
 */
void ptm_load_address_space(vma_address_space_t* address_space);

/**
 * @brief Create a fork of a user page table, clears writable bits from ptes
 * @param address_space The child address space
 * @param parent_address_space The address space to fork
 */
bool ptm_fork_user(vma_address_space_t* address_space, vma_address_space_t* parent_address_space);

/**
 * @brief Handle a copy-on-write fault in an address space
 * @param vaddr The page in which to copy
 */
bool ptm_cow_fault(vma_address_space_t* address_space, uintptr_t vaddr, vma_protection_t prot, vma_cache_t cache, bool global);
