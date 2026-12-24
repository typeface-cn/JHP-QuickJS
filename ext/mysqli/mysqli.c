/*
 * ext/mysqli - MySQL / MariaDB client for JHP.
 *
 * The PHP counterpart of this module (ext/mysqli + mysqlnd) is a wrapper around
 * libmysqlclient's wire code.  JHP has no external C dependencies, so this file
 * speaks the MySQL client/server protocol itself:
 *
 *   handshake v10 -> auth (mysql_native_password, caching_sha2_password fast
 *   path) -> COM_QUERY -> text protocol result sets
 *
 * Consequences worth knowing:
 *   * result values arrive as strings, exactly like PHP's mysqli in
 *     MYSQLI_STORE_RESULT mode without native types;
 *   * prepared statements (the binary protocol) are not implemented yet, so
 *     there is no mysqli_stmt_*; use mysqli_query with mysqli_real_escape_string;
 *   * caching_sha2_password "full authentication" needs RSA or TLS, so a fresh
 *     MySQL 8 account has to be created with mysql_native_password (MariaDB and
 *     MySQL 5.7/8 with that plugin work out of the box).
 *
 * Handles are plain JS objects ({__type:'mysqli'|'mysqli_result', id:N}) and the
 * real state lives in the fixed tables below, the same shape a PHP resource has.
 */
#include "jhp_ext.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#ifdef _WIN32
#  include <winsock2.h>
#  include <ws2tcpip.h>
#  include <windows.h>
typedef SOCKET my_sock;
#  define MY_INVALID INVALID_SOCKET
#  define my_close closesocket
#else
#  include <sys/types.h>
#  include <sys/socket.h>
#  include <netinet/in.h>
#  include <netinet/tcp.h>
#  include <netdb.h>
#  include <unistd.h>
#  include <errno.h>
typedef int my_sock;
#  define MY_INVALID (-1)
#  define my_close close
#endif

#ifndef MSG_NOSIGNAL
#  define MSG_NOSIGNAL 0
#endif

#define MY_MAX_CONN     16
#define MY_MAX_RESULT   64
#define MY_PKT_MAX      0xffffffu
#define MY_ERRLEN       512

/* capability flags */
#define CAP_LONG_PASSWORD     0x00000001u
#define CAP_FOUND_ROWS        0x00000002u
#define CAP_LONG_FLAG         0x00000004u
#define CAP_CONNECT_WITH_DB   0x00000008u
#define CAP_PROTOCOL_41       0x00000200u
#define CAP_TRANSACTIONS      0x00002000u
#define CAP_SECURE_CONNECTION 0x00008000u
#define CAP_MULTI_RESULTS     0x00020000u
#define CAP_PLUGIN_AUTH       0x00080000u

#define SERVER_MORE_RESULTS   0x0008u

/* ------------------------------------------------------------------ */
/* tiny growable buffer                                               */
/* ------------------------------------------------------------------ */
typedef struct {
    unsigned char *p;
    size_t         len;
    size_t         cap;
} my_buf;

static int buf_reserve(my_buf *b, size_t extra)
{
    if (b->len + extra <= b->cap)
        return 1;
    size_t cap = b->cap ? b->cap : 256;
    while (cap < b->len + extra)
        cap *= 2;
    unsigned char *np = (unsigned char *)realloc(b->p, cap);
    if (!np)
        return 0;
    b->p = np;
    b->cap = cap;
    return 1;
}

static int buf_put(my_buf *b, const void *data, size_t len)
{
    if (!buf_reserve(b, len))
        return 0;
    if (len)
        memcpy(b->p + b->len, data, len);
    b->len += len;
    return 1;
}

static int buf_putc(my_buf *b, unsigned char c)
{
    return buf_put(b, &c, 1);
}

static void buf_free(my_buf *b)
{
    free(b->p);
    b->p = NULL;
    b->len = b->cap = 0;
}

/* ------------------------------------------------------------------ */
/* SHA-1 / SHA-256 (only what the two auth plugins need)              */
/* ------------------------------------------------------------------ */
typedef struct {
    uint32_t h[5];
    uint64_t bits;
    unsigned char blk[64];
    size_t used;
} sha1_ctx;

static uint32_t rol32(uint32_t v, int n) { return (v << n) | (v >> (32 - n)); }

static void sha1_block(sha1_ctx *c, const unsigned char *p)
{
    uint32_t w[80], a, b, d, e, f, k, t, cc;
    int i;
    for (i = 0; i < 16; i++)
        w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
               ((uint32_t)p[i * 4 + 2] << 8) | p[i * 4 + 3];
    for (i = 16; i < 80; i++)
        w[i] = rol32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    a = c->h[0]; b = c->h[1]; cc = c->h[2]; d = c->h[3]; e = c->h[4];
    for (i = 0; i < 80; i++) {
        if (i < 20) { f = (b & cc) | (~b & d); k = 0x5a827999u; }
        else if (i < 40) { f = b ^ cc ^ d; k = 0x6ed9eba1u; }
        else if (i < 60) { f = (b & cc) | (b & d) | (cc & d); k = 0x8f1bbcdcu; }
        else { f = b ^ cc ^ d; k = 0xca62c1d6u; }
        t = rol32(a, 5) + f + e + k + w[i];
        e = d; d = cc; cc = rol32(b, 30); b = a; a = t;
    }
    c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d; c->h[4] += e;
}

static void sha1_init(sha1_ctx *c)
{
    c->h[0] = 0x67452301u; c->h[1] = 0xefcdab89u; c->h[2] = 0x98badcfeu;
    c->h[3] = 0x10325476u; c->h[4] = 0xc3d2e1f0u;
    c->bits = 0;
    c->used = 0;
}

static void sha1_update(sha1_ctx *c, const void *data, size_t len)
{
    const unsigned char *p = (const unsigned char *)data;
    c->bits += (uint64_t)len * 8;
    while (len) {
        size_t n = 64 - c->used;
        if (n > len)
            n = len;
        memcpy(c->blk + c->used, p, n);
        c->used += n; p += n; len -= n;
        if (c->used == 64) {
            sha1_block(c, c->blk);
            c->used = 0;
        }
    }
}

static void sha1_final(sha1_ctx *c, unsigned char out[20])
{
    unsigned char pad[72];
    size_t padlen;
    uint64_t bits = c->bits;
    int i;
    pad[0] = 0x80;
    padlen = (c->used < 56) ? (56 - c->used) : (120 - c->used);
    memset(pad + 1, 0, padlen - 1);
    for (i = 0; i < 8; i++)
        pad[padlen + i] = (unsigned char)(bits >> (56 - i * 8));
    sha1_update(c, pad, padlen + 8);
    for (i = 0; i < 5; i++) {
        out[i * 4] = (unsigned char)(c->h[i] >> 24);
        out[i * 4 + 1] = (unsigned char)(c->h[i] >> 16);
        out[i * 4 + 2] = (unsigned char)(c->h[i] >> 8);
        out[i * 4 + 3] = (unsigned char)c->h[i];
    }
}

static void sha1(const void *data, size_t len, unsigned char out[20])
{
    sha1_ctx c;
    sha1_init(&c);
    sha1_update(&c, data, len);
    sha1_final(&c, out);
}

typedef struct {
    uint32_t h[8];
    uint64_t bits;
    unsigned char blk[64];
    size_t used;
} sha256_ctx;

static const uint32_t sha256_k[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u,
    0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u,
    0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
    0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
    0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au,
    0x5b9cca4fu, 0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

static uint32_t ror32(uint32_t v, int n) { return (v >> n) | (v << (32 - n)); }

static void sha256_block(sha256_ctx *c, const unsigned char *p)
{
    uint32_t w[64], t1, t2;
    int i;
    for (i = 0; i < 16; i++)
        w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
               ((uint32_t)p[i * 4 + 2] << 8) | p[i * 4 + 3];
    for (i = 16; i < 64; i++) {
        uint32_t s0 = ror32(w[i - 15], 7) ^ ror32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ror32(w[i - 2], 17) ^ ror32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    {
        uint32_t h0 = c->h[0], h1 = c->h[1], h2 = c->h[2], h3 = c->h[3];
        uint32_t h4 = c->h[4], h5 = c->h[5], h6 = c->h[6], h7 = c->h[7];
        for (i = 0; i < 64; i++) {
            uint32_t S1 = ror32(h4, 6) ^ ror32(h4, 11) ^ ror32(h4, 25);
            uint32_t ch = (h4 & h5) ^ (~h4 & h6);
            t1 = h7 + S1 + ch + sha256_k[i] + w[i];
            uint32_t S0 = ror32(h0, 2) ^ ror32(h0, 13) ^ ror32(h0, 22);
            uint32_t mj = (h0 & h1) ^ (h0 & h2) ^ (h1 & h2);
            t2 = S0 + mj;
            h7 = h6; h6 = h5; h5 = h4; h4 = h3 + t1;
            h3 = h2; h2 = h1; h1 = h0; h0 = t1 + t2;
        }
        c->h[0] += h0; c->h[1] += h1; c->h[2] += h2; c->h[3] += h3;
        c->h[4] += h4; c->h[5] += h5; c->h[6] += h6; c->h[7] += h7;
    }
}

static void sha256_init(sha256_ctx *c)
{
    c->h[0] = 0x6a09e667u; c->h[1] = 0xbb67ae85u; c->h[2] = 0x3c6ef372u;
    c->h[3] = 0xa54ff53au; c->h[4] = 0x510e527fu; c->h[5] = 0x9b05688cu;
    c->h[6] = 0x1f83d9abu; c->h[7] = 0x5be0cd19u;
    c->bits = 0;
    c->used = 0;
}

static void sha256_update(sha256_ctx *c, const void *data, size_t len)
{
    const unsigned char *p = (const unsigned char *)data;
    c->bits += (uint64_t)len * 8;
    while (len) {
        size_t n = 64 - c->used;
        if (n > len)
            n = len;
        memcpy(c->blk + c->used, p, n);
        c->used += n; p += n; len -= n;
        if (c->used == 64) {
            sha256_block(c, c->blk);
            c->used = 0;
        }
    }
}

static void sha256_final(sha256_ctx *c, unsigned char out[32])
{
    unsigned char pad[72];
    size_t padlen;
    uint64_t bits = c->bits;
    int i;
    pad[0] = 0x80;
    padlen = (c->used < 56) ? (56 - c->used) : (120 - c->used);
    memset(pad + 1, 0, padlen - 1);
    for (i = 0; i < 8; i++)
        pad[padlen + i] = (unsigned char)(bits >> (56 - i * 8));
    sha256_update(c, pad, padlen + 8);
    for (i = 0; i < 8; i++) {
        out[i * 4] = (unsigned char)(c->h[i] >> 24);
        out[i * 4 + 1] = (unsigned char)(c->h[i] >> 16);
        out[i * 4 + 2] = (unsigned char)(c->h[i] >> 8);
        out[i * 4 + 3] = (unsigned char)c->h[i];
    }
}

static void sha256(const void *data, size_t len, unsigned char out[32])
{
    sha256_ctx c;
    sha256_init(&c);
    sha256_update(&c, data, len);
    sha256_final(&c, out);
}

/* ------------------------------------------------------------------ */
/* connection and result tables                                       */
/* ------------------------------------------------------------------ */
typedef struct {
    int                 used;
    my_sock             fd;
    unsigned char       seq;
    unsigned int        errcode;
    char                err[MY_ERRLEN];
    char                server_info[64];
    char                host_info[192];
    uint64_t            insert_id;
    uint64_t            affected;
    int                 autocommit;
} my_conn;

typedef struct {
    int        used;
    int        conn;
    unsigned   ncols;
    unsigned   nrows;
    unsigned   cursor;
    char     **names;
    size_t    *name_lens;
    char    ***cells;         /* [row][col], NULL cell = SQL NULL */
    size_t  **cell_lens;
} my_result;

static my_conn   g_conns[MY_MAX_CONN];
static my_result g_results[MY_MAX_RESULT];
static char      g_last_error[MY_ERRLEN];
static int       g_last_errno;

#ifdef _WIN32
static volatile LONG g_lock;
static void my_lock(void)
{
    while (InterlockedCompareExchange(&g_lock, 1, 0) != 0)
        Sleep(0);
}
static void my_unlock(void) { InterlockedExchange(&g_lock, 0); }
#else
static volatile int g_lock;
static void my_lock(void)
{
    while (__atomic_exchange_n(&g_lock, 1, __ATOMIC_ACQUIRE) != 0) {
        /* spin: the critical sections only cover slot bookkeeping */
    }
}
static void my_unlock(void) { __atomic_store_n(&g_lock, 0, __ATOMIC_RELEASE); }
#endif

static void set_error(my_conn *c, unsigned int code, const char *msg)
{
    if (c) {
        c->errcode = code;
        snprintf(c->err, sizeof c->err, "%s", msg ? msg : "");
    }
    g_last_errno = (int)code;
    snprintf(g_last_error, sizeof g_last_error, "%s", msg ? msg : "");
}

static int alloc_conn(void)
{
    int i, slot = -1;
    my_lock();
    for (i = 0; i < MY_MAX_CONN; i++) {
        if (!g_conns[i].used) {
            slot = i;
            memset(&g_conns[i], 0, sizeof g_conns[i]);
            g_conns[i].used = 1;
            g_conns[i].fd = MY_INVALID;
            break;
        }
    }
    my_unlock();
    if (slot < 0)
        snprintf(g_last_error, sizeof g_last_error,
                 "too many open mysqli connections (limit %d)", MY_MAX_CONN);
    return slot;
}

static my_conn *get_conn(int id)
{
    if (id < 0 || id >= MY_MAX_CONN || !g_conns[id].used)
        return NULL;
    return &g_conns[id];
}

static void free_result_slot(my_result *r)
{
    unsigned i, j;
    for (i = 0; i < r->ncols; i++) {
        free(r->names ? r->names[i] : NULL);
    }
    free(r->names);
    free(r->name_lens);
    for (i = 0; i < r->nrows; i++) {
        if (r->cells && r->cells[i]) {
            for (j = 0; j < r->ncols; j++) {
                free(r->cells[i][j]);
            }
            free(r->cells[i]);
            free(r->cell_lens ? r->cell_lens[i] : NULL);
        }
    }
    free(r->cells);
    free(r->cell_lens);
    memset(r, 0, sizeof *r);
}

static void drop_result(int id)
{
    if (id >= 0 && id < MY_MAX_RESULT && g_results[id].used) {
        my_lock();
        free_result_slot(&g_results[id]);
        my_unlock();
    }
}

static void close_conn(int id)
{
    my_conn *c;
    int i;
    c = get_conn(id);
    if (!c)
        return;
    if (c->fd != MY_INVALID) {
        my_close(c->fd);
        c->fd = MY_INVALID;
    }
    my_lock();
    for (i = 0; i < MY_MAX_RESULT; i++) {
        if (g_results[i].used && g_results[i].conn == id) {
            free_result_slot(&g_results[i]);
        }
    }
    c->used = 0;
    my_unlock();
}

/* ------------------------------------------------------------------ */
/* socket + packet layer                                              */
/* ------------------------------------------------------------------ */
static int sock_write_all(my_sock fd, const void *data, size_t len)
{
    const char *p = (const char *)data;
    while (len) {
        int n = (int)send(fd, p, (int)(len > 1u << 20 ? 1u << 20 : len), MSG_NOSIGNAL);
        if (n <= 0)
            return 0;
        p += n;
        len -= (size_t)n;
    }
    return 1;
}

static int sock_read_all(my_sock fd, void *data, size_t len)
{
    char *p = (char *)data;
    while (len) {
        int n = (int)recv(fd, p, (int)len, 0);
        if (n <= 0)
            return 0;
        p += n;
        len -= (size_t)n;
    }
    return 1;
}

static int pkt_write(my_conn *c, const void *payload, size_t len)
{
    const unsigned char *p = (const unsigned char *)payload;
    for (;;) {
        size_t chunk = len > MY_PKT_MAX ? MY_PKT_MAX : len;
        unsigned char hdr[4];
        hdr[0] = (unsigned char)(chunk & 0xff);
        hdr[1] = (unsigned char)((chunk >> 8) & 0xff);
        hdr[2] = (unsigned char)((chunk >> 16) & 0xff);
        hdr[3] = c->seq++;
        if (!sock_write_all(c->fd, hdr, 4) || !sock_write_all(c->fd, p, chunk)) {
            set_error(c, 2013, "Lost connection to MySQL server during query");
            return 0;
        }
        p += chunk;
        len -= chunk;
        if (chunk < MY_PKT_MAX)
            break;
    }
    return 1;
}

/* reads one logical packet (joining 16 MiB fragments) into *out */
static int pkt_read(my_conn *c, my_buf *out)
{
    out->len = 0;
    for (;;) {
        unsigned char hdr[4];
        size_t len;
        if (!sock_read_all(c->fd, hdr, 4)) {
            set_error(c, 2013, "Lost connection to MySQL server during query");
            return 0;
        }
        len = (size_t)hdr[0] | ((size_t)hdr[1] << 8) | ((size_t)hdr[2] << 16);
        c->seq = (unsigned char)(hdr[3] + 1);
        if (!buf_reserve(out, len + 1)) {
            set_error(c, 2008, "Out of memory while reading a MySQL packet");
            return 0;
        }
        if (len && !sock_read_all(c->fd, out->p + out->len, len)) {
            set_error(c, 2013, "Lost connection to MySQL server during query");
            return 0;
        }
        out->len += len;
        if (len < MY_PKT_MAX)
            break;
    }
    if (out->p)
        out->p[out->len] = 0;
    return 1;
}

/* length encoded integer; returns 0 on malformed input */
static int rd_lenenc(const unsigned char **p, const unsigned char *end, uint64_t *out)
{
    unsigned char c;
    if (*p >= end)
        return 0;
    c = *(*p)++;
    if (c < 0xfb) {
        *out = c;
        return 1;
    }
    if (c == 0xfb) {          /* NULL marker, only legal inside a row */
        *out = 0;
        return 2;
    }
    if (c == 0xfc) {
        if (end - *p < 2)
            return 0;
        *out = (uint64_t)(*p)[0] | ((uint64_t)(*p)[1] << 8);
        *p += 2;
        return 1;
    }
    if (c == 0xfd) {
        if (end - *p < 3)
            return 0;
        *out = (uint64_t)(*p)[0] | ((uint64_t)(*p)[1] << 8) | ((uint64_t)(*p)[2] << 16);
        *p += 3;
        return 1;
    }
    if (c == 0xfe) {
        int i;
        uint64_t v = 0;
        if (end - *p < 8)
            return 0;
        for (i = 0; i < 8; i++)
            v |= (uint64_t)(*p)[i] << (i * 8);
        *p += 8;
        *out = v;
        return 1;
    }
    return 0;
}

static int rd_str(const unsigned char **p, const unsigned char *end,
                  const char **s, size_t *len)
{
    uint64_t n;
    if (!rd_lenenc(p, end, &n))
        return 0;
    if (n > (uint64_t)(end - *p))
        return 0;
    *s = (const char *)*p;
    *len = (size_t)n;
    *p += n;
    return 1;
}

static void wr_lenenc(my_buf *b, uint64_t v)
{
    unsigned char tmp[9];
    if (v < 251) {
        tmp[0] = (unsigned char)v;
        buf_put(b, tmp, 1);
    } else if (v < 65536) {
        tmp[0] = 0xfc; tmp[1] = (unsigned char)v; tmp[2] = (unsigned char)(v >> 8);
        buf_put(b, tmp, 3);
    } else if (v < 16777216) {
        tmp[0] = 0xfd; tmp[1] = (unsigned char)v; tmp[2] = (unsigned char)(v >> 8);
        tmp[3] = (unsigned char)(v >> 16);
        buf_put(b, tmp, 4);
    } else {
        int i;
        tmp[0] = 0xfe;
        for (i = 0; i < 8; i++)
            tmp[1 + i] = (unsigned char)(v >> (i * 8));
        buf_put(b, tmp, 9);
    }
}

static void wr_str(my_buf *b, const char *s, size_t len)
{
    wr_lenenc(b, len);
    buf_put(b, s, len);
}

/* --------------------------------------------------------------- */
/* OK / ERR packet parsing                                          */
/* --------------------------------------------------------------- */
static void parse_ok(my_conn *c, const unsigned char *p, const unsigned char *end)
{
    uint64_t v;
    c->affected = 0;
    c->insert_id = 0;
    if (p < end && rd_lenenc(&p, end, &v) == 1)
        c->affected = v;
    if (p < end && rd_lenenc(&p, end, &v) == 1)
        c->insert_id = v;
}

static void parse_err(my_conn *c, const unsigned char *p, const unsigned char *end)
{
    unsigned int code = 0;
    char msg[MY_ERRLEN];
    size_t n = 0;
    if (end - p >= 3) {
        code = (unsigned int)p[1] | ((unsigned int)p[2] << 8);
        p += 3;
        if (p < end && *p == '#')
            p += 6;                 /* '#' + 5 byte SQLSTATE */
    } else {
        p = end;
    }
    if ((size_t)(end - p) < sizeof msg) {
        memcpy(msg, p, (size_t)(end - p));
        n = (size_t)(end - p);
    } else {
        memcpy(msg, p, sizeof msg - 1);
        n = sizeof msg - 1;
    }
    msg[n] = 0;
    set_error(c, code, msg);
}

/* ------------------------------------------------------------------ */
/* handshake + authentication                                         */
/* ------------------------------------------------------------------ */
static void auth_native(const char *pass, size_t passlen,
                       const unsigned char *scramble, size_t slen,
                       unsigned char out[20])
{
    unsigned char h1[20], h2[20];
    sha1_ctx c;
    size_t i;
    sha1(pass, passlen, h1);
    sha1(h1, 20, h2);
    sha1_init(&c);
    sha1_update(&c, scramble, slen);
    sha1_update(&c, h2, 20);
    sha1_final(&c, h2);
    for (i = 0; i < 20; i++)
        out[i] = (unsigned char)(h1[i] ^ h2[i]);
}

static void auth_sha2(const char *pass, size_t passlen,
                      const unsigned char *scramble, size_t slen,
                      unsigned char out[32])
{
    unsigned char h1[32], h2[32], h3[32];
    sha256_ctx c;
    size_t i;
    sha256(pass, passlen, h1);
    sha256(h1, 32, h2);
    sha256_init(&c);
    sha256_update(&c, h2, 32);
    sha256_update(&c, scramble, slen);
    sha256_final(&c, h3);
    for (i = 0; i < 32; i++)
        out[i] = (unsigned char)(h1[i] ^ h3[i]);
}

/* returns 1 auth-data, 0 unknown plugin */
static int plugin_auth(const char *plugin, const char *pass, size_t passlen,
                       const unsigned char *scramble, size_t slen,
                       unsigned char *out, size_t *outlen)
{
    if (!strcmp(plugin, "mysql_native_password") || !strcmp(plugin, "mysql_old_password")) {
        auth_native(pass, passlen, scramble, slen, out);
        *outlen = 20;
        return 1;
    }
    if (!strcmp(plugin, "caching_sha2_password")) {
        auth_sha2(pass, passlen, scramble, slen, out);
        *outlen = 32;
        return 1;
    }
    return 0;
}

static int send_handshake_response(my_conn *c, const char *user, const char *pass,
                                   const char *db, const char *plugin,
                                   const unsigned char *scramble, size_t slen,
                                   unsigned int caps)
{
    my_buf b = {0};
    unsigned char auth[32];
    size_t authlen = 0;
    static const unsigned char zero23[23] = {0};
    unsigned char tmp[4];
    int ok = 0;

    if (!plugin_auth(plugin, pass, strlen(pass), scramble, slen, auth, &authlen)) {
        set_error(c, 2059, "Authentication plugin not supported by jhp_mysqli");
        return 0;
    }
    tmp[0] = (unsigned char)(caps & 0xff);
    tmp[1] = (unsigned char)((caps >> 8) & 0xff);
    tmp[2] = (unsigned char)((caps >> 16) & 0xff);
    tmp[3] = (unsigned char)((caps >> 24) & 0xff);
    buf_put(&b, tmp, 4);
    buf_put(&b, "\0\0\0\0", 4);           /* max packet size */
    buf_putc(&b, 45);                     /* utf8mb4_general_ci */
    buf_put(&b, zero23, 23);              /* 23 byte filler */
    buf_put(&b, user, strlen(user) + 1);
    buf_putc(&b, (unsigned char)authlen);
    buf_put(&b, auth, authlen);
    if (caps & CAP_CONNECT_WITH_DB)
        buf_put(&b, db, strlen(db) + 1);
    buf_put(&b, plugin, strlen(plugin) + 1);
    ok = pkt_write(c, b.p, b.len);
    buf_free(&b);
    return ok;
}

static void parse_handshake(my_conn *c, const unsigned char *p, const unsigned char *end,
                            unsigned int *caps_out, unsigned char *scramble,
                            size_t *slen_out, char *plugin, size_t pluginlen)
{
    const unsigned char *q = p;
    unsigned int caps = 0;
    size_t slen;
    const unsigned char *part2;
    size_t part2len;

    *caps_out = 0;
    *slen_out = 0;
    plugin[0] = 0;
    if (end - q < 1)
        return;
    q++;                                   /* protocol version */
    while (q < end && *q) q++;             /* server version */
    if (q < end) q++;
    q += 4;                                /* thread id */
    if (end - q < 8 + 1) return;
    memcpy(scramble, q, 8);
    slen = 8;
    q += 8;
    q++;                                   /* filler */
    if (end - q < 2) return;
    caps = (unsigned int)q[0] | ((unsigned int)q[1] << 8);
    q += 2;
    if (q >= end) { *caps_out = caps; return; }
    q++;                                   /* charset */
    q += 2;                                /* status */
    if (end - q < 2) { *caps_out = caps; return; }
    caps |= ((unsigned int)q[0] | ((unsigned int)q[1] << 8)) << 16;
    q += 2;
    q++;                                   /* auth data len */
    q += 10;                               /* reserved */
    part2 = q;
    part2len = (size_t)(end - q);
    if (caps & CAP_SECURE_CONNECTION) {
        size_t n = part2len;
        if (n > 13)
            n = 13;
        if (n && part2[n - 1] == 0)
            n--;
        if (n) {
            memcpy(scramble + slen, part2, n);
            slen += n;
        }
        q += (part2len > 13 ? 13 : part2len);
    }
    if ((caps & CAP_PLUGIN_AUTH) && q < end) {
        size_t n = 0;
        while (q + n < end && q[n])
            n++;
        if (n >= pluginlen)
            n = pluginlen - 1;
        memcpy(plugin, q, n);
        plugin[n] = 0;
    }
    if (!plugin[0])
        snprintf(plugin, pluginlen, "mysql_native_password");
    *caps_out = caps;
    *slen_out = slen;
}

static int my_connect(my_conn *c, const char *host, int port, const char *user,
                      const char *pass, const char *db)
{
    struct addrinfo hints, *res = NULL, *ai;
    char portstr[16];
    my_sock fd = MY_INVALID;
    my_buf pkt = {0};
    unsigned int caps = 0;
    unsigned char scramble[64];
    size_t slen = 0;
    char plugin[64];
    unsigned int client_caps;
    int rc;

    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    snprintf(portstr, sizeof portstr, "%d", port);
    rc = getaddrinfo(host, portstr, &hints, &res);
    if (rc != 0) {
        char msg[MY_ERRLEN];
        snprintf(msg, sizeof msg, "Unknown MySQL server host '%s' (%d)", host, rc);
        set_error(c, 2005, msg);
        return 0;
    }
    for (ai = res; ai; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd == MY_INVALID)
            continue;
        if (connect(fd, ai->ai_addr, (int)ai->ai_addrlen) == 0)
            break;
        my_close(fd);
        fd = MY_INVALID;
    }
    freeaddrinfo(res);
    if (fd == MY_INVALID) {
        char msg[MY_ERRLEN];
        snprintf(msg, sizeof msg, "Can't connect to MySQL server on '%s:%d'", host, port);
        set_error(c, 2002, msg);
        return 0;
    }
    {
        int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
#ifdef _WIN32
        {
            DWORD tv = 10000;
            setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof tv);
            setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, sizeof tv);
        }
#else
        {
            struct timeval tv;
            tv.tv_sec = 10;
            tv.tv_usec = 0;
            setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
            setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
        }
#endif
    }
    c->fd = fd;
    c->seq = 0;

    if (!pkt_read(c, &pkt) || pkt.len < 1) {
        buf_free(&pkt);
        set_error(c, 2013, "Lost connection to MySQL server at 'reading initial communication packet'");
        return 0;
    }
    if (pkt.p[0] == 0xff) {
        parse_err(c, pkt.p, pkt.p + pkt.len);
        buf_free(&pkt);
        return 0;
    }
    parse_handshake(c, pkt.p, pkt.p + pkt.len, &caps, scramble, &slen, plugin, sizeof plugin);
    buf_free(&pkt);
    if (slen < 8) {
        set_error(c, 2013, "Malformed handshake packet from MySQL server");
        return 0;
    }
    snprintf(c->server_info, sizeof c->server_info, "%s", "");

    client_caps = CAP_LONG_PASSWORD | CAP_LONG_FLAG | CAP_PROTOCOL_41 |
                  CAP_TRANSACTIONS | CAP_SECURE_CONNECTION | CAP_MULTI_RESULTS |
                  CAP_PLUGIN_AUTH;
    if (db && *db)
        client_caps |= CAP_CONNECT_WITH_DB;
    client_caps &= (caps | CAP_LONG_PASSWORD | CAP_PROTOCOL_41 | CAP_SECURE_CONNECTION |
                    CAP_TRANSACTIONS | CAP_MULTI_RESULTS);
    client_caps |= CAP_PROTOCOL_41 | CAP_SECURE_CONNECTION;

    if (!send_handshake_response(c, user, pass, db, plugin, scramble, slen, client_caps))
        return 0;

    for (;;) {
        if (!pkt_read(c, &pkt)) {
            buf_free(&pkt);
            return 0;
        }
        if (pkt.len == 0) {
            buf_free(&pkt);
            set_error(c, 2013, "Empty packet during MySQL authentication");
            return 0;
        }
        if (pkt.p[0] == 0x00) {                 /* OK */
            parse_ok(c, pkt.p + 1, pkt.p + pkt.len);
            buf_free(&pkt);
            return 1;
        }
        if (pkt.p[0] == 0xff) {                 /* ERR */
            parse_err(c, pkt.p, pkt.p + pkt.len);
            buf_free(&pkt);
            return 0;
        }
        if (pkt.p[0] == 0xfe) {                 /* auth switch request */
            const unsigned char *q = pkt.p + 1, *end = pkt.p + pkt.len;
            char newplugin[64];
            size_t n = 0, alen = 0;
            unsigned char auth[32];
            while (q + n < end && q[n]) n++;
            if (n >= sizeof newplugin) n = sizeof newplugin - 1;
            memcpy(newplugin, q, n);
            newplugin[n] = 0;
            q += n + 1;
            alen = (size_t)(end - q);
            if (alen && q[alen - 1] == 0)
                alen--;
            if (alen > sizeof scramble) alen = sizeof scramble;
            memcpy(scramble, q, alen);
            slen = alen;
            if (!plugin_auth(newplugin, pass, strlen(pass), scramble, slen, auth, &alen)) {
                buf_free(&pkt);
                set_error(c, 2059, "Authentication plugin not supported by jhp_mysqli");
                return 0;
            }
            if (!pkt_write(c, auth, alen)) {
                buf_free(&pkt);
                return 0;
            }
            buf_free(&pkt);
            pkt.p = NULL; pkt.cap = 0;
            continue;
        }
        if (pkt.p[0] == 0x01) {                 /* caching_sha2 extra data */
            if (pkt.len >= 2 && pkt.p[1] == 0x03) {     /* fast auth succeeded */
                buf_free(&pkt);
                continue;
            }
            if (pkt.len >= 2 && pkt.p[1] == 0x04) {
                buf_free(&pkt);
                set_error(c, 2061,
                          "caching_sha2_password full authentication needs TLS or RSA; "
                          "create the account with mysql_native_password "
                          "(CREATE USER ... IDENTIFIED WITH mysql_native_password BY '...')");
                return 0;
            }
            buf_free(&pkt);
            set_error(c, 2013, "Unexpected caching_sha2_password packet");
            return 0;
        }
        buf_free(&pkt);
        set_error(c, 2013, "Unexpected packet during MySQL authentication");
        return 0;
    }
}

/* ------------------------------------------------------------------ */
/* query execution                                                    */
/* ------------------------------------------------------------------ */
static void mem_error(my_conn *c, my_buf *pkt)
{
    set_error(c, 2008, "Out of memory while reading a MySQL result set");
    buf_free(pkt);
}

/* returns 0 on transport error, 1 on OK-style reply, 2 on result set */
static int my_query(my_conn *c, const char *sql, size_t sqllen, int *result_slot)
{
    my_buf pkt = {0};
    my_buf cmd = {0};
    uint64_t ncols = 0;
    const unsigned char *p, *end;
    unsigned i, row;
    my_result *r = NULL;
    int slot = -1;

    *result_slot = -1;
    c->affected = 0;
    c->insert_id = 0;
    c->err[0] = 0;
    c->errcode = 0;

    buf_putc(&cmd, 0x03);                        /* COM_QUERY */
    buf_put(&cmd, sql, sqllen);
    c->seq = 0;
    if (!pkt_write(c, cmd.p, cmd.len)) {
        buf_free(&cmd);
        return 0;
    }
    buf_free(&cmd);

    if (!pkt_read(c, &pkt)) {
        buf_free(&pkt);
        return 0;
    }
    if (pkt.len == 0) {
        buf_free(&pkt);
        set_error(c, 2013, "Empty reply from MySQL server");
        return 0;
    }
    if (pkt.p[0] == 0xff) {
        parse_err(c, pkt.p, pkt.p + pkt.len);
        buf_free(&pkt);
        return 0;
    }
    if (pkt.p[0] == 0x00) {
        parse_ok(c, pkt.p + 1, pkt.p + pkt.len);
        buf_free(&pkt);
        return 1;
    }
    if (pkt.p[0] == 0xfb) {                      /* LOCAL INFILE, refused */
        buf_free(&pkt);
        set_error(c, 2014, "LOAD DATA LOCAL INFILE is not supported by jhp_mysqli");
        return 0;
    }

    p = pkt.p;
    end = pkt.p + pkt.len;
    if (rd_lenenc(&p, end, &ncols) != 1 || ncols == 0 || ncols > 4096) {
        buf_free(&pkt);
        set_error(c, 2013, "Malformed result set header from MySQL server");
        return 0;
    }
    buf_free(&pkt);

    my_lock();
    for (i = 0; i < MY_MAX_RESULT; i++) {
        if (!g_results[i].used) {
            slot = (int)i;
            memset(&g_results[i], 0, sizeof g_results[i]);
            g_results[i].used = 1;
            g_results[i].conn = (int)(c - g_conns);
            break;
        }
    }
    my_unlock();
    if (slot < 0) {
        set_error(c, 2027, "too many open mysqli result sets");
        return 0;
    }
    r = &g_results[slot];
    r->ncols = (unsigned)ncols;
    r->names = (char **)calloc(r->ncols, sizeof(char *));
    r->name_lens = (size_t *)calloc(r->ncols, sizeof(size_t));
    if (!r->names || !r->name_lens) {
        mem_error(c, &pkt);
        drop_result(slot);
        return 0;
    }

    /* column definitions */
    for (i = 0; i < r->ncols; i++) {
        const char *s;
        size_t slen;
        if (!pkt_read(c, &pkt)) {
            buf_free(&pkt);
            drop_result(slot);
            return 0;
        }
        p = pkt.p;
        end = pkt.p + pkt.len;
        if (pkt.len == 0 || pkt.p[0] == 0xff) {
            if (pkt.len)
                parse_err(c, pkt.p, pkt.p + pkt.len);
            buf_free(&pkt);
            drop_result(slot);
            return 0;
        }
        /* catalog, schema, table, org_table, name */
        if (!rd_str(&p, end, &s, &slen) || !rd_str(&p, end, &s, &slen) ||
            !rd_str(&p, end, &s, &slen) || !rd_str(&p, end, &s, &slen) ||
            !rd_str(&p, end, &s, &slen)) {
            buf_free(&pkt);
            drop_result(slot);
            set_error(c, 2013, "Malformed column definition from MySQL server");
            return 0;
        }
        r->names[i] = (char *)malloc(slen + 1);
        if (!r->names[i]) {
            mem_error(c, &pkt);
            drop_result(slot);
            return 0;
        }
        memcpy(r->names[i], s, slen);
        r->names[i][slen] = 0;
        r->name_lens[i] = slen;
        buf_free(&pkt);
    }

    /* EOF after the column definitions (we never ask for DEPRECATE_EOF) */
    if (!pkt_read(c, &pkt)) {
        buf_free(&pkt);
        drop_result(slot);
        return 0;
    }
    if (pkt.len && pkt.p[0] == 0xff) {
        parse_err(c, pkt.p, pkt.p + pkt.len);
        buf_free(&pkt);
        drop_result(slot);
        return 0;
    }
    buf_free(&pkt);

    /* rows */
    for (row = 0;; row++) {
        if (!pkt_read(c, &pkt)) {
            buf_free(&pkt);
            drop_result(slot);
            return 0;
        }
        if (pkt.len == 0) {
            buf_free(&pkt);
            break;                                /* server closed the set */
        }
        if (pkt.p[0] == 0xfe && pkt.len < 9) {    /* EOF */
            parse_ok(c, pkt.p + 1, pkt.p + pkt.len);
            buf_free(&pkt);
            break;
        }
        if (pkt.p[0] == 0xff) {
            parse_err(c, pkt.p, pkt.p + pkt.len);
            buf_free(&pkt);
            drop_result(slot);
            return 0;
        }
        p = pkt.p;
        end = pkt.p + pkt.len;
        if (row >= 1000000u) {                    /* sanity stop */
            buf_free(&pkt);
            drop_result(slot);
            set_error(c, 2013, "Result set too large for jhp_mysqli (1M rows)");
            return 0;
        }
        {
            char **cells = (char **)calloc(r->ncols, sizeof(char *));
            size_t *lens = (size_t *)calloc(r->ncols, sizeof(size_t));
            char ***ncells = (char ***)realloc(r->cells, sizeof(char **) * (row + 1));
            size_t **nlens = (size_t **)realloc(r->cell_lens, sizeof(size_t *) * (row + 1));
            if (!cells || !lens || !ncells || !nlens) {
                free(cells); free(lens);
                mem_error(c, &pkt);
                drop_result(slot);
                return 0;
            }
            r->cells = ncells;
            r->cell_lens = nlens;
            r->cells[row] = cells;
            r->cell_lens[row] = lens;
            r->nrows = row + 1;
            for (i = 0; i < r->ncols; i++) {
                if (p >= end) {
                    buf_free(&pkt);
                    drop_result(slot);
                    set_error(c, 2013, "Truncated row from MySQL server");
                    return 0;
                }
                if (*p == 0xfb) {
                    p++;
                    continue;                     /* SQL NULL */
                }
                {
                    const char *s;
                    size_t slen;
                    if (!rd_str(&p, end, &s, &slen)) {
                        buf_free(&pkt);
                        drop_result(slot);
                        set_error(c, 2013, "Malformed row from MySQL server");
                        return 0;
                    }
                    cells[i] = (char *)malloc(slen + 1);
                    if (!cells[i]) {
                        mem_error(c, &pkt);
                        drop_result(slot);
                        return 0;
                    }
                    memcpy(cells[i], s, slen);
                    cells[i][slen] = 0;
                    lens[i] = slen;
                }
            }
        }
        buf_free(&pkt);
    }

    *result_slot = slot;
    return 2;
}

/* ------------------------------------------------------------------ */
/* JS helpers                                                         */
/* ------------------------------------------------------------------ */
static JSValue make_handle(jhp_args *a, const char *type, int id)
{
    JSValue o = JS_NewObject(a->ctx);
    JS_SetPropertyStr(a->ctx, o, "__type", JS_NewString(a->ctx, type));
    JS_SetPropertyStr(a->ctx, o, "id", JS_NewInt32(a->ctx, id));
    return o;
}

static int handle_id(jhp_args *a, int idx, const char *type)
{
    JSValue v, t, idv;
    const char *s;
    int id = -1;
    if (idx >= a->argc)
        return -1;
    v = a->argv[idx];
    if (!JS_IsObject(v))
        return -1;
    t = JS_GetPropertyStr(a->ctx, v, "__type");
    s = JS_ToCString(a->ctx, t);
    if (s && !strcmp(s, type)) {
        idv = JS_GetPropertyStr(a->ctx, v, "id");
        JS_ToInt32(a->ctx, &id, idv);
        JS_FreeValue(a->ctx, idv);
    }
    if (s)
        JS_FreeCString(a->ctx, s);
    JS_FreeValue(a->ctx, t);
    return id;
}

static JSValue str_or_null(jhp_args *a, const char *s, size_t len)
{
    if (!s)
        return JS_NULL;
    return JS_NewStringLen(a->ctx, s, len);
}

/* ------------------------------------------------------------------ */
/* connection functions                                               */
/* ------------------------------------------------------------------ */
static JSValue js_mysqli_connect(jhp_args *a)
{
    const char *host = jhp_arg_string(a, 0, NULL);
    const char *user = jhp_arg_string(a, 1, NULL);
    const char *pass = jhp_arg_string(a, 2, NULL);
    const char *db = jhp_arg_string(a, 3, NULL);
    int port = (int)jhp_arg_int(a, 4, 0);
    const char *sock = jhp_arg_string(a, 5, NULL);
    int id;
    my_conn *c;

    (void)sock;
    if (!user)
        user = jhp_ini_get("mysqli.default_user", "root");
    if (!pass)
        pass = jhp_ini_get("mysqli.default_pw", "");
    if (!host || !*host)
        host = jhp_ini_get("mysqli.default_host", "127.0.0.1");
    if (port <= 0)
        port = (int)jhp_ini_get_long("mysqli.default_port", 3306);

    id = alloc_conn();
    if (id < 0)
        return JS_FALSE;
    c = &g_conns[id];
    if (!my_connect(c, host, port, user, pass, db)) {
        if (c->fd != MY_INVALID) {
            my_close(c->fd);
            c->fd = MY_INVALID;
        }
        c->used = 0;
        return JS_FALSE;
    }
    snprintf(c->host_info, sizeof c->host_info, "%s via TCP/IP", host);
    snprintf(c->server_info, sizeof c->server_info, "MySQL");
    c->autocommit = 1;
    return make_handle(a, "mysqli", id);
}

static JSValue js_mysqli_connect_error(jhp_args *a)
{
    return jhp_ret_string(a, g_last_error);
}

static JSValue js_mysqli_connect_errno(jhp_args *a)
{
    return jhp_ret_int(a, g_last_errno);
}

static JSValue js_mysqli_close(jhp_args *a)
{
    int id = handle_id(a, 0, "mysqli");
    if (id < 0)
        return JS_FALSE;
    close_conn(id);
    return JS_TRUE;
}

static JSValue js_mysqli_error(jhp_args *a)
{
    int id = handle_id(a, 0, "mysqli");
    my_conn *c = get_conn(id);
    return jhp_ret_string(a, c ? c->err : g_last_error);
}

static JSValue js_mysqli_errno(jhp_args *a)
{
    int id = handle_id(a, 0, "mysqli");
    my_conn *c = get_conn(id);
    return jhp_ret_int(a, c ? (int64_t)c->errcode : (int64_t)g_last_errno);
}

static JSValue js_mysqli_insert_id(jhp_args *a)
{
    int id = handle_id(a, 0, "mysqli");
    my_conn *c = get_conn(id);
    return jhp_ret_int(a, c ? (int64_t)c->insert_id : 0);
}

static JSValue js_mysqli_affected_rows(jhp_args *a)
{
    int id = handle_id(a, 0, "mysqli");
    my_conn *c = get_conn(id);
    return jhp_ret_int(a, c ? (int64_t)c->affected : -1);
}

static JSValue js_mysqli_server_info(jhp_args *a)
{
    int id = handle_id(a, 0, "mysqli");
    my_conn *c = get_conn(id);
    return jhp_ret_string(a, c ? c->server_info : "");
}

static JSValue js_mysqli_host_info(jhp_args *a)
{
    int id = handle_id(a, 0, "mysqli");
    my_conn *c = get_conn(id);
    return jhp_ret_string(a, c ? c->host_info : "");
}

static JSValue js_mysqli_get_client_info(jhp_args *a)
{
    return jhp_ret_string(a, "jhp_mysqli " JHP_VERSION " (native protocol client)");
}

static JSValue mysqli_run_simple(jhp_args *a, const char *sql)
{
    int id = handle_id(a, 0, "mysqli");
    my_conn *c = get_conn(id);
    int rslot = -1;
    int rc;
    if (!c)
        return JS_FALSE;
    rc = my_query(c, sql, strlen(sql), &rslot);
    if (rc == 2) {
        drop_result(rslot);
        return JS_TRUE;
    }
    return rc == 1 ? JS_TRUE : JS_FALSE;
}

static JSValue js_mysqli_query(jhp_args *a)
{
    int id = handle_id(a, 0, "mysqli");
    size_t sqllen = 0;
    const char *sql = jhp_arg_string(a, 1, &sqllen);
    my_conn *c = get_conn(id);
    int rslot = -1;
    int rc;
    JSValue out;

    if (!c) {
        set_error(NULL, 2006, "mysqli object is not a live connection");
        return JS_FALSE;
    }
    if (!sql) {
        set_error(c, 1065, "Query was empty");
        return JS_FALSE;
    }
    rc = my_query(c, sql, sqllen, &rslot);
    if (rc == 0)
        return JS_FALSE;
    if (rc == 1)
        return JS_TRUE;
    out = make_handle(a, "mysqli_result", rslot);
    JS_SetPropertyStr(a->ctx, out, "num_rows",
                      JS_NewInt64(a->ctx, (int64_t)g_results[rslot].nrows));
    JS_SetPropertyStr(a->ctx, out, "field_count",
                      JS_NewInt64(a->ctx, (int64_t)g_results[rslot].ncols));
    return out;
}

static JSValue js_mysqli_real_escape_string(jhp_args *a)
{
    int id = handle_id(a, 0, "mysqli");
    size_t len = 0;
    const char *s = jhp_arg_string(a, 1, &len);
    my_buf b = {0};
    size_t i;
    JSValue out;

    if (!get_conn(id)) {
        set_error(NULL, 2006, "mysqli object is not a live connection");
        return JS_FALSE;
    }
    if (!s)
        return jhp_ret_string(a, "");
    for (i = 0; i < len; i++) {
        unsigned char ch = (unsigned char)s[i];
        switch (ch) {
        case 0: buf_put(&b, "\\0", 2); break;
        case '\n': buf_put(&b, "\\n", 2); break;
        case '\r': buf_put(&b, "\\r", 2); break;
        case '\\': buf_put(&b, "\\\\", 2); break;
        case '\'': buf_put(&b, "\\'", 2); break;
        case '"': buf_put(&b, "\\\"", 2); break;
        case 26: buf_put(&b, "\\Z", 2); break;
        default: buf_putc(&b, ch); break;
        }
    }
    out = JS_NewStringLen(a->ctx, (const char *)b.p, b.len);
    buf_free(&b);
    return out;
}

static JSValue js_mysqli_set_charset(jhp_args *a)
{
    const char *cs = jhp_arg_string(a, 1, NULL);
    char sql[128];
    if (!cs || !*cs) {
        int id = handle_id(a, 0, "mysqli");
        my_conn *c = get_conn(id);
        set_error(c, 2019, "Character set name is empty");
        return JS_FALSE;
    }
    snprintf(sql, sizeof sql, "SET NAMES %s", cs);
    return mysqli_run_simple(a, sql);
}

static JSValue js_mysqli_select_db(jhp_args *a)
{
    const char *db = jhp_arg_string(a, 1, NULL);
    my_conn *c;
    my_buf b = {0};
    int rc;
    int rslot = -1;
    int id = handle_id(a, 0, "mysqli");

    if (!db || !*db) {
        set_error(get_conn(id), 1049, "Unknown database ''");
        return JS_FALSE;
    }
    c = get_conn(id);
    if (!c)
        return JS_FALSE;
    buf_putc(&b, 0x02);                          /* COM_INIT_DB */
    buf_put(&b, db, strlen(db));
    c->seq = 0;
    rc = pkt_write(c, b.p, b.len);
    buf_free(&b);
    if (!rc)
        return JS_FALSE;
    {
        my_buf pkt = {0};
        int ok = 0;
        if (pkt_read(c, &pkt) && pkt.len) {
            if (pkt.p[0] == 0x00) {
                parse_ok(c, pkt.p + 1, pkt.p + pkt.len);
                ok = 1;
            } else if (pkt.p[0] == 0xff) {
                parse_err(c, pkt.p, pkt.p + pkt.len);
            }
        }
        buf_free(&pkt);
        (void)rslot;
        return ok ? JS_TRUE : JS_FALSE;
    }
}

static JSValue js_mysqli_ping(jhp_args *a)
{
    int id = handle_id(a, 0, "mysqli");
    my_conn *c = get_conn(id);
    my_buf pkt = {0};
    int ok = 0;
    if (!c)
        return JS_FALSE;
    c->seq = 0;
    {
        unsigned char cmd = 0x0e;                /* COM_PING */
        if (!pkt_write(c, &cmd, 1))
            return JS_FALSE;
    }
    if (pkt_read(c, &pkt) && pkt.len) {
        if (pkt.p[0] == 0x00) {
            parse_ok(c, pkt.p + 1, pkt.p + pkt.len);
            ok = 1;
        } else if (pkt.p[0] == 0xff) {
            parse_err(c, pkt.p, pkt.p + pkt.len);
        }
    }
    buf_free(&pkt);
    return ok ? JS_TRUE : JS_FALSE;
}

static JSValue js_mysqli_begin_transaction(jhp_args *a)
{
    return mysqli_run_simple(a, "START TRANSACTION");
}

static JSValue js_mysqli_commit(jhp_args *a)
{
    return mysqli_run_simple(a, "COMMIT");
}

static JSValue js_mysqli_rollback(jhp_args *a)
{
    return mysqli_run_simple(a, "ROLLBACK");
}

static JSValue js_mysqli_autocommit(jhp_args *a)
{
    int on = jhp_arg_bool(a, 1, 1);
    int id = handle_id(a, 0, "mysqli");
    my_conn *c = get_conn(id);
    JSValue rv;
    if (!c)
        return JS_FALSE;
    rv = mysqli_run_simple(a, on ? "SET autocommit=1" : "SET autocommit=0");
    if (JS_ToBool(a->ctx, rv) > 0)
        c->autocommit = on;
    return rv;
}

/* ------------------------------------------------------------------ */
/* result functions                                                   */
/* ------------------------------------------------------------------ */
static my_result *get_result(int id)
{
    if (id < 0 || id >= MY_MAX_RESULT || !g_results[id].used)
        return NULL;
    return &g_results[id];
}

static JSValue js_mysqli_num_rows(jhp_args *a)
{
    my_result *r = get_result(handle_id(a, 0, "mysqli_result"));
    return jhp_ret_int(a, r ? (int64_t)r->nrows : 0);
}

static JSValue js_mysqli_num_fields(jhp_args *a)
{
    my_result *r = get_result(handle_id(a, 0, "mysqli_result"));
    return jhp_ret_int(a, r ? (int64_t)r->ncols : 0);
}

static JSValue js_mysqli_data_seek(jhp_args *a)
{
    my_result *r = get_result(handle_id(a, 0, "mysqli_result"));
    int64_t off = jhp_arg_int(a, 1, 0);
    if (!r)
        return JS_FALSE;
    if (off < 0 || (unsigned)off > r->nrows)
        return JS_FALSE;
    r->cursor = (unsigned)off;
    return JS_TRUE;
}

static JSValue js_mysqli_free_result(jhp_args *a)
{
    int id = handle_id(a, 0, "mysqli_result");
    if (id < 0)
        return JS_NULL;
    drop_result(id);
    return JS_NULL;
}

/* kind: 0 assoc, 1 numeric, 2 both, 3 object */
static JSValue fetch_row(my_result *r, jhp_args *a, int kind)
{
    unsigned i;
    JSValue o, arr = JS_UNDEFINED;
    char **row;
    size_t *lens;

    if (!r || r->cursor >= r->nrows)
        return JS_NULL;
    row = r->cells[r->cursor];
    lens = r->cell_lens[r->cursor];
    r->cursor++;
    if (kind == 1) {
        arr = JS_NewArray(a->ctx);
        for (i = 0; i < r->ncols; i++)
            JS_SetPropertyUint32(a->ctx, arr, i, str_or_null(a, row[i], lens[i]));
        return arr;
    }
    o = JS_NewObject(a->ctx);
    for (i = 0; i < r->ncols; i++) {
        JSValue v = str_or_null(a, row[i], lens[i]);
        JS_SetPropertyStr(a->ctx, o, r->names[i], JS_DupValue(a->ctx, v));
        if (kind == 2) {
            char key[24];
            snprintf(key, sizeof key, "%u", i);
            JS_SetPropertyStr(a->ctx, o, key, v);
        } else {
            JS_FreeValue(a->ctx, v);
        }
    }
    return o;
}

static JSValue js_mysqli_fetch_assoc(jhp_args *a)
{
    return fetch_row(get_result(handle_id(a, 0, "mysqli_result")), a, 0);
}

static JSValue js_mysqli_fetch_row(jhp_args *a)
{
    return fetch_row(get_result(handle_id(a, 0, "mysqli_result")), a, 1);
}

static JSValue js_mysqli_fetch_object(jhp_args *a)
{
    return fetch_row(get_result(handle_id(a, 0, "mysqli_result")), a, 0);
}

static JSValue js_mysqli_fetch_array(jhp_args *a)
{
    int64_t type = jhp_arg_int(a, 1, 3);         /* MYSQLI_BOTH */
    switch (type) {
    case 1: return fetch_row(get_result(handle_id(a, 0, "mysqli_result")), a, 0);
    case 2: return fetch_row(get_result(handle_id(a, 0, "mysqli_result")), a, 1);
    default: return fetch_row(get_result(handle_id(a, 0, "mysqli_result")), a, 2);
    }
}

/* ------------------------------------------------------------------ */
/* module plumbing                                                    */
/* ------------------------------------------------------------------ */
static int mysqli_module_startup(void)
{
#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        jhp_log(JHP_LOG_ERROR, "jhp_mysqli: WSAStartup failed");
        return -1;
    }
#endif
    memset(g_conns, 0, sizeof g_conns);
    memset(g_results, 0, sizeof g_results);
    g_last_error[0] = 0;
    g_last_errno = 0;
    return 0;
}

/* PHP destroys every resource at request end; do the same so a template that
 * forgets mysqli_close() cannot leak a socket into the next request handled by
 * the same worker thread. */
static void mysqli_request_shutdown(jhp_request *r)
{
    int i;
    (void)r;
    for (i = 0; i < MY_MAX_CONN; i++) {
        if (g_conns[i].used)
            close_conn(i);
    }
    for (i = 0; i < MY_MAX_RESULT; i++) {
        if (g_results[i].used)
            drop_result(i);
    }
}

static void mysqli_module_shutdown(void)
{
    int i;
    for (i = 0; i < MY_MAX_CONN; i++)
        close_conn(i);
#ifdef _WIN32
    WSACleanup();
#endif
}

static const jhp_function_entry mysqli_functions[] = {
    { "mysqli_connect",              js_mysqli_connect,              5 },
    { "mysqli_connect_error",        js_mysqli_connect_error,        0 },
    { "mysqli_connect_errno",        js_mysqli_connect_errno,        0 },
    { "mysqli_close",                js_mysqli_close,                1 },
    { "mysqli_query",                js_mysqli_query,                2 },
    { "mysqli_real_query",           js_mysqli_query,                2 },
    { "mysqli_error",                js_mysqli_error,                1 },
    { "mysqli_errno",                js_mysqli_errno,                1 },
    { "mysqli_insert_id",            js_mysqli_insert_id,            1 },
    { "mysqli_affected_rows",        js_mysqli_affected_rows,        1 },
    { "mysqli_get_server_info",      js_mysqli_server_info,          1 },
    { "mysqli_get_host_info",        js_mysqli_host_info,            1 },
    { "mysqli_get_client_info",      js_mysqli_get_client_info,      0 },
    { "mysqli_real_escape_string",   js_mysqli_real_escape_string,   2 },
    { "mysqli_escape_string",        js_mysqli_real_escape_string,   2 },
    { "mysqli_set_charset",          js_mysqli_set_charset,          2 },
    { "mysqli_select_db",            js_mysqli_select_db,            2 },
    { "mysqli_ping",                 js_mysqli_ping,                 1 },
    { "mysqli_begin_transaction",    js_mysqli_begin_transaction,    1 },
    { "mysqli_commit",               js_mysqli_commit,               1 },
    { "mysqli_rollback",             js_mysqli_rollback,             1 },
    { "mysqli_autocommit",           js_mysqli_autocommit,           2 },
    { "mysqli_num_rows",             js_mysqli_num_rows,             1 },
    { "mysqli_num_fields",           js_mysqli_num_fields,           1 },
    { "mysqli_data_seek",            js_mysqli_data_seek,            2 },
    { "mysqli_free_result",          js_mysqli_free_result,          1 },
    { "mysqli_fetch_assoc",          js_mysqli_fetch_assoc,          1 },
    { "mysqli_fetch_row",            js_mysqli_fetch_row,            1 },
    { "mysqli_fetch_array",          js_mysqli_fetch_array,          2 },
    { "mysqli_fetch_object",         js_mysqli_fetch_object,         1 },
    { NULL, NULL, 0 }
};

static jhp_module mysqli_module = {
    JHP_MODULE_ABI, "jhp_mysqli", "1.0.0",
    mysqli_module_startup, NULL, mysqli_request_shutdown, mysqli_module_shutdown,
    mysqli_functions, {0}
};

JHP_EXT_ENTRY(mysqli_module)
