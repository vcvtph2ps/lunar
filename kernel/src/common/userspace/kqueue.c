#include <common/assert.h>
#include <common/sched/sched.h>
#include <common/sync/spinlock.h>
#include <common/sync/wait_obj.h>
#include <common/time/time.h>
#include <common/userspace/fd_store.h>
#include <common/userspace/kqueue.h>
#include <common/userspace/userspace.h>
#include <lib/helpers.h>
#include <lib/string.h>
#include <memory/heap.h>
#include <stddef.h>
#include <stdint.h>
#include <uapi/event.h>
#include <uapi/limits.h>

#define KQUEUE_CHANGE_FLAGS (UAPI_EV_ADD | UAPI_EV_DELETE | UAPI_EV_ENABLE | UAPI_EV_DISABLE | UAPI_EV_ONESHOT | UAPI_EV_CLEAR | UAPI_EV_RECEIPT)

typedef struct kqueue_event {
    list_node_t queue_node;
    list_node_t file_node;

    kqueue_t* queue;
    /// @note borrowed, the file notifies kqueue before being freed
    fd_store_file_t* file;

    uint64_t ident;
    int16_t filter;
    uint32_t fflags;
    uint64_t udata;

    bool enabled;
    bool oneshot;
    bool clear;
    /// @brief Set after an EV_CLEAR event was delivered, until it's signaled again
    bool clear_waiting;
} kqueue_event_t;

typedef struct {
    kqueue_event_t* knote;
    /// @note A reference is held until the event has been delivered
    fd_store_file_t* file;
} kqueue_delivery_t;

typedef struct {
    kqueue_event_t* knote;
    // @note a reference is held for the snapshot's lifetime
    fd_store_file_t* file;
    uint64_t ident;
    int16_t filter;
    uint32_t fflags;
    uint64_t udata;
    bool enabled;
    bool clear_waiting;
    wait_obj_t* wait_obj;
} kqueue_snapshot_t;

typedef struct {
    uapi_kevent_t* events;
    kqueue_delivery_t* delivered;
    size_t capacity;
    size_t count;

    wait_obj_t** wait_objs;
    size_t wait_capacity;
    size_t wait_count;
} kqueue_scan_t;

/// @note Must be called with queue->lock held
static bool kqueue_knote_present_lockless(kqueue_t* queue, kqueue_event_t* knote) {
    assert_spinlock_held(&queue->lock);

    LIST_FOR_EACH(&queue->events, node) {
        if(CONTAINER_OF(node, kqueue_event_t, queue_node) == knote) {
            return true;
        }
    }
    return false;
}

/// @note Must be called with knote->file->kq_lock and knote->queue->lock held
static void kqueue_destroy_event_lockless(kqueue_event_t* knote) {
    assert_spinlock_held(&knote->file->kq_lock);
    assert_spinlock_held(&knote->queue->lock);

    list_node_delete(&knote->queue->events, &knote->queue_node);
    list_node_delete(&knote->file->kq_knotes, &knote->file_node);
    heap_free(knote, sizeof(kqueue_event_t));
}

/// @note Must be called with queue->lock held
static kqueue_event_t* kqueue_find_event_lockless(kqueue_t* queue, uint64_t ident, int16_t filter) {
    assert_spinlock_held(&queue->lock);

    LIST_FOR_EACH(&queue->events, node) {
        kqueue_event_t* knote = CONTAINER_OF(node, kqueue_event_t, queue_node);
        if(knote->ident == ident && knote->filter == filter) {
            return knote;
        }
    }
    return nullptr;
}

/// @brief Applies a single changelist entry
/// @return Zero on success, or a negative syscall error code
static int64_t kqueue_change(kqueue_t* queue, fd_store_t* store, const uapi_kevent_t* change) {
    if((change->flags & ~(uint16_t) KQUEUE_CHANGE_FLAGS) != 0 || ((change->flags & UAPI_EV_ADD) != 0 && (change->flags & UAPI_EV_DELETE) != 0)) {
        return -SYSCALL_ERROR_INVAL;
    }

    if(change->filter != UAPI_EVFILT_READ && change->filter != UAPI_EVFILT_WRITE) {
        user_assert(false && "unimplemented kqueue filter");
    }

    if(change->ident > UINT32_MAX) {
        return -SYSCALL_ERROR_BADF;
    }

    fd_store_file_t* file = fd_store_get_fd(store, (uint32_t) change->ident, nullptr);
    if(file == nullptr) {
        return -SYSCALL_ERROR_BADF;
    }

    int64_t result = 0;
    bool writable = change->filter == UAPI_EVFILT_WRITE;
    if(file->type == FD_STORE_FILE_TYPE_KQUEUE || (writable ? !file->access.write : !file->access.read)) {
        result = -SYSCALL_ERROR_BADF;
        goto done;
    }

    spinlock_lock(&file->kq_lock);
    spinlock_lock(&queue->lock);

    if((change->flags & UAPI_EV_DELETE) != 0) {
        kqueue_event_t* knote = kqueue_find_event_lockless(queue, change->ident, change->filter);
        if(knote == nullptr) {
            result = -SYSCALL_ERROR_NOENT;
        } else {
            kqueue_destroy_event_lockless(knote);
        }
        goto unlock;
    }

    if((change->flags & UAPI_EV_ADD) != 0) {
        kqueue_event_t* knote = kqueue_find_event_lockless(queue, change->ident, change->filter);
        if(knote == nullptr) {
            knote = heap_alloc(sizeof(kqueue_event_t));
            if(knote == nullptr) {
                result = -SYSCALL_ERROR_NOMEM;
                goto unlock;
            }

            memory_zero(knote, sizeof(kqueue_event_t));
            knote->queue = queue;
            knote->file = file;
            knote->ident = change->ident;
            knote->filter = change->filter;

            list_push_back(&queue->events, &knote->queue_node);
            list_push_back(&file->kq_knotes, &knote->file_node);
        }

        knote->fflags = change->fflags;
        knote->udata = change->udata;
        knote->oneshot = (change->flags & UAPI_EV_ONESHOT) != 0;
        knote->clear = (change->flags & UAPI_EV_CLEAR) != 0;
        knote->clear_waiting = false;
        knote->enabled = (change->flags & UAPI_EV_DISABLE) == 0;
        goto unlock;
    }

    {
        kqueue_event_t* knote = kqueue_find_event_lockless(queue, change->ident, change->filter);
        if(knote == nullptr) {
            result = -SYSCALL_ERROR_NOENT;
        } else {
            if((change->flags & UAPI_EV_ENABLE) != 0) {
                knote->enabled = true;
            }
            if((change->flags & UAPI_EV_DISABLE) != 0) {
                knote->enabled = false;
            }
        }
    }

unlock:
    spinlock_unlock(&queue->lock);
    spinlock_unlock(&file->kq_lock);
done:
    fd_store_file_put(file);
    return result;
}

static void kqueue_record_receipt(kqueue_scan_t* scan, const uapi_kevent_t* change, syscall_err_t error) {
    if(scan->count == scan->capacity) {
        return;
    }

    uapi_kevent_t* out = &scan->events[scan->count];
    out->ident = change->ident;
    out->filter = change->filter;
    out->flags = UAPI_EV_ERROR;
    out->fflags = change->fflags;
    out->data = error;
    out->udata = change->udata;
    scan->delivered[scan->count] = (kqueue_delivery_t) { .knote = nullptr, .file = nullptr };
    scan->count++;
}

static void kqueue_release_delivered(kqueue_scan_t* scan) {
    for(size_t i = 0; i < scan->count; i++) {
        fd_store_file_put(scan->delivered[i].file);
        scan->delivered[i].file = nullptr;
    }
}

/// @brief Copies the current registration list into ref counted snapshots
static void kqueue_snapshot(kqueue_t* queue, kqueue_snapshot_t* snapshots, size_t capacity, size_t* out_count) {
    spinlock_lock(&queue->lock);
    size_t count = queue->events.count;
    if(count > capacity) {
        count = capacity;
    }

    size_t index = 0;
    LIST_FOR_EACH(&queue->events, node) {
        if(index == count) {
            break;
        }

        kqueue_event_t* knote = CONTAINER_OF(node, kqueue_event_t, queue_node);
        kqueue_snapshot_t* snapshot = &snapshots[index++];
        snapshot->knote = knote;
        snapshot->file = fd_store_file_get(knote->file);
        snapshot->ident = knote->ident;
        snapshot->filter = knote->filter;
        snapshot->fflags = knote->fflags;
        snapshot->udata = knote->udata;
        snapshot->enabled = knote->enabled;
        snapshot->clear_waiting = knote->clear_waiting;
        snapshot->wait_obj = nullptr;
    }
    spinlock_unlock(&queue->lock);

    *out_count = index;
}

static void kqueue_scan(kqueue_t* queue, fd_store_t* store, kqueue_scan_t* scan, kqueue_snapshot_t* snapshots, size_t capacity) {
    kqueue_release_delivered(scan);

    size_t snapshot_count = 0;
    kqueue_snapshot(queue, snapshots, capacity, &snapshot_count);

    scan->count = 0;
    scan->wait_count = 0;

    for(size_t i = 0; i < snapshot_count; i++) {
        kqueue_snapshot_t* snapshot = &snapshots[i];
        kqueue_event_t* knote = snapshot->knote;
        fd_store_file_t* file = snapshot->file;

        /// A descriptor may have been closed and its number reused
        fd_store_file_t* current = fd_store_get_fd(store, (uint32_t) snapshot->ident, nullptr);
        if(current != file) {
            if(current != nullptr) {
                fd_store_file_put(current);
            }
            spinlock_lock(&file->kq_lock);
            spinlock_lock(&queue->lock);
            if(kqueue_knote_present_lockless(queue, knote) && knote->file == file) {
                kqueue_destroy_event_lockless(knote);
            }
            spinlock_unlock(&queue->lock);
            spinlock_unlock(&file->kq_lock);
            fd_store_file_put(file);
            continue;
        }
        fd_store_file_put(current);

        if(!snapshot->enabled) {
            fd_store_file_put(file);
            continue;
        }

        io_poll_state_t state;
        if(fd_store_file_poll(file, &state) != VFS_RESULT_OK) {
            fd_store_file_put(file);
            continue;
        }

        bool writable = snapshot->filter == UAPI_EVFILT_WRITE;
        wait_obj_t* wait_obj = fd_store_file_get_poll_wait_obj(file, writable);
        snapshot->wait_obj = wait_obj;

        bool ready = writable ? state.writable && file->access.write : state.readable && file->access.read;
        uint64_t data = writable ? state.write_available : state.read_available;

        /// EV_CLEAR only reports an event after a fresh notification
        if(snapshot->clear_waiting && (wait_obj == nullptr || !wait_obj_is_signaled(wait_obj))) {
            ready = false;
        }

        bool keep_file = false;
        if(ready && scan->count < scan->capacity) {
            uapi_kevent_t* out = &scan->events[scan->count];
            out->ident = snapshot->ident;
            out->filter = snapshot->filter;
            out->flags = state.eof ? UAPI_EV_EOF : 0;
            out->fflags = snapshot->fflags;
            out->data = data;
            out->udata = snapshot->udata;
            scan->delivered[scan->count] = (kqueue_delivery_t) { .knote = knote, .file = file };
            scan->count++;
            keep_file = true;
        } else if(!ready && wait_obj != nullptr) {
            bool present = false;
            for(size_t j = 0; j < scan->wait_count; j++) {
                if(scan->wait_objs[j] == wait_obj) {
                    present = true;
                    break;
                }
            }
            if(!present && scan->wait_count < scan->wait_capacity) {
                scan->wait_objs[scan->wait_count++] = wait_obj;
            }
        }

        if(!keep_file) {
            fd_store_file_put(file);
        }
    }
}

static void kqueue_apply_delivery(kqueue_t* queue, kqueue_scan_t* scan) {
    for(size_t i = 0; i < scan->count; i++) {
        kqueue_event_t* knote = scan->delivered[i].knote;
        if(knote == nullptr) {
            continue;
        }

        fd_store_file_t* file = scan->delivered[i].file;
        spinlock_lock(&file->kq_lock);
        spinlock_lock(&queue->lock);
        if(kqueue_knote_present_lockless(queue, knote)) {
            if(knote->oneshot) {
                kqueue_destroy_event_lockless(knote);
            } else if(knote->clear) {
                knote->clear_waiting = true;
                wait_obj_t* wait_obj = fd_store_file_get_poll_wait_obj(knote->file, knote->filter == UAPI_EVFILT_WRITE);
                if(wait_obj != nullptr) {
                    wait_obj_reset(wait_obj);
                }
            }
        }
        spinlock_unlock(&queue->lock);
        spinlock_unlock(&file->kq_lock);
    }
}

kqueue_t* kqueue_create() {
    kqueue_t* queue = heap_alloc(sizeof(kqueue_t));
    if(queue == nullptr) {
        return nullptr;
    }

    queue->lock = SPINLOCK_INIT;
    queue->events = LIST_INIT;
    return queue;
}

void kqueue_file_closing(fd_store_file_t* file) {
    while(true) {
        spinlock_lock(&file->kq_lock);
        list_node_t* node = list_pop(&file->kq_knotes);
        if(node == nullptr) {
            spinlock_unlock(&file->kq_lock);
            break;
        }

        kqueue_event_t* knote = CONTAINER_OF(node, kqueue_event_t, file_node);
        kqueue_t* queue = knote->queue;
        spinlock_lock(&queue->lock);
        list_node_delete(&queue->events, &knote->queue_node);
        spinlock_unlock(&queue->lock);
        spinlock_unlock(&file->kq_lock);
        heap_free(knote, sizeof(kqueue_event_t));
    }
}

static void kqueue_release(fd_store_file_t* file) {
    kqueue_t* queue = file->data;

    while(true) {
        spinlock_lock(&queue->lock);
        kqueue_event_t* knote = nullptr;
        LIST_FOR_EACH(&queue->events, node) {
            knote = CONTAINER_OF(node, kqueue_event_t, queue_node);
            break;
        }
        fd_store_file_t* watched = knote != nullptr ? fd_store_file_get(knote->file) : nullptr;
        spinlock_unlock(&queue->lock);

        if(knote == nullptr) {
            break;
        }

        spinlock_lock(&watched->kq_lock);
        spinlock_lock(&queue->lock);
        if(kqueue_knote_present_lockless(queue, knote)) {
            kqueue_destroy_event_lockless(knote);
        }
        spinlock_unlock(&queue->lock);
        spinlock_unlock(&watched->kq_lock);
        fd_store_file_put(watched);
    }

    heap_free(queue, sizeof(kqueue_t));
}

static vfs_result_t kqueue_poll(fd_store_file_t* file, io_poll_state_t* out_state) {
    (void) file;
    (void) out_state;
    return VFS_RESULT_ERR_UNSUPPORTED;
}

const fd_store_file_ops_t g_kqueue_file_ops = {
    .poll = kqueue_poll,
    .release = kqueue_release,
};

syscall_ret_t kqueue_kevent(kqueue_t* queue, fd_store_t* store, const uapi_kevent_t* changes, size_t change_count, uapi_kevent_t* events, size_t event_count, uint64_t timeout_ms) {
    if(event_count > UAPI_LIMITS_ARG_MAX / sizeof(uapi_kevent_t)) {
        return SYSCALL_RET_ERROR(SYSCALL_ERROR_TOO_BIG);
    }

    uapi_kevent_t* out_events = nullptr;
    kqueue_delivery_t* delivered = nullptr;
    kqueue_snapshot_t* snapshots = nullptr;
    wait_obj_t** wait_objs = nullptr;
    size_t max_snapshots = 0;
    int64_t result = 0;

    kqueue_scan_t scan = {
        .events = nullptr,
        .delivered = nullptr,
        .capacity = event_count,
        .count = 0,
        .wait_objs = nullptr,
        .wait_capacity = 0,
        .wait_count = 0,
    };

    if(event_count != 0) {
        out_events = heap_alloc(event_count * sizeof(uapi_kevent_t));
        delivered = heap_alloc(event_count * sizeof(kqueue_delivery_t));
        if(out_events == nullptr || delivered == nullptr) {
            result = -SYSCALL_ERROR_NOMEM;
            goto cleanup;
        }
    }

    scan.events = out_events;
    scan.delivered = delivered;

    for(size_t i = 0; i < change_count; i++) {
        int64_t change_result = kqueue_change(queue, store, &changes[i]);
        if(change_result < 0) {
            kqueue_record_receipt(&scan, &changes[i], (syscall_err_t) -change_result);
        } else if((changes[i].flags & UAPI_EV_RECEIPT) != 0) {
            kqueue_record_receipt(&scan, &changes[i], 0);
        }
    }

    /// Changelist failures are reported immediately
    if(scan.count != 0 || event_count == 0) {
        result = scan.count;
        goto deliver;
    }

    /// Changes may have added or deleted registrations, so count them afterwards
    spinlock_lock(&queue->lock);
    max_snapshots = queue->events.count;
    spinlock_unlock(&queue->lock);

    /// Every registration can contribute a notification object
    scan.wait_capacity = max_snapshots;
    if(scan.wait_capacity != 0) {
        wait_objs = heap_alloc(scan.wait_capacity * sizeof(wait_obj_t*));
        if(wait_objs == nullptr) {
            result = -SYSCALL_ERROR_NOMEM;
            goto cleanup;
        }
    }
    scan.wait_objs = wait_objs;

    if(max_snapshots != 0) {
        snapshots = heap_alloc(max_snapshots * sizeof(kqueue_snapshot_t));
        if(snapshots == nullptr) {
            result = -SYSCALL_ERROR_NOMEM;
            goto cleanup;
        }
    }

    uint64_t deadline_ms = UINT64_MAX;
    if(timeout_ms != UINT64_MAX) {
        uint64_t now_ms = time_monotonic_ns() / 1000000;
        deadline_ms = timeout_ms > UINT64_MAX - now_ms ? UINT64_MAX : now_ms + timeout_ms;
    }

    bool interrupted = false;
    while(true) {
        kqueue_scan(queue, store, &scan, snapshots, max_snapshots);
        if(scan.count != 0) {
            break;
        }
        if(interrupted) {
            result = -SYSCALL_ERROR_INTR;
            goto cleanup;
        }
        if(timeout_ms == 0 || scan.wait_count == 0) {
            break;
        }

        uint64_t remaining_ms = UINT64_MAX;
        if(deadline_ms != UINT64_MAX) {
            uint64_t now_ms = time_monotonic_ns() / 1000000;
            if(now_ms >= deadline_ms) {
                break;
            }
            remaining_ms = deadline_ms - now_ms;
        }

        /// Clear notifications before sleeping
        for(size_t i = 0; i < scan.wait_count; i++) {
            wait_obj_reset(scan.wait_objs[i]);
        }

        /// A readiness change may have arrived while the objects were being reset
        kqueue_scan(queue, store, &scan, snapshots, max_snapshots);
        if(scan.count != 0 || scan.wait_count == 0) {
            break;
        }

        sched_wait_multiple_interruptible(scan.wait_objs, scan.wait_count, WAIT_OBJ_WAIT_ANY, remaining_ms);
        interrupted = sched_thread_interrupted();
    }

    result = scan.count;

deliver:
    kqueue_apply_delivery(queue, &scan);

    if(result > 0) {
        memory_copy(events, out_events, (size_t) result * sizeof(uapi_kevent_t));
    }

cleanup:
    kqueue_release_delivered(&scan);
    if(snapshots != nullptr) {
        heap_free(snapshots, max_snapshots * sizeof(kqueue_snapshot_t));
    }
    if(wait_objs != nullptr) {
        heap_free(wait_objs, scan.wait_capacity * sizeof(wait_obj_t*));
    }
    if(delivered != nullptr) {
        heap_free(delivered, event_count * sizeof(kqueue_delivery_t));
    }
    if(out_events != nullptr) {
        heap_free(out_events, event_count * sizeof(uapi_kevent_t));
    }

    if(result < 0) {
        return SYSCALL_RET_ERROR((syscall_err_t) -result);
    }
    return SYSCALL_RET_VALUE((uint64_t) result);
}
