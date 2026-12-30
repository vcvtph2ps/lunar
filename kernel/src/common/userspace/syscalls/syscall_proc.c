#include <common/assert.h>
#include <common/cpu_local.h>
#include <common/fs/vfs.h>
#include <common/interrupts/interrupt.h>
#include <common/log.h>
#include <common/sched/process.h>
#include <common/sched/process_group.h>
#include <common/sched/sched.h>
#include <common/sched/thread.h>
#include <common/sync/spinlock.h>
#include <common/userspace/fd_store.h>
#include <common/userspace/syscall.h>
#include <common/userspace/syscall_defs.h>
#include <common/userspace/userptr.h>
#include <common/userspace/userspace.h>
#include <lib/helpers.h>
#include <lib/string.h>
#include <memory/heap.h>
#include <memory/vmk.h>
#include <uapi/limits.h>
#include <uapi/types.h>

SYSCALL_DEFINE_NO_RETURN(syscall_proc_exit, SYSCALL_PROC_EXIT, int32_t, exit_code);
static syscall_ret_t syscall_proc_exit(syscall_args_t* argument_data, int32_t exit_code) {
    (void) argument_data;
    thread_t* thread = &CPU_LOCAL_GET_CURRENT_THREAD()->common;
    process_t* process = thread->process;

    ATOMIC_STORE(&thread->exit_code, exit_code, ATOMIC_RELAXED);

    process_kill(process, PROCESS_EXITED, exit_code);
    ASSERT_UNREACHABLE();
}

/// @brief Resolves a pid to a referenced process, accepting UINT32_MAX or a direct child of `parent`
static process_t* find_self_or_child(process_t* parent, uint32_t pid) {
    if(pid == UINT32_MAX || pid == parent->process_id) {
        return process_ref(parent);
    }

    process_t* found = nullptr;
    ipl_t ipl = spinlock_acquire(&parent->children_lock);
    LIST_FOR_EACH(&parent->children_list, node) {
        process_t* candidate = CONTAINER_OF(node, process_t, list_node_sibling);
        if(candidate->process_id == pid) {
            found = process_ref(candidate);
            break;
        }
    }
    spinlock_release(&parent->children_lock, ipl);
    return found;
}

#define SYSCALL_PROC_INFO_GROUP_ID 0
#define SYSCALL_PROC_INFO_EGROUP_ID 1
#define SYSCALL_PROC_INFO_USER_ID 2
#define SYSCALL_PROC_INFO_EUSER_ID 3
#define SYSCALL_PROC_INFO_PROCESS_ID 4
#define SYSCALL_PROC_INFO_PARENT_PROCESS 5
#define SYSCALL_PROC_INFO_THREAD_ID 6
#define SYSCALL_PROC_INFO_PROCESS_GROUP_ID 7

static const char* proc_query_name(uint64_t query) {
    switch(query) {
        case SYSCALL_PROC_INFO_GROUP_ID:         return "GROUP_ID";
        case SYSCALL_PROC_INFO_EGROUP_ID:        return "EGROUP_ID";
        case SYSCALL_PROC_INFO_USER_ID:          return "USER_ID";
        case SYSCALL_PROC_INFO_EUSER_ID:         return "EUSER_ID";
        case SYSCALL_PROC_INFO_PROCESS_ID:       return "PROCESS_ID";
        case SYSCALL_PROC_INFO_PARENT_PROCESS:   return "PARENT_PROCESS";
        case SYSCALL_PROC_INFO_THREAD_ID:        return "THREAD_ID";
        case SYSCALL_PROC_INFO_PROCESS_GROUP_ID: return "PROCESS_GROUP_ID";
        default:                                 return nullptr;
    }
}

static void log_pid(uint64_t pid) {
    if(pid == UINT64_MAX) {
        log_print_lockless(LOG_LEVEL_STRC, "PID_SELF");
    } else {
        log_print_lockless(LOG_LEVEL_STRC, "%lu", (unsigned long) pid);
    }
}

static void log_pid_i32(int32_t pid) {
    switch(pid) {
        case -1: log_print_lockless(LOG_LEVEL_STRC, "PID_ANY"); break;
        case 0:  log_print_lockless(LOG_LEVEL_STRC, "PID_SELF_GROUP"); break;
        default: log_print_lockless(LOG_LEVEL_STRC, "%d", pid); break;
    }
}

static syscall_ret_t internal_setpgid(process_t* target, int32_t pgid) {
    if(sched_arch_thread_current()->process == target) {
        LOG_UTRC("pid=%d, pgid=%d\n", target->process_id, pgid);
    } else {
        LOG_UTRC("pid=%d (from %d), pgid=%d\n", target->process_id, sched_arch_thread_current()->process->process_id, pgid);
    }

    if(pgid < 0) {
        return SYSCALL_RET_ERROR(SYSCALL_ERROR_INVAL);
    }

    uint32_t new_pgid = pgid == 0 ? target->process_id : (uint32_t) pgid;
    bool joined = process_group_join(target, new_pgid);
    process_deref(target);

    if(!joined) {
        return SYSCALL_RET_ERROR(SYSCALL_ERROR_NOMEM);
    }

    return SYSCALL_RET_VALUE(0);
}

SYSCALL_DEFINE_TRACED(syscall_proc_setinfo, SYSCALL_PROC_SETINFO, void, syscall_proc_setinfo_trace, uint64_t, pid, uint64_t, query, uint64_t, value);

static void syscall_proc_setinfo_trace(syscall_args_t* argument_data, uint64_t pid, uint64_t query, uint64_t value) {
    (void) argument_data;

    log_print_lockless(LOG_LEVEL_STRC, "pid=");
    log_pid(pid);

    const char* query_name = proc_query_name(query);
    log_print_lockless(LOG_LEVEL_STRC, ", query=");
    if(query_name != nullptr) {
        log_print_lockless(LOG_LEVEL_STRC, "%s", query_name);
    } else {
        log_print_lockless(LOG_LEVEL_STRC, "%lu", (unsigned long) query);
    }

    log_print_lockless(LOG_LEVEL_STRC, ", value=0x%lx\n", (unsigned long) value);
}

static syscall_ret_t syscall_proc_setinfo(syscall_args_t* argument_data, uint64_t pid, uint64_t query, uint64_t value) {
    (void) argument_data;
    process_t* process;
    if(pid == UINT64_MAX) {
        process = sched_arch_thread_current()->process;
        process_ref(process);
    } else {
        process = find_self_or_child(sched_arch_thread_current()->process, (uint32_t) pid);
        if(process == nullptr) {
            return SYSCALL_RET_ERROR(SYSCALL_ERROR_SEARCH);
        }
    }

    switch(query) {
        case SYSCALL_PROC_INFO_GROUP_ID:         user_assert(false && "SYSCALL_PROC_INFO_GROUP_ID unimplemented!\n"); break;
        case SYSCALL_PROC_INFO_EGROUP_ID:        user_assert(false && "SYSCALL_PROC_INFO_EGROUP_ID unimplemented!\n"); break;
        case SYSCALL_PROC_INFO_USER_ID:          user_assert(false && "SYSCALL_PROC_INFO_USER_ID unimplemented!\n"); break;
        case SYSCALL_PROC_INFO_EUSER_ID:         user_assert(false && "SYSCALL_PROC_INFO_EUSER_ID unimplemented!\n"); break;
        case SYSCALL_PROC_INFO_PROCESS_ID:       user_assert(false && "SYSCALL_PROC_INFO_PROCESS_ID unimplemented!\n"); break;
        case SYSCALL_PROC_INFO_PARENT_PROCESS:   user_assert(false && "SYSCALL_PROC_INFO_PARENT_PROCESS unimplemented!\n"); break;
        case SYSCALL_PROC_INFO_THREAD_ID:        user_assert(false && "SYSCALL_PROC_INFO_THREAD_ID unimplemented!\n"); break;
        case SYSCALL_PROC_INFO_PROCESS_GROUP_ID: return internal_setpgid(process, value);
        default:                                 user_assert(false && "unreachable"); break;
    }

    ASSERT_UNREACHABLE();
}

SYSCALL_DEFINE_TRACED(syscall_proc_getinfo, SYSCALL_PROC_GETINFO, uint64_t, syscall_proc_getinfo_trace, uint64_t, pid, uint64_t, query);

static void syscall_proc_getinfo_trace(syscall_args_t* argument_data, uint64_t pid, uint64_t query) {
    (void) argument_data;

    log_print_lockless(LOG_LEVEL_STRC, "pid=");
    log_pid(pid);

    const char* query_name = proc_query_name(query);
    log_print_lockless(LOG_LEVEL_STRC, ", query=");
    if(query_name != nullptr) {
        log_print_lockless(LOG_LEVEL_STRC, "%s", query_name);
    } else {
        log_print_lockless(LOG_LEVEL_STRC, "%lu", (unsigned long) query);
    }

    log_print_lockless(LOG_LEVEL_STRC, "\n");
}

static syscall_ret_t syscall_proc_getinfo(syscall_args_t* argument_data, uint64_t pid, uint64_t query) {
    (void) argument_data;

    process_t* process;
    if(pid == UINT64_MAX) {
        process = process_ref(sched_arch_thread_current()->process);
    } else {
        process = find_self_or_child(sched_arch_thread_current()->process, (uint32_t) pid);
        if(process == nullptr) {
            return SYSCALL_RET_ERROR(SYSCALL_ERROR_SEARCH);
        }
    }

    process_t* current_process = CPU_LOCAL_GET_CURRENT_THREAD()->common.process;
    uint64_t value;
    switch(query) {
        case SYSCALL_PROC_INFO_GROUP_ID:
            LOG_UTRC("SYSCALL_PROC_INFO_GROUP_ID unimplemented!\n");
            value = 0;
            break;
        case SYSCALL_PROC_INFO_EGROUP_ID:
            LOG_UTRC("SYSCALL_PROC_INFO_EGROUP_ID unimplemented!\n");
            value = 0;
            break;
        case SYSCALL_PROC_INFO_USER_ID:
            LOG_UTRC("SYSCALL_PROC_INFO_USER_ID unimplemented!\n");
            value = 0;
            break;
        case SYSCALL_PROC_INFO_EUSER_ID:
            LOG_UTRC("SYSCALL_PROC_INFO_EUSER_ID unimplemented!\n");
            value = 0;
            break;
        case SYSCALL_PROC_INFO_PROCESS_ID:       value = current_process->process_id; break;
        case SYSCALL_PROC_INFO_PARENT_PROCESS:   value = current_process->parent ? current_process->parent->process_id : 0; break;
        case SYSCALL_PROC_INFO_THREAD_ID:        value = CPU_LOCAL_GET_CURRENT_THREAD()->common.tid; break;
        case SYSCALL_PROC_INFO_PROCESS_GROUP_ID: value = process_group_id(current_process); break;
        default:                                 user_assert(false && "unreachable"); break;
    }

    process_deref(process);
    return SYSCALL_RET_VALUE(value);
}

SYSCALL_DEFINE(syscall_proc_fork, SYSCALL_PROC_FORK, int32_t);
static syscall_ret_t syscall_proc_fork(syscall_args_t* argument_data) {
    LOG_UTRC("process forked\n");
    arch_interrupt_regs_t* frame = argument_data->regs;

    uintptr_t entry = arch_interrupt_regs_syscall_get_user_ip(frame);

    process_t* new_process = process_fork(sched_arch_thread_current()->process);
    if(new_process == nullptr) {
        return SYSCALL_RET_ERROR(SYSCALL_ERROR_NOMEM);
    }

    thread_t* thread = sched_arch_fork_thread_user(new_process, sched_arch_thread_current(), argument_data->user_rsp, entry, frame);

    /// The thread references its process for as long as it lives
    process_ref(new_process);
    list_push(&new_process->thread_list, &thread->list_node_process);
    sched_thread_schedule(thread);

    return SYSCALL_RET_VALUE(new_process->process_id);
}

SYSCALL_DEFINE(syscall_proc_thread_create, SYSCALL_PROC_THREAD_CREATE, int32_t, void*, entry, void*, stack, void*, tp, uint64_t, flags);
static syscall_ret_t syscall_proc_thread_create(syscall_args_t* argument_data, void* entry, void* stack, void* tp, uint64_t flags) {
    (void) tp;
    (void) flags;

    thread_t* current = sched_arch_thread_current();
    process_t* process = current->process;
    if(process == nullptr || process->address_space == nullptr || !process->address_space->is_user) {
        return SYSCALL_RET_ERROR(SYSCALL_ERROR_INVAL);
    }

    /// Architectures with a global pointer need the new thread to inherit the caller's
    uintptr_t entry_gp = arch_interrupt_regs_syscall_get_user_gp(argument_data->regs);

    thread_t* thread = sched_arch_create_thread_user(process, (virt_addr_t) stack, (virt_addr_t) entry, entry_gp, false);
    if(thread == nullptr) {
        return SYSCALL_RET_ERROR(SYSCALL_ERROR_NOMEM);
    }

    /// The thread references its process for as long as it lives
    process_ref(process);

    ipl_t ipl = spinlock_acquire(&process->thread_list_lock);
    list_push(&process->thread_list, &thread->list_node_process);
    spinlock_release(&process->thread_list_lock, ipl);

    /// New threads inherit the signal mask of the calling thread
    ipl = spinlock_acquire(&current->signal.lock);
    thread->signal.masked_signal_set = current->signal.masked_signal_set;
    spinlock_release(&current->signal.lock, ipl);

    sched_thread_schedule(thread);

    return SYSCALL_RET_VALUE(thread->tid);
}

SYSCALL_DEFINE_NO_RETURN(syscall_proc_thread_exit, SYSCALL_PROC_THREAD_EXIT, int32_t, exit_code);
static syscall_ret_t syscall_proc_thread_exit(syscall_args_t* argument_data, int32_t exit_code) {
    (void) argument_data;
    thread_t* thread = &CPU_LOCAL_GET_CURRENT_THREAD()->common;

    ATOMIC_STORE(&thread->exit_code, exit_code, ATOMIC_RELAXED);

    sched_terminate_current_thread();
    ASSERT_UNREACHABLE();
}

/// Return immediately if no child has exited yet
#define SYSCALL_WAITPID_NOHANG 1

SYSCALL_DEFINE_TRACED(syscall_proc_waitpid, SYSCALL_PROC_WAITPID, int32_t, syscall_proc_waitpid_trace, int32_t, pid, void*, status_ptr, int, flags, void*, ru);

static void syscall_proc_waitpid_trace(syscall_args_t* argument_data, int32_t pid, void* status, int flags, void* ru) {
    (void) argument_data;

    log_print_lockless(LOG_LEVEL_STRC, "pid=");
    log_pid_i32(pid);

    log_print_lockless(LOG_LEVEL_STRC, ", status=0x%lx, flags=", (unsigned long) (uintptr_t) status);
    if((flags & SYSCALL_WAITPID_NOHANG) != 0) {
        log_print_lockless(LOG_LEVEL_STRC, "NOHANG");
    } else {
        log_print_lockless(LOG_LEVEL_STRC, "0x%x", flags);
    }

    log_print_lockless(LOG_LEVEL_STRC, ", ru=0x%lx\n", (unsigned long) (uintptr_t) ru);
}

static syscall_ret_t syscall_proc_waitpid(syscall_args_t* argument_data, int32_t pid, void* status_ptr, int flags, void* ru) {
    (void) argument_data;
    (void) ru;

    process_t* parent = CPU_LOCAL_GET_CURRENT_THREAD()->common.process;

    if(pid == 0 || pid < -1) {
        user_assert(false && "unimplemented");
    }

    while(true) {
        process_t* child = nullptr;

        ipl_t ipl = spinlock_acquire(&parent->children_lock);
        LIST_FOR_EACH(&parent->children_list, node) {
            process_t* candidate = CONTAINER_OF(node, process_t, list_node_sibling);

            if(pid > 0 && candidate->process_id != (uint32_t) pid) {
                continue;
            }

            ipl_t ipl = spinlock_acquire(&candidate->status.lock);
            if(candidate->status.state != PROCESS_RUNNING) {
                spinlock_release(&candidate->status.lock, ipl);
                list_node_delete(&parent->children_list, &candidate->list_node_sibling);
                child = candidate;
                break;
            }
            spinlock_release(&candidate->status.lock, ipl);
        }

        /// Determine whether any child matching the request is still alive so we know whether to wait or to fail with ECHILD
        bool child_exists = child != nullptr;
        if(!child_exists) {
            LIST_FOR_EACH(&parent->children_list, node) {
                process_t* candidate = CONTAINER_OF(node, process_t, list_node_sibling);
                if(pid == -1 || candidate->process_id == (uint32_t) pid) {
                    child_exists = true;
                    break;
                }
            }
        }
        spinlock_release(&parent->children_lock, ipl);

        if(child != nullptr) {
            uint32_t status = 0;
            uint32_t child_pid = child->process_id;

            ipl_t ipl = spinlock_acquire(&child->status.lock);

            switch(child->status.state) {
                case PROCESS_EXITED:     status = ((uint32_t) child->status.exited.exit_code & 0xffu) << 8; break;
                case PROCESS_TERMINATED: status = (uint32_t) child->status.terminated.signal_number & 0x7fu; break;
                default:                 ASSERT_UNREACHABLE();
            }

            child->status.state = PROCESS_PENDING_REAP;
            spinlock_release(&child->status.lock, ipl);

            /// The parent's children list held a reference, it was taken off the list above
            process_deref(child);

            if(status_ptr != nullptr) {
                if(vma_copy_to(parent->address_space, (uintptr_t) status_ptr, &status, sizeof(status)) != sizeof(status)) {
                    return SYSCALL_RET_ERROR(SYSCALL_ERROR_FAULT);
                }
            }
            return SYSCALL_RET_VALUE(child_pid);
        }

        /// No child (left) matches the request
        if(!child_exists) {
            return SYSCALL_RET_ERROR(SYSCALL_ERROR_CHILD);
        }

        if(flags & SYSCALL_WAITPID_NOHANG) {
            return SYSCALL_RET_VALUE(0);
        }

        bool interrupted = sched_wait_single_interruptible(&parent->child_exit_event, UINT64_MAX);

        /// a signal interrupted the wait, let userspace handle it and retry if needed
        if(interrupted) {
            return SYSCALL_RET_ERROR(SYSCALL_ERROR_INTR);
        }
    }
}

static void free_string_array(char** strings, int count) {
    if(strings == nullptr) {
        return;
    }

    for(int i = 0; i < count; i++) {
        if(strings[i] != nullptr) {
            heap_free(strings[i], string_length(strings[i]) + 1);
        }
    }

    heap_free(strings, sizeof(char*) * count);
}

static syscall_ret_t read_user_string_array(userptr_t* u_array, size_t* byte_counter, char*** out_strings, int* out_count) {
    int count = (int) (u_array->size / sizeof(uintptr_t));

    if(count == 0) {
        *out_strings = nullptr;
        *out_count = 0;
        return SYSCALL_RET_VALUE(0);
    }

    uintptr_t* user_strings = heap_alloc(u_array->size);
    if(user_strings == nullptr) {
        return SYSCALL_RET_ERROR(SYSCALL_ERROR_NOMEM);
    }

    if(!userptr_read_full(u_array, user_strings)) {
        heap_free(user_strings, u_array->size);
        return SYSCALL_RET_ERROR(SYSCALL_ERROR_FAULT);
    }

    char** strings = heap_zalloc(sizeof(char*) * count);
    if(strings == nullptr) {
        heap_free(user_strings, u_array->size);
        return SYSCALL_RET_ERROR(SYSCALL_ERROR_NOMEM);
    }

    for(int i = 0; i < count; i++) {
        userptr_t* u_string = userptr_create_string(user_strings[i], UAPI_LIMITS_ARG_MAX - 1);
        if(u_string == nullptr) {
            free_string_array(strings, count);
            heap_free(user_strings, u_array->size);
            return SYSCALL_RET_ERROR(SYSCALL_ERROR_FAULT);
        }

        size_t string_size = u_string->size + 1;
        if(*byte_counter + string_size > UAPI_LIMITS_ARG_MAX) {
            heap_free(u_string, sizeof(userptr_t));
            free_string_array(strings, count);
            heap_free(user_strings, u_array->size);
            return SYSCALL_RET_ERROR(SYSCALL_ERROR_TOO_BIG);
        }
        *byte_counter += string_size;

        char* string = heap_alloc(string_size);
        if(string == nullptr) {
            heap_free(u_string, sizeof(userptr_t));
            free_string_array(strings, count);
            heap_free(user_strings, u_array->size);
            return SYSCALL_RET_ERROR(SYSCALL_ERROR_NOMEM);
        }

        if(u_string->size != 0 && !userptr_read_full(u_string, string)) {
            heap_free(string, string_size);
            heap_free(u_string, sizeof(userptr_t));
            free_string_array(strings, count);
            heap_free(user_strings, u_array->size);
            return SYSCALL_RET_ERROR(SYSCALL_ERROR_FAULT);
        }

        string[u_string->size] = '\0';
        strings[i] = string;

        heap_free(u_string, sizeof(userptr_t));
    }

    heap_free(user_strings, u_array->size);

    *out_strings = strings;
    *out_count = count;
    return SYSCALL_RET_VALUE(0);
}

static syscall_ret_t execve_internal(vfs_node_t* node, uintptr_t argv_ptr, uintptr_t envp_ptr) {
    vfs_node_attr_t attributes;
    vfs_result_t res = vfs_get_attributes_node(node, &attributes);
    if(res != VFS_RESULT_OK) {
        return syscall_from_vfs_result(res);
    }

    if(attributes.type == VFS_NODE_TYPE_DIR) {
        return SYSCALL_RET_ERROR(SYSCALL_ERROR_ISDIR);
    }

    userptr_t* u_argv = userptr_create_array(argv_ptr, sizeof(char*));
    if(u_argv == nullptr) {
        return SYSCALL_RET_ERROR(SYSCALL_ERROR_TOO_BIG);
    }

    userptr_t* u_envp = userptr_create_array(envp_ptr, sizeof(char*));
    if(u_envp == nullptr) {
        heap_free(u_argv, sizeof(userptr_t));
        return SYSCALL_RET_ERROR(SYSCALL_ERROR_TOO_BIG);
    }

    size_t argument_bytes = 0;

    char** argv;
    char** envp;
    int argc;
    int envc;

    syscall_ret_t ret = read_user_string_array(u_argv, &argument_bytes, &argv, &argc);
    heap_free(u_argv, sizeof(userptr_t));
    if(ret.is_error) {
        heap_free(u_envp, sizeof(userptr_t));
        return ret;
    }

    ret = read_user_string_array(u_envp, &argument_bytes, &envp, &envc);
    heap_free(u_envp, sizeof(userptr_t));
    if(ret.is_error) {
        free_string_array(argv, argc);
        return ret;
    }

    LOG_UTRC("argc=%d, envc=%d, argument_bytes=%zu\n", argc, envc, argument_bytes);

    for(int i = 0; i < argc; i++) {
        LOG_UTRC("argv[%d] = \"%s\"\n", i, argv[i]);
    }
    for(int i = 0; i < envc; i++) {
        LOG_UTRC("envp[%d] = \"%s\"\n", i, envp[i]);
    }

    ldr_process_load_info_t load_info;
    load_info.argv = (const char**) argv;
    load_info.envp = (const char**) envp;
    load_info.argc = argc;
    load_info.envc = envc;

    LOG_UTRC("process exec'd\n");

    bool success = process_exec_prepare(sched_arch_thread_current()->process, node, &load_info);
    free_string_array(argv, argc);
    free_string_array(envp, envc);

    if(!success) {
        return SYSCALL_RET_ERROR(SYSCALL_ERROR_NO_EXEC);
    }

    sched_terminate_current_thread();
}

SYSCALL_DEFINE(syscall_proc_execve, SYSCALL_PROC_EXECVE, void, void*, path, void*, argv, void*, envp);
static syscall_ret_t syscall_proc_execve(syscall_args_t* argument_data, void* path_ptr, void* argv_ptr, void* envp_ptr) {
    (void) argument_data;
    userptr_t* upath = userptr_create_string((uintptr_t) path_ptr, UAPI_LIMITS_PATH_MAX - 1);
    if(!upath) {
        return SYSCALL_RET_ERROR(SYSCALL_ERROR_TOO_BIG);
    }

    size_t path_size = upath->size + 1;
    char* path = heap_alloc(path_size);
    if(path == nullptr) {
        heap_free(upath, sizeof(userptr_t));
        return SYSCALL_RET_ERROR(SYSCALL_ERROR_NOMEM);
    }

    if(upath->size != 0 && !userptr_read_full(upath, path)) {
        heap_free(path, path_size);
        heap_free(upath, sizeof(userptr_t));
        return SYSCALL_RET_ERROR(SYSCALL_ERROR_FAULT);
    }

    path[upath->size] = '\0';
    heap_free(upath, sizeof(userptr_t));
    LOG_UTRC("exec'ing %s\n", path);

    vfs_node_t* node;
    process_t* process = CPU_LOCAL_GET_CURRENT_THREAD()->common.process;
    vfs_result_t result = vfs_lookup(&VFS_MAKE_REL_PATH(process->current_working_dir, path), true, &node);
    heap_free(path, path_size);

    if(result != VFS_RESULT_OK) {
        LOG_UTRC("failed with vfs result %d\n", result);
    }

    if(syscall_from_vfs_result(result).is_error) {
        return syscall_from_vfs_result(result);
    }

    syscall_ret_t ret = execve_internal(node, (uintptr_t) argv_ptr, (uintptr_t) envp_ptr);
    vfs_node_put(node);
    return ret;
}

SYSCALL_DEFINE(syscall_proc_fexecve, SYSCALL_PROC_FEXECVE, void, int32_t, fd, void*, argv, void*, envp);
static syscall_ret_t syscall_proc_fexecve(syscall_args_t* argument_data, int32_t fd, void* argv_ptr, void* envp_ptr) {
    (void) argument_data;

    process_t* process = CPU_LOCAL_GET_CURRENT_THREAD()->common.process;

    fd_store_file_t* file = fd_store_get_fd(process->fd_store, (uint32_t) fd, nullptr);
    if(file == nullptr) {
        LOG_UTRC("fd=%d | result=EBADF\n", fd);
        return SYSCALL_RET_ERROR(SYSCALL_ERROR_BADF);
    }

    vfs_node_t* node = fd_store_file_get_node(file);
    if(node == nullptr) {
        LOG_UTRC("fd=%d, not vfs backed | result=EBADF\n", fd);
        fd_store_file_put(file);
        return SYSCALL_RET_ERROR(SYSCALL_ERROR_BADF);
    }

    vfs_node_get(node);
    fd_store_file_put(file);

    LOG_UTRC("exec'ing fd %d\n", fd);

    syscall_ret_t ret = execve_internal(node, (uintptr_t) argv_ptr, (uintptr_t) envp_ptr);
    vfs_node_put(node);
    return ret;
}
