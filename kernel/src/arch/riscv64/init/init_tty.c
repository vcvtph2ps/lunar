#include <arch/riscv64/hardware/sbi.h>
#include <common/arch.h>
#include <common/fs/devfs.h>
#include <common/fs/vfs.h>
#include <common/hardware/uart16550.h>
#include <common/init.h>
#include <common/log.h>
#include <common/userspace/tty.h>
#include <common/userspace/tty_output.h>

static void tty_serial_write(const void* data, size_t len) {
    const char* s = (const char*) data;
    if(g_uart16550_default != nullptr) {
        uart16550_send_str(g_uart16550_default, s, len);
        return;
    }

    for(size_t i = 0; i < len; i++) {
        arch_sbi_console_putchar(s[i]);
    }
}

static void tty_serial_flush(void) {
    uart16550_flush(g_uart16550_default);
}

static void tty_uart_write(void* ctx, uint8_t c) {
    (void) ctx;
    tty_output_try_write(&c, 1);
}

static void tty_uart_write_bulk(void* ctx, const uint8_t* buffer, size_t count) {
    (void) ctx;
    tty_output_write(buffer, count);
}

static void tty_uart_flush(void* ctx) {
    (void) ctx;
    tty_output_flush();
}

void init_stage_tty(uint32_t core_id) {
    if(!INIT_CORE_IS_BSP(core_id)) {
        return;
    }

    tty_output_init(tty_serial_write, tty_serial_flush);

    tty_t* tty = tty_create();
    tty_set_default(tty);

    if(g_uart16550_default != nullptr) {
        g_uart16550_default->recv_ctx = tty;
        g_uart16550_default->on_recv = tty_recv_generic;
    }

    tty->write_ctx = nullptr;
    tty->on_write = tty_uart_write;
    tty->on_write_bulk = tty_uart_write_bulk;

    tty->flush_ctx = nullptr;
    tty->on_flush = tty_uart_flush;

    vfs_result_t result = devfs_bind("tty", (devfs_device_info_t) { .type = VFS_NODE_TYPE_CHAR_DEVICE, .major = 5, .minor = 0 }, &g_tty_devfs_ops, tty);
    if(result != VFS_RESULT_OK) {
        arch_panic("init_tty: failed to bind /dev/tty (%d)\n", result);
    }

    LOG_OKAY("tty: bound /dev/tty\n");
}
