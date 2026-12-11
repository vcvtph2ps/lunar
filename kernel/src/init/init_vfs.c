#include <common/arch.h>
#include <common/assert.h>
#include <common/fs/devfs.h>
#include <common/fs/io.h>
#include <common/fs/tmpfs.h>
#include <common/fs/vfs.h>
#include <common/init.h>
#include <common/log.h>
#include <common/zstd.h>
#include <lib/math.h>
#include <lib/string.h>
#include <lib/types.h>
#include <memory/heap.h>
#include <memory/page_cache.h>
#include <memory/pmm.h>
#include <memory/ptm.h>
#include <memory/vmk.h>
#include <nanoprintf/nanoprintf.h>
#include <stdint.h>

typedef enum {
    INITRAMFS_TYPE_ZSTD,
    INITRAMFS_TYPE_RDSK,
    INITRAMFS_TYPE_UNKNOWN
} initramfs_type_t;

static initramfs_type_t determine_initramfs_type(void* initramfs_data) {
    uint8_t* signature = (uint8_t*) initramfs_data;
    if(signature[0] == 'R' && signature[1] == 'D' && signature[2] == 'S' && signature[3] == 'K') {
        return INITRAMFS_TYPE_RDSK;
    }
    if(signature[0] == 0x28 && signature[1] == 0xB5 && signature[2] == 0x2F && signature[3] == 0xFD) {
        return INITRAMFS_TYPE_ZSTD;
    }
    return INITRAMFS_TYPE_UNKNOWN;
}

static void* try_decompress(void* initramfs_data, size_t size) {
    uint8_t* signature = (uint8_t*) initramfs_data;

    if(signature[0] != 0x28 || signature[1] != 0xB5 || signature[2] != 0x2F || signature[3] != 0xFD) {
        arch_panic("Unknown initramfs compression type\n");
    }

    LOG_INFO("Decompressing initramfs...\n");
    void* decompressed_buffer = zstd_decompress(initramfs_data, size, nullptr);
    if(decompressed_buffer == nullptr) {
        arch_panic("Failed to decompress initramfs file\n");
    }

    phys_addr_t initramfs_phys = PTM_FROM_HHDM(initramfs_data);
    pmm_reclaim(ALIGN_UP(initramfs_phys, ARCH_PAGE_SIZE_DEFAULT), ALIGN_DOWN(size, ARCH_PAGE_SIZE_DEFAULT) / ARCH_PAGE_SIZE_DEFAULT);
    return decompressed_buffer;
}

static vfs_result_t mount_initramfs(void* initramfs_data) {
    uint8_t* signature = (uint8_t*) initramfs_data;
    if(signature[0] != 'R' || signature[1] != 'D' || signature[2] != 'S' || signature[3] != 'K') {
        arch_panic("unknown initramfs type\n");
    }

    return vfs_mount(&g_vfs_rdsk_ops, nullptr, initramfs_data);
}

void init_stage_vfs(uint32_t core_id) {
    if(!INIT_CORE_IS_BSP(core_id)) {
        return;
    }

    page_cache_init();

    bootinfo_module_t* initramfs_module = nullptr;
    for(size_t i = 0; i < g_init_boot_info->module_count; i++) {
        bootinfo_module_t* module = &g_init_boot_info->modules[i];
        // @todo: Support more then just rdk
        if(string_compare_n_case(module->name, "/boot/initramfs", 15) == 0) {
            initramfs_module = module;
            break;
        }
    }

    if(initramfs_module == nullptr) {
        arch_panic("Failed to find initramfs\n");
    }

    void* initramfs_data = (void*) (initramfs_module->phys_addr + g_init_boot_info->hhdm_offset);
    initramfs_type_t type = determine_initramfs_type(initramfs_data);
    if(type == INITRAMFS_TYPE_ZSTD) {
        initramfs_data = try_decompress(initramfs_data, initramfs_module->size);
        type = determine_initramfs_type(initramfs_data);
    } else {
        LOG_WARN("Detected uncompressed initramfs\n");
    }

    vfs_result_t res = mount_initramfs(initramfs_data);
    if(res != VFS_RESULT_OK) {
        arch_panic("Failed to mount initramfs (%d)\n", res);
    }
    LOG_OKAY("mounted initramfs\n");

    vfs_path_t dev_path = VFS_MAKE_ABS_PATH("/dev");
    res = vfs_mount(&g_vfs_devfs_ops, &dev_path, nullptr);
    if(res != VFS_RESULT_OK) {
        arch_panic("Failed to mount devfs at /dev (%d) ensure /dev exists in initramfs\n", res);
    }
    LOG_OKAY("mounted devfs at /dev\n");

    // We *really* need a better way of doing this :P
    static const uint8_t tmpfs_demo_data[] = ".globl main\n.section .text\nmain:\nsub $8, %rsp\nlea msg(%rip), %rdi\ncall puts@PLT\nxor %eax, %eax\nadd $8, %rsp\nret\n.section .rodata\nmsg: .asciz \"Hello from lunar binutils <3\"\n";
    static const uint8_t tmpfs_demo_data2[] =
        ".globl main\n.section .text\nmain:\naddi sp, sp, -16\nsd ra, 8(sp)\nla a0, msg\ncall puts\nli a0, 0\nld ra, 8(sp)\naddi sp, sp, 16\nret\n.section .rodata\nmsg:\n.asciz \"Hello from lunar binutils <3\"\n";
    static const uint8_t tmpfs_demo_data3[] = "#include <stdio.h>\nint main() { printf(\"Hello, world!\\n\"); }\n";
    static const uint8_t tmpfs_demo_data4[] = "Hello, world!\n";
    static const tmpfs_mount_file_t tmpfs_demo_files[] = {
        { .name = "hellox86.s",  .data = tmpfs_demo_data,  .size = sizeof(tmpfs_demo_data) - 1  },
        { .name = "hellorv64.s", .data = tmpfs_demo_data2, .size = sizeof(tmpfs_demo_data2) - 1 },
        { .name = "hello.c",     .data = tmpfs_demo_data3, .size = sizeof(tmpfs_demo_data3) - 1 },
        { .name = "hello",       .data = tmpfs_demo_data4, .size = sizeof(tmpfs_demo_data4) - 1 },
    };
    tmpfs_mount_data_t tmpfs_data = { .files = tmpfs_demo_files, .file_count = 4 };

    vfs_path_t tmp_path = VFS_MAKE_ABS_PATH("/tmp");
    res = vfs_mount(&g_vfs_tmpfs_ops, &tmp_path, &tmpfs_data);
    if(res != VFS_RESULT_OK) {
        LOG_WARN("failed to mount tmpfs at /tmp (%d), skipping\n", res);
    } else {
        LOG_OKAY("mounted tmpfs at /tmp\n");
    }
}
