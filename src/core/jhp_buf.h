/* jhp_buf.h - growable byte buffer used all over the runtime */
#ifndef JHP_BUF_H
#define JHP_BUF_H

#include <stddef.h>

#include "jhp_export.h"

typedef struct {
    char  *data;
    size_t len;
    size_t cap;
    int    failed;
} jhp_buf;

JHP_API void  jhp_buf_init(jhp_buf *b);
JHP_API void  jhp_buf_free(jhp_buf *b);
JHP_API int   jhp_buf_reserve(jhp_buf *b, size_t extra);
JHP_API int   jhp_buf_append(jhp_buf *b, const void *data, size_t len);
JHP_API int   jhp_buf_appends(jhp_buf *b, const char *s);
JHP_API int   jhp_buf_appendc(jhp_buf *b, char c);
JHP_API int   jhp_buf_printf(jhp_buf *b, const char *fmt, ...);
JHP_API char *jhp_buf_steal(jhp_buf *b, size_t *len);
JHP_API void  jhp_buf_reset(jhp_buf *b);

#endif
