/* jhp_std_phphost.c - JavaScript bindings for the PHP extension host
 *
 * The C primitives here are deliberately thin: the PHP side is driven by
 * jhp_phphost.c (official php8ts.dll as host), and the prelude builds the
 * PHP-ish surface (php_host_info / php_ext_call / php_eval) on top.
 * Without a configured PHP runtime every call is a clean failure, never a crash.
 */
#include "jhp_internal.h"
#include "jhp_phphost.h"

#include <stdlib.h>
#include <string.h>

/* one-shot: start the host when the ini asks for it */
int jhp_phphost_boot(void)
{
    static int done;
    const char *dir;

    dir = jhp_ini_get("jhp.php_host.dir", "");
    if (!dir || !*dir)
        return 0;                     /* not configured: stay inactive */
    if (done)
        return jhp_phphost_active() ? 0 : -1;
    done = 1;
    return jhp_phphost_start(dir, jhp_ini_get("jhp.php_host.ext", ""), NULL, 0);
}

static JSValue js_active(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val; (void)argc; (void)argv;
    return JS_NewBool(ctx, jhp_phphost_active() != 0);
}

static JSValue js_version(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val; (void)argc; (void)argv;
    return JS_NewString(ctx, jhp_phphost_version());
}

static JSValue js_last_error(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val; (void)argc; (void)argv;
    return JS_NewString(ctx, jhp_phphost_error());
}

/* start(dir, exts) -> true, or throws with the reason */
static JSValue js_start(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    const char *dir = NULL, *exts = "";
    char err[512];
    int rc;

    (void)this_val;
    if (argc >= 1)
        dir = JS_ToCString(ctx, argv[0]);
    if (argc >= 2)
        exts = JS_ToCString(ctx, argv[1]);
    rc = jhp_phphost_start(dir, exts, err, sizeof err);
    if (argc >= 1 && dir) JS_FreeCString(ctx, dir);
    if (argc >= 2 && exts) JS_FreeCString(ctx, exts);
    if (rc != 0)
        return jhp_throw(ctx, "php_host_start(): %s", err[0] ? err : jhp_phphost_error());
    return JS_TRUE;
}

/* eval(code) -> output text */
static JSValue js_eval(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    const char *code;
    char *out;
    JSValue v;

    (void)this_val;
    if (argc < 1)
        return jhp_throw(ctx, "php_eval(): code required");
    code = JS_ToCString(ctx, argv[0]);
    if (!code)
        return JS_EXCEPTION;
    out = jhp_phphost_eval(code);
    JS_FreeCString(ctx, code);
    if (!out)
        return jhp_throw(ctx, "php_eval(): %s", jhp_phphost_error());
    v = JS_NewString(ctx, out);
    free(out);
    return v;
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
    if (!fn)
        return JS_EXCEPTION;
    if (argc >= 2)
        json = JS_ToCString(ctx, argv[1]);
    out = jhp_phphost_call(fn, json);
    JS_FreeCString(ctx, fn);
    if (argc >= 2 && json)
        JS_FreeCString(ctx, json);
    if (!out)
        return jhp_throw(ctx, "php_ext_call(): %s", jhp_phphost_error());
    v = JS_NewString(ctx, out);
    free(out);
    return v;
}

/* extensions() -> JSON array of names */
static JSValue js_extensions(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    char *json;
    JSValue v;

    (void)this_val; (void)argc; (void)argv;
    json = jhp_phphost_extensions();
    if (!json)
        return JS_NewString(ctx, "[]");
    v = JS_NewString(ctx, json);
    free(json);
    return v;
}

int jhp_install_phphost(JSContext *ctx)
{
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue o = JS_GetPropertyStr(ctx, global, "__jhp");

    JS_SetPropertyStr(ctx, o, "phphostActive", JS_NewCFunction(ctx, js_active, "phphostActive", 0));
    JS_SetPropertyStr(ctx, o, "phphostVersion", JS_NewCFunction(ctx, js_version, "phphostVersion", 0));
    JS_SetPropertyStr(ctx, o, "phphostError", JS_NewCFunction(ctx, js_last_error, "phphostError", 0));
    JS_SetPropertyStr(ctx, o, "phphostStart", JS_NewCFunction(ctx, js_start, "phphostStart", 2));
    JS_SetPropertyStr(ctx, o, "phphostEval", JS_NewCFunction(ctx, js_eval, "phphostEval", 1));
    JS_SetPropertyStr(ctx, o, "phphostCall", JS_NewCFunction(ctx, js_call, "phphostCall", 2));
    JS_SetPropertyStr(ctx, o, "phphostExtensions", JS_NewCFunction(ctx, js_extensions, "phphostExtensions", 0));

    JS_FreeValue(ctx, o);
    JS_FreeValue(ctx, global);
    return 0;
}
