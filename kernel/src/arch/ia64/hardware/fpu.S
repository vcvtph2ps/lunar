#include <arch/ia64/internal/asm_macros.h>

    .section .text, "ax"

/// @brief Save the callee-saved FP registers f2-f5, f16-f31 and ar.fpsr
IA64_ROUTINE(arch_fpu_save)
    alloc r16 = ar.pfs, 1, 0, 0, 0
    mov r17 = in0
    ;;
    .irp reg, 2,3,4,5
        ia64_spill_fr r17, f\reg
    .endr
    .irp reg, 16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
        ia64_spill_fr r17, f\reg
    .endr
    mov r18 = ar.fpsr
    ;;
    st8 [r17] = r18
    ;;
    mov ar.pfs = r16
    ;;
    br.ret.sptk.many b0
IA64_END_ROUTINE(arch_fpu_save)

/// @brief Load the callee-saved FP registers f2-f5, f16-f31 and ar.fpsr
IA64_ROUTINE(arch_fpu_load)
    alloc r16 = ar.pfs, 1, 0, 0, 0
    mov r17 = in0
    ;;
    .irp reg, 2,3,4,5
        ia64_fill_fr r17, f\reg
    .endr
    .irp reg, 16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
        ia64_fill_fr r17, f\reg
    .endr
    ld8 r18 = [r17]
    ;;
    mov ar.fpsr = r18
    ;;
    mov ar.pfs = r16
    ;;
    br.ret.sptk.many b0
IA64_END_ROUTINE(arch_fpu_load)
