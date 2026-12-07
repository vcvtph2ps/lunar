#include <common/fs/io.h>
#include <lib/string.h>

static size_t io_buffer_clamp(const io_buffer_t* buffer, size_t offset, size_t count) {
    if(buffer->size == 0)
        return count;

    if(offset >= buffer->size)
        return 0;

    if(count > buffer->size - offset)
        return buffer->size - offset;

    return count;
}

size_t io_buffer_write(io_buffer_t* buffer, size_t offset, const void* source, size_t count) {
    if(buffer == nullptr || (count != 0 && source == nullptr))
        return 0;

    count = io_buffer_clamp(buffer, offset, count);
    if(count == 0)
        return 0;

    if(buffer->kind == IO_BUFFER_KERNEL) {
        memory_copy((uint8_t*) buffer->kernel + offset, source, count);
        return count;
    }

    return vma_copy_to(buffer->user.address_space, buffer->user.address + offset, source, count);
}

size_t io_buffer_read(const io_buffer_t* buffer, size_t offset, void* destination, size_t count) {
    if(buffer == nullptr || (count != 0 && destination == nullptr))
        return 0;

    count = io_buffer_clamp(buffer, offset, count);
    if(count == 0)
        return 0;

    if(buffer->kind == IO_BUFFER_KERNEL) {
        memory_copy(destination, (const uint8_t*) buffer->kernel + offset, count);
        return count;
    }

    return vma_copy_from(destination, buffer->user.address_space, buffer->user.address + offset, count);
}
