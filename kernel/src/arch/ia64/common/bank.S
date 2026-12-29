#include <arch/ia64/internal/asm_macros.h>

/// @brief Switch the kernel to register bank 1 (PSR.bn = 1)
IA64_ROUTINE(ia64_select_bank1)
    bsw.1
    ;;
    br.ret.sptk.many b0
    IA64_END_ROUTINE(ia64_select_bank1)
.section .note.GNU-stack, "", %progbits
