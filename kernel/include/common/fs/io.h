#pragma once
#include <memory/vmk.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    IO_REQUEST_READ,
    IO_REQUEST_WRITE,
    IO_REQUEST_IOCTL
} io_request_type_t;

typedef enum {
    IO_BUFFER_KERNEL,
    IO_BUFFER_USER
} io_buffer_kind_t;

/// @brief A byte buffer belonging to either the kernel or a userspace process
typedef struct {
    io_buffer_kind_t kind;

    union {
        /// @brief The directly addressable kernel pointer (IO_BUFFER_KERNEL)
        void* kernel;
        struct {
            /// @brief The address space the buffer lives in (IO_BUFFER_USER)
            vma_address_space_t* address_space;
            /// @brief The virtual address of the buffer in that address space (IO_BUFFER_USER)
            uintptr_t address;
        } user;
    };

    /**
     * @brief The size of the buffer in bytes
     * @note Used by the copy helpers to reject accesses past the end of the buffer. A size of 0 disables the check
     */
    size_t size;
} io_buffer_t;

/// @brief Builds an io_buffer_t describing a kernel buffer of SIZE bytes
#define IO_BUFFER_CREATE_KERNEL(BUFFER, SIZE)                        \
    (io_buffer_t) {                                                  \
        .kind = IO_BUFFER_KERNEL, .kernel = (BUFFER), .size = (SIZE) \
    }

/// @brief Builds an io_buffer_t describing a userspace buffer at BUFFER in ADDRESS_SPACE
#define IO_BUFFER_CREATE_USER(ADDRESS_SPACE, BUFFER, SIZE)                                                                    \
    (io_buffer_t) {                                                                                                           \
        .kind = IO_BUFFER_USER, .user = { .address_space = (ADDRESS_SPACE), .address = (uintptr_t) (BUFFER) }, .size = (SIZE) \
    }

/// @return true if the buffer refers to memory in a userspace address space
static inline bool io_buffer_is_user(const io_buffer_t* buffer) {
    return buffer != nullptr && buffer->kind == IO_BUFFER_USER;
}

/// @return true if the buffer refers to directly addressable kernel memory
static inline bool io_buffer_is_kernel(const io_buffer_t* buffer) {
    return buffer != nullptr && buffer->kind == IO_BUFFER_KERNEL;
}

/**
 * @brief Copies up to `count` bytes of kernel memory into a buffer
 * @param buffer The destination buffer, which may live in userspace
 * @param offset The byte offset within the buffer to start writing at
 * @param source The kernel memory to copy from
 * @param count The maximum number of bytes to copy
 * @return The number of bytes actually copied
 * @note A short return means the transfer is truncated
 */
size_t io_buffer_write(io_buffer_t* buffer, size_t offset, const void* source, size_t count);

/**
 * @brief Copies up to `count` bytes out of a buffer into kernel memory
 * @param buffer The source buffer, which may live in userspace
 * @param offset The byte offset within the buffer to start reading at
 * @param destination The kernel memory to copy into
 * @param count The maximum number of bytes to copy
 * @return The number of bytes actually copied
 * @note A short return means the transfer is truncated
 */
size_t io_buffer_read(const io_buffer_t* buffer, size_t offset, void* destination, size_t count);

typedef struct {
    bool readable : 1;
    bool writable : 1;
    /// @brief The read side is at end of file / has hung up
    bool eof      : 1;

    /// @brief Bytes that can be read without blocking, or 1 for sources without a byte count
    size_t read_available;
    /// @brief Bytes that can be written without blocking, or 1 for sinks without a byte count
    size_t write_available;
} io_poll_state_t;

typedef struct {
    io_request_type_t type;

    union {
        struct {
            io_buffer_t buffer;
            size_t count;
            size_t offset;
            size_t bytes_read;
        } read;
        struct {
            // @todo: this should be const
            io_buffer_t buffer;
            size_t count;
            size_t offset;
            size_t bytes_written;
        } write;
        struct {
            io_buffer_t buffer;
            uint64_t request;
        } ioctl;
    };

    bool no_block; // driver must return some form of `WOULD_BLOCK` error instead of blocking
} io_request_t;
