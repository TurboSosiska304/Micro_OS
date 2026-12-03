/*
 * Micro OS — cc, the wrapper around the C compiler on the machine.
 *
 * The real compiler is /bin/tcc (TinyCC, LGPL-2.1-or-later), built outside
 * this tree and installed as a package/image binary (ADR 0025). This wrapper
 * is the MIT part in the tree: it adds the MOS userland paths and objects so
 * that a person can type `cc hello.c -o hello` on the machine itself.
 */
#include "ulibc.h"

extern char **environ;

int main(int argc, char *const argv[], char *const envp[])
{
    static char *nargv[128];
    int n = 0;
    int i;
    int link = 1;

    (void)envp;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-c") == 0 || strcmp(argv[i], "-E") == 0 ||
            strcmp(argv[i], "-S") == 0) {
            link = 0;
        }
    }

    nargv[n++] = (char *)"/bin/tcc";
    nargv[n++] = (char *)"-nostdlib";
    nargv[n++] = (char *)"-I/usr/include";
    nargv[n++] = (char *)"-I/usr/lib/tcc/include";
    nargv[n++] = (char *)"-L/usr/lib";
    nargv[n++] = (char *)"-B/usr/lib";

    if (link) {
        nargv[n++] = (char *)"/usr/lib/crt0.o";
    }

    for (i = 1; i < argc && n < 120; i++) {
        nargv[n++] = argv[i];
    }

    if (link) {
        nargv[n++] = (char *)"-L/usr/lib";
        nargv[n++] = (char *)"-lc";
    }
    nargv[n] = NULL;

    execve("/bin/tcc", nargv, environ);
    {
        const char msg[] = "cc: cannot exec /bin/tcc\n";
        (void)write(ULIBC_STDERR, msg, sizeof(msg) - 1);
    }
    return ULIBC_EXIT_FAILURE;
}
