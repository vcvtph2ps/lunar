#include <common/cpu_local.h>
#include <common/log.h>
#include <common/lunar_build_info.h>
#include <common/sched/sched.h>
#include <common/sched/thread.h>
#include <common/sched/timer_wait.h>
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
#elif defined(__ia64__)
        .machine = "IA-64",
#else
#error Unknown architecture
#endif
    };

    npf_snprintf(utsname.version, 65, "%s", LUNAR_BUILD_INFO_VERSION);
    npf_snprintf(utsname.release, 65, "Terra <3 %s", LUNAR_BUILD_INFO_BUILD_DATE);

    userptr_write_full(ubuffer, &utsname);
    heap_free(ubuffer, sizeof(userptr_t));
    return SYSCALL_RET_VOID();
}

SYSCALL_DEFINE(syscall_sys_clock_gettime, SYSCALL_SYS_CLOCK_GETTIME, void, time_source_t, clock, void*, timespec_buffer);
static syscall_ret_t syscall_sys_clock_gettime(syscall_args_t* argument_data, time_source_t clock, void* timespec_buffer) {
    (void) argument_data;

    if(clock != TIME_SOURCE_MONOTONIC && clock != TIME_SOURCE_REALTIME) {
        return SYSCALL_RET_ERROR(SYSCALL_ERROR_INVAL);
    }

    uint64_t nanoseconds = time_get_from_source(clock);

    userptr_t* ubuffer = userptr_create((uintptr_t) timespec_buffer, sizeof(uapi_timespec_t));
    if(!ubuffer) {
        return SYSCALL_RET_ERROR(SYSCALL_ERROR_TOO_BIG);
    }

    uapi_timespec_t timespec = {
        .tv_sec = (int64_t) (nanoseconds / 1000000000u),
        .tv_nsec = (uint32_t) (nanoseconds % 1000000000u),
    };
    userptr_write_full(ubuffer, &timespec);
    heap_free(ubuffer, sizeof(userptr_t));
    return SYSCALL_RET_VOID();
}


SYSCALL_DEFINE(syscall_sys_sleep, SYSCALL_SYS_SLEEP, void, uint64_t, clock, void*, timespec_buffer);
static syscall_ret_t syscall_sys_sleep(syscall_args_t* argument_data, uint64_t clock, void* timespec_buffer) {
    (void) argument_data;

    if(clock != TIME_SOURCE_MONOTONIC && clock != TIME_SOURCE_REALTIME) {
        return SYSCALL_RET_ERROR(SYSCALL_ERROR_INVAL);
    }

    userptr_t* ubuffer = userptr_create((uintptr_t) timespec_buffer, sizeof(uapi_timespec_t));
    if(!ubuffer) {
        return SYSCALL_RET_ERROR(SYSCALL_ERROR_TOO_BIG);
    }

    uapi_timespec_t timespec = { 0 };
    userptr_read_full(ubuffer, &timespec);

    uint64_t nanos = (timespec.tv_sec * 1000000000ul) + timespec.tv_nsec;

    timer_wait_t* timer = timer_wait_create_ns(clock, nanos);
    bool interrupted = sched_wait_single_interruptible(&timer->obj, UINT64_MAX);
    uint64_t end_nanos = time_get_from_source(clock);

    timer_wait_free(timer);

    timespec.tv_sec = (int64_t) (end_nanos / 1000000000u);
    timespec.tv_nsec = (uint32_t) (end_nanos % 1000000000u);

    userptr_write_full(ubuffer, &timespec);
    heap_free(ubuffer, sizeof(userptr_t));
    if(interrupted) {
        return SYSCALL_RET_ERROR(SYSCALL_ERROR_INTR);
    } else {
        return SYSCALL_RET_VOID();
    }
}

SYSCALL_DEFINE(syscall_sys_pause, SYSCALL_SYS_PAUSE, void);
static syscall_ret_t syscall_sys_pause(syscall_args_t* argument_data) {
    (void) argument_data;
    sched_wait_multiple_interruptible(nullptr, 0, WAIT_OBJ_WAIT_ANY, UINT64_MAX);
    return SYSCALL_RET_ERROR(SYSCALL_ERROR_INTR);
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
