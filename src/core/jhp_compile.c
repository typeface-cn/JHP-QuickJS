/*
 * jhp_compile.c - turns a .jhp template into JavaScript source.
 *
 * A template is a sequence of literal text and "<?js ... js?>" / "<?= ... ?>"
 * blocks.  Text becomes __jhp.write("...") calls; the code inside a block is
 * copied to the output **verbatim** - JHP has no PHP-style syntax layer, the
 * code in a block is plain JavaScript, and the PHP-ish surface lives in the
 * function library (src/js/jhp_prelude.js) instead.
 *
 * The only things this file still rewrites are the template's own syntax: the
 * tags, and the separator that keeps two adjacent blocks from gluing together
 * ("<?js a = 1 js?>" + "<?js (b) js?>" would otherwise read "1 (b)").
 *
 * Composition is a runtime call (include_file()) instead of a compile-time
 * inline, so an included file is compiled as its own unit and keeps its own
 * line map.
 */
#include "jhp_internal.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* compile cache                                                       */
/* ------------------------------------------------------------------ */
typedef struct cache_entry {
    char          *path;
    int64_t        mtime;
    char          *src;
    size_t         src_len;
    jhp_map_seg   *segs;
    int            nsegs;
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
    free(e);
}

void jhp_compile_cache_put(const char *path, int64_t mtime, const char *src,
                           size_t len, char *const *deps, int ndeps)
{
    cache_entry *e, *lru = NULL, *prev_lru = NULL, *prev;
    int i;

    /* a unit is one file now: nothing else can invalidate it */
    (void)deps;
    (void)ndeps;
    if (!g_cache_enabled)
        return;
    jhp_lock();
    e = cache_find(path);
    if (!e) {
        if (g_cache_count >= JHP_CACHE_MAX) {
            for (e = g_cache, prev = NULL; e; prev = e, e = e->next) {
                if (!lru || e->stamp < lru->stamp) {
                    lru = e;
                    prev_lru = prev;
                }
            }
            if (lru) {
                if (prev_lru)
                    prev_lru->next = lru->next;
                else
                    g_cache = lru->next;
                cache_free_entry(lru);
                g_cache_count--;
            }
        }
        e = (cache_entry *)calloc(1, sizeof(*e));
        if (!e) {
            jhp_unlock();
            return;
        }
        e->path = jhp_xstrdup(path);
        e->next = g_cache;
        g_cache = e;
        g_cache_count++;
    }
    free(e->src);
    for (i = 0; i < e->nsegs; i++)
        free(e->segs[i].path);
    free(e->segs);
    e->segs = NULL;
    e->nsegs = 0;
    e->src = jhp_strndup(src, len);
    e->src_len = e->src ? len : 0;
    e->mtime = mtime;
    e->stamp = ++g_cache_stamp;
    jhp_unlock();
}

void jhp_compile_cache_flush(void)
{
    cache_entry *e, *next;

    jhp_lock();
    for (e = g_cache; e; e = next) {
        next = e->next;
        cache_free_entry(e);
    }
    g_cache = NULL;
    g_cache_count = 0;
    jhp_unlock();
}

/* generated line -> template line for a cached unit */
int jhp_compile_map_line(const char *path, int gen_line, char **out_path, int *out_line)
{
    cache_entry *e;
    int best = -1, i;

    jhp_lock();
    e = cache_find(path);
    if (e && e->nsegs > 0) {
        for (i = 0; i < e->nsegs; i++) {
            if (e->segs[i].gen_start <= gen_line)
                best = i;
        }
        if (best >= 0) {
            if (out_path)
                *out_path = jhp_xstrdup(e->segs[best].path);
            if (out_line)
                *out_line = gen_line - e->segs[best].gen_start + 1;
            jhp_unlock();
            return 0;
        }
    }
    jhp_unlock();
    return -1;
}

void jhp_request_map_set(jhp_request *r, const char *path, const jhp_map_seg *segs,
                         int nsegs)
{
    jhp_src_map *m;
    int i;

    if (!r || !path || !segs || nsegs <= 0)
        return;
    for (m = r->src_maps; m; m = m->next) {
        if (!strcmp(m->path, path))
            break;
    }
    if (!m) {
        m = (jhp_src_map *)calloc(1, sizeof(*m));
        if (!m)
            return;
        m->path = jhp_xstrdup(path);
        m->next = r->src_maps;
        r->src_maps = m;
    }
    for (i = 0; i < m->nsegs; i++)
        free(m->segs[i].path);
    free(m->segs);
    m->segs = (jhp_map_seg *)calloc((size_t)nsegs, sizeof(jhp_map_seg));
    if (!m->segs) {
        m->nsegs = 0;
        return;
    }
    for (i = 0; i < nsegs; i++) {
        m->segs[i].gen_start = segs[i].gen_start;
        m->segs[i].path = jhp_xstrdup(segs[i].path);
    }
    m->nsegs = nsegs;
}

int jhp_map_line(jhp_request *r, const char *path, int gen_line, char **out_path,
                 int *out_line)
{
    jhp_src_map *m;
    int best = -1, i;

    if (out_path)
        *out_path = NULL;
    if (out_line)
        *out_line = gen_line;
    for (m = r ? r->src_maps : NULL; m; m = m->next) {
        if (strcmp(m->path, path))
            continue;
        for (i = 0; i < m->nsegs; i++) {
            if (m->segs[i].gen_start <= gen_line)
                best = i;
        }
        if (best >= 0 && out_path && out_line) {
            *out_path = jhp_xstrdup(m->segs[best].path);
            *out_line = gen_line - m->segs[best].gen_start + 1;
        }
        return 0;
    }
    return jhp_compile_map_line(path, gen_line, out_path, out_line);
}

/* ------------------------------------------------------------------ */
/* compiler state                                                      */
/* ------------------------------------------------------------------ */
typedef struct {
    jhp_request *r;
    jhp_buf     *out;
    char        *err;
    size_t       errlen;
    int          gen_line;      /* number of '\n' emitted so far */
    jhp_map_seg *segs;
    int          nsegs;
    int          cap;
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
        jhp_map_seg *ns =
            (jhp_map_seg *)realloc(cs->segs, (size_t)ncap * sizeof(jhp_map_seg));
        if (!ns)
            return;
        cs->segs = ns;
        cs->cap = ncap;
    }
    cs->segs[cs->nsegs].gen_start = cs->gen_line + 1;
    cs->segs[cs->nsegs].path = jhp_xstrdup(path);
    cs->nsegs++;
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
                uint32_t cp = 0;
                int n = jhp_utf8_decode(text + i, len - i, &cp);
                if (n <= 0 || (cp == 0xFFFD && n == 1)) {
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
    /* keep the template's line numbers: one '\n' per text newline */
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

/* one newline right after a closing tag belongs to the tag, not the output */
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

static size_t count_nl(const char *s, size_t n)
{
    size_t i, k = 0;

    for (i = 0; i < n; i++) {
        if (s[i] == '\n')
            k++;
    }
    return k;
}

/* "/" only starts a regex where an expression may begin */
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

/* index past the regex literal starting at i, or 0 when it is not one */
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

/* does this fragment end in a way that accepts another statement? */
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
    case ';': case '}': case '{': case ')': case ']': case ',': return 0;
    default: return 1;
    }
}

/* a trailing "// comment" would swallow a separator appended on the same line */
static int code_ends_in_line_comment(const char *code, size_t len)
{
    size_t line_start = len, j;
    char quote = 0;

    while (line_start > 0 && code[line_start - 1] != '\n')
        line_start--;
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

/* publish top level "function f(...)" declarations so function_exists() sees
   a function before its definition statement runs (JS hoists them) */
static void collect_top_functions(const char *js, size_t len, jhp_buf *names)
{
    size_t i = 0;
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

/* ------------------------------------------------------------------ */
/* compile one file                                                    */
/* ------------------------------------------------------------------ */
static int compile_file(cstate *cs, const char *path)
{
    size_t flen = 0, clen = 0;
    char *src, *cached;
    const char *p, *end;
    int64_t mtime;

    mtime = jhp_file_mtime(path);
    cached = jhp_compile_cache_get(path, mtime, &clen);
    if (cached) {
        emit(cs, cached, clen);
        free(cached);
        return 0;
    }

    src = jhp_read_file(path, &flen);
    if (!src)
        return set_err(cs, "cannot read template: %s", path);

    /* the unit is evaluated at global scope: a top level "var" of any file is
       then visible to every other file, which is the classic
       include-a-header pattern without inventing a scope rule of our own */
    add_seg(cs, path);          /* template line 1 maps to generated line 1 */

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
                if (!close) {                     /* EOF closes the block */
                    emit_s(cs, "__jhp.write(String(");
                    emit(cs, q + 1, (size_t)(end - (q + 1)));
                    emit_s(cs, "));");
                    p = end;
                    emit_s(cs, "\n");
                    break;
                }
                emit_s(cs, "__jhp.write(String(");
                emit(cs, q + 1, (size_t)(close - (q + 1)));
                emit_s(cs, "));");
                p = close;
                p += (p + 3 < end && p[0] == 'j' && p[1] == 's' && p[2] == '?' && p[3] == '>') ? 4 : 2;
                p = skip_close_newline(p, end);
                emit_s(cs, "\n");
                continue;
            }
        } else if (q < end && *q == '=') {
            const char *close = find_close(q + 1, end);
            if (!close) {
                emit_s(cs, "__jhp.write(String(");
                emit(cs, q + 1, (size_t)(end - (q + 1)));
                emit_s(cs, "));");
                p = end;
                emit_s(cs, "\n");
                break;
            }
            emit_s(cs, "__jhp.write(String(");
            emit(cs, q + 1, (size_t)(close - (q + 1)));
            emit_s(cs, "));");
            p = skip_close_newline(close + 2, end);
            emit_s(cs, "\n");
            continue;
        } else {
            /* a bare "<?": PHP does not accept it either, copy it through */
            emit_text(cs, open, 2);
            p = open + 2;
            continue;
        }

        {
            const char *close = find_close(q, end);
            const char *code = q;
            size_t codelen;

            if (!close) {                        /* EOF closes the block */
                emit(cs, code, (size_t)(end - code));
                if (code_wants_sep(code, (size_t)(end - code)))
                    emit_s(cs, ";");
                p = end;
                break;
            }
            codelen = (size_t)(close - q);
            emit(cs, code, codelen);
            if (code_ends_in_line_comment(code, codelen))
                emit_s(cs, "\n");
            else if (code_wants_sep(code, codelen))
                emit_s(cs, ";");
            p = close;
            p += (p + 3 < end && p[0] == 'j' && p[1] == 's' && p[2] == '?' && p[3] == '>') ? 4 : 2;
            p = skip_close_newline(p, end);
        }
    }

    {
        jhp_buf names;
        jhp_buf_init(&names);
        collect_top_functions(cs->out->data ? cs->out->data : "", cs->out->len, &names);
        emit_s(cs, "\n");
        if (names.len) {
            /* publish at the top of the unit - JS hoists the declarations, so
               they resolve there, and no newline is added so every other
               line keeps its number */
            jhp_buf fin;
            jhp_buf_init(&fin);
            jhp_buf_appends(&fin, "__jhp_publish({");
            jhp_buf_append(&fin, names.data, names.len);
            jhp_buf_appends(&fin, "});\n");
            jhp_buf_append(&fin, cs->out->data, cs->out->len);
            jhp_buf_free(cs->out);
            *cs->out = fin;
        }
        jhp_buf_free(&names);
        jhp_compile_cache_put(path, jhp_file_mtime(path),
                              cs->out->data ? cs->out->data : "", cs->out->len, NULL, 0);
    }
    free(src);
    return 0;
}

int jhp_compile_snippet(jhp_request *r, const char *code, size_t len, const char *origin,
                        jhp_buf *out, char *err, size_t errlen)
{
    cstate cs;
    int i;

    memset(&cs, 0, sizeof(cs));
    cs.r = r;
    cs.out = out;
    cs.err = err;
    cs.errlen = errlen;

    emit(&cs, code, len);
    jhp_buf_append(out, "\n", 1);
    if (cs.nsegs > 0)
        jhp_request_map_set(r, origin ? origin : "snippet", cs.segs, cs.nsegs);
    for (i = 0; i < cs.nsegs; i++)
        free(cs.segs[i].path);
    free(cs.segs);
    return 0;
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

    rc = compile_file(&cs, path);

    if (rc == 0 && cs.nsegs > 0) {
        cache_entry *e = NULL;

        /* the request keeps its own copy of the map: jhp.template.cache=0 must
           not degrade template line numbers into generated ones */
        jhp_request_map_set(r, path, cs.segs, cs.nsegs);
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
    return rc;
}
