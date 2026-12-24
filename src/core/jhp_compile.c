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

static int compile_code(cstate *cs, const char *code, size_t len, const char *from,
                        size_t line0);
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
/* compile one file                                                    */
/* ------------------------------------------------------------------ */
static int compile_file(cstate *cs, const char *path, int is_root);

static int compile_code(cstate *cs, const char *code, size_t len, const char *from,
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
        emit_s(cs, "\n})();\n");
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
