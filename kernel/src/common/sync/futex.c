#include <common/assert.h>
#include <common/sched/process.h>
#include <common/sched/sched.h>
#include <common/sched/thread.h>
#include <common/sync/futex.h>
#include <common/sync/spinlock.h>
#include <common/sync/wait_obj.h>
#include <common/time/time.h>
#include <lib/helpers.h>
#include <lib/list.h>
#include <memory/heap.h>
#include <memory/pagedb.h>
#include <memory/pmm.h>
#include <memory/ptm.h>
#include <memory/vma.h>
#include <stddef.h>
#include <stdint.h>

#define FUTEX_BUCKET_COUNT 256

static_assert((FUTEX_BUCKET_COUNT & (FUTEX_BUCKET_COUNT - 1)) == 0, "FUTEX_BUCKET_COUNT must be a power of two");

typedef enum {
    /// Keyed by the calling process's address space and the virtual address
    FUTEX_KEY_PRIVATE,
    /// Keyed by the physical address of the word's backing frame and its offset within it
    FUTEX_KEY_SHARED,
} futex_key_type_t;

typedef struct {
    futex_key_type_t type;
    union {
        struct {
            vma_address_space_t* address_space;
            uintptr_t address;
        } priv;
        /// @brief The physical address of the futex word, including its offset within the page
        uintptr_t physical;
    };
} futex_key_t;

typedef struct {
    /// @brief Which bucket list this entry is linked into. Never changes for a live entry
    list_node_t bucket_node;
    futex_key_t key;

    wait_obj_t wait_obj;

    /// @brief Number of threads currently blocked on this entry
    /// Protected by the lock of the bucket this entry lives in
    uint32_t ref_count;
} futex_entry_t;

static list_t g_futex_buckets[FUTEX_BUCKET_COUNT];
static spinlock_t g_futex_bucket_locks[FUTEX_BUCKET_COUNT];

static size_t futex_hash(const futex_key_t* key) {
    uint64_t hash;
    if(key->type == FUTEX_KEY_PRIVATE) {
        hash = (uint64_t) key->priv.address;
        hash ^= (uint64_t) (uintptr_t) key->priv.address_space >> 4;
    } else {
        hash = (uint64_t) key->physical;
    }

    hash *= 0x9E3779B97F4A7C15ull;
    hash ^= hash >> 32;
    return (size_t) hash;
}

static size_t futex_bucket(const futex_key_t* key) {
    return futex_hash(key) & (FUTEX_BUCKET_COUNT - 1);
}

static bool futex_key_equal(const futex_key_t* a, const futex_key_t* b) {
    if(a->type != b->type)
        return false;

    if(a->type == FUTEX_KEY_PRIVATE)
        return a->priv.address_space == b->priv.address_space && a->priv.address == b->priv.address;

    return a->physical == b->physical;
}

static uintptr_t futex_frame_base(uintptr_t physical) {
    return physical & ~((uintptr_t) PAGE_SIZE_DEFAULT - 1);
}

static futex_entry_t* futex_entry_acquire_locked(const futex_key_t* key, size_t bucket) {
    list_t* list = &g_futex_buckets[bucket];

    LIST_FOR_EACH(list, node) {
        futex_entry_t* candidate = CONTAINER_OF(node, futex_entry_t, bucket_node);
        if(futex_key_equal(&candidate->key, key)) {
            candidate->ref_count++;
            return candidate;
        }
    }

    futex_entry_t* entry = heap_zalloc(sizeof(futex_entry_t));
    if(entry == nullptr)
        return nullptr;

    entry->key = *key;
    entry->wait_obj = WAIT_OBJ_INIT_SYNCHRONIZATION();
    entry->ref_count = 1;

    if(key->type == FUTEX_KEY_SHARED)
        pagedb_page_ref(futex_frame_base(key->physical) / PAGE_SIZE_DEFAULT);

    list_push_front(list, &entry->bucket_node);
    return entry;
}

static void futex_entry_release_locked(futex_entry_t* entry, size_t bucket) {
    assert(entry->ref_count > 0);

    if(--entry->ref_count == 0) {
        if(entry->key.type == FUTEX_KEY_SHARED)
            pmm_free_page(futex_frame_base(entry->key.physical));

        list_node_delete(&g_futex_buckets[bucket], &entry->bucket_node);
        heap_free(entry, sizeof(futex_entry_t));
    }
}

static bool futex_resolve(futex_key_t* out_key, vma_address_space_t** out_address_space, uintptr_t* out_address, const uint32_t* uaddr, uint32_t flags) {
    thread_t* thread = sched_arch_thread_current();
    process_t* process = thread->process;

    if(process == nullptr)
        return false;

    vma_address_space_t* address_space = process->address_space;
    if(address_space == nullptr || !address_space->is_user)
        return false;

    uintptr_t address = (uintptr_t) uaddr;
    if((address & (sizeof(uint32_t) - 1)) != 0)
        return false;

    vma_protection_t protection;
    if(!vma_get_protection(address_space, address, &protection) || !protection.read)
        return false;

    if(flags & UAPI_FUTEX_PRIVATE_FLAG) {
        out_key->type = FUTEX_KEY_PRIVATE;
        out_key->priv.address_space = address_space;
        out_key->priv.address = address;
    } else {
        uintptr_t physical;
        if(!ptm_physical(address_space, address, &physical)) {
            if(address_space->fix_page == nullptr || address_space->fix_page(address_space, VMA_FAULT_NOT_PRESENT, address) != VMA_FAULT_RESOLVED)
                return false;
            if(!ptm_physical(address_space, address, &physical))
                return false;
        }

        out_key->type = FUTEX_KEY_SHARED;
        out_key->physical = physical;
    }

    *out_address_space = address_space;
    *out_address = address;
    return true;
}

/// @brief Reads the current value of a futex word, resolving a fault if the page is not present
static bool futex_read_word(vma_address_space_t* address_space, uintptr_t address, uint32_t* out_value) {
    return vma_copy_from(out_value, address_space, address, sizeof(uint32_t)) == sizeof(uint32_t);
}

futex_wait_result_t futex_wait(uint32_t* uaddr, uint32_t expected, uint64_t timeout_ns, uint32_t flags) {
    if(flags & ~FUTEX_FLAG_MASK)
        return FUTEX_WAIT_INVALID;

    vma_address_space_t* address_space;
    uintptr_t address;
    futex_key_t key;

    if(!futex_resolve(&key, &address_space, &address, uaddr, flags))
        return FUTEX_WAIT_INVALID;

    size_t bucket = futex_bucket(&key);

    /// Convert the relative timeout into an absolute deadline so it is not restarted by a spurious wake
    uint64_t deadline = FUTEX_TIMEOUT_INFINITE;
    if(timeout_ns != FUTEX_TIMEOUT_INFINITE) {
        uint64_t now = time_get_from_source(TIME_SOURCE_MONOTONIC);
        deadline = timeout_ns > (UINT64_MAX - now) ? UINT64_MAX : now + timeout_ns;
    }

    ipl_t ipl = spinlock_acquire(&g_futex_bucket_locks[bucket]);
    futex_entry_t* entry = futex_entry_acquire_locked(&key, bucket);
    spinlock_release(&g_futex_bucket_locks[bucket], ipl);

    if(entry == nullptr)
        return FUTEX_WAIT_NOMEM;

    futex_wait_result_t result = FUTEX_WAIT_TIMED_OUT;
    bool waited = false;

    for(;;) {
        uint32_t value;
        if(!futex_read_word(address_space, address, &value)) {
            result = FUTEX_WAIT_FAULT;
            break;
        }

        if(value != expected) {
            result = waited ? FUTEX_WAIT_OK : FUTEX_WAIT_AGAIN;
            break;
        }

        uint64_t timeout_ms = UINT64_MAX;
        if(deadline != FUTEX_TIMEOUT_INFINITE) {
            uint64_t now = time_get_from_source(TIME_SOURCE_MONOTONIC);
            if(now >= deadline) {
                result = FUTEX_WAIT_TIMED_OUT;
                break;
            }

            uint64_t remaining_ns = deadline - now;
            timeout_ms = remaining_ns / 1000000;
            if(remaining_ns % 1000000 != 0)
                timeout_ms++;
            if(timeout_ms == 0)
                timeout_ms = 1;
        }

        if(sched_wait_single_interruptible(&entry->wait_obj, timeout_ms)) {
            result = FUTEX_WAIT_INTERRUPTED;
            break;
        }

        waited = true;
    }

    ipl = spinlock_acquire(&g_futex_bucket_locks[bucket]);
    futex_entry_release_locked(entry, bucket);
    spinlock_release(&g_futex_bucket_locks[bucket], ipl);

    return result;
}

futex_wake_result_t futex_wake(uint32_t* uaddr, uint32_t count, uint32_t flags, size_t* out_woken) {
    *out_woken = 0;

    if(flags & ~FUTEX_FLAG_MASK)
        return FUTEX_WAKE_INVALID;

    vma_address_space_t* address_space;
    uintptr_t address;
    futex_key_t key;

    if(!futex_resolve(&key, &address_space, &address, uaddr, flags))
        return FUTEX_WAKE_INVALID;

    size_t bucket = futex_bucket(&key);

    ipl_t ipl = spinlock_acquire(&g_futex_bucket_locks[bucket]);
    list_t* list = &g_futex_buckets[bucket];

    futex_entry_t* entry = nullptr;
    LIST_FOR_EACH(list, node) {
        futex_entry_t* candidate = CONTAINER_OF(node, futex_entry_t, bucket_node);
        if(futex_key_equal(&candidate->key, &key)) {
            entry = candidate;
            break;
        }
    }

    if(entry == nullptr) {
        spinlock_release(&g_futex_bucket_locks[bucket], ipl);
        return FUTEX_WAKE_OK;
    }

    size_t woken = 0;
    for(uint32_t i = 0; i < count; i++) {
        if(!wait_obj_signal(&entry->wait_obj, 1))
            break;
        woken++;
    }

    spinlock_release(&g_futex_bucket_locks[bucket], ipl);

    *out_woken = woken;
    return FUTEX_WAKE_OK;
}
