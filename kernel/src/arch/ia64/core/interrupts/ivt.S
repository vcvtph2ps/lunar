#include <arch/ia64/internal/asm_defs.h>
#include <arch/ia64/internal/asm_macros.h>
#include <arch/ia64/internal/asm_offsets.h>

    .section .text, "ax"

    .macro ivt_refill_vector vec
        .org g_ia64_ivt + \vec, 0
        nop.m 0
        nop.i 0
        br.cond.sptk.few ia64_soft_tlb_refill
    .endm

    .macro ivt_vector vec
        .org g_ia64_ivt + \vec, 0
        mov r31 = \vec
        nop.i 0
        br.cond.sptk.few ia64_interrupt_entry
    .endm

/// @note: table is 32K, but 64K alignment lets one TR map the whole IVT
.balign 0x10000
.globl g_ia64_ivt
.type g_ia64_ivt, @object
g_ia64_ivt:
    ivt_refill_vector 0x0000 // VHPT translation
    ivt_refill_vector 0x0400 // Instruction TLB
    ivt_refill_vector 0x0800 // Data TLB
    ivt_refill_vector 0x0c00 // Alternate Instruction TLB
    ivt_refill_vector 0x1000 // Alternate Data TLB
    .org g_ia64_ivt + 0x1400, 0
.Lnested_hang:
    nop.m 0
    nop.i 0
    br.cond.sptk.few .Lnested_hang

    ivt_vector 0x1800 // Instruction Key Miss
    ivt_vector 0x1c00 // Data Key Miss
    ivt_vector 0x2000 // Dirty-Bit
    ivt_vector 0x2400 // Instruction Access-Bit
    ivt_vector 0x2800 // Data Access-Bit
    ivt_vector 0x2c00 // Break Instruction
    ivt_vector 0x3000 // External Interrupt
    ivt_vector 0x3400 // Virtual External Interrupt
    ivt_vector 0x3800 // Reserved
    ivt_vector 0x3c00 // Reserved
    ivt_vector 0x4000 // Reserved
    ivt_vector 0x4400 // Reserved
    ivt_vector 0x4800 // Reserved
    ivt_vector 0x4c00 // Reserved

    ivt_vector 0x5000 // Page Not Present
    ivt_vector 0x5100 // Key Permission
    ivt_vector 0x5200 // Instruction Access Rights
    ivt_vector 0x5300 // Data Access Rights
    ivt_vector 0x5400 // General Exception
    ivt_vector 0x5500 // Disabled FP-Register
    ivt_vector 0x5600 // NaT Consumption
    ivt_vector 0x5700 // Speculation
    ivt_vector 0x5800 // Reserved for software use
    ivt_vector 0x5900 // Debug
    ivt_vector 0x5a00 // Unaligned Reference
    ivt_vector 0x5b00 // Unsupported Data Reference
    ivt_vector 0x5c00 // Floating point Fault
    ivt_vector 0x5d00 // Floating point Trap
    ivt_vector 0x5e00 // Lower-Privilege Transfer Trap
    ivt_vector 0x5f00 // Taken Branch Trap
    ivt_vector 0x6000 // Single Step Trap
    ivt_vector 0x6100 // Virtualization
    ivt_vector 0x6200 // Reserved
    ivt_vector 0x6300 // Reserved
    ivt_vector 0x6400 // Reserved
    ivt_vector 0x6500 // Reserved
    ivt_vector 0x6600 // Reserved
    ivt_vector 0x6700 // Reserved
    ivt_vector 0x6800 // Reserved
    ivt_vector 0x6900 // IA-32 Exception
    ivt_vector 0x6a00 // IA-32 Intercept
    ivt_vector 0x6b00 // IA-32 Interrupt
    ivt_vector 0x6c00 // Reserved
    ivt_vector 0x6d00 // Reserved
    ivt_vector 0x6e00 // Reserved
    ivt_vector 0x6f00 // Reserved
    ivt_vector 0x7000 // Reserved
    ivt_vector 0x7100 // Reserved
    ivt_vector 0x7200 // Reserved
    ivt_vector 0x7300 // Reserved
    ivt_vector 0x7400 // Reserved
    ivt_vector 0x7500 // Reserved
    ivt_vector 0x7600 // Reserved
    ivt_vector 0x7700 // Reserved
    ivt_vector 0x7800 // Reserved
    ivt_vector 0x7900 // Reserved
    ivt_vector 0x7a00 // Reserved
    ivt_vector 0x7b00 // Reserved
    ivt_vector 0x7c00 // Reserved
    ivt_vector 0x7d00 // Reserved
    ivt_vector 0x7e00 // Reserved
    ivt_vector 0x7f00 // Reserved

    .size g_ia64_ivt, 0x8000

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


/// @note On entry: bank 0 selected, PSR.ic/PSR.i clear, r31 = IVT offset, GR16-GR31 scratch
IA64_ROUTINE(ia64_interrupt_entry)
.Linterrupt_entry:
    mov r20 = pr
    mov r17 = cr.ipsr
    ;;
    extr.u r17 = r17, IA64_PSR_CPL_SHIFT, IA64_PSR_CPL_WIDTH
    ;;
    cmp.ne p6, p7 = r17, r0
(p6) br.cond.sptk.few ia64_interrupt_from_user

    adds r16 = -IA64_FRAME_SIZE, r12
    ;;
    // frame base
    mov r18 = r16
    // running store pointer
    mov r17 = r16
    ;;

    // Save and clear ar.unat before the first st8.spill
    adds r19 = IA64_FRAME_AR_UNAT_OFFSET, r18
    ;;
    mov r16 = ar.unat
    ;;
    st8 [r19] = r16
    mov ar.unat = r0
    ;;

    .irp reg, 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
        ia64_spill_gr r17, r\reg
    .endr
    save_register r20 // r20 contains the saved pr from entry
    save_register b0
    save_register b1
    save_register b2
    save_register b3
    save_register b4
    save_register b5
    save_register b6
    save_register b7
    save_register ar.pfs
    adds r17 = 8, r17
    save_register ar.rsc
    mov ar.rsc = r0
    ;;
    save_register ar.bspstore
    save_register ar.rnat
    save_register cr.iip
    save_register cr.ipsr
    ;;
    cover
    ;;
    save_register cr.ifs
    save_register cr.isr
    save_register cr.ifa
    save_register cr.iim
    save_register cr.iipa
    // new_rse_size
    save_register_simple r0
    // vector
    save_register_simple r31
    // ar_ccv
    save_register ar.ccv
    // fork_rse_src
    save_register_simple r0
    // rse.load_base
    save_register_simple r0
    // user_r13
    save_register_simple r0
    // is_user
    save_register_simple r0
    // ar_lc
    save_register ar.lc
    ;;
    bsw.1
    ;;
    // r15 is shared and already saved, so it is free scratch; r17 is banked and must be saved.
    adds r15 = IA64_FRAME_GR16_FROM_SP, r12
    ;;
    .irp reg, 16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
        ia64_spill_gr r15, r\reg
    .endr
    adds r18 = -IA64_FRAME_SIZE, r12
    ;;
    adds r19 = IA64_FRAME_UNAT_SHADOW_OFFSET, r18
    ;;
    mov r16 = ar.unat
    ;;
    st8 [r19] = r16
    ;;
    .irp reg, 6,7,8,9,10,11,12,13,14,15
        ia64_spill_fr r15, f\reg
    .endr
    adds r19 = IA64_FRAME_FPSR_FROM_SP, r12
    ;;
    mov r16 = ar.fpsr
    ;;
    st8 [r19] = r16
    ;;
    // r18 held the frame base but was clobbered by the bank switch, recompute it from sp
    adds r18 = -IA64_FRAME_SIZE, r12

    /// Re enable interrupt collection
    ssm psr.ic
    ;;
    srlz.d
    ;;

    // Dispatch on the frame below r12, reserve [sp, sp+16) scratch
    adds r12 = -IA64_PSABI_SCRATCH_SIZE, r18
    ;;
    // Reload kernel global pointer
    adds r17 = CPU_LOCAL_OFF_KERNEL_GP, r13
    ;;
    ld8 r1 = [r17]
    ;;
    alloc r17 = ar.pfs, 0, 1, 1, 0
    ;;
    mov out0 = r18
    br.call.sptk.many b0 = ia64_handle_interrupt
    ;;
    adds r18 = IA64_PSABI_SCRATCH_SIZE, r12
    ;;

    // Clear PSR.ic and PSR.i for return, rfi requires both clear
    rsm IA64_PSR_IC | IA64_PSR_I
    ;;
    srlz.d
    ;;
    // Restore RSE state with the RSE forced lazy
    mov ar.rsc = r0
    ;;
    mov r17 = r18
    ;;

    adds r19 = IA64_FRAME_UNAT_SHADOW_OFFSET, r18
    ;;
    ld8 r19 = [r19]
    ;;
    mov ar.unat = r19
    ;;

    .irp reg, 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
        ia64_fill_gr r17, r\reg
    .endr
    ld8 r19 = [r17], 8
    ;;
    mov pr = r19, -1
    ;;
    restore_register b0
    restore_register b1
    restore_register b2
    restore_register b3
    restore_register b4
    restore_register b5
    restore_register b6
    restore_register b7
    restore_register ar.pfs
    // ar.unat is restored from the interrupted copy at the end
    adds r17 = 8, r17
    ;;

    // For a kernel interruption the backing store is unchanged, so we don't rewrite BSPSTORE/RNAT
    // hold ar.rsc
    ld8 r24 = [r17], 8
    ;;
    // saved ar.bspstore
    ld8 r19 = [r17], 8
    ;;
    // saved ar.rnat
    ld8 r19 = [r17], 8
    ;;
    mov ar.rsc = r24
    ;;
    adds r19 = IA64_FRAME_CCV_FROM_SP, r12
    ;;
    ld8 r19 = [r19]
    ;;
    mov ar.ccv = r19
    ;;
    adds r19 = IA64_FRAME_LC_FROM_SP, r12
    ;;
    ld8 r19 = [r19]
    ;;
    mov ar.lc = r19
    ;;
    restore_register cr.iip
    restore_register cr.ipsr
    restore_register cr.ifs
    ;;
    adds r15 = IA64_FRAME_FP_FROM_SP, r12
    ;;
    .irp reg, 6,7,8,9,10,11,12,13,14,15
        ia64_fill_fr r15, f\reg
    .endr
    adds r19 = IA64_FRAME_FPSR_FROM_SP, r12
    ;;
    ld8 r16 = [r19]
    ;;
    mov ar.fpsr = r16
    ;;
    adds r15 = IA64_FRAME_GR16_FROM_SP, r12
    ;;
    .irp reg, 16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
        ia64_fill_gr r15, r\reg
    .endr
    adds r15 = IA64_FRAME_R15_FROM_SP, r12
    ;;
    ld8.fill r15 = [r15]
    ;;
    bsw.0
    ;;
    adds r16 = IA64_FRAME_AR_UNAT_FROM_SP, r12
    ;;
    ld8 r16 = [r16]
    ;;
    mov ar.unat = r16
    ;;
    bsw.1
    ;;
    invala
    ;;
    rfi
    ;;
    IA64_END_ROUTINE(ia64_interrupt_entry)
.Linterrupt_entry_end:
IA64_EXPORT_ROUTINE(g_ia64_interrupt_entry, .Linterrupt_entry, .Linterrupt_entry_end)

/// @param in0 (r32) = IVT virtual address, 64 KiB aligned
/// @param in1 (r33) = translation entry for that window
IA64_ROUTINE(ia64_enter_kernel_tables)
    rsm psr.ic
    ;;
    srlz.d
    ;;
    // rid 0x1000, ps = 12 (2^12 bytes)
    movl r16 = IA64_RR_DEFAULT
    // region number n
    mov r17 = r0
    // regions 0-6
    mov r18 = 7
    ;;
.Lrr_loop:
    // r20{63:61} = n
    shl r20 = r17, IA64_RR_REGION_SHIFT
    ;;
    mov rr[r20] = r16
    adds r16 = IA64_RR_RID_STEP, r16
    adds r17 = 1, r17
    ;;
    cmp.lt p6, p7 = r17, r18
(p6) br.cond.sptk.few .Lrr_loop
    ;;
    // Make region writes visible before itr reads and the first translated fetch
    srlz.d
    ;;
    // cr.pta: size 32K, ve = 0 disables hardware VHPT walk
    movl r16 = IA64_PTA_DEFAULT
    ;;
    mov cr.pta = r16
    ;;
    // pin the whole PSR.ic = 0 window as one 64k page
    movl r16 = IA64_ITIR_PS_64K
    ;;
    mov cr.itir = r16
    ;;
    mov cr.ifa = r32
    ;;
    itr.i itr[r0] = r33
    ;;
    srlz.i
    ;;
    mov cr.iva = r32
    ;;
    srlz.i
    ;;
    ssm psr.ic
    ;;
    srlz.d
    ;;
    br.ret.sptk.many b0
    IA64_END_ROUTINE(ia64_enter_kernel_tables)

    .section .note.GNU-stack, "", %progbits
