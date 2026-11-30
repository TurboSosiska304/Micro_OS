/*
 * Micro OS — the wall clock of the system.
 *
 * The date is kept by a chip (the BM8563 on the board), and a chip is a
 * driver. But the time is not a private matter of the driver: a service
 * may set it from the network, and later the filesystem will stamp a file
 * with it. So the driver registers the clock here, and everybody else
 * gives and asks for the seconds of Unix.
 *
 * This is how Linux keeps the time of the wall clock in the kernel and
 * synchronises the RTC with it (hwclock), rather than letting every
 * program talk to the chip or format a command for a shell.
 */
#ifndef MICRO_OS_KERNEL_CLOCK_H
#define MICRO_OS_KERNEL_CLOCK_H

#include "kernel/types.h"

/*
 * Set the wall clock, in the seconds of Unix (UTC). Returns 0 on success,
 * or -1 when the board has no clock or the chip refuses the moment.
 */
typedef int (*k_clock_set_fn)(k_u64_t unix_seconds);

/*
 * Install the clock of the platform. The driver calls it once, when it
 * comes up; NULL takes the clock away (the host build and the tests have
 * none).
 */
void k_clock_register(k_clock_set_fn set);

/* Set the clock. -1 when there is no clock to set. */
int k_clock_set_unix(k_u64_t unix_seconds);

/*
 * One moment of the wall clock: the seconds of Unix and the fraction of the
 * second after them. A clock that was set from a chip or from the network has
 * a whole second in it, so the fraction is the time that passed since that
 * moment and not the fraction the chip could not hold.
 */
struct k_clock_moment {
    k_u64_t sec;
    k_u32_t nsec;
};

/* The moment of the wall clock with its fraction of a second. */
void k_clock_now(struct k_clock_moment *out);

/*
 * The moment of the wall clock, in the seconds of Unix (UTC), for the
 * filesystem and for anybody who needs a stamp.
 *
 * The port and the drivers seed the clock when they come up: the host process
 * with the clock of the machine it runs on, the board with the BM8563 and the
 * x86-64 machine with the CMOS chip of the firmware. A machine whose chip has
 * no battery and no network still gives a number: the seconds since the boot.
 * It is not a date, but it orders the changes of two records, and zero is kept
 * for "this filesystem knows no time" rather than for a machine without an
 * RTC. A caller that prints the number as a date should ask
 * k_clock_present() first.
 */
k_u64_t k_clock_now_unix(void);

/* Is there a clock at all? */
bool k_clock_present(void);

/*
 * The offset of the local time from UTC, in minutes. A place east of
 * Greenwich has a positive offset (UTC+3 is 180), a place west a negative
 * one. The offset is a setting of the machine: it is read from /etc at the
 * boot and changed by the commands of the shell, and it moves the date a
 * person reads without touching the seconds the clock keeps. The default is
 * 0, which is UTC.
 */
int k_clock_tz_get(void);
void k_clock_tz_set(int offset_minutes);

/*
 * Parse an offset of the form "UTC", "UTC+3", "UTC-5", "UTC+03:00" or
 * "UTC+0330". A bare signed number is taken as hours. The minutes are kept
 * in `out` on success; a text that is not an offset is refused with -1 and
 * `out` is left at 0 so the caller can fall back to UTC without a branch of
 * its own.
 */
int k_clock_tz_parse(const char *text, int *offset_minutes);

#endif /* MICRO_OS_KERNEL_CLOCK_H */
