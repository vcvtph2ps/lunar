#pragma once
// NOLINTBEGIN

#define IA64_ROUTINE(...) ia64_routine __VA_ARGS__
#define IA64_END_ROUTINE(...) ia64_end_routine __VA_ARGS__
#define IA64_EXPORT_ROUTINE(...) ia64_export_routine __VA_ARGS__

.macro ia64_routine name, align=16, global=1
    .section .text, "ax"
    .balign \align
    .explicit
.if \global
    .globl \name
.endif
    .type \name, @function
    .proc \name
\name:
.endm

.macro ia64_end_routine name
    .endp \name
    .size \name, . - \name
.endm

.macro ia64_spill_gr base, reg
    st8.spill [\base] = \reg, 8
    ;;
.endm

.macro ia64_fill_gr base, reg
    ld8.fill \reg = [\base], 8
    ;;
.endm

.macro ia64_spill_fr base, reg
    stf.spill [\base] = \reg, 16
    ;;
.endm

.macro ia64_fill_fr base, reg
    ldf.fill \reg = [\base], 16
    ;;
.endm

// C function pointers are plabels, and not just a function address (unlike every other abi ever)
// anything that needs the actual function address reads it from here
.macro ia64_export_routine symbol, start, end
    .pushsection .rodata, "a"
    .balign 8
    .globl \symbol\()_code
    .type \symbol\()_code, @object
    .size \symbol\()_code, 8
\symbol\()_code:
    .quad \start
.ifnb \end
    .globl \symbol\()_size
    .type \symbol\()_size, @object
    .size \symbol\()_size, 8
\symbol\()_size:
    .quad \end - \start
.endif
    .popsection
.endm

// NOLINTEND
