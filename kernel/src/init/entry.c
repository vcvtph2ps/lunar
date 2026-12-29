#include <common/arch.h>
#include <common/cmdline.h>
#include <common/cpu_local.h>
#include <common/init.h>
#include <common/log.h>
#include <common/lunar_build_info.h>
#include <lib/helpers.h>
#include <lib/ksym.h>
#include <lib/string.h>
#include <memory/pagedb.h>
#include <protocol/bootinfo.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __x86_64__
#include <arch/x86_64/internal/cpuid.h>
#endif
#ifdef __ia64__
#include <arch/ia64/internal/cpuid.h>
#endif

#if defined(__riscv) && __riscv_xlen == 64
extern char __global_pointer[] __asm__("__global_pointer$"); // NOLINT
#endif
[[gnu::used, gnu::section("prekernel_boot_info")]] static const bootinfo_kernel_info_t g_prekernel_boot_info = {
    .pagedb_entry_size = sizeof(pagedb_page_t),
    .cpu_local_size = sizeof(arch_cpu_local_t),
#if defined(__riscv) && __riscv_xlen == 64
    .global_pointer = (uintptr_t) __global_pointer,
#endif
};

DIAG_PUSH
DIAG_IGNORE("-Wmissing-prototypes")

[[noreturn]] void init_kernel_entry_ap(uint64_t core_id) {
    cpu_local_init(core_id);

    LOG_KTRC("kernel booted on core %ld :3\n", core_id);
    arch_init_ap(core_id);
}

bootinfo_t* g_init_boot_info;

const char* memmap_type_to_string(uint64_t type) {
    switch(type) {
        case BOOTINFO_MM_TYPE_USABLE:           return "usable";
        case BOOTINFO_MM_TYPE_USED:             return "used";
        case BOOTINFO_MM_TYPE_RECLAIMABLE:      return "reclaimable";
        case BOOTINFO_MM_TYPE_ACPI_RECLAIMABLE: return "acpi_reclaimable";
        case BOOTINFO_MM_TYPE_ACPI_NVS:         return "acpi_nvs";
        case BOOTINFO_MM_TYPE_RESERVED:         return "reserved";
        case BOOTINFO_MM_TYPE_BAD:              return "bad";
        case BOOTINFO_MM_TYPE_MODULE:           return "module";
        default:                                return "unknown";
    }
}


[[gnu::used, noreturn]] void kernel_entry(bootinfo_t* boot_info) {
    g_init_boot_info = boot_info;
#if defined(__ia64__)
    extern uintptr_t g_arch_io_port_base;
    g_arch_io_port_base = boot_info->ia64_io_port_base;
#endif
    cpu_local_init_bsp(boot_info->cpulocal_start);
    log_init();

    cmdline_parse(boot_info->command_line);

    LOG_KTRC("kernel booted on core %u :3\n", CPU_LOCAL_READ(core_id));
    LOG_KTRC("cmdline=%s\n", boot_info->command_line);

    LOG_INFO("Lunar %s (built %s)\n", LUNAR_BUILD_INFO_VERSION, LUNAR_BUILD_INFO_BUILD_DATE);
#if defined(__x86__)
    arch_cpuid_vendor_t vendor = arch_cpuid_get_vendor();
    if(vendor == ARCH_CPUID_VENDOR_INTEL) {
        LOG_INFO("Platform: intel64 (EM64T)\n");
    } else if(vendor == ARCH_CPUID_VENDOR_AMD) {
        LOG_INFO("Platform: amd64\n");
    } else {
        LOG_INFO("Platform: generic x86_64\n");
    }
#elif defined(__riscv) && __riscv_xlen == 64
    LOG_INFO("Platform: %s (riscv64)\n", boot_info->riscv_base_isa_string);
#elif defined(__ia64__)
    LOG_INFO("Platform: %s (IA-64)\n", arch_cpuid_get_name_string());
    if(string_compare(arch_cpuid_get_vendor_string(), "GenuineIntel") != 0) {
        LOG_INFO("non intel branded itanium cpu \"%s\" :33333\n", arch_cpuid_get_vendor_string());
    }
#endif

    LOG_INFO("Has acpi: %s\n", g_init_boot_info->rdsp_physical ? "true" : "false");
    LOG_INFO("Has dtb: %s\n", g_init_boot_info->dtb_physical ? "true" : "false");

#if defined(__riscv) && __riscv_xlen == 64
    LOG_INFO("%zu extensions: ", g_init_boot_info->riscv_extension_count);
    for(size_t i = 0; i < g_init_boot_info->riscv_extension_count; i++) {
        if(i == 0)
            log_print(LOG_LEVEL_INFO, "%s", (*g_init_boot_info->riscv_extentions)[i]);
        else
            log_print(LOG_LEVEL_INFO, ", %s", (*g_init_boot_info->riscv_extentions)[i]);
    }
    log_print(LOG_LEVEL_INFO, "\n");

#endif

    LOG_KTRC("boot_timestamp=%ld\n", boot_info->boot_timestamp);
    LOG_KTRC("rdsp_physical=0x%016lx\n", boot_info->rdsp_physical);
    LOG_KTRC("dtb_physical=0x%016lx\n", boot_info->dtb_physical);
    LOG_KTRC("hhdm_offset=0x%016lx\n", boot_info->hhdm_offset);
    LOG_KTRC("hhdm_size=0x%016lx\n", boot_info->hhdm_size);
    LOG_KTRC("pfndb_start=0x%016lx\n", boot_info->pfndb_start);
    LOG_KTRC("pfndb_size=0x%016lx\n", boot_info->pfndb_size);
    LOG_KTRC("kernel_segment_count=%zu\n", boot_info->kernel_segment_count);
    for(size_t i = 0; i < boot_info->kernel_segment_count; i++) {
        bootinfo_segment_t* segment = &boot_info->kernel_segments[i];
        (void) segment;
        LOG_KTRC(
            "kernel_segment[%zu]: paddr=0x%016lx, vaddr=0x%016lx, size=0x%016lx, flags=%c%c%c\n",
            i,
            segment->paddr,
            segment->vaddr,
            segment->size,
            (segment->flags & BOOTINFO_SEGMENT_FLAG_READ) ? 'r' : '-',
            (segment->flags & BOOTINFO_SEGMENT_FLAG_WRITE) ? 'w' : '-',
            (segment->flags & BOOTINFO_SEGMENT_FLAG_EXECUTE) ? 'x' : '-'
        );
    }

    LOG_KTRC("mm_entry_count=%zu\n", boot_info->mm_entry_count);
    size_t usable_memory_size = 0;
    size_t memory_size = 0;
    size_t reclaimable_memory_size = 0;
    for(size_t i = 0; i < boot_info->mm_entry_count; i++) {
        bootinfo_mm_entry_t* entry = &boot_info->mm_entries[i];
        if(entry->type == BOOTINFO_MM_TYPE_USABLE) {
            usable_memory_size += entry->length;
        }
        if(entry->type == BOOTINFO_MM_TYPE_RECLAIMABLE || entry->type == BOOTINFO_MM_TYPE_ACPI_RECLAIMABLE || entry->type == BOOTINFO_MM_TYPE_MODULE) {
            reclaimable_memory_size += entry->length;
        }
        if(entry->type != BOOTINFO_MM_TYPE_RESERVED && entry->type != BOOTINFO_MM_TYPE_BAD) {
            memory_size += entry->length;
        }
        LOG_KTRC("mm_entry[%zu]: paddr=0x%016lx, end=0x%016lx (0x%lx), type=%s (%ld)\n", i, entry->phys_base, entry->phys_base + entry->length, entry->length, memmap_type_to_string(entry->type), entry->type);
    }
    LOG_INFO("usable memory: %zu/%zu MiB (%zu MiB Reclaimable)\n", usable_memory_size / 1024 / 1024, memory_size / 1024 / 1024, reclaimable_memory_size / 1024 / 1024);

    LOG_KTRC("framebuffer_count=%zu\n", boot_info->framebuffer_count);
    for(size_t i = 0; i < boot_info->framebuffer_count; i++) {
        bootinfo_framebuffer_t* framebuffer = &boot_info->framebuffers[i];

        LOG_KTRC("framebuffer[%zu]: vaddr=0x%016lx, paddr=0x%016lx, width=%d, height=%d, pitch=%d, format=", i, (uintptr_t) framebuffer->vaddr, framebuffer->paddr, framebuffer->width, framebuffer->height, framebuffer->pitch);

        struct fbpixel {
            uint8_t pos;
            uint8_t size;
            char color;
        };

        struct fbpixel pixels[3] = {
            { .pos = framebuffer->red_position,   .size = framebuffer->red_size,   .color = 'r' },
            { .pos = framebuffer->green_position, .size = framebuffer->green_size, .color = 'g' },
            { .pos = framebuffer->blue_position,  .size = framebuffer->blue_size,  .color = 'b' },
        };

        for(size_t i = 0; i < 3; i++) {
            for(size_t j = i + 1; j < 3; j++) {
                if(pixels[j].pos < pixels[i].pos) {
                    struct fbpixel tmp = pixels[i];
                    pixels[i] = pixels[j];
                    pixels[j] = tmp;
                }
            }
        }

        for(size_t i = 0; i < 3; i++) {
            log_print(LOG_LEVEL_STRC, "%c%u", pixels[i].color, pixels[i].size);
        }
        log_print(LOG_LEVEL_STRC, "\n");
    }
    LOG_KTRC("module_count=%zu\n", boot_info->module_count);

    for(size_t i = 0; i < boot_info->module_count; i++) {
        bootinfo_module_t* module = &boot_info->modules[i];
        (void) module;
        LOG_KTRC("module[%zu]: name=%s, phys_addr=0x%016lx, size=0x%016lx\n", i, module->name, module->phys_addr, module->size);
        if(string_compare(module->name, "/boot/kernel.ksym") == 0) {
            ksym_load((void*) module->phys_addr + g_init_boot_info->hhdm_offset);
        }
    }

    LOG_KTRC("cpu_count=%ld\n", boot_info->core_count);
    pagedb_init();

    arch_init_bsp();
}

DIAG_POP
