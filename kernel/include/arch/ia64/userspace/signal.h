#pragma once
#include <arch/ia64/internal/asm_defs.h>
#include <arch/ia64/internal/asm_offsets.h>
#include <arch/ia64/interrupts/interrupt.h>
#include <stddef.h>
#include <stdint.h>

/// @brief Sets @p frame's r13 slot to @p thread_pointer
static inline void ia64_userspace_restore_set_r13(arch_interrupt_frame_t* frame, uint64_t thread_pointer) {
    frame->user_r13 = thread_pointer;
}
