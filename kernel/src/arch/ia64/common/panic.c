#include <arch/ia64/cpu_local.h>
#include <arch/ia64/interrupts/interrupt.h>
#include <common/arch.h>
#include <common/interrupts/ipi.h>
#include <common/log.h>
#include <lib/helpers.h>
#include <lib/ksym.h>
#include <memory/vmk.h>
#include <stdarg.h>

extern vma_address_space_t* g_vmk_global_address_space;
ATOMIC uint32_t g_panicking_core = 0xffffffff;

[[gnu::always_inline]] static inline void panic_begin() {
    (void) arch_interrupt_disable();
    arch_memory_fence(ARCH_MEMORY_FENCE_FULL);

    uint32_t core_id = CPU_LOCAL_READ(core_id);
    uint32_t old_value = ATOMIC_XCHG(&g_panicking_core, core_id, ATOMIC_SEQ_CST);

    if(old_value == core_id) {
        log_print_lockless(LOG_LEVEL_FAIL, "Kernel panic on core: %d (recursive panic)\n", core_id);
        arch_shutdown_cpu();
    }

    if(old_value != 0xffffffff) {
        arch_shutdown_cpu();
    }

    // @note: We drop to IPL_PASSIVE so we can grab any kind of lock, it doesn't matter anyway the kernel panicked
    CPU_LOCAL_WRITE(ipl.current, (uint32_t) IPL_PASSIVE);

    ipi_broadcast_panic();

    uint64_t apic_id = arch_get_core_id();
    log_print_lockless(LOG_LEVEL_FAIL, "Kernel panic on core: %ld\n", apic_id);
}

[[gnu::always_inline, noreturn]] static inline void panic_end() {
    log_print_lockless(LOG_LEVEL_FAIL, "\n\nmrrp mrrp meow meow mrrp. oops\n\n");
    log_print_lockless(LOG_LEVEL_FAIL, "                   _ |\\_\n");
    log_print_lockless(LOG_LEVEL_FAIL, "                   \\` ..\\\n");
    log_print_lockless(LOG_LEVEL_FAIL, "              __,.-\" =__Y=\n");
    log_print_lockless(LOG_LEVEL_FAIL, "            .\"        )\n");
    log_print_lockless(LOG_LEVEL_FAIL, "      _    /   ,    \\/\\_\n");
    log_print_lockless(LOG_LEVEL_FAIL, "     ((____|    )_-\\ \\_-\\`\n");
    log_print_lockless(LOG_LEVEL_FAIL, "     `-----'`-----` `--`\n");

    arch_shutdown_cpu();
}

[[noreturn]] void arch_panic(const char* fmt, ...) {
    panic_begin();

    log_print_lockless(LOG_LEVEL_FAIL, "Message: ");
    va_list args;
    va_start(args, fmt);
    log_vprint_lockless(LOG_LEVEL_FAIL, fmt, args);
    va_end(args);

    panic_end();
}


static inline const char* interrupt_name(uint32_t vector) {
    switch(vector) {
        case 0x0000: return "VHPT Translation vector";
        case 0x0400: return "Instruction TLB vector";
        case 0x0800: return "Data TLB vector";
        case 0x0c00: return "Alternate Instruction TLB vector";
        case 0x1000: return "Alternate Data TLB vector";
        case 0x1400: return "Data Nested TLB vector";
        case 0x1800: return "Instruction Key Miss vector";
        case 0x1c00: return "Data Key Miss vector";
        case 0x2000: return "Dirty-Bit vector";
        case 0x2400: return "Instruction Access-Bit vector";
        case 0x2800: return "Data Access-Bit vector";
        case 0x2c00: return "Break Instruction vector";
        case 0x3000: return "External Interrupt vector";
        case 0x3400: return "Virtual External Interrupt vector";
        case 0x5000: return "Page Not Present vector";
        case 0x5100: return "Key Permission vector";
        case 0x5200: return "Instruction Access Rights vector";
        case 0x5300: return "Data Access Rights vector";
        case 0x5400: return "General Exception vector";
        case 0x5500: return "Disabled FP-Register vector";
        case 0x5600: return "NaT Consumption vector";
        case 0x5700: return "Speculation vector";
        case 0x5800: return "Reserved for software use";
        case 0x5900: return "Debug vector";
        case 0x5a00: return "Unaligned Reference vector";
        case 0x5b00: return "Unsupported Data Reference vector";
        case 0x5c00: return "Floating point Fault vector";
        case 0x5d00: return "Floating point Trap vector";
        case 0x5e00: return "Lower-Privilege Transfer Trap vector";
        case 0x5f00: return "Taken Branch Trap vector";
        case 0x6000: return "Single Step Trap vector";
        case 0x6100: return "Virtualization vector";
        case 0x6900: return "IA-32 Exception vector";
        case 0x6a00: return "IA-32 Intercept vector";
        case 0x6b00: return "IA-32 Interrupt vector";
        default:     return "Reserved";
    }
}

[[noreturn]] void arch_panic_int(arch_interrupt_frame_t* frame) {
    panic_begin();

    log_print_lockless(LOG_LEVEL_FAIL, "Unhandled interruption %s (0x%lx)\n", interrupt_name(frame->vector), frame->vector);
    log_print_lockless(LOG_LEVEL_FAIL, "  iip=0x%016lx ipsr=0x%016lx iipa=0x%016lx\n", frame->regs.control.iip, frame->regs.control.ipsr, frame->regs.control.iipa);
    log_print_lockless(LOG_LEVEL_FAIL, "  isr=0x%016lx ifa=0x%016lx iim=0x%016lx\n", frame->regs.control.isr, frame->regs.control.ifa, frame->regs.control.iim);
    log_print_lockless(LOG_LEVEL_FAIL, "  ccv=0x%016lx pr=0x%016lx frame=0x%016lx\n", frame->ar_ccv, frame->regs.pr, (uint64_t) frame);
    log_print_lockless(LOG_LEVEL_FAIL, "  r1(gp)=0x%016lx r2=0x%016lx r12=0x%016lx r13=0x%016lx b0=0x%016lx\n", frame->regs.r1, frame->regs.r2, frame->regs.r12, frame->regs.r13, frame->regs.b0);
    log_print_lockless(LOG_LEVEL_FAIL, "  r8=0x%016lx r14=0x%016lx r15=0x%016lx r16=0x%016lx r17=0x%016lx\n", frame->regs.r8, frame->regs.r14, frame->regs.r15, frame->r16, frame->r17);
    log_print_lockless(LOG_LEVEL_FAIL, "  bspstore=0x%016lx rsc=0x%016lx pfs=0x%016lx ifs=0x%016lx saved_bsp=0x%016lx\n", frame->regs.ar_bspstore, frame->regs.ar_rsc, frame->regs.ar_pfs, frame->regs.control.ifs, frame->regs.new_rse_size);

    panic_end();
}
