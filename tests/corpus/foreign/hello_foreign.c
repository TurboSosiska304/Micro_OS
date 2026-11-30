/*
 * Micro OS — a program built outside the kernel tree, with the SDK alone.
 *
 * It is the proof of the 2.7 release gate: a person compiles this file with
 * the SDK, puts the image on the volume as a file, and the machine runs it by
 * name without the kernel being rebuilt. The lines it prints are the lines the
 * smoke test reads: the name, the vector of the arguments, one word of the
 * environment and the privilege level the processor reports.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned long foreign_cpl(void)
{
    unsigned short cs;

    __asm__ volatile("mov %%cs, %0" : "=r"(cs));
    return (unsigned long)(cs & 3u);
}

static const char *foreign_env(char *const envp[])
{
    int i;

    if (envp == NULL) {
        return "(none)";
    }

    for (i = 0; envp[i] != NULL; i++) {
        if (strncmp(envp[i], "PATH=", 5) == 0) {
            return envp[i];
        }
    }

    return (envp[0] != NULL) ? envp[0] : "(none)";
}

int main(int argc, char *const argv[], char *const envp[])
{
    int i;

    printf("FOREIGN: hello\n");
    printf("FOREIGN: argc %d\n", argc);

    for (i = 0; i < argc; i++) {
        printf("FOREIGN: argv[%d]=%s\n", i, (argv[i] != NULL) ? argv[i] : "(null)");
    }

    printf("FOREIGN: env=%s\n", foreign_env(envp));
    printf("FOREIGN: cpl %lu\n", foreign_cpl());

    return 0;
}
