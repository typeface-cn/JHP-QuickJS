/*
 * jhp_ext_api.c - the small exported helper surface extension DLLs use.
 * All of it is plain C so an extension only has to include jhp_ext.h.
 */
#include "jhp.h"

#include <quickjs.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  define JHP_TLS __declspec(thread)
#else
#  define JHP_TLS __thread
#endif

#define JHP_ARG_RING 8
static JHP_TLS char *tls_ring[JHP_ARG_RING];
static JHP_TLS int tls_pos = 0;

int jhp_arg_count(jhp_args *a)
{
    return a ? a->argc : 0;
}

int jhp_arg_is_undefined(jhp_args *a, int idx)
{
    if (!a || idx < 0 || idx >= a->argc)
        return 1;
    return JS_IsUndefined(a->argv[idx]) || JS_IsNull(a->argv[idx]);
}

const char *jhp_arg_string(jhp_args *a, int idx, size_t *len)
{
    const char *s;
    char *copy;
    int slot;
    size_t n = 0;

    if (len)
        *len = 0;
    if (!a || idx < 0 || idx >= a->argc || !a->ctx)
        return NULL;
    if (JS_IsUndefined(a->argv[idx]) || JS_IsNull(a->argv[idx]))
        return NULL;
    s = JS_ToCStringLen(a->ctx, &n, a->argv[idx]);
    if (!s)
        return NULL;
    slot = tls_pos++ % JHP_ARG_RING;
    free(tls_ring[slot]);
    copy = (char *)malloc(n + 1);
    tls_ring[slot] = copy;
    if (!copy) {
        JS_FreeCString(a->ctx, s);
        return NULL;
    }
    if (n)
        memcpy(copy, s, n);          /* binary safe: keep embedded NULs */
    copy[n] = '\0';
    JS_FreeCString(a->ctx, s);
    if (len)
        *len = n;
    return copy;
}

double jhp_arg_double(jhp_args *a, int idx, double dflt)
{
    double v = 0;
    if (!a || idx < 0 || idx >= a->argc)
        return dflt;
    if (JS_ToFloat64(a->ctx, &v, a->argv[idx]) != 0)
        return dflt;
    return v;
}

int64_t jhp_arg_int(jhp_args *a, int idx, int64_t dflt)
{
    int64_t v = 0;
    if (!a || idx < 0 || idx >= a->argc)
        return dflt;
    if (JS_ToInt64(a->ctx, &v, a->argv[idx]) != 0)
        return dflt;
    return v;
}

int jhp_arg_bool(jhp_args *a, int idx, int dflt)
{
    if (!a || idx < 0 || idx >= a->argc)
        return dflt;
    return JS_ToBool(a->ctx, a->argv[idx]) > 0;
}
