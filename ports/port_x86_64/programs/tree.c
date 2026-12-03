/*
 * Micro OS — tree, a drawing of a directory.
 */
#include "ulibc.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#define TREE_DEPTH 6
#define TREE_PATH 256

static void usage(void)
{
    printf("usage: tree [-ad] [path]\n");
}

static int is_dot_entry(const char *name)
{
    return strcmp(name, ".") == 0 || strcmp(name, "..") == 0;
}

static int join_path(char *out, size_t size, const char *dir, const char *name)
{
    size_t dlen = strlen(dir);
    size_t nlen = strlen(name);
    int need_slash = (dlen > 0 && dir[dlen - 1] != '/');

    if (dlen + (need_slash ? 1u : 0u) + nlen + 1u > size) {
        return -1;
    }

    memcpy(out, dir, dlen);
    if (need_slash) {
        out[dlen++] = '/';
    }
    memcpy(out + dlen, name, nlen);
    out[dlen + nlen] = '\0';
    return 0;
}

static int walk(const char *path, const char *prefix, int level, int dirs_only, unsigned *dirs,
                unsigned *files)
{
    DIR *dir;
    struct dirent entries[128];
    size_t count = 0;
    size_t i;

    if (level > TREE_DEPTH) {
        printf("%s`-- ... (deeper)\n", prefix);
        return 0;
    }

    dir = opendir(path);
    if (dir == NULL) {
        printf("tree: %s: %s\n", path, strerror(errno));
        return -1;
    }

    for (;;) {
        struct dirent *ent = readdir(dir);
        if (ent == NULL) {
            break;
        }
        if (is_dot_entry(ent->d_name)) {
            continue;
        }
        if (count < sizeof(entries) / sizeof(entries[0])) {
            entries[count] = *ent;
            count++;
        }
    }
    closedir(dir);

    for (i = 0; i < count; i++) {
        struct stat st;
        char child[TREE_PATH];
        char child_prefix[TREE_PATH];
        int last = (i + 1 == count);
        int is_dir = 0;

        if (join_path(child, sizeof(child), path, entries[i].d_name) != 0) {
            continue;
        }
        if (stat(child, &st) == 0) {
            is_dir = S_ISDIR(st.st_mode);
        }

        if (dirs_only && !is_dir) {
            (*files)++;
            continue;
        }

        printf("%s%s-- %s%s\n", prefix, last ? "`" : "|", entries[i].d_name, is_dir ? "/" : "");

        if (is_dir) {
            (*dirs)++;
            if (join_path(child_prefix, sizeof(child_prefix), prefix, last ? "    " : "|   ") ==
                0) {
                (void)walk(child, child_prefix, level + 1, dirs_only, dirs, files);
            }
        } else {
            (*files)++;
        }
    }

    return 0;
}

int main(int argc, char *const argv[], char *const envp[])
{
    const char *path = ".";
    int dirs_only = 0;
    int i;
    unsigned dirs = 0;
    unsigned files = 0;
    struct stat st;

    (void)envp;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            usage();
            return ULIBC_EXIT_SUCCESS;
        } else if (strcmp(argv[i], "-d") == 0) {
            dirs_only = 1;
        } else if (strcmp(argv[i], "-a") == 0) {
            /* accepted; no hidden names in this system yet */
        } else if (strcmp(argv[i], "-ad") == 0 || strcmp(argv[i], "-da") == 0) {
            dirs_only = 1;
        } else if (argv[i][0] == '-') {
            printf("tree: unknown option: %s\n", argv[i]);
            usage();
            return ULIBC_EXIT_FAILURE;
        } else {
            path = argv[i];
        }
    }

    if (stat(path, &st) != 0) {
        printf("tree: %s: %s\n", path, strerror(errno));
        return ULIBC_EXIT_FAILURE;
    }

    printf("%s\n", path);
    if (S_ISDIR(st.st_mode)) {
        if (walk(path, "", 1, dirs_only, &dirs, &files) != 0) {
            return ULIBC_EXIT_FAILURE;
        }
    } else {
        files = 1;
    }

    printf("%u %s, %u %s\n", dirs, dirs == 1 ? "directory" : "directories", files,
           files == 1 ? "file" : "files");
    return ULIBC_EXIT_SUCCESS;
}
