#pragma once

#include <memory/vmk.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    vma_address_space_t* address_space;
    uintptr_t user_ptr;
    size_t size;
} userptr_t;

/// @note: All of these functions use the current process for the address space
userptr_t* userptr_create(uintptr_t user_pointer, size_t size);

/// @note: String must be null terimated and be smaller than max_size
/// @note: Max_size includes '\0'
userptr_t* userptr_create_string(uintptr_t user_pointer, size_t max_size);

/// @note: Array must end in a 0 value
/// @note: Element_size must be 1, 2, 4 or 8
/// @note: Resulting size is in bytes and excludes the terminating element
userptr_t* userptr_create_array(uintptr_t user_pointer, size_t element_size);

bool userptr_write_full(userptr_t* userptr, const void* buffer);
bool userptr_read_full(userptr_t* userptr, void* buffer);

bool userptr_write(userptr_t* userptr, const void* buffer, size_t offset, size_t size);
bool userptr_read(userptr_t* userptr, void* buffer, size_t offset, size_t size);
