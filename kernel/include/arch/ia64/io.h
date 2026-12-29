#pragma once
#include <stdint.h>

#define ARCH_IO_PORT_IO_SUPPORTED 1

static inline void arch_io_wait() {}

static inline void arch_io_mem_write_u8(uintptr_t addr, uint8_t value) {
    asm volatile("mf\n\tst1 [%0] = %1\n\tmf.a" : : "r"(addr), "r"(value) : "memory");
}
static inline void arch_io_mem_write_u16(uintptr_t addr, uint16_t value) {
    asm volatile("mf\n\tst2 [%0] = %1\n\tmf.a" : : "r"(addr), "r"(value) : "memory");
}
static inline void arch_io_mem_write_u32(uintptr_t addr, uint32_t value) {
    asm volatile("mf\n\tst4 [%0] = %1\n\tmf.a" : : "r"(addr), "r"(value) : "memory");
}
static inline void arch_io_mem_write_u64(uintptr_t addr, uint64_t value) {
    asm volatile("mf\n\tst8 [%0] = %1\n\tmf.a" : : "r"(addr), "r"(value) : "memory");
}

[[nodiscard]] static inline uint8_t arch_io_mem_read_u8(uintptr_t addr) {
    uint64_t ret;
    asm volatile("mf\n\tld1 %0 = [%1]\n\tmf.a" : "=r"(ret) : "r"(addr) : "memory");
    return (uint8_t) ret;
}
[[nodiscard]] static inline uint16_t arch_io_mem_read_u16(uintptr_t addr) {
    uint64_t ret;
    asm volatile("mf\n\tld2 %0 = [%1]\n\tmf.a" : "=r"(ret) : "r"(addr) : "memory");
    return (uint16_t) ret;
}
[[nodiscard]] static inline uint32_t arch_io_mem_read_u32(uintptr_t addr) {
    uint64_t ret;
    asm volatile("mf\n\tld4 %0 = [%1]\n\tmf.a" : "=r"(ret) : "r"(addr) : "memory");
    return (uint32_t) ret;
}
[[nodiscard]] static inline uint64_t arch_io_mem_read_u64(uintptr_t addr) {
    uint64_t ret;
    asm volatile("mf\n\tld8 %0 = [%1]\n\tmf.a" : "=r"(ret) : "r"(addr) : "memory");
    return ret;
}

extern uintptr_t g_arch_io_port_base;

static inline uintptr_t arch_io_port_addr(uint16_t port) {
    return g_arch_io_port_base + (((uintptr_t) (port >> 2) << 12) | (port & 0xfff));
}


static inline void arch_io_port_write_u8(uint16_t port, uint8_t value) {
    arch_io_mem_write_u8(arch_io_port_addr(port), value);
}

static inline void arch_io_port_write_u16(uint16_t port, uint16_t value) {
    arch_io_mem_write_u16(arch_io_port_addr(port), value);
}

static inline void arch_io_port_write_u32(uint16_t port, uint32_t value) {
    arch_io_mem_write_u32(arch_io_port_addr(port), value);
}

static inline uint8_t arch_io_port_read_u8(uint16_t port) {
    return arch_io_mem_read_u8(arch_io_port_addr(port));
}

static inline uint16_t arch_io_port_read_u16(uint16_t port) {
    return arch_io_mem_read_u16(arch_io_port_addr(port));
}

static inline uint32_t arch_io_port_read_u32(uint16_t port) {
    return arch_io_mem_read_u32(arch_io_port_addr(port));
}
