#include <arch/ia64/internal/asm_macros.h>

/// @brief Executes a dpc on the target stack
/// @param fn (in0) dpc plabel
/// @param data (in1) dpc data
/// @param stack (in2) dpc memory stack top
/// @param rse (in3) dpc RSE backing store base
IA64_ROUTINE(dpc_execute_on_stack)
    alloc loc0 = ar.pfs, 4, 4, 1, 0
    ;;
    mov loc1 = r12
    ;;
    mov loc2 = b0
    ;;
    mov loc3 = gp
    ;;
    // Save caller RSE state
    adds r16 = -24, in2
    ;;
    mov r17 = ar.rsc
    ;;
    mov ar.rsc = r0
    ;;
    flushrs
    ;;
    mov r18 = ar.bspstore
    ;;
    mov r19 = ar.rnat
    ;;
    st8 [r16] = r17, 8
    ;;
    st8 [r16] = r18, 8
    ;;
    st8 [r16] = r19, 8
    ;;
    // Switch to DPC backing store
    mov ar.bspstore = in3
    ;;
    mov ar.rnat = r0
    ;;
    mov ar.rsc = r0
    ;;
    // Switch to DPC stack
    adds r12 = -48, in2
    ;;
    mov out0 = in1
    ;;
    mov r20 = in0
    ;;
    // in0 is a psABI plabel
    ld8 r21 = [r20], 8
    ;;
    ld8 r22 = [r20]
    ;;
    mov b6 = r21
    ;;
    mov gp = r22
    ;;
    br.call.sptk.many b0 = b6
    ;;
    // Restore the caller's memory stack and RSE state
    mov r12 = loc1
    ;;
    mov ar.rsc = r0
    ;;
    adds r16 = -24, in2
    ;;
    ld8 r17 = [r16], 8
    ;;
    ld8 r18 = [r16], 8
    ;;
    ld8 r19 = [r16], 8
    ;;
    mov b0 = loc2
    ;;
    mov gp = loc3
    ;;
    mov ar.pfs = loc0
    ;;
    mov ar.bspstore = r18
    ;;
    mov ar.rnat = r19
    ;;
    mov ar.rsc = r17
    ;;
    br.ret.sptk.many b0
    IA64_END_ROUTINE(dpc_execute_on_stack)

    .section .note.GNU-stack, "", %progbits
