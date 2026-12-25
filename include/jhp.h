/*
 * jhp.h - public C API of the JHP runtime.
 *
 * JHP is a template engine / scripting runtime that runs JavaScript (QuickJS)
 * inside PHP-like "<?js ... js?>" tags.  This header is what SAPI front-ends
 * (jhp.exe, jhp-cgi.exe, jhp-fpm.exe, jhp8apache2_4.dll) link against, and it
 * also declares the extension ABI used by ext/jhp_*.dll modules.
 */
#ifndef JHP_H
#define JHP_H

#include <stddef.h>
#include <stdint.h>

#include "jhp_export.h"

#ifdef __cplusplus
extern "C" {
#endif

#define JHP_VERSION       "0.10.1"
#define JHP_API_VERSION   20261225u
#define JHP_MODULE_ABI    20261223u

/* ------------------------------------------------------------------ */
/* logging                                                             */
/* ------------------------------------------------------------------ */
enum {
    JHP_LOG_DEBUG = 0,
    JHP_LOG_INFO  = 1,
    JHP_LOG_WARN  = 2,
    JHP_LOG_ERROR = 3
};
typedef void (*jhp_log_fn)(int level, const char *message, void *ud);

JHP_API void        jhp_set_logger(jhp_log_fn fn, void *ud);
JHP_API void        jhp_log(int level, const char *fmt, ...);
JHP_API const char *jhp_version(void);
JHP_API const char *jhp_build_id(void);

/* ------------------------------------------------------------------ */
/* startup / shutdown / ini                                            */
/* ------------------------------------------------------------------ */
JHP_API int         jhp_startup(const char *ini_path);
JHP_API void        jhp_shutdown(void);
JHP_API int         jhp_is_started(void);
/* 1 when the runtime was built thread safe (jhp8ts) */
JHP_API int         jhp_is_thread_safe(void);
/* free the calling thread's QuickJS runtime (web workers call this on exit) */
JHP_API void        jhp_thread_cleanup(void);

JHP_API const char *jhp_ini_get(const char *key, const char *dflt);
JHP_API int         jhp_ini_set(const char *key, const char *value);
JHP_API long        jhp_ini_get_long(const char *key, long dflt);
/* "64M" / "512K" / plain bytes -> size in bytes; [dflt] when unset */
JHP_API int         jhp_ini_get_size(const char *key, long long dflt);
JHP_API int         jhp_ini_get_bool(const char *key, int dflt);
JHP_API int         jhp_ini_parse_file(const char *path);
JHP_API int         jhp_ini_parse_string(const char *text, size_t len);

/* number of loaded extension modules / their names (for -m) */
JHP_API int         jhp_module_count(void);
JHP_API const char *jhp_module_name(int index);
JHP_API const char *jhp_module_version(int index);

/* ------------------------------------------------------------------ */
/* SAPI interface implemented by every front-end                       */
/* ------------------------------------------------------------------ */
typedef struct jhp_sapi {
    const char *name;
    /* write body bytes; returns bytes accepted */
    size_t (*write)(void *ud, const char *buf, size_t len);
    /* called once, before the first body byte */
    int    (*header)(void *ud, const char *name, const char *value);
    int    (*status)(void *ud, int code);
    int    (*flush)(void *ud);
    void  *ud;
} jhp_sapi;

/* ------------------------------------------------------------------ */
/* per request object                                                  */
/* ------------------------------------------------------------------ */
typedef struct jhp_request jhp_request;

JHP_API jhp_request *jhp_request_begin(const jhp_sapi *sapi);
JHP_API int          jhp_request_execute(jhp_request *r, const char *filename);
/* run raw JavaScript (already inside the "<?js" context), e.g. for "jhp -r" */
JHP_API int          jhp_request_execute_js(jhp_request *r, const char *code, const char *name);
/* evaluate JavaScript and return a malloc'd string of the result (or NULL) */
JHP_API char *       jhp_request_eval_string(jhp_request *r, const char *code);
/* compile a template without running it; returns 0 when it parses */
JHP_API int          jhp_lint_file(const char *path, char *err, size_t errlen);
JHP_API void         jhp_request_end(jhp_request *r);

JHP_API int          jhp_request_set_env(jhp_request *r, const char *name, const char *value);
/* copy the process environment into the request, so $_SERVER/$_ENV/getenv()
   agree in SAPIs that do not receive a CGI-style environment (jhp, jhp-cgi -f) */
JHP_API void         jhp_request_import_environ(jhp_request *r);
JHP_API int          jhp_request_set_body(jhp_request *r, const char *data, size_t len);
JHP_API int          jhp_request_add_header(jhp_request *r, const char *name, const char *value);
JHP_API int          jhp_request_set_argv(jhp_request *r, int argc, const char *const *argv);

JHP_API int          jhp_request_status(jhp_request *r);
JHP_API const char  *jhp_request_error(jhp_request *r);
JHP_API int          jhp_request_headers_sent(jhp_request *r);
JHP_API int          jhp_request_exit_code(jhp_request *r);
JHP_API const char  *jhp_request_env(jhp_request *r, const char *name);

/* ------------------------------------------------------------------ */
/* extension ABI                                                       */
/* ------------------------------------------------------------------ */
struct JSContext;
struct JSValue;

typedef struct jhp_args {
    struct JSContext *ctx;
    int               argc;
    struct JSValue   *argv;      /* array of argc JSValue, borrowed */
    jhp_request      *request;   /* may be NULL during module startup */
} jhp_args;

typedef struct JSValue (*jhp_ext_func)(jhp_args *args);

typedef struct jhp_function_entry {
    const char  *name;
    jhp_ext_func handler;
    int          argc;      /* advisory arity, like PHP's arginfo */
} jhp_function_entry;

typedef struct jhp_module {
    unsigned int               abi_version;   /* must equal JHP_MODULE_ABI */
    const char                *name;
    const char                *version;
    int  (*module_startup)(void);
    int  (*request_startup)(jhp_request *r);
    void (*request_shutdown)(jhp_request *r);
    void (*module_shutdown)(void);
    const jhp_function_entry  *functions;     /* NULL-terminated by name==NULL */
    void                      *reserved[4];
} jhp_module;

/* Every extension DLL exports exactly this symbol. */
JHP_MODULE_EXPORT jhp_module *jhp_module_entry(void);

/* helpers used by extensions, implemented in the core */
JHP_API struct JSContext *jhp_request_context(jhp_request *r);

/* argument / return helpers (need quickjs.h types, see jhp_ext.h) */
JHP_API const char *jhp_arg_string(jhp_args *a, int idx, size_t *len);
JHP_API double      jhp_arg_double(jhp_args *a, int idx, double dflt);
JHP_API int64_t     jhp_arg_int(jhp_args *a, int idx, int64_t dflt);
JHP_API int         jhp_arg_bool(jhp_args *a, int idx, int dflt);
JHP_API int         jhp_arg_is_undefined(jhp_args *a, int idx);
JHP_API int         jhp_arg_count(jhp_args *a);

/* runtime services available to extensions */
JHP_API char       *jhp_read_file(const char *path, size_t *out_len);
JHP_API int         jhp_write_file(const char *path, const char *data, size_t len);
JHP_API int         jhp_write_file_mode(const char *path, const char *data, size_t len, int mode);
JHP_API char       *jhp_temp_dir(void);
JHP_API int64_t     jhp_now_ms(void);
/* OS CSPRNG only: returns 0 on success, -1 when no entropy source works.
   There is no rand() fallback - a silent fallback would make session ids,
   salts and upload names predictable. */
JHP_API int         jhp_random_bytes(unsigned char *buf, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* JHP_H */
