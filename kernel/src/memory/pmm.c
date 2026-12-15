#include <common/arch.h>
#include <common/assert.h>
#include <common/init.h>
#include <common/log.h>
#include <common/sync/spinlock.h>
#include <lib/helpers.h>
#include <lib/list.h>
#include <lib/math.h>
#include <lib/stack.h>
#include <lib/string.h>
#include <lib/types.h>
#include <memory/pagedb.h>
#include <memory/pmm.h>
#include <memory/ptm.h>
#include <protocol/bootinfo.h>

// Memory below this address is carved off into its own freelist
#define PMM_LOW_MEMORY_END 0x100000

/// @brief log2 of the smallest allocation granularity
#define PMM_PAGE_SHIFT COUNT_TRAILING_ZEROS(ARCH_PAGE_SIZE_DEFAULT)

/// @brief Number of pages in a block of the given order
#define PMM_ORDER_PAGES(order) ((size_t) 1 << (order))

/// @brief Size in bytes of a block of the given order
#define PMM_ORDER_SIZE(order) (PMM_ORDER_PAGES(order) << PMM_PAGE_SHIFT)

/// @brief The largest order whose block size evenly divides paddr
#define PMM_ORDER_OF(paddr) ((uint8_t) (COUNT_TRAILING_ZEROS(paddr) - PMM_PAGE_SHIFT))

#if defined(__x86_64__)
/// @see g_ptm_4g_reserved_page in ptm.c
extern uintptr_t g_ptm_4g_reserved_page;
#endif

static spinlock_t g_pmm_lock = SPINLOCK_INIT;

/// @brief The buddy allocator's free lists, one per order, covering memory at or above PMM_LOW_MEMORY_END
static list_t g_pmm_orders[PMM_MAX_ORDER + 1];

/// @brief A plain list for the lowmem region
static stack_t g_pmm_low;

static inline pagedb_page_t* page_of(uintptr_t paddr) {
    return pagedb_get_page(paddr >> PMM_PAGE_SHIFT);
}

static void fill_allocation(uintptr_t addr, uint8_t order, pmm_flag_t flags) {
    void* hhdm = PTM_TO_HHDM(addr);
#if defined(__RELEASE__)
    if(flags & PMM_FLAG_ZERO) {
        memory_zero(hhdm, PMM_ORDER_SIZE(order));
    }
#else
    if(flags & PMM_FLAG_ZERO) {
        memory_zero(hhdm, PMM_ORDER_SIZE(order));
    } else {
        memory_set(hhdm, 0xcc, PMM_ORDER_SIZE(order));
    }
#endif
}

/// @brief Push a block onto the free list for its order, tagging its head pagedb entry
static void buddy_add_block(uintptr_t paddr, uint8_t order) {
    pagedb_page_t* page = page_of(paddr);
    assert(page != nullptr);

    ATOMIC_STORE(&page->type, PAGEDB_ENTRY_TYPE_FREE, ATOMIC_RELAXED);
    page->order = order;
    page->max_order = order;

    list_push(&g_pmm_orders[order], (list_node_t*) PTM_TO_HHDM(paddr));
}

/// @brief Carve a memory range into naturally aligned buddy blocks and seed the free lists with them
static void buddy_add_range(uintptr_t start, size_t length) {
    uintptr_t end = ALIGN_DOWN(start + length, ARCH_PAGE_SIZE_DEFAULT);
    start = ALIGN_UP(start, ARCH_PAGE_SIZE_DEFAULT);
    if(end <= start) {
        return;
    }

    for(uintptr_t addr = start; addr < end;) {
        uint64_t pages = (end - addr) >> PMM_PAGE_SHIFT;
        uint8_t max_fit = (uint8_t) (63 - COUNT_LEADING_ZEROS(pages));
        uint8_t align = addr == 0 ? PMM_MAX_ORDER : PMM_ORDER_OF(addr);
        uint8_t order = MATH_MIN(PMM_MAX_ORDER, MATH_MIN(max_fit, align));

        buddy_add_block(addr, order);
        addr += PMM_ORDER_SIZE(order);
    }
}

/// @brief Pop or split a block of the requested order out of the free lists
/// @return The physical base address of the block, or 0 if none was available
static uintptr_t buddy_alloc(uint8_t order) {
    list_node_t* node = list_pop(&g_pmm_orders[order]);
    if(node != nullptr) {
        return (uintptr_t) PTM_FROM_HHDM(node);
    }

    /// walk up to the next order that actually has a block to split
    uint8_t corder = order + 1;
    while(corder <= PMM_MAX_ORDER) {
        node = list_pop(&g_pmm_orders[corder]);
        if(node != nullptr) {
            break;
        }
        corder++;
    }

    if(node == nullptr) {
        return 0;
    }

    uintptr_t addr = (uintptr_t) PTM_FROM_HHDM(node);
    uint8_t max_order = page_of(addr)->max_order;

    /// split downward, pushing the upper halves back as their own blocks
    while(corder > order) {
        corder--;

        uintptr_t buddy = addr + PMM_ORDER_SIZE(corder);
        pagedb_page_t* buddy_page = page_of(buddy);
        assert(buddy_page != nullptr);

        ATOMIC_STORE(&buddy_page->type, PAGEDB_ENTRY_TYPE_FREE, ATOMIC_RELAXED);
        buddy_page->order = corder;
        buddy_page->max_order = max_order;

        list_push(&g_pmm_orders[corder], (list_node_t*) PTM_TO_HHDM(buddy));
    }

    page_of(addr)->order = order;
    return addr;
}

/// @brief Return a block to the free lists, merging it with free buddies while allowed
static void buddy_free(uintptr_t paddr, uint8_t order) {
    pagedb_page_t* page = page_of(paddr);
    assert(page != nullptr);

    uint8_t max_order = page->max_order;
    uint8_t corder = order;
    while(corder < max_order) {
        uintptr_t buddy_paddr = paddr ^ PMM_ORDER_SIZE(corder);
        pagedb_page_t* buddy = page_of(buddy_paddr);

        /// only coalesce with a free buddy that sits at the same order
        if(buddy == nullptr) {
            break;
        }
        if(ATOMIC_LOAD(&buddy->type, ATOMIC_ACQUIRE) != PAGEDB_ENTRY_TYPE_FREE) {
            break;
        }
        if(buddy->order != corder) {
            break;
        }

        list_node_delete(&g_pmm_orders[corder], (list_node_t*) PTM_TO_HHDM(buddy_paddr));

        /// keep the lower of the two as the merged head
        if(buddy_paddr < paddr) {
            paddr = buddy_paddr;
            page = buddy;
        }

        /// the buddy is no longer a free list head
        ATOMIC_STORE(&buddy->type, PAGEDB_ENTRY_TYPE_ALLOCATED, ATOMIC_RELAXED);
        corder++;
    }

    ATOMIC_STORE(&page->type, PAGEDB_ENTRY_TYPE_FREE, ATOMIC_RELAXED);
    page->order = corder;
    list_push(&g_pmm_orders[corder], (list_node_t*) PTM_TO_HHDM(paddr));
}

/// @brief Mark a single page allocated and referenced
static void claim_page(uintptr_t addr) {
    uint64_t pfn = addr >> PMM_PAGE_SHIFT;
    pagedb_set_page_type(pfn, PAGEDB_ENTRY_TYPE_ALLOCATED);
    pagedb_page_ref(pfn);
}

static void low_add_range(uintptr_t start, size_t length) {
    uintptr_t end = ALIGN_DOWN(start + length, ARCH_PAGE_SIZE_DEFAULT);
    start = ALIGN_UP(start, ARCH_PAGE_SIZE_DEFAULT);
    if(end <= start) {
        return;
    }

    for(uintptr_t addr = start; addr < end; addr += ARCH_PAGE_SIZE_DEFAULT) {
        pagedb_page_t* page = page_of(addr);
        assert(page != nullptr);

        ATOMIC_STORE(&page->type, PAGEDB_ENTRY_TYPE_FREE, ATOMIC_RELAXED);
        page->order = 0;
        page->max_order = 0;
        stack_push(&g_pmm_low, (stack_node_t*) PTM_TO_HHDM(addr));
    }
}

void pmm_init(uint32_t core_id) {
    if(!INIT_CORE_IS_BSP(core_id)) {
        return;
    }

    for(size_t i = 0; i < g_init_boot_info->mm_entry_count; i++) {
        bootinfo_mm_entry_t* entry = &g_init_boot_info->mm_entries[i];
        if(entry->type != BOOTINFO_MM_TYPE_USABLE) {
            continue;
        }

        uintptr_t start = entry->phys_base;
        uintptr_t end = entry->phys_base + entry->length;

        /// carve off the first megabyte into the low freelist
        uintptr_t low_end = MATH_MIN(end, PMM_LOW_MEMORY_END);
        if(start < low_end) {
            low_add_range(start, low_end - start);
        }

        uintptr_t high_start = MATH_MAX(start, PMM_LOW_MEMORY_END);
        if(high_start < end) {
            buddy_add_range(high_start, end - high_start);
        }
    }

#if defined(__x86_64__)
    /// @see g_ptm_4g_reserved_page in ptm.c
    g_ptm_4g_reserved_page = pmm_alloc_page_low(PMM_FLAG_NONE);
    if(g_ptm_4g_reserved_page == 0) {
        arch_panic("pmm: no usable page below 4G for kernel page tables\n");
    }
#endif

    LOG_OKAY("buddy allocator initialised\n");
}

uintptr_t pmm_alloc_page(pmm_flag_t flags) {
    return pmm_alloc_pages(0, flags);
}

uintptr_t pmm_alloc_pages(uint8_t order, pmm_flag_t flags) {
    assert(order <= PMM_MAX_ORDER);

    ipl_t ipl = spinlock_acquire(&g_pmm_lock);

    uintptr_t addr = buddy_alloc(order);
    if(addr != 0) {
        size_t count = PMM_ORDER_PAGES(order);
        for(size_t i = 0; i < count; i++) {
            pagedb_set_page_type((addr >> PMM_PAGE_SHIFT) + i, PAGEDB_ENTRY_TYPE_ALLOCATED);
        }
        pagedb_page_ref(addr >> PMM_PAGE_SHIFT);
    }

    spinlock_release(&g_pmm_lock, ipl);

    if(addr == 0) {
        if(flags & PMM_FLAG_PANIC) {
            arch_panic("pmm: out of physical memory!\n");
        }
        LOG_WARN("out of physical memory!!\n");
        return 0;
    }

    fill_allocation(addr, order, flags);
    return addr;
}

uintptr_t pmm_alloc_page_low(pmm_flag_t flags) {
    ipl_t ipl = spinlock_acquire(&g_pmm_lock);

    stack_node_t* node = stack_pop(&g_pmm_low);
    uintptr_t addr = node == nullptr ? 0 : (uintptr_t) PTM_FROM_HHDM(node);
    if(addr != 0) {
        claim_page(addr);
    }

    spinlock_release(&g_pmm_lock, ipl);

    if(addr == 0) {
        if(flags & PMM_FLAG_PANIC) {
            arch_panic("pmm: out of low physical memory!\n");
        }
        LOG_WARN("out of low physical memory!!\n");
        return 0;
    }

    fill_allocation(addr, 0, flags);
    return addr;
}

void pmm_free_page(uintptr_t addr) {
    pmm_free_pages(addr, 0);
}

void pmm_free_pages(uintptr_t addr, uint8_t order) {
    assert(order <= PMM_MAX_ORDER);

    /// the reference count lives on the head page
    if(pagedb_page_deref(addr >> PMM_PAGE_SHIFT) != 0) {
        LOG_OKAY("not freeing page 0x%016lx, ref count is not 0\n", addr);
        return;
    }

    ipl_t ipl = spinlock_acquire(&g_pmm_lock);
    if(addr < PMM_LOW_MEMORY_END) {
        assert(order == 0);
        pagedb_page_t* page = page_of(addr);
        ATOMIC_STORE(&page->type, PAGEDB_ENTRY_TYPE_FREE, ATOMIC_RELAXED);
        stack_push(&g_pmm_low, (stack_node_t*) PTM_TO_HHDM(addr));
    } else {
        buddy_free(addr, order);
    }
    spinlock_release(&g_pmm_lock, ipl);
}

void pmm_reclaim(uintptr_t addr, size_t page_count) {
    ipl_t ipl = spinlock_acquire(&g_pmm_lock);
    buddy_add_range(addr, page_count << PMM_PAGE_SHIFT);
    spinlock_release(&g_pmm_lock, ipl);
}
