#include <common/arch.h>
#include <common/log.h>
#include <lib/helpers.h>
#include <stdint.h>

uint64_t __stack_chk_guard = 0xdeadbeefcafebabe; // NOLINT

DIAG_PUSH
DIAG_IGNORE("-Wmissing-prototypes")

[[gnu::used, noreturn]] void __stack_chk_fail(void) { // NOLINT
    arch_panic("stack smashing detected\n");
}

DIAG_POP
