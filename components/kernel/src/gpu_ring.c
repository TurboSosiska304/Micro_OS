/*
 * Micro OS — the GPU command ring and its fences (2.8, G8).
 *
 * The ring is a byte array with head/tail and wrap. Each batch becomes one
 * record: an aligned header and the payload bytes. Records are completed in
 * order; a fence is a monotonic id, and all fences <= completed are done.
 *
 * The lock protects the ring state. No sleep happens under it: submit waits
 * for space by arming the ring channel, dropping the lock and sleeping, and
 * wait does the same for a fence. complete() takes records out under the lock
 * but executes the device outside it, then marks fences done and wakes.
 */

#include "kernel/gpu_ring.h"

#include "kernel/kmm.h"
#include "kernel/lock.h"
#include "kernel/sched.h"
#include "kernel/wait.h"

#define GPU_RING_ALIGN 8u
#define GPU_RING_HDR_MAGIC 0x47505248u /* 'GPRH' */

/*
 * One record in the ring. `total` is the whole record size, header plus
 * payload, padded to GPU_RING_ALIGN. A wrap marker is a header with
 * magic == GPU_RING_WRAP and total == 0: the reader jumps to offset 0.
 */
#define GPU_RING_WRAP 0x57525000u /* 'WRP\0' */

struct gpu_ring_record {
    k_u32_t magic;
    k_u32_t payload_len;
    k_u64_t fence_id;
    k_u32_t total;
    k_u32_t reserved;
};

_Static_assert(sizeof(struct gpu_ring_record) % GPU_RING_ALIGN == 0u,
               "gpu ring record header must be aligned");

#ifndef K_GPU_RING_DEFAULT_SIZE
#define K_GPU_RING_DEFAULT_SIZE 4096u
#endif

struct gpu_ring {
    k_u8_t *buf;
    k_size_t size;
    k_size_t head; /* next byte to read/complete */
    k_size_t tail; /* next byte to write */
    k_size_t used; /* bytes occupied, including wrap markers */
    k_u64_t next_fence;
    k_u64_t completed;
    k_u32_t completed_count;
    k_u64_t executing_fence;
    bool executing;
    const struct k_gpu_ring_device *dev;
    k_mutex_t lock;
    bool inited;
};

static k_u8_t g_ring_default_buf[K_GPU_RING_DEFAULT_SIZE];
static struct gpu_ring g_ring;

/* The wait channel is the ring state itself. */
static const void *gpu_ring_channel(void)
{
    return (const void *)&g_ring;
}

static k_size_t gpu_ring_align_up(k_size_t v)
{
    return (v + (GPU_RING_ALIGN - 1u)) & ~(k_size_t)(GPU_RING_ALIGN - 1u);
}

static void gpu_ring_lock(void)
{
    (void)k_mutex_lock(&g_ring.lock);
}

static void gpu_ring_unlock(void)
{
    (void)k_mutex_unlock(&g_ring.lock);
}

static void gpu_ring_set_default_locked(void)
{
    g_ring.buf = g_ring_default_buf;
    g_ring.size = sizeof(g_ring_default_buf);
}

static void gpu_ring_ensure_init_locked(void)
{
    if (!g_ring.inited) {
        /* Never overwrite a live handle: corruption of inited would leak it. */
        if (g_ring.lock.handle == NULL) {
            g_ring.lock = (k_mutex_t)K_MUTEX_INITIALIZER;
        }
        gpu_ring_set_default_locked();
        g_ring.head = 0u;
        g_ring.tail = 0u;
        g_ring.used = 0u;
        g_ring.next_fence = 1u;
        g_ring.completed = 0u;
        g_ring.completed_count = 0u;
        g_ring.executing_fence = K_GPU_FENCE_NONE;
        g_ring.executing = false;
        g_ring.dev = NULL;
        g_ring.inited = true;
    }
    if (g_ring.buf == NULL || g_ring.size == 0u) {
        gpu_ring_set_default_locked();
    }
}

void k_gpu_ring_reset(void)
{
    gpu_ring_lock();
    gpu_ring_ensure_init_locked();
    g_ring.head = 0u;
    g_ring.tail = 0u;
    g_ring.used = 0u;
    g_ring.next_fence = 1u;
    g_ring.completed = 0u;
    g_ring.completed_count = 0u;
    g_ring.executing_fence = K_GPU_FENCE_NONE;
    g_ring.executing = false;
    g_ring.dev = NULL;
    gpu_ring_unlock();
    k_wait_wake(gpu_ring_channel());
}

void k_gpu_ring_set_buffer(void *buf, k_size_t size)
{
    gpu_ring_lock();
    gpu_ring_ensure_init_locked();
    g_ring.head = 0u;
    g_ring.tail = 0u;
    g_ring.used = 0u;
    g_ring.next_fence = 1u;
    g_ring.completed = 0u;
    g_ring.completed_count = 0u;
    g_ring.executing_fence = K_GPU_FENCE_NONE;
    g_ring.executing = false;
    if (buf != NULL && size >= sizeof(struct gpu_ring_record) * 2u) {
        g_ring.buf = (k_u8_t *)buf;
        g_ring.size = size;
    } else {
        gpu_ring_set_default_locked();
    }
    gpu_ring_unlock();
    k_wait_wake(gpu_ring_channel());
}

void k_gpu_ring_set_device(const struct k_gpu_ring_device *dev)
{
    gpu_ring_lock();
    gpu_ring_ensure_init_locked();
    g_ring.dev = dev;
    gpu_ring_unlock();
    k_wait_wake(gpu_ring_channel());
}

k_u64_t k_gpu_ring_completed(void)
{
    k_u64_t v;

    gpu_ring_lock();
    gpu_ring_ensure_init_locked();
    v = g_ring.completed;
    gpu_ring_unlock();
    return v;
}

k_u32_t k_gpu_ring_completed_count(void)
{
    k_u32_t v;

    gpu_ring_lock();
    gpu_ring_ensure_init_locked();
    v = g_ring.completed_count;
    gpu_ring_unlock();
    return v;
}

/* --- the simulator device --- */

static int gpu_ring_sim_execute(void *ctx, const void *batch, k_size_t len)
{
    const struct k_gpu_work *w = (const struct k_gpu_work *)batch;
    k_u32_t i;

    (void)ctx;

    if (batch == NULL || len < sizeof(struct k_gpu_work)) {
        return KERR_INVAL;
    }

    if (w->dst == NULL || w->src == NULL) {
        return KERR_INVAL;
    }

    for (i = 0u; i < w->count; i++) {
        w->dst[i] = (w->a * w->src[i]) + w->b;
    }

    return 0;
}

static const struct k_gpu_ring_device g_gpu_ring_sim = {
    gpu_ring_sim_execute,
    NULL,
};

const struct k_gpu_ring_device *k_gpu_ring_sim_device(void)
{
    return &g_gpu_ring_sim;
}

/* --- submit --- */

static bool gpu_ring_has_space(k_size_t need)
{
    /* Contiguous fit at tail. */
    if (g_ring.tail + need <= g_ring.size) {
        return (g_ring.used + need) <= g_ring.size;
    }

    /* Need to wrap: waste the tail gap, then fit at 0. */
    {
        k_size_t gap = g_ring.size - g_ring.tail;

        if (need > g_ring.size) {
            return false;
        }

        return (g_ring.used + gap + need) <= g_ring.size;
    }
}

static void gpu_ring_write_wrap_marker(void)
{
    k_size_t gap = g_ring.size - g_ring.tail;

    if (gap == 0u) {
        g_ring.tail = 0u;
        return;
    }

    if (gap >= sizeof(struct gpu_ring_record)) {
        struct gpu_ring_record *m = (struct gpu_ring_record *)(void *)(g_ring.buf + g_ring.tail);

        m->magic = GPU_RING_WRAP;
        m->payload_len = 0u;
        m->fence_id = 0u;
        m->total = (k_u32_t)gap;
        m->reserved = 0u;
    }

    /* The gap bytes are occupied until the reader consumes the marker. */
    g_ring.used += gap;
    g_ring.tail = 0u;
}

k_u64_t k_gpu_ring_submit(const void *batch, k_size_t len)
{
    struct gpu_ring_record hdr;
    k_size_t need;
    k_u64_t fence;
    int answer;

    if (batch == NULL || len == 0u) {
        return K_GPU_FENCE_NONE;
    }

    need = gpu_ring_align_up(sizeof(struct gpu_ring_record) + len);
    if (need > g_ring.size || need < sizeof(struct gpu_ring_record)) {
        return K_GPU_FENCE_NONE;
    }

    for (;;) {
        gpu_ring_lock();
        gpu_ring_ensure_init_locked();

        if (gpu_ring_has_space(need)) {
            if (g_ring.tail + need > g_ring.size) {
                gpu_ring_write_wrap_marker();
            }

            /* After possible wrap, it must fit at tail. */
            if (g_ring.tail + need <= g_ring.size && g_ring.used + need <= g_ring.size) {
                fence = g_ring.next_fence++;
                if (fence == K_GPU_FENCE_NONE) {
                    fence = g_ring.next_fence++;
                }

                hdr.magic = GPU_RING_HDR_MAGIC;
                hdr.payload_len = (k_u32_t)len;
                hdr.fence_id = fence;
                hdr.total = (k_u32_t)need;
                hdr.reserved = 0u;

                __builtin_memcpy(g_ring.buf + g_ring.tail, &hdr, sizeof(hdr));
                __builtin_memcpy(g_ring.buf + g_ring.tail + sizeof(hdr), batch, len);
                if (need > sizeof(hdr) + len) {
                    __builtin_memset(g_ring.buf + g_ring.tail + sizeof(hdr) + len, 0,
                                     need - (sizeof(hdr) + len));
                }

                g_ring.tail = (g_ring.tail + need) % g_ring.size;
                g_ring.used += need;

                gpu_ring_unlock();
                /* New work is available: wake completers/waiters. */
                k_wait_wake(gpu_ring_channel());
                return fence;
            }
        }

        /*
         * No space: wait for a completion to free room. Arm under the lock,
         * drop it, sleep, disarm - the wait pattern of wait.h.
         */
        (void)k_wait_arm(gpu_ring_channel(), NULL);
        gpu_ring_unlock();

        answer = k_wait_sleep(K_WAIT_INFINITE);
        k_wait_disarm();

        if (answer == K_WAIT_SIGNAL) {
            return K_GPU_FENCE_NONE;
        }
    }
}

/* --- wait --- */

int k_gpu_ring_wait(k_u64_t fence_id, k_u32_t timeout_ms)
{
    k_u64_t deadline = 0u;
    bool have_deadline = false;

    if (fence_id == K_GPU_FENCE_NONE) {
        return KERR_INVAL;
    }

    if (timeout_ms != K_WAIT_INFINITE) {
        deadline = k_sched_uptime_ms() + (k_u64_t)timeout_ms;
        have_deadline = true;
    }

    for (;;) {
        k_u64_t completed;
        k_u32_t wait_ms;
        int answer;

        gpu_ring_lock();
        gpu_ring_ensure_init_locked();
        completed = g_ring.completed;
        if (completed >= fence_id) {
            gpu_ring_unlock();
            return 0;
        }

        if (have_deadline) {
            k_u64_t now = k_sched_uptime_ms();

            if (now >= deadline) {
                gpu_ring_unlock();
                return KERR_TIMEOUT;
            }
            wait_ms = (k_u32_t)(deadline - now);
        } else {
            wait_ms = K_WAIT_INFINITE;
        }

        (void)k_wait_arm(gpu_ring_channel(), NULL);
        gpu_ring_unlock();

        answer = k_wait_sleep(wait_ms);
        k_wait_disarm();

        if (answer == K_WAIT_WOKEN) {
            continue;
        }

        if (answer == K_WAIT_TIMEOUT) {
            /* Recheck before reporting timeout: completion may have landed. */
            gpu_ring_lock();
            gpu_ring_ensure_init_locked();
            completed = g_ring.completed;
            gpu_ring_unlock();
            return (completed >= fence_id) ? 0 : KERR_TIMEOUT;
        }

        if (answer == K_WAIT_SIGNAL) {
            return KERR_INTR;
        }
    }
}

/* --- complete --- */

static void gpu_ring_consume_head_locked(k_u32_t total)
{
    g_ring.head = (g_ring.head + total) % g_ring.size;
    if (g_ring.used >= (k_size_t)total) {
        g_ring.used -= (k_size_t)total;
    } else {
        g_ring.used = 0u;
    }
    if (g_ring.used == 0u) {
        g_ring.head = 0u;
        g_ring.tail = 0u;
    }
}

static bool gpu_ring_peek_head_locked(struct gpu_ring_record *out, k_size_t *payload_off)
{
    struct gpu_ring_record hdr;
    k_size_t gap;

    for (;;) {
        if (g_ring.used == 0u) {
            return false;
        }

        gap = g_ring.size - g_ring.head;
        if (gap < sizeof(struct gpu_ring_record)) {
            /* Padding to end of ring: consume it. */
            gpu_ring_consume_head_locked((k_u32_t)gap);
            continue;
        }

        __builtin_memcpy(&hdr, g_ring.buf + g_ring.head, sizeof(hdr));

        if (hdr.magic == GPU_RING_WRAP) {
            k_u32_t skip = hdr.total;

            if (skip == 0u || skip > gap) {
                skip = (k_u32_t)gap;
            }
            gpu_ring_consume_head_locked(skip);
            continue;
        }

        if (hdr.magic != GPU_RING_HDR_MAGIC || hdr.total < sizeof(struct gpu_ring_record) ||
            hdr.total > gap) {
            /* Corrupt record: drop what we can to avoid an infinite loop. */
            g_ring.head = 0u;
            g_ring.tail = 0u;
            g_ring.used = 0u;
            return false;
        }

        *out = hdr;
        *payload_off = g_ring.head + sizeof(struct gpu_ring_record);
        return true;
    }
}

void k_gpu_ring_complete(k_u64_t fence_id)
{
    for (;;) {
        struct gpu_ring_record rec;
        k_size_t payload_off;
        const struct k_gpu_ring_device *dev;
        const void *payload;
        k_size_t payload_len;
        k_u64_t fid;
        int answer;
        int rc;

        gpu_ring_lock();
        gpu_ring_ensure_init_locked();

        if (fence_id != K_GPU_FENCE_NONE && g_ring.completed >= fence_id) {
            gpu_ring_unlock();
            return;
        }

        dev = g_ring.dev;
        if (dev == NULL || dev->execute == NULL || !gpu_ring_peek_head_locked(&rec, &payload_off)) {
            gpu_ring_unlock();
            return;
        }

        fid = rec.fence_id;
        if (fence_id != K_GPU_FENCE_NONE && fid > fence_id) {
            gpu_ring_unlock();
            return;
        }

        if (g_ring.executing) {
            /* Another completer is executing the head batch; wait for it. */
            (void)k_wait_arm(gpu_ring_channel(), NULL);
            gpu_ring_unlock();
            answer = k_wait_sleep(K_WAIT_INFINITE);
            k_wait_disarm();
            if (answer == K_WAIT_SIGNAL) {
                return;
            }
            continue;
        }

        g_ring.executing = true;
        g_ring.executing_fence = fid;

        payload = (const void *)(g_ring.buf + payload_off);
        payload_len = (k_size_t)rec.payload_len;

        /*
         * Execute outside the lock. The record remains occupied in the ring,
         * so submitters cannot overwrite it; the head moves only after the
         * fence is marked complete, in order.
         */
        gpu_ring_unlock();

        rc = dev->execute(dev->ctx, payload, payload_len);
        (void)rc;

        gpu_ring_lock();
        gpu_ring_ensure_init_locked();

        if (g_ring.executing && g_ring.executing_fence == fid) {
            struct gpu_ring_record cur;
            k_size_t cur_off;

            if (g_ring.used != 0u && gpu_ring_peek_head_locked(&cur, &cur_off) &&
                cur.fence_id == fid) {
                gpu_ring_consume_head_locked(cur.total);
                if (g_ring.completed < fid) {
                    g_ring.completed = fid;
                    g_ring.completed_count++;
                }
            }

            g_ring.executing = false;
            g_ring.executing_fence = K_GPU_FENCE_NONE;
        }

        gpu_ring_unlock();

        /* Wake waiters and submitters waiting for space. */
        k_wait_wake(gpu_ring_channel());

        if (fence_id == K_GPU_FENCE_NONE) {
            continue;
        }
        /* Loop to complete up to target in order. */
    }
}

#define GPU_RING_TEST_ELEMS 100000u
#define GPU_RING_TEST_MAX_BATCHES 100000u

int k_gpu_ring_run_test(k_u32_t batches, k_u32_t *elapsed_ms)
{
    k_i32_t *src = NULL;
    k_i32_t *dst = NULL;
    k_u64_t t0;
    k_u64_t dt;
    k_u32_t i;
    k_u32_t b;

    if (elapsed_ms != NULL) {
        *elapsed_ms = 0u;
    }

    if (batches == 0u || batches > GPU_RING_TEST_MAX_BATCHES) {
        return KERR_INVAL;
    }

    src = (k_i32_t *)kmm_alloc(GPU_RING_TEST_ELEMS * sizeof(k_i32_t), KMM_PRIORITY_SYSTEM);
    dst = (k_i32_t *)kmm_alloc(GPU_RING_TEST_ELEMS * sizeof(k_i32_t), KMM_PRIORITY_SYSTEM);
    if (src == NULL || dst == NULL) {
        if (src != NULL) {
            kmm_free(src);
        }
        if (dst != NULL) {
            kmm_free(dst);
        }
        return KERR_NOMEM;
    }

    for (i = 0u; i < GPU_RING_TEST_ELEMS; i++) {
        src[i] = (k_i32_t)(i % 1024u);
        dst[i] = 0;
    }

    k_gpu_ring_reset();
    k_gpu_ring_set_device(k_gpu_ring_sim_device());

    t0 = k_sched_uptime_ms();

    for (b = 0u; b < batches; b++) {
        struct k_gpu_work work;
        k_u64_t fence;
        int rc;

        work.dst = dst;
        work.src = src;
        work.count = GPU_RING_TEST_ELEMS;
        work.a = 3;
        work.b = 7;

        fence = k_gpu_ring_submit(&work, sizeof(work));
        if (fence == K_GPU_FENCE_NONE) {
            kmm_free(src);
            kmm_free(dst);
            return KERR_IO;
        }

        k_gpu_ring_complete(fence);
        rc = k_gpu_ring_wait(fence, 5000u);
        if (rc != 0) {
            kmm_free(src);
            kmm_free(dst);
            return rc;
        }
    }

    dt = k_sched_uptime_ms() - t0;

    for (i = 0u; i < GPU_RING_TEST_ELEMS; i++) {
        k_i32_t want = (3 * src[i]) + 7;

        if (dst[i] != want) {
            kmm_free(src);
            kmm_free(dst);
            return KERR_IO;
        }
    }

    if (elapsed_ms != NULL) {
        *elapsed_ms = (k_u32_t)dt;
    }

    kmm_free(src);
    kmm_free(dst);
    return 0;
}

/*
 * The ring of a machine that is going away, or of a test that is done: the
 * lock the ring took lazily is given back, so a leak checker does not count a
 * mutex that outlived the thing it protected.
 */
int k_gpu_ring_shutdown(void)
{
    int rc;

    gpu_ring_lock();
    g_ring.head = 0u;
    g_ring.tail = 0u;
    g_ring.used = 0u;
    g_ring.next_fence = 1u;
    g_ring.completed = 0u;
    g_ring.completed_count = 0u;
    g_ring.executing_fence = K_GPU_FENCE_NONE;
    g_ring.executing = false;
    g_ring.dev = NULL;
    gpu_ring_set_default_locked();
    gpu_ring_unlock();

    rc = k_mutex_destroy(&g_ring.lock);
    if (rc == 0) {
        g_ring.inited = false;
        g_ring.lock = (k_mutex_t)K_MUTEX_INITIALIZER;
    }
    return rc;
}
