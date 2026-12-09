#if defined(__riscv) && __riscv_xlen == 64
#include <lib/helpers.h>
#include <uacpi/uacpi.h>
DIAG_PUSH
DIAG_IGNORE_CLANG_ONLY("-Wdocumentation")
#include <common/libfdt.h>

#include "libfdt/fdt.c"
DIAG_POP
#endif
