/*
 * jhp_std_hash.c - md5/sha1/sha256, HMAC-SHA256, base64 and CRC32.
 * Self contained on purpose: no OpenSSL dependency, identical on Windows and
 * POSIX hosts.
 */
#include "jhp_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* MD5                                                                 */
/* ------------------------------------------------------------------ */
typedef struct {
    uint32_t state[4];
    uint64_t count;
    unsigned char buffer[64];
} md5_ctx;

#define MD5_F(x, y, z) (((x) & (y)) | (~(x) & (z)))
#define MD5_G(x, y, z) (((x) & (z)) | ((y) & ~(z)))
#define MD5_H(x, y, z) ((x) ^ (y) ^ (z))
#define MD5_I(x, y, z) ((y) ^ ((x) | ~(z)))
#define ROTL32(x, n) (((x) << (n)) | ((x) >> (32 - (n))))

static void md5_transform(uint32_t state[4], const unsigned char block[64])
{
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3], x[16];
    static const uint32_t K[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a,
        0xa8304613, 0xfd469501, 0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be,
        0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821, 0xf61e2562, 0xc040b340,
        0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
        0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8,
        0x676f02d9, 0x8d2a4c8a, 0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c,
        0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70, 0x289b7ec6, 0xeaa127fa,
        0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
        0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92,
        0xffeff47d, 0x85845dd1, 0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1,
        0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
    static const int S[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
                              5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
                              4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                              6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
    int i;

    for (i = 0; i < 16; i++) {
        x[i] = (uint32_t)block[i * 4] | ((uint32_t)block[i * 4 + 1] << 8) |
               ((uint32_t)block[i * 4 + 2] << 16) | ((uint32_t)block[i * 4 + 3] << 24);
    }
    for (i = 0; i < 64; i++) {
        uint32_t f, g, tmp;
        if (i < 16) {
            f = MD5_F(b, c, d);
            g = (uint32_t)i;
        } else if (i < 32) {
            f = MD5_G(b, c, d);
            g = (uint32_t)(5 * i + 1) & 15;
        } else if (i < 48) {
            f = MD5_H(b, c, d);
            g = (uint32_t)(3 * i + 5) & 15;
        } else {
            f = MD5_I(b, c, d);
            g = (uint32_t)(7 * i) & 15;
        }
        tmp = d;
        d = c;
        c = b;
        b = b + ROTL32(a + f + K[i] + x[g], S[i]);
        a = tmp;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
}

static void md5_init(md5_ctx *c)
{
    c->count = 0;
    c->state[0] = 0x67452301;
    c->state[1] = 0xefcdab89;
    c->state[2] = 0x98badcfe;
    c->state[3] = 0x10325476;
}

static void md5_update(md5_ctx *c, const unsigned char *data, size_t len)
{
    size_t idx = (size_t)(c->count & 63), i;
    c->count += len;
    for (i = 0; i < len; i++) {
        c->buffer[idx++] = data[i];
        if (idx == 64) {
            md5_transform(c->state, c->buffer);
            idx = 0;
        }
    }
}

static void md5_final(md5_ctx *c, unsigned char out[16])
{
    unsigned char pad[72];
    size_t idx = (size_t)(c->count & 63);
    uint64_t bits = c->count * 8;
    size_t padlen = idx < 56 ? 56 - idx : 120 - idx;
    int i;

    memset(pad, 0, sizeof(pad));
    pad[0] = 0x80;
    for (i = 0; i < 8; i++)
        pad[padlen + (size_t)i] = (unsigned char)(bits >> (8 * i));
    md5_update(c, pad, padlen + 8);
    for (i = 0; i < 4; i++) {
        out[i * 4] = (unsigned char)(c->state[i]);
        out[i * 4 + 1] = (unsigned char)(c->state[i] >> 8);
        out[i * 4 + 2] = (unsigned char)(c->state[i] >> 16);
        out[i * 4 + 3] = (unsigned char)(c->state[i] >> 24);
    }
}

/* ------------------------------------------------------------------ */
/* SHA-1                                                               */
/* ------------------------------------------------------------------ */
typedef struct {
    uint32_t state[5];
    uint64_t count;
    unsigned char buffer[64];
} sha1_ctx;

static void sha1_transform(uint32_t state[5], const unsigned char block[64])
{
    uint32_t w[80], a, b, c, d, e;
    int i;

    for (i = 0; i < 16; i++) {
        w[i] = ((uint32_t)block[i * 4] << 24) | ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] << 8) | (uint32_t)block[i * 4 + 3];
    }
    for (i = 16; i < 80; i++)
        w[i] = ROTL32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    a = state[0];
    b = state[1];
    c = state[2];
    d = state[3];
    e = state[4];
    for (i = 0; i < 80; i++) {
        uint32_t f, k, tmp;
        if (i < 20) {
            f = (b & c) | (~b & d);
            k = 0x5a827999;
        } else if (i < 40) {
            f = b ^ c ^ d;
            k = 0x6ed9eba1;
        } else if (i < 60) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8f1bbcdc;
        } else {
            f = b ^ c ^ d;
            k = 0xca62c1d6;
        }
        tmp = ROTL32(a, 5) + f + e + k + w[i];
        e = d;
        d = c;
        c = ROTL32(b, 30);
        b = a;
        a = tmp;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
}

static void sha1_init(sha1_ctx *c)
{
    c->count = 0;
    c->state[0] = 0x67452301;
    c->state[1] = 0xEFCDAB89;
    c->state[2] = 0x98BADCFE;
    c->state[3] = 0x10325476;
    c->state[4] = 0xC3D2E1F0;
}

static void sha1_update(sha1_ctx *c, const unsigned char *data, size_t len)
{
    size_t idx = (size_t)(c->count & 63), i;
    c->count += len;
    for (i = 0; i < len; i++) {
        c->buffer[idx++] = data[i];
        if (idx == 64) {
            sha1_transform(c->state, c->buffer);
            idx = 0;
        }
    }
}

static void sha1_final(sha1_ctx *c, unsigned char out[20])
{
    unsigned char pad[72];
    size_t idx = (size_t)(c->count & 63);
    uint64_t bits = c->count * 8;
    size_t padlen = idx < 56 ? 56 - idx : 120 - idx;
    int i;

    memset(pad, 0, sizeof(pad));
    pad[0] = 0x80;
    for (i = 0; i < 8; i++)
        pad[padlen + (size_t)i] = (unsigned char)(bits >> (56 - 8 * i));
    sha1_update(c, pad, padlen + 8);
    for (i = 0; i < 5; i++) {
        out[i * 4] = (unsigned char)(c->state[i] >> 24);
        out[i * 4 + 1] = (unsigned char)(c->state[i] >> 16);
        out[i * 4 + 2] = (unsigned char)(c->state[i] >> 8);
        out[i * 4 + 3] = (unsigned char)(c->state[i]);
    }
}

/* ------------------------------------------------------------------ */
/* SHA-256                                                             */
/* ------------------------------------------------------------------ */
typedef struct {
    uint32_t state[8];
    uint64_t count;
    unsigned char buffer[64];
} sha256_ctx;

static const uint32_t sha256_k[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4,
    0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe,
    0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f,
    0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
    0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc,
    0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
    0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116,
    0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
    0xc67178f2};

#define ROTR32(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha256_transform(uint32_t state[8], const unsigned char block[64])
{
    uint32_t w[64], a, b, c, d, e, f, g, h;
    int i;

    for (i = 0; i < 16; i++) {
        w[i] = ((uint32_t)block[i * 4] << 24) | ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] << 8) | (uint32_t)block[i * 4 + 3];
    }
    for (i = 16; i < 64; i++) {
        uint32_t s0 = ROTR32(w[i - 15], 7) ^ ROTR32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ROTR32(w[i - 2], 17) ^ ROTR32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = state[0]; b = state[1]; c = state[2]; d = state[3];
    e = state[4]; f = state[5]; g = state[6]; h = state[7];
    for (i = 0; i < 64; i++) {
        uint32_t S1 = ROTR32(e, 6) ^ ROTR32(e, 11) ^ ROTR32(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = h + S1 + ch + sha256_k[i] + w[i];
        uint32_t S0 = ROTR32(a, 2) ^ ROTR32(a, 13) ^ ROTR32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
    state[4] += e; state[5] += f; state[6] += g; state[7] += h;
}

static void sha256_init(sha256_ctx *c)
{
    c->count = 0;
    c->state[0] = 0x6a09e667; c->state[1] = 0xbb67ae85;
    c->state[2] = 0x3c6ef372; c->state[3] = 0xa54ff53a;
    c->state[4] = 0x510e527f; c->state[5] = 0x9b05688c;
    c->state[6] = 0x1f83d9ab; c->state[7] = 0x5be0cd19;
}

static void sha256_update(sha256_ctx *c, const unsigned char *data, size_t len)
{
    size_t idx = (size_t)(c->count & 63), i;
    c->count += len;
    for (i = 0; i < len; i++) {
        c->buffer[idx++] = data[i];
        if (idx == 64) {
            sha256_transform(c->state, c->buffer);
            idx = 0;
        }
    }
}

static void sha256_final(sha256_ctx *c, unsigned char out[32])
{
    unsigned char pad[72];
    size_t idx = (size_t)(c->count & 63);
    uint64_t bits = c->count * 8;
    size_t padlen = idx < 56 ? 56 - idx : 120 - idx;
    int i;

    memset(pad, 0, sizeof(pad));
    pad[0] = 0x80;
    for (i = 0; i < 8; i++)
        pad[padlen + (size_t)i] = (unsigned char)(bits >> (56 - 8 * i));
    sha256_update(c, pad, padlen + 8);
    for (i = 0; i < 8; i++) {
        out[i * 4] = (unsigned char)(c->state[i] >> 24);
        out[i * 4 + 1] = (unsigned char)(c->state[i] >> 16);
        out[i * 4 + 2] = (unsigned char)(c->state[i] >> 8);
        out[i * 4 + 3] = (unsigned char)(c->state[i]);
    }
}

/* ------------------------------------------------------------------ */
/* helpers                                                             */
/* ------------------------------------------------------------------ */
static void to_hex(const unsigned char *in, size_t len, char *out)
{
    static const char digits[] = "0123456789abcdef";
    size_t i;
    for (i = 0; i < len; i++) {
        out[i * 2] = digits[in[i] >> 4];
        out[i * 2 + 1] = digits[in[i] & 15];
    }
    out[len * 2] = '\0';
}

static JSValue js_md5(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    const char *s;
    size_t len = 0;
    unsigned char digest[16];
    char hex[33];
    md5_ctx c;

    (void)this_val;
    if (argc < 1)
        return JS_NewString(ctx, "");
    s = JS_ToCStringLen(ctx, &len, argv[0]);
    if (!s)
        return JS_EXCEPTION;
    md5_init(&c);
    md5_update(&c, (const unsigned char *)s, len);
    md5_final(&c, digest);
    JS_FreeCString(ctx, s);
    to_hex(digest, sizeof(digest), hex);
    return JS_NewString(ctx, hex);
}

static JSValue js_sha1(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    const char *s;
    size_t len = 0;
    unsigned char digest[20];
    char hex[41];
    sha1_ctx c;

    (void)this_val;
    if (argc < 1)
        return JS_NewString(ctx, "");
    s = JS_ToCStringLen(ctx, &len, argv[0]);
    if (!s)
        return JS_EXCEPTION;
    sha1_init(&c);
    sha1_update(&c, (const unsigned char *)s, len);
    sha1_final(&c, digest);
    JS_FreeCString(ctx, s);
    to_hex(digest, sizeof(digest), hex);
    return JS_NewString(ctx, hex);
}

static JSValue js_sha256(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    const char *s;
    size_t len = 0;
    unsigned char digest[32];
    char hex[65];
    sha256_ctx c;

    (void)this_val;
    if (argc < 1)
        return JS_NewString(ctx, "");
    s = JS_ToCStringLen(ctx, &len, argv[0]);
    if (!s)
        return JS_EXCEPTION;
    sha256_init(&c);
    sha256_update(&c, (const unsigned char *)s, len);
    sha256_final(&c, digest);
    JS_FreeCString(ctx, s);
    to_hex(digest, sizeof(digest), hex);
    return JS_NewString(ctx, hex);
}

static void hmac_sha256(const unsigned char *key, size_t keylen,
                        const unsigned char *data, size_t datalen, unsigned char out[32])
{
    unsigned char k[64], ipad[64], opad[64], inner[32];
    sha256_ctx c;
    size_t i;

    memset(k, 0, sizeof(k));
    if (keylen > 64) {
        sha256_init(&c);
        sha256_update(&c, key, keylen);
        sha256_final(&c, k);
    } else {
        memcpy(k, key, keylen);
    }
    for (i = 0; i < 64; i++) {
        ipad[i] = (unsigned char)(k[i] ^ 0x36);
        opad[i] = (unsigned char)(k[i] ^ 0x5c);
    }
    sha256_init(&c);
    sha256_update(&c, ipad, 64);
    sha256_update(&c, data, datalen);
    sha256_final(&c, inner);
    sha256_init(&c);
    sha256_update(&c, opad, 64);
    sha256_update(&c, inner, 32);
    sha256_final(&c, out);
}

/* generic HMAC: algo 0=md5 1=sha1 2=sha256, block size 64 for all three */
static void hmac_generic(int algo, const unsigned char *key, size_t keylen,
                         const unsigned char *data, size_t datalen,
                         unsigned char *out, size_t outlen)
{
    unsigned char k[64], ipad[64], opad[64], inner[32];
    size_t i, dlen = algo == 0 ? 16 : (algo == 1 ? 20 : 32);

    memset(k, 0, sizeof(k));
    if (keylen > 64) {
        if (algo == 0) {
            md5_ctx c; md5_init(&c); md5_update(&c, key, keylen); md5_final(&c, k);
        } else if (algo == 1) {
            sha1_ctx c; sha1_init(&c); sha1_update(&c, key, keylen); sha1_final(&c, k);
        } else {
            sha256_ctx c; sha256_init(&c); sha256_update(&c, key, keylen); sha256_final(&c, k);
        }
    } else {
        memcpy(k, key, keylen);
    }
    for (i = 0; i < 64; i++) {
        ipad[i] = (unsigned char)(k[i] ^ 0x36);
        opad[i] = (unsigned char)(k[i] ^ 0x5c);
    }
    if (algo == 0) {
        md5_ctx c;
        md5_init(&c); md5_update(&c, ipad, 64); md5_update(&c, data, datalen);
        md5_final(&c, inner);
        md5_init(&c); md5_update(&c, opad, 64); md5_update(&c, inner, 16);
        md5_final(&c, out);
    } else if (algo == 1) {
        sha1_ctx c;
        sha1_init(&c); sha1_update(&c, ipad, 64); sha1_update(&c, data, datalen);
        sha1_final(&c, inner);
        sha1_init(&c); sha1_update(&c, opad, 64); sha1_update(&c, inner, 20);
        sha1_final(&c, out);
    } else {
        sha256_ctx c;
        sha256_init(&c); sha256_update(&c, ipad, 64); sha256_update(&c, data, datalen);
        sha256_final(&c, inner);
        sha256_init(&c); sha256_update(&c, opad, 64); sha256_update(&c, inner, 32);
        sha256_final(&c, out);
    }
    (void)outlen;
    (void)dlen;
}

static JSValue hmac_impl(JSContext *ctx, int algo, int argc, JSValueConst *argv)
{
    const char *key, *data;
    size_t klen = 0, dlen = 0;
    unsigned char out[32];
    char hex[65];

    if (argc < 1)
        return JS_NewString(ctx, "");
    key = JS_ToCStringLen(ctx, &klen, argv[0]);
    if (!key)
        return JS_EXCEPTION;
    if (argc >= 2) {
        data = JS_ToCStringLen(ctx, &dlen, argv[1]);
        if (!data) {
            JS_FreeCString(ctx, key);
            return JS_EXCEPTION;
        }
    } else {
        data = "";
        dlen = 0;
    }
    hmac_generic(algo, (const unsigned char *)key, klen,
                 (const unsigned char *)data, dlen, out, sizeof(out));
    if (argc >= 2)
        JS_FreeCString(ctx, data);
    JS_FreeCString(ctx, key);
    to_hex(out, algo == 0 ? 16 : (algo == 1 ? 20 : 32), hex);
    return JS_NewString(ctx, hex);
}

static JSValue js_hmac_md5(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val;
    return hmac_impl(ctx, 0, argc, argv);
}

static JSValue js_hmac_sha1(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    (void)this_val;
    return hmac_impl(ctx, 1, argc, argv);
}

static JSValue js_hmac(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    const char *key, *data;
    size_t klen = 0, dlen = 0;
    unsigned char out[32];
    char hex[65];

    (void)this_val;
    if (argc < 1)
        return JS_NewString(ctx, "");
    key = JS_ToCStringLen(ctx, &klen, argv[0]);
    if (!key)
        return JS_EXCEPTION;
    if (argc >= 2) {
        data = JS_ToCStringLen(ctx, &dlen, argv[1]);
        if (!data) {
            JS_FreeCString(ctx, key);
            return JS_EXCEPTION;
        }
    } else {
        data = "";
        dlen = 0;
    }
    hmac_sha256((const unsigned char *)key, klen, (const unsigned char *)data, dlen, out);
    if (argc >= 2)
        JS_FreeCString(ctx, data);
    JS_FreeCString(ctx, key);
    to_hex(out, sizeof(out), hex);
    return JS_NewString(ctx, hex);
}

/* PBKDF2-HMAC-SHA256 ---------------------------------------------------
   password_hash() needs a real key-stretching function.  Doing the loop in
   JavaScript costs one C call per iteration; here the whole stretch runs in
   C, so a cost that actually hurts an attacker stays fast for the server.
   Returns lowercase hex of "dklen" bytes. */
static JSValue js_pbkdf2_sha256(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    const char *pass = NULL, *salt = NULL;
    size_t plen = 0, slen = 0;
    int32_t iterations = 1000, dklen = 32;
    unsigned char *dk = NULL;
    char *hex = NULL;
    uint32_t block = 1, pos = 0;
    unsigned char u[32], t[32];
    JSValue r;

    (void)this_val;
    if (argc < 2)
        return JS_NULL;
    pass = JS_ToCStringLen(ctx, &plen, argv[0]);
    if (!pass)
        return JS_EXCEPTION;
    salt = JS_ToCStringLen(ctx, &slen, argv[1]);
    if (!salt) {
        JS_FreeCString(ctx, pass);
        return JS_EXCEPTION;
    }
    if (argc >= 3)
        JS_ToInt32(ctx, &iterations, argv[2]);
    if (argc >= 4)
        JS_ToInt32(ctx, &dklen, argv[3]);
    if (iterations < 1)
        iterations = 1;
    if (iterations > (1 << 24))
        iterations = 1 << 24;
    if (dklen < 1)
        dklen = 32;
    if (dklen > 1024)
        dklen = 1024;

    dk = (unsigned char *)malloc((size_t)dklen);
    hex = (char *)malloc((size_t)dklen * 2 + 1);
    if (!dk || !hex) {
        free(dk);
        free(hex);
        JS_FreeCString(ctx, salt);
        JS_FreeCString(ctx, pass);
        return JS_ThrowOutOfMemory(ctx);
    }
    while (pos < (uint32_t)dklen) {
        unsigned char blk[4];
        unsigned char *msg;
        int i, j;
        size_t mlen = slen + 4;

        blk[0] = (unsigned char)(block >> 24);
        blk[1] = (unsigned char)(block >> 16);
        blk[2] = (unsigned char)(block >> 8);
        blk[3] = (unsigned char)block;
        msg = (unsigned char *)malloc(mlen ? mlen : 1);
        if (!msg) {
            free(dk);
            free(hex);
            JS_FreeCString(ctx, salt);
            JS_FreeCString(ctx, pass);
            return JS_ThrowOutOfMemory(ctx);
        }
        if (slen)
            memcpy(msg, salt, slen);
        memcpy(msg + slen, blk, 4);
        hmac_sha256((const unsigned char *)pass, plen, msg, mlen, u);
        free(msg);
        memcpy(t, u, 32);
        for (i = 1; i < iterations; i++) {
            hmac_sha256((const unsigned char *)pass, plen, u, 32, u);
            for (j = 0; j < 32; j++)
                t[j] ^= u[j];
        }
        for (j = 0; j < 32 && pos < (uint32_t)dklen; j++)
            dk[pos++] = t[j];
        block++;
    }
    for (pos = 0; pos < (uint32_t)dklen; pos++)
        snprintf(hex + pos * 2, 3, "%02x", dk[pos]);
    hex[dklen * 2] = '\0';
    free(dk);
    JS_FreeCString(ctx, salt);
    JS_FreeCString(ctx, pass);
    r = JS_NewStringLen(ctx, hex, (size_t)dklen * 2);
    free(hex);
    return r;
}

/* base64 ------------------------------------------------------------- */
static const char b64tab[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static JSValue js_b64_encode(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    const char *s;
    size_t len = 0, i;
    jhp_buf b;
    JSValue out;

    (void)this_val;
    if (argc < 1)
        return JS_NewString(ctx, "");
    s = JS_ToCStringLen(ctx, &len, argv[0]);
    if (!s)
        return JS_EXCEPTION;
    jhp_buf_init(&b);
    for (i = 0; i + 2 < len; i += 3) {
        unsigned v = ((unsigned char)s[i] << 16) | ((unsigned char)s[i + 1] << 8) |
                     (unsigned char)s[i + 2];
        char o[4];
        o[0] = b64tab[(v >> 18) & 63];
        o[1] = b64tab[(v >> 12) & 63];
        o[2] = b64tab[(v >> 6) & 63];
        o[3] = b64tab[v & 63];
        jhp_buf_append(&b, o, 4);
    }
    if (i < len) {
        unsigned v = (unsigned char)s[i] << 16;
        char o[4];
        if (i + 1 < len)
            v |= (unsigned char)s[i + 1] << 8;
        o[0] = b64tab[(v >> 18) & 63];
        o[1] = b64tab[(v >> 12) & 63];
        o[2] = (i + 1 < len) ? b64tab[(v >> 6) & 63] : '=';
        o[3] = '=';
        jhp_buf_append(&b, o, 4);
    }
    JS_FreeCString(ctx, s);
    out = JS_NewStringLen(ctx, b.data ? b.data : "", b.len);
    jhp_buf_free(&b);
    return out;
}

static int b64val(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static JSValue js_b64_decode(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    const char *s;
    size_t len = 0, i;
    jhp_buf b;
    unsigned acc = 0;
    int bits = 0;
    JSValue out;

    (void)this_val;
    if (argc < 1)
        return JS_NewString(ctx, "");
    s = JS_ToCStringLen(ctx, &len, argv[0]);
    if (!s)
        return JS_EXCEPTION;
    jhp_buf_init(&b);
    for (i = 0; i < len; i++) {
        int v;
        if (s[i] == '=')
            break;
        if (s[i] == '\n' || s[i] == '\r' || s[i] == ' ' || s[i] == '\t')
            continue;
        v = b64val(s[i]);
        if (v < 0)
            continue;
        acc = (acc << 6) | (unsigned)v;
        bits += 6;
        if (bits >= 8) {
            char c;
            bits -= 8;
            c = (char)((acc >> bits) & 0xff);
            jhp_buf_append(&b, &c, 1);
        }
    }
    JS_FreeCString(ctx, s);
    out = JS_NewStringLen(ctx, b.data ? b.data : "", b.len);
    jhp_buf_free(&b);
    return out;
}

/* crc32 --------------------------------------------------------------- */
static JSValue js_crc32(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    static uint32_t table[256];
    static int init = 0;
    const char *s;
    size_t len = 0, i;
    uint32_t crc = 0xffffffffu;

    (void)this_val;
    if (!init) {
        uint32_t n, k;
        for (n = 0; n < 256; n++) {
            uint32_t c = n;
            for (k = 0; k < 8; k++)
                c = (c & 1) ? (0xedb88320u ^ (c >> 1)) : (c >> 1);
            table[n] = c;
        }
        init = 1;
    }
    if (argc < 1)
        return JS_NewInt32(ctx, 0);
    s = JS_ToCStringLen(ctx, &len, argv[0]);
    if (!s)
        return JS_EXCEPTION;
    for (i = 0; i < len; i++)
        crc = table[(crc ^ (unsigned char)s[i]) & 0xff] ^ (crc >> 8);
    JS_FreeCString(ctx, s);
    return JS_NewInt64(ctx, (int64_t)(crc ^ 0xffffffffu));
}


/* ------------------------------------------------------------------ */
/* SHA-512                                                             */
/* ------------------------------------------------------------------ */
typedef struct {
    uint64_t state[8];
    uint64_t count;
    unsigned char buffer[128];
} sha512_ctx;

#define ROTR64(x, n) (((x) >> (n)) | ((x) << (64 - (n))))

static const uint64_t sha512_k[80] = {
    0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL,
    0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL,
    0xd807aa98a3030242ULL, 0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
    0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL,
    0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
    0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
    0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL,
    0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL, 0x06ca6351e003826fULL, 0x142929670a0e6e70ULL,
    0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
    0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
    0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL,
    0xd192e819d6ef5218ULL, 0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
    0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL,
    0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL,
    0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
    0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL,
    0xca273eceea26619cULL, 0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL,
    0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
    0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL,
    0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL};

static void sha512_transform(uint64_t state[8], const unsigned char block[128])
{
    uint64_t w[80], a, b, c, d, e, f, g, h;
    int i;

    for (i = 0; i < 16; i++) {
        w[i] = ((uint64_t)block[i * 8] << 56) | ((uint64_t)block[i * 8 + 1] << 48) |
               ((uint64_t)block[i * 8 + 2] << 40) | ((uint64_t)block[i * 8 + 3] << 32) |
               ((uint64_t)block[i * 8 + 4] << 24) | ((uint64_t)block[i * 8 + 5] << 16) |
               ((uint64_t)block[i * 8 + 6] << 8) | (uint64_t)block[i * 8 + 7];
    }
    for (i = 16; i < 80; i++) {
        uint64_t s0 = ROTR64(w[i - 15], 1) ^ ROTR64(w[i - 15], 8) ^ (w[i - 15] >> 7);
        uint64_t s1 = ROTR64(w[i - 2], 19) ^ ROTR64(w[i - 2], 61) ^ (w[i - 2] >> 6);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = state[0]; b = state[1]; c = state[2]; d = state[3];
    e = state[4]; f = state[5]; g = state[6]; h = state[7];
    for (i = 0; i < 80; i++) {
        uint64_t S1 = ROTR64(e, 14) ^ ROTR64(e, 18) ^ ROTR64(e, 41);
        uint64_t ch = (e & f) ^ (~e & g);
        uint64_t t1 = h + S1 + ch + sha512_k[i] + w[i];
        uint64_t S0 = ROTR64(a, 28) ^ ROTR64(a, 34) ^ ROTR64(a, 39);
        uint64_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint64_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
    state[4] += e; state[5] += f; state[6] += g; state[7] += h;
}

static void sha512_init(sha512_ctx *c)
{
    c->count = 0;
    c->state[0] = 0x6a09e667f3bcc908ULL; c->state[1] = 0xbb67ae8584caa73bULL;
    c->state[2] = 0x3c6ef372fe94f82bULL; c->state[3] = 0xa54ff53a5f1d36f1ULL;
    c->state[4] = 0x510e527fade682d1ULL; c->state[5] = 0x9b05688c2b3e6c1fULL;
    c->state[6] = 0x1f83d9abfb41bd6bULL; c->state[7] = 0x5be0cd19137e2179ULL;
}

static void sha512_update(sha512_ctx *c, const unsigned char *data, size_t len)
{
    size_t idx = (size_t)(c->count & 127), i;
    c->count += len;
    for (i = 0; i < len; i++) {
        c->buffer[idx++] = data[i];
        if (idx == 128) {
            sha512_transform(c->state, c->buffer);
            idx = 0;
        }
    }
}

static void sha512_final(sha512_ctx *c, unsigned char out[64])
{
    unsigned char pad[144];
    size_t idx = (size_t)(c->count & 127);
    uint64_t bits = c->count * 8;
    size_t padlen = idx < 112 ? 112 - idx : 240 - idx;
    int i;

    memset(pad, 0, sizeof(pad));
    pad[0] = 0x80;
    /* the 128-bit length field: high 64 bits stay zero for any real input */
    for (i = 0; i < 8; i++)
        pad[padlen + 8 + (size_t)i] = (unsigned char)(bits >> (56 - 8 * i));
    sha512_update(c, pad, padlen + 16);
    for (i = 0; i < 8; i++) {
        out[i * 8] = (unsigned char)(c->state[i] >> 56);
        out[i * 8 + 1] = (unsigned char)(c->state[i] >> 48);
        out[i * 8 + 2] = (unsigned char)(c->state[i] >> 40);
        out[i * 8 + 3] = (unsigned char)(c->state[i] >> 32);
        out[i * 8 + 4] = (unsigned char)(c->state[i] >> 24);
        out[i * 8 + 5] = (unsigned char)(c->state[i] >> 16);
        out[i * 8 + 6] = (unsigned char)(c->state[i] >> 8);
        out[i * 8 + 7] = (unsigned char)(c->state[i]);
    }
}

/* ------------------------------------------------------------------ */
/* crypt(): md5-crypt ($1$), sha256-crypt ($5$), sha512-crypt ($6$)     */
/* ------------------------------------------------------------------ */
typedef struct {
    int kind;                                /* 0=md5 1=sha256 2=sha512 */
    union {
        md5_ctx    m;
        sha256_ctx s2;
        sha512_ctx s5;
    } u;
} dig_ctx;

static size_t dig_len(int kind)
{
    return kind == 0 ? 16 : (kind == 1 ? 32 : 64);
}

static void dig_init(dig_ctx *d, int kind)
{
    d->kind = kind;
    if (kind == 0)
        md5_init(&d->u.m);
    else if (kind == 1)
        sha256_init(&d->u.s2);
    else
        sha512_init(&d->u.s5);
}

static void dig_update(dig_ctx *d, const void *p, size_t n)
{
    if (!n)
        return;
    if (d->kind == 0)
        md5_update(&d->u.m, (const unsigned char *)p, n);
    else if (d->kind == 1)
        sha256_update(&d->u.s2, (const unsigned char *)p, n);
    else
        sha512_update(&d->u.s5, (const unsigned char *)p, n);
}

static void dig_final(dig_ctx *d, unsigned char *out)
{
    unsigned char tmp[64];

    if (d->kind == 0)
        md5_final(&d->u.m, tmp);
    else if (d->kind == 1)
        sha256_final(&d->u.s2, tmp);
    else
        sha512_final(&d->u.s5, tmp);
    memcpy(out, tmp, dig_len(d->kind));
}

static const char crypt_b64[] =
    "./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";

static void crypt_to64(char **out, unsigned int v, int n)
{
    while (n-- > 0) {
        *(*out)++ = crypt_b64[v & 0x3f];
        v >>= 6;
    }
}

/* w = (first << 16) | (second << 8) | third, emitted least-significant 6 bits
   first - the order md5-crypt and sha-crypt both use. */
static void crypt_to24(char **out, unsigned char b0, unsigned char b1, unsigned char b2, int n)
{
    unsigned int w = ((unsigned int)b0 << 16) | ((unsigned int)b1 << 8) | (unsigned int)b2;
    crypt_to64(out, w, n);
}

/* $1$ - FreeBSD md5crypt (1000 rounds) */
static void md5_crypt(const char *pw, size_t pwlen, const char *salt, size_t saltlen, char *out)
{
    unsigned char alt[16];
    dig_ctx c, c1;
    char *p = out;
    size_t pl, i;

    dig_init(&c, 0);
    dig_update(&c, pw, pwlen);
    dig_update(&c, "$1$", 3);
    dig_update(&c, salt, saltlen);

    /* MD5(pw, salt, pw), appended in 16-byte slices */
    dig_init(&c1, 0);
    dig_update(&c1, pw, pwlen);
    dig_update(&c1, salt, saltlen);
    dig_update(&c1, pw, pwlen);
    dig_final(&c1, alt);
    for (pl = pwlen; pl > 0; pl = (pl > 16 ? pl - 16 : 0))
        dig_update(&c, alt, pl > 16 ? 16 : pl);

    /* ... and one byte from the (now zeroed) digest per key bit */
    memset(alt, 0, sizeof(alt));
    for (i = pwlen; i != 0; i >>= 1) {
        if (i & 1)
            dig_update(&c, alt, 1);
        else
            dig_update(&c, pw, 1);
    }
    dig_final(&c, alt);

    for (i = 0; i < 1000; i++) {
        dig_init(&c1, 0);
        if (i & 1)
            dig_update(&c1, pw, pwlen);
        else
            dig_update(&c1, alt, 16);
        if (i % 3)
            dig_update(&c1, salt, saltlen);
        if (i % 7)
            dig_update(&c1, pw, pwlen);
        if (i & 1)
            dig_update(&c1, alt, 16);
        else
            dig_update(&c1, pw, pwlen);
        dig_final(&c1, alt);
    }

    memcpy(p, "$1$", 3);
    p += 3;
    memcpy(p, salt, saltlen);
    p += saltlen;
    *p++ = '$';
    crypt_to24(&p, alt[0], alt[6], alt[12], 4);
    crypt_to24(&p, alt[1], alt[7], alt[13], 4);
    crypt_to24(&p, alt[2], alt[8], alt[14], 4);
    crypt_to24(&p, alt[3], alt[9], alt[15], 4);
    crypt_to24(&p, alt[4], alt[10], alt[5], 4);
    crypt_to64(&p, alt[11], 2);
    *p = '\0';
}

/* $5$ (sha256) and $6$ (sha512) - one core, two permutations */
static const unsigned char sha256_perm[10][3] = {
    {0, 10, 20}, {21, 1, 11}, {12, 22, 2}, {3, 13, 23}, {24, 4, 14},
    {15, 25, 5}, {6, 16, 26}, {27, 7, 17}, {18, 28, 8}, {9, 19, 29}};
static const unsigned char sha512_perm[21][3] = {
    {0, 21, 42},  {22, 43, 1},  {44, 2, 23},  {3, 24, 45},  {25, 46, 4},
    {47, 5, 26},  {6, 27, 48},  {28, 49, 7},  {50, 8, 29},  {9, 30, 51},
    {31, 52, 10}, {53, 11, 32}, {12, 33, 54}, {34, 55, 13}, {56, 14, 35},
    {15, 36, 57}, {37, 58, 16}, {59, 17, 38}, {18, 39, 60}, {40, 61, 19},
    {62, 20, 41}};
static void sha_crypt(int kind, const char *pw, size_t pwlen, const char *salt,
                      size_t saltlen, unsigned long rounds, int explicit_rounds, char *out)
{
    unsigned char alt[64], temp[64];
    unsigned char *p_bytes, *s_bytes;
    dig_ctx c;
    size_t dlen = dig_len(kind), cnt, i;
    char *p = out;

    p_bytes = (unsigned char *)malloc(pwlen ? pwlen : 1);
    s_bytes = (unsigned char *)malloc(saltlen ? saltlen : 1);
    if (!p_bytes || !s_bytes) {
        free(p_bytes);
        free(s_bytes);
        *out = '\0';
        return;
    }

    dig_init(&c, kind);
    dig_update(&c, pw, pwlen);
    dig_update(&c, salt, saltlen);
    dig_update(&c, pw, pwlen);
    dig_final(&c, alt);

    /* A = H(key, salt, B-slices, key-bit loop); note that unlike md5-crypt the
       key is not repeated here - that is what glibc/PHP do. */
    dig_init(&c, kind);
    dig_update(&c, pw, pwlen);
    dig_update(&c, salt, saltlen);
    for (cnt = pwlen; cnt > dlen; cnt -= dlen)
        dig_update(&c, alt, dlen);
    dig_update(&c, alt, cnt);
    for (cnt = pwlen; cnt > 0; cnt >>= 1) {
        if ((cnt & 1) != 0)
            dig_update(&c, alt, dlen);
        else
            dig_update(&c, pw, pwlen);
    }
    dig_final(&c, alt);

    /* P: the password repeated len(password) times, hashed, then stretched */
    dig_init(&c, kind);
    for (cnt = 0; cnt < pwlen; cnt++)
        dig_update(&c, pw, pwlen);
    dig_final(&c, temp);
    for (i = 0; i < pwlen; i++)
        p_bytes[i] = temp[i % dlen];

    /* S: the salt repeated 16 + alt[0] times, hashed, then stretched */
    dig_init(&c, kind);
    for (cnt = 0; cnt < 16 + alt[0]; cnt++)
        dig_update(&c, salt, saltlen);
    dig_final(&c, temp);
    for (i = 0; i < saltlen; i++)
        s_bytes[i] = temp[i % dlen];

    for (cnt = 0; cnt < rounds; cnt++) {
        dig_init(&c, kind);
        if ((cnt & 1) != 0)
            dig_update(&c, p_bytes, pwlen);
        else
            dig_update(&c, alt, dlen);
        if (cnt % 3 != 0)
            dig_update(&c, s_bytes, saltlen);
        if (cnt % 7 != 0)
            dig_update(&c, p_bytes, pwlen);
        if ((cnt & 1) != 0)
            dig_update(&c, alt, dlen);
        else
            dig_update(&c, p_bytes, pwlen);
        dig_final(&c, alt);
    }

    *p++ = '$';
    *p++ = kind == 1 ? '5' : '6';
    *p++ = '$';
    if (explicit_rounds) {
        char rb[32];
        int n = 0, k;
        unsigned long r = rounds;
        char tmp[32];
        while (r) { tmp[n++] = (char)('0' + (r % 10)); r /= 10; }
        for (k = 0; k < n; k++) rb[k] = tmp[n - 1 - k];
        rb[n] = '\0';
        p += sprintf(p, "rounds=%s$", rb);
    }
    memcpy(p, salt, saltlen);
    p += saltlen;
    *p++ = '$';
    if (kind == 1) {
        int idx;
        for (idx = 0; idx < 10; idx++)
            crypt_to24(&p, alt[sha256_perm[idx][0]], alt[sha256_perm[idx][1]],
                       alt[sha256_perm[idx][2]], 4);
        crypt_to24(&p, 0, alt[31], alt[30], 3);
    } else {
        int idx;
        for (idx = 0; idx < 21; idx++)
            crypt_to24(&p, alt[sha512_perm[idx][0]], alt[sha512_perm[idx][1]],
                       alt[sha512_perm[idx][2]], 4);
        crypt_to24(&p, 0, 0, alt[63], 2);
    }
    *p = '\0';
    free(p_bytes);
    free(s_bytes);
}

static const char *cstr_arg(JSContext *ctx, int argc, JSValueConst *argv, int idx, size_t *len)
{
    if (idx >= argc || !len)
        return NULL;
    *len = 0;
    return JS_ToCStringLen(ctx, len, argv[idx]);
}

static JSValue js_crypt(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    size_t pwlen = 0, saltlen = 0;
    const char *pw = cstr_arg(ctx, argc, argv, 0, &pwlen);
    const char *salt = argc >= 2 ? cstr_arg(ctx, argc, argv, 1, &saltlen) : NULL;
    char out[256];
    JSValue r;

    (void)this_val;
    out[0] = '\0';
    /* Only the modular formats are offered: PHP's bare two-character DES salt
       and bcrypt/argon salts return "*0" (documented in docs/COMPAT.md). */
    if (pw && salt && saltlen >= 3 && salt[0] == '$' && salt[2] == '$') {
        if (salt[1] == '1') {
            size_t sl = 0;
            const char *sp = salt + 3;
            while (sl < 8 && sp[sl] && sp[sl] != '$')
                sl++;
            if (sl > 0)
                md5_crypt(pw, pwlen, sp, sl, out);
        } else if (salt[1] == '5' || salt[1] == '6') {
            int kind = salt[1] == '5' ? 1 : 2;
            const char *sp = salt + 3;
            unsigned long rounds = 5000;
            int explicit_rounds = 0;
            size_t sl = 0;
            if (strncmp(sp, "rounds=", 7) == 0) {
                const char *q = sp + 7;
                unsigned long v = 0;
                while (*q >= '0' && *q <= '9') {
                    v = v * 10 + (unsigned long)(*q - '0');
                    q++;
                }
                if (*q != '$')
                    v = 0;
                if (v > 0) {
                    if (v < 1000)
                        v = 1000;
                    if (v > 999999999UL)
                        v = 999999999UL;
                    rounds = v;
                    explicit_rounds = 1;
                    sp = q + 1;
                }
            }
            while (sl < 16 && sp[sl] && sp[sl] != '$')
                sl++;
            if (sl > 0)
                sha_crypt(kind, pw, pwlen, sp, sl, rounds, explicit_rounds, out);
        }
    }
    if (pw)
        JS_FreeCString(ctx, pw);
    if (salt)
        JS_FreeCString(ctx, salt);
    if (!out[0])
        return JS_NewString(ctx, "*0");
    r = JS_NewString(ctx, out);
    return r;
}

static JSValue js_sha512(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    const char *s;
    size_t len = 0;
    unsigned char digest[64];
    char hex[129];
    sha512_ctx c;

    (void)this_val;
    if (argc < 1)
        return JS_NewString(ctx, "");
    s = JS_ToCStringLen(ctx, &len, argv[0]);
    if (!s)
        return JS_EXCEPTION;
    sha512_init(&c);
    sha512_update(&c, (const unsigned char *)s, len);
    sha512_final(&c, digest);
    JS_FreeCString(ctx, s);
    to_hex(digest, sizeof(digest), hex);
    return JS_NewString(ctx, hex);
}

int jhp_install_hash(JSContext *ctx)
{
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue o = JS_GetPropertyStr(ctx, global, "__jhp");

    JS_SetPropertyStr(ctx, o, "md5", JS_NewCFunction(ctx, js_md5, "md5", 1));
    JS_SetPropertyStr(ctx, o, "sha1", JS_NewCFunction(ctx, js_sha1, "sha1", 1));
    JS_SetPropertyStr(ctx, o, "sha256", JS_NewCFunction(ctx, js_sha256, "sha256", 1));
    JS_SetPropertyStr(ctx, o, "hmacSha256", JS_NewCFunction(ctx, js_hmac, "hmacSha256", 2));
    JS_SetPropertyStr(ctx, o, "hmacMd5", JS_NewCFunction(ctx, js_hmac_md5, "hmacMd5", 2));
    JS_SetPropertyStr(ctx, o, "hmacSha1", JS_NewCFunction(ctx, js_hmac_sha1, "hmacSha1", 2));
    JS_SetPropertyStr(ctx, o, "base64Encode", JS_NewCFunction(ctx, js_b64_encode, "base64Encode", 1));
    JS_SetPropertyStr(ctx, o, "base64Decode", JS_NewCFunction(ctx, js_b64_decode, "base64Decode", 1));
    JS_SetPropertyStr(ctx, o, "crc32", JS_NewCFunction(ctx, js_crc32, "crc32", 1));
    JS_SetPropertyStr(ctx, o, "pbkdf2Sha256",
                      JS_NewCFunction(ctx, js_pbkdf2_sha256, "pbkdf2Sha256", 4));
    JS_SetPropertyStr(ctx, o, "sha512", JS_NewCFunction(ctx, js_sha512, "sha512", 1));
    JS_SetPropertyStr(ctx, o, "crypt", JS_NewCFunction(ctx, js_crypt, "crypt", 2));
    JS_FreeValue(ctx, o);
    JS_FreeValue(ctx, global);
    return 0;
}
