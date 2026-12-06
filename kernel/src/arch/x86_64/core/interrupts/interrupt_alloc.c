#include <arch/x86_64/interrupts/interrupt_alloc.h>
#include <common/sync/spinlock.h>
#include <stdint.h>

static uint8_t g_vector_map[256] = { 0 };
static spinlock_t g_vector_lock = SPINLOCK_INIT;

#define VECTOR_START 0x40
#define VECTOR_END 0xEF

bool arch_interrupt_alloc_claim(uint8_t vector) {
    ipl_t ipl = spinlock_acquire(&g_vector_lock);
    if(g_vector_map[vector]) {
        spinlock_release(&g_vector_lock, ipl);
        return false;
    }
    g_vector_map[vector] = 1;
    spinlock_release(&g_vector_lock, ipl);
    return true;
}

uint8_t arch_interrupt_alloc_allocate() {
    ipl_t ipl = spinlock_acquire(&g_vector_lock);

    for(int v = VECTOR_START; v <= VECTOR_END; ++v) {
        uint8_t vector = v;
        if(!g_vector_map[vector]) {
            g_vector_map[vector] = 1;
            spinlock_release(&g_vector_lock, ipl);
            return vector;
        }
    }
    spinlock_release(&g_vector_lock, ipl);
    return 0;
}

void arch_interrupt_alloc_free(uint8_t vector) {
    ipl_t ipl = spinlock_acquire(&g_vector_lock);
    g_vector_map[vector] = 0;
    spinlock_release(&g_vector_lock, ipl);
}
