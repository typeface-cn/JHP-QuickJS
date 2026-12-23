/*
 * jhp_ext.h - the header extension authoring uses.
 *
 *   #include "jhp_ext.h"
 *
 *   static JSValue demo_hello(jhp_args *a) {
 *       return jhp_ret_string(a, "hello");
 *   }
 *   static const jhp_function_entry demo_functions[] = {
 *       { "jhp_demo_hello", demo_hello, 0 },
 *       { NULL, NULL, 0 }
 *   };
 *   static jhp_module demo_module = {
 *       JHP_MODULE_ABI, "jhp_demo", "1.0", NULL, NULL, NULL, NULL, demo_functions, {0}
 *   };
 *   JHP_EXT_ENTRY(demo_module)
 */
#ifndef JHP_EXT_H
#define JHP_EXT_H

#include "jhp.h"
#include "quickjs.h"

JHP_MODULE_EXPORT jhp_module *jhp_module_entry(void);

#define JHP_EXT_ENTRY(mod)                                     \
    JHP_MODULE_EXPORT jhp_module *jhp_module_entry(void)       \
    {                                                          \
        return &(mod);                                         \
    }

static inline JSValue jhp_ret_string(jhp_args *a, const char *s)
{
    return JS_NewString(a->ctx, s ? s : "");
}

static inline JSValue jhp_ret_string_len(jhp_args *a, const char *s, size_t len)
{
    return JS_NewStringLen(a->ctx, s ? s : "", len);
}

static inline JSValue jhp_ret_int(jhp_args *a, int64_t v)
{
    return JS_NewInt64(a->ctx, v);
}

static inline JSValue jhp_ret_double(jhp_args *a, double v)
{
    return JS_NewFloat64(a->ctx, v);
}

static inline JSValue jhp_ret_bool(jhp_args *a, int v)
{
    (void)a;
    return v ? JS_TRUE : JS_FALSE;
}

static inline JSValue jhp_ret_null(jhp_args *a)
{
    (void)a;
    return JS_NULL;
}

static inline JSValue jhp_ret_undefined(jhp_args *a)
{
    (void)a;
    return JS_UNDEFINED;
}

#endif /* JHP_EXT_H */
