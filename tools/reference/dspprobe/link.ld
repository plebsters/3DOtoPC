ENTRY(_aif)
SECTIONS
{
    . = 0;
    .aifhdr : { KEEP(*(.aifhdr)) }
    .text   : { *(.text*) *(.rodata*) *(.data*) *(.bss*) *(COMMON) }
    . = ALIGN(4);
    __load_end = .;
    /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.ARM.attributes) *(.comment) }
}
__ro_size = __load_end;
