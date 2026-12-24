/* jhp_engine.c - runtime lifecycle, context creation, extension modules */
#include "jhp_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  include <windows.h>
#else
#  include <dlfcn.h>
#  include <pthread.h>
#  include <unistd.h>
#endif

#include "jhp_prelude.h"   /* generated: jhp_prelude_js[], jhp_prelude_js_len */

#ifndef JHP_EXT_SUFFIX
#  ifdef _WIN32
#    define JHP_EXT_SUFFIX ".dll"
#  else
#    define JHP_EXT_SUFFIX ".so"
#  endif
#endif

typedef struct {
    jhp_module *mod;
    void       *handle;
    int         started;
} jhp_ext_module;

static jhp_ext_module *g_exts = NULL;
static int             g_ext_count = 0;
/* 0 = not started, 1 = another thread is starting it, 2 = ready.  Hosts such
   as FrankenJHP create one engine per worker thread, so startup has to be a
   one-time, race-free operation even when several threads call it at once. */
static volatile int    g_state = 0;

static int state_cas(int expected, int desired)
{
#ifdef _WIN32
    return InterlockedCompareExchange((volatile LONG *)&g_state, desired, expected) == expected;
#else
    return __sync_bool_compare_and_swap(&g_state, expected, desired);
#endif
}

static void state_publish(int value)
{
#ifdef _WIN32
    InterlockedExchange((volatile LONG *)&g_state, value);
#else
    __atomic_store_n(&g_state, value, __ATOMIC_RELEASE);
#endif
}

/* the acquire half of the handshake: everything the starting thread wrote
   before state_publish(2) is visible to whoever reads 2 here */
static int state_load(void)
{
#ifdef _WIN32
    return (int)InterlockedCompareExchange((volatile LONG *)&g_state, 0, 0);
#else
    return __atomic_load_n(&g_state, __ATOMIC_ACQUIRE);
#endif
}
static char           *g_ini_path = NULL;
static char           *g_ini_dir = NULL;

/* global lock -------------------------------------------------------- */
#ifdef _WIN32
static CRITICAL_SECTION g_lock;
static int g_lock_ready = 0;
void jhp_lock(void)
{
    if (g_lock_ready)
        EnterCriticalSection(&g_lock);
}
void jhp_unlock(void)
{
    if (g_lock_ready)
        LeaveCriticalSection(&g_lock);
}
static void lock_init(void)
{
    if (!g_lock_ready) {
        InitializeCriticalSection(&g_lock);
        g_lock_ready = 1;
    }
}
#else
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_lock_ready = 1;
void jhp_lock(void)   { pthread_mutex_lock(&g_lock); }
void jhp_unlock(void) { pthread_mutex_unlock(&g_lock); }
static void lock_init(void) { }
#endif

/* per-thread runtime ------------------------------------------------- */
static JHP_TLS JSRuntime *tls_rt = NULL;
static JHP_TLS jhp_request *tls_current = NULL;

JSRuntime *jhp_engine_runtime(void)
{
    long long limit;
    if (tls_rt)
        return tls_rt;
    tls_rt = JS_NewRuntime();
    if (!tls_rt)
        return NULL;
    limit = (long long)jhp_ini_get_size("jhp.memory_limit", 128 * 1024 * 1024);
    if (limit > 0)
        JS_SetMemoryLimit(tls_rt, (size_t)limit);
    JS_SetMaxStackSize(tls_rt, 4 * 1024 * 1024);
    JS_SetInterruptHandler(tls_rt, jhp_engine_interrupt, NULL);
    JS_UpdateStackTop(tls_rt);
    return tls_rt;
}

int jhp_engine_interrupt(JSContext *ctx, void *opaque)
{
    jhp_request *r = tls_current;
    (void)ctx;
    (void)opaque;
    if (!r || r->deadline_ms <= 0)
        return 0;
    if (jhp_monotonic_ms() > r->deadline_ms)
        return 1;
    return 0;
}

/* extension lookup --------------------------------------------------- */
#ifdef _WIN32
static void *lib_open(const char *path) { return (void *)LoadLibraryA(path); }
static void *lib_sym(void *h, const char *name) { return (void *)GetProcAddress((HMODULE)h, name); }
static void lib_close(void *h) { FreeLibrary((HMODULE)h); }
static const char *lib_error(char *buf, size_t len)
{
    DWORD e = GetLastError();
    /* keep the load-failure path informative: LoadLibrary only reports a code */
    snprintf(buf, len, "LoadLibrary failed with error %lu", (unsigned long)e);
    return buf;
}
#else
static void *lib_open(const char *path) { return dlopen(path, RTLD_NOW | RTLD_LOCAL); }
static void *lib_sym(void *h, const char *name) { return dlsym(h, name); }
static void lib_close(void *h) { dlclose(h); }
static const char *lib_error(char *buf, size_t len)
{
    const char *e = dlerror();
    snprintf(buf, len, "%s", e ? e : "unknown dlopen error");
    return buf;
}
#endif

static char *resolve_ext_path(const char *name)
{
    char *base = NULL, *path, *joined;
    const char *dir = jhp_ini_get("jhp.extension_dir", "ext");
    size_t nlen = strlen(name);

    if (strchr(name, '/') || strchr(name, '\\') ||
        (nlen > 4 && !strcasecmp(name + nlen - 4, ".dll")) ||
        (nlen > 3 && !strcasecmp(name + nlen - 3, ".so"))) {
        base = jhp_xstrdup(name);
        if (!base)
            return NULL;
    } else {
        const char *prefix = "jhp_";
        int need_prefix = strncasecmp(name, prefix, 4) != 0;
        size_t total = (need_prefix ? 4 : 0) + nlen + strlen(JHP_EXT_SUFFIX) + 1;
        base = (char *)malloc(total);
        if (!base)
            return NULL;
        snprintf(base, total, "%s%s%s", need_prefix ? prefix : "", name, JHP_EXT_SUFFIX);
    }
    if (jhp_path_is_abs(base)) {
        return base;
    }
    joined = jhp_path_join(dir, base);
    if (joined) {
        free(base);
        base = joined;
    }
    if (!jhp_path_is_abs(base) && g_ini_dir) {
        path = jhp_path_join(g_ini_dir, base);
        if (path) {
            free(base);
            base = path;
        }
    }
    return base;
}

static int load_one_extension(const char *name)
{
    char errbuf[512], *path;
    void *handle;
    jhp_module *(*entry)(void);
    jhp_module *mod;

    path = resolve_ext_path(name);
    if (!path)
        return -1;
    handle = lib_open(path);
    if (!handle) {
        jhp_log(JHP_LOG_WARN, "unable to load extension \"%s\" (%s): %s",
                name, path, lib_error(errbuf, sizeof(errbuf)));
        free(path);
        return -1;
    }
    entry = (jhp_module * (*)(void)) lib_sym(handle, JHP_MODULE_ENTRY_SYMBOL);
    if (!entry) {
        jhp_log(JHP_LOG_WARN, "extension \"%s\" does not export %s", path,
                JHP_MODULE_ENTRY_SYMBOL);
        lib_close(handle);
        free(path);
        return -1;
    }
    mod = entry();
    if (!mod || mod->abi_version != JHP_MODULE_ABI) {
        jhp_log(JHP_LOG_WARN, "extension \"%s\" has incompatible ABI (got %u, want %u)",
                path, mod ? mod->abi_version : 0u, (unsigned)JHP_MODULE_ABI);
        lib_close(handle);
        free(path);
        return -1;
    }
    if (mod->module_startup && mod->module_startup() != 0) {
        jhp_log(JHP_LOG_WARN, "extension \"%s\" module_startup failed", path);
        lib_close(handle);
        free(path);
        return -1;
    }
    {
        jhp_ext_module *nl = (jhp_ext_module *)realloc(
            g_exts, (size_t)(g_ext_count + 1) * sizeof(jhp_ext_module));
        if (!nl) {
            lib_close(handle);
            free(path);
            return -1;
        }
        g_exts = nl;
        g_exts[g_ext_count].mod = mod;
        g_exts[g_ext_count].handle = handle;
        g_exts[g_ext_count].started = 1;
        g_ext_count++;
    }
    jhp_log(JHP_LOG_DEBUG, "extension loaded: %s %s (%s)", mod->name ? mod->name : name,
            mod->version ? mod->version : "?", path);
    free(path);
    return 0;
}

int jhp_engine_load_extensions(void)
{
    int i, n = jhp_ini_extension_count();
    for (i = 0; i < n; i++)
        load_one_extension(jhp_ini_extension_at(i));
    return 0;
}

void jhp_engine_unload_extensions(void)
{
    int i;
    for (i = g_ext_count - 1; i >= 0; i--) {
        if (g_exts[i].mod && g_exts[i].mod->module_shutdown)
            g_exts[i].mod->module_shutdown();
        if (g_exts[i].handle)
            lib_close(g_exts[i].handle);
    }
    free(g_exts);
    g_exts = NULL;
    g_ext_count = 0;
}

int jhp_module_count(void)
{
    return g_ext_count;
}

const char *jhp_module_name(int index)
{
    if (index < 0 || index >= g_ext_count)
        return NULL;
    return g_exts[index].mod->name;
}

const char *jhp_module_version(int index)
{
    if (index < 0 || index >= g_ext_count)
        return NULL;
    return g_exts[index].mod->version;
}

/* extension function trampoline -------------------------------------- */
JHP_LOCAL JSValue jhp_ext_trampoline(JSContext *ctx, JSValueConst this_val, int argc,
                                     JSValueConst *argv, int magic)
{
    jhp_request *r = (jhp_request *)JS_GetContextOpaque(ctx);
    jhp_args args;
    int remaining = magic, m;

    (void)this_val;
    for (m = 0; m < g_ext_count; m++) {
        const jhp_function_entry *fn = g_exts[m].mod->functions;
        int count = 0;
        if (!fn)
            continue;
        while (fn[count].name)
            count++;
        if (remaining < count) {
            args.ctx = ctx;
            args.argc = argc;
            args.argv = (JSValue *)argv;
            args.request = r;
            return fn[remaining].handler(&args);
        }
        remaining -= count;
    }
    return JS_ThrowInternalError(ctx, "invalid extension function index");
}

static int register_extension_functions(JSContext *ctx, jhp_request *r)
{
    JSValue global = JS_GetGlobalObject(ctx);
    int m, magic = 0;

    for (m = 0; m < g_ext_count; m++) {
        const jhp_function_entry *fn = g_exts[m].mod->functions;
        int i = 0;
        if (g_exts[m].mod->request_startup)
            g_exts[m].mod->request_startup(r);
        if (!fn)
            continue;
        while (fn[i].name) {
            JSValue f = JS_NewCFunction2(ctx, (JSCFunction *)(void *)jhp_ext_trampoline, fn[i].name,
                                         fn[i].argc, JS_CFUNC_generic_magic, magic);
            JS_SetPropertyStr(ctx, global, fn[i].name, f);
            magic++;
            i++;
        }
    }
    JS_FreeValue(ctx, global);
    return 0;
}


/* evaluate the embedded standard library (src/js/jhp_prelude.js) */
void jhp_run_prelude(JSContext *ctx, jhp_request *r)
{
    JSValue v = JS_Eval(ctx, (const char *)jhp_prelude_js, jhp_prelude_js_len,
                        "<jhp:prelude>", JS_EVAL_TYPE_GLOBAL);
    (void)r;
    if (JS_IsException(v)) {
        JSValue e = JS_GetException(ctx);
        const char *msg = JS_ToCString(ctx, e);
        jhp_log(JHP_LOG_ERROR, "jhp: prelude failed to load: %s", msg ? msg : "?");
        if (msg)
            JS_FreeCString(ctx, msg);
        JS_FreeValue(ctx, e);
    }
    JS_FreeValue(ctx, v);
}

/* context ------------------------------------------------------------ */
JSContext *jhp_engine_new_context(jhp_request *r)
{
    JSRuntime *rt = jhp_engine_runtime();
    JSContext *ctx;
    JSValue global;
    int i;

    if (!rt)
        return NULL;
    tls_current = r;
    ctx = JS_NewContext(rt);
    if (!ctx) {
        tls_current = NULL;
        return NULL;
    }
    r->rt = rt;
    r->ctx = ctx;
    JS_SetContextOpaque(ctx, r);
    JS_SetInterruptHandler(rt, jhp_engine_interrupt, NULL);

    if (jhp_install_builtins(ctx, r) != 0) {
        JS_FreeContext(ctx);
        r->ctx = NULL;
        tls_current = NULL;
        return NULL;
    }
    jhp_run_prelude(ctx, r);
    if (jhp_install_superglobals(ctx, r) != 0) {
        JS_FreeContext(ctx);
        r->ctx = NULL;
        tls_current = NULL;
        return NULL;
    }
    register_extension_functions(ctx, r);

    /* module version constant, like PHP_VERSION */
    global = JS_GetGlobalObject(ctx);
    {
        /* the list extension_loaded() / get_loaded_extensions() look at;
           "jhp_apcu" also answers to "apcu" */
        int n = jhp_module_count(), k, idx = 0;
        JSValue arr = JS_NewArray(ctx);
        for (k = 0; k < n; k++) {
            const char *mname = jhp_module_name(k);
            if (!mname)
                continue;
            JS_SetPropertyUint32(ctx, arr, (uint32_t)idx++, JS_NewString(ctx, mname));
            if (!strncmp(mname, "jhp_", 4))
                JS_SetPropertyUint32(ctx, arr, (uint32_t)idx++,
                                     JS_NewString(ctx, mname + 4));
        }
        JS_SetPropertyStr(ctx, global, "__jhp_extensions", arr);
    }
    JS_SetPropertyStr(ctx, global, "JHP_VERSION", JS_NewString(ctx, JHP_VERSION));
    {
        char build[128];
        snprintf(build, sizeof(build), "JHP %s (QuickJS) %s", JHP_VERSION,
#ifdef JHP_THREAD_SAFE
                 "ts"
#else
                 "nts"
#endif
        );
        JS_SetPropertyStr(ctx, global, "JHP_BUILD", JS_NewString(ctx, build));
    }
    JS_FreeValue(ctx, global);
    (void)i;
    return ctx;
}

void jhp_engine_drop_context(jhp_request *r)
{
    int i, m;
    if (!r->ctx) {
        tls_current = NULL;
        return;
    }
    for (m = 0; m < g_ext_count; m++) {
        if (g_exts[m].mod && g_exts[m].mod->request_shutdown)
            g_exts[m].mod->request_shutdown(r);
    }
    if (r->ext_data) {
        for (i = 0; i < r->ext_data_count; i++)
            free(r->ext_data[i]);
        free(r->ext_data);
        r->ext_data = NULL;
        r->ext_data_count = 0;
    }
    JS_FreeContext(r->ctx);
    r->ctx = NULL;
    tls_current = NULL;
}

/* startup ------------------------------------------------------------ */
const char *jhp_version(void)
{
    return JHP_VERSION;
}

const char *jhp_build_id(void)
{
    return "jhp-" JHP_VERSION "-qjs";
}

int jhp_is_started(void)
{
    return state_load() == 2;
}

/* "<dir of the running executable>/jhp.ini" - the zip build ships the ini
   next to jhp.exe, so a script started from another directory still finds it */
static char *exe_side_ini(void)
{
#ifdef _WIN32
    /* MAX_PATH is not enough for long install paths: ask for 4096 chars */
    char buf[4096];
    DWORD n = GetModuleFileNameA(NULL, buf, (DWORD)sizeof(buf));
    if (n == 0 || n >= sizeof(buf))
        return NULL;
#else
    char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0)
        return NULL;
    buf[n] = '\0';
#endif
    {
        char *dir = jhp_path_dirname(buf);
        char *cand = dir ? jhp_path_join(dir, "jhp.ini") : NULL;
        free(dir);
        if (cand && jhp_path_is_file(cand))
            return cand;
        free(cand);
    }
    return NULL;
}

static char *find_ini(void)
{
    const char *env = getenv("JHP_INI");
    char *side;

    if (env && *env && jhp_path_is_file(env))
        return jhp_xstrdup(env);
    side = exe_side_ini();
    if (side)
        return side;
    if (jhp_path_is_file("jhp.ini"))
        return jhp_xstrdup("jhp.ini");
    return NULL;
}

int jhp_startup(const char *ini_path)
{
    char *path = NULL;

    if (state_load() == 2)
        return 0;
    if (!state_cas(0, 1)) {
        /* someone else is starting up: wait for it instead of parsing the
           ini twice or loading every extension twice */
        int spins = 0;
        while (state_load() != 2) {
            jhp_sleep_ms(spins < 100 ? 1 : 10);
            if (++spins > 30000)     /* ~5 minutes: something is very wrong */
                return -1;
        }
        return 0;
    }
    lock_init();
    jhp_ini_defaults();
    if (ini_path && *ini_path) {
        /* "-c" accepts either a file or a directory containing jhp.ini */
        path = jhp_path_is_dir(ini_path) ? jhp_path_join(ini_path, "jhp.ini")
                                         : jhp_xstrdup(ini_path);
    } else {
        path = find_ini();
    }
    if (path) {
        if (jhp_ini_parse_file(path) != 0)
            jhp_log(JHP_LOG_WARN, "cannot read ini file: %s", path);
        g_ini_path = path;
        g_ini_dir = jhp_path_dirname(path);
    }
    jhp_ini_apply_overrides();
    jhp_compile_cache_init();
    jhp_engine_load_extensions();
    /* PHP extension host: only if jhp.php_host.dir is set */
    jhp_phpext_boot();          /* direct php_*.dll loading (optional) */
    if (jhp_phphost_boot() != 0)
        jhp_log(JHP_LOG_WARN, "php-host: %s", jhp_phphost_error());
    state_publish(2);
    jhp_log(JHP_LOG_DEBUG, "JHP %s started (%s)", JHP_VERSION, jhp_build_id());
    return 0;
}

int jhp_is_thread_safe(void)
{
#ifdef JHP_THREAD_SAFE
    return 1;
#else
    return 0;
#endif
}

JHP_API void jhp_thread_cleanup(void)
{
    if (tls_rt) {
        JS_FreeRuntime(tls_rt);
        tls_rt = NULL;
    }
    tls_current = NULL;
}

void jhp_shutdown(void)
{
    if (state_load() != 2)
        return;
    jhp_thread_cleanup();
    jhp_engine_unload_extensions();
    jhp_compile_cache_flush();
    jhp_ini_free();
    free(g_ini_path);
    free(g_ini_dir);
    g_ini_path = NULL;
    g_ini_dir = NULL;
    state_publish(0);
}
