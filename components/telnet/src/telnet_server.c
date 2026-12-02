/*
 * Micro OS — the shell over the air.
 *
 * One task, one port, several clients: the listener accepts a connection,
 * makes a session of the accounts on it (config/session.h), and goes back to
 * the door. Each client is a task of its own because a task has one
 * credential and no saved uid (ADR 0033): a session that became a user cannot
 * climb back, so the listener stays root and makes the next session as root,
 * which is what the init of the console does with its own.
 *
 * The bytes of the client are the terminal of the session: the parser of
 * telnet_proto.c strips the negotiation and gives one byte of the person at
 * a time, so `login`, `su` and the shell read the line where it was typed.
 * That is the defect of 1.6 this file fixes - the dialogue used to read the
 * UART of the machine.
 *
 * The echo is negotiated and not assumed: the server offers WILL ECHO, the
 * client that accepts stops echoing and the server repeats the bytes, and a
 * password is never repeated by either half (RFC 857). The output of the
 * session - the prompts, the answers of the commands, the log of what the
 * session does - goes to the socket because the socket is the terminal of
 * that task (kernel/console.h): the UART keeps its own session, and two
 * people of the machine do not read each other's answers.
 *
 * The sockets come from the kernel (kernel/net.h): the same server runs over
 * lwIP on the board and over the sockets of the host and of QEMU.
 */
#include "telnet/telnet.h"

#include <stdio.h>
#include <string.h>

#include "config/session.h"
#include "kernel/console.h"
#include "kernel/errno.h"
#include "kernel/kmm.h"
#include "kernel/kmod.h"
#include "kernel/lock.h"
#include "kernel/net.h"
#include "kernel/panic.h"
#include "kernel/sched.h"
#include "kernel/task.h"
#include "kshell/kshell.h"
#include "telnet/telnet_proto.h"

#define TELNET_PORT 23

/*
 * The most clients the listener serves at the same time. A limit the door
 * names is a limit a person can plan around; the refusal below says the same
 * number, so the answer is honest and not "something went wrong".
 */
#define TELNET_MAX_CLIENTS 4u

/* The offer of echo that opens a session: IAC WILL ECHO. */
static const char TELNET_OFFER[] = {(char)TELNET_IAC, (char)TELNET_WILL, (char)TELNET_OPT_ECHO};

/*
 * The wait for the next client. It is short because the loop of the server
 * looks at s_enabled between two waits: `telnet off` must close the door in
 * about a second whichever way it was typed. A session waits with the poll of
 * the port (see telnet_session).
 */
#define TELNET_ACCEPT_TIMEOUT_MS 1000

/*
 * The wait of the handler for one round of its session: a session that is
 * waiting for a key is not a session that ended, and `telnet off` is looked
 * at between two waits. Short enough that the door closes at once, long
 * enough that the handler is not a busy loop.
 */
#define TELNET_SESSION_POLL_MS 250

/* The room of the bytes of a person that came in one read of the socket,
 * with the negotiation taken out. One read is bounded by the buffer of the
 * session below, so the queue never spills. */
#define TELNET_CLIENT_READ 64u
#define TELNET_CLIENT_PENDING 64u

/*
 * The count of sessions in flight and the door of the listener are the state
 * of the server: the listener takes and gives a slot, the handler gives its
 * slot back, and the command reads the count. The mutex is recursive, so that
 * a helper which takes the lock may call another one that takes it too.
 */
static k_mutex_t s_lock = K_MUTEX_INITIALIZER;
static k_u32_t s_clients;
static bool s_started;
static volatile bool s_enabled = true;
static volatile bool s_listening;

/*
 * The terminal of one session: the socket, the state of the negotiation and
 * the bytes that came with the last read and were not used yet. The handler
 * fills it, the session task reads it, and it lives as long as the session
 * because the handler waits for the session to end.
 *
 * The lock is held across the writes and the close of the session and not
 * across its reads: a write that does not wait and a close return at once,
 * while a read waits for a client and would hold the console behind it.
 * Holding it for the close is what keeps the session alive under the feet
 * of a console that is writing to it at that very moment.
 */
struct telnet_client {
    k_socket_t *socket;
    struct telnet_stream stream;
    char pending[TELNET_CLIENT_PENDING];
    k_size_t pending_len;
    k_size_t pending_at;
    k_mutex_t lock;
    bool lost;
};

struct telnet_conn {
    k_socket_t *socket;
};

static void telnet_lock(void)
{
    if (k_mutex_lock(&s_lock) != 0) {
        /* Without the lock the count can be wrong under the feet of the
         * listener, and the door would answer with the wrong number. */
        KERNEL_PANIC("telnet: cannot take the lock of the server");
    }
}

static void telnet_unlock(void)
{
    (void)k_mutex_unlock(&s_lock);
}

static void telnet_client_lock(struct telnet_client *client)
{
    if (k_mutex_lock(&client->lock) != 0) {
        KERNEL_PANIC("telnet: cannot take the lock of the client");
    }
}

static void telnet_client_unlock(struct telnet_client *client)
{
    (void)k_mutex_unlock(&client->lock);
}

static bool telnet_client_lost(struct telnet_client *client)
{
    bool lost;

    telnet_client_lock(client);
    lost = client->lost;
    telnet_client_unlock(client);

    return lost;
}

/*
 * The bytes of the session to the client. It waits for the acknowledgement:
 * the output of a session is the terminal of that session and a prompt that
 * was dropped is a person typing at a machine that asks nothing. The stack of
 * this port has one segment in flight, so a write that did not wait would be
 * dropped while the one before it is unacknowledged - the banner and the
 * first prompt of a session arrived together and the second one was lost.
 *
 * A client that stopped reading costs the session its patience and not the
 * console of the machine: the session waits for the timeout of the port and
 * then the client is lost, and every later write is a no-op.
 */
static void telnet_send(struct telnet_client *client, const char *data, k_size_t len)
{
    telnet_client_lock(client);

    if (client->socket != NULL && len > 0 && !client->lost) {
        if (k_socket_send(client->socket, data, len, true) < 0) {
            client->lost = true;
        }
    }

    telnet_client_unlock(client);
}

/*
 * The bytes the server writes to the terminal of the session. A terminal of a
 * wire needs the carriage back before the line feed: a client that gets LF
 * alone moves down and stays in the column it was.
 */
static void telnet_put(void *arg, const char *data, k_size_t len)
{
    struct telnet_client *client = arg;
    char out[TELNET_CLIENT_READ * 2];
    k_size_t used = 0;

    for (k_size_t i = 0; i < len; i++) {
        if (used + 2 >= sizeof(out)) {
            telnet_send(client, out, used);
            used = 0;
        }

        if (data[i] == '\n' && (i == 0 || data[i - 1] != '\r')) {
            out[used++] = '\r';
        }

        out[used++] = data[i];
    }

    if (used > 0) {
        telnet_send(client, out, used);
    }
}

/* Whether the server repeats the bytes of this client: the answer of the
 * negotiation, and false until the client accepts the offer. */
static bool telnet_echo(void *arg)
{
    struct telnet_client *client = arg;

    return client->stream.echo;
}

/*
 * One byte of the person, waiting for it when there is none: the terminal
 * contract says that a quiet terminal is not a closed one. The negotiation
 * is answered as it comes, the bytes that came with the byte asked for are
 * kept in the queue, and -1 is the answer only when the session is over.
 */
static int telnet_get(void *arg)
{
    struct telnet_client *client = arg;
    char buf[TELNET_CLIENT_READ];

    for (;;) {
        char reply[TELNET_REPLY_MAX];
        size_t reply_len = 0;
        int n;
        k_size_t i;

        if (client->pending_at < client->pending_len) {
            return (int)(unsigned char)client->pending[client->pending_at++];
        }
        client->pending_len = 0;
        client->pending_at = 0;

        n = k_socket_recv(client->socket, buf, sizeof(buf));

        if (n < 0) {
            /*
             * The contract does not tell a client that is quiet from one
             * that is gone: a read that has nothing answers -1 after the
             * poll of the port. So the session ends on the answers it can
             * trust: the door being closed (telnet off) and a write that
             * failed.
             */
            if (!s_enabled || telnet_client_lost(client)) {
                return -1;
            }
            continue;
        }

        if (n == 0) {
            return -1; /* the client has left */
        }

        for (i = 0; i < (k_size_t)n; i++) {
            int data = telnet_stream_feed(&client->stream, (uint8_t)buf[i], reply, sizeof(reply),
                                          &reply_len);

            if (data >= 0 && client->pending_len < sizeof(client->pending)) {
                client->pending[client->pending_len++] = (char)data;
            }
        }

        if (reply_len > 0) {
            telnet_send(client, reply, reply_len);
        }
    }
}

/* Let go of the client: after this call the console writes nowhere. */
static void telnet_forget_client(struct telnet_client *client)
{
    k_socket_t *socket;

    telnet_client_lock(client);
    socket = client->socket;
    client->socket = NULL;
    client->lost = true;
    /* Closing inside the lock: see the note at the declaration. */
    k_socket_close(socket);
    telnet_client_unlock(client);
}

static void telnet_client_count_dec(void)
{
    telnet_lock();
    if (s_clients > 0u) {
        s_clients--;
    }
    telnet_unlock();
}

/* One line of the state, for the doctor and for the command. */
static void telnet_state(char *buf, size_t size)
{
    k_u32_t clients;

    if (!s_enabled) {
        snprintf(buf, size, "off");
        return;
    }

    if (!s_listening) {
        snprintf(buf, size, "port %d, not listening", TELNET_PORT);
        return;
    }

    telnet_lock();
    clients = s_clients;
    telnet_unlock();

    if (clients > 0u) {
        snprintf(buf, size, "port %d, %u client(s) in", TELNET_PORT, (unsigned)clients);
    } else {
        snprintf(buf, size, "port %d, a login", TELNET_PORT);
    }
}

/*
 * The session with one client: a session task of the accounts on the socket,
 * and the handler waits for it. The task is what a `logout` can end; the
 * handler cannot lend its own credentials and take them back.
 */
static void telnet_session(struct telnet_client *client)
{
    static const char banner[] = "\r\nMicro OS telnet. The accounts of /etc/passwd.\r\n\r\n";
    struct session_info info;
    k_u32_t pid;
    int status;

    telnet_stream_init(&client->stream);

    telnet_send(client, banner, sizeof(banner) - 1);
    telnet_send(client, TELNET_OFFER, sizeof(TELNET_OFFER));

    memset(&info, 0, sizeof(info));
    info.tty = TASK_TTY_TELNET;
    info.terminal.ctx = client;
    info.terminal.get = telnet_get;
    info.terminal.put = telnet_put;
    info.terminal.echo = telnet_echo;

    pid = session_start(&info);

    if (pid != 0) {
        /*
         * A session waits for a key in the get() of its terminal, and `telnet
         * off` has to reach it: the wait answers -1 when the door is closed,
         * and the loop here only watches for the end of the task and the
         * close of the socket. A client that is gone is noticed by a write
         * that fails (lost) or by the read of the peer (0).
         */
        while (task_wait(pid, &status, TELNET_SESSION_POLL_MS) != 0) {
            if (!s_enabled) {
                /* The session is in a read of at most the poll of the port;
                 * the loop keeps waiting for it to notice. */
                k_sched_sleep_ms(1);
            }
        }
    }

    telnet_forget_client(client);
}

static void telnet_conn_task(void *arg)
{
    struct telnet_conn *conn = arg;
    struct telnet_client client;

    memset(&client, 0, sizeof(client));
    client.socket = conn->socket;
    client.lock = (k_mutex_t)K_MUTEX_INITIALIZER;

    kmm_free(conn);

    telnet_session(&client);
    telnet_client_count_dec();
}

/*
 * A client that came when every seat is taken: the door answers with a
 * sentence a person can read, and the connection closes. The number is the
 * same constant the listener enforces, so the refusal is honest.
 */
static void telnet_refuse(k_socket_t *socket)
{
    char msg[96];
    int len = snprintf(msg, sizeof(msg), "telnet: too many sessions (%u at most), try later\r\n",
                       (unsigned)TELNET_MAX_CLIENTS);

    if (len > 0) {
        (void)k_socket_send(socket, msg, (k_size_t)len, true);
    }

    k_socket_close(socket);
}

static bool telnet_client_take(void)
{
    bool ok = false;

    telnet_lock();
    if (s_clients < TELNET_MAX_CLIENTS) {
        s_clients++;
        ok = true;
    }
    telnet_unlock();

    return ok;
}

/* The listener: a port of its own, waiting for the next client. */
static void telnet_task(void *arg)
{
    K_UNUSED(arg);

    for (;;) {
        k_server_t *server;

        if (!s_enabled) {
            k_sched_sleep_ms(500);
            continue;
        }

        server = k_server_listen(TELNET_PORT);
        if (server == NULL) {
            /* The port may still be in the hands of the stack for a while:
             * a couple of seconds and the door is tried again. */
            k_sched_sleep_ms(2000);
            continue;
        }

        s_listening = true;

        while (s_enabled) {
            k_socket_t *socket = k_server_accept(server, TELNET_ACCEPT_TIMEOUT_MS);
            struct telnet_conn *conn;

            if (socket == NULL) {
                continue;
            }

            if (!telnet_client_take()) {
                telnet_refuse(socket);
                continue;
            }

            conn = kmm_alloc(sizeof(*conn), KMM_PRIORITY_SYSTEM);
            if (conn == NULL) {
                telnet_client_count_dec();
                telnet_refuse(socket);
                continue;
            }

            conn->socket = socket;
            {
                struct task *t = task_create("telnetc", telnet_conn_task, conn, TASK_PRIO_DEFAULT);

                if (t == NULL) {
                    kmm_free(conn);
                    telnet_client_count_dec();
                    telnet_refuse(socket);
                } else {
                    task_reparent_to_init(t);
                }
            }
        }

        s_listening = false;
        k_server_close(server);
    }
}

static int telnet_init(void)
{
    struct task *t = task_create("telnet", telnet_task, NULL, TASK_PRIO_DEFAULT);

    if (t == NULL) {
        return -1;
    }

    /* The door of telnet is a service of the kernel: init is its parent. */
    task_reparent_to_init(t);
    s_started = true;

    return 0;
}

static int telnet_check(void)
{
    return s_started ? 0 : -1;
}

static const char *telnet_detail(void)
{
    static char buf[48];

    telnet_state(buf, sizeof(buf));

    return buf;
}

/* The command: the state, and the door on or off. */
static int cmd_telnet(int argc, char **argv)
{
    char state[48];

    if (argc == 2 && strcmp(argv[1], "off") == 0) {
        s_enabled = false;
        kshell_printf("telnet: off\n");
        return KSHELL_OK;
    }

    if (argc == 2 && strcmp(argv[1], "on") == 0) {
        s_enabled = true;
        kshell_printf("telnet: on\n");
        return KSHELL_OK;
    }

    if (argc == 1) {
        telnet_state(state, sizeof(state));
        kshell_printf("telnet: %s\n", state);
        return KSHELL_OK;
    }

    kshell_printf("usage: telnet [on|off]\n");
    return KSHELL_USAGE;
}

int k_service_telnet(const char *arg);
int k_service_telnet(const char *arg)
{
    char *av[3];
    int ac = 1;

    av[0] = "telnet";
    if (arg != NULL) {
        while (*arg == ' ' || *arg == '\t') {
            arg++;
        }
        if (*arg != '\0') {
            av[1] = (char *)arg;
            ac = 2;
        }
    }

    {
        int rc = cmd_telnet(ac, av);
        if (rc == KSHELL_OK) {
            return 0;
        }
        if (rc == KSHELL_USAGE) {
            return KERR_INVAL;
        }
        return KERR_INVAL;
    }
}

static const struct kmod s_telnet_module = {
    .name = "telnet",
    .desc = "the shell over the air on port 23, with the accounts of /etc",
    .init = telnet_init,
    .check = telnet_check,
    .detail = telnet_detail,
};

int telnet_register(void)
{
    int rc = kmod_register(&s_telnet_module);

    kshell_register("telnet", "the shell over the air: telnet [on|off]", cmd_telnet);

    return rc;
}
