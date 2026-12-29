#include <arch/ia64/internal/asm_defs.h>
#include <arch/ia64/interrupts/interrupt.h>
#include <arch/ia64/sched/thread.h>
#include <arch/ia64/userspace/signal.h>
#include <common/assert.h>
#include <common/cpu_local.h>
#include <common/interrupts/interrupt.h>
#include <common/log.h>
#include <common/sched/process.h>
#include <common/sched/thread.h>
#include <common/userspace/signal.h>
#include <common/userspace/userptr.h>
#include <lib/helpers.h>
#include <lib/string.h>
#include <lib/types.h>
#include <memory/heap.h>
#include <memory/ptm.h>
#include <uapi/signal.h>

#define IA64_SIGNAL_RED_ZONE 128

typedef struct {
    /// ar.bsp at the interruption
    uint64_t bsp;
    /// Size in bytes of the interrupted dirty partition
    uint64_t dirty;
} ia64_signal_rse_t;

typedef struct {
    uint64_t entry;
    uint64_t gp;
} ia64_plabel_t;

/// @brief Reads a user procedure descriptor
static bool ia64_read_plabel(uintptr_t address, ia64_plabel_t* out) {
    userptr_t* pointer = userptr_create(address, sizeof(ia64_plabel_t));
    if(pointer == nullptr) {
        return false;
    }

    bool ok = userptr_read_full(pointer, out);
    heap_free(pointer, sizeof(userptr_t));
    return ok;
}

extern void ia64_userspace_return(arch_interrupt_frame_t* frame);


void signal_arch_setup_frame(arch_interrupt_frame_t* frame, uapi_signal_info_t* signal_info, uapi_signal_handler_t* handler) {
    ia64_thread_t* arch_thread = CPU_LOCAL_GET_CURRENT_THREAD();
    thread_t* thread = &arch_thread->common;

    /// @todo: sigaltstack
    uintptr_t stack_pointer = frame->regs.r12;

    /// Handler may clobber the interrupted frame's red zone.
    stack_pointer -= IA64_SIGNAL_RED_ZONE;

    stack_pointer -= sizeof(ia64_signal_rse_t);
    stack_pointer = ALIGN_DOWN(stack_pointer, 16);
    userptr_t* rse_pointer = userptr_create(stack_pointer, sizeof(ia64_signal_rse_t));

    stack_pointer -= sizeof(uapi_signal_info_t);
    stack_pointer = ALIGN_DOWN(stack_pointer, 16);
    userptr_t* signal_info_pointer = userptr_create(stack_pointer, sizeof(uapi_signal_info_t));

    stack_pointer -= sizeof(uapi_signal_ucontext_t);
    stack_pointer = ALIGN_DOWN(stack_pointer, 16);
    userptr_t* ucontext_pointer = userptr_create(stack_pointer, sizeof(uapi_signal_ucontext_t));

    if(rse_pointer == nullptr || signal_info_pointer == nullptr || ucontext_pointer == nullptr) {
        process_kill(thread->process, PROCESS_TERMINATED, UAPI_SIGNAL_SEGV);
        return;
    }

    uapi_signal_ucontext_t context = {};
    context.sigmask = thread->signal.masked_signal_set;
    context.mcontext.pc = frame->regs.control.iip;
    context.mcontext.flags = (frame->regs.control.ipsr & IA64_IPSR_RI_MASK) >> IA64_IPSR_RI_SHIFT;

    uint64_t dirty_size = frame->regs.new_rse_size - CPU_LOCAL_READ(current_rse_base);

    uintptr_t signal_rse_base = CPU_LOCAL_READ(current_rse_base);
    if(dirty_size != 0 && dirty_size <= ARCH_THREAD_RSE_SIZE - 512) {
        /// flushrs writes all dirty registers to the backing store
        __asm__ volatile(";;\n\tflushrs\n\t;;" ::: "memory");

        uintptr_t save_base = ALIGN_DOWN(signal_rse_base + ARCH_THREAD_RSE_SIZE - ALIGN_UP(dirty_size, 16), 512);
        memory_copy((void*) save_base, (const void*) signal_rse_base, dirty_size);
    }

    context.mcontext.gregs[0] = 0;
    context.mcontext.gregs[1] = frame->regs.r1;
    context.mcontext.gregs[2] = frame->regs.r2;
    context.mcontext.gregs[3] = frame->regs.r3;
    context.mcontext.gregs[4] = frame->regs.r4;
    context.mcontext.gregs[5] = frame->regs.r5;
    context.mcontext.gregs[6] = frame->regs.r6;
    context.mcontext.gregs[7] = frame->regs.r7;
    context.mcontext.gregs[8] = frame->regs.r8;
    context.mcontext.gregs[9] = frame->regs.r9;
    context.mcontext.gregs[10] = frame->regs.r10;
    context.mcontext.gregs[11] = frame->regs.r11;
    context.mcontext.gregs[12] = frame->regs.r12;
    context.mcontext.gregs[13] = frame->user_r13;
    context.mcontext.gregs[14] = frame->regs.r14;
    context.mcontext.gregs[15] = frame->regs.r15;
    context.mcontext.gregs[16] = frame->r16;
    context.mcontext.gregs[17] = frame->r17;
    context.mcontext.gregs[18] = frame->r18;
    context.mcontext.gregs[19] = frame->r19;
    context.mcontext.gregs[20] = frame->r20;
    context.mcontext.gregs[21] = frame->r21;
    context.mcontext.gregs[22] = frame->r22;
    context.mcontext.gregs[23] = frame->r23;
    context.mcontext.gregs[24] = frame->r24;
    context.mcontext.gregs[25] = frame->r25;
    context.mcontext.gregs[26] = frame->r26;
    context.mcontext.gregs[27] = frame->r27;
    context.mcontext.gregs[28] = frame->r28;
    context.mcontext.gregs[29] = frame->r29;
    context.mcontext.gregs[30] = frame->r30;
    context.mcontext.gregs[31] = frame->r31;

    context.mcontext.pr = frame->regs.pr;
    context.mcontext.br[0] = frame->regs.b0;
    context.mcontext.br[1] = frame->regs.b1;
    context.mcontext.br[2] = frame->regs.b2;
    context.mcontext.br[3] = frame->regs.b3;
    context.mcontext.br[4] = frame->regs.b4;
    context.mcontext.br[5] = frame->regs.b5;
    context.mcontext.br[6] = frame->regs.b6;
    context.mcontext.br[7] = frame->regs.b7;

    context.mcontext.ar_pfs = frame->regs.ar_pfs;
    context.mcontext.ar_unat = frame->regs.ar_unat;
    context.mcontext.ar_rsc = frame->regs.ar_rsc;
    context.mcontext.ar_bspstore = frame->regs.ar_bspstore;
    context.mcontext.ar_rnat = frame->regs.ar_rnat;
    context.mcontext.ar_ifs = frame->regs.control.ifs;
    context.mcontext.ar_fpsr = frame->ar_fpsr;
    context.mcontext.ar_lc = frame->ar_lc;
    context.mcontext.ar_ccv = frame->ar_ccv;

    memory_copy(context.mcontext.fp_scratch, frame->fp_scratch, sizeof(context.mcontext.fp_scratch));

    ia64_signal_rse_t rse = {
        .bsp = frame->regs.new_rse_size,
        .dirty = dirty_size,
    };

    uintptr_t signal_info_address = signal_info_pointer->user_ptr;
    uintptr_t ucontext_address = ucontext_pointer->user_ptr;

    context.stack.size = rse_pointer->user_ptr;

    bool ok = true;
    ok &= userptr_write_full(signal_info_pointer, signal_info);
    ok &= userptr_write_full(ucontext_pointer, &context);
    ok &= userptr_write_full(rse_pointer, &rse);

    ia64_plabel_t handler_plabel;
    ia64_plabel_t restorer_plabel;
    ok &= ia64_read_plabel(handler->handler, &handler_plabel);
    ok &= ia64_read_plabel(handler->restorer, &restorer_plabel);

    heap_free(signal_info_pointer, sizeof(userptr_t));
    heap_free(ucontext_pointer, sizeof(userptr_t));
    heap_free(rse_pointer, sizeof(userptr_t));

    if(!ok) {
        process_kill(thread->process, PROCESS_TERMINATED, UAPI_SIGNAL_SEGV);
        return;
    }


    frame->regs.r1 = handler_plabel.gp;
    frame->regs.b0 = restorer_plabel.entry;
    frame->regs.control.iip = handler_plabel.entry;

    frame->regs.control.ipsr &= ~IA64_IPSR_RI_MASK;

    frame->regs.r12 = ucontext_address;

    frame->regs.r8 = (uint64_t) signal_info->signal_number;
    frame->regs.r9 = signal_info_address;
    frame->regs.r10 = ucontext_address;
}

[[noreturn]] void signal_arch_enter_handler(arch_interrupt_frame_t* frame) {
    ia64_userspace_return(frame);
    ASSERT_UNREACHABLE();
}

[[noreturn]] void signal_arch_restore_frame(uapi_signal_ucontext_t* context) {
    arch_interrupt_frame_t frame = {};

    /// gr0 (gregs[0]) is always zero and is ignored.
    frame.regs.r1 = context->mcontext.gregs[1];
    frame.regs.r2 = context->mcontext.gregs[2];
    frame.regs.r3 = context->mcontext.gregs[3];
    frame.regs.r4 = context->mcontext.gregs[4];
    frame.regs.r5 = context->mcontext.gregs[5];
    frame.regs.r6 = context->mcontext.gregs[6];
    frame.regs.r7 = context->mcontext.gregs[7];
    frame.regs.r8 = context->mcontext.gregs[8];
    frame.regs.r9 = context->mcontext.gregs[9];
    frame.regs.r10 = context->mcontext.gregs[10];
    frame.regs.r11 = context->mcontext.gregs[11];
    frame.regs.r12 = context->mcontext.gregs[12];
    frame.regs.r14 = context->mcontext.gregs[14];
    frame.regs.r15 = context->mcontext.gregs[15];
    /// r16-r31 are restored by ia64_userspace_return from the frame.
    frame.r16 = context->mcontext.gregs[16];
    frame.r17 = context->mcontext.gregs[17];
    frame.r18 = context->mcontext.gregs[18];
    frame.r19 = context->mcontext.gregs[19];
    frame.r20 = context->mcontext.gregs[20];
    frame.r21 = context->mcontext.gregs[21];
    frame.r22 = context->mcontext.gregs[22];
    frame.r23 = context->mcontext.gregs[23];
    frame.r24 = context->mcontext.gregs[24];
    frame.r25 = context->mcontext.gregs[25];
    frame.r26 = context->mcontext.gregs[26];
    frame.r27 = context->mcontext.gregs[27];
    frame.r28 = context->mcontext.gregs[28];
    frame.r29 = context->mcontext.gregs[29];
    frame.r30 = context->mcontext.gregs[30];
    frame.r31 = context->mcontext.gregs[31];

    frame.regs.pr = context->mcontext.pr;
    frame.regs.b0 = context->mcontext.br[0];
    frame.regs.b1 = context->mcontext.br[1];
    frame.regs.b2 = context->mcontext.br[2];
    frame.regs.b3 = context->mcontext.br[3];
    frame.regs.b4 = context->mcontext.br[4];
    frame.regs.b5 = context->mcontext.br[5];
    frame.regs.b6 = context->mcontext.br[6];
    frame.regs.b7 = context->mcontext.br[7];
    frame.regs.ar_pfs = context->mcontext.ar_pfs;
    frame.regs.ar_unat = context->mcontext.ar_unat;
    frame.regs.ar_rsc = context->mcontext.ar_rsc;
    frame.regs.ar_bspstore = context->mcontext.ar_bspstore;
    frame.regs.ar_rnat = context->mcontext.ar_rnat;
    frame.ar_lc = context->mcontext.ar_lc;
    frame.ar_ccv = context->mcontext.ar_ccv;
    frame.ar_fpsr = context->mcontext.ar_fpsr;
    memory_copy(frame.fp_scratch, context->mcontext.fp_scratch, sizeof(frame.fp_scratch));

    frame.regs.control.iip = context->mcontext.pc;
    frame.regs.control.ifs = context->mcontext.ar_ifs;

    frame.regs.control.ipsr = IA64_PSR_DT | IA64_PSR_I | IA64_PSR_IC | IA64_PSR_IT | IA64_PSR_RT | IA64_PSR_BN | ((uint64_t) IA64_CPL_USER << IA64_PSR_CPL_SHIFT) | (((uint64_t) context->mcontext.flags << IA64_IPSR_RI_SHIFT) & IA64_IPSR_RI_MASK);

    ia64_userspace_restore_set_r13(&frame, context->mcontext.gregs[13]);

    uint64_t dirty_size = 0;
    userptr_t* rse_pointer = userptr_create(context->stack.size, sizeof(ia64_signal_rse_t));
    if(rse_pointer != nullptr) {
        ia64_signal_rse_t rse;
        if(userptr_read_full(rse_pointer, &rse)) {
            dirty_size = rse.dirty;
        }
        heap_free(rse_pointer, sizeof(userptr_t));
    }
    uintptr_t rse_base = CPU_LOCAL_READ(current_rse_base);
    uintptr_t save_base = rse_base;
    if(dirty_size != 0 && dirty_size <= ARCH_THREAD_RSE_SIZE - 512) {
        save_base = ALIGN_DOWN(rse_base + ARCH_THREAD_RSE_SIZE - ALIGN_UP(dirty_size, 16), 512);
    }

    frame.regs.new_rse_size = save_base + dirty_size;
    frame.rse.load_base = save_base;

    ia64_userspace_return(&frame);
    ASSERT_UNREACHABLE();
}
