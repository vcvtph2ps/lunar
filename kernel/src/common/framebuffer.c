#include <common/arch.h>
#include <common/framebuffer.h>
#include <common/init.h>
#include <common/sync/spinlock.h>
#include <lib/helpers.h>
#include <lib/list.h>
#include <lib/math.h>
#include <lib/types.h>
#include <memory/pmm.h>
#include <memory/vmk.h>

struct framebuffer {
    framebuffer_mode_t mode;
    size_t index;
    list_node_t node;
};

static spinlock_no_int_t g_framebuffer_lock = SPINLOCK_NO_INT_INIT;
static list_t g_framebuffer_list = LIST_INIT;
static size_t g_framebuffer_count = 0;

size_t framebuffer_get_count(void) {
    return g_framebuffer_count;
}

framebuffer_t* framebuffer_get(size_t index) {
    arch_interrupt_state_t state = spinlock_noint_lock(&g_framebuffer_lock);

    LIST_FOR_EACH(&g_framebuffer_list, node) {
        framebuffer_t* framebuffer = CONTAINER_OF(node, framebuffer_t, node);
        if(framebuffer->index == index) {
            spinlock_noint_unlock(&g_framebuffer_lock, state);
            return framebuffer;
        }
    };

    spinlock_noint_unlock(&g_framebuffer_lock, state);
    return nullptr;
}

bool framebuffer_get_mode(framebuffer_t* framebuffer, framebuffer_mode_t* mode) {
    if(framebuffer == nullptr || mode == nullptr) {
        return false;
    }

    arch_interrupt_state_t state = spinlock_noint_lock(&g_framebuffer_lock);
    *mode = framebuffer->mode;
    spinlock_noint_unlock(&g_framebuffer_lock, state);
    return true;
}


void framebuffer_init(void) {
    for(size_t i = 0; i < g_init_boot_info->framebuffer_count; i++) {
        bootinfo_framebuffer_t info = g_init_boot_info->framebuffers[i];
        if(info.vaddr == nullptr) {
            continue;
        }

        // @todo: this sucks, we don't have heap yet so we just need to waste a page...
        framebuffer_t* device = (framebuffer_t*) (pmm_alloc_page(PMM_FLAG_PANIC) + g_init_boot_info->hhdm_offset);
        device->index = g_framebuffer_count;
        device->mode = (framebuffer_mode_t) {
            .address = info.vaddr,
            .width = info.width,
            .height = info.height,
            .pitch = info.pitch,
            .red_position = info.red_position,
            .red_size = info.red_size,
            .green_position = info.green_position,
            .green_size = info.green_size,
            .blue_position = info.blue_position,
            .blue_size = info.blue_size,
        };
        list_push_back(&g_framebuffer_list, &device->node);
        g_framebuffer_count++;
    }
}
