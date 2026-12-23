/*
 * jhp_apache.c - Apache 2.4 handler module (jhp8apache2_4.dll).
 *
 * httpd.conf:
 *   LoadModule jhp8_module "C:/jhp/jhp8apache2_4.dll"
 *   AddType application/x-httpd-jhp .jhp
 *   <FilesMatch "\.jhp$">
 *       SetHandler application/x-httpd-jhp
 *   </FilesMatch>
 */
#include "httpd.h"
#include "http_config.h"
#include "http_core.h"
#include "http_log.h"
#include "http_protocol.h"
#include "http_request.h"
#include "ap_config.h"
#include "apr_strings.h"
#include "apr_tables.h"

#include "jhp.h"

typedef struct {
    request_rec *r;
    int          started;
} ap_ctx;

static size_t ap_sapi_write(void *ud, const char *buf, size_t len)
{
    ap_ctx *c = (ap_ctx *)ud;
    if (!c->started) {
        c->started = 1;
        ap_set_content_type(c->r, c->r->content_type ? c->r->content_type : "text/html");
    }
    return (size_t)ap_rwrite(buf, (int)len, c->r);
}

static int ap_sapi_header(void *ud, const char *name, const char *value)
{
    ap_ctx *c = (ap_ctx *)ud;
    if (!strcasecmp(name, "Content-Type"))
        ap_set_content_type(c->r, value);
    else if (!strcasecmp(name, "Set-Cookie"))
        apr_table_add(c->r->headers_out, name, value);   /* one per cookie */
    else
        apr_table_set(c->r->headers_out, name, value);
    return 1;
}

static int ap_sapi_status(void *ud, int code)
{
    ap_ctx *c = (ap_ctx *)ud;
    c->r->status = code;
    return 1;
}

static int ap_sapi_flush(void *ud)
{
    ap_ctx *c = (ap_ctx *)ud;
    ap_rflush(c->r);
    return 1;
}

static void import_request(jhp_request *jr, request_rec *r)
{
    char buf[64];
    const apr_array_header_t *h;
    int i;

    jhp_request_set_env(jr, "SCRIPT_FILENAME", r->filename ? r->filename : "");
    jhp_request_set_env(jr, "SCRIPT_NAME", r->uri ? r->uri : "");
    jhp_request_set_env(jr, "REQUEST_METHOD", r->method ? r->method : "GET");
    jhp_request_set_env(jr, "QUERY_STRING", r->args ? r->args : "");
    jhp_request_set_env(jr, "REQUEST_URI", r->unparsed_uri ? r->unparsed_uri : "");
    {
        /* request_rec has no document_root member: ask the core module */
        const char *docroot = ap_document_root(r);
        jhp_request_set_env(jr, "DOCUMENT_ROOT", docroot ? docroot : "");
    }
    jhp_request_set_env(jr, "SERVER_NAME",
                        r->server && r->server->server_hostname ? r->server->server_hostname : "");
    snprintf(buf, sizeof(buf), "%d", r->server ? r->server->port : 80);
    jhp_request_set_env(jr, "SERVER_PORT", buf);
    jhp_request_set_env(jr, "SERVER_PROTOCOL", r->protocol ? r->protocol : "HTTP/1.1");
    jhp_request_set_env(jr, "REMOTE_ADDR",
                        r->useragent_ip ? r->useragent_ip : "");
    jhp_request_set_env(jr, "REMOTE_PORT", "0");
    jhp_request_set_env(jr, "GATEWAY_INTERFACE", "CGI/1.1");
    if (r->content_type)
        jhp_request_set_env(jr, "CONTENT_TYPE", r->content_type);
    if (r->clength > 0) {
        snprintf(buf, sizeof(buf), "%ld", (long)r->clength);
        jhp_request_set_env(jr, "CONTENT_LENGTH", buf);
    }
    if (r->headers_in) {
        h = apr_table_elts(r->headers_in);
        for (i = 0; i < h->nelts; i++) {
            const apr_table_entry_t *e = &((const apr_table_entry_t *)h->elts)[i];
            char name[256];
            size_t k, n = 0;
            if (!e->key || !e->val)
                continue;
            name[n++] = 'H';
            name[n++] = 'T';
            name[n++] = 'T';
            name[n++] = 'P';
            name[n++] = '_';
            for (k = 0; e->key[k] && n < sizeof(name) - 1; k++) {
                char ch = e->key[k];
                if (ch == '-')
                    ch = '_';
                else if (ch >= 'a' && ch <= 'z')
                    ch = (char)(ch - 'a' + 'A');
                name[n++] = ch;
            }
            name[n] = '\0';
            jhp_request_set_env(jr, name, e->val);
        }
    }
}

static int jhp_handler(request_rec *r)
{
    ap_ctx ctx;
    jhp_request *jr;
    jhp_sapi sapi;
    const char *ext;
    int rc;

    if (r->handler) {
        if (strcmp(r->handler, "application/x-httpd-jhp") != 0 &&
            strcmp(r->handler, "jhp-script") != 0)
            return DECLINED;
    } else {
        ext = strrchr(r->filename ? r->filename : "", '.');
        if (!ext || strcasecmp(ext, ".jhp") != 0)
            return DECLINED;
        r->handler = "application/x-httpd-jhp";
    }

    if (r->method_number == M_OPTIONS || r->method_number == M_TRACE)
        return DECLINED;
    if (!r->filename || !*r->filename)
        return HTTP_NOT_FOUND;

    memset(&sapi, 0, sizeof(sapi));
    sapi.name = "apache2handler";
    sapi.write = ap_sapi_write;
    sapi.header = ap_sapi_header;
    sapi.status = ap_sapi_status;
    sapi.flush = ap_sapi_flush;
    ctx.r = r;
    ctx.started = 0;
    sapi.ud = &ctx;
    r->status = HTTP_OK;

    jr = jhp_request_begin(&sapi);
    if (!jr)
        return HTTP_INTERNAL_SERVER_ERROR;
    import_request(jr, r);

    /* request body: Apaches needs the client block set up before reading */
    if (r->method_number == M_POST || r->method_number == M_PUT || r->clength > 0) {
        int setup = ap_setup_client_block(r, REQUEST_CHUNKED_ERROR);
        if (setup == OK && ap_should_client_block(r)) {
        char *body = NULL;
        long total = 0;
        const long max_body = 64L * 1024 * 1024;
        char chunk[8192];
        long n;
        while ((n = ap_get_client_block(r, chunk, sizeof(chunk))) > 0) {
            if (total + n > max_body)
                break;
            {
                char *nb = (char *)realloc(body, (size_t)(total + n + 1));
                if (!nb) {
                    free(body);
                    body = NULL;
                    break;
                }
                body = nb;
            }
            memcpy(body + total, chunk, (size_t)n);
            total += n;
        }
        if (body) {
            jhp_request_set_body(jr, body, (size_t)total);
            free(body);
        }
        }
    }

    rc = jhp_request_execute(jr, r->filename);
    if (rc != 0)
        ap_log_rerror(APLOG_MARK, APLOG_ERR, 0, r, "jhp: %s",
                      jhp_request_error(jr) ? jhp_request_error(jr) : "execution failed");
    if (!ctx.started)
        ap_set_content_type(r, r->content_type ? r->content_type : "text/html");
    jhp_request_end(jr);
    return r->status ? r->status : OK;
}

/* JHPIniPath C:/jhp/jhp.ini - load a specific configuration file */
static const char *jhp_cmd_ini(cmd_parms *cmd, void *cfg, const char *arg)
{
    (void)cfg;
    (void)cmd;
    jhp_startup(arg);        /* idempotent: keeps whatever was loaded first */
    return NULL;
}

static const command_rec jhp_cmds[] = {
    AP_INIT_TAKE1("JHPIniPath", jhp_cmd_ini, NULL, RSRC_CONF,
                  "path of the jhp.ini configuration file"),
    { NULL }
};

static void jhp_register_hooks(apr_pool_t *p)
{
    (void)p;
    jhp_startup(NULL);       /* JHPIniPath may already have started us */
    ap_hook_handler(jhp_handler, NULL, NULL, APR_HOOK_MIDDLE);
}

module AP_MODULE_DECLARE_DATA jhp8_module = {
    STANDARD20_MODULE_STUFF,
    NULL,
    NULL,
    NULL,
    NULL,
    jhp_cmds,
    jhp_register_hooks
};
