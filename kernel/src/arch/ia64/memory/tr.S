#include <arch/ia64/internal/asm_defs.h>
#include <arch/ia64/internal/asm_macros.h>

    .section .text, "ax"

/// @brief Insert a data translation into a TR.
/// @param in0 (r32) TR slot
/// @param in1 (r33) Translation entry (present/accessed/dirty/RW + aligned PA)
/// @param in2 (r34) Virtual base of the translation
/// @param in3 (r35) ITIR for the translation (page size in the ps field)
IA64_ROUTINE(ia64_tr_insert_raw)
    alloc r29 = ar.pfs, 4, 0, 0, 0
    mov r8 = psr
    ;;
    // save whether PSR.i was set
    tbit.nz p6, p0 = r8, IA64_PSR_I_BIT
    ;;
    // clear PSR.ic and PSR.i
    rsm IA64_PSR_IC | IA64_PSR_I
    ;;
    srlz.d
    ;;
    mov cr.ifa = in2
    mov cr.itir = in3
    ;;
    itr.d dtr[in0] = in1
    ;;
    srlz.d
    ;;
    ssm psr.ic
    ;;
(p6) ssm psr.i
    ;;
    srlz.d
    ;;
    mov ar.pfs = r29
    br.ret.sptk.many b0
    IA64_END_ROUTINE(ia64_tr_insert_raw)

    .section .note.GNU-stack, "", %progbits
