/*
 * Micro OS — the wall clock of the system.
 *
 * One function pointer, set when the driver of the chip comes up during
 * the boot, read long after the tasks are running. The pointer is written
 * once at the boot and only read afterwards.
 *
 * The moment of a file, however, needs a number even when nobody ever set
 * the clock: the clock therefore keeps the moment of the last set and the
 * uptime of that moment: the two give a wall clock that keeps running, and a
 * machine whose chip is dead and whose network is down falls back to the
 * seconds since the boot. The base is behind a mutex because NTP may move it
 * while a task stamps a record.
 *
 * Who sets it: the source of the machine at the boot (the BM8563 of the board,
 * the CMOS of a laptop, the process clock of the host), and then `ntp` or
 * `date set`, which write the same number back into the chip through the
 * setter the driver registered.
 */
#include "kernel/clock.h"

#include "kernel/lock.h"
#include "kernel/port/time.h"

static k_clock_set_fn g_set;
static k_mutex_t s_lock = K_MUTEX_INITIALIZER;
static k_u64_t s_base_unix;
static k_u64_t s_base_uptime_ms;
static bool s_base_valid;

/*
 * The offset of the local time from UTC, in minutes. The clock itself keeps
 * UTC; the offset is how a person reads it. It is behind its own lock because
 * a command may set it while another prints a date.
 */
static k_mutex_t s_tz_lock = K_MUTEX_INITIALIZER;
static int s_tz_offset_minutes;

void k_clock_register(k_clock_set_fn set)
{
    g_set = set;

    if (set == NULL) {
        /*
         * The clock is gone: the next moment is the one of the boot again,
         * not the stale base of a chip that is no longer there.
         */
        (void)k_mutex_lock(&s_lock);
        s_base_valid = false;
        (void)k_mutex_unlock(&s_lock);
    }
}

int k_clock_set_unix(k_u64_t unix_seconds)
{
    k_u64_t uptime_ms;
    int rc;

    if (g_set == NULL) {
        return -1;
    }

    rc = g_set(unix_seconds);
    if (rc != 0) {
        return -1;
    }

    uptime_ms = k_port_uptime_ms();

    (void)k_mutex_lock(&s_lock);
    s_base_unix = unix_seconds;
    s_base_uptime_ms = uptime_ms;
    s_base_valid = true;
    (void)k_mutex_unlock(&s_lock);

    return 0;
}

void k_clock_now(struct k_clock_moment *out)
{
    k_u64_t uptime_ms = k_port_uptime_ms();
    k_u64_t base;
    k_u64_t base_uptime;
    bool valid;

    if (out == NULL) {
        return;
    }

    if (k_mutex_lock(&s_lock) != 0) {
        /*
         * No lock to read the base under: the boot time is still a clock,
         * and its fraction is the fraction of the millisecond count.
         */
        out->sec = uptime_ms / 1000u;
        out->nsec = (k_u32_t)((uptime_ms % 1000u) * 1000000u);
        return;
    }

    valid = s_base_valid;
    base = s_base_unix;
    base_uptime = s_base_uptime_ms;

    (void)k_mutex_unlock(&s_lock);

    if (!valid) {
        out->sec = uptime_ms / 1000u;
        out->nsec = (k_u32_t)((uptime_ms % 1000u) * 1000000u);
        return;
    }

    if (uptime_ms < base_uptime) {
        /* The counter of the port went back; the base is the best answer. */
        out->sec = base;
        out->nsec = 0;
        return;
    }

    out->sec = base + (uptime_ms - base_uptime) / 1000u;
    out->nsec = (k_u32_t)(((uptime_ms - base_uptime) % 1000u) * 1000000u);
}

k_u64_t k_clock_now_unix(void)
{
    struct k_clock_moment moment;

    k_clock_now(&moment);

    return moment.sec;
}

bool k_clock_present(void)
{
    return g_set != NULL;
}

int k_clock_tz_get(void)
{
    int offset;

    if (k_mutex_lock(&s_tz_lock) != 0) {
        return 0;
    }

    offset = s_tz_offset_minutes;

    (void)k_mutex_unlock(&s_tz_lock);

    return offset;
}

void k_clock_tz_set(int offset_minutes)
{
    if (offset_minutes < -14 * 60 || offset_minutes > 14 * 60) {
        return;
    }

    if (k_mutex_lock(&s_tz_lock) != 0) {
        return;
    }

    s_tz_offset_minutes = offset_minutes;

    (void)k_mutex_unlock(&s_tz_lock);
}

static int tz_digit(char c)
{
    if (c < '0' || c > '9') {
        return -1;
    }

    return c - '0';
}

static int tz_is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

/*
 * Parse "HH", "H", "H:MM", "HH:MM" or "HHMM" after the sign. The result is
 * a magnitude in minutes; the caller applies the sign. Trailing whitespace
 * is ignored so a value read from /etc/timezone is accepted as it is stored.
 */
static int tz_parse_magnitude(const char *text, int *minutes_out)
{
    int h0;
    int h1;
    int hours;
    int minutes = 0;
    const char *p = text;

    h0 = tz_digit(p[0]);
    if (h0 < 0) {
        return -1;
    }

    if (tz_digit(p[1]) >= 0) {
        h1 = tz_digit(p[1]);
        hours = h0 * 10 + h1;
        p += 2;
    } else {
        hours = h0;
        p += 1;
    }

    if (*p == ':') {
        int m0 = tz_digit(p[1]);
        int m1 = tz_digit(p[2]);

        if (m0 < 0 || m1 < 0) {
            return -1;
        }

        minutes = m0 * 10 + m1;
        p += 3;
    } else if (tz_digit(*p) >= 0) {
        int m0 = tz_digit(p[0]);
        int m1 = tz_digit(p[1]);

        if (m0 < 0 || m1 < 0) {
            return -1;
        }

        minutes = m0 * 10 + m1;
        p += 2;
    }

    while (tz_is_space(*p)) {
        p++;
    }
    if (*p != '\0') {
        return -1;
    }

    if (hours > 14 || minutes > 59) {
        return -1;
    }
    if (hours == 14 && minutes != 0) {
        return -1;
    }

    *minutes_out = hours * 60 + minutes;

    return 0;
}

int k_clock_tz_parse(const char *text, int *offset_minutes)
{
    const char *p;
    int sign = 1;
    int magnitude = 0;

    if (offset_minutes != NULL) {
        *offset_minutes = 0;
    }

    if (text == NULL) {
        return -1;
    }

    while (*text == ' ' || *text == '\t') {
        text++;
    }

    p = text;
    if ((p[0] == 'U' || p[0] == 'u') && (p[1] == 'T' || p[1] == 't') &&
        (p[2] == 'C' || p[2] == 'c')) {
        p += 3;
    } else if ((p[0] == 'G' || p[0] == 'g') && (p[1] == 'M' || p[1] == 'm') &&
               (p[2] == 'T' || p[2] == 't')) {
        p += 3;
    }

    while (tz_is_space(*p)) {
        p++;
    }

    if (*p == '\0') {
        /* "UTC", "GMT" - the offset is zero. A bare empty string is not. */
        if (p != text) {
            if (offset_minutes != NULL) {
                *offset_minutes = 0;
            }
            return 0;
        }
        return -1;
    }

    if (*p == '+') {
        sign = 1;
        p++;
    } else if (*p == '-') {
        sign = -1;
        p++;
    } else {
        /* No sign: refuse. "Europe/Moscow" and other names are not offsets. */
        return -1;
    }

    if (tz_parse_magnitude(p, &magnitude) != 0) {
        return -1;
    }

    if (offset_minutes != NULL) {
        *offset_minutes = sign * magnitude;
    }

    return 0;
}
