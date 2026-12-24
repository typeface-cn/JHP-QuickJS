/*
 * jhp_phpext.c - load a real PHP extension binary into the JHP process.
 *
 * This is the "direct" path: no php8ts.dll is involved.  The extension was
 * compiled against php-src headers and imports the Zend API from php8ts.dll;
 * jhp8ts.dll exports that API itself (jhp_zend_core.c / jhp_zend_api.c), so
 * the loader only has to
 *   1. dlopen the file (its imports bind to our exports),
 *   2. call get_module(),
 *   3. run the module startup hook,
 *   4. index the function table and call handlers with a call frame we build.
 *
 * Values cross the JS boundary as a small JSON envelope (strings base64), the
 * same shape the extension host used, so both paths can share the prelude.
 */
#include "jhp_zend_abi.h"
#include "jhp_zend_abi_priv.h"
#include "jhp_zend_api.h"
#include "jhp_phpext.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#  include <windows.h>
#else
#  include <dlfcn.h>
#endif

/* ------------------------------------------------------------------ */
/* module registry of loaded binaries                                  */
/* ------------------------------------------------------------------ */

#define ZH_MAX_EXT 64

typedef struct {
    char               name[64];
    const char        *version;
    zend_module_entry *mod;
#if defined(_WIN32)
    HMODULE            handle;
#else
    void              *handle;
#endif
    int                fn_count;
    /* exported functions of this module, for lookup by name */
    struct zh_fn *fns;
    struct zh_fn *fns_tail;
} zh_ext_t;

typedef struct zh_fn {
    zend_string              *name;
    zend_internal_function    ifunc;
    struct zh_fn             *next;
} zh_fn;

static zh_ext_t zh_exts[ZH_MAX_EXT];
static int      zh_ext_count = 0;
static char     zh_last_error[512];

JHP_API const char *jhp_phpext_error(void)
{
    return zh_last_error;
}

static void zh_err(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(zh_last_error, sizeof(zh_last_error), fmt, ap);
    va_end(ap);
}

JHP_API int jhp_phpext_count(void)
{
    return zh_ext_count;
}

/* ------------------------------------------------------------------ */
/* function table layout depends on the extension's API version        */
/* ------------------------------------------------------------------ */
/* php 8.3 (and earlier 8.x) end zend_function_entry after `flags`; 8.4 added
 * frameless_function_infos/doc_comment and widened flags to 64 bits.  The
 * module entry itself tells us which layout it was built with, so the host
 * adapts instead of assuming one. */
#define ZH_API_84 20240924u

typedef struct {
    const char *fname;
    zif_handler handler;
    const void *arg_info;
    uint32_t    num_args;
    uint32_t    flags;
} zh_fentry83;

typedef struct {
    const char *fname;
    zif_handler handler;
    const void *arg_info;
    uint32_t    num_args;
    uint64_t    flags;
    const void *frameless_function_infos;
    const char *doc_comment;
} zh_fentry84;

typedef struct {
    const char *fname;
    zif_handler handler;
    uint32_t    num_args;
    uint64_t    flags;
} zh_fentry_view;

static zh_fentry_view zh_fentry_get(const void *table, int index, unsigned int api)
{
    zh_fentry_view v;
    memset(&v, 0, sizeof(v));
    if (api >= ZH_API_84) {
        const zh_fentry84 *e = (const zh_fentry84 *)table + index;
        v.fname = e->fname; v.handler = e->handler;
        v.num_args = e->num_args; v.flags = e->flags;
    } else {
        const zh_fentry83 *e = (const zh_fentry83 *)table + index;
        v.fname = e->fname; v.handler = e->handler;
        v.num_args = e->num_args; v.flags = e->flags;
    }
    return v;
}

/* ------------------------------------------------------------------ */
/* loading                                                            */
/* ------------------------------------------------------------------ */

#if defined(_WIN32)
typedef void *(*zh_get_module_fn)(void);
#else
typedef void *(*zh_get_module_fn)(void);
#endif

static int zh_path_join(char *out, size_t cap, const char *dir, const char *file)
{
    size_t d = strlen(dir);
    int need_sep = d && dir[d - 1] != '/' && dir[d - 1] != '\\';
#if defined(_WIN32)
    const char *sep = "\\";
#else
    const char *sep = "/";
#endif
    if ((size_t)snprintf(out, cap, "%s%s%s", dir, need_sep ? sep : "", file) >= cap)
        return -1;
    return 0;
}

/* Build the file name for an extension: php_<name>.dll on Windows (the name
   the official builds use), <name>.so elsewhere. */
static int zh_ext_filename(char *out, size_t cap, const char *name)
{
    size_t n = strlen(name);
    /* allow the caller to pass a full file name */
    if (n > 4 && (strcmp(name + n - 4, ".dll") == 0 || strcmp(name + n - 3, ".so") == 0)) {
        snprintf(out, cap, "%s", name);
        return 0;
    }
#if defined(_WIN32)
    if (n > 4 && strncmp(name, "php_", 4) == 0)
        snprintf(out, cap, "%s.dll", name);
    else
        snprintf(out, cap, "php_%s.dll", name);
#else
    snprintf(out, cap, "%s.so", name);
#endif
    return 0;
}

JHP_API int jhp_phpext_load(const char *root, const char *name, char *err, size_t errlen)
{
    char file[512], path[1024];
    zh_ext_t *ext;
    zh_get_module_fn get_module;
    zend_module_entry *mod;
    int i;

    zh_last_error[0] = '\0';
    if (!root || !*root) { zh_err("extension directory not given"); goto fail; }
    if (!name || !*name) { zh_err("extension name not given"); goto fail; }
    if (zh_ext_count >= ZH_MAX_EXT) { zh_err("too many extensions loaded"); goto fail; }

    zh_ext_filename(file, sizeof(file), name);
    if (zh_path_join(path, sizeof(path), root, file) != 0) { zh_err("path too long"); goto fail; }

    for (i = 0; i < zh_ext_count; i++) {
        if (strcmp(zh_exts[i].name, name) == 0) {
            /* already loaded: no-op */
            if (err && errlen) snprintf(err, errlen, "%s", "");
            return 0;
        }
    }

    ext = &zh_exts[zh_ext_count];
    memset(ext, 0, sizeof(*ext));
    snprintf(ext->name, sizeof(ext->name), "%s", name);

#if defined(_WIN32)
    {
        /* Dependencies of the extension (libcrypto-3-x64.dll and friends) live
           next to php.exe, not in ext\, so the search path must include root. */
        SetDllDirectoryA(root);
        ext->handle = LoadLibraryExA(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (!ext->handle) {
            DWORD e = GetLastError();
            zh_err("LoadLibrary(%s) failed: win32 error %lu", path, (unsigned long)e);
            goto fail;
        }
        get_module = (zh_get_module_fn)(void *)GetProcAddress(ext->handle, "get_module");
        if (!get_module) {
            zh_err("%s does not export get_module (not a PHP extension?)", file);
            FreeLibrary(ext->handle);
            goto fail;
        }
    }
#else
    ext->handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!ext->handle) {
        zh_err("dlopen(%s) failed: %s", path, dlerror());
        goto fail;
    }
    *(void **)(&get_module) = dlsym(ext->handle, "get_module");
    if (!get_module) {
        zh_err("%s does not export get_module (not a PHP extension?)", file);
        dlclose(ext->handle);
        goto fail;
    }
#endif

    mod = (zend_module_entry *)get_module();
    if (!mod) { zh_err("%s: get_module() returned NULL", file); goto fail_unload; }
    if (mod->size != sizeof(zend_module_entry) && mod->size > sizeof(zend_module_entry)) {
        /* a newer/older php-src layout: warn but keep going, the fields we
           read (name/version/functions/startup) are at stable offsets */
        jhp_zext_log("Notice", "%s: module entry size %u, host expects %u", file,
                     (unsigned)mod->size, (unsigned)sizeof(zend_module_entry));
    }
    if (mod->zend_api != 0) {
        /* ZEND_MODULE_API_NO; ours is compiled for the 8.x ABI. A mismatch is
           not fatal here because we never execute PHP opcodes, but it is worth
           surfacing when a module refuses to start. */
    }
    ext->mod = mod;
    ext->version = mod->version ? mod->version : "?";

    if (zend_register_module_ex(mod, MODULE_TEMPORARY) != SUCCESS) {
        zh_err("%s: module registration failed", file);
        goto fail_unload;
    }

    if (mod->module_startup_func) {
        zend_result r = mod->module_startup_func(MODULE_TEMPORARY, mod->module_number);
        if (r != SUCCESS) {
            zh_err("%s: MINIT failed", file);
            zend_unregister_ini_entries_ex(mod->module_number, 0);
            zend_unregister_module(mod);
            goto fail_unload;
        }
    }

    /* index the exported functions (layout depends on the module's API no) */
    if (mod->functions) {
        int idx;
        for (idx = 0; ; idx++) {
            zh_fentry_view fe = zh_fentry_get(mod->functions, idx, mod->zend_api);
            if (!fe.fname) break;
            zh_fn *fn = (zh_fn *)calloc(1, sizeof(zh_fn));
            if (!fe.handler) continue;      /* abstract/alias placeholder */
            fn->name = zend_string_init_interned(fe.fname, strlen(fe.fname), 1);
            fn->ifunc.type = ZEND_INTERNAL_FUNCTION;
            fn->ifunc.fn_flags = (uint32_t)fe.flags;
            fn->ifunc.function_name = fn->name;
            fn->ifunc.num_args = fe.num_args;
            fn->ifunc.required_num_args = 0;
            fn->ifunc.handler = fe.handler;
            fn->ifunc.module = (zend_module_entry *)ext->mod;
            if (ext->fns_tail) ext->fns_tail->next = fn; else ext->fns = fn;
            ext->fns_tail = fn;
            ext->fn_count++;
        }
    }

    zh_ext_count++;
    if (err && errlen) snprintf(err, errlen, "%s", "");
    return 0;

fail_unload:
#if defined(_WIN32)
    if (ext->handle) FreeLibrary(ext->handle);
#else
    if (ext->handle) dlclose(ext->handle);
#endif
    memset(ext, 0, sizeof(*ext));
fail:
    if (err && errlen) snprintf(err, errlen, "%s", zh_last_error);
    return -1;
}

/* The Windows official DLLs import from "php8ts.dll" by name; when JHP ships
 * its own runtime under that name it must be findable.  Nothing to do here on
 * POSIX, where the dynamic linker resolves against the loaded jhp library. */

/* ------------------------------------------------------------------ */
/* lookup                                                             */
/* ------------------------------------------------------------------ */

static zh_fn *zh_find_fn(const char *name)
{
    int i;
    for (i = 0; i < zh_ext_count; i++) {
        zh_fn *fn = zh_exts[i].fns;
        for (; fn; fn = fn->next) {
            if (strcmp(fn->name->val, name) == 0) return fn;
        }
    }
    return NULL;
}

JHP_API char *jhp_phpext_info(void)
{
    char *out;
    size_t cap = 256, len = 0;
    int i;
    out = (char *)malloc(cap);
    len += (size_t)snprintf(out, cap, "{\"loaded\":%d,\"modules\":[", zh_ext_count);
    for (i = 0; i < zh_ext_count; i++) {
        char item[256];
        int n = snprintf(item, sizeof(item), "%s{\"name\":\"%s\",\"version\":\"%s\",\"functions\":%d}",
                         i ? "," : "", zh_exts[i].name,
                         zh_exts[i].version ? zh_exts[i].version : "", zh_exts[i].fn_count);
        if (len + (size_t)n + 16 > cap) { cap = (len + (size_t)n) * 2; out = (char *)realloc(out, cap); }
        memcpy(out + len, item, (size_t)n);
        len += (size_t)n;
    }
    out[len++] = ']';
    out[len++] = '}';
    out[len] = '\0';
    return out;
}

/* ------------------------------------------------------------------ */
/* base64                                                             */
/* ------------------------------------------------------------------ */

static const char zh_b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static char *zh_b64_encode(const unsigned char *in, size_t len)
{
    char *out = (char *)malloc((len + 2) / 3 * 4 + 1);
    size_t i, o = 0;
    for (i = 0; i + 2 < len; i += 3) {
        out[o++] = zh_b64[in[i] >> 2];
        out[o++] = zh_b64[((in[i] & 3) << 4) | (in[i + 1] >> 4)];
        out[o++] = zh_b64[((in[i + 1] & 15) << 2) | (in[i + 2] >> 6)];
        out[o++] = zh_b64[in[i + 2] & 63];
    }
    if (i < len) {
        out[o++] = zh_b64[in[i] >> 2];
        if (i + 1 < len) {
            out[o++] = zh_b64[((in[i] & 3) << 4) | (in[i + 1] >> 4)];
            out[o++] = zh_b64[(in[i + 1] & 15) << 2];
        } else {
            out[o++] = zh_b64[(in[i] & 3) << 4];
            out[o++] = '=';
        }
        out[o++] = '=';
    }
    out[o] = '\0';
    return out;
}

static int zh_b64_val(int c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static unsigned char *zh_b64_decode(const char *in, size_t *out_len)
{
    size_t n = strlen(in), o = 0, i;
    unsigned char *out = (unsigned char *)malloc(n / 4 * 3 + 4);
    int quad[4], q = 0;
    for (i = 0; i < n; i++) {
        if (in[i] == '=' || in[i] == '\n' || in[i] == '\r') continue;
        quad[q++] = zh_b64_val((unsigned char)in[i]);
        if (q == 4) {
            out[o++] = (unsigned char)((quad[0] << 2) | (quad[1] >> 4));
            out[o++] = (unsigned char)(((quad[1] & 15) << 4) | (quad[2] >> 2));
            out[o++] = (unsigned char)(((quad[2] & 3) << 6) | quad[3]);
            q = 0;
        }
    }
    if (q == 2) {
        out[o++] = (unsigned char)((quad[0] << 2) | (quad[1] >> 4));
    } else if (q == 3) {
        out[o++] = (unsigned char)((quad[0] << 2) | (quad[1] >> 4));
        out[o++] = (unsigned char)(((quad[1] & 15) << 4) | (quad[2] >> 2));
    }
    *out_len = o;
    return out;
}

/* ------------------------------------------------------------------ */
/* minimal JSON reader for the argument list                          */
/* ------------------------------------------------------------------ */

typedef struct {
    const char *p;
} zh_json_t;

static void zh_js_ws(zh_json_t *j) { while (*j->p == ' ' || *j->p == '\t' || *j->p == '\n' || *j->p == '\r') j->p++; }

static int zh_js_expect(zh_json_t *j, char c)
{
    zh_js_ws(j);
    if (*j->p != c) return -1;
    j->p++;
    return 0;
}

/* returns a malloc'd string; *len set */
static char *zh_js_string(zh_json_t *j, size_t *len)
{
    char *out;
    size_t cap = strlen(j->p) + 1, o = 0;
    if (zh_js_expect(j, '"') != 0) return NULL;
    out = (char *)malloc(cap);
    while (*j->p && *j->p != '"') {
        if (*j->p == '\\' && j->p[1]) {
            j->p++;
            switch (*j->p) {
            case 'n': out[o++] = '\n'; break;
            case 't': out[o++] = '\t'; break;
            case 'r': out[o++] = '\r'; break;
            case 'b': out[o++] = '\b'; break;
            case 'f': out[o++] = '\f'; break;
            case 'u': {
                unsigned code = 0;
                int k;
                for (k = 1; k <= 4 && j->p[k]; k++) {
                    int c = j->p[k];
                    code <<= 4;
                    if (c >= '0' && c <= '9') code |= (unsigned)(c - '0');
                    else if (c >= 'a' && c <= 'f') code |= (unsigned)(c - 'a' + 10);
                    else if (c >= 'A' && c <= 'F') code |= (unsigned)(c - 'A' + 10);
                }
                j->p += 4;
                if (code < 0x80) out[o++] = (char)code;
                else if (code < 0x800) {
                    out[o++] = (char)(0xc0 | (code >> 6));
                    out[o++] = (char)(0x80 | (code & 0x3f));
                } else {
                    out[o++] = (char)(0xe0 | (code >> 12));
                    out[o++] = (char)(0x80 | ((code >> 6) & 0x3f));
                    out[o++] = (char)(0x80 | (code & 0x3f));
                }
                break;
            }
            default: out[o++] = *j->p; break;
            }
            j->p++;
        } else {
            out[o++] = *j->p++;
        }
    }
    if (*j->p == '"') j->p++;
    out[o] = '\0';
    if (len) *len = o;
    return out;
}

static char *zh_js_raw(zh_json_t *j)
{
    const char *start = j->p;
    while (*j->p && *j->p != ',' && *j->p != '}' && *j->p != ']') j->p++;
    {
        size_t n = (size_t)(j->p - start);
        char *s = (char *)malloc(n + 1);
        memcpy(s, start, n);
        s[n] = '\0';
        return s;      /* caller trims */
    }
}

static void zh_trim(char *s)
{
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\n' || s[n - 1] == '\r')) s[--n] = '\0';
    {
        size_t i = 0;
        while (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r') i++;
        if (i) memmove(s, s + i, strlen(s + i) + 1);
    }
}

/* one argument: {"t":"s","v":"..."} -> zval */
static int zh_arg_to_zval(zh_json_t *j, zval *out)
{
    char *key, *val;
    char type = 's';
    char *b64 = NULL;
    int is_null = 0;
    int has_value = 0;

    if (zh_js_expect(j, '{') != 0) return -1;
    zh_js_ws(j);
    while (*j->p && *j->p != '}') {
        key = zh_js_string(j, NULL);
        if (!key) return -1;
        if (zh_js_expect(j, ':') != 0) { free(key); return -1; }
        zh_js_ws(j);
        if (strcmp(key, "t") == 0) {
            val = zh_js_string(j, NULL);
            if (val && val[0]) type = val[0];
            free(val);
        } else if (strcmp(key, "v") == 0) {
            if (*j->p == '"') {
                b64 = zh_js_string(j, NULL);
            } else {
                val = zh_js_raw(j);
                zh_trim(val);
                b64 = val;
            }
            has_value = 1;
            if (strcmp(b64, "null") == 0) is_null = 1;
        } else {
            /* skip unknown member */
            if (*j->p == '"') { char *s = zh_js_string(j, NULL); free(s); }
            else { char *s = zh_js_raw(j); free(s); }
        }
        free(key);
        zh_js_ws(j);
        if (*j->p == ',') { j->p++; zh_js_ws(j); }
    }
    if (*j->p == '}') j->p++;

    switch (type) {
    case 'n':
        if (!has_value || is_null) { ZVAL_NULL(out); break; }
        if (strchr(b64, '.') || strchr(b64, 'e') || strchr(b64, 'E')) ZVAL_DOUBLE(out, strtod(b64, NULL));
        else ZVAL_LONG(out, (zend_long)strtoll(b64, NULL, 10));
        break;
    case 'b':
        ZVAL_BOOL(out, b64 && (b64[0] == 't' || b64[0] == '1'));
        break;
    case 'z':
        ZVAL_NULL(out);
        break;
    case 's':
    default: {
        size_t len = 0;
        unsigned char *raw = b64 ? zh_b64_decode(b64, &len) : NULL;
        const char *bytes = raw ? (const char *)raw : "";
        ZVAL_STR(out, zend_string_init(bytes, len, 0));
        free(raw);
        break;
    }
    }
    free(b64);
    return 0;
}

/* ------------------------------------------------------------------ */
/* marshalling results                                                */
/* ------------------------------------------------------------------ */

static void zh_json_escape_append(char **out, size_t *len, size_t *cap, const char *s, size_t n)
{
    size_t i;
    size_t need = *len + n * 6 + 2;
    if (need > *cap) {
        while (need > *cap) *cap = *cap ? *cap * 2 : 256;
        *out = (char *)realloc(*out, *cap);
    }
    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"' || c == '\\') { (*out)[(*len)++] = '\\'; (*out)[(*len)++] = (char)c; }
        else if (c == '\n') { (*out)[(*len)++] = '\\'; (*out)[(*len)++] = 'n'; }
        else if (c == '\r') { (*out)[(*len)++] = '\\'; (*out)[(*len)++] = 'r'; }
        else if (c == '\t') { (*out)[(*len)++] = '\\'; (*out)[(*len)++] = 't'; }
        else if (c < 0x20) { (*len) += (size_t)sprintf(*out + *len, "\\u%04x", c); }
        else (*out)[(*len)++] = (char)c;
    }
    (*out)[*len] = '\0';
}

static void zh_append(char **out, size_t *len, size_t *cap, const char *s)
{
    size_t n = strlen(s);
    if (*len + n + 1 > *cap) {
        while (*len + n + 1 > *cap) *cap = *cap ? *cap * 2 : 256;
        *out = (char *)realloc(*out, *cap);
    }
    memcpy(*out + *len, s, n + 1);
    *len += n;
}

/* zval -> {"t":..,"v":..} */
static void zh_zval_to_json(zval *v, char **out, size_t *len, size_t *cap, int depth)
{
    char buf[64];
    if (depth > 8) { zh_append(out, len, cap, "{\"t\":\"z\"}"); return; }
    switch (Z_TYPE_P(v)) {
    case IS_NULL:
    case IS_UNDEF:
        zh_append(out, len, cap, "{\"t\":\"z\"}");
        break;
    case IS_TRUE:
        zh_append(out, len, cap, "{\"t\":\"b\",\"v\":true}");
        break;
    case IS_FALSE:
        zh_append(out, len, cap, "{\"t\":\"b\",\"v\":false}");
        break;
    case IS_LONG:
        snprintf(buf, sizeof(buf), "{\"t\":\"n\",\"v\":%" PRId64 "}", (int64_t)Z_LVAL_P(v));
        zh_append(out, len, cap, buf);
        break;
    case IS_DOUBLE:
        snprintf(buf, sizeof(buf), "{\"t\":\"d\",\"v\":%.17g}", Z_DVAL_P(v));
        zh_append(out, len, cap, buf);
        break;
    case IS_STRING: {
        char *b64 = zh_b64_encode((const unsigned char *)Z_STRVAL_P(v), Z_STRLEN_P(v));
        zh_append(out, len, cap, "{\"t\":\"s\",\"v\":\"");
        zh_append(out, len, cap, b64);
        zh_append(out, len, cap, "\"}");
        free(b64);
        break;
    }
    case IS_ARRAY: {
        HashTable *ht = Z_ARRVAL_P(v);
        uint32_t i;
        int first = 1;
        zh_append(out, len, cap, "{\"t\":\"a\",\"v\":[");
        for (i = 0; i < ht->nNumUsed; i++) {
            Bucket *b = &ht->arData[i];
            if (Z_TYPE(b->val) == IS_UNDEF) continue;
            if (!first) zh_append(out, len, cap, ",");
            first = 0;
            if (b->key) {
                zh_append(out, len, cap, "{\"k\":\"");
                zh_json_escape_append(out, len, cap, b->key->val, b->key->len);
                zh_append(out, len, cap, "\",\"v\":");
                zh_zval_to_json(&b->val, out, len, cap, depth + 1);
                zh_append(out, len, cap, "}");
            } else {
                snprintf(buf, sizeof(buf), "{\"i\":%" PRId64 ",\"v\":", (int64_t)b->h);
                zh_append(out, len, cap, buf);
                zh_zval_to_json(&b->val, out, len, cap, depth + 1);
                zh_append(out, len, cap, "}");
            }
        }
        zh_append(out, len, cap, "]}");
        break;
    }
    case IS_RESOURCE:
        snprintf(buf, sizeof(buf), "{\"t\":\"r\",\"v\":%" PRId64 "}", (int64_t)Z_RES_P(v)->handle);
        zh_append(out, len, cap, buf);
        break;
    case IS_REFERENCE:
        zh_zval_to_json(&Z_REF_P(v)->val, out, len, cap, depth + 1);
        break;
    default:
        zh_append(out, len, cap, "{\"t\":\"z\"}");
        break;
    }
}

/* ------------------------------------------------------------------ */
/* calling                                                            */
/* ------------------------------------------------------------------ */

JHP_API int jhp_phpext_function_total(void)
{
    int i, n = 0;
    for (i = 0; i < zh_ext_count; i++) n += zh_exts[i].fn_count;
    return n;
}

JHP_API const char *jhp_phpext_function_name_at(int index)
{
    int i;
    if (index < 0) return NULL;
    for (i = 0; i < zh_ext_count; i++) {
        zh_fn *fn = zh_exts[i].fns;
        for (; fn; fn = fn->next) {
            if (index-- == 0) return fn->name->val;
        }
    }
    return NULL;
}

/* call one function with already-converted arguments (used by the JS layer,
   which builds native values instead of the JSON envelope) */
JHP_API int jhp_phpext_call_zvals(const char *fname, int argc, zval *argv,
                                  zval *retval, char *err, size_t errlen)
{
    zh_fn *fn = zh_find_fn(fname);
    zend_execute_data *frame;
    int i;

    if (retval) ZVAL_UNDEF(retval);
    if (!fn) {
        snprintf(err, errlen, "function %s is not provided by any loaded extension", fname);
        return -1;
    }

    jhp_zext_out_reset();
    jhp_zext_exception_clear();

    frame = (zend_execute_data *)calloc(1, sizeof(zend_execute_data) +
                                        (size_t)(argc ? argc : 1) * sizeof(zval));
    frame->func = (zend_function *)&fn->ifunc;
    frame->This.u1.type_info = IS_UNDEF | (1 << 17);
    frame->This.u2.num_args = (uint32_t)argc;
    if (retval) frame->return_value = retval;
    for (i = 0; i < argc; i++) {
        /* ownership of each argument moves into the frame */
        ZVAL_COPY_VALUE(ZEND_CALL_ARG(frame, i + 1), &argv[i]);
        ZVAL_UNDEF(&argv[i]);
    }

    jhp_zext_set_current_call(frame);
    fn->ifunc.handler(frame, retval ? retval : &(zval){0});
    jhp_zext_set_current_call(NULL);

    /* whatever the handler left in the argument slots belongs to us now */
    for (i = 0; i < argc; i++) {
        zval *slot = ZEND_CALL_ARG(frame, i + 1);
        if (Z_TYPE_P(slot) != IS_UNDEF) jhp_zext_zval_dtor(slot);
    }
    free(frame);

    if (jhp_zext_exception_pending()) {
        snprintf(err, errlen, "%s: %s", jhp_zext_exception_class(),
                 jhp_zext_exception_message());
        jhp_zext_exception_clear();
        return -1;
    }
    return 0;
}

JHP_API char *jhp_phpext_call(const char *fname, const char *args_json)
{
    zh_fn *fn;
    zval *argv = NULL;
    int argc = 0, argcap = 0;
    zend_execute_data *frame;
    zval retval;
    char *out = NULL;
    size_t len = 0, cap = 0;
    zh_json_t j;

    zh_last_error[0] = '\0';
    fn = zh_find_fn(fname);
    if (!fn) {
        char *msg = (char *)malloc(strlen(fname) + 96);
        sprintf(msg, "{\"ok\":false,\"error\":\"function %s is not provided by any loaded extension\"}", fname);
        return msg;
    }

    /* parse the argument list */
    if (args_json) {
        j.p = args_json;
        if (zh_js_expect(&j, '[') == 0) {
            zh_js_ws(&j);
            while (*j.p && *j.p != ']') {
                if (argc == argcap) {
                    argcap = argcap ? argcap * 2 : 8;
                    argv = (zval *)realloc(argv, (size_t)argcap * sizeof(zval));
                }
                if (zh_arg_to_zval(&j, &argv[argc]) != 0) break;
                argc++;
                zh_js_ws(&j);
                if (*j.p == ',') { j.p++; zh_js_ws(&j); }
            }
        }
    }

    jhp_zext_out_reset();
    jhp_zext_exception_clear();

    frame = (zend_execute_data *)calloc(1, sizeof(zend_execute_data) + (size_t)(argc ? argc : 1) * sizeof(zval));
    frame->func = (zend_function *)&fn->ifunc;
    frame->This.u1.type_info = IS_UNDEF | (0 << 16) | (1 << 17);  /* TOP_FUNCTION */
    frame->This.u2.num_args = (uint32_t)argc;
    frame->return_value = &retval;
    {
        int i;
        for (i = 0; i < argc; i++) {
            zval *dst = ZEND_CALL_ARG(frame, i + 1);
            ZVAL_COPY_VALUE(dst, &argv[i]);
        }
    }
    ZVAL_UNDEF(&retval);

    jhp_zext_set_current_call(frame);
    fn->ifunc.handler(frame, &retval);
    jhp_zext_set_current_call(NULL);

    /* release the arguments (the handler may have modified them) */
    {
        int i;
        for (i = 0; i < argc; i++) {
            zval *slot = ZEND_CALL_ARG(frame, i + 1);
            jhp_zext_zval_dtor(slot);
        }
    }
    free(argv);
    free(frame);

    zh_append(&out, &len, &cap, "{\"ok\":");
    if (jhp_zext_exception_pending()) {
        zh_append(&out, &len, &cap, "false,\"error\":\"");
        zh_json_escape_append(&out, &len, &cap, jhp_zext_exception_message(),
                              strlen(jhp_zext_exception_message()));
        zh_append(&out, &len, &cap, "\",\"class\":\"");
        zh_json_escape_append(&out, &len, &cap, jhp_zext_exception_class(),
                              strlen(jhp_zext_exception_class()));
        zh_append(&out, &len, &cap, "\"");
        jhp_zext_exception_clear();
    } else {
        zh_append(&out, &len, &cap, "true,\"result\":");
        zh_zval_to_json(&retval, &out, &len, &cap, 0);
    }
    jhp_zext_zval_dtor(&retval);

    {
        size_t olen;
        const char *otext = jhp_zext_out_get(&olen);
        if (olen) {
            zh_append(&out, &len, &cap, ",\"output\":\"");
            zh_json_escape_append(&out, &len, &cap, otext, olen);
            zh_append(&out, &len, &cap, "\"");
        }
    }
    zh_append(&out, &len, &cap, "}");
    return out;
}

JHP_API void jhp_phpext_shutdown(void)
{
    int i;
    for (i = zh_ext_count - 1; i >= 0; i--) {
        zh_ext_t *ext = &zh_exts[i];
        if (ext->mod) {
            if (ext->mod->module_shutdown_func)
                ext->mod->module_shutdown_func(MODULE_TEMPORARY, ext->mod->module_number);
            zend_unregister_ini_entries_ex(ext->mod->module_number, 0);
            zend_unregister_module(ext->mod);
        }
#if defined(_WIN32)
        if (ext->handle) FreeLibrary(ext->handle);
#else
        if (ext->handle) dlclose(ext->handle);
#endif
    }
    zh_ext_count = 0;
}
