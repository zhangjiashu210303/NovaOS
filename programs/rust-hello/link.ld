/* NVP images are loaded at an arbitrary 16-byte aligned address chosen by the
 * kernel heap, and the format carries no relocation table.  The image must
 * therefore be fully position independent: link at 0 so every symbol is an
 * offset, and keep all code/data access RIP-relative. */
ENTRY(nvp_main)

SECTIONS
{
    . = 0;
    .text : ALIGN(16)
    {
        _nvp_image_start = .;
        KEEP(*(.text.nvp_main))
        *(.text*)
    }
    .rodata : ALIGN(16)
    {
        *(.rodata*)
        *(.data.rel.ro*)
    }
    .data : ALIGN(16)
    {
        *(.data*)
    }
    .bss : ALIGN(16)
    {
        *(.bss*)
        *(COMMON)
    }
    _nvp_end = .;
    /DISCARD/ :
    {
        *(.eh_frame*)
        *(.comment*)
        *(.note*)
        *(.llvm_addrsig*)
    }
}
