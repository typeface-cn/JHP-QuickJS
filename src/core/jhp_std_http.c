/*
 * jhp_std_http.c - multipart/form-data parsing and small HTTP helpers.
 * Parsed fields/files are returned as flat pair-lists; the prelude turns them
 * into $_POST / $_FILES (including PHP style array keys like a[b][]).
 */
#include "jhp_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#ifndef _WIN32
#  include <sys/stat.h>        /* chmod() for owner-only upload temp files */
#  include <fcntl.h>
#  include <unistd.h>
#  include <errno.h>
#endif

static jhp_request *req_of(JSContext *ctx)
{
    return (jhp_request *)JS_GetContextOpaque(ctx);
}

static const char *mem_find(const char *hay, size_t hlen, const char *needle, size_t nlen)
{
    size_t i;
    if (nlen == 0 || hlen < nlen)
        return NULL;
    for (i = 0; i + nlen <= hlen; i++) {
        if (hay[i] == needle[0] && memcmp(hay + i, needle, nlen) == 0)
            return hay + i;
    }
    return NULL;
}

static char *extract_boundary(const char *ctype)
{
    const char *p = strstr(ctype, "boundary=");
    const char *start, *end;
    char *b;

    if (!p)
        return NULL;
    p += 9;
    if (*p == '"') {
        p++;
        start = p;
        while (*p && *p != '"')
            p++;
        end = p;
    } else {
        start = p;
        while (*p && *p != ';' && *p != ' ' && *p != '\r' && *p != '\n')
            p++;
        end = p;
    }
    if (end <= start)
        return NULL;
    b = jhp_strndup(start, (size_t)(end - start));
    return b;
}

/* pull "name" / "filename" / content-type out of a part's headers */
static void parse_part_headers(const char *hdrs, size_t hlen, char **name,
                              char **filename, char **ctype)
{
    char *copy = jhp_strndup(hdrs, hlen);
    char *line, *next;

    *name = NULL;
    *filename = NULL;
    *ctype = NULL;
    if (!copy)
        return;
    line = copy;
    while (line && *line) {
        next = strstr(line, "\r\n");
        if (next) {
            *next = '\0';
            next += (next[1] == '\n') ? 2 : 1;
        }
        if (!strncasecmp(line, "Content-Disposition:", 20)) {
            char *p = line;
            /* find a real "name=" token: the one in "filename=" must not match */
            while ((p = strstr(p, "name=\"")) != NULL) {
                if (p == line || !(isalnum((unsigned char)p[-1]) || p[-1] == '_'))
                    break;
                p += 5;
            }
            if (p) {
                char *q;
                p += 6;
                q = strchr(p, '"');
                if (q)
                    *name = jhp_strndup(p, (size_t)(q - p));
            }
            p = strstr(line, "filename=\"");
            if (p) {
                char *q;
                p += 10;
                q = strchr(p, '"');
                if (q)
                    *filename = jhp_strndup(p, (size_t)(q - p));
            }
        } else if (!strncasecmp(line, "Content-Type:", 13)) {
            char *p = line + 13;
            while (*p == ' ')
                p++;
            *ctype = jhp_xstrdup(p);
        }
        line = next;
    }
    free(copy);
}

static char *save_upload(jhp_request *r, const char *data, size_t len, const char *orig_name)
{
    char name[600];
    char rnd[33];
    int i;
    const char *tdir = jhp_temp_dir();
    unsigned char raw[8];
    static const char digits[] = "0123456789abcdef";

    (void)orig_name;
    if (!jhp_random_bytes(raw, sizeof(raw)))
        return NULL;
    for (i = 0; i < 8; i++) {
        rnd[i * 2] = digits[raw[i] >> 4];
        rnd[i * 2 + 1] = digits[raw[i] & 15];
    }
    rnd[16] = '\0';
    snprintf(name, sizeof(name), "%s%sjhp-upload-%s", tdir,
             (tdir[0] && tdir[strlen(tdir) - 1] != '/' && tdir[strlen(tdir) - 1] != '\\')
                 ? JHP_PATH_SEP_STR
                 : "",
             rnd);
#ifndef _WIN32
    /* create owner-only from the start: fopen() + chmod() leaves a window
       where the uploaded body is world-readable */
    {
        int fd = open(name, O_WRONLY | O_CREAT | O_EXCL, 0600);
        size_t off = 0;
        if (fd < 0)
            return NULL;
        while (off < len) {
            ssize_t w = write(fd, data + off, len - off);
            if (w < 0) {
                if (errno == EINTR)
                    continue;
                break;
            }
            if (w == 0)
                break;
            off += (size_t)w;
        }
        if (close(fd) != 0 || off != len) {
            unlink(name);
            return NULL;
        }
    }
#else
    if (jhp_write_file(name, data, len) != 0)
        return NULL;
    (void)chmod(name, 0600);
#endif
    jhp_request_note_upload(r, name);
    return jhp_xstrdup(name);
}

JSValue jhp_parse_multipart(JSContext *ctx, jhp_request *r, const char *ctype)
{
    JSValue result = JS_NewObject(ctx);
    JSValue fields = JS_NewArray(ctx);
    JSValue files = JS_NewArray(ctx);
    uint32_t fcount = 0, filecount = 0;
    char *boundary = extract_boundary(ctype);
    char *delim = NULL;
    size_t dlen = 0;
    const char *p, *end;

    JS_SetPropertyStr(ctx, result, "fields", fields);
    JS_SetPropertyStr(ctx, result, "files", files);
    if (!boundary || !r->body || r->body_len == 0) {
        free(boundary);
        return result;
    }
    dlen = strlen(boundary) + 4;
    delim = (char *)malloc(dlen + 1);
    if (!delim) {
        free(boundary);
        return result;
    }
    snprintf(delim, dlen + 1, "\r\n--%s", boundary);
    free(boundary);

    p = r->body;
    end = r->body + r->body_len;
    {
        const char *first = mem_find(p, (size_t)(end - p), delim + 2, dlen - 2);
        if (!first) {
            free(delim);
            return result;
        }
        p = first + (dlen - 2);
    }
    while (p < end) {
        const char *hdr_end, *body_start, *body_end;
        char *name = NULL, *filename = NULL, *part_ctype = NULL;

        if (p + 1 < end && p[0] == '-' && p[1] == '-')
            break; /* closing delimiter */
        while (p < end && (*p == '\r' || *p == '\n'))
            p++;
        hdr_end = mem_find(p, (size_t)(end - p), "\r\n\r\n", 4);
        if (!hdr_end)
            break;
        parse_part_headers(p, (size_t)(hdr_end - p), &name, &filename, &part_ctype);
        body_start = hdr_end + 4;
        body_end = mem_find(body_start, (size_t)(end - body_start), delim, dlen);
        if (!body_end)
            body_end = end;

        if (name) {
            if (filename && *filename) {
                char *tmp = save_upload(r, body_start, (size_t)(body_end - body_start), filename);
                JSValue f = JS_NewObject(ctx);
                JSValue pair = JS_NewArray(ctx);
                JS_SetPropertyStr(ctx, f, "name", JS_NewString(ctx, filename));
                JS_SetPropertyStr(ctx, f, "type",
                                  JS_NewString(ctx, part_ctype ? part_ctype : "application/octet-stream"));
                JS_SetPropertyStr(ctx, f, "tmp_name", JS_NewString(ctx, tmp ? tmp : ""));
                JS_SetPropertyStr(ctx, f, "size",
                                  JS_NewInt64(ctx, (int64_t)(body_end - body_start)));
                JS_SetPropertyStr(ctx, f, "error", JS_NewInt32(ctx, tmp ? 0 : 1));
                JS_SetPropertyUint32(ctx, pair, 0, JS_NewString(ctx, name));
                JS_SetPropertyUint32(ctx, pair, 1, f);
                JS_SetPropertyUint32(ctx, files, filecount++, pair);
                free(tmp);
            } else {
                JSValue pair = JS_NewArray(ctx);
                JS_SetPropertyUint32(ctx, pair, 0, JS_NewString(ctx, name));
                JS_SetPropertyUint32(ctx, pair, 1,
                                     JS_NewStringLen(ctx, body_start, (size_t)(body_end - body_start)));
                JS_SetPropertyUint32(ctx, fields, fcount++, pair);
            }
        }
        free(name);
        free(filename);
        free(part_ctype);
        if (body_end >= end)
            break;
        p = body_end + dlen;
    }
    free(delim);
    return result;
}

static JSValue js_status_text(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    int32_t code = 200;
    const char *text;
    (void)this_val;
    if (argc >= 1)
        JS_ToInt32(ctx, &code, argv[0]);
    switch (code) {
    case 200: text = "OK"; break;
    case 201: text = "Created"; break;
    case 204: text = "No Content"; break;
    case 301: text = "Moved Permanently"; break;
    case 302: text = "Found"; break;
    case 303: text = "See Other"; break;
    case 304: text = "Not Modified"; break;
    case 307: text = "Temporary Redirect"; break;
    case 308: text = "Permanent Redirect"; break;
    case 400: text = "Bad Request"; break;
    case 401: text = "Unauthorized"; break;
    case 403: text = "Forbidden"; break;
    case 404: text = "Not Found"; break;
    case 405: text = "Method Not Allowed"; break;
    case 413: text = "Payload Too Large"; break;
    case 500: text = "Internal Server Error"; break;
    case 501: text = "Not Implemented"; break;
    case 502: text = "Bad Gateway"; break;
    case 503: text = "Service Unavailable"; break;
    case 504: text = "Gateway Timeout"; break;
    default:  text = "OK"; break;
    }
    return JS_NewString(ctx, text);
}

static JSValue js_remote_addr(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    jhp_request *r = req_of(ctx);
    const char *v;
    (void)this_val; (void)argc; (void)argv;
    v = r ? jhp_table_get(&r->env, "REMOTE_ADDR") : NULL;
    return JS_NewString(ctx, v ? v : "");
}

int jhp_install_http(JSContext *ctx, jhp_request *r)
{
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue o = JS_GetPropertyStr(ctx, global, "__jhp");
    (void)r;

    JS_SetPropertyStr(ctx, o, "statusText", JS_NewCFunction(ctx, js_status_text, "statusText", 1));
    JS_SetPropertyStr(ctx, o, "remoteAddr", JS_NewCFunction(ctx, js_remote_addr, "remoteAddr", 0));
    JS_FreeValue(ctx, o);
    JS_FreeValue(ctx, global);
    return 0;
}
