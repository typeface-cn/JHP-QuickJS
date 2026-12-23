/*
 * embed_host.c - a minimal FrankenJHP-style host for the libjhp ABI.
 *
 *   embed_host <script.jhp> [root]
 *
 * Creates one engine, sends one POST request, checks the JSON envelope, then
 * asks for a missing script to exercise the error path.  ctest runs this so the
 * ABI (and, on Windows, linking against libjhp.lib) is checked on every build.
 */
#include "libjhp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* JSON string escaping for the paths, which may contain \ on Windows */
static void json_escape(const char *in, char *out, size_t cap)
{
    size_t n = 0, i;
    for (i = 0; in[i] && n + 2 < cap; i++) {
        if (in[i] == '\\' || in[i] == '"') {
            out[n++] = '\\';
            out[n++] = in[i];
        } else {
            out[n++] = in[i];
        }
    }
    out[n] = '\0';
}

int main(int argc, char **argv)
{
    char err[512];
    char script[2048], root_json[1024], options[4096], request[8192];
    const char *root = argc > 2 ? argv[2] : ".";
    jhp_engine *engine;
    jhp_result result;
    int rc;

    if (argc < 2) {
        fprintf(stderr, "usage: %s <script.jhp> [root]\n", argv[0]);
        return 2;
    }
    json_escape(argv[1], script, sizeof(script));
    json_escape(root, root_json, sizeof(root_json));

    snprintf(options, sizeof(options),
             "{\"root\":\"%s\",\"values\":{\"date.timezone\":\"Asia/Tokyo\"}}", root_json);
    engine = jhp_engine_new(options, err, sizeof(err));
    if (!engine) {
        fprintf(stderr, "jhp_engine_new failed: %s\n", err);
        return 1;
    }
    printf("version=%s ready=%d\n", jhp_engine_version(), jhp_engine_ready(engine));

    /* body "name=abc" is base64 bmFtZT1hYmM= */
    snprintf(request, sizeof(request),
             "{\"method\":\"POST\",\"uri\":\"/hello.jhp\","
             "\"query\":\"\",\"scriptFilename\":\"%s\","
             "\"scriptName\":\"/hello.jhp\",\"pathInfo\":\"\","
             "\"headers\":{\"Content-Type\":\"application/x-www-form-urlencoded\","
             "\"X-Embed\":\"1\"},\"body\":\"bmFtZT1hYmM=\","
             "\"protocol\":\"HTTP/1.1\",\"serverName\":\"localhost\","
             "\"serverPort\":8080,\"remoteAddr\":\"127.0.0.1\",\"https\":false,"
             "\"serverSoftware\":\"embed_host\"}",
             script);

    rc = jhp_engine_exec(engine, request, &result);
    if (rc != 0) {
        fprintf(stderr, "jhp_engine_exec failed: %s\n",
                result.error ? result.error : "(no message)");
        jhp_result_free(&result);
        jhp_engine_free(engine);
        return 1;
    }
    printf("status=%d headers_len=%zu body=%s\n", result.status, result.headers_len,
           result.body ? result.body : "(null)");
    /* "embed OK\n" in base64: ZW1iZWQgT0sK */
    if (!result.body || !strstr(result.body, "\"status\":200") ||
        !strstr(result.body, "ZW1iZWQgT0s")) {
        fprintf(stderr, "unexpected envelope\n");
        jhp_result_free(&result);
        jhp_engine_free(engine);
        return 1;
    }
    jhp_result_free(&result);

    /* error path: a script that does not exist must report an error */
    snprintf(request, sizeof(request),
             "{\"method\":\"GET\",\"uri\":\"/missing.jhp\","
             "\"scriptFilename\":\"/definitely/not/here.jhp\",\"headers\":{},\"body\":\"\"}");
    rc = jhp_engine_exec(engine, request, &result);
    if (rc == 0 || !result.error) {
        fprintf(stderr, "missing script did not fail\n");
        jhp_result_free(&result);
        jhp_engine_free(engine);
        return 1;
    }
    printf("error path OK\n");
    jhp_result_free(&result);

    jhp_engine_free(engine);
    return 0;
}
