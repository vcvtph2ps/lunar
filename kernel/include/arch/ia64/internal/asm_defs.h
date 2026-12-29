#pragma once
// NOLINTBEGIN

#define IA64_PAGE_SHIFT_4K 12
#define IA64_PAGE_SHIFT_64K 16
#define IA64_PAGE_SIZE_4K (1 << IA64_PAGE_SHIFT_4K)
#define IA64_PAGE_SIZE_64K (1 << IA64_PAGE_SHIFT_64K)
#define IA64_PAGE_MASK_4K (~(IA64_PAGE_SIZE_4K - 1))
#define IA64_PTE_INDEX_WIDTH 9
#define IA64_PTE_INDEX_MASK ((1 << IA64_PTE_INDEX_WIDTH) - 1)
#define IA64_PTE_SIZE_SHIFT 3 // log2(sizeof(pte entry))

// PSR bits
#define IA64_PSR_IC_BIT 13 // interruption collection
#define IA64_PSR_I_BIT 14 // external interrupt enable
#define IA64_PSR_DT_BIT 17 // data translation
#define IA64_PSR_RT_BIT 27 // RSE translation
#define IA64_PSR_CPL_SHIFT 32 // bits 33:32, current privilege level
#define IA64_PSR_CPL_WIDTH 2
#define IA64_PSR_CPL_MASK (0x3ULL << IA64_PSR_CPL_SHIFT)
#define IA64_PSR_IT_BIT 36 // instruction translation (rfi-only)
#define IA64_PSR_BN_BIT 44 // register bank

// PSR bit masks
#define IA64_PSR_IC (1ULL << IA64_PSR_IC_BIT)
#define IA64_PSR_I (1ULL << IA64_PSR_I_BIT)
#define IA64_PSR_DT (1ULL << IA64_PSR_DT_BIT)
#define IA64_PSR_RT (1ULL << IA64_PSR_RT_BIT)
#define IA64_PSR_IT (1ULL << IA64_PSR_IT_BIT)
#define IA64_PSR_BN (1ULL << IA64_PSR_BN_BIT)

#define IA64_CPL_KERNEL 0u
#define IA64_CPL_USER 3u

// Restart instruction slot on interruption
#define IA64_IPSR_RI_SHIFT 41
#define IA64_IPSR_RI_MASK (0x3ULL << IA64_IPSR_RI_SHIFT)

// ISR fields
#define IA64_ISR_X_BIT 32 // instruction fetch
#define IA64_ISR_W_BIT 33 // write
#define IA64_ISR_W (1ULL << IA64_ISR_W_BIT)

// RSC fields
#define IA64_RSC_PL_SHIFT 2
// RSC.loadrs byte count {29:16} reloaded from the backing store by loadrs
#define IA64_RSC_LOADRS_SHIFT 16

// Region register fields
// @note `mov rr[reg]` selects the register from reg{63:61}
#define IA64_RR_REGION_SHIFT 61
#define IA64_RR_PS_SHIFT 2
#define IA64_RR_RID_SHIFT 8

// Region IDs used by the kernel's address space layout
#define IA64_RID_BASE 0x1000
#define IA64_RR_RID_STEP (1 << IA64_RR_RID_SHIFT)
#define IA64_RR_DEFAULT ((IA64_RID_BASE << IA64_RR_RID_SHIFT) | (IA64_PAGE_SHIFT_4K << IA64_RR_PS_SHIFT))

// cr.lid fields
#define IA64_LID_ID_SHIFT 24
#define IA64_LID_ID_MASK 0xff
#define IA64_LID_ID_FIELD_MASK (IA64_LID_ID_MASK << IA64_LID_ID_SHIFT)
#define IA64_LID_EID_SHIFT 16
#define IA64_LID_EID_MASK 0xff
#define IA64_LID_EID_FIELD_MASK (IA64_LID_EID_MASK << IA64_LID_EID_SHIFT)
#define IA64_LID_KEY_EID_SHIFT 8

// @note ITIR.ps is the log2 page size
#define IA64_ITIR_PS_SHIFT 2
#define IA64_ITIR_PS_64K (IA64_PAGE_SHIFT_64K << IA64_ITIR_PS_SHIFT)

// cr.pta
#define IA64_PTA_SIZE_SHIFT 2
#define IA64_PTA_SIZE_MIN 15 // 32 KiB
#define IA64_PTA_DEFAULT (IA64_PTA_SIZE_MIN << IA64_PTA_SIZE_SHIFT)

// cr.dcr
#define IA64_DCR_DM (1ULL << 8) // defer TLB miss faults
#define IA64_DCR_DP (1ULL << 9) // defer page-not-present faults
#define IA64_DCR_DK (1ULL << 10) // defer key miss faults
#define IA64_DCR_DX (1ULL << 11) // defer key permission faults
#define IA64_DCR_DR (1ULL << 12) // defer access rights faults
#define IA64_DCR_DA (1ULL << 13) // defer access bit faults
#define IA64_DCR_DD (1ULL << 14) // defer debug faults
#define IA64_DCR_DEFER_SPECULATION (IA64_DCR_DM | IA64_DCR_DP | IA64_DCR_DK | IA64_DCR_DX | IA64_DCR_DR | IA64_DCR_DA | IA64_DCR_DD)

// PTE fields
#define IA64_PTE_PRESENT_BIT 0
#define IA64_PTE_LARGE_BIT 63
#define IA64_PTE_INSERT_MASK 0x001FFFFFFFFFFFFF
#define IA64_PTE_ADDR_MASK (0x0003FFFFFFFFF000)

// Initial ar.fpsr
#define IA64_FPSR_INITIAL 0x9804C0270033F

// NOLINTEND
