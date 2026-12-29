#include <arch/ia64/internal/asm_defs.h>
#include <arch/ia64/internal/asm_macros.h>
#include <arch/ia64/internal/asm_offsets.h>

// @in r16 = faulting VA
// @in r18 = current table physical
// @in r28 = IA64_PTE_INDEX_MASK
// @out r21 = software PTE
// @out r22 = log2(page size), then
// @note falls through to .Linstall, or branches to .Lnot_present
.macro TLB_WALK shift, leaf
    shr.u r19 = r16, \shift
    ;;
    and r19 = r19, r28
    ;;
    shladd r20 = r19, IA64_PTE_SIZE_SHIFT, r18
    ;;
    ld8 r21 = [r20]
    ;;
    tbit.nz p8, p9 = r21, IA64_PTE_PRESENT_BIT
(p9) br.cond.sptk.few .Lnot_present
    .if \leaf
        mov r22 = \shift
        br.cond.sptk.few .Linstall
    .else
        tbit.nz p10, p11 = r21, IA64_PTE_LARGE_BIT
        ;;
    (p10) mov r22 = \shift
    (p10) br.cond.sptk.few .Lsplit_leaf
        movl r20 = IA64_PTE_ADDR_MASK
        ;;
        and r18 = r21, r20
    .endif
.endm

IA64_ROUTINE(ia64_soft_tlb_refill, 4096)
.Lrefill_code:
    /// Interruption clears PSR.bn, the kernel runs in bank 1, so GR16-GR31 are scratch
    mov r31 = pr
    ;;
    /// Disable data translation, PSR.ic is already clear on entry
    rsm IA64_PSR_DT
    ;;
    srlz.d
    ;;

    mov r16 = cr.ifa
    mov r17 = cr.isr
    ;;
    /// ar.k7 holds the physical address of this CPU's cpu_local struct
    mov r18 = ar.k7
    ;;
    adds r19 = CPU_LOCAL_OFF_CURRENT_PAGE_TABLE_ROOT, r18
    ;;
    ld8 r18 = [r19]
    mov r28 = IA64_PTE_INDEX_MASK
    ;;
    cmp.eq p12, p0 = r18, r0
(p12) br.cond.sptk.few .Lnot_present

    TLB_WALK 61, 0
    TLB_WALK 39, 0
    TLB_WALK 30, 0
    TLB_WALK 21, 0
    TLB_WALK 12, 1

.Lsplit_leaf:
    /// Itanium supports 4K/8K/16K/64K/256K/1M/4M..., we use 4K/2M/1G, so we split oversized leaves into 4K pages.

    /// r21 = page table leaf, r22 = page shift
    mov r20 = 1
    ;;
    shl r20 = r20, r22
    ;;
    adds r20 = -1, r20
    movl r19 = IA64_PAGE_MASK_4K
    ;;
    and r20 = r20, r19
    ;;
    and r20 = r16, r20
    ;;
    or r21 = r21, r20
    // ps = 4k
    mov r22 = IA64_PAGE_SHIFT_4K
    br.cond.sptk.few .Linstall

.Lnot_present:
    // Jump to the page fault path, cr.ifa/isr/iip/ipsr are still valid
    ssm IA64_PSR_DT
    ;;
    srlz.d
    ;;
    mov pr = r31, -1
    mov r31 = 0x5000 // IA64_VECTOR_PAGE_NOT_PRESENT
    br.cond.sptk.many ia64_interrupt_entry

.Linstall:
    // @todo: do we need this?
    // Strip the software ig region
    movl r20 = IA64_PTE_INSERT_MASK
    ;;
    and r21 = r21, r20
    ;;
    mov cr.ifa = r16
    ;;
    // ITIR.ps = log2(page size)
    shl r22 = r22, IA64_ITIR_PS_SHIFT
    ;;
    mov cr.itir = r22
    ;;
    srlz.d
    ;;
    // ISR.x is set for an instruction fetch
    tbit.nz p6, p7 = r17, IA64_ISR_X_BIT
    ;;
(p6) itc.i r21
    ;;
(p7) itc.d r21
    ;;
    srlz.i
    ;;
    srlz.d
    ;;
    mov pr = r31, -1
    ;;
    /// rfi reloads PSR from IPSR, restoring bank 1 and translation state
    rfi
    ;;

    IA64_END_ROUTINE(ia64_soft_tlb_refill)

    .if (. - ia64_soft_tlb_refill) >= 0x400
    .error "ia64_soft_tlb_refill must be smaller than 0x400 bytes"
    .endif


    IA64_EXPORT_ROUTINE(g_ia64_soft_tlb_refill, .Lrefill_code)

    .section .note.GNU-stack, "", %progbits
