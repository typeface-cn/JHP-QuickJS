/*
 * jhp_std_zlib.c - DEFLATE/GZIP support behind gzcompress() and friends.
 *
 * No zlib dependency: the decoder is a compact canonical-Huffman inflater
 * (stored/fixed/dynamic blocks), the encoder emits stored blocks, which every
 * decoder accepts.  Compressed payloads cross the JS boundary as base64
 * because JHP strings are UTF-8 text, not byte arrays.
 */
#include "jhp_internal.h"

#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* checksums                                                           */
/* ------------------------------------------------------------------ */
/* Built on every call instead of living in a shared static table: the runtime
   is multi-threaded (Apache workers, FPM workers) and the standard library must
   stay free of mutable globals. */
static uint32_t crc32_bytes(const unsigned char *p, size_t len)
{
    uint32_t table[256], c = 0xffffffffu;
    size_t i;
    int n, k;

    for (n = 0; n < 256; n++) {
        c = (uint32_t)n;
        for (k = 0; k < 8; k++)
            c = (c & 1) ? 0xedb88320u ^ (c >> 1) : (c >> 1);
        table[n] = c;
    }
    c = 0xffffffffu;
    for (i = 0; i < len; i++)
        c = table[(c ^ p[i]) & 0xff] ^ (c >> 8);
    return c ^ 0xffffffffu;
}

static uint32_t adler32_bytes(const unsigned char *p, size_t len)
{
    uint32_t a = 1, b = 0;
    size_t i;
    for (i = 0; i < len; i++) {
        a = (a + p[i]) % 65521u;
        b = (b + a) % 65521u;
    }
    return (b << 16) | a;
}

/* ------------------------------------------------------------------ */
/* base64                                                              */
/* ------------------------------------------------------------------ */
static const char b64_chars[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static char *b64_encode(const unsigned char *in, size_t len, size_t *outlen)
{
    size_t i, o = 0;
    char *out = (char *)malloc(((len + 2) / 3) * 4 + 1);
    if (!out)
        return NULL;
    for (i = 0; i + 2 < len; i += 3) {
        out[o++] = b64_chars[in[i] >> 2];
        out[o++] = b64_chars[((in[i] & 3) << 4) | (in[i + 1] >> 4)];
        out[o++] = b64_chars[((in[i + 1] & 15) << 2) | (in[i + 2] >> 6)];
        out[o++] = b64_chars[in[i + 2] & 63];
    }
    if (i < len) {
        out[o++] = b64_chars[in[i] >> 2];
        if (i + 1 < len) {
            out[o++] = b64_chars[((in[i] & 3) << 4) | (in[i + 1] >> 4)];
            out[o++] = b64_chars[(in[i + 1] & 15) << 2];
        } else {
            out[o++] = b64_chars[(in[i] & 3) << 4];
            out[o++] = '=';
        }
        out[o++] = '=';
    }
    out[o] = '\0';
    if (outlen)
        *outlen = o;
    return out;
}

static int b64_val(int c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

/* whitespace is ignored, as PHP does for base64_decode */
static unsigned char *b64_decode(const char *in, size_t len, size_t *outlen)
{
    unsigned char *out = (unsigned char *)malloc(len / 4 * 3 + 4);
    size_t i, o = 0;
    int quad[4], qi = 0, pad = 0;

    if (!out)
        return NULL;
    for (i = 0; i < len; i++) {
        int c = (unsigned char)in[i], v;
        if (c == '=') {
            pad++;
            quad[qi++] = 0;
        } else {
            v = b64_val(c);
            if (v < 0) {
                if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
                    continue;
                free(out);
                return NULL;
            }
            if (pad) {          /* data after padding */
                free(out);
                return NULL;
            }
            quad[qi++] = v;
        }
        if (qi == 4) {
            out[o++] = (unsigned char)((quad[0] << 2) | (quad[1] >> 4));
            if (pad < 2)
                out[o++] = (unsigned char)(((quad[1] & 15) << 4) | (quad[2] >> 2));
            if (pad < 1)
                out[o++] = (unsigned char)(((quad[2] & 3) << 6) | quad[3]);
            qi = 0;
        }
    }
    if (qi != 0) {
        free(out);
        return NULL;
    }
    if (outlen)
        *outlen = o;
    return out;
}

/* ------------------------------------------------------------------ */
/* inflate (canonical Huffman, stored/fixed/dynamic blocks)            */
/* ------------------------------------------------------------------ */
typedef struct {
    const unsigned char *in;
    size_t inlen, inpos;
    uint32_t bitbuf;
    int bitcnt;
    unsigned char *out;
    size_t outlen, outcap;
    size_t maxout;              /* jhp.zlib.max_output_size, 0 = unlimited */
    int err;
} inf_state;

typedef struct {
    unsigned short count[16];
    unsigned short symbol[320];
} huff_t;

static int inf_bits(inf_state *s, int need)
{
    uint32_t v = s->bitbuf;
    while (s->bitcnt < need) {
        if (s->inpos >= s->inlen) {
            s->err = 1;
            return -1;
        }
        v |= (uint32_t)s->in[s->inpos++] << s->bitcnt;
        s->bitcnt += 8;
    }
    s->bitbuf = v >> need;
    s->bitcnt -= need;
    return (int)(v & ((1u << need) - 1));
}

static int inf_put(inf_state *s, unsigned char b)
{
    /* a small compressed body can expand without bound: a few hundred bytes
       of deflate data expands to gigabytes.  Cap the output so a hostile or
       corrupt stream cannot exhaust memory. */
    if (s->maxout && s->outlen >= s->maxout) {
        s->err = 1;
        return -1;
    }
    if (s->outlen == s->outcap) {
        size_t ncap = s->outcap ? s->outcap * 2 : 8192;
        unsigned char *n = (unsigned char *)realloc(s->out, ncap);
        if (!n) {
            s->err = 1;
            return -1;
        }
        s->out = n;
        s->outcap = ncap;
    }
    s->out[s->outlen++] = b;
    return 0;
}

static void huff_build(huff_t *h, const unsigned char *lens, int n)
{
    int i;
    unsigned short offs[16];

    memset(h->count, 0, sizeof(h->count));
    for (i = 0; i < n; i++)
        h->count[lens[i]]++;
    h->count[0] = 0;
    offs[1] = 0;
    for (i = 1; i < 15; i++)
        offs[i + 1] = (unsigned short)(offs[i] + h->count[i]);
    for (i = 0; i < n; i++)
        if (lens[i])
            h->symbol[offs[lens[i]]++] = (unsigned short)i;
}

static int huff_decode(inf_state *s, const huff_t *h)
{
    int code = 0, first = 0, index = 0, len, b;

    for (len = 1; len < 16; len++) {
        int count;
        if ((b = inf_bits(s, 1)) < 0)
            return -1;
        code |= b;
        count = h->count[len];
        if (code - first < count)
            return h->symbol[index + (code - first)];
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    s->err = 1;
    return -1;
}

static const unsigned short len_base[29] = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
    35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const unsigned char len_extra[29] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
    3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const unsigned short dist_base[30] = {
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
    257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193,
    12289, 16385, 24577};
static const unsigned char dist_extra[30] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
    7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

static int inf_codes(inf_state *s, const huff_t *lencode, const huff_t *distcode)
{
    for (;;) {
        int sym = huff_decode(s, lencode), len, dist, extra, i;

        if (sym < 0)
            return -1;
        if (sym < 256) {
            if (inf_put(s, (unsigned char)sym) < 0)
                return -1;
            continue;
        }
        if (sym == 256)
            return 0;
        sym -= 257;
        if (sym >= 29) {
            s->err = 1;
            return -1;
        }
        len = len_base[sym];
        if (len_extra[sym]) {
            if ((extra = inf_bits(s, len_extra[sym])) < 0)
                return -1;
            len += extra;
        }
        if ((dist = huff_decode(s, distcode)) < 0)
            return -1;
        if (dist >= 30) {
            s->err = 1;
            return -1;
        }
        if (dist_extra[dist]) {
            if ((extra = inf_bits(s, dist_extra[dist])) < 0)
                return -1;
            dist = dist_base[dist] + extra;
        } else {
            dist = dist_base[dist];
        }
        if (dist <= 0 || (size_t)dist > s->outlen) {
            s->err = 1;
            return -1;
        }
        for (i = 0; i < len; i++) {
            unsigned char b = s->out[s->outlen - (size_t)dist];
            if (inf_put(s, b) < 0)
                return -1;
        }
    }
}

static int inf_stored(inf_state *s)
{
    int len, nlen;
    s->bitbuf = 0;
    s->bitcnt = 0;
    if (s->inpos + 4 > s->inlen)
        return -1;
    len = s->in[s->inpos] | (s->in[s->inpos + 1] << 8);
    nlen = s->in[s->inpos + 2] | (s->in[s->inpos + 3] << 8);
    s->inpos += 4;
    if ((len ^ 0xffff) != nlen)
        return -1;
    if (s->inpos + (size_t)len > s->inlen)
        return -1;
    while (len-- > 0)
        if (inf_put(s, s->in[s->inpos++]) < 0)
            return -1;
    return 0;
}

static int inf_fixed(inf_state *s)
{
    huff_t lencode, distcode;
    unsigned char lens[288];
    int i;

    for (i = 0; i < 144; i++) lens[i] = 8;
    for (; i < 256; i++) lens[i] = 9;
    for (; i < 280; i++) lens[i] = 7;
    for (; i < 288; i++) lens[i] = 8;
    huff_build(&lencode, lens, 288);
    for (i = 0; i < 30; i++) lens[i] = 5;
    huff_build(&distcode, lens, 30);
    return inf_codes(s, &lencode, &distcode);
}

static int inf_dynamic(inf_state *s)
{
    static const unsigned char order[19] = {
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    unsigned char lens[320];
    huff_t lencode, distcode;
    int hlit, hdist, hclen, i, n, sym, total;

    hlit = inf_bits(s, 5);
    hdist = inf_bits(s, 5);
    hclen = inf_bits(s, 4);
    if (hlit < 0 || hdist < 0 || hclen < 0)
        return -1;
    hlit += 257;
    hdist += 1;
    hclen += 4;
    if (hlit > 286 || hdist > 30) {
        s->err = 1;
        return -1;
    }
    memset(lens, 0, sizeof(lens));
    for (i = 0; i < hclen; i++) {
        int v = inf_bits(s, 3);
        if (v < 0)
            return -1;
        lens[order[i]] = (unsigned char)v;
    }
    huff_build(&lencode, lens, 19);

    total = hlit + hdist;
    i = 0;
    while (i < total) {
        sym = huff_decode(s, &lencode);
        if (sym < 0)
            return -1;
        if (sym < 16) {
            lens[i++] = (unsigned char)sym;
            continue;
        }
        if (sym == 16) {
            int rep, prev;
            if (i == 0) {
                s->err = 1;
                return -1;
            }
            prev = lens[i - 1];
            if ((rep = inf_bits(s, 2)) < 0)
                return -1;
            rep += 3;
            while (rep-- > 0 && i < total)
                lens[i++] = (unsigned char)prev;
            continue;
        }
        if (sym == 17) {
            int rep;
            if ((rep = inf_bits(s, 3)) < 0)
                return -1;
            rep += 3;
            while (rep-- > 0 && i < total)
                lens[i++] = 0;
            continue;
        }
        {
            int rep;
            if ((rep = inf_bits(s, 7)) < 0)
                return -1;
            rep += 11;
            while (rep-- > 0 && i < total)
                lens[i++] = 0;
        }
    }
    if (lens[256] == 0) {
        s->err = 1;
        return -1;
    }
    huff_build(&lencode, lens, hlit);
    huff_build(&distcode, lens + hlit, hdist);
    n = inf_codes(s, &lencode, &distcode);
    return n;
}

/* raw inflate: data starts at a deflate block header */
static int inflate_raw(const unsigned char *in, size_t inlen, unsigned char **out, size_t *outlen)
{
    inf_state s;
    int last = 0, rc = 0;

    long long limit = jhp_ini_get_size("jhp.zlib.max_output_size",
                                       64LL * 1024 * 1024);

    memset(&s, 0, sizeof(s));
    s.in = in;
    s.inlen = inlen;
    s.maxout = limit > 0 ? (size_t)limit : 0;
    while (!last) {
        int type;
        last = inf_bits(&s, 1);
        type = inf_bits(&s, 2);
        if (last < 0 || type < 0) {
            rc = -1;
            break;
        }
        if (type == 0)
            rc = inf_stored(&s);
        else if (type == 1)
            rc = inf_fixed(&s);
        else if (type == 2)
            rc = inf_dynamic(&s);
        else
            rc = -1;
        if (rc != 0 || s.err)
            break;
    }
    if (rc != 0 || s.err) {
        if (s.maxout && s.outlen >= s.maxout)
            jhp_log(JHP_LOG_WARN, "inflate: output exceeds jhp.zlib.max_output_size (%lu bytes)",
                    (unsigned long)s.maxout);
        free(s.out);
        return -1;
    }
    *out = s.out;
    *outlen = s.outlen;
    return 0;
}

/* zlib container: 2-byte header, deflate, adler32 */
static int inflate_zlib(const unsigned char *in, size_t inlen, unsigned char **out, size_t *outlen)
{
    unsigned int cmf, flg;
    uint32_t want;

    if (inlen < 6)
        return -1;
    cmf = in[0];
    flg = in[1];
    if ((cmf & 0x0f) != 8 || ((cmf << 8) | flg) % 31 != 0)
        return -1;
    if (flg & 0x20)             /* preset dictionary: not supported */
        return -1;
    if (inflate_raw(in + 2, inlen - 2, out, outlen) != 0)
        return -1;
    want = ((uint32_t)(in[inlen - 4]) << 24) | ((uint32_t)in[inlen - 3] << 16) |
           ((uint32_t)in[inlen - 2] << 8) | (uint32_t)in[inlen - 1];
    if (adler32_bytes(*out, *outlen) != want) {
        free(*out);
        *out = NULL;
        return -1;
    }
    return 0;
}

/* gzip container: 10-byte header (+ optional fields), deflate, crc32 + isize */
static int inflate_gzip(const unsigned char *in, size_t inlen, unsigned char **out, size_t *outlen)
{
    size_t pos = 10, xlen;
    unsigned int flg;
    uint32_t crc, isize;

    if (inlen < 18 || in[0] != 0x1f || in[1] != 0x8b || in[2] != 8)
        return -1;
    flg = in[3];
    if (flg & 0x04) {           /* FEXTRA */
        if (pos + 2 > inlen)
            return -1;
        xlen = (size_t)in[pos] | ((size_t)in[pos + 1] << 8);
        pos += 2 + xlen;
    }
    if (flg & 0x08) {           /* FNAME */
        while (pos < inlen && in[pos])
            pos++;
        pos++;
    }
    if (flg & 0x10) {           /* FCOMMENT */
        while (pos < inlen && in[pos])
            pos++;
        pos++;
    }
    if (flg & 0x02)             /* FHCRC */
        pos += 2;
    if (pos + 8 > inlen)
        return -1;
    if (inflate_raw(in + pos, inlen - pos - 8, out, outlen) != 0)
        return -1;
    crc = ((uint32_t)(in[inlen - 8]) << 0) | ((uint32_t)(in[inlen - 7]) << 8) |
          ((uint32_t)(in[inlen - 6]) << 16) | ((uint32_t)(in[inlen - 5]) << 24);
    isize = ((uint32_t)(in[inlen - 4]) << 0) | ((uint32_t)(in[inlen - 3]) << 8) |
            ((uint32_t)(in[inlen - 2]) << 16) | ((uint32_t)(in[inlen - 1]) << 24);
    if (crc32_bytes(*out, *outlen) != crc || (uint32_t)(*outlen & 0xffffffffu) != isize) {
        free(*out);
        *out = NULL;
        return -1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* deflate: stored blocks (valid, interoperable, no compression)       */
/* ------------------------------------------------------------------ */
static unsigned char *deflate_stored(const unsigned char *in, size_t len, size_t *outlen)
{
    size_t blocks = len ? (len + 65534) / 65535 : 1;
    size_t cap = blocks * 5 + len + 8, o = 0, off = 0;
    unsigned char *out = (unsigned char *)malloc(cap);
    size_t i;

    if (!out)
        return NULL;
    for (i = 0; i < blocks; i++) {
        size_t n = len - off > 65535 ? 65535 : len - off;
        int final = (i + 1 == blocks);
        out[o++] = (unsigned char)(final ? 1 : 0);   /* BFINAL, BTYPE=00 */
        out[o++] = (unsigned char)(n & 0xff);
        out[o++] = (unsigned char)(n >> 8);
        out[o++] = (unsigned char)(~n & 0xff);
        out[o++] = (unsigned char)((~n >> 8) & 0xff);
        if (n) {
            memcpy(out + o, in + off, n);
            o += n;
            off += n;
        }
    }
    *outlen = o;
    return out;
}

static unsigned char *wrap_zlib(const unsigned char *in, size_t len, size_t *outlen)
{
    size_t dlen = 0, o = 0;
    unsigned char *def = deflate_stored(in, len, &dlen);
    unsigned char *out;
    uint32_t ad;

    if (!def)
        return NULL;
    out = (unsigned char *)malloc(dlen + 6);
    if (!out) {
        free(def);
        return NULL;
    }
    out[o++] = 0x78;            /* CM=8, CINFO=7 (32K window) */
    out[o++] = 0x01;            /* FCHECK so that (0x78<<8|0x01) % 31 == 0 */
    memcpy(out + o, def, dlen);
    o += dlen;
    ad = adler32_bytes(in, len);
    out[o++] = (unsigned char)(ad >> 24);
    out[o++] = (unsigned char)(ad >> 16);
    out[o++] = (unsigned char)(ad >> 8);
    out[o++] = (unsigned char)ad;
    free(def);
    *outlen = o;
    return out;
}

static unsigned char *wrap_gzip(const unsigned char *in, size_t len, size_t *outlen)
{
    size_t dlen = 0, o = 0;
    unsigned char *def = deflate_stored(in, len, &dlen);
    unsigned char *out;
    uint32_t crc;

    if (!def)
        return NULL;
    out = (unsigned char *)malloc(dlen + 18);
    if (!out) {
        free(def);
        return NULL;
    }
    out[o++] = 0x1f;
    out[o++] = 0x8b;
    out[o++] = 8;               /* CM = deflate */
    out[o++] = 0;               /* FLG */
    out[o++] = 0; out[o++] = 0; out[o++] = 0; out[o++] = 0;   /* MTIME */
    out[o++] = 0;               /* XFL */
    out[o++] = 3;               /* OS = Unix, same as gzip(1) */
    memcpy(out + o, def, dlen);
    o += dlen;
    crc = crc32_bytes(in, len);
    out[o++] = (unsigned char)crc;
    out[o++] = (unsigned char)(crc >> 8);
    out[o++] = (unsigned char)(crc >> 16);
    out[o++] = (unsigned char)(crc >> 24);
    out[o++] = (unsigned char)(len & 0xff);
    out[o++] = (unsigned char)((len >> 8) & 0xff);
    out[o++] = (unsigned char)((len >> 16) & 0xff);
    out[o++] = (unsigned char)((len >> 24) & 0xff);
    free(def);
    *outlen = o;
    return out;
}

/* ------------------------------------------------------------------ */
/* JS entry points                                                     */
/* ------------------------------------------------------------------ */
static const char *arg_text(JSContext *ctx, int argc, JSValueConst *argv, size_t *len)
{
    if (argc < 1 || !len)
        return NULL;
    *len = 0;
    return JS_ToCStringLen(ctx, len, argv[0]);
}

/* compress side: UTF-8 bytes of the argument -> base64 text */
static JSValue gz_compress_js(JSContext *ctx, JSValueConst this_val, int argc,
                              JSValueConst *argv, int gzip)
{
    size_t len = 0, zlen = 0, blen = 0;
    const char *s = arg_text(ctx, argc, argv, &len);
    unsigned char *z;
    char *b;
    JSValue r;

    (void)this_val;
    if (!s)
        return JS_NULL;
    z = gzip ? wrap_gzip((const unsigned char *)s, len, &zlen)
             : wrap_zlib((const unsigned char *)s, len, &zlen);
    JS_FreeCString(ctx, s);
    if (!z)
        return JS_NULL;
    b = b64_encode(z, zlen, &blen);
    free(z);
    if (!b)
        return JS_NULL;
    r = JS_NewStringLen(ctx, b, blen);
    free(b);
    return r;
}

/* decompress side: base64 text -> inflated UTF-8 text */
static JSValue gz_decompress_js(JSContext *ctx, JSValueConst this_val, int argc,
                                JSValueConst *argv, int gzip)
{
    size_t len = 0, blen = 0, outlen = 0;
    const char *s = arg_text(ctx, argc, argv, &len);
    unsigned char *raw, *out = NULL;
    JSValue r;

    (void)this_val;
    if (!s)
        return JS_FALSE;
    raw = b64_decode(s, len, &blen);
    JS_FreeCString(ctx, s);
    if (!raw)
        return JS_FALSE;
    if (gzip ? inflate_gzip(raw, blen, &out, &outlen) : inflate_zlib(raw, blen, &out, &outlen)) {
        free(raw);
        return JS_FALSE;
    }
    free(raw);
    r = JS_NewStringLen(ctx, (const char *)out, outlen);
    free(out);
    return r;
}

static JSValue js_gzcompress(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    return gz_compress_js(ctx, this_val, argc, argv, 0);
}

static JSValue js_gzuncompress(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    return gz_decompress_js(ctx, this_val, argc, argv, 0);
}

static JSValue js_gzencode(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    return gz_compress_js(ctx, this_val, argc, argv, 1);
}

static JSValue js_gzdecode(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    return gz_decompress_js(ctx, this_val, argc, argv, 1);
}

static JSValue js_deflate_raw(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    size_t len = 0, dlen = 0, blen = 0;
    const char *s = arg_text(ctx, argc, argv, &len);
    unsigned char *d;
    char *b;
    JSValue r;

    (void)this_val;
    if (!s)
        return JS_NULL;
    d = deflate_stored((const unsigned char *)s, len, &dlen);
    JS_FreeCString(ctx, s);
    if (!d)
        return JS_NULL;
    b = b64_encode(d, dlen, &blen);
    free(d);
    if (!b)
        return JS_NULL;
    r = JS_NewStringLen(ctx, b, blen);
    free(b);
    return r;
}

static JSValue js_inflate_raw(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    size_t len = 0, blen = 0, outlen = 0;
    const char *s = arg_text(ctx, argc, argv, &len);
    unsigned char *raw, *out = NULL;
    JSValue r;

    (void)this_val;
    if (!s)
        return JS_FALSE;
    raw = b64_decode(s, len, &blen);
    JS_FreeCString(ctx, s);
    if (!raw)
        return JS_FALSE;
    if (inflate_raw(raw, blen, &out, &outlen) != 0) {
        free(raw);
        return JS_FALSE;
    }
    free(raw);
    r = JS_NewStringLen(ctx, (const char *)out, outlen);
    free(out);
    return r;
}

int jhp_install_zlib(JSContext *ctx)
{
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue o = JS_GetPropertyStr(ctx, global, "__jhp");

#define ZFN(name, fn, argc) JS_SetPropertyStr(ctx, o, name, JS_NewCFunction(ctx, fn, name, argc))
    ZFN("gzCompress", js_gzcompress, 1);
    ZFN("gzUncompress", js_gzuncompress, 1);
    ZFN("gzEncode", js_gzencode, 1);
    ZFN("gzDecode", js_gzdecode, 1);
    ZFN("deflateRaw", js_deflate_raw, 1);
    ZFN("inflateRaw", js_inflate_raw, 1);
#undef ZFN
    JS_FreeValue(ctx, o);
    JS_FreeValue(ctx, global);
    return 0;
}
