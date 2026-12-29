#pragma once

#include <common/sched/thread.h>
#include <lib/types.h>

#define ARCH_THREAD_KERNEL_STACK_SIZE (16 * PAGE_SIZE_DEFAULT)
#define ARCH_THREAD_RSE_SIZE (16 * PAGE_SIZE_DEFAULT)

typedef struct {
    virt_addr_t stack_pointer;
    virt_addr_t syscall_storage;
    virt_addr_t kernel_stack_top;

    thread_t common;

    virt_addr_t kernel_stack_base;
    virt_addr_t rse_base;

    virt_addr_t rse_user_base;
    uintptr_t rse_user_phys;
    void* fpu_area;
} ia64_thread_t; // NOLINT
