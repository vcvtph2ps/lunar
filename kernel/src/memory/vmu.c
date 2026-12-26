#include <common/arch.h>
#include <common/assert.h>
#include <common/cpu_local.h>
#include <common/interrupts/dpc.h>
#include <common/log.h>
#include <common/sched/process.h>
#include <common/sched/sched.h>
#include <common/sync/lock.h>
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
#include <memory/slab.h>
#include <memory/vmk.h>
#include <memory/vmu.h>
#include <uapi/signal.h>

extern vma_address_space_t* g_vmk_global_address_space;
slab_cache_t* g_vm_region_slab_cache = nullptr;

static ipl_t vmu_lock(vma_address_space_t* as) {
    vmu_address_space_t* vmu_as = CONTAINER_OF(as, vmu_address_space_t, address_space);

    ipl_t ipl = ipl_read();
    lock_acquire(&vmu_as->lock);
    return ipl;
}

static void vmu_unlock(vma_address_space_t* as, ipl_t ipl) {
    (void) ipl;
    vmu_address_space_t* vmu_as = CONTAINER_OF(as, vmu_address_space_t, address_space);
    lock_release(&vmu_as->lock);
}

static bool vmu_is_locked(vma_address_space_t* as) {
    vmu_address_space_t* vmu_as = CONTAINER_OF(as, vmu_address_space_t, address_space);
    return lock_is_held_by_current_thread(&vmu_as->lock);
}

static vma_region_t* vmu_allocate_region() {
    return slab_cache_alloc(g_vm_region_slab_cache);
}

static void vmu_free_region(vma_region_t* region) {
    slab_cache_free(g_vm_region_slab_cache, region);
}

vma_address_space_t* vmu_new() {
    if(g_vm_region_slab_cache == nullptr) {
        g_vm_region_slab_cache = slab_cache_create("user_vm_regions", sizeof(vma_region_t), alignof(vma_region_t));
        assert(g_vm_region_slab_cache);
    }

    vmu_address_space_t* address_space = heap_alloc(sizeof(vmu_address_space_t));
    if(address_space == nullptr)
        return nullptr;

    address_space->lock = LOCK_INIT;
    address_space->ptm_lock = LOCK_INIT;
    address_space->address_space.is_user = true;
    address_space->address_space.lock = vmu_lock;
    address_space->address_space.unlock = vmu_unlock;
    address_space->address_space.is_locked = vmu_is_locked;
    address_space->address_space.allocate_region = vmu_allocate_region;
    address_space->address_space.free_region = vmu_free_region;
    address_space->address_space.fix_page = vma_fix_page;
    address_space->address_space.regions_tree = vma_create_regions();
    address_space->address_space.start = MEMORY_USERSPACE_START;
    address_space->address_space.end = MEMORY_USERSPACE_END;
    if(!ptm_init_user(&address_space->address_space)) {
        heap_free(address_space, sizeof(vmu_address_space_t));
        return nullptr;
    }
    return &address_space->address_space;
}

vma_result_t vmu_map_anon(vma_address_space_t* address_space, void* hint, size_t length, vma_protection_t prot, vma_cache_t cache, vma_flags_t flags, void** out_address) {
    return vma_map_common(address_space, hint, length, PAGE_SIZE_DEFAULT, prot, cache, flags, VMA_REGION_TYPE_ANON, 0, nullptr, 0, out_address);
}

vma_result_t vmu_map_anon_aligned(vma_address_space_t* address_space, void* hint, size_t length, size_t align, vma_protection_t prot, vma_cache_t cache, vma_flags_t flags, void** out_address) {
    return vma_map_common(address_space, hint, length, align, prot, cache, flags, VMA_REGION_TYPE_ANON, 0, nullptr, 0, out_address);
}

vma_result_t vmu_map_direct(vma_address_space_t* address_space, void* hint, size_t length, vma_protection_t prot, vma_cache_t cache, uintptr_t physical_address, vma_flags_t flags, void** out_address) {
    return vma_map_common(address_space, hint, length, PAGE_SIZE_DEFAULT, prot, cache, flags, VMA_REGION_TYPE_DIRECT, physical_address, nullptr, 0, out_address);
}

vma_result_t vmu_map_file(vma_address_space_t* address_space, void* hint, size_t length, vma_protection_t prot, vma_cache_t cache, vma_flags_t flags, vfs_page_cache_object_t* object, size_t offset, void** out_address) {
    return vma_map_common(address_space, hint, length, PAGE_SIZE_DEFAULT, prot, cache, flags | VMA_FLAG_DYNAMICALLY_BACKED, VMA_REGION_TYPE_FILE, 0, object, offset, out_address);
}

vma_result_t vmu_unmap(vma_address_space_t* address_space, void* address, size_t length) {
    return vma_rewrite_common(address_space, address, length, VMA_REWRITE_TYPE_DELETE, (vma_protection_t) {}, VMA_CACHE_NORMAL);
}

vma_result_t vmu_rewrite_prot(vma_address_space_t* address_space, void* address, size_t length, vma_protection_t prot) {
    return vma_rewrite_common(address_space, address, length, VMA_REWRITE_TYPE_PROTECTION, prot, VMA_CACHE_NORMAL);
}

vma_result_t vmu_rewrite_cache(vma_address_space_t* address_space, void* address, size_t length, vma_cache_t cache) {
    return vma_rewrite_common(address_space, address, length, VMA_REWRITE_TYPE_CACHE, (vma_protection_t) {}, cache);
}


void vmu_fault_process_pending() {
    thread_t* thread = &CPU_LOCAL_GET_CURRENT_THREAD()->common;
    process_t* process = thread->process;
    if(process == nullptr || !thread->vma_fault.pending)
        return;

    thread->vma_fault.pending = false;

    vma_address_space_t* address_space = process->address_space;
    if(address_space == nullptr || address_space->fix_page == nullptr)
        return;

    vma_fault_result_t result = address_space->fix_page(address_space, thread->vma_fault.reason, thread->vma_fault.address);
    if(EXPECT_UNLIKELY(result != VMA_FAULT_RESOLVED)) {
        /// A file mapping accessed past the end of the file is a bus error, anything else is a segmentation fault.
        uapi_signal_t signal = result == VMA_FAULT_FILE ? UAPI_SIGNAL_BUS : UAPI_SIGNAL_SEGV;
        LOG_WARN("page fault at 0x%lx in process %d couldn't be fixed, signalling %s\n", thread->vma_fault.address, process->process_id, signal == UAPI_SIGNAL_BUS ? "SIGBUS" : "SIGSEGV");
        uapi_signal_info_t info = { .signal_number = signal, .code = UAPI_SIGNAL_KERNEL, .addr = (void*) thread->vma_fault.address };
        signal_thread(thread, signal, &info);
    }
}

vma_address_space_t* vmu_fork(vma_address_space_t* parent_address_space) {
    assert(parent_address_space != nullptr && parent_address_space->is_user);

    vma_address_space_t* address_space = vmu_new();
    if(address_space == nullptr)
        return nullptr;

    if(!ptm_fork_user(address_space, parent_address_space)) {
        vmu_address_space_destroy(address_space);
        return nullptr;
    }

    ipl_t parent_ipl = parent_address_space->lock(parent_address_space);

    bool is_global = !parent_address_space->is_user;
    vma_privilege_t privilege = is_global ? VMA_PRIVILEGE_KERNEL : VMA_PRIVILEGE_USER;

    rb_node_t* node = rb_find_first(&parent_address_space->regions_tree);
    while(node != nullptr) {
        vma_region_t* parent_region = CONTAINER_OF(node, vma_region_t, region_tree_node);
        node = rb_find_next(&parent_address_space->regions_tree, node);

        vma_region_t* region = address_space->allocate_region();
        memory_copy(region, parent_region, sizeof(vma_region_t));
        region->address_space = address_space;
        memory_zero(&region->region_tree_node, sizeof(rb_node_t));
        memory_zero(&region->region_cache_node, sizeof(list_node_t));
        rb_insert(&address_space->regions_tree, &region->region_tree_node);

        if(parent_region->shared && parent_region->protection.write) {
            ptm_rewrite(parent_address_space, parent_region->base, parent_region->length, parent_region->protection, parent_region->cache, privilege, is_global);
            ptm_rewrite(address_space, parent_region->base, parent_region->length, parent_region->protection, parent_region->cache, privilege, is_global);
        }
    }

    parent_address_space->unlock(parent_address_space, parent_ipl);
    return address_space;
}

void vmu_address_space_destroy(vma_address_space_t* address_space) {
    assert(address_space != nullptr);
    assert(address_space->is_user);
    assert(address_space != g_vmk_global_address_space);
    assert(!vmu_is_locked(address_space) && "address space must not be freed while its lock is held");

    rb_node_t* node;
    while((node = rb_find_first(&address_space->regions_tree)) != nullptr) {
        vma_region_t* region = CONTAINER_OF(node, vma_region_t, region_tree_node);
        vmu_unmap(address_space, (void*) region->base, region->length);
    }

    /// @note Lower level page tables are freed by the region unmaps above; only the root is left behind here.
    pmm_free_page(address_space->ptm.top_level_page_table);

    vmu_address_space_t* vmu_as = CONTAINER_OF(address_space, vmu_address_space_t, address_space);
    heap_free(vmu_as, sizeof(vmu_address_space_t));
}
