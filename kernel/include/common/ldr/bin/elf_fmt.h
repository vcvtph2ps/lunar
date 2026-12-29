#pragma once

#include <stdint.h>

// NOLINTBEGIN

#define ELF_NIDENT 16

typedef struct {
    unsigned char ident[ELF_NIDENT];
    uint16_t type;
    uint16_t machine;
    uint32_t version;
    uint64_t entry;
    uint64_t program_header_offset;
    uint64_t section_header_offset;
    uint32_t flags;
    uint16_t elf_header_size;
    uint16_t program_header_entry_size;
    uint16_t program_header_count;
    uint16_t section_header_entry_size;
    uint16_t section_header_count;
    uint16_t section_header_str_index;
} elf64_elf_header_t;

#define ELF_CLASS_IDX 4
#define ELF_CLASS_64_BIT 2

#define ELF_DATA_IDX 5
#define ELF_DATA_2LSB 1

#define ELF_TYPE_REL 1
#define ELF_TYPE_EXEC 2
#define ELF_TYPE_DYN 3

#define ELF_MACHINE_X86_64 62
#define ELF_MACHINE_RISCV 243
#define ELF_MACHINE_MACHINE_IA_64 50

#if defined(__x86_64__)
#define ELF_MACHINE_EXPECTED ELF_MACHINE_X86_64
#define ELF_MACHINE_EXPECTED_NAME "ELF_MACHINE_X86_64"
#elif defined(__riscv) && __riscv_xlen == 64
#define ELF_MACHINE_EXPECTED ELF_MACHINE_RISCV
#define ELF_MACHINE_EXPECTED_NAME "ELF_MACHINE_RISCV"
#elif defined(__ia64__)
#define ELF_MACHINE_EXPECTED ELF_MACHINE_MACHINE_IA_64
#define ELF_MACHINE_EXPECTED_NAME "ELF_MACHINE_MACHINE_IA_64"
#else
#error "Unknown architecture"
#endif

typedef struct {
    uint32_t type;
    uint32_t flags;
    uint64_t offset;
    uint64_t vaddr;
    uint64_t paddr;
    uint64_t file_size;
    uint64_t mem_size;
    uint64_t align;
} elf64_program_header_t;

#define ELF_PROG_TYPE_LOAD 1
#define ELF_PROG_TYPE_DYNAMIC 2
#define ELF_PROG_TYPE_INTERP 3
#define ELF_PROG_TYPE_NOTE 4
#define ELF_PROG_TYPE_PHDR 6

#define ELF_PROG_FLAGS_EXECUTE (1 << 0)
#define ELF_PROG_FLAGS_WRITE (1 << 1)
#define ELF_PROG_FLAGS_READ (1 << 2)

typedef struct {
    uint64_t tag;
    uint64_t val;
} elf64_dynamic_t;

#define ELF_DYN_NULL 0
#define ELF_DYN_PLTGOT 3
#define ELF_DYN_PLTRELSZ 2
#define ELF_DYN_HASH 4
#define ELF_DYN_STRTAB 5
#define ELF_DYN_SYMTAB 6
#define ELF_DYN_RELA 7
#define ELF_DYN_RELASZ 8
#define ELF_DYN_RELAENT 9
#define ELF_DYN_STRSZ 10
#define ELF_DYN_SYMENT 11
#define ELF_DYN_REL 17
#define ELF_DYN_RELSZ 18
#define ELF_DYN_RELENT 19
#define ELF_DYN_PLTREL 20
#define ELF_DYN_JMPREL 23
#define ELF_DYN_GNU_HASH 0x6ffffef5

typedef struct {
    uint32_t name;
    uint8_t info;
    uint8_t other;
    uint16_t section_index;
    uint64_t value;
    uint64_t size;
} elf64_symbol_t;

typedef struct {
    uint64_t offset;
    uint64_t info;
    int64_t addend;
} elf64_rela_t;

#define ELF_SYMBOL_BIND(info) ((info) >> 4)
#define ELF_SYMBOL_TYPE(info) ((info) & 0xf)

#define ELF_SYMBOL_BIND_LOCAL 0
#define ELF_SYMBOL_BIND_GLOBAL 1
#define ELF_SYMBOL_BIND_WEAK 2

#define ELF_SYMBOL_TYPE_NOTYPE 0
#define ELF_SYMBOL_TYPE_OBJECT 1
#define ELF_SYMBOL_TYPE_FUNC 2

#define ELF_SYMBOL_INDEX_UNDEF 0
#define ELF_SYMBOL_INDEX_ABS 0xfff1

#define ELF_RELA_SYMBOL(info) ((uint32_t) ((info) >> 32))
#define ELF_RELA_TYPE(info) ((uint32_t) ((info) & 0xffffffff))

#define ELF_RELOC_X86_64_NONE 0
#define ELF_RELOC_X86_64_64 1
#define ELF_RELOC_X86_64_PC32 2
#define ELF_RELOC_X86_64_PLT32 4
#define ELF_RELOC_X86_64_GLOB_DAT 6
#define ELF_RELOC_X86_64_JUMP_SLOT 7
#define ELF_RELOC_X86_64_RELATIVE 8

#define ELF_RELOC_RISCV_NONE 0
#define ELF_RELOC_RISCV_64 2
#define ELF_RELOC_RISCV_RELATIVE 3
#define ELF_RELOC_RISCV_JUMP_SLOT 5

#define ELF_RELOC_IA64_NONE 0
#define ELF_RELOC_IA64_REL32LSB 109
#define ELF_RELOC_IA64_REL64LSB 111
#define ELF_RELOC_IA64_IPLTLSB 129


// NOLINTEND
