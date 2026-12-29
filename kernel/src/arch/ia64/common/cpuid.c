#include <arch/ia64/internal/cpuid.h>
#include <lib/string.h>
#include <stdint.h>

[[nodiscard]] uint64_t arch_cpuid(arch_cpuid_leaf_t leaf) {
    uint64_t r;
    __asm__ __volatile__("mov %0=cpuid[%1]" : "=r"(r) : "r"(leaf));
    return r;
}

[[nodiscard]] const char* arch_cpuid_get_vendor_string() {
    static char vendor[17] = { 0 };
    uint64_t string_1 = arch_cpuid(ARCH_CPUID_VENDOR_STRING_1);
    uint64_t string_2 = arch_cpuid(ARCH_CPUID_VENDOR_STRING_2);
    memory_copy(&vendor[0], &string_1, 8);
    memory_copy(&vendor[8], &string_2, 8);
    vendor[16] = '\0';
    return vendor;
}

[[nodiscard]] const char* arch_cpuid_get_name_string() {
    uint64_t ver = arch_cpuid(ARCH_CPUID_VERSION_INFO);
    uint8_t family = (uint8_t) ((ver >> 24) & 0xff);
    uint8_t model = (uint8_t) ((ver >> 16) & 0xff);
    uint8_t revision = (uint8_t) ((ver >> 8) & 0xff);

    switch(family) {
        case 0x07: return "Itanium (Merced)";

        case 0x1f:
            switch(model) {
                case 0: return "Itanium 2 (McKinley)";
                case 1: return "Itanium 2 (Madison/Deerfield)";
                case 2: return "Itanium 2 (Madison 9M/Fanwood)";
            }
            break;

        case 0x20:
            switch(model) {
                case 0: return "Itanium 2 9000 (Montecito)";
                case 1: return "Itanium 9100 (Montvale)";
                case 2: return "Itanium 9300 (Tukwila)";
            }
            break;

        case 0x21:
            if(model == 0) {
                if(revision == 4)
                    return "Itanium 9500 (Poulson)";
                if(revision == 5)
                    return "Itanium 9700 (Kittson)";
                return "Itanium 9500/9700 (Poulson/Kittson)";
            }
            break;
    }

    return "Unknown CPU :(";
}
