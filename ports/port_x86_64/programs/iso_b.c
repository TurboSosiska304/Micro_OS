/*
 * Micro OS — iso_b, the program that must not read the memory of iso_a.
 *
 * iso_a wrote a known word at a fixed address in its own window and is still
 * alive. This program reads the same address. The two programs have two page
 * tables (ADR 0007, port_exec.c), so the address is not mapped in this
 * program's space: the read is a page fault, the port answers EFAULT and the
 * task ends. The line after the read is the control: a machine that let the
 * read through prints the word, and the gate must not see it.
 *
 * The gate of the isolation of 3.0 (`make x86-isolation-smoke`) runs this
 * after iso_a.
 */
#include "prog.h"

#define ISO_ADDR 0x10100000ul
#define ISO_MAGIC 0xC0DEFACE12345678ul

int iso_b_main(int argc, char *const argv[])
{
    volatile unsigned long *slot = (volatile unsigned long *)ISO_ADDR;
    unsigned long value;

    (void)argc;
    (void)argv;

    prog_puts("PROGRAM: iso_b starts\n");
    prog_puts("PROGRAM: iso_b reads 0x");
    prog_put_hex(ISO_ADDR, 16);
    prog_puts("\n");

    value = *slot;

    /* Not reached when the isolation holds: the page is not in this space. */
    prog_puts("PROGRAM: iso_b read 0x");
    prog_put_hex(value, 16);
    prog_puts("\n");

    if (value == ISO_MAGIC) {
        prog_puts("PROGRAM: iso_b saw the word of A, the isolation is broken\n");
    } else {
        prog_puts("PROGRAM: iso_b read its own memory, not the word of A\n");
    }

    prog_exit(1);
    return 1;
}
