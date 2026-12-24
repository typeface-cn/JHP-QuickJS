/*
 * jhp_phpext.h - load real PHP extension binaries directly (no php8ts.dll).
 *
 * The extension was built against php-src headers and imports the Zend API by
 * name; JHP exports that API itself, so the file can simply be dlopen'd.  This
 * header is the C surface; the JavaScript side (__jhp.phpExt*) lives in
 * src/core/jhp_std_phpext.c and the prelude.
 */
#ifndef JHP_PHPEXT_H
#define JHP_PHPEXT_H

#include <stddef.h>
#include "jhp_export.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Load one extension.  `root` is the directory holding the binaries (the
 * ext\ folder of an official PHP build on Windows, or a directory of .so files
 * on POSIX); `name` may be "openssl", "php_openssl" or a full file name.
 * Returns 0 on success, -1 on failure with the reason in `err`. */
JHP_API int jhp_phpext_load(const char *root, const char *name, char *err, size_t errlen);

/* Call an exported function.  Arguments and result use the JSON envelope
 * {"t":"s|n|d|b|z|r|a","v":...}; the return value is a malloc'd JSON object
 * {"ok":true,"result":{...},"output":"..."} or {"ok":false,"error":"..."}.
 * The caller owns the returned string. */
JHP_API char *jhp_phpext_call(const char *fname, const char *args_json);

/* {"loaded":N,"modules":[{"name":..,"version":..,"functions":N}]} (malloc'd) */
JHP_API char *jhp_phpext_info(void);

/* Number of loaded extensions; the last failure reason. */
JHP_API int         jhp_phpext_count(void);
JHP_API const char *jhp_phpext_error(void);

/* Run module shutdown hooks and unload everything. */
int  jhp_phpext_function_total(void);
const char *jhp_phpext_function_name_at(int index);
struct _zval_struct;
int  jhp_phpext_call_zvals(const char *fname, int argc, struct _zval_struct *argv,
                           struct _zval_struct *retval, char *err, size_t errlen);
int  jhp_phpext_install_globals(void *ctx);
void jhp_phpext_shutdown(void);

/* Load a comma/semicolon separated list of extension names from `dir`. */
JHP_API int jhp_phpext_load_list(const char *dir, const char *list);

/* One-shot startup driven by the ini (jhp.php_ext.dir / jhp.php_ext.ext). */
JHP_API int jhp_phpext_boot(void);

/* same logging sink the Zend layer uses (warning/notice text) */
JHP_API void jhp_zext_log(const char *level, const char *fmt, ...);

#ifdef __cplusplus
}
#endif

#endif /* JHP_PHPEXT_H */
