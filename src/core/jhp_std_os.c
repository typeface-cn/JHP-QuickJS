/* jhp_std_os.c - process / clock / environment primitives */
#include "jhp_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  include <windows.h>
#else
#  include <sys/time.h>
#  include <sys/utsname.h>
#  include <time.h>
#  include <unistd.h>
#endif

static JSValue js_pid(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val; (void)argc; (void)argv;
    return JS_NewInt32(ctx, jhp_getpid());
}

static JSValue js_now_ms(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val; (void)argc; (void)argv;
    return JS_NewInt64(ctx, jhp_now_ms());
}

static JSValue js_mono_ms(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val; (void)argc; (void)argv;
    return JS_NewInt64(ctx, jhp_monotonic_ms());
}

static JSValue js_sleep(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    int64_t ms = 0;
    (void)this_val;
    if (argc >= 1)
        JS_ToInt64(ctx, &ms, argv[0]);
    jhp_sleep_ms(ms);
    return JS_UNDEFINED;
}

static JSValue js_uname(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    JSValue o = JS_NewObject(ctx);
    (void)this_val; (void)argc; (void)argv;
#ifdef _WIN32
    {
        OSVERSIONINFOA vi;
        SYSTEM_INFO si;
        memset(&vi, 0, sizeof(vi));
        vi.dwOSVersionInfoSize = sizeof(vi);
#pragma warning(push)
#pragma warning(disable : 4996)
        GetVersionExA(&vi);
#pragma warning(pop)
        GetSystemInfo(&si);
        JS_SetPropertyStr(ctx, o, "sysname", JS_NewString(ctx, "Windows"));
        JS_SetPropertyStr(ctx, o, "release",
                          JS_NewString(ctx, vi.dwMajorVersion >= 10 ? "10+" : "6.x"));
        JS_SetPropertyStr(ctx, o, "machine",
                          JS_NewString(ctx, si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64
                                                ? "x86_64"
                                                : "x86"));
        JS_SetPropertyStr(ctx, o, "version", JS_NewString(ctx, "Win32"));
        {
            char host[256];
            DWORD hl = (DWORD)sizeof(host);
            if (GetComputerNameA(host, &hl))
                JS_SetPropertyStr(ctx, o, "nodename", JS_NewString(ctx, host));
            else
                JS_SetPropertyStr(ctx, o, "nodename", JS_NewString(ctx, ""));
        }
    }
#else
    {
        struct utsname u;
        if (uname(&u) == 0) {
            JS_SetPropertyStr(ctx, o, "sysname", JS_NewString(ctx, u.sysname));
            JS_SetPropertyStr(ctx, o, "release", JS_NewString(ctx, u.release));
            JS_SetPropertyStr(ctx, o, "machine", JS_NewString(ctx, u.machine));
            JS_SetPropertyStr(ctx, o, "version", JS_NewString(ctx, u.version));
            JS_SetPropertyStr(ctx, o, "nodename", JS_NewString(ctx, u.nodename));
        }
    }
#endif
    return o;
}

static JSValue js_getenv(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    const char *name, *v;
    char *copy;
    (void)this_val;
    if (argc < 1)
        return JS_UNDEFINED;
    name = JS_ToCString(ctx, argv[0]);
    if (!name)
        return JS_EXCEPTION;
    copy = jhp_xstrdup(name);
    JS_FreeCString(ctx, name);
    if (!copy)
        return JS_EXCEPTION;
    v = getenv(copy);
    free(copy);
    if (!v)
        return JS_UNDEFINED;
    return JS_NewString(ctx, v);
}

static JSValue js_setenv(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    const char *name, *value;
    char *n, *v;
    (void)this_val;
    if (argc < 2)
        return JS_FALSE;
    name = JS_ToCString(ctx, argv[0]);
    value = JS_ToCString(ctx, argv[1]);
    if (!name || !value) {
        if (name) JS_FreeCString(ctx, name);
        if (value) JS_FreeCString(ctx, value);
        return JS_EXCEPTION;
    }
    n = jhp_xstrdup(name);
    v = jhp_xstrdup(value);
    JS_FreeCString(ctx, name);
    JS_FreeCString(ctx, value);
    if (!n || !v) {
        free(n);
        free(v);
        return JS_FALSE;
    }
#ifdef _WIN32
    _putenv_s(n, v);
#else
    setenv(n, v, 1);
#endif
    free(n);
    free(v);
    return JS_TRUE;
}

/* randomHex(n) -> 2n hex chars, no length cap (a 256-byte stack buffer used to
   truncate longer requests silently).  Returns null if the OS CSPRNG fails:
   a caller that gets null knows it has no entropy, instead of silently getting
   bytes from an unseeded rand(). */
static JSValue js_random_hex(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    int32_t n = 16;
    unsigned char *buf;
    char *hex;
    static const char digits[] = "0123456789abcdef";
    int32_t i;
    JSValue r;

    (void)this_val;
    if (argc >= 1)
        JS_ToInt32(ctx, &n, argv[0]);
    if (n < 0)
        n = 0;
    if (n > (1 << 20))
        n = 1 << 20;                /* 1 MiB of entropy is never a real request */
    if (n == 0)
        return JS_NewString(ctx, "");
    buf = (unsigned char *)malloc((size_t)n);
    hex = (char *)malloc((size_t)n * 2 + 1);
    if (!buf || !hex) {
        free(buf);
        free(hex);
        return JS_ThrowOutOfMemory(ctx);
    }
    if (jhp_random_bytes(buf, (size_t)n) != 0) {
        free(buf);
        free(hex);
        JS_ThrowInternalError(ctx, "jhp: no OS random source available");
        return JS_EXCEPTION;
    }
    for (i = 0; i < n; i++) {
        hex[i * 2] = digits[buf[i] >> 4];
        hex[i * 2 + 1] = digits[buf[i] & 15];
    }
    hex[n * 2] = '\0';
    free(buf);
    r = JS_NewStringLen(ctx, hex, (size_t)n * 2);
    free(hex);
    return r;
}

/* randomBytes(n) -> Uint8Array(n) of raw CSPRNG bytes.
   A JS string cannot carry arbitrary bytes (it is UTF-8 on the way out, so
   0x80..0xff would turn into 2-3 bytes and strlen() would lie), which is why
   random_bytes() hands back a typed array instead of a string. */
static JSValue js_random_bytes(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    int32_t n = 16;
    unsigned char *buf;
    JSValue r;

    (void)this_val;
    if (argc >= 1)
        JS_ToInt32(ctx, &n, argv[0]);
    if (n < 0)
        n = 0;
    if (n > (1 << 20))
        n = 1 << 20;
    if (n == 0)
        return JS_NewUint8ArrayCopy(ctx, (const uint8_t *)"", 0);
    buf = (unsigned char *)malloc((size_t)n);
    if (!buf)
        return JS_ThrowOutOfMemory(ctx);
    if (jhp_random_bytes(buf, (size_t)n) != 0) {
        free(buf);
        JS_ThrowInternalError(ctx, "jhp: no OS random source available");
        return JS_EXCEPTION;
    }
    r = JS_NewUint8ArrayCopy(ctx, buf, (size_t)n);
    free(buf);
    return r;
}

static JSValue js_temp_dir(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val; (void)argc; (void)argv;
    return JS_NewString(ctx, jhp_temp_dir());
}

int jhp_install_os(JSContext *ctx)
{
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue o = JS_GetPropertyStr(ctx, global, "__jhp");

    JS_SetPropertyStr(ctx, o, "pid", JS_NewCFunction(ctx, js_pid, "pid", 0));
    JS_SetPropertyStr(ctx, o, "nowMs", JS_NewCFunction(ctx, js_now_ms, "nowMs", 0));
    JS_SetPropertyStr(ctx, o, "monoMs", JS_NewCFunction(ctx, js_mono_ms, "monoMs", 0));
    JS_SetPropertyStr(ctx, o, "sleep", JS_NewCFunction(ctx, js_sleep, "sleep", 1));
    JS_SetPropertyStr(ctx, o, "uname", JS_NewCFunction(ctx, js_uname, "uname", 0));
    JS_SetPropertyStr(ctx, o, "getenv", JS_NewCFunction(ctx, js_getenv, "getenv", 1));
    JS_SetPropertyStr(ctx, o, "setenv", JS_NewCFunction(ctx, js_setenv, "setenv", 2));
    JS_SetPropertyStr(ctx, o, "randomHex", JS_NewCFunction(ctx, js_random_hex, "randomHex", 1));
    JS_SetPropertyStr(ctx, o, "randomBytes", JS_NewCFunction(ctx, js_random_bytes, "randomBytes", 1));
    JS_SetPropertyStr(ctx, o, "tempDir", JS_NewCFunction(ctx, js_temp_dir, "tempDir", 0));
    JS_FreeValue(ctx, o);
    JS_FreeValue(ctx, global);
    return 0;
}
