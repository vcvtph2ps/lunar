#include <common/cpu_local.h>
#include <common/log.h>
#include <common/lunar_build_info.h>
#include <common/sched/sched.h>
#include <common/sched/thread.h>
#include <common/time/time.h>
#include <common/userspace/syscall.h>
#include <common/userspace/syscall_defs.h>
#include <common/userspace/userptr.h>
#include <lib/string.h>
#include <memory/heap.h>
#include <nanoprintf/nanoprintf.h>
#include <uapi/limits.h>
#include <uapi/types.h>
#include <uapi/utsname.h>

SYSCALL_DEFINE(syscall_sys_debug_log, SYSCALL_SYS_DEBUG_LOG, void, void*, string);
static syscall_ret_t syscall_sys_debug_log(syscall_args_t* argument_data, void* string) {
    (void) argument_data;
    userptr_t* ubuffer = userptr_create_string((uintptr_t) string, UAPI_LIMITS_ARG_MAX - 1);
    if(!ubuffer) {
        return SYSCALL_RET_ERROR(SYSCALL_ERROR_TOO_BIG);
    }

    size_t buffer_size = ubuffer->size + 1;
    char* buffer = heap_alloc(buffer_size);
    if(buffer == nullptr) {
        heap_free(ubuffer, sizeof(userptr_t));
        return SYSCALL_RET_ERROR(SYSCALL_ERROR_NOMEM);
    }

    if(ubuffer->size != 0 && !userptr_read_full(ubuffer, buffer)) {
        heap_free(buffer, buffer_size);
        heap_free(ubuffer, sizeof(userptr_t));
        return SYSCALL_RET_ERROR(SYSCALL_ERROR_FAULT);
    }

    buffer[ubuffer->size] = '\0';
    heap_free(ubuffer, sizeof(userptr_t));

    LOG_DBGL("%s\n", buffer);
    heap_free(buffer, buffer_size);
    return SYSCALL_RET_VALUE(0);
}

SYSCALL_DEFINE(syscall_sys_uname, SYSCALL_SYS_UNAME, void, void*, uname_buffer);
static syscall_ret_t syscall_sys_uname(syscall_args_t* argument_data, void* uname_buffer) {
    (void) argument_data;

    userptr_t* ubuffer = userptr_create((uintptr_t) uname_buffer, sizeof(uapi_utsname_t));
    if(!ubuffer) {
        return SYSCALL_RET_ERROR(SYSCALL_ERROR_TOO_BIG);
    }

    uapi_utsname_t utsname = {
        .sysname = "Lunar",
        .nodename = "lunar", // @todo: sethostname
#if defined(__x86_64__)
        .machine = "x86_64",
#elif defined(__riscv)
        .machine = "riscv64",
#else
#error Unknown architecture
#endif
    };

    npf_snprintf(utsname.version, 65, "%s", LUNAR_BUILD_INFO_VERSION);
    npf_snprintf(utsname.release, 65, "Terra <3 %s", LUNAR_BUILD_INFO_BUILD_DATE);

    userptr_write_full(ubuffer, &utsname);
    return SYSCALL_RET_VOID();
}

#define CLOCK_REALTIME 0
#define CLOCK_MONOTONIC 1
SYSCALL_DEFINE(syscall_sys_clock_gettime, SYSCALL_SYS_CLOCK_GETTIME, void, uint64_t, clock, void*, timespec_buffer);
static syscall_ret_t syscall_sys_clock_gettime(syscall_args_t* argument_data, uint64_t clock, void* timespec_buffer) {
    (void) argument_data;

    uint64_t nanoseconds;
    switch(clock) {
        case CLOCK_REALTIME: // CLOCK_REALTIME
            nanoseconds = time_realtime_ns();
            break;
        case CLOCK_MONOTONIC: // CLOCK_MONOTONIC
            nanoseconds = time_monotonic_ns();
            break;
        default: return SYSCALL_RET_ERROR(SYSCALL_ERROR_INVAL);
    }

    userptr_t* ubuffer = userptr_create((uintptr_t) timespec_buffer, sizeof(uapi_timespec_t));
    if(!ubuffer) {
        return SYSCALL_RET_ERROR(SYSCALL_ERROR_TOO_BIG);
    }

    uapi_timespec_t timespec = {
        .tv_sec = (int64_t) (nanoseconds / 1000000000u),
        .tv_nsec = (uint32_t) (nanoseconds % 1000000000u),
    };
    userptr_write_full(ubuffer, &timespec);
    return SYSCALL_RET_VOID();
}

#if defined(__x86_64__)
#include <arch/x86_64/internal/msr.h>

SYSCALL_DEFINE(syscall_sys_tcb_set, SYSCALL_SYS_TCB_SET, void, void*, fs_base);
static syscall_ret_t syscall_sys_tcb_set(syscall_args_t* argument_data, void* fs_base) {
    (void) argument_data;
    arch_msr_write(ARCH_MSR_FS_BASE, (uintptr_t) fs_base);
    CPU_LOCAL_GET_CURRENT_THREAD()->fsbase = (uintptr_t) fs_base;

    return SYSCALL_RET_VALUE(0);
}

#endif
