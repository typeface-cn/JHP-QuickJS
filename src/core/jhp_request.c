/*
 * jhp_request.c - request lifecycle, output/header plumbing and script
 * execution.  This is the layer every SAPI talks to.
 */
#include <stdarg.h>
#ifdef _WIN32
#  include <direct.h>          /* _getcwd/_chdir; MSVC has no getcwd() */
#  define JHP_GETCWD _getcwd
#  define pclose _pclose      /* popen() streams must be closed with pclose() */
#else
#  include <unistd.h>
#  define JHP_GETCWD getcwd
#endif
#include "jhp_internal.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* helpers                                                             */
/* ------------------------------------------------------------------ */
int jhp_js_set(JSContext *ctx, JSValueConst obj, const char *name, JSValue v)
{
    return JS_SetPropertyStr(ctx, obj, name, v);
}

char *jhp_js_to_string(JSContext *ctx, JSValueConst v, size_t *len)
{
    size_t n = 0;
    const char *s = JS_ToCStringLen(ctx, &n, v);
    char *copy;
    if (!s)
        return NULL;
    copy = jhp_strndup(s, n);      /* binary safe: no early NUL cut */
    JS_FreeCString(ctx, s);
    if (copy && len)
        *len = n;
    return copy;
}

JSValue jhp_throw(JSContext *ctx, const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    return JS_ThrowTypeError(ctx, "%s", buf);
}

void jhp_request_fail(jhp_request *r, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(r->error, sizeof(r->error), fmt, ap);
    va_end(ap);
    r->failed = 1;
}

/* ------------------------------------------------------------------ */
/* env / body / headers                                                */
/* ------------------------------------------------------------------ */
int jhp_request_set_env(jhp_request *r, const char *name, const char *value)
{
    if (!r || !name)
        return -1;
    return jhp_table_set(&r->env, name, value ? value : "");
}

const char *jhp_request_env(jhp_request *r, const char *name)
{
    return r ? jhp_table_get(&r->env, name) : NULL;
}

void jhp_request_import_environ(jhp_request *r)
{
    char **e;
    if (!r)
        return;
#ifdef _WIN32
    /* <stdlib.h> already declares _environ with the CRT's linkage; declaring it
       again is what MSVC reports as C4273 */
    e = _environ;
#else
    extern char **environ;
    e = environ;
#endif
    for (; e && *e; e++) {
        const char *eq = strchr(*e, '=');
        char name[256];
        size_t n;
        if (!eq)
            continue;
        n = (size_t)(eq - *e);
        if (n == 0 || n >= sizeof(name))
            continue;
        memcpy(name, *e, n);
        name[n] = '\0';
        jhp_request_set_env(r, name, eq + 1);
    }
}

int jhp_request_set_body(jhp_request *r, const char *data, size_t len)
{
    char *copy;
    if (!r)
        return -1;
    copy = (char *)malloc(len + 1);
    if (!copy)
        return -1;
    if (len)
        memcpy(copy, data, len);
    copy[len] = '\0';
    free(r->body);
    r->body = copy;
    r->body_len = len;
    return 0;
}

/* a header line is "name: value": CR/LF in either part would let a template
   split the response (or, with the CGI/FPM SAPIs, inject extra headers), so
   such calls fail the same way PHP 8 does */
static int header_text_ok(const char *s, int is_name)
{
    for (; *s; s++) {
        if (*s == '\r' || *s == '\n' || *s == '\0')
            return 0;
        if (is_name && *s == ':')
            return 0;
    }
    return 1;
}

int jhp_request_add_header(jhp_request *r, const char *name, const char *value){
    if (!r || !name)
        return -1;
    if (!header_text_ok(name, 1) || !header_text_ok(value ? value : "", 0))
        return -1;
    if (r->header_count == r->header_cap) {
        int ncap = r->header_cap ? r->header_cap * 2 : 8;
        jhp_header_line *nh = (jhp_header_line *)realloc(
            r->headers, (size_t)ncap * sizeof(jhp_header_line));
        if (!nh)
            return -1;
        r->headers = nh;
        r->header_cap = ncap;
    }
    {
        char *n = jhp_xstrdup(name);
        char *v = jhp_xstrdup(value ? value : "");
        if (!n || !v) {
            free(n);
            free(v);
            return -1;
        }
        r->headers[r->header_count].name = n;
        r->headers[r->header_count].value = v;
    }
    r->header_count++;
    return 0;
}

int jhp_request_set_argv(jhp_request *r, int argc, const char *const *argv)
{
    int i;
    if (!r || argc < 0)
        return -1;
    r->argv = (char **)calloc((size_t)(argc ? argc : 1), sizeof(char *));
    if (!r->argv)
        return -1;
    for (i = 0; i < argc; i++)
        r->argv[i] = jhp_xstrdup(argv[i] ? argv[i] : "");
    r->argc = argc;
    return 0;
}

/* ------------------------------------------------------------------ */
/* response                                                            */
/* ------------------------------------------------------------------ */
int jhp_sapi_header(jhp_request *r, const char *name, const char *value)
{
    int i;

    if (!r || !name || !header_text_ok(name, 1) || !header_text_ok(value ? value : "", 0))
        return 0;
    if (r->headers_sent)
        return 0;
    if (!strcasecmp(name, "Status") || !strcasecmp(name, "HTTP/1.1")) {
        /* "HTTP/1.1 404 Not Found" style, tolerated for compatibility */
        const char *p = value;
        while (*p && !isdigit((unsigned char)*p))
            p++;
        if (*p) {
            r->status_code = atoi(p);
            r->status_set = 1;
        }
        return 1;
    }
    if (!strcasecmp(name, "Content-Type"))
        r->no_content_type = 0;
    if (strcasecmp(name, "Set-Cookie")) {
        for (i = 0; i < r->header_count; i++) {
            if (!strcasecmp(r->headers[i].name, name)) {
                char *v = jhp_xstrdup(value ? value : "");
                if (!v)
                    return 0;
                free(r->headers[i].value);
                r->headers[i].value = v;
                return 1;
            }
        }
    }
    return jhp_request_add_header(r, name, value) == 0;
}

int jhp_sapi_status(jhp_request *r, int code)
{
    if (!r || r->headers_sent)
        return 0;
    r->status_code = code;
    r->status_set = 1;
    return 1;
}

int jhp_sapi_send_headers(jhp_request *r)
{
    int i, has_ct = 0;
    char ct[256];

    if (r->headers_sent)
        return 0;
    if (!r->status_set) {
        r->status_code = 200;
        r->status_set = 1;
    }
    for (i = 0; i < r->header_count; i++) {
        if (!strcasecmp(r->headers[i].name, "Content-Type"))
            has_ct = 1;
    }
    if (r->sapi && r->sapi->status)
        r->sapi->status(r->sapi->ud, r->status_code);
    if (!has_ct && !r->no_content_type) {
        snprintf(ct, sizeof(ct), "%s; charset=%s",
                 jhp_ini_get("jhp.default_mimetype", "text/html"),
                 jhp_ini_get("jhp.default_charset", "UTF-8"));
        if (r->sapi && r->sapi->header)
            r->sapi->header(r->sapi->ud, "Content-Type", ct);
    }
    for (i = 0; i < r->header_count; i++) {
        if (r->sapi && r->sapi->header)
            r->sapi->header(r->sapi->ud, r->headers[i].name, r->headers[i].value);
    }
    r->headers_sent = 1;
    return 1;
}

int jhp_sapi_write(jhp_request *r, const char *buf, size_t len)
{
    if (!r || !len)
        return 0;
    if (!r->headers_sent)
        jhp_sapi_send_headers(r);
    if (r->sapi && r->sapi->write)
        return (int)r->sapi->write(r->sapi->ud, buf, len);
    return 0;
}

int jhp_sapi_flush(jhp_request *r)
{
    if (!r)
        return 0;
    if (!r->headers_sent)
        jhp_sapi_send_headers(r);
    if (r->sapi && r->sapi->flush)
        r->sapi->flush(r->sapi->ud);
    return 1;
}

void jhp_sapi_finish(jhp_request *r)
{
    if (!r)
        return;
    if (!r->headers_sent)
        jhp_sapi_send_headers(r);
    if (r->sapi && r->sapi->flush)
        r->sapi->flush(r->sapi->ud);
}

int jhp_request_status(jhp_request *r)
{
    return r ? r->status_code : 0;
}

const char *jhp_request_error(jhp_request *r)
{
    return r ? r->error : NULL;
}

int jhp_request_exit_code(jhp_request *r)
{
    return r ? r->exit_code : -1;
}

int jhp_request_headers_sent(jhp_request *r)
{
    return r ? r->headers_sent : 0;
}

/* ------------------------------------------------------------------ */
/* errors                                                              */
/* ------------------------------------------------------------------ */
/* rewrite "file:LINE" occurrences using the include map */
static void remap_error_text(jhp_request *r, char *text, size_t cap, const char *file)
{
    jhp_buf out;
    const char *p = text;
    size_t flen = strlen(file);

    jhp_buf_init(&out);
    while (*p) {
        const char *hit = strstr(p, file);
        if (!hit) {
            jhp_buf_appends(&out, p);
            break;
        }
        jhp_buf_append(&out, p, (size_t)(hit - p));
        p = hit;
        if (p[flen] == ':') {
            const char *num = p + flen + 1;
            if (isdigit((unsigned char)*num)) {
                char *mapped_path = NULL;
                int mapped_line = 0, gen = atoi(num);
                jhp_map_line(r, file, gen, &mapped_path, &mapped_line);
                if (mapped_path) {
                    jhp_buf_printf(&out, "%s:%d", mapped_path, mapped_line);
                    free(mapped_path);
                } else {
                    jhp_buf_printf(&out, "%s:%d", file, gen);
                }
                while (isdigit((unsigned char)p[flen + 1]))
                    p++;
                p += flen + 1;
                continue;
            }
        }
        jhp_buf_append(&out, hit, 1);
        p = hit + 1;
    }
    if (out.data) {
        snprintf(text, cap, "%s", out.data);
    }
    jhp_buf_free(&out);
}

static int exc_is_exit(JSContext *ctx, JSValueConst exc, int *code)
{
    JSValue v;
    int is_exit = 0;

    if (!JS_IsObject(exc))
        return 0;
    v = JS_GetPropertyStr(ctx, exc, "__jhpExit");
    if (JS_ToBool(ctx, v) > 0) {
        is_exit = 1;
        JS_FreeValue(ctx, v);
        v = JS_GetPropertyStr(ctx, exc, "code");
        {
            int32_t c = 0;
            if (JS_ToInt32(ctx, &c, v) == 0 && code)
                *code = c;
        }
        JS_FreeValue(ctx, v);
        return is_exit;
    }
    JS_FreeValue(ctx, v);
    return 0;
}

/* returns NULL when the property is absent - a thrown string has no "message"
   property, and stringifying undefined here used to turn every
   "throw 'boom'" into "undefined: undefined in file" */
static char *take_prop_string(JSContext *ctx, JSValueConst obj, const char *prop)
{
    JSValue v = JS_GetPropertyStr(ctx, obj, prop);
    char *s = (JS_IsUndefined(v) || JS_IsNull(v)) ? NULL : jhp_js_to_string(ctx, v, NULL);
    JS_FreeValue(ctx, v);
    return s;
}

/* error text is user data too: a thrown string such as "<script>" must not
   become live markup in the error page */
static void append_escaped(jhp_buf *out, const char *s, int html)
{
    for (; s && *s; s++) {
        if (html) {
            switch (*s) {
            case '&': jhp_buf_appends(out, "&amp;"); continue;
            case '<': jhp_buf_appends(out, "&lt;"); continue;
            case '>': jhp_buf_appends(out, "&gt;"); continue;
            case '"': jhp_buf_appends(out, "&quot;"); continue;
            case '\'': jhp_buf_appends(out, "&#039;"); continue;
            case '\n': jhp_buf_appends(out, "<br />\n"); continue;
            default: break;
            }
        }
        jhp_buf_append(out, s, 1);
    }
}

static void report_exception(jhp_request *r, JSValueConst exc, const char *file)
{
    JSContext *ctx = r->ctx;
    char msg[4096];
    char *name = take_prop_string(ctx, exc, "name");
    char *message = take_prop_string(ctx, exc, "message");
    char *stack = take_prop_string(ctx, exc, "stack");
    int timeout = 0, status = 500;

    if (!message)
        message = jhp_js_to_string(ctx, exc, NULL);   /* e.g. a thrown string */
    if (message && strstr(message, "interrupted")) {
        timeout = 1;
        status = 504;
    }
    snprintf(msg, sizeof(msg), "%s: %s in %s",
             name && *name ? name : "Error/Exception", message ? message : "unknown error",
             file);
    if (stack && *stack && (!message || !strstr(stack, message))) {
        size_t used = strlen(msg);
        snprintf(msg + used, sizeof(msg) - used, "\n%s", stack);
    }
    remap_error_text(r, msg, sizeof(msg), file);

    jhp_request_fail(r, "%s", msg);
    r->status_code = status;
    r->status_set = 1;
    jhp_log(JHP_LOG_ERROR, "%s", msg);

    if (jhp_ini_get_bool("jhp.display_errors", 1)) {
        jhp_buf page;
        int html = jhp_ini_get_bool("jhp.html_errors", 0);
        jhp_buf_init(&page);
        if (html) {
            jhp_buf_appends(&page, "<br />\n<b>JHP Fatal error</b>: ");
            append_escaped(&page, msg, 1);
            jhp_buf_appends(&page, "\n");
        } else {
            /* plain text: no tags, one trailing newline, like PHP's log-ready form */
            jhp_buf_appends(&page, "\nFatal error: ");
            append_escaped(&page, msg, 0);
            jhp_buf_appends(&page, "\n");
        }
        jhp_sapi_write(r, page.data, page.len);
        jhp_buf_free(&page);
    }
    free(name);
    free(message);
    free(stack);
    (void)timeout;
}

/* ------------------------------------------------------------------ */
/* execution                                                           */
/* ------------------------------------------------------------------ */
static void call_hook(jhp_request *r, const char *name)
{
    JSValue global = JS_GetGlobalObject(r->ctx);
    JSValue fn = JS_GetPropertyStr(r->ctx, global, name);
    if (JS_IsFunction(r->ctx, fn)) {
        JSValue res = JS_Call(r->ctx, fn, JS_UNDEFINED, 0, NULL);
        if (JS_IsException(res)) {
            JSValue exc = JS_GetException(r->ctx);
            char *m = jhp_js_to_string(r->ctx, exc, NULL);
            jhp_log(JHP_LOG_WARN, "%s() failed: %s", name, m ? m : "?");
            free(m);
            JS_FreeValue(r->ctx, exc);
        }
        JS_FreeValue(r->ctx, res);
    }
    JS_FreeValue(r->ctx, fn);
    JS_FreeValue(r->ctx, global);
}

static int eval_source(jhp_request *r, const char *src, size_t len, const char *filename,
                       int is_include)
{
    JSValue v;
    int rc = 0;

    if (r->exit_code >= 0)
        return 0;
    v = JS_Eval(r->ctx, src, len, filename, JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(v)) {
        JSValue exc = JS_GetException(r->ctx);
        int exit_code = 0;
        if (exc_is_exit(r->ctx, exc, &exit_code)) {
            r->exit_code = exit_code;
            JS_FreeValue(r->ctx, exc);
        } else if (r->exit_code >= 0) {
            JS_FreeValue(r->ctx, exc);
        } else {
            report_exception(r, exc, filename);
            JS_FreeValue(r->ctx, exc);
            rc = -1;
        }
    }
    JS_FreeValue(r->ctx, v);

    if (!is_include) {
        JSContext *jctx = NULL;
        int guard = 0;
        while (JS_ExecutePendingJob(r->rt, &jctx) > 0) {
            if (++guard > 10000)
                break;
        }
        /* exit()/die() still has to flush output buffers and write the
           session, exactly like PHP's shutdown sequence */
        if (rc == 0 || r->exit_code >= 0)
            call_hook(r, "__jhp_shutdown");
    }
    return rc;
}

/* the file stack is what makes include_file("x") inside dir/a.jhp resolve
   against dir/ - the same rule a compile-time literal include always used */
static void file_stack_push(jhp_request *r, const char *path)
{
    if (!r || !path)
        return;
    if (r->tpl_depth == r->tpl_cap) {
        int ncap = r->tpl_cap ? r->tpl_cap * 2 : 8;
        char **ns = (char **)realloc(r->tpl_stack, (size_t)ncap * sizeof(char *));
        if (!ns)
            return;
        r->tpl_stack = ns;
        r->tpl_cap = ncap;
    }
    r->tpl_stack[r->tpl_depth] = jhp_xstrdup(path);
    if (!r->tpl_stack[r->tpl_depth])
        return;
    r->tpl_depth++;
}

static void file_stack_pop(jhp_request *r)
{
    if (!r || r->tpl_depth <= 0)
        return;
    r->tpl_depth--;
    free(r->tpl_stack[r->tpl_depth]);
    r->tpl_stack[r->tpl_depth] = NULL;
}

const char *jhp_request_current_file(const jhp_request *r)
{
    if (!r || r->tpl_depth <= 0)
        return NULL;
    return r->tpl_stack[r->tpl_depth - 1];
}

char *jhp_request_current_dir(const jhp_request *r)
{
    const char *cur = jhp_request_current_file(r);
    if (cur)
        return jhp_path_dirname(cur);
    if (r && r->script_dir && *r->script_dir)
        return jhp_xstrdup(r->script_dir);
    return NULL;
}

static int run_file_inner(jhp_request *r, const char *path, int is_include)
{
    jhp_buf js;
    char err[JHP_ERRBUF];
    int rc;

    if (r->exit_code >= 0)
        return 0;
    if (!jhp_path_is_file(path)) {
        jhp_request_fail(r, "template not found: %s", path);
        r->status_code = 404;
        r->status_set = 1;
        jhp_sapi_write(r, "Template not found", 18);
        return -1;
    }
    jhp_buf_init(&js);
    err[0] = '\0';
    if (jhp_compile_template(r, path, &js, err, sizeof(err)) != 0) {
        jhp_request_fail(r, "%s", err[0] ? err : "compile error");
        r->status_code = 500;
        r->status_set = 1;
        jhp_log(JHP_LOG_ERROR, "%s", r->error);
        if (jhp_ini_get_bool("jhp.display_errors", 1)) {
            jhp_buf page;
            int html = jhp_ini_get_bool("jhp.html_errors", 0);
            jhp_buf_init(&page);
            /* compiler messages quote file names and source text, i.e. user
               data: escape them like any other error text */
            if (html) {
                jhp_buf_appends(&page, "\n<br />\n<b>JHP Compile error</b>: ");
                append_escaped(&page, r->error, 1);
                jhp_buf_appends(&page, "\n");
            } else {
                jhp_buf_appends(&page, "\nCompile error: ");
                append_escaped(&page, r->error, 0);
                jhp_buf_appends(&page, "\n");
            }
            jhp_sapi_write(r, page.data, page.len);
            jhp_buf_free(&page);
        }
        jhp_buf_free(&js);
        return -1;
    }
    rc = eval_source(r, js.data ? js.data : "", js.len, path, is_include);
    jhp_buf_free(&js);
    return rc;
}

int jhp_run_file(jhp_request *r, const char *path, int is_include)
{
    int rc;

    if (!r)
        return -1;
    file_stack_push(r, path);
    rc = run_file_inner(r, path, is_include);
    file_stack_pop(r);
    return rc;
}

int jhp_request_execute_js(jhp_request *r, const char *code, const char *name)
{
    jhp_buf js;
    char err[512];
    int rc;

    if (!r || !r->ctx)
        return -1;
    jhp_request_boot(r);
    jhp_buf_init(&js);
    err[0] = '\0';
    rc = jhp_compile_snippet(r, code, strlen(code), name, &js, err, sizeof(err));
    if (rc != 0) {
        jhp_request_fail(r, "%s", err[0] ? err : "compile error");
        jhp_buf_free(&js);
        return -1;
    }
    rc = eval_source(r, js.data, js.len, name ? name : "<inline>", 0);
    jhp_buf_free(&js);
    return rc;
}

char *jhp_request_eval_string(jhp_request *r, const char *code)
{
    JSValue v;
    char *out = NULL;
    size_t len = 0;

    if (!r || !r->ctx || !code)
        return NULL;
    jhp_request_boot(r);          /* REPL/eval: make superglobals match the env */
    v = JS_Eval(r->ctx, code, strlen(code), "<eval>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(v)) {
        JSValue exc = JS_GetException(r->ctx);
        char *m = jhp_js_to_string(r->ctx, exc, NULL);
        jhp_request_fail(r, "%s", m ? m : "eval error");
        free(m);
        JS_FreeValue(r->ctx, exc);
        JS_FreeValue(r->ctx, v);
        return NULL;
    }
    if (!JS_IsUndefined(v))
        out = jhp_js_to_string(r->ctx, v, &len);
    JS_FreeValue(r->ctx, v);
    return out;
}

int jhp_lint_file(const char *path, char *err, size_t errlen)
{
    jhp_buf js;
    JSRuntime *rt;
    JSContext *ctx;
    JSValue v;
    int rc;

    jhp_buf_init(&js);
    if (err && errlen)
        err[0] = '\0';
    rc = jhp_compile_template(NULL, path, &js, err, errlen);
    if (rc != 0) {
        jhp_buf_free(&js);
        return rc;
    }
    /* the template compiler only expands tags - let QuickJS parse the result
       as well, so "-l" catches real syntax errors like a linter should */
    rt = jhp_engine_runtime();
    ctx = rt ? JS_NewContext(rt) : NULL;
    if (!ctx) {
        jhp_buf_free(&js);
        return 0;
    }
    v = JS_Eval(ctx, js.data ? js.data : "", js.len, path,
                JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    if (JS_IsException(v)) {
        JSValue exc = JS_GetException(ctx);
        char *m = jhp_js_to_string(ctx, exc, NULL);
        if (err && errlen)
            snprintf(err, errlen, "%s", m ? m : "syntax error");
        free(m);
        JS_FreeValue(ctx, exc);
        rc = -1;
    }
    JS_FreeValue(ctx, v);
    JS_FreeContext(ctx);
    jhp_buf_free(&js);
    return rc;
}

/* ------------------------------------------------------------------ */
/* superglobals                                                        */
/* ------------------------------------------------------------------ */
static JSValue parse_cookie_header(JSContext *ctx, const char *cookie)
{
    JSValue obj = JS_NewObject(ctx);
    char *copy, *tok, *save;

    if (!cookie || !*cookie)
        return obj;
    copy = jhp_xstrdup(cookie);
    if (!copy)
        return obj;
    for (tok = copy; tok && *tok;) {
        char *next = strchr(tok, ';');
        char *eq;
        if (next)
            *next++ = '\0';
        while (*tok == ' ')
            tok++;
        eq = strchr(tok, '=');
        if (eq) {
            *eq = '\0';
            /* a cookie named "__proto__" is an ordinary key in PHP, so define
               the property instead of running the prototype setter */
            JS_DefinePropertyValueStr(ctx, obj, tok, JS_NewString(ctx, eq + 1),
                                      JS_PROP_C_W_E);
        }
        tok = next;
    }
    free(copy);
    (void)save;
    return obj;
}

int jhp_install_superglobals(JSContext *ctx, jhp_request *r)
{
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue server = JS_NewObject(ctx), env = JS_NewObject(ctx);
    size_t i;

    for (i = 0; i < jhp_table_count(&r->env); i++) {
        const char *k = jhp_table_key_at(&r->env, i);
        const char *v = jhp_table_value_at(&r->env, i);
        JS_SetPropertyStr(ctx, server, k, JS_NewString(ctx, v));
        JS_SetPropertyStr(ctx, env, k, JS_NewString(ctx, v));
    }
    JS_SetPropertyStr(ctx, global, "$_SERVER", server);
    JS_SetPropertyStr(ctx, global, "$_ENV", env);
    JS_SetPropertyStr(ctx, global, "$_COOKIE",
                      parse_cookie_header(ctx, jhp_table_get(&r->env, "HTTP_COOKIE")));
    JS_SetPropertyStr(ctx, global, "$_FILES", JS_NewObject(ctx));
    JS_SetPropertyStr(ctx, global, "$_GET", JS_NewObject(ctx));
    JS_SetPropertyStr(ctx, global, "$_POST", JS_NewObject(ctx));
    JS_SetPropertyStr(ctx, global, "$_REQUEST", JS_NewObject(ctx));
    if (r->argc > 0) {
        JSValue av = JS_NewArray(ctx);
        int ai;
        for (ai = 0; ai < r->argc; ai++)
            JS_SetPropertyUint32(ctx, av, (uint32_t)ai, JS_NewString(ctx, r->argv[ai]));
        JS_SetPropertyStr(ctx, global, "$argv", av);
        JS_SetPropertyStr(ctx, global, "$argc", JS_NewInt32(ctx, r->argc));
        JS_SetPropertyStr(ctx, server, "argv", JS_DupValue(ctx, av));
    }

    JS_FreeValue(ctx, global);
    return 0;
}

/* run __jhp_boot() - it fills $_GET/$_POST/$_FILES/$_SERVER, so it has to
   happen after the SAPI handed us the environment and the body */
int jhp_request_boot(jhp_request *r)
{
    JSValue global, fn, res;

    if (!r || !r->ctx || r->booted)
        return 0;
    r->booted = 1;
    /* env/body are imported after the context exists, so refresh the pieces
       that were built from an empty environment at context creation time */
    if (r->ctx) {
        JSValue g = JS_GetGlobalObject(r->ctx);
        JS_SetPropertyStr(r->ctx, g, "$_COOKIE",
                          parse_cookie_header(r->ctx, jhp_table_get(&r->env, "HTTP_COOKIE")));
        JS_FreeValue(r->ctx, g);
    }
    global = JS_GetGlobalObject(r->ctx);
    fn = JS_GetPropertyStr(r->ctx, global, "__jhp_boot");
    if (JS_IsFunction(r->ctx, fn)) {
        res = JS_Call(r->ctx, fn, JS_UNDEFINED, 0, NULL);
        if (JS_IsException(res)) {
            JSValue exc = JS_GetException(r->ctx);
            char *m = jhp_js_to_string(r->ctx, exc, NULL);
            jhp_log(JHP_LOG_ERROR, "prelude boot failed: %s", m ? m : "?");
            free(m);
            JS_FreeValue(r->ctx, exc);
        }
        JS_FreeValue(r->ctx, res);
    }
    JS_FreeValue(r->ctx, fn);
    JS_FreeValue(r->ctx, global);
    return 0;
}

/* ------------------------------------------------------------------ */
/* lifecycle                                                           */
/* ------------------------------------------------------------------ */
jhp_request *jhp_request_begin(const jhp_sapi *sapi)
{
    jhp_request *r = (jhp_request *)calloc(1, sizeof(jhp_request));
    long timeout;

    if (!r)
        return NULL;
    if (!jhp_is_started())
        jhp_startup(NULL);
    r->sapi = sapi;
    jhp_table_init(&r->env);
    r->exit_code = -1;
    r->status_code = 200;
    r->start_ms = jhp_now_ms();
    timeout = jhp_ini_get_long("jhp.max_execution_time", 30);
    r->deadline_ms = timeout > 0 ? jhp_monotonic_ms() + timeout * 1000 : 0;

    if (!jhp_engine_new_context(r)) {
        jhp_request_fail(r, "unable to create JS context");
        return r;
    }
    return r;
}

char *jhp_request_resolve(const jhp_request *r, const char *path)
{
    if (!path)
        return NULL;
    if (!r || !r->vcwd || !r->script_dir || !*r->script_dir || jhp_path_is_abs(path))
        return jhp_xstrdup(path);
    return jhp_path_join(r->script_dir, path);
}

/* include lookup shared by literal (compile-time) and computed (run-time)
   includes: absolute, the including file's directory, jhp.include_path, the
   main script's directory, the cwd.  Literal includes used to search the
   including file while computed ones only looked at the entry script. */
char *jhp_resolve_include(jhp_request *r, const char *inc, const char *from_file)
{
    char *candidate;

    if (!inc)
        return NULL;
    if (jhp_path_is_abs(inc)) {
        if (jhp_path_is_file(inc))
            return jhp_path_normalize(inc);
        return NULL;
    }
    if (from_file && *from_file) {
        char *dir = jhp_path_dirname(from_file);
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
    if (r && r->script_dir && *r->script_dir) {
        candidate = jhp_path_join(r->script_dir, inc);
        if (candidate && jhp_path_is_file(candidate)) {
            char *norm = jhp_path_normalize(candidate);
            free(candidate);
            return norm;
        }
        free(candidate);
    }
    if (jhp_path_is_file(inc))
        return jhp_path_normalize(inc);
    return NULL;
}

/* per-request set backing include_once */
int jhp_request_mark_included(jhp_request *r, const char *path)
{
    int i;

    if (!r || !path)
        return 1;
    for (i = 0; i < r->included_count; i++) {
        if (!strcmp(r->included[i], path))
            return 0;
    }
    if (r->included_count == r->included_cap) {
        int ncap = r->included_cap ? r->included_cap * 2 : 8;
        char **nl = (char **)realloc(r->included, (size_t)ncap * sizeof(char *));
        if (!nl)
            return 1;
        r->included = nl;
        r->included_cap = ncap;
    }
    r->included[r->included_count] = jhp_xstrdup(path);
    if (!r->included[r->included_count])
        return 1;
    r->included_count++;
    return 1;
}

/* Threaded SAPIs (Apache on Windows, jhp-fpm on Windows) must not chdir():
 * the cwd is process wide, so concurrent requests would fight over it. */
static int sapi_wants_virtual_cwd(const char *name)
{
    if (!name)
        return 0;
    if (!strcmp(name, "apache") || !strcmp(name, "embed"))
        return 1;
#ifdef _WIN32
    if (!strcmp(name, "fpm"))
        return 1;
#endif
    return 0;
}

int jhp_request_execute(jhp_request *r, const char *filename)
{
    char *dir, *norm;
    int rc;

    if (!r || !r->ctx) {
        jhp_request_fail(r, "no execution context");
        return -1;
    }
    if (!filename || !*filename) {
        jhp_request_fail(r, "no script specified");
        return -1;
    }
    norm = jhp_path_normalize(filename);
    if (!norm)
        return -1;
    if (!jhp_path_is_abs(norm)) {
        char cwd[1024];
        if (JHP_GETCWD(cwd, sizeof(cwd))) {
            char *abs = jhp_path_join(cwd, norm);
            if (abs) {
                char *clean = jhp_path_normalize(abs);
                free(abs);
                free(norm);
                norm = clean ? clean : jhp_path_join(cwd, filename);
            }
        }
    }
    r->primary_file = norm;
    dir = jhp_path_dirname(norm);
    r->script_dir = dir;
    r->vcwd = sapi_wants_virtual_cwd(r->sapi ? r->sapi->name : NULL);

    /* make relative paths inside the template behave like PHP */
    if (!r->vcwd) {
        char cwd[1024];
#ifdef _WIN32
        if (JHP_GETCWD(cwd, sizeof(cwd)))
            r->cwd_before = jhp_xstrdup(cwd);
        if (dir && *dir && _chdir(dir) != 0)
            jhp_log(JHP_LOG_WARN, "cannot chdir to %s", dir);
#else
        if (JHP_GETCWD(cwd, sizeof(cwd)))
            r->cwd_before = jhp_xstrdup(cwd);
        if (dir && *dir && chdir(dir) != 0)
            jhp_log(JHP_LOG_WARN, "cannot chdir to %s", dir);
#endif
    }

    jhp_request_boot(r);
    rc = jhp_run_file(r, norm, 0);
    jhp_sapi_finish(r);
    return rc;
}

void jhp_request_end(jhp_request *r)
{
    int i;

    if (!r)
        return;
    if (r->cwd_before) {
#ifdef _WIN32
        if (_chdir(r->cwd_before) != 0)
            jhp_log(JHP_LOG_DEBUG, "cannot restore cwd to %s", r->cwd_before);
#else
        if (chdir(r->cwd_before) != 0)
            jhp_log(JHP_LOG_DEBUG, "cannot restore cwd to %s", r->cwd_before);
#endif
        free(r->cwd_before);
        r->cwd_before = NULL;
    }
    jhp_engine_drop_context(r);
    jhp_table_free(&r->env);
    for (i = 0; i < r->header_count; i++) {
        free(r->headers[i].name);
        free(r->headers[i].value);
    }
    free(r->headers);
    for (i = 0; i < r->file_count; i++) {
        if (r->files[i].used && r->files[i].fp) {
            /* popen() streams must be reaped with pclose(), everything else
               (fopen, fdopen'ed sockets) with fclose(); mixing the two leaks
               the child process on POSIX and is undefined on Windows */
            if (r->files[i].kind == JHP_HANDLE_PROC)
                pclose((FILE *)r->files[i].fp);
            else
                fclose((FILE *)r->files[i].fp);
            r->files[i].fp = NULL;
        }
    }
    free(r->files);
    free(r->body);
    for (i = 0; i < r->argc; i++)
        free(r->argv[i]);
    free(r->argv);
    free(r->primary_file);
    free(r->script_dir);
    for (i = 0; i < r->upload_count; i++) {
        remove(r->uploads[i]);   /* no-op once the script moved it away */
        free(r->uploads[i]);
    }
    free(r->uploads);
    {
        jhp_src_map *m = r->src_maps;
        while (m) {
            jhp_src_map *next = m->next;
            int k;
            for (k = 0; k < m->nsegs; k++)
                free(m->segs[k].path);
            free(m->segs);
            free(m->path);
            free(m);
            m = next;
        }
        for (i = 0; i < r->included_count; i++)
            free(r->included[i]);
        free(r->included);
        for (i = 0; i < r->tpl_depth; i++)
            free(r->tpl_stack[i]);
        free(r->tpl_stack);
    }
    free(r);
}

/* track a temp file produced by a multipart upload so it is removed at request end */
void jhp_request_note_upload(jhp_request *r, const char *path)
{
    char **nl;
    char *copy;

    if (!r || !path || !*path)
        return;
    if (r->upload_count + 1 > r->upload_cap) {
        int ncap = r->upload_cap ? r->upload_cap * 2 : 4;
        nl = (char **)realloc(r->uploads, (size_t)ncap * sizeof(char *));
        if (!nl)
            return;
        r->uploads = nl;
        r->upload_cap = ncap;
    }
    copy = jhp_xstrdup(path);
    if (!copy)
        return;
    r->uploads[r->upload_count++] = copy;
}

/* accessor used by extensions */
JSContext *jhp_request_context(jhp_request *r)
{
    return r ? r->ctx : NULL;
}

static char *abs_normalize(const char *path)
{
    char *norm = jhp_path_normalize(path), *clean = NULL;

    if (!norm)
        return NULL;
    if (jhp_path_is_abs(norm))
        return norm;
    {
        char cwd[1024];
        if (JHP_GETCWD(cwd, sizeof(cwd))) {
            char *joined = jhp_path_join(cwd, norm);
            if (joined) {
                clean = jhp_path_normalize(joined);
                free(joined);
            }
        }
    }
    free(norm);
    return clean;
}

/* Web SAPIs refuse scripts outside jhp.doc_root; an empty root is unrestricted. */
JHP_API int jhp_doc_root_allows(const char *path)
{
    const char *root = jhp_ini_get("jhp.doc_root", "");
    char *rnorm, *pnorm;
    size_t rlen;
    int ok;

    if (!root || !*root || !path || !*path)
        return 1;
    rnorm = abs_normalize(root);
    pnorm = abs_normalize(path);
    if (!rnorm || !pnorm) {
        free(rnorm);
        free(pnorm);
        return 0;
    }
    rlen = strlen(rnorm);
    while (rlen > 1 && (rnorm[rlen - 1] == '/' || rnorm[rlen - 1] == '\\'))
        rnorm[--rlen] = '\0';
    ok = strncmp(pnorm, rnorm, rlen) == 0 &&
         (pnorm[rlen] == '\0' || pnorm[rlen] == '/' || pnorm[rlen] == '\\');
    free(rnorm);
    free(pnorm);
    return ok;
}
