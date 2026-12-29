#include <arch/ia64/cpu_local.h>
#include <arch/ia64/hardware/fpu.h>
#include <arch/ia64/hardware/itc.h>
#include <arch/ia64/internal/asm_defs.h>
#include <arch/ia64/internal/asm_offsets.h>
#include <arch/ia64/interrupts/interrupt.h>
#include <arch/ia64/machine.h>
#include <arch/ia64/memory/tr.h>
#include <arch/ia64/sched/thread.h>
#include <arch/ia64/userspace/signal.h>
#include <common/assert.h>
#include <common/cpu_local.h>
#include <common/interrupts/dpc.h>
#include <common/interrupts/interrupt.h>
#include <common/log.h>
#include <common/sched/process.h>
#include <common/sched/sched.h>
#include <common/sched/thread.h>
#include <common/sched/timer_wait.h>
#include <common/sync/wait_obj.h>
#include <lib/helpers.h>
#include <lib/string.h>
#include <lib/types.h>
#include <memory/heap.h>
#include <memory/pmm.h>
#include <memory/ptm.h>
#include <memory/vmk.h>
#include <memory/vmu.h>

#include "arch/ia64/interrupts/interrupt_alloc.h"

#define IA64_TIMER_PERIOD_MS 10

extern ia64_thread_t* ia64_context_switch(virt_addr_t next_stack_pointer, ia64_thread_t* next);
extern uint64_t g_ia64_new_thread_entry_code;
extern uint64_t g_ia64_new_user_thread_entry_code;
extern uint64_t g_ia64_new_user_fork_thread_entry_code;
extern vma_address_space_t* g_vmk_global_address_space;

static dpc_t* g_timer_check_dpc;
static uint8_t g_timer_vector;

typedef struct {
    uint64_t r4, r5, r6, r7;
    uint64_t b0, b1, b2, b3, b4, b5;
    uint64_t ar_pfs, ar_unat, ar_lc, ar_rsc, ar_bspstore, ar_rnat;
    uint64_t pr;
    uint64_t caller_unat;
} ia64_switch_frame_t;

static_assert(offsetof(ia64_switch_frame_t, ar_unat) == IA64_SF_AR_UNAT_OFFSET, "switch frame ar.unat offset");
static_assert(offsetof(ia64_switch_frame_t, caller_unat) == IA64_SF_CALLER_UNAT_OFFSET, "switch frame caller unat offset");
static_assert(sizeof(ia64_switch_frame_t) == IA64_SF_SIZE, "switch frame size");

static_assert(IA64_SF_SIZE % 16 == 0, "switch frame must be a 16-byte multiple");

static void timer_check_dpc(void* data) {
    (void) data;
    timer_wait_check();
}

static void sched_timer_handler(arch_interrupt_frame_t* frame, void* ctx) {
    (void) frame;
    (void) ctx;

    CPU_LOCAL_WRITE(scheduler.yield_pending, true);
    dpc_queue(g_timer_check_dpc);
}

static ia64_thread_t* sched_arch_create_thread_common(size_t tid, process_t* process, scheduler_t* sched, virt_addr_t kernel_stack_top, virt_addr_t kernel_stack_base, virt_addr_t rse_base) {
    ia64_thread_t* thread = heap_zalloc(sizeof(ia64_thread_t));
    if(thread == nullptr) {
        LOG_FAIL("Failed to allocate memory for thread object\n");
        return nullptr;
    }

    thread->stack_pointer = 0;
    thread->syscall_storage = 0;
    thread->kernel_stack_top = kernel_stack_top;
    thread->kernel_stack_base = kernel_stack_base;
    thread->rse_base = rse_base;
    thread->fpu_area = arch_fpu_alloc_area();
    thread->common.process = process;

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

/// @brief Allocate a thread's kernel stack and RSE backing store, then create the arch thread object
static ia64_thread_t* sched_arch_alloc_thread(process_t* process, uint32_t tid) {
    uintptr_t stack_phys = pmm_alloc_pages(PMM_ORDER_16_PAGES, PMM_FLAG_ZERO | PMM_FLAG_PANIC);
    virt_addr_t kernel_stack_base = (virt_addr_t) PTM_TO_HHDM(stack_phys);
    virt_addr_t kernel_stack_top = kernel_stack_base + ARCH_THREAD_KERNEL_STACK_SIZE;

    uintptr_t rse_phys = pmm_alloc_pages(PMM_ORDER_16_PAGES, PMM_FLAG_ZERO | PMM_FLAG_PANIC);
    virt_addr_t rse_base = (virt_addr_t) PTM_TO_HHDM(rse_phys);

    ia64_thread_t* thread = sched_arch_create_thread_common(tid, process, &CPU_LOCAL_READ(self)->scheduler, kernel_stack_top, kernel_stack_base, rse_base);
    if(thread == nullptr) {
        pmm_free_pages(rse_phys, PMM_ORDER_16_PAGES);
        pmm_free_pages(stack_phys, PMM_ORDER_16_PAGES);
    }

    return thread;
}

/// @note The psABI requires a 16-byte scratch area at [sp, sp+16) for the callee
static void sched_arch_prepare_switch_frame(ia64_thread_t* thread, uint64_t entry_code, virt_addr_t r4) {
    ia64_switch_frame_t* frame = (ia64_switch_frame_t*) (thread->kernel_stack_top - IA64_PSABI_SCRATCH_SIZE - sizeof(ia64_switch_frame_t));
    memory_zero(frame, sizeof(ia64_switch_frame_t));

    frame->b0 = entry_code;
    frame->r4 = r4;
    frame->ar_rsc = 0; // enforced lazy, pl 0, little endian
    frame->ar_bspstore = thread->rse_base;
    thread->stack_pointer = (virt_addr_t) frame;
}

/// @brief Reserve the user interrupt frame at the top of a thread's kernel stack
static arch_interrupt_frame_t* sched_arch_alloc_user_frame(ia64_thread_t* thread) {
    return (arch_interrupt_frame_t*) (thread->kernel_stack_top - IA64_PSABI_SCRATCH_SIZE - sizeof(ia64_switch_frame_t) - sizeof(arch_interrupt_frame_t));
}

thread_t* sched_arch_create_kernel_thread(virt_addr_t entry_point) {
    ia64_thread_t* thread = sched_arch_alloc_thread(nullptr, thread_allocate_id());
    if(thread == nullptr) {
        return nullptr;
    }

    // br.ret jumps to b0 directly, (cannot be a plabel)
    // r4 is restored by the switch and read by the trampoline as the entry
    sched_arch_prepare_switch_frame(thread, g_ia64_new_thread_entry_code, entry_point);

    return &thread->common;
}


static arch_interrupt_frame_t* sched_arch_prepare_user_frame(ia64_thread_t* thread, virt_addr_t user_stack_top, virt_addr_t entry) {
    /// @note The trampoline lowers sp below this frame before calling into C
    arch_interrupt_frame_t* frame = sched_arch_alloc_user_frame(thread);
    memory_zero(frame, sizeof(arch_interrupt_frame_t));

    frame->regs.r12 = user_stack_top;
    frame->regs.control.iip = entry;

    LOG_KTRC("ia64 user frame: entry=0x%lx sp=0x%lx bspstore=0x%lx (kernel 0x%lx) frame=0x%lx\n", entry, user_stack_top, thread->rse_user_base, thread->rse_base, (virt_addr_t) frame);

    frame->regs.control.ipsr = IA64_PSR_DT | IA64_PSR_I | IA64_PSR_IC | IA64_PSR_IT | IA64_PSR_BN | IA64_PSR_RT | ((uint64_t) IA64_CPL_USER << IA64_PSR_CPL_SHIFT);

    frame->regs.ar_bspstore = thread->rse_user_base;
    frame->regs.ar_rsc = ((uint64_t) IA64_CPL_USER << IA64_RSC_PL_SHIFT);
    frame->regs.ar_pfs = 0;
    frame->regs.ar_unat = 0;
    frame->regs.ar_rnat = 0;

    frame->regs.control.ifs = 0;
    frame->ar_fpsr = IA64_FPSR_INITIAL;

    return frame;
}

thread_t* sched_arch_create_thread_user(process_t* process, virt_addr_t user_stack_top, virt_addr_t entry, uintptr_t entry_gp, bool inherit_pid) {
    uintptr_t user_rse_phys = pmm_alloc_pages(PMM_ORDER_16_PAGES, PMM_FLAG_ZERO | PMM_FLAG_PANIC);

    void* rse_user = nullptr;
    if(vmu_map_direct(process->address_space, (void*) VMA_NO_HINT, ARCH_THREAD_RSE_SIZE, VMA_PROT_RW, VMA_CACHE_NORMAL, user_rse_phys, VMA_FLAG_ZERO | VMA_FLAG_NO_PAGEDB, &rse_user) != VMA_OK) {
        LOG_FAIL("ia64: failed to map the RSE backing store into the process\n");
        pmm_free_pages(user_rse_phys, PMM_ORDER_16_PAGES);
        return nullptr;
    }

    uint32_t tid = inherit_pid ? process->process_id : thread_allocate_id();
    ia64_thread_t* thread = sched_arch_alloc_thread(process, tid);
    if(thread == nullptr) {
        vmu_unmap(process->address_space, rse_user, ARCH_THREAD_RSE_SIZE);
        pmm_free_pages(user_rse_phys, PMM_ORDER_16_PAGES);
        return nullptr;
    }
    thread->rse_user_base = (virt_addr_t) rse_user;
    thread->rse_user_phys = user_rse_phys;

    arch_interrupt_frame_t* user_frame = sched_arch_prepare_user_frame(thread, user_stack_top, entry);
    user_frame->regs.r1 = entry_gp;

    sched_arch_prepare_switch_frame(thread, g_ia64_new_user_thread_entry_code, (virt_addr_t) user_frame);

    return &thread->common;
}

thread_t* sched_arch_fork_thread_user(process_t* process, thread_t* parent, virt_addr_t user_stack_top, virt_addr_t entry, arch_interrupt_regs_t* frame) {
    (void) user_stack_top;
    (void) entry;

    /// syscall frames point to the register block at the start of the full frame
    arch_interrupt_frame_t* parent_frame = (arch_interrupt_frame_t*) frame;
    ia64_thread_t* parent_thread = CONTAINER_OF(parent, ia64_thread_t, common);

    /// The child needs a copy of the interrupted dirty partition, which entry moved onto the parent's kernel RSE block
    uint64_t dirty_size = parent_frame->regs.new_rse_size - parent_thread->rse_base;
    assert(parent_frame->regs.new_rse_size >= parent_thread->rse_base);
    assert(dirty_size <= ARCH_THREAD_RSE_SIZE);
    assert((dirty_size % 8) == 0);

    /// Where the dirty partition sits inside the user backing store
    uint64_t bspstore_offset = parent_frame->regs.ar_bspstore - parent_thread->rse_user_base;
    assert(bspstore_offset <= ARCH_THREAD_RSE_SIZE);
    assert(dirty_size <= ARCH_THREAD_RSE_SIZE - bspstore_offset);
    assert((bspstore_offset % 8) == 0);

    /// Child gets its own user backing store rather than sharing the parent's COW mapping
    uintptr_t user_rse_phys = pmm_alloc_pages(PMM_ORDER_16_PAGES, PMM_FLAG_ZERO | PMM_FLAG_PANIC);
    virt_addr_t user_rse_hhdm = (virt_addr_t) PTM_TO_HHDM(user_rse_phys);
    memory_copy((void*) user_rse_hhdm, (void*) PTM_TO_HHDM(parent_thread->rse_user_phys), ARCH_THREAD_RSE_SIZE);

    /// Stage the dirty partition in the child's user backing store
    memory_copy((void*) (user_rse_hhdm + bspstore_offset), (void*) parent_thread->rse_base, dirty_size);

    ia64_thread_t* thread = sched_arch_alloc_thread(process, process->process_id);
    if(thread == nullptr) {
        pmm_free_pages(user_rse_phys, PMM_ORDER_16_PAGES);
        return nullptr;
    }
    thread->rse_user_base = parent_thread->rse_user_base;
    thread->rse_user_phys = user_rse_phys;

    /// Replace the child's inherited COW RSE mapping with the new block
    ptm_unmap(process->address_space, thread->rse_user_base, ARCH_THREAD_RSE_SIZE, false);
    if(vmu_unmap(process->address_space, (void*) thread->rse_user_base, ARCH_THREAD_RSE_SIZE) != VMA_OK) {
        LOG_FAIL("ia64: fork: failed to drop the inherited RSE mapping\n");
        sched_arch_thread_destroy(&thread->common);
        return nullptr;
    }

    void* mapped = nullptr;
    if(vmu_map_direct(process->address_space, (void*) thread->rse_user_base, ARCH_THREAD_RSE_SIZE, VMA_PROT_RW, VMA_CACHE_NORMAL, user_rse_phys, VMA_FLAG_FIXED | VMA_FLAG_NO_PAGEDB, &mapped) != VMA_OK || mapped != (void*) thread->rse_user_base) {
        LOG_FAIL("ia64: fork: failed to install the child RSE mapping\n");
        sched_arch_thread_destroy(&thread->common);
        return nullptr;
    }

    if(parent->process != nullptr && !ptm_rewrite(parent->process->address_space, parent_thread->rse_user_base, ARCH_THREAD_RSE_SIZE, VMA_PROT_RW, VMA_CACHE_NORMAL, VMA_PRIVILEGE_USER, false)) {
        LOG_WARN("ia64: fork: failed to make the parent's RSE mapping writable again\n");
    }

    arch_interrupt_frame_t* user_frame = sched_arch_alloc_user_frame(thread);
    memory_copy(user_frame, parent_frame, sizeof(arch_interrupt_frame_t));

    user_frame->regs.r14 = 0;
    user_frame->regs.r2 = 0;

    /// The child's dirty partition lives at its own kernel RSE block
    user_frame->regs.new_rse_size = thread->rse_base + dirty_size;

    /// Staging descriptor for the trampoline
    user_frame->fork_rse_src = user_rse_hhdm + bspstore_offset;
    user_frame->rse.fork_size = dirty_size;
    user_frame->is_user = true;

    sched_arch_prepare_switch_frame(thread, g_ia64_new_user_fork_thread_entry_code, (virt_addr_t) user_frame);

    /// Give the child the parent's preserved (callee saved) FP state
    arch_fpu_save(parent_thread->fpu_area);
    memory_copy(thread->fpu_area, parent_thread->fpu_area, arch_fpu_area_size());

    /// Child starts with the parent's signal mask
    thread->common.signal.masked_signal_set = parent->signal.masked_signal_set;

    return &thread->common;
}

thread_t* sched_arch_thread_current() {
    ia64_thread_t* thread = CPU_LOCAL_GET_CURRENT_THREAD();
    assert(thread != nullptr);
    return &thread->common;
}

void sched_arch_thread_destroy(thread_t* thread) {
    ia64_thread_t* arch_thread = CONTAINER_OF(thread, ia64_thread_t, common);

    if(arch_thread->fpu_area != nullptr) {
        arch_fpu_free_area(arch_thread->fpu_area);
    }

    if(arch_thread->kernel_stack_base != 0) {
        pmm_free_pages((uintptr_t) PTM_FROM_HHDM(arch_thread->kernel_stack_base), PMM_ORDER_16_PAGES);
    }

    if(arch_thread->rse_base != 0) {
        pmm_free_pages((uintptr_t) PTM_FROM_HHDM(arch_thread->rse_base), PMM_ORDER_16_PAGES);
    }

    if(arch_thread->rse_user_base != 0 && thread->process != nullptr) {
        if(vmu_unmap(thread->process->address_space, (void*) arch_thread->rse_user_base, ARCH_THREAD_RSE_SIZE) != VMA_OK) {
            LOG_KTRC("ia64: failed to unmap RSE backing store for thread %u\n", thread->tid);
        }
    }

    if(arch_thread->rse_user_phys != 0) {
        pmm_free_pages(arch_thread->rse_user_phys, PMM_ORDER_16_PAGES);
    }

    heap_free(arch_thread, sizeof(ia64_thread_t));
}

void sched_arch_context_switch(thread_t* t_current, thread_t* t_next, thread_state_t yield_state) {
    LOG_KTRC("core %d, current=%u, next=%u, state=%u\n", CPU_LOCAL_READ(core_id), t_current->tid, t_next->tid, yield_state);
    ia64_thread_t* current = CONTAINER_OF(t_current, ia64_thread_t, common);
    ia64_thread_t* next = CONTAINER_OF(t_next, ia64_thread_t, common);

    CPU_LOCAL_WRITE(current_kernel_stack_top, next->kernel_stack_top);
    CPU_LOCAL_WRITE(current_rse_base, next->rse_base);

    interrupt_set_usermode_stack(next->kernel_stack_top);

    /// Kernel threads always run on the global address space so that a process' page tables are never left loaded once it dies
    vma_address_space_t* next_address_space = next->common.process != nullptr ? next->common.process->address_space : g_vmk_global_address_space;
    ptm_load_address_space(next_address_space);

    arch_tr_set(CPU_LOCAL_READ(tr.stack_slot), next->kernel_stack_base, (phys_addr_t) PTM_FROM_HHDM(next->kernel_stack_base), ARCH_THREAD_KERNEL_STACK_SIZE);
    arch_tr_set(CPU_LOCAL_READ(tr.rse_slot), next->rse_base, (phys_addr_t) PTM_FROM_HHDM(next->rse_base), ARCH_THREAD_RSE_SIZE);

    ATOMIC_STORE(&t_current->sched.state, yield_state, ATOMIC_SEQ_CST);
    thread_state_t prev_state = ATOMIC_LOAD(&t_next->sched.state, ATOMIC_ACQUIRE);

    // These are treated as "running" states
    if(prev_state != THREAD_STATE_WAITING_IN_PROGRESS && prev_state != THREAD_STATE_WAITING_ABORTED) {
        ATOMIC_STORE(&t_next->sched.state, THREAD_STATE_RUNNING, ATOMIC_SEQ_CST);
    }

    if(current->fpu_area != nullptr) {
        arch_fpu_save(current->fpu_area);
    }
    if(next->fpu_area != nullptr) {
        arch_fpu_load(next->fpu_area);
    }

    ia64_thread_t* prev = ia64_context_switch(next->stack_pointer, next);
    sched_thread_drop(&prev->common);
}

void sched_arch_reset_preempt_timer() {
    uint64_t itc_frequency = arch_itc_frequency();
    if(itc_frequency == 0) {
        return;
    }

    uint64_t ticks = (itc_frequency * IA64_TIMER_PERIOD_MS) / 1000;
    if(ticks == 0) {
        ticks = 1;
    }

    ia64_set_itm(ia64_read_itc() + ticks);
}

DIAG_PUSH
DIAG_IGNORE("-Wmissing-prototypes")
void sched_arch_init(uint32_t core_id) {
    if(INIT_CORE_IS_BSP(core_id)) {
        g_timer_vector = arch_interrupt_alloc_allocate();
        interrupt_set_hardirq_handler(g_timer_vector, sched_timer_handler, nullptr);
        g_timer_check_dpc = dpc_create(timer_check_dpc, nullptr);
    }

    ia64_set_itv(g_timer_vector);
}
DIAG_POP
