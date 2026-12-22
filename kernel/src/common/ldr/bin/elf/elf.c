#include <common/assert.h>
#include <common/fs/io.h>
#include <common/fs/vfs.h>
#include <common/ldr/abi/sysv.h>
#include <common/ldr/bin/elf.h>
#include <common/ldr/bin/elf_fmt.h>
#include <common/ldr/ldr.h>
#include <common/log.h>
#include <lib/string.h>
#include <lib/types.h>
#include <memory/heap.h>
#include <memory/vmk.h>
#include <memory/vmu.h>

static bool elf_can_load(const void* buffer, size_t size) {
    if(!buffer || size < 4) {
        LOG_KTRC("elf_can_load: buffer is null or too small, size=%zu\n", size);
        return false;
    }

    const elf64_elf_header_t* elf_header = (const elf64_elf_header_t*) buffer;
    return memory_compare(elf_header->ident, "\x7f" "ELF", 4) == 0;
}


static bool elf_file_supported(const elf64_elf_header_t* elf_header) {
    assert(elf_header);

    if(memory_compare(elf_header->ident, "\x7f" "ELF", 4) != 0) {
        LOG_KTRC("elf: invalid elf magic '%c%c%c%c' != '%cELF'\n", elf_header->ident[0], elf_header->ident[1], elf_header->ident[2], elf_header->ident[3], 0x7F);
        return false;
    }

    if(elf_header->ident[ELF_CLASS_IDX] != ELF_CLASS_64_BIT) {
        LOG_KTRC("elf: invalid elf class '%d' != ELF_CLASS_64_BIT\n", elf_header->ident[ELF_CLASS_IDX]);
        return false;
    }

    if(elf_header->ident[ELF_DATA_IDX] != ELF_DATA_2LSB) {
        LOG_KTRC("elf: invalid elf data format '%d' != ELF_DATA_2LSB\n", elf_header->ident[ELF_DATA_IDX]);
        return false;
    }

    if(elf_header->machine != ELF_MACHINE_EXPECTED) {
        LOG_KTRC("elf: invalid machine '%d' != %s\n", elf_header->machine, ELF_MACHINE_EXPECTED_NAME);
        return false;
    }

    if(elf_header->type != ELF_TYPE_EXEC && elf_header->type != ELF_TYPE_DYN) {
        LOG_KTRC("elf: invalid machine '%d' != ELF_TYPE_EXEC or ELF_TYPE_DYN\n", elf_header->type);
        return false;
    }

    return true;
}

typedef struct {
    uintptr_t image_start_address;
    uintptr_t image_end_address;
    uintptr_t image_offset;
} elf_image_allocation_t;

static bool internal_allocate_for_image(vma_address_space_t* address_space, const elf64_elf_header_t* elf_header, const elf64_program_header_t* phdr_cache, elf_image_allocation_t* out_allocation) {
    elf_image_allocation_t allocation = { 0 };
    allocation.image_start_address = UINTPTR_MAX;
    allocation.image_end_address = 0;

    for(size_t i = 0; i < elf_header->program_header_count; i++) {
        if(phdr_cache[i].type == ELF_PROG_TYPE_LOAD) {
            if(phdr_cache[i].vaddr < allocation.image_start_address) {
                allocation.image_start_address = ALIGN_DOWN(phdr_cache[i].vaddr, PAGE_SIZE_DEFAULT);
            }
            if(phdr_cache[i].vaddr + phdr_cache[i].mem_size > allocation.image_end_address) {
                allocation.image_end_address = ALIGN_UP(phdr_cache[i].vaddr + phdr_cache[i].mem_size, PAGE_SIZE_DEFAULT);
            }
        }
    }

    LOG_KTRC("lowest_address = 0x%lx, highest_address = 0x%lx\n", allocation.image_start_address, allocation.image_end_address);

    size_t image_size = ALIGN_UP((allocation.image_end_address - allocation.image_start_address), PAGE_SIZE_DEFAULT);

    if(elf_header->type == ELF_TYPE_DYN) {
        void* allocated = nullptr;
        vma_result_t map_result = vmu_map_anon(address_space, VMA_NO_HINT, image_size, VMA_PROT_RW, VMA_CACHE_NORMAL, VMA_FLAG_ZERO, &allocated);
        if(map_result != VMA_OK) {
            LOG_KTRC("Failed to allocate memory for elf image\n");
            return false;
        }
        allocation.image_offset = (uintptr_t) allocated;
    } else {
        for(size_t i = 0; i < elf_header->program_header_count; i++) {
            if(phdr_cache[i].type != ELF_PROG_TYPE_LOAD)
                continue;

            uintptr_t seg_start = ALIGN_DOWN(phdr_cache[i].vaddr, PAGE_SIZE_DEFAULT);
            uintptr_t seg_end = ALIGN_UP(phdr_cache[i].vaddr + phdr_cache[i].mem_size, PAGE_SIZE_DEFAULT);

            void* result_vaddr = nullptr;
            vma_result_t r = vmu_map_anon(address_space, (void*) seg_start, seg_end - seg_start, VMA_PROT_RW, VMA_CACHE_NORMAL, VMA_FLAG_ZERO | VMA_FLAG_FIXED, &result_vaddr);
            if(r != VMA_OK) {
                LOG_KTRC("Failed to map segment %zu at 0x%lx, size 0x%lx, result=%d\n", i, seg_start, seg_end - seg_start, (int) r);
                return false;
            }
        }
    }
    LOG_KTRC("image_slide = 0x%lx, image_size = 0x%lx\n", allocation.image_offset, image_size);

    out_allocation->image_start_address = allocation.image_start_address;
    out_allocation->image_end_address = allocation.image_end_address;
    out_allocation->image_offset = allocation.image_offset;
    return true;
}

static bool internal_elf_handle_pt_load(vma_address_space_t* address_space, vfs_node_t* node, size_t phdr_index, elf64_program_header_t* phdr, elf_image_allocation_t* allocation) {
    vma_protection_t flags = VMA_PROT_NO_ACCESS;
    flags.read = (phdr->flags & ELF_PROG_FLAGS_READ) != 0;
    flags.write = (phdr->flags & ELF_PROG_FLAGS_WRITE) != 0;
    flags.execute = (phdr->flags & ELF_PROG_FLAGS_EXECUTE) != 0;

    uintptr_t start_vaddr = ALIGN_DOWN(allocation->image_offset + phdr->vaddr, PAGE_SIZE_DEFAULT);
    uintptr_t end_vaddr = ALIGN_UP(allocation->image_offset + phdr->vaddr + phdr->mem_size, PAGE_SIZE_DEFAULT);
    if(vmu_rewrite_prot(address_space, (void*) start_vaddr, end_vaddr - start_vaddr, flags) != VMA_OK) {
        return false;
    }

    // @todo: we must bounce buffer user io...
    void* phdr_data = heap_alloc(phdr->file_size);
    io_request_t io_req;
    io_req.type = IO_REQUEST_READ;
    io_req.read.buffer = IO_BUFFER_CREATE_KERNEL(phdr_data, phdr->file_size);
    io_req.read.count = phdr->file_size;
    io_req.read.offset = phdr->offset;
    io_req.read.bytes_read = 0;
    io_req.no_block = false;

    vfs_result_t result = vfs_perform_io_node(node, &io_req);
    if(result != VFS_RESULT_OK) {
        LOG_FAIL("elf: failed to read phdr data %zu, (%d)\n", phdr_index, result);
        heap_free(phdr_data, phdr->file_size);
        return false;
    }

    vma_copy_to(address_space, allocation->image_offset + phdr->vaddr, phdr_data, phdr->file_size);
    heap_free(phdr_data, phdr->file_size);
    return true;
}

static bool internal_elf_handle_pt_interp(vma_address_space_t* address_space, vfs_node_t* node, elf64_program_header_t* phdr, elf_loader_info_t* out_loader_info) {
    void* phdr_data = heap_alloc(phdr->file_size);
    io_request_t io_req;
    io_req.type = IO_REQUEST_READ;
    io_req.read.buffer = IO_BUFFER_CREATE_KERNEL(phdr_data, phdr->file_size);
    io_req.read.count = phdr->file_size;
    io_req.read.offset = phdr->offset;
    io_req.read.bytes_read = 0;
    io_req.no_block = false;

    vfs_result_t result = vfs_perform_io_node(node, &io_req);
    if(result != VFS_RESULT_OK) {
        LOG_FAIL("elf: failed to read interp, (%d)\n", result);
        heap_free(phdr_data, phdr->file_size);
        return false;
    }

    LOG_KTRC("interpreter: %s\n", (const char*) phdr_data);

    vfs_node_t* vfs_result_node;
    result = vfs_lookup(&VFS_MAKE_ABS_PATH((const char*) phdr_data), true, &vfs_result_node);
    if(result != VFS_RESULT_OK) {
        LOG_FAIL("elf: failed to look up interp path \"%s\", (%d)\n", (const char*) phdr_data, result);
        heap_free(phdr_data, phdr->file_size);
        return false;
    }

    elf_loader_info_t interp_loader_info;
    if(!elf_load_file(address_space, vfs_result_node, &interp_loader_info)) {
        heap_free((void*) phdr_data, phdr->file_size);
        return false;
    }

    out_loader_info->executable_entry_point = interp_loader_info.executable_entry_point;
    out_loader_info->interp_base = interp_loader_info.image_offset;
    out_loader_info->entry_gp = interp_loader_info.entry_gp;

    heap_free((void*) phdr_data, phdr->file_size);
    return true;
}

static bool internal_elf_load_image(vma_address_space_t* address_space, elf64_elf_header_t* elf_header, vfs_node_t* node, elf_loader_info_t* out_loader_info) {
    elf_image_allocation_t allocation = {};

    elf64_program_header_t* phdr_cache = heap_alloc(sizeof(elf64_program_header_t) * elf_header->program_header_count);
    for(size_t i = 0; i < elf_header->program_header_count; i++) {
        io_request_t io_req;
        io_req.type = IO_REQUEST_READ;
        io_req.read.buffer = IO_BUFFER_CREATE_KERNEL(&phdr_cache[i], sizeof(elf64_program_header_t));
        io_req.read.count = sizeof(elf64_program_header_t);
        io_req.read.offset = elf_header->program_header_offset + i * elf_header->program_header_entry_size;
        io_req.read.bytes_read = 0;
        io_req.no_block = false;

        vfs_result_t result = vfs_perform_io_node(node, &io_req);
        if(result != VFS_RESULT_OK) {
            LOG_FAIL("elf: failed to load phdr %zu, (%d)\n", i, result);
            heap_free(phdr_cache, sizeof(elf64_program_header_t) * elf_header->program_header_count);
            return false;
        }

        LOG_KTRC("phdr[%zu].type = 0x%x\n", i, phdr_cache[i].type);
        LOG_KTRC("phdr[%zu].vaddr = 0x%lx, mem_size = 0x%lx, file_size = 0x%lx\n", i, phdr_cache[i].vaddr, phdr_cache[i].mem_size, phdr_cache[i].file_size);
    }

    // Allocate memory for image
    bool res = internal_allocate_for_image(address_space, elf_header, phdr_cache, &allocation);
    if(!res) {
        LOG_FAIL("elf: failed to allocate for image\n");
        heap_free(phdr_cache, sizeof(elf64_program_header_t) * elf_header->program_header_count);
        return false;
    }

    // Fill out loader info
    out_loader_info->image_offset = allocation.image_offset;
    out_loader_info->executable_entry_point = allocation.image_offset + elf_header->entry;
    out_loader_info->image_entry_point = allocation.image_offset + elf_header->entry;

    out_loader_info->program_header_num = elf_header->program_header_count;
    out_loader_info->program_header_entry_size = elf_header->program_header_entry_size;

    for(size_t i = 0; i < elf_header->program_header_count; i++) {
        if(phdr_cache[i].type == ELF_PROG_TYPE_PHDR) {
            out_loader_info->program_header_table = allocation.image_offset + phdr_cache[i].vaddr;
            break;
        }
    }

    if(out_loader_info->program_header_table == 0) {
        out_loader_info->program_header_table = allocation.image_offset + elf_header->program_header_offset;
    }

    out_loader_info->entry_gp = 0;
    for(size_t i = 0; i < elf_header->program_header_count; i++) {
        if(phdr_cache[i].type != ELF_PROG_TYPE_DYNAMIC || phdr_cache[i].file_size < sizeof(elf64_dynamic_t)) {
            continue;
        }

        elf64_dynamic_t* dynamic = heap_alloc(phdr_cache[i].file_size);
        if(dynamic == nullptr) {
            continue;
        }

        io_request_t io_req;
        io_req.type = IO_REQUEST_READ;
        io_req.read.buffer = IO_BUFFER_CREATE_KERNEL(dynamic, phdr_cache[i].file_size);
        io_req.read.count = phdr_cache[i].file_size;
        io_req.read.offset = phdr_cache[i].offset;
        io_req.read.bytes_read = 0;
        io_req.no_block = false;

        if(vfs_perform_io_node(node, &io_req) == VFS_RESULT_OK) {
            size_t count = phdr_cache[i].file_size / sizeof(elf64_dynamic_t);
            for(size_t j = 0; j < count; j++) {
                if(dynamic[j].tag == ELF_DYN_PLTGOT) {
                    out_loader_info->entry_gp = allocation.image_offset + dynamic[j].val;
                    break;
                }
                if(dynamic[j].tag == ELF_DYN_NULL) {
                    break;
                }
            }
        }

        heap_free(dynamic, phdr_cache[i].file_size);
        if(out_loader_info->entry_gp != 0) {
            break;
        }
    }

    for(size_t i = 0; i < elf_header->program_header_count; i++) {
        if(phdr_cache[i].type != ELF_PROG_TYPE_LOAD && phdr_cache[i].type != ELF_PROG_TYPE_INTERP) {
            continue;
        }

        LOG_KTRC("elf: loading segment %zu: vaddr=0x%lx, size=%zu\n", i, allocation.image_offset + phdr_cache[i].vaddr, phdr_cache[i].file_size);

        bool success;

        if(phdr_cache[i].type == ELF_PROG_TYPE_LOAD) {
            success = internal_elf_handle_pt_load(address_space, node, i, &phdr_cache[i], &allocation);
        } else if(phdr_cache[i].type == ELF_PROG_TYPE_INTERP) {
            success = internal_elf_handle_pt_interp(address_space, node, &phdr_cache[i], out_loader_info);
        } else {
            ASSERT_UNREACHABLE();
        }

        if(!success) {
            // @todo: print path
            LOG_FAIL("elf: failed to load interp\n");
            heap_free(phdr_cache, sizeof(elf64_program_header_t) * elf_header->program_header_count);
            return false;
        }
    }

    heap_free(phdr_cache, sizeof(elf64_program_header_t) * elf_header->program_header_count);
    return true;
}

bool elf_load_file(vma_address_space_t* address_space, vfs_node_t* node, elf_loader_info_t* out_elf_loader_info) {
    vfs_node_attr_t attributes;
    if(vfs_get_attributes_node(node, &attributes) != VFS_RESULT_OK) {
        LOG_FAIL("elf: failed to get attributes of elf file\n");
        return false;
    }

    if(attributes.type != VFS_NODE_TYPE_FILE || attributes.size < sizeof(elf64_elf_header_t)) {
        LOG_FAIL("elf: elf file not file or too small\n");
        return false;
    }

    elf64_elf_header_t* elf_header = heap_alloc(sizeof(elf64_elf_header_t));

    io_request_t io_req;
    io_req.type = IO_REQUEST_READ;
    io_req.read.buffer = IO_BUFFER_CREATE_KERNEL(elf_header, sizeof(elf64_elf_header_t));
    io_req.read.count = sizeof(elf64_elf_header_t);
    io_req.read.offset = 0;
    io_req.read.bytes_read = 0;
    io_req.no_block = false;

    vfs_result_t result = vfs_perform_io_node(node, &io_req);
    if(result != VFS_RESULT_OK || io_req.read.count != io_req.read.bytes_read) {
        // @todo: print path
        LOG_FAIL("elf: failed to load elf file %d\n", result);
        heap_free(elf_header, sizeof(elf64_elf_header_t));
        return false;
    }

    if(!elf_file_supported(elf_header)) {
        LOG_FAIL("elf: unsupported elf file\n");
        heap_free(elf_header, sizeof(elf64_elf_header_t));
        return false;
    }

    if(!internal_elf_load_image(address_space, elf_header, node, out_elf_loader_info)) {
        LOG_FAIL("elf: failed to load elf image\n");
        heap_free(elf_header, sizeof(elf64_elf_header_t));
        return false;
    }

    return true;
}

static bool elf_load_file_ldr(vma_address_space_t* address_space, vfs_node_t* node, ldr_image_info_t* out_image, void* out_format_info) {
    elf_loader_info_t* loader_info = heap_alloc(sizeof(elf_loader_info_t));
    if(loader_info == nullptr) {
        LOG_FAIL("elf: failed to allocate loader info\n");
        return false;
    }

    if(!elf_load_file(address_space, node, loader_info)) {
        heap_free(loader_info, sizeof(elf_loader_info_t));
        return false;
    }

    out_image->entry_point = loader_info->executable_entry_point;
    out_image->entry_gp = loader_info->entry_gp;
    *(elf_loader_info_t**) out_format_info = loader_info;
    return true;
}

ldr_loader_t g_elf_loader = { .can_load = elf_can_load, .load = elf_load_file_ldr, .load_abi = sysv_load_abi };
