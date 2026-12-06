#include <common/console.h>
#include <common/sched/sched.h>
#include <common/sync/spinlock.h>
#include <common/sync/wait_obj.h>
#include <common/userspace/tty_output.h>
#include <lib/string.h>
#include <lib/types.h>

#define TTY_OUTPUT_QUEUE_SIZE (128 * 1024)
#define TTY_OUTPUT_CHUNK_SIZE 1024

typedef struct {
    uint8_t buffer[TTY_OUTPUT_QUEUE_SIZE];
    size_t head;
    size_t tail;
    spinlock_t lock;
    wait_obj_t space;
    wait_obj_t data_available;
    wait_obj_t drained;
} tty_output_queue_t;

static tty_output_queue_t g_console_queue = {
    .space = WAIT_OBJ_INIT_SYNCHRONIZATION(),
    .data_available = WAIT_OBJ_INIT_SYNCHRONIZATION(),
    .drained = WAIT_OBJ_INIT_SYNCHRONIZATION(),
};

static tty_output_queue_t g_serial_queue = {
    .space = WAIT_OBJ_INIT_SYNCHRONIZATION(),
    .data_available = WAIT_OBJ_INIT_SYNCHRONIZATION(),
    .drained = WAIT_OBJ_INIT_SYNCHRONIZATION(),
};

static tty_output_serial_write_t g_serial_write = nullptr;
static tty_output_serial_flush_t g_serial_flush = nullptr;
static size_t g_console_index = 0;
static bool g_output_initialized = false;

static size_t tty_output_queue_used(const tty_output_queue_t* queue) {
    if(queue->tail >= queue->head) {
        return queue->tail - queue->head;
    }
    return TTY_OUTPUT_QUEUE_SIZE - queue->head + queue->tail;
}

static size_t tty_output_queue_free(const tty_output_queue_t* queue) {
    // Keep one slot free so head == tail can mean empty
    return TTY_OUTPUT_QUEUE_SIZE - tty_output_queue_used(queue) - 1;
}

static bool tty_output_queue_empty(tty_output_queue_t* queue) {
    ipl_t ipl = spinlock_acquire(&queue->lock);
    bool empty = queue->head == queue->tail;
    spinlock_release(&queue->lock, ipl);
    return empty;
}

static void tty_output_queue_put(tty_output_queue_t* queue, const uint8_t* src, size_t len) {
    while(len != 0) {
        ipl_t ipl = spinlock_acquire(&queue->lock);
        size_t free = tty_output_queue_free(queue);
        if(free == 0) {
            spinlock_release(&queue->lock, ipl);
            sched_wait_single(&queue->space, UINT64_MAX);
            continue;
        }

        size_t count = free < len ? free : len;
        size_t first = TTY_OUTPUT_QUEUE_SIZE - queue->tail;
        if(first > count) {
            first = count;
        }

        memory_copy(queue->buffer + queue->tail, src, first);
        if(count > first) {
            memory_copy(queue->buffer, src + first, count - first);
        }

        queue->tail = (queue->tail + count) % TTY_OUTPUT_QUEUE_SIZE;
        spinlock_release(&queue->lock, ipl);

        wait_obj_signal(&queue->data_available, 1);
        src += count;
        len -= count;
    }
}

static bool tty_output_queue_try_put(tty_output_queue_t* queue, const uint8_t* src, size_t len) {
    ipl_t ipl = spinlock_acquire(&queue->lock);
    if(tty_output_queue_free(queue) < len) {
        spinlock_release(&queue->lock, ipl);
        return false;
    }

    size_t first = TTY_OUTPUT_QUEUE_SIZE - queue->tail;
    if(first > len) {
        first = len;
    }

    memory_copy(queue->buffer + queue->tail, src, first);
    if(len > first) {
        memory_copy(queue->buffer, src + first, len - first);
    }

    queue->tail = (queue->tail + len) % TTY_OUTPUT_QUEUE_SIZE;
    spinlock_release(&queue->lock, ipl);

    wait_obj_signal(&queue->data_available, 1);
    return true;
}

static size_t tty_output_queue_get(tty_output_queue_t* queue, uint8_t* dst, size_t max) {
    ipl_t ipl = spinlock_acquire(&queue->lock);
    if(queue->head == queue->tail) {
        spinlock_release(&queue->lock, ipl);
        return 0;
    }

    size_t used = tty_output_queue_used(queue);
    size_t count = used < max ? used : max;
    size_t first = TTY_OUTPUT_QUEUE_SIZE - queue->head;
    if(first > count) {
        first = count;
    }

    memory_copy(dst, queue->buffer + queue->head, first);
    if(count > first) {
        memory_copy(dst + first, queue->buffer, count - first);
    }

    queue->head = (queue->head + count) % TTY_OUTPUT_QUEUE_SIZE;
    bool empty = queue->head == queue->tail;
    spinlock_release(&queue->lock, ipl);

    wait_obj_signal(&queue->space, 1);
    if(empty) {
        wait_obj_signal(&queue->drained, 1);
    }
    return count;
}

[[noreturn]] static void tty_output_console_worker() {
    static uint8_t chunk[TTY_OUTPUT_QUEUE_SIZE];

    while(1) {
        size_t count = tty_output_queue_get(&g_console_queue, chunk, sizeof(chunk));
        if(count == 0) {
            console_flush();
            sched_wait_single(&g_console_queue.data_available, UINT64_MAX);
            continue;
        }

        console_write(g_console_index, (const char*) chunk, count);
    }
}

[[noreturn]] static void tty_output_serial_worker() {
    uint8_t chunk[TTY_OUTPUT_CHUNK_SIZE];

    while(1) {
        size_t count = tty_output_queue_get(&g_serial_queue, chunk, sizeof(chunk));
        if(count == 0) {
            sched_wait_single(&g_serial_queue.data_available, UINT64_MAX);
            continue;
        }

        if(g_serial_write != nullptr) {
            g_serial_write(chunk, count);
        }
    }
}

void tty_output_init(tty_output_serial_write_t serial_write, tty_output_serial_flush_t serial_flush) {
    if(g_output_initialized) {
        return;
    }
    g_output_initialized = true;

    g_serial_write = serial_write;
    g_serial_flush = serial_flush;
    tty_output_set_framebuffer(0);

    thread_t* console_thread = sched_arch_create_kernel_thread((virt_addr_t) tty_output_console_worker);
    if(console_thread != nullptr) {
        sched_thread_schedule(console_thread);
    }

    thread_t* serial_thread = sched_arch_create_kernel_thread((virt_addr_t) tty_output_serial_worker);
    if(serial_thread != nullptr) {
        sched_thread_schedule(serial_thread);
    }
}

bool tty_output_set_framebuffer(size_t index) {
    size_t cols, rows;
    if(!console_get_dimensions(index, &cols, &rows)) {
        return false;
    }

    g_console_index = index;
    return true;
}

size_t tty_output_get_framebuffer_index(void) {
    return g_console_index;
}

bool tty_output_get_dimensions(size_t* cols, size_t* rows) {
    return console_get_dimensions(g_console_index, cols, rows);
}

void tty_output_write(const void* data, size_t len) {
    if(data == nullptr || len == 0) {
        return;
    }

    const uint8_t* bytes = (const uint8_t*) data;
    tty_output_queue_put(&g_serial_queue, bytes, len);
    tty_output_queue_put(&g_console_queue, bytes, len);
}

bool tty_output_try_write(const void* data, size_t len) {
    if(data == nullptr || len == 0) {
        return true;
    }

    const uint8_t* bytes = (const uint8_t*) data;
    bool queued_serial = tty_output_queue_try_put(&g_serial_queue, bytes, len);
    bool queued_console = tty_output_queue_try_put(&g_console_queue, bytes, len);
    return queued_serial && queued_console;
}

void tty_output_flush(void) {
    while(!tty_output_queue_empty(&g_serial_queue)) {
        sched_wait_single(&g_serial_queue.drained, 1);
    }

    if(g_serial_flush != nullptr) {
        g_serial_flush();
    }
}
