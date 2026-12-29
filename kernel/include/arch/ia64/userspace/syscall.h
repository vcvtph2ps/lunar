#pragma once
#include <arch/ia64/interrupts/interrupt.h>
#include <common/userspace/syscall.h>
#include <stdint.h>

/// @brief Runs the syscall for a frame taken on the break vector
/// @param frame The frame built by ia64_interrupt_from_user
[[noreturn]] void arch_syscall_dispatch_break(arch_interrupt_frame_t* frame);
