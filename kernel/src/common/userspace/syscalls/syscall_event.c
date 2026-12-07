#include <common/cpu_local.h>
#include <common/log.h>
#include <common/userspace/fd_store.h>
#include <common/userspace/kqueue.h>
#include <common/userspace/syscall.h>
#include <common/userspace/syscall_defs.h>
#include <common/userspace/userptr.h>
#include <lib/string.h>
#include <memory/heap.h>
#include <stddef.h>
#include <stdint.h>
#include <uapi/event.h>
#include <uapi/fcntl.h>
#include <uapi/limits.h>
#include <uapi/types.h>

/// @brief Converts a userspace timespec into a millisecond timeout
bool syscall_kevent_timeout(const uapi_timespec_t* timespec, uint64_t* out_ms) {
    if(timespec->tv_sec < 0 || timespec->tv_nsec >= 1000000000u) {
        return false;
    }

    uint64_t seconds = (uint64_t) timespec->tv_sec;
    if(seconds > (UINT64_MAX - 1) / 1000) {
        *out_ms = UINT64_MAX - 1;
    } else {
        *out_ms = seconds * 1000 + timespec->tv_nsec / 1000000u;
    }
    return true;
}

SYSCALL_DEFINE(syscall_fs_kqueue, SYSCALL_FS_KQUEUE, int32_t, int, flags);
static syscall_ret_t syscall_fs_kqueue(syscall_args_t* argument_data, int flags) {
    (void) argument_data;

    process_t* process = CPU_LOCAL_GET_CURRENT_THREAD()->common.process;

    kqueue_t* queue = kqueue_create();
    if(queue == nullptr) {
        return SYSCALL_RET_ERROR(SYSCALL_ERROR_NOMEM);
    }

    fd_store_file_t* file = fd_store_file_create(FD_STORE_FILE_TYPE_KQUEUE, &g_kqueue_file_ops, queue, (fd_store_access_t) { .read = true, .write = true }, (fd_store_flags_t) { .non_blocking = false, .append = false });
    if(file == nullptr) {
        heap_free(queue, sizeof(kqueue_t));
        return SYSCALL_RET_ERROR(SYSCALL_ERROR_NOMEM);
    }

    bool close_on_execute = flags & UAPI_O_CLOEXEC;
    uint32_t fd = fd_store_insert_file(process->fd_store, file, close_on_execute);
    LOG_UTRC("result=%d\n", fd);
    return SYSCALL_RET_VALUE(fd);
}

SYSCALL_DEFINE(syscall_fs_kevent, SYSCALL_FS_KEVENT, int64_t, uint32_t, kq_fd, void*, changes_ptr, size_t, change_count, void*, events_ptr, size_t, event_count, void*, timeout_ptr);
static syscall_ret_t syscall_fs_kevent(syscall_args_t* argument_data, uint32_t kq_fd, void* changes_ptr, size_t change_count, void* events_ptr, size_t event_count, void* timeout_ptr) {
    (void) argument_data;

    process_t* process = CPU_LOCAL_GET_CURRENT_THREAD()->common.process;

    if(change_count > UAPI_LIMITS_ARG_MAX / sizeof(uapi_kevent_t) || event_count > UAPI_LIMITS_ARG_MAX / sizeof(uapi_kevent_t)) {
        return SYSCALL_RET_ERROR(SYSCALL_ERROR_TOO_BIG);
    }

    fd_store_file_t* file = fd_store_get_fd(process->fd_store, kq_fd, nullptr);
    if(file == nullptr || file->type != FD_STORE_FILE_TYPE_KQUEUE) {
        if(file != nullptr) {
            fd_store_file_put(file);
        }
        return SYSCALL_RET_ERROR(SYSCALL_ERROR_BADF);
    }

    uapi_kevent_t* changes = nullptr;
    if(change_count != 0) {
        size_t size = change_count * sizeof(uapi_kevent_t);
        changes = heap_alloc(size);
        if(changes == nullptr) {
            fd_store_file_put(file);
            return SYSCALL_RET_ERROR(SYSCALL_ERROR_NOMEM);
        }

        userptr_t* user_changes = userptr_create((uintptr_t) changes_ptr, size);
        if(user_changes == nullptr || !userptr_read_full(user_changes, changes)) {
            heap_free(changes, size);
            fd_store_file_put(file);
            heap_free(user_changes, sizeof(userptr_t));
            return SYSCALL_RET_ERROR(SYSCALL_ERROR_FAULT);
        }
        heap_free(user_changes, sizeof(userptr_t));
    }

    uint64_t timeout_ms = UINT64_MAX;
    if(timeout_ptr != nullptr) {
        uapi_timespec_t timespec;
        userptr_t* user_timeout = userptr_create((uintptr_t) timeout_ptr, sizeof(timespec));
        if(user_timeout == nullptr || !userptr_read_full(user_timeout, &timespec)) {
            heap_free(changes, change_count * sizeof(uapi_kevent_t));
            fd_store_file_put(file);
            heap_free(user_timeout, sizeof(userptr_t));
            return SYSCALL_RET_ERROR(SYSCALL_ERROR_FAULT);
        }
        heap_free(user_timeout, sizeof(userptr_t));

        if(!syscall_kevent_timeout(&timespec, &timeout_ms)) {
            heap_free(changes, change_count * sizeof(uapi_kevent_t));
            fd_store_file_put(file);
            return SYSCALL_RET_ERROR(SYSCALL_ERROR_INVAL);
        }
    }

    uapi_kevent_t* events = nullptr;
    if(event_count != 0) {
        events = heap_alloc(event_count * sizeof(uapi_kevent_t));
        if(events == nullptr) {
            heap_free(changes, change_count * sizeof(uapi_kevent_t));
            fd_store_file_put(file);
            return SYSCALL_RET_ERROR(SYSCALL_ERROR_NOMEM);
        }
    }

    syscall_ret_t result = kqueue_kevent((kqueue_t*) file->data, process->fd_store, changes, change_count, events, event_count, timeout_ms);

    if(!result.is_error && result.value > 0) {
        userptr_t* user_events = userptr_create((uintptr_t) events_ptr, (size_t) result.value * sizeof(uapi_kevent_t));
        if(user_events == nullptr || !userptr_write_full(user_events, events)) {
            result = SYSCALL_RET_ERROR(SYSCALL_ERROR_FAULT);
        }
        if(user_events != nullptr) {
            heap_free(user_events, sizeof(userptr_t));
        }
    }

    if(events != nullptr) {
        heap_free(events, event_count * sizeof(uapi_kevent_t));
    }
    if(changes != nullptr) {
        heap_free(changes, change_count * sizeof(uapi_kevent_t));
    }
    fd_store_file_put(file);

    LOG_UTRC("fd=%d, changes=%ld, events=%ld | result=%llu\n", kq_fd, change_count, event_count, (unsigned long long) result.value);
    return result;
}
