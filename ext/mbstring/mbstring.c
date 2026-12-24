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
    const char *s = jhp_arg_string(a, 0, &len);    long long w = 0;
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


/* ---- encoding conversion (UTF-8 <-> Latin-1 / CP1252 / ASCII) -------- */

static int u8_valid(const unsigned char *s, size_t len)
{
    size_t i = 0;
    while (i < len) {
        unsigned char c = s[i];
        unsigned int cp;
        int need, k;
        if (c < 0x80) { i++; continue; }
        if (c >= 0xC2 && c <= 0xDF) { need = 1; cp = c & 0x1F; }
        else if (c >= 0xE0 && c <= 0xEF) { need = 2; cp = c & 0x0F; }
        else if (c >= 0xF0 && c <= 0xF4) { need = 3; cp = c & 0x07; }
        else return 0;
        if (i + (size_t)need >= len) return 0;   /* truncated sequence */
        for (k = 1; k <= need; k++) {
            unsigned char cc = s[i + (size_t)k];
            if ((cc & 0xC0) != 0x80) return 0;
            cp = (cp << 6) | (cc & 0x3F);
        }
        /* reject overlong forms, surrogates and out-of-range code points */
        if (need == 1 && cp < 0x80) return 0;
        if (need == 2 && (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF))) return 0;
        if (need == 3 && (cp < 0x10000 || cp > 0x10FFFF)) return 0;
        i += (size_t)need + 1;
    }
    return 1;
}

static const unsigned short cp1252_high[32] = {
    0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
    0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
    0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
    0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178
};

static int enc_kind(const char *name)
{
    char buf[32];
    size_t i, n;
    if (!name) return 0;                     /* 0 = UTF-8 */
    n = strlen(name);
    if (n >= sizeof(buf)) n = sizeof(buf) - 1;
    for (i = 0; i < n; i++) {
        char c = name[i];
        buf[i] = (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
    }
    buf[n] = '\0';
    if (strcmp(buf, "utf-8") == 0 || strcmp(buf, "utf8") == 0) return 0;
    if (strcmp(buf, "iso-8859-1") == 0 || strcmp(buf, "latin1") == 0 ||
        strcmp(buf, "iso8859-1") == 0) return 1;
    if (strcmp(buf, "windows-1252") == 0 || strcmp(buf, "cp1252") == 0 ||
        strcmp(buf, "win-1252") == 0) return 2;
    if (strcmp(buf, "ascii") == 0 || strcmp(buf, "us-ascii") == 0) return 3;
    return -1;
}

static int cp1252_encode(unsigned int cp, unsigned char *out)
{
    int i;
    if (cp < 0x80 || (cp >= 0xA0 && cp <= 0xFF)) { *out = (unsigned char)cp; return 1; }
    for (i = 0; i < 32; i++) {
        if (cp1252_high[i] == cp) { *out = (unsigned char)(0x80 + i); return 1; }
    }
    return 0;
}

/* JHP strings are always UTF-8 text, so transcoding is code-point level:
 * a character that the target charset cannot represent becomes '?'.  The
 * result itself stays UTF-8 (there is no byte-string type to hand back).
 */
static JSValue mb_convert_encoding(jhp_args *a)
{
    size_t len = 0, cap, used = 0, i = 0;
    const char *src = jhp_arg_string(a, 0, &len);
    const char *to_s = a->argc >= 2 ? jhp_arg_string(a, 1, NULL) : NULL;
    int to = enc_kind(to_s);
    char *out;

    if (!src)
        return jhp_ret_string(a, "");
    if (to < 0)
        return jhp_ret_null(a);
    if (to == 0)
        return jhp_ret_string_len(a, src, len);

    cap = len + 8;
    out = (char *)malloc(cap);
    if (!out)
        return jhp_ret_null(a);
    while (i < len) {
        unsigned int cp, keep = 1;
        unsigned char b[4];
        int adv = u8_decode((const unsigned char *)src + i, len - i, &cp);
        int n, k;
        if (adv <= 0)
            break;
        i += (size_t)adv;
        if (to == 3)
            keep = cp < 0x80;
        else if (to == 1)
            keep = cp <= 0xFF;
        else {
            unsigned char tmp;
            keep = cp1252_encode(cp, &tmp);
        }
        if (!keep)
            cp = '?';
        if (cp < 0x80) { b[0] = (unsigned char)cp; n = 1; }
        else if (cp < 0x800) { b[0] = (unsigned char)(0xC0 | (cp >> 6)); b[1] = (unsigned char)(0x80 | (cp & 0x3F)); n = 2; }
        else if (cp < 0x10000) { b[0] = (unsigned char)(0xE0 | (cp >> 12)); b[1] = (unsigned char)(0x80 | ((cp >> 6) & 0x3F)); b[2] = (unsigned char)(0x80 | (cp & 0x3F)); n = 3; }
        else { b[0] = (unsigned char)(0xF0 | (cp >> 18)); b[1] = (unsigned char)(0x80 | ((cp >> 12) & 0x3F)); b[2] = (unsigned char)(0x80 | ((cp >> 6) & 0x3F)); b[3] = (unsigned char)(0x80 | (cp & 0x3F)); n = 4; }
        if (used + (size_t)n + 1 > cap) {
            char *grown;
            cap = (used + (size_t)n + 1) * 2;
            grown = (char *)realloc(out, cap);
            if (!grown) { free(out); return jhp_ret_null(a); }
            out = grown;
        }
        for (k = 0; k < n; k++) out[used++] = (char)b[k];
    }
    return jhp_ret_string_len(a, out, used);
}

static JSValue mb_check_encoding(jhp_args *a)
{
    size_t len = 0;
    const char *s = jhp_arg_string(a, 0, &len);
    const char *enc = a->argc >= 2 ? jhp_arg_string(a, 1, NULL) : NULL;
    int kind = enc_kind(enc);
    if (!s) return jhp_ret_bool(a, 1);
    if (kind == 0) return jhp_ret_bool(a, u8_valid((const unsigned char *)s, len));
    if (kind == 3) {
        size_t i;
        for (i = 0; i < len; i++)
            if ((unsigned char)s[i] >= 0x80) return jhp_ret_bool(a, 0);
        return jhp_ret_bool(a, 1);
    }
    return jhp_ret_bool(a, kind >= 0);        /* single byte encodings always fit */
}

/* MB_CASE_TITLE: upper-case the first letter of each word, fold the rest */
static JSValue mb_convert_case(jhp_args *a)
{
    size_t len = 0, i = 0, o = 0;
    const char *s = jhp_arg_string(a, 0, &len);
    long long mode = jhp_arg_int(a, 1, 0);
    const char *mode_name = jhp_arg_string(a, 1, NULL);

    /* the constants exist as numbers, but a template that writes the name out
       of habit ("MB_CASE_TITLE") should not silently become MB_CASE_UPPER */
    if (mode_name && mode_name != NULL && mode_name[0] &&
        !(mode_name[0] == '-' || (mode_name[0] >= '0' && mode_name[0] <= '9'))) {
        if (!strcmp(mode_name, "MB_CASE_UPPER")) mode = 0;
        else if (!strcmp(mode_name, "MB_CASE_LOWER")) mode = 1;
        else if (!strcmp(mode_name, "MB_CASE_TITLE")) mode = 2;
        else if (!strcmp(mode_name, "MB_CASE_FOLD")) mode = 3;
    }
    char *out;
    JSValue v;
    int prev_letter = 0;

    if (!s)
        return jhp_ret_string(a, "");
    if (mode == 0)                              /* MB_CASE_UPPER */
        return mb_casetrans(a, 1);
    if (mode == 1 || mode == 3)                 /* MB_CASE_LOWER / MB_CASE_FOLD */
        return mb_casetrans(a, 0);
    out = (char *)malloc(len + 4);
    if (!out)
        return jhp_ret_string(a, "");
    while (i < len) {
        unsigned int cp = 0;
        int adv = u8_decode((const unsigned char *)s + i, len - i, &cp);
        int is_letter;
        if (adv <= 0)
            break;
        is_letter = (cp < 0x80) ? ((cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z'))
                                : (cp >= 0xC0 && cp <= 0x24F && cp != 0xD7 && cp != 0xF7);
        if (is_letter) {
            o += (size_t)u8_encode(case_map(cp, !prev_letter), out + o);
        } else {
            memcpy(out + o, s + i, (size_t)adv);
            o += (size_t)adv;
        }
        prev_letter = is_letter;
        i += (size_t)adv;
    }
    out[o] = '\0';
    v = jhp_ret_string_len(a, out, o);
    free(out);
    return v;
}

/* mb_internal_encoding(): UTF-8 is the only real encoding here, but the
   getter/setter pair keeps ports of PHP code working */
static JSValue mb_internal_encoding(jhp_args *a)
{
    if (jhp_arg_count(a) == 0 || jhp_arg_is_undefined(a, 0))
        return jhp_ret_string(a, "UTF-8");
    return jhp_ret_bool(a, 1);
}

static JSValue mb_substr_count(jhp_args *a)
{
    size_t hlen = 0, nlen = 0, i;
    const char *hay = jhp_arg_string(a, 0, &hlen);
    const char *needle = jhp_arg_string(a, 1, &nlen);
    long long n = 0;

    if (!hay || !needle || nlen == 0 || nlen > hlen)
        return jhp_ret_int(a, 0);
    for (i = 0; i + nlen <= hlen;) {
        if (memcmp(hay + i, needle, nlen) == 0) {
            n++;
            i += nlen;
        } else {
            i++;
        }
    }
    return jhp_ret_int(a, n);
}

static const jhp_function_entry mb_functions[] = {
    { "mb_strlen", mb_strlen, 1 },
    { "mb_substr", mb_substr, 3 },
    { "mb_strpos", mb_strpos, 3 },
    { "mb_strtolower", mb_strtolower, 1 },
    { "mb_strtoupper", mb_strtoupper, 1 },
    { "mb_str_split", mb_str_split, 2 },
    { "mb_strwidth", mb_strwidth, 1 },
    { "mb_convert_case", mb_convert_case, 2 },
    { "mb_internal_encoding", mb_internal_encoding, 1 },
    { "mb_substr_count", mb_substr_count, 2 },
    { "mb_convert_encoding", mb_convert_encoding, 3 },
    { "mb_check_encoding", mb_check_encoding, 2 },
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
