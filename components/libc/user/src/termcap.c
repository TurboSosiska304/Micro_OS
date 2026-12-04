/*
 * Micro OS — a small termcap for the console of the machine.
 *
 * The console speaks ANSI escape sequences and its size is the one the
 * terminal reports through TIOCGWINSZ. A pager of somebody else (less) asks
 * for a handful of capabilities through termcap: we answer them from a fixed
 * table of ANSI strings, because there is no /etc/termcap to read and one
 * terminal to describe. The names and the argument order of tgoto follow the
 * termcap convention: line then column, both zero-based, with %i incrementing
 * the two numbers before they are printed.
 */
#include <termcap.h>

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

char PC;
short ospeed;

struct cap {
    const char *name;
    const char *str;
    int num;
    int flag;
};

enum { CAP_STR, CAP_NUM, CAP_FLAG };

static const struct cap caps[] = {
    /* Cursor motion and screen. */
    {"cm", "\033[%i%d;%dH", -1, 0},
    {"cl", "\033[H\033[2J", -1, 0},
    {"cd", "\033[J", -1, 0},
    {"ce", "\033[K", -1, 0},
    {"ho", "\033[H", -1, 0},
    {"cr", "\r", -1, 0},
    {"al", "\033[L", -1, 0},
    {"dl", "\033[M", -1, 0},
    {"sr", "\033M", -1, 0},
    /* Modes. */
    {"so", "\033[7m", -1, 0},
    {"se", "\033[27m", -1, 0},
    {"md", "\033[1m", -1, 0},
    {"me", "\033[0m", -1, 0},
    {"mr", "\033[7m", -1, 0},
    {"us", "\033[4m", -1, 0},
    {"ue", "\033[24m", -1, 0},
    {"mb", "\033[5m", -1, 0},
    {"bl", "\007", -1, 0},
    {"vb", "", -1, 0},
    /* Cursor visibility and keypad. */
    {"ve", "\033[?25h", -1, 0},
    {"vi", "\033[?25l", -1, 0},
    {"vs", "\033[?25h", -1, 0},
    {"ks", "", -1, 0},
    {"ke", "", -1, 0},
    {"ti", "", -1, 0},
    {"te", "", -1, 0},
    /* Keys. */
    {"ku", "\033[A", -1, 0},
    {"kd", "\033[B", -1, 0},
    {"kr", "\033[C", -1, 0},
    {"kl", "\033[D", -1, 0},
    {"kh", "\033[H", -1, 0},
    {"@7", "\033[F", -1, 0},
    {"kD", "\033[3~", -1, 0},
    {"kP", "\033[5~", -1, 0},
    {"kN", "\033[6~", -1, 0},
    /* Flags / numbers. */
    {"am", NULL, -1, 1},
    {"xn", NULL, -1, 0},
    {"bs", NULL, -1, 1},
    {NULL, NULL, -1, 0},
};

static int term_lines = 24;
static int term_cols = 80;
static int term_loaded = 0;

static const struct cap *find_cap(const char *id)
{
    size_t i;

    if (id == NULL) {
        return NULL;
    }
    for (i = 0; caps[i].name != NULL; i++) {
        if (caps[i].name[0] == id[0] && caps[i].name[1] == id[1] &&
            id[2] == '\0') {
            return &caps[i];
        }
    }
    return NULL;
}

int tgetent(char *bp, const char *name)
{
    struct winsize ws;

    (void)bp;
    (void)name;
    term_lines = 24;
    term_cols = 80;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0) {
        if (ws.ws_row > 0) {
            term_lines = (int)ws.ws_row;
        }
        if (ws.ws_col > 0) {
            term_cols = (int)ws.ws_col;
        }
    }
    term_loaded = 1;
    return 1;
}

int tgetflag(const char *id)
{
    const struct cap *c = find_cap(id);

    if (!term_loaded || c == NULL) {
        return 0;
    }
    return c->flag;
}

int tgetnum(const char *id)
{
    const struct cap *c;

    if (!term_loaded || id == NULL) {
        return -1;
    }
    if (id[0] == 'l' && id[1] == 'i' && id[2] == '\0') {
        return term_lines;
    }
    if (id[0] == 'c' && id[1] == 'o' && id[2] == '\0') {
        return term_cols;
    }
    c = find_cap(id);
    if (c == NULL || c->num < 0) {
        return -1;
    }
    return c->num;
}

char *tgetstr(const char *id, char **area)
{
    const struct cap *c = find_cap(id);
    char *out;

    if (!term_loaded || c == NULL || c->str == NULL) {
        return NULL;
    }
    if (area == NULL || *area == NULL) {
        return (char *)(uintptr_t)c->str;
    }
    out = *area;
    strcpy(out, c->str);
    *area += strlen(out) + 1;
    return out;
}

static void putnum(char **p, int n)
{
    char buf[16];
    int i = 0;
    int j;

    if (n < 0) {
        n = 0;
    }
    if (n == 0) {
        buf[i++] = '0';
    } else {
        while (n > 0 && i < (int)sizeof(buf)) {
            buf[i++] = (char)('0' + (n % 10));
            n /= 10;
        }
    }
    for (j = i - 1; j >= 0; j--) {
        *(*p)++ = buf[j];
    }
}

char *tgoto(const char *cm, int destcol, int destline)
{
    static char buf[64];
    char *p = buf;
    int args[2];
    int argi = 0;
    int swapped = 0;

    if (cm == NULL) {
        buf[0] = '\0';
        return buf;
    }
    args[0] = destline;
    args[1] = destcol;
    while (*cm != '\0' && (p - buf) < (int)sizeof(buf) - 16) {
        if (*cm != '%') {
            *p++ = *cm++;
            continue;
        }
        cm++;
        switch (*cm) {
        case '%':
            *p++ = '%';
            cm++;
            break;
        case 'd':
            putnum(&p, args[argi < 2 ? argi : 1]);
            argi++;
            cm++;
            break;
        case '2':
            {
                int v = args[argi < 2 ? argi : 1];
                *p++ = (char)('0' + ((v / 10) % 10));
                *p++ = (char)('0' + (v % 10));
                argi++;
                cm++;
            }
            break;
        case '3':
            {
                int v = args[argi < 2 ? argi : 1];
                *p++ = (char)('0' + ((v / 100) % 10));
                *p++ = (char)('0' + ((v / 10) % 10));
                *p++ = (char)('0' + (v % 10));
                argi++;
                cm++;
            }
            break;
        case '.':
            *p++ = (char)args[argi < 2 ? argi : 1];
            argi++;
            cm++;
            break;
        case '+':
            cm++;
            if (*cm != '\0') {
                *p++ = (char)(args[argi < 2 ? argi : 1] + *cm);
                cm++;
            }
            argi++;
            break;
        case 'i':
            args[0]++;
            args[1]++;
            cm++;
            break;
        case 'r':
            if (!swapped) {
                int t = args[0];
                args[0] = args[1];
                args[1] = t;
                swapped = 1;
            }
            cm++;
            break;
        case '>':
            cm++;
            if (*cm != '\0') {
                char ch = *cm++;
                int val = 0;
                if (*cm != '\0') {
                    val = (unsigned char)*cm++;
                }
                if (argi < 2 && args[argi] > (unsigned char)ch) {
                    args[argi] += val;
                }
            }
            break;
        default:
            cm++;
            break;
        }
    }
    *p = '\0';
    return buf;
}

int tputs(const char *str, int affcnt, int (*putc_fn)(int))
{
    (void)affcnt;
    if (str == NULL || putc_fn == NULL) {
        return 0;
    }
    while (*str != '\0') {
        /* Skip termcap padding $<n>. */
        if (str[0] == '$' && str[1] == '<') {
            str += 2;
            while (*str != '\0' && *str != '>') {
                str++;
            }
            if (*str == '>') {
                str++;
            }
            continue;
        }
        putc_fn((unsigned char)*str++);
    }
    return 0;
}
