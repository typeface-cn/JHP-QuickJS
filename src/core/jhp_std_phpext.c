/* jhp_std_phpext.c - JavaScript bindings for direct extension loading
 *
 * The C side (src/compat/jhp_phpext.c) knows how to dlopen a real PHP
 * extension and call into it; this file only exposes that to the prelude as
 * __jhp.phpext*.  The prelude decides between this direct path and the
 * optional php8ts.dll host.
 */
#include "jhp_internal.h"
#include "jhp_phpext.h"

#include <stdlib.h>
#include <string.h>

/* load a comma/semicolon separated list of extension names */
JHP_API int jhp_phpext_load_list(const char *dir, const char *list)
{
    const char *p;

    if (!dir || !*dir || !list || !*list)
        return 0;
    p = list;
    while (*p) {
        char name[128];
        size_t n = 0;
        char err[512];
        while (*p == ' ' || *p == ',' || *p == ';') p++;
        while (*p && *p != ',' && *p != ';' && *p != ' ' && n + 1 < sizeof(name)) name[n++] = *p++;
        name[n] = '\0';
        if (!n) break;
        if (jhp_phpext_load(dir, name, err, sizeof err) != 0)
            jhp_zext_log("Warning", "php_ext: %s: %s", name, err);
    }
    return jhp_phpext_count() > 0 ? 0 : -1;
}

/* one-shot: load the extensions listed in the ini */
JHP_API int jhp_phpext_boot(void)
{
    static int done;
    if (done) return 0;
    done = 1;
    return jhp_phpext_load_list(jhp_ini_get("jhp.php_ext.dir", ""),
                                jhp_ini_get("jhp.php_ext.ext", ""));
}

static JSValue js_load(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    const char *a1 = NULL, *a2 = NULL, *dir, *name;
    char err[512];
    int rc, free1 = 0, free2 = 0;

    (void)this_val;
    if (argc >= 1) { a1 = JS_ToCString(ctx, argv[0]); free1 = a1 != NULL; }
    if (argc >= 2) { a2 = JS_ToCString(ctx, argv[1]); free2 = a2 != NULL; }
    if (a2) {                       /* load(dir, name) */
        dir = a1 ? a1 : "";
        name = a2;
    } else {                        /* load(name) - directory from the ini */
        dir = jhp_ini_get("jhp.php_ext.dir", "");
        name = a1 ? a1 : "";
    }
    rc = jhp_phpext_load(dir, name, err, sizeof err);
    if (free1) JS_FreeCString(ctx, a1);
    if (free2) JS_FreeCString(ctx, a2);
    if (rc != 0)
        return jhp_throw(ctx, "php_ext_load(): %s", err[0] ? err : jhp_phpext_error());
    jhp_phpext_install_globals(ctx);
    return JS_TRUE;
}

/* call(fn, jsonArgs) -> JSON {ok,result|error} */
static JSValue js_call(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    const char *fn, *json = "[]";
    char *out;
    JSValue v;

    (void)this_val;
    if (argc < 1)
        return jhp_throw(ctx, "php_ext_call(): function name required");
    fn = JS_ToCString(ctx, argv[0]);
    if (!fn) return JS_EXCEPTION;
    if (argc >= 2) json = JS_ToCString(ctx, argv[1]);
    out = jhp_phpext_call(fn, json);
    JS_FreeCString(ctx, fn);
    if (argc >= 2 && json) JS_FreeCString(ctx, json);
    if (!out)
        return jhp_throw(ctx, "php_ext_call(): %s", jhp_phpext_error());
    v = JS_NewString(ctx, out);
    free(out);
    return v;
}

static JSValue js_info(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    char *json;
    JSValue v;
    (void)this_val; (void)argc; (void)argv;
    json = jhp_phpext_info();
    if (!json) return JS_NewString(ctx, "{}");
    v = JS_NewString(ctx, json);
    free(json);
    return v;
}

static JSValue js_ready(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val; (void)argc; (void)argv;
    return JS_NewBool(ctx, jhp_phpext_count() > 0);
}

static JSValue js_error(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val; (void)argc; (void)argv;
    return JS_NewString(ctx, jhp_phpext_error());
}

static JSValue js_shutdown(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val; (void)argc; (void)argv;
    jhp_phpext_shutdown();
    return JS_UNDEFINED;
}

JHP_API int jhp_install_phpext(JSContext *ctx)
{
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue o = JS_GetPropertyStr(ctx, global, "__jhp");

    JS_SetPropertyStr(ctx, o, "phpextLoad", JS_NewCFunction(ctx, js_load, "phpextLoad", 2));
    JS_SetPropertyStr(ctx, o, "phpextCall", JS_NewCFunction(ctx, js_call, "phpextCall", 2));
    JS_SetPropertyStr(ctx, o, "phpextInfo", JS_NewCFunction(ctx, js_info, "phpextInfo", 0));
    JS_SetPropertyStr(ctx, o, "phpextReady", JS_NewCFunction(ctx, js_ready, "phpextReady", 0));
    JS_SetPropertyStr(ctx, o, "phpextError", JS_NewCFunction(ctx, js_error, "phpextError", 0));
    JS_SetPropertyStr(ctx, o, "phpextShutdown", JS_NewCFunction(ctx, js_shutdown, "phpextShutdown", 0));

    JS_FreeValue(ctx, o);
    JS_FreeValue(ctx, global);

    /* extension functions loaded before this context appeared become plain
       globals, so bzcompress('hello') works like a builtin */
    jhp_phpext_install_globals(ctx);
    return 0;
}
