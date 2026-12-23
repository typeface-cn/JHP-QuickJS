/*
 * embed_threads.c - exercises the libjhp threading contract.
 *
 * Several worker threads call jhp_engine_new() at the same time (so start-up
 * has to be a one-time, race-free operation), then run requests and release
 * their engine.  Built as a ctest so a regression in the TLS runtime handling
 * or in the start-up CAS is caught on every build.
 */
#include "libjhp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  include <windows.h>
#  define THREAD_RET DWORD WINAPI
typedef HANDLE thread_t;
static thread_t thread_start(LPTHREAD_START_ROUTINE fn, void *arg)
{
    return CreateThread(NULL, 0, fn, arg, 0, NULL);
}
static void thread_join(thread_t t)
{
    WaitForSingleObject(t, INFINITE);
    CloseHandle(t);
}
#else
#  include <pthread.h>
#  define THREAD_RET void *
typedef pthread_t thread_t;
static thread_t thread_start(void *(*fn)(void *), void *arg)
{
    pthread_t t;
    if (pthread_create(&t, NULL, fn, arg) != 0) {
        fprintf(stderr, "pthread_create failed\n");
        exit(2);
    }
    return t;
}
static void thread_join(thread_t t)
{
    pthread_join(t, NULL);
}
#endif

#define WORKERS 4
#define REQUESTS 5

typedef struct {
    const char *script;
    const char *root;
    int         failures;
} worker_arg;

static THREAD_RET worker(void *ud)
{
    worker_arg *w = (worker_arg *)ud;
    char options[2048], request[4096], err[256];
    jhp_engine *engine;
    int i;

    snprintf(options, sizeof(options), "{\"root\":\"%s\"}", w->root);
    engine = jhp_engine_new(options, err, sizeof(err));
    if (!engine) {
        fprintf(stderr, "engine_new: %s\n", err);
        w->failures++;
        return 0;
    }
    for (i = 0; i < REQUESTS; i++) {
        jhp_result r;
        snprintf(request, sizeof(request),
                 "{\"method\":\"GET\",\"uri\":\"/thread.jhp\","
                 "\"scriptFilename\":\"%s\",\"headers\":{},\"body\":\"\"}",
                 w->script);
        if (jhp_engine_exec(engine, request, &r) != 0) {
            fprintf(stderr, "exec: %s\n", r.error ? r.error : "(no message)");
            w->failures++;
        } else if (!r.body || !strstr(r.body, "\"status\":200") ||
                   !strstr(r.body, "dGhyZWFkIE9L")) {   /* "thread OK" */
            fprintf(stderr, "bad envelope: %s\n", r.body ? r.body : "(null)");
            w->failures++;
        }
        jhp_result_free(&r);
    }
    jhp_engine_free(engine);
    return 0;
}

int main(int argc, char **argv)
{
    worker_arg args[WORKERS];
    thread_t threads[WORKERS];
    int i, failures = 0;

    if (argc < 3) {
        fprintf(stderr, "usage: %s <script.jhp> <root>\n", argv[0]);
        return 2;
    }
    for (i = 0; i < WORKERS; i++) {
        args[i].script = argv[1];
        args[i].root = argv[2];
        args[i].failures = 0;
    }
    for (i = 0; i < WORKERS; i++)
        threads[i] = thread_start(worker, &args[i]);
    for (i = 0; i < WORKERS; i++)
        thread_join(threads[i]);
    for (i = 0; i < WORKERS; i++)
        failures += args[i].failures;

    if (failures) {
        fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    printf("threads OK (%d workers x %d requests)\n", WORKERS, REQUESTS);
    return 0;
}
