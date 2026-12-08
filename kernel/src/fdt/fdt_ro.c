#if defined(__riscv) && __riscv_xlen == 64
#include <common/libfdt.h>
DIAG_PUSH
DIAG_IGNORE_CLANG_ONLY("-Wdocumentation")
#include "libfdt/fdt_ro.c"
DIAG_POP
#endif
