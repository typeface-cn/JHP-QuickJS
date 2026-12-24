/* jhp_ini.c - configuration, logging and the list of extension modules */
#include "jhp_internal.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static jhp_table   g_ini;
static int         g_ini_ready = 0;
/* ini_set() before jhp_startup() lands here and is replayed once the ini
   files are parsed, so an embedding host can point at its own ext/ directory */
static jhp_table   g_overrides;
static int         g_overrides_ready = 0;

/* After start-up the ini table is read-only: ini_set() at request time writes
   to a per-thread overlay instead.  That keeps concurrent workers (FPM, the
   embed SAPI) from rehashing the shared table while others are reading it, and
   matches PHP, where ini_set() only affects the current request. */
static JHP_TLS jhp_table tls_overlay;
static JHP_TLS int       tls_overlay_ready = 0;
static jhp_log_fn  g_logger = NULL;
static void       *g_logger_ud = NULL;
static FILE       *g_log_file = NULL;
static char      **g_ext_list = NULL;
static int         g_ext_count = 0;
static int         g_ext_cap = 0;

void jhp_ini_defaults(void)
{
    jhp_table_init(&g_ini);
    jhp_table_set(&g_ini, "jhp.extension_dir", "ext");
    jhp_table_set(&g_ini, "jhp.include_path", ".");
    jhp_table_set(&g_ini, "jhp.doc_root", "");
    jhp_table_set(&g_ini, "jhp.error_log", "");
    jhp_table_set(&g_ini, "jhp.log_errors", "1");
    jhp_table_set(&g_ini, "jhp.debug", "0");
    jhp_table_set(&g_ini, "jhp.display_errors", "1");
    jhp_table_set(&g_ini, "jhp.html_errors", "0");
    jhp_table_set(&g_ini, "jhp.max_execution_time", "30");
    jhp_table_set(&g_ini, "jhp.memory_limit", "128M");
    /* memory_limit only bounds the JS heap; these bound the C buffers that
       a request can grow (body, uploads inside it, HTTP responses, inflate
       output) */
    jhp_table_set(&g_ini, "jhp.post_max_size", "64M");
    jhp_table_set(&g_ini, "jhp.http.max_response_size", "32M");
    jhp_table_set(&g_ini, "jhp.zlib.max_output_size", "64M");
    jhp_table_set(&g_ini, "jhp.default_charset", "UTF-8");
    jhp_table_set(&g_ini, "jhp.output_buffering", "0");
    jhp_table_set(&g_ini, "jhp.expose_jhp", "1");
    jhp_table_set(&g_ini, "jhp.session.name", "JHPSESSID");
    jhp_table_set(&g_ini, "jhp.session.save_path", "");
    jhp_table_set(&g_ini, "jhp.session.gc_maxlifetime", "1440");
    jhp_table_set(&g_ini, "jhp.session.cookie_lifetime", "0");
    jhp_table_set(&g_ini, "jhp.session.auto_start", "0");
    jhp_table_set(&g_ini, "jhp.date.timezone", "");
    jhp_table_set(&g_ini, "jhp.error_reporting", "E_ALL");
    jhp_table_set(&g_ini, "jhp.default_mimetype", "text/html");
    jhp_table_set(&g_ini, "jhp.cgi.fix_pathinfo", "1");
    jhp_table_set(&g_ini, "jhp.template.cache", "1");
    jhp_table_set(&g_ini, "jhp.compile.check_mtime", "1");
    g_ini_ready = 1;
}

void jhp_ini_free(void)
{
    int i;
    jhp_table_free(&g_ini);
    if (tls_overlay_ready) {
        jhp_table_free(&tls_overlay);
        tls_overlay_ready = 0;
    }
    for (i = 0; i < g_ext_count; i++)
        free(g_ext_list[i]);
    free(g_ext_list);
    g_ext_list = NULL;
    g_ext_count = g_ext_cap = 0;
    if (g_log_file) {
        fclose(g_log_file);
        g_log_file = NULL;
    }
    g_ini_ready = 0;
    if (g_overrides_ready) {
        jhp_table_free(&g_overrides);
        g_overrides_ready = 0;
    }
}

/* ini_set("memory_limit") from a template must hit "jhp.memory_limit" */
static const char *ini_key(const char *key, char *buf, size_t cap)
{
    if (!key)
        return NULL;
    if (!strncmp(key, "jhp.", 4) || !strncmp(key, "PHP.", 4) || !strncmp(key, "php.", 4))
        return key;
    snprintf(buf, cap, "jhp.%s", key);
    return buf;
}

const char *jhp_ini_get(const char *key, const char *dflt)
{
    const char *v;
    char buf[256];

    if (!key)
        return dflt;
    if (tls_overlay_ready) {
        v = jhp_table_get(&tls_overlay, ini_key(key, buf, sizeof(buf)));
        if (v)
            return v;
    }
    v = jhp_table_get(&g_ini, ini_key(key, buf, sizeof(buf)));
    return v ? v : dflt;
}

int jhp_ini_set(const char *key, const char *value)
{
    char buf[256];

    if (!key)
        return -1;
    if (!g_ini_ready) {
        if (!g_overrides_ready) {
            jhp_table_init(&g_overrides);
            g_overrides_ready = 1;
        }
        return jhp_table_set(&g_overrides, ini_key(key, buf, sizeof(buf)),
                             value ? value : "");
    }
    if (!tls_overlay_ready) {
        jhp_table_init(&tls_overlay);
        tls_overlay_ready = 1;
    }
    return jhp_table_set(&tls_overlay, ini_key(key, buf, sizeof(buf)), value ? value : "");
}

void jhp_ini_apply_overrides(void)
{
    size_t i, n;

    if (!g_overrides_ready || !g_ini_ready)
        return;
    n = jhp_table_count(&g_overrides);
    for (i = 0; i < n; i++)
        jhp_table_set(&g_ini, jhp_table_key_at(&g_overrides, i),
                      jhp_table_value_at(&g_overrides, i));
}

long jhp_ini_get_long(const char *key, long dflt)
{
    const char *v = jhp_ini_get(key, NULL);
    if (!v || !*v)
        return dflt;
    return strtol(v, NULL, 10);
}

static char *trim(char *s)
{
    char *e;
    while (*s && isspace((unsigned char)*s))
        s++;
    e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1]))
        e--;
    *e = '\0';
    return s;
}

static int human_size(const char *v, long long *out)
{
    char *end = NULL;
    long long n = strtoll(v, &end, 10);
    if (end == v)
        return -1;
    while (*end && isspace((unsigned char)*end))
        end++;
    switch (*end) {
    case 'k': case 'K': n *= 1024LL; break;
    case 'm': case 'M': n *= 1024LL * 1024; break;
    case 'g': case 'G': n *= 1024LL * 1024 * 1024; break;
    default: break;
    }
    *out = n;
    return 0;
}

int jhp_ini_get_size(const char *key, long long dflt)
{
    const char *v = jhp_ini_get(key, NULL);
    long long n;
    if (!v || !*v)
        return (int)dflt;
    if (human_size(v, &n) != 0)
        return (int)dflt;
    return (int)n;
}

int jhp_ini_get_bool(const char *key, int dflt)
{
    const char *v = jhp_ini_get(key, NULL);
    if (!v || !*v)
        return dflt;
    if (!strcmp(v, "1") || !strcasecmp(v, "on") || !strcasecmp(v, "true") ||
        !strcasecmp(v, "yes"))
        return 1;
    if (!strcmp(v, "0") || !strcasecmp(v, "off") || !strcasecmp(v, "false") ||
        !strcasecmp(v, "no") || !strcasecmp(v, "none") || !strcmp(v, ""))
        return 0;
    return dflt;
}

static void ini_add_extension(const char *name)
{
    char *copy;
    int i;

    if (!name || !*name)
        return;
    for (i = 0; i < g_ext_count; i++) {
        if (!strcasecmp(g_ext_list[i], name))
            return;
    }
    if (g_ext_count == g_ext_cap) {
        int ncap = g_ext_cap ? g_ext_cap * 2 : 8;
        char **nl = (char **)realloc(g_ext_list, (size_t)ncap * sizeof(char *));
        if (!nl)
            return;
        g_ext_list = nl;
        g_ext_cap = ncap;
    }
    copy = jhp_xstrdup(name);
    if (!copy)
        return;
    g_ext_list[g_ext_count++] = copy;
}

int jhp_ini_extension_count(void)
{
    return g_ext_count;
}

const char *jhp_ini_extension_at(int i)
{
    if (i < 0 || i >= g_ext_count)
        return NULL;
    return g_ext_list[i];
}

int jhp_ini_parse_string(const char *text, size_t len)
{
    char *buf, *line, *next;
    char section[128] = "";

    if (!text)
        return -1;
    if (!g_ini_ready)
        jhp_ini_defaults();
    buf = jhp_strndup(text, len);
    if (!buf)
        return -1;
    line = buf;
    /* strip UTF-8 BOM */
    if (len >= 3 && (unsigned char)line[0] == 0xEF && (unsigned char)line[1] == 0xBB &&
        (unsigned char)line[2] == 0xBF)
        line += 3;
    while (line && *line) {
        char *p, *eq, *key, *value;
        size_t klen;

        next = strchr(line, '\n');
        if (next)
            *next++ = '\0';
        p = line;
        while (*p && isspace((unsigned char)*p))
            p++;
        if (*p == '\0' || *p == ';' || *p == '#') {
            line = next;
            continue;
        }
        if (*p == '[') {
            char *rb = strchr(p, ']');
            if (rb) {
                *rb = '\0';
                snprintf(section, sizeof(section), "%s", p + 1);
            }
            line = next;
            continue;
        }
        eq = strchr(p, '=');
        if (!eq) {
            line = next;
            continue;
        }
        *eq = '\0';
        key = trim(p);
        value = trim(eq + 1);
        /* strip trailing comment that is not inside quotes */
        if (*value != '"' && *value != '\'') {
            char *hash = strchr(value, ';');
            if (hash) {
                *hash = '\0';
                value = trim(value);
            }
        }
        if ((*value == '"' || *value == '\'') && strlen(value) >= 2) {
            char q = *value;
            size_t vl = strlen(value);
            if (value[vl - 1] == q) {
                value[vl - 1] = '\0';
                value++;
            }
        }
        /* keys that live in sections we do not support ([HOST=...], [PATH=...])
           are ignored, including extension= inside them */
        if (section[0] && strcasecmp(section, "jhp") != 0 &&
            strcasecmp(section, "PHP") != 0) {
            line = next;
            continue;
        }
        if (!strcasecmp(key, "extension")) {
            ini_add_extension(value);
            line = next;
            continue;
        }
        /* normalise to jhp.* */
        klen = strlen(key);
        if (klen > 4 && !strncasecmp(key, "jhp.", 4)) {
            jhp_table_set(&g_ini, key, value);
        } else {
            char full[256];
            snprintf(full, sizeof(full), "jhp.%s", key);
            jhp_table_set(&g_ini, full, value);
        }
        line = next;
    }
    free(buf);
    return 0;
}

int jhp_ini_parse_file(const char *path)
{
    char *text;
    size_t len = 0;
    int rc;

    if (!path || !*path)
        return -1;
    text = jhp_read_file(path, &len);
    if (!text)
        return -1;
    rc = jhp_ini_parse_string(text, len);
    free(text);
    return rc;
}

void jhp_set_logger(jhp_log_fn fn, void *ud)
{
    g_logger = fn;
    g_logger_ud = ud;
}

static const char *level_name(int level)
{
    switch (level) {
    case JHP_LOG_DEBUG: return "debug";
    case JHP_LOG_INFO:  return "info";
    case JHP_LOG_WARN:  return "warn";
    default:            return "error";
    }
}

void jhp_log(int level, const char *fmt, ...)
{
    char msg[2048];
    va_list ap;
    const char *log_path;

    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);

    if (g_logger) {
        g_logger(level, msg, g_logger_ud);
        return;
    }
    /* debug output has to be asked for; warnings and errors always surface */
    if (level < JHP_LOG_WARN && !jhp_ini_get_bool("jhp.debug", 0))
        return;
    log_path = jhp_ini_get("jhp.error_log", "");
    if (log_path && *log_path) {
        if (!g_log_file)
            g_log_file = fopen(log_path, "a");
        if (g_log_file) {
            fprintf(g_log_file, "[%s] %s\n", level_name(level), msg);
            fflush(g_log_file);
            return;
        }
    }
    fprintf(stderr, "JHP %s: %s\n", level_name(level), msg);
    fflush(stderr);
}
