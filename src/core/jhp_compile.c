/*
 * jhp_compile.c - turns a .jhp template into JavaScript source.
 *
 * A template is a sequence of literal text and "<?js ... js?>" blocks.  Text
 * is turned into __jhp.write("...") calls; code blocks are JavaScript and are
 * copied verbatim into a wrapper function so that variables declared in one
 * block stay visible in the following ones.  JHP code *is* JS - the compiler
 * only rewrites three things:
 *
 *   - __FILE__ / __DIR__ / __LINE__ are substituted at compile time;
 *   - include('path') / require('path') / include_once('path') /
 *     require_once('path') with a literal or constant-foldable path are
 *     inlined at compile time when they appear as a statement (the shared
 *     scope templates expect); every other include() call stays a runtime
 *     call and gets the calling file appended so relative paths resolve the
 *     same way;
 *   - a handful of PHP spellings ("->", "foreach", "endforeach", "echo X;",
 *     "exit;", ...) are rejected with a compile error that names the
 *     JavaScript equivalent, so porting mistakes fail loudly instead of
 *     silently producing wrong output.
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
                    vprev = it;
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

/* remember a compiled unit's line map on the request itself: with
   jhp.template.cache=0 there is no cache entry, and an error inside the
   template then used to be reported at the generated line */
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

/* A JS regex literal can contain quotes, braces and slashes, so both the
   code scanner and the top-level declaration scan have to step over it.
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

static size_t skip_ws(const char *s, size_t i, size_t len)
{
    while (i < len && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n'))
        i++;
    return i;
}

/* index past a string/comment starting at i, or i when there is none */
static size_t skip_opaque(const char *s, size_t i, size_t len)
{
    char c = s[i];
    if (c == '"' || c == '\'' || c == '`') {
        char q = c;
        i++;
        while (i < len) {
            if (s[i] == '\\') {
                i += 2;
                continue;
            }
            if (s[i] == q)
                return i + 1;
            i++;
        }
        return len;
    }
    if (c == '/' && i + 1 < len && s[i + 1] == '/') {
        while (i < len && s[i] != '\n')
            i++;
        return i;
    }
    if (c == '/' && i + 1 < len && s[i + 1] == '*') {
        i += 2;
        while (i + 1 < len && !(s[i] == '*' && s[i + 1] == '/'))
            i++;
        return i + 2 < len ? i + 2 : len;
    }
    return i;
}

/* index of the ")" matching the "(" at [open], or 0 */
static size_t match_paren_at(const char *s, size_t open, size_t len)
{
    int depth = 0;
    size_t i = open;
    while (i < len) {
        char c = s[i];
        size_t nx = skip_opaque(s, i, len);
        if (nx != i) {
            i = nx;
            continue;
        }
        if (c == '(') {
            depth++;
        } else if (c == ')') {
            if (--depth == 0)
                return i;
        }
        i++;
    }
    return 0;
}

/* Is the construct starting at i a statement of its own?  Only then may a
   literal include be inlined: inlining splices the file's statements in place,
   so inside an expression ("x = include('a.jhp')") the result would be a
   syntax error. */
static int at_stmt_boundary(const char *code, size_t i)
{
    size_t k = i;

    while (k > 0 && (code[k - 1] == ' ' || code[k - 1] == '\t' || code[k - 1] == '\r'))
        k--;
    if (k == 0)
        return 1;
    {
        char prev = code[k - 1];
        if (prev == ';' || prev == '{' || prev == '}' || prev == '\n' || prev == ':')
            return 1;
        /* "if (c) include('x');" / "while (c) include('x');" */
        if (prev == ')')
            return 1;
        if (k >= 4 && !strncmp(code + k - 4, "else", 4))
            return 1;
        if (k >= 2 && !strncmp(code + k - 2, "do", 2))
            return 1;
    }
    return 0;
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
/* include                                                             */
/* ------------------------------------------------------------------ */
static char *resolve_include(jhp_request *r, const char *from, const char *inc)
{
    /* one lookup order for literal and computed includes: absolute, the file
       doing the include, jhp.include_path, the main script, the cwd */
    return jhp_resolve_include(r, inc, from);
}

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

/* unescape a JS string literal body: "\\\\" -> "\\", "\\\"" -> "\"", "\'" -> "'" */
static void unescape_js(char *s)
{
    char *w = s, *r = s;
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

/* include('path') / require('path') / include_once('path') / require_once('path').
   A literal (or constant-foldable) path in statement position is inlined at
   compile time; every other form stays a runtime call with the calling file
   appended as second argument, so relative paths resolve against the file
   that asked.  The bare "include 'x'" statement form is PHP syntax and is
   rejected. */
static int compile_file(cstate *cs, const char *path, int is_root);
static int compile_code(cstate *cs, const char *code, size_t len, const char *from,
                        size_t line0);

static int rewrite_include(cstate *cs, const char *code, size_t chunk, size_t *pi,
                           size_t len, const char *from, size_t line0)
{
    size_t i = *pi, j, close, nlen, inner_s, inner_e;
    const char *name;
    int once = 0;

    /* longer names first: "include" is a prefix of "include_once" */
    if (i + 12 <= len && (!strncmp(code + i, "include_once", 12) ||
                          !strncmp(code + i, "require_once", 12))) {
        once = 1;
        nlen = 12;
    } else if (i + 7 <= len && (!strncmp(code + i, "include", 7) ||
                                !strncmp(code + i, "require", 7))) {
        nlen = 7;
    } else {
        return 0;
    }
    name = code + i;
    j = i + nlen;
    if (j < len && is_ident(code[j]))
        return 0;
    j = skip_ws(code, j, len);
    if (j < len && (code[j] == '\'' || code[j] == '"')) {
        set_err(cs, "%s: \"%.*s '...'\" is PHP syntax; write %.*s('...')",
                from ? from : "?", (int)nlen, name, (int)nlen, name);
        return -1;
    }
    if (j >= len || code[j] != '(')
        return 0;                       /* a plain identifier, leave it alone */
    close = match_paren_at(code, j, len);
    if (!close)
        return 0;

    inner_s = skip_ws(code, j + 1, len);
    inner_e = close;
    while (inner_e > inner_s && (code[inner_e - 1] == ' ' || code[inner_e - 1] == '\t' ||
                                 code[inner_e - 1] == '\n' || code[inner_e - 1] == '\r'))
        inner_e--;

    /* is the argument a compile-time path? */
    {
        char *path = NULL;
        if (inner_e > inner_s + 1 && (code[inner_s] == '\'' || code[inner_s] == '"') &&
            code[inner_e - 1] == code[inner_s]) {
            path = jhp_strndup(code + inner_s + 1, inner_e - inner_s - 2);
            if (path)
                unescape_js(path);
        } else {
            path = fold_string_expr(code + inner_s, inner_e - inner_s, from);
        }
        if (path && at_stmt_boundary(code, i)) {
            char *full = resolve_include(cs->r, from, path);
            int rc;
            if (!full) {
                set_err(cs, "%s: included file not found: \"%s\"", from, path);
                free(path);
                return -1;
            }
            if (once && already_included(cs, full)) {
                free(path);
                free(full);
                *pi = close + 1;
                return 1;
            }
            if (!jhp_path_is_file(full)) {
                set_err(cs, "%s: included file not found: \"%s\"", from, path);
                free(path);
                free(full);
                return -1;
            }
            emit(cs, code + chunk, i - chunk);
            if (cs->depth >= JHP_MAX_INCLUDE_DEPTH) {
                set_err(cs, "%s: include nesting too deep", from);
                free(path);
                free(full);
                return -1;
            }
            remember_include(cs, full);
            cs->depth++;
            add_seg(cs, full);
            rc = compile_file(cs, full, 0);
            cs->depth--;
            free(path);
            free(full);
            if (rc != 0)
                return -1;
            *pi = close + 1;
            return 1;
        }
        if (path)
            free(path);
    }

    /* runtime form: name(arg, "<including file>") */
    emit(cs, code + chunk, i - chunk);
    emit(cs, name, nlen);
    emit_s(cs, "(");
    if (compile_code(cs, code + j + 1, close - (j + 1), from,
                     line0 + count_nl(code, j + 1)) != 0)
        return -1;
    emit_s(cs, ", ");
    emit_js_string(cs, from ? from : "");
    emit_s(cs, ")");
    *pi = close + 1;
    return 1;
}

/* ------------------------------------------------------------------ */
/* PHP spellings rejected with a pointer at the JavaScript equivalent  */
/* ------------------------------------------------------------------ */
static int php_err(cstate *cs, const char *from, size_t line0, const char *code,
                   size_t at, const char *php, const char *js)
{
    return set_err(cs, "%s:%lu: \"%s\" is PHP syntax; JHP templates are JavaScript - use %s",
                   from ? from : "?", (unsigned long)(line0 + count_nl(code, at)),
                   php, js);
}

/* "echo X;" / "print X;" statement form: echo(...) / print(...) are plain
   function calls in JHP. */
static int is_echo_stmt(const char *code, size_t i, size_t len, size_t *nlen_out)
{
    size_t nlen, k;

    if (i + 4 <= len && !strncmp(code + i, "echo", 4) &&
        (i + 4 >= len || !is_ident(code[i + 4]))) {
        nlen = 4;
    } else if (i + 5 <= len && !strncmp(code + i, "print", 5) &&
               (i + 5 >= len || !is_ident(code[i + 5]))) {
        nlen = 5;
    } else {
        return 0;
    }
    /* only at a statement boundary; "x = echo" is the function as a value */
    {
        size_t q = i;
        int ok;
        while (q > 0 && (code[q - 1] == ' ' || code[q - 1] == '\t' || code[q - 1] == '\r'))
            q--;
        ok = q == 0;
        if (!ok) {
            char prev = code[q - 1];
            ok = prev == ';' || prev == '{' || prev == '}' || prev == '\n' ||
                 prev == ':' || prev == ')' ||
                 (q >= 4 && !strncmp(code + q - 4, "else", 4)) ||
                 (q >= 2 && !strncmp(code + q - 2, "do", 2));
        }
        if (!ok)
            return 0;
    }
    k = skip_ws(code, i + nlen, len);
    if (k >= len)
        return 0;
    /* echo(...) is the call form; echo; / echo. / echo, are harmless */
    if (code[k] == '(' || code[k] == ';' || code[k] == '.' || code[k] == ',')
        return 0;
    *nlen_out = nlen;
    return 1;
}

/* ------------------------------------------------------------------ */
/* the code scanner: everything is copied verbatim except the magic
   constants, include() calls, and the rejected PHP spellings           */
/* ------------------------------------------------------------------ */
static int compile_code(cstate *cs, const char *code, size_t len, const char *from,
                        size_t line0)
{
    size_t i = 0, chunk = 0;
    char last = 0;                /* last significant character, for regexes */

    while (i < len) {
        char c = code[i];

        /* strings and comments are opaque */
        if (c == '"' || c == '\'' || c == '`') {
            char q = c;
            last = q;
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
            if (i + 1 < len)
                i += 2;
            else
                i = len;
            continue;
        }
        if (c == '/' && regex_starts_here(last)) {
            size_t e = skip_regex(code, i, len);
            if (e > i) {
                i = e;
                last = '/';
                continue;
            }
        }

        /* "->" is the silent killer: "a->b" evaluates as (a) > (-b)'s cousin
           "(a--) > 0" or worse, so reject it at compile time.  "i-->0" keeps
           meaning "(i--) > 0". */
        if (c == '?' && i + 2 < len && code[i + 1] == '-' && code[i + 2] == '>')
            return php_err(cs, from, line0, code, i, "?->", "'?.'");
        if (c == '-' && i + 1 < len && code[i + 1] == '>' && last != '-')
            return php_err(cs, from, line0, code, i, "->", "'.'");

        if (is_ident(c) && !(c >= '0' && c <= '9') &&
            (i == 0 || (!is_ident(code[i - 1]) && code[i - 1] != '.'))) {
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
                int rr = rewrite_include(cs, code, chunk, &i, len, from, line0);
                if (rr < 0)
                    return -1;
                if (rr > 0) {
                    chunk = i;
                    continue;
                }
            }
            /* "$this" is a valid JS identifier but means nothing here */
            if (c == '$' && i + 5 <= len && !strncmp(code + i, "$this", 5) &&
                (i + 5 == len || !is_ident(code[i + 5])))
                return php_err(cs, from, line0, code, i, "$this", "'this'");
            /* foreach (...) is PHP; JHP uses for...of / for...in */
            if (i + 7 <= len && !strncmp(code + i, "foreach", 7) &&
                (i + 7 == len || !is_ident(code[i + 7]))) {
                size_t k = skip_ws(code, i + 7, len);
                if (k < len && code[k] == '(')
                    return php_err(cs, from, line0, code, i, "foreach (...)",
                                   "'for (const v of xs)' or 'for (const k in obj)'");
            }
            /* the alternative syntax keywords */
            {
                static const char *const endkw[] = {
                    "endforeach", "endif", "endwhile", "endfor", "endswitch"
                };
                size_t w;
                for (w = 0; w < sizeof endkw / sizeof endkw[0]; w++) {
                    size_t n = strlen(endkw[w]);
                    if (i + n <= len && !strncmp(code + i, endkw[w], n) &&
                        (i + n == len || !is_ident(code[i + n])))
                        return php_err(cs, from, line0, code, i, endkw[w],
                                       "'}' (JHP has no alternative syntax)");
                }
            }
            /* echo / print statement form */
            {
                size_t nlen = 0;
                if (is_echo_stmt(code, i, len, &nlen))
                    return php_err(cs, from, line0, code, i,
                                   nlen == 4 ? "echo ..." : "print ...",
                                   nlen == 4 ? "'echo(...)'" : "'print(...)'");
            }
            /* bare "exit;" / "die;" would be a silent no-op in JS */
            {
                size_t n = 0, k;
                if (i + 4 <= len && !strncmp(code + i, "exit", 4) &&
                    (i + 4 == len || !is_ident(code[i + 4])))
                    n = 4;
                else if (i + 3 <= len && !strncmp(code + i, "die", 3) &&
                         (i + 3 == len || !is_ident(code[i + 3])))
                    n = 3;
                if (n) {
                    k = skip_ws(code, i + n, len);
                    if (k >= len || code[k] == ';')
                        return php_err(cs, from, line0, code, i,
                                       n == 4 ? "exit;" : "die;",
                                       n == 4 ? "'exit()'" : "'die()'");
                }
            }
            while (i < len && is_ident(code[i]))
                i++;
            last = 'a';
            continue;
        }
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r')
            last = c;
        i++;
    }
    emit(cs, code + chunk, len - chunk);
    return 0;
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
/* The program is wrapped in "(function(){ ... })()" so a template-level
   `return` works like PHP's.  The downside is that its `function f(){}`
   declarations stay local, which breaks name-based lookups
   (function_exists('f'), is_callable('f')).  Find the declarations that
   sit at the wrapper's top level and hand their names to the runtime,
   which keeps them in a per-request registry. */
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
                if (compile_code(cs, q + 1, (size_t)(close - (q + 1)), path,
                                 1 + count_nl(src, (size_t)(q + 1 - src))) != 0)
                    goto fail;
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
            if (compile_code(cs, q + 1, (size_t)(close - (q + 1)), path,
                             1 + count_nl(src, (size_t)(q + 1 - src))) != 0)
                goto fail;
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
   relative to "origin" */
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
    if (rc == 0 && cs.nsegs > 0)
        jhp_request_map_set(r, origin ? origin : "snippet", cs.segs, cs.nsegs);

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
        /* the request keeps its own map: jhp.template.cache=0 must not turn
           template line numbers into generated ones */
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
    for (i = 0; i < cs.nincluded; i++)
        free(cs.included[i]);
    free(cs.included);
    return rc;
}
