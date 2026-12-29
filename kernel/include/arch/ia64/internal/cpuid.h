#pragma once
#include <stdint.h>

typedef enum : uint64_t {
    ARCH_CPUID_VENDOR_STRING_1 = 0x0,
    ARCH_CPUID_VENDOR_STRING_2 = 0x1,

    ARCH_CPUID_VERSION_INFO = 0x3
} arch_cpuid_leaf_t;

/**
 * @brief Returns a value from the CPUID field
 */
[[nodiscard]] uint64_t arch_cpuid(arch_cpuid_leaf_t leaf);

/**
 * @brief Gets the CPU vendor string, which is a 16-character ASCII string that identifies the CPU manufacturer
 * @return A pointer to a null-terminated string containing the CPU vendor
 */
[[nodiscard]] const char* arch_cpuid_get_vendor_string();

/**
 * @brief Gets the CPU name string, Not given by the processor
 * @return A pointer to a null-terminated string containing the CPU name
 */
[[nodiscard]] const char* arch_cpuid_get_name_string();
