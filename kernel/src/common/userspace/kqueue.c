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

/// @brief Maximum kqueue watching kqueue nesting before we bail out
#define KQUEUE_MAX_DEPTH 64

/// @brief A registration of interest in a source
typedef struct kqueue_event {
    /// @brief Node in the owning queue's registration list
    list_node_t queue_node;
    /// @brief Node in the owning queue's ready list, valid while @c active
    list_node_t active_node;
    /// @brief Node in the watched file's kq_knotes list, used when it is freed
    list_node_t file_node;

    /// @brief Registration on the watched source's readiness channel
    poll_head_entry_t source_entry;

    kqueue_t* queue;
    /// @note borrowed, the file notifies kqueue before being freed
    fd_store_file_t* file;
    /// @brief The source's readiness channel, or nullptr if it has none
    poll_head_t* source;

    uint64_t ident;
    int16_t filter;
    uint32_t fflags;
    uint64_t udata;

    bool enabled;
    bool oneshot;
    bool clear;
    /// @brief True while queued in @c queue->active, i.e. signalled since last checked
    bool active;
} kqueue_event_t;

typedef struct {
    kqueue_event_t* knote;
    /// @note A reference is held until the event has been delivered
    fd_store_file_t* file;
} kqueue_delivery_t;

/// @brief A knote pulled off a queue's ready list, with its fields copied out
typedef struct {
    kqueue_event_t* knote;
    /// @note a reference is held while this entry is being processed
    fd_store_file_t* file;
    uint64_t ident;
    int16_t filter;
    uint32_t fflags;
    uint64_t udata;
    bool enabled;
} kqueue_ready_t;

typedef struct {
    uapi_kevent_t* events;
    kqueue_delivery_t* delivered;
    size_t capacity;
    size_t count;
} kqueue_scan_t;

static void kqueue_knote_activate(kqueue_event_t* knote);

/// @note Must be called with file->kq_lock held
static bool kqueue_knote_watched_lockless(fd_store_file_t* file, kqueue_event_t* knote) {
    assert_spinlock_held(&file->kq_lock);

    LIST_FOR_EACH(&file->kq_knotes, node) {
        if(node == &knote->file_node) {
            return true;
        }
    }
    return false;
}

/// @brief Unlinks a knote from its source, queue and file
/// @note Must be called with @c knote->file->kq_lock held, which pins the knote
static void kqueue_unlink_event(kqueue_event_t* knote) {
    assert_spinlock_held(&knote->file->kq_lock);
    if(knote->source != nullptr) {
        ipl_t ipl = spinlock_acquire(&knote->source->lock);
        list_node_delete(&knote->source->entries, &knote->source_entry.node);
        spinlock_release(&knote->source->lock, ipl);
    }

    kqueue_t* queue = knote->queue;
    ipl_t ipl = spinlock_acquire(&queue->lock);
    if(knote->active) {
        knote->active = false;
        list_node_delete(&queue->active, &knote->active_node);
    }
    list_node_delete(&queue->events, &knote->queue_node);
    spinlock_release(&queue->lock, ipl);

    list_node_delete(&knote->file->kq_knotes, &knote->file_node);
}

/// @brief Unlinks and frees a knote, if it is still registered
/// @note The caller must hold a reference to @p file (which must be @c knote->file)
static void kqueue_destroy_event(kqueue_event_t* knote, fd_store_file_t* file) {
    ipl_t ipl = spinlock_acquire(&file->kq_lock);
    if(!kqueue_knote_watched_lockless(file, knote)) {
        spinlock_release(&file->kq_lock, ipl);
        return;
    }

    kqueue_unlink_event(knote);
    spinlock_release(&file->kq_lock, ipl);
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

/// @brief Called when the source a knote watches changes state
/// @note The filter is deliberately not evaluated here, this runs with the source's lock held and may run from deferred work.
/// Instead the knote is marked for reevaluation, which happens in the waiting thread's context.
static void kqueue_source_notify(poll_head_entry_t* entry) {
    kqueue_event_t* knote = CONTAINER_OF(entry, kqueue_event_t, source_entry);
    if(!knote->enabled) {
        return;
    }
    kqueue_knote_activate(knote);
}

/// @brief Queues @p knote as ready and propagates the change up the nesting chain
static void kqueue_knote_activate(kqueue_event_t* knote) {
    kqueue_t* queue = knote->queue;

    bool activated = false;
    ipl_t ipl = spinlock_acquire(&queue->lock);
    if(!knote->active) {
        knote->active = true;
        list_push_back(&queue->active, &knote->active_node);
        activated = true;
    }
    spinlock_release(&queue->lock, ipl);

    if(activated) {
        poll_head_notify(&queue->poll_head);
    }
}

static bool kqueue_any_ready(kqueue_t* queue, int depth);

/// @brief Whether the state of @p file currently satisfies @p filter
/// @note Sleeps on the backend's lock
static bool kqueue_file_ready(fd_store_file_t* file, int16_t filter, io_poll_state_t* out_state, int depth) {
    if(depth <= 0) {
        return true;
    }

    io_poll_state_t state;
    if(file->type == FD_STORE_FILE_TYPE_KQUEUE) {
        if(!kqueue_any_ready((kqueue_t*) file->data, depth - 1)) {
            return false;
        }
        state.readable = true;
        state.writable = false;
        state.eof = false;
        state.read_available = 1;
        state.write_available = 0;
    } else if(fd_store_file_poll(file, &state) != VFS_RESULT_OK) {
        return false;
    }

    bool writable = filter == UAPI_EVFILT_WRITE;
    bool ready = writable ? state.writable && file->access.write : state.readable && file->access.read;

    if(out_state != nullptr) {
        *out_state = state;
    }
    return ready;
}

/// @brief Queues @p knote as ready if it is enabled and not already queued
/// @note Only a hint that the source changed, the filter is re-checked when the queue is drained
static void kqueue_knote_mark_ready_locked(kqueue_event_t* knote, bool* out_activated) {
    if(!knote->enabled || knote->active) {
        return;
    }
    knote->active = true;
    list_push_back(&knote->queue->active, &knote->active_node);
    if(out_activated != nullptr) {
        *out_activated = true;
    }
}

/// @brief Drops @p knote off the ready list if it is queued
static void kqueue_knote_mark_idle_locked(kqueue_event_t* knote) {
    if(knote->active) {
        knote->active = false;
        list_node_delete(&knote->queue->active, &knote->active_node);
    }
}


/// @brief Returns true if @p target is reachable from @p start by following registrations that watch other kqueues
static bool kqueue_reaches(kqueue_t* start, kqueue_t* target, fd_store_t* store, int depth) {
    if(start == target) {
        return true;
    }
    if(depth <= 0) {
        return true;
    }

    ipl_t ipl = spinlock_acquire(&start->lock);
    size_t capacity = start->events.count;
    spinlock_release(&start->lock, ipl);

    if(capacity == 0) {
        return false;
    }

    uint64_t* idents = heap_alloc(capacity * sizeof(uint64_t));
    if(idents == nullptr) {
        return true;
    }

    ipl = spinlock_acquire(&start->lock);
    size_t total = start->events.count;
    size_t count = 0;
    LIST_FOR_EACH(&start->events, node) {
        if(count == capacity) {
            break;
        }
        kqueue_event_t* knote = CONTAINER_OF(node, kqueue_event_t, queue_node);
        idents[count++] = knote->ident;
    }
    spinlock_release(&start->lock, ipl);

    if(total > capacity) {
        heap_free(idents, capacity * sizeof(uint64_t));
        return true;
    }

    bool reached = false;
    for(size_t i = 0; i < count && !reached; i++) {
        fd_store_file_t* file = fd_store_get_fd(store, (uint32_t) idents[i], nullptr);
        if(file != nullptr) {
            if(file->type == FD_STORE_FILE_TYPE_KQUEUE) {
                reached = kqueue_reaches((kqueue_t*) file->data, target, store, depth - 1);
            }
            fd_store_file_put(file);
        }
    }

    heap_free(idents, capacity * sizeof(uint64_t));
    return reached;
}

/// @brief Applies a single changelist entry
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
    if(writable ? !file->access.write : !file->access.read) {
        result = -SYSCALL_ERROR_BADF;
        goto done;
    }

    /// Watching another kqueue is allowed but the graph must stay acyclic or activation would recurse
    if((change->flags & UAPI_EV_ADD) != 0 && file->type == FD_STORE_FILE_TYPE_KQUEUE && kqueue_reaches((kqueue_t*) file->data, queue, store, KQUEUE_MAX_DEPTH)) {
        result = -SYSCALL_ERROR_INVAL;
        goto done;
    }

    if((change->flags & UAPI_EV_DELETE) != 0) {
        ipl_t ipl = spinlock_acquire(&file->kq_lock);
        spinlock_acquire_at_dpc_level(&queue->lock);
        kqueue_event_t* knote = kqueue_find_event_lockless(queue, change->ident, change->filter);
        spinlock_release_from_dpc_level(&queue->lock);

        if(knote == nullptr) {
            spinlock_release(&file->kq_lock, ipl);
            result = -SYSCALL_ERROR_NOENT;
            goto done;
        }

        /// The knote cannot be freed while file->kq_lock is held
        kqueue_unlink_event(knote);
        spinlock_release(&file->kq_lock, ipl);
        heap_free(knote, sizeof(kqueue_event_t));
        goto done;
    }

    if((change->flags & UAPI_EV_ADD) != 0) {
        bool activate = false;
        kqueue_event_t* knote = nullptr;
        poll_head_t* source = nullptr;

        ipl_t ipl = spinlock_acquire(&file->kq_lock);
        spinlock_acquire_at_dpc_level(&queue->lock);
        knote = kqueue_find_event_lockless(queue, change->ident, change->filter);
        if(knote == nullptr) {
            knote = heap_alloc(sizeof(kqueue_event_t));
            if(knote == nullptr) {
                spinlock_release_from_dpc_level(&queue->lock);
                spinlock_release(&file->kq_lock, ipl);
                result = -SYSCALL_ERROR_NOMEM;
                goto done;
            }

            memory_zero(knote, sizeof(kqueue_event_t));
            knote->queue = queue;
            knote->file = file;
            knote->ident = change->ident;
            knote->filter = change->filter;
            knote->source = fd_store_file_get_poll_head(file, writable);
            knote->source_entry.notify = kqueue_source_notify;
            source = knote->source;

            list_push_back(&queue->events, &knote->queue_node);
            list_push_back(&file->kq_knotes, &knote->file_node);
        }

        knote->fflags = change->fflags;
        knote->udata = change->udata;
        knote->oneshot = (change->flags & UAPI_EV_ONESHOT) != 0;
        knote->clear = (change->flags & UAPI_EV_CLEAR) != 0;
        knote->enabled = (change->flags & UAPI_EV_DISABLE) == 0;

        /// Mark it ready and let the drain reevaluate the filter in process context, the filter may sleep so it cannot run under these locks
        if(knote->enabled) {
            kqueue_knote_mark_ready_locked(knote, &activate);
        } else {
            kqueue_knote_mark_idle_locked(knote);
        }
        spinlock_release_from_dpc_level(&queue->lock);

        if(source != nullptr) {
            poll_head_register(source, &knote->source_entry);
        }
        spinlock_release(&file->kq_lock, ipl);

        if(activate) {
            poll_head_notify(&queue->poll_head);
        }
        goto done;
    }

    {
        bool activate = false;
        kqueue_event_t* knote = nullptr;

        ipl_t ipl = spinlock_acquire(&file->kq_lock);
        spinlock_acquire_at_dpc_level(&queue->lock);
        knote = kqueue_find_event_lockless(queue, change->ident, change->filter);
        if(knote == nullptr) {
            result = -SYSCALL_ERROR_NOENT;
        } else {
            if((change->flags & UAPI_EV_ENABLE) != 0) {
                knote->enabled = true;
            }
            if((change->flags & UAPI_EV_DISABLE) != 0) {
                knote->enabled = false;
            }

            if(knote->enabled) {
                kqueue_knote_mark_ready_locked(knote, &activate);
            } else {
                kqueue_knote_mark_idle_locked(knote);
            }
        }
        spinlock_release_from_dpc_level(&queue->lock);
        spinlock_release(&file->kq_lock, ipl);

        if(activate) {
            poll_head_notify(&queue->poll_head);
        }
    }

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

/// @brief Moves up to @p capacity ready knotes off @p queue into @p ready
static size_t kqueue_collect_ready(kqueue_t* queue, kqueue_ready_t* ready, size_t capacity) {
    size_t count = 0;

    ipl_t ipl = spinlock_acquire(&queue->lock);
    while(count < capacity) {
        list_node_t* node = list_pop_front(&queue->active);
        if(node == nullptr) {
            break;
        }

        kqueue_event_t* knote = CONTAINER_OF(node, kqueue_event_t, active_node);
        knote->active = false;

        ready[count].knote = knote;
        ready[count].file = fd_store_file_get(knote->file);
        ready[count].ident = knote->ident;
        ready[count].filter = knote->filter;
        ready[count].fflags = knote->fflags;
        ready[count].udata = knote->udata;
        ready[count].enabled = knote->enabled;
        count++;
    }
    spinlock_release(&queue->lock, ipl);

    return count;
}

/// @brief Reevaluates the ready knotes and builds the event array
static void kqueue_scan(kqueue_t* queue, fd_store_t* store, kqueue_scan_t* scan, kqueue_ready_t* ready, size_t capacity) {
    kqueue_release_delivered(scan);
    scan->count = 0;

    size_t count = kqueue_collect_ready(queue, ready, capacity);

    for(size_t i = 0; i < count; i++) {
        kqueue_ready_t* entry = &ready[i];
        fd_store_file_t* file = entry->file;

        /// A descriptor may have been closed and its number reused
        fd_store_file_t* current = fd_store_get_fd(store, (uint32_t) entry->ident, nullptr);
        if(current != file) {
            if(current != nullptr) {
                fd_store_file_put(current);
            }
            kqueue_destroy_event(entry->knote, file);
            fd_store_file_put(file);
            continue;
        }
        fd_store_file_put(current);

        if(!entry->enabled) {
            fd_store_file_put(file);
            continue;
        }

        io_poll_state_t state;
        if(!kqueue_file_ready(file, entry->filter, &state, KQUEUE_MAX_DEPTH)) {
            fd_store_file_put(file);
            continue;
        }

        bool writable = entry->filter == UAPI_EVFILT_WRITE;
        uapi_kevent_t* out = &scan->events[scan->count];
        out->ident = entry->ident;
        out->filter = entry->filter;
        out->flags = state.eof ? UAPI_EV_EOF : 0;
        out->fflags = entry->fflags;
        out->data = writable ? (int64_t) state.write_available : (int64_t) state.read_available;
        out->udata = entry->udata;
        scan->delivered[scan->count] = (kqueue_delivery_t) { .knote = entry->knote, .file = file };
        scan->count++;

        /// The reference is now owned by the delivery
    }
}

/// @brief Applies EV_ONESHOT/EV_CLEAR
static void kqueue_apply_delivery(kqueue_t* queue, kqueue_scan_t* scan) {
    for(size_t i = 0; i < scan->count; i++) {
        kqueue_event_t* knote = scan->delivered[i].knote;
        if(knote == nullptr) {
            continue;
        }

        fd_store_file_t* file = scan->delivered[i].file;

        bool destroy = false;
        bool reactivate = false;

        /// file->kq_lock pins the knote, so it stays valid for this iteration
        ipl_t ipl = spinlock_acquire(&file->kq_lock);
        if(kqueue_knote_watched_lockless(file, knote)) {
            if(knote->oneshot) {
                kqueue_unlink_event(knote);
                destroy = true;
            } else if(knote->clear) {
                /// EV_CLEAR: only report again after a fresh notification
                ipl_t ipl = spinlock_acquire(&queue->lock);
                if(knote->active) {
                    knote->active = false;
                    list_node_delete(&queue->active, &knote->active_node);
                }
                spinlock_release(&queue->lock, ipl);
            } else {
                /// Level: stay ready for the next wait until the state goes away
                ipl_t ipl = spinlock_acquire(&queue->lock);
                if(!knote->active) {
                    knote->active = true;
                    list_push_back(&queue->active, &knote->active_node);
                }
                spinlock_release(&queue->lock, ipl);
                reactivate = true;
            }
        }
        spinlock_release(&file->kq_lock, ipl);

        if(destroy) {
            heap_free(knote, sizeof(kqueue_event_t));
        }
        if(reactivate) {
            poll_head_notify(&queue->poll_head);
        }
    }
}

kqueue_t* kqueue_create() {
    kqueue_t* queue = heap_alloc(sizeof(kqueue_t));
    if(queue == nullptr) {
        return nullptr;
    }

    queue->lock = SPINLOCK_INIT;
    queue->events = LIST_INIT;
    queue->active = LIST_INIT;
    poll_head_init(&queue->poll_head);
    return queue;
}

void kqueue_file_closing(fd_store_file_t* file) {
    while(true) {
        ipl_t ipl = spinlock_acquire(&file->kq_lock);
        list_node_t* node = file->kq_knotes.head;
        if(node == nullptr) {
            spinlock_release(&file->kq_lock, ipl);
            break;
        }

        kqueue_event_t* knote = CONTAINER_OF(node, kqueue_event_t, file_node);

        kqueue_unlink_event(knote);
        spinlock_release(&file->kq_lock, ipl);
        heap_free(knote, sizeof(kqueue_event_t));
    }
}

static void kqueue_release(fd_store_file_t* file) {
    kqueue_t* queue = file->data;

    while(true) {
        ipl_t ipl = spinlock_acquire(&queue->lock);
        list_node_t* node = queue->events.head;
        kqueue_event_t* knote = node != nullptr ? CONTAINER_OF(node, kqueue_event_t, queue_node) : nullptr;
        fd_store_file_t* watched = knote != nullptr ? fd_store_file_get(knote->file) : nullptr;
        spinlock_release(&queue->lock, ipl);

        if(knote == nullptr) {
            break;
        }

        kqueue_destroy_event(knote, watched);
        fd_store_file_put(watched);
    }

    heap_free(queue, sizeof(kqueue_t));
}

/// @brief A copy of a knote's readiness relevant fields
typedef struct {
    fd_store_file_t* file;
    int16_t filter;
    bool enabled;
    bool clear;
    bool active;
} kqueue_ready_snapshot_t;

/// @brief Whether any enabled registration on @p queue is currently ready
static bool kqueue_any_ready(kqueue_t* queue, int depth) {
    if(depth <= 0) {
        return true;
    }

    ipl_t ipl = spinlock_acquire(&queue->lock);
    size_t capacity = queue->events.count;
    if(capacity == 0) {
        spinlock_release(&queue->lock, ipl);
        return false;
    }

    kqueue_ready_snapshot_t* snapshots = heap_alloc(capacity * sizeof(kqueue_ready_snapshot_t));
    if(snapshots == nullptr) {
        spinlock_release(&queue->lock, ipl);
        return true;
    }

    size_t count = 0;
    LIST_FOR_EACH(&queue->events, node) {
        if(count == capacity) {
            break;
        }
        kqueue_event_t* knote = CONTAINER_OF(node, kqueue_event_t, queue_node);
        snapshots[count].file = fd_store_file_get(knote->file);
        snapshots[count].filter = knote->filter;
        snapshots[count].enabled = knote->enabled;
        snapshots[count].clear = knote->clear;
        snapshots[count].active = knote->active;
        count++;
    }
    spinlock_release(&queue->lock, ipl);

    bool ready = false;
    for(size_t i = 0; i < count; i++) {
        kqueue_ready_snapshot_t* snapshot = &snapshots[i];
        if(!ready && snapshot->enabled && (!snapshot->clear || snapshot->active) && kqueue_file_ready(snapshot->file, snapshot->filter, nullptr, depth)) {
            ready = true;
        }
        fd_store_file_put(snapshot->file);
    }

    heap_free(snapshots, capacity * sizeof(kqueue_ready_snapshot_t));
    return ready;
}

/// @brief Reports the kqueue as readable while any watched descriptor is ready
static vfs_result_t kqueue_poll(fd_store_file_t* file, io_poll_state_t* out_state) {
    kqueue_t* queue = file->data;
    bool ready = kqueue_any_ready(queue, KQUEUE_MAX_DEPTH);

    out_state->readable = ready;
    out_state->writable = false;
    out_state->eof = false;
    out_state->read_available = ready ? 1 : 0;
    out_state->write_available = 0;
    return VFS_RESULT_OK;
}

static poll_head_t* kqueue_get_poll_head(fd_store_file_t* file, bool write) {
    (void) write;
    kqueue_t* queue = file->data;
    return &queue->poll_head;
}

const fd_store_file_ops_t g_kqueue_file_ops = {
    .poll = kqueue_poll,
    .get_poll_head = kqueue_get_poll_head,
    .release = kqueue_release,
};

syscall_ret_t kqueue_kevent(kqueue_t* queue, fd_store_t* store, const uapi_kevent_t* changes, size_t change_count, uapi_kevent_t* events, size_t event_count, uint64_t timeout_ms) {
    if(event_count > UAPI_LIMITS_ARG_MAX / sizeof(uapi_kevent_t)) {
        return SYSCALL_RET_ERROR(SYSCALL_ERROR_TOO_BIG);
    }

    uapi_kevent_t* out_events = nullptr;
    kqueue_delivery_t* delivered = nullptr;
    kqueue_ready_t* ready = nullptr;
    int64_t result = 0;

    kqueue_scan_t scan = {
        .events = nullptr,
        .delivered = nullptr,
        .capacity = event_count,
        .count = 0,
    };

    if(event_count != 0) {
        out_events = heap_alloc(event_count * sizeof(uapi_kevent_t));
        delivered = heap_alloc(event_count * sizeof(kqueue_delivery_t));
        ready = heap_alloc(event_count * sizeof(kqueue_ready_t));
        if(out_events == nullptr || delivered == nullptr || ready == nullptr) {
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

    uint64_t deadline_ms = UINT64_MAX;
    if(timeout_ms != UINT64_MAX) {
        uint64_t now_ms = time_monotonic_ns() / 1000000;
        deadline_ms = timeout_ms > UINT64_MAX - now_ms ? UINT64_MAX : now_ms + timeout_ms;
    }

    bool interrupted = false;
    while(true) {
        kqueue_scan(queue, store, &scan, ready, event_count);
        if(scan.count != 0) {
            break;
        }
        if(interrupted) {
            result = -SYSCALL_ERROR_INTR;
            goto cleanup;
        }
        if(timeout_ms == 0) {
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

        /// Clear the wakeup before sleeping so we cannot miss an activation
        wait_obj_reset(&queue->poll_head.wait);

        /// A readiness change may have arrived while it was being cleared
        kqueue_scan(queue, store, &scan, ready, event_count);
        if(scan.count != 0) {
            break;
        }

        wait_obj_t* wait_obj = &queue->poll_head.wait;
        interrupted = sched_wait_multiple_interruptible(&wait_obj, 1, WAIT_OBJ_WAIT_ANY, remaining_ms);
    }

    result = scan.count;

deliver:
    kqueue_apply_delivery(queue, &scan);

    if(result > 0) {
        memory_copy(events, out_events, (size_t) result * sizeof(uapi_kevent_t));
    }

cleanup:
    kqueue_release_delivered(&scan);
    if(ready != nullptr) {
        heap_free(ready, event_count * sizeof(kqueue_ready_t));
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
