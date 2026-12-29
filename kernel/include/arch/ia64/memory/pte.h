#pragma once
#include <arch/ia64/internal/asm_defs.h>
#include <common/assert.h>
#include <common/memory.h>
#include <lib/types.h>
#include <memory/vmk.h>
#include <stdint.h>

typedef uint64_t arch_pte_entry_t;

#define ARCH_PTE_MAX_LEVELS 5

// Software-walked PTE format, close to what itc/itr expect.
// With the exception of the LARGE bit
//
// | bit(s) | field  | meaning
// |--------|--------|----------------------|
// | 0      | p      | present              |
// | 4:2    | ma     | memory attribute     |
// | 5      | a      | accessed             |
// | 6      | d      | dirty                |
// | 8:7    | pl     | privilege level      |
// | 11:9   | ar     | access rights        |
// | 49:12  | ppn    | physical page number |
// | 52     | ed     | exception deferral   |
// | 63     | LARGE  | large-page marker    |

#define ARCH_PTE_PRESENT ((uint64_t) (1u << 0))

// ma = GR[r]{4:2}
#define ARCH_PTE_MA_SHIFT 2
#define ARCH_PTE_MA_WB ((uint64_t) (0x0u << ARCH_PTE_MA_SHIFT))
#define ARCH_PTE_MA_UC ((uint64_t) (0x4u << ARCH_PTE_MA_SHIFT))
#define ARCH_PTE_MA_WC ((uint64_t) (0x6u << ARCH_PTE_MA_SHIFT))

#define ARCH_PTE_ACCESSED ((uint64_t) (1u << 5))
#define ARCH_PTE_DIRTY ((uint64_t) (1u << 6))

// pl = GR[r]{8:7}
#define ARCH_PTE_PL_SHIFT 7
#define ARCH_PTE_USER ((uint64_t) (0x3u << ARCH_PTE_PL_SHIFT))

// ar = GR[r]{11:9}
#define ARCH_PTE_AR_SHIFT 9
#define ARCH_PTE_AR_R ((uint64_t) (0x0u << ARCH_PTE_AR_SHIFT))
#define ARCH_PTE_AR_RX ((uint64_t) (0x1u << ARCH_PTE_AR_SHIFT))
#define ARCH_PTE_AR_RW ((uint64_t) (0x2u << ARCH_PTE_AR_SHIFT))
#define ARCH_PTE_AR_RWX ((uint64_t) (0x3u << ARCH_PTE_AR_SHIFT))
#define ARCH_PTE_AR_WRITE ((uint64_t) (0x2u << ARCH_PTE_AR_SHIFT))

// Software large page marker in the ignored `ig` region.
#define ARCH_PTE_LARGE ((uint64_t) (1ull << IA64_PTE_LARGE_BIT))

// For an instruction page, selects recovery for speculative loads, faults on speculated addresses set NaT instead of raising an interrupt.
#define ARCH_PTE_EXCEPTION_DEFERRAL ((uint64_t) (1ull << 52))

// ppn = GR[r]{49:12}
#define ARCH_PTE_ADDR_MASK ((uint64_t) IA64_PTE_ADDR_MASK)
#define ARCH_PTE_ADDR_MASK_2M ((uint64_t) 0x0003FFFFFFE00000ull)
#define ARCH_PTE_ADDR_MASK_1G ((uint64_t) 0x0003FFFFC0000000ull)

// IA-64 has an extra top page table level indexed by VRN
[[gnu::always_inline]] static inline uint32_t pte_top_level(void) {
    return 5u;
}

[[gnu::always_inline]] static inline size_t pte_level_shift(uint32_t level) {
    if(level == pte_top_level())
        return 61u;
    return 12u + (level - 1u) * 9u;
}

[[gnu::always_inline]] static inline size_t pte_level_page_size(uint32_t level) {
    return (size_t) 1u << pte_level_shift(level);
}

[[gnu::always_inline]] static inline uint32_t pte_index(virt_addr_t va, uint32_t level) {
    return (uint32_t) ((va >> pte_level_shift(level)) & 0x1FFu);
}

[[gnu::always_inline]] static inline bool pte_level_supports_large(uint32_t level) {
    return level == 2u || level == 3u;
}

[[gnu::always_inline]] static inline uint32_t pte_page_size_to_level(page_size_t ps) {
    switch(ps) {
        case ARCH_PAGE_SIZE_1G: return 3u;
        case ARCH_PAGE_SIZE_2M: return 2u;
        case ARCH_PAGE_SIZE_4K: return 1u;
    }
    return 0u;
}

[[gnu::always_inline]] static inline bool pte_is_present(arch_pte_entry_t e) {
    return (e & ARCH_PTE_PRESENT) != 0u;
}

[[gnu::always_inline]] static inline bool pte_is_large(arch_pte_entry_t e, uint32_t level) {
    return level > 1u && (e & ARCH_PTE_LARGE) != 0u;
}

[[gnu::always_inline]] static inline bool pte_is_leaf(arch_pte_entry_t e, uint32_t level) {
    return level == 1u || pte_is_large(e, level);
}

[[gnu::always_inline]] static inline phys_addr_t pte_get_table_phys(arch_pte_entry_t e) {
    return e & ARCH_PTE_ADDR_MASK;
}

[[gnu::always_inline]] static inline phys_addr_t pte_get_leaf_phys(arch_pte_entry_t e, uint32_t level) {
    return e & ARCH_PTE_ADDR_MASK & ~((phys_addr_t) (pte_level_page_size(level) - 1u));
}

[[gnu::always_inline]] static inline uint64_t pte_cache_flags(vma_cache_t cache, uint32_t level) {
    (void) level;
    switch(cache) {
        case VMA_CACHE_NORMAL:        return ARCH_PTE_MA_WB;
        case VMA_CACHE_WRITE_THROUGH: return ARCH_PTE_MA_WB;
        case VMA_CACHE_DISABLE:       return ARCH_PTE_MA_UC;
        case VMA_CACHE_WRITE_COMBINE: return ARCH_PTE_MA_WC;
    }
    __builtin_unreachable();
}

[[gnu::always_inline]] static inline uint64_t pte_priv_flags(vma_privilege_t priv) {
    return priv == VMA_PRIVILEGE_USER ? ARCH_PTE_USER : 0u;
}

// ar encodes read/write/execute, read is implied by ar=0
[[gnu::always_inline]] static inline uint64_t pte_access_rights(vma_protection_t prot) {
    if(prot.write)
        return prot.execute ? ARCH_PTE_AR_RWX : ARCH_PTE_AR_RW;
    return prot.execute ? ARCH_PTE_AR_RX : ARCH_PTE_AR_R;
}

[[gnu::always_inline]] static inline arch_pte_entry_t pte_make_new_table(phys_addr_t phys, vma_protection_t prot, vma_privilege_t priv) {
    (void) prot;
    (void) priv;
    // Intermediate entries are never inserted into the TLB
    return ARCH_PTE_PRESENT | (phys & ARCH_PTE_ADDR_MASK);
}

[[gnu::always_inline]] static inline arch_pte_entry_t pte_clone_table(phys_addr_t phys, arch_pte_entry_t other) {
    (void) other;
    return ARCH_PTE_PRESENT | (phys & ARCH_PTE_ADDR_MASK);
}

[[gnu::always_inline]] static inline arch_pte_entry_t pte_widen_table_entry(arch_pte_entry_t e, vma_protection_t prot, vma_privilege_t priv) {
    (void) prot;
    (void) priv;
    // nothing to widen for intermediate entries
    return e;
}

[[gnu::always_inline]] static inline arch_pte_entry_t pte_make_leaf_entry(phys_addr_t phys, vma_protection_t prot, vma_cache_t cache, vma_privilege_t priv, uint32_t level, bool global) {
    (void) global; // translations are tagged by RID
    arch_pte_entry_t e = ARCH_PTE_PRESENT | (phys & ARCH_PTE_ADDR_MASK);
    e |= ARCH_PTE_ACCESSED | ARCH_PTE_DIRTY;
    e |= pte_access_rights(prot);
    e |= pte_priv_flags(priv);
    e |= pte_cache_flags(cache, level);
    e |= ARCH_PTE_EXCEPTION_DEFERRAL;
    if(level != 1u)
        e |= ARCH_PTE_LARGE;
    return e;
}

[[gnu::always_inline]] static inline arch_pte_entry_t pte_clone_leaf_entry(phys_addr_t phys, arch_pte_entry_t other, uint32_t level) {
    (void) level;
    arch_pte_entry_t e = other & ~ARCH_PTE_ADDR_MASK;
    e |= (phys & ARCH_PTE_ADDR_MASK);
    e |= ARCH_PTE_EXCEPTION_DEFERRAL;
    return e;
}

[[gnu::always_inline]] static inline arch_pte_entry_t pte_rewrite_leaf_entry(arch_pte_entry_t old, vma_protection_t prot, vma_cache_t cache, vma_privilege_t priv, uint32_t level, bool global) {
    (void) global;
    arch_pte_entry_t e = ARCH_PTE_PRESENT | (old & ARCH_PTE_ADDR_MASK) | (old & (ARCH_PTE_ACCESSED | ARCH_PTE_DIRTY));
    e |= pte_access_rights(prot);
    e |= pte_priv_flags(priv);
    e |= pte_cache_flags(cache, level);
    e |= ARCH_PTE_EXCEPTION_DEFERRAL;
    if(level != 1u)
        e |= ARCH_PTE_LARGE;
    return e;
}

[[gnu::always_inline]] static inline arch_pte_entry_t pte_make_large_child(arch_pte_entry_t parent, phys_addr_t child_phys, uint32_t child_level) {
    arch_pte_entry_t e = (parent & ~ARCH_PTE_ADDR_MASK) | (child_phys & ARCH_PTE_ADDR_MASK);
    if(child_level == 1u)
        e &= ~ARCH_PTE_LARGE;
    else
        e |= ARCH_PTE_LARGE;
    return e;
}

[[gnu::always_inline]] static inline arch_pte_entry_t pte_make_table_from_large(arch_pte_entry_t old_large, phys_addr_t new_table_phys) {
    (void) old_large;
    return ARCH_PTE_PRESENT | (new_table_phys & ARCH_PTE_ADDR_MASK);
}
