#pragma once
// NOLINTBEGIN

/* Offsets into arch_cpu_local_t */
#define CPU_LOCAL_OFF_SELF 0
#define CPU_LOCAL_OFF_CURRENT_THREAD 8
#define CPU_LOCAL_OFF_SYSCALL_SCRATCH 16
#define CPU_LOCAL_OFF_CURRENT_PAGE_TABLE_ROOT 24
#define CPU_LOCAL_OFF_KERNEL_GP 32
#define CPU_LOCAL_OFF_CURRENT_KERNEL_STACK_TOP 40
#define CPU_LOCAL_OFF_CURRENT_RSE_BASE 48

/* Offsets into ia64_thread_t */
#define IA64_THREAD_OFF_STACK_POINTER 0
#define IA64_THREAD_OFF_SYSCALL_STORAGE 8
#define IA64_THREAD_OFF_KERNEL_STACK_TOP 16
#define IA64_THREAD_OFF_COMMON 24
#define IA64_THREAD_OFF_RSE_BASE 1784

/* Size and field offsets of ia64_ap_boot_t */
#define IA64_AP_BOOT_SIZE 80
#define IA64_AP_BOOT_OFF_LID_KEY 0
#define IA64_AP_BOOT_OFF_CORE_ID 8
#define IA64_AP_BOOT_OFF_STACK_TOP 16
#define IA64_AP_BOOT_OFF_STACK_RBS 24
#define IA64_AP_BOOT_OFF_CPU_LOCAL_VIRT 32
#define IA64_AP_BOOT_OFF_CPU_LOCAL_PHYS 40
#define IA64_AP_BOOT_OFF_IVT_VA 48
#define IA64_AP_BOOT_OFF_IVT_TC 56
#define IA64_AP_BOOT_OFF_ROOT_PA 64
#define IA64_AP_BOOT_OFF_ACK 72

/* psABI reserved 16-byte scratch at [sp, sp+16) */
#define IA64_PSABI_SCRATCH_SIZE 16

/* arch_interrupt_frame_t size and offsets */
#define IA64_FRAME_SIZE 656
#define IA64_FRAME_GR16_OFFSET 352
#define IA64_FRAME_USER_R13_OFFSET 328
#define IA64_FRAME_CCV_OFFSET 304
#define IA64_FRAME_AR_UNAT_OFFSET 200
#define IA64_FRAME_LC_OFFSET 344
#define IA64_FRAME_FORK_RSE_SRC_OFFSET 312
#define IA64_FRAME_RSE_OFFSET 320
#define IA64_FRAME_NEW_RSE_OFFSET 288
#define IA64_FRAME_GR16_FROM_SP (-IA64_FRAME_SIZE + IA64_FRAME_GR16_OFFSET)
#define IA64_FRAME_CCV_FROM_SP (-IA64_FRAME_SIZE + IA64_FRAME_CCV_OFFSET)
#define IA64_FRAME_LC_FROM_SP (-IA64_FRAME_SIZE + IA64_FRAME_LC_OFFSET)
#define IA64_FRAME_FP_OFFSET 480
#define IA64_FRAME_FPSR_OFFSET 640
#define IA64_FRAME_UNAT_SHADOW_OFFSET 648
#define IA64_FRAME_FP_FROM_SP (-IA64_FRAME_SIZE + IA64_FRAME_FP_OFFSET)
#define IA64_FRAME_FPSR_FROM_SP (-IA64_FRAME_SIZE + IA64_FRAME_FPSR_OFFSET)
#define IA64_FRAME_AR_UNAT_FROM_SP (-IA64_FRAME_SIZE + IA64_FRAME_AR_UNAT_OFFSET)
#define IA64_FRAME_R15_FROM_SP (-IA64_FRAME_SIZE + 14 * 8)

/* Context-switch save frame size */
#define IA64_SF_SIZE 144
#define IA64_SF_AR_UNAT_OFFSET 88
#define IA64_SF_CALLER_UNAT_OFFSET 136

// NOLINTEND

#ifndef __ASSEMBLER__

#include <arch/ia64/cpu_local.h>
#include <arch/ia64/internal/ap_boot.h>
#include <arch/ia64/interrupts/interrupt.h>
#include <arch/ia64/sched/thread.h>
#include <stddef.h>

#define ASM_OFFSET_CHECK(constant, type, member) static_assert(offsetof(type, member) == (constant), "asm offset mismatch: " #constant)

ASM_OFFSET_CHECK(CPU_LOCAL_OFF_SELF, arch_cpu_local_t, self);
ASM_OFFSET_CHECK(CPU_LOCAL_OFF_CURRENT_THREAD, arch_cpu_local_t, current_thread);
ASM_OFFSET_CHECK(CPU_LOCAL_OFF_SYSCALL_SCRATCH, arch_cpu_local_t, syscall_scratch);
ASM_OFFSET_CHECK(CPU_LOCAL_OFF_CURRENT_PAGE_TABLE_ROOT, arch_cpu_local_t, current_page_table_root);
ASM_OFFSET_CHECK(CPU_LOCAL_OFF_KERNEL_GP, arch_cpu_local_t, kernel_gp);
ASM_OFFSET_CHECK(CPU_LOCAL_OFF_CURRENT_KERNEL_STACK_TOP, arch_cpu_local_t, current_kernel_stack_top);
ASM_OFFSET_CHECK(CPU_LOCAL_OFF_CURRENT_RSE_BASE, arch_cpu_local_t, current_rse_base);

ASM_OFFSET_CHECK(IA64_THREAD_OFF_STACK_POINTER, ia64_thread_t, stack_pointer);
ASM_OFFSET_CHECK(IA64_THREAD_OFF_SYSCALL_STORAGE, ia64_thread_t, syscall_storage);
ASM_OFFSET_CHECK(IA64_THREAD_OFF_KERNEL_STACK_TOP, ia64_thread_t, kernel_stack_top);
ASM_OFFSET_CHECK(IA64_THREAD_OFF_COMMON, ia64_thread_t, common);
ASM_OFFSET_CHECK(IA64_THREAD_OFF_RSE_BASE, ia64_thread_t, rse_base);

ASM_OFFSET_CHECK(IA64_AP_BOOT_OFF_LID_KEY, arch_ap_boot_t, lid_key);
ASM_OFFSET_CHECK(IA64_AP_BOOT_OFF_CORE_ID, arch_ap_boot_t, core_id);
ASM_OFFSET_CHECK(IA64_AP_BOOT_OFF_STACK_TOP, arch_ap_boot_t, stack_top);
ASM_OFFSET_CHECK(IA64_AP_BOOT_OFF_STACK_RBS, arch_ap_boot_t, stack_rbs);
ASM_OFFSET_CHECK(IA64_AP_BOOT_OFF_CPU_LOCAL_VIRT, arch_ap_boot_t, cpu_local_virt);
ASM_OFFSET_CHECK(IA64_AP_BOOT_OFF_CPU_LOCAL_PHYS, arch_ap_boot_t, cpu_local_phys);
ASM_OFFSET_CHECK(IA64_AP_BOOT_OFF_IVT_VA, arch_ap_boot_t, ivt_va);
ASM_OFFSET_CHECK(IA64_AP_BOOT_OFF_IVT_TC, arch_ap_boot_t, ivt_tc);
ASM_OFFSET_CHECK(IA64_AP_BOOT_OFF_ROOT_PA, arch_ap_boot_t, root_pa);
ASM_OFFSET_CHECK(IA64_AP_BOOT_OFF_ACK, arch_ap_boot_t, ack);
static_assert(sizeof(arch_ap_boot_t) == IA64_AP_BOOT_SIZE, "ap boot size mismatch");

static_assert(sizeof(arch_interrupt_frame_t) == IA64_FRAME_SIZE, "arch_interrupt_frame_t size mismatch");

static_assert(IA64_FRAME_SIZE % 16 == 0, "interrupt frame must be a 16-byte multiple");
ASM_OFFSET_CHECK(IA64_FRAME_GR16_OFFSET, arch_interrupt_frame_t, r16);
ASM_OFFSET_CHECK(IA64_FRAME_USER_R13_OFFSET, arch_interrupt_frame_t, user_r13);
ASM_OFFSET_CHECK(IA64_FRAME_CCV_OFFSET, arch_interrupt_frame_t, ar_ccv);
ASM_OFFSET_CHECK(IA64_FRAME_LC_OFFSET, arch_interrupt_frame_t, ar_lc);
ASM_OFFSET_CHECK(IA64_FRAME_FP_OFFSET, arch_interrupt_frame_t, fp_scratch);
ASM_OFFSET_CHECK(IA64_FRAME_FPSR_OFFSET, arch_interrupt_frame_t, ar_fpsr);
ASM_OFFSET_CHECK(IA64_FRAME_UNAT_SHADOW_OFFSET, arch_interrupt_frame_t, ar_unat_shadow);
ASM_OFFSET_CHECK(IA64_FRAME_AR_UNAT_OFFSET, arch_interrupt_regs_t, ar_unat);
static_assert(offsetof(arch_interrupt_frame_t, fp_scratch) % 16 == 0, "FP save area must be 16-byte aligned");
ASM_OFFSET_CHECK(IA64_FRAME_FORK_RSE_SRC_OFFSET, arch_interrupt_frame_t, fork_rse_src);
ASM_OFFSET_CHECK(IA64_FRAME_RSE_OFFSET, arch_interrupt_frame_t, rse);
ASM_OFFSET_CHECK(IA64_FRAME_NEW_RSE_OFFSET, arch_interrupt_regs_t, new_rse_size);

static_assert(offsetof(arch_interrupt_regs_t, r6) == 5 * sizeof(uint64_t), "arch_interrupt_regs_t r6 position");
static_assert(offsetof(arch_interrupt_regs_t, r15) == 14 * sizeof(uint64_t), "arch_interrupt_regs_t r15 position");
static_assert(offsetof(arch_interrupt_regs_t, control) == 29 * sizeof(uint64_t), "arch_interrupt_regs_t control position");

#undef ASM_OFFSET_CHECK


#endif /* __ASSEMBLER__ */
