#pragma once

#if defined(__x86_64__)
#include <arch/x86_64/interrupts/interrupt.h>
#elif defined(__riscv) && __riscv_xlen == 64
#include <arch/riscv64/interrupts/interrupt.h>
#elif defined(__ia64__)
#include <arch/ia64/interrupts/interrupt.h>
#else
#error "Unknown architecture"
#endif

#include <stdint.h>

typedef void (*interrupt_handler_fn_t)(arch_interrupt_frame_t* frame, void* ctx);

typedef struct dpc dpc_t; // NOLINT
typedef struct thread thread_t; // NOLINT
typedef struct wait_obj wait_obj_t; // NOLINT

/**
 * @brief Initialize the interrupt system for the current core
 */
void interrupt_init(uint32_t core_id);

/**
 * @brief Set the stack pointer to use when handling interrupts in user mode
 * @param stack_pointer The stack pointer to use. This should point to the top of a valid stack in kernel space
 */
void interrupt_set_usermode_stack(uint64_t stack_pointer);

/// @note: You must pick *only one* of the three options for handling interrupts
/// hardirq, softirq, or thread wake

/**
 * @brief Register an interrupt handler for the given interrupt vector
 * @param handler The function to call when the specified interrupt is triggered
 * @param ctx A context pointer that will be passed to the handler when it is called
 * @note Handler will run in a hardirq context
 */
void interrupt_set_hardirq_handler(uint8_t vector, interrupt_handler_fn_t handler, void* ctx);

/**
 * @brief Register an interrupt handler for the given interrupt vector
 * @param dpc The deferred work item to enqueue on interrupt
 * @note Handler will run in a softirq context
 */
void interrupt_set_softirq_handler(uint8_t vector, dpc_t* dpc);

/**
 * @brief Register an interrupt handler for the given interrupt vector
 */
void interrupt_set_waitobj_handler(uint8_t vector, wait_obj_t* wait_obj);
