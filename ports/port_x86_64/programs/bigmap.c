/*
 * Micro OS — bigmap, a program that maps and touches a large window.
 *
 * `bigmap N` mmaps N MiB of anonymous memory, writes a pattern into every
 * page, reads it back and prints how long it took. The mapping is demand
 * paged: a page costs a physical frame only when it is touched, and a
 * mapping larger than the free physical memory is refused at mmap time with
 * a clear error instead of crashing on the fault.
 */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define MIB ((unsigned long)1024u * 1024u)
#define PAGE 4096u

static void put2(const char *s)
{
    if (s != NULL) {
        (void)write(2, s, strlen(s));
    }
}

static unsigned long parse_mib(const char *s)
{
    unsigned long v = 0;

    if (s == NULL || *s == '\0') {
        return 0;
    }

    while (*s >= '0' && *s <= '9') {
        unsigned long nv = v * 10u + (unsigned long)(*s - '0');
        if (nv < v) {
            return 0;
        }
        v = nv;
        s++;
    }

    if (*s != '\0') {
        return 0;
    }

    return v;
}

static unsigned long long now_ms(void)
{
    struct timespec ts;

    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0;
    }

    return (unsigned long long)ts.tv_sec * 1000ull + (unsigned long long)ts.tv_nsec / 1000000ull;
}

int main(int argc, char *argv[])
{
    unsigned long mib;
    size_t bytes;
    volatile unsigned char *map;
    unsigned long pages;
    unsigned long i;
    unsigned long long start;
    unsigned long long end;
    char buf[160];

    if (argc != 2) {
        put2("usage: bigmap <MiB>\n");
        return 2;
    }

    mib = parse_mib(argv[1]);
    if (mib == 0) {
        put2("bigmap: bad size\n");
        return 2;
    }

    if (mib > (unsigned long)(~(size_t)0 / MIB)) {
        snprintf(buf, sizeof(buf), "bigmap: mmap %lu MiB failed: size too large\n", mib);
        put2(buf);
        return 1;
    }

    bytes = (size_t)mib * (size_t)MIB;
    pages = (unsigned long)(bytes / PAGE);

    errno = 0;
    map = (volatile unsigned char *)mmap(NULL, bytes, PROT_READ | PROT_WRITE,
                                         MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (map == MAP_FAILED) {
        int err = errno;
        snprintf(buf, sizeof(buf), "bigmap: mmap %lu MiB failed: %s (%d)\n", mib, strerror(err),
                 err);
        put2(buf);
        return 1;
    }

    start = now_ms();

    for (i = 0; i < pages; i++) {
        size_t off = (size_t)i * PAGE;
        unsigned char pat = (unsigned char)((i * 131u + 7u) & 0xFFu);
        map[off] = pat;
        map[off + PAGE - 1u] = (unsigned char)(pat ^ 0x5Au);
    }

    for (i = 0; i < pages; i++) {
        size_t off = (size_t)i * PAGE;
        unsigned char pat = (unsigned char)((i * 131u + 7u) & 0xFFu);
        unsigned char a = map[off];
        unsigned char b = map[off + PAGE - 1u];
        if (a != pat || b != (unsigned char)(pat ^ 0x5Au)) {
            snprintf(buf, sizeof(buf), "bigmap: pattern mismatch at page %lu\n", i);
            put2(buf);
            (void)munmap((void *)map, bytes);
            return 1;
        }
    }

    end = now_ms();

    if (munmap((void *)map, bytes) != 0) {
        snprintf(buf, sizeof(buf), "bigmap: munmap failed: %s\n", strerror(errno));
        put2(buf);
        return 1;
    }

    snprintf(buf, sizeof(buf), "bigmap: %lu MiB touched in %llu ms, ok\n", mib,
             (unsigned long long)(end - start));
    (void)write(1, buf, strlen(buf));
    return 0;
}
