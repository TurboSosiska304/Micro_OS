/*
 * Micro OS — stat, the mode, the owner, the group and the size of a file.
 */
#include "ulibc.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

static void usage(void)
{
    printf("usage: stat <path>\n");
}

static void mode_text(mode_t mode, char out[10])
{
    static const char letters[3] = {'r', 'w', 'x'};
    int bit;

    for (bit = 0; bit < 9; bit++) {
        out[bit] = (mode & (mode_t)(1u << (8 - bit))) ? letters[bit % 3] : '-';
    }
    out[9] = '\0';
}

int main(int argc, char *const argv[], char *const envp[])
{
    struct stat st;
    char bits[10];
    char kind;
    const char *type;
    mode_t mode;

    (void)envp;

    if (argc == 2 && (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0)) {
        usage();
        return ULIBC_EXIT_SUCCESS;
    }

    if (argc != 2) {
        usage();
        return ULIBC_EXIT_FAILURE;
    }

    if (stat(argv[1], &st) != 0) {
        printf("stat: %s: %s\n", argv[1], strerror(errno));
        return ULIBC_EXIT_FAILURE;
    }

    if (S_ISDIR(st.st_mode)) {
        kind = 'd';
        type = "directory";
    } else if (S_ISCHR(st.st_mode)) {
        kind = 'c';
        type = "device";
    } else {
        kind = '-';
        type = "file";
    }

    mode = st.st_mode & 0777u;
    mode_text(mode, bits);
    printf("%c%s %u %llu %s\n", kind, bits, (unsigned)st.st_uid, (unsigned long long)st.st_size,
           argv[1]);
    printf("type: %s\n", type);
    printf("mode: 0%o\n", (unsigned)mode);
    printf("owner: %u\n", (unsigned)st.st_uid);
    printf("group: %u\n", (unsigned)st.st_gid);
    printf("size: %llu\n", (unsigned long long)st.st_size);

    return ULIBC_EXIT_SUCCESS;
}
