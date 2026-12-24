/* jhp_phphost.h - optional host for PHP's own extension DLLs
 *
 * JHP keeps its own standard library in JavaScript, but PECL / bundled PHP
 * extensions (php_openssl.dll, php_zip.dll, php_intl.dll, ...) are compiled
 * against the Zend API and import every symbol from php8ts.dll.  Re-implementing
 * that ABI would break with every PHP release, so instead this module loads the
 * *official* PHP runtime DLL (php8ts.dll from a php-8.x-Win32-vsXX-x64 build) and
 * uses it purely as an extension host: PHP starts up with a private "jhp" SAPI,
 * the extensions listed by the user are loaded through their normal `extension=`
 * ini lines, and JavaScript calls them through a small eval bridge.
 *
 * Nothing here is required for JHP to run: without a PHP runtime the module
 * reports "inactive" and every call fails cleanly.
 */
#ifndef JHP_PHPHOST_H
#define JHP_PHPHOST_H

#include <stddef.h>
#include "jhp_export.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Start (or restart) the host.
 *   dir  - directory that contains php8ts.dll (the official Windows build root)
 *   exts - comma separated extension DLL names, e.g. "openssl,zip,intl";
 *          NULL or "" loads none (the engine's built-in modules stay available)
 *   err  - buffer for a human readable reason when the call fails
 * Returns 0 on success, -1 on failure (see err). */
JHP_API int         jhp_phphost_start(const char *dir, const char *exts,
                                      char *err, size_t errlen);
JHP_API void        jhp_phphost_stop(void);
/* 1 when a PHP runtime is loaded and a request has been served at least once */
JHP_API int         jhp_phphost_active(void);
/* PHP_VERSION of the loaded runtime, "" when inactive */
JHP_API const char *jhp_phphost_version(void);
/* last failure reason, "" when none */
JHP_API const char *jhp_phphost_error(void);

/* Run PHP source and return its output (malloc'd, caller frees).
 * Returns NULL on failure with jhp_phphost_error() describing it. */
JHP_API char       *jhp_phphost_eval(const char *code);

/* Call one PHP function with a JSON array of arguments.
 * Returns malloc'd JSON: {"ok":true,"result":...} or {"ok":false,"error":"..."}.
 * Returns NULL only when the host is not running. */
JHP_API char       *jhp_phphost_call(const char *fn, const char *json_args);

/* JSON array of the extension names the host reports loaded */
JHP_API char       *jhp_phphost_extensions(void);

#ifdef __cplusplus
}
#endif

#endif /* JHP_PHPHOST_H */
