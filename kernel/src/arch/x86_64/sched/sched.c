#include <arch/x86_64/cpu_local.h>
#include <arch/x86_64/hardware/fpu.h>
#include <arch/x86_64/hardware/lapic_timer.h>
#include <arch/x86_64/internal/msr.h>
#include <arch/x86_64/interrupts/interrupt.h>
#include <arch/x86_64/sched/thread.h>
#include <common/assert.h>
#include <common/interrupts/dpc.h>
#include <common/interrupts/interrupt.h>
#include <common/log.h>
#include <common/sched/process.h>
#include <common/sched/sched.h>
#include <common/sched/thread.h>
#include <common/sched/timer_wait.h>
#include <common/sync/wait_obj.h>
#include <common/time/time.h>
#include <lib/helpers.h>
#include <lib/string.h>
#include <lib/types.h>
#include <memory/heap.h>
#include <memory/ptm.h>
#include <memory/vma.h>
#include <memory/vmk.h>

#define LAPIC_TIMER_VECTOR 0x20

typedef struct [[gnu::packed]] {
    uint64_t r12, r13, r14, r15, rbp, rbx;
    virt_addr_t thread_init;
    virt_addr_t entry;
    virt_addr_t thread_exit;

    uint64_t rbp_0;
    uint64_t rip_0;
} init_stack_kernel_t;

typedef struct [[gnu::packed]] {
    uint64_t r12, r13, r14, r15, rbp, rbx;
    virt_addr_t thread_init;
    virt_addr_t thread_init_user;
    virt_addr_t entry;
    virt_addr_t user_stack;
} init_stack_user_t;

typedef struct [[gnu::packed]] {
    uint64_t r12, r13, r14, r15, rbp, rbx;
    virt_addr_t thread_init;
    virt_addr_t thread_init_user;
    uint64_t rsi, rdi, r8, r9, r10;
    virt_addr_t entry;
    virt_addr_t user_stack;
} fork_stack_user_t;

extern x86_64_thread_t* x86_64_context_switch(x86_64_thread_t* t_current, x86_64_thread_t* t_next);
extern void x86_64_userspace_init_sysexit();
extern void x86_64_userspace_fork_sysexit();
extern vma_address_space_t* g_vmk_global_address_space;

dpc_t* g_timer_check_dpc;

static void timer_check_dpc(void* data) {
    (void) data;
    timer_wait_check();
}

static void sched_timer_handler(arch_interrupt_frame_t* frame, void* ctx) {
    (void) ctx;
    (void) frame;
    CPU_LOCAL_WRITE(scheduler.yield_pending, true);
    dpc_queue(g_timer_check_dpc);
}

static void arch_thread_init_common(x86_64_thread_t* prev) {
    sched_thread_init_common(&prev->common);
}

void sched_arch_reset_preempt_timer() {
    arch_lapic_timer_oneshot_ms(10);
}

static x86_64_thread_t* sched_arch_create_thread_common(size_t tid, process_t* process, scheduler_t* sched, virt_addr_t kernel_stack_top, virt_addr_t stack) {
    x86_64_thread_t* thread = heap_zalloc(sizeof(x86_64_thread_t));
    if(thread == nullptr) {
        LOG_FAIL("Failed to allocate memory for thread object\n");
        return nullptr;
    }

    thread->stack_pointer = stack;
    thread->kernel_stack_top = kernel_stack_top;
    thread->common.process = process;
    thread->fpu_area = nullptr;
    thread->fsbase = 0;
    thread->gsbase = 0;
    if(process) {
        thread->fpu_area = arch_fpu_alloc_area();
    }

    thread->common.tid = tid;
    ATOMIC_STORE(&thread->common.ref_count, 1, ATOMIC_RELAXED);
    thread->common.sched.wait_entry = nullptr;
    thread->common.thread_termination_object = WAIT_OBJ_INIT_NOTIFICATION();
    ATOMIC_STORE(&thread->common.sched.migratable, true, ATOMIC_RELAXED);
    ATOMIC_STORE(&thread->common.sched.state, THREAD_STATE_READY, ATOMIC_RELAXED);
    ATOMIC_STORE(&thread->common.sched.owner, sched, ATOMIC_RELAXED);
    ATOMIC_STORE(&thread->common.exit_code, 0, ATOMIC_RELAXED);
    ATOMIC_STORE(&thread->common.in_reap_queue, false, ATOMIC_RELAXED);

    LOG_KTRC("Created thread with tid %lu\n", tid);
    return thread;
}

thread_t* sched_arch_create_kernel_thread(virt_addr_t entry) {
    virt_addr_t kernel_stack_base = (virt_addr_t) vmk_map_anon(VMA_NO_HINT, ARCH_THREAD_KERNEL_STACK_SIZE, VMA_PROT_RW, VMA_CACHE_NORMAL, VMA_FLAG_NONE);
    virt_addr_t kernel_stack_top = kernel_stack_base + ARCH_THREAD_KERNEL_STACK_SIZE;

    init_stack_kernel_t* init_stack = (init_stack_kernel_t*) (kernel_stack_top - sizeof(init_stack_kernel_t));
    memory_zero(init_stack, sizeof(init_stack_kernel_t));
    init_stack->entry = entry;
    init_stack->thread_init = (virt_addr_t) arch_thread_init_common;
    init_stack->thread_exit = (virt_addr_t) sched_thread_exit_kernel;

    return &sched_arch_create_thread_common(thread_allocate_id(), nullptr, &CPU_LOCAL_READ(self)->scheduler, kernel_stack_top, (uintptr_t) init_stack)->common;
}

thread_t* sched_arch_create_thread_user(process_t* process, virt_addr_t user_stack_top, virt_addr_t entry, uintptr_t entry_gp, bool inherit_pid) {
    (void) entry_gp;
    virt_addr_t kernel_stack_base = (virt_addr_t) vmk_map_anon(VMA_NO_HINT, ARCH_THREAD_KERNEL_STACK_SIZE, VMA_PROT_RW, VMA_CACHE_NORMAL, VMA_FLAG_NONE);
    virt_addr_t kernel_stack_top = kernel_stack_base + ARCH_THREAD_KERNEL_STACK_SIZE;

    init_stack_user_t* init_stack = (init_stack_user_t*) (kernel_stack_top - sizeof(init_stack_user_t));
    memory_zero(init_stack, sizeof(init_stack_user_t));
    init_stack->entry = entry;
    init_stack->thread_init = (virt_addr_t) arch_thread_init_common;
    init_stack->thread_init_user = (virt_addr_t) x86_64_userspace_init_sysexit;
    init_stack->entry = entry;
    init_stack->user_stack = user_stack_top;

    uint32_t tid = inherit_pid ? process->process_id : thread_allocate_id();
    return &sched_arch_create_thread_common(tid, process, &CPU_LOCAL_READ(self)->scheduler, kernel_stack_top, (uintptr_t) init_stack)->common;
}

thread_t* sched_arch_fork_thread_user(process_t* process, thread_t* parent, virt_addr_t user_stack, virt_addr_t entry, arch_interrupt_regs_t* frame) {
    virt_addr_t kernel_stack_base = (virt_addr_t) vmk_map_anon(VMA_NO_HINT, ARCH_THREAD_KERNEL_STACK_SIZE, VMA_PROT_RW, VMA_CACHE_NORMAL, VMA_FLAG_NONE);
    virt_addr_t kernel_stack_top = kernel_stack_base + ARCH_THREAD_KERNEL_STACK_SIZE;

    fork_stack_user_t* init_stack = (fork_stack_user_t*) (kernel_stack_top - sizeof(fork_stack_user_t));
    memory_zero(init_stack, sizeof(fork_stack_user_t));
    init_stack->thread_init = (virt_addr_t) arch_thread_init_common;
    init_stack->thread_init_user = (virt_addr_t) x86_64_userspace_fork_sysexit;
    init_stack->entry = entry;
    init_stack->user_stack = user_stack;

    init_stack->r12 = frame->r12;
    init_stack->r13 = frame->r13;
    init_stack->r14 = frame->r14;
    init_stack->r15 = frame->r15;
    init_stack->rbp = frame->rbp;
    init_stack->rbx = frame->rbx;
    init_stack->rsi = frame->rsi;
    init_stack->rdi = frame->rdi;
    init_stack->r8 = frame->r8;
    init_stack->r9 = frame->r9;
    init_stack->r10 = frame->r10;

    uint32_t tid = process->process_id;
    x86_64_thread_t* thread = sched_arch_create_thread_common(tid, process, &CPU_LOCAL_READ(self)->scheduler, kernel_stack_top, (uintptr_t) init_stack);

    x86_64_thread_t* n_parent_thread = CONTAINER_OF(parent, x86_64_thread_t, common);
    thread->fsbase = n_parent_thread->fsbase;
    thread->gsbase = n_parent_thread->gsbase;

    /// The child starts with the signal mask of the thread that called fork
    thread->common.signal.masked_signal_set = parent->signal.masked_signal_set;

    arch_fpu_save(n_parent_thread->fpu_area);
    memory_copy(thread->fpu_area, n_parent_thread->fpu_area, arch_fpu_area_size());

    return &thread->common;
}

thread_t* sched_arch_thread_current() {
    x86_64_thread_t* thread = CPU_LOCAL_GET_CURRENT_THREAD();
    assert(thread != nullptr);
    return &thread->common;
}

void sched_arch_thread_destroy(thread_t* thread) {
    x86_64_thread_t* arch_thread = CONTAINER_OF(thread, x86_64_thread_t, common);

    if(arch_thread->fpu_area != nullptr) {
        arch_fpu_free_area(arch_thread->fpu_area);
    }

    if(arch_thread->kernel_stack_top != 0) {
        virt_addr_t kernel_stack_base = arch_thread->kernel_stack_top - (ARCH_THREAD_KERNEL_STACK_SIZE);
        vmk_unmap((void*) kernel_stack_base, ARCH_THREAD_KERNEL_STACK_SIZE);
    }

    heap_free(arch_thread, sizeof(x86_64_thread_t));
}

void sched_arch_context_switch(thread_t* t_current, thread_t* t_next, thread_state_t yield_state) {
    LOG_KTRC("core %d, current=%u, next=%u, state=%u\n", CPU_LOCAL_READ(core_id), t_current->tid, t_next->tid, yield_state);
    x86_64_thread_t* current = CONTAINER_OF(t_current, x86_64_thread_t, common);
    x86_64_thread_t* next = CONTAINER_OF(t_next, x86_64_thread_t, common);

    CPU_LOCAL_WRITE(current_thread, next);
    interrupt_set_usermode_stack(next->kernel_stack_top);

    if(current->common.process) {
        arch_fpu_save(current->fpu_area);
    }
    if(next->common.process) {
        arch_fpu_load(next->fpu_area);
    }

    /// Kernel threads always run on the global address space so that a process' page tables are never left loaded once it dies
    vma_address_space_t* next_address_space = next->common.process != nullptr ? next->common.process->address_space : g_vmk_global_address_space;
    ptm_load_address_space(next_address_space);

    current->gsbase = arch_msr_read(ARCH_MSR_OTHER_GS_BASE);
    current->fsbase = arch_msr_read(ARCH_MSR_FS_BASE);

    arch_msr_write(ARCH_MSR_OTHER_GS_BASE, next->gsbase);
    arch_msr_write(ARCH_MSR_FS_BASE, next->fsbase);

    ATOMIC_STORE(&t_current->sched.state, yield_state, ATOMIC_SEQ_CST);
    thread_state_t prev_state = ATOMIC_LOAD(&t_next->sched.state, ATOMIC_ACQUIRE);
    // These are treated as "running" states
    if(prev_state != THREAD_STATE_WAITING_IN_PROGRESS && prev_state != THREAD_STATE_WAITING_ABORTED) {
        ATOMIC_STORE(&t_next->sched.state, THREAD_STATE_RUNNING, ATOMIC_SEQ_CST);
    }

    x86_64_thread_t* prev = x86_64_context_switch(current, next);
    sched_thread_drop(&prev->common);
}


DIAG_PUSH
DIAG_IGNORE("-Wmissing-prototypes")
void sched_arch_init(uint32_t core_id) {
    if(INIT_CORE_IS_BSP(core_id)) {
        interrupt_set_hardirq_handler(LAPIC_TIMER_VECTOR, sched_timer_handler, nullptr);
        g_timer_check_dpc = dpc_create(timer_check_dpc, nullptr);
    }
}
DIAG_POP
