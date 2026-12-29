#include <arch/ia64/internal/asm_defs.h>
#include <arch/ia64/internal/asm_macros.h>
#include <arch/ia64/internal/asm_offsets.h>

    .section .text, "ax"

.macro user_save_register register
    mov r18 = \register
    ;;
    st8 [r19] = r18, 8
    ;;
.endm

.macro user_save_register_simple register
    st8 [r19] = \register, 8
    ;;
.endm

.macro user_restore_register register
    ld8 r18 = [r19], 8
    ;;
    mov \register = r18
    ;;
.endm

.macro user_restore_register_simple register
    ld8 \register = [r19], 8
    ;;
.endm

IA64_ROUTINE(ia64_interrupt_from_user)
.Linterrupt_from_user:
    // r20 holds the interrupted pr
    mov r19 = ar.k6
    ;;
    adds r19 = CPU_LOCAL_OFF_CURRENT_KERNEL_STACK_TOP, r19
    ;;
    ld8 r19 = [r19]
    ;;
    adds r19 = -IA64_PSABI_SCRATCH_SIZE - IA64_SF_SIZE - IA64_FRAME_SIZE, r19
    ;;
    // Save ar.unat before the spills collect NaT bits into it
    adds r18 = IA64_FRAME_AR_UNAT_OFFSET, r19
    ;;
    mov r17 = ar.unat
    ;;
    st8 [r18] = r17
    mov ar.unat = r0
    ;;
    // r1-r15 are shared between banks; r13 is the user thread pointer and must be saved
    .irp reg, 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
        ia64_spill_gr r19, r\reg
    .endr
    user_save_register r20
    user_save_register b0
    user_save_register b1
    user_save_register b2
    user_save_register b3
    user_save_register b4
    user_save_register b5
    user_save_register b6
    user_save_register b7
    user_save_register ar.pfs
    // ar.unat is captured before the spills
    adds r19 = 8, r19
    user_save_register ar.rsc
    ;;
    // BSPSTORE/RNAT are only readable in enforced lazy mode
    mov ar.rsc = r0
    ;;
    user_save_register ar.bspstore
    user_save_register ar.rnat
    user_save_register cr.iip
    user_save_register cr.ipsr
    // Snapshot the frame marker into cr.ifs
    cover
    ;;
    user_save_register cr.ifs
    user_save_register cr.isr
    user_save_register cr.ifa
    user_save_register cr.iim
    user_save_register cr.iipa

    // Switch the RSE to the kernel's pinned backing store
    mov r16 = ar.k6
    ;;
    adds r16 = CPU_LOCAL_OFF_CURRENT_RSE_BASE, r16
    ;;
    ld8 r16 = [r16]
    ;;
    mov ar.bspstore = r16
    ;;
    // Save BSP at the top of the interrupted context's registers
    mov r17 = ar.bsp
    ;;
    // new_rse_size
    user_save_register_simple r17
    // vector
    user_save_register_simple r31
    // ar_ccv, needed for a retried cmpxchgr31
    user_save_register ar.ccv
    // fork_rse_src
    user_save_register_simple r0
    // rse.load_base
    user_save_register_simple r16
    // r13 is the interrupted thread pointer (syscall error goes in r2)
    // user_r13
    user_save_register_simple r13
    // is_user, filled in by the dispatcher
    user_save_register_simple r0
    // ar_lc, a retried br.cloop needs its counter
    user_save_register ar.lc
    ;;

    mov r15 = r19
    ;;
    bsw.1
    ;;
    .irp reg, 16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
        ia64_spill_gr r15, r\reg
    .endr
    // Save the NaT shadow collected by the spills
    adds r18 = IA64_FRAME_UNAT_SHADOW_OFFSET - IA64_FRAME_FP_OFFSET, r15
    ;;
    mov r16 = ar.unat
    ;;
    st8 [r18] = r16
    ;;
    .irp reg, 6,7,8,9,10,11,12,13,14,15
        ia64_spill_fr r15, f\reg
    .endr
    mov r16 = ar.fpsr
    ;;
    st8 [r15] = r16, 16
    ;;
    adds r18 = -IA64_FRAME_SIZE, r15
    ;;
    ssm psr.ic
    ;;
    srlz.d
    ;;

    adds r12 = -IA64_PSABI_SCRATCH_SIZE, r18
    ;;
    mov r17 = ar.k6
    ;;
    adds r17 = CPU_LOCAL_OFF_KERNEL_GP, r17
    ;;
    ld8 r1 = [r17]
    mov r13 = ar.k6
    ;;
    alloc r17 = ar.pfs, 0, 1, 1, 0
    ;;
    mov out0 = r18
    br.call.sptk.many b0 = ia64_handle_interrupt
    ;;
    adds r18 = IA64_PSABI_SCRATCH_SIZE, r12
    ;;
    mov r32 = r18
    ;;
    br.cond.sptk.many ia64_userspace_return
    IA64_END_ROUTINE(ia64_interrupt_from_user)

IA64_EXPORT_ROUTINE(g_ia64_interrupt_from_user, .Linterrupt_from_user)

IA64_ROUTINE(ia64_userspace_return)
.Luserspace_return:
    mov r17 = r32 // frame
    ;;
    br.cond.sptk.few .Luserspace_return_have_frame

.globl ia64_userspace_return_global
.type ia64_userspace_return_global, @function
ia64_userspace_return_global:
.Luserspace_return_global:
    mov r17 = r2 // frame
    ;;
.Luserspace_return_have_frame:
    rsm IA64_PSR_IC | IA64_PSR_I
    ;;
    srlz.d
    ;;
    // Keep the frame base in shared r13
    mov r13 = r17
    ;;

    // Enforced lazy mode for the BSPSTORE/RNAT restore
    mov ar.rsc = r0
    ;;
    // running save pointer
    mov r19 = r17
    ;;

    adds r16 = IA64_FRAME_UNAT_SHADOW_OFFSET, r13
    ;;
    ld8 r16 = [r16]
    ;;
    mov ar.unat = r16
    ;;

    .irp reg, 1,2,3,4,5,6,7,8,9,10,11,12
        ia64_fill_gr r19, r\reg
    .endr
    adds r19 = 8, r19
    ;;
    .irp reg, 14,15
        ia64_fill_gr r19, r\reg
    .endr
    ld8 r16 = [r19], 8
    ;;
    mov pr = r16, -1
    ;;
    user_restore_register b0
    user_restore_register b1
    user_restore_register b2
    user_restore_register b3
    user_restore_register b4
    user_restore_register b5
    user_restore_register b6
    user_restore_register b7


    // ar.pfs
    ld8 r16 = [r19], 8
    ;;
    // ar.unat is restored from the interrupted copy at the end
    adds r19 = 8, r19
    ;;
    // ar.rsc
    ld8 r18 = [r19], 8
    ;;
    // ar.bspstore
    ld8 r20 = [r19], 8
    ;;
    // ar.rnat
    ld8 r21 = [r19], 8
    ;;

    alloc r22 = ar.pfs, 0, 0, 0, 0
    ;;
    flushrs
    ;;
    loadrs
    ;;
    adds r22 = IA64_FRAME_NEW_RSE_OFFSET, r13
    ;;
    ld8 r22 = [r22]
    ;;
    mov ar.bspstore = r22
    ;;
    adds r23 = IA64_FRAME_RSE_OFFSET, r13
    ;;
    ld8 r23 = [r23]
    ;;
    sub r22 = r22, r23
    ;;
    shl r22 = r22, IA64_RSC_LOADRS_SHIFT
    ;;
    mov ar.rsc = r22
    ;;
    loadrs
    ;;
    mov ar.bspstore = r20
    ;;
    mov ar.rnat = r21
    ;;
    mov ar.pfs = r16
    ;;
    mov ar.rsc = r18
    ;;
    adds r22 = IA64_FRAME_CCV_OFFSET, r13
    ;;
    ld8 r22 = [r22]
    ;;
    mov ar.ccv = r22
    ;;
    adds r22 = IA64_FRAME_LC_OFFSET, r13
    ;;
    ld8 r22 = [r22]
    ;;
    mov ar.lc = r22
    ;;
    user_restore_register cr.iip
    user_restore_register cr.ipsr
    user_restore_register cr.ifs
    ;;

    adds r15 = IA64_FRAME_FP_OFFSET, r13
    ;;
    .irp reg, 6,7,8,9,10,11,12,13,14,15
        ia64_fill_fr r15, f\reg
    .endr
    ld8 r16 = [r15]
    ;;
    mov ar.fpsr = r16
    ;;

    adds r15 = IA64_FRAME_GR16_OFFSET, r13
    ;;
    .irp reg, 16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
        ia64_fill_gr r15, r\reg
    .endr
    adds r15 = 14 * 8, r13
    ;;
    ld8.fill r15 = [r15]
    ;;
    bsw.0
    ;;
    adds r16 = IA64_FRAME_AR_UNAT_OFFSET, r13
    ;;
    ld8 r16 = [r16]
    ;;
    mov ar.unat = r16
    ;;
    bsw.1
    ;;
    adds r13 = IA64_FRAME_USER_R13_OFFSET, r13
    ;;
    ld8 r13 = [r13]
    ;;
    invala
    ;;
    rfi
    ;;
IA64_END_ROUTINE(ia64_userspace_return)
IA64_EXPORT_ROUTINE(g_ia64_userspace_return, .Luserspace_return)

IA64_ROUTINE(ia64_userspace_restore)
.Luserspace_restore:
    br.cond.sptk.many ia64_userspace_return
IA64_END_ROUTINE(ia64_userspace_restore)
IA64_EXPORT_ROUTINE(g_ia64_userspace_restore, .Luserspace_restore)
.section .note.GNU-stack, "", %progbits
