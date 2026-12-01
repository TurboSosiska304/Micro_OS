/*
 * Micro OS — time, the clock of the machine as a program.
 *
 * The kernel shell had `date`; a shell of ring 3 runs a file. The clock
 * itself comes from the syscall (clock_gettime): CLOCK_REALTIME is the wall
 * clock the port seeded and NTP may have set, and CLOCK_MONOTONIC is the
 * count since the boot. A machine whose clock was never set answers the
 * uptime instead of a date of 1970.
 */
#include "ulibc.h"

#include <time.h>

static void print_uptime(void)
{
    struct timespec mono;

    if (clock_gettime(CLOCK_MONOTONIC, &mono) != 0) {
        printf("time: no clock\n");
        return;
    }

    {
        unsigned long long sec = (unsigned long long)mono.tv_sec;
        unsigned long long hour = sec / 3600u;
        unsigned long long min = (sec % 3600u) / 60u;
        unsigned long long s = sec % 60u;

        if (hour > 0u) {
            printf("up %lluh %llum %llus\n", hour, min, s);
        } else if (min > 0u) {
            printf("up %llum %llus\n", min, s);
        } else {
            printf("up %llus\n", s);
        }
    }
}

int main(int argc, char *const argv[], char *const envp[])
{
    struct timespec real;
    time_t when;
    struct tm *parts;
    char buf[64];

    (void)argc;
    (void)argv;
    (void)envp;

    if (clock_gettime(CLOCK_REALTIME, &real) == 0 && real.tv_sec >= 946684800) {
        when = (time_t)real.tv_sec;
        parts = localtime(&when);
        if (parts != NULL && strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", parts) > 0) {
            printf("%s\n", buf);
            return ULIBC_EXIT_SUCCESS;
        }
    }

    print_uptime();
    return ULIBC_EXIT_SUCCESS;
}
