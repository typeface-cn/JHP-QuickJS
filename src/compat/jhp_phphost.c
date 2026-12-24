/* jhp_phphost.c - host PHP's own extension DLLs inside JHP
 *
 * Why this exists: php_openssl.dll and friends are not standalone libraries.
 * They export get_module() and import the Zend/PHP API from php8ts.dll by name,
 * so they can only run next to the PHP runtime they were built against.
 * Re-implementing that ABI would mean keeping zend_string / zval / HashTable
 * layouts bit compatible with every PHP release, so instead we load the
 * *official* php8ts.dll and let PHP itself be the extension host:
 *
 *   php_tsrm_startup()             TSRM ready for this thread (ZTS build)
 *   sapi_startup(&mod)             register our tiny "jhp" SAPI
 *   php_module_startup(&mod,0,0)   MINIT - this is where `extension=` loads
 *   php_request_startup()          RINIT   (per call)
 *   zend_eval_string(code)         run PHP code; output lands in mod.ub_write
 *   php_request_shutdown(NULL)     RSRQ   (per call)
 *   php_module_shutdown()          MSHUTDOWN
 *
 * MOD below mirrors `struct _sapi_module_struct` from main/SAPI.h of php-src
 * 8.6.1 - field order and pointer types matter, the DLL dereferences it.
 */

#include "jhp_phphost.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  include <windows.h>
#else
#  include <dlfcn.h>
#  include <pthread.h>
#endif

#if defined(_WIN32)
#  define JHP_DLOPEN(p)   ((void *)LoadLibraryA(p))
#  define JHP_DLSYM(h, n) ((void *)GetProcAddress((HMODULE)(h), (n)))
#  define JHP_DLCLOSE(h)  FreeLibrary((HMODULE)(h))
#  define JHP_LIB_NAME    "php8ts.dll"
#  define JHP_PATH_SEP    '\\'
#else
#  define JHP_DLOPEN(p)   dlopen((p), RTLD_NOW | RTLD_GLOBAL)
#  define JHP_DLSYM(h, n) dlsym((h), (n))
#  define JHP_DLCLOSE(h)  dlclose(h)
#  define JHP_LIB_NAME    "libphp.so"
#  define JHP_PATH_SEP    '/'
#endif

/* ------------------------------------------------------------------ */
/* sapi_module_struct (php-src 8.6.1, main/SAPI.h)                      */
/* ------------------------------------------------------------------ */

typedef struct jhp_sapi_module {
    char *name;
    char *pretty_name;

    int  (*startup)(struct jhp_sapi_module *);
    int  (*shutdown)(struct jhp_sapi_module *);

    int  (*activate)(void);
    int  (*deactivate)(void);

    size_t (*ub_write)(const char *, size_t);
    void   (*flush)(void *);
    void  *(*get_stat)(void);
    char  *(*getenv)(const char *, size_t);

    void   (*sapi_error)(int, const char *, ...);
    int    (*header_handler)(void *, int, void *);
    int    (*send_headers)(void *);
    void   (*send_header)(void *, void *);
    size_t (*read_post)(char *, size_t);
    char  *(*read_cookies)(void);
    void   (*register_server_variables)(void *);
    void   (*log_message)(const char *, int);
    int    (*get_request_time)(double *);
    void   (*terminate_process)(void);

    char  *php_ini_path_override;

    void   (*default_post_reader)(void);
    void   (*treat_data)(int, char *, void *);
    char  *executable_location;

    int     php_ini_ignore;
    int     php_ini_ignore_cwd;

    int    (*get_fd)(int *);
    int    (*force_http_10)(void);
    int    (*get_target_uid)(int *);
    int    (*get_target_gid)(int *);
    unsigned int (*input_filter)(int, const char *, char **, size_t, size_t *);
    void   (*ini_defaults)(void *);
    int     phpinfo_as_text;

    const char *ini_entries;
    const void *additional_functions;

    unsigned int (*input_filter_init)(void);
    int    (*pre_request_init)(void);
} jhp_sapi_module;

typedef int  (*fn_sapi_startup)(jhp_sapi_module *);
typedef int  (*fn_module_startup)(jhp_sapi_module *, void *, unsigned int);
typedef int  (*fn_request_startup)(void);
typedef void (*fn_request_shutdown)(void *);
typedef void (*fn_module_shutdown)(void);
typedef int  (*fn_eval_string)(const char *, void *, const char *);
typedef int  (*fn_tsrm_startup)(void);

/* ------------------------------------------------------------------ */
/* state                                                               */
/* ------------------------------------------------------------------ */

static struct {
    void  *lib;
    int    started;
    char   dir[1024];
    char   exts[1024];
    char   version[64];
    char   error[512];
    char  *out;                       /* ub_write capture */
    size_t out_len, out_cap;

    fn_sapi_startup    sapi_startup;
    fn_module_startup  module_startup;
    fn_request_startup request_startup;
    fn_request_shutdown request_shutdown;
    fn_module_shutdown module_shutdown;
    fn_eval_string     eval_string;
} H;

static jhp_sapi_module MOD;

#ifdef _WIN32
static CRITICAL_SECTION H_lock;       /* recursive by nature */
static int H_lock_ready;
#  define H_LOCK()   do { if (H_lock_ready) EnterCriticalSection(&H_lock); } while (0)
#  define H_UNLOCK() do { if (H_lock_ready) LeaveCriticalSection(&H_lock); } while (0)
#else
static pthread_mutex_t H_lock;
static pthread_once_t H_lock_once = PTHREAD_ONCE_INIT;
static void h_lock_init(void)
{
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&H_lock, &a);
    pthread_mutexattr_destroy(&a);
}
#  define H_LOCK()   do { pthread_once(&H_lock_once, h_lock_init); pthread_mutex_lock(&H_lock); } while (0)
#  define H_UNLOCK() do { pthread_mutex_unlock(&H_lock); } while (0)
#endif

static void h_set_error(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(H.error, sizeof H.error, fmt, ap);
    va_end(ap);
}

/* ------------------------------------------------------------------ */
/* SAPI callbacks: everything PHP asks us for                          */
/* ------------------------------------------------------------------ */

/* one call may not pour more than this into the JS string */
#define H_OUT_MAX (64u * 1024u * 1024u)

static size_t h_ub_write(const char *str, size_t len)
{
    if (!str || !len)
        return 0;
    if (H.out_len + len > H_OUT_MAX) {
        h_set_error("PHP output exceeded %u MiB, truncated", H_OUT_MAX / (1024u * 1024u));
        return len;                    /* report success, drop the bytes */
    }
    if (H.out_len + len + 1 > H.out_cap) {
        size_t cap = H.out_cap ? H.out_cap : 4096;
        char *p;
        while (cap < H.out_len + len + 1)
            cap *= 2;
        p = (char *)realloc(H.out, cap);
        if (!p)
            return 0;
        H.out = p;
        H.out_cap = cap;
    }
    memcpy(H.out + H.out_len, str, len);
    H.out_len += len;
    H.out[H.out_len] = '\0';
    return len;
}

static void h_flush(void *ctx)
{
    (void)ctx;
}

static void h_sapi_error(int type, const char *fmt, ...)
{
    va_list ap;
    (void)type;
    va_start(ap, fmt);
    fputs("[php-host] ", stderr);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

/* PHP sends headers through these two callbacks whenever output starts
   (php_output_header -> php_header -> sapi_send_headers).  sapi_send_headers()
   only checks send_headers for NULL; if it is missing it falls back to
   SAPI_HEADER_DO_SEND and calls send_header() unconditionally, so both must
   exist.  JHP is not a web SAPI, so nothing is emitted: report "sent" (1). */
static int h_send_headers(void *headers)
{
    (void)headers;
    return 1;   /* SAPI_HEADER_SENT_SUCCESSFULLY */
}

static void h_send_header(void *header, void *ctx)
{
    (void)header;
    (void)ctx;
}

/* ------------------------------------------------------------------ */
/* small helpers                                                       */
/* ------------------------------------------------------------------ */

static const char b64tab[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static char *b64_encode(const unsigned char *s, size_t n)
{
    size_t olen = 4 * ((n + 2) / 3), i;
    char *out = (char *)malloc(olen + 1), *p = out;
    if (!out)
        return NULL;
    for (i = 0; i + 2 < n; i += 3) {
        unsigned v = ((unsigned)s[i] << 16) | ((unsigned)s[i + 1] << 8) | s[i + 2];
        *p++ = b64tab[(v >> 18) & 63];
        *p++ = b64tab[(v >> 12) & 63];
        *p++ = b64tab[(v >> 6) & 63];
        *p++ = b64tab[v & 63];
    }
    if (i + 1 == n) {
        unsigned v = (unsigned)s[i] << 16;
        *p++ = b64tab[(v >> 18) & 63];
        *p++ = b64tab[(v >> 12) & 63];
        *p++ = '=';
        *p++ = '=';
    } else if (i + 2 == n) {
        unsigned v = ((unsigned)s[i] << 16) | ((unsigned)s[i + 1] << 8);
        *p++ = b64tab[(v >> 18) & 63];
        *p++ = b64tab[(v >> 12) & 63];
        *p++ = b64tab[(v >> 6) & 63];
        *p++ = '=';
    }
    *p = '\0';
    return out;
}

typedef struct {
    char  *p;
    size_t len, cap;
} sbuf;

static int sb_add(sbuf *b, const char *s, size_t n)
{
    if (b->len + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 512;
        char *q;
        while (cap < b->len + n + 1)
            cap *= 2;
        q = (char *)realloc(b->p, cap);
        if (!q)
            return -1;
        b->p = q;
        b->cap = cap;
    }
    memcpy(b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = '\0';
    return 0;
}

static int sb_adds(sbuf *b, const char *s)
{
    return sb_add(b, s, strlen(s));
}

/* ------------------------------------------------------------------ */
/* start / stop                                                        */
/* ------------------------------------------------------------------ */

static int h_resolve(void)
{
    H.sapi_startup = (fn_sapi_startup)JHP_DLSYM(H.lib, "sapi_startup");
    H.module_startup = (fn_module_startup)JHP_DLSYM(H.lib, "php_module_startup");
    H.request_startup = (fn_request_startup)JHP_DLSYM(H.lib, "php_request_startup");
    H.request_shutdown = (fn_request_shutdown)JHP_DLSYM(H.lib, "php_request_shutdown");
    H.module_shutdown = (fn_module_shutdown)JHP_DLSYM(H.lib, "php_module_shutdown");
    H.eval_string = (fn_eval_string)JHP_DLSYM(H.lib, "zend_eval_string");
    if (!H.sapi_startup || !H.module_startup || !H.request_startup ||
        !H.request_shutdown || !H.module_shutdown || !H.eval_string) {
        h_set_error("php runtime does not export the Zend entry points JHP needs "
                    "(sapi_startup / php_module_startup / php_request_* / "
                    "zend_eval_string)");
        return -1;
    }
    return 0;
}

/* append one `extension=` line, normalising the three spellings people use
   ("openssl", "php_openssl", "php_openssl.dll") to the platform's file name:
   php_openssl.dll on Windows, openssl.so elsewhere */
static int h_add_extension(sbuf *ini, const char *name, size_t len)
{
    char base[300], file[320];
    size_t k = 0;

    if (len >= sizeof base)
        return 0;
    memcpy(base, name, len);
    base[len] = '\0';
    /* drop any directory part and the php_ prefix */
    for (k = len; k > 0; k--) {
        if (base[k - 1] == '/' || base[k - 1] == '\\') {
            memmove(base, base + k, len - k + 1);
            break;
        }
    }
    if (!strncmp(base, "php_", 4))
        memmove(base, base + 4, strlen(base + 4) + 1);
#if defined(_WIN32)
    {
        size_t n = strlen(base);
        if (n > 4 && !strcmp(base + n - 4, ".dll"))
            base[n - 4] = '\0';
        snprintf(file, sizeof file, "php_%s.dll", base);
    }
#else
    {
        size_t n = strlen(base);
        if (n > 3 && !strcmp(base + n - 3, ".so"))
            base[n - 3] = '\0';
        snprintf(file, sizeof file, "%s.so", base);
    }
#endif
    sb_adds(ini, "extension=");
    sb_adds(ini, file);
    sb_adds(ini, "\n");
    return 0;
}

static int h_start_locked(const char *dir, const char *exts)
{
    char path[1200];
    char iniline[64];
    sbuf ini;
    const char *e;
    int rc = -1;

    snprintf(H.dir, sizeof H.dir, "%s", dir);
    snprintf(H.exts, sizeof H.exts, "%s", exts ? exts : "");
    snprintf(path, sizeof path, "%s%c%s", dir, JHP_PATH_SEP, JHP_LIB_NAME);
#if defined(_WIN32)
    /* php8ts.dll needs vcruntime*, and php_openssl.dll needs libcrypto-3-x64.dll
       / iris.dll which sit in the PHP root, not next to jhp.exe.  LoadLibrary()
       only searches the application directory and PATH, so the PHP directory is
       registered for the rest of the process (lazy loads happen at call time,
       e.g. openssl fetching its providers). */
    SetDllDirectoryA(dir);
    H.lib = (void *)LoadLibraryExA(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
#else
    H.lib = JHP_DLOPEN(path);
#endif
    if (!H.lib) {
        h_set_error("cannot load %s", path);
        return -1;
    }
    if (h_resolve() != 0)
        return -1;

    /* ini_entries is parsed at the end of php_init_config(), i.e. after any
       php.ini, so these values win without touching the user's files */
    memset(&ini, 0, sizeof ini);
    snprintf(iniline, sizeof iniline, "extension_dir=\"%s%cext\"\n", dir, JHP_PATH_SEP);
    sb_adds(&ini, iniline);
    sb_adds(&ini,
            "memory_limit=256M\n"
            "max_execution_time=0\n"
            "display_errors=1\n"
            "display_startup_errors=1\n"
            "log_errors=0\n"
            "error_reporting=E_ALL\n"
            "date.timezone=UTC\n"
            "html_errors=0\n");
    for (e = H.exts; *e;) {
        const char *c = strchr(e, ',');
        size_t len = c ? (size_t)(c - e) : strlen(e);
        while (len && (*e == ' ' || *e == '\t')) {
            e++;
            len--;
        }
        while (len && (e[len - 1] == ' ' || e[len - 1] == '\t'))
            len--;
        if (len)
            h_add_extension(&ini, e, len);
        if (!c)
            break;
        e = c + 1;
    }
    if (!ini.p) {
        h_set_error("out of memory");
        return -1;
    }

    memset(&MOD, 0, sizeof MOD);
    MOD.name = (char *)"jhp";
    MOD.pretty_name = (char *)"JHP / PHP extension host";
    MOD.ub_write = h_ub_write;
    MOD.flush = h_flush;
    MOD.sapi_error = h_sapi_error;
    MOD.send_headers = h_send_headers;
    MOD.send_header = h_send_header;
    MOD.php_ini_ignore = 1;        /* never read a php.ini from disk */
    MOD.php_ini_ignore_cwd = 1;
    MOD.phpinfo_as_text = 1;
    {
        /* same order as sapi/embed/php_embed.c: TSRM (ZTS builds only),
           signal globals, then the SAPI.  Both are optional: a non-thread-safe
           build exports neither. */
        fn_tsrm_startup tsrm = (fn_tsrm_startup)JHP_DLSYM(H.lib, "php_tsrm_startup");
        fn_tsrm_startup sig = (fn_tsrm_startup)JHP_DLSYM(H.lib, "zend_signal_startup");
        if (tsrm && tsrm() != 0) {
            h_set_error("php_tsrm_startup() failed");
            free(ini.p);
            return -1;
        }
        if (sig)
            sig();
    }
    H.sapi_startup(&MOD);
    /* sapi_startup() deliberately zeroes sf->ini_entries (see main/SAPI.c), so
       the string has to be attached afterwards - same dance as php_embed.c.
       php_module_startup() then copies *sf again and parses it at the end of
       php_init_config(), which is why `extension=` lines work from here. */
    MOD.ini_entries = ini.p;
    if (H.module_startup(&MOD, NULL, 0) != 0) {
        h_set_error("php_module_startup() failed: check jhp.php_host.dir (%s) "
                    "and jhp.php_host.ext (%s)", dir, H.exts);
        free(ini.p);
        return -1;
    }
    H.started = 1;
    {
        /* PHP is up: remember its version for php_host_info() */
        char *v = jhp_phphost_eval("echo PHP_VERSION;");
        if (v) {
            snprintf(H.version, sizeof H.version, "%s", v);
            free(v);
        }
    }
    free(ini.p);
    rc = 0;
    return rc;
}

int jhp_phphost_start(const char *dir, const char *exts, char *err, size_t errlen)
{
    int rc;
    if (err && errlen)
        err[0] = '\0';
#ifdef _WIN32
    if (!H_lock_ready) {
        InitializeCriticalSection(&H_lock);
        H_lock_ready = 1;
    }
#endif
    H_LOCK();
    if (H.started) {
        H_UNLOCK();
        return 0;
    }
    if (!dir || !*dir) {
        h_set_error("no PHP runtime directory configured "
                    "(set jhp.php_host.dir or pass --php-host=DIR)");
        rc = -1;
    } else {
        rc = h_start_locked(dir, exts);
        if (rc != 0 && H.lib) {
            JHP_DLCLOSE(H.lib);
            H.lib = NULL;
        }
    }
    if (rc != 0 && err && errlen)
        snprintf(err, errlen, "%s", H.error);
    H_UNLOCK();
    return rc;
}

void jhp_phphost_stop(void)
{
    H_LOCK();
    if (H.started) {
        H.module_shutdown();
        H.started = 0;
    }
    if (H.lib) {
        JHP_DLCLOSE(H.lib);
        H.lib = NULL;
    }
    free(H.out);
    H.out = NULL;
    H.out_len = H.out_cap = 0;
    H_UNLOCK();
}

int jhp_phphost_active(void)
{
    return H.started;
}

const char *jhp_phphost_version(void)
{
    return H.started ? H.version : "";
}

const char *jhp_phphost_error(void)
{
    return H.error;
}

/* ------------------------------------------------------------------ */
/* eval / call                                                         */
/* ------------------------------------------------------------------ */

static char *h_eval_locked(const char *code)
{
    char *out;
    int failed;

    if (H.request_startup() != 0) {
        h_set_error("php_request_startup() failed");
        return NULL;
    }
    H.out_len = 0;
    if (H.out)
        H.out[0] = '\0';
    failed = H.eval_string(code, NULL, "jhp-php-host") != 0 ? 1 : 0;
    H.request_shutdown(NULL);
    if (failed && H.out_len == 0) {
        /* nothing was echoed: the snippet did not compile (a runtime error or
           an exception leaves its message in the buffer instead) */
        h_set_error("PHP code failed to compile");
        return NULL;
    }
    out = (char *)malloc(H.out_len + 1);
    if (out) {
        if (H.out)
            memcpy(out, H.out, H.out_len);
        out[H.out_len] = '\0';
    }
    return out;
}

char *jhp_phphost_eval(const char *code)
{
    char *out;
    if (!H.started) {
        h_set_error("PHP extension host is not running");
        return NULL;
    }
    H_LOCK();
    out = h_eval_locked(code);
    H_UNLOCK();
    return out;
}

char *jhp_phphost_call(const char *fn, const char *json_args)
{
    sbuf code;
    char *b64, *res;
    const char *p;

    if (!H.started) {
        h_set_error("PHP extension host is not running");
        return NULL;
    }
    if (!fn || !*fn) {
        h_set_error("no function name given");
        return NULL;
    }
    for (p = fn; *p; p++) {
        int ok = (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
                 (*p >= '0' && *p <= '9') || *p == '_' || *p == '\\';
        if (!ok) {
            h_set_error("function name '%s' contains unsupported characters", fn);
            return NULL;
        }
    }
    b64 = b64_encode((const unsigned char *)(json_args && *json_args ? json_args : "[]"),
                     strlen(json_args && *json_args ? json_args : "[]"));
    if (!b64) {
        h_set_error("out of memory");
        return NULL;
    }
    memset(&code, 0, sizeof code);
    /* The value crossing back is wrapped in a tagged envelope instead of plain
       JSON: PHP strings are byte strings, so json_encode() would fail on any
       binary payload. Strings travel as base64, arrays recursively, and only
       scalars are passed through. */
    sb_adds(&code,
            "$__jhp_a = json_decode(base64_decode('");
    sb_adds(&code, b64);
    sb_adds(&code,
            "'), true);\n"
            "if (!is_array($__jhp_a)) { $__jhp_a = array($__jhp_a); }\n"
            /* {"b64":"..."} in the argument list means "these raw bytes",
               so binary arguments survive the JSON hop (see php_ext_call_bytes) */
            "$__jhp_n = function ($v) use (&$__jhp_n) {\n"
            "    if (is_array($v)) {\n"
            "        if (count($v) === 1 && isset($v['b64']) && is_string($v['b64'])) {\n"
            "            return base64_decode($v['b64']);\n"
            "        }\n"
            "        foreach ($v as $__k => $__x) { $v[$__k] = $__jhp_n($__x); }\n"
            "    }\n"
            "    return $v;\n"
            "};\n"
            "$__jhp_a = $__jhp_n($__jhp_a);\n"
            "$__jhp_w = function ($v) use (&$__jhp_w) {\n"
            "    if (is_string($v)) { return array('t'=>'s','v'=>base64_encode($v)); }\n"
            "    if (is_bool($v))   { return array('t'=>'b','v'=>$v); }\n"
            "    if (is_int($v) || is_float($v)) { return array('t'=>'n','v'=>$v); }\n"
            "    if ($v === null)   { return array('t'=>'z'); }\n"
            "    if (is_array($v)) {\n"
            "        $__o = array();\n"
            "        foreach ($v as $__k => $__x) { $__o[] = array($__k, $__jhp_w($__x)); }\n"
            "        return array('t'=>'a','v'=>$__o);\n"
            "    }\n"
            "    if (is_object($v)) { return array('t'=>'o','v'=>get_class($v)); }\n"
            "    return array('t'=>'z');\n"
            "};\n"
            "$__jhp_f = '");
    sb_adds(&code, fn);
    sb_adds(&code,
            "';\n"
            "if (!function_exists($__jhp_f)) {\n"
            "    echo json_encode(array('ok'=>false,'error'=>'unknown PHP function: "
            "'.$__jhp_f), JSON_INVALID_UTF8_SUBSTITUTE);\n"
            "} else {\n"
            "    try {\n"
            "        $__jhp_r = @call_user_func_array($__jhp_f, $__jhp_a);\n"
            "        echo json_encode(array('ok'=>true,'r'=>$__jhp_w($__jhp_r)), "
            "JSON_INVALID_UTF8_SUBSTITUTE);\n"
            "    } catch (Throwable $__jhp_x) {\n"
            "        echo json_encode(array('ok'=>false,"
            "'error'=>$__jhp_x->getMessage()), JSON_INVALID_UTF8_SUBSTITUTE);\n"
            "    }\n"
            "}\n");
    free(b64);
    if (!code.p) {
        h_set_error("out of memory");
        return NULL;
    }
    res = jhp_phphost_eval(code.p);
    free(code.p);
    return res;
}

char *jhp_phphost_extensions(void)
{
    char *raw, *json, *p;
    size_t i, n = 0;

    if (!H.started)
        return NULL;
    raw = jhp_phphost_eval("$__l = get_loaded_extensions(); sort($__l); "
                           "echo implode(\"\\n\", $__l);");
    if (!raw)
        return NULL;
    json = (char *)malloc(strlen(raw) * 6 + 8);
    if (!json) {
        free(raw);
        return NULL;
    }
    p = json;
    *p++ = '[';
    for (i = 0; raw[i];) {
        size_t start = i, len;
        while (raw[i] && raw[i] != '\n')
            i++;
        len = i - start;
        if (len) {
            if (n++)
                *p++ = ',';
            *p++ = '"';
            memcpy(p, raw + start, len);
            p += len;
            *p++ = '"';
        }
        if (raw[i] == '\n')
            i++;
    }
    *p++ = ']';
    *p = '\0';
    free(raw);
    return json;
}
