#pragma once
#include <stdbool.h>
#include <stddef.h>

/// @brief Creates one console terminal per framebuffer and registers a log sink
void console_init(void);

/// @brief Renders text on one console
bool console_write(size_t framebuffer_index, const char* data, size_t len);

/// @brief Queries the text dimensions of one console
bool console_get_dimensions(size_t framebuffer_index, size_t* cols, size_t* rows);

/// @brief Flushes all consoles
void console_flush(void);
