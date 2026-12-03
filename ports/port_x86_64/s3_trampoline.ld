/*
 * The S3 resume trampoline of the x86-64 port, linked at the physical page
 * the FACS FirmwareWakingVector names (0x9000).
 */
OUTPUT_FORMAT(elf32-i386)
OUTPUT_ARCH(i386)
ENTRY(s3_start)

SECTIONS
{
    . = 0x9000;

    .text : {
        *(.text .text.*)
    }

    /DISCARD/ : {
        *(.comment)
        *(.eh_frame)
        *(.note .note.*)
    }
}
