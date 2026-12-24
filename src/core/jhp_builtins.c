/*
 * jhp_builtins.c - the private __jhp object handed to the JS prelude.
 * Everything PHP-ish (echo, strlen, $_GET ...) is built in JS on top of these
 * primitives, so the C side stays small and portable.
 */
#include "jhp_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static jhp_request *req_of(JSContext *ctx)
{
    return (jhp_request *)JS_GetContextOpaque(ctx);
}

/* ------------------------------------------------------------------ */
/* output                                                              */
/* ------------------------------------------------------------------ */
static JSValue js_write(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    jhp_request *r = req_of(ctx);
    const char *s;
    size_t len = 0;

    (void)this_val;
    if (argc < 1 || !r)
        return JS_NewInt32(ctx, 0);
    s = JS_ToCStringLen(ctx, &len, argv[0]);
    if (!s)
        return JS_EXCEPTION;
    jhp_sapi_write(r, s, len);
    JS_FreeCString(ctx, s);
    return JS_NewInt64(ctx, (int64_t)len);
}

/* setTimeLimit(sec) - 0 disables the engine interrupt deadline */
static JSValue js_set_time_limit(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    jhp_request *r = req_of(ctx);
    int64_t sec = 0;

    (void)this_val;
    if (!r || argc < 1)
        return JS_FALSE;
    if (JS_ToInt64(ctx, &sec, argv[0]) != 0)
        return JS_FALSE;
    r->deadline_ms = sec > 0 ? jhp_monotonic_ms() + sec * 1000 : 0;
    return JS_TRUE;
}

/* byteLength(s) - UTF-8 byte length of a JS string (PHP's strlen) */
static JSValue js_byte_length(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    const char *s;
    size_t len = 0;

    (void)this_val;
    if (argc < 1)
        return JS_NewInt32(ctx, 0);
    s = JS_ToCStringLen(ctx, &len, argv[0]);
    if (!s)
        return JS_EXCEPTION;
    JS_FreeCString(ctx, s);
    return JS_NewInt64(ctx, (int64_t)len);
}

static JSValue js_header(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    jhp_request *r = req_of(ctx);
    const char *name, *value;
    int ok;

    (void)this_val;
    if (!r || argc < 2)
        return JS_FALSE;
    name = JS_ToCString(ctx, argv[0]);
    value = JS_ToCString(ctx, argv[1]);
    if (!name || !value) {
        if (name) JS_FreeCString(ctx, name);
        if (value) JS_FreeCString(ctx, value);
        return JS_EXCEPTION;
    }
    ok = jhp_sapi_header(r, name, value);
    JS_FreeCString(ctx, name);
    JS_FreeCString(ctx, value);
    return ok ? JS_TRUE : JS_FALSE;
}

/* header_remove([name]) - drop one header, or all of them */
static JSValue js_header_remove(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    jhp_request *r = req_of(ctx);
    const char *name = NULL;
    int i, j;

    (void)this_val;
    if (!r)
        return JS_NULL;
    if (argc >= 1 && !JS_IsNull(argv[0]) && !JS_IsUndefined(argv[0]))
        name = JS_ToCString(ctx, argv[0]);
    for (i = j = 0; i < r->header_count; i++) {
        int drop = 0;
        if (!name || (r->headers[i].name && !strcasecmp(r->headers[i].name, name)))
            drop = 1;
        if (drop) {
            free(r->headers[i].name);
            free(r->headers[i].value);
            continue;
        }
        r->headers[j++] = r->headers[i];
    }
    r->header_count = j;
    if (name)
        JS_FreeCString(ctx, name);
    return JS_NULL;
}

static JSValue js_status(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    jhp_request *r = req_of(ctx);
    int32_t code = 0;

    (void)this_val;
    if (!r || argc < 1)
        return JS_FALSE;
    if (JS_ToInt32(ctx, &code, argv[0]) != 0)
        return JS_EXCEPTION;
    return jhp_sapi_status(r, code) ? JS_TRUE : JS_FALSE;
}

static JSValue js_headers_sent(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    jhp_request *r = req_of(ctx);
    (void)this_val; (void)argc; (void)argv;
    return (r && r->headers_sent) ? JS_TRUE : JS_FALSE;
}

static JSValue js_flush(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    jhp_request *r = req_of(ctx);
    (void)this_val; (void)argc; (void)argv;
    if (r)
        jhp_sapi_flush(r);
    return JS_TRUE;
}

/* ------------------------------------------------------------------ */
/* environment                                                         */
/* ------------------------------------------------------------------ */
/* every environment pair, used to build $_SERVER */
static JSValue js_env_all(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    jhp_request *r = req_of(ctx);
    JSValue obj = JS_NewObject(ctx);
    size_t i, n;

    (void)this_val; (void)argc; (void)argv;
    if (!r)
        return obj;
    n = jhp_table_count(&r->env);
    for (i = 0; i < n; i++) {
        const char *k = jhp_table_key_at(&r->env, i);
        const char *v = jhp_table_value_at(&r->env, i);
        if (k && v)
            JS_SetPropertyStr(ctx, obj, k, JS_NewString(ctx, v));
    }
    return obj;
}

static JSValue js_env(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    const char *name, *value;
    jhp_request *r = req_of(ctx);

    (void)this_val;
    if (!r || argc < 1)
        return JS_UNDEFINED;
    name = JS_ToCString(ctx, argv[0]);
    if (!name)
        return JS_EXCEPTION;
    value = jhp_table_get(&r->env, name);
    JS_FreeCString(ctx, name);
    if (!value)
        return JS_UNDEFINED;
    return JS_NewString(ctx, value);
}

static JSValue js_ini(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    const char *name, *value;
    (void)this_val;
    if (argc < 1)
        return JS_UNDEFINED;
    name = JS_ToCString(ctx, argv[0]);
    if (!name)
        return JS_EXCEPTION;
    value = jhp_ini_get(name, NULL);
    JS_FreeCString(ctx, name);
    if (!value)
        return JS_UNDEFINED;
    return JS_NewString(ctx, value);
}

/* setIni(key, value) - ini_set() on the JS side keeps the old value */
static JSValue js_set_ini(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    const char *k, *v;
    int ok;

    (void)this_val;
    if (argc < 2)
        return JS_FALSE;
    k = JS_ToCString(ctx, argv[0]);
    v = JS_ToCString(ctx, argv[1]);
    if (!k || !v) {
        if (k) JS_FreeCString(ctx, k);
        if (v) JS_FreeCString(ctx, v);
        return JS_EXCEPTION;
    }
    ok = jhp_ini_set(k, v);
    JS_FreeCString(ctx, k);
    JS_FreeCString(ctx, v);
    return ok == 0 ? JS_TRUE : JS_FALSE;
}

static JSValue js_script_path(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    jhp_request *r = req_of(ctx);
    (void)this_val; (void)argc; (void)argv;
    return JS_NewString(ctx, (r && r->primary_file) ? r->primary_file : "");
}

static JSValue js_log(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    const char *msg;
    int level = JHP_LOG_INFO;
    (void)this_val;
    if (argc >= 2) {
        int32_t lv = 1;
        JS_ToInt32(ctx, &lv, argv[0]);
        level = lv;
        msg = JS_ToCString(ctx, argv[1]);
    } else if (argc == 1) {
        msg = JS_ToCString(ctx, argv[0]);
    } else {
        return JS_UNDEFINED;
    }
    if (!msg)
        return JS_EXCEPTION;
    jhp_log(level, "%s", msg);
    JS_FreeCString(ctx, msg);
    return JS_UNDEFINED;
}

/* ------------------------------------------------------------------ */
/* body / request info                                                 */
/* ------------------------------------------------------------------ */
static JSValue js_raw_body(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    jhp_request *r = req_of(ctx);
    (void)this_val; (void)argc; (void)argv;
    if (!r || !r->body)
        return JS_NewString(ctx, "");
    return JS_NewStringLen(ctx, r->body, r->body_len);
}

static const char b64chars[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static JSValue js_body_base64(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    jhp_request *r = req_of(ctx);
    jhp_buf b;
    size_t i;
    JSValue ret;

    (void)this_val; (void)argc; (void)argv;
    if (!r || !r->body)
        return JS_NewString(ctx, "");
    jhp_buf_init(&b);
    for (i = 0; i + 2 < r->body_len; i += 3) {
        unsigned v = ((unsigned char)r->body[i] << 16) |
                     ((unsigned char)r->body[i + 1] << 8) | (unsigned char)r->body[i + 2];
        char out[4];
        out[0] = b64chars[(v >> 18) & 63];
        out[1] = b64chars[(v >> 12) & 63];
        out[2] = b64chars[(v >> 6) & 63];
        out[3] = b64chars[v & 63];
        jhp_buf_append(&b, out, 4);
    }
    if (i < r->body_len) {
        unsigned v = (unsigned char)r->body[i] << 16;
        char out[4];
        if (i + 1 < r->body_len)
            v |= (unsigned char)r->body[i + 1] << 8;
        out[0] = b64chars[(v >> 18) & 63];
        out[1] = b64chars[(v >> 12) & 63];
        out[2] = (i + 1 < r->body_len) ? b64chars[(v >> 6) & 63] : '=';
        out[3] = '=';
        jhp_buf_append(&b, out, 4);
    }
    ret = JS_NewStringLen(ctx, b.data ? b.data : "", b.len);
    jhp_buf_free(&b);
    return ret;
}

static JSValue js_content_type(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    jhp_request *r = req_of(ctx);
    const char *ct;
    (void)this_val; (void)argc; (void)argv;
    ct = r ? jhp_table_get(&r->env, "CONTENT_TYPE") : NULL;
    return JS_NewString(ctx, ct ? ct : "");
}

static JSValue js_multipart(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    jhp_request *r = req_of(ctx);
    const char *ct;
    (void)this_val; (void)argc; (void)argv;
    ct = r ? jhp_table_get(&r->env, "CONTENT_TYPE") : NULL;
    if (!ct || !strstr(ct, "multipart/form-data")) {
        JSValue empty = JS_NewObject(ctx);
        JS_SetPropertyStr(ctx, empty, "fields", JS_NewArray(ctx));
        JS_SetPropertyStr(ctx, empty, "files", JS_NewArray(ctx));
        return empty;
    }
    return jhp_parse_multipart(ctx, r, ct);
}

/* ------------------------------------------------------------------ */
/* runtime include: __jhp.include(path[, fromFile[, once]]).
   [fromFile] is the file that contains the include statement (the compiler
   passes it), so a computed path resolves exactly like a literal one.
   Returns the resolved path on success, 0 when the file is missing. */
static JSValue js_current_file(JSContext *ctx, JSValueConst this_val, int argc,
                               JSValueConst *argv)
{
    jhp_request *r = req_of(ctx);
    const char *cur = jhp_request_current_file(r);

    (void)this_val;
    (void)argc;
    (void)argv;
    return JS_NewString(ctx, cur ? cur : "");
}

static JSValue js_current_dir(JSContext *ctx, JSValueConst this_val, int argc,
                              JSValueConst *argv)
{
    jhp_request *r = req_of(ctx);
    char *dir = jhp_request_current_dir(r);
    JSValue v;

    (void)this_val;
    (void)argc;
    (void)argv;
    v = JS_NewString(ctx, dir ? dir : "");
    free(dir);
    return v;
}

static JSValue js_include(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    jhp_request *r = req_of(ctx);
    const char *path;
    const char *from = NULL;
    const char *from_js = NULL;
    char *full;
    int ok, once = 0;
    JSValue ret;

    (void)this_val;
    if (!r || argc < 1)
        return JS_NewInt32(ctx, 0);
    path = JS_ToCString(ctx, argv[0]);
    if (!path)
        return JS_EXCEPTION;
    if (argc > 1 && !JS_IsUndefined(argv[1]) && !JS_IsNull(argv[1])) {
        from_js = JS_ToCString(ctx, argv[1]);
        if (!from_js) {
            JS_FreeCString(ctx, path);
            return JS_EXCEPTION;
        }
        from = from_js;
    }
    if (argc > 2)
        once = JS_ToBool(ctx, argv[2]) > 0;
    if (!from || !*from) {
        /* no explicit origin: resolve against the file that is executing,
           so a relative path inside an included file stays relative to it */
        const char *cur = jhp_request_current_file(r);
        if (cur && *cur)
            from = cur;
    }
    full = jhp_resolve_include(r, path, from);
    JS_FreeCString(ctx, path);
    if (from_js)
        JS_FreeCString(ctx, from_js);
    if (!full)
        return JS_NewInt32(ctx, 0);
    if (once && !jhp_request_mark_included(r, full)) {
        ret = JS_NewString(ctx, full);   /* already pulled in, report success */
        free(full);
        return ret;
    }
    if (r->include_depth >= JHP_MAX_INCLUDE_DEPTH) {
        free(full);
        return jhp_throw(ctx, "include nesting too deep");
    }
    if (!jhp_path_is_file(full)) {
        free(full);
        return JS_NewInt32(ctx, 0);
    }
    r->include_depth++;
    ok = jhp_run_file(r, full, 1) == 0;
    r->include_depth--;
    if (r->exit_code >= 0) {
        /* exit()/die() inside an included file has to unwind the caller too */
        JSValue o = JS_NewObject(ctx);
        free(full);
        JS_SetPropertyStr(ctx, o, "__jhpExit", JS_TRUE);
        JS_SetPropertyStr(ctx, o, "code", JS_NewInt32(ctx, r->exit_code));
        return JS_Throw(ctx, o);
    }
    if (!ok) {
        free(full);
        return JS_NewInt32(ctx, 0);
    }
    ret = JS_NewString(ctx, full);
    free(full);
    return ret;
}

static JSValue js_memory(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    JSMemoryUsage u;
    JSValue obj;
    (void)this_val; (void)argc; (void)argv;
    memset(&u, 0, sizeof(u));
    JS_ComputeMemoryUsage(JS_GetRuntime(ctx), &u);
    obj = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, obj, "malloc_size", JS_NewInt64(ctx, (int64_t)u.malloc_size));
    JS_SetPropertyStr(ctx, obj, "malloc_count", JS_NewInt64(ctx, (int64_t)u.malloc_count));
    JS_SetPropertyStr(ctx, obj, "memory_used_size", JS_NewInt64(ctx, (int64_t)u.memory_used_size));
    return obj;
}

/* ------------------------------------------------------------------ */
/* installation                                                        */
/* ------------------------------------------------------------------ */
static void set_fn(JSContext *ctx, JSValueConst obj, const char *name, JSCFunction *fn, int argc)
{
    JS_SetPropertyStr(ctx, obj, name, JS_NewCFunction(ctx, fn, name, argc));
}

int jhp_install_builtins(JSContext *ctx, jhp_request *r)
{
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue jhp = JS_NewObject(ctx);

    set_fn(ctx, jhp, "write", js_write, 1);
    set_fn(ctx, jhp, "header", js_header, 2);
    set_fn(ctx, jhp, "headerRemove", js_header_remove, 1);
    set_fn(ctx, jhp, "status", js_status, 1);
    set_fn(ctx, jhp, "headersSent", js_headers_sent, 0);
    set_fn(ctx, jhp, "flush", js_flush, 0);
    set_fn(ctx, jhp, "env", js_env, 1);
    set_fn(ctx, jhp, "envAll", js_env_all, 0);
    set_fn(ctx, jhp, "ini", js_ini, 1);
    set_fn(ctx, jhp, "setIni", js_set_ini, 2);
    set_fn(ctx, jhp, "scriptPath", js_script_path, 0);
    set_fn(ctx, jhp, "log", js_log, 2);
    set_fn(ctx, jhp, "rawBody", js_raw_body, 0);
    set_fn(ctx, jhp, "bodyBase64", js_body_base64, 0);
    set_fn(ctx, jhp, "contentType", js_content_type, 0);
    set_fn(ctx, jhp, "multipart", js_multipart, 0);
    set_fn(ctx, jhp, "include", js_include, 1);
    set_fn(ctx, jhp, "currentFile", js_current_file, 0);
    set_fn(ctx, jhp, "currentDir", js_current_dir, 0);
    set_fn(ctx, jhp, "memory", js_memory, 0);
    set_fn(ctx, jhp, "setTimeLimit", js_set_time_limit, 1);
    set_fn(ctx, jhp, "byteLength", js_byte_length, 1);

    JS_SetPropertyStr(ctx, global, "__jhp", jhp);
    JS_FreeValue(ctx, global);

    if (jhp_install_fs(ctx, r) != 0 || jhp_install_sys(ctx, r) != 0 ||
        jhp_install_os(ctx) != 0 ||
        jhp_install_hash(ctx) != 0 || jhp_install_zlib(ctx) != 0 || jhp_install_net(ctx, r) != 0 || jhp_install_proc(ctx, r) != 0 || jhp_install_http(ctx, r) != 0) {
        return -1;
    }
    return 0;
}
