#include <common/assert.h>
#include <common/log.h>
#include <common/sched/process.h>
#include <common/sched/reaper.h>
#include <common/sched/sched.h>
#include <common/sched/thread.h>
#include <common/sync/spinlock.h>
#include <common/sync/wait_obj.h>
#include <lib/atomic_stack.h>
#include <lib/helpers.h>
#include <lib/list.h>
#include <lib/stack.h>
#include <stddef.h>
#include <stdint.h>

static atomic_stack_t g_reap_queue = {};
static wait_obj_t g_reap_event = WAIT_OBJ_INIT_SYNCHRONIZATION();

/// @brief Reap a process whose last thread is exiting
static void reaper_reap_process(process_t* process) {
    LOG_KTRC("reaper: process %u has no threads left\n", process->process_id);

    process_t* init = process_get_init_process();

    ipl_t ipl = spinlock_acquire(&process->children_lock);
    spinlock_acquire_at_dpc_level(&init->children_lock);

    /// Reparent all child onto PID 1
    bool any_reapable = false;
    while(true) {
        list_node_t* child_node = list_pop(&process->children_list);
        if(child_node == nullptr)
            break;

        process_t* child = CONTAINER_OF(child_node, process_t, list_node_sibling);

        spinlock_acquire_at_dpc_level(&child->status.lock);
        if(child->status.state != PROCESS_RUNNING)
            any_reapable = true;
        child->parent = init;
        spinlock_release_from_dpc_level(&child->status.lock);

        list_push(&init->children_list, &child->list_node_sibling);
        any_reapable = true;
    }

    spinlock_release_from_dpc_level(&init->children_lock);
    spinlock_release(&process->children_lock, ipl);

    /// If we reparented any zombie children, signal init
    if(any_reapable)
        wait_obj_signal(&init->child_exit_event, 1);

    process_deref(init);

    /// The process has fully exited, wake its parent in case it is blocked in waitpid
    process_t* parent = process->parent;
    if(parent != nullptr) {
        wait_obj_signal(&parent->child_exit_event, 1);
    }
}

/// @brief Reap a single thread that the scheduler is done with
static void reaper_reap_thread(thread_t* thread) {
    assert(ATOMIC_LOAD(&thread->sched.state, ATOMIC_ACQUIRE) == THREAD_STATE_TERMINATED);

    process_t* process = thread->process;
    if(process == nullptr) {
        LOG_KTRC("reaper: processed thread %u (exit code %d)\n", thread->tid, ATOMIC_LOAD(&thread->exit_code, ATOMIC_RELAXED));
        thread_deref(thread);
        return;
    }

    ipl_t ipl = spinlock_acquire(&process->thread_list_lock);
    list_node_delete(&process->thread_list, &thread->list_node_process);
    bool last_thread = process->thread_list.count == 0;
    bool execing = process->pending_exec != nullptr;
    spinlock_release(&process->thread_list_lock, ipl);

    LOG_KTRC("reaper: processed thread %u of process %u (exit code %d, %zu threads left)\n", thread->tid, process->process_id, ATOMIC_LOAD(&thread->exit_code, ATOMIC_RELAXED), process->thread_list.count);

    /// A pending exec is only committed if the process is still alive, a process killed while exec'ing must die
    bool commit_exec = false;
    if(last_thread) {
        if(execing) {
            ipl_t status_ipl = spinlock_acquire(&process->status.lock);
            commit_exec = process->status.state == PROCESS_RUNNING;
            spinlock_release(&process->status.lock, status_ipl);
        }

        /// A process that is going to commit an exec is not exiting
        if(!commit_exec) {
            reaper_reap_process(process);
        }
    }

    /// Release the reference the process' thread list held on the thread
    /// @note this needs to happen *after* the reparent, or else we risk destroying the parent object
    thread_deref(thread);

    /// Now we can commit/abort the exec from this thread
    if(last_thread && execing) {
        if(commit_exec) {
            process_exec_commit(process);
        } else {
            process_exec_abort(process);
        }
    }
}


static void reaper_process() {
    stack_t stack = atomic_stack_take_all(&g_reap_queue);
    while(true) {
        stack_node_t* node = stack_pop(&stack);
        if(node == nullptr)
            break;
        reaper_reap_thread(CONTAINER_OF((atomic_stack_node_t*) node, thread_t, list_node_reap_queue));
    }
}

[[noreturn]] static void reaper_entry() {
    while(true) {
        sched_wait_single(&g_reap_event, UINT64_MAX);
        reaper_process();
    }
}

void reaper_init() {
    thread_t* thread = sched_arch_create_kernel_thread((virt_addr_t) reaper_entry);
    assert(thread != nullptr);

    sched_thread_schedule(thread);

    LOG_OKAY("reaper: started (thread %u)\n", thread->tid);
}

void reaper_queue_thread(thread_t* thread) {
    /// A thread can be picked up for retirement from more than one place, so we need to prevent double queues
    bool expected = false;
    if(!ATOMIC_COMPARE_EXCHANGE_STRONG(&thread->in_reap_queue, &expected, true, ATOMIC_ACQ_REL, ATOMIC_ACQUIRE)) {
        return;
    }

    atomic_stack_push(&g_reap_queue, &thread->list_node_reap_queue);

    wait_obj_signal(&thread->thread_termination_object, 1);
    wait_obj_signal(&g_reap_event, 1);
}
