/* NVP static-pie image. ENTRY is nvp_start (win64: api ptr in RCX).
 * Code/data MUST link at 0 so mknvp's image (raw[start:] with start=0) keeps
 * rip-relative addressing and the loader's base-relative relocation in sync.
 * ELF metadata (.rela.dyn etc.) is parked AFTER the loadable image: mknvp reads
 * relocations from section headers, so its runtime placement is irrelevant. */
ENTRY(nvp_start)
SECTIONS
{
    . = 0;
    .text : ALIGN(16)
    {
        _nvp_image_start = .;
        KEEP(*(.text.nvp_start))
        *(.text .text.*)
        *(.init .init.*)
    }
    .rodata : ALIGN(16) { *(.rodata .rodata.*) *(.data.rel.ro .data.rel.ro.*) }
    .data : ALIGN(16)  { *(.data .data.*) }
    .got : ALIGN(16)   { *(.got .got.*) }
    .tdata : ALIGN(16) { *(.tdata .tdata.*) }
    .tbss : ALIGN(16)  { *(.tbss .tbss.*) }
    .bss : ALIGN(16)   { *(.bss .bss.*) *(COMMON) }
    _nvp_end = .;
    /* ELF-only metadata after the image; never needed at runtime. */
    .rela.dyn : ALIGN(16) { *(.rela.dyn) }
    /DISCARD/ : { *(.eh_frame*) *(.comment*) *(.note*) *(.llvm_addrsig*) *(.gcc_except_table*) }
}
