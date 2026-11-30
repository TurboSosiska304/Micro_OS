/*
 * The persistence of a live read-only root (plan 2.6 D3).
 *
 * A live medium has an immutable root: /etc, /home and /var/log must survive
 * on a separate writable volume. The VFS redirects those paths to /persist
 * when the root is read-only and /persist is mounted read-write. An installed
 * writable root needs no redirect.
 */
#include "ktest.h"
#include "tests/tests.h"

#include <string.h>

#include "kernel/blockdev.h"
#include "kernel/errno.h"
#include "kernel/sysinfo.h"
#include "kernel/vfs.h"
#include "mfs/mfs.h"
#include "mfs/mfs_vfs.h"
#include "ramfs/ramfs_vfs.h"
#include "mfs/mfs_ram_device.h"

static struct mfs_ram_device g_memory;
static struct k_blockdev g_root;
static struct k_blockdev_ops g_gate_ops;
static int (*g_gate_read)(void *ctx, k_u32_t sector, void *buf, k_size_t count);
static int (*g_gate_write)(void *ctx, k_u32_t sector, const void *buf, k_size_t count);
static bool g_gate_open;

static int gated_read(void *ctx, k_u32_t sector, void *buf, k_size_t count)
{
    return g_gate_read(ctx, sector, buf, count);
}

static int gated_write(void *ctx, k_u32_t sector, const void *buf, k_size_t count)
{
    return g_gate_open ? g_gate_write(ctx, sector, buf, count) : -1;
}

static int gated_writes(void *ctx, bool open)
{
    K_UNUSED(ctx);
    g_gate_open = open;
    return 0;
}

static void cleanup(void)
{
    (void)vfs_umount("/persist");
    (void)vfs_umount("/");
    (void)vfs_unregister_type("ramfs");
    (void)ramfs_vfs_reset();
    (void)k_blockdev_unregister(&g_root);
    mfs_ram_free(&g_memory);
}

static void setup_ro_root(void)
{
    cleanup();
    KT_CHECK_INT_EQ(mfs_ram_init(&g_memory, 256u), 0);
    mfs_ram_device(&g_memory, &g_root);
    g_root.name = "proot";
    g_gate_read = g_root.ops->read;
    g_gate_write = g_root.ops->write;
    g_gate_ops = *g_root.ops;
    g_gate_ops.read = gated_read;
    g_gate_ops.write = gated_write;
    g_gate_ops.writes = gated_writes;
    g_root.ops = &g_gate_ops;
    g_gate_open = true;
    KT_CHECK_INT_EQ(mfs_format(&g_root, 64), MFS_OK);
    KT_CHECK_INT_EQ(k_blockdev_register(&g_root), 0);
    KT_CHECK_INT_EQ(mfs_vfs_register_type(), 0);
    KT_CHECK_INT_EQ(vfs_mount_type("/", "mfs", "proot"), 0);
    KT_CHECK_INT_EQ(vfs_mkdir_p("/etc"), 0);
    KT_CHECK_INT_EQ(vfs_mkdir_p("/persist"), 0);
    KT_CHECK_INT_EQ(vfs_mount_root_writes("/", "proot"), KERR_ROFS);
    KT_CHECK(vfs_mount_is_read_only(0));
}

static void write_file(const char *path, const char *text)
{
    struct vfs_file file;
    k_u8_t priv[VFS_FILE_DATA_SIZE];
    k_size_t len = strlen(text);
    int rc;

    rc = vfs_open(path, VFS_O_WRONLY | VFS_O_CREAT | VFS_O_TRUNC, &file, priv);
    KT_CHECK_INT_EQ(rc, 0);

    if (rc != 0) {
        return;
    }

    KT_CHECK_INT_EQ(vfs_write(&file, text, len), (int)len);
    KT_CHECK_INT_EQ(vfs_close(&file), 0);
}

static void read_file(const char *path, char *out, k_size_t size)
{
    struct vfs_file file;
    k_u8_t priv[VFS_FILE_DATA_SIZE];
    int rc;

    rc = vfs_open(path, VFS_O_RDONLY, &file, priv);
    KT_CHECK_INT_EQ(rc, 0);

    if (rc != 0) {
        out[0] = '\0';
        return;
    }

    rc = vfs_read(&file, out, size - 1u);
    KT_CHECK(rc >= 0);
    out[rc] = '\0';
    KT_CHECK_INT_EQ(vfs_close(&file), 0);
}

static void test_live_ro_root_persistence(void)
{
    char buf[64];

    ktest_begin("persist: live ro root redirects /etc,/home,/var/log to /persist");

    setup_ro_root();
    KT_CHECK_INT_EQ(ramfs_vfs_register_type(), 0);
    KT_CHECK_INT_EQ(vfs_mount_type("/persist", "ramfs", NULL), 0);
    KT_CHECK_INT_EQ(vfs_mkdir_p("/persist/etc"), 0);
    KT_CHECK_INT_EQ(vfs_mkdir_p("/persist/home"), 0);
    KT_CHECK_INT_EQ(vfs_mkdir_p("/persist/var/log"), 0);

    write_file("/etc/display", "scale=2\n");
    read_file("/etc/display", buf, sizeof(buf));
    KT_CHECK_STR_EQ(buf, "scale=2\n");

    /* The file lives on the persistence volume, not on the ro root. */
    read_file("/persist/etc/display", buf, sizeof(buf));
    KT_CHECK_STR_EQ(buf, "scale=2\n");

    write_file("/home/note.txt", "hello\n");
    read_file("/home/note.txt", buf, sizeof(buf));
    KT_CHECK_STR_EQ(buf, "hello\n");
    read_file("/persist/home/note.txt", buf, sizeof(buf));
    KT_CHECK_STR_EQ(buf, "hello\n");

    write_file("/var/log/boot.log", "ok\n");
    read_file("/var/log/boot.log", buf, sizeof(buf));
    KT_CHECK_STR_EQ(buf, "ok\n");
    read_file("/persist/var/log/boot.log", buf, sizeof(buf));
    KT_CHECK_STR_EQ(buf, "ok\n");

    cleanup();
}

static void test_installed_root_no_redirect(void)
{
    char buf[64];
    struct vfs_stat st;

    ktest_begin("persist: writable root keeps /etc on root (no redirect)");

    cleanup();
    KT_CHECK_INT_EQ(mfs_ram_init(&g_memory, 256u), 0);
    mfs_ram_device(&g_memory, &g_root);
    g_root.name = "iroot";
    KT_CHECK_INT_EQ(mfs_format(&g_root, 64), MFS_OK);
    KT_CHECK_INT_EQ(k_blockdev_register(&g_root), 0);
    KT_CHECK_INT_EQ(mfs_vfs_register_type(), 0);
    KT_CHECK_INT_EQ(vfs_mount_type("/", "mfs", "iroot"), 0);
    KT_CHECK_INT_EQ(vfs_mkdir_p("/etc"), 0);
    KT_CHECK_INT_EQ(vfs_mkdir_p("/persist"), 0);

    KT_CHECK_INT_EQ(ramfs_vfs_register_type(), 0);
    KT_CHECK_INT_EQ(vfs_mount_type("/persist", "ramfs", NULL), 0);
    KT_CHECK_INT_EQ(vfs_mkdir_p("/persist/etc"), 0);

    write_file("/etc/display", "scale=1\n");
    read_file("/etc/display", buf, sizeof(buf));
    KT_CHECK_STR_EQ(buf, "scale=1\n");

    /* With a writable root, /etc is not redirected to /persist. */
    KT_CHECK_INT_EQ(vfs_stat("/persist/etc/display", &st), KERR_NOENT);

    cleanup();
}

static void test_live_ro_root_no_persist(void)
{
    struct vfs_file file;
    k_u8_t priv[VFS_FILE_DATA_SIZE];
    int rc;

    ktest_begin("persist: live ro root without /persist refuses /etc writes");

    setup_ro_root();

    rc = vfs_open("/etc/display", VFS_O_WRONLY | VFS_O_CREAT | VFS_O_TRUNC, &file, priv);
    KT_CHECK(rc != 0);

    cleanup();
}

void test_persist_live(void)
{
    /*
     * The persistence volume of the case is the ramfs, and the ramfs gives no
     * byte of a heap smaller than its reserve (RAMFS_RESERVE_KB). Under the
     * address and UB sanitizers the allocator is the sanitizer's and the port
     * cannot measure it - `mallinfo2` describes a heap that is not there - so
     * the reserve is bigger than the free heap and every write answers ENOSPC
     * by the rule and not by a bug. The plain build (`make test`) runs the
     * case, the sanitizer build checks the rest of the suite.
     */
    if (k_sysinfo_heap_free() < (k_size_t)RAMFS_RESERVE_KB * 1024u) {
        ktest_begin("persist: skipped, the heap is under the reserve of the ramfs");
        KT_CHECK(1);
        return;
    }

    test_live_ro_root_persistence();
    test_installed_root_no_redirect();
    test_live_ro_root_no_persist();
}
