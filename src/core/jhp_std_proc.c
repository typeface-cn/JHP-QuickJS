/*
 * jhp_std_proc.c - proc_open()/proc_close() on top of popen().
 *
 * JHP is a single-process script runtime, so a child is a plain pipe to
 * `command` (stderr merged when the caller asks for descriptor 2).  The pipe
 * lands in the regular handle table, which means fread()/fgets()/
 * stream_get_contents() work on $pipes[1] exactly like PHP.
 */
#include "jhp_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  define popen  _popen
#  define pclose _pclose
#else
#  include <sys/wait.h>     /* WIFEXITED/WEXITSTATUS for proc_close() */
#endif

static int spec_is_pipe(JSContext *ctx, JSValueConst spec, unsigned idx)
{
    JSValue v = JS_GetPropertyUint32(ctx, spec, idx);
    int pipe = 0;

    if (JS_IsArray(v)) {
        JSValue k = JS_GetPropertyUint32(ctx, v, 0);
        if (JS_IsString(k)) {
            size_t l = 0;
            const char *s = JS_ToCStringLen(ctx, &l, k);
            if (s) {
                pipe = strncmp(s, "pipe", 4) == 0;
                JS_FreeCString(ctx, s);
            }
        }
        JS_FreeValue(ctx, k);
    }
    JS_FreeValue(ctx, v);
    return pipe;
}

static JSValue js_proc_open(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    jhp_request *r = (jhp_request *)JS_GetContextOpaque(ctx);
    const char *cmd = NULL;
    char *full = NULL;
    FILE *fp;
    int slot;

    (void)this_val;
    if (!r || argc < 1)
        return JS_FALSE;
    cmd = JS_ToCString(ctx, argv[0]);
    if (!cmd)
        return JS_EXCEPTION;
    {
        int merge = argc >= 2 && JS_IsObject(argv[1]) && spec_is_pipe(ctx, argv[1], 2);
        size_t n = strlen(cmd) + 8;
        full = (char *)malloc(n);
        if (!full) {
            JS_FreeCString(ctx, cmd);
            return JS_EXCEPTION;
        }
        snprintf(full, n, "%s%s", cmd, merge ? " 2>&1" : "");
    }
    JS_FreeCString(ctx, cmd);
    fp = popen(full, "r");
    free(full);
    if (!fp)
        return JS_FALSE;
    slot = jhp_file_slot_kind(r, fp, JHP_HANDLE_PROC);
    if (slot < 0) {
        pclose(fp);
        return JS_FALSE;
    }
    /* $pipes[1] is the readable side; $pipes[0] has no writable stdin here */
    if (argc >= 3 && JS_IsObject(argv[2])) {
        JS_SetPropertyUint32(ctx, argv[2], 0, JS_FALSE);
        JS_SetPropertyUint32(ctx, argv[2], 1, JS_NewInt32(ctx, slot));
        if (argc >= 2 && JS_IsObject(argv[1]) && spec_is_pipe(ctx, argv[1], 2))
            JS_SetPropertyUint32(ctx, argv[2], 2, JS_NewInt32(ctx, slot));
    }
    return JS_NewInt32(ctx, slot);
}

static JSValue js_proc_close(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    jhp_request *r = (jhp_request *)JS_GetContextOpaque(ctx);
    int32_t idx = -1, status;

    (void)this_val;
    if (!r || argc < 1)
        return JS_FALSE;
    JS_ToInt32(ctx, &idx, argv[0]);
    if (idx < 0 || idx >= r->file_count || !r->files[idx].used)
        return JS_NewInt32(ctx, -1);
    status = pclose((FILE *)r->files[idx].fp);
    r->files[idx].fp = NULL;
    r->files[idx].used = 0;
    r->files[idx].kind = JHP_HANDLE_FILE;
#ifndef _WIN32
    /* pclose() hands back a wait status, PHP's proc_close() an exit code:
       "exit 3" has to be 3, not 768 */
    if (status == -1)
        status = -1;
    else if (WIFEXITED(status))
        status = WEXITSTATUS(status);
    else if (WIFSIGNALED(status))
        status = 128 + WTERMSIG(status);
#endif
    return JS_NewInt32(ctx, status);
}

int jhp_install_proc(JSContext *ctx, jhp_request *r)
{
    JSValue global, o;

    (void)r;
    global = JS_GetGlobalObject(ctx);
    o = JS_GetPropertyStr(ctx, global, "__jhp");
    JS_SetPropertyStr(ctx, o, "procOpen",
                      JS_NewCFunction(ctx, js_proc_open, "procOpen", 3));
    JS_SetPropertyStr(ctx, o, "procClose",
                      JS_NewCFunction(ctx, js_proc_close, "procClose", 1));
    JS_FreeValue(ctx, o);
    JS_FreeValue(ctx, global);
    return 0;
}
