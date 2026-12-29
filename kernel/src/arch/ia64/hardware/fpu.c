#include <arch/ia64/hardware/fpu.h>
#include <arch/ia64/internal/asm_defs.h>
#include <arch/ia64/machine.h>
#include <common/assert.h>
#include <memory/heap.h>
#include <stddef.h>

static_assert(sizeof(arch_fpu_state_t) == 336, "ia64 FPU area size mismatch");
static_assert(offsetof(arch_fpu_state_t, fpsr) == ARCH_FPU_PRESERVED_REGS * 16, "ia64 FPU fpsr offset mismatch");

void arch_fpu_init(uint32_t core_id) {
    (void) core_id;
    IA64_WRITE_REG("ar.fpsr", IA64_FPSR_INITIAL);
}

void* arch_fpu_alloc_area() {
    arch_fpu_state_t* state = heap_zalloc(arch_fpu_area_size());
    assert(state != nullptr);
    assert(((uintptr_t) state) % 16 == 0);
    state->fpsr = IA64_FPSR_INITIAL;
    return state;
}

void arch_fpu_free_area(void* area) {
    heap_free(area, arch_fpu_area_size());
}

size_t arch_fpu_area_size() {
    return sizeof(arch_fpu_state_t);
}
