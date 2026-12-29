#include <arch/ia64/internal/asm_defs.h>
#include <arch/ia64/internal/asm_macros.h>
#include <arch/ia64/internal/asm_offsets.h>

// r12 = sp, r13 = tp, r14 = trampoline base, r15 = core index (kept across rfi), r16 = LID key, r17-r27 scratch, r19 = boot slot (physical)
IA64_ROUTINE(ia64_ap_rendezvous)
    // r14 = physical base of this trampoline
    mov r14 = ip
    ;;
    rsm psr.i
    ;;
    srlz.d
    ;;
    // r19 = boot slot embedded after this code in the same page
    movl r19 = .Lap_boot - ia64_ap_rendezvous
    ;;
    // r19 = boot slot (physical)
    add r19 = r19, r14
    ;;
    // r16 = (eid << 8) | id;
    mov r16 = cr.lid
    ;;
    movl r17 = IA64_LID_ID_FIELD_MASK
    ;;
    and r18 = r16, r17
    ;;
    // r18 = id
    shr.u r18 = r18, IA64_LID_ID_SHIFT
    ;;
    movl r17 = IA64_LID_EID_FIELD_MASK
    ;;
    and r16 = r16, r17
    ;;
    // r16 = eid << 8
    shr.u r16 = r16, IA64_LID_EID_SHIFT - IA64_LID_KEY_EID_SHIFT
    ;;
    // r16 = (eid << 8) | id
    or r16 = r16, r18
    ;;
    // The BSP fills this slot for one AP before waking it; a mismatched LID means the wake is not ours.
    adds r17 = IA64_AP_BOOT_OFF_LID_KEY, r19
    ;;
    ld8 r17 = [r17]               // slot.lid_key
    ;;
    cmp.eq p6, p7 = r17, r16
    (p7) br.cond.sptk.few .Lscan_fail
    // Install initial memory stack and register stack state before rfi since the firmware backing store is unmapped once translation is on
    adds r24 = IA64_AP_BOOT_OFF_STACK_TOP, r19
    ;;
    adds r25 = IA64_AP_BOOT_OFF_STACK_RBS, r19
    ;;
    adds r26 = IA64_AP_BOOT_OFF_CPU_LOCAL_VIRT, r19
    ;;
    adds r27 = IA64_AP_BOOT_OFF_CPU_LOCAL_PHYS, r19
    ;;
    // stack_top
    ld8 r12 = [r24]
    ;;
    // stack_rbs
    ld8 r22 = [r25]
    ;;
    // cpu_local_virt
    ld8 r13 = [r26]
    ;;
    // cpu_local_phys
    ld8 r17 = [r27]
    ;;
    adds r21 = IA64_AP_BOOT_OFF_CORE_ID, r19
    ;;
    // core_id (kept across the rfi)
    ld8 r15 = [r21]
    ;;
    // sp, psABI 16 byte scratch area below the top
    adds r12 = -IA64_PSABI_SCRATCH_SIZE, r12
    ;;
    // enforced lazy, also required for BSPSTORE writes
    mov ar.rsc = r0
    ;;
    // initial ar.fpsr
    movl r21 = IA64_FPSR_INITIAL
    ;;
    mov ar.fpsr = r21
    ;;
    // RSE backing store grows up from the stack base
    mov ar.bspstore = r22
    ;;
    // RNAT is undefined after a BSPSTORE write
    mov ar.rnat = r0
    ;;
    mov ar.unat = r0
    ;;
    // the backing store switch invalidates the ALAT
    invala
    ;;
    // thread pointer
    mov ar.k6 = r13
    ;;
    // cpu local physical (refill handler dependency)
    mov ar.k7 = r17
    ;;
    // The refill handler walks cpu_local->current_page_table_root via ar.k7
    adds r18 = CPU_LOCAL_OFF_CURRENT_PAGE_TABLE_ROOT, r17
    ;;
    adds r24 = IA64_AP_BOOT_OFF_ROOT_PA, r19
    ;;
    // root_pa
    ld8 r21 = [r24]
    ;;
    st8 [r18] = r21
    ;;
    srlz.d
    ;;
    // Program region registers, disable the hardware VHPT walker and pin the IVT window for fetches
    adds r26 = IA64_AP_BOOT_OFF_IVT_VA, r19
    ;;
    adds r27 = IA64_AP_BOOT_OFF_IVT_TC, r19
    ;;
    // ivt_va
    ld8 r24 = [r26]
    ;;
    // ivt_tc
    ld8 r25 = [r27]
    ;;
    // The slot is fully consumed, release it to the BSP
    adds r17 = IA64_AP_BOOT_OFF_ACK, r19
    ;;
    mov r18 = 1
    ;;
    st8.rel [r17] = r18
    ;;
    rsm psr.ic
    ;;
    srlz.d
    ;;
    // RR[n] = rid (0x1000 + n), 4 KiB preferred page size
    // rid 0x1000, ps = 12 (2^12 bytes)
    movl r16 = IA64_RR_DEFAULT
    // region number n
    mov r17 = r0
    // eight regions
    mov r18 = 8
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
    // size 32K, ve = 0 disables hardware VHPT walk
    movl r16 = IA64_PTA_DEFAULT
    ;;
    mov cr.pta = r16
    ;;
    // pin the whole PSR.ic = 0 window as one 64k page
    movl r16 = IA64_ITIR_PS_64K
    ;;
    mov cr.itir = r16
    ;;
    mov cr.ifa = r24
    ;;
    itr.i itr[r0] = r25
    ;;
    srlz.i
    ;;
    mov cr.iva = r24
    ;;
    srlz.i
    ;;
    ssm psr.ic
    ;;
    srlz.d
    ;;
    // rfi is undefined unless PSR.ic and PSR.i are clear
    rsm psr.ic
    ;;
    srlz.d
    ;;
    // PSR.it can only be set via ipsr on rfi
    mov r26 = psr
    ;;
    movl r27 = IA64_PSR_BN | IA64_PSR_IT | IA64_PSR_DT | IA64_PSR_RT | IA64_PSR_IC
    ;;
    or r26 = r26, r27
    ;;
    mov cr.ipsr = r26
    ;;
    movl r26 = ia64_ap_rendezvous_cont
    ;;
    mov cr.iip = r26
    ;;
    mov cr.ifs = r0
    ;;
    rfi
    ;;
    .balign 16

// @brief Resume in virtual mode
// @param r15 = core
// @return out0 = index
ia64_ap_rendezvous_cont:
    movl r27 = init_kernel_entry_ap
    ;;
    alloc r32 = ar.pfs, 0, 0, 1, 0
    ;;
    // out0 = core_id
    mov r32 = r15
    ;;
    mov b6 = r27
    ;;
    br.call.sptk.many b0 = b6
    ;;
.Lscan_fail:
    // Slot was not for this AP (or no AP was expected)
.Lap_hang:
    br.sptk.many .Lap_hang
    IA64_END_ROUTINE(ia64_ap_rendezvous)

.balign 16
.Lap_data:
.Lap_boot:
.zero IA64_AP_BOOT_SIZE
.Lap_rendezvous_end:

IA64_EXPORT_ROUTINE(g_ia64_ap_rendezvous, ia64_ap_rendezvous, .Lap_data)
IA64_EXPORT_ROUTINE(g_ia64_ap_rendezvous_blob, ia64_ap_rendezvous, .Lap_rendezvous_end)
.section .note.GNU-stack, "", %progbits
