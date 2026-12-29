#include <common/assert.h>
#include <common/driver/loader.h>
#include <common/driver/metadata.h>
#include <common/fs/io.h>
#include <common/fs/vfs.h>
#include <common/ldr/bin/elf_fmt.h>
#include <common/log.h>
#include <common/lunar_build_info.h>
#include <lib/string.h>
#include <lib/types.h>
#include <memory/heap.h>
#include <memory/vmk.h>

#define DRIVER_IMAGE_HINT ((void*) (uintptr_t) 0xFFFFFFFFC0000000)
#define DRIVER_ENTRY_SYMBOL "driver_main"

typedef struct {
    const char* name;
    void* address;
} driver_export_t;

extern const driver_export_t __ksymtab_start[]; // NOLINT
extern const driver_export_t __ksymtab_end[]; // NOLINT

#define DRIVER_EXPORT_SYMBOL(symbol) static const driver_export_t g_driver_export_##symbol __attribute__((used, aligned(8), section(".ksymtab"))) = { #symbol, (void*) &symbol }

static void print(const char* message) {
    LOG_INFO("%s", message);
}
DRIVER_EXPORT_SYMBOL(print);

typedef struct {
    uint8_t* file;
    size_t file_size;
    const elf64_elf_header_t* header;
    const elf64_program_header_t* program_headers;
    size_t program_header_count;

    uint8_t* image;
    uint64_t image_size;
    uint64_t image_start;
    uint64_t load_bias;

    uint64_t entry_plabel[2];
    void (*entry)(void);
} driver_t;

typedef struct {
    uint64_t symtab;
    uint64_t strtab;
    uint64_t strtab_size;
    uint64_t syment;
    uint64_t hash;
    bool has_hash;

    uint64_t rela;
    uint64_t rela_size;
    uint64_t rela_entry;

    uint64_t jmprel;
    uint64_t jmprel_size;
    uint64_t pltrel_type;
    uint64_t pltrel_entry;
    uint64_t pltgot;
} driver_dynamic_t;

static bool driver_range_in_file(const driver_t* elf, uint64_t offset, uint64_t size) {
    return offset <= elf->file_size && size <= elf->file_size - offset;
}

static bool driver_image_range(const driver_t* elf, uint64_t vaddr, uint64_t size) {
    if(vaddr < elf->image_start)
        return false;

    uint64_t offset = vaddr - elf->image_start;
    if(offset > elf->image_size)
        return false;

    return size <= elf->image_size - offset;
}

static bool driver_metadata_find(const driver_t* elf, driver_metadata_t* out_metadata) {
    bool found = false;

    for(size_t i = 0; i < elf->program_header_count; i++) {
        const elf64_program_header_t* program_header = &elf->program_headers[i];
        if(program_header->type != ELF_PROG_TYPE_NOTE)
            continue;
        if(!driver_range_in_file(elf, program_header->offset, program_header->file_size))
            return false;

        const uint8_t* notes = elf->file + program_header->offset;
        uint64_t notes_size = program_header->file_size;
        uint64_t offset = 0;

        while(offset <= notes_size && notes_size - offset >= sizeof(driver_metadata_note_header_t)) {
            const driver_metadata_note_header_t* header = (const driver_metadata_note_header_t*) (notes + offset);

            uint64_t name_offset = offset + sizeof(*header);
            uint64_t name_size = ALIGN_UP((uint64_t) header->name_size, 4);
            if(name_size < header->name_size || name_size > notes_size - name_offset)
                return false;

            uint64_t descriptor_offset = name_offset + name_size;
            uint64_t descriptor_size = ALIGN_UP((uint64_t) header->descriptor_size, 4);
            if(descriptor_size < header->descriptor_size || descriptor_size > notes_size - descriptor_offset)
                return false;

            if(header->name_size == sizeof(DRIVER_METADATA_NOTE_NAME) && header->type == DRIVER_METADATA_MAGIC && memory_compare(notes + name_offset, DRIVER_METADATA_NOTE_NAME, sizeof(DRIVER_METADATA_NOTE_NAME)) == 0) {
                if(found || header->descriptor_size != sizeof(driver_metadata_t))
                    return false;

                memory_copy(out_metadata, notes + descriptor_offset, sizeof(*out_metadata));
                found = true;
            }

            offset = descriptor_offset + descriptor_size;
        }
    }

    return found;
}

static bool driver_string_terminated(const char* string, size_t size) {
    return memory_find_byte(string, '\0', size) != nullptr;
}

static bool driver_validate_metadata(const driver_t* elf) {
    driver_metadata_t metadata;
    if(!driver_metadata_find(elf, &metadata)) {
        LOG_FAIL("driver: missing metadata\n");
        return false;
    }

    if(metadata.magic != DRIVER_METADATA_MAGIC) {
        LOG_FAIL("driver: metadata has invalid magic 0x%x\n", metadata.magic);
        return false;
    }

    if(metadata.metadata_version != DRIVER_METADATA_VERSION) {
        LOG_FAIL("driver: metadata version %u is not supported (expected %u)\n", metadata.metadata_version, DRIVER_METADATA_VERSION);
        return false;
    }

    if(!driver_string_terminated(metadata.name, sizeof(metadata.name)) || !driver_string_terminated(metadata.version, sizeof(metadata.version)) || !driver_string_terminated(metadata.authors, sizeof(metadata.authors)) ||
       !driver_string_terminated(metadata.license, sizeof(metadata.license)) || !driver_string_terminated(metadata.kernel_version, sizeof(metadata.kernel_version)))
    {
        LOG_FAIL("driver: metadata contains a non terminated string\n");
        return false;
    }

    if(string_compare(metadata.kernel_version, LUNAR_BUILD_INFO_VERSION) != 0) {
        LOG_FAIL("driver: '%s' was built for kernel '%s', running '%s'\n", metadata.name, metadata.kernel_version, LUNAR_BUILD_INFO_VERSION);
        return false;
    }

    LOG_INFO("driver: '%s' version '%s' by '%s' (%s)\n", metadata.name, metadata.version, metadata.authors, metadata.license);
    return true;
}

static bool driver_file_supported(const elf64_elf_header_t* header) {
    assert(header);

    if(memory_compare(header->ident, "\x7f" "ELF", 4) != 0) {
        LOG_FAIL("driver: invalid elf magic '%c%c%c%c' != '%cELF'\n", header->ident[0], header->ident[1], header->ident[2], header->ident[3], 0x7F);
        return false;
    }

    if(header->ident[ELF_CLASS_IDX] != ELF_CLASS_64_BIT) {
        LOG_FAIL("driver: invalid elf class '%d' != ELF_CLASS_64_BIT\n", header->ident[ELF_CLASS_IDX]);
        return false;
    }

    if(header->ident[ELF_DATA_IDX] != ELF_DATA_2LSB) {
        LOG_FAIL("driver: invalid elf data format '%d' != ELF_DATA_2LSB\n", header->ident[ELF_DATA_IDX]);
        return false;
    }

    if(header->machine != ELF_MACHINE_EXPECTED) {
        LOG_FAIL("driver: invalid machine '%d' != %s\n", header->machine, ELF_MACHINE_EXPECTED_NAME);
        return false;
    }

    if(header->type != ELF_TYPE_DYN) {
        LOG_FAIL("driver: invalid elf type '%d' != ELF_TYPE_DYN\n", header->type);
        return false;
    }

    if(header->elf_header_size != sizeof(elf64_elf_header_t)) {
        LOG_FAIL("driver: invalid elf header size '%d'\n", header->elf_header_size);
        return false;
    }

    if(header->program_header_entry_size != sizeof(elf64_program_header_t) || header->program_header_count == 0) {
        LOG_FAIL("driver: invalid program header table\n");
        return false;
    }

    return true;
}

static void* driver_export_lookup(const char* name) {
    for(const driver_export_t* symbol = __ksymtab_start; symbol < __ksymtab_end; symbol++) {
        if(string_compare(symbol->name, name) == 0)
            return symbol->address;
    }
    return nullptr;
}

/// Drivers are built without UBSan's function type hashes
__attribute__((no_sanitize("undefined"))) static void driver_call_entry(void (*entry)(void)) {
    entry();
}

static bool driver_load_program_headers(driver_t* elf) {
    const elf64_elf_header_t* header = elf->header;
    size_t count = header->program_header_count;

    if(count > SIZE_MAX / sizeof(elf64_program_header_t))
        return false;
    if(!driver_range_in_file(elf, header->program_header_offset, count * sizeof(elf64_program_header_t)))
        return false;

    elf->program_headers = (const elf64_program_header_t*) (elf->file + header->program_header_offset);
    elf->program_header_count = count;
    return true;
}

static bool driver_compute_span(const driver_t* elf, uint64_t* out_start, uint64_t* out_size) {
    uint64_t start = UINT64_MAX;
    uint64_t end = 0;

    for(size_t i = 0; i < elf->program_header_count; i++) {
        const elf64_program_header_t* program_header = &elf->program_headers[i];
        if(program_header->type != ELF_PROG_TYPE_LOAD)
            continue;

        if(program_header->file_size > program_header->mem_size)
            return false;
        if(!driver_range_in_file(elf, program_header->offset, program_header->file_size))
            return false;
        if(program_header->mem_size == 0)
            continue;
        if(program_header->vaddr > UINT64_MAX - program_header->mem_size)
            return false;

        uint64_t segment_start = ALIGN_DOWN(program_header->vaddr, PAGE_SIZE_DEFAULT);
        uint64_t segment_end = ALIGN_UP(program_header->vaddr + program_header->mem_size, PAGE_SIZE_DEFAULT);

        if(segment_start < start)
            start = segment_start;
        if(segment_end > end)
            end = segment_end;
    }

    if(start == UINT64_MAX || end <= start)
        return false;

    *out_start = start;
    *out_size = end - start;
    return true;
}

static bool driver_parse_dynamic(driver_t* elf, driver_dynamic_t* out_dynamic) {
    bool found = false;
    uint64_t dynamic_offset = 0;
    uint64_t dynamic_size = 0;

    for(size_t i = 0; i < elf->program_header_count; i++) {
        const elf64_program_header_t* program_header = &elf->program_headers[i];
        if(program_header->type != ELF_PROG_TYPE_DYNAMIC)
            continue;

        if(found)
            return false;
        if(!driver_range_in_file(elf, program_header->offset, program_header->file_size))
            return false;

        dynamic_offset = program_header->offset;
        dynamic_size = program_header->file_size;
        found = true;
    }

    if(!found || dynamic_size == 0 || dynamic_size % sizeof(elf64_dynamic_t) != 0)
        return false;

    driver_dynamic_t dynamic = {
        .syment = sizeof(elf64_symbol_t),
        .rela_entry = sizeof(elf64_rela_t),
        .pltrel_entry = sizeof(elf64_rela_t),
    };

    const elf64_dynamic_t* entries = (const elf64_dynamic_t*) (elf->file + dynamic_offset);
    size_t count = dynamic_size / sizeof(elf64_dynamic_t);

    for(size_t i = 0; i < count; i++) {
        const elf64_dynamic_t* entry = &entries[i];

        switch(entry->tag) {
            case ELF_DYN_NULL: goto parsed;
            case ELF_DYN_HASH:
                dynamic.hash = entry->val;
                dynamic.has_hash = true;
                break;
            case ELF_DYN_STRTAB:   dynamic.strtab = entry->val; break;
            case ELF_DYN_SYMTAB:   dynamic.symtab = entry->val; break;
            case ELF_DYN_STRSZ:    dynamic.strtab_size = entry->val; break;
            case ELF_DYN_SYMENT:   dynamic.syment = entry->val; break;
            case ELF_DYN_RELA:     dynamic.rela = entry->val; break;
            case ELF_DYN_RELASZ:   dynamic.rela_size = entry->val; break;
            case ELF_DYN_RELAENT:  dynamic.rela_entry = entry->val; break;
            case ELF_DYN_JMPREL:   dynamic.jmprel = entry->val; break;
            case ELF_DYN_PLTRELSZ: dynamic.jmprel_size = entry->val; break;
            case ELF_DYN_PLTREL:   dynamic.pltrel_type = entry->val; break;
            case ELF_DYN_PLTGOT:   dynamic.pltgot = entry->val; break;
            default:               break;
        }
    }

parsed:;
    bool needs_symbols = dynamic.rela_size != 0 || dynamic.jmprel_size != 0;

    if(needs_symbols) {
        if(dynamic.symtab == 0 || dynamic.strtab == 0 || dynamic.strtab_size == 0)
            return false;
        if(dynamic.syment != sizeof(elf64_symbol_t))
            return false;
        if(!driver_image_range(elf, dynamic.symtab, sizeof(elf64_symbol_t)))
            return false;
        if(!driver_image_range(elf, dynamic.strtab, dynamic.strtab_size))
            return false;

        const char* strings = (const char*) (elf->image + (dynamic.strtab - elf->image_start));
        if(strings[dynamic.strtab_size - 1] != '\0')
            return false;
    }

    if(dynamic.has_hash && !driver_image_range(elf, dynamic.hash, sizeof(uint32_t) * 2))
        return false;
    if(dynamic.rela_size != 0 && dynamic.rela_entry != sizeof(elf64_rela_t))
        return false;
    if(dynamic.jmprel_size != 0) {
        if(dynamic.pltrel_type != ELF_DYN_RELA)
            return false;
        if(dynamic.pltrel_entry != sizeof(elf64_rela_t))
            return false;
    }

    *out_dynamic = dynamic;
    return true;
}

static const elf64_symbol_t* driver_dynamic_symbol(const driver_t* elf, const driver_dynamic_t* dynamic, uint64_t index, const char** out_name) {
    if(index > UINT64_MAX / dynamic->syment)
        return nullptr;

    if(dynamic->has_hash) {
        const uint32_t* hash = (const uint32_t*) (elf->image + (dynamic->hash - elf->image_start));
        if(index >= hash[1])
            return nullptr;
    }

    uint64_t symbol_offset = index * dynamic->syment;
    if(symbol_offset > UINT64_MAX - dynamic->symtab)
        return nullptr;
    if(!driver_image_range(elf, dynamic->symtab + symbol_offset, sizeof(elf64_symbol_t)))
        return nullptr;

    const elf64_symbol_t* symbol = (const elf64_symbol_t*) (elf->image + (dynamic->symtab - elf->image_start) + symbol_offset);
    if(out_name == nullptr)
        return symbol;

    if(symbol->name >= dynamic->strtab_size)
        return nullptr;

    const char* name = (const char*) (elf->image + (dynamic->strtab - elf->image_start)) + symbol->name;
    if(memory_find_byte(name, '\0', dynamic->strtab_size - symbol->name) == nullptr)
        return nullptr;

    *out_name = name;
    return symbol;
}

static bool driver_dynamic_symbol_value(const driver_t* elf, const driver_dynamic_t* dynamic, uint64_t index, uint64_t* out_value) {
    const char* name = nullptr;
    const elf64_symbol_t* symbol = driver_dynamic_symbol(elf, dynamic, index, &name);
    if(symbol == nullptr)
        return false;

    if(symbol->section_index == ELF_SYMBOL_INDEX_UNDEF) {
        void* address = driver_export_lookup(name);
        if(address == nullptr) {
            if(ELF_SYMBOL_BIND(symbol->info) != ELF_SYMBOL_BIND_WEAK) {
                LOG_FAIL("driver: unresolved symbol \"%s\"\n", name);
                return false;
            }
            *out_value = 0;
            return true;
        }

        *out_value = (uintptr_t) address;
        return true;
    }

    if(symbol->section_index == ELF_SYMBOL_INDEX_ABS) {
        *out_value = symbol->value;
        return true;
    }

    *out_value = elf->load_bias + symbol->value;
    return true;
}

static bool driver_apply_reloc(driver_t* elf, uint8_t* location, size_t available, uint32_t type, uint64_t symbol, int64_t addend) {
    uint64_t value = symbol + (uint64_t) addend;

#if defined(__x86_64__)
    switch(type) {
        case ELF_RELOC_X86_64_NONE: return true;
        case ELF_RELOC_X86_64_64:
            if(available < sizeof(uint64_t))
                return false;
            *(uint64_t*) location = value;
            return true;
        case ELF_RELOC_X86_64_PC32:  [[fallthrough]];
        case ELF_RELOC_X86_64_PLT32: {
            if(available < sizeof(uint32_t))
                return false;
            int64_t relative = (int64_t) value - (int64_t) (uintptr_t) location;
            if(relative < INT32_MIN || relative > INT32_MAX)
                return false;
            *(uint32_t*) location = (uint32_t) (int32_t) relative;
            return true;
        }
        case ELF_RELOC_X86_64_GLOB_DAT: [[fallthrough]];
        case ELF_RELOC_X86_64_JUMP_SLOT:
            if(available < sizeof(uint64_t))
                return false;
            *(uint64_t*) location = symbol;
            return true;
        case ELF_RELOC_X86_64_RELATIVE:
            if(available < sizeof(uint64_t))
                return false;
            *(uint64_t*) location = elf->load_bias + (uint64_t) addend;
            return true;
        default: LOG_FAIL("driver: unsupported x86_64 relocation type %u\n", type); return false;
    }
#elif defined(__riscv) && __riscv_xlen == 64
    switch(type) {
        case ELF_RELOC_RISCV_NONE: return true;
        case ELF_RELOC_RISCV_64:
            if(available < sizeof(uint64_t))
                return false;
            *(uint64_t*) location = value;
            return true;
        case ELF_RELOC_RISCV_RELATIVE:
            if(available < sizeof(uint64_t))
                return false;
            *(uint64_t*) location = elf->load_bias + (uint64_t) addend;
            return true;
        case ELF_RELOC_RISCV_JUMP_SLOT:
            if(available < sizeof(uint64_t))
                return false;
            *(uint64_t*) location = symbol;
            return true;
        default: LOG_FAIL("driver: unsupported riscv64 relocation type %u\n", type); return false;
    }
#elif defined(__ia64__)
    (void) value;
    switch(type) {
        case ELF_RELOC_IA64_NONE: return true;

        case ELF_RELOC_IA64_IPLTLSB: {
            if(available < sizeof(uint64_t) * 2)
                return false;

            if(symbol == 0) {
                *(uint64_t*) location = elf->load_bias + (uint64_t) addend;
                return true;
            }

            const uint64_t* descriptor = (const uint64_t*) (uintptr_t) symbol;
            uint64_t* destination = (uint64_t*) location;
            destination[0] = descriptor[0];
            destination[1] = descriptor[1];
            return true;
        }

        case ELF_RELOC_IA64_REL64LSB:
            if(available < sizeof(uint64_t))
                return false;
            *(uint64_t*) location = elf->load_bias + (uint64_t) addend;
            return true;

        case ELF_RELOC_IA64_REL32LSB:
            if(available < sizeof(uint32_t))
                return false;
            *(uint32_t*) location = (uint32_t) (elf->load_bias + (uint64_t) addend);
            return true;

        default: LOG_FAIL("driver: unsupported IA-64 relocation type %u\n", type); return false;
    }
#else
#error "Unknown architecture"
#endif
}

static bool driver_apply_rela_table(driver_t* elf, const driver_dynamic_t* dynamic, uint64_t table, uint64_t table_size, uint64_t entry_size) {
    if(table_size == 0)
        return true;
    if(entry_size != sizeof(elf64_rela_t) || table_size % entry_size != 0)
        return false;
    if(!driver_image_range(elf, table, table_size))
        return false;

    const elf64_rela_t* relocations = (const elf64_rela_t*) (elf->image + (table - elf->image_start));
    size_t count = table_size / entry_size;

    for(size_t i = 0; i < count; i++) {
        const elf64_rela_t* relocation = &relocations[i];

        uint32_t type = ELF_RELA_TYPE(relocation->info);
        uint32_t symbol_index = ELF_RELA_SYMBOL(relocation->info);

        uint64_t symbol_value = 0;
        if(symbol_index != 0) {
            if(!driver_dynamic_symbol_value(elf, dynamic, symbol_index, &symbol_value))
                return false;
        }

        if(!driver_image_range(elf, relocation->offset, sizeof(uint64_t)))
            return false;

        uint8_t* location = elf->image + (relocation->offset - elf->image_start);
        size_t available = elf->image_size - (relocation->offset - elf->image_start);

        if(!driver_apply_reloc(elf, location, available, type, symbol_value, relocation->addend))
            return false;
    }

    return true;
}

static vma_protection_t driver_segment_protection(const elf64_program_header_t* program_header) {
    vma_protection_t protection = VMA_PROT_NO_ACCESS;
    protection.read = (program_header->flags & ELF_PROG_FLAGS_READ) != 0;
    protection.write = (program_header->flags & ELF_PROG_FLAGS_WRITE) != 0;
    protection.execute = (program_header->flags & ELF_PROG_FLAGS_EXECUTE) != 0;
    return protection;
}

static vma_protection_t driver_page_protection(const driver_t* elf, uint64_t page_start) {
    vma_protection_t protection = VMA_PROT_NO_ACCESS;
    uint64_t page_end = page_start + PAGE_SIZE_DEFAULT;

    for(size_t i = 0; i < elf->program_header_count; i++) {
        const elf64_program_header_t* program_header = &elf->program_headers[i];
        if(program_header->type != ELF_PROG_TYPE_LOAD || program_header->mem_size == 0)
            continue;

        uint64_t segment_start = ALIGN_DOWN(program_header->vaddr, PAGE_SIZE_DEFAULT);
        uint64_t segment_end = ALIGN_UP(program_header->vaddr + program_header->mem_size, PAGE_SIZE_DEFAULT);
        if(segment_start >= page_end || page_start >= segment_end)
            continue;

        vma_protection_t segment_protection = driver_segment_protection(program_header);
        protection.read = protection.read || segment_protection.read;
        protection.write = protection.write || segment_protection.write;
        protection.execute = protection.execute || segment_protection.execute;
    }

    return protection;
}

static bool driver_protection_equal(vma_protection_t lhs, vma_protection_t rhs) {
    return lhs.read == rhs.read && lhs.write == rhs.write && lhs.execute == rhs.execute;
}

static void driver_apply_protections(driver_t* elf) {
    uint64_t page_count = elf->image_size / PAGE_SIZE_DEFAULT;
    uint64_t run_start = 0;
    vma_protection_t run_protection = driver_page_protection(elf, elf->image_start);

    for(uint64_t i = 1; i <= page_count; i++) {
        vma_protection_t protection = (vma_protection_t) { .read = false, .write = false, .execute = false };
        if(i < page_count)
            protection = driver_page_protection(elf, elf->image_start + i * PAGE_SIZE_DEFAULT);

        if(i == page_count || !driver_protection_equal(protection, run_protection)) {
            vmk_rewrite_prot(elf->image + run_start * PAGE_SIZE_DEFAULT, (i - run_start) * PAGE_SIZE_DEFAULT, run_protection);
            run_start = i;
            run_protection = protection;
        }
    }
}

static bool driver_load_image(driver_t* elf) {
    if(!driver_load_program_headers(elf))
        return false;
    if(!driver_validate_metadata(elf))
        return false;

    uint64_t image_start = 0;
    uint64_t image_size = 0;
    if(!driver_compute_span(elf, &image_start, &image_size))
        return false;
    if(image_size > SIZE_MAX)
        return false;

    elf->image = vmk_map_anon(DRIVER_IMAGE_HINT, (size_t) image_size, VMA_PROT_RW, VMA_CACHE_NORMAL, VMA_FLAG_ZERO);
    if(elf->image == nullptr)
        return false;

    elf->image_start = image_start;
    elf->image_size = image_size;
    elf->load_bias = (uintptr_t) elf->image - image_start;

#if defined(__x86_64__)
    if((uintptr_t) elf->image < 0xFFFFFFFF80000000) {
        LOG_FAIL("driver: image 0x%lx is not addressable by the code model\n", (uintptr_t) elf->image);
        return false;
    }
#endif

    for(size_t i = 0; i < elf->program_header_count; i++) {
        const elf64_program_header_t* program_header = &elf->program_headers[i];
        if(program_header->type != ELF_PROG_TYPE_LOAD || program_header->file_size == 0)
            continue;

        uint8_t* destination = elf->image + (program_header->vaddr - image_start);
        memory_copy(destination, elf->file + program_header->offset, program_header->file_size);

        if(program_header->mem_size > program_header->file_size)
            memory_zero(destination + program_header->file_size, program_header->mem_size - program_header->file_size);
    }

    driver_dynamic_t dynamic;
    if(!driver_parse_dynamic(elf, &dynamic)) {
        LOG_FAIL("driver: invalid dynamic section\n");
        return false;
    }

    if(!driver_apply_rela_table(elf, &dynamic, dynamic.rela, dynamic.rela_size, dynamic.rela_entry))
        return false;
    if(!driver_apply_rela_table(elf, &dynamic, dynamic.jmprel, dynamic.jmprel_size, dynamic.pltrel_entry))
        return false;

    if(elf->header->entry == 0 || !driver_image_range(elf, elf->header->entry, 1)) {
        LOG_FAIL("driver: image has no valid entry point (expected " DRIVER_ENTRY_SYMBOL ")\n");
        return false;
    }
#if defined(__ia64__)
    elf->entry_plabel[0] = elf->load_bias + elf->header->entry;
    elf->entry_plabel[1] = elf->load_bias + dynamic.pltgot;
    elf->entry = (void (*)(void))(void*) elf->entry_plabel;
#else
    elf->entry = (void (*)(void))(elf->load_bias + elf->header->entry);
#endif

    driver_apply_protections(elf);

#if defined(__riscv)
    __asm__ volatile("fence.i" ::: "memory");
#elif defined(__ia64__)
    __asm__ volatile("srlz.i;;" ::: "memory");
#endif

    return true;
}

bool loader_load_driver(vfs_node_t* node) {
    vfs_node_attr_t attributes;
    if(vfs_get_attributes_node(node, &attributes) != VFS_RESULT_OK) {
        LOG_FAIL("driver: failed to get attributes of driver\n");
        return false;
    }

    if(attributes.type != VFS_NODE_TYPE_FILE || attributes.size < sizeof(elf64_elf_header_t)) {
        LOG_FAIL("driver: not a driver file\n");
        return false;
    }

    driver_t elf = {};
    elf.file_size = attributes.size;
    elf.file = heap_alloc(elf.file_size);
    if(elf.file == nullptr)
        return false;
    elf.header = (const elf64_elf_header_t*) elf.file;

    bool loaded = false;

    io_request_t io_req;
    io_req.type = IO_REQUEST_READ;
    io_req.read.buffer = IO_BUFFER_CREATE_KERNEL(elf.file, elf.file_size);
    io_req.read.count = elf.file_size;
    io_req.read.offset = 0;
    io_req.read.bytes_read = 0;
    io_req.no_block = false;

    vfs_result_t result = vfs_perform_io_node(node, &io_req);
    if(result != VFS_RESULT_OK || io_req.read.bytes_read != elf.file_size) {
        LOG_FAIL("driver: failed to read driver (%d)\n", result);
    } else if(!driver_file_supported(elf.header)) {
        LOG_FAIL("driver: unsupported driver\n");
    } else if(!driver_load_image(&elf)) {
        LOG_FAIL("driver: failed to load driver\n");
    } else {
        loaded = true;
    }

    if(loaded) {
        LOG_OKAY("driver: executing driver entrypoint 0x%lx (image 0x%lx)\n", (uintptr_t) elf.entry, (uintptr_t) elf.image);
        driver_call_entry(elf.entry);
    } else if(elf.image != nullptr) {
        vmk_unmap(elf.image, elf.image_size);
    }

    heap_free(elf.file, elf.file_size);
    return loaded;
}
