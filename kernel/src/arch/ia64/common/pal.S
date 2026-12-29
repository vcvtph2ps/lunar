#include <arch/ia64/internal/asm_macros.h>

/// @brief PAL static call
/// @param in0 = index
/// @param in1..in3 = args
/// @return status in r8 and v0..v2 in r9..r11
/// @note must be called in force enforced lazy RSE mode
IA64_ROUTINE(arch_pal_call_static)
    alloc loc1 = ar.pfs, 4, 5, 0, 0
    addl loc2 = @gprel(g_arch_pal_entry), gp
1:
    mov r28 = in0
    mov r29 = in1
    mov r8 = ip
    ;;
    // loc2 = PAL entry point
    ld8 loc2 = [loc2]
    // r8 = return address
    adds r8 = 1f - 1b, r8
    mov loc4 = ar.rsc
    ;;
    // enforced lazy RSE, little endian
    mov ar.rsc = 0
    mov loc3 = psr
    mov loc0 = rp
    ;;
    mov r30 = in2
    mov r31 = in3
    mov b7 = loc2
    ;;
    rsm psr.i
    ;;
    mov rp = r8
    // enter PAL
    br.cond.sptk.many b7
1:
    mov psr.l = loc3
    mov ar.rsc = loc4
    mov ar.pfs = loc1
    mov rp = loc0
    ;;
    srlz.d
    br.ret.sptk.many b0
    IA64_END_ROUTINE(arch_pal_call_static)

    .section .note.GNU-stack, "", %progbits
