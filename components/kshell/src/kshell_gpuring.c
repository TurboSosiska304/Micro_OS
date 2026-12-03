/*
 * Micro OS — drive the GPU ring on the simulator (2.8, G8).
 *
 * Sends N batches of 100000 elements through the ring. The simulator executes
 * each batch on CPU as dst[i] = a*src[i] + b; the fences and the numbers are
 * the contract the real device will have to satisfy.
 */
#include "kshell/kshell.h"

#include <stdio.h>
#include <stdlib.h>

#include "kernel/errno.h"
#include "kernel/gpu_ring.h"
#include "kernel/kmm.h"
#include "kernel/sched.h"

#define GPURING_ELEMS 100000u

static int cmd_gpuring(int argc, char **argv)
{
    unsigned long n = 1u;
    unsigned long b;
    k_i32_t *src = NULL;
    k_i32_t *dst = NULL;
    k_u64_t t0;
    k_u64_t dt;
    k_u32_t i;

    if (argc > 2) {
        kshell_printf("usage: gpuring [N]\n");
        return KSHELL_USAGE;
    }

    if (argc == 2) {
        char *end = NULL;

        n = strtoul(argv[1], &end, 10);
        if (end == argv[1] || *end != '\0' || n == 0u || n > 100000u) {
            kshell_printf("gpuring: N must be 1..100000\n");
            return KSHELL_USAGE;
        }
    }

    src = (k_i32_t *)kmm_alloc(GPURING_ELEMS * sizeof(k_i32_t), KMM_PRIORITY_SYSTEM);
    dst = (k_i32_t *)kmm_alloc(GPURING_ELEMS * sizeof(k_i32_t), KMM_PRIORITY_SYSTEM);
    if (src == NULL || dst == NULL) {
        kshell_printf("gpuring: out of memory\n");
        if (src != NULL) {
            kmm_free(src);
        }
        if (dst != NULL) {
            kmm_free(dst);
        }
        return KSHELL_ERROR;
    }

    for (i = 0u; i < GPURING_ELEMS; i++) {
        src[i] = (k_i32_t)(i % 1024u);
        dst[i] = 0;
    }

    k_gpu_ring_reset();
    k_gpu_ring_set_device(k_gpu_ring_sim_device());

    t0 = k_sched_uptime_ms();

    for (b = 0u; b < n; b++) {
        struct k_gpu_work work;
        k_u64_t fence;
        int rc;

        work.dst = dst;
        work.src = src;
        work.count = GPURING_ELEMS;
        work.a = 3;
        work.b = 7;

        fence = k_gpu_ring_submit(&work, sizeof(work));
        if (fence == K_GPU_FENCE_NONE) {
            kshell_printf("gpuring: submit failed at batch %lu\n", b);
            kmm_free(src);
            kmm_free(dst);
            return KSHELL_ERROR;
        }

        k_gpu_ring_complete(fence);
        rc = k_gpu_ring_wait(fence, 5000u);
        if (rc != 0) {
            kshell_printf("gpuring: wait failed at batch %lu rc=%d\n", b, rc);
            kmm_free(src);
            kmm_free(dst);
            return KSHELL_ERROR;
        }
    }

    dt = k_sched_uptime_ms() - t0;

    /* Verify the last result (all batches write the same values). */
    for (i = 0u; i < GPURING_ELEMS; i++) {
        k_i32_t want = (3 * src[i]) + 7;

        if (dst[i] != want) {
            kshell_printf("gpuring: result mismatch at %u\n", (unsigned)i);
            kmm_free(src);
            kmm_free(dst);
            return KSHELL_ERROR;
        }
    }

    kshell_printf("gpuring: %u ops x %lu batches in %lu ms, fences ok\n", (unsigned)GPURING_ELEMS,
                  n, (unsigned long)dt);

    kmm_free(src);
    kmm_free(dst);
    return KSHELL_OK;
}

int kshell_register_gpuring(void)
{
    static const struct kshell_help help = {
        .summary = "drive the GPU ring on the simulator",
        .usage = "gpuring [N]",
        .detail = "Sends N batches of 100000 elements through the GPU ring. The\n"
                  "simulator executes each batch as dst[i] = a*src[i] + b and the\n"
                  "fences are waited in order. The output is the contract and the\n"
                  "numbers, not a real GPU.\n",
    };

    return kshell_register_help("gpuring", &help, cmd_gpuring);
}
