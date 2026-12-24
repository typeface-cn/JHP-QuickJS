/*
 * jhp_phpext_js.c - expose loaded PHP extension functions as plain JavaScript
 *
 * Requirement: after loading a binary extension its functions must be callable
 * the way a JS builtin is --
 *
 *     var c = bzcompress('hello');
 *     var d = bzdecompress(c);          // 'hello'
 *
 * So no envelope, no base64: the value cross the boundary as native JS values.
 * Binary stays binary: a PHP string that is not valid UTF-8 becomes a
 * Uint8Array (JS strings cannot carry arbitrary bytes -- QuickJS would replace
 * every invalid sequence with U+FFFD), and a Uint8Array/TypedArray/ArrayBuffer
 * argument is handed to PHP as its raw bytes.  That makes compress/decompress
 * round-trips byte-exact while string results still print like strings.
 */
#include "jhp_internal.h"
#include "jhp_phpext.h"
#include "jhp_zend_abi.h"
#include "jhp_zend_abi_priv.h"
#include "jhp_zend_api.h"

#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* bytes <-> JS                                                       */
/* ------------------------------------------------------------------ */

static int zh_utf8_valid(const unsigned char *s, size_t n)
{
    size_t i = 0;
    while (i < n) {
        unsigned char c = s[i];
        size_t need;
        unsigned cp;
        if (c < 0x80) { i++; continue; }
        if ((c & 0xe0) == 0xc0) { need = 1; cp = c & 0x1f; }
        else if ((c & 0xf0) == 0xe0) { need = 2; cp = c & 0x0f; }
        else if ((c & 0xf8) == 0xf0) { need = 3; cp = c & 0x07; }
        else return 0;
        if (i + need >= n) return 0;
        {
            size_t k;
            for (k = 1; k <= need; k++) {
                if ((s[i + k] & 0xc0) != 0x80) return 0;
                cp = (cp << 6) | (s[i + k] & 0x3f);
            }
        }
        /* reject overlong / surrogate / out of range */
        if (need == 2 && cp < 0x800) return 0;
        if (need == 3 && (cp < 0x10000 || cp > 0x10ffff)) return 0;
        if (cp >= 0xd800 && cp <= 0xdfff) return 0;
        i += need + 1;
    }
    return 1;
}

/* raw bytes -> Uint8Array */
static JSValue zh_js_bytes(JSContext *ctx, const void *data, size_t len)
{
    JSValue global, ctor, buf, out;
    JSValueConst args[1];

    global = JS_GetGlobalObject(ctx);
    ctor = JS_GetPropertyStr(ctx, global, "Uint8Array");
    JS_FreeValue(ctx, global);
    if (JS_IsFunction(ctx, ctor)) {
        buf = JS_NewArrayBufferCopy(ctx, (const uint8_t *)data, len);
        args[0] = buf;
        out = JS_CallConstructor(ctx, ctor, 1, args);
        JS_FreeValue(ctx, buf);
        JS_FreeValue(ctx, ctor);
        if (!JS_IsException(out)) return out;
        JS_FreeValue(ctx, out);
    } else {
        JS_FreeValue(ctx, ctor);
    }
    return JS_NewStringLen(ctx, (const char *)data, len);
}

/* Uint8Array/TypedArray/ArrayBuffer -> bytes (malloc'd) */
static unsigned char *zh_js_to_bytes(JSContext *ctx, JSValueConst v, size_t *len)
{
    size_t byte_len = 0, byte_off = 0, buf_len = 0;
    uint8_t *buf;
    JSValue buffer, off, ln, ab;
    unsigned char *out;

    if (JS_IsString(v)) {
        size_t n;
        const char *s = JS_ToCStringLen(ctx, &n, v);
        if (!s) return NULL;
        out = (unsigned char *)malloc(n + 1);
        memcpy(out, s, n);
        JS_FreeCString(ctx, s);
        *len = n;
        return out;
    }

    buffer = JS_GetPropertyStr(ctx, v, "buffer");
    if (JS_IsUndefined(buffer) || JS_IsException(buffer)) {
        JS_FreeValue(ctx, buffer);
        buffer = JS_DupValue(ctx, v);       /* maybe an ArrayBuffer itself */
    }
    buf = JS_GetArrayBuffer(ctx, &buf_len, buffer);
    if (!buf) { JS_FreeValue(ctx, buffer); return NULL; }

    off = JS_GetPropertyStr(ctx, v, "byteOffset");
    ln = JS_GetPropertyStr(ctx, v, "byteLength");
    if (JS_IsNumber(off)) { uint32_t x = 0; JS_ToUint32(ctx, &x, off); byte_off = x; }
    if (JS_IsNumber(ln)) { uint32_t x = 0; JS_ToUint32(ctx, &x, ln); byte_len = x; }
    JS_FreeValue(ctx, off);
    JS_FreeValue(ctx, ln);
    if (!byte_len) byte_len = buf_len;      /* plain ArrayBuffer */
    if (byte_off + byte_len > buf_len) byte_len = buf_len > byte_off ? buf_len - byte_off : 0;

    out = (unsigned char *)malloc(byte_len + 1);
    if (byte_len) memcpy(out, buf + byte_off, byte_len);
    *len = byte_len;
    JS_FreeValue(ctx, buffer);
    return out;
}

/* ------------------------------------------------------------------ */
/* zval -> JS                                                         */
/* ------------------------------------------------------------------ */

static JSValue zh_zval_to_js(JSContext *ctx, zval *v, int depth)
{
    if (depth > 12) return JS_NULL;
    switch (Z_TYPE_P(v)) {
    case IS_UNDEF:
    case IS_NULL:
        return JS_NULL;
    case IS_TRUE:
        return JS_TRUE;
    case IS_FALSE:
        return JS_FALSE;
    case IS_LONG:
        return JS_NewInt64(ctx, (int64_t)Z_LVAL_P(v));
    case IS_DOUBLE:
        return JS_NewFloat64(ctx, Z_DVAL_P(v));
    case IS_STRING:
        if (zh_utf8_valid((const unsigned char *)Z_STRVAL_P(v), Z_STRLEN_P(v)))
            return JS_NewStringLen(ctx, Z_STRVAL_P(v), Z_STRLEN_P(v));
        return zh_js_bytes(ctx, Z_STRVAL_P(v), Z_STRLEN_P(v));
    case IS_ARRAY: {
        HashTable *ht = Z_ARRVAL_P(v);
        JSValue arr = JS_NewArray(ctx);
        uint32_t i;
        for (i = 0; i < ht->nNumUsed; i++) {
            Bucket *b = &ht->arData[i];
            JSValue item;
            if (Z_TYPE(b->val) == IS_UNDEF) continue;
            item = zh_zval_to_js(ctx, &b->val, depth + 1);
            if (b->key) JS_SetPropertyStr(ctx, arr, b->key->val, item);
            else JS_SetPropertyUint32(ctx, arr, (uint32_t)b->h, item);
        }
        return arr;
    }
    case IS_REFERENCE:
        return zh_zval_to_js(ctx, &Z_REF_P(v)->val, depth + 1);
    case IS_RESOURCE: {
        JSValue o = JS_NewObject(ctx);
        JS_SetPropertyStr(ctx, o, "type", JS_NewString(ctx, "resource"));
        JS_SetPropertyStr(ctx, o, "id", JS_NewInt64(ctx, (int64_t)Z_RES_P(v)->handle));
        return o;
    }
    case IS_OBJECT:
        /* the object model is not implemented yet: fail loudly instead of
           handing back a half-populated value */
        JS_ThrowInternalError(ctx, "PHP object values are not supported yet "
                                   "(object model not implemented)");
        return JS_EXCEPTION;
    default:
        return JS_NULL;
    }
}

/* ------------------------------------------------------------------ */
/* JS -> zval                                                         */
/* ------------------------------------------------------------------ */

static int zh_js_to_zval(JSContext *ctx, JSValueConst v, zval *out);

static int zh_js_array_to_zval(JSContext *ctx, JSValueConst v, zval *out, int depth)
{
    JSPropertyEnum *props = NULL;
    uint32_t plen = 0, i;
    uint32_t len = 0;
    JSValue lv;

    array_init(out);
    if (depth > 12) return 0;

    lv = JS_GetPropertyStr(ctx, v, "length");
    if (JS_IsNumber(lv)) JS_ToUint32(ctx, &len, lv);
    JS_FreeValue(ctx, lv);

    for (i = 0; i < len; i++) {
        JSValue item = JS_GetPropertyUint32(ctx, v, i);
        zval tmp;
        if (JS_IsUndefined(item)) { JS_FreeValue(ctx, item); continue; }
        if (zh_js_to_zval(ctx, item, &tmp) == 0) add_next_index_zval(out, &tmp);
        else { zval_ptr_dtor(&tmp); }
        JS_FreeValue(ctx, item);
    }

    if (JS_GetOwnPropertyNames(ctx, &props, &plen, v, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0)
        return 0;
    for (i = 0; i < plen; i++) {
        const char *key = JS_AtomToCString(ctx, props[i].atom);
        JSValue item;
        zval tmp;
        char *end = NULL;
        long idx;
        if (!key) continue;
        idx = strtol(key, &end, 10);
        if (end && *end == '\0' && idx >= 0 && (uint32_t)idx < len) {
            JS_FreeCString(ctx, key);
            JS_FreeAtom(ctx, props[i].atom);
            continue;                    /* already copied as an element */
        }
        item = JS_GetProperty(ctx, v, props[i].atom);
        if (zh_js_to_zval(ctx, item, &tmp) == 0) add_assoc_zval_ex(out, key, strlen(key), &tmp);
        else zval_ptr_dtor(&tmp);
        JS_FreeValue(ctx, item);
        JS_FreeCString(ctx, key);
        JS_FreeAtom(ctx, props[i].atom);
    }
    js_free(ctx, props);
    return 0;
}

static int zh_js_to_zval(JSContext *ctx, JSValueConst v, zval *out)
{
    int tag = JS_VALUE_GET_NORM_TAG(v);

    switch (tag) {
    case JS_TAG_UNDEFINED:
    case JS_TAG_NULL:
        ZVAL_NULL(out);
        return 0;
    case JS_TAG_BOOL:
        ZVAL_BOOL(out, JS_ToBool(ctx, v) > 0);
        return 0;
    case JS_TAG_INT: {
        int32_t i;
        JS_ToInt32(ctx, &i, v);
        ZVAL_LONG(out, i);
        return 0;
    }
    case JS_TAG_FLOAT64: {
        double d;
        JS_ToFloat64(ctx, &d, v);
        if (d == (double)(int64_t)d && d > -9.2e18 && d < 9.2e18)
            ZVAL_LONG(out, (zend_long)d);
        else
            ZVAL_DOUBLE(out, d);
        return 0;
    }
    case JS_TAG_BIG_INT: {
        int64_t i = 0;
        if (JS_ToInt64Ext(ctx, &i, v) == 0) { ZVAL_LONG(out, i); return 0; }
        ZVAL_NULL(out);
        return 0;
    }
    case JS_TAG_STRING: {
        size_t n = 0;
        unsigned char *bytes = zh_js_to_bytes(ctx, v, &n);
        if (!bytes) { ZVAL_NULL(out); return 0; }
        ZVAL_STR(out, zend_string_init((const char *)bytes, n, 0));
        free(bytes);
        return 0;
    }
    default:
        break;
    }

    if (JS_IsArray(v)) return zh_js_array_to_zval(ctx, v, out, 0);

    /* resource round-trip: the JS view of a PHP resource is {type,id} */
    if (JS_IsObject(v)) {
        JSValue t = JS_GetPropertyStr(ctx, v, "type");
        int is_res = 0;
        if (JS_IsString(t)) {
            const char *ts = JS_ToCString(ctx, t);
            is_res = ts && strcmp(ts, "resource") == 0;
            if (ts) JS_FreeCString(ctx, ts);
        }
        JS_FreeValue(ctx, t);
        if (is_res) {
            JSValue idv = JS_GetPropertyStr(ctx, v, "id");
            int64_t id = 0;
            JS_ToInt64Ext(ctx, &id, idv);
            JS_FreeValue(ctx, idv);
            if (jhp_zext_resource_zval(id, out) == 0) return 0;
        }
    }

    /* typed array / array buffer */
    {
        size_t n = 0;
        unsigned char *bytes = zh_js_to_bytes(ctx, v, &n);
        if (bytes) {
            ZVAL_STR(out, zend_string_init((const char *)bytes, n, 0));
            free(bytes);
            return 0;
        }
    }
    ZVAL_NULL(out);
    return 0;
}

/* ------------------------------------------------------------------ */
/* the JS wrapper for one extension function                          */
/* ------------------------------------------------------------------ */

static JSValue zh_native_call(JSContext *ctx, JSValueConst this_val, int argc,
                              JSValueConst *argv, int magic, JSValue *func_data)
{
    const char *name;
    zval *args = NULL, retval;
    int i, rc;
    char errbuf[512];

    (void)this_val; (void)magic;
    name = JS_ToCString(ctx, func_data[0]);
    if (!name) return JS_EXCEPTION;

    if (argc > 0) {
        args = (zval *)calloc((size_t)argc, sizeof(zval));
        for (i = 0; i < argc; i++) {
            if (zh_js_to_zval(ctx, argv[i], &args[i]) != 0) { ZVAL_NULL(&args[i]); }
        }
    }

    errbuf[0] = '\0';
    rc = jhp_phpext_call_zvals(name, argc, args, &retval, errbuf, sizeof errbuf);

    for (i = 0; i < argc; i++) jhp_zext_zval_dtor(&args[i]);
    free(args);
    JS_FreeCString(ctx, name);

    if (rc != 0)
        return jhp_throw(ctx, "%s", errbuf[0] ? errbuf : "extension call failed");
    {
        JSValue out = zh_zval_to_js(ctx, &retval, 0);
        jhp_zext_zval_dtor(&retval);
        return out;
    }
}

/* install one global per exported function */
int jhp_phpext_install_globals(void *ctxv)
{
    JSContext *ctx = (JSContext *)ctxv;
    int i, n = jhp_phpext_function_total(), installed = 0;
    JSValue global = JS_GetGlobalObject(ctx);

    for (i = 0; i < n; i++) {
        const char *name = jhp_phpext_function_name_at(i);
        JSValue data, fn;
        if (!name || !*name) continue;
        /* never shadow an existing global (JHP builtins, prelude, user code) */
        {
            JSAtom atom = JS_NewAtom(ctx, name);
            int has = JS_HasProperty(ctx, global, atom);
            JS_FreeAtom(ctx, atom);
            if (has > 0) continue;
        }
        data = JS_NewString(ctx, name);
        fn = JS_NewCFunctionData(ctx, zh_native_call, 0, 0, 1, &data);
        JS_FreeValue(ctx, data);
        if (JS_IsException(fn)) { JS_FreeValue(ctx, fn); continue; }
        JS_SetPropertyStr(ctx, global, name, fn);
        installed++;
    }
    JS_FreeValue(ctx, global);
    return installed;
}
