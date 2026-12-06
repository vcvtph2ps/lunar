#pragma once

#include <stddef.h>
#include <stdint.h>

// NOLINTBEGIN

/// @brief Magic identifying a Lunar driver metadata record
#define DRIVER_METADATA_MAGIC 0x6c647276u // "ldrv"

/// @brief Version of the metadata record
#define DRIVER_METADATA_VERSION 1u

/// @brief name of the elf note carrying the metadata
#define DRIVER_METADATA_NOTE_NAME "Lunar"

#define DRIVER_METADATA_NAME_MAX 64
#define DRIVER_METADATA_VERSION_MAX 32
#define DRIVER_METADATA_AUTHORS_MAX 128
#define DRIVER_METADATA_LICENSE_MAX 64
#define DRIVER_METADATA_KERNEL_VERSION_MAX 64
#define DRIVER_METADATA_NOTE_NAME_MAX 8

typedef struct {
    uint32_t magic;
    uint16_t metadata_version;
    uint16_t reserved;

    char name[64];
    char version[32];
    char authors[128];
    char license[64];

    char kernel_version[64];
} driver_metadata_t;

typedef struct {
    uint32_t name_size;
    uint32_t descriptor_size;
    uint32_t type;
} driver_metadata_note_header_t;

typedef struct {
    driver_metadata_note_header_t header;
    char note_name[DRIVER_METADATA_NOTE_NAME_MAX];
    driver_metadata_t metadata;
} driver_metadata_note_t;

static_assert(sizeof(driver_metadata_t) % 4 == 0, "driver metadata descriptor must be 4 byte aligned");
static_assert(offsetof(driver_metadata_note_t, metadata) == sizeof(driver_metadata_note_header_t) + sizeof(((driver_metadata_note_t*) 0)->note_name), "driver metadata note has an unexpected layout");

/**
 * @brief Embeds driver metadata into the elf binary
 * @param driver_name Human readable driver name
 * @param driver_version Driver version string
 * @param driver_authors Driver author(s)
 * @param driver_license Driver license (as a standard SPDX tag)
 * @param driver_kernel_version Kernel version the driver was built against
 */
#define LUNAR_DRIVER_METADATA(driver_name, driver_version, driver_authors, driver_license, driver_kernel_version)                                      \
    __attribute__((used, section(".note.lunar.driver"), aligned(4))) static const driver_metadata_note_t g_lunar_driver_metadata = {                 \
        .header = {                                                                                                                                \
            .name_size = sizeof(DRIVER_METADATA_NOTE_NAME),                                                                                        \
            .descriptor_size = sizeof(driver_metadata_t),                                                                                          \
            .type = DRIVER_METADATA_MAGIC,                                                                                                     \
        },                                                                                                                                         \
        .note_name = DRIVER_METADATA_NOTE_NAME,                                                                                                    \
        .metadata = {                                                                                                                              \
            .magic = DRIVER_METADATA_MAGIC,                                                                                                        \
            .metadata_version = DRIVER_METADATA_VERSION,                                                                                           \
            .name = driver_name,                                                                                                                   \
            .version = driver_version,                                                                                                             \
            .authors = driver_authors,                                                                                                             \
            .license = driver_license,                                                                                                             \
            .kernel_version = driver_kernel_version,                                                                                               \
        },                                                                                                                                         \
    }

// NOLINTEND
