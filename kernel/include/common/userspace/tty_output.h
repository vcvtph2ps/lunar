#pragma once
#include <stdbool.h>
#include <stddef.h>

typedef void (*tty_output_serial_write_t)(const void* data, size_t len);
typedef void (*tty_output_serial_flush_t)(void);

/// @brief Start console and serial output workers
/// @note Defaults to console 0 by default
void tty_output_init(tty_output_serial_write_t serial_write, tty_output_serial_flush_t serial_flush);

/// @brief Pins tty output to one of the initialized consoles
bool tty_output_set_framebuffer(size_t index);

/// @brief Returns the console index the tty is pinned to
size_t tty_output_get_framebuffer_index(void);

/// @brief Queries the pinned console's text dimensions
bool tty_output_get_dimensions(size_t* cols, size_t* rows);

/**
 * @brief Queues bytes for both output workers
 * @note The buffer is copied, and may be reused after the call
 * @note May block if a sink's queue is full
 */
void tty_output_write(const void* data, size_t len);

/**
 * @brief Best effort queue for contexts that cannot sleep
 * @return True if the bytes were enqueued for both sinks
 */
bool tty_output_try_write(const void* data, size_t len);

/// @brief Waits until the serial queue has drained and the serial device is idle
void tty_output_flush(void);
