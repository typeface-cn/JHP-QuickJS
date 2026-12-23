/*
 * ext/mbstring - multibyte (UTF-8) string helpers, the counterpart of
 * PHP's mbstring extension.  Only UTF-8 is supported, which is what the
 * runtime advertises in jhp.default_charset.
 */
#include "jhp_ext.h"

#include <stdlib.h>
#include <string.h>

/* decode one code point; returns bytes consumed (>=1) */
static int u8_decode(const unsigned char *s, size_t len, unsigned int *cp)
{
    unsigned int c;
    if (len == 0) {
        *cp = 0;
        return 0;
    }
    c = s[0];
    if (c < 0x80) {
        *cp = c;
        return 1;
    }
    if ((c & 0xE0) == 0xC0 && len >= 2) {
        *cp = ((c & 0x1Fu) << 6) | (s[1] & 0x3Fu);
        return 2;
    }
    if ((c & 0xF0) == 0xE0 && len >= 3) {
        *cp = ((c & 0x0Fu) << 12) | ((s[1] & 0x3Fu) << 6) | (s[2] & 0x3Fu);
        return 3;
    }
    if ((c & 0xF8) == 0xF0 && len >= 4) {
        *cp = ((c & 0x07u) << 18) | ((s[1] & 0x3Fu) << 12) |
              ((s[2] & 0x3Fu) << 6) | (s[3] & 0x3Fu);
        return 4;
    }
    *cp = 0xFFFD;
    return 1;
}

static long u8_len(const char *s, size_t len)
{
    size_t i = 0;
    long n = 0;
    while (i < len) {
        unsigned int cp;
        int k = u8_decode((const unsigned char *)s + i, len - i, &cp);
        if (k <= 0)
            break;
        i += (size_t)k;
        n++;
    }
    return n;
}

/* byte offset of the n-th code point (clamped to len) */
static size_t u8_offset(const char *s, size_t len, long n)
{
    size_t i = 0;
    long k = 0;
    while (i < len && k < n) {
        unsigned int cp;
        int adv = u8_decode((const unsigned char *)s + i, len - i, &cp);
        if (adv <= 0)
            break;
        i += (size_t)adv;
        k++;
    }
    return i;
}

static JSValue mb_strlen(jhp_args *a)
{
    size_t len = 0;
    const char *s = jhp_arg_string(a, 0, &len);
    if (!s)
        return jhp_ret_int(a, 0);
    return jhp_ret_int(a, u8_len(s, len));
}

static JSValue mb_substr(jhp_args *a)
{
    size_t len = 0, start, end;
    const char *s = jhp_arg_string(a, 0, &len);
    long long from, count, total;
    if (!s)
        return jhp_ret_string(a, "");
    total = u8_len(s, len);
    from = jhp_arg_int(a, 1, 0);
    if (from < 0)
        from = total + from;
    if (from < 0)
        from = 0;
    if (from > total)
        from = total;
    count = a->argc >= 3 ? jhp_arg_int(a, 2, total) : total;
    if (count < 0)
        count = total - from + count;
    if (count < 0)
        count = 0;
    if (from + count > total)
        count = total - from;
    start = u8_offset(s, len, from);
    end = u8_offset(s, len, from + count);
    return jhp_ret_string_len(a, s + start, end - start);
}

static const char *find_bytes(const char *h, size_t hlen, const char *n, size_t nlen)
{
    size_t i;
    if (nlen == 0 || hlen < nlen)
        return NULL;
    for (i = 0; i + nlen <= hlen; i++) {
        if (h[i] == n[0] && memcmp(h + i, n, nlen) == 0)
            return h + i;
    }
    return NULL;
}

static JSValue mb_strpos(jhp_args *a)
{
    size_t hlen = 0, nlen = 0;
    const char *h = jhp_arg_string(a, 0, &hlen);
    const char *n = jhp_arg_string(a, 1, &nlen);
    const char *p;
    long long offset = jhp_arg_int(a, 2, 0);
    size_t from;

    if (!h || !n || nlen == 0)
        return jhp_ret_bool(a, 0);
    from = offset > 0 ? u8_offset(h, hlen, offset) : 0;
    p = (const char *)find_bytes(h + from, hlen - from, n, nlen);
    if (!p)
        return jhp_ret_bool(a, 0);
    return jhp_ret_int(a, u8_len(h, (size_t)(p - h)));
}

/* encode a code point back to UTF-8; returns bytes written (1..4) */
static int u8_encode(unsigned int cp, char *out)
{
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

/* ASCII plus Latin-1 Supplement (U+00C0..U+00DE / U+00E0..U+00FE) */
static unsigned int case_map(unsigned int cp, int upper)
{
    if (upper) {
        if (cp >= 'a' && cp <= 'z')
            return cp - 'a' + 'A';
        if (cp >= 0xE0 && cp <= 0xFE && cp != 0xF7)
            return cp - 0x20;
        return cp;
    }
    if (cp >= 'A' && cp <= 'Z')
        return cp - 'A' + 'a';
    if (cp >= 0xC0 && cp <= 0xDE && cp != 0xD7)
        return cp + 0x20;
    return cp;
}

static JSValue mb_casetrans(jhp_args *a, int upper)
{
    size_t len = 0, i = 0, o = 0;
    const char *s = jhp_arg_string(a, 0, &len);
    char *out;
    JSValue v;

    if (!s)
        return jhp_ret_string(a, "");
    out = (char *)malloc(len + 1);
    if (!out)
        return jhp_ret_string(a, "");
    while (i < len) {
        unsigned int cp = 0;
        int adv = u8_decode((const unsigned char *)s + i, len - i, &cp);
        if (adv <= 0)
            break;
        if (adv == 4) {                 /* outside our mapping table */
            memcpy(out + o, s + i, 4);
            o += 4;
        } else {
            o += (size_t)u8_encode(case_map(cp, upper), out + o);
        }
        i += (size_t)adv;
    }
    out[o] = '\0';
    v = jhp_ret_string_len(a, out, o);
    free(out);
    return v;
}

static JSValue mb_strtolower(jhp_args *a) { return mb_casetrans(a, 0); }

static JSValue mb_strtoupper(jhp_args *a) { return mb_casetrans(a, 1); }

static JSValue mb_str_split(jhp_args *a)
{
    size_t len = 0;
    const char *s = jhp_arg_string(a, 0, &len);
    long long chunk = jhp_arg_int(a, 1, 1);
    JSValue arr;
    size_t i = 0;
    long long n = 0;
    if (!s)
        return JS_NewArray(a->ctx);
    if (chunk < 1)
        chunk = 1;
    arr = JS_NewArray(a->ctx);
    while (i < len) {
        size_t start = i;
        long long k;
        for (k = 0; k < chunk && i < len; k++) {
            unsigned int cp;
            int adv = u8_decode((const unsigned char *)s + i, len - i, &cp);
            if (adv <= 0)
                break;
            i += (size_t)adv;
        }
        JS_SetPropertyUint32(a->ctx, arr, (uint32_t)n,
                             JS_NewStringLen(a->ctx, s + start, i - start));
        n++;
    }
    return arr;
}

static JSValue mb_strwidth(jhp_args *a)
{
    size_t len = 0, i = 0;
    const char *s = jhp_arg_string(a, 0, &len);
    long long w = 0;
    if (!s)
        return jhp_ret_int(a, 0);
    while (i < len) {
        unsigned int cp;
        int adv = u8_decode((const unsigned char *)s + i, len - i, &cp);
        if (adv <= 0)
            break;
        i += (size_t)adv;
        if (cp == 0x09)
            w += 1;
        else if (cp < 0x20)
            w += 0;
        else if ((cp >= 0x1100 && cp <= 0x115F) || (cp >= 0x2E80 && cp <= 0xA4CF) ||
                 (cp >= 0xAC00 && cp <= 0xD7A3) || (cp >= 0xF900 && cp <= 0xFAFF) ||
                 (cp >= 0xFE30 && cp <= 0xFE6F) || (cp >= 0xFF00 && cp <= 0xFF60) ||
                 (cp >= 0xFFE0 && cp <= 0xFFE6))
            w += 2;
        else
            w += 1;
    }
    return jhp_ret_int(a, w);
}

static const jhp_function_entry mb_functions[] = {
    { "mb_strlen", mb_strlen, 1 },
    { "mb_substr", mb_substr, 3 },
    { "mb_strpos", mb_strpos, 3 },
    { "mb_strtolower", mb_strtolower, 1 },
    { "mb_strtoupper", mb_strtoupper, 1 },
    { "mb_str_split", mb_str_split, 2 },
    { "mb_strwidth", mb_strwidth, 1 },
    { NULL, NULL, 0 }
};

static jhp_module mb_module = {
    JHP_MODULE_ABI,
    "jhp_mbstring",
    "1.0.0",
    NULL,
    NULL,
    NULL,
    NULL,
    mb_functions,
    { 0, 0, 0, 0 }
};

JHP_EXT_ENTRY(mb_module)
