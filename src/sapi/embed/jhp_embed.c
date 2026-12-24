/*
 * jhp_embed.c - the libjhp embedding SAPI.
 *
 * Builds libjhp.dll / libjhp.so on top of the shared runtime, exporting the
 * stable C ABI in include/libjhp.h.  A host such as FrankenJHP loads the
 * library, creates one engine per worker thread and runs one request per call;
 * everything happens in process, no FastCGI, no child process.
 *
 * The request/response envelope is JSON and bodies are base64, so binary
 * output and arbitrary header values survive the boundary.
 */
#include "jhp_internal.h"
#include "jhp_util.h"
#include "libjhp.h"

#include <quickjs.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  include <direct.h>
#  define JHP_GETCWD _getcwd
#else
#  include <unistd.h>
#  define JHP_GETCWD getcwd
#endif

struct jhp_engine {
    char *root;     /* DOCUMENT_ROOT and the base for relative script paths */
    int   ready;
};

/* ------------------------------------------------------------------ */
/* small helpers                                                       */
/* ------------------------------------------------------------------ */
static void set_err(char *err, size_t err_size, const char *msg)
{
    if (err && err_size)
        snprintf(err, err_size, "%s", msg ? msg : "unknown error");
}

static char *dup_or_null(const char *s)
{
    return s ? jhp_xstrdup(s) : NULL;
}

/* "\n" and quotes must not break the JSON envelope */
static void json_escape(jhp_buf *b, const char *s, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        switch (c) {
        case '"':  jhp_buf_appends(b, "\\\""); break;
        case '\\': jhp_buf_appends(b, "\\\\"); break;
        case '\n': jhp_buf_appends(b, "\\n"); break;
        case '\r': jhp_buf_appends(b, "\\r"); break;
        case '\t': jhp_buf_appends(b, "\\t"); break;
        default:
            if (c < 0x20) {
                char tmp[8];
                snprintf(tmp, sizeof(tmp), "\\u%04x", c);
                jhp_buf_appends(b, tmp);
            } else {
                jhp_buf_appendc(b, (char)c);
            }
            break;
        }
    }
}

static const char b64_table[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void b64_encode(jhp_buf *b, const unsigned char *data, size_t len)
{
    size_t i;
    for (i = 0; i + 2 < len; i += 3) {
        unsigned int v = ((unsigned int)data[i] << 16) | ((unsigned int)data[i + 1] << 8) |
                         data[i + 2];
        jhp_buf_appendc(b, b64_table[(v >> 18) & 0x3F]);
        jhp_buf_appendc(b, b64_table[(v >> 12) & 0x3F]);
        jhp_buf_appendc(b, b64_table[(v >> 6) & 0x3F]);
        jhp_buf_appendc(b, b64_table[v & 0x3F]);
    }
    if (i < len) {
        unsigned int v = (unsigned int)data[i] << 16;
        int rest = (int)(len - i);
        if (rest == 2)
            v |= (unsigned int)data[i + 1] << 8;
        jhp_buf_appendc(b, b64_table[(v >> 18) & 0x3F]);
        jhp_buf_appendc(b, b64_table[(v >> 12) & 0x3F]);
        jhp_buf_appendc(b, rest == 2 ? b64_table[(v >> 6) & 0x3F] : '=');
        jhp_buf_appendc(b, '=');
    }
}

static int b64_value(int c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

/* decodes in place-ish; returns malloc'd buffer (never NULL for len 0) */
static unsigned char *b64_decode(const char *s, size_t len, size_t *out_len)
{
    unsigned char *out;
    size_t i, o = 0;
    unsigned int acc = 0;
    int bits = 0;

    out = (unsigned char *)malloc(len / 4 * 3 + 3);
    if (!out) {
        *out_len = 0;
        return NULL;
    }
    for (i = 0; i < len; i++) {
        int v = b64_value((unsigned char)s[i]);
        if (v < 0)
            continue;               /* padding, CR/LF, anything else */
        acc = (acc << 6) | (unsigned int)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out[o++] = (unsigned char)((acc >> bits) & 0xFF);
        }
    }
    *out_len = o;
    return out;
}

/* ------------------------------------------------------------------ */
/* JSON access (QuickJS already ships a parser, no need for a third)   */
/* ------------------------------------------------------------------ */
static char *json_string(JSContext *ctx, JSValueConst obj, const char *key)
{
    JSValue v = JS_GetPropertyStr(ctx, obj, key);
    char *out = NULL;

    if (!JS_IsUndefined(v) && !JS_IsNull(v)) {
        const char *s = JS_ToCString(ctx, v);
        if (s) {
            out = jhp_xstrdup(s);
            JS_FreeCString(ctx, s);
        }
    }
    JS_FreeValue(ctx, v);
    return out;
}

static int json_int(JSContext *ctx, JSValueConst obj, const char *key, int dflt)
{
    JSValue v = JS_GetPropertyStr(ctx, obj, key);
    int32_t n = dflt;

    if (!JS_IsUndefined(v) && !JS_IsNull(v))
        JS_ToInt32(ctx, &n, v);
    JS_FreeValue(ctx, v);
    return (int)n;
}

static int json_bool(JSContext *ctx, JSValueConst obj, const char *key)
{
    JSValue v = JS_GetPropertyStr(ctx, obj, key);
    int b = JS_ToBool(ctx, v) > 0;

    JS_FreeValue(ctx, v);
    return b;
}

static JSValue json_object(JSContext *ctx, JSValueConst obj, const char *key)
{
    JSValue v = JS_GetPropertyStr(ctx, obj, key);

    if (!JS_IsObject(v)) {
        JS_FreeValue(ctx, v);
        return JS_UNDEFINED;
    }
    return v;
}

static void ini_key(char *dst, size_t cap, const char *key)
{
    if (!strncasecmp(key, "jhp.", 4))
        snprintf(dst, cap, "%s", key);
    else
        snprintf(dst, cap, "jhp.%s", key);
}

static void apply_values(JSContext *ctx, JSValueConst values)
{
    JSPropertyEnum *tab = NULL;
    uint32_t n = 0, i;

    if (JS_GetOwnPropertyNames(ctx, &tab, &n, values,
                               JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) != 0)
        return;
    for (i = 0; i < n; i++) {
        const char *k = JS_AtomToCString(ctx, tab[i].atom);
        if (k) {
            JSValue v = JS_GetProperty(ctx, values, tab[i].atom);
            const char *s = JS_ToCString(ctx, v);
            char key[256];
            if (s) {
                ini_key(key, sizeof(key), k);
                jhp_ini_set(key, s);
                JS_FreeCString(ctx, s);
            }
            JS_FreeValue(ctx, v);
            JS_FreeCString(ctx, k);
        }
    }
    JS_FreePropertyEnum(ctx, tab, n);
}

/* ------------------------------------------------------------------ */
/* capture SAPI                                                        */
/* ------------------------------------------------------------------ */
typedef struct {
    jhp_buf body;
    jhp_buf headers;
    int     status;
} embed_ctx;

static size_t cap_write(void *ud, const char *buf, size_t len)
{
    embed_ctx *c = (embed_ctx *)ud;
    jhp_buf_append(&c->body, buf, len);
    return len;
}

static int cap_header(void *ud, const char *name, const char *value)
{
    embed_ctx *c = (embed_ctx *)ud;
    jhp_buf_appends(&c->headers, name);
    jhp_buf_appends(&c->headers, ": ");
    jhp_buf_appends(&c->headers, value ? value : "");
    jhp_buf_appends(&c->headers, "\r\n");
    return 1;
}

static int cap_status(void *ud, int code)
{
    ((embed_ctx *)ud)->status = code;
    return 1;
}

static int cap_flush(void *ud)
{
    (void)ud;
    return 1;
}

/* ------------------------------------------------------------------ */
/* engine                                                              */
/* ------------------------------------------------------------------ */
/* parse options on a throwaway runtime: it must not touch the per-thread
   runtime, which is created later so that jhp.ini values apply to it */
static int options_scan(const char *options_json, char **root, char **ini,
                        char **app_root, int *have_values)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = rt ? JS_NewContext(rt) : NULL;
    JSValue opts;
    int rc = -1;

    if (!ctx) {
        if (rt)
            JS_FreeRuntime(rt);
        return -1;
    }
    opts = JS_ParseJSON(ctx, options_json, strlen(options_json), "<options>");
    if (JS_IsException(opts)) {
        JS_FreeValue(ctx, JS_GetException(ctx));
    } else {
        if (root)
            *root = json_string(ctx, opts, "root");
        if (ini)
            *ini = json_string(ctx, opts, "ini");
        if (app_root)
            *app_root = json_string(ctx, opts, "appRoot");
        if (have_values) {
            JSValue values = json_object(ctx, opts, "values");
            *have_values = !JS_IsUndefined(values);
            JS_FreeValue(ctx, values);
        }
        JS_FreeValue(ctx, opts);
        rc = 0;
    }
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return rc;
}

/* "values" is an ini overlay: it can only be applied once jhp_startup() has
   initialised the ini table, and must be applied before the first runtime is
   created so memory_limit & co. take effect */
static void options_apply_values(const char *options_json)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = rt ? JS_NewContext(rt) : NULL;
    JSValue opts;

    if (!ctx) {
        if (rt)
            JS_FreeRuntime(rt);
        return;
    }
    opts = JS_ParseJSON(ctx, options_json, strlen(options_json), "<options>");
    if (JS_IsException(opts)) {
        JS_FreeValue(ctx, JS_GetException(ctx));
    } else {
        JSValue values = json_object(ctx, opts, "values");
        if (!JS_IsUndefined(values)) {
            apply_values(ctx, values);
            JS_FreeValue(ctx, values);
        }
        JS_FreeValue(ctx, opts);
    }
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
}

jhp_engine *jhp_engine_new(const char *options_json, char *err, size_t err_size)
{
    jhp_engine *eng;
    char *root = NULL, *ini = NULL, *app_root = NULL;
    int have_values = 0;

    if (err && err_size)
        err[0] = '\0';
    if (!options_json)
        options_json = "{}";

    if (options_scan(options_json, &root, &ini, &app_root, &have_values) != 0) {
        free(root);
        free(ini);
        free(app_root);
        set_err(err, err_size, "options are not valid JSON");
        return NULL;
    }

    /* appRoot is where the host keeps ext/ and the templates; it only fills
       in what the caller did not give explicitly */
    if (app_root && *app_root) {
        char *ext = jhp_path_join(app_root, "ext");
        if (ext && jhp_path_is_dir(ext) && !jhp_is_started())
            jhp_ini_set("jhp.extension_dir", ext);
        free(ext);
        if (!root || !*root) {
            free(root);
            root = jhp_xstrdup(app_root);
        }
    }
    free(app_root);

    /* startup is process wide: the first engine's jhp.ini wins */
    if (!jhp_is_started())
        jhp_startup(ini && *ini ? ini : NULL);
    if (have_values)
        options_apply_values(options_json);

    eng = (jhp_engine *)calloc(1, sizeof(*eng));
    if (!eng) {
        free(root);
        free(ini);
        set_err(err, err_size, "out of memory");
        return NULL;
    }
    if (!root || !*root) {
        char cwd[1024];
        free(root);
        root = jhp_xstrdup(JHP_GETCWD(cwd, sizeof(cwd)) ? cwd : ".");
    }
    free(ini);
    eng->root = root;
    eng->ready = jhp_is_started();
    return eng;
}

int jhp_engine_ready(jhp_engine *engine)
{
    return engine && engine->ready && jhp_is_started();
}

const char *jhp_engine_version(void)
{
    /* a literal, so concurrent callers (one per worker thread) share a
       read-only string instead of racing on a lazily filled buffer */
    return "JHP " JHP_VERSION " (QuickJS)";
}

void jhp_engine_free(jhp_engine *engine)
{
    if (!engine)
        return;
    free(engine->root);
    free(engine);
    /* the runtime is per thread; drop it on the thread that created it */
    jhp_thread_cleanup();
}

/* one HTTP header name -> CGI variable name (HTTP_ACCEPT_ENCODING ...) */
static void set_header_env(jhp_request *r, const char *name, const char *value)
{
    char key[256];
    size_t n = 0, i;

    if (!name || !value)
        return;
    if (!strcasecmp(name, "Content-Type")) {
        jhp_request_set_env(r, "CONTENT_TYPE", value);
        return;
    }
    if (!strcasecmp(name, "Content-Length")) {
        jhp_request_set_env(r, "CONTENT_LENGTH", value);
        return;
    }
    if (!strcasecmp(name, "Host")) {
        jhp_request_set_env(r, "HTTP_HOST", value);
        return;
    }
    memcpy(key, "HTTP_", 5);
    n = 5;
    for (i = 0; name[i] && n < sizeof(key) - 1; i++) {
        char c = name[i];
        if (c == '-')
            c = '_';
        else if (c >= 'a' && c <= 'z')
            c = (char)(c - 'a' + 'A');
        key[n++] = c;
    }
    key[n] = '\0';
    jhp_request_set_env(r, key, value);
}

void jhp_result_free(jhp_result *result)
{
    if (!result)
        return;
    free(result->headers);
    free(result->body);
    free(result->error);
    memset(result, 0, sizeof(*result));
}

int jhp_engine_exec(jhp_engine *engine, const char *request_json, jhp_result *out)
{
    JSRuntime *rt;
    JSContext *ctx;
    JSValue req;
    jhp_request *r;
    jhp_sapi sapi;
    embed_ctx cap;
    char *script = NULL, *method = NULL, *uri = NULL, *query = NULL, *script_name = NULL;
    char *path_info = NULL, *protocol = NULL, *server_name = NULL, *remote_addr = NULL;
    char *software = NULL, *body_b64 = NULL, *path = NULL;
    unsigned char *body = NULL;
    size_t body_len = 0;
    int rc, https, port, ok = 0;

    if (!out)
        return 1;
    memset(out, 0, sizeof(*out));
    if (!engine || !request_json) {
        out->error = dup_or_null("invalid arguments");
        return 1;
    }
    if (!jhp_engine_ready(engine)) {
        out->error = dup_or_null("engine is not ready");
        return 1;
    }

    rt = jhp_engine_runtime();
    ctx = rt ? JS_NewContext(rt) : NULL;
    if (!ctx) {
        out->error = dup_or_null("cannot create a QuickJS context");
        return 1;
    }
    req = JS_ParseJSON(ctx, request_json, strlen(request_json), "<request>");
    if (JS_IsException(req)) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        out->error = dup_or_null("request is not valid JSON");
        JS_FreeContext(ctx);
        return 1;
    }
    method      = json_string(ctx, req, "method");
    uri         = json_string(ctx, req, "uri");
    query       = json_string(ctx, req, "query");
    script      = json_string(ctx, req, "scriptFilename");
    script_name = json_string(ctx, req, "scriptName");
    path_info   = json_string(ctx, req, "pathInfo");
    protocol    = json_string(ctx, req, "protocol");
    server_name = json_string(ctx, req, "serverName");
    remote_addr = json_string(ctx, req, "remoteAddr");
    software    = json_string(ctx, req, "serverSoftware");
    body_b64    = json_string(ctx, req, "body");
    https       = json_bool(ctx, req, "https");
    port        = json_int(ctx, req, "serverPort", 0);

    if (!script || !*script) {
        out->error = dup_or_null("request.scriptFilename is required");
        goto done;
    }
    body = b64_decode(body_b64 ? body_b64 : "", body_b64 ? strlen(body_b64) : 0, &body_len);
    if (!body) {
        out->error = dup_or_null("out of memory decoding the body");
        goto done;
    }

    memset(&cap, 0, sizeof(cap));
    jhp_buf_init(&cap.body);
    jhp_buf_init(&cap.headers);
    memset(&sapi, 0, sizeof(sapi));
    sapi.name = "embed";
    sapi.write = cap_write;
    sapi.header = cap_header;
    sapi.status = cap_status;
    sapi.flush = cap_flush;
    sapi.ud = &cap;

    r = jhp_request_begin(&sapi);
    if (!r) {
        out->error = dup_or_null("cannot start a request");
        jhp_buf_free(&cap.body);
        jhp_buf_free(&cap.headers);
        goto done;
    }

    jhp_request_set_env(r, "REQUEST_METHOD", method ? method : "GET");
    jhp_request_set_env(r, "REQUEST_URI", uri ? uri : "");
    jhp_request_set_env(r, "QUERY_STRING", query ? query : "");
    jhp_request_set_env(r, "SCRIPT_FILENAME", script);
    jhp_request_set_env(r, "SCRIPT_NAME", script_name ? script_name : (uri ? uri : ""));
    jhp_request_set_env(r, "PATH_INFO", path_info ? path_info : "");
    jhp_request_set_env(r, "SERVER_PROTOCOL", protocol ? protocol : "HTTP/1.1");
    jhp_request_set_env(r, "SERVER_NAME", server_name ? server_name : "localhost");
    jhp_request_set_env(r, "REMOTE_ADDR", remote_addr ? remote_addr : "127.0.0.1");
    jhp_request_set_env(r, "GATEWAY_INTERFACE", "CGI/1.1");
    jhp_request_set_env(r, "DOCUMENT_ROOT", engine->root ? engine->root : "");
    jhp_request_set_env(r, "SERVER_SOFTWARE",
                        software ? software : "FrankenJHP (libjhp)");
    jhp_request_set_env(r, "HTTPS", https ? "on" : "");
    {
        char tmp[32];
        snprintf(tmp, sizeof(tmp), "%d", port > 0 ? port : (https ? 443 : 80));
        jhp_request_set_env(r, "SERVER_PORT", tmp);
        snprintf(tmp, sizeof(tmp), "%zu", body_len);
        jhp_request_set_env(r, "CONTENT_LENGTH", tmp);
    }
    {
        JSValue headers = json_object(ctx, req, "headers");
        if (!JS_IsUndefined(headers)) {
            JSPropertyEnum *tab = NULL;
            uint32_t n = 0, i;
            if (JS_GetOwnPropertyNames(ctx, &tab, &n, headers,
                                       JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) == 0) {
                for (i = 0; i < n; i++) {
                    const char *k = JS_AtomToCString(ctx, tab[i].atom);
                    if (k) {
                        JSValue hv = JS_GetProperty(ctx, headers, tab[i].atom);
                        const char *v = JS_ToCString(ctx, hv);
                        if (v) {
                            set_header_env(r, k, v);
                            JS_FreeCString(ctx, v);
                        }
                        JS_FreeValue(ctx, hv);
                        JS_FreeCString(ctx, k);
                    }
                }
                JS_FreePropertyEnum(ctx, tab, n);
            }
            JS_FreeValue(ctx, headers);
        }
    }
    if (body_len)
        jhp_request_set_body(r, (const char *)body, body_len);

    /* relative script names are resolved against root */
    if (jhp_path_is_abs(script)) {
        path = jhp_xstrdup(script);
    } else {
        path = jhp_path_join(engine->root ? engine->root : ".", script);
    }

    rc = path ? jhp_request_execute(r, path) : -1;
    if (rc != 0) {
        const char *msg = jhp_request_error(r);
        out->error = dup_or_null(msg && *msg ? msg : "request failed");
    } else {
        jhp_buf env;
        char num[32];
        jhp_buf_init(&env);
        jhp_buf_appends(&env, "{\"status\":");
        snprintf(num, sizeof(num), "%d", cap.status > 0 ? cap.status : 200);
        jhp_buf_appends(&env, num);
        jhp_buf_appends(&env, ",\"headers\":\"");
        if (cap.headers.data)
            json_escape(&env, cap.headers.data, cap.headers.len);
        jhp_buf_appends(&env, "\",\"body\":\"");
        b64_encode(&env, (const unsigned char *)(cap.body.data ? cap.body.data : ""),
                   cap.body.len);
        jhp_buf_appends(&env, "\"}");

        out->status = cap.status > 0 ? cap.status : 200;
        out->body = env.data ? env.data : jhp_xstrdup("{}");
        out->body_len = env.len;
        out->headers = cap.headers.data ? jhp_xstrdup(cap.headers.data) : jhp_xstrdup("");
        out->headers_len = cap.headers.len;
        ok = 1;
    }
    jhp_request_end(r);
    free(path);
    jhp_buf_free(&cap.body);
    jhp_buf_free(&cap.headers);

done:
    free(method); free(uri); free(query); free(script); free(script_name);
    free(path_info); free(protocol); free(server_name); free(remote_addr);
    free(software); free(body_b64); free(body);
    JS_FreeValue(ctx, req);
    JS_FreeContext(ctx);
    return ok ? 0 : 1;
}
