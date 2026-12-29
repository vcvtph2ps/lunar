#include <arch/ia64/internal/asm_defs.h>
#include <arch/ia64/internal/asm_macros.h>
#include <arch/ia64/internal/sal_state.h>

/// @brief Call an IA-64 SAL procedure in virtual mode
/// @param in0 SAL function index; in1..in7 arguments
/// @return SAL status in r8
IA64_ROUTINE(arch_sal_call)
    adds r12 = -48, r12
    ;;
    adds r2 = 16, r12
    ;;
    mov r3 = b0
    ;;
    // save caller return address
    st8 [r2] = r3, 8
    ;;
    mov r3 = gp
    ;;
    // save kernel gp
    st8 [r2] = r3, 8
    ;;
    mov r3 = ar.pfs
    ;;
    // save caller ar.pfs
    st8 [r2] = r3
    ;;
    // Load the private sal descriptor
    addl r2 = @gprel(g_ia64_sal_state), gp
    ;;
    adds r3 = ARCH_SAL_STATE_OFF_GP, r2
    ;;
    // r2 = SAL entry point
    ld8 r2 = [r2]
    ;;
    // r3 = SAL gp
    ld8 r3 = [r3]
    ;;
    mov b6 = r2
    ;;
    mov gp = r3
    ;;
    // Call SAL
    br.call.sptk.many b0 = b6
    ;;
    adds r2 = 16, r12
    ;;
    // Restore caller b0, gp and ar.pfs, r3/r14/r15 are scratch
    // r3 = caller return address
    ld8 r3 = [r2], 8
    ;;
    // r14 = kernel gp
    ld8 r14 = [r2], 8
    ;;
    // r15 = caller ar.pfs
    ld8 r15 = [r2]
    ;;
    mov b0 = r3
    mov gp = r14
    mov ar.pfs = r15
    adds r12 = 48, r12
    ;;
    // Return with status in r8
    br.ret.sptk.many b0
    IA64_END_ROUTINE(arch_sal_call)

    .section .note.GNU-stack, "", %progbits
