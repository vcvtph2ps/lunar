#include <common/sync/futex.h>
#include <common/userspace/syscall.h>
#include <common/userspace/syscall_defs.h>
#include <stddef.h>
#include <stdint.h>

SYSCALL_DEFINE(syscall_sys_futex_wait, SYSCALL_SYS_FUTEX_WAIT, int32_t, void*, uaddr, uint32_t, expected, uint64_t, timeout, uint32_t, flags);
static syscall_ret_t syscall_sys_futex_wait(syscall_args_t* argument_data, void* uaddr, uint32_t expected, uint64_t timeout, uint32_t flags) {
    (void) argument_data;

    switch(futex_wait((uint32_t*) uaddr, expected, timeout, flags)) {
        case FUTEX_WAIT_OK:          return SYSCALL_RET_VALUE(0);
        case FUTEX_WAIT_AGAIN:       return SYSCALL_RET_ERROR(SYSCALL_ERROR_AGAIN);
        case FUTEX_WAIT_TIMED_OUT:   return SYSCALL_RET_ERROR(SYSCALL_ERROR_TIMEDOUT);
        case FUTEX_WAIT_INTERRUPTED: return SYSCALL_RET_ERROR(SYSCALL_ERROR_INTR);
        case FUTEX_WAIT_FAULT:       return SYSCALL_RET_ERROR(SYSCALL_ERROR_FAULT);
        case FUTEX_WAIT_INVALID:     return SYSCALL_RET_ERROR(SYSCALL_ERROR_INVAL);
        case FUTEX_WAIT_NOMEM:       return SYSCALL_RET_ERROR(SYSCALL_ERROR_NOMEM);
    }

    return SYSCALL_RET_ERROR(SYSCALL_ERROR_INVAL);
}

SYSCALL_DEFINE(syscall_sys_futex_wake, SYSCALL_SYS_FUTEX_WAKE, int32_t, void*, uaddr, uint32_t, count, uint32_t, flags);
static syscall_ret_t syscall_sys_futex_wake(syscall_args_t* argument_data, void* uaddr, uint32_t count, uint32_t flags) {
    (void) argument_data;

    size_t woken = 0;
    switch(futex_wake((uint32_t*) uaddr, count, flags, &woken)) {
        case FUTEX_WAKE_OK:      return SYSCALL_RET_VALUE(woken);
        case FUTEX_WAKE_INVALID: return SYSCALL_RET_ERROR(SYSCALL_ERROR_INVAL);
    }

    return SYSCALL_RET_ERROR(SYSCALL_ERROR_INVAL);
}
