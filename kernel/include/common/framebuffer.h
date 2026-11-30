#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct framebuffer framebuffer_t;

typedef struct {
    void* address;
    size_t width;
    size_t height;
    size_t pitch;
    uint8_t red_position;
    uint8_t red_size;
    uint8_t green_position;
    uint8_t green_size;
    uint8_t blue_position;
    uint8_t blue_size;
} framebuffer_mode_t;

/// @brief Init framebuffers
void framebuffer_init(void);

/// @brief Returns the number of initialized framebuffers
size_t framebuffer_get_count(void);

/// @brief Returns a framebuffer by boot order, or nullptr
framebuffer_t* framebuffer_get(size_t index);

/// @brief Queries the mode of a framebuffer
bool framebuffer_get_mode(framebuffer_t* framebuffer, framebuffer_mode_t* mode);
