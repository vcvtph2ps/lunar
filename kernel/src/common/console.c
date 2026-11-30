#include <common/arch.h>
#include <common/console.h>
#include <common/framebuffer.h>
#include <common/log.h>
#include <common/sync/spinlock.h>
#include <flanterm.h>
#include <flanterm_backends/fb.h>
#include <lib/helpers.h>
#include <lib/math.h>
#include <lib/string.h>
#include <lib/types.h>
#include <memory/vm.h>

static struct flanterm_context** g_contexts = nullptr;
static size_t g_context_count = 0;
static spinlock_no_int_t g_console_lock = SPINLOCK_NO_INT_INIT;
static bool g_initialized = false;

static void* console_alloc(size_t size) {
    if(size == 0) {
        return nullptr;
    }
    return vm_map_anon(g_vm_global_address_space, VM_NO_HINT, ALIGN_UP(size, PAGE_SIZE_DEFAULT), VM_PROT_RW, VM_CACHE_NORMAL, VM_FLAG_NONE);
}

static void console_free(void* pointer, size_t size) {
    if(pointer == nullptr) {
        return;
    }
    vm_unmap(g_vm_global_address_space, pointer, ALIGN_UP(size, PAGE_SIZE_DEFAULT));
}

static struct flanterm_context* console_context(size_t framebuffer_index) {
    if(g_contexts == nullptr || framebuffer_index >= g_context_count) {
        return nullptr;
    }
    return g_contexts[framebuffer_index];
}

bool console_write(size_t framebuffer_index, const char* data, size_t len) {
    struct flanterm_context* context = console_context(framebuffer_index);
    if(context == nullptr || data == nullptr || len == 0) {
        return false;
    }

    arch_interrupt_state_t state = spinlock_noint_lock(&g_console_lock);
    flanterm_write(context, data, len);
    spinlock_noint_unlock(&g_console_lock, state);
    return true;
}

bool console_get_dimensions(size_t framebuffer_index, size_t* cols, size_t* rows) {
    struct flanterm_context* context = console_context(framebuffer_index);
    if(context == nullptr || cols == nullptr || rows == nullptr) {
        return false;
    }

    arch_interrupt_state_t state = spinlock_noint_lock(&g_console_lock);
    flanterm_get_dimensions(context, cols, rows);
    spinlock_noint_unlock(&g_console_lock, state);
    return true;
}

void console_flush(void) {
    arch_memory_fence(ARCH_MEMORY_FENCE_STORE);
}

static void console_write_all(const char* data, size_t len) {
    if(data == nullptr || len == 0) {
        return;
    }

    arch_interrupt_state_t state = spinlock_noint_lock(&g_console_lock);
    for(size_t i = 0; i < g_context_count; i++) {
        if(g_contexts[i] != nullptr) {
            flanterm_write(g_contexts[i], data, len);
        }
    }
    spinlock_noint_unlock(&g_console_lock, state);
}

static void console_sink(int c, void* ctx) {
    (void) ctx;
    console_write_all((const char*) &c, 1);
}

static void console_sink_str(const char* s, size_t len, void* ctx) {
    (void) ctx;
    console_write_all(s, len);
}

static void console_sink_flush(void* ctx) {
    (void) ctx;
    console_flush();
}

void console_init(void) {
    if(g_initialized) {
        return;
    }
    g_initialized = true;

    size_t count = framebuffer_get_count();
    if(count == 0) {
        return;
    }

    g_contexts = console_alloc(count * sizeof(*g_contexts));
    if(g_contexts == nullptr) {
        return;
    }
    memory_zero(g_contexts, count * sizeof(*g_contexts));
    g_context_count = count;

    for(size_t i = 0; i < count; i++) {
        framebuffer_mode_t mode;
        if(!framebuffer_get_mode(framebuffer_get(i), &mode)) {
            continue;
        }

        struct flanterm_context* context = flanterm_fb_init(
            console_alloc,
            console_free,
            (uint32_t*) mode.address,
            mode.width,
            mode.height,
            mode.pitch,
            mode.red_size,
            mode.red_position,
            mode.green_size,
            mode.green_position,
            mode.blue_size,
            mode.blue_position,
            nullptr,
            nullptr,
            nullptr,
            nullptr,
            nullptr,
            nullptr,
            nullptr,
            nullptr,
            0,
            0,
            1,
            0,
            0,
            0,
            0
        );
        if(context != nullptr) {
            g_contexts[i] = context;
        }
    }

    log_sink_t sink = {
        .min_level = LOG_LEVEL_INFO,
        .write = console_sink,
        .write_str = console_sink_str,
        .flush = console_sink_flush,
        .ctx = nullptr,
    };
    if(log_add_sink(&sink)) {
        LOG_OKAY("Console logging initialized\n");
    } else {
        LOG_FAIL("Failed to add console log sink\n");
    }
}
