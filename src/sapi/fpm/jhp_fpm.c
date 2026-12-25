/*
 * jhp_fpm.c - FastCGI process manager ("JHP-FPM"), the counterpart of
 * php-fpm.  Nginx talks to it with:
 *
 *   location ~ \.jhp$ {
 *       fastcgi_pass 127.0.0.1:9000;
 *       include fastcgi_params;
 *       fastcgi_param SCRIPT_FILENAME $document_root$fastcgi_script_name;
 *   }
 *
 * On POSIX the manager forks worker processes, on Windows it starts worker
 * threads; both share the listening socket, like php-fpm's static pool.
 */
#include "jhp.h"
#include "jhp_util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  include <winsock2.h>
#  include <ws2tcpip.h>
#  include <windows.h>
typedef SOCKET sock_t;
#  define BAD_SOCK INVALID_SOCKET
#  define sock_close closesocket
#else
#  include <arpa/inet.h>
#  include <netdb.h>
#  include <netinet/in.h>
#  include <signal.h>
#  include <sys/socket.h>
#  include <sys/types.h>
#  include <sys/un.h>
#  include <sys/wait.h>
#  include <unistd.h>
typedef int sock_t;
#  define BAD_SOCK (-1)
#  define sock_close close
#endif

/* ------------------------------------------------------------------ */
/* FastCGI protocol                                                    */
/* ------------------------------------------------------------------ */
#define FCGI_VERSION_1       1
#define FCGI_BEGIN_REQUEST   1
#define FCGI_ABORT_REQUEST   2
#define FCGI_END_REQUEST     3
#define FCGI_PARAMS          4
#define FCGI_STDIN           5
#define FCGI_STDOUT          6
#define FCGI_STDERR          7
#define FCGI_GET_VALUES      9
#define FCGI_GET_VALUES_RES 10
#define FCGI_UNKNOWN_TYPE    11
#define FCGI_RESPONDER       1
#define FCGI_KEEP_CONN       1

#define FCGI_MAX_CONTENT 32768

typedef struct {
    sock_t        fd;
    unsigned char reqid[2];
    int           headers_done;
    unsigned char *headers;
    size_t        headers_len;
    size_t        headers_cap;
} fcgi_conn;

static int read_exact(sock_t fd, unsigned char *buf, size_t n)
{
    size_t got = 0;
    while (got < n) {
        int r = (int)recv(fd, (char *)buf + got, (int)(n - got), 0);
        if (r <= 0)
            return -1;
        got += (size_t)r;
    }
    return 0;
}

static int write_all(sock_t fd, const unsigned char *buf, size_t n)
{
    size_t sent = 0;
    while (sent < n) {
        int r = (int)send(fd, (const char *)buf + sent, (int)(n - sent), 0);
        if (r <= 0)
            return -1;
        sent += (size_t)r;
    }
    return 0;
}

static int send_record(fcgi_conn *c, unsigned char type, const unsigned char *data, size_t len)
{
    unsigned char hdr[8];
    size_t off = 0;

    while (off < len || (len == 0 && off == 0)) {
        size_t chunk = len - off;
        if (chunk > FCGI_MAX_CONTENT)
            chunk = FCGI_MAX_CONTENT;
        hdr[0] = FCGI_VERSION_1;
        hdr[1] = type;
        hdr[2] = c->reqid[0];
        hdr[3] = c->reqid[1];
        hdr[4] = (unsigned char)(chunk >> 8);
        hdr[5] = (unsigned char)(chunk & 0xff);
        hdr[6] = 0;
        hdr[7] = 0;
        if (write_all(c->fd, hdr, 8) != 0)
            return -1;
        if (chunk && write_all(c->fd, data + off, chunk) != 0)
            return -1;
        off += chunk;
        if (len == 0)
            break;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* response plumbing                                                   */
/* ------------------------------------------------------------------ */
static const char *reason_for(int code)
{
    switch (code) {
    case 200: return "OK";
    case 201: return "Created";
    case 204: return "No Content";
    case 301: return "Moved Permanently";
    case 302: return "Found";
    case 304: return "Not Modified";
    case 307: return "Temporary Redirect";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 413: return "Request Entity Too Large";
    case 414: return "Request URI Too Long";
    case 431: return "Request Header Fields Too Large";
    case 501: return "Not Implemented";
    case 500: return "Internal Server Error";
    case 502: return "Bad Gateway";
    case 503: return "Service Unavailable";
    case 504: return "Gateway Timeout";
    default:  return "OK";
    }
}

static int conn_header(fcgi_conn *c, const char *name, const char *value)
{
    char line[2048];
    size_t l, need;
    unsigned char *p;

    if (c->headers_done)
        return 0;
    snprintf(line, sizeof(line), "%s: %s\r\n", name, value);
    l = strlen(line);
    need = c->headers_len + l;
    if (need + 1 > c->headers_cap) {
        size_t cap = c->headers_cap ? c->headers_cap * 2 : 512;
        while (cap < need + 1)
            cap *= 2;
        p = (unsigned char *)realloc(c->headers, cap);
        if (!p)
            return 0;
        c->headers = p;
        c->headers_cap = cap;
    }
    memcpy(c->headers + c->headers_len, line, l);
    c->headers_len = need;
    c->headers[need] = '\0';
    return 1;
}

static void conn_begin_response(fcgi_conn *c, int status)
{
    unsigned char head[64];
    int n;

    if (c->headers_done)
        return;
    c->headers_done = 1;
    n = snprintf((char *)head, sizeof(head), "Status: %d %s\r\n", status, reason_for(status));
    send_record(c, FCGI_STDOUT, head, (size_t)n);
    if (c->headers_len)
        send_record(c, FCGI_STDOUT, c->headers, c->headers_len);
    send_record(c, FCGI_STDOUT, (const unsigned char *)"\r\n", 2);
}

/* the status needs to reach conn_begin_response, so keep it in the conn */
typedef struct {
    fcgi_conn conn;
    int       status;
} fcgi_ctx;

static size_t ctx_write(void *ud, const char *buf, size_t len)
{
    fcgi_ctx *x = (fcgi_ctx *)ud;
    if (!x->conn.headers_done)
        conn_begin_response(&x->conn, x->status);
    if (len)
        send_record(&x->conn, FCGI_STDOUT, (const unsigned char *)buf, len);
    return len;
}

static int ctx_header(void *ud, const char *name, const char *value)
{
    fcgi_ctx *x = (fcgi_ctx *)ud;
    return conn_header(&x->conn, name, value);
}

static int ctx_status(void *ud, int code)
{
    fcgi_ctx *x = (fcgi_ctx *)ud;
    x->status = code;
    return 1;
}

static int ctx_flush(void *ud)
{
    fcgi_ctx *x = (fcgi_ctx *)ud;
    if (!x->conn.headers_done)
        conn_begin_response(&x->conn, x->status);
    return 0;
}

/* ------------------------------------------------------------------ */
/* params                                                              */
/* ------------------------------------------------------------------ */
static int decode_params(const unsigned char *data, size_t len, jhp_request *r)
{
    size_t p = 0;

    while (p < len) {
        unsigned nlen, vlen;
        if (data[p] >> 7) {
            if (p + 4 > len)
                return -1;
            nlen = ((unsigned)(data[p] & 0x7f) << 24) | ((unsigned)data[p + 1] << 16) |
                   ((unsigned)data[p + 2] << 8) | data[p + 3];
            p += 4;
        } else {
            nlen = data[p++];
        }
        if (p >= len)
            return -1;
        if (data[p] >> 7) {
            if (p + 4 > len)
                return -1;
            vlen = ((unsigned)(data[p] & 0x7f) << 24) | ((unsigned)data[p + 1] << 16) |
                   ((unsigned)data[p + 2] << 8) | data[p + 3];
            p += 4;
        } else {
            vlen = data[p++];
        }
        if (p + nlen + vlen > len)
            return -1;
        {
            char *name = (char *)malloc(nlen + 1);
            char *value = (char *)malloc(vlen + 1);
            if (!name || !value) {
                free(name);
                free(value);
                return -1;
            }
            memcpy(name, data + p, nlen);
            name[nlen] = '\0';
            memcpy(value, data + p + nlen, vlen);
            value[vlen] = '\0';
            jhp_request_set_env(r, name, value);
            free(name);
            free(value);
        }
        p += nlen + vlen;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* one request                                                         */
/* ------------------------------------------------------------------ */
static void send_end_request(fcgi_conn *c, int app_status)
{
    unsigned char body[8];
    body[0] = (unsigned char)(app_status >> 24);
    body[1] = (unsigned char)(app_status >> 16);
    body[2] = (unsigned char)(app_status >> 8);
    body[3] = (unsigned char)(app_status & 0xff);
    body[4] = 0; /* request complete */
    body[5] = body[6] = body[7] = 0;
    send_record(c, FCGI_END_REQUEST, body, 8);
}

static int handle_connection(sock_t fd)
{
    fcgi_ctx x;
    jhp_request *r = NULL;
    unsigned char hdr[8];
    unsigned char *params = NULL;
    size_t params_len = 0, params_cap = 0;
    unsigned char *stdin_data = NULL;
    size_t stdin_len = 0, stdin_cap = 0;
    int keep = 0, rc = 0;
    int params_done = 0, stdin_done = 0;
    int stdin_too_big = 0;
    size_t post_max = 0;
    {
        long long lim = jhp_ini_get_size("jhp.post_max_size", 64LL * 1024 * 1024);
        post_max = lim > 0 ? (size_t)lim : 0;
    }

    memset(&x, 0, sizeof(x));
    x.conn.fd = fd;
    x.status = 200;

    for (;;) {
        unsigned char type;
        size_t clen, plen;

        if (read_exact(fd, hdr, 8) != 0)
            break;
        if (hdr[0] != FCGI_VERSION_1)
            break;
        type = hdr[1];
        x.conn.reqid[0] = hdr[2];
        x.conn.reqid[1] = hdr[3];
        clen = ((size_t)hdr[4] << 8) | hdr[5];
        plen = hdr[6];

        if (type == FCGI_BEGIN_REQUEST) {
            unsigned char body[8];
            if (clen != 8 || read_exact(fd, body, 8) != 0)
                break;
            keep = (body[2] & FCGI_KEEP_CONN) ? 1 : 0;
        } else if (type == FCGI_PARAMS) {
            unsigned char buf[4096];
            size_t got = 0;
            while (got < clen) {
                size_t want = clen - got;
                if (want > sizeof(buf))
                    want = sizeof(buf);
                if (read_exact(fd, buf, want) != 0)
                    goto fail;
                if (params_len + want + 1 > params_cap) {
                    size_t cap = params_cap ? params_cap * 2 : 4096;
                    unsigned char *np;
                    while (cap < params_len + want + 1)
                        cap *= 2;
                    np = (unsigned char *)realloc(params, cap);
                    if (!np) {
                        free(params);
                        free(stdin_data);
                        goto fail;
                    }
                    params = np;
                    params_cap = cap;
                }
                memcpy(params + params_len, buf, want);
                params_len += want;
                got += want;
            }
        } else if (type == FCGI_STDIN) {
            unsigned char buf[8192];
            size_t got = 0;
            while (got < clen) {
                size_t want = clen - got;
                if (want > sizeof(buf))
                    want = sizeof(buf);
                if (read_exact(fd, buf, want) != 0) {
                    goto fail;
                }
                /* FPM had no ceiling at all: a client could make one request
                   grow the buffer until malloc failed */
                if (post_max && stdin_len + want > post_max) {
                    stdin_too_big = 1;
                    got += want;      /* the record was read, just not kept */
                    continue;
                }
                if (stdin_len + want + 1 > stdin_cap) {
                    size_t cap = stdin_cap ? stdin_cap * 2 : 8192;
                    unsigned char *np;
                    while (cap < stdin_len + want + 1)
                        cap *= 2;
                    np = (unsigned char *)realloc(stdin_data, cap);
                    if (!np) {
                        free(params);
                        free(stdin_data);
                        goto fail;
                    }
                    stdin_data = np;
                    stdin_cap = cap;
                }
                memcpy(stdin_data + stdin_len, buf, want);
                stdin_len += want;
                got += want;
            }
        } else {
            /* drain unknown record */
            unsigned char buf[1024];
            size_t left = clen;
            while (left) {
                size_t want = left > sizeof(buf) ? sizeof(buf) : left;
                if (read_exact(fd, buf, want) != 0) {
                    goto fail;
                }
                left -= want;
            }
        }
        if (plen) {
            unsigned char pad[256];
            if (plen > sizeof(pad) || read_exact(fd, pad, plen) != 0)
                break;
        }

        if ((type == FCGI_PARAMS || type == FCGI_STDIN) && clen == 0) {
            if (type == FCGI_PARAMS)
                params_done = 1;
            else
                stdin_done = 1;
        }

        /* The request is complete once both PARAMS and STDIN have been
         * terminated: nginx sends PARAMS ..., empty PARAMS, STDIN body ...,
         * empty STDIN.  Starting on the empty PARAMS record would silently
         * drop POST bodies, so we wait for both terminators. */
        if (params_done && stdin_done) {
            const char *file;
            jhp_sapi sapi;

            memset(&sapi, 0, sizeof(sapi));
            sapi.name = "fpm";
            sapi.write = ctx_write;
            sapi.header = ctx_header;
            sapi.status = ctx_status;
            sapi.flush = ctx_flush;
            sapi.ud = &x;

            x.conn.headers_done = 0;
            x.conn.headers_len = 0;
            x.status = 200;

            r = jhp_request_begin(&sapi);
            if (!r) {
                send_end_request(&x.conn, 1);
                break;
            }
            if (stdin_too_big) {
                char msg[160];
                int n;
                ctx_status(&x, 413);
                ctx_header(&x, "Content-Type", "text/plain; charset=UTF-8");
                n = snprintf(msg, sizeof(msg),
                             "POST body exceeds jhp.post_max_size (%s)\n",
                             jhp_ini_get("jhp.post_max_size", "64M"));
                ctx_write(&x, msg, n > 0 ? (size_t)n : 0);
                if (!x.conn.headers_done)
                    conn_begin_response(&x.conn, 413);
                send_record(&x.conn, FCGI_STDOUT, (const unsigned char *)"", 0);
                send_end_request(&x.conn, 0);
                jhp_request_end(r);
                r = NULL;
                params_len = 0;
                stdin_len = 0;
                stdin_too_big = 0;
                params_done = stdin_done = 0;
                if (!keep)
                    break;
                continue;
            }
            {
                char *pn = (char *)malloc(params_len + 1);
                if (pn) {
                    memcpy(pn, params, params_len);
                    pn[params_len] = '\0';
                    decode_params((const unsigned char *)pn, params_len, r);
                    free(pn);
                }
            }
            if (stdin_len)
                jhp_request_set_body(r, (const char *)stdin_data, stdin_len);
            file = jhp_request_env(r, "SCRIPT_FILENAME");
            if (!file || !*file) {
                const char *doc = jhp_request_env(r, "DOCUMENT_ROOT");
                const char *uri = jhp_request_env(r, "SCRIPT_NAME");
                char joined[2048];
                if (doc && uri) {
                    snprintf(joined, sizeof(joined), "%s%s", doc, uri);
                    jhp_request_set_env(r, "SCRIPT_FILENAME", joined);
                    file = joined;
                }
            }
            rc = 0;
            if (file && *file && !jhp_doc_root_allows(file)) {
                ctx_status(&x, 403);
                ctx_header(&x, "Content-Type", "text/plain");
                ctx_write(&x, "Script outside jhp.doc_root\n", 28);
                rc = 1;
            } else if (file && *file) {
                rc = jhp_request_execute(r, file);
            } else {
                ctx_header(&x, "Content-Type", "text/plain");
                ctx_write(&x, "No SCRIPT_FILENAME in FastCGI params\n", 38);
                rc = 1;
            }
            if (!x.conn.headers_done)
                conn_begin_response(&x.conn, x.status);
            {
                char eof = 0;
                (void)eof;
            }
            send_record(&x.conn, FCGI_STDOUT, (const unsigned char *)"", 0);
            send_end_request(&x.conn, rc ? 1 : (jhp_request_exit_code(r) > 0 ? jhp_request_exit_code(r) : 0));
            jhp_request_end(r);
            r = NULL;
            params_len = 0;
            stdin_len = 0;
            params_done = stdin_done = 0;
            if (!keep)
                break;
        }
    }
    free(params);
    free(stdin_data);
    free(x.conn.headers);
    return 0;

fail:
    free(params);
    free(stdin_data);
    free(x.conn.headers);
    return -1;
}

/* ------------------------------------------------------------------ */
/* listener / workers                                                  */
/* ------------------------------------------------------------------ */
static volatile int g_stop = 0;

#ifndef _WIN32
static void on_signal(int sig)
{
    (void)sig;
    g_stop = 1;
}
#endif

static sock_t create_listener(const char *addr)
{
    if (!addr || !*addr)
        addr = "127.0.0.1:9000";
#ifndef _WIN32
    if (!strncmp(addr, "unix:", 5)) {
        struct sockaddr_un sa;
        sock_t fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd < 0)
            return BAD_SOCK;
        memset(&sa, 0, sizeof(sa));
        sa.sun_family = AF_UNIX;
        snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", addr + 5);
        unlink(sa.sun_path);
        if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
            sock_close(fd);
            return BAD_SOCK;
        }
        listen(fd, 128);
        return fd;
    }
#endif
    {
        char host[128] = "127.0.0.1";
        int port = 9000;
        const char *colon = strrchr(addr, ':');
        struct sockaddr_in sa;
        sock_t fd;
        int yes = 1;

        if (colon) {
            size_t hl = (size_t)(colon - addr);
            if (hl >= sizeof(host))
                hl = sizeof(host) - 1;
            memcpy(host, addr, hl);
            host[hl] = '\0';
            port = atoi(colon + 1);
        }
        fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd == BAD_SOCK)
            return BAD_SOCK;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (const char *)&yes, sizeof(yes));
        memset(&sa, 0, sizeof(sa));
        sa.sin_family = AF_INET;
        sa.sin_port = htons((unsigned short)port);
        if (!strcmp(host, "*") || !strcmp(host, "0.0.0.0")) {
            sa.sin_addr.s_addr = htonl(INADDR_ANY);
        } else {
            /* inet_addr() only takes dotted quads: resolve "localhost" too */
            struct addrinfo hints, *res = NULL;
            memset(&hints, 0, sizeof(hints));
            hints.ai_family = AF_INET;
            hints.ai_socktype = SOCK_STREAM;
            if (getaddrinfo(host, NULL, &hints, &res) == 0 && res) {
                sa.sin_addr = ((struct sockaddr_in *)res->ai_addr)->sin_addr;
                freeaddrinfo(res);
            } else {
                fprintf(stderr, "jhp-fpm: cannot resolve host %s\n", host);
                sock_close(fd);
                return BAD_SOCK;
            }
        }
        if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
            fprintf(stderr, "jhp-fpm: bind %s failed\n", addr);
            sock_close(fd);
            return BAD_SOCK;
        }
        listen(fd, 128);
        return fd;
    }
}

static void serve_loop(sock_t lfd)
{
    while (!g_stop) {
        sock_t c = accept(lfd, NULL, NULL);
        if (c == BAD_SOCK) {
#ifndef _WIN32
            if (g_stop)
                break;
#endif
            continue;
        }
        handle_connection(c);
        sock_close(c);
    }
}

#ifdef _WIN32
static DWORD WINAPI worker_thread(LPVOID param)
{
    serve_loop((sock_t)(intptr_t)param);
    jhp_thread_cleanup();
    return 0;
}
#endif

int main(int argc, char **argv)
{
    const char *addr = NULL, *ini = NULL;
    sock_t lfd;
    int workers = 2, i;

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-c") && i + 1 < argc)
            ini = argv[++i];
        else if ((!strcmp(argv[i], "-y") || !strcmp(argv[i], "--config")) && i + 1 < argc)
            ini = argv[++i];
        else if (!strcmp(argv[i], "-l") && i + 1 < argc)
            addr = argv[++i];
        else if (!strcmp(argv[i], "-w") && i + 1 < argc)
            workers = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-v")) {
            printf("JHP %s (fpm)\n", jhp_version());
            return 0;
        } else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
            printf("Usage: jhp-fpm [-l host:port|unix:/path] [-w workers] [-c jhp.ini]\n");
            return 0;
        }
    }

    jhp_startup(ini);
    if (!addr)
        addr = jhp_ini_get("jhp.fpm.listen", "127.0.0.1:9000");
    if (!workers || workers < 1)
        workers = (int)jhp_ini_get_long("jhp.fpm.max_children", 2);
    if (workers < 1)
        workers = 1;
    if (workers > 64)
        workers = 64;

#ifdef _WIN32
    {
        WSADATA wsa;
        WSAStartup(MAKEWORD(2, 2), &wsa);
    }
#endif
    lfd = create_listener(addr);
    if (lfd == BAD_SOCK) {
        fprintf(stderr, "jhp-fpm: cannot listen on %s\n", addr);
        return 1;
    }
    fprintf(stderr, "jhp-fpm: listening on %s with %d worker(s), pid %d\n", addr, workers,
            jhp_getpid());

#ifndef _WIN32
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGCHLD, SIG_IGN);
    signal(SIGPIPE, SIG_IGN);   /* a client may vanish mid-response */
    if (workers > 1) {
        int w;
        for (w = 1; w < workers; w++) {
            pid_t pid = fork();
            if (pid == 0) {
                serve_loop(lfd);
                _exit(0);
            }
            if (pid < 0)
                break;
        }
    }
    serve_loop(lfd);
    sock_close(lfd);
#else
    {
        HANDLE *threads = (HANDLE *)calloc((size_t)workers, sizeof(HANDLE));
        int w;
        for (w = 1; w < workers; w++)
            threads[w] = CreateThread(NULL, 0, worker_thread, (LPVOID)(intptr_t)lfd, 0, NULL);
        serve_loop(lfd);
        for (w = 1; w < workers; w++) {
            if (threads[w])
                WaitForSingleObject(threads[w], 1000);
        }
        free(threads);
    }
    sock_close(lfd);
    WSACleanup();
#endif
    jhp_shutdown();
    return 0;
}
