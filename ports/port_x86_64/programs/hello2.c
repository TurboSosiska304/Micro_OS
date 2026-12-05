/*
 * A small dynamic MOX2 program: imports libc symbols from libc.mox.
 * Used to prove the P2 dynamic loader works (D9).
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(void)
{
    char *msg = (char *)malloc(32);

    if (msg == NULL) {
        puts("hello2: malloc failed");
        return 1;
    }
    strcpy(msg, "hello from mox2");
    printf("%s\n", msg);

    int fd = open("/etc/setting.txt", O_RDONLY);
    if (fd >= 0) {
        char b[4];
        (void)read(fd, b, 1);
        close(fd);
    }
    /* Open may fail depending on image; the print+malloc path is the proof. */

    free(msg);
    return 0;
}
