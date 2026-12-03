/*
 * Micro OS — ringtest, the real GPU ring diagnostic on metal.
 *
 * On an Intel machine this asks the port to raise forcewake and, when the
 * submission path is confirmed, write a scratch value through the GPU ring.
 * On any other machine it refuses honestly: no fake pass.
 */
#include "kshell/kshell.h"

#include "kernel/errno.h"

#include <stdio.h>

int gpu_intel_ringtest(void) __attribute__((weak));

int gpu_intel_ringtest(void)
{
    kshell_printf("ring: SKIP: no Intel GPU ring path on this machine\n");
    return KSHELL_OK;
}

static int cmd_ringtest(int argc, char **argv)
{
    (void)argv;

    if (argc != 1) {
        kshell_printf("usage: ringtest\n");
        return KSHELL_USAGE;
    }

    return gpu_intel_ringtest();
}

int kshell_register_ringtest(void)
{
    static const struct kshell_help help = {
        .summary = "probe the real Intel GPU ring on metal",
        .usage = "ringtest",
        .detail = "Raises render forcewake and, when the submission path is\n"
                  "confirmed by the dump and the hardware, submits a batch that\n"
                  "writes a scratch value through the GPU. Prints an honest SKIP\n"
                  "when the machine cannot confirm the path.\n",
    };

    return kshell_register_help("ringtest", &help, cmd_ringtest);
}
