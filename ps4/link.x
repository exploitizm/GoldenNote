/* GoldenNote - OpenOrbis PS4 linker script with explicit PHDRS for ld.lld 18+. */
/* Derived from OpenOrbis PS4 Toolchain link.x (GPL-3.0-or-later). */

PHDRS
{
    text PT_LOAD FLAGS(5);
    data PT_LOAD FLAGS(6);
    dynamic PT_DYNAMIC FLAGS(6);
    tls PT_TLS FLAGS(4);
    relro PT_GNU_RELRO FLAGS(4);
    eh_frame PT_GNU_EH_FRAME FLAGS(4);
}

SECTIONS
{
    .text : ALIGN(0x4000) {
        __text_start = .;
        QUAD(0x6365786562696C2F);
        QUAD(0x2E666C652D646C2F);
        QUAD(0x00000000312E6F73);
        QUAD(0x0000000000000000);
        *(.text .text.*)
        PROVIDE(etext = .);
    } :text

    .rodata : ALIGN(0x10) {
        *(.rodata .rodata.*)
    } :text

    .eh_frame : {
        __eh_frame_start = .;
        KEEP(*(.eh_frame))
        __eh_frame_end = .;
    } :text

    .eh_frame_hdr : {
        __eh_frame_hdr_start = .;
        KEEP(*(.eh_frame_hdr))
        __eh_frame_hdr_end = .;
    } :text :eh_frame

    .data.rel.ro : ALIGN(0x4000) {
        __data_relro_start = .;
        KEEP(*(.data.rel.ro .data.rel.ro.*))
        __data_relro_end = .;
    } :data :relro

    .init_array : {
        *(.init_array);
    } :data :relro

    .dynamic : {
        *(.dynamic);
    } :data :dynamic :relro

    .tls : {
        *(.tdata);
        *(.tbss);
    } :data :tls :relro

    .got : ALIGN(SIZEOF(.data.rel.ro) > 0 ? 8 : 0x4000) {
        *(.got)
    } :data :relro

    .got.plt : ALIGN((SIZEOF(.got) > 0 || SIZEOF(.data.rel.ro) > 0) ? 8 : 0x4000) {
        *(.got.plt)
    } :data :relro

    .data.sce_process_param : ALIGN(0x4000) {
        KEEP(*(.data.sce_process_param))
    } :data

    .data.sce_module_param : ALIGN(0x4000) {
        KEEP(*(.data.sce_module_param))
    } :data

    .data : {
        *(.data .data.*)
    } :data

    .bss : {
        *(.bss .bss.*)
    } :data

    /DISCARD/ : {
        QUAD(_GLOBAL_OFFSET_TABLE_)
    }
}
