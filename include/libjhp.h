/*
 * libjhp.h - the embedding ABI of the JHP runtime.
 *
 * A host process (FrankenJHP, Apache, a test harness) loads libjhp.dll /
 * libjhp.so / libjhp.dylib with dlopen()/LoadLibrary(), creates one engine per
 * worker thread and executes one request per call. No child process, no
 * FastCGI: the templates run inside the host, on QuickJS, the same way
 * FrankenPHP runs PHP inside Caddy.
 *
 * Threading contract:
 *   - An engine is created on a worker thread and used from that same thread
 *     (the JHP runtime keeps one QuickJS runtime per thread). FrankenJHP pins
 *     each worker with runtime.LockOSThread(), which satisfies this.
 *   - Engines are independent; nothing is shared except the global compile
 *     cache and the APCu shared segment, both of which are lock protected.
 *
 * Request/response contract:
 *   - Every string crossing this boundary is UTF-8.
 *   - The request body travels as base64 inside the JSON request.
 *   - On success jhp_result.body holds a JSON envelope
 *         {"status":200,"headers":"Name: value\r\n","body":"<base64>"}
 *     so binary output survives.
 *
 * Lifecycle contract:
 *   - jhp_engine_new() once per worker, jhp_engine_exec() per request,
 *     jhp_engine_free() when the worker retires.
 *   - Never unload this library (FreeLibrary/dlclose). QuickJS and the
 *     extension modules register state that outlives the unmap.
 */

#ifndef LIBJHP_H
#define LIBJHP_H

#include <stddef.h>

/*
 * The ABI has to stay visible in a -fvisibility=hidden build and be exported
 * explicitly on Windows, where a plain function in a DLL is not exported.
 * Define JHP_EMBED_BUILD when compiling the library itself.
 */
#if defined(_WIN32) || defined(__CYGWIN__)
#  ifdef JHP_EMBED_BUILD
#    define JHP_EMBED_API __declspec(dllexport)
#  else
#    define JHP_EMBED_API __declspec(dllimport)
#  endif
#elif defined(__GNUC__) || defined(__clang__)
#  define JHP_EMBED_API __attribute__((visibility("default")))
#else
#  define JHP_EMBED_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

/** Opaque per-worker engine. */
typedef struct jhp_engine jhp_engine;

/** One HTTP response. Free with jhp_result_free(). */
typedef struct jhp_result {
    int    status;      /**< HTTP status code, 0 when the call failed. */
    char  *headers;     /**< "Name: value\r\n" lines, NUL terminated. */
    size_t headers_len; /**< Length of `headers` in bytes. */
    char  *body;        /**< JSON envelope, NUL terminated (see above). */
    size_t body_len;    /**< Length of `body` in bytes. */
    char  *error;       /**< Error message, NULL on success. */
} jhp_result;

/**
 * Creates one engine on the calling thread.
 *
 * @param options_json `{"root": "/srv/site", "ini": "/etc/jhp.ini",
 *                       "values": {"display_errors": "1"}}`.  `root` becomes
 *                       DOCUMENT_ROOT and the base for relative scripts; `ini`
 *                       is loaded once per process (the first engine wins);
 *                       `values` are ini overrides applied before the first
 *                       runtime is created.  `appRoot` is where the host keeps
 *                       `ext/` (it fills in `extension_dir` and, when `root` is
 *                       empty, `root`); `bundle` is accepted and ignored - this
 *                       runtime needs no JavaScript bundle.
 * @param err Buffer receiving a message when NULL is returned.
 * @param err_size Capacity of `err`.
 * @return The engine, or NULL on failure.
 */
JHP_EMBED_API jhp_engine *jhp_engine_new(const char *options_json, char *err, size_t err_size);

/**
 * Executes one request on the calling thread.
 *
 * @param engine Engine created by jhp_engine_new().
 * @param request_json `{"method","uri","query","scriptFilename","scriptName",
 *                       "pathInfo","headers":{...},"body":<base64>,
 *                       "protocol","serverName","serverPort","remoteAddr",
 *                       "https","serverSoftware"}`.
 * @param out Receives the response; see jhp_result_free().
 * @return 0 on success, non-zero when `out->error` is set.
 */
JHP_EMBED_API int jhp_engine_exec(jhp_engine *engine, const char *request_json,
                                  jhp_result *out);

/** Releases the strings owned by a result. */
JHP_EMBED_API void jhp_result_free(jhp_result *result);

/** Releases the engine and the calling thread's QuickJS runtime. */
JHP_EMBED_API void jhp_engine_free(jhp_engine *engine);

/** Version of the embedded engine, e.g. "JHP 0.9.10 (QuickJS)". */
JHP_EMBED_API const char *jhp_engine_version(void);

/** 1 when the engine finished start-up, 0 otherwise. */
JHP_EMBED_API int jhp_engine_ready(jhp_engine *engine);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* LIBJHP_H */
