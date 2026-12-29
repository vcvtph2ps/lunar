
OUTPUT_FORMAT(elf64-ia64-little)
ENTRY(kernel_entry)

PHDRS
{
    text PT_LOAD;
    rodata PT_LOAD;
    data PT_LOAD;
    unwind 0x70000001;   /* PT_IA_64_UNWIND */
}

SECTIONS
{
    . = 0xffffffff80000000;
    kernel_start = .;

    . = ALIGN(CONSTANT(MAXPAGESIZE));

    text_start = .;
    .text : {
        *(.text .text.*)
    } :text
    text_end = .;

    . = ALIGN(CONSTANT(MAXPAGESIZE));

    rodata_start = .;
    .rodata : {
        *(.rodata .rodata.*)
        *(.srodata .srodata.*)
        . = ALIGN(8);
        __ksymtab_start = .;
        KEEP(*(.ksymtab))
        __ksymtab_end = .;
    } :rodata
    rodata_end = .;

    .note.gnu.build-id : {
        *(.note.gnu.build-id)
    } :rodata

    .IA_64.unwind_info : {
        KEEP(*(.IA_64.unwind_info .IA_64.unwind_info.*))
    } :rodata

    . = ALIGN(8);
    .IA_64.unwind : {
        __unwind_start = .;
        KEEP(*(.IA_64.unwind .IA_64.unwind.*))
        __unwind_end = .;
    } :rodata :unwind

    prekernel_boot_info_start = .;
    prekernel_boot_info : {
        *(prekernel_boot_info prekernel_boot_info.*)
        *(.prekernel_boot_info .prekernel_boot_info.*)
    } :rodata
    prekernel_boot_info_end = .;

    . = ALIGN(CONSTANT(MAXPAGESIZE));

    data_start = .;
    .data : {
        *(.data .data.*)
        . = ALIGN(8);
        *(.sdata .sdata.*)
    } :data

    PROVIDE(__global_pointer$ = . + 0x800);

    .bss : {
        *(.sbss .sbss.*)
        *(.bss .bss.*)
        *(COMMON)
    } :data
    data_end = .;
    kernel_end = .;

    /DISCARD/ : {
        *(.eh_frame*)
        *(.note .note.*)
    }
}
