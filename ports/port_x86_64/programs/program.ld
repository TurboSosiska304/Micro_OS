/*
 * Micro OS — the addresses of a program of the x86-64 port (the MOX1 format).
 *
 * A program is not relocated: the port copies the image to the start of its
 * window and jumps into it, so the code and the data have to be linked for the
 * places they will really occupy there. The image is the header of 32 bytes
 * (kernel/exec.h) followed by the text, so the first byte of the text lands at
 * the base of the window plus the header, and the data follows the text.
 *
 * tools/mkprog.sh takes the sections apart and rebuilds them in that order:
 * .text, then .data together with .rodata, then nothing (the bss is not in the
 * file). The output sections below are laid out to match, byte for byte, with
 * four byte boundaries: a section that lands one byte away from where the
 * script says it is would send every reference of the program to the wrong
 * place, and the failure would look like a bug in the program.
 *
 * The base is the number port_exec.c uses (PORT_EXEC_BASE); the two are two
 * halves of one contract of the port and they have to be changed together.
 *
 * The entry symbol is not named here: it comes from the build (`-e`, the same
 * symbol tools/mkprog.sh is given), so that this script serves every program
 * and the format stays the only place that decides where a program starts.
 */
OUTPUT_FORMAT(elf64-x86-64)

/*
 * Two segments with the permissions they are: the text is read and executed,
 * the data is read and written. The image is flat and the processor runs it
 * through the identity map of the loader, so this is the shape of the file and
 * not a protection; it keeps the linker from warning about a segment that is
 * all three at once.
 */
PHDRS
{
    text PT_LOAD FLAGS(5);
    data PT_LOAD FLAGS(6);
}

SECTIONS
{
    /*
     * k_port_exec_base() + the header of the format, as a symbol and not as
     * a literal: tools/link_program.sh overrides it with --defsym, links the
     * program, reads where the text has landed and links once more with the
     * value that puts it where the format needs it (see below). The number
     * here is the default of a plain `ld -T program.ld`, and the port names
     * the same base in its CMakeLists.txt.
     *
     * The address is written twice, in the cursor and in the header of the
     * section, because binutils 2.38 (the ld of the release container) does
     * not honor SUBALIGN for the start of an output section: it moves the
     * cursor up to the alignment of the input section, and the .text of a
     * compiler that aligns functions to 64 bytes (gcc does) then lands at
     * 0x10000040 instead of 0x10000020 - 32 bytes past the header, which
     * mkprog.sh refuses. An address on the section itself is exact in every
     * linker of the 2.x line; the wrapper measures the result and corrects a
     * constant move of another linker as well.
     */
    PROVIDE(__image_text = 0x10000020);
    . = __image_text;

    /*
     * The text ends on a page of its own, and the data begins on the next
     * one. The port gives the text the protection of code - readable and
     * executable, not writable - and the data the protection of memory -
     * writable and not executable - and one page cannot be both (NX/W^X,
     * ADR 0007). The padding below is part of the text segment in the image,
     * so mkprog.sh copies it and the header says where the data starts; the
     * port refuses an image whose text does not end on a page.
     */
    .text __image_text : SUBALIGN(4) { *(.text .text.*) } :text
    /* Read-only ELF metadata for dynamic MOX2 programs. Kept as separate
     * sections in the RX segment so readelf/mkprog_mox2.py can still read
     * them, but they live before the page boundary that separates text from
     * writable data. */
    .interp : { *(.interp) } :text
    .note.gnu.property : { *(.note.gnu.property) } :text
    .dynsym : { *(.dynsym) } :text
    .dynstr : { *(.dynstr) } :text
    .gnu.hash : { *(.gnu.hash) *(.hash) } :text
    .rela.dyn : { *(.rela.dyn) *(.rela.plt) } :text
    .plt : { *(.plt) *(.plt.got) } :text
    .text.pad : { . = ALIGN(4096); } :text

    /*
     * The initialised data and the read-only data are one segment in the
     * format, in the order mkprog.sh concatenates them: .data first.
     *
     * The input sections keep their own alignment: a constant of a program
     * with floating point is a sixteen-byte object and the instructions that
     * read it (andps, movaps) fault when it is not aligned. The padding the
     * linker puts between two input sections is part of this output section,
     * so the bytes of the file are the bytes of the address.
     *
     * The segment starts sixteen bytes and a page after the base: the text
     * ends on a page (the port gives it a protection), so no gap is inserted
     * before the data and the address of the section is the one the format
     * names.
     */
    . = ALIGN(16);
    .data : {
        *(.data .data.*) *(.rodata .rodata.*) *(.data.rel.ro .data.rel.ro.*)
        *(.got .got.*) *(.got.plt .got.plt.*)
        *(.dynamic)
    } :data

    /*
     * The bss is not in the image: the port clears this many bytes right
     * after the data. It starts sixteen bytes after the data, because that
     * is the alignment of the widest object of a program (the arena of the
     * library) and mkprog.sh pads the data of the file to the same boundary.
     *
     * Its end is a word: the format copies and clears segment by segment in
     * words and `k_exec_parse` refuses a bss that is not a multiple of four,
     * so the three bytes of a section that ends on a half word are padding
     * of the bss and not a hole the next object would land in. The board's
     * linker script pads its bss the same way.
     */
    . = ALIGN(16);
    .bss (NOLOAD) : { *(.bss .bss.*) *(COMMON) . = ALIGN(4); } :data

    /DISCARD/ : {
        *(.comment)
        *(.eh_frame)
        *(.note .note.*)
    }
}
