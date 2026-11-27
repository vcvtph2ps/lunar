#pragma once

#include <common/sync/spinlock.h>
#include <common/userspace/fd_store.h>
#include <lib/list.h>
#include <stddef.h>
#include <stdint.h>
#include <uapi/event.h>

typedef struct kqueue {
    /// @brief Protects the event list and the knotes belonging to this queue
    spinlock_t lock;

    /// @brief Events registered with this instance
    list_t events;
} kqueue_t;

extern const fd_store_file_ops_t g_kqueue_file_ops;

kqueue_t* kqueue_create();

/// @brief Drops every registration watching a file that is about to be freed
void kqueue_file_closing(fd_store_file_t* file);

/**
 * @brief Applies changes and waits for events on a kqueue
 * @return The number of events written to @p events, or an error
 */
syscall_ret_t kqueue_kevent(kqueue_t* queue, fd_store_t* store, const uapi_kevent_t* changes, size_t change_count, uapi_kevent_t* events, size_t event_count, uint64_t timeout_ms);
