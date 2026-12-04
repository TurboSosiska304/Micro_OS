/*
 * Micro OS — linker script for libc.mox (MOX2, P1).
 *
 * The shared libc image is linked at fixed virtual addresses below the
 * program window (USER_BASE = 0x10000000, 256 MiB). Text/ro are in one
 * range, data/bss in a separate range so the kernel can map text shared
 * and data per-task (D5).
 *
 *   text  0x08000000 + 80B header = 0x08000050 .. (up to 64 MiB room)
 *   data  0x0C000000               (64 MiB above text base, below USER_BASE)
 *
 * Chosen below USER_BASE to avoid the 256..448 MiB program window and
 * leave room for future mappings. Same VA in every process.
 */
OUTPUT_FORMAT(elf64-x86-64)

PHDRS
{
    text PT_LOAD FLAGS(5);
    data PT_LOAD FLAGS(6);
}

SECTIONS
{
    . = 0x08000050;

    .text : SUBALIGN(4) {
        *(.text .text.*)
        . = ALIGN(16);
    } :text

    . = ALIGN(4096);
    .rodata : {
        *(.rodata .rodata.*)
        . = ALIGN(16);
    } :text

    /* Data at a separate fixed VA (D5: per-task private). */
    . = 0x0C000000;

    .data : {
        *(.data .data.*)
        *(.sdata .sdata.*)
        *(.got .got.*)
        *(.got.plt .got.plt.*)
        *(.data.rel.ro .data.rel.ro.*)
        . = ALIGN(16);
    } :data

    .bss (NOLOAD) : {
        *(.bss .bss.*)
        *(COMMON)
        *(.sbss .sbss.*)
        . = ALIGN(4);
    } :data

    /DISCARD/ : {
        *(.comment)
        *(.eh_frame)
        *(.note .note.*)
    }
}
