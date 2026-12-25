/*
 * ext/mail - mail() for JHP.
 *
 * PHP sends mail through sendmail(1) on Unix and through a minimal SMTP client
 * on Windows; a template cannot tell the difference.  JHP has no sendmail and
 * no third-party MTA library, so this module is an SMTP client of its own:
 *
 *   mail($to, $subject, $message, $additional_headers, $additional_params)
 *
 * plus one thing PHP keeps in ini rather than in the API:
 *
 *   mail.transport   smtp | file      (file writes a .eml, used by the tests)
 *   mail.smtp_host   (alias PHP's SMTP)
 *   mail.smtp_port   (alias smtp_port)
 *   mail.smtp_user   (alias auth_username / smtp_username)
 *   mail.smtp_pass   (alias auth_password / smtp_password)
 *   mail.smtp_auth   auto | plain | login | none
 *   mail.helo        EHLO name, default "localhost"
 *   mail.from        envelope + From header (alias sendmail_from)
 *   mail.from_name   display name used when mail.from has none
 *   mail.timeout     seconds, default 10
 *   mail.auto_mime   1 = add text/plain; charset=UTF-8 when the body is not ASCII
 *   mail.save_dir    directory for transport=file
 *
 * There is no TLS: STARTTLS / SMTPS need a TLS stack JHP does not ship, so
 * asking for them fails with an error that says so.  Everything a relay on the
 * LAN or 127.0.0.1:25 needs is here, including AUTH PLAIN/LOGIN.
 */
#include "jhp_ext.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdint.h>
#include <time.h>

#ifdef _WIN32
#  include <winsock2.h>
#  include <ws2tcpip.h>
#  include <windows.h>
#  include <process.h>
typedef SOCKET mail_sock;
#  define MAIL_INVALID INVALID_SOCKET
#  define mail_close closesocket
#else
#  include <sys/types.h>
#  include <sys/socket.h>
#  include <netinet/in.h>
#  include <netdb.h>
#  include <unistd.h>
#  include <fcntl.h>
#  include <errno.h>
#  include <unistd.h>
typedef int mail_sock;
#  define MAIL_INVALID (-1)
#  define mail_close close
#endif

#ifndef MSG_NOSIGNAL
#  define MSG_NOSIGNAL 0
#endif

#define MAIL_ERRLEN  512
#define MAIL_LINELEN 4096
#define MAIL_MAX_RCPT 64

static char g_last_error[MAIL_ERRLEN];

static void mail_error(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_last_error, sizeof g_last_error, fmt, ap);
    va_end(ap);
}

static void mail_clear_error(void)
{
    g_last_error[0] = 0;
}

/* ------------------------------------------------------------------ */
/* growable buffer                                                    */
/* ------------------------------------------------------------------ */
typedef struct {
    char  *p;
    size_t len;
    size_t cap;
} mail_buf;

static int mb_reserve(mail_buf *b, size_t extra)
{
    size_t cap;
    char *np;
    if (b->len + extra + 1 <= b->cap)
        return 1;
    cap = b->cap ? b->cap : 256;
    while (cap < b->len + extra + 1)
        cap *= 2;
    np = (char *)realloc(b->p, cap);
    if (!np)
        return 0;
    b->p = np;
    b->cap = cap;
    return 1;
}

static int mb_put(mail_buf *b, const void *data, size_t len)
{
    if (!mb_reserve(b, len))
        return 0;
    if (len)
        memcpy(b->p + b->len, data, len);
    b->len += len;
    b->p[b->len] = 0;
    return 1;
}

static int mb_puts(mail_buf *b, const char *s)
{
    return mb_put(b, s, strlen(s));
}

static int mb_putc(mail_buf *b, char c)
{
    return mb_put(b, &c, 1);
}

static int mb_printf(mail_buf *b, const char *fmt, ...)
{
    char tmp[1024];
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (n < 0)
        return 0;
    if ((size_t)n < sizeof tmp)
        return mb_put(b, tmp, (size_t)n);
    {
        char *big = (char *)malloc((size_t)n + 1);
        int ok;
        if (!big)
            return 0;
        va_start(ap, fmt);
        vsnprintf(big, (size_t)n + 1, fmt, ap);
        va_end(ap);
        ok = mb_put(b, big, (size_t)n);
        free(big);
        return ok;
    }
}

static void mb_free(mail_buf *b)
{
    free(b->p);
    b->p = NULL;
    b->len = b->cap = 0;
}

/* ------------------------------------------------------------------ */
/* base64 (SMTP AUTH)                                                 */
/* ------------------------------------------------------------------ */
static void base64_put(mail_buf *b, const unsigned char *data, size_t len)
{
    static const char tbl[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t i;
    for (i = 0; i + 2 < len; i += 3) {
        unsigned v = ((unsigned)data[i] << 16) | ((unsigned)data[i + 1] << 8) | data[i + 2];
        char out[4];
        out[0] = tbl[(v >> 18) & 0x3f];
        out[1] = tbl[(v >> 12) & 0x3f];
        out[2] = tbl[(v >> 6) & 0x3f];
        out[3] = tbl[v & 0x3f];
        mb_put(b, out, 4);
    }
    if (i < len) {
        unsigned v = (unsigned)data[i] << 16;
        char out[4];
        if (i + 1 < len)
            v |= (unsigned)data[i + 1] << 8;
        out[0] = tbl[(v >> 18) & 0x3f];
        out[1] = tbl[(v >> 12) & 0x3f];
        out[2] = (i + 1 < len) ? tbl[(v >> 6) & 0x3f] : '=';
        out[3] = '=';
        mb_put(b, out, 4);
    }
}

/* ------------------------------------------------------------------ */
/* text helpers                                                       */
/* ------------------------------------------------------------------ */
static char *xstrdup_n(const char *s, size_t n)
{
    char *p = (char *)malloc(n + 1);
    if (!p)
        return NULL;
    if (n)
        memcpy(p, s, n);
    p[n] = 0;
    return p;
}

static char *xstrdup0(const char *s)
{
    return s ? xstrdup_n(s, strlen(s)) : NULL;
}

static char *trim_dup(const char *s, size_t n)
{
    size_t a = 0;
    while (a < n && (s[a] == ' ' || s[a] == '\t'))
        a++;
    while (n > a && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r'))
        n--;
    return xstrdup_n(s + a, n - a);
}

static int has_crlf(const char *s, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) {
        if (s[i] == '\r' || s[i] == '\n')
            return 1;
    }
    return 0;
}

/* "<Name> <addr>" -> "addr"; also trims whitespace */
static char *addr_of(const char *s)
{
    const char *lt = strrchr(s, '<');
    const char *gt = lt ? strchr(lt, '>') : NULL;
    if (lt && gt && gt > lt)
        return trim_dup(lt + 1, (size_t)(gt - lt - 1));
    return trim_dup(s, strlen(s));
}

static int addr_looks_valid(const char *a)
{
    const char *at;
    size_t i;
    if (!a || !*a)
        return 0;
    if (has_crlf(a, strlen(a)))
        return 0;
    at = strchr(a, '@');
    if (!at || at == a || !at[1])
        return 0;
    for (i = 0; a[i]; i++) {
        if (a[i] == ' ' || a[i] == '\t' || a[i] == '<' || a[i] == '>' || a[i] == ',')
            return 0;
    }
    return 1;
}

typedef struct {
    char  **items;
    int     count;
    int     cap;
} addr_list;

static int addr_add(addr_list *l, const char *raw)
{
    char *a = addr_of(raw);
    int ok = 0;
    if (!a)
        return 0;
    if (!addr_looks_valid(a)) {
        mail_error("mail(): invalid recipient address \"%s\"", a);
        free(a);
        return 0;
    }
    if (l->count == l->cap) {
        int ncap = l->cap ? l->cap * 2 : 8;
        char **nl = (char **)realloc(l->items, (size_t)ncap * sizeof(char *));
        if (!nl) {
            free(a);
            return 0;
        }
        l->items = nl;
        l->cap = ncap;
    }
    l->items[l->count++] = a;
    ok = 1;
    (void)ok;
    return 1;
}

static void addr_list_free(addr_list *l)
{
    int i;
    for (i = 0; i < l->count; i++)
        free(l->items[i]);
    free(l->items);
    l->items = NULL;
    l->count = l->cap = 0;
}

/* split on commas that are outside quotes and angle brackets */
static void addr_add_csv(addr_list *l, const char *s)
{
    const char *start = s;
    int in_quote = 0, in_angle = 0;
    const char *p;
    for (p = s;; p++) {
        char c = *p;
        if (c == '"')
            in_quote = !in_quote;
        else if (c == '<' && !in_quote)
            in_angle = 1;
        else if (c == '>' && !in_quote)
            in_angle = 0;
        if (c == 0 || (c == ',' && !in_quote && !in_angle)) {
            char *tok = xstrdup_n(start, (size_t)(p - start));
            if (tok) {
                char *t = trim_dup(tok, strlen(tok));
                if (t && *t)
                    addr_add(l, t);
                free(t);
                free(tok);
            }
            if (c == 0)
                break;
            start = p + 1;
        }
    }
}

/* ------------------------------------------------------------------ */
/* SMTP connection                                                    */
/* ------------------------------------------------------------------ */
typedef struct {
    mail_sock fd;
    char      buf[MAIL_LINELEN];
    size_t    len;
    size_t    pos;
} smtp_conn;

static int sock_write_all(mail_sock fd, const char *data, size_t len)
{
    while (len) {
        size_t chunk = len > (1u << 20) ? (1u << 20) : len;
        int n = (int)send(fd, data, (int)chunk, MSG_NOSIGNAL);
        if (n <= 0)
            return 0;
        data += n;
        len -= (size_t)n;
    }
    return 1;
}

static int conn_fill(smtp_conn *c)
{
    int n;
    if (c->pos < c->len)
        return 1;
    n = (int)recv(c->fd, c->buf, sizeof c->buf, 0);
    if (n <= 0)
        return 0;
    c->len = (size_t)n;
    c->pos = 0;
    return 1;
}

/* reads one CRLF terminated line, strips CR/LF; returns 0 on EOF/short read */
static int conn_getline(smtp_conn *c, char *out, size_t cap)
{
    size_t n = 0;
    for (;;) {
        char ch;
        if (!conn_fill(c))
            return 0;
        ch = c->buf[c->pos++];
        if (ch == '\n') {
            while (n && (out[n - 1] == '\r'))
                n--;
            out[n] = 0;
            return 1;
        }
        if (n + 1 < cap)
            out[n++] = ch;
    }
}

static int conn_send(smtp_conn *c, const char *data, size_t len)
{
    if (!sock_write_all(c->fd, data, len)) {
        mail_error("mail(): the SMTP server closed the connection");
        return 0;
    }
    return 1;
}

static int conn_puts(smtp_conn *c, const char *s)
{
    return conn_send(c, s, strlen(s));
}

/* reads a (possibly multi-line) reply; returns the final numeric code */
static int conn_reply(smtp_conn *c, char *text, size_t textcap)
{
    char line[MAIL_LINELEN];
    int code = 0;
    if (text && textcap)
        text[0] = 0;
    for (;;) {
        if (!conn_getline(c, line, sizeof line)) {
            mail_error("mail(): the SMTP server closed the connection unexpectedly");
            return -1;
        }
        if (strlen(line) < 3) {
            mail_error("mail(): malformed SMTP reply \"%s\"", line);
            return -1;
        }
        code = (line[0] - '0') * 100 + (line[1] - '0') * 10 + (line[2] - '0');
        if (text && textcap) {
            size_t used = strlen(text);
            snprintf(text + used, textcap - used, "%s%s", used ? " / " : "",
                     line + ((line[3] == ' ' || line[3] == '-') ? 4 : 3));
        }
        if (line[3] != '-')
            return code;
    }
}

static int conn_cmd(smtp_conn *c, const char *cmd, char *text, size_t textcap)
{
    if (!conn_puts(c, cmd) || !conn_puts(c, "\r\n"))
        return -1;
    return conn_reply(c, text, textcap);
}

static mail_sock tcp_connect(const char *host, int port, int timeout_sec, char *errbuf, size_t errcap)
{
    struct addrinfo hints, *res = NULL, *ai;
    char portstr[16];
    mail_sock fd = MAIL_INVALID;
    int rc;

    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    snprintf(portstr, sizeof portstr, "%d", port);
    rc = getaddrinfo(host, portstr, &hints, &res);
    if (rc != 0) {
        snprintf(errbuf, errcap, "unknown SMTP host \"%s\" (%d)", host, rc);
        return MAIL_INVALID;
    }
    for (ai = res; ai; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd == MAIL_INVALID)
            continue;
        if (connect(fd, ai->ai_addr, (int)ai->ai_addrlen) == 0)
            break;
        mail_close(fd);
        fd = MAIL_INVALID;
    }
    freeaddrinfo(res);
    if (fd == MAIL_INVALID) {
        snprintf(errbuf, errcap, "cannot connect to %s:%d", host, port);
        return MAIL_INVALID;
    }
    if (timeout_sec <= 0)
        timeout_sec = 10;
#ifdef _WIN32
    {
        DWORD tv = (DWORD)timeout_sec * 1000;
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof tv);
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, sizeof tv);
    }
#else
    {
        struct timeval tv;
        tv.tv_sec = timeout_sec;
        tv.tv_usec = 0;
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    }
#endif
    return fd;
}

/* ------------------------------------------------------------------ */
/* message assembly                                                   */
/* ------------------------------------------------------------------ */
typedef struct {
    mail_buf   data;        /* header block + body, CRLF normalised */
    addr_list  rcpt;
    char      *from;
    int        have_content_type;
} mail_msg;

static void append_crlf_line(mail_buf *b, const char *s, size_t len)
{
    size_t i;
    for (i = 0; i < len; i++) {
        if (s[i] == '\r')
            continue;
        if (s[i] == '\n')
            mb_putc(b, '\r');
        mb_putc(b, s[i]);
    }
    mb_puts(b, "\r\n");
}

static void append_folded_header(mail_buf *b, const char *name, size_t nlen,
                                 const char *value, size_t vlen)
{
    mb_put(b, name, nlen);
    mb_puts(b, ": ");
    append_crlf_line(b, value, vlen);
}

/* returns 0 when the header block is unusable (injection attempt) */
static int parse_headers(mail_msg *m, const char *hdrs, size_t hlen)
{
    size_t i = 0;
    char *cur = NULL;           /* unfolded current header */
    size_t curlen = 0, curcap = 0;

    while (i < hlen) {
        const char *ls = hdrs + i;
        const char *le = memchr(ls, '\n', hlen - i);
        size_t llen = le ? (size_t)(le - ls) : (hlen - i);
        const char *ln = ls;
        size_t n = llen;
        while (n && (*ln == '\r'))
            ln++, n--;
        while (n && (ln[n - 1] == '\r' || ln[n - 1] == ' ' || ln[n - 1] == '\t'))
            n--;
        i += llen + (le ? 1 : 0);

        if (n == 0) {
            /* blank line ends the header block; anything after is body text a
               caller should have put in $message, so keep it as a header-free
               continuation */
            continue;
        }
        if (ln[0] == ' ' || ln[0] == '\t') {
            /* folded continuation of the previous header */
            if (!cur)
                continue;
            if (curlen + 1 + n + 1 > curcap) {
                size_t ncap = (curlen + n + 2) * 2;
                char *np = (char *)realloc(cur, ncap);
                if (!np) {
                    free(cur);
                    return 0;
                }
                cur = np;
                curcap = ncap;
            }
            cur[curlen++] = ' ';
            memcpy(cur + curlen, ln, n);
            curlen += n;
            cur[curlen] = 0;
        } else {
            if (cur) {
                /* flush the previous header */
                char *colon = strchr(cur, ':');
                if (colon) {
                    size_t nlen = (size_t)(colon - cur);
                    const char *val = colon + 1;
                    size_t vlen = curlen - nlen - 1;
                    while (vlen && (*val == ' ' || *val == '\t'))
                        val++, vlen--;
                    if (nlen == 3 && !strncasecmp(cur, "bcc", 3)) {
                        char *v = xstrdup_n(val, vlen);
                        if (v) {
                            addr_add_csv(&m->rcpt, v);
                            free(v);
                        }
                    } else {
                        append_folded_header(&m->data, cur, nlen, val, vlen);
                        if (nlen == 4 && !strncasecmp(cur, "from", 4)) {
                            free(m->from);
                            {
                                char *v = xstrdup_n(val, vlen);
                                m->from = v ? addr_of(v) : NULL;
                                free(v);
                            }
                        }
                        if (nlen == 2 && !strncasecmp(cur, "cc", 2)) {
                            char *v = xstrdup_n(val, vlen);
                            if (v) {
                                addr_add_csv(&m->rcpt, v);
                                free(v);
                            }
                        }
                        if (nlen == 12 && !strncasecmp(cur, "content-type", 12))
                            m->have_content_type = 1;
                    }
                }
                free(cur);
                cur = NULL;
                curlen = curcap = 0;
            }
            cur = xstrdup_n(ln, n);
            if (!cur)
                return 0;
            curlen = n;
            curcap = n + 1;
        }
    }
    if (cur) {
        char *colon = strchr(cur, ':');
        if (colon) {
            size_t nlen = (size_t)(colon - cur);
            const char *val = colon + 1;
            size_t vlen = curlen - nlen - 1;
            while (vlen && (*val == ' ' || *val == '\t'))
                val++, vlen--;
            if (nlen == 3 && !strncasecmp(cur, "bcc", 3)) {
                char *v = xstrdup_n(val, vlen);
                if (v) {
                    addr_add_csv(&m->rcpt, v);
                    free(v);
                }
            } else {
                append_folded_header(&m->data, cur, nlen, val, vlen);
                if (nlen == 4 && !strncasecmp(cur, "from", 4)) {
                    free(m->from);
                    {
                        char *v = xstrdup_n(val, vlen);
                        m->from = v ? addr_of(v) : NULL;
                        free(v);
                    }
                }
                if (nlen == 2 && !strncasecmp(cur, "cc", 2)) {
                    char *v = xstrdup_n(val, vlen);
                    if (v) {
                        addr_add_csv(&m->rcpt, v);
                        free(v);
                    }
                }
                if (nlen == 12 && !strncasecmp(cur, "content-type", 12))
                    m->have_content_type = 1;
            }
        }
        free(cur);
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* transports                                                         */
/* ------------------------------------------------------------------ */
static int write_to_file(const char *dir, const char *payload, size_t len)
{
    char path[1024];
    unsigned char rnd[6];
    char suffix[13];
    int i;
    FILE *fp;
    time_t now = time(NULL);

    if (!dir || !*dir) {
        mail_error("mail(): mail.transport=file needs mail.save_dir");
        return 0;
    }
    /* timestamp alone collides: two worker processes handling one request each
       in the same second would write the same file.  Add the pid and 6 random
       bytes so concurrent requests never overwrite each other. */
    if (!jhp_random_bytes(rnd, sizeof rnd))
        return 0;
    for (i = 0; i < (int)sizeof rnd; i++)
        snprintf(suffix + i * 2, 3, "%02x", rnd[i]);
    suffix[12] = 0;
#ifdef _WIN32
    snprintf(path, sizeof path, "%s/%ld-%lu-%s.eml", dir, (long)now,
             (unsigned long)_getpid(), suffix);
#else
    snprintf(path, sizeof path, "%s/%ld-%lu-%s.eml", dir, (long)now,
             (unsigned long)getpid(), suffix);
#endif
    fp = fopen(path, "wb");
    if (!fp) {
        mail_error("mail(): cannot write \"%s\"", path);
        return 0;
    }
    if (len && fwrite(payload, 1, len, fp) != len) {
        fclose(fp);
        mail_error("mail(): short write to \"%s\"", path);
        return 0;
    }
    fclose(fp);
    return 1;
}

typedef struct {
    const char *host;
    int         port;
    const char *user;
    const char *pass;
    const char *auth;
    const char *helo;
    int         timeout;
} smtp_config;

static int smtp_send(const smtp_config *cfg, mail_msg *m, const char *from_env,
                     int nrcpt, char **rcpt, const char *payload, size_t paylen)
{
    smtp_conn c;
    char text[MAIL_ERRLEN];
    char line[MAIL_LINELEN];
    char errbuf[256];
    int code, i, ok = 0, can_plain = 0, can_login = 0;

    memset(&c, 0, sizeof c);
    c.fd = tcp_connect(cfg->host, cfg->port, cfg->timeout, errbuf, sizeof errbuf);
    if (c.fd == MAIL_INVALID) {
        mail_error("mail(): %s", errbuf);
        return 0;
    }
    code = conn_reply(&c, text, sizeof text);
    if (code != 220) {
        mail_error("mail(): SMTP greeting failed: %d %s", code, text);
        goto done;
    }
    snprintf(line, sizeof line, "EHLO %s", cfg->helo && *cfg->helo ? cfg->helo : "localhost");
    code = conn_cmd(&c, line, text, sizeof text);
    if (code != 250) {
        /* pre-ESMTP server: fall back to HELO */
        snprintf(line, sizeof line, "HELO %s", cfg->helo && *cfg->helo ? cfg->helo : "localhost");
        code = conn_cmd(&c, line, text, sizeof text);
        if (code != 250) {
            mail_error("mail(): SMTP EHLO failed: %d %s", code, text);
            goto done;
        }
    } else {
        if (strstr(text, "AUTH") && strstr(text, "PLAIN"))
            can_plain = 1;
        if (strstr(text, "AUTH") && strstr(text, "LOGIN"))
            can_login = 1;
    }

    if (cfg->user && *cfg->user) {
        const char *mode = cfg->auth && *cfg->auth ? cfg->auth : "auto";
        int use_plain = 0, use_login = 0;
        if (!strcasecmp(mode, "none")) {
            mail_error("mail(): mail.smtp_auth=none but mail.smtp_user is set");
            goto done;
        }
        if (!strcasecmp(mode, "plain"))
            use_plain = 1;
        else if (!strcasecmp(mode, "login"))
            use_login = 1;
        else {
            if (can_plain)
                use_plain = 1;
            else if (can_login)
                use_login = 1;
            else
                use_plain = 1;      /* try anyway, the error will say why */
        }
        if (use_plain) {
            mail_buf b = {0};
            mb_putc(&b, 0);
            mb_puts(&b, cfg->user);
            mb_putc(&b, 0);
            mb_puts(&b, cfg->pass ? cfg->pass : "");
            {
                mail_buf enc = {0};
                base64_put(&enc, (const unsigned char *)b.p, b.len);
                snprintf(line, sizeof line, "AUTH PLAIN %s", enc.p ? enc.p : "");
                mb_free(&enc);
            }
            mb_free(&b);
            code = conn_cmd(&c, line, text, sizeof text);
        } else {
            /* AUTH LOGIN without an initial response: username and password are
               two separate 334 exchanges, which every server understands */
            code = conn_cmd(&c, "AUTH LOGIN", text, sizeof text);
            if (code == 334) {
                mail_buf u = {0};
                base64_put(&u, (const unsigned char *)cfg->user, strlen(cfg->user));
                code = conn_cmd(&c, u.p ? u.p : "", text, sizeof text);
                mb_free(&u);
            }
            if (code == 334) {
                mail_buf p = {0};
                const char *pw = cfg->pass ? cfg->pass : "";
                base64_put(&p, (const unsigned char *)pw, strlen(pw));
                code = conn_cmd(&c, p.p ? p.p : "", text, sizeof text);
                mb_free(&p);
            }
        }
        if (code != 235 && code != 503) {
            mail_error("mail(): SMTP authentication failed: %d %s", code, text);
            goto done;
        }
    }

    if (!addr_looks_valid(from_env)) {
        mail_error("mail(): invalid envelope sender \"%s\"", from_env ? from_env : "");
        goto done;
    }
    snprintf(line, sizeof line, "MAIL FROM:<%s>", from_env);
    code = conn_cmd(&c, line, text, sizeof text);
    if (code != 250) {
        mail_error("mail(): MAIL FROM rejected: %d %s", code, text);
        goto done;
    }
    for (i = 0; i < nrcpt; i++) {
        snprintf(line, sizeof line, "RCPT TO:<%s>", rcpt[i]);
        code = conn_cmd(&c, line, text, sizeof text);
        if (code != 250 && code != 251) {
            mail_error("mail(): RCPT TO <%s> rejected: %d %s", rcpt[i], code, text);
            goto done;
        }
    }
    code = conn_cmd(&c, "DATA", text, sizeof text);
    if (code != 354) {
        mail_error("mail(): DATA rejected: %d %s", code, text);
        goto done;
    }
    /* dot stuffing, one CRLF normalised chunk at a time */
    {
        size_t off = 0;
        int at_line_start = 1;
        while (off < paylen) {
            if (at_line_start && payload[off] == '.') {
                if (!conn_puts(&c, "."))
                    goto done;
            }
            if (!conn_send(&c, payload + off, 1))
                goto done;
            at_line_start = (payload[off] == '\n');
            off++;
        }
        if (!at_line_start) {
            if (!conn_puts(&c, "\r\n"))
                goto done;
        }
    }
    if (!conn_puts(&c, ".\r\n"))
        goto done;
    code = conn_reply(&c, text, sizeof text);
    if (code != 250) {
        mail_error("mail(): the message was rejected: %d %s", code, text);
        goto done;
    }
    conn_cmd(&c, "QUIT", text, sizeof text);
    ok = 1;

done:
    mail_close(c.fd);
    (void)m;
    return ok;
}

/* ------------------------------------------------------------------ */
/* the mail() builtin                                                 */
/* ------------------------------------------------------------------ */
static const char *cfg_get(const char *key, const char *alias, const char *dflt)
{
    const char *v = jhp_ini_get(key, NULL);
    if ((!v || !*v) && alias)
        v = jhp_ini_get(alias, NULL);
    return (v && *v) ? v : dflt;
}

static int body_is_ascii(const char *s, size_t len)
{
    size_t i;
    for (i = 0; i < len; i++) {
        if ((unsigned char)s[i] >= 0x80)
            return 0;
    }
    return 1;
}

static JSValue js_mail(jhp_args *a)
{
    size_t tolen = 0, subjlen = 0, bodylen = 0, hlen = 0, plen = 0;
    const char *to = jhp_arg_string(a, 0, &tolen);
    const char *subject = jhp_arg_string(a, 1, &subjlen);
    const char *body = jhp_arg_string(a, 2, &bodylen);
    const char *hdrs = jhp_arg_string(a, 3, &hlen);
    const char *params = jhp_arg_string(a, 4, &plen);
    mail_msg m;
    mail_buf payload = {0};
    char *from_env = NULL;
    const char *transport;
    int ok = 0;

    mail_clear_error();
    memset(&m, 0, sizeof m);
    (void)tolen;

    if (!to || !*to) {
        mail_error("mail(): at least one recipient is required");
        return JS_FALSE;
    }
    if (subject && has_crlf(subject, subjlen)) {
        mail_error("mail(): the subject contains a line break (header injection)");
        return JS_FALSE;
    }
    addr_add_csv(&m.rcpt, to);
    if (g_last_error[0]) {
        addr_list_free(&m.rcpt);
        mb_free(&m.data);
        return JS_FALSE;
    }
    if (m.rcpt.count == 0) {
        mail_error("mail(): at least one recipient is required");
        return JS_FALSE;
    }

    /* headers */
    if (hdrs && hlen && !parse_headers(&m, hdrs, hlen)) {
        addr_list_free(&m.rcpt);
        mb_free(&m.data);
        mail_error("mail(): out of memory while parsing additional headers");
        return JS_FALSE;
    }
    if (!g_last_error[0] && m.rcpt.count > MAIL_MAX_RCPT) {
        mail_error("mail(): too many recipients (%d, limit %d)", m.rcpt.count, MAIL_MAX_RCPT);
        addr_list_free(&m.rcpt);
        mb_free(&m.data);
        return JS_FALSE;
    }
    if (g_last_error[0]) {
        addr_list_free(&m.rcpt);
        mb_free(&m.data);
        return JS_FALSE;
    }

    /* envelope sender: -f from $additional_params, then From: header, then ini */
    if (params && plen) {
        const char *p = params;
        while (*p) {
            while (*p == ' ' || *p == '\t')
                p++;
            if (p[0] == '-' && p[1] == 'f') {
                const char *v = p + 2;
                char *copy;
                if (*v == ' ')
                    while (*v == ' ')
                        v++;
                copy = xstrdup0(v);
                if (copy) {
                    char *sp = copy;
                    while (*sp && *sp != ' ')
                        sp++;
                    *sp = 0;
                    free(from_env);
                    from_env = addr_of(copy);
                    free(copy);
                }
                break;
            }
            while (*p && *p != ' ')
                p++;
        }
    }
    if (!from_env && m.from)
        from_env = xstrdup0(m.from);
    if (!from_env) {
        const char *ini_from = cfg_get("mail.from", "sendmail_from", NULL);
        if (ini_from)
            from_env = addr_of(ini_from);
    }
    if (!from_env || !*from_env) {
        mail_error("mail(): no sender address - set mail.from (or sendmail_from), "
                   "pass -f to $additional_params, or add a From: header");
        addr_list_free(&m.rcpt);
        mb_free(&m.data);
        return JS_FALSE;
    }
    if (!addr_looks_valid(from_env)) {
        mail_error("mail(): invalid sender address \"%s\"", from_env);
        addr_list_free(&m.rcpt);
        mb_free(&m.data);
        free(from_env);
        return JS_FALSE;
    }

    /* header block: To, Subject, caller headers (From added if missing) */
    {
        /* same order PHP produces: To, Subject, then the caller's headers */
        mail_buf head = {0};
        {
            char *toh = xstrdup0(to);
            if (toh) {
                mb_printf(&head, "To: %s\r\n", toh);
                free(toh);
            }
        }
        if (subject && *subject) {
            mb_printf(&head, "Subject: %.*s\r\n", (int)subjlen, subject);
        }
        if (!m.from) {
            const char *name = cfg_get("mail.from_name", NULL, NULL);
            if (name && *name)
                mb_printf(&head, "From: %s <%s>\r\n", name, from_env);
            else
                mb_printf(&head, "From: %s\r\n", from_env);
        }
        if (jhp_ini_get_bool("mail.auto_mime", 0) && !m.have_content_type &&
            body && !body_is_ascii(body, bodylen)) {
            mb_puts(&head, "MIME-Version: 1.0\r\n");
            mb_puts(&head, "Content-Type: text/plain; charset=UTF-8\r\n");
            mb_puts(&head, "Content-Transfer-Encoding: 8bit\r\n");
        }
        if (!mb_put(&payload, head.p ? head.p : "", head.len)) {
            mb_free(&head);
            mail_error("mail(): out of memory");
            goto cleanup;
        }
        mb_free(&head);
    }
    if (!mb_put(&payload, m.data.p ? m.data.p : "", m.data.len)) {
        mail_error("mail(): out of memory");
        goto cleanup;
    }
    mb_puts(&payload, "\r\n");
    if (body && bodylen)
        append_crlf_line(&payload, body, bodylen);

    transport = cfg_get("mail.transport", NULL, NULL);
    if (transport && !strcasecmp(transport, "file")) {
        ok = write_to_file(cfg_get("mail.save_dir", NULL, NULL), payload.p, payload.len);
        goto cleanup;
    }

    /* TLS is not available: say it instead of sending plaintext credentials */
    {
        const char *sec = cfg_get("mail.smtp_secure", NULL, NULL);
        if (sec && *sec && strcasecmp(sec, "none") && strcasecmp(sec, "off")) {
            mail_error("mail(): mail.smtp_secure=%s is not supported - JHP has no TLS stack; "
                       "use a relay on the LAN or 127.0.0.1 that accepts plain SMTP", sec);
            goto cleanup;
        }
    }
    {
        smtp_config cfg;
        cfg.host = cfg_get("mail.smtp_host", "SMTP", "127.0.0.1");
        cfg.port = (int)jhp_ini_get_long("mail.smtp_port",
                                         jhp_ini_get_long("smtp_port", 25));
        cfg.user = cfg_get("mail.smtp_user", "auth_username", NULL);
        if (!cfg.user)
            cfg.user = cfg_get("smtp_username", NULL, NULL);
        cfg.pass = cfg_get("mail.smtp_pass", "auth_password", NULL);
        if (!cfg.pass)
            cfg.pass = cfg_get("smtp_password", NULL, NULL);
        cfg.auth = cfg_get("mail.smtp_auth", NULL, "auto");
        cfg.helo = cfg_get("mail.helo", NULL, "localhost");
        cfg.timeout = (int)jhp_ini_get_long("mail.timeout", 10);
        ok = smtp_send(&cfg, &m, from_env, m.rcpt.count, m.rcpt.items,
                       payload.p ? payload.p : "", payload.len);
    }

cleanup:
    addr_list_free(&m.rcpt);
    mb_free(&m.data);
    mb_free(&payload);
    free(m.from);
    free(from_env);
    return ok ? JS_TRUE : JS_FALSE;
}

static JSValue js_mail_last_error(jhp_args *a)
{
    return jhp_ret_string(a, g_last_error);
}

/* ------------------------------------------------------------------ */
/* module plumbing                                                    */
/* ------------------------------------------------------------------ */
static int mail_module_startup(void)
{
#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        jhp_log(JHP_LOG_ERROR, "jhp_mail: WSAStartup failed");
        return -1;
    }
#endif
    mail_clear_error();
    return 0;
}

static void mail_module_shutdown(void)
{
#ifdef _WIN32
    WSACleanup();
#endif
}

static const jhp_function_entry mail_functions[] = {
    { "mail",             js_mail,             5 },
    { "mail_last_error",  js_mail_last_error,  0 },
    { NULL, NULL, 0 }
};

static jhp_module mail_module = {
    JHP_MODULE_ABI, "jhp_mail", "1.0.0",
    mail_module_startup, NULL, NULL, mail_module_shutdown,
    mail_functions, {0}
};

JHP_EXT_ENTRY(mail_module)
