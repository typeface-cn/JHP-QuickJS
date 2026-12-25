/* jhp_util.h - small portability helpers */
#ifndef JHP_UTIL_H
#define JHP_UTIL_H

#include <stddef.h>
#include <stdint.h>

#include "jhp_export.h"

#ifdef _WIN32
#  define JHP_PATH_SEP '\\'
#  define JHP_PATH_SEP_STR "\\"
#else
#  define JHP_PATH_SEP '/'
#  define JHP_PATH_SEP_STR "/"
#endif

JHP_API char       *jhp_xstrdup(const char *s);
char       *jhp_strndup(const char *s, size_t n);
char       *jhp_strlower_dup(const char *s);

JHP_API char       *jhp_read_file(const char *path, size_t *out_len);
JHP_API int         jhp_write_file(const char *path, const char *data, size_t len);
/* same as jhp_write_file(), but the file is created with "mode" (0600 for
   session files) and the mode is forced with fchmod so a 022 umask cannot
   widen it: the file never exists with looser permissions */
JHP_API int         jhp_write_file_mode(const char *path, const char *data, size_t len, int mode);
int         jhp_path_exists(const char *path);
JHP_API int         jhp_path_is_dir(const char *path);
int         jhp_path_is_file(const char *path);
int64_t     jhp_file_mtime(const char *path);
int         jhp_mkdir_p(const char *path);
int         jhp_unlink(const char *path);
int         jhp_rmdir(const char *path);

JHP_API char       *jhp_path_join(const char *a, const char *b);
char       *jhp_path_dirname(const char *path);
const char *jhp_path_basename(const char *path);
const char *jhp_path_ext(const char *path);       /* includes leading dot */
JHP_API int         jhp_path_is_abs(const char *path);
char       *jhp_path_normalize(const char *path);
JHP_API char       *jhp_temp_dir(void);

JHP_API int64_t     jhp_now_ms(void);
int64_t     jhp_monotonic_ms(void);
void        jhp_sleep_ms(int64_t ms);
JHP_API int  jhp_getpid(void);
/* OS CSPRNG: 1 on success, 0 when no entropy source works (no rand() fallback) */
JHP_API int  jhp_random_bytes(unsigned char *buf, size_t len);

int         jhp_utf8_strlen(const char *s, size_t len);
/* decode one utf8 codepoint, returns bytes consumed (>=1) */
int         jhp_utf8_decode(const char *s, size_t len, uint32_t *cp);

#endif
