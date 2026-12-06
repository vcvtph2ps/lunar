#include <common/arch.h>
#include <common/cmdline.h>
#include <common/driver/loader.h>
#include <common/fs/vfs.h>
#include <common/init.h>
#include <common/ldr/bin/elf.h>
#include <common/ldr/ldr.h>
#include <common/log.h>
#include <common/sched/process_group.h>
#include <common/sched/sched.h>
#include <common/userspace/fd_store.h>
#include <common/userspace/syscall.h>
#include <common/userspace/tty.h>
#include <lib/string.h>
#include <lib/types.h>
#include <memory/heap.h>
#include <memory/ptm.h>
#include <stdint.h>

#define INIT_SEARCH_LOCATIONS _("/usr/bin/init") _("/usr/bin/bash")

#define _(x) x,

static const char* g_init_search_locations[] = { INIT_SEARCH_LOCATIONS };

#undef _
#define _(x) "    " #x "\n"

static const char* g_init_search_locations_string = INIT_SEARCH_LOCATIONS;

#undef _

static bool try_load(const char* path, vfs_node_t* node, process_t** out_process, thread_t** out_thread) {
    ldr_process_load_info_t load_info;

    char* argv[] = { (char*) path };
    char* envp[] = {};

    load_info.argv = (const char**) argv;
    load_info.envp = (const char**) envp;

    load_info.argc = sizeof(argv) / sizeof(argv[0]);
    load_info.envc = sizeof(envp) / sizeof(envp[0]);

    thread_t* thread;

    process_t* process = process_create_from_file(node, &load_info, nullptr, &thread);
    if(process == nullptr) {
        return false;
    }

    *out_process = process;
    *out_thread = thread;

    return true;
}

static void load_drivers(void) {
    vfs_node_t* node;
    vfs_result_t result = vfs_lookup(&VFS_MAKE_ABS_PATH("/usr/lib/drivers/driver.so"), true, &node);
    if(result != VFS_RESULT_OK) {
        LOG_KTRC("init: no driver at /usr/lib/drivers/driver.so (%d)\n", result);
        return;
    }

    if(loader_load_driver(node))
        LOG_OKAY("init: loaded /usr/lib/drivers/driver.so\n");
    else
        LOG_FAIL("init: failed to load /usr/lib/drivers/driver.so\n");

    vfs_node_put(node);
}

void init_stage_userspace(uint32_t core_id) {
    if(!INIT_CORE_IS_BSP(core_id)) {
        return;
    }
    syscall_init();
    load_drivers();

    const char* init_override = nullptr;
    const char* const* init_locations;
    size_t num_init_locations;

    if(cmdline_get_init_path(&init_override)) {
        init_locations = &init_override;
        num_init_locations = 1;
    } else {
        init_locations = g_init_search_locations;
        num_init_locations = sizeof(g_init_search_locations) / sizeof(g_init_search_locations[0]);
    }

    process_t* process = nullptr;
    thread_t* thread = nullptr;

    for(size_t i = 0; i < num_init_locations; i++) {
        vfs_node_t* node;
        vfs_result_t result = vfs_lookup(&VFS_MAKE_ABS_PATH(init_locations[i]), true, &node);
        if(result != VFS_RESULT_OK)
            continue;

        bool loaded = try_load(init_locations[i], node, &process, &thread);
        vfs_node_put(node);
        if(loaded)
            break;
    }

    if(process == nullptr) {
        if(init_override != nullptr) {
            arch_panic("init: failed to load init process from '%s'\n", init_override);
        }
        arch_panic("init: failed to find init process\nsearched the following paths:\n%s\n", g_init_search_locations_string);
    }


    vfs_node_t* tty_node;
    vfs_result_t result = vfs_lookup(&VFS_MAKE_ABS_PATH("/dev/tty"), true, &tty_node);
    if(result != VFS_RESULT_OK) {
        arch_panic("init: failed to open /dev/tty (%d)\n", result);
    }

    /// The init process leads the foreground process group of the console
    tty_t* tty = tty_get_default();
    if(tty != nullptr) {
        tty_set_foreground_pgid(tty, process_group_id(process));
    }

    // Assign stdin=0, stdout=1, stderr=2 pointing at /dev/tty
    for(uint32_t fd = 0; fd < 3; fd++) {
        fd_store_file_t* file = fd_store_file_create_vfs_node(tty_node, (fd_store_access_t) { .read = true, .write = true }, (fd_store_flags_t) {});
        fd_store_insert_file_at(process->fd_store, file, fd);
    }

    // vfs_lookup above has a reference to the node, and each fd adds a reference, so we must drop lookup'
    vfs_node_put(tty_node);

    sched_thread_schedule(thread);
}
