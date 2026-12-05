/*
 * Micro OS — the HTTP client keeps one connection for several answers.
 *
 * The server is a small task on the loopback: it accepts one socket and
 * speaks the script of the case. The client is http_stream() with a
 * persistent http_conn, so the proof is the socket the server sees and the
 * bodies the client hands to its sink.
 */
#include "ktest.h"
#include "tests/tests.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "kernel/net.h"
#include "kernel/sched.h"
#include "kernel/sysinfo.h"
#include "kernel/task.h"
#include "net/http.h"
#include "net/net.h"

#define KA_PORT_BASE 19400u

struct ka_sink {
    char text[512];
    k_size_t used;
    int resets;
};

static int ka_sink_write(void *ctx, const void *data, k_size_t size)
{
    struct ka_sink *sink = (struct ka_sink *)ctx;

    if (sink->used + size >= sizeof(sink->text)) {
        return -1;
    }

    memcpy(sink->text + sink->used, data, size);
    sink->used += size;
    sink->text[sink->used] = '\0';

    return (int)size;
}

static int ka_sink_reset(void *ctx)
{
    struct ka_sink *sink = (struct ka_sink *)ctx;

    sink->used = 0;
    sink->text[0] = '\0';
    sink->resets++;

    return 0;
}

static void ka_sink_init(struct ka_sink *sink)
{
    memset(sink, 0, sizeof(*sink));
}

static k_u16_t ka_free_port(void)
{
    static k_u16_t candidate;

    if (candidate == 0u) {
        candidate = (k_u16_t)(KA_PORT_BASE + (k_u32_t)(k_sysinfo_uptime_ms() % 1000u));
    }

    for (unsigned attempt = 0; attempt < 400; attempt++) {
        k_server_t *probe;
        k_u16_t port = candidate;

        if (port < KA_PORT_BASE || port > 23000u) {
            port = KA_PORT_BASE;
        }

        candidate = (k_u16_t)(port + 1u);
        probe = k_server_listen(port);
        if (probe != NULL) {
            k_server_close(probe);
            return port;
        }
    }

    return 0u;
}

static bool send_all(k_socket_t *socket, const char *text)
{
    k_size_t len = strlen(text);
    k_size_t off = 0;
    k_u64_t deadline = k_sysinfo_uptime_ms() + 5000u;

    while (off < len && k_sysinfo_uptime_ms() < deadline) {
        int n = k_socket_send(socket, text + off, len - off, true);

        if (n > 0) {
            off += (k_size_t)n;
            continue;
        }

        if (n == 0) {
            return false;
        }

        k_sched_sleep_ms(5);
    }

    return off == len;
}

static int wait_for(const atomic_int *flag, int want, k_u32_t timeout_ms)
{
    k_u64_t deadline = k_sysinfo_uptime_ms() + (k_u64_t)timeout_ms;

    while (k_sysinfo_uptime_ms() < deadline) {
        if (atomic_load_explicit(flag, memory_order_acquire) == want) {
            return 1;
        }

        k_sched_sleep_ms(10);
    }

    return atomic_load_explicit(flag, memory_order_acquire) == want;
}

struct stream_req {
    struct http_conn *conn;
    const char *url;
    const struct http_transport *transport;
    struct ka_sink *sink;
    int rc;
    int status;
    k_size_t length;
    atomic_int done;
};

static void stream_task(void *arg)
{
    struct stream_req *req = (struct stream_req *)arg;
    struct http_stream stream;

    memset(&stream, 0, sizeof(stream));
    stream.transport = req->transport;
    stream.url = req->url;
    stream.conn = req->conn;
    stream.sink.ctx = req->sink;
    stream.sink.write = ka_sink_write;
    stream.sink.reset = ka_sink_reset;
    stream.max_redirects = HTTP_REDIRECT_MAX;
    stream.timeout_ms = 5000u;

    req->rc = http_stream(&stream);
    req->status = stream.status;
    req->length = (k_size_t)stream.length;
    atomic_store_explicit(&req->done, 1, memory_order_release);
}

struct one_conn_srv {
    k_u16_t port;
    int accepts;
    int reqs;
    atomic_int done;
    int ok;
};

static bool recv_until_head(k_socket_t *socket, char *buf, k_size_t cap, k_size_t *used,
                            k_u64_t deadline_ms)
{
    while (*used + 1u < cap && k_sysinfo_uptime_ms() < deadline_ms) {
        int n;

        buf[*used] = '\0';
        if (strstr(buf, "\r\n\r\n") != NULL) {
            return true;
        }

        n = k_socket_recv(socket, buf + *used, cap - 1u - *used);
        if (n > 0) {
            *used += (k_size_t)n;
            buf[*used] = '\0';
            continue;
        }

        if (n == 0) {
            break;
        }

        k_sched_sleep_ms(5);
    }

    buf[*used] = '\0';
    return strstr(buf, "\r\n\r\n") != NULL;
}

static void one_conn_server(void *arg)
{
    struct one_conn_srv *srv = (struct one_conn_srv *)arg;
    k_server_t *listener = k_server_listen(srv->port);
    k_socket_t *client;
    char req[1024];
    k_size_t used = 0;

    if (listener == NULL) {
        atomic_store_explicit(&srv->done, 1, memory_order_release);
        return;
    }

    client = k_server_accept(listener, 5000u);
    if (client == NULL) {
        k_server_close(listener);
        atomic_store_explicit(&srv->done, 1, memory_order_release);
        return;
    }

    srv->accepts = 1;

    if (recv_until_head(client, req, sizeof(req), &used, k_sysinfo_uptime_ms() + 5000u)) {
        srv->reqs++;
        if (strstr(req, "GET /one HTTP/1.1") != NULL &&
            strstr(req, "Connection: keep-alive") != NULL) {
            srv->ok++;
        }

        (void)send_all(client, "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nfirst");

        {
            char *next = strstr(req, "\r\n\r\n");
            k_size_t rest = 0;

            if (next != NULL) {
                next += 4;
                rest = used - (k_size_t)(next - req);
                memmove(req, next, rest);
                used = rest;
                req[used] = '\0';
            } else {
                used = 0;
                req[0] = '\0';
            }
        }

        if (recv_until_head(client, req, sizeof(req), &used, k_sysinfo_uptime_ms() + 5000u)) {
            srv->reqs++;
            if (strstr(req, "GET /two HTTP/1.1") != NULL) {
                srv->ok++;
            }

            (void)send_all(client, "HTTP/1.1 200 OK\r\nContent-Length: 6\r\n"
                                   "Connection: close\r\n\r\nsecond");
        }
    }

    k_sched_sleep_ms(50);
    k_socket_close(client);
    k_server_close(listener);
    atomic_store_explicit(&srv->done, 1, memory_order_release);
}

static void test_two_requests_one_socket(void)
{
    struct one_conn_srv srv;
    struct http_conn conn;
    struct ka_sink sink1;
    struct ka_sink sink2;
    struct stream_req r1;
    struct stream_req r2;
    const struct http_transport *transport = net_http_transport();
    char url1[64];
    char url2[64];
    k_u16_t port = ka_free_port();

    ktest_begin("http: two requests on one keep-alive connection");

    KT_CHECK(port != 0u);
    memset(&srv, 0, sizeof(srv));
    srv.port = port;

    KT_CHECK(task_create("ka1srv", one_conn_server, &srv, 10) != NULL);
    k_sched_sleep_ms(50);

    http_conn_init(&conn, transport);

    ka_sink_init(&sink1);
    ka_sink_init(&sink2);
    snprintf(url1, sizeof(url1), "http://127.0.0.1:%u/one", (unsigned)port);
    snprintf(url2, sizeof(url2), "http://127.0.0.1:%u/two", (unsigned)port);

    memset(&r1, 0, sizeof(r1));
    r1.conn = &conn;
    r1.url = url1;
    r1.transport = transport;
    r1.sink = &sink1;
    KT_CHECK(task_create("ka1c1", stream_task, &r1, 10) != NULL);
    KT_CHECK(wait_for(&r1.done, 1, 5000u));

    memset(&r2, 0, sizeof(r2));
    r2.conn = &conn;
    r2.url = url2;
    r2.transport = transport;
    r2.sink = &sink2;
    KT_CHECK(task_create("ka1c2", stream_task, &r2, 10) != NULL);
    KT_CHECK(wait_for(&r2.done, 1, 5000u));

    KT_CHECK(wait_for(&srv.done, 1, 5000u));

    KT_CHECK_INT_EQ(r1.rc, HTTP_OK);
    KT_CHECK_INT_EQ(r1.status, 200);
    KT_CHECK_STR_EQ(sink1.text, "first");

    KT_CHECK_INT_EQ(r2.rc, HTTP_OK);
    KT_CHECK_INT_EQ(r2.status, 200);
    KT_CHECK_STR_EQ(sink2.text, "second");

    KT_CHECK_INT_EQ(srv.accepts, 1);
    KT_CHECK_INT_EQ(srv.reqs, 2);
    KT_CHECK_INT_EQ(srv.ok, 2);

    http_conn_close(&conn);
}

static void test_connection_close_resets(void)
{
    struct one_conn_srv srv;
    struct http_conn conn;
    struct ka_sink sink1;
    struct ka_sink sink2;
    struct stream_req r1;
    struct stream_req r2;
    const struct http_transport *transport = net_http_transport();
    char url1[64];
    char url2[64];
    k_u16_t port = ka_free_port();

    ktest_begin("http: Connection: close from server closes and resets the connection");

    KT_CHECK(port != 0u);
    memset(&srv, 0, sizeof(srv));
    srv.port = port;
    KT_CHECK(task_create("ka2srv", one_conn_server, &srv, 10) != NULL);
    k_sched_sleep_ms(50);

    http_conn_init(&conn, transport);
    conn.idle_timeout_ms = 30000u;

    ka_sink_init(&sink1);
    ka_sink_init(&sink2);
    snprintf(url1, sizeof(url1), "http://127.0.0.1:%u/one", (unsigned)port);
    snprintf(url2, sizeof(url2), "http://127.0.0.1:%u/two", (unsigned)port);

    memset(&r1, 0, sizeof(r1));
    r1.conn = &conn;
    r1.url = url1;
    r1.transport = transport;
    r1.sink = &sink1;
    KT_CHECK(task_create("ka2c1", stream_task, &r1, 10) != NULL);
    KT_CHECK(wait_for(&r1.done, 1, 5000u));

    memset(&r2, 0, sizeof(r2));
    r2.conn = &conn;
    r2.url = url2;
    r2.transport = transport;
    r2.sink = &sink2;
    KT_CHECK(task_create("ka2c2", stream_task, &r2, 10) != NULL);
    KT_CHECK(wait_for(&r2.done, 1, 5000u));
    KT_CHECK(wait_for(&srv.done, 1, 5000u));

    KT_CHECK_INT_EQ(r1.rc, HTTP_OK);
    KT_CHECK_INT_EQ(r2.rc, HTTP_OK);
    KT_CHECK(!conn.alive);
    KT_CHECK(conn.ctx == NULL);
    KT_CHECK_INT_EQ(srv.accepts, 1);

    http_conn_close(&conn);
}

struct chunk_cl_srv {
    k_u16_t port;
    int reqs;
    atomic_int done;
};

static void chunk_cl_server(void *arg)
{
    struct chunk_cl_srv *srv = (struct chunk_cl_srv *)arg;
    k_server_t *listener = k_server_listen(srv->port);
    k_socket_t *client;
    char req[1024];
    k_size_t used = 0;

    if (listener == NULL) {
        atomic_store_explicit(&srv->done, 1, memory_order_release);
        return;
    }

    client = k_server_accept(listener, 5000u);
    if (client == NULL) {
        k_server_close(listener);
        atomic_store_explicit(&srv->done, 1, memory_order_release);
        return;
    }

    if (recv_until_head(client, req, sizeof(req), &used, k_sysinfo_uptime_ms() + 5000u)) {
        srv->reqs++;
        (void)send_all(client, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
                               "3\r\nabc\r\n2\r\nde\r\n0\r\n\r\n");
        {
            char *next = strstr(req, "\r\n\r\n");
            k_size_t rest = 0;

            if (next != NULL) {
                next += 4;
                rest = used - (k_size_t)(next - req);
                memmove(req, next, rest);
                used = rest;
                req[used] = '\0';
            } else {
                used = 0;
                req[0] = '\0';
            }
        }

        if (recv_until_head(client, req, sizeof(req), &used, k_sysinfo_uptime_ms() + 5000u)) {
            srv->reqs++;
            (void)send_all(client, "HTTP/1.1 200 OK\r\nContent-Length: 4\r\n"
                                   "Connection: close\r\n\r\nwxyz");
        }
    }

    k_sched_sleep_ms(50);
    k_socket_close(client);
    k_server_close(listener);
    atomic_store_explicit(&srv->done, 1, memory_order_release);
}

static void test_chunked_then_content_length(void)
{
    struct chunk_cl_srv srv;
    struct http_conn conn;
    struct ka_sink sink1;
    struct ka_sink sink2;
    struct stream_req r1;
    struct stream_req r2;
    const struct http_transport *transport = net_http_transport();
    char url1[64];
    char url2[64];
    k_u16_t port = ka_free_port();

    ktest_begin("http: chunked then content-length on one connection keeps body boundaries");

    KT_CHECK(port != 0u);
    memset(&srv, 0, sizeof(srv));
    srv.port = port;
    KT_CHECK(task_create("ka3srv", chunk_cl_server, &srv, 10) != NULL);
    k_sched_sleep_ms(50);

    http_conn_init(&conn, transport);

    ka_sink_init(&sink1);
    ka_sink_init(&sink2);
    snprintf(url1, sizeof(url1), "http://127.0.0.1:%u/a", (unsigned)port);
    snprintf(url2, sizeof(url2), "http://127.0.0.1:%u/b", (unsigned)port);

    memset(&r1, 0, sizeof(r1));
    r1.conn = &conn;
    r1.url = url1;
    r1.transport = transport;
    r1.sink = &sink1;
    KT_CHECK(task_create("ka3c1", stream_task, &r1, 10) != NULL);
    KT_CHECK(wait_for(&r1.done, 1, 5000u));

    memset(&r2, 0, sizeof(r2));
    r2.conn = &conn;
    r2.url = url2;
    r2.transport = transport;
    r2.sink = &sink2;
    KT_CHECK(task_create("ka3c2", stream_task, &r2, 10) != NULL);
    KT_CHECK(wait_for(&r2.done, 1, 5000u));
    KT_CHECK(wait_for(&srv.done, 1, 5000u));

    KT_CHECK_INT_EQ(r1.rc, HTTP_OK);
    KT_CHECK_INT_EQ(r1.status, 200);
    KT_CHECK_STR_EQ(sink1.text, "abcde");

    KT_CHECK_INT_EQ(r2.rc, HTTP_OK);
    KT_CHECK_INT_EQ(r2.status, 200);
    KT_CHECK_STR_EQ(sink2.text, "wxyz");
    KT_CHECK_INT_EQ(srv.reqs, 2);

    http_conn_close(&conn);
}

struct drop_srv {
    k_u16_t port;
    int accepts;
    int reqs;
    atomic_int done;
};

static void drop_server(void *arg)
{
    struct drop_srv *srv = (struct drop_srv *)arg;
    k_server_t *listener = k_server_listen(srv->port);
    k_socket_t *client;
    char req[1024];
    k_size_t used = 0;

    if (listener == NULL) {
        atomic_store_explicit(&srv->done, 1, memory_order_release);
        return;
    }

    client = k_server_accept(listener, 5000u);
    if (client != NULL) {
        srv->accepts++;
        used = 0;
        req[0] = '\0';
        if (recv_until_head(client, req, sizeof(req), &used, k_sysinfo_uptime_ms() + 5000u)) {
            srv->reqs++;
            (void)send_all(client, "HTTP/1.1 200 OK\r\nContent-Length: 3\r\n\r\none");
        }
        k_sched_sleep_ms(20);
        k_socket_close(client);
    }

    client = k_server_accept(listener, 5000u);
    if (client != NULL) {
        srv->accepts++;
        used = 0;
        req[0] = '\0';
        if (recv_until_head(client, req, sizeof(req), &used, k_sysinfo_uptime_ms() + 5000u)) {
            srv->reqs++;
            (void)send_all(client, "HTTP/1.1 200 OK\r\nContent-Length: 3\r\n"
                                   "Connection: close\r\n\r\ntwo");
        }
        k_sched_sleep_ms(20);
        k_socket_close(client);
    }

    k_server_close(listener);
    atomic_store_explicit(&srv->done, 1, memory_order_release);
}

static void test_reopen_after_server_close(void)
{
    struct drop_srv srv;
    struct http_conn conn;
    struct ka_sink sink1;
    struct ka_sink sink2;
    struct stream_req r1;
    struct stream_req r2;
    const struct http_transport *transport = net_http_transport();
    char url1[64];
    char url2[64];
    k_u16_t port = ka_free_port();

    ktest_begin("http: after server closes mid-connection, next request reopens");

    KT_CHECK(port != 0u);
    memset(&srv, 0, sizeof(srv));
    srv.port = port;
    KT_CHECK(task_create("ka4srv", drop_server, &srv, 10) != NULL);
    k_sched_sleep_ms(50);

    http_conn_init(&conn, transport);

    ka_sink_init(&sink1);
    ka_sink_init(&sink2);
    snprintf(url1, sizeof(url1), "http://127.0.0.1:%u/first", (unsigned)port);
    snprintf(url2, sizeof(url2), "http://127.0.0.1:%u/second", (unsigned)port);

    memset(&r1, 0, sizeof(r1));
    r1.conn = &conn;
    r1.url = url1;
    r1.transport = transport;
    r1.sink = &sink1;
    KT_CHECK(task_create("ka4c1", stream_task, &r1, 10) != NULL);
    KT_CHECK(wait_for(&r1.done, 1, 5000u));

    KT_CHECK_INT_EQ(r1.rc, HTTP_OK);
    KT_CHECK_STR_EQ(sink1.text, "one");

    memset(&r2, 0, sizeof(r2));
    r2.conn = &conn;
    r2.url = url2;
    r2.transport = transport;
    r2.sink = &sink2;
    KT_CHECK(task_create("ka4c2", stream_task, &r2, 10) != NULL);
    KT_CHECK(wait_for(&r2.done, 1, 5000u));
    KT_CHECK(wait_for(&srv.done, 1, 5000u));

    KT_CHECK_INT_EQ(r2.rc, HTTP_OK);
    KT_CHECK_INT_EQ(r2.status, 200);
    KT_CHECK_STR_EQ(sink2.text, "two");
    KT_CHECK_INT_EQ(srv.accepts, 2);
    KT_CHECK_INT_EQ(srv.reqs, 2);

    http_conn_close(&conn);
}

static void test_idle_timeout_reopens(void)
{
    struct drop_srv srv;
    struct http_conn conn;
    struct ka_sink sink1;
    struct ka_sink sink2;
    struct stream_req r1;
    struct stream_req r2;
    const struct http_transport *transport = net_http_transport();
    char url1[64];
    char url2[64];
    k_u16_t port = ka_free_port();

    ktest_begin("http: idle timeout closes the kept connection before reuse");

    KT_CHECK(port != 0u);
    memset(&srv, 0, sizeof(srv));
    srv.port = port;
    KT_CHECK(task_create("ka5srv", drop_server, &srv, 10) != NULL);
    k_sched_sleep_ms(50);

    http_conn_init(&conn, transport);
    conn.idle_timeout_ms = 1u;

    ka_sink_init(&sink1);
    ka_sink_init(&sink2);
    snprintf(url1, sizeof(url1), "http://127.0.0.1:%u/first", (unsigned)port);
    snprintf(url2, sizeof(url2), "http://127.0.0.1:%u/second", (unsigned)port);

    memset(&r1, 0, sizeof(r1));
    r1.conn = &conn;
    r1.url = url1;
    r1.transport = transport;
    r1.sink = &sink1;
    KT_CHECK(task_create("ka5c1", stream_task, &r1, 10) != NULL);
    KT_CHECK(wait_for(&r1.done, 1, 5000u));
    KT_CHECK_INT_EQ(r1.rc, HTTP_OK);

    k_sched_sleep_ms(20);

    memset(&r2, 0, sizeof(r2));
    r2.conn = &conn;
    r2.url = url2;
    r2.transport = transport;
    r2.sink = &sink2;
    KT_CHECK(task_create("ka5c2", stream_task, &r2, 10) != NULL);
    KT_CHECK(wait_for(&r2.done, 1, 5000u));
    KT_CHECK(wait_for(&srv.done, 1, 5000u));

    KT_CHECK_INT_EQ(r2.rc, HTTP_OK);
    KT_CHECK_STR_EQ(sink2.text, "two");
    KT_CHECK_INT_EQ(srv.accepts, 2);

    http_conn_close(&conn);
}

void test_http_keepalive(void)
{
    test_two_requests_one_socket();
    test_connection_close_resets();
    test_chunked_then_content_length();
    test_reopen_after_server_close();
    test_idle_timeout_reopens();
}
