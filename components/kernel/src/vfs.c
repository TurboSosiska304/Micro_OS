#include "kernel/vfs.h"

#include <stdio.h>

#include <string.h>

#include "kernel/blockdev.h"
#include "kernel/errno.h"
#include "kernel/log.h"
#include "kernel/task.h"
#include "kernel/volume.h"

struct mount {
    char point[VFS_PATH_MAX];
    const struct vfs_operations *ops;
    void *ctx;
    /* The volume behind the mount and the type that mounted it, for the
     * report of /proc and for the door of the writes (ADR 0041 §2). The
     * virtual filesystems and the mounts a type makes for itself have no
     * device. */
    const struct k_blockdev *dev;
    char type[VFS_TYPE_NAME_MAX + 1];
    /* Whether the mount asked for the writes and was allowed them. A mount
     * of a medium with a door starts read-only; the root of the boot is
     * mounted and then asked (k_root_mount), the other volumes before their
     * mount (vfs_mount_type_write). */
    bool rw;
};

#define VFS_MAX_FILES 16
static struct mount g_mounts[VFS_MAX_MOUNTS];
static k_size_t g_count;
static struct vfs_fs_type g_types[VFS_MAX_TYPES];
static k_size_t g_type_count;

static int stat_raw(const char *path, struct vfs_stat *out);
static int mount_point_check(const char *point);
static k_u32_t caller_uid(void);
static k_u32_t caller_gid(void);

/*
 * Whether a point is the path of a mount: an absolute path, without a
 * trailing slash (the root is the exception) and without an empty part. A
 * point the VFS cannot store is no point at all, not a name that is cut to
 * the size of the table.
 */
static bool point_is_clean(const char *point)
{
    k_size_t len;
    k_size_t i;

    if (point == NULL || point[0] != '/') {
        return false;
    }

    len = strlen(point);
    if (len >= VFS_PATH_MAX) {
        return false;
    }

    if (len > 1 && point[len - 1] == '/') {
        return false;
    }

    for (i = 1; i < len; i++) {
        if (point[i] == '/' && point[i - 1] == '/') {
            return false;
        }
    }

    return true;
}

static void copy_str(char *dst, k_size_t size, const char *src)
{
    k_size_t len;

    if (size == 0) {
        return;
    }

    if (src == NULL) {
        dst[0] = '\0';
        return;
    }

    len = strlen(src);
    if (len >= size) {
        len = size - 1;
    }
    memcpy(dst, src, len);
    dst[len] = '\0';
}

int vfs_mount(const char *point, const struct vfs_operations *ops, void *ctx)
{
    struct mount *slot = NULL;
    k_size_t i;
    int rc;

    if (!point_is_clean(point) || ops == NULL) {
        return KERR_INVAL;
    }

    for (i = 0; i < g_count; i++) {
        if (strcmp(g_mounts[i].point, point) == 0) {
            /*
             * The very same filesystem may be mounted again: a volume kept
             * in a static slot replaces itself after the medium was read
             * again (fat_vfs_mount does). Another filesystem at the same
             * point is a mistake of the caller and not a mount: hiding a
             * mounted tree without a word is how the data below it gets
             * forgotten.
             */
            if (g_mounts[i].ops != ops || g_mounts[i].ctx != ctx) {
                return KERR_BUSY;
            }

            g_mounts[i].ops = ops;
            g_mounts[i].ctx = ctx;
            return 0;
        }
    }

    rc = mount_point_check(point);
    if (rc != 0) {
        return rc;
    }

    if (g_count >= VFS_MAX_MOUNTS) {
        kerror("vfs: there is no room for another filesystem");
        return KERR_NOSPC;
    }

    slot = &g_mounts[g_count];
    copy_str(slot->point, sizeof(slot->point), point);
    slot->ops = ops;
    slot->ctx = ctx;
    /*
     * A filesystem that mounts itself is writable: the door of ADR 0041 is
     * a property of a medium a controller found, and the VFS knows nothing
     * of such a door. A mount of a type - the way every volume of a disk
     * arrives - starts read-only and is asked for the writes by the caller
     * that has the medium.
     */
    slot->dev = NULL;
    slot->type[0] = '\0';
    slot->rw = true;
    g_count++;

    kinfo("vfs: '%s' is mounted", slot->point);

    return 0;
}

int vfs_umount(const char *point)
{
    k_size_t i;
    k_size_t j;

    /* Mounting and unmounting are acts of the administrator of the machine. */
    if (caller_uid() != VFS_UID) {
        return KERR_PERM;
    }

    if (!point_is_clean(point)) {
        return KERR_INVAL;
    }

    for (i = 0; i < g_count; i++) {
        if (strcmp(g_mounts[i].point, point) == 0) {
            int rc = 0;

            /*
             * A filesystem mounted below the point hangs from its
             * directory: taking the directory out of the tree first would
             * leave the mount with no place to be listed. The root is the
             * exception - /proc and /dev do not live on its volume, and
             * the boot of the board reformats the volume of `/` while they
             * stay mounted.
             */
            if (strcmp(point, "/") != 0) {
                for (j = 0; j < g_count; j++) {
                    k_size_t len = strlen(point);

                    if (j == i || strncmp(g_mounts[j].point, point, len) != 0) {
                        continue;
                    }

                    if (g_mounts[j].point[len] == '/') {
                        return KERR_BUSY;
                    }
                }
            }

            if (g_mounts[i].ops->umount != NULL) {
                rc = g_mounts[i].ops->umount(g_mounts[i].ctx);
                if (rc != 0) {
                    return rc;
                }
            }

            /*
             * The door of the writes belongs to the mount that asked for
             * it: a volume that leaves the tree is read-only again until
             * another mount asks (ADR 0041 §2). The filesystem above has
             * written what it held a line ago, so nothing is lost here.
             */
            if (g_mounts[i].rw && g_mounts[i].dev != NULL) {
                (void)k_blockdev_writes(g_mounts[i].dev, false);
            }

            kinfo("vfs: '%s' is unmounted", g_mounts[i].point);

            for (; i + 1 < g_count; i++) {
                g_mounts[i] = g_mounts[i + 1];
            }
            g_count--;
            return 0;
        }
    }

    return KERR_NOENT;
}

int vfs_register_type(const char *name, vfs_mount_fn mount)
{
    k_size_t len;
    k_size_t i;

    if (name == NULL || mount == NULL) {
        return KERR_INVAL;
    }

    len = strlen(name);
    if (len == 0 || len > VFS_TYPE_NAME_MAX) {
        return KERR_INVAL;
    }

    for (i = 0; i < g_type_count; i++) {
        if (strcmp(g_types[i].name, name) == 0) {
            g_types[i].mount = mount;
            return 0;
        }
    }

    if (g_type_count >= VFS_MAX_TYPES) {
        kerror("vfs: there is no room for another type of filesystem");
        return KERR_NOSPC;
    }

    memcpy(g_types[g_type_count].name, name, len + 1);
    g_types[g_type_count].mount = mount;
    g_type_count++;

    kinfo("vfs: the type '%s' is registered", name);

    return 0;
}

int vfs_unregister_type(const char *name)
{
    k_size_t i;

    if (name == NULL) {
        return KERR_INVAL;
    }

    for (i = 0; i < g_type_count; i++) {
        if (strcmp(g_types[i].name, name) == 0) {
            for (; i + 1 < g_type_count; i++) {
                g_types[i] = g_types[i + 1];
            }
            g_type_count--;
            return 0;
        }
    }

    return KERR_NOENT;
}

k_size_t vfs_type_count(void)
{
    return g_type_count;
}

const char *vfs_type_name(k_size_t index)
{
    if (index >= g_type_count) {
        return NULL;
    }

    return g_types[index].name;
}

int vfs_type_find(const char *name)
{
    k_size_t i;

    if (name == NULL) {
        return -1;
    }

    for (i = 0; i < g_type_count; i++) {
        if (strcmp(g_types[i].name, name) == 0) {
            return (int)i;
        }
    }

    return -1;
}

/* The slot of a mounted point, NULL when nothing is there. */
static struct mount *mount_at(const char *point)
{
    k_size_t i;

    for (i = 0; i < g_count; i++) {
        if (strcmp(g_mounts[i].point, point) == 0) {
            return &g_mounts[i];
        }
    }

    return NULL;
}

/*
 * The two mounts of a type: the one every caller had and the one that asks
 * for the writes (ADR 0041 §2).
 *
 * The rule is asked by the writing mount and before the type reads the
 * volume: a medium of another system, or a volume of this system that
 * /etc/volumes does not name, is KERR_ROFS and no filesystem sees it. A
 * medium without the door of the writes (the memory of the machine, the
 * flash, the image of the tests) is mounted as it always was: there is no
 * rule to ask and no controller to open.
 *
 * A listing mount of a medium with the door leaves it closed: the disk
 * stays as the boot found it, and /proc/mounts says `ro` for the volume.
 */
static int mount_type(const char *point, const char *type, const char *device, bool write,
                      bool force)
{
    k_size_t i;
    struct mount *slot;
    const struct k_blockdev *dev = NULL;
    int index;
    int rc;

    /*
     * The table of the volumes is the machine, not one user's view of it:
     * only root changes it, and the answer names the privilege before the
     * type of the argument. vfs_mount() itself stays open: it is what the
     * mount function of a type calls once this door has let it through.
     */
    if (caller_uid() != VFS_UID) {
        return KERR_PERM;
    }

    if (!point_is_clean(point) || type == NULL) {
        return KERR_INVAL;
    }

    /*
     * The type is looked up before anything else happens: an image without
     * the reader is a broken configuration, and the answer must name that
     * and not the point of a volume that was never going to be read.
     */
    index = vfs_type_find(type);
    if (index < 0) {
        kerror("vfs: there is no type '%s'", type);
        return KERR_INVAL;
    }

    /*
     * The point is checked here and not only in the mount function of the
     * type: a type that has already read a volume would have to undo it
     * when the point is busy. The checks of vfs_mount() happen again when
     * the type comes back, so a caller that ignores this one still gets a
     * tree without a second mount at the same point.
     */
    for (i = 0; i < g_count; i++) {
        if (strcmp(g_mounts[i].point, point) == 0) {
            return KERR_BUSY;
        }
    }

    rc = mount_point_check(point);
    if (rc != 0) {
        return rc;
    }

    if (device != NULL) {
        dev = k_blockdev_find(device);
    }

    if (write && !force && k_blockdev_gated(dev)) {
        struct k_volume_id id;
        const char *why = NULL;

        if (k_volume_identify(dev, &id) != 0) {
            kerror("vfs: the head of %s cannot be read, it is not mounted for writing", device);
            return KERR_ROFS;
        }

        if (!k_volume_may_write(dev, &id, &why)) {
            kwarn("vfs: %s is read-only: %s", device,
                  why != NULL ? why : "the rule of ADR 0041 refuses the writes");
            return KERR_ROFS;
        }
    }

    rc = g_types[index].mount(point, device);
    if (rc != 0) {
        return rc;
    }

    slot = mount_at(point);

    if (slot == NULL) {
        /* A type that returned the success of somebody else did not mount. */
        return KERR_INVAL;
    }

    slot->dev = dev;
    copy_str(slot->type, sizeof(slot->type), type);

    if (k_blockdev_gated(dev)) {
        if (write) {
            rc = k_blockdev_writes(dev, true);

            if (rc != 0) {
                kerror("vfs: %s cannot open its writes (%d), the mount is undone", device, rc);
                (void)vfs_umount(point);
                return rc;
            }

            slot->rw = true;
            kinfo("vfs: %s is mounted at %s, read-write: the rule of ADR 0041 allows it", device,
                  point);
        } else {
            slot->rw = false;
            kinfo("vfs: %s is mounted at %s, read-only: no mount asked for the writes", device,
                  point);
        }
    } else {
        slot->rw = true;
        kinfo("vfs: %s is mounted at %s, read-write", device != NULL ? device : "-", point);
    }

    return 0;
}

int vfs_mount_type(const char *point, const char *type, const char *device)
{
    return mount_type(point, type, device, false, false);
}

int vfs_mount_type_write(const char *point, const char *type, const char *device)
{
    return mount_type(point, type, device, true, false);
}

int vfs_mount_type_write_force(const char *point, const char *type, const char *device)
{
    return mount_type(point, type, device, true, true);
}

/*
 * The root of the boot is mounted before its own /etc can be read: the list
 * of /etc/volumes lives inside the volume that is being mounted. This call
 * is the second half of k_root_mount(): the root is in the tree, so the rule
 * can read the file, and the decision of the boot is taken then.
 *
 * A medium without the door of the writes needs no decision here and keeps
 * the read-write mount every release had. A medium with the door and a
 * refusal keeps the mount and stays read-only, which is the state of a root
 * of another system (an ext2 volume the image can read) and of a volume of
 * this system that /etc/volumes does not name.
 */
int vfs_mount_root_writes(const char *point, const char *device)
{
    struct mount *slot;
    const struct k_blockdev *dev;
    struct k_volume_id id;
    const char *why = NULL;
    int rc;

    if (caller_uid() != VFS_UID) {
        return KERR_PERM;
    }

    slot = mount_at(point);

    if (slot == NULL) {
        return KERR_NOENT;
    }

    dev = k_blockdev_find(device);

    if (dev == NULL) {
        return KERR_NOENT;
    }

    slot->dev = dev;

    if (!k_blockdev_gated(dev)) {
        slot->rw = true;
        return 0;
    }

    if (k_volume_identify(dev, &id) != 0) {
        slot->rw = false;
        (void)k_blockdev_writes(dev, false);
        kwarn("root: the head of %s cannot be read, the root stays read-only", device);
        return KERR_ROFS;
    }

    if (!k_volume_may_write(dev, &id, &why)) {
        slot->rw = false;
        (void)k_blockdev_writes(dev, false);
        kwarn("root: %s is mounted read-only: %s", device,
              why != NULL ? why : "the rule of ADR 0041 refuses the writes");
        return KERR_ROFS;
    }

    rc = k_blockdev_writes(dev, true);
    if (rc != 0) {
        slot->rw = false;
        (void)k_blockdev_writes(dev, false);
        kwarn("root: %s cannot open its writes (error %d), the root stays read-only", device, rc);
        return KERR_ROFS;
    }

    slot->rw = true;
    kinfo("root: %s is mounted read-write, the volume is named in " K_VOLUME_LIST_PATH, device);

    return 0;
}

k_size_t vfs_mount_count(void)
{
    return g_count;
}

const char *vfs_mount_name(k_size_t index)
{
    if (index >= g_count) {
        return NULL;
    }

    return g_mounts[index].point;
}

const char *vfs_mount_device(k_size_t index)
{
    if (index >= g_count || g_mounts[index].dev == NULL) {
        return NULL;
    }

    return g_mounts[index].dev->name;
}

const char *vfs_mount_type_name(k_size_t index)
{
    if (index >= g_count) {
        return NULL;
    }

    return g_mounts[index].type;
}

bool vfs_mount_is_read_only(k_size_t index)
{
    if (index >= g_count) {
        return true;
    }

    return !g_mounts[index].rw;
}

/*
 * The writable persistence of a live read-only root (plan 2.6 D3). A live
 * medium keeps its system image read-only, and the directories that must
 * survive a power cut - /etc, /home and /var/log - live on a separate volume
 * mounted at /persist. The mount of /persist answers those three paths and
 * takes the path as it is, so the volume keeps one /etc, not a /persist/etc
 * inside itself, and no second copy of the path has to be built for the
 * lookup (a shared buffer would be overwritten by the next resolve while the
 * caller still points into it).
 */
static bool persist_active(void)
{
    k_size_t i;
    bool root_ro = false;
    bool persist = false;

    for (i = 0; i < g_count; i++) {
        if (strcmp(g_mounts[i].point, "/") == 0) {
            root_ro = !g_mounts[i].rw;
        }
        if (strcmp(g_mounts[i].point, "/persist") == 0) {
            persist = g_mounts[i].rw;
        }
    }

    return root_ro && persist;
}

/*
 * The path a live machine really means: /etc, /home and /var/log belong to the
 * persistence volume, the rest of the path is the same. The caller owns the
 * buffer, so the translated path lives as long as the call and no two lookups
 * share one string.
 */
static const char *persist_path(const char *path, char *buf, k_size_t size)
{
    static const char *const prefixes[] = {"/etc", "/home", "/var/log"};
    k_size_t i;

    if (path == NULL || buf == NULL || size == 0 || !persist_active()) {
        return path;
    }

    for (i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); i++) {
        k_size_t len = strlen(prefixes[i]);

        if (strncmp(path, prefixes[i], len) != 0) {
            continue;
        }

        if (path[len] != '\0' && path[len] != '/') {
            continue;
        }

        if (snprintf(buf, size, "/persist%s", path) >= (int)size) {
            return path;
        }

        return buf;
    }

    return path;
}

/*
 * Find the filesystem of a path: the mount with the longest matching
 * prefix. The rest of the path belongs to the filesystem.
 */
static const struct mount *resolve(const char *path, const char **relative)
{
    const struct mount *best = NULL;
    k_size_t best_len = 0;
    k_size_t i;

    if (path == NULL) {
        return NULL;
    }

    for (i = 0; i < g_count; i++) {
        k_size_t len = strlen(g_mounts[i].point);

        if (strncmp(path, g_mounts[i].point, len) != 0) {
            continue;
        }

        /*
         * The point has to be a whole directory of the path. The root is
         * the prefix of every path, so it always matches.
         */
        if (len > 1 && path[len] != '\0' && path[len] != '/') {
            continue;
        }

        if (best == NULL || len > best_len) {
            best = &g_mounts[i];
            best_len = len;
        }
    }

    if (best == NULL) {
        return NULL;
    }

    if (relative != NULL) {
        const char *rest = path + best_len;

        if (*rest == '\0') {
            *relative = "/";
        } else {
            *relative = rest;
        }
    }

    return best;
}

/* The bits of one triad of a mode: read, write, execute. */
#define VFS_MODE_EXEC 01u
#define VFS_MODE_WRITE 02u
#define VFS_MODE_TRIAD 07u

/*
 * The uid the call is made for. A task without a record is the boot of the
 * kernel before the scheduler runs, which is root; the credentials of a task
 * are its own and change only through setuid, which root starts.
 */
static k_u32_t caller_uid(void)
{
    struct task *self = task_self();

    return (self != NULL) ? task_get_uid(self) : VFS_UID;
}

/*
 * The gid the call is made for, from the same record and by the same rule: a
 * task without one is the boot of the kernel, which is the group of root.
 */
static k_u32_t caller_gid(void)
{
    struct task *self = task_self();

    return (self != NULL) ? task_get_gid(self) : VFS_UID;
}

/*
 * The bits of a mode that decide for the caller. Root passes every triad; a
 * task whose uid is the owner of the object reads the triad of the owner; a
 * task of another uid whose gid is the group of the object reads the triad of
 * the group; every other task reads the triad of the others. The order is the
 * order of POSIX: the owner triad is the answer for the owner even when the
 * group triad would be wider, and a filesystem that keeps no group answers
 * zero, which is the group of root and therefore matches no task that is not
 * root - exactly the answer of "no group" before the group was stored.
 *
 * The bypass of root is the rule of POSIX with the one exception of the
 * execute bit, which the caller of execve checks itself: root runs a file
 * that has an x bit for somebody, not a file with no x bit at all.
 */
k_u32_t vfs_access_bits(const struct vfs_stat *info)
{
    k_u32_t uid = caller_uid();

    if (uid == VFS_UID) {
        return VFS_MODE_TRIAD;
    }

    if (info->owner == uid) {
        return (info->mode >> 6) & 7u;
    }

    if (info->group != VFS_UID && info->group == caller_gid()) {
        return (info->mode >> 3) & 7u;
    }

    return info->mode & 7u;
}

/*
 * The write bit of the directory an entry lives in.
 *
 * Creating, removing and renaming an entry is an act on the directory and
 * not on the entry: POSIX asks for the write bit of the parent, and a
 * system that skipped it let a task of uid 7 delete /etc/passwd and write
 * its own /etc/shadow - the account bypass the cleanroom of 1.6 found.
 * A filesystem that keeps no modes answers a zeroed one, and a zero is not
 * "nobody may touch it": that is the rule of this file for the virtual
 * filesystems, and this check keeps it.
 */
static int dir_write_check(const char *path)
{
    char parent[VFS_PATH_MAX];
    struct vfs_stat info;
    const char *slash;
    k_size_t len;
    int rc;

    if (caller_uid() == VFS_UID || path == NULL) {
        return 0;
    }

    /* The parent of "/a/b" is "/a", of "/a" is "/", of "a" is ".". */
    slash = NULL;
    for (len = 0; path[len] != '\0' && len < sizeof(parent); len++) {
        if (path[len] == '/') {
            slash = &path[len];
        }
    }

    if (slash == NULL) {
        (void)copy_str(parent, sizeof(parent), ".");
    } else if (slash == path) {
        (void)copy_str(parent, sizeof(parent), "/");
    } else {
        k_size_t n = (k_size_t)(slash - path);

        if (n >= sizeof(parent)) {
            return KERR_NAMETOOLONG;
        }
        memcpy(parent, path, n);
        parent[n] = '\0';
    }

    /*
     * A name the VFS cannot resolve on its own - a relative one, which the
     * caller of the library has already walked - is not a refusal here: the
     * door that follows answers the real error of the name.
     */
    rc = stat_raw(parent, &info);
    if (rc != 0) {
        return 0;
    }

    if (info.mode != 0u && (vfs_access_bits(&info) & VFS_MODE_WRITE) == 0u) {
        return KERR_PERM;
    }

    return 0;
}

/*
 * The information about an object, without the walk of the path around it.
 * The public vfs_stat() checks the directories of the path first and then
 * asks here, so this is the call that the walk itself may use: a walk that
 * went through vfs_stat() would walk the same path again, for ever.
 */
static int stat_raw(const char *path, struct vfs_stat *out)
{
    const struct mount *m = resolve(path, NULL);
    int rc;

    if (m == NULL) {
        return KERR_NOENT;
    }

    if (out == NULL) {
        return KERR_INVAL;
    }

    if (m->ops->stat == NULL) {
        return KERR_NOTSUP;
    }

    /*
     * The answer is zeroed before the filesystem fills it: a filesystem that
     * keeps no modes leaves the zero that says so, and the bytes of the
     * answer are the same for every call - stat is copied to the memory of
     * the caller whole, padding included.
     */
    memset(out, 0, sizeof(*out));

    rc = m->ops->stat(m->ctx, path, out);

    return rc;
}

/*
 * The information about an object with the moments of a change. A
 * filesystem that keeps no time is read through its stat operation: the
 * two moments stay zero, which is the "unknown" of the contract and not a
 * moment of 1970.
 */
static int statx_raw(const char *path, struct vfs_statx *out)
{
    const struct mount *m = resolve(path, NULL);
    int rc;

    if (m == NULL) {
        return KERR_NOENT;
    }

    if (out == NULL) {
        return KERR_INVAL;
    }

    memset(out, 0, sizeof(*out));

    if (m->ops->statx != NULL) {
        rc = m->ops->statx(m->ctx, path, out);
        return rc;
    }

    if (m->ops->stat != NULL) {
        struct vfs_stat info;

        rc = m->ops->stat(m->ctx, path, &info);
        if (rc != 0) {
            return rc;
        }

        out->inode = info.inode;
        out->type = info.type;
        out->size = info.size;
        out->mode = info.mode;
        out->owner = info.owner;
        out->group = (k_u16_t)info.group;
        out->mtime = 0;
        out->ctime = 0;
        return 0;
    }

    return KERR_NOTSUP;
}

/*
 * The tree around a point that is about to be mounted. A mount point need
 * not exist in the filesystem above it (ADR 0009), and neither does its
 * parent: the VFS shows the mount in the listing of the directory above, so
 * `/mnt/fat` may be the first thing under a /mnt that no record holds. What
 * does exist has to be a directory: a mount hides a directory, never a
 * file.
 */
static int mount_point_check(const char *point)
{
    struct vfs_stat info;
    char parent[VFS_PATH_MAX];
    const char *slash;
    k_size_t len;
    int rc;

    /* The root hangs from nothing and is the tree itself. */
    if (strcmp(point, "/") == 0) {
        return 0;
    }

    slash = strrchr(point, '/');
    len = (k_size_t)(slash - point);
    if (len > 0) {
        memcpy(parent, point, len);
        parent[len] = '\0';

        rc = stat_raw(parent, &info);
        if (rc == 0 && info.type != 2) {
            return KERR_NOTDIR;
        }
        if (rc != 0 && rc != KERR_NOENT) {
            return rc;
        }
    }

    rc = stat_raw(point, &info);
    if (rc == KERR_NOENT) {
        return 0;
    }

    if (rc != 0) {
        return rc;
    }

    return (info.type == 2) ? 0 : KERR_NOTDIR;
}

/*
 * A mount point is a directory of the tree even when the filesystem below
 * it cannot describe it: devfs answers ENOENT for its own root. Such a
 * filesystem keeps no modes, so the search through its root is not denied.
 */
static bool is_mount_point(const char *path)
{
    k_size_t i;

    for (i = 0; i < g_count; i++) {
        if (strcmp(g_mounts[i].point, path) == 0) {
            return true;
        }
    }

    return false;
}

/*
 * One directory of a path has to be searchable by the caller: the walk of a
 * path asks the `x` bit of every directory on the way before the object at
 * the end is looked at. A directory of the mode 0600 therefore cannot let
 * anybody reach its children, and one of 0700 can.
 *
 * A zeroed mode is not "nobody may search it": it means that the filesystem
 * keeps no modes at all (procfs, devfs), and such a directory is walked the
 * way it always was.
 */
static int searchable_check(const char *prefix)
{
    struct vfs_stat info;
    int rc;

    rc = stat_raw(prefix, &info);
    if (rc == KERR_NOENT && is_mount_point(prefix)) {
        return 0;
    }

    if (rc != 0) {
        return rc;
    }

    if (info.type != 2) {
        return KERR_NOTDIR;
    }

    if (info.mode == 0u) {
        return 0;
    }

    return ((vfs_access_bits(&info) & VFS_MODE_EXEC) != 0u) ? 0 : KERR_PERM;
}

/*
 * Walk the directories of a path. The object at the end is not checked: the
 * search bit belongs to the directories that are passed through, not to the
 * one that is named, and the access to the object itself is the business of
 * the call that wants it (open checks the read and the write bits).
 *
 * The walk is the same for a call that creates, removes or changes an object:
 * the parent is the last directory that is passed through, and reaching it is
 * what those calls need. The object itself keeps the check it always had,
 * which belongs to the filesystem and not to the tree above it.
 */
static int path_search_check(const char *path)
{
    char prefix[VFS_PATH_MAX];
    k_size_t len;
    k_size_t i;
    int rc;

    if (path == NULL) {
        return KERR_INVAL;
    }

    len = strlen(path);
    if (len >= sizeof(prefix)) {
        return KERR_NAMETOOLONG;
    }

    /* The root itself is passed through by every other path. */
    if (len <= 1) {
        return 0;
    }

    rc = searchable_check("/");
    if (rc != 0) {
        return rc;
    }

    for (i = 1; i < len; i++) {
        if (path[i] != '/') {
            continue;
        }

        memcpy(prefix, path, i);
        prefix[i] = '\0';

        rc = searchable_check(prefix);
        if (rc != 0) {
            return rc;
        }
    }

    return 0;
}

int vfs_open(const char *path, int flags, struct vfs_file *out, void *priv)
{
    char persist_buf[VFS_PATH_MAX];

    path = persist_path(path, persist_buf, sizeof(persist_buf));
    const struct mount *m = resolve(path, NULL);
    bool creating = false;
    int rc;

    if (m == NULL || out == NULL) {
        return KERR_NOENT;
    }

    if (m->ops->open == NULL) {
        return KERR_NOTSUP;
    }

    rc = path_search_check(path);
    if (rc != 0) {
        return rc;
    }

    /*
     * The exclusive create is decided here, before the filesystem sees the
     * flags: the answer is about the name of the tree and not about the
     * shape of one format. A name that is there is KERR_EXIST and the
     * filesystem is not asked to open it - a second task that raced this
     * one may still have made it, but the open it makes is then a plain
     * create of a name that its own check saw free.
     */
    if ((flags & VFS_O_EXCL) != 0 && (flags & VFS_O_CREAT) != 0) {
        struct vfs_stat existing;

        if (stat_raw(path, &existing) == 0) {
            return KERR_EXIST;
        }
    }

    /*
     * A name that the open is about to make is an entry of a directory, and
     * the entry is the directory's: without the write bit of it, a task of
     * uid 7 made its own file in /etc and then its own /etc/shadow. A file
     * that is already there is not a create: its own bits decide, and they
     * are checked below by the filesystem.
     */
    if ((flags & VFS_O_CREAT) != 0) {
        struct vfs_stat existing;

        if (stat_raw(path, &existing) != 0) {
            rc = dir_write_check(path);
            if (rc != 0) {
                return rc;
            }
            creating = true;
        }
    }

    /* The descriptor of the caller is not initialised: the offset and the
     * size have to start from zero. The private data belongs to the caller:
     * the kernel keeps them with the open file of the task. */
    memset(out, 0, sizeof(*out));
    out->priv = priv;
    out->ops = m->ops;
    out->fs = m->ctx;
    out->flags = flags;

    rc = m->ops->open(m->ctx, path, flags, out);

    if (rc != 0) {
        out->ops = NULL;
        out->fs = NULL;
        return rc;
    }

    /*
     * The owner of a file that the open made is the task that made it (the
     * debt of 1.6): the record of a filesystem is born with the uid of root
     * because a filesystem has no task, and the VFS is the layer that knows
     * who is calling. The gain is a home a person can write in without root
     * taking the file back.
     *
     * The group comes with the owner and by the same act (ADR 0044): the
     * record is born with the group of root and the maker gives it its own
     * gid, so a file of a group is the file of the group a person belongs to.
     * A filesystem that keeps no group says KERR_NOTSUP and the file keeps
     * the zero it was born with.
     *
     * A create of a name that was already there is not a create: neither
     * number moves because somebody opened the file.
     */
    if (creating && caller_uid() != VFS_UID && m->ops->chown != NULL) {
        (void)m->ops->chown(m->ctx, path, caller_uid());
    }

    if (creating && caller_gid() != VFS_UID && m->ops->chgrp != NULL) {
        (void)m->ops->chgrp(m->ctx, path, caller_gid());
    }

    return rc;
}

int vfs_read(struct vfs_file *file, void *buf, k_size_t size)
{
    int rc;

    if (file == NULL || file->ops == NULL) {
        return KERR_INVAL;
    }

    /* A directory is read through readdir, not as a stream of bytes. */
    if ((file->flags & VFS_O_DIRECTORY) != 0) {
        return KERR_ISDIR;
    }

    if (file->ops->read == NULL) {
        return KERR_NOTSUP;
    }

    rc = file->ops->read(file->fs, file, buf, size);

    return rc;
}

int vfs_write(struct vfs_file *file, const void *buf, k_size_t size)
{
    int rc;

    if (file == NULL || file->ops == NULL) {
        return KERR_INVAL;
    }

    /* A directory is read through readdir and never written. */
    if ((file->flags & VFS_O_DIRECTORY) != 0) {
        return KERR_ISDIR;
    }

    if (file->ops->write == NULL) {
        return KERR_NOTSUP;
    }

    rc = file->ops->write(file->fs, file, buf, size);

    return rc;
}

/*
 * The control command of an open file (ADR 0028). The operation is the
 * filesystem's, because the meaning of a request belongs to the object behind
 * the descriptor: `/dev/fb0` takes a screen and a plain file of MicroFS has no
 * command at all. A filesystem that leaves the operation empty answers
 * KERR_INVAL, the number the call answered when it had no commands.
 */
int vfs_ioctl(struct vfs_file *file, k_u32_t request, k_u64_t arg)
{
    if (file == NULL || file->ops == NULL) {
        return KERR_INVAL;
    }

    if (file->ops->ioctl == NULL) {
        return KERR_INVAL;
    }

    return file->ops->ioctl(file->fs, file, request, arg);
}

int vfs_truncate(struct vfs_file *file, k_u64_t size)
{
    int rc;

    if (file == NULL || file->ops == NULL) {
        return KERR_INVAL;
    }

    /* A directory is read through readdir and a pipe is a ring of bytes:
     * neither has a size that a program may change. */
    if ((file->flags & VFS_O_DIRECTORY) != 0) {
        return KERR_ISDIR;
    }

    if ((file->flags & (VFS_O_WRONLY | VFS_O_RDWR)) == 0) {
        return KERR_BADF;
    }

    if (file->ops->truncate == NULL) {
        return KERR_NOTSUP;
    }

    rc = file->ops->truncate(file->fs, file, size);

    return rc;
}

int vfs_fsync(struct vfs_file *file)
{
    int rc;

    if (file == NULL || file->ops == NULL) {
        return KERR_INVAL;
    }

    if (file->ops->fsync == NULL) {
        return KERR_NOTSUP;
    }

    rc = file->ops->fsync(file->fs, file);

    return rc;
}

int vfs_close(struct vfs_file *file)
{
    int rc;

    if (file == NULL || file->ops == NULL) {
        return KERR_INVAL;
    }

    if (file->ops->close == NULL) {
        return KERR_NOTSUP;
    }

    rc = file->ops->close(file->fs, file);

    return rc;
}

/*
 * The name of the mount point `point` when it is a direct child of `dir`,
 * NULL otherwise. The root is the parent of every first level point.
 */
static const char *mount_child_name(const char *dir, const char *point)
{
    k_size_t len = strlen(dir);

    if (len == 1 && dir[0] == '/') {
        if (point[0] != '/' || point[1] == '\0') {
            return NULL;
        }
        if (strchr(point + 1, '/') != NULL) {
            return NULL;
        }
        return point + 1;
    }

    if (strncmp(dir, point, len) != 0 || point[len] != '/') {
        return NULL;
    }
    if (point[len + 1] == '\0' || strchr(point + len + 1, '/') != NULL) {
        return NULL;
    }

    return point + len + 1;
}

static bool already_listed(const struct vfs_dirent *out, k_size_t count, const char *name)
{
    k_size_t i;

    for (i = 0; i < count; i++) {
        if (strcmp(out[i].name, name) == 0) {
            return true;
        }
    }

    return false;
}

int vfs_list(const char *path, struct vfs_dirent *out, k_size_t max, k_size_t *count)
{
    char persist_buf[VFS_PATH_MAX];

    path = persist_path(path, persist_buf, sizeof(persist_buf));
    const struct mount *m = resolve(path, NULL);
    k_size_t used = 0;
    k_size_t i;
    int rc;

    if (out == NULL || count == NULL) {
        return -1;
    }

    *count = 0;

    rc = path_search_check(path);
    if (rc != 0) {
        return rc;
    }

    if (m != NULL) {
        if (m->ops->list == NULL) {
            return KERR_NOTSUP;
        }

        rc = m->ops->list(m->ctx, path, out, max, &used);
        if (rc != 0) {
            return rc;
        }
    }

    /*
     * A filesystem mounted below this directory is a directory of it, even
     * when the filesystem of the directory itself knows nothing about the
     * mount point. This is how /proc and /dev appear in the root.
     */
    for (i = 0; i < g_count && used < max; i++) {
        const char *name = mount_child_name(path, g_mounts[i].point);
        k_size_t nlen;

        if (name == NULL || already_listed(out, used, name)) {
            continue;
        }

        nlen = strlen(name);
        if (nlen > VFS_NAME_MAX) {
            continue;
        }

        memcpy(out[used].name, name, nlen + 1);
        out[used].inode = 0;
        out[used].type = 2;
        out[used].size = 0;
        used++;
    }

    if (m == NULL && used == 0) {
        return -2;
    }

    *count = used;

    return 0;
}

int vfs_readdir(struct vfs_file *file, struct vfs_dirent *out, k_size_t max, k_size_t *count)
{
    int rc;

    if (out == NULL || count == NULL) {
        return KERR_INVAL;
    }

    *count = 0;

    /*
     * The position of a directory lives in the descriptor, so the call has
     * to be the one of a descriptor that was opened with VFS_O_DIRECTORY.
     * Anything else - a file, a filesystem without directories - is not a
     * directory to read.
     */
    if (file == NULL || file->ops == NULL || (file->flags & VFS_O_DIRECTORY) == 0) {
        return KERR_NOTDIR;
    }

    if (file->ops->readdir == NULL) {
        return KERR_NOTSUP;
    }

    rc = file->ops->readdir(file->fs, file, out, max, count);

    return rc;
}

int vfs_stat(const char *path, struct vfs_stat *out)
{
    char persist_buf[VFS_PATH_MAX];

    path = persist_path(path, persist_buf, sizeof(persist_buf));
    int rc;

    rc = path_search_check(path);
    if (rc != 0) {
        return rc;
    }

    return stat_raw(path, out);
}

int vfs_statx(const char *path, struct vfs_statx *out)
{
    char persist_buf[VFS_PATH_MAX];

    path = persist_path(path, persist_buf, sizeof(persist_buf));
    int rc;

    rc = path_search_check(path);
    if (rc != 0) {
        return rc;
    }

    return statx_raw(path, out);
}

int vfs_fstat(struct vfs_file *file, struct vfs_statx *out)
{
    int rc;

    if (file == NULL || out == NULL) {
        return KERR_INVAL;
    }

    if (file->ops == NULL) {
        return KERR_BADF;
    }

    memset(out, 0, sizeof(*out));

    if (file->ops->fstat != NULL) {
        rc = file->ops->fstat(file->fs, file, out);
        return rc;
    }

    return KERR_NOTSUP;
}

int vfs_utime(const char *path, k_u64_t atime, k_u64_t mtime)
{
    char persist_buf[VFS_PATH_MAX];
    const struct mount *m;
    int rc;

    path = persist_path(path, persist_buf, sizeof(persist_buf));
    m = resolve(path, NULL);
    if (m == NULL) {
        return KERR_NOENT;
    }

    rc = path_search_check(path);
    if (rc != 0) {
        return rc;
    }

    if (m->ops->utime == NULL) {
        return KERR_NOTSUP;
    }

    if (!m->rw) {
        return KERR_ROFS;
    }

    rc = dir_write_check(path);
    if (rc != 0) {
        /* Allow if the caller owns the object; simplify to write check failure -> EPERM/EROFS. */
        return rc;
    }

    return m->ops->utime(m->ctx, path, atime, mtime);
}

int vfs_futimens(struct vfs_file *file, k_u64_t atime, k_u64_t mtime)
{
    if (file == NULL) {
        return KERR_INVAL;
    }
    if (file->ops == NULL) {
        return KERR_BADF;
    }
    if (file->ops->futimens == NULL) {
        return KERR_NOTSUP;
    }
    if (file->flags == VFS_O_RDONLY) {
        /* POSIX allows futimens on a read-only fd in some cases, but keep simple. */
    }
    return file->ops->futimens(file->fs, file, atime, mtime);
}

int vfs_mkdir(const char *path)
{
    char persist_buf[VFS_PATH_MAX];

    path = persist_path(path, persist_buf, sizeof(persist_buf));
    const struct mount *m = resolve(path, NULL);
    int rc;

    if (m == NULL) {
        return KERR_NOENT;
    }

    rc = path_search_check(path);
    if (rc != 0) {
        return rc;
    }

    rc = dir_write_check(path);
    if (rc != 0) {
        return rc;
    }

    if (m->ops->mkdir == NULL) {
        return KERR_NOTSUP;
    }

    rc = m->ops->mkdir(m->ctx, path);

    if (rc == 0 && caller_uid() != VFS_UID && m->ops->chown != NULL) {
        /* A directory made by a person is that person's, for the same
         * reason a file is (see vfs_open). */
        (void)m->ops->chown(m->ctx, path, caller_uid());
    }

    if (rc == 0 && caller_gid() != VFS_UID && m->ops->chgrp != NULL) {
        /* And it is of the group of that person (ADR 0044). */
        (void)m->ops->chgrp(m->ctx, path, caller_gid());
    }

    return rc;
}

int vfs_mkdir_p(const char *path)
{
    char persist_buf[VFS_PATH_MAX];

    path = persist_path(path, persist_buf, sizeof(persist_buf));
    char buffer[VFS_PATH_MAX];
    k_size_t len;
    k_size_t i;
    int rc;

    if (path == NULL) {
        return -1;
    }

    len = strlen(path);
    if (len == 0 || len >= sizeof(buffer)) {
        return -1;
    }

    memcpy(buffer, path, len + 1);

    for (i = 1; i <= len; i++) {
        char saved;

        if (buffer[i] != '/' && buffer[i] != '\0') {
            continue;
        }

        saved = buffer[i];
        buffer[i] = '\0';
        rc = vfs_mkdir(buffer);
        buffer[i] = saved;

        if (rc != 0 && rc != -3) {
            return rc;
        }
    }

    return 0;
}

int vfs_statfs(const char *path, struct vfs_statfs *out)
{
    char persist_buf[VFS_PATH_MAX];

    path = persist_path(path, persist_buf, sizeof(persist_buf));
    const struct mount *m = resolve(path, NULL);
    int rc;

    if (m == NULL || out == NULL) {
        return KERR_NOENT;
    }

    if (m->ops->statfs == NULL) {
        return KERR_NOTSUP;
    }

    rc = m->ops->statfs(m->ctx, out);

    return rc;
}

int vfs_unlink(const char *path)
{
    char persist_buf[VFS_PATH_MAX];

    path = persist_path(path, persist_buf, sizeof(persist_buf));
    const struct mount *m = resolve(path, NULL);
    int rc;

    if (m == NULL) {
        return KERR_NOENT;
    }

    rc = path_search_check(path);
    if (rc != 0) {
        return rc;
    }

    rc = dir_write_check(path);
    if (rc != 0) {
        return rc;
    }

    if (m->ops->unlink == NULL) {
        return KERR_NOTSUP;
    }

    rc = m->ops->unlink(m->ctx, path);

    return rc;
}

/*
 * The same object under another name, inside one filesystem. The two paths
 * are walked like the calls above - a directory of the way has to be
 * searchable - and the filesystem of the first decides for the second: two
 * mounts are two volumes, and a copy between them is not a rename.
 */
int vfs_rmdir(const char *path)
{
    char persist_buf[VFS_PATH_MAX];

    path = persist_path(path, persist_buf, sizeof(persist_buf));
    const struct mount *m = resolve(path, NULL);
    int rc;

    if (m == NULL) {
        return KERR_NOENT;
    }

    rc = path_search_check(path);
    if (rc != 0) {
        return rc;
    }

    rc = dir_write_check(path);
    if (rc != 0) {
        return rc;
    }

    if (m->ops->rmdir == NULL) {
        return KERR_NOTSUP;
    }

    return m->ops->rmdir(m->ctx, path);
}

int vfs_rename(const char *from, const char *to)
{
    char persist_from_buf[VFS_PATH_MAX];
    char persist_to_buf[VFS_PATH_MAX];

    from = persist_path(from, persist_from_buf, sizeof(persist_from_buf));
    to = persist_path(to, persist_to_buf, sizeof(persist_to_buf));
    const struct mount *source;
    const struct mount *target;
    int rc;

    if (from == NULL || to == NULL) {
        return KERR_INVAL;
    }

    source = resolve(from, NULL);
    target = resolve(to, NULL);

    if (source == NULL || target == NULL) {
        return KERR_NOENT;
    }

    if (source != target) {
        return KERR_XDEV;
    }

    rc = path_search_check(from);
    if (rc != 0) {
        return rc;
    }

    rc = dir_write_check(from);
    if (rc != 0) {
        return rc;
    }

    rc = dir_write_check(to);
    if (rc != 0) {
        return rc;
    }

    rc = path_search_check(to);
    if (rc != 0) {
        return rc;
    }

    if (source->ops->rename == NULL) {
        return KERR_NOTSUP;
    }

    return source->ops->rename(source->ctx, from, to);
}

int vfs_chmod(const char *path, k_u32_t mode)
{
    char persist_buf[VFS_PATH_MAX];

    path = persist_path(path, persist_buf, sizeof(persist_buf));
    const struct mount *m = resolve(path, NULL);
    struct vfs_stat info;
    int rc;

    if (m == NULL) {
        return KERR_NOENT;
    }

    rc = path_search_check(path);
    if (rc != 0) {
        return rc;
    }

    /*
     * A filesystem without modes answers KERR_NOTSUP, the same as every
     * operation it does not have: the call is not forbidden, the object has
     * no such attribute. A number stored nowhere would be a lie to the
     * caller. The question is asked before the owner of the object, because
     * it is about the filesystem and not about the caller.
     */
    if (m->ops->chmod == NULL) {
        return KERR_NOTSUP;
    }

    if (!m->rw) {
        return KERR_ROFS;
    }

    /*
     * The mode belongs to the owner of the object and to root. A task of
     * another uid cannot reach the object at all, and one that can reach it
     * still cannot change what its bits say.
     */
    rc = stat_raw(path, &info);
    if (rc != 0) {
        return rc;
    }

    if (caller_uid() != VFS_UID && info.owner != caller_uid()) {
        return KERR_PERM;
    }

    rc = m->ops->chmod(m->ctx, path, mode);

    return rc;
}

int vfs_chown(const char *path, k_u32_t owner)
{
    char persist_buf[VFS_PATH_MAX];

    path = persist_path(path, persist_buf, sizeof(persist_buf));
    const struct mount *m = resolve(path, NULL);
    int rc;

    if (m == NULL) {
        return KERR_NOENT;
    }

    rc = path_search_check(path);
    if (rc != 0) {
        return rc;
    }

    /* Giving an object away is the act of root and of nobody else. */
    if (caller_uid() != VFS_UID) {
        return KERR_PERM;
    }

    if (m->ops->chown == NULL) {
        return KERR_NOTSUP;
    }

    if (!m->rw) {
        return KERR_ROFS;
    }

    rc = m->ops->chown(m->ctx, path, owner);

    return rc;
}

int vfs_chgrp(const char *path, k_u32_t group)
{
    char persist_buf[VFS_PATH_MAX];

    path = persist_path(path, persist_buf, sizeof(persist_buf));
    const struct mount *m = resolve(path, NULL);
    struct vfs_stat info;
    int rc;

    if (m == NULL) {
        return KERR_NOENT;
    }

    rc = path_search_check(path);
    if (rc != 0) {
        return rc;
    }

    /*
     * A filesystem without groups answers KERR_NOTSUP before the caller is
     * asked about the object: the answer is about the volume and not about
     * the person, which is the rule of chmod above.
     */
    if (m->ops->chgrp == NULL) {
        return KERR_NOTSUP;
    }

    if (!m->rw) {
        return KERR_ROFS;
    }

    /*
     * Root gives an object to any group; the owner gives it to the group of
     * its own task and to no other (POSIX with one gid per task, ADR 0044).
     * A third task learns KERR_PERM, the same sentence as chmod.
     */
    if (caller_uid() != VFS_UID) {
        rc = stat_raw(path, &info);
        if (rc != 0) {
            return rc;
        }

        if (info.owner != caller_uid() || group != caller_gid()) {
            return KERR_PERM;
        }
    }

    rc = m->ops->chgrp(m->ctx, path, group);

    return rc;
}

const char *vfs_strerror(int error)
{
    k_size_t i;

    /* The refusal of the VFS itself is not a text of a filesystem: the
     * first mounted one may know nothing about it and would translate it
     * into its own "I/O error" (ADR 0009). EBUSY is the choice of the mount
     * table and no filesystem has a word for it. */
    if (error == KERR_NOTSUP) {
        return "operation not supported";
    }

    if (error == KERR_BUSY) {
        return "device or resource busy";
    }

    if (error == KERR_XDEV) {
        return "cross-device rename";
    }

    /* The refusal of the rule of the disks is the kernel's as well: a
     * filesystem that mounts read-only has no word for the reason the mount
     * was refused (ADR 0041 §2). */
    if (error == KERR_ROFS) {
        return "read-only filesystem";
    }

    for (i = 0; i < g_count; i++) {
        if (g_mounts[i].ops->strerror != NULL) {
            return g_mounts[i].ops->strerror(error);
        }
    }

    switch (error) {
    case KERR_NONE:
        return "no error";
    case KERR_PERM:
        return "operation not permitted";
    case KERR_NOENT:
        return "no such file or directory";
    case KERR_EXIST:
        return "file exists";
    case KERR_INVAL:
        return "invalid argument";
    case KERR_NOTSUP:
        return "operation not supported";
    case KERR_BUSY:
        return "device or resource busy";
    case KERR_NOTDIR:
        return "not a directory";
    case KERR_ISDIR:
        return "is a directory";
    case KERR_NOSPC:
        return "no space left on device";
    case KERR_ROFS:
        return "read-only filesystem";
    default:
        return "unknown error";
    }
}

/* --- the table of the volumes of the boot --- */

/* The fields of one line: device, point, type, options. */
#define VFS_FSTAB_FIELDS 4

/* One read of the table; a line is assembled from a few of them. */
#define VFS_FSTAB_READ 64

/*
 * Cut a line into its fields. The whitespace of the table is the blank, the
 * tab and the carriage return of a file written on a machine of another
 * kind; '#' begins a comment that runs to the end of the line. Returns the
 * number of fields, -1 when the line holds more than the four the table
 * knows.
 */
static int fstab_split(char *line, char *fields[VFS_FSTAB_FIELDS])
{
    char *p = line;
    int count = 0;

    while (*p != '\0') {
        while (*p == ' ' || *p == '\t' || *p == '\r') {
            p++;
        }

        if (*p == '\0' || *p == '#') {
            break;
        }

        if (count == VFS_FSTAB_FIELDS) {
            return -1;
        }

        fields[count++] = p;

        while (*p != '\0' && *p != ' ' && *p != '\t' && *p != '\r') {
            p++;
        }

        if (*p != '\0') {
            *p = '\0';
            p++;
        }
    }

    return count;
}

/*
 * One line of the table. A line that mounts a volume answers 1, one that
 * says nothing or that could not be mounted answers 0: a table of Linux
 * carries lines this system does not speak, and the boot goes on without
 * them.
 */
static int fstab_mount_line(char *line, const char *path, int number)
{
    char *fields[VFS_FSTAB_FIELDS];
    int count = fstab_split(line, fields);
    int rc;

    if (count < 0) {
        kwarn("vfs: %s:%d: the line has more than %d fields", path, number, VFS_FSTAB_FIELDS);
        return 0;
    }

    if (count == 0) {
        return 0;
    }

    if (count < 3) {
        kwarn("vfs: %s:%d: expected 'device point type'", path, number);
        return 0;
    }

    /*
     * The options are read so that a table of Linux can be used as it is.
     * `defaults` asks for what a mount already does - an ordinary mount of
     * the volume, read-only when the medium has the door of ADR 0041 and
     * nothing asked for the writes - and `rw` is the mount that asks: the
     * rule of the volume decides, and a volume it refuses does not mount.
     * An option that is not understood is refused instead of silently
     * dropped, and a table with two of them (a list after a comma) is not a
     * table of this system.
     */
    if (count == VFS_FSTAB_FIELDS && strcmp(fields[3], "defaults") != 0 &&
        strcmp(fields[3], "rw") != 0) {
        kwarn("vfs: %s:%d: the option '%s' is not supported", path, number, fields[3]);
        return 0;
    }

    if (count == VFS_FSTAB_FIELDS && strcmp(fields[3], "rw") == 0) {
        rc = vfs_mount_type_write(fields[1], fields[2], fields[0]);
    } else {
        rc = vfs_mount_type(fields[1], fields[2], fields[0]);
    }
    if (rc != 0) {
        kwarn("vfs: %s:%d: %s at %s: %s", path, number, fields[2], fields[1], vfs_strerror(rc));
        return 0;
    }

    return 1;
}

int vfs_mount_fstab(const char *path)
{
    struct vfs_file file;
    k_u8_t priv[VFS_FILE_DATA_SIZE];
    char line[VFS_FSTAB_LINE_MAX];
    char chunk[VFS_FSTAB_READ];
    k_size_t used = 0;
    int number = 1;
    int skip = 0;
    int mounted = 0;
    int rc;

    if (path == NULL) {
        return KERR_INVAL;
    }

    rc = vfs_open(path, VFS_O_RDONLY, &file, priv);
    if (rc != 0) {
        return rc;
    }

    for (;;) {
        int n = vfs_read(&file, chunk, sizeof(chunk));
        int i;

        if (n < 0) {
            vfs_close(&file);
            return n;
        }

        if (n == 0) {
            break;
        }

        for (i = 0; i < n; i++) {
            if (chunk[i] == '\n') {
                if (!skip) {
                    line[used] = '\0';
                    mounted += fstab_mount_line(line, path, number);
                }

                used = 0;
                skip = 0;
                number++;
                continue;
            }

            if (skip) {
                continue;
            }

            if (used + 1 < sizeof(line)) {
                line[used++] = chunk[i];
            } else {
                kwarn("vfs: %s:%d: the line is longer than %d characters", path, number,
                      VFS_FSTAB_LINE_MAX - 1);
                skip = 1;
            }
        }
    }

    /* A last line without its newline is still a line of the table. */
    if (!skip && used > 0) {
        line[used] = '\0';
        mounted += fstab_mount_line(line, path, number);
    }

    vfs_close(&file);

    return mounted;
}
