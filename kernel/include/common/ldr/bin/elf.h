#pragma once
#include <common/ldr/ldr.h>
#include <memory/vmk.h>

typedef struct {
    /// @brief Address of where we start execution
    uintptr_t executable_entry_point;

    /// @brief Address of the entry point in the image
    /// @note This may not match executable_entry_point due to PT_INTERP
    uintptr_t image_entry_point;

    /// @brief Offset of the image in memory from it's lowest_address (for DYN images)
    uintptr_t image_offset;

    /// @brief Number of program headers in the elf binary
    uint16_t program_header_num;

    /// @brief Size of each program header in the elf binary
    uint16_t program_header_entry_size;

    /// @brief Address of program header table
    uintptr_t program_header_table;

    /// @brief Load base of the interperter (ld.so, or other); 0 if no interpreter
    uintptr_t interp_base;

    /// @brief Initial global pointer for the entry point
    uintptr_t entry_gp;
} elf_loader_info_t;

/**
 * @brief Load elf file into memory
 * @param address_space Target user address space
 * @param node Vfs node of elf file
 * @param out_elf_loader_info Information about the loaded elf file
 * @return true if the file was loaded successfully, else false
 */
bool elf_load_file(vma_address_space_t* address_space, vfs_node_t* node, elf_loader_info_t* out_elf_loader_info);

bool elf_is_elf_file(void* buffer, size_t size);

extern ldr_loader_t g_elf_loader;
