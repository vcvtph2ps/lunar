#pragma once

#include <common/sched/thread.h>
#include <lib/types.h>

#define ARCH_THREAD_KERNEL_STACK_SIZE (16 * PAGE_SIZE_DEFAULT)

typedef struct {
    virt_addr_t stack_pointer;
    virt_addr_t syscall_storage;
    virt_addr_t kernel_stack_top;

    void* fpu_area;

    thread_t common;
} riscv64_thread_t; // NOLINT
