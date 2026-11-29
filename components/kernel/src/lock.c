/*
 * Micro OS — the mutex of the kernel.
 *
 * The handle is made on the first lock, so a static mutex needs no
 * initialisation and no construction order: the filesystem and the telnet
 * server have a lock each, and both may be used before a task that could
 * initialise them exists.
 *
 * The creation happens outside the critical section. The heap has a lock
 * of its own, and taking a spinlock with interrupts off around a call
 * that may wait for another core is how a deadlock is made; the two
 * checks and one assignment under the spinlock are enough to let exactly
 * one task win, and the loser throws its own handle away.
 */
#include "kernel/lock.h"

#include "kernel/kmm.h"
#include "kernel/log.h"
#include "kernel/panic.h"
#include "kernel/port.h"
#include "kernel/port/cpu.h"
#include "kernel/port/lock.h"
#include "kernel/port_task.h"
#include "kernel/task.h"

#define MUTEX_DBG_MAX 64

/*
 * The hang watchdog reads this registry without a lock, from the tick of
 * another core and from an NMI. Every field is therefore touched with atomic
 * builtins: a plain read of `name` in the snapshot races with the plain write
 * in the update of a mutex on another core, and the race detector names the
 * pair (lock.c:151 against lock.c:130). A torn pointer is harmless here - the
 * dump either prints the old name or the new one - but a data race is not.
 */
struct mutex_dbg_entry {
    const k_mutex_t *key;
    const char *name;
    k_u32_t owner_pid;
    k_u16_t depth;
};

#if defined(ESP_PLATFORM)
/*
 * Allocated once at boot: 1 KiB in BSS was more than the ESP32 DRAM window
 * could spare. A missing registry only makes the hang dump less detailed, so a
 * failed allocation is warned and the lock itself still works.
 */
static struct mutex_dbg_entry *g_mutex_dbg;
static bool g_mutex_dbg_warned;
#else
/*
 * The host and x86 builds have the BSS to spare and the lock path must not
 * allocate: fifteen pipeline stages take many mutexes at once, and an
 * allocation under that pressure can deadlock the lock it came to serve.
 */
static struct mutex_dbg_entry g_mutex_dbg_storage[MUTEX_DBG_MAX];
static struct mutex_dbg_entry *g_mutex_dbg = g_mutex_dbg_storage;
#endif

static k_u16_t g_mutex_dbg_count;

void k_mutex_debug_init(void)
{
#if defined(ESP_PLATFORM)
    struct mutex_dbg_entry *fresh;
    k_u16_t i;

    if (g_mutex_dbg != NULL) {
        return;
    }

    fresh =
        (struct mutex_dbg_entry *)kmm_alloc(MUTEX_DBG_MAX * sizeof(*fresh), KMM_PRIORITY_KERNEL);
    if (fresh == NULL) {
        if (!g_mutex_dbg_warned) {
            g_mutex_dbg_warned = true;
            kwarn("lock: mutex debug registry alloc failed (KERR_NOMEM)");
        }
        return;
    }

    for (i = 0; i < MUTEX_DBG_MAX; i++) {
        __atomic_store_n(&fresh[i].key, (const k_mutex_t *)NULL, __ATOMIC_RELAXED);
        __atomic_store_n(&fresh[i].name, (const char *)NULL, __ATOMIC_RELAXED);
        __atomic_store_n(&fresh[i].owner_pid, 0u, __ATOMIC_RELAXED);
        __atomic_store_n(&fresh[i].depth, 0u, __ATOMIC_RELAXED);
    }

    g_mutex_dbg = fresh;
#endif
}

static void mutex_dbg_register(k_mutex_t *mutex)
{
    k_u16_t i;

    if (mutex == NULL || g_mutex_dbg == NULL) {
        return;
    }

    k_port_enter_critical();
    for (i = 0; i < g_mutex_dbg_count; i++) {
        if (__atomic_load_n(&g_mutex_dbg[i].key, __ATOMIC_RELAXED) == mutex) {
            __atomic_store_n(&g_mutex_dbg[i].name, mutex->name, __ATOMIC_RELAXED);
            k_port_exit_critical();
            return;
        }
    }
    if (g_mutex_dbg_count < MUTEX_DBG_MAX) {
        k_u16_t slot = g_mutex_dbg_count;
        __atomic_store_n(&g_mutex_dbg[slot].key, mutex, __ATOMIC_RELAXED);
        __atomic_store_n(&g_mutex_dbg[slot].name, mutex->name, __ATOMIC_RELAXED);
        __atomic_store_n(&g_mutex_dbg[slot].owner_pid, 0u, __ATOMIC_RELAXED);
        __atomic_store_n(&g_mutex_dbg[slot].depth, 0u, __ATOMIC_RELAXED);
        __atomic_store_n(&g_mutex_dbg_count, (k_u16_t)(slot + 1u), __ATOMIC_RELEASE);
    }
    k_port_exit_critical();
}

static void mutex_dbg_update(k_mutex_t *mutex, k_u32_t owner_pid, k_u16_t depth)
{
    k_u16_t count = __atomic_load_n(&g_mutex_dbg_count, __ATOMIC_RELAXED);
    k_u16_t i;

    if (mutex == NULL || g_mutex_dbg == NULL) {
        return;
    }

    if (count > MUTEX_DBG_MAX) {
        count = MUTEX_DBG_MAX;
    }

    for (i = 0; i < count; i++) {
        if (__atomic_load_n(&g_mutex_dbg[i].key, __ATOMIC_RELAXED) == mutex) {
            __atomic_store_n(&g_mutex_dbg[i].owner_pid, owner_pid, __ATOMIC_RELAXED);
            __atomic_store_n(&g_mutex_dbg[i].depth, depth, __ATOMIC_RELAXED);
            __atomic_store_n(&g_mutex_dbg[i].name, mutex->name, __ATOMIC_RELAXED);
            return;
        }
    }
}

k_size_t k_mutex_debug_snapshot(struct k_mutex_debug_info *out, k_size_t max)
{
    k_size_t n = 0;
    k_u16_t count = __atomic_load_n(&g_mutex_dbg_count, __ATOMIC_RELAXED);
    k_u16_t i;

    if (out == NULL || max == 0u || g_mutex_dbg == NULL) {
        return 0u;
    }

    if (count > MUTEX_DBG_MAX) {
        count = MUTEX_DBG_MAX;
    }

    for (i = 0; i < count && n < max; i++) {
        out[n].name = __atomic_load_n(&g_mutex_dbg[i].name, __ATOMIC_RELAXED);
        out[n].owner_pid = __atomic_load_n(&g_mutex_dbg[i].owner_pid, __ATOMIC_RELAXED);
        out[n].depth = __atomic_load_n(&g_mutex_dbg[i].depth, __ATOMIC_RELAXED);
        n++;
    }

    return n;
}

static k_port_mutex_t *mutex_handle(k_mutex_t *mutex)
{
    k_port_mutex_t *fresh;

    if (mutex == NULL) {
        return NULL;
    }

    if (mutex->handle != NULL) {
        return (k_port_mutex_t *)mutex->handle;
    }

    fresh = k_port_mutex_create();
    if (fresh == NULL) {
        return NULL;
    }

    k_port_enter_critical();

    if (mutex->handle == NULL) {
        mutex->handle = fresh;
        fresh = NULL;
    }

    k_port_exit_critical();

    if (fresh != NULL) {
        k_port_mutex_destroy(fresh);
    }

    if (mutex->handle != NULL) {
        mutex_dbg_register(mutex);
    }

    return (k_port_mutex_t *)mutex->handle;
}

int k_mutex_lock(k_mutex_t *mutex)
{
    k_port_mutex_t *handle;
    k_u32_t depth = k_port_critical_depth();
    struct task *self;

    if (depth > 0u) {
        struct task *t = k_port_task_current();
        kerror("lock: [LOCKORDER] cpu %u depth %u task %s taking mutex %p",
               (unsigned)k_port_cpu_id(), (unsigned)depth, t != NULL ? t->name : "<none>",
               (void *)mutex);
    }

    handle = mutex_handle(mutex);

    if (handle == NULL) {
        return -1;
    }

    if (k_port_mutex_lock(handle) != 0) {
        return -1;
    }

    self = k_port_task_current();
    __atomic_store_n(&mutex->owner_pid, self != NULL ? self->pid : 0u, __ATOMIC_RELAXED);
    {
        k_u16_t d = __atomic_add_fetch(&mutex->depth, 1u, __ATOMIC_RELAXED);
        mutex_dbg_update(mutex, __atomic_load_n(&mutex->owner_pid, __ATOMIC_RELAXED), d);
    }
    return 0;
}

int k_mutex_unlock(k_mutex_t *mutex)
{
    k_u16_t prev;

    if (mutex == NULL || mutex->handle == NULL) {
        return -1;
    }

    prev = __atomic_load_n(&mutex->depth, __ATOMIC_RELAXED);
    if (prev > 0u) {
        k_u16_t now = __atomic_sub_fetch(&mutex->depth, 1u, __ATOMIC_RELAXED);
        if (now == 0u) {
            __atomic_store_n(&mutex->owner_pid, 0u, __ATOMIC_RELAXED);
        }
        mutex_dbg_update(mutex, __atomic_load_n(&mutex->owner_pid, __ATOMIC_RELAXED), now);
    }

    return k_port_mutex_unlock((k_port_mutex_t *)mutex->handle);
}

int k_mutex_destroy(k_mutex_t *mutex)
{
    k_u16_t i;

    if (mutex == NULL || mutex->handle == NULL) {
        return -1;
    }

    if (k_port_mutex_destroy((k_port_mutex_t *)mutex->handle) != 0) {
        /* The lock is held: it stays, and the caller keeps it. */
        return -1;
    }

    k_port_enter_critical();
    if (g_mutex_dbg != NULL) {
        for (i = 0; i < g_mutex_dbg_count; i++) {
            if (__atomic_load_n(&g_mutex_dbg[i].key, __ATOMIC_RELAXED) == mutex) {
                k_u16_t last = (k_u16_t)(g_mutex_dbg_count - 1u);
                struct mutex_dbg_entry moved;

                /* Copy through locals: a struct assignment would write the
                 * fields of the registry non-atomically, which the watchdog
                 * snapshot could observe from another core. */
                moved.key = __atomic_load_n(&g_mutex_dbg[last].key, __ATOMIC_RELAXED);
                moved.name = __atomic_load_n(&g_mutex_dbg[last].name, __ATOMIC_RELAXED);
                moved.owner_pid = __atomic_load_n(&g_mutex_dbg[last].owner_pid, __ATOMIC_RELAXED);
                moved.depth = __atomic_load_n(&g_mutex_dbg[last].depth, __ATOMIC_RELAXED);

                __atomic_store_n(&g_mutex_dbg[i].key, moved.key, __ATOMIC_RELAXED);
                __atomic_store_n(&g_mutex_dbg[i].name, moved.name, __ATOMIC_RELAXED);
                __atomic_store_n(&g_mutex_dbg[i].owner_pid, moved.owner_pid, __ATOMIC_RELAXED);
                __atomic_store_n(&g_mutex_dbg[i].depth, moved.depth, __ATOMIC_RELAXED);

                __atomic_store_n(&g_mutex_dbg[last].key, (const k_mutex_t *)NULL, __ATOMIC_RELAXED);
                __atomic_store_n(&g_mutex_dbg[last].name, (const char *)NULL, __ATOMIC_RELAXED);
                __atomic_store_n(&g_mutex_dbg[last].owner_pid, 0u, __ATOMIC_RELAXED);
                __atomic_store_n(&g_mutex_dbg[last].depth, 0u, __ATOMIC_RELAXED);
                __atomic_store_n(&g_mutex_dbg_count, last, __ATOMIC_RELEASE);
                break;
            }
        }
    }
    k_port_exit_critical();

    mutex->handle = NULL;
    __atomic_store_n(&mutex->owner_pid, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&mutex->depth, 0u, __ATOMIC_RELAXED);

    return 0;
}
