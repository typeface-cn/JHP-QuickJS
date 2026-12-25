/*
 * jhp_std_net.c - sockets, name resolution and a small HTTP client.
 *
 * Backs fsockopen()/pfsockopen(), gethostbyname()/gethostbyaddr(),
 * checkdnsrr(), get_headers() and the http(s) branch of file_get_contents().
 * Only plain http:// is implemented: there is no TLS backend in the runtime.
 */
#include "jhp_internal.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN     /* already set by the build for MSVC */
#  endif
#  include <winsock2.h>
#  include <ws2tcpip.h>
#  include <io.h>
#  include <fcntl.h>
typedef SOCKET jsock_t;
#  define JSOCK_BAD  INVALID_SOCKET
#else
#  include <sys/types.h>
#  include <sys/socket.h>
#  include <arpa/inet.h>
#  include <netdb.h>
#  include <netinet/in.h>
#  include <netinet/tcp.h>
#  include <unistd.h>
#  include <fcntl.h>
#  include <errno.h>
#  include <sys/select.h>
typedef int jsock_t;
#  define JSOCK_BAD  (-1)
#endif

static void sock_set_timeout(jsock_t s, int timeout_ms);
static const char *strcasestr_local(const char *hay, const char *needle);
static int strncasecmp_local(const char *a, const char *b, size_t n);
static char *strtok_r_local(char *s, const char *delim, char **save);

static void net_init(void)
{
#ifdef _WIN32
    static int done;
    WSADATA w;
    if (!done && WSAStartup(MAKEWORD(2, 2), &w) == 0)
        done = 1;
#endif
}

static void sock_close(jsock_t s)
{
#ifdef _WIN32
    closesocket(s);
#else
    close(s);
#endif
}

static int sock_would_block(void)
{
#ifdef _WIN32
    return WSAGetLastError() == WSAEWOULDBLOCK;
#else
    return errno == EINPROGRESS || errno == EWOULDBLOCK;
#endif
}

static int sock_set_blocking(jsock_t s, int blocking)
{
#ifdef _WIN32
    u_long mode = blocking ? 0 : 1;
    return ioctlsocket(s, FIONBIO, &mode) == 0;
#else
    int fl = fcntl(s, F_GETFL, 0);
    if (fl < 0)
        return 0;
    fl = blocking ? (fl & ~O_NONBLOCK) : (fl | O_NONBLOCK);
    return fcntl(s, F_SETFL, fl) == 0;
#endif
}

/* TCP connect with an optional timeout (ms).  Returns JSOCK_BAD on failure. */
static jsock_t tcp_connect(const char *host, int port, int timeout_ms)
{
    struct addrinfo hints, *res = NULL, *ai;
    char portbuf[16];
    jsock_t s = JSOCK_BAD;

    net_init();
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    snprintf(portbuf, sizeof(portbuf), "%d", port);
    if (getaddrinfo(host, portbuf, &hints, &res) != 0)
        return JSOCK_BAD;
    for (ai = res; ai; ai = ai->ai_next) {
        int ok = 0;
        s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s == JSOCK_BAD)
            continue;
        if (timeout_ms <= 0) {
            ok = connect(s, ai->ai_addr, (int)ai->ai_addrlen) == 0;
        } else {
            fd_set wfds;
            struct timeval tv;
            int rc;
            sock_set_blocking(s, 0);
            rc = connect(s, ai->ai_addr, (int)ai->ai_addrlen);
            if (rc != 0 && sock_would_block()) {
                FD_ZERO(&wfds);
                FD_SET(s, &wfds);
                tv.tv_sec = timeout_ms / 1000;
                tv.tv_usec = (timeout_ms % 1000) * 1000;
                if (select((int)s + 1, NULL, &wfds, NULL, &tv) > 0) {
                    int soerr = 0;
                    int slen = (int)sizeof(soerr);
                    if (getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&soerr, &slen) == 0 && soerr == 0)
                        ok = 1;
                }
            } else if (rc == 0) {
                ok = 1;
            }
            sock_set_blocking(s, 1);
        }
        if (ok)
            break;
        sock_close(s);
        s = JSOCK_BAD;
    }
    freeaddrinfo(res);
    if (s != JSOCK_BAD)
        sock_set_timeout(s, timeout_ms);
    return s;
}

/* Bound blocking reads/writes so a stalled peer cannot hang a worker. */
static void sock_set_timeout(jsock_t s, int timeout_ms)
{
    if (timeout_ms <= 0)
        return;
#ifdef _WIN32
    {
        DWORD ms = (DWORD)timeout_ms;
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&ms, sizeof(ms));
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&ms, sizeof(ms));
    }
#else
    {
        struct timeval tv;
        tv.tv_sec = timeout_ms / 1000;
        tv.tv_usec = (timeout_ms % 1000) * 1000;
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv));
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, sizeof(tv));
    }
#endif
}

/* Wrap a socket into a FILE* so the regular fread()/fwrite()/fclose() handle
   table works unchanged. */
static FILE *sock_to_file(jsock_t s)
{
    FILE *f;
    int one = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof(one));
#ifdef _WIN32
    {
        int fd = _open_osfhandle((intptr_t)s, _O_RDWR | _O_BINARY);
        if (fd < 0)
            return NULL;
        f = _fdopen(fd, "r+b");
    }
#else
    f = fdopen(s, "r+b");
#endif
    if (f)
        setvbuf(f, NULL, _IONBF, 0);
    return f;
}

/* ------------------------------------------------------------------ */
/* name resolution                                                     */
/* ------------------------------------------------------------------ */
static const char *arg_str(JSContext *ctx, JSValueConst v, size_t *len)
{
    if (len)
        *len = 0;
    return JS_ToCStringLen(ctx, len, v);
}

static JSValue js_gethostbyname(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    const char *host;
    struct addrinfo hints, *res = NULL;
    JSValue r;
    char buf[64];
    int rc;

    (void)this_val;
    if (argc < 1)
        return JS_FALSE;
    host = arg_str(ctx, argv[0], NULL);
    if (!host)
        return JS_EXCEPTION;
    net_init();
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    rc = getaddrinfo(host, NULL, &hints, &res);
    if (rc != 0 || !res) {
        r = JS_NewString(ctx, host);         /* PHP returns the input unchanged */
        JS_FreeCString(ctx, host);
        return r;
    }
    {
        struct sockaddr_in *in = (struct sockaddr_in *)res->ai_addr;
        const unsigned char *b = (const unsigned char *)&in->sin_addr;
        snprintf(buf, sizeof(buf), "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
    }
    freeaddrinfo(res);
    JS_FreeCString(ctx, host);
    return JS_NewString(ctx, buf);
}

static JSValue js_gethostbyaddr(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    const char *ip;
    struct sockaddr_in in;
    char host[NI_MAXHOST];
    int rc;

    (void)this_val;
    if (argc < 1)
        return JS_FALSE;
    ip = arg_str(ctx, argv[0], NULL);
    if (!ip)
        return JS_EXCEPTION;
    memset(&in, 0, sizeof(in));
    in.sin_family = AF_INET;
    in.sin_addr.s_addr = inet_addr(ip);
    if (in.sin_addr.s_addr == INADDR_NONE) {
        JS_FreeCString(ctx, ip);
        return JS_FALSE;
    }
    net_init();
    rc = getnameinfo((struct sockaddr *)&in, sizeof(in), host, sizeof(host), NULL, 0, 0);
    JS_FreeCString(ctx, ip);
    if (rc != 0)
        return JS_FALSE;
    return JS_NewString(ctx, host);
}

static JSValue js_checkdnsrr(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    const char *host, *type = "A";
    const char *type_owned = NULL;
    struct addrinfo hints, *res = NULL;
    int ok = 0, is_a;

    (void)this_val;
    if (argc < 1)
        return JS_FALSE;
    host = arg_str(ctx, argv[0], NULL);
    if (!host)
        return JS_EXCEPTION;
    if (argc >= 2 && JS_IsString(argv[1])) {
        type_owned = JS_ToCString(ctx, argv[1]);
        if (!type_owned) {          /* out of memory or a pending exception */
            JS_FreeCString(ctx, host);
            return JS_EXCEPTION;
        }
        type = type_owned;
    }
    /* Only address records can be answered with the resolver API that ships
       with the C runtime; MX/NS/TXT/... report false. */
    if (strcmp(type, "A") != 0 && strcmp(type, "AAAA") != 0 && strcmp(type, "ANY") != 0) {
        if (type_owned)
            JS_FreeCString(ctx, type_owned);
        JS_FreeCString(ctx, host);
        return JS_FALSE;
    }
    is_a = strcmp(type, "AAAA") == 0 ? 0 : 1;
    if (type_owned)
        JS_FreeCString(ctx, type_owned);
    net_init();
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = is_a ? AF_UNSPEC : AF_INET6;
    hints.ai_socktype = SOCK_STREAM;
    ok = getaddrinfo(host, NULL, &hints, &res) == 0;
    if (res)
        freeaddrinfo(res);
    JS_FreeCString(ctx, host);
    return ok ? JS_TRUE : JS_FALSE;
}

/* ------------------------------------------------------------------ */
/* fsockopen                                                           */
/* ------------------------------------------------------------------ */
static JSValue sock_open(JSContext *ctx, int argc, JSValueConst *argv)
{
    jhp_request *r = (jhp_request *)JS_GetContextOpaque(ctx);
    const char *host;
    int32_t port = 0, timeout = 0;
    jsock_t s;
    FILE *f;
    int slot;

    if (!r || argc < 2)
        return JS_FALSE;
    host = arg_str(ctx, argv[0], NULL);
    if (!host)
        return JS_EXCEPTION;
    JS_ToInt32(ctx, &port, argv[1]);
    if (argc >= 3 && JS_IsNumber(argv[2]))
        JS_ToInt32(ctx, &timeout, argv[2]);
    s = tcp_connect(host, port, timeout);
    JS_FreeCString(ctx, host);
    if (s == JSOCK_BAD)
        return JS_FALSE;
    f = sock_to_file(s);
    if (!f) {
        sock_close(s);
        return JS_FALSE;
    }
    slot = jhp_file_slot(r, f);
    if (slot < 0) {
        fclose(f);
        return JS_FALSE;
    }
    return JS_NewInt32(ctx, slot);
}

static JSValue js_fsockopen(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val;
    return sock_open(ctx, argc, argv);
}

static JSValue js_pfsockopen(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val;
    return sock_open(ctx, argc, argv);
}

/* ------------------------------------------------------------------ */
/* HTTP                                                                */
/* ------------------------------------------------------------------ */
typedef struct {
    char *p;
    size_t len, cap;
} sbuf;

static int sb_put(sbuf *b, const void *data, size_t n)
{
    if (b->len + n + 1 > b->cap) {
        size_t ncap = b->cap ? b->cap : 4096;
        char *np;
        while (b->len + n + 1 > ncap)
            ncap *= 2;
        np = (char *)realloc(b->p, ncap);
        if (!np)
            return -1;
        b->p = np;
        b->cap = ncap;
    }
    memcpy(b->p + b->len, data, n);
    b->len += n;
    b->p[b->len] = '\0';
    return 0;
}

typedef struct {
    int status;
    char *status_text;
    char *headers;          /* raw "Name: value\r\n" lines */
    char *body;
    size_t body_len;
} http_response;

static void http_response_free(http_response *h)
{
    free(h->status_text);
    free(h->headers);
    free(h->body);
    memset(h, 0, sizeof(*h));
}

/* decode "Transfer-Encoding: chunked" in place */
static int dechunk(char *body, size_t len, size_t *outlen)
{
    size_t i = 0, o = 0;

    while (i < len) {
        size_t n = 0;
        int digits = 0;
        while (i < len && body[i] != '\r' && body[i] != '\n') {
            char c = body[i++];
            int v;
            if (c >= '0' && c <= '9') v = c - '0';
            else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
            else { v = 0; }
            n = n * 16 + (size_t)v;
            digits++;
        }
        while (i < len && (body[i] == '\r' || body[i] == '\n'))
            i++;
        if (!digits)
            break;
        if (n == 0)
            break;
        if (i + n > len)
            n = len - i;
        memmove(body + o, body + i, n);
        o += n;
        i += n;
        while (i < len && (body[i] == '\r' || body[i] == '\n'))
            i++;
    }
    body[o] = '\0';
    *outlen = o;
    return 0;
}

/* Anything spliced into the request line or the header block must be free of
   CR/LF: a caller-supplied header value with "\r\n" would otherwise append a
   header of its own (request smuggling / header injection on the client side). */
static int wire_text_ok(const char *s)
{
    if (!s)
        return 1;
    for (; *s; s++) {
        if (*s == '\r' || *s == '\n')
            return 0;
    }
    return 1;
}

/* A header name is an RFC 7230 token. */
static int header_name_ok(const char *s)
{
    if (!s || !*s)
        return 0;
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9'))
            continue;
        if (strchr("!#$%&'*+-.^_`|~", c))
            continue;
        return 0;
    }
    return 1;
}

/* A header value: visible ASCII plus obs-text, no CR/LF, no other controls. */
static int header_value_n_ok(const char *s, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '\r' || c == '\n' || c == 0)
            return 0;
        if (c < 0x20 && c != '\t')
            return 0;
        if (c == 0x7f)
            return 0;
    }
    return 1;
}

static int header_value_ok(const char *s)
{
    return header_value_n_ok(s, s ? strlen(s) : 0);
}

/* Validate a raw header block: "Name: value" lines separated by CRLF, an
   optional trailing CRLF, no continuation lines.  A lone CR or LF inside a
   value, or a line that is not a header, is refused. */
static int header_block_ok(const char *s)
{
    const char *p = s;

    if (!s || !*s)
        return 1;
    while (*p) {
        const char *eol = strstr(p, "\r\n");
        const char *colon;
        size_t nlen;
        char name[128];

        if (p[0] == '\r' || p[0] == '\n' || p[0] == ' ' || p[0] == '\t')
            return 0;                    /* empty line or obs-fold */
        colon = strchr(p, ':');
        if (!colon || (eol && colon > eol))
            return 0;
        nlen = (size_t)(colon - p);
        if (nlen >= sizeof(name))
            return 0;
        memcpy(name, p, nlen);
        name[nlen] = '\0';
        if (!header_name_ok(name))
            return 0;
        {
            const char *vend = eol ? eol : p + strlen(p);
            if (!header_value_n_ok(colon + 1, (size_t)(vend - (colon + 1))))
                return 0;
        }
        if (!eol)
            return 1;                    /* last line without CRLF */
        p = eol + 2;
    }
    return 1;
}

/* Build a header block from { "Name": "value", ... } (or [[name, value], ...]).
   This is the safe entry point: the value never gets to contain a line break,
   so nothing can be smuggled in even when the value comes from user input. */
static char *build_headers_from_js(JSContext *ctx, JSValueConst obj)
{
    JSPropertyEnum *tab = NULL;
    uint32_t len = 0, i;
    jhp_buf buf;
    char *out = NULL;

    memset(&buf, 0, sizeof(buf));
    if (JS_GetOwnPropertyNames(ctx, &tab, &len, obj, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0)
        return NULL;
    for (i = 0; i < len; i++) {
        JSValue v;
        const char *name = JS_AtomToCString(ctx, tab[i].atom);
        const char *val = NULL;
        char line[1024];
        int n;

        v = JS_GetProperty(ctx, obj, tab[i].atom);
        if (JS_IsString(v))
            val = JS_ToCString(ctx, v);
        else if (JS_IsNumber(v))
            val = JS_ToCString(ctx, v);
        JS_FreeValue(ctx, v);
        if (!name || !header_name_ok(name) || !header_value_ok(val)) {
            if (name)
                JS_FreeCString(ctx, name);
            if (val)
                JS_FreeCString(ctx, val);
            goto fail;
        }
        n = snprintf(line, sizeof(line), "%s: %s\r\n", name, val ? val : "");
        if (name)
            JS_FreeCString(ctx, name);
        if (val)
            JS_FreeCString(ctx, val);
        if (n <= 0 || (size_t)n >= sizeof(line))
            goto fail;
        if (jhp_buf_append(&buf, line, (size_t)n) != 0)
            goto fail;
    }
    out = (char *)malloc(buf.len + 1);
    if (!out)
        goto fail;
    if (buf.len)
        memcpy(out, buf.data, buf.len);
    out[buf.len] = '\0';
fail:
    jhp_buf_free(&buf);
    JS_FreePropertyEnum(ctx, tab, len);
    return out;
}

/* one request/response round; returns 0 on success */
static int http_once(const char *host, int port, const char *path, const char *method,
                     const char *extra_headers, const char *body, int timeout_ms,
                     http_response *out)
{
    jsock_t s;
    FILE *f;
    char *req = NULL;
    size_t reqlen = 0;
    sbuf resp = {0};
    char *hdr_end, *line_end, *body_start;
    size_t hdr_len;

    if (!wire_text_ok(host) || !wire_text_ok(path) || !wire_text_ok(method) ||
        !header_block_ok(extra_headers) || !header_name_ok(method))
        return -1;
    s = tcp_connect(host, port, timeout_ms);
    if (s == JSOCK_BAD)
        return -1;
    f = sock_to_file(s);
    if (!f) {
        sock_close(s);
        return -1;
    }
    {
        size_t cap = strlen(method) + strlen(path) + strlen(host) + 320 +
                     (extra_headers ? strlen(extra_headers) : 0) +
                     (body ? strlen(body) * 2 + 32 : 0);
        int n;
        req = (char *)malloc(cap);
        if (!req) {
            fclose(f);
            return -1;
        }
        if (port == 80)
            n = snprintf(req, cap,
                         "%s %s HTTP/1.1\r\n"
                         "Host: %s\r\n"
                         "User-Agent: JHP/1.0\r\n"
                         "Accept: */*\r\n"
                         "Connection: close\r\n",
                         method, path, host);
        else
            n = snprintf(req, cap,
                         "%s %s HTTP/1.1\r\n"
                         "Host: %s:%d\r\n"
                         "User-Agent: JHP/1.0\r\n"
                         "Accept: */*\r\n"
                         "Connection: close\r\n",
                         method, path, host, port);
        if (body)
            n += snprintf(req + n, cap - (size_t)n, "Content-Length: %zu\r\n", strlen(body));
        if (extra_headers)
            n += snprintf(req + n, cap - (size_t)n, "%s", extra_headers);
        n += snprintf(req + n, cap - (size_t)n, "\r\n");
        if (body)
            n += snprintf(req + n, cap - (size_t)n, "%s", body);
        reqlen = (size_t)n;
    }
    fwrite(req, 1, reqlen, f);
    fflush(f);
    free(req);
    {
        char buf[8192];
        size_t got;
        long long limit = jhp_ini_get_size("jhp.http.max_response_size",
                                           32LL * 1024 * 1024);
        size_t maxresp = limit > 0 ? (size_t)limit : 0;
        while ((got = fread(buf, 1, sizeof(buf), f)) > 0) {
            /* a response has no size on the wire we can trust: stop instead of
               growing the buffer until malloc fails */
            if (maxresp && resp.len + got > maxresp) {
                jhp_log(JHP_LOG_WARN,
                        "http: response from %s exceeds jhp.http.max_response_size (%lu bytes)",
                        host ? host : "?", (unsigned long)maxresp);
                fclose(f);
                free(resp.p);
                return -1;
            }
            if (sb_put(&resp, buf, got) != 0) {
                fclose(f);
                free(resp.p);
                return -1;
            }
        }
    }
    fclose(f);
    if (!resp.p)
        return -1;

    /* status line */
    line_end = strstr(resp.p, "\r\n");
    if (!line_end)
        line_end = strchr(resp.p, '\n');
    if (!line_end) {
        free(resp.p);
        return -1;
    }
    {
        char *sp = strchr(resp.p, ' ');
        out->status = sp ? atoi(sp + 1) : 0;
        out->status_text = strdup(sp ? (strchr(sp + 1, ' ') ? strchr(sp + 1, ' ') + 1 : sp + 1) : "");
        if (out->status_text) {
            size_t l = strlen(out->status_text);
            while (l && (out->status_text[l - 1] == '\r' || out->status_text[l - 1] == '\n'))
                out->status_text[--l] = '\0';
        }
    }
    hdr_end = strstr(resp.p, "\r\n\r\n");
    hdr_len = hdr_end ? (size_t)(hdr_end - resp.p) + 2 : (size_t)(line_end - resp.p) + 1;
    {
        char *copy = (char *)malloc(hdr_len + 1);
        if (!copy) {
            free(resp.p);
            return -1;
        }
        memcpy(copy, line_end + (line_end[0] == '\r' ? 2 : 1),
               hdr_len - (size_t)(line_end - resp.p) - (line_end[0] == '\r' ? 2 : 1));
        copy[hdr_len - (size_t)(line_end - resp.p) - (line_end[0] == '\r' ? 2 : 1)] = '\0';
        out->headers = copy;
    }
    body_start = hdr_end ? hdr_end + 4 : line_end + 1;
    out->body_len = resp.len - (size_t)(body_start - resp.p);
    out->body = (char *)malloc(out->body_len + 1);
    if (!out->body) {
        free(resp.p);
        return -1;
    }
    memcpy(out->body, body_start, out->body_len);
    out->body[out->body_len] = '\0';
    {
        const char *te = strcasestr_local(out->headers, "transfer-encoding:");
        if (te && strcasestr_local(te, "chunked"))
            dechunk(out->body, out->body_len, &out->body_len);
    }
    free(resp.p);
    return 0;
}

static const char *strcasestr_local(const char *hay, const char *needle)
{
    size_t nl = strlen(needle);
    const char *p;
    for (p = hay; *p; p++) {
        size_t i;
        for (i = 0; i < nl; i++) {
            char a = p[i], b = needle[i];
            if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
            if (a != b)
                break;
        }
        if (i == nl)
            return p;
    }
    return NULL;
}

/* split "http://host[:port]/path" */
static int parse_http_url(const char *url, char **host, int *port, char **path)
{
    const char *p, *slash;
    size_t hlen;

    if (strncasecmp_local(url, "http://", 7) != 0)
        return -1;
    p = url + 7;
    slash = strchr(p, '/');
    hlen = slash ? (size_t)(slash - p) : strlen(p);
    *path = strdup(slash ? slash : "/");
    *port = 80;
    {
        const char *colon = memchr(p, ':', hlen);
        if (colon) {
            *port = atoi(colon + 1);
            hlen = (size_t)(colon - p);
        }
    }
    *host = (char *)malloc(hlen + 1);
    if (!*host || !*path)
        return -1;
    memcpy(*host, p, hlen);
    (*host)[hlen] = '\0';
    return 0;
}

/* the current url is either a JS string (released with JS_FreeCString) or one
   of our own malloc'd redirect targets (released with free); a JS_FreeCString
   on a malloc'd buffer only works while QuickJS uses the libc allocator, so the
   two must never be mixed */
static void http_url_release(JSContext *ctx, const char **url, char **owned)
{
    if (*owned) {
        free(*owned);
        *owned = NULL;
    } else if (*url) {
        JS_FreeCString(ctx, *url);
    }
    *url = NULL;
}

static JSValue js_http_fetch(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    const char *url, *method = "GET", *extra = NULL, *body = NULL;
    char *url_owned = NULL;
    char *host = NULL, *path = NULL;
    int port = 80, timeout = 10000, hop;
    /* method is either the literal "GET" or a JS-owned cstring; comparing a
       pointer against a string literal picks up -Waddress and relies on
       unspecified behaviour, so track ownership explicitly */
    int method_owned = 0;
    char *extra_owned = NULL;
    http_response resp;
    JSValue obj, arr, val;

    (void)this_val;
    memset(&resp, 0, sizeof(resp));
    if (argc < 1)
        return JS_FALSE;
    url = arg_str(ctx, argv[0], NULL);
    if (!url)
        return JS_EXCEPTION;
    if (argc >= 2 && JS_IsString(argv[1])) {
        method = JS_ToCString(ctx, argv[1]);
        method_owned = method != NULL;
    }
    if (argc >= 3 && JS_IsString(argv[2])) {
        extra = JS_ToCString(ctx, argv[2]);
    } else if (argc >= 3 && JS_IsObject(argv[2]) && !JS_IsNull(argv[2])) {
        /* {"Accept-Language": "zh-CN"} - values are checked here, so user data
           cannot introduce a second header line */
        char *built = build_headers_from_js(ctx, argv[2]);
        if (!built) {
            http_url_release(ctx, &url, &url_owned);
            if (method_owned) JS_FreeCString(ctx, method);
            JS_ThrowTypeError(ctx, "http: header names must be tokens and values "
                                   "must not contain CR/LF");
            return JS_EXCEPTION;
        }
        /* the block is ours: keep it in extra_owned, not a JS cstring */
        extra_owned = built;
        extra = extra_owned;
    }
    if (argc >= 4 && JS_IsString(argv[3]))
        body = JS_ToCString(ctx, argv[3]);
    if ((method_owned && !method) || (argc >= 3 && JS_IsString(argv[2]) && !extra) ||
        (argc >= 4 && JS_IsString(argv[3]) && !body)) {
        if (method_owned) JS_FreeCString(ctx, method);
        if (extra) JS_FreeCString(ctx, extra);
        if (body) JS_FreeCString(ctx, body);
        http_url_release(ctx, &url, &url_owned);
        return JS_EXCEPTION;
    }
    if (argc >= 5 && JS_IsNumber(argv[4]))
        JS_ToInt32(ctx, &timeout, argv[4]);

    for (hop = 0; hop < 5; hop++) {
        if (parse_http_url(url, &host, &port, &path) != 0) {
            http_url_release(ctx, &url, &url_owned);
            if (method_owned) JS_FreeCString(ctx, method);
            if (extra && !extra_owned) JS_FreeCString(ctx, extra);
            free(extra_owned);
            if (body) JS_FreeCString(ctx, body);
            return JS_FALSE;        /* https or unsupported scheme */
        }
        if (http_once(host, port, path, method, extra, body, timeout, &resp) != 0) {
            free(host); free(path);
            http_url_release(ctx, &url, &url_owned);
            if (method_owned) JS_FreeCString(ctx, method);
            if (extra && !extra_owned) JS_FreeCString(ctx, extra);
            free(extra_owned);
            if (body) JS_FreeCString(ctx, body);
            return JS_FALSE;
        }
        free(host); free(path); host = path = NULL;
        if ((resp.status == 301 || resp.status == 302 || resp.status == 303 ||
             resp.status == 307 || resp.status == 308) && resp.headers) {
            const char *loc = strcasestr_local(resp.headers, "\nlocation:");
            if (loc) {
                const char *v = loc + 10, *e;
                char *next;
                while (*v == ' ')
                    v++;
                e = strpbrk(v, "\r\n");
                if (!e)
                    e = v + strlen(v);
                next = (char *)malloc((size_t)(e - v) + 1);
                if (!next)
                    break;
                memcpy(next, v, (size_t)(e - v));
                next[e - v] = '\0';
                http_response_free(&resp);
                if (strncasecmp_local(next, "http://", 7) != 0) {
                    /* relative redirect: keep scheme+host of the original */
                    char *abs = NULL;
                    const char *base_end = strstr(url, "//");
                    size_t prefix = 0;
                    if (base_end) {
                        const char *slash = strchr(base_end + 2, '/');
                        prefix = slash ? (size_t)(slash - url) : strlen(url);
                    }
                    abs = (char *)malloc(prefix + strlen(next) + 2);
                    if (!abs) {
                        free(next);
                        break;
                    }
                    memcpy(abs, url, prefix);
                    abs[prefix] = '\0';
                    if (next[0] != '/')
                        strcat(abs, "/");
                    strcat(abs, next);
                    free(next);
                    next = abs;
                }
                if (method_owned) {
                    JS_FreeCString(ctx, method);
                    method_owned = 0;
                }
                /* release whatever we were holding (rewritten above into the
                   matching release call), then take ownership of the target */
                http_url_release(ctx, &url, &url_owned);
                url_owned = next;
                url = next;
                method = "GET";
                method_owned = 0;
                continue;
            }
        }
        break;
    }
    if (!resp.status && !resp.body) {
        http_url_release(ctx, &url, &url_owned);
        if (method_owned) JS_FreeCString(ctx, method);
        if (extra && !extra_owned) JS_FreeCString(ctx, extra);
        free(extra_owned);
        if (body) JS_FreeCString(ctx, body);
        return JS_FALSE;
    }

    obj = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, obj, "status", JS_NewInt32(ctx, resp.status));
    JS_SetPropertyStr(ctx, obj, "statusText", JS_NewString(ctx, resp.status_text ? resp.status_text : ""));
    arr = JS_NewArray(ctx);
    if (resp.headers && resp.headers[0]) {
        char *save = NULL, *line = strtok_r_local(resp.headers, "\r\n", &save);
        int idx = 0;
        while (line) {
            JS_SetPropertyUint32(ctx, arr, (uint32_t)idx++, JS_NewString(ctx, line));
            line = strtok_r_local(NULL, "\r\n", &save);
        }
    }
    JS_SetPropertyStr(ctx, obj, "headers", arr);
    val = JS_NewStringLen(ctx, resp.body ? resp.body : "", resp.body_len);
    JS_SetPropertyStr(ctx, obj, "body", val);
    http_response_free(&resp);
    http_url_release(ctx, &url, &url_owned);
    if (method_owned) JS_FreeCString(ctx, method);
    if (extra && !extra_owned) JS_FreeCString(ctx, extra);
    free(extra_owned);
    if (body) JS_FreeCString(ctx, body);
    return obj;
}

/* ------------------------------------------------------------------ */
/* install                                                             */
/* ------------------------------------------------------------------ */
static int strncasecmp_local(const char *a, const char *b, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x = (char)(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z') y = (char)(y - 'A' + 'a');
        if (x != y)
            return (unsigned char)x - (unsigned char)y;
        if (!x)
            return 0;
    }
    return 0;
}

static char *strtok_r_local(char *s, const char *delim, char **save)
{
    char *start;
    if (!s)
        s = *save;
    if (!s)
        return NULL;
    while (*s && strchr(delim, *s))
        s++;
    if (!*s) {
        *save = NULL;
        return NULL;
    }
    start = s;
    while (*s && !strchr(delim, *s))
        s++;
    if (*s)
        *s++ = '\0';
    *save = s;
    return start;
}

int jhp_install_net(JSContext *ctx, jhp_request *r)
{
    JSValue global, o;

    (void)r;
    global = JS_GetGlobalObject(ctx);
    o = JS_GetPropertyStr(ctx, global, "__jhp");
#define NET_FN(name, fn, argc) JS_SetPropertyStr(ctx, o, name, JS_NewCFunction(ctx, fn, name, argc))
    NET_FN("gethostbyname", js_gethostbyname, 1);
    NET_FN("gethostbyaddr", js_gethostbyaddr, 1);
    NET_FN("checkdnsrr", js_checkdnsrr, 2);
    NET_FN("fsockopen", js_fsockopen, 3);
    NET_FN("pfsockopen", js_pfsockopen, 3);
    NET_FN("httpFetch", js_http_fetch, 5);
#undef NET_FN
    JS_FreeValue(ctx, o);
    JS_FreeValue(ctx, global);
    return 0;
}
