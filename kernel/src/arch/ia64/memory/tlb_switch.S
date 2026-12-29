#include <arch/ia64/internal/asm_defs.h>
#include <arch/ia64/internal/asm_macros.h>
#include <arch/ia64/internal/asm_offsets.h>

// we need to keep the handler in 1 page so we can pin it into a translation register
// @param in0 = new top-level table physical address
// @param in1 = ARCH_PAL_PTCE_INFO base
// @param in2 = outer loop count
// @param in3 = inner loop count
// @param in4 = outer loop stride
// @param in5 = inner loop stride
IA64_ROUTINE(ia64_switch_page_tables, 4096)
.Lswitch_code:
    alloc loc0 = ar.pfs, 6, 5, 0, 0
    ;;
    // r4-r7 are preserved by the psABI
    mov loc1 = r4
    mov loc2 = r5
    mov loc3 = r6
    mov loc4 = r7
    ;;
    mov r2 = in1
    mov r3 = in2
    mov r4 = in3
    ;;
    mov r5 = in4
    mov r6 = in5
    mov r11 = psr
    ;;
    // get whether external interrupts were enabled
    tbit.nz p6, p7 = r11, IA64_PSR_I_BIT
    ;;
    rsm psr.i
    ;;
    // r13 is this cpus's local struct
    adds r8 = CPU_LOCAL_OFF_CURRENT_PAGE_TABLE_ROOT, r13
    ;;
    st8 [r8] = in0
    ;;
    // make the new root visible to the refill handler before purge
    mf
    ;;

.Louter:
    cmp.eq p8, p9 = r3, r0
(p8) br.cond.sptk.few .Lpurged
    mov r7 = r4
    ;;
.Linner:
    cmp.eq p10, p11 = r7, r0
(p10) br.cond.sptk.few .Lnext_outer
    ptc.e r2
    ;;
    add r2 = r2, r6
    adds r7 = -1, r7
    br.cond.sptk.few .Linner

.Lnext_outer:
    add r2 = r2, r5
    adds r3 = -1, r3
    br.cond.sptk.few .Louter

.Lpurged:
    srlz.d
    ;;
    srlz.i
    ;;
(p6) ssm psr.i
    // Restore the caller's preserved registers before leaving the frame.
    mov r4 = loc1
    mov r5 = loc2
    mov r6 = loc3
    mov r7 = loc4
    ;;
    mov ar.pfs = loc0
    ;;
    srlz.d
    br.ret.sptk.many b0
    IA64_END_ROUTINE(ia64_switch_page_tables)

    // page round the pinned region
    .balign 4096
.Lswitch_end:

IA64_EXPORT_ROUTINE(g_ia64_switch_page_tables, .Lswitch_code, .Lswitch_end)

.section .note.GNU-stack, "", %progbits
