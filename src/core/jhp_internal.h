/* jhp_internal.h - internal declarations shared by the runtime sources */
#ifndef JHP_INTERNAL_H
#define JHP_INTERNAL_H

#include <stdint.h>

#include "jhp.h"
#include "jhp_buf.h"
#include "jhp_table.h"
#include "jhp_util.h"
#include "quickjs.h"

#define JHP_MAX_INCLUDE_DEPTH 24
#define JHP_ERRBUF 2048

typedef struct {
    char *name;
    char *value;
} jhp_header_line;

typedef struct jhp_file_handle {
    void *fp;               /* FILE* */
    int   used;
    int   kind;             /* JHP_HANDLE_FILE / JHP_HANDLE_PROC */
} jhp_file_handle;

#define JHP_HANDLE_FILE 0
#define JHP_HANDLE_PROC 1

/* one entry of the generated-line -> template-line map: line 1 of [path]
   appears at generated line [gen_start] */
typedef struct jhp_map_seg {
    int   gen_start;
    char *path;
} jhp_map_seg;

/* every compiled unit of a request keeps its own map, so a stack trace still
   points at the template when jhp.template.cache=0 (the compile cache used to
   be the only place the map was stored) */
typedef struct jhp_src_map {
    char        *path;
    jhp_map_seg *segs;
    int          nsegs;
    struct jhp_src_map *next;
} jhp_src_map;

struct jhp_request {
    const jhp_sapi *sapi;

    JSRuntime *rt;
    JSContext *ctx;

    jhp_table  env;            /* SCRIPT_FILENAME, REQUEST_METHOD, HTTP_* ... */
    char      *body;
    size_t     body_len;

    char     **argv;
    int        argc;

    char      *primary_file;
    char      *script_dir;
    char      *cwd_before;

    jhp_header_line *headers;   /* outgoing headers */
    int        header_count;
    int        header_cap;

    int        booted;          /* __jhp_boot already ran */
    int        vcwd;            /* resolve relative paths against script_dir
                                   instead of chdir() (threaded SAPIs) */
    int        status_code;
    int        status_set;
    int        headers_sent;
    int        no_content_type;
    int        exit_code;       /* -1 = running normally */
    int        failed;
    char       error[JHP_ERRBUF];

    int64_t    start_ms;
    int64_t    deadline_ms;
    int        include_depth;
    char     **tpl_stack;       /* current template per nesting level (include_file) */
    int        tpl_depth;
    int        tpl_cap;
    int        in_shutdown;

    jhp_file_handle *files;
    int        file_count;
    int        file_cap;

    void     **ext_data;
    int        ext_data_count;

    char     **uploads;         /* temp files created for $_FILES, removed at end */
    int        upload_count;
    int        upload_cap;

    jhp_src_map *src_maps;      /* one per compiled unit, lives with the request */
    char     **included;        /* files already pulled in by include_once */
    int        included_count;
    int        included_cap;
};

/* ---- engine (jhp_engine.c) ---- */
JHP_API JSRuntime  *jhp_engine_runtime(void);
JSContext  *jhp_engine_new_context(jhp_request *r);
void        jhp_engine_drop_context(jhp_request *r);
int         jhp_engine_load_extensions(void);
void        jhp_engine_unload_extensions(void);
int         jhp_engine_interrupt(JSContext *ctx, void *opaque);

/* ---- ini (jhp_ini.c) ---- */
void        jhp_ini_defaults(void);
void        jhp_ini_apply_overrides(void);
void        jhp_ini_free(void);
int         jhp_ini_extension_count(void);
const char *jhp_ini_extension_at(int i);

/* ---- global lock (jhp_engine.c) ---- */
void        jhp_lock(void);
void        jhp_unlock(void);

/* ---- template compiler (jhp_compile.c) ---- */
int         jhp_compile_template(jhp_request *r, const char *path, jhp_buf *out,
                                 char *err, size_t errlen);
char       *jhp_compile_cache_get(const char *path, int64_t mtime, size_t *len);
void        jhp_compile_cache_put(const char *path, int64_t mtime, const char *src,
                                  size_t len, char *const *deps, int ndeps);
void        jhp_compile_cache_flush(void);
void        jhp_compile_cache_init(void);
void        jhp_request_note_upload(jhp_request *r, const char *path);
int         jhp_compile_snippet(jhp_request *r, const char *code, size_t len,
                               const char *origin, jhp_buf *out,
                               char *err, size_t errlen);
int         jhp_compile_map_line(const char *path, int gen_line, char **out_path,
                                 int *out_line);
/* request-local copy of a compiled unit's line map */
void        jhp_request_map_set(jhp_request *r, const char *path,
                                const jhp_map_seg *segs, int nsegs);
/* generated line of [path] -> template file and line; request maps win, the
   compile cache is the fallback */
int         jhp_map_line(jhp_request *r, const char *path, int gen_line,
                         char **out_path, int *out_line);

/* ---- request / output (jhp_request.c) ---- */
int         jhp_sapi_write(jhp_request *r, const char *buf, size_t len);
int         jhp_sapi_header(jhp_request *r, const char *name, const char *value);
int         jhp_sapi_status(jhp_request *r, int code);
int         jhp_sapi_flush(jhp_request *r);
int         jhp_sapi_send_headers(jhp_request *r);
void        jhp_sapi_finish(jhp_request *r);
void        jhp_request_fail(jhp_request *r, const char *fmt, ...);
/* resolve a path against the script directory when a virtual cwd is active */
char       *jhp_request_resolve(const jhp_request *r, const char *path);
/* include lookup: absolute, then the including file's directory, then
   jhp.include_path, then the main script's directory, then the cwd */
char       *jhp_resolve_include(jhp_request *r, const char *inc, const char *from_file);
/* returns 1 the first time [path] is seen for this request, 0 afterwards */
int         jhp_request_mark_included(jhp_request *r, const char *path);

/* ---- builtins ---- */
int         jhp_install_builtins(JSContext *ctx, jhp_request *r);
int         jhp_request_boot(jhp_request *r);
int         jhp_install_superglobals(JSContext *ctx, jhp_request *r);
JSValue     jhp_parse_multipart(JSContext *ctx, jhp_request *r, const char *ctype);

/* std primitive groups installed on the private __jhp object */
int         jhp_install_fs(JSContext *ctx, jhp_request *r);
int         jhp_install_sys(JSContext *ctx, jhp_request *r);
int         jhp_install_os(JSContext *ctx);
int         jhp_install_hash(JSContext *ctx);
int         jhp_install_zlib(JSContext *ctx);
int         jhp_install_net(JSContext *ctx, jhp_request *r);
int         jhp_install_proc(JSContext *ctx, jhp_request *r);
int         jhp_file_slot(jhp_request *r, FILE *f);
int         jhp_file_slot_kind(jhp_request *r, FILE *f, int kind);
int         jhp_install_http(JSContext *ctx, jhp_request *r);

/* util */
char       *jhp_js_to_string(JSContext *ctx, JSValueConst v, size_t *len);
JSValue     jhp_throw(JSContext *ctx, const char *fmt, ...);
int         jhp_js_set(JSContext *ctx, JSValueConst obj, const char *name, JSValue v);
void        jhp_run_prelude(JSContext *ctx, jhp_request *r);
int         jhp_run_file(jhp_request *r, const char *path, int is_include);
/* the file whose template is executing right now (include_file() resolves
   relative paths against its directory) */
const char *jhp_request_current_file(const jhp_request *r);
char       *jhp_request_current_dir(const jhp_request *r);

#endif /* JHP_INTERNAL_H */
