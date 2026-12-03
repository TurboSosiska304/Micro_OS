/*
 * Micro OS — the ring of the GPU, before the GPU (2.8, G8).
 *
 * A command ring is the contract between the kernel and a device: the kernel
 * puts work in, the device takes it out and reports a fence when it is done.
 * The device of this half is a simulator (the real Intel ring comes with the
 * hardware), but the ring, the fences and the wait are the same contract the
 * hardware path will speak.
 *
 * A batch is a byte record in the ring. The simulator reads one batch as one
 * piece of work: {dst, src, count, a, b} -> dst[i] = a*src[i] + b. A fence is
 * a monotonic number; fences complete in order and a wait sleeps on the wait
 * channel of the kernel, never under a lock and never in a cli loop.
 */
#ifndef MICRO_OS_KERNEL_GPU_RING_H
#define MICRO_OS_KERNEL_GPU_RING_H

#include "kernel/errno.h"
#include "kernel/types.h"

/* The work the simulator executes for one batch. One batch = one work. */
struct k_gpu_work {
    k_i32_t *dst;
    const k_i32_t *src;
    k_u32_t count;
    k_i32_t a;
    k_i32_t b;
};

/*
 * A device that consumes batches from the ring. The simulator provides one;
 * a real driver registers its own. execute() runs outside the ring lock.
 */
struct k_gpu_ring_device {
    int (*execute)(void *ctx, const void *batch, k_size_t len);
    void *ctx;
};

/* The default ring size in bytes. Tests may install a smaller ring. */
#ifndef K_GPU_RING_DEFAULT_SIZE
#define K_GPU_RING_DEFAULT_SIZE 4096u
#endif

/* No fence has this id; submit() never returns it on success. */
#define K_GPU_FENCE_NONE 0u

/* Reset the ring, drop all pending work and install no device. */
void k_gpu_ring_reset(void);

/*
 * Install a ring buffer for tests. `buf` must stay valid until the next
 * reset/set_buffer. Passing NULL restores the default buffer.
 */
void k_gpu_ring_set_buffer(void *buf, k_size_t size);

/* Register the device that complete() drives. NULL means "no device". */
void k_gpu_ring_set_device(const struct k_gpu_ring_device *dev);

/* The built-in simulator device: executes struct k_gpu_work batches on CPU. */
const struct k_gpu_ring_device *k_gpu_ring_sim_device(void);

/*
 * Copy `len` bytes of `batch` into the ring and return the fence id of that
 * batch, or K_GPU_FENCE_NONE when the batch cannot be accepted (invalid,
 * too large for the ring, or out of memory for the wait). The record is
 * aligned in the ring and the ring wraps.
 */
k_u64_t k_gpu_ring_submit(const void *batch, k_size_t len);

/*
 * Sleep until `fence_id` is complete, or until `timeout_ms` passes. Returns 0
 * when the fence is complete, or KERR_TIMEOUT. The wait uses the kernel wait
 * channels and never spins under a lock.
 */
int k_gpu_ring_wait(k_u64_t fence_id, k_u32_t timeout_ms);

/*
 * Drive the device through the pending batches in order up to and including
 * `fence_id`, marking fences complete in order as the device finishes them.
 * With no device attached, nothing completes.
 */
void k_gpu_ring_complete(k_u64_t fence_id);

/* Give back what the ring took: a test at its end, a machine at its shutdown. */
void k_gpu_ring_shutdown(void);

/* The last fence id that has completed (all <= this are done). */
k_u64_t k_gpu_ring_completed(void);

/* The number of fences completed so far (the test reads it). */
k_u32_t k_gpu_ring_completed_count(void);

/*
 * Run the simulator diagnostic: `batches` batches of 100000 elements through
 * the ring, each verified and fenced. On success writes the elapsed
 * milliseconds to *elapsed_ms and returns 0. Returns a negative KERR_* on
 * failure. Batches must be 1..100000.
 */
int k_gpu_ring_run_test(k_u32_t batches, k_u32_t *elapsed_ms);

#endif /* MICRO_OS_KERNEL_GPU_RING_H */
