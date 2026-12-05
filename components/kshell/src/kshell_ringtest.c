/*
 * Micro OS — ringtest, the real GPU ring diagnostic on metal.
 *
 * On an Intel machine this asks the port to raise forcewake and, when the
 * submission path is confirmed, submit a batch through the GPU ring. On any
 * other machine it refuses honestly: no fake pass.
 */
#include "kshell/kshell.h"

#include "kernel/errno.h"

#include <string.h>

int gpu_intel_ringtest(void) __attribute__((weak));
int gpu_intel_ringtest_blit(void) __attribute__((weak));
int gpu_intel_ringtest_info(void) __attribute__((weak));

int gpu_intel_ringtest(void)
{
    kshell_printf("ring: SKIP: no Intel GPU ring path on this machine\n");
    return KSHELL_OK;
}

int gpu_intel_ringtest_blit(void)
{
    kshell_printf("ring: SKIP: no blitter on this machine\n");
    return KSHELL_OK;
}

int gpu_intel_ringtest_info(void)
{
    kshell_printf("ring: SKIP: no Intel GPU diagnostic on this machine\n");
    return KSHELL_OK;
}

static int cmd_ringtest(int argc, char **argv)
{
    if (argc == 1) {
        return gpu_intel_ringtest();
    }
    if (argc == 2 && strcmp(argv[1], "blit") == 0) {
        return gpu_intel_ringtest_blit();
    }
    if (argc == 2 && strcmp(argv[1], "info") == 0) {
        return gpu_intel_ringtest_info();
    }

    kshell_printf("usage: ringtest [info|blit]\n");
    return KSHELL_USAGE;
}

int kshell_register_ringtest(void)
{
    static const struct kshell_help help = {
        .summary = "probe the real Intel GPU ring on metal",
        .usage = "ringtest [info|blit]",
        .detail = "Raises render forcewake and submits a batch through the GPU.\n"
                  "  ringtest      - RCS: MI_STORE_DATA_IMM scratch fence\n"
                  "  ringtest info - print the Intel GPU register table\n"
                  "  ringtest blit - BCS: XY_COLOR_BLT fill + MI_STORE_DATA_IMM\n"
                  "Prints an honest SKIP when the machine cannot confirm the path.\n",
    };

    return kshell_register_help("ringtest", &help, cmd_ringtest);
}
