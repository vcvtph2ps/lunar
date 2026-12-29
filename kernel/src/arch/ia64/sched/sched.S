#include <arch/ia64/internal/asm_defs.h>
#include <arch/ia64/internal/asm_macros.h>
#include <arch/ia64/internal/asm_offsets.h>

.macro save_register register
    mov r19 = \register
    ;;
    st8 [r17] = r19, 8
    ;;
.endm
.macro save_register_simple register
    st8 [r17] = \register, 8
    ;;
.endm
.macro restore_register register
    ld8 r19 = [r17], 8
    ;;
    mov \register = r19
    ;;
.endm
.macro restore_register_simple register
    ld8 \register = [r17], 8
    ;;
.endm

/// @brief Switch from the current thread to the next thread
/// @param in0 (r32) Saved kernel stack pointer of the incoming thread
/// @param in1 (r33) Pointer to the incoming ia64_thread_t
/// @return r8 The pointer to the (now) previous thread
IA64_ROUTINE(ia64_context_switch)
    // Allocate our own frame first so flushrs spills the caller's frame into our dirty partition
    alloc r16 = ar.pfs, 2, 0, 0, 0
    // incoming stack pointer
    mov r20 = in0
    // incoming thread
    mov r14 = in1
    adds r17 = CPU_LOCAL_OFF_CURRENT_THREAD, r13
    ;;
    // outgoing thread
    ld8 r21 = [r17]
    // current_thread = incoming
    st8 [r17] = r14
    ;;
    ; // return the outgoing thread
    mov r8 = r21
    ;;
    flushrs
    ;;
    adds r16 = -IA64_SF_SIZE, sp
    ;;
    // Move sp below the frame
    adds sp = -IA64_PSABI_SCRATCH_SIZE, r16
    ;;
    mov r17 = r16
    ;;

    // callee-saved state; save the caller's ar.unat before the spills overwrite it
    mov r18 = ar.unat
    adds r19 = IA64_SF_CALLER_UNAT_OFFSET, r16
    ;;
    st8 [r19] = r18
    mov ar.unat = r0
    ;;
    .irp reg, 4,5,6,7
        ia64_spill_gr r17, r\reg
    .endr
    save_register b0
    save_register b1
    save_register b2
    save_register b3
    save_register b4
    save_register b5
    save_register ar.pfs
    mov r18 = ar.unat
    ;;
    // NaT shadow collected by the r4-r7 spills
    st8 [r17] = r18, 8
    save_register ar.lc
    save_register ar.rsc
    ;;
    // BSPSTORE/RNAT require enforced-lazy mode
    mov ar.rsc = r0
    ;;
    save_register ar.bspstore
    save_register ar.rnat
    save_register pr
    ;;
    // outgoing->stack_pointer = frame base
    st8 [r21] = r16
    ;;
    // Move sp to the incoming stack before the first restore, as on the outgoing side
    // incoming->stack_pointer
    mov r16 = r20
    adds sp = -IA64_PSABI_SCRATCH_SIZE, r20
    ;;
    mov r17 = r16
    ;;

    // restore the incoming thread, RSE must be lazy before BSPSTORE/RNAT
    mov ar.rsc = r0
    ;;
    // Load the NaT shadow into ar.unat for the fills
    adds r19 = IA64_SF_AR_UNAT_OFFSET, r16
    ;;
    ld8 r19 = [r19]
    ;;
    mov ar.unat = r19
    adds r19 = IA64_SF_CALLER_UNAT_OFFSET, r16
    ;;
    ld8 r18 = [r19]
    ;;
    .irp reg, 4,5,6,7
        ia64_fill_gr r17, r\reg
    .endr
    restore_register b0
    restore_register b1
    restore_register b2
    restore_register b3
    restore_register b4
    restore_register b5
    restore_register ar.pfs
    // skip ar.unat
    adds r17 = 8, r17
    ;;
    restore_register ar.lc
    // hold ar.rsc
    ld8 r24 = [r17], 8
    ;;
    restore_register ar.bspstore
    restore_register ar.rnat
    restore_register pr
    ;;
    mov ar.unat = r18
    mov ar.rsc = r24
    adds sp = IA64_SF_SIZE, r16
    ;;
    // Backing store switches may move live values between physical registers
    invala
    ;;
    br.ret.sptk.many b0
    IA64_END_ROUTINE(ia64_context_switch)

/// @brief First function executed by a new kernel thread
/// @param r8 The previous thread (set by the switching in call)
/// @param r4 The thread entry point (as a plabel)
IA64_ROUTINE(ia64_new_thread_entry)
.Lnew_thread_code:
    adds r18 = CPU_LOCAL_OFF_KERNEL_GP, r13
    ;;
    ld8 gp = [r18]
    ;;
    alloc r16 = ar.pfs, 0, 3, 1, 0
    mov loc0 = r4
    mov loc1 = r8
    ;;
    adds out0 = IA64_THREAD_OFF_COMMON, r8
    br.call.sptk.many b0 = sched_thread_init_common
    ;;
    // r4 is an plabel
    mov r16 = loc0
    ;;
    ld8 r17 = [r16], 8
    ;;
    mov b6 = r17
    ;;
    br.call.sptk.many b0 = b6
    ;;
    br.call.sptk.many b0 = sched_thread_exit_kernel
    IA64_END_ROUTINE(ia64_new_thread_entry)

IA64_EXPORT_ROUTINE(g_ia64_new_thread_entry, .Lnew_thread_code)

/// @param r8 The previous thread (set by the switching-in call)
/// @param r4 Pointer to the prepared arch_interrupt_frame_t to return into
IA64_ROUTINE(ia64_new_user_thread_entry)
.Lnew_user_thread_code:
    adds r18 = CPU_LOCAL_OFF_KERNEL_GP, r13
    ;;
    ld8 gp = [r18]
    ;;
    alloc r16 = ar.pfs, 1, 12, 1, 0
    // the prepared frame
    mov loc0 = r4
    mov loc1 = r8
    ;;

    // Move sp below the interruption frame so the C call cannot overwrite it
    adds sp = -IA64_PSABI_SCRATCH_SIZE, r4
    ;;
    adds out0 = IA64_THREAD_OFF_COMMON, r8
    br.call.sptk.many b0 = sched_thread_init_common
    ;;
    mov r4 = loc0
    ;;
    mov r8 = loc1
    ;;

    // r2/r3 are shared and survive the bsw below, the frame's r2/r3 are parked in loc10/loc11.
    mov r2 = r4
    ;;
    ld8 r3 = [r2], 8
    ;;
    mov r1 = r3
    ;;
    // r2 of the frame
    ld8 loc10 = [r2], 8
    ;;
    // r3 of the frame
    ld8 loc11 = [r2], 8
    ;;
    ld8 r3 = [r2], 8
    ;;
    mov r4 = r3
    ;;
    ld8 r3 = [r2], 8
    ;;
    mov r5 = r3
    ;;
    ld8 r3 = [r2], 8
    ;;
    mov r6 = r3
    ;;
    ld8 r3 = [r2], 8
    ;;
    mov r7 = r3
    ;;
    ld8 r3 = [r2], 8
    ;;
    mov r8 = r3
    ;;
    ld8 r3 = [r2], 8
    ;;
    mov r9 = r3
    ;;
    ld8 r3 = [r2], 8
    ;;
    mov r10 = r3
    ;;
    ld8 r3 = [r2], 8
    ;;
    mov r11 = r3
    ;;
    ld8 r3 = [r2], 8
    ;;
    mov r12 = r3
    ;;
    // Stage r13 in bank 1 r27 until interrupts are disabled, until then r13 is the cpu local pointer
    ld8 r27 = [r2], 8
    ;;
    ld8 r3 = [r2], 8
    ;;
    mov r14 = r3
    ;;
    ld8 r3 = [r2], 8
    ;;
    mov r15 = r3
    ;;
    ld8 r3 = [r2], 8
    ;;
    // pr
    mov r18 = r3
    ;;
    ld8 r3 = [r2], 8
    ;;
    // b0
    mov loc2 = r3
    ;;
    ld8 r3 = [r2], 8
    ;;
    // b1
    mov loc3 = r3
    ;;
    ld8 r3 = [r2], 8
    ;;
    // b2
    mov loc4 = r3
    ;;
    ld8 r3 = [r2], 8
    ;;
    // b3
    mov loc5 = r3
    ;;
    ld8 r3 = [r2], 8
    ;;
    // b4
    mov loc6 = r3
    ;;
    ld8 r3 = [r2], 8
    ;;
    // b5
    mov loc7 = r3
    ;;
    ld8 r3 = [r2], 8
    ;;
    // b6
    mov loc8 = r3
    ;;
    ld8 r3 = [r2], 8
    ;;
    // b7
    mov loc9 = r3
    ;;
    ld8 r3 = [r2], 8
    ;;
    // ar.pfs
    mov r19 = r3
    ;;
    ld8 r3 = [r2], 8
    ;;
    // ar.unat
    mov r20 = r3
    ;;
    ld8 r3 = [r2], 8
    ;;
    // ar.rsc
    mov r21 = r3
    ;;
    ld8 r3 = [r2], 8
    ;;
    // ar.bspstore
    mov r22 = r3
    ;;
    ld8 r3 = [r2], 8
    ;;
    // ar.rnat
    mov r23 = r3
    ;;
    ld8 r3 = [r2], 8
    ;;
    // control.iip
    mov r24 = r3
    ;;
    ld8 r3 = [r2], 8
    ;;
    // control.ipsr
    mov r25 = r3
    ;;
    ld8 r3 = [r2], 8
    ;;
    // control.ifs
    mov r26 = r3
    ;;

    // Restore the frame's r2/r3
    mov r2 = loc10
    ;;
    mov r3 = loc11
    ;;

    mov pr = r18, -1
    ;;
    mov b0 = loc2
    ;;
    mov b1 = loc3
    ;;
    mov b2 = loc4
    ;;
    mov b3 = loc5
    ;;
    mov b4 = loc6
    ;;
    mov b5 = loc7
    ;;
    mov b6 = loc8
    ;;
    mov b7 = loc9
    ;;

    // Clear PSR.ic and PSR.i for rfi
    rsm IA64_PSR_IC | IA64_PSR_I
    ;;
    srlz.i
    ;;
    srlz.d
    ;;

    // Safe now to make r13 the thread pointer
    mov r13 = r27
    ;;

    mov ar.rsc = r0
    ;;
    mov ar.pfs = r19
    ;;
    mov ar.unat = r20
    ;;
    mov ar.bspstore = r22
    ;;
    mov ar.rnat = r23
    ;;

    // BSPSTORE leaves the frame incomplete where loadrs is undefined, so we cannot use it
    mov ar.rsc = r21
    ;;

    // Complete the frame
    mov cr.iip = r24
    ;;
    mov cr.ipsr = r25
    ;;
    mov cr.ifs = r26
    ;;

    // Backing store switch may move values between physical registers
    invala
    ;;
    rfi
    ;;
    IA64_END_ROUTINE(ia64_new_user_thread_entry)

IA64_EXPORT_ROUTINE(g_ia64_new_user_thread_entry, .Lnew_user_thread_code)

/// @brief First function executed by a forked userspace thread
/// @param r8 The previous thread (set by the switching-in call)
/// @param r4 Pointer to the prepared arch_interrupt_frame_t
/// @note Copies the staged dirty partition down to the child's RSE base before
/// returning through ia64_userspace_return.
IA64_ROUTINE(ia64_new_user_fork_thread_entry)
.Lnew_user_fork_thread_code:
    adds r18 = CPU_LOCAL_OFF_KERNEL_GP, r13
    ;;
    ld8 gp = [r18]
    ;;

    // Put our C frame directly above [base, base + dirty_size)
    adds r18 = IA64_FRAME_RSE_OFFSET, r4
    ;;
    // dirty partition size
    ld8 r20 = [r18]
    mov r18 = ar.k6
    ;;
    adds r18 = CPU_LOCAL_OFF_CURRENT_RSE_BASE, r18
    ;;
    // child kernel RSE base
    ld8 r19 = [r18]
    ;;
    add r21 = r19, r20
    ;;
    adds r21 = 15, r21
    ;;
    // scratch top, above the partition
    and r21 = -16, r21
    ;;

    // Discard the switch's frame and put the RSE above the copy region
    mov ar.rsc = r0
    ;;
    alloc r16 = ar.pfs, 0, 0, 0, 0
    ;;
    mov ar.bspstore = r21
    ;;

    alloc r16 = ar.pfs, 1, 2, 1, 0
    mov loc0 = r4
    mov loc1 = r8
    ;;
    adds out0 = IA64_THREAD_OFF_COMMON, r8
    br.call.sptk.many b0 = sched_thread_init_common
    ;;
    // frame, in a shared register
    mov r2 = loc0
    ;;

    // Load the staging descriptor and destination base before the frame collapse
    adds r18 = IA64_FRAME_FORK_RSE_SRC_OFFSET, r2
    ;;
    // staged partition, kernel address
    ld8 r20 = [r18]
    adds r18 = IA64_FRAME_RSE_OFFSET, r2
    ;;
    // dirty partition size
    ld8 r21 = [r18]
    mov r18 = ar.k6
    ;;
    adds r18 = CPU_LOCAL_OFF_CURRENT_RSE_BASE, r18
    ;;
    // destination base
    ld8 r22 = [r18]
    ;;
    add r23 = r22, r21
    ;;
    adds r23 = 15, r23
    ;;
    // scratch top, above the destination
    and r23 = -16, r23
    ;;

    // Collapse our C frame and park the RSE above the destination
    mov ar.rsc = r0
    ;;
    flushrs
    ;;
    alloc r16 = ar.pfs, 0, 0, 0, 0
    ;;
    mov ar.bspstore = r23
    ;;

    // Copy the staged dirty partition down to the base
    mov r24 = r20
    mov r25 = r22
    mov r26 = r21
    ;;
.Lfork_rse_copy:
    cmp.eq p6, p7 = r26, r0
(p6) br.cond.sptk.few .Lfork_rse_copy_done
    ld8 r27 = [r24], 8
    ;;
    st8 [r25] = r27, 8
    adds r26 = -8, r26
    br.cond.sptk.few .Lfork_rse_copy

.Lfork_rse_copy_done:
    // Point rse.load_base at the child's RSE base for ia64_userspace_return's loadrs
    adds r18 = IA64_FRAME_RSE_OFFSET, r2
    ;;
    st8 [r18] = r22
    ;;

    // Return through ia64_userspace_return_global, which reads the frame from r2
    br.cond.sptk.many ia64_userspace_return_global
    IA64_END_ROUTINE(ia64_new_user_fork_thread_entry)

IA64_EXPORT_ROUTINE(g_ia64_new_user_fork_thread_entry, .Lnew_user_fork_thread_code)
.section .note.GNU-stack, "", %progbits
