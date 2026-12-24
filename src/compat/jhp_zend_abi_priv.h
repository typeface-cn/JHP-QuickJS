/*
 * jhp_zend_abi_priv.h - zval macros and intra-module helpers for JHP's own
 * Zend ABI implementation.  Extension binaries use php-src's headers; only
 * this repository's C files see this file.
 */
#ifndef JHP_ZEND_ABI_PRIV_H
#define JHP_ZEND_ABI_PRIV_H

#include <stdbool.h>
#include <inttypes.h>
#include "jhp_zend_abi.h"

#define ZEND_LONG_FMT "%" PRId64

/* ---- accessors ------------------------------------------------------ */
#define Z_TYPE(zv)             ((zv).u1.v.type)
#define Z_TYPE_P(zv)           Z_TYPE(*(zv))
#define Z_TYPE_INFO(zv)        ((zv).u1.type_info)
#define Z_TYPE_INFO_P(zv)      Z_TYPE_INFO(*(zv))
#define Z_LVAL(zv)             ((zv).value.lval)
#define Z_LVAL_P(zv)           Z_LVAL(*(zv))
#define Z_DVAL(zv)             ((zv).value.dval)
#define Z_DVAL_P(zv)           Z_DVAL(*(zv))
#define Z_STR(zv)              ((zv).value.str)
#define Z_STR_P(zv)            Z_STR(*(zv))
#define Z_ARR(zv)              ((zv).value.arr)
#define Z_ARRVAL(zv)           ((zv).value.arr)
#define Z_ARRVAL_P(zv)         ((zv)->value.arr)
#define Z_OBJ(zv)              ((zv).value.obj)
#define Z_OBJ_P(zv)            Z_OBJ(*(zv))
#define Z_RES(zv)              ((zv).value.res)
#define Z_RES_P(zv)            Z_RES(*(zv))
#define Z_REF(zv)              ((zv).value.ref)
#define Z_REF_P(zv)            Z_REF(*(zv))
#define Z_PTR(zv)              ((zv).value.ptr)
#define Z_PTR_P(zv)            Z_PTR(*(zv))
#define Z_CE(zv)               ((zv).value.ce)
#define Z_CE_P(zv)             Z_CE(*(zv))

#define Z_STRVAL(zv)           (Z_STR(zv)->val)
#define Z_STRVAL_P(zv)         (Z_STR_P(zv)->val)
#define Z_STRLEN(zv)           (Z_STR(zv)->len)
#define Z_STRLEN_P(zv)         (Z_STR_P(zv)->len)

#define Z_COUNTED(zv)          ((zv).value.counted)
#define Z_COUNTED_P(zv)        ((zv)->value.counted)
#define Z_REFCOUNTED(zv)       (Z_TYPE_FLAGS(zv) & IS_TYPE_REFCOUNTED)
#define Z_REFCOUNTED_P(zv)     (Z_TYPE_FLAGS_P(zv) & IS_TYPE_REFCOUNTED)
#define Z_REFCOUNT(zv)         (Z_REFCOUNTED(zv) ? GC_REFCOUNT(Z_COUNTED(zv)) : 0)
#define Z_REFCOUNT_P(zv)       (Z_REFCOUNTED_P(zv) ? GC_REFCOUNT(Z_COUNTED_P(zv)) : 0)

#define Z_ISREF(zv)            (Z_TYPE(zv) == IS_REFERENCE)
#define Z_ISREF_P(zv)          Z_ISREF(*(zv))
#define Z_ISUNDEF(zv)          (Z_TYPE(zv) == IS_UNDEF)
#define Z_ISUNDEF_P(zv)        Z_ISUNDEF(*(zv))
#define Z_ISNULL(zv)           (Z_TYPE(zv) == IS_NULL)
#define Z_ISNULL_P(zv)         Z_ISNULL(*(zv))
#define Z_ISERROR(zv)          (Z_ISUNDEF(zv))
#define Z_ISERROR_P(zv)        Z_ISUNDEF_P(zv)
#define Z_ISEMPTY(zv)          (Z_ISUNDEF(zv))
#define Z_ISEMPTY_P(zv)        Z_ISEMPTY(*(zv))
#define Z_RES_P_VALID(zv)      (Z_TYPE_P(zv) == IS_RESOURCE)

/* ---- setters --------------------------------------------------------- */
#define ZVAL_UNDEF(z)          do { (z)->u1.type_info = IS_UNDEF; } while (0)
#define ZVAL_NULL(z)           do { (z)->u1.type_info = IS_NULL; } while (0)
#define ZVAL_FALSE(z)          do { (z)->u1.type_info = IS_FALSE; } while (0)
#define ZVAL_TRUE(z)           do { (z)->u1.type_info = IS_TRUE; } while (0)
#define ZVAL_BOOL(z, b)        do { (z)->u1.type_info = (b) ? IS_TRUE : IS_FALSE; } while (0)
#define ZVAL_LONG(z, l)        do { (z)->value.lval = (l); (z)->u1.type_info = IS_LONG; } while (0)
#define ZVAL_DOUBLE(z, d)      do { (z)->value.dval = (d); (z)->u1.type_info = IS_DOUBLE; } while (0)
#define ZVAL_STR(z, s)         do { (z)->value.str = (s); (z)->u1.type_info = IS_STRING | ((IS_TYPE_REFCOUNTED | IS_TYPE_COPYABLE) << 8); } while (0)
#define ZVAL_STR_COPY(z, s)    do { if (!ZSTR_IS_INTERNED(s)) (s)->gc.refcount++; ZVAL_STR(z, s); } while (0)
#define ZVAL_ARR(z, a)         do { (z)->value.arr = (a); (z)->u1.type_info = IS_ARRAY | ((IS_TYPE_REFCOUNTED | IS_TYPE_COLLECTABLE | IS_TYPE_COPYABLE) << 8); } while (0)
#define ZVAL_PTR(z, p)         do { (z)->value.ptr = (p); (z)->u1.type_info = IS_PTR; } while (0)
#define ZVAL_RES(z, r)         do { (z)->value.res = (r); (z)->u1.type_info = IS_RESOURCE | ((IS_TYPE_REFCOUNTED | IS_TYPE_COPYABLE) << 8); } while (0)
#define ZVAL_OBJ(z, o)         do { (z)->value.obj = (o); (z)->u1.type_info = IS_OBJECT | ((IS_TYPE_REFCOUNTED | IS_TYPE_COLLECTABLE | IS_TYPE_COPYABLE) << 8); } while (0)
#define ZVAL_COPY_VALUE(z, v)  do { (z)->value = (v)->value; (z)->u1.type_info = (v)->u1.type_info; (z)->u2 = (v)->u2; } while (0)
#define ZVAL_COPY(z, v)        do { ZVAL_COPY_VALUE(z, v); if (Z_REFCOUNTED_P(z)) GC_ADDREF(Z_COUNTED_P(z)); } while (0)
#define ZVAL_COPY_OR_DUP(z, v) ZVAL_COPY(z, v)
#define ZVAL_DEREF(z)          do { if (Z_TYPE_P(z) == IS_REFERENCE) (z) = &Z_REF_P(z)->val; } while (0)
#define ZVAL_NEW_STR(z, s)     ZVAL_STR(z, s)
#define ZVAL_EMPTY_STRING(z)   ZVAL_STR(z, zend_empty_string)

/* type_flags bits (Zend/zend_types.h) */
#define IS_TYPE_REFCOUNTED (1 << 0)
#define IS_TYPE_COLLECTABLE (1 << 1)
#define IS_TYPE_COPYABLE   (1 << 2)
#define IS_TYPE_IMMUTABLE  (1 << 6)

#define IS_PTR 0x0f   /* internal-only: pointer payload (never handed to PHP) */

#define GC_ADDREF(p)           do { ++(p)->gc.refcount; } while (0)
#define GC_DELREF(p)           (--(p)->gc.refcount)
#define GC_SET_REFCOUNT(p, rc) do { (p)->gc.refcount = (rc); } while (0)

#define ZEND_CALL_INFO(call)   ((call)->This.u1.type_info)
#define ZEND_CALL_HAS_THIS    (1u << 1)

/* ---- internal helpers (not part of the php-src API surface) ---------- */

void        jhp_zext_zval_dtor(zval *zv);
int         jhp_zext_resource_zval(zend_long handle, zval *out);
zend_long   jhp_zext_zval_to_long(zval *op, int quiet);
double      jhp_zext_zval_to_double(zval *op);
zend_string *jhp_zext_zval_to_string(zval *op, int quiet);
void        jhp_zext_array_free(zend_array *a);

void        jhp_zext_out_reset(void);
void        jhp_zext_out_write(const char *s, size_t len);
const char *jhp_zext_out_get(size_t *len);

void        jhp_zext_type_error(const char *fmt, ...);
void        jhp_zext_raise(const char *class_name, const char *fmt, ...);
void        jhp_zext_log(const char *level, const char *fmt, ...);
void        jhp_zext_set_current_call(zend_execute_data *frame);
zend_execute_data *jhp_zext_get_current_call(void);
int         jhp_zext_exception_pending(void);
const char *jhp_zext_exception_class(void);
const char *jhp_zext_exception_message(void);
void        jhp_zext_exception_clear(void);

/* php-side data symbols the extensions import */
extern zend_string *zh_empty_string;
extern zend_array  *zh_empty_array;

#endif /* JHP_ZEND_ABI_PRIV_H */
