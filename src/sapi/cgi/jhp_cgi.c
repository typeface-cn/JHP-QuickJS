/*
 * jhp_cgi.c - CGI SAPI (jhp-cgi.exe).
 *
 * Used by Apache mod_cgi / any web server that speaks CGI.  "jhp-cgi -f file"
 * also runs a single request from the current environment, which is handy for
 * tests.
 */
#include "jhp.h"
#include "jhp_buf.h"
#include "jhp_util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  include <io.h>
#  include <fcntl.h>
#else
#  include <unistd.h>
#endif

typedef struct {
    int      status;
    int      headers_done;
    jhp_buf  headers;
} cgi_ctx;

static int file_exists(const char *path)
{
    FILE *f;
    if (!path || !*path)
        return 0;
    f = fopen(path, "rb");
    if (!f)
        return 0;
    fclose(f);
    return 1;
}

static char *dup_str(const char *s)
{
#ifdef _WIN32
    return _strdup(s);
#else
    return strdup(s);
#endif
}

static const char *reason_for(int code)
{
    switch (code) {
    case 200: return "OK";
    case 201: return "Created";
    case 204: return "No Content";
    case 301: return "Moved Permanently";
    case 302: return "Found";
    case 304: return "Not Modified";
    case 307: return "Temporary Redirect";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 413: return "Request Entity Too Large";
    case 414: return "Request URI Too Long";
    case 431: return "Request Header Fields Too Large";
    case 501: return "Not Implemented";
    case 500: return "Internal Server Error";
    case 502: return "Bad Gateway";
    case 503: return "Service Unavailable";
    case 504: return "Gateway Timeout";
    default:  return "OK";
    }
}

static void emit_headers(cgi_ctx *c)
{
    if (c->headers_done)
        return;
    c->headers_done = 1;
    /* "Status:" is only needed for a non-200 answer; nginx and Apache both
       understand it, but 200 responses stay closer to the CGI spec */
    if (c->status != 200)
        printf("Status: %d %s\r\n", c->status, reason_for(c->status));
    if (c->headers.data)
        fwrite(c->headers.data, 1, c->headers.len, stdout);
    printf("\r\n");
}

static size_t cgi_write(void *ud, const char *buf, size_t len)
{
    cgi_ctx *c = (cgi_ctx *)ud;
    emit_headers(c);
    return fwrite(buf, 1, len, stdout);
}

static int cgi_header(void *ud, const char *name, const char *value)
{
    cgi_ctx *c = (cgi_ctx *)ud;
    if (c->headers_done)
        return 0;
    {
        char line[2048];
        size_t l, need;
        char *p;
        snprintf(line, sizeof(line), "%s: %s\r\n", name, value);
        l = strlen(line);
        need = c->headers.len + l;
        p = (char *)realloc(c->headers.data, need + 1);
        if (!p)
            return 0;
        c->headers.data = p;
        memcpy(p + c->headers.len, line, l);
        c->headers.len = need;
        p[need] = '\0';
    }
    return 1;
}

static int cgi_status(void *ud, int code)
{
    cgi_ctx *c = (cgi_ctx *)ud;
    if (c->headers_done)
        return 0;
    c->status = code;
    return 1;
}

static int cgi_flush(void *ud)
{
    cgi_ctx *c = (cgi_ctx *)ud;
    emit_headers(c);
    fflush(stdout);
    return 0;
}

/* 0 = nothing to read, 1 = body stored, 413 = larger than jhp.post_max_size */
static int read_stdin_body(jhp_request *r)
{
    size_t total = 0, got, left;
    char *body = NULL;
    const char *cl = jhp_request_env(r, "CONTENT_LENGTH");
    long long limit = jhp_ini_get_size("jhp.post_max_size", 64LL * 1024 * 1024);

    if (cl && *cl)
        total = (size_t)strtoull(cl, NULL, 10);
    if (total == 0)
        return 0;
    if (limit > 0 && total > (size_t)limit) {
        /* drain so the caller sees a complete request, then refuse it: the
           body used to be silently truncated and executed */
        char sink[8192];
        left = total;
        while (left) {
            size_t want = left > sizeof(sink) ? sizeof(sink) : left;
            if (fread(sink, 1, want, stdin) != want)
                break;
            left -= want;
        }
        return 413;
    }
    body = (char *)malloc(total);
    if (!body)
        return 0;
    got = fread(body, 1, total, stdin);
    jhp_request_set_body(r, body, got);
    free(body);
    return 1;
}

static void import_environment(jhp_request *r)
{
    jhp_request_import_environ(r);
    if (!jhp_request_env(r, "REQUEST_METHOD"))
        jhp_request_set_env(r, "REQUEST_METHOD", "GET");
    if (!jhp_request_env(r, "GATEWAY_INTERFACE"))
        jhp_request_set_env(r, "GATEWAY_INTERFACE", "CGI/1.1");
}

int main(int argc, char **argv)
{
    cgi_ctx ctx;
    jhp_request *r;
    char *file = NULL;      /* owned, freed at the end */
    int i, rc;

#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    memset(&ctx, 0, sizeof(ctx));
    ctx.status = 200;

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-f") && i + 1 < argc) {
            free(file);
            file = dup_str(argv[++i]);
        } else if (!strcmp(argv[i], "-v")) {
            printf("JHP %s (cgi)\n", jhp_version());
            return 0;
        } else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
            printf("Usage: jhp-cgi [-f <file>]\n"
                   "As a CGI binary it reads SCRIPT_FILENAME from the environment.\n");
            return 0;
        } else if (argv[i][0] != '-') {
            free(file);
            file = dup_str(argv[i]);
        }
    }

    {
        jhp_sapi sapi;
        memset(&sapi, 0, sizeof(sapi));
        sapi.name = "cgi";
        sapi.write = cgi_write;
        sapi.header = cgi_header;
        sapi.status = cgi_status;
        sapi.flush = cgi_flush;
        sapi.ud = &ctx;

        jhp_startup(NULL);
        r = jhp_request_begin(&sapi);
        if (!r) {
            printf("Status: 500 Internal Server Error\r\n\r\n");
            return 1;
        }
        import_environment(r);
        if (!file) {
            const char *env_file = jhp_request_env(r, "SCRIPT_FILENAME");
            if (env_file && *env_file)
                file = dup_str(env_file);   /* env storage may move */
        }
        if (!file || !*file) {
            printf("Status: 404 Not Found\r\nContent-Type: text/plain\r\n\r\n"
                   "No SCRIPT_FILENAME provided.\n");
            jhp_request_end(r);
            jhp_shutdown();
            return 0;
        }
        jhp_request_set_env(r, "SCRIPT_FILENAME", file);
        /* jhp.doc_root: report it as DOCUMENT_ROOT when the web server did not,
           and use it as the base for a relative SCRIPT_FILENAME */
        {
            const char *dr = jhp_ini_get("jhp.doc_root", "");
            if (dr && *dr) {
                const char *have = jhp_request_env(r, "DOCUMENT_ROOT");
                if (!have || !*have)
                    jhp_request_set_env(r, "DOCUMENT_ROOT", dr);
                if (!(file[0] == '/' || file[0] == '\\') && !file_exists(file)) {
                    char joined[2048];
                    snprintf(joined, sizeof(joined), "%s%c%s", dr, JHP_PATH_SEP, file);
                    if (file_exists(joined)) {
                        char *nfile = dup_str(joined);
                        if (nfile) {
                            free(file);
                            file = nfile;
                            jhp_request_set_env(r, "SCRIPT_FILENAME", file);
                        }
                    }
                }
            }
        }
        if (read_stdin_body(r) == 413) {
            char msg[160];
            int n;
            cgi_status(&ctx, 413);
            cgi_header(&ctx, "Content-Type", "text/plain; charset=UTF-8");
            n = snprintf(msg, sizeof(msg),
                         "POST Content-Length exceeds jhp.post_max_size (%s)\n",
                         jhp_ini_get("jhp.post_max_size", "64M"));
            if (n > 0)
                cgi_write(&ctx, msg, (size_t)n);
            cgi_flush(&ctx);
            jhp_request_end(r);
            free(file);
            free(ctx.headers.data);
            jhp_shutdown();
            return 0;
        }
        rc = jhp_request_execute(r, file);
        if (rc != 0 && jhp_request_error(r))
            fprintf(stderr, "jhp-cgi: %s\n", jhp_request_error(r));
        jhp_request_end(r);
        free(file);
    }
    free(ctx.headers.data);
    jhp_shutdown();
    return 0;
}
