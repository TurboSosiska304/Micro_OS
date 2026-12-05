/*
 * Micro OS — iso_a, the program whose memory another must not read.
 *
 * The gate of the isolation of 3.0 (`make x86-isolation-smoke`) runs this
 * program and then runs iso_b. iso_a maps a page at a fixed address in the
 * window of the programs, writes a word that only it knows there, and stays
 * alive so that the word is still in its memory when iso_b tries to read the
 * same address. The two programs are two tasks with two page tables: the
 * address is the same number, the page behind it is not.
 *
 * The parent returns to the shell after the child is running. The child
 * sleeps forever and holds the mapping; the gate proves it is still alive by
 * the fact that the machine answers the next command after iso_b faults.
 */
#include "prog.h"

#define ISO_ADDR 0x10100000ul
#define ISO_MAGIC 0xC0DEFACE12345678ul

int iso_a_main(int argc, char *const argv[])
{
    volatile unsigned long *slot;
    long mapped;
    long pid;

    (void)argc;
    (void)argv;

    prog_puts("PROGRAM: iso_a starts\n");

    mapped = prog_mmap((void *)ISO_ADDR, 4096ul, KSYS_PROT_READ | KSYS_PROT_WRITE,
                       KSYS_MAP_PRIVATE | KSYS_MAP_ANONYMOUS, -1, 0);
    if (mapped < 0) {
        prog_puts("PROGRAM: iso_a mmap failed\n");
        prog_exit(1);
        return 1;
    }

    slot = (volatile unsigned long *)(unsigned long)mapped;
    *slot = ISO_MAGIC;

    prog_puts("PROGRAM: iso_a wrote 0x");
    prog_put_hex(ISO_MAGIC, 16);
    prog_puts(" at 0x");
    prog_put_hex((unsigned long)mapped, 16);
    prog_puts("\n");

    pid = prog_fork();
    if (pid < 0) {
        prog_puts("PROGRAM: iso_a fork failed\n");
        prog_exit(1);
        return 1;
    }

    if (pid == 0) {
        /* The child holds the mapping and stays alive. */
        for (;;) {
            prog_sleep(1000);
        }
    }

    prog_puts("PROGRAM: iso_a child is ");
    prog_put_dec((unsigned long)pid);
    prog_puts(", the parent returns\n");
    prog_exit(0);
    return 0;
}
