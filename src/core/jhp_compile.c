/*
 * jhp_compile.c - turns a .jhp template into JavaScript source.
 *
 * A template is a sequence of literal text and "<?js ... js?>" blocks.  Text is
 * turned into __jhp.write("...") calls, code blocks are copied verbatim into a
 * wrapper function so that variables declared in one block stay visible in the
 * following ones.  include/require with a literal path are inlined at compile
 * time, which gives them the same shared scope they have in PHP.
 */
#include "jhp_internal.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* compile cache                                                       */
/* ------------------------------------------------------------------ */
typedef struct {
    int   gen_start;    /* 1-based generated line where the file's line 1 starts */
    char *path;
} jhp_map_seg;

typedef struct cache_entry {
    char          *path;
    int64_t        mtime;
    char          *src;
    size_t         src_len;
    jhp_map_seg   *segs;
    int            nsegs;
    /* every file that was inlined into src; a change there invalidates us */
    char         **deps;
    int64_t       *dep_mtime;
    int            ndeps;
    uint64_t       stamp;
    struct cache_entry *next;
} cache_entry;

static cache_entry *g_cache = NULL;
static int          g_cache_count = 0;
static uint64_t     g_cache_stamp = 0;
static int          g_cache_enabled = 1;
#define JHP_CACHE_MAX 192

void jhp_compile_cache_init(void)
{
    g_cache_enabled = jhp_ini_get_bool("jhp.template.cache", 1);
}

static cache_entry *cache_find(const char *path)
{
    cache_entry *e;
    for (e = g_cache; e; e = e->next) {
        if (!strcmp(e->path, path))
            return e;
    }
    return NULL;
}

char *jhp_compile_cache_get(const char *path, int64_t mtime, size_t *len)
{
    cache_entry *e;
    char *copy;
    size_t src_len;

    if (!g_cache_enabled)
        return NULL;
    jhp_lock();
    e = cache_find(path);
    if (!e || (jhp_ini_get_bool("jhp.compile.check_mtime", 1) && e->mtime != mtime)) {
        jhp_unlock();
        return NULL;
    }
    if (jhp_ini_get_bool("jhp.compile.check_mtime", 1)) {
        int i;
        for (i = 0; i < e->ndeps; i++) {
            if (jhp_file_mtime(e->deps[i]) != e->dep_mtime[i]) {
                jhp_unlock();
                return NULL;          /* an include changed under us */
            }
        }
    }
    src_len = e->src_len;
    copy = jhp_strndup(e->src, src_len);
    e->stamp = ++g_cache_stamp;
    jhp_unlock();
    if (copy && len)
        *len = src_len;
    return copy;
}

static void cache_free_entry(cache_entry *e)
{
    int i;
    free(e->path);
    free(e->src);
    for (i = 0; i < e->nsegs; i++)
        free(e->segs[i].path);
    free(e->segs);
    for (i = 0; i < e->ndeps; i++)
        free(e->deps[i]);
    free(e->deps);
    free(e->dep_mtime);
    free(e);
}

/* remember the include set of a freshly compiled template */
static void cache_set_deps(cache_entry *e, char *const *deps, int ndeps)
{
    int i, n = 0;

    for (i = 0; i < e->ndeps; i++)
        free(e->deps[i]);
    free(e->deps);
    free(e->dep_mtime);
    e->deps = NULL;
    e->dep_mtime = NULL;
    e->ndeps = 0;
    if (!deps || ndeps <= 0)
        return;
    e->deps = (char **)calloc((size_t)ndeps, sizeof(char *));
    e->dep_mtime = (int64_t *)calloc((size_t)ndeps, sizeof(int64_t));
    if (!e->deps || !e->dep_mtime) {
        free(e->deps);
        free(e->dep_mtime);
        e->deps = NULL;
        e->dep_mtime = NULL;
        return;
    }
    for (i = 0; i < ndeps; i++) {
        int j, dup = 0;
        for (j = 0; j < n; j++)
            if (!strcmp(e->deps[j], deps[i]))
                dup = 1;
        if (dup)
            continue;
        e->deps[n] = jhp_xstrdup(deps[i]);
        e->dep_mtime[n] = jhp_file_mtime(deps[i]);
        n++;
    }
    e->ndeps = n;
}

void jhp_compile_cache_put(const char *path, int64_t mtime, const char *src, size_t len,
                           char *const *deps, int ndeps)
{
    cache_entry *e;

    if (!g_cache_enabled)
        return;
    jhp_lock();
    e = cache_find(path);
    if (e) {
        int i;
        free(e->src);
        e->src = jhp_strndup(src, len);
        e->src_len = len;
        e->mtime = mtime;
        e->stamp = ++g_cache_stamp;
        for (i = 0; i < e->nsegs; i++)
            free(e->segs[i].path);
        free(e->segs);
        e->segs = NULL;
        e->nsegs = 0;
        cache_set_deps(e, deps, ndeps);
        jhp_unlock();
        return;
    }
    if (g_cache_count >= JHP_CACHE_MAX) {
        uint64_t oldest = (uint64_t)-1;
        cache_entry *c, *victim = NULL, *it, *pv = NULL, *vprev = NULL;
        for (c = g_cache; c; c = c->next) {
            if (c->stamp < oldest) {
                oldest = c->stamp;
                victim = c;
            }
        }
        if (victim) {
            for (it = g_cache; it; pv = it, it = it->next) {
                if (it == victim) {
                    vprev = pv;
                    break;
                }
            }
            if (vprev)
                vprev->next = victim->next;
            else
                g_cache = victim->next;
            cache_free_entry(victim);
            g_cache_count--;
        }
    }
    e = (cache_entry *)calloc(1, sizeof(*e));
    if (!e) {
        jhp_unlock();
        return;
    }
    e->path = jhp_xstrdup(path);
    e->src = jhp_strndup(src, len);
    e->src_len = len;
    e->mtime = mtime;
    e->stamp = ++g_cache_stamp;
    e->next = g_cache;
    g_cache = e;
    g_cache_count++;
    jhp_unlock();
}

void jhp_compile_cache_flush(void)
{
    cache_entry *e = g_cache;
    while (e) {
        cache_entry *n = e->next;
        cache_free_entry(e);
        e = n;
    }
    g_cache = NULL;
    g_cache_count = 0;
}

/* remap a generated line back to the template / included file it came from */
int jhp_compile_map_line(const char *path, int gen_line, char **out_path, int *out_line)
{
    cache_entry *e;
    int best = -1, i;

    if (out_path)
        *out_path = NULL;
    if (out_line)
        *out_line = gen_line;
    jhp_lock();
    e = cache_find(path);
    if (e) {
        for (i = 0; i < e->nsegs; i++) {
            if (e->segs[i].gen_start <= gen_line)
                best = i;
        }
        if (best >= 0 && out_path && out_line) {
            *out_path = jhp_xstrdup(e->segs[best].path);
            *out_line = gen_line - e->segs[best].gen_start + 1;
        }
    }
    jhp_unlock();
    return 0;
}

/* ------------------------------------------------------------------ */
/* compiler state                                                      */
/* ------------------------------------------------------------------ */
typedef struct {
    jhp_request *r;
    jhp_buf     *out;
    char        *err;
    size_t       errlen;
    int          depth;
    int          gen_line;      /* number of '\n' emitted so far */
    jhp_map_seg *segs;
    int          nsegs;
    int          cap;
    char       **included;      /* files already pulled in by *_once */
    int          nincluded;
    int          inc_cap;
} cstate;

static void emit(cstate *cs, const char *s, size_t len)
{
    size_t i;
    jhp_buf_append(cs->out, s, len);
    for (i = 0; i < len; i++) {
        if (s[i] == '\n')
            cs->gen_line++;
    }
}

static void emit_s(cstate *cs, const char *s)
{
    emit(cs, s, strlen(s));
}

static int set_err(cstate *cs, const char *fmt, ...)
{
    va_list ap;
    if (cs->err && cs->errlen) {
        va_start(ap, fmt);
        vsnprintf(cs->err, cs->errlen, fmt, ap);
        va_end(ap);
    }
    return -1;
}

static void add_seg(cstate *cs, const char *path)
{
    if (cs->nsegs + 1 > cs->cap) {
        int ncap = cs->cap ? cs->cap * 2 : 8;
        jhp_map_seg *ns = (jhp_map_seg *)realloc(cs->segs, (size_t)ncap * sizeof(jhp_map_seg));
        if (!ns)
            return;
        cs->segs = ns;
        cs->cap = ncap;
    }
    cs->segs[cs->nsegs].gen_start = cs->gen_line + 1;
    cs->segs[cs->nsegs].path = jhp_xstrdup(path);
    cs->nsegs++;
}

static int already_included(cstate *cs, const char *path)
{
    int i;
    for (i = 0; i < cs->nincluded; i++) {
        if (!strcmp(cs->included[i], path))
            return 1;
    }
    return 0;
}

static void remember_include(cstate *cs, const char *path)
{
    if (cs->nincluded == cs->inc_cap) {
        int ncap = cs->inc_cap ? cs->inc_cap * 2 : 8;
        char **nl = (char **)realloc(cs->included, (size_t)ncap * sizeof(char *));
        if (!nl)
            return;
        cs->included = nl;
        cs->inc_cap = ncap;
    }
    cs->included[cs->nincluded++] = jhp_xstrdup(path);
}

/* ------------------------------------------------------------------ */
/* text escaping                                                       */
/* ------------------------------------------------------------------ */
static void emit_text(cstate *cs, const char *text, size_t len)
{
    size_t i, nl = 0;
    char tmp[8];

    emit_s(cs, "__jhp.write(\"");
    for (i = 0; i < len; i++) {
        unsigned char c = (unsigned char)text[i];
        switch (c) {
        case '\\': emit_s(cs, "\\\\"); break;
        case '"':  emit_s(cs, "\\\""); break;
        case '\n': emit_s(cs, "\\n"); nl++; break;
        case '\r': emit_s(cs, "\\r"); break;
        case '\t': emit_s(cs, "\\t"); break;
        default:
            if (c < 0x20 || c == 0x7f) {
                snprintf(tmp, sizeof(tmp), "\\x%02x", c);
                emit_s(cs, tmp);
            } else if (c < 0x80) {
                emit(cs, (const char *)&c, 1);
            } else {
                uint32_t cp;
                int n = jhp_utf8_decode(text + i, len - i, &cp);
                if (cp == 0xFFFD && n == 1) {
                    snprintf(tmp, sizeof(tmp), "\\x%02x", c);
                    emit_s(cs, tmp);
                } else {
                    emit(cs, text + i, (size_t)n);
                    i += (size_t)n - 1;
                }
            }
        }
    }
    emit_s(cs, "\");");
    while (nl--)
        emit_s(cs, "\n");
}

/* ------------------------------------------------------------------ */
/* scanners                                                            */
/* ------------------------------------------------------------------ */
static const char *find_close(const char *p, const char *end)
{
    char quote = 0;
    while (p < end) {
        if (quote) {
            if (*p == '\\' && p + 1 < end) {
                p += 2;
                continue;
            }
            if (*p == quote)
                quote = 0;
            p++;
            continue;
        }
        if (*p == '\'' || *p == '"' || *p == '`') {
            quote = *p++;
            continue;
        }
        if (p + 1 < end && p[0] == '/' && p[1] == '/') {
            p += 2;
            while (p < end && *p != '\n')
                p++;
            continue;
        }
        if (p + 1 < end && p[0] == '/' && p[1] == '*') {
            p += 2;
            while (p + 1 < end && !(p[0] == '*' && p[1] == '/'))
                p++;
            if (p + 1 < end)
                p += 2;
            continue;
        }
        if (p + 3 < end && p[0] == 'j' && p[1] == 's' && p[2] == '?' && p[3] == '>')
            return p;
        if (p + 1 < end && p[0] == '?' && p[1] == '>')
            return p;
        p++;
    }
    return NULL;
}

/* PHP swallows one newline directly after a closing tag; templates end with
   "js?>\n" almost always, and none of that newline belongs to the output */
static const char *skip_close_newline(const char *p, const char *end)
{
    if (p < end && *p == '\n')
        return p + 1;
    if (p + 1 < end && p[0] == '\r' && p[1] == '\n')
        return p + 2;
    return p;
}

static int is_ident(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           c == '_' || c == '$';
}

static int match_include(const char *p, const char *end, char **path_out,
                         const char **end_out, int *once_out)
{
    const char *q = p, *start;
    size_t idlen, n;
    char quote;

    if (q >= end || !is_ident(*q) || (*q >= '0' && *q <= '9'))
        return 0;
    start = q;
    while (q < end && is_ident(*q))
        q++;
    idlen = (size_t)(q - start);
    if (idlen == 7 && !strncmp(start, "include", 7))
        *once_out = 0;
    else if (idlen == 7 && !strncmp(start, "require", 7))
        *once_out = 0;
    else if (idlen == 12 && !strncmp(start, "include_once", 12))
        *once_out = 1;
    else if (idlen == 12 && !strncmp(start, "require_once", 12))
        *once_out = 1;
    else
        return 0;

    while (q < end && (*q == ' ' || *q == '\t'))
        q++;
    if (q < end && *q == '(') {
        q++;
        while (q < end && (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r'))
            q++;
    }
    if (q >= end || (*q != '\'' && *q != '"'))
        return 0;
    quote = *q++;
    start = q;
    while (q < end && *q != quote) {
        if (*q == '\\' && q + 1 < end)
            q++;
        q++;
    }
    if (q >= end)
        return 0;
    n = (size_t)(q - start);
    *path_out = jhp_strndup(start, n);
    if (!*path_out)
        return 0;
    /* the literal went through convert_php_strings(), so what is left here is
       JS-escaped: "\\\\" means one backslash and "\\\"" one quote */
    {
        char *w = *path_out, *r = *path_out;
        while (*r) {
            if (r[0] == '\\' && (r[1] == '\\' || r[1] == '"' || r[1] == '\'')) {
                *w++ = r[1];
                r += 2;
                continue;
            }
            *w++ = *r++;
        }
        *w = '\0';
    }
    q++;
    while (q < end && (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r'))
        q++;
    if (q < end && *q == ')')
        q++;
    while (q < end && (*q == ' ' || *q == '\t'))
        q++;
    if (q < end && *q == ';')
        q++;
    *end_out = q;
    return 1;
}


/* ---- PHP style "echo expr;" / "print expr;" ------------------------- */
/* Locate the end of a statement: the first ";" outside brackets, strings and
   comments, or the end of the code fragment. */
static size_t stmt_end(const char *code, size_t from, size_t len)
{
    size_t i = from;
    int depth = 0;
    char quote = 0;
    char last = 0;              /* last significant (non blank) character */
    while (i < len) {
        char c = code[i];
        if (quote) {
            if (c == '\\') {
                i += 2;
                continue;
            }
            if (c == quote)
                quote = 0;
            i++;
            continue;
        }
        if (c == '\'' || c == '"' || c == '`') {
            quote = c;
            i++;
            continue;
        }
        if (c == '/' && i + 1 < len && code[i + 1] == '/') {
            while (i < len && code[i] != '\n')
                i++;
            continue;
        }
        if (c == '/' && i + 1 < len && code[i + 1] == '*') {
            i += 2;
            while (i + 1 < len && !(code[i] == '*' && code[i + 1] == '/'))
                i++;
            i += 2;
            continue;
        }
        if (c == '(' || c == '[' || c == '{') {
            depth++;
        } else if (c == ')' || c == ']' || c == '}') {
            if (depth == 0)
                break;
            depth--;
        } else if (c == ';' && depth == 0) {
            return i + 1;
        } else if (c == '\n' && depth == 0) {
            /* "echo \"a\" .\n \"b\";" continues on the next line */
            switch (last) {
            case '.': case ',': case '+': case '-': case '*': case '/':
            case '%': case '=': case '&': case '|': case '?': case ':':
            case '(': case '[': case '{': case '!': case '^':
                i++;
                continue;
            default:
                break;
            }
            break;
        }
        if (c != ' ' && c != '\t' && c != '\r')
            last = c;
        i++;
    }
    return i;
}

/* "__FILE__" / "__DIR__" / "__LINE__" - substituted at compile time */
static void emit_js_string(cstate *cs, const char *v)
{
    const char *p;
    emit_s(cs, "\"");
    for (p = v; *p; p++) {
        if (*p == '\\' || *p == '"') {
            char esc[3] = { '\\', *p, 0 };
            emit_s(cs, esc);
        } else if (*p == '\n') {
            emit_s(cs, "\\n");
        } else if (*p == '\r') {
            emit_s(cs, "\\r");
        } else {
            emit(cs, p, 1);
        }
    }
    emit_s(cs, "\"");
}

static size_t count_nl(const char *s, size_t n)
{
    size_t i, k = 0;
    for (i = 0; i < n; i++)
        if (s[i] == '\n')
            k++;
    return k;
}

static int rewrite_magic(cstate *cs, const char *code, size_t chunk, size_t *pi,
                         size_t len, const char *from, size_t line0)
{
    static const char *const names[] = { "__FILE__", "__DIR__", "__LINE__" };
    size_t i = *pi;
    int k;

    for (k = 0; k < 3; k++) {
        size_t n = strlen(names[k]);
        if (i + n > len || memcmp(code + i, names[k], n) != 0)
            continue;
        if (i + n < len && is_ident(code[i + n]))
            continue;
        emit(cs, code + chunk, i - chunk);
        if (k == 2) {
            char num[32];
            size_t line = line0 + count_nl(code, i);
            snprintf(num, sizeof(num), "%lu", (unsigned long)line);
            emit_s(cs, num);
        } else if (k == 0) {
            emit_js_string(cs, from ? from : "");
        } else {
            char *dir = jhp_path_dirname(from ? from : "");
            emit_js_string(cs, dir ? dir : ".");
            free(dir);
        }
        *pi = i + n;
        return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* PHP string escapes -> JS string escapes                             */
/* ------------------------------------------------------------------ */
/* PHP keeps the backslash of an unrecognized escape ("\s" is two bytes) while
   JS drops it ("\s" is one byte).  Regexes ("/\\d+/") and Windows paths
   ("C:\\dir\\x.jhp") depend on the PHP reading, and PHP's own escapes differ
   in a few more places ("\e" is ESC, "\'./'.'x" keeps the slash, "\u1234" is
   literal), so every '' / "" literal is rewritten once, up front, and the rest
   of the pipeline only ever sees JS-ready text.  Template literals and the
   bodies of comments are copied untouched. */

static int esc_is_hex(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static int esc_hexval(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    return c - 'A' + 10;
}

/* one raw-byte escape ("\xHH" / "\NNN") -> byte; returns bytes consumed or 0 */
static size_t esc_byte_at(const char *p, const char *end, unsigned char *out)
{
    if (p + 1 >= end || p[0] != '\\')
        return 0;
    if (p[1] == 'x') {
        int v = 0, k = 0;
        while (k < 2 && p + 2 + k < end && esc_is_hex(p[2 + k])) {
            v = v * 16 + esc_hexval(p[2 + k]);
            k++;
        }
        if (!k)
            return 0;
        *out = (unsigned char)v;
        return (size_t)(2 + k);
    }
    if (p[1] >= '0' && p[1] <= '7') {
        int v = 0, k = 0;
        while (k < 3 && p + 1 + k < end && p[1 + k] >= '0' && p[1 + k] <= '7') {
            v = v * 8 + (p[1 + k] - '0');
            k++;
        }
        *out = (unsigned char)(v & 0xFF);
        return (size_t)(1 + k);
    }
    return 0;
}

/* emit one code point as JS literal text (control bytes must stay escaped) */
static void esc_emit_cp(jhp_buf *b, unsigned cp)
{
    if (cp == '\n') { jhp_buf_appends(b, "\\n"); return; }
    if (cp == '\r') { jhp_buf_appends(b, "\\r"); return; }
    if (cp == '\t') { jhp_buf_appends(b, "\\t"); return; }
    if (cp == '\\') { jhp_buf_appends(b, "\\\\"); return; }
    if (cp == '"')  { jhp_buf_appends(b, "\\\""); return; }
    if (cp == '\'') { jhp_buf_appends(b, "\\'"); return; }
    if (cp < 0x20 || cp == 0x7f) { jhp_buf_printf(b, "\\x%02x", cp); return; }
    if (cp < 0x80) { jhp_buf_appendc(b, (char)cp); return; }
    if (cp < 0x10000) { jhp_buf_printf(b, "\\u%04x", cp); return; }
    cp -= 0x10000;
    jhp_buf_printf(b, "\\u%04x\\u%04x", 0xD800 + (cp >> 10), 0xDC00 + (cp & 0x3FF));
}

/* PHP's "\xc3\xa9" is two bytes that happen to spell "é"; JS would read them
   as two separate code points (and re-encode each to two UTF-8 bytes), which
   breaks strlen()/substr() on anything written that way.  Decode the whole run
   of byte escapes as UTF-8 and emit the characters, so the byte count matches
   PHP exactly.  A byte run that is not valid UTF-8 cannot be represented in a
   JS string; it becomes U+FFFD (documented limitation). */
static void esc_emit_bytes(jhp_buf *b, const unsigned char *s, size_t n)
{
    size_t i = 0;
    while (i < n) {
        unsigned b0 = s[i], cp;
        if (b0 < 0x80) {
            cp = b0;
            i++;
        } else if ((b0 & 0xE0) == 0xC0 && i + 1 < n && (s[i + 1] & 0xC0) == 0x80) {
            cp = ((b0 & 0x1Fu) << 6) | (s[i + 1] & 0x3Fu);
            i += 2;
        } else if ((b0 & 0xF0) == 0xE0 && i + 2 < n && (s[i + 1] & 0xC0) == 0x80 &&
                   (s[i + 2] & 0xC0) == 0x80) {
            cp = ((b0 & 0x0Fu) << 12) | ((s[i + 1] & 0x3Fu) << 6) | (s[i + 2] & 0x3Fu);
            i += 3;
        } else if ((b0 & 0xF8) == 0xF0 && i + 3 < n && (s[i + 1] & 0xC0) == 0x80 &&
                   (s[i + 2] & 0xC0) == 0x80 && (s[i + 3] & 0xC0) == 0x80) {
            cp = ((b0 & 0x07u) << 18) | ((s[i + 1] & 0x3Fu) << 12) |
                 ((s[i + 2] & 0x3Fu) << 6) | (s[i + 3] & 0x3Fu);
            i += 4;
        } else {
            cp = 0xFFFD;
            i++;
        }
        esc_emit_cp(b, cp);
    }
}

/* rewrite one literal, quote included; p points at the opening quote and
   *pend is set past the closing one */
static void esc_literal(jhp_buf *b, const char *p, const char *end, const char **pend)
{
    char q = *p++;
    int dq = (q == '"');

    jhp_buf_appendc(b, q);
    while (p < end && *p != q) {
        char c = *p;
        char nx;
        if (c != '\\') {
            jhp_buf_appendc(b, c);
            p++;
            continue;
        }
        if (p + 1 >= end) {          /* dangling backslash: keep it literal */
            jhp_buf_appendc(b, '\\');
            jhp_buf_appendc(b, '\\');
            p++;
            continue;
        }
        nx = p[1];
        if (!dq) {
            /* single quotes: only \\ and \' are escapes in PHP */
            if (nx == '\\' || nx == '\'') {
                jhp_buf_appendc(b, '\\');
                jhp_buf_appendc(b, nx);
            } else {
                jhp_buf_appendc(b, '\\');
                jhp_buf_appendc(b, '\\');
                jhp_buf_appendc(b, nx);
            }
            p += 2;
            continue;
        }
        switch (nx) {
        case '\\': case '"': case '$':
        case 'n': case 'r': case 't': case 'v': case 'f':
            /* same meaning on both sides */
            jhp_buf_appendc(b, '\\');
            jhp_buf_appendc(b, nx);
            p += 2;
            continue;
        case 'e':                    /* PHP ESC, JS would produce "e" */
            jhp_buf_appends(b, "\\u001b");
            p += 2;
            continue;
        case 'x':
        default:
            if (nx == 'x' || (nx >= '0' && nx <= '7')) {
                unsigned char run[64];
                size_t rn = 0, used;
                unsigned char byte;
                int any = 0;
                while ((used = esc_byte_at(p, end, &byte)) != 0) {
                    any = 1;
                    if (rn == sizeof run) {
                        esc_emit_bytes(b, run, rn);
                        rn = 0;
                    }
                    run[rn++] = byte;
                    p += used;
                }
                if (rn)
                    esc_emit_bytes(b, run, rn);
                if (!any) {                   /* "\x" without any hex digit */
                    jhp_buf_appends(b, "\\\\x");
                    p += 2;
                }
                continue;
            }
            if (nx == 'u') {
                if (p + 2 < end && p[2] == '{') {
                    const char *close = memchr(p + 3, '}', (size_t)(end - (p + 3)));
                    if (close) {
                        jhp_buf_append(b, p, (size_t)(close - p) + 1);
                        p = close + 1;
                        continue;
                    }
                }
                jhp_buf_appends(b, "\\\\u");   /* PHP has no \uHHHH escape */
                p += 2;
                continue;
            }
            /* unknown escape: PHP keeps the backslash, so escape it for JS */
            jhp_buf_appendc(b, '\\');
            jhp_buf_appendc(b, '\\');
            jhp_buf_appendc(b, nx);
            p += 2;
            continue;
        }
    }
    if (p < end) {                   /* closing quote */
        jhp_buf_appendc(b, q);
        p++;
    } else {
        jhp_buf_appendc(b, q);       /* unterminated: let the JS parser complain */
    }
    *pend = p;
}

/* A JS regex literal can contain quotes, braces and slashes, so both the
   string rewriter and the top-level declaration scan have to step over it.
   "/" only starts a regex where an expression may begin - the usual
   highlighter heuristic. */
static int regex_starts_here(char prev)
{
    switch (prev) {
    case 0: case '(': case ',': case '=': case ':': case '[': case '!': case '&':
    case '|': case '?': case '{': case '}': case ';': case '+': case '-': case '*':
    case '%': case '~': case '^': case '<': case '>':
        return 1;
    default:
        return 0;
    }
}

/* index past the regex literal that starts at i, or 0 when it is not one */
static size_t skip_regex(const char *s, size_t i, size_t len)
{
    size_t j = i + 1;
    int in_class = 0;

    while (j < len) {
        char c = s[j];
        if (c == '\\') {
            j += 2;
            continue;
        }
        if (c == '\n')
            return 0;                 /* a regex cannot span lines: it was "/" */
        if (c == '[') { in_class = 1; j++; continue; }
        if (c == ']') { in_class = 0; j++; continue; }
        if (c == '/' && !in_class) { j++; break; }
        j++;
    }
    while (j < len && ((s[j] >= 'a' && s[j] <= 'z') || (s[j] >= 'A' && s[j] <= 'Z')))
        j++;
    return j;
}

/* returns a malloc'ed copy of code[0..len) with every non-template literal
   rewritten; NULL only when out of memory */
static char *convert_php_strings(const char *code, size_t len, size_t *outlen)
{
    jhp_buf b;
    size_t i = 0;
    char prev = 0;

    jhp_buf_init(&b);
    while (i < len) {
        char c = code[i];

        if (c == '"' || c == '\'') {
            const char *pend = code + len;
            esc_literal(&b, code + i, code + len, &pend);
            i = (size_t)(pend - code);
            continue;
        }
        if (c == '`') {              /* template literal: hands off */
            size_t j = i + 1;
            while (j < len) {
                if (code[j] == '\\') {
                    j += 2;
                    continue;
                }
                if (code[j] == '`') {
                    j++;
                    break;
                }
                j++;
            }
            jhp_buf_append(&b, code + i, j - i);
            i = j;
            continue;
        }
        if (c == '/' && i + 1 < len && code[i + 1] == '/') {
            size_t j = i;
            while (j < len && code[j] != '\n')
                j++;
            jhp_buf_append(&b, code + i, j - i);
            i = j;
            continue;
        }
        if (c == '/' && i + 1 < len && code[i + 1] == '*') {
            size_t j = i + 2;
            while (j + 1 < len && !(code[j] == '*' && code[j + 1] == '/'))
                j++;
            j = (j + 1 < len) ? j + 2 : len;
            jhp_buf_append(&b, code + i, j - i);
            i = j;
            continue;
        }
        if (c == '/' && i + 1 < len && code[i + 1] != '/' && code[i + 1] != '*' &&
            regex_starts_here(prev)) {
            size_t j = skip_regex(code, i, len);
            if (j > i) {
                jhp_buf_append(&b, code + i, j - i);
                i = j;
                prev = ')';             /* a regex literal is a value */
                continue;
            }
        }
        jhp_buf_appendc(&b, c);
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r')
            prev = c;
        i++;
    }
    if (b.failed) {
        jhp_buf_free(&b);
        return NULL;
    }
    return jhp_buf_steal(&b, outlen);
}

static int compile_code_raw(cstate *cs, const char *code, size_t len, const char *from,
                            size_t line0);

static int compile_code(cstate *cs, const char *code, size_t len, const char *from,
                        size_t line0)
{
    char *conv;
    size_t convlen = 0;
    int rc;

    if (!memchr(code, '"', len) && !memchr(code, '\'', len))
        return compile_code_raw(cs, code, len, from, line0);

    conv = convert_php_strings(code, len, &convlen);
    if (!conv)
        return set_err(cs, "out of memory while rewriting string literals");
    rc = compile_code_raw(cs, conv, convlen, from, line0);
    free(conv);
    return rc;
}

static int rewrite_func_args(cstate *cs, const char *code, size_t chunk, size_t *pi,
                             size_t len);
static int rewrite_compact(cstate *cs, const char *code, size_t chunk, size_t *pi,
                           size_t len);
static int compile_file(cstate *cs, const char *path, int is_root);
static char *resolve_include(jhp_request *r, const char *from, const char *inc);

/* fold "__DIR__ + '/x.jhp'" / "'a' + 'b'" into a plain string; NULL if the
   expression is not a compile-time constant */
static char *fold_string_expr(const char *s, size_t len, const char *from)
{
    jhp_buf b;
    size_t i = 0;
    int any = 0;

    jhp_buf_init(&b);
    while (i < len) {
        char c = s[i];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '(' || c == ')' || c == '+') {
            i++;
            continue;
        }
        if (c == '\'' || c == '"') {
            char q = c;
            i++;
            while (i < len && s[i] != q) {
                if (s[i] == '\\' && i + 1 < len) {
                    char e = s[i + 1];
                    if (e == 'n') jhp_buf_append(&b, "\n", 1);
                    else if (e == 't') jhp_buf_append(&b, "\t", 1);
                    else if (e == 'r') jhp_buf_append(&b, "\r", 1);
                    else jhp_buf_append(&b, &e, 1);
                    i += 2;
                    continue;
                }
                jhp_buf_append(&b, s + i, 1);
                i++;
            }
            if (i >= len) { jhp_buf_free(&b); return NULL; }
            i++;
            any = 1;
            continue;
        }
        if (is_ident(c) && !(c >= '0' && c <= '9')) {
            size_t st = i, n;
            while (i < len && is_ident(s[i]))
                i++;
            n = i - st;
            if (n == 8 && !strncmp(s + st, "__FILE__", 8)) {
                const char *f = from ? from : "";
                jhp_buf_appends(&b, f);
                any = 1;
            } else if (n == 7 && !strncmp(s + st, "__DIR__", 7)) {
                char *d = jhp_path_dirname(from ? from : "");
                jhp_buf_appends(&b, d ? d : ".");
                free(d);
                any = 1;
            } else {
                jhp_buf_free(&b);
                return NULL;
            }
            continue;
        }
        jhp_buf_free(&b);
        return NULL;
    }
    if (!any) {
        jhp_buf_free(&b);
        return NULL;
    }
    jhp_buf_appends(&b, "");
    return b.data;
}

/* include <expression>;  ->  __jhp.include(<expression>);
   literal paths are inlined at compile time, computed ones run at runtime */
/* func_get_args()/func_num_args()/func_get_arg(n) need the *caller's*
   argument vector, which a JS helper function cannot see, so they are
   expanded textually into the `arguments` of the enclosing function. */
/* compact('a', 'b') only makes sense if we know the caller's locals, so a call
   whose arguments are all string literals is turned into an object literal
   referencing those variables directly. */
static int rewrite_compact(cstate *cs, const char *code, size_t chunk, size_t *pi, size_t len)
{
    size_t i = *pi, k;
    char name[64][64];
    int count = 0, t;

    if (i + 8 > len || strncmp(code + i, "compact(", 8) != 0)
        return 0;
    k = i + 8;
    for (;;) {
        while (k < len && (code[k] == ' ' || code[k] == '\t' || code[k] == '\n' || code[k] == '\r'))
            k++;
        if (k >= len || (code[k] != '\'' && code[k] != '"'))
            return 0;
        {
            char q = code[k];
            size_t st, n;
            k++;
            st = k;
            while (k < len && code[k] != q)
                k++;
            if (k >= len)
                return 0;
            n = k - st;
            if (n == 0 || n >= 64 || count >= 64)
                return 0;
            for (t = 0; t < (int)n; t++) {
                char c = code[st + t];
                if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' ||
                      (t > 0 && c >= '0' && c <= '9')))
                    return 0;
            }
            memcpy(name[count], code + st, n);
            name[count][n] = '\0';
            count++;
            k++;
        }
        while (k < len && (code[k] == ' ' || code[k] == '\t' || code[k] == '\n' || code[k] == '\r'))
            k++;
        if (k < len && code[k] == ',') {
            k++;
            continue;
        }
        if (k < len && code[k] == ')')
            break;
        return 0;
    }
    if (i > chunk)
        emit(cs, code + chunk, i - chunk);
    emit_s(cs, "__jhp_compact({");
    for (t = 0; t < count; t++) {
        if (t)
            emit_s(cs, ",");
        emit_s(cs, name[t]);
        emit_s(cs, ": typeof ");
        emit_s(cs, name[t]);
        emit_s(cs, "===\"undefined\"?undefined:");
        emit_s(cs, name[t]);
    }
    emit_s(cs, "})");
    *pi = k + 1;
    return 1;
}

static int rewrite_func_args(cstate *cs, const char *code, size_t chunk, size_t *pi, size_t len)
{
    size_t i = *pi, k;

    /* longest name first: "func_get_arg(" would otherwise shadow the
       two zero-argument forms */
    if (i + 12 <= len && strncmp(code + i, "func_get_arg", 12) == 0) {
        k = i + 12;
        while (k < len && (code[k] == ' ' || code[k] == '\t'))
            k++;
        if (k < len && code[k] == '(') {
            if (k + 1 < len && code[k + 1] == ')') {
                if (i + 13 <= len && strncmp(code + i, "func_get_arg", 12) == 0 &&
                    code[i + 12] == 's') {
                    /* func_get_args() */
                } else {
                    return 0;       /* de-generate call, hand back to user */
                }
            }
            if (i > chunk)
                emit(cs, code + chunk, i - chunk);
            emit_s(cs, "__jhp_arg(typeof arguments===\"undefined\"?null:arguments,");
            *pi = k + 1;
            return 1;
        }
    }
    if (i + 13 <= len && strncmp(code + i, "func_get_args", 13) == 0) {
        k = i + 13;
        while (k < len && (code[k] == ' ' || code[k] == '\t'))
            k++;
        if (k + 1 < len && code[k] == '(' && code[k + 1] == ')') {
            if (i > chunk)
                emit(cs, code + chunk, i - chunk);
            emit_s(cs, "__jhp_args(typeof arguments===\"undefined\"?null:arguments)");
            *pi = k + 2;
            return 1;
        }
    }
    if (i + 14 <= len && strncmp(code + i, "func_num_args", 13) == 0) {
        k = i + 13;
        while (k < len && (code[k] == ' ' || code[k] == '\t'))
            k++;
        if (k + 1 < len && code[k] == '(' && code[k + 1] == ')') {
            if (i > chunk)
                emit(cs, code + chunk, i - chunk);
            emit_s(cs, "__jhp_nargs(typeof arguments===\"undefined\"?null:arguments)");
            *pi = k + 2;
            return 1;
        }
    }
    return 0;
}

static int rewrite_dyn_include(cstate *cs, const char *code, size_t chunk, size_t *pi,
                               size_t len, const char *from, size_t line0)
{
    size_t i = *pi, j;
    int once = 0, paren = 0;
    size_t e, expr_end;

    /* longer names first: "require" is a prefix of "require_once" */
    if (i + 12 <= len && !strncmp(code + i, "include_once", 12))
        once = 1;
    else if (i + 12 <= len && !strncmp(code + i, "require_once", 12))
        once = 1;
    else if (i + 7 <= len && !strncmp(code + i, "include", 7))
        once = 0;
    else if (i + 7 <= len && !strncmp(code + i, "require", 7))
        once = 0;
    else
        return 0;
    j = i + (once ? 12 : 7);
    if (j < len && is_ident(code[j]))
        return 0;
    while (j < len && (code[j] == ' ' || code[j] == '\t'))
        j++;
    if (j < len && code[j] == '(') {
        paren = 1;
        j++;
        while (j < len && (code[j] == ' ' || code[j] == '\t'))
            j++;
    }
    if (j < len && (code[j] == '\'' || code[j] == '"'))
        return 0;                       /* literal: compile-time inlining wins */
    e = stmt_end(code, j, len);
    expr_end = e;
    if (expr_end > j && code[expr_end - 1] == ';')
        expr_end--;
    while (expr_end > j && (code[expr_end - 1] == ' ' || code[expr_end - 1] == '\n' ||
                            code[expr_end - 1] == '\r' || code[expr_end - 1] == '\t'))
        expr_end--;
    if (paren && expr_end > j && code[expr_end - 1] == ')')
        expr_end--;
    if (expr_end <= j) {
        set_err(cs, "%s: empty include path", from ? from : "?");
        return -1;
    }
    {
        char *folded = fold_string_expr(code + j, expr_end - j, from);
        if (folded) {
            char *full = resolve_include(cs->r, from, folded);
            if (full && jhp_path_is_file(full)) {
                if (!(once && already_included(cs, full))) {
                    emit(cs, code + chunk, i - chunk);
                    if (cs->depth >= JHP_MAX_INCLUDE_DEPTH) {
                        set_err(cs, "%s: include nesting too deep", from ? from : "?");
                        free(folded);
                        free(full);
                        return -1;
                    }
                    remember_include(cs, full);
                    cs->depth++;
                    add_seg(cs, full);
                    if (compile_file(cs, full, 0) != 0) {
                        cs->depth--;
                        free(folded);
                        free(full);
                        return -1;
                    }
                    cs->depth--;
                }
                free(folded);
                free(full);
                *pi = e;
                return 1;
            }
            free(full);
            free(folded);
        }
    }
    emit(cs, code + chunk, i - chunk);
    emit_s(cs, once ? "__jhp.includeOnce(" : "__jhp.include(");
    if (compile_code(cs, code + j, expr_end - j, from,
                     line0 + count_nl(code, j)) != 0)
        return -1;
    emit_s(cs, ");");
    *pi = e;
    return 1;
}

/* "exit;" / "die;" without parentheses, as PHP allows */
static int rewrite_bare_exit(cstate *cs, const char *code, size_t chunk, size_t *pi, size_t len)
{
    size_t i = *pi, n = 0;
    size_t k;

    if (i + 4 <= len && !strncmp(code + i, "exit", 4))
        n = 4;
    else if (i + 3 <= len && !strncmp(code + i, "die", 3))
        n = 3;
    else
        return 0;
    k = i + n;
    while (k < len && (code[k] == ' ' || code[k] == '\t' || code[k] == '\r'))
        k++;
    if (k < len && code[k] != ';' && code[k] != '\n')
        return 0;
    if (k > 0) {
        size_t b = i;
        while (b > 0 && (code[b - 1] == ' ' || code[b - 1] == '\t'))
            b--;
        if (b > 0 && code[b - 1] != ';' && code[b - 1] != '{' && code[b - 1] != '}' &&
            code[b - 1] != '\n')
            return 0;
    }
    if (i > chunk)
        emit(cs, code + chunk, i - chunk);
    emit_s(cs, n == 4 ? "exit()" : "die()");
    *pi = i + n;
    return 1;
}

/* "echo a, b;" -> "echo(a, b);" - only when echo behaves like a statement. */
static int rewrite_echo(cstate *cs, const char *code, size_t chunk, size_t *pi, size_t len,
                        const char *from, size_t line0)
{
    size_t i = *pi;
    size_t nlen = 0;
    size_t start, e;

    if (i + 4 <= len && !strncmp(code + i, "echo", 4))
        nlen = 4;
    else if (i + 5 <= len && !strncmp(code + i, "print", 5))
        nlen = 5;
    else
        return 0;

    /* must be at a statement boundary and must not be a call "echo("  */
    {
        size_t k = i;
        while (k > 0 && (code[k - 1] == ' ' || code[k - 1] == '\t' || code[k - 1] == '\r'))
            k--;
        if (k > 0) {
            char prev = code[k - 1];
            int ok = (prev == ';' || prev == '{' || prev == '}' || prev == '\n' || prev == ':');
            /* "if (c) echo ..." / "while (c) echo ..." / "for (;;) echo ..." */
            if (!ok && prev == ')')
                ok = 1;
            /* "else echo ..." / "do echo ..." */
            if (!ok && k >= 4 && !strncmp(code + k - 4, "else", 4))
                ok = 1;
            if (!ok && k >= 2 && !strncmp(code + k - 2, "do", 2))
                ok = 1;
            if (!ok)
                return 0;
        }
    }
    start = i + nlen;
    /* "print_r(...)", "printf(...)", "echoed" are identifiers, not keywords */
    if (start < len && is_ident(code[start]))
        return 0;
    while (start < len && (code[start] == ' ' || code[start] == '\t'))
        start++;
    if (start >= len || code[start] == '(' || code[start] == '.' || code[start] == '=')
        return 0;
    if (code[start] == '+' && start + 1 < len && code[start + 1] == '+')
        return 0;

    e = stmt_end(code, start, len);
    {
        size_t body_end = e;
        while (body_end > start && (code[body_end - 1] == ';' || code[body_end - 1] == '\n' ||
                                    code[body_end - 1] == ' ' || code[body_end - 1] == '\t'))
            body_end--;
        if (i > chunk)
            emit(cs, code + chunk, i - chunk);
        emit_s(cs, "echo(");
        if (compile_code(cs, code + start, body_end - start, from,
                         line0 + count_nl(code, start)) != 0)
            return -1;
        emit_s(cs, ");");
        if (e > body_end && code[e - 1] == '\n')
            emit_s(cs, "\n");
    }
    *pi = e;
    return 1;
}

/* does this code fragment end in a way that accepts another statement? */
static int code_wants_sep(const char *code, size_t len)
{
    size_t i = len;
    while (i > 0) {
        char c = code[i - 1];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
            i--;
        else
            break;
    }
    if (i == 0)
        return 0;
    switch (code[i - 1]) {
    case ';': case '}': case '{': return 0;
    default: return 1;
    }
}

/* a trailing "// comment" would swallow a separator appended on the same line */
static int code_ends_in_line_comment(const char *code, size_t len)
{
    size_t i = len, line_start = 0, j;
    char quote = 0;

    while (i > 0 && code[i - 1] != '\n')
        i--;
    line_start = i;
    for (j = line_start; j + 1 < len; j++) {
        char c = code[j];
        if (quote) {
            if (c == '\\') {
                j++;
                continue;
            }
            if (c == quote)
                quote = 0;
            continue;
        }
        if (c == '\'' || c == '"' || c == '`') {
            quote = c;
            continue;
        }
        if (c == '/' && code[j + 1] == '/')
            return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* include resolution                                                  */
/* ------------------------------------------------------------------ */
static char *resolve_include(jhp_request *r, const char *from, const char *inc)
{
    char *candidate;

    if (jhp_path_is_abs(inc)) {
        if (jhp_path_is_file(inc))
            return jhp_path_normalize(inc);
        return NULL;
    }
    {
        char *dir = jhp_path_dirname(from);
        candidate = jhp_path_join(dir, inc);
        free(dir);
        if (candidate && jhp_path_is_file(candidate)) {
            char *norm = jhp_path_normalize(candidate);
            free(candidate);
            return norm;
        }
        free(candidate);
    }
    {
        const char *ip = jhp_ini_get("jhp.include_path", ".");
        char *copy = jhp_xstrdup(ip), *tok = copy;
        char sep = ';';
#ifndef _WIN32
        sep = ':';
#endif
        while (tok && *tok) {
            char *next = strchr(tok, sep);
            if (next)
                *next++ = '\0';
            if (*tok) {
                candidate = jhp_path_join(tok, inc);
                if (candidate && jhp_path_is_file(candidate)) {
                    char *norm = jhp_path_normalize(candidate);
                    free(candidate);
                    free(copy);
                    return norm;
                }
                free(candidate);
            }
            tok = next;
        }
        free(copy);
    }
    (void)r;
    return NULL;
}

/* ------------------------------------------------------------------ */
/* The program is wrapped in "(function(){ ... })()" so a template-level
   `return` works like PHP's.  The downside is that its `function f(){}`
   declarations stay local, which breaks PHP's name-based callbacks
   (call_user_func('f'), array_map('f', ...), function_exists('f')).  Find the
   declarations that sit at the wrapper's top level and hand their names to the
   runtime, which keeps them in a per-request registry. */
static void collect_top_functions(const char *js, size_t len, jhp_buf *names)
{
    size_t i = 12;                       /* past "(function(){" */
    int depth = 0;
    char prev = 0;

    while (i < len) {
        char c = js[i];
        if (c == '"' || c == '\'' || c == '`') {
            char q = c;
            i++;
            while (i < len) {
                if (js[i] == '\\') {
                    i += 2;
                    continue;
                }
                if (js[i] == q) {
                    i++;
                    break;
                }
                i++;
            }
            continue;
        }
        if (c == '/' && i + 1 < len && js[i + 1] == '/') {
            while (i < len && js[i] != '\n')
                i++;
            continue;
        }
        if (c == '/' && i + 1 < len && js[i + 1] == '*') {
            i += 2;
            while (i + 1 < len && !(js[i] == '*' && js[i + 1] == '/'))
                i++;
            i += 2;
            continue;
        }
        if (c == '/' && i + 1 < len && js[i + 1] != '/' && js[i + 1] != '*' &&
            regex_starts_here(prev)) {
            size_t j = skip_regex(js, i, len);
            if (j > i) {
                i = j;
                prev = ')';
                continue;
            }
        }
        if (c == '{') {
            depth++;
            i++;
            prev = c;
            continue;
        }
        if (c == '}') {
            if (depth > 0)
                depth--;
            i++;
            prev = c;
            continue;
        }
        if (depth == 0 && c == 'f' && i + 9 <= len && !strncmp(js + i, "function", 8) &&
            (i == 0 || (!is_ident(js[i - 1]) && js[i - 1] != '.')) &&
            (js[i + 8] == ' ' || js[i + 8] == '\t' || js[i + 8] == '\n')) {
            size_t j = i + 8, nst, nen;
            while (j < len && (js[j] == ' ' || js[j] == '\t'))
                j++;
            nst = j;
            while (j < len && is_ident(js[j]) && !(js[j] >= '0' && js[j] <= '9'))
                j++;
            nen = j;
            while (j < len && (js[j] == ' ' || js[j] == '\t'))
                j++;
            if (nen > nst && j < len && js[j] == '(') {
                if (names->len)
                    jhp_buf_appends(names, ",");
                jhp_buf_appends(names, "\"");
                jhp_buf_append(names, js + nst, nen - nst);
                jhp_buf_appends(names, "\":");
                jhp_buf_append(names, js + nst, nen - nst);
            }
            i = j;
            prev = 'n';
            continue;
        }
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r')
            prev = c;
        i++;
    }
}

/* compile one file                                                    */
/* ------------------------------------------------------------------ */
static int compile_file(cstate *cs, const char *path, int is_root);

static int compile_code_raw(cstate *cs, const char *code, size_t len, const char *from,
                            size_t line0)
{
    size_t i = 0, chunk = 0;
    const char *end = code + len;

    while (i < len) {
        char c = code[i];

        /* strings and comments are opaque */
        if (c == '"' || c == '\'' || c == '`') {
            char q = c;
            i++;
            while (i < len) {
                if (code[i] == '\\') {
                    i += 2;
                    continue;
                }
                if (code[i] == q) {
                    i++;
                    break;
                }
                i++;
            }
            continue;
        }
        if (c == '/' && i + 1 < len && code[i + 1] == '/') {
            while (i < len && code[i] != '\n')
                i++;
            continue;
        }
        if (c == '/' && i + 1 < len && code[i + 1] == '*') {
            i += 2;
            while (i + 1 < len && !(code[i] == '*' && code[i + 1] == '/'))
                i++;
            i += 2;
            continue;
        }

        if (is_ident(c) && !(c >= '0' && c <= '9') &&
            (i == 0 || (!is_ident(code[i - 1]) && code[i - 1] != '.'))) {
            char *inc = NULL;
            const char *iend = NULL;
            int once = 0;

            /* every rewrite returns -1 on error, 0 when it did not apply and
               1 when it consumed something: -1 must not be mistaken for
               "rewritten", or the scanner spins on the same character forever */
            {
                int rr = rewrite_magic(cs, code, chunk, &i, len, from, line0);
                if (rr < 0)
                    return -1;
                if (rr > 0) {
                    chunk = i;
                    continue;
                }
            }
            {
                int rr = rewrite_bare_exit(cs, code, chunk, &i, len);
                if (rr < 0)
                    return -1;
                if (rr == 0)
                    rr = rewrite_echo(cs, code, chunk, &i, len, from, line0);
                if (rr < 0)
                    return -1;
                if (rr > 0) {
                    chunk = i;
                    continue;
                }
            }
            {
                int rr = rewrite_compact(cs, code, chunk, &i, len);
                if (rr < 0)
                    return -1;
                if (rr > 0) {
                    chunk = i;
                    continue;
                }
            }
            {
                int rr = rewrite_func_args(cs, code, chunk, &i, len);
                if (rr < 0)
                    return -1;
                if (rr > 0) {
                    chunk = i;
                    continue;
                }
            }
            {
                int dyn = rewrite_dyn_include(cs, code, chunk, &i, len, from, line0);
                if (dyn != 0) {
                    if (dyn < 0)
                        return -1;
                    chunk = i;
                    continue;
                }
            }
            if (match_include(code + i, end, &inc, &iend, &once)) {
                char *full = resolve_include(cs->r, from, inc);
                if (!full) {
                    set_err(cs, "%s: included file not found: \"%s\"", from, inc);
                    free(inc);
                    return -1;
                }
                if (once && already_included(cs, full)) {
                    free(inc);
                    free(full);
                    i = (size_t)(iend - code);
                    chunk = i;
                    continue;
                }
                emit(cs, code + chunk, i - chunk);
                if (cs->depth >= JHP_MAX_INCLUDE_DEPTH) {
                    set_err(cs, "%s: include nesting too deep", from);
                    free(inc);
                    free(full);
                    return -1;
                }
                remember_include(cs, full);
                cs->depth++;
                add_seg(cs, full);
                if (compile_file(cs, full, 0) != 0) {
                    free(inc);
                    free(full);
                    return -1;
                }
                cs->depth--;
                i = (size_t)(iend - code);
                chunk = i;
                free(inc);
                free(full);
                continue;
            }
            while (i < len && is_ident(code[i]))
                i++;
            continue;
        }
        i++;
    }
    emit(cs, code + chunk, len - chunk);
    return 0;
}

static int compile_file(cstate *cs, const char *path, int is_root)
{
    size_t flen = 0;
    char *src;
    const char *p, *end;
    int64_t mtime;

    if (cs->depth > JHP_MAX_INCLUDE_DEPTH)
        return set_err(cs, "include nesting too deep at %s", path);

    if (is_root) {
        size_t clen = 0;
        char *cached;
        mtime = jhp_file_mtime(path);
        cached = jhp_compile_cache_get(path, mtime, &clen);
        if (cached) {
            emit(cs, cached, clen);
            free(cached);
            return 0;
        }
    }

    src = jhp_read_file(path, &flen);
    if (!src)
        return set_err(cs, "cannot read template: %s", path);
    mtime = jhp_file_mtime(path);

    if (is_root) {
        emit_s(cs, "(function(){");
        add_seg(cs, path);          /* line 1 of the main template maps here */
    }

    p = src;
    end = src + flen;
    if (flen >= 3 && (unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB &&
        (unsigned char)p[2] == 0xBF)
        p += 3;

    while (p < end) {
        const char *open = NULL, *q = p;

        while (q + 1 < end) {
            if (q[0] == '<' && q[1] == '?') {
                open = q;
                break;
            }
            q++;
        }
        if (!open) {
            emit_text(cs, p, (size_t)(end - p));
            break;
        }
        if (open > p)
            emit_text(cs, p, (size_t)(open - p));

        q = open + 2;
        if (q + 1 < end && q[0] == 'j' && q[1] == 's' &&
            (q + 2 >= end || !is_ident(q[2]))) {
            q += 2;
            if (q < end && *q == '=') {
                const char *close = find_close(q + 1, end);
                int truncated = 0;
                if (!close) { close = end; truncated = 1; }   /* EOF closes it */
                emit_s(cs, "__jhp.write(String(");
                emit(cs, q + 1, (size_t)(close - (q + 1)));
                emit_s(cs, "));");
                p = close;
                if (!truncated) {
                    p += (p + 3 < end && p[0] == 'j' && p[1] == 's' && p[2] == '?' && p[3] == '>') ? 4 : 2;
                    p = skip_close_newline(p, end);
                }
                emit_s(cs, "\n");
                continue;
            }
        } else if (q < end && *q == '=') {
            const char *close = find_close(q + 1, end);
            int truncated = 0;
            if (!close) { close = end; truncated = 1; }
            emit_s(cs, "__jhp.write(String(");
            emit(cs, q + 1, (size_t)(close - (q + 1)));
            emit_s(cs, "));");
            if (truncated) { p = end; continue; }
            p = skip_close_newline(close + 2, end);
            emit_s(cs, "\n");
            continue;
        } else {
            emit_text(cs, open, 2);
            p = open + 2;
            continue;
        }

        {
            const char *close = find_close(q, end);
            const char *code;
            size_t clen;
            int truncated = 0;
            if (!close) { close = end; truncated = 1; }   /* PHP also accepts EOF */
            code = q;
            clen = (size_t)(close - q);
            if (compile_code(cs, code, clen, path,
                             1 + count_nl(src, (size_t)(code - src))) != 0)
                goto fail;
            if (code_ends_in_line_comment(code, clen))
                emit_s(cs, "\n");
            else if (code_wants_sep(code, clen))
                emit_s(cs, ";");
            p = close;
            if (!truncated) {
                p += (p + 3 < end && p[0] == 'j' && p[1] == 's' && p[2] == '?' && p[3] == '>') ? 4 : 2;
                p = skip_close_newline(p, end);
            }
        }
    }

    if (is_root) {
        jhp_buf names;
        jhp_buf_init(&names);
        collect_top_functions(cs->out->data ? cs->out->data : "", cs->out->len, &names);
        emit_s(cs, "\n})();\n");
        if (names.len) {
            /* publish right after "(function(){" - JS hoists the declarations,
               so they resolve there, and a template can test
               function_exists('f') before the definition like PHP does.  No
               newline is added, so source line numbers stay intact. */
            jhp_buf fin;
            jhp_buf_init(&fin);
            jhp_buf_append(&fin, cs->out->data, 12);
            jhp_buf_appends(&fin, "__jhp_publish({");
            jhp_buf_append(&fin, names.data, names.len);
            jhp_buf_appends(&fin, "});");
            jhp_buf_append(&fin, cs->out->data + 12, cs->out->len - 12);
            jhp_buf_free(cs->out);
            *cs->out = fin;
        }
        jhp_buf_free(&names);
        jhp_compile_cache_put(path, mtime, cs->out->data ? cs->out->data : "", cs->out->len,
                              cs->included, cs->nincluded);
    }
    free(src);
    return 0;

fail:
    free(src);
    return -1;
}

/* compile a bare code fragment (jhp -r, eval_string); includes are resolved
   relative to "origin" and "echo x;" style statements keep working */
int jhp_compile_snippet(jhp_request *r, const char *code, size_t len, const char *origin,
                        jhp_buf *out, char *err, size_t errlen)
{
    cstate cs;
    int rc;

    memset(&cs, 0, sizeof(cs));
    cs.r = r;
    cs.out = out;
    cs.err = err;
    cs.errlen = errlen;

    jhp_buf_append(out, "(function(){", 12);
    rc = compile_code(&cs, code, len, origin ? origin : "snippet", 1);
    if (rc == 0)
        jhp_buf_append(out, "\n})();", 6);

    {
        int i;
        for (i = 0; i < cs.nsegs; i++)
            free(cs.segs[i].path);
        free(cs.segs);
        for (i = 0; i < cs.nincluded; i++)
            free(cs.included[i]);
        free(cs.included);
    }
    return rc;
}

int jhp_compile_template(jhp_request *r, const char *path, jhp_buf *out, char *err,
                         size_t errlen)
{
    cstate cs;
    int rc, i;

    memset(&cs, 0, sizeof(cs));
    cs.r = r;
    cs.out = out;
    cs.err = err;
    cs.errlen = errlen;

    rc = compile_file(&cs, path, 1);

    if (rc == 0 && cs.nsegs > 0) {
        cache_entry *e;
        jhp_lock();
        e = cache_find(path);
        if (e) {
            for (i = 0; i < e->nsegs; i++)
                free(e->segs[i].path);
            free(e->segs);
            e->segs = cs.segs;
            e->nsegs = cs.nsegs;
            cs.segs = NULL;
            cs.nsegs = 0;
        }
        jhp_unlock();
    }
    for (i = 0; i < cs.nsegs; i++)
        free(cs.segs[i].path);
    free(cs.segs);
    for (i = 0; i < cs.nincluded; i++)
        free(cs.included[i]);
    free(cs.included);
    return rc;
}
