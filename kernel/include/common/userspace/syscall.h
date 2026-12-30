#pragma once

#include <common/fs/vfs.h>
#include <common/interrupts/interrupt.h>
#include <common/userspace/syscall.h>
#include <stddef.h>
#include <stdint.h>
#include <uapi/types.h>

#pragma once

#include <stdint.h>

/// @brief Values returned to userspace in the error register of a system call
typedef enum : int64_t {
    SYSCALL_ERROR_NOENT = 2, // No such file or directory
    SYSCALL_ERROR_SEARCH = 3, // No such process (ESRCH)
    SYSCALL_ERROR_INTR = 4, // Interrupted system call (EINTR)
    SYSCALL_ERROR_TOO_BIG = 7, // Argument list too long
    SYSCALL_ERROR_NO_EXEC = 8, // Exec format error
    SYSCALL_ERROR_BADF = 9, // Bad file descriptor
    SYSCALL_ERROR_CHILD = 10, // No child processes (ECHILD)
    SYSCALL_ERROR_AGAIN = 11, // Try again (EAGAIN)
    SYSCALL_ERROR_NOMEM = 12, // Out of memory
    SYSCALL_ERROR_ACCESS = 13, // Permission denied (EACCES)
    SYSCALL_ERROR_FAULT = 14, // Bad address
    SYSCALL_ERROR_EXIST = 17, // File exists (EEXIST)
    SYSCALL_ERROR_NOTDIR = 20, // Not a directory (ENOTDIR)
    SYSCALL_ERROR_ISDIR = 21, // Resource is directory (EISDIR)
    SYSCALL_ERROR_INVAL = 22, // Invalid argument
    SYSCALL_ERROR_MFILE = 24, // Too many open files
    SYSCALL_ERROR_NOSYS = 38, // Function not implemented.
    SYSCALL_ERROR_NOTTY = 25, // Inappropriate I/O control operation
    SYSCALL_ERROR_NOSPC = 28, // No space left on device (ENOSPC)
    SYSCALL_ERROR_SPIPE = 29, // Illegal seek (ESPIPE)
    SYSCALL_ERROR_ROFS = 30, // Read-only file system
    SYSCALL_ERROR_PIPE = 32, // Broken pipe (EPIPE)
    SYSCALL_ERROR_RANGE = 34, // Out of range
    SYSCALL_ERROR_LOOP = 40, // Too many levels of symbolic links
    SYSCALL_ERROR_BADFD = 77, // Bad file descriptor state
    SYSCALL_ERROR_TIMEDOUT = 110, // Connection timed out (ETIMEDOUT)
} syscall_err_t;

typedef struct [[gnu::packed]] {
    union {
        syscall_err_t err;
        uint64_t value;
    };
    uint64_t is_error;
} syscall_ret_t;

static_assert(sizeof(syscall_ret_t) == 16, "syscall_ret_t must be 16 bytes");

#define SYSCALL_RET_ERROR(err_code) ((syscall_ret_t) { .is_error = true, .err = (err_code) })
#define SYSCALL_RET_VALUE(val) ((syscall_ret_t) { .is_error = false, .value = (val) })
#define SYSCALL_RET_VOID() ((syscall_ret_t) { .is_error = false, .value = 0 })

typedef enum : uint64_t {
    SYSCALL_PROC_EXIT = 0,
    SYSCALL_PROC_GETINFO = 1,
    SYSCALL_PROC_SETINFO = 2,
    SYSCALL_PROC_FORK = 3,
    SYSCALL_PROC_WAITPID = 4,
    SYSCALL_PROC_EXECVE = 5,
    SYSCALL_PROC_FEXECVE = 6,
    SYSCALL_PROC_THREAD_CREATE = 7,
    SYSCALL_PROC_THREAD_EXIT = 8,

    SYSCALL_PROC_SIG_SEND_SIMPLE = 10,
    SYSCALL_PROC_SIG_QUEUE = 11,

    SYSCALL_PROC_SIG_ACTION = 12,
    SYSCALL_PROC_SIG_MASK = 13,
    SYSCALL_PROC_SIG_ALT_STACK = 14,
    SYSCALL_PROC_SIG_RETURN = 15,

    SYSCALL_PROC_SIG_SUSPEND = 16,
    SYSCALL_PROC_SIG_WAIT = 17,
    SYSCALL_PROC_SIG_PENDING = 18,

    SYSCALL_SYS_DEBUG_LOG = 20,
#if defined(__x86_64__)
    SYSCALL_SYS_TCB_SET = 21,
#endif
    SYSCALL_SYS_UNAME = 22,
    SYSCALL_SYS_CLOCK_GETTIME = 23,
    SYSCALL_SYS_SLEEP = 24,
    SYSCALL_SYS_PAUSE = 25,

    SYSCALL_SYS_FUTEX_WAIT = 26,
    SYSCALL_SYS_FUTEX_WAKE = 27,

    SYSCALL_VM_MAP = 30,
    SYSCALL_VM_UNMAP = 31,
    SYSCALL_VM_PROTECT = 32,

    SYSCALL_FS_OPEN = 40,
    SYSCALL_FS_CLOSE = 41,
    SYSCALL_FS_READ = 42,
    SYSCALL_FS_WRITE = 43,
    SYSCALL_FS_SEEK = 44,
    SYSCALL_FS_IOCTL = 45,
    SYSCALL_FS_MOUNT = 46,
    SYSCALL_FS_UNMOUNT = 47,
    SYSCALL_FS_GETCWD = 48,
    SYSCALL_FS_CHDIR = 49,
    SYSCALL_FS_STAT = 50,
    SYSCALL_FS_STAT_AT = 51,
    SYSCALL_FS_DUP = 52,
    SYSCALL_FS_DUP2 = 53,
    SYSCALL_FS_GETDENTS = 54,
    SYSCALL_FS_READLINKAT = 55,
    SYSCALL_FS_FTRUNCATE = 56,
    SYSCALL_FS_PIPE = 57,
    SYSCALL_FS_FCNTL = 58,
    SYSCALL_FS_ACCESS = 59,
    SYSCALL_FS_FACCESSAT = 60,
    SYSCALL_FS_KQUEUE = 61,
    SYSCALL_FS_KEVENT = 62,
    SYSCALL_FS_RENAME = 63,
    SYSCALL_FS_RENAMEAT = 64,
    SYSCALL_FS_UNLINK = 65,

    SYSCALL_HIGHEST_NR
} syscall_nr_t;

typedef struct {
    uint64_t args[6];

    uint64_t syscall_nr;
    uint64_t user_rsp;
    arch_interrupt_regs_t* regs;
} syscall_args_t;

/**
 * @brief Initializes userspace systems
 */
void syscall_init();

syscall_ret_t syscall_from_vfs_result(vfs_result_t result);

/// @brief Converts a userspace timespec into a millisecond timeout
bool syscall_kevent_timeout(const uapi_timespec_t* timespec, uint64_t* out_ms);

syscall_ret_t syscall_dispatch(syscall_args_t* frame);
