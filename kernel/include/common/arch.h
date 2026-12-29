#pragma once
#include <common/interrupts/interrupt.h>
#include <common/memory.h>
#include <stdint.h>

typedef enum {
    ARCH_MEMORY_FENCE_LOAD,
    ARCH_MEMORY_FENCE_STORE,
    ARCH_MEMORY_FENCE_MEMORY,
    ARCH_MEMORY_FENCE_FULL
} arch_memory_fence_type_t;

/**
 * @brief Hint to the processor that we are in a tight loop and it should relax
 */
[[gnu::always_inline]] static inline void arch_spin_hint() {
#if defined(__x86_64__)
    __asm__ volatile("pause" ::: "memory");
#elif defined(__riscv)
    __asm__ volatile("pause" ::: "memory");
#elif defined(__ia64__)
    __asm__ volatile("hint @pause" ::: "memory");
#else
#error "Unknown architecture"
#endif
}

/**
 * @brief Memory fence to ensure that all memory operations before this point are completed
 */
void arch_memory_fence(arch_memory_fence_type_t type);

/**
 * @brief Waits for the next interrupt
 */
void arch_wait_for_interrupt();

/**
 * @brief Hard shuts down the current core, never returning
 * @note This masks all maskable interrupts, so a normal IPI cannot wake the core
 */
[[noreturn]] void arch_shutdown_cpu();

/**
 * @brief Gets the ID of the current core
 */
uint64_t arch_get_core_id();

/**
 * @brief Panics the system with a formatted message
 * @param format The printf-style format string
 * @param ... The arguments for the format string
 * @note This function does not return and will halt the system after printing the message
 */
[[noreturn, gnu::format(printf, 1, 2)]] void arch_panic(const char* format, ...);

/**
 * @brief Panics the system with an interrupt frame
 * @note This function does not return and will halt the system after dumping the context
 */
void arch_panic_int(arch_interrupt_frame_t* frame);

/**
 * @brief Initializes the bootstrap processor and starts the kernel
 * @note This function does not return and will transfer control to the kernel main function
 */
[[noreturn]] void arch_init_bsp();


/**
 * @brief Initializes an application processor and starts it
 * @note This function does not return and will transfer control to the kernel main function
 */
[[noreturn]] void arch_init_ap(uint32_t core_id);

/**
 * @brief Bring up every ap discovered by the prekernel
 */
void arch_start_aps();

/**
 * @brief Initializes architecture specific logging, such as serial output
 */
void arch_log_init();

/**
 * @brief Sends a control inter-processor interrupt (IPI) to a specific core
 */
void arch_send_ipi(uint32_t core_id);

/**
 * @brief Sends the dedicated panic IPI to a specific core
 */
void arch_send_panic_ipi(uint32_t core_id);
