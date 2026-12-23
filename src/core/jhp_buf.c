#include "jhp_buf.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void jhp_buf_init(jhp_buf *b)
{
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
    b->failed = 0;
}

void jhp_buf_free(jhp_buf *b)
{
    free(b->data);
    jhp_buf_init(b);
}

void jhp_buf_reset(jhp_buf *b)
{
    b->len = 0;
}

int jhp_buf_reserve(jhp_buf *b, size_t extra)
{
    size_t need, cap;
    char *p;

    if (b->failed)
        return -1;
    need = b->len + extra + 1;
    if (need <= b->cap)
        return 0;
    cap = b->cap ? b->cap : 128;
    while (cap < need) {
        if (cap > (size_t)-1 / 2) {
            b->failed = 1;
            return -1;
        }
        cap *= 2;
    }
    p = (char *)realloc(b->data, cap);
    if (!p) {
        b->failed = 1;
        return -1;
    }
    b->data = p;
    b->cap = cap;
    return 0;
}

int jhp_buf_append(jhp_buf *b, const void *data, size_t len)
{
    if (len == 0)
        return 0;
    if (jhp_buf_reserve(b, len) != 0)
        return -1;
    memcpy(b->data + b->len, data, len);
    b->len += len;
    b->data[b->len] = '\0';
    return 0;
}

int jhp_buf_appends(jhp_buf *b, const char *s)
{
    if (!s)
        return 0;
    return jhp_buf_append(b, s, strlen(s));
}

int jhp_buf_appendc(jhp_buf *b, char c)
{
    return jhp_buf_append(b, &c, 1);
}

int jhp_buf_printf(jhp_buf *b, const char *fmt, ...)
{
    va_list ap, ap2;
    int n, ok;

    va_start(ap, fmt);
    va_copy(ap2, ap);
    n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0) {
        va_end(ap2);
        return -1;
    }
    if (jhp_buf_reserve(b, (size_t)n) != 0) {
        va_end(ap2);
        return -1;
    }
    ok = vsnprintf(b->data + b->len, (size_t)n + 1, fmt, ap2);
    va_end(ap2);
    if (ok < 0)
        return -1;
    b->len += (size_t)ok;
    return 0;
}

char *jhp_buf_steal(jhp_buf *b, size_t *len)
{
    char *p = b->data;
    if (!p) {
        p = (char *)malloc(1);
        if (p)
            p[0] = '\0';
    }
    if (len)
        *len = b->len;
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
    return p;
}
