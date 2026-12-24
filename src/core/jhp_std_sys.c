/*
 * jhp_std_sys.c - system level primitives behind PHP's stat(), access(),
 * chmod(), popen() and friends, wrapped by the prelude into stat() /
 * fileperms() / is_writable() / exec() / shell_exec() / sys_getloadavg().
 *
 * Thin on purpose: no policy, no caching.  Permission questions go to the OS
 * so a template sees exactly what the server process sees.
 */
#include "jhp_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#  include <windows.h>
#  include <direct.h>
#  include <io.h>
#  include <process.h>
#  include <sys/stat.h>
#  include <sys/types.h>
#  include <sys/utime.h>
#  define JHP_POPEN   _popen
#  define JHP_PCLOSE  _pclose
#  define JHP_ACCESS  _access
#  define JHP_CHMOD   _chmod
#  define JHP_UTIME   _utime
#  define JHP_FILENO  _fileno
#  define JHP_FSTAT   _fstat64
typedef struct _stat64  jhp_stat_t;
typedef struct _utimbuf jhp_utimbuf;
#  define JHP_STAT(p, b)  _stat64((p), (b))
#  define JHP_LSTAT(p, b) _stat64((p), (b))
#  ifndef S_ISDIR
#    define S_ISDIR(m) (((m) & _S_IFMT) == _S_IFDIR)
#  endif
#  ifndef S_ISREG
#    define S_ISREG(m) (((m) & _S_IFMT) == _S_IFREG)
#  endif
#else
#  include <fcntl.h>
#  include <sys/stat.h>
#  include <sys/statvfs.h>
#  include <sys/types.h>
#  include <sys/wait.h>
#  include <unistd.h>
#  include <utime.h>
#  define JHP_POPEN   popen
#  define JHP_PCLOSE  pclose
#  define JHP_ACCESS  access
#  define JHP_CHMOD   chmod
#  define JHP_UTIME   utime
#  define JHP_FILENO  fileno
#  define JHP_FSTAT   fstat
typedef struct stat     jhp_stat_t;
typedef struct utimbuf  jhp_utimbuf;
#  define JHP_STAT(p, b)  stat((p), (b))
#  define JHP_LSTAT(p, b) lstat((p), (b))
#endif

#ifndef R_OK
#  define R_OK 4
#endif
#ifndef W_OK
#  define W_OK 2
#endif
#ifndef X_OK
#  define X_OK 1
#endif
#ifndef F_OK
#  define F_OK 0
#endif

static jhp_request *req_of(JSContext *ctx)
{
    return (jhp_request *)JS_GetContextOpaque(ctx);
}

/* same virtual-cwd rule as jhp_std_fs.c */
static char *arg_path(JSContext *ctx, JSValueConst v)
{
    const char *s = JS_ToCString(ctx, v);
    char *p;
    if (!s)
        return NULL;
    p = jhp_request_resolve(req_of(ctx), s);
    JS_FreeCString(ctx, s);
    return p;
}

/* untouched copy, for command lines and link targets */
static char *arg_raw(JSContext *ctx, JSValueConst v)
{
    const char *s = JS_ToCString(ctx, v);
    char *p;
    if (!s)
        return NULL;
    p = jhp_xstrdup(s);
    JS_FreeCString(ctx, s);
    return p;
}

/* stat() results as PHP shapes them: named keys plus the numeric indexes, so
   both `$st["mode"]` and the legacy `$st[2]` work in ported code. */
static JSValue stat_to_js(JSContext *ctx, const jhp_stat_t *st)
{
    static const char *keys[] = {
        "dev", "ino", "mode", "nlink", "uid", "gid", "rdev",
        "size", "atime", "mtime", "ctime", "blksize", "blocks"
    };
    int64_t v[13];
    JSValue o = JS_NewObject(ctx);
    int i;

    v[0]  = (int64_t)st->st_dev;
    v[1]  = (int64_t)st->st_ino;
    v[2]  = (int64_t)st->st_mode;
    v[3]  = (int64_t)st->st_nlink;
#ifdef _WIN32
    v[4]  = 0;                          /* no uid/gid/blocks on Windows */
    v[5]  = 0;
    v[6]  = (int64_t)st->st_rdev;
    v[11] = 0;
    v[12] = 0;
#else
    v[4]  = (int64_t)st->st_uid;
    v[5]  = (int64_t)st->st_gid;
    v[6]  = (int64_t)st->st_rdev;
    v[11] = (int64_t)st->st_blksize;
    v[12] = (int64_t)st->st_blocks;
#endif
    v[7]  = (int64_t)st->st_size;
    v[8]  = (int64_t)st->st_atime;
    v[9]  = (int64_t)st->st_mtime;
    v[10] = (int64_t)st->st_ctime;

    for (i = 0; i < 13; i++) {
        JS_SetPropertyStr(ctx, o, keys[i], JS_NewInt64(ctx, v[i]));
        JS_SetPropertyUint32(ctx, o, (uint32_t)i, JS_NewInt64(ctx, v[i]));
    }
    return o;
}

static JSValue js_stat(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    char *path;
    jhp_stat_t st;
    int rc;

    (void)this_val;
    if (argc < 1)
        return JS_FALSE;
    path = arg_path(ctx, argv[0]);
    if (!path)
        return JS_EXCEPTION;
    rc = (argc >= 2 && JS_ToBool(ctx, argv[1])) ? JHP_LSTAT(path, &st)
                                                : JHP_STAT(path, &st);
    free(path);
    if (rc != 0)
        return JS_FALSE;
    return stat_to_js(ctx, &st);
}

static JSValue js_fstat(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    jhp_request *r = req_of(ctx);
    jhp_stat_t st;
    int32_t idx = -1;

    (void)this_val;
    if (!r || argc < 1)
        return JS_FALSE;
    if (JS_ToInt32(ctx, &idx, argv[0]) != 0)
        return JS_FALSE;
    if (idx < 0 || idx >= r->file_count || !r->files[idx].used || !r->files[idx].fp)
        return JS_FALSE;
    if (JHP_FSTAT(JHP_FILENO((FILE *)r->files[idx].fp), &st) != 0)
        return JS_FALSE;
    return stat_to_js(ctx, &st);
}

/* access(path, mode) -> bool.  The prelude feeds R_OK/W_OK/X_OK through. */
static JSValue js_access(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    char *path;
    int32_t mode = F_OK;
    int rc;

    (void)this_val;
    if (argc < 1)
        return JS_FALSE;
    path = arg_path(ctx, argv[0]);
    if (!path)
        return JS_EXCEPTION;
    if (argc >= 2)
        JS_ToInt32(ctx, &mode, argv[1]);
    rc = JHP_ACCESS(path, (int)mode);
    free(path);
    return rc == 0 ? JS_TRUE : JS_FALSE;
}

static JSValue js_touch(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    char *path;
    int rc;

    (void)this_val;
    if (argc < 1)
        return JS_FALSE;
    path = arg_path(ctx, argv[0]);
    if (!path)
        return JS_EXCEPTION;
    if (argc >= 2) {
        jhp_utimbuf ut;
        int64_t mtime = 0, atime = 0;
        JS_ToInt64(ctx, &mtime, argv[1]);
        atime = mtime;
        if (argc >= 3)
            JS_ToInt64(ctx, &atime, argv[2]);
        ut.actime  = (time_t)atime;
        ut.modtime = (time_t)mtime;
        rc = JHP_UTIME(path, &ut);
    } else {
        /* no times given: PHP creates the file when missing and bumps mtime */
        FILE *f = fopen(path, "ab");
        if (f) {
            fclose(f);
            rc = 0;
        } else {
            rc = -1;
        }
    }
    free(path);
    return rc == 0 ? JS_TRUE : JS_FALSE;
}

static JSValue js_chmod(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    char *path;
    int32_t mode = 0644;
    int rc;

    (void)this_val;
    if (argc < 1)
        return JS_FALSE;
    path = arg_path(ctx, argv[0]);
    if (!path)
        return JS_EXCEPTION;
    if (argc >= 2)
        JS_ToInt32(ctx, &mode, argv[1]);
    rc = JHP_CHMOD(path, (int)mode);
    free(path);
    return rc == 0 ? JS_TRUE : JS_FALSE;
}

static JSValue js_chown(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    char *path;
    int32_t uid = 0;
    int rc = -1;

    (void)this_val;
    if (argc < 1)
        return JS_FALSE;
    path = arg_path(ctx, argv[0]);
    if (!path)
        return JS_EXCEPTION;
    if (argc >= 2)
        JS_ToInt32(ctx, &uid, argv[1]);
#ifdef _WIN32
    rc = -1;                        /* ownership is not settable this way */
#else
    rc = chown(path, (uid_t)uid, (gid_t)-1);
#endif
    free(path);
    return rc == 0 ? JS_TRUE : JS_FALSE;
}

static JSValue js_disk_free(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    char *path = NULL;
    int64_t free_bytes = -1;

    (void)this_val;
    path = (argc >= 1) ? arg_path(ctx, argv[0]) : jhp_xstrdup(".");
    if (!path)
        return JS_EXCEPTION;
#ifdef _WIN32
    {
        ULARGE_INTEGER avail, total, totfree;
        memset(&avail, 0, sizeof(avail));
        if (GetDiskFreeSpaceExA(path, &avail, &total, &totfree))
            free_bytes = (int64_t)avail.QuadPart;
    }
#else
    {
        struct statvfs sv;
        if (statvfs(path, &sv) == 0)
            free_bytes = (int64_t)sv.f_bavail * (int64_t)(sv.f_frsize ? sv.f_frsize : sv.f_bsize);
    }
#endif
    free(path);
    if (free_bytes < 0)
        return JS_FALSE;
    return JS_NewInt64(ctx, free_bytes);
}

static JSValue js_symlink(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    char *target, *linkpath;
    int rc = -1;

    (void)this_val;
    if (argc < 2)
        return JS_FALSE;
    target = arg_raw(ctx, argv[0]);
    linkpath = arg_path(ctx, argv[1]);
    if (!target || !linkpath) {
        free(target);
        free(linkpath);
        return JS_EXCEPTION;
    }
#ifdef _WIN32
    /* needs developer mode / SeCreateSymbolicLinkPrivilege; false otherwise */
    if (CreateSymbolicLinkA(linkpath, target, 0x2 /* ALLOW_UNPRIVILEGED_CREATE */))
        rc = 0;
#else
    rc = symlink(target, linkpath);
#endif
    free(target);
    free(linkpath);
    return rc == 0 ? JS_TRUE : JS_FALSE;
}

static JSValue js_link(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    char *target, *linkpath;
    int rc = -1;

    (void)this_val;
    if (argc < 2)
        return JS_FALSE;
    target = arg_path(ctx, argv[0]);
    linkpath = arg_path(ctx, argv[1]);
    if (!target || !linkpath) {
        free(target);
        free(linkpath);
        return JS_EXCEPTION;
    }
#ifdef _WIN32
    if (CreateHardLinkA(linkpath, target, NULL))
        rc = 0;
#else
    rc = link(target, linkpath);
#endif
    free(target);
    free(linkpath);
    return rc == 0 ? JS_TRUE : JS_FALSE;
}

static JSValue js_readlink(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    char *path;
    char buf[4096];
    long n = -1;

    (void)this_val;
    if (argc < 1)
        return JS_FALSE;
    path = arg_path(ctx, argv[0]);
    if (!path)
        return JS_EXCEPTION;
#ifdef _WIN32
    (void)buf;
    (void)n;
    {
        /* resolve the reparse point through the file API instead of readlink */
        HANDLE h = CreateFileA(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                               OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
        if (h != INVALID_HANDLE_VALUE) {
            char target[4096];
            DWORD got = GetFinalPathNameByHandleA(h, target, (DWORD)sizeof(target), 0);
            CloseHandle(h);
            if (got > 0 && got < sizeof(target)) {
                char *p = target;
                if (p[0] == '\\' && p[1] == '\\' && p[2] == '?' && p[3] == '\\') {
                    if (p[4] == 'U' && p[5] == 'N' && p[6] == 'C' && p[7] == '\\') {
                        /* \\?\UNC\server\share -> \\server\share (keep the
                           two leading backslashes, drop "\\?\UNC") */
                        char *unc = p + 7;
                        memmove(target + 1, unc, strlen(unc) + 1);
                    } else {
                        p += 4;         /* \\?\C:\dir -> C:\dir */
                    }
                }
                free(path);
                return JS_NewString(ctx, p);
            }
        }
    }
#else
    n = (long)readlink(path, buf, sizeof(buf) - 1);
    if (n >= 0) {
        buf[n] = '\0';
        free(path);
        return JS_NewString(ctx, buf);
    }
#endif
    free(path);
    return JS_FALSE;
}

/* exec(cmd) -> { out, code }: capture stdout, then reap.  The prelude layers
   shell_exec()/exec()/system()/passthru() semantics on top of this. */
static JSValue js_exec(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    char *cmd;
    char chunk[4096];
    char *out = NULL;
    size_t len = 0, cap = 0, got;
    FILE *p;
    int rc, code;
    JSValue o;

    (void)this_val;
    if (argc < 1)
        return JS_FALSE;
    cmd = arg_raw(ctx, argv[0]);
    if (!cmd)
        return JS_EXCEPTION;
    p = JHP_POPEN(cmd, "r");
    free(cmd);
    if (!p)
        return JS_FALSE;
    while ((got = fread(chunk, 1, sizeof(chunk), p)) > 0) {
        if (len + got + 1 > cap) {
            size_t ncap = (len + got + 1) * 2;
            char *n = (char *)realloc(out, ncap);
            if (!n) {
                free(out);
                JHP_PCLOSE(p);
                return JS_FALSE;
            }
            out = n;
            cap = ncap;
        }
        memcpy(out + len, chunk, got);
        len += got;
    }
    rc = JHP_PCLOSE(p);
#ifdef _WIN32
    code = rc;
#else
    if (rc == -1)
        code = -1;
    else if (WIFEXITED(rc))
        code = WEXITSTATUS(rc);
    else if (WIFSIGNALED(rc))
        code = 128 + WTERMSIG(rc);
    else
        code = rc;
#endif
    o = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, o, "out", JS_NewStringLen(ctx, out ? out : "", len));
    JS_SetPropertyStr(ctx, o, "code", JS_NewInt32(ctx, code));
    free(out);
    return o;
}

/* sys_getloadavg(): the real thing on POSIX, an empty array on Windows -
   PHP returns false only when the platform cannot provide it at all. */
static JSValue js_loadavg(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    JSValue a = JS_NewArray(ctx);
    (void)this_val; (void)argc; (void)argv;
#ifndef _WIN32
    {
        double v[3];
        int n = getloadavg(v, 3), i;
        for (i = 0; i < n; i++)
            JS_SetPropertyUint32(ctx, a, (uint32_t)i, JS_NewFloat64(ctx, v[i]));
    }
#endif
    return a;
}

static JSValue js_sapi(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    jhp_request *r = req_of(ctx);
    (void)this_val; (void)argc; (void)argv;
    return JS_NewString(ctx, (r && r->sapi && r->sapi->name) ? r->sapi->name : "cli");
}

/* headers_list(): the response headers queued so far, "Name: value" each. */
static JSValue js_headers(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    jhp_request *r = req_of(ctx);
    JSValue a = JS_NewArray(ctx);
    int i;
    (void)this_val; (void)argc; (void)argv;
    if (!r)
        return a;
    for (i = 0; i < r->header_count; i++) {
        jhp_buf b;
        jhp_buf_init(&b);
        jhp_buf_appends(&b, r->headers[i].name);
        jhp_buf_appends(&b, ": ");
        jhp_buf_appends(&b, r->headers[i].value);
        JS_SetPropertyUint32(ctx, a, (uint32_t)i, JS_NewStringLen(ctx, b.data, b.len));
        jhp_buf_free(&b);
    }
    return a;
}

int jhp_install_sys(JSContext *ctx, jhp_request *r)
{
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue o = JS_GetPropertyStr(ctx, global, "__jhp");
    (void)r;

#define SYS_FN(name, fn, argc) JS_SetPropertyStr(ctx, o, name, JS_NewCFunction(ctx, fn, name, argc))
    SYS_FN("stat", js_stat, 2);
    SYS_FN("fstat", js_fstat, 1);
    SYS_FN("access", js_access, 2);
    SYS_FN("touch", js_touch, 3);
    SYS_FN("chmod", js_chmod, 2);
    SYS_FN("diskFree", js_disk_free, 1);
    SYS_FN("chown", js_chown, 2);
    SYS_FN("symlink", js_symlink, 2);
    SYS_FN("link", js_link, 2);
    SYS_FN("readlink", js_readlink, 1);
    SYS_FN("exec", js_exec, 1);
    SYS_FN("loadavg", js_loadavg, 0);
    SYS_FN("sapi", js_sapi, 0);
    SYS_FN("headers", js_headers, 0);
#undef SYS_FN
    JS_FreeValue(ctx, o);
    JS_FreeValue(ctx, global);
    return 0;
}
