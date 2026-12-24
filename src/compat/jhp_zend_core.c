/*
 * jhp_zend_core.c - allocator, strings, zvals, hash tables, arrays, output.
 *
 * Part one of JHP's hand-written Zend ABI (see include/jhp_zend_abi.h for why
 * this exists at all).  Everything here is called *by* a PHP extension binary
 * that was compiled against php-src; nothing here calls into PHP.
 */
#include "jhp_zend_abi.h"
#include "jhp_zend_abi_priv.h"
#include "jhp_zend_api.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <ctype.h>
#include <math.h>

/* ------------------------------------------------------------------ */
/* allocator                                                           */
/* ------------------------------------------------------------------ */
/* Extensions call _emalloc/_efree; efree gets no size, so a small header
   records it (and whether the block was persistent). */

typedef struct {
    size_t size;
    size_t persistent;
    size_t pad;
} zhdr_t;

#define ZHDR(p) (((zhdr_t *)(p)) - 1)

static size_t zh_alloc_count = 0;
static size_t zh_alloc_bytes = 0;

JHP_API void *ZHP_FASTCALL _emalloc(size_t size)
{
    zhdr_t *h = (zhdr_t *)malloc(size + sizeof(zhdr_t));
    if (!h) { fprintf(stderr, "JHP: out of memory (%zu bytes)\n", size); abort(); }
    h->size = size; h->persistent = 0; h->pad = 0;
    zh_alloc_count++; zh_alloc_bytes += size;
    return (void *)(h + 1);
}

JHP_API void *ZHP_FASTCALL _ecalloc(size_t nmemb, size_t size)
{
    size_t total = nmemb * size;
    void *p = _emalloc(total);
    memset(p, 0, total);
    return p;
}

JHP_API void *ZHP_FASTCALL _erealloc(void *ptr, size_t size)
{
    zhdr_t *h;
    if (!ptr) return _emalloc(size);
    h = ZHDR(ptr);
    h = (zhdr_t *)realloc(h, size + sizeof(zhdr_t));
    if (!h) { fprintf(stderr, "JHP: out of memory (%zu bytes)\n", size); abort(); }
    zh_alloc_bytes += size - h->size;
    h->size = size;
    return (void *)(h + 1);
}

JHP_API void *ZHP_FASTCALL _erealloc2(void *ptr, size_t size, size_t copy_size)
{
    void *p = _erealloc(ptr, size);
    if (copy_size > size && ptr) memset((char *)p + size, 0, copy_size - size);
    return p;
}

JHP_API void ZHP_FASTCALL _efree(void *ptr)
{
    if (!ptr) return;
    zh_alloc_count--;
    zh_alloc_bytes -= ZHDR(ptr)->size;
    free(ZHDR(ptr));
}

JHP_API void *ZHP_FASTCALL _pemalloc(size_t size, int persistent)
{
    void *p = _emalloc(size);
    ZHDR(p)->persistent = (size_t)(persistent != 0);
    return p;
}

JHP_API void *ZHP_FASTCALL _pecalloc(size_t nmemb, size_t size, int persistent)
{
    void *p = _pemalloc(nmemb * size, persistent);
    memset(p, 0, nmemb * size);
    return p;
}

JHP_API void *ZHP_FASTCALL _perealloc(void *ptr, size_t size, int persistent)
{
    (void)persistent;
    return _erealloc(ptr, size);
}

JHP_API void ZHP_FASTCALL _pefree(void *ptr, int persistent)
{
    (void)persistent;
    _efree(ptr);
}

JHP_API char *ZHP_FASTCALL _estrdup(const char *s)
{
    size_t n = strlen(s) + 1;
    char *p = (char *)_emalloc(n);
    memcpy(p, s, n);
    return p;
}

JHP_API char *ZHP_FASTCALL _estrndup(const char *s, size_t len)
{
    char *p = (char *)_emalloc(len + 1);
    memcpy(p, s, len);
    p[len] = '\0';
    return p;
}

JHP_API char *ZHP_FASTCALL zend_strndup(const char *s, size_t len)
{
    char *p = (char *)malloc(len + 1);
    if (!p) return NULL;
    memcpy(p, s, len);
    p[len] = '\0';
    return p;
}

JHP_API void *ZHP_FASTCALL _safe_emalloc(size_t nmemb, size_t size, size_t offset)
{
    return _emalloc(nmemb * size + offset);
}

JHP_API void *ZHP_FASTCALL _safe_erealloc(void *ptr, size_t nmemb, size_t size, size_t offset)
{
    return _erealloc(ptr, nmemb * size + offset);
}

/* raw allocator pair (php uses these for blocks that carry no header) */
JHP_API void *ZHP_FASTCALL __zend_malloc(size_t len)
{
    void *p = malloc(len);
    if (!p) { fprintf(stderr, "JHP: out of memory (%zu bytes)\n", len); abort(); }
    return p;
}

JHP_API void *ZHP_FASTCALL __zend_calloc(size_t nmemb, size_t size)
{
    void *p = calloc(nmemb, size);
    if (!p) { fprintf(stderr, "JHP: out of memory\n"); abort(); }
    return p;
}

JHP_API void *ZHP_FASTCALL __zend_realloc(void *p, size_t len)
{
    void *n = realloc(p, len);
    if (!n) { fprintf(stderr, "JHP: out of memory (%zu bytes)\n", len); abort(); }
    return n;
}

JHP_API void ZHP_FASTCALL __zend_free(void *ptr)
{
    free(ptr);
}

JHP_API size_t ZHP_FASTCALL _zend_mem_block_size(void *ptr)
{
    return ptr ? ZHDR(ptr)->size : 0;
}

size_t jhp_zext_alloc_count(void) { return zh_alloc_count; }

/* ------------------------------------------------------------------ */
/* strings                                                             */
/* ------------------------------------------------------------------ */

#define ZSTR_OVERHEAD (offsetof(zend_string, val))
#define ZSTR_SIZE(len) (ZSTR_OVERHEAD + (len) + 1)

JHP_API zend_string *ZHP_FASTCALL zend_string_init(const char *str, size_t len, int persistent)
{
    zend_string *s = (zend_string *)_pemalloc(ZSTR_SIZE(len), persistent);
    s->gc.refcount = 1;
    s->gc.u.v.type = IS_STRING;
    s->gc.u.v.flags = persistent ? IS_STR_PERSISTENT : 0;
    s->gc.u.v.gc_info = 0;
    s->h = 0;
    s->len = len;
    if (len) memcpy(s->val, str, len);
    s->val[len] = '\0';
    return s;
}

JHP_API zend_string *ZHP_FASTCALL zend_string_alloc(size_t len, int persistent)
{
    zend_string *s = (zend_string *)_pemalloc(ZSTR_SIZE(len), persistent);
    s->gc.refcount = 1;
    s->gc.u.v.type = IS_STRING;
    s->gc.u.v.flags = persistent ? IS_STR_PERSISTENT : 0;
    s->gc.u.v.gc_info = 0;
    s->h = 0;
    s->len = len;
    s->val[len] = '\0';
    return s;
}

JHP_API void ZHP_FASTCALL _zend_string_free(zend_string *s)
{
    _pefree(s, GC_FLAGS(&s->gc) & IS_STR_PERSISTENT);
}

JHP_API zend_string *ZHP_FASTCALL zend_string_extend(zend_string *s, size_t len, int persistent)
{
    /* grow in place when we own the buffer, copy when it is shared/interned */
    if (!ZSTR_IS_INTERNED(s) && s->gc.refcount == 1 &&
        (size_t)(GC_FLAGS(&s->gc) & IS_STR_PERSISTENT) == (size_t)(persistent != 0)) {
        zend_string *n = (zend_string *)_perealloc(s, ZSTR_SIZE(len), persistent);
        n->len = len;
        n->val[len] = '\0';
        return n;
    }
    {
        zend_string *n = zend_string_init(s->val, s->len, persistent);
        zend_string_release(s);
        if (n->len < len) {
            n = (zend_string *)_perealloc(n, ZSTR_SIZE(len), persistent);
            n->len = len;
            n->val[len] = '\0';
        }
        return n;
    }
}

JHP_API void ZHP_FASTCALL zend_string_release_ex(zend_string *s, int persistent)
{
    (void)persistent;
    if (!s) return;
    if (ZSTR_IS_INTERNED(s)) return;
    if (--s->gc.refcount == 0) _zend_string_free(s);
}

JHP_API void ZHP_FASTCALL zend_string_release(zend_string *s)
{
    zend_string_release_ex(s, 0);
}

JHP_API void ZHP_FASTCALL zend_string_efree(zend_string *s)
{
    _zend_string_free(s);
}

JHP_API zend_string *ZHP_FASTCALL zend_string_dup(zend_string *s, int persistent)
{
    return zend_string_init(s->val, s->len, persistent);
}

JHP_API zend_string *ZHP_FASTCALL zend_string_copy(zend_string *s)
{
    if (!ZSTR_IS_INTERNED(s)) s->gc.refcount++;
    return s;
}

JHP_API zend_string *ZHP_FASTCALL zend_string_concat2(const char *s1, size_t l1,
                                                     const char *s2, size_t l2)
{
    zend_string *r = zend_string_alloc(l1 + l2, 0);
    memcpy(r->val, s1, l1);
    memcpy(r->val + l1, s2, l2);
    r->val[l1 + l2] = '\0';
    return r;
}

JHP_API zend_string *ZHP_FASTCALL zend_string_concat3(const char *s1, size_t l1,
                                                     const char *s2, size_t l2,
                                                     const char *s3, size_t l3)
{
    zend_string *r = zend_string_alloc(l1 + l2 + l3, 0);
    memcpy(r->val, s1, l1);
    memcpy(r->val + l1, s2, l2);
    memcpy(r->val + l1 + l2, s3, l3);
    r->val[l1 + l2 + l3] = '\0';
    return r;
}

JHP_API zend_string *ZHP_FASTCALL zend_string_tolower_ex(zend_string *s, int persistent)
{
    size_t i;
    zend_string *r = zend_string_alloc(s->len, persistent);
    for (i = 0; i < s->len; i++) r->val[i] = (char)tolower((unsigned char)s->val[i]);
    r->val[s->len] = '\0';
    return r;
}

JHP_API zend_string *ZHP_FASTCALL zend_string_tolower(zend_string *s)
{
    return zend_string_tolower_ex(s, 0);
}

JHP_API char *ZHP_FASTCALL zend_str_tolower_copy(char *dest, const char *source, size_t len)
{
    size_t i;
    for (i = 0; i < len; i++) dest[i] = (char)tolower((unsigned char)source[i]);
    dest[len] = '\0';
    return dest;
}

JHP_API char *ZHP_FASTCALL zend_str_tolower(char *str, size_t length)
{
    return zend_str_tolower_copy(str, str, length);
}

JHP_API char *ZHP_FASTCALL zend_str_toupper(char *str, size_t length)
{
    size_t i;
    for (i = 0; i < length; i++) str[i] = (char)toupper((unsigned char)str[i]);
    return str;
}

JHP_API zend_ulong ZHP_FASTCALL zend_string_hash_func(zend_string *s)
{
    /* DJBX33A, the same function php-src uses (zend_inline_hash_func). */
    zend_ulong h = 5381;
    size_t i;
    for (i = 0; i < s->len; i++) h = ((h << 5) + h) + (unsigned char)s->val[i];
    if (!h) h = 1;
    return h;
}

JHP_API zend_ulong ZHP_FASTCALL zend_hash_func(const char *str, size_t len)
{
    {
        zend_ulong h = 5381;
        size_t i;
        for (i = 0; i < len; i++) h = ((h << 5) + h) + (unsigned char)str[i];
        if (!h) h = 1;
        return h;
    }
}

JHP_API zend_string *ZHP_FASTCALL zend_bin2hex(const char *s, size_t len)
{
    static const char hex[] = "0123456789abcdef";
    size_t i;
    zend_string *r = zend_string_alloc(len * 2, 0);
    for (i = 0; i < len; i++) {
        r->val[i * 2] = hex[(unsigned char)s[i] >> 4];
        r->val[i * 2 + 1] = hex[(unsigned char)s[i] & 0x0f];
    }
    r->val[len * 2] = '\0';
    return r;
}

/* ---- interned strings ------------------------------------------------ */

static HashTable zh_interned;      /* hash -> zend_string* (pointer stored in .ptr) */
static int zh_interned_ready = 0;

JHP_API zend_string *ZHP_FASTCALL zend_string_init_interned(const char *str, size_t len, int persistent)
{
    zend_ulong h;
    zval *found;
    zend_string *s;
    (void)persistent;

    if (!zh_interned_ready) {
        memset(&zh_interned, 0, sizeof(zh_interned));
        zh_interned_ready = 1;
    }
    h = 5381;
    {
        size_t i;
        for (i = 0; i < len; i++) h = ((h << 5) + h) + (unsigned char)str[i];
        if (!h) h = 1;
    }
    found = zend_hash_index_find(&zh_interned, h);
    if (found) {
        s = (zend_string *)Z_PTR_P(found);
        if (s->len == len && memcmp(s->val, str, len) == 0) return s;
    }
    s = zend_string_init(str, len, 1 /* persistent */);
    s->gc.u.v.flags |= IS_STR_INTERNED | IS_STR_PERMANENT;
    s->gc.refcount = 1;
    s->h = h;
    {
        zval z;
        ZVAL_PTR(&z, s);
        zend_hash_index_update(&zh_interned, h, &z);
    }
    return s;
}

JHP_API zend_string *ZHP_FASTCALL zend_new_interned_string(zend_string *s)
{
    zend_string *r;
    if (!s) return NULL;
    if (ZSTR_IS_INTERNED(s)) return s;
    r = zend_string_init_interned(s->val, s->len, 1);
    zend_string_release(s);
    return r;
}

/* ------------------------------------------------------------------ */
/* zval basics                                                         */
/* ------------------------------------------------------------------ */

#define ZVAL_COUNTED_FLAG (1u << 6)

JHP_API void ZHP_FASTCALL _zval_dtor_func(zend_refcounted *p)
{
    if (!p) return;
    switch (GC_TYPE(p)) {
    case IS_STRING:
        _zend_string_free((zend_string *)p);
        break;
    case IS_ARRAY:
        jhp_zext_array_free((zend_array *)p);
        break;
    case IS_REFERENCE:
        jhp_zext_zval_dtor(&((zend_reference *)p)->val);
        _efree(p);
        break;
    default:
        /* objects/resources are released through their own paths */
        _efree(p);
        break;
    }
}

void jhp_zext_zval_dtor(zval *zv)
{
    if (!zv) return;
    if (Z_TYPE_FLAGS_P(zv) & ZVAL_COUNTED_FLAG) {
        zend_refcounted *p = Z_COUNTED_P(zv);
        if (p && --p->gc.refcount == 0 && !(p->gc.u.v.flags & GC_IMMUTABLE)) {
            _zval_dtor_func(p);
        }
    }
    ZVAL_UNDEF(zv);
}

JHP_API void ZHP_FASTCALL zval_ptr_dtor(zval *zval_ptr)
{
    jhp_zext_zval_dtor(zval_ptr);
}

JHP_API void ZHP_FASTCALL zval_ptr_safe_dtor(zval *zval_ptr)
{
    jhp_zext_zval_dtor(zval_ptr);
}

JHP_API void ZHP_FASTCALL _zval_ptr_dtor(zval *zval_ptr)
{
    jhp_zext_zval_dtor(zval_ptr);
}

JHP_API void ZHP_FASTCALL zval_ptr_dtor_nogc(zval *zval_ptr)
{
    jhp_zext_zval_dtor(zval_ptr);
}

JHP_API void ZHP_FASTCALL zval_internal_ptr_dtor(zval *zv)
{
    jhp_zext_zval_dtor(zv);
}

/* ------------------------------------------------------------------ */
/* zval accessors exported by php-src                                  */
/* ------------------------------------------------------------------ */

JHP_API const char *ZHP_FASTCALL zend_zval_type_name(const zval *arg)
{
    switch (arg ? Z_TYPE_P(arg) : IS_UNDEF) {
    case IS_NULL: return "null";
    case IS_FALSE:
    case IS_TRUE: return "bool";
    case IS_LONG: return "int";
    case IS_DOUBLE: return "float";
    case IS_STRING: return "string";
    case IS_ARRAY: return "array";
    case IS_OBJECT: return "object";
    case IS_RESOURCE: return "resource";
    case IS_REFERENCE: return "reference";
    case IS_UNDEF: return "undef";
    case IS_CALLABLE: return "callable";
    case IS_VOID: return "void";
    default: return "unknown";
    }
}

JHP_API const char *ZHP_FASTCALL zend_zval_value_name(const zval *arg)
{
    if (!arg) return "null";
    switch (Z_TYPE_P(arg)) {
    case IS_NULL: return "null";
    case IS_FALSE: return "false";
    case IS_TRUE: return "true";
    case IS_LONG: return "int";
    case IS_DOUBLE: return "float";
    case IS_STRING: return "string";
    case IS_ARRAY: return "array";
    case IS_OBJECT:
        return "object";
    case IS_RESOURCE: return "resource";
    default: return "mixed";
    }
}

JHP_API int ZHP_FASTCALL zend_is_true(zval *op)
{
    if (!op) return 0;
    switch (Z_TYPE_P(op)) {
    case IS_TRUE: return 1;
    case IS_FALSE:
    case IS_NULL:
    case IS_UNDEF: return 0;
    case IS_LONG: return Z_LVAL_P(op) != 0;
    case IS_DOUBLE: return Z_DVAL_P(op) != 0.0;
    case IS_STRING:
        return Z_STRLEN_P(op) != 0 && !(Z_STRLEN_P(op) == 1 && Z_STRVAL_P(op)[0] == '0');
    case IS_ARRAY: return zend_hash_num_elements(Z_ARRVAL_P(op)) != 0;
    case IS_OBJECT: return 1;
    case IS_RESOURCE: return 1;
    case IS_REFERENCE: return zend_is_true(&Z_REF_P(op)->val);
    default: return 0;
    }
}

JHP_API zend_long ZHP_FASTCALL zval_get_long_func(zval *op, int is_uninitialized)
{
    (void)is_uninitialized;
    return jhp_zext_zval_to_long(op, 0);
}

JHP_API double ZHP_FASTCALL zval_get_double_func(zval *op)
{
    return jhp_zext_zval_to_double(op);
}

JHP_API zend_string *ZHP_FASTCALL zval_get_string_func(zval *op)
{
    return jhp_zext_zval_to_string(op, 0);
}

JHP_API zend_string *ZHP_FASTCALL zval_try_get_string_func(zval *op)
{
    return jhp_zext_zval_to_string(op, 1);
}

JHP_API int ZHP_FASTCALL zval_try_get_long(zval *op, zend_long *ret)
{
    zend_long v;
    switch (Z_TYPE_P(op)) {
    case IS_LONG:
        *ret = Z_LVAL_P(op);
        return 1;
    case IS_TRUE:
        *ret = 1; return 1;
    case IS_FALSE:
    case IS_NULL:
        *ret = 0; return 1;
    case IS_DOUBLE:
        if (Z_DVAL_P(op) > (double)INT64_MAX || Z_DVAL_P(op) < (double)INT64_MIN) return 0;
        *ret = (zend_long)Z_DVAL_P(op);
        return 1;
    case IS_STRING: {
        char *end = NULL;
        v = (zend_long)strtoll(Z_STRVAL_P(op), &end, 10);
        if (end == Z_STRVAL_P(op)) return 0;
        *ret = v;
        return 1;
    }
    case IS_REFERENCE:
        return zval_try_get_long(&Z_REF_P(op)->val, ret);
    default:
        return 0;
    }
}

JHP_API bool ZHP_FASTCALL zval_try_get_bool(zval *op)
{
    return zend_is_true(op) != 0;
}

/* conversions ------------------------------------------------------- */

zend_long jhp_zext_zval_to_long(zval *op, int quiet)
{
    zend_long v;
    if (zval_try_get_long(op, &v)) return v;
    if (!quiet) jhp_zext_type_error("cannot convert value to int");
    return 0;
}

double jhp_zext_zval_to_double(zval *op)
{
    switch (Z_TYPE_P(op)) {
    case IS_DOUBLE: return Z_DVAL_P(op);
    case IS_LONG: return (double)Z_LVAL_P(op);
    case IS_TRUE: return 1.0;
    case IS_NULL:
    case IS_FALSE: return 0.0;
    case IS_STRING: return strtod(Z_STRVAL_P(op), NULL);
    case IS_REFERENCE: return jhp_zext_zval_to_double(&Z_REF_P(op)->val);
    default: return 0.0;
    }
}

zend_string *jhp_zext_zval_to_string(zval *op, int quiet)
{
    char buf[64];
    switch (Z_TYPE_P(op)) {
    case IS_STRING:
        return zend_string_copy(Z_STR_P(op));
    case IS_LONG:
        snprintf(buf, sizeof(buf), ZEND_LONG_FMT, Z_LVAL_P(op));
        return zend_string_init(buf, strlen(buf), 0);
    case IS_DOUBLE:
        snprintf(buf, sizeof(buf), "%.17G", Z_DVAL_P(op));
        return zend_string_init(buf, strlen(buf), 0);
    case IS_TRUE:
        return zend_string_init("1", 1, 0);
    case IS_FALSE:
    case IS_NULL:
        return zend_string_init("", 0, 0);
    case IS_REFERENCE:
        return jhp_zext_zval_to_string(&Z_REF_P(op)->val, quiet);
    case IS_OBJECT:
        if (!quiet) jhp_zext_type_error("object of a class without __toString() cannot be converted to string");
        return NULL;
    case IS_ARRAY:
        if (!quiet) jhp_zext_type_error("array cannot be converted to string");
        return NULL;
    default:
        if (!quiet) jhp_zext_type_error("cannot convert value to string");
        return NULL;
    }
}

JHP_API void ZHP_FASTCALL _convert_to_string(zval *op)
{
    zend_string *s;
    if (Z_TYPE_P(op) == IS_STRING) return;
    if (Z_TYPE_P(op) == IS_REFERENCE) { _convert_to_string(&Z_REF_P(op)->val); return; }
    s = jhp_zext_zval_to_string(op, 1);
    if (!s) {
        jhp_zext_type_error("cannot convert value to string");
        return;
    }
    ZVAL_STR(op, s);
}

JHP_API void ZHP_FASTCALL convert_to_long(zval *op)
{
    jhp_zext_zval_dtor(op);
    ZVAL_LONG(op, 0);
}

JHP_API zend_long ZHP_FASTCALL _convert_to_long(zval *op)
{
    zend_long v = jhp_zext_zval_to_long(op, 1);
    jhp_zext_zval_dtor(op);
    ZVAL_LONG(op, v);
    return v;
}

JHP_API double ZHP_FASTCALL _convert_to_double(zval *op)
{
    double d = jhp_zext_zval_to_double(op);
    jhp_zext_zval_dtor(op);
    ZVAL_DOUBLE(op, d);
    return d;
}

JHP_API zend_long ZHP_FASTCALL _convert_to_boolean(zval *op)
{
    zend_long b = zend_is_true(op);
    jhp_zext_zval_dtor(op);
    ZVAL_BOOL(op, b);
    return b;
}

JHP_API void ZHP_FASTCALL convert_to_null(zval *op)
{
    jhp_zext_zval_dtor(op);
    ZVAL_NULL(op);
}

JHP_API void ZHP_FASTCALL convert_to_array(zval *op)
{
    if (Z_TYPE_P(op) == IS_ARRAY) return;
    if (Z_TYPE_P(op) == IS_NULL || Z_TYPE_P(op) == IS_UNDEF || Z_TYPE_P(op) == IS_FALSE) {
        jhp_zext_zval_dtor(op);
        array_init(op);
        return;
    }
    {
        zval tmp;
        ZVAL_COPY_VALUE(&tmp, op);
        array_init(op);
        zend_hash_next_index_insert(Z_ARRVAL_P(op), &tmp);
    }
}

JHP_API void ZHP_FASTCALL convert_to_object(zval *op)
{
    if (Z_TYPE_P(op) == IS_OBJECT) return;
    /* the object model is not part of this milestone */
    jhp_zext_type_error("cannot convert value to object: objects are not supported by this JHP build");
}

/* numeric string parsing (used by extensions through _is_numeric_string) */
JHP_API zend_uchar ZHP_FASTCALL _is_numeric_string(const char *str, size_t length,
                                                   zend_long *lval, double *dval,
                                                   int allow_errors)
{
    char *end = NULL;
    (void)allow_errors;
    if (length == 0) return IS_UNDEF;
    if (isspace((unsigned char)str[0])) return IS_UNDEF;
    {
        long long v = strtoll(str, &end, 10);
        if (end == str + length) { if (lval) *lval = (zend_long)v; return IS_LONG; }
    }
    {
        double d = strtod(str, &end);
        if (end == str + length) { if (dval) *dval = d; return IS_DOUBLE; }
    }
    return IS_UNDEF;
}

JHP_API zend_uchar ZHP_FASTCALL is_numeric_string_ex(const char *str, size_t length,
                                                     zend_long *lval, double *dval,
                                                     bool allow_errors, int *oflow_info,
                                                     zend_string **str_copy)
{
    (void)str_copy;
    if (oflow_info) *oflow_info = 0;
    return _is_numeric_string(str, length, lval, dval, allow_errors ? 1 : 0);
}

/* ------------------------------------------------------------------ */
/* comparison helpers                                                  */
/* ------------------------------------------------------------------ */

JHP_API int ZHP_FASTCALL string_compare_function(zval *op1, zval *op2)
{
    zend_string *s1 = jhp_zext_zval_to_string(op1, 1);
    zend_string *s2 = jhp_zext_zval_to_string(op2, 1);
    size_t min;
    int r;
    if (!s1) s1 = zend_string_init("", 0, 0);
    if (!s2) s2 = zend_string_init("", 0, 0);
    min = s1->len < s2->len ? s1->len : s2->len;
    r = memcmp(s1->val, s2->val, min);
    if (r == 0) r = (s1->len < s2->len) ? -1 : (s1->len > s2->len ? 1 : 0);
    zend_string_release(s1);
    zend_string_release(s2);
    return r < 0 ? -1 : (r > 0 ? 1 : 0);
}

JHP_API int ZHP_FASTCALL zend_binary_strcasecmp(const char *s1, size_t len1,
                                                const char *s2, size_t len2)
{
    size_t min = len1 < len2 ? len1 : len2;
    size_t i;
    for (i = 0; i < min; i++) {
        int c1 = tolower((unsigned char)s1[i]);
        int c2 = tolower((unsigned char)s2[i]);
        if (c1 != c2) return c1 < c2 ? -1 : 1;
    }
    return len1 == len2 ? 0 : (len1 < len2 ? -1 : 1);
}

JHP_API int ZHP_FASTCALL compare_function(zval *result, zval *op1, zval *op2)
{
    int r = 0;
    if (Z_TYPE_P(op1) == IS_LONG && Z_TYPE_P(op2) == IS_LONG) {
        r = Z_LVAL_P(op1) < Z_LVAL_P(op2) ? -1 : (Z_LVAL_P(op1) > Z_LVAL_P(op2) ? 1 : 0);
    } else if ((Z_TYPE_P(op1) == IS_LONG || Z_TYPE_P(op1) == IS_DOUBLE) &&
               (Z_TYPE_P(op2) == IS_LONG || Z_TYPE_P(op2) == IS_DOUBLE)) {
        double a = jhp_zext_zval_to_double(op1), b = jhp_zext_zval_to_double(op2);
        r = a < b ? -1 : (a > b ? 1 : 0);
    } else if (Z_TYPE_P(op1) == IS_STRING && Z_TYPE_P(op2) == IS_STRING) {
        r = string_compare_function(op1, op2);
    } else {
        r = string_compare_function(op1, op2);
    }
    if (result) ZVAL_LONG(result, r);
    return SUCCESS;
}

/* ------------------------------------------------------------------ */
/* hash table                                                          */
/* ------------------------------------------------------------------ */

JHP_API void ZHP_FASTCALL zend_hash_init(HashTable *ht, uint32_t nSize,
                                         void *unused, dtor_func_t pDestructor, bool persistent)
{
    (void)unused;
    (void)persistent;
    memset(ht, 0, sizeof(*ht));
    ht->nTableSize = nSize ? nSize : HT_MIN_SIZE;
    if (ht->nTableSize < HT_MIN_SIZE) ht->nTableSize = HT_MIN_SIZE;
    ht->nTableMask = ht->nTableSize - 1;
    ht->arData = (Bucket *)calloc(ht->nTableSize, sizeof(Bucket));
    ht->nNumUsed = 0;
    ht->nNumOfElements = 0;
    ht->nNextFreeElement = 0;
    ht->nInternalPointer = 0;
    ht->pDestructor = pDestructor;
}

JHP_API HashTable *ZHP_FASTCALL _zend_new_array_0(void)
{
    HashTable *ht = (HashTable *)_emalloc(sizeof(HashTable));
    zend_hash_init(ht, HT_MIN_SIZE, NULL, NULL, 0);
    return ht;
}

JHP_API HashTable *ZHP_FASTCALL _zend_new_array(uint32_t size)
{
    HashTable *ht = (HashTable *)_emalloc(sizeof(HashTable));
    zend_hash_init(ht, size, NULL, NULL, 0);
    return ht;
}

JHP_API HashTable *ZHP_FASTCALL zend_new_array_0(void)
{
    return _zend_new_array_0();
}

JHP_API HashTable *ZHP_FASTCALL zend_new_array(uint32_t size)
{
    return _zend_new_array(size);
}

JHP_API void ZHP_FASTCALL zend_hash_real_init(HashTable *ht, bool packed)
{
    (void)packed;
    if (!ht->arData) {
        ht->nTableSize = HT_MIN_SIZE;
        ht->nTableMask = ht->nTableSize - 1;
        ht->arData = (Bucket *)calloc(ht->nTableSize, sizeof(Bucket));
    }
}

JHP_API void ZHP_FASTCALL zend_hash_destroy(HashTable *ht)
{
    uint32_t i;
    if (!ht) return;
    if (ht->pDestructor) {
        for (i = 0; i < ht->nNumUsed; i++) {
            Bucket *b = &ht->arData[i];
            if (Z_TYPE(b->val) != IS_UNDEF) ht->pDestructor(&b->val);
        }
    } else {
        for (i = 0; i < ht->nNumUsed; i++) {
            Bucket *b = &ht->arData[i];
            if (Z_TYPE(b->val) != IS_UNDEF) jhp_zext_zval_dtor(&b->val);
        }
    }
    for (i = 0; i < ht->nNumUsed; i++) {
        if (ht->arData[i].key) zend_string_release(ht->arData[i].key);
    }
    free(ht->arData);
    ht->arData = NULL;
    ht->nNumUsed = ht->nNumOfElements = 0;
    ht->nTableSize = 0;
    ht->nTableMask = 0;
}

JHP_API void ZHP_FASTCALL zend_array_destroy(HashTable *ht)
{
    if (!ht) return;
    if (--ht->gc.refcount == 0) {
        zend_hash_destroy(ht);
        _efree(ht);
    }
}

JHP_API void ZHP_FASTCALL _zend_array_destroy(HashTable *ht)
{
    zend_hash_destroy(ht);
    _efree(ht);
}

JHP_API void ZHP_FASTCALL zend_hash_real_finit(HashTable *ht, dtor_func_t p)
{
    ht->pDestructor = p;
}

JHP_API void ZHP_FASTCALL zend_hash_clean(HashTable *ht)
{
    uint32_t i;
    if (!ht->arData) return;
    for (i = 0; i < ht->nNumUsed; i++) {
        Bucket *b = &ht->arData[i];
        if (Z_TYPE(b->val) != IS_UNDEF) jhp_zext_zval_dtor(&b->val);
        if (b->key) { zend_string_release(b->key); b->key = NULL; }
    }
    ht->nNumUsed = 0;
    ht->nNumOfElements = 0;
    ht->nNextFreeElement = 0;
    ht->nInternalPointer = 0;
}

static void zh_grow(HashTable *ht)
{
    uint32_t newSize = ht->nTableSize ? ht->nTableSize * 2 : HT_MIN_SIZE;
    Bucket *nb = (Bucket *)realloc(ht->arData, newSize * sizeof(Bucket));
    if (!nb) { fprintf(stderr, "JHP: hash grow failed\n"); abort(); }
    memset(nb + ht->nTableSize, 0, (newSize - ht->nTableSize) * sizeof(Bucket));
    ht->arData = nb;
    ht->nTableSize = newSize;
    ht->nTableMask = newSize - 1;
}

/* linear probe: correct, O(n) lookups, and hash tables here are small */
static Bucket *zh_find_bucket(HashTable *ht, zend_ulong h, zend_string *key, zend_long idx)
{
    uint32_t i;
    for (i = 0; i < ht->nNumUsed; i++) {
        Bucket *b = &ht->arData[i];
        if (Z_TYPE(b->val) == IS_UNDEF) continue;
        if (key) {
            if (b->key && b->key->len == key->len && memcmp(b->key->val, key->val, key->len) == 0)
                return b;
        } else {
            if (!b->key && b->h == (zend_ulong)idx) return b;
        }
    }
    (void)h;
    return NULL;
}

static Bucket *zh_append(HashTable *ht)
{
    Bucket *b;
    if (ht->nNumUsed >= ht->nTableSize) zh_grow(ht);
    b = &ht->arData[ht->nNumUsed++];
    memset(b, 0, sizeof(*b));
    return b;
}

JHP_API zval *ZHP_FASTCALL _zend_hash_add_or_update_i(HashTable *ht, zend_string *key,
                                                      zval *pData, uint32_t flag)
{
    Bucket *b = zh_find_bucket(ht, key->h, key, 0);
    if (b) {
        if (flag & 0x2 /* HASH_ADD */) return NULL;
        jhp_zext_zval_dtor(&b->val);
        ZVAL_COPY_VALUE(&b->val, pData);
        return &b->val;
    }
    b = zh_append(ht);
    b->key = zend_string_copy(key);
    b->h = key->h;
    ZVAL_COPY_VALUE(&b->val, pData);
    ht->nNumOfElements++;
    return &b->val;
}

JHP_API zval *ZHP_FASTCALL zend_hash_add(HashTable *ht, zend_string *key, zval *pData)
{
    return _zend_hash_add_or_update_i(ht, key, pData, 0x2);
}

JHP_API zval *ZHP_FASTCALL zend_hash_update(HashTable *ht, zend_string *key, zval *pData)
{
    return _zend_hash_add_or_update_i(ht, key, pData, 0);
}

JHP_API zval *ZHP_FASTCALL zend_hash_str_add(HashTable *ht, const char *key, size_t len, zval *pData)
{
    zend_string *s = zend_string_init(key, len, 0);
    zval *r = _zend_hash_add_or_update_i(ht, s, pData, 0x2);
    zend_string_release(s);
    return r;
}

JHP_API zval *ZHP_FASTCALL zend_hash_str_update(HashTable *ht, const char *key, size_t len, zval *pData)
{
    zend_string *s = zend_string_init(key, len, 0);
    zval *r = _zend_hash_add_or_update_i(ht, s, pData, 0);
    zend_string_release(s);
    return r;
}

JHP_API zval *ZHP_FASTCALL zend_hash_find(HashTable *ht, zend_string *key)
{
    Bucket *b;
    if (!ht || !ht->arData) return NULL;
    b = zh_find_bucket(ht, key->h, key, 0);
    return b ? &b->val : NULL;
}

JHP_API zval *ZHP_FASTCALL zend_hash_str_find(HashTable *ht, const char *key, size_t len)
{
    Bucket *b;
    if (!ht || !ht->arData) return NULL;
    /* search by content: keys in our tables are real zend_strings */
    {
        uint32_t i;
        for (i = 0; i < ht->nNumUsed; i++) {
            b = &ht->arData[i];
            if (Z_TYPE(b->val) == IS_UNDEF || !b->key) continue;
            if (b->key->len == len && memcmp(b->key->val, key, len) == 0) return &b->val;
        }
    }
    return NULL;
}

JHP_API zval *ZHP_FASTCALL zend_hash_index_find(HashTable *ht, zend_ulong idx)
{
    Bucket *b;
    if (!ht || !ht->arData) return NULL;
    b = zh_find_bucket(ht, 0, NULL, (zend_long)idx);
    return b ? &b->val : NULL;
}

JHP_API zval *ZHP_FASTCALL zend_hash_index_add(HashTable *ht, zend_ulong idx, zval *pData)
{
    Bucket *b = zh_find_bucket(ht, 0, NULL, (zend_long)idx);
    if (b) return NULL;
    b = zh_append(ht);
    b->key = NULL;
    b->h = idx;
    ZVAL_COPY_VALUE(&b->val, pData);
    ht->nNumOfElements++;
    if ((zend_long)idx >= ht->nNextFreeElement) ht->nNextFreeElement = (zend_long)idx + 1;
    return &b->val;
}

JHP_API zval *ZHP_FASTCALL zend_hash_index_add_new(HashTable *ht, zend_ulong idx, zval *pData)
{
    return zend_hash_index_add(ht, idx, pData);
}

JHP_API zval *ZHP_FASTCALL zend_hash_index_update(HashTable *ht, zend_ulong idx, zval *pData)
{
    Bucket *b = zh_find_bucket(ht, 0, NULL, (zend_long)idx);
    if (!b) return zend_hash_index_add(ht, idx, pData);
    jhp_zext_zval_dtor(&b->val);
    ZVAL_COPY_VALUE(&b->val, pData);
    return &b->val;
}

JHP_API zval *ZHP_FASTCALL zend_hash_next_index_insert(HashTable *ht, zval *pData)
{
    Bucket *b = zh_append(ht);
    b->key = NULL;
    b->h = (zend_ulong)ht->nNextFreeElement;
    ZVAL_COPY_VALUE(&b->val, pData);
    ht->nNextFreeElement++;
    ht->nNumOfElements++;
    return &b->val;
}

JHP_API zval *ZHP_FASTCALL zend_hash_next_index_insert_new(HashTable *ht, zval *pData)
{
    return zend_hash_next_index_insert(ht, pData);
}

JHP_API int ZHP_FASTCALL zend_hash_index_del(HashTable *ht, zend_ulong idx)
{
    Bucket *b;
    if (!ht || !ht->arData) return FAILURE;
    b = zh_find_bucket(ht, 0, NULL, (zend_long)idx);
    if (!b) return FAILURE;
    jhp_zext_zval_dtor(&b->val);
    if (b->key) { zend_string_release(b->key); b->key = NULL; }
    ZVAL_UNDEF(&b->val);
    ht->nNumOfElements--;
    return SUCCESS;
}

JHP_API int ZHP_FASTCALL zend_hash_del(HashTable *ht, zend_string *key)
{
    Bucket *b;
    if (!ht || !ht->arData) return FAILURE;
    b = zh_find_bucket(ht, key->h, key, 0);
    if (!b) return FAILURE;
    jhp_zext_zval_dtor(&b->val);
    if (b->key) { zend_string_release(b->key); b->key = NULL; }
    ZVAL_UNDEF(&b->val);
    ht->nNumOfElements--;
    return SUCCESS;
}

JHP_API int ZHP_FASTCALL zend_hash_str_del(HashTable *ht, const char *key, size_t len)
{
    zval *v = zend_hash_str_find(ht, key, len);
    zend_string *k;
    if (!v) return FAILURE;
    /* find the bucket to release the key */
    k = zend_string_init(key, len, 0);
    zend_hash_del(ht, k);
    zend_string_release(k);
    return SUCCESS;
}

JHP_API uint32_t ZHP_FASTCALL zend_hash_num_elements(const HashTable *ht)
{
    return ht ? ht->nNumOfElements : 0;
}

JHP_API HashTable *ZHP_FASTCALL zend_hash_dup(HashTable *ht)
{
    HashTable *n = _zend_new_array(ht->nTableSize);
    uint32_t i;
    for (i = 0; i < ht->nNumUsed; i++) {
        Bucket *b = &ht->arData[i];
        zval copy;
        if (Z_TYPE(b->val) == IS_UNDEF) continue;
        ZVAL_COPY(&copy, &b->val);
        if (b->key) zend_hash_update(n, b->key, &copy);
        else zend_hash_index_update(n, b->h, &copy);
    }
    return n;
}

JHP_API HashTable *ZHP_FASTCALL zend_array_dup(HashTable *ht)
{
    return zend_hash_dup(ht);
}

JHP_API void ZHP_FASTCALL zend_hash_sort_ex(HashTable *ht, void *sort_func, void *sort_data, bool renumber)
{
    (void)ht; (void)sort_func; (void)sort_data; (void)renumber;
}

JHP_API void ZHP_FASTCALL zend_sort(void *base, size_t nmemb, size_t siz, void *cmp, void *swap)
{
    (void)swap;
    qsort(base, nmemb, siz, (int (*)(const void *, const void *))cmp);
}

JHP_API void ZHP_FASTCALL zend_hash_apply(HashTable *ht, void *apply_func)
{
    uint32_t i;
    (void)apply_func;
    for (i = 0; i < ht->nNumUsed; i++) { /* nothing to do in this build */ }
}

JHP_API uint32_t ZHP_FASTCALL zend_hash_get_current_key(HashTable *ht, zend_string **key, zend_long *idx)
{
    Bucket *b;
    if (!ht || ht->nInternalPointer >= ht->nNumUsed) return HASH_KEY_NON_EXISTENT;
    b = &ht->arData[ht->nInternalPointer];
    if (b->key) { if (key) *key = b->key; return HASH_KEY_IS_STRING; }
    if (idx) *idx = (zend_long)b->h;
    return HASH_KEY_IS_LONG;
}

JHP_API zval *ZHP_FASTCALL zend_hash_get_current_data(HashTable *ht)
{
    if (!ht || ht->nInternalPointer >= ht->nNumUsed) return NULL;
    return &ht->arData[ht->nInternalPointer].val;
}

JHP_API void ZHP_FASTCALL zend_hash_internal_pointer_reset(HashTable *ht)
{
    if (ht) ht->nInternalPointer = 0;
}

JHP_API int ZHP_FASTCALL zend_hash_move_forward(HashTable *ht)
{
    if (!ht) return FAILURE;
    if (ht->nInternalPointer + 1 < ht->nNumUsed) { ht->nInternalPointer++; return SUCCESS; }
    ht->nInternalPointer = ht->nNumUsed;
    return FAILURE;
}

/* ------------------------------------------------------------------ */
/* arrays                                                             */
/* ------------------------------------------------------------------ */

JHP_API void ZHP_FASTCALL _array_init(zval *arg, uint32_t size)
{
    zend_array *a = _zend_new_array(size);
    ZVAL_ARR(arg, a);
}

JHP_API void ZHP_FASTCALL array_init_size(zval *arg, uint32_t size)
{
    _array_init(arg, size);
}

JHP_API void ZHP_FASTCALL array_init(zval *arg)
{
    _array_init(arg, HT_MIN_SIZE);
}

void jhp_zext_array_free(zend_array *a)
{
    zend_hash_destroy(a);
    _efree(a);
}

JHP_API void ZHP_FASTCALL add_assoc_long_ex(zval *arg, const char *key, size_t key_len, zend_long n)
{
    zval tmp;
    ZVAL_LONG(&tmp, n);
    zend_hash_str_update(Z_ARRVAL_P(arg), key, key_len, &tmp);
}

JHP_API void ZHP_FASTCALL add_assoc_double_ex(zval *arg, const char *key, size_t key_len, double d)
{
    zval tmp;
    ZVAL_DOUBLE(&tmp, d);
    zend_hash_str_update(Z_ARRVAL_P(arg), key, key_len, &tmp);
}

JHP_API void ZHP_FASTCALL add_assoc_bool_ex(zval *arg, const char *key, size_t key_len, int b)
{
    zval tmp;
    ZVAL_BOOL(&tmp, b);
    zend_hash_str_update(Z_ARRVAL_P(arg), key, key_len, &tmp);
}

JHP_API void ZHP_FASTCALL add_assoc_null_ex(zval *arg, const char *key, size_t key_len)
{
    zval tmp;
    ZVAL_NULL(&tmp);
    zend_hash_str_update(Z_ARRVAL_P(arg), key, key_len, &tmp);
}

JHP_API void ZHP_FASTCALL add_assoc_string_ex(zval *arg, const char *key, size_t key_len, const char *str)
{
    zval tmp;
    ZVAL_STR(&tmp, zend_string_init(str, strlen(str), 0));
    zend_hash_str_update(Z_ARRVAL_P(arg), key, key_len, &tmp);
}

JHP_API void ZHP_FASTCALL add_assoc_stringl_ex(zval *arg, const char *key, size_t key_len,
                                               const char *str, size_t length)
{
    zval tmp;
    ZVAL_STR(&tmp, zend_string_init(str, length, 0));
    zend_hash_str_update(Z_ARRVAL_P(arg), key, key_len, &tmp);
}

JHP_API void ZHP_FASTCALL add_assoc_str_ex(zval *arg, const char *key, size_t key_len, zend_string *str)
{
    zval tmp;
    ZVAL_STR(&tmp, str);
    zend_hash_str_update(Z_ARRVAL_P(arg), key, key_len, &tmp);
}

JHP_API void ZHP_FASTCALL add_assoc_zval_ex(zval *arg, const char *key, size_t key_len, zval *value)
{
    zend_hash_str_update(Z_ARRVAL_P(arg), key, key_len, value);
}

JHP_API void ZHP_FASTCALL add_index_long(zval *arg, zend_ulong idx, zend_long n)
{
    zval tmp;
    ZVAL_LONG(&tmp, n);
    zend_hash_index_update(Z_ARRVAL_P(arg), idx, &tmp);
}

JHP_API void ZHP_FASTCALL add_index_double(zval *arg, zend_ulong idx, double d)
{
    zval tmp;
    ZVAL_DOUBLE(&tmp, d);
    zend_hash_index_update(Z_ARRVAL_P(arg), idx, &tmp);
}

JHP_API void ZHP_FASTCALL add_index_bool(zval *arg, zend_ulong idx, int b)
{
    zval tmp;
    ZVAL_BOOL(&tmp, b);
    zend_hash_index_update(Z_ARRVAL_P(arg), idx, &tmp);
}

JHP_API void ZHP_FASTCALL add_index_string(zval *arg, zend_ulong idx, const char *str)
{
    zval tmp;
    ZVAL_STR(&tmp, zend_string_init(str, strlen(str), 0));
    zend_hash_index_update(Z_ARRVAL_P(arg), idx, &tmp);
}

JHP_API void ZHP_FASTCALL add_index_stringl(zval *arg, zend_ulong idx, const char *str, size_t length)
{
    zval tmp;
    ZVAL_STR(&tmp, zend_string_init(str, length, 0));
    zend_hash_index_update(Z_ARRVAL_P(arg), idx, &tmp);
}

JHP_API void ZHP_FASTCALL add_index_str(zval *arg, zend_ulong idx, zend_string *str)
{
    zval tmp;
    ZVAL_STR(&tmp, str);
    zend_hash_index_update(Z_ARRVAL_P(arg), idx, &tmp);
}

JHP_API void ZHP_FASTCALL add_index_zval(zval *arg, zend_ulong idx, zval *value)
{
    zend_hash_index_update(Z_ARRVAL_P(arg), idx, value);
}

JHP_API void ZHP_FASTCALL add_next_index_long(zval *arg, zend_long n)
{
    zval tmp;
    ZVAL_LONG(&tmp, n);
    zend_hash_next_index_insert(Z_ARRVAL_P(arg), &tmp);
}

JHP_API void ZHP_FASTCALL add_next_index_double(zval *arg, double d)
{
    zval tmp;
    ZVAL_DOUBLE(&tmp, d);
    zend_hash_next_index_insert(Z_ARRVAL_P(arg), &tmp);
}

JHP_API void ZHP_FASTCALL add_next_index_bool(zval *arg, int b)
{
    zval tmp;
    ZVAL_BOOL(&tmp, b);
    zend_hash_next_index_insert(Z_ARRVAL_P(arg), &tmp);
}

JHP_API void ZHP_FASTCALL add_next_index_string(zval *arg, const char *str)
{
    zval tmp;
    ZVAL_STR(&tmp, zend_string_init(str, strlen(str), 0));
    zend_hash_next_index_insert(Z_ARRVAL_P(arg), &tmp);
}

JHP_API void ZHP_FASTCALL add_next_index_stringl(zval *arg, const char *str, size_t length)
{
    zval tmp;
    ZVAL_STR(&tmp, zend_string_init(str, length, 0));
    zend_hash_next_index_insert(Z_ARRVAL_P(arg), &tmp);
}

JHP_API void ZHP_FASTCALL add_next_index_str(zval *arg, zend_string *str)
{
    zval tmp;
    ZVAL_STR(&tmp, str);
    zend_hash_next_index_insert(Z_ARRVAL_P(arg), &tmp);
}

JHP_API void ZHP_FASTCALL add_next_index_zval(zval *arg, zval *value)
{
    zend_hash_next_index_insert(Z_ARRVAL_P(arg), value);
}

/* ------------------------------------------------------------------ */
/* output                                                             */
/* ------------------------------------------------------------------ */

/* Output produced by extension code (php_printf, echo from an ini displayer,
 * phpinfo tables) is captured per-thread and handed back to the JS side. */
JHP_TLS char  *zh_out_buf = NULL;
JHP_TLS size_t zh_out_len = 0;
JHP_TLS size_t zh_out_cap = 0;

void jhp_zext_out_reset(void)
{
    zh_out_len = 0;
    if (zh_out_buf) zh_out_buf[0] = '\0';
}

const char *jhp_zext_out_get(size_t *len)
{
    if (len) *len = zh_out_len;
    return zh_out_buf ? zh_out_buf : "";
}

void jhp_zext_out_write(const char *s, size_t len)
{
    if (zh_out_len + len + 1 > zh_out_cap) {
        size_t cap = zh_out_cap ? zh_out_cap : 256;
        while (cap < zh_out_len + len + 1) cap *= 2;
        zh_out_buf = (char *)realloc(zh_out_buf, cap);
        zh_out_cap = cap;
    }
    memcpy(zh_out_buf + zh_out_len, s, len);
    zh_out_len += len;
    zh_out_buf[zh_out_len] = '\0';
}

JHP_API size_t ZHP_FASTCALL php_output_write(const char *str, size_t len)
{
    jhp_zext_out_write(str, len);
    return len;
}

JHP_API size_t ZHP_FASTCALL php_output_write_unbuffered(const char *str, size_t len)
{
    return php_output_write(str, len);
}

JHP_API void ZHP_FASTCALL php_output_end_all(void) { }
JHP_API void ZHP_FASTCALL php_output_deactivate(void) { }
JHP_API void ZHP_FASTCALL php_output_activate(void) { }

JHP_API int ZHP_FASTCALL php_printf(const char *format, ...)
{
    char stackbuf[1024];
    char *buf = stackbuf;
    va_list args;
    int len;
    va_start(args, format);
    len = vsnprintf(stackbuf, sizeof(stackbuf), format, args);
    va_end(args);
    if (len >= (int)sizeof(stackbuf)) {
        buf = (char *)malloc((size_t)len + 1);
        va_start(args, format);
        vsnprintf(buf, (size_t)len + 1, format, args);
        va_end(args);
    }
    jhp_zext_out_write(buf, (size_t)len);
    if (buf != stackbuf) free(buf);
    return len;
}

JHP_API int ZHP_FASTCALL php_write(const char *str, size_t len)
{
    jhp_zext_out_write(str, len);
    return (int)len;
}

JHP_API int ZHP_FASTCALL ap_php_snprintf(char *buf, size_t len, const char *format, ...)
{
    va_list args;
    int r;
    va_start(args, format);
    r = vsnprintf(buf, len, format, args);
    va_end(args);
    return r;
}

JHP_API int ZHP_FASTCALL ap_php_vsnprintf(char *buf, size_t len, const char *format, va_list args)
{
    return vsnprintf(buf, len, format, args);
}

JHP_API int ZHP_FASTCALL vspprintf(char **pbuf, size_t max_len, const char *format, va_list args)
{
    char stackbuf[1024];
    va_list copy;
    int len;
    va_copy(copy, args);
    len = vsnprintf(stackbuf, sizeof(stackbuf), format, copy);
    va_end(copy);
    if (len < 0) { *pbuf = NULL; return 0; }
    if (max_len && (size_t)len >= max_len) len = (int)max_len - 1;
    *pbuf = (char *)_emalloc((size_t)len + 1);
    va_copy(copy, args);
    vsnprintf(*pbuf, (size_t)len + 1, format, copy);
    va_end(copy);
    return len;
}

JHP_API int ZHP_FASTCALL zend_vspprintf(char **pbuf, size_t max_len, const char *format, va_list args)
{
    return vspprintf(pbuf, max_len, format, args);
}

JHP_API int ZHP_FASTCALL zend_spprintf(char **pbuf, size_t max_len, const char *format, ...)
{
    va_list args;
    int r;
    va_start(args, format);
    r = vspprintf(pbuf, max_len, format, args);
    va_end(args);
    return r;
}

JHP_API zend_string *ZHP_FASTCALL zend_vstrpprintf(size_t max_len, const char *format, va_list args)
{
    char *buf = NULL;
    int len = vspprintf(&buf, max_len, format, args);
    zend_string *s = zend_string_init(buf ? buf : "", buf ? (size_t)len : 0, 0);
    if (buf) _efree(buf);
    return s;
}

JHP_API zend_string *ZHP_FASTCALL zend_strpprintf(size_t max_len, const char *format, ...)
{
    va_list args;
    zend_string *s;
    va_start(args, format);
    s = zend_vstrpprintf(max_len, format, args);
    va_end(args);
    return s;
}

/* phpinfo-style tables: rendered into the output buffer as text */
JHP_API void ZHP_FASTCALL php_info_print_table_start(void)
{
    jhp_zext_out_write("\n", 1);
}

JHP_API void ZHP_FASTCALL php_info_print_table_header(int cols, ...)
{
    va_list args;
    int i;
    va_start(args, cols);
    for (i = 0; i < cols; i++) {
        const char *s = va_arg(args, const char *);
        if (s) {
            if (i) jhp_zext_out_write(" | ", 3);
            jhp_zext_out_write(s, strlen(s));
        }
    }
    va_end(args);
    jhp_zext_out_write("\n", 1);
}

JHP_API void ZHP_FASTCALL php_info_print_table_row(int cols, ...)
{
    va_list args;
    int i;
    va_start(args, cols);
    for (i = 0; i < cols; i++) {
        const char *s = va_arg(args, const char *);
        if (s) {
            if (i) jhp_zext_out_write(" | ", 3);
            jhp_zext_out_write(s, strlen(s));
        }
    }
    va_end(args);
    jhp_zext_out_write("\n", 1);
}

JHP_API void ZHP_FASTCALL php_info_print_table_row_ex(int cols, const char *heading, ...)
{
    va_list args;
    int i;
    if (heading) { jhp_zext_out_write(heading, strlen(heading)); jhp_zext_out_write(": ", 2); }
    va_start(args, heading);
    for (i = 0; i < cols; i++) {
        const char *s = va_arg(args, const char *);
        if (s) {
            if (i) jhp_zext_out_write(" | ", 3);
            jhp_zext_out_write(s, strlen(s));
        }
    }
    va_end(args);
    jhp_zext_out_write("\n", 1);
}

JHP_API void ZHP_FASTCALL php_info_print_table_end(void) { }

JHP_API void ZHP_FASTCALL php_info_print_table_colspan_header(int cols, const char *header)
{
    (void)cols;
    if (header) { jhp_zext_out_write(header, strlen(header)); jhp_zext_out_write("\n", 1); }
}

JHP_API void ZHP_FASTCALL php_info_print_box_start(int flag) { (void)flag; }
JHP_API void ZHP_FASTCALL php_info_print_box_end(void) { }
JHP_API void ZHP_FASTCALL php_info_print_hr(void) { jhp_zext_out_write("\n", 1); }

/* ------------------------------------------------------------------ */
/* TSRM shim                                                          */
/* ------------------------------------------------------------------ */
/* ZTS extensions thread their globals through ts_allocate_id and reach the
   cache through tsrm_get_ls_cache.  We hand out one zeroed block per id and a
   per-thread cache pointer; that is enough for extensions whose globals are
   plain scalars. */

#define ZH_MAX_TS 64
static void *zh_ts_slots[ZH_MAX_TS];
static int   zh_ts_next = 1;
static int   zh_ls_cache_dummy[8];

JHP_API int ZHP_FASTCALL ts_allocate_id(void *id_ptr, size_t size, void *ctor, void *dtor)
{
    int id;
    void *p;
    if (zh_ts_next >= ZH_MAX_TS) return 0;
    id = zh_ts_next++;
    p = calloc(1, size ? size : 1);
    zh_ts_slots[id] = p;
    *(int *)id_ptr = id;
    (void)ctor;
    (void)dtor;
    return id;
}

JHP_API void ZHP_FASTCALL ts_free_id(int id)
{
    if (id > 0 && id < ZH_MAX_TS && zh_ts_slots[id]) {
        free(zh_ts_slots[id]);
        zh_ts_slots[id] = NULL;
    }
}

JHP_API void *ZHP_FASTCALL ts_resource_ex(int id, void *th_id)
{
    (void)th_id;
    if (id <= 0 || id >= ZH_MAX_TS) return NULL;
    if (!zh_ts_slots[id]) zh_ts_slots[id] = calloc(1, 64);
    return zh_ts_slots[id];
}

JHP_API void *ZHP_FASTCALL ts_resource(int id)
{
    return ts_resource_ex(id, NULL);
}

JHP_API void **ZHP_FASTCALL tsrm_get_ls_cache(void)
{
    return (void **)zh_ls_cache_dummy;
}

JHP_API int ZHP_FASTCALL tsrm_startup(int expected_threads, int expected_resources, int debug_level, char *debug_filename)
{
    (void)expected_threads; (void)expected_resources; (void)debug_level; (void)debug_filename;
    return 0;
}

JHP_API void ZHP_FASTCALL tsrm_shutdown(void) { }

JHP_API void *ZHP_FASTCALL tsrm_env_lock(void) { return NULL; }
JHP_API void ZHP_FASTCALL tsrm_env_unlock(void) { }
