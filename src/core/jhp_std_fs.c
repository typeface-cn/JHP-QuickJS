/*
 * jhp_std_fs.c - filesystem primitives exposed as __jhp.* and wrapped by the
 * prelude into file_get_contents(), fopen(), scandir() and friends.
 */
#include "jhp_internal.h"

#include <stdio.h>
#ifdef _WIN32
#  define pclose _pclose
#endif
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  include <windows.h>
#  include <direct.h>
#  include <fcntl.h>
#  include <io.h>
#  include <sys/stat.h>
#else
#  include <fcntl.h>
#  include <dirent.h>
#  include <sys/stat.h>
#  include <sys/types.h>
#  include <unistd.h>
#endif

static jhp_request *req_of(JSContext *ctx)
{
    return (jhp_request *)JS_GetContextOpaque(ctx);
}

/* Turn a JS path argument into a C string.  When the SAPI runs requests on a
 * thread pool (Apache on Windows, jhp-fpm on Windows) the process wide cwd
 * cannot be switched per request, so relative paths are resolved against the
 * script directory here - PHP calls the same idea a "virtual cwd". */
static char *arg_path(JSContext *ctx, JSValueConst v)
{
    const char *s = JS_ToCString(ctx, v);
    char *p;
    if (!s)
        return NULL;
    p = jhp_request_resolve(req_of(ctx), s);
    JS_FreeCString(ctx, s);
    return p ? p : NULL;
}

/* like arg_path, but leaves the string untouched (fopen modes, prefixes ...) */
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

static JSValue js_read_file(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    char *path;
    size_t len = 0;
    char *data;
    JSValue ret;

    (void)this_val;
    if (argc < 1)
        return JS_NULL;
    path = arg_path(ctx, argv[0]);
    if (!path)
        return JS_EXCEPTION;
    data = jhp_read_file(path, &len);
    free(path);
    if (!data)
        return JS_NULL;
    ret = JS_NewStringLen(ctx, data, len);
    free(data);
    if (JS_IsException(ret)) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        return JS_NULL;
    }
    return ret;
}

static JSValue js_write_file(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    char *path;
    const char *data;
    size_t len = 0;
    int rc;

    (void)this_val;
    if (argc < 2)
        return JS_NewInt32(ctx, -1);
    path = arg_path(ctx, argv[0]);
    if (!path)
        return JS_EXCEPTION;
    data = JS_ToCStringLen(ctx, &len, argv[1]);
    if (!data) {
        free(path);
        return JS_EXCEPTION;
    }
    if (argc >= 3 && JS_IsNumber(argv[2])) {
        int32_t mode = 0;
        JS_ToInt32(ctx, &mode, argv[2]);
        rc = jhp_write_file_mode(path, data, len, (int)mode);
    } else {
        rc = jhp_write_file(path, data, len);
    }
    JS_FreeCString(ctx, data);
    free(path);
    return JS_NewInt64(ctx, rc == 0 ? (int64_t)len : -1);
}

static JSValue js_append_file(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    char *path;
    const char *data;
    size_t len = 0;
    FILE *f;
    size_t wrote;

    (void)this_val;
    if (argc < 2)
        return JS_NewInt32(ctx, -1);
    path = arg_path(ctx, argv[0]);
    if (!path)
        return JS_EXCEPTION;
    data = JS_ToCStringLen(ctx, &len, argv[1]);
    if (!data) {
        free(path);
        return JS_EXCEPTION;
    }
    f = fopen(path, "ab");
    free(path);
    if (!f) {
        JS_FreeCString(ctx, data);
        return JS_NewInt32(ctx, -1);
    }
    wrote = len ? fwrite(data, 1, len, f) : 0;
    fclose(f);
    JS_FreeCString(ctx, data);
    return JS_NewInt64(ctx, (int64_t)wrote);
}

static JSValue js_exists(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    char *path;
    int ok;
    (void)this_val;
    if (argc < 1)
        return JS_FALSE;
    path = arg_path(ctx, argv[0]);
    if (!path)
        return JS_EXCEPTION;
    ok = jhp_path_exists(path);
    free(path);
    return ok ? JS_TRUE : JS_FALSE;
}

static JSValue js_is_dir(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    char *path;
    int ok;
    (void)this_val;
    if (argc < 1)
        return JS_FALSE;
    path = arg_path(ctx, argv[0]);
    if (!path)
        return JS_EXCEPTION;
    ok = jhp_path_is_dir(path);
    free(path);
    return ok ? JS_TRUE : JS_FALSE;
}

static JSValue js_is_file(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    char *path;
    int ok;
    (void)this_val;
    if (argc < 1)
        return JS_FALSE;
    path = arg_path(ctx, argv[0]);
    if (!path)
        return JS_EXCEPTION;
    ok = jhp_path_is_file(path);
    free(path);
    return ok ? JS_TRUE : JS_FALSE;
}

static JSValue js_size(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    char *path;
    FILE *f;
    long size = -1;

    (void)this_val;
    if (argc < 1)
        return JS_NewInt32(ctx, -1);
    path = arg_path(ctx, argv[0]);
    if (!path)
        return JS_EXCEPTION;
    f = fopen(path, "rb");
    if (f) {
        if (fseek(f, 0, SEEK_END) == 0)
            size = ftell(f);
        fclose(f);
    }
    free(path);
    return JS_NewInt64(ctx, size);
}

static JSValue js_mtime(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    char *path;
    int64_t t;
    (void)this_val;
    if (argc < 1)
        return JS_NewInt32(ctx, 0);
    path = arg_path(ctx, argv[0]);
    if (!path)
        return JS_EXCEPTION;
    t = jhp_file_mtime(path);
    free(path);
    return JS_NewInt64(ctx, t);
}

static JSValue js_unlink(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    char *path;
    int rc;
    (void)this_val;
    if (argc < 1)
        return JS_FALSE;
    path = arg_path(ctx, argv[0]);
    if (!path)
        return JS_EXCEPTION;
    rc = jhp_unlink(path);
    free(path);
    return rc == 0 ? JS_TRUE : JS_FALSE;
}

static JSValue js_mkdir(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    char *path;
    int rc;
    (void)this_val;
    if (argc < 1)
        return JS_FALSE;
    path = arg_path(ctx, argv[0]);
    if (!path)
        return JS_EXCEPTION;
    rc = jhp_mkdir_p(path);
    free(path);
    return rc == 0 ? JS_TRUE : JS_FALSE;
}

static JSValue js_rmdir(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    char *path;
    int rc;
    (void)this_val;
    if (argc < 1)
        return JS_FALSE;
    path = arg_path(ctx, argv[0]);
    if (!path)
        return JS_EXCEPTION;
    rc = jhp_rmdir(path);
    free(path);
    return rc == 0 ? JS_TRUE : JS_FALSE;
}

static JSValue js_rename(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    char *from, *to;
    int rc;
    (void)this_val;
    if (argc < 2)
        return JS_FALSE;
    from = arg_path(ctx, argv[0]);
    to = arg_path(ctx, argv[1]);
    if (!from || !to) {
        free(from);
        free(to);
        return JS_EXCEPTION;
    }
#ifdef _WIN32
    /* MSVC's rename() fails when the target already exists, while POSIX
       rename() - and PHP's rename() - replace it.  Session updates depend on
       that: every session_write_close() renames a fresh temp file over the
       previous session file, so with plain rename() the write failed on
       Windows and the on-disk session never changed.  MOVEFILE_REPLACE_EXISTING
       gives the POSIX semantics for files; replacing a directory is still
       refused, as MoveFileEx cannot do it. */
    rc = MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING) ? 0 : -1;
#else
    rc = rename(from, to);
#endif
    free(from);
    free(to);
    return rc == 0 ? JS_TRUE : JS_FALSE;
}

static JSValue js_copy(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    char *from, *to;
    size_t len = 0;
    char *data;
    int rc;

    (void)this_val;
    if (argc < 2)
        return JS_FALSE;
    from = arg_path(ctx, argv[0]);
    to = arg_path(ctx, argv[1]);
    if (!from || !to) {
        free(from);
        free(to);
        return JS_EXCEPTION;
    }
    data = jhp_read_file(from, &len);
    rc = data ? jhp_write_file(to, data, len) : -1;
    free(data);
    free(from);
    free(to);
    return rc == 0 ? JS_TRUE : JS_FALSE;
}

static JSValue js_scandir(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    char *path;
    JSValue arr = JS_NewArray(ctx);
    uint32_t n = 0;

    (void)this_val;
    if (argc < 1)
        return arr;
    path = arg_path(ctx, argv[0]);
    if (!path)
        return JS_EXCEPTION;
#ifdef _WIN32
    {
        WIN32_FIND_DATAA fd;
        char pattern[MAX_PATH];
        HANDLE h;
        snprintf(pattern, sizeof(pattern), "%s\\*", path);
        h = FindFirstFileA(pattern, &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                JS_SetPropertyUint32(ctx, arr, n++, JS_NewString(ctx, fd.cFileName));
            } while (FindNextFileA(h, &fd));
            FindClose(h);
        }
    }
#else
    {
        DIR *d = opendir(path);
        if (d) {
            struct dirent *e;
            while ((e = readdir(d)) != NULL) {
                JS_SetPropertyUint32(ctx, arr, n++, JS_NewString(ctx, e->d_name));
            }
            closedir(d);
        }
    }
#endif
    free(path);
    return arr;
}

static JSValue js_realpath(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    char *path, *norm;
    (void)this_val;
    if (argc < 1)
        return JS_NULL;
    path = arg_path(ctx, argv[0]);
    if (!path)
        return JS_EXCEPTION;
    if (!jhp_path_exists(path)) {
        free(path);
        return JS_NULL;
    }
    norm = jhp_path_normalize(path);
    free(path);
    if (!norm)
        return JS_NULL;
#ifdef _WIN32
    {
        char full[MAX_PATH];
        if (_fullpath(full, norm, MAX_PATH)) {
            free(norm);
            return JS_NewString(ctx, full);
        }
    }
#endif
    {
        JSValue v = JS_NewString(ctx, norm);
        free(norm);
        return v;
    }
}

static JSValue js_getcwd(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    char buf[1024];
    jhp_request *r = req_of(ctx);
    (void)this_val; (void)argc; (void)argv;
    if (r && r->vcwd && r->script_dir)
        return JS_NewString(ctx, r->script_dir);   /* virtual cwd */
#ifdef _WIN32
    if (!_getcwd(buf, sizeof(buf)))
        return JS_NULL;
#else
    if (!getcwd(buf, sizeof(buf)))
        return JS_NULL;
#endif
    return JS_NewString(ctx, buf);
}

static JSValue js_chdir(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    char *path;
    int rc;
    (void)this_val;
    if (argc < 1)
        return JS_FALSE;
    path = arg_path(ctx, argv[0]);
    if (!path)
        return JS_EXCEPTION;
#ifdef _WIN32
    rc = _chdir(path);
#else
    rc = chdir(path);
#endif
    free(path);
    return rc == 0 ? JS_TRUE : JS_FALSE;
}

static JSValue js_tempnam(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    char *dir = NULL, *prefix = NULL;
    unsigned char rnd[8];
    char name[1024];
    const char *tdir;
    int i, fd = -1;

    (void)this_val;
    if (argc >= 1)
        dir = arg_raw(ctx, argv[0]);
    if (argc >= 2)
        prefix = arg_raw(ctx, argv[1]);
    tdir = (dir && *dir) ? dir : jhp_temp_dir();

    for (i = 0; i < 16 && fd < 0; i++) {
        char suffix[17];
        int k;
        if (!jhp_random_bytes(rnd, sizeof(rnd)))
            break;
        for (k = 0; k < (int)sizeof(rnd); k++)
            snprintf(suffix + k * 2, 3, "%02x", rnd[k]);
        snprintf(name, sizeof(name), "%s%sjhp%s%s.tmp", tdir,
                 (tdir[0] && tdir[strlen(tdir) - 1] != '/' && tdir[strlen(tdir) - 1] != '\\')
                     ? JHP_PATH_SEP_STR
                     : "",
                 prefix ? prefix : "", suffix);
#ifdef _WIN32
        fd = _open(name, _O_CREAT | _O_RDWR | _O_EXCL | _O_BINARY, _S_IREAD | _S_IWRITE);
#else
        fd = open(name, O_CREAT | O_RDWR | O_EXCL, 0600);
#endif
    }
    free(dir);
    free(prefix);
    if (fd < 0)
        return JS_FALSE;
#ifdef _WIN32
    _close(fd);
#else
    close(fd);
#endif
    return JS_NewString(ctx, name);
}

/* ---- file handles ------------------------------------------------- */
static jhp_file_handle *get_handle(jhp_request *r, int idx)
{
    if (!r || idx < 0 || idx >= r->file_count)
        return NULL;
    if (!r->files[idx].used)
        return NULL;
    return &r->files[idx];
}

/* Shared with jhp_std_net.c (sockets) and jhp_std_proc.c (pipes): hand out a
   slot in the request's handle table for an already opened FILE*. */
int jhp_file_slot_kind(jhp_request *r, FILE *f, int kind)
{
    int i, slot = -1;

    if (!r || !f)
        return -1;
    for (i = 0; i < r->file_count; i++) {
        if (!r->files[i].used) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        if (r->file_count == r->file_cap) {
            int ncap = r->file_cap ? r->file_cap * 2 : 8;
            jhp_file_handle *nf = (jhp_file_handle *)realloc(
                r->files, (size_t)ncap * sizeof(jhp_file_handle));
            if (!nf)
                return -1;
            r->files = nf;
            r->file_cap = ncap;
        }
        slot = r->file_count++;
    }
    r->files[slot].fp = f;
    r->files[slot].used = 1;
    r->files[slot].kind = kind;
    return slot;
}

int jhp_file_slot(jhp_request *r, FILE *f)
{
    return jhp_file_slot_kind(r, f, JHP_HANDLE_FILE);
}

static JSValue js_fopen(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    jhp_request *r = req_of(ctx);
    char *path, *mode;
    FILE *f;
    int slot;

    (void)this_val;
    if (!r || argc < 2)
        return JS_FALSE;
    path = arg_path(ctx, argv[0]);
    mode = arg_raw(ctx, argv[1]);
    if (!path || !mode) {
        free(path);
        free(mode);
        return JS_EXCEPTION;
    }
    f = fopen(path, mode);
    free(path);
    free(mode);
    if (!f)
        return JS_FALSE;
    slot = jhp_file_slot(r, f);
    if (slot < 0) {
        fclose(f);
        return JS_FALSE;
    }
    return JS_NewInt32(ctx, slot);
}

static JSValue js_fread(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    jhp_request *r = req_of(ctx);
    jhp_file_handle *h;
    int32_t idx = -1, want = 8192;
    char *buf;
    size_t got;

    (void)this_val;
    if (argc < 1)
        return JS_NULL;
    JS_ToInt32(ctx, &idx, argv[0]);
    if (argc >= 2)
        JS_ToInt32(ctx, &want, argv[1]);
    h = get_handle(r, idx);
    if (!h || want <= 0)
        return JS_NULL;
    buf = (char *)malloc((size_t)want + 1);
    if (!buf)
        return JS_EXCEPTION;
    got = fread(buf, 1, (size_t)want, (FILE *)h->fp);
    if (got == 0) {
        free(buf);
        return JS_NULL;
    }
    {
        JSValue v = JS_NewStringLen(ctx, buf, got);
        free(buf);
        return v;
    }
}

static JSValue js_fwrite(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    jhp_request *r = req_of(ctx);
    jhp_file_handle *h;
    const char *data;
    int32_t idx = -1;
    size_t len = 0, wrote;

    (void)this_val;
    if (argc < 2)
        return JS_NewInt32(ctx, 0);
    JS_ToInt32(ctx, &idx, argv[0]);
    data = JS_ToCStringLen(ctx, &len, argv[1]);
    if (!data)
        return JS_EXCEPTION;
    h = get_handle(r, idx);
    if (!h) {
        JS_FreeCString(ctx, data);
        return JS_NewInt32(ctx, 0);
    }
    wrote = fwrite(data, 1, len, (FILE *)h->fp);
    JS_FreeCString(ctx, data);
    return JS_NewInt64(ctx, (int64_t)wrote);
}

static JSValue js_fclose(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    jhp_request *r = req_of(ctx);
    jhp_file_handle *h;
    int32_t idx = -1;

    (void)this_val;
    if (argc < 1)
        return JS_FALSE;
    JS_ToInt32(ctx, &idx, argv[0]);
    h = get_handle(r, idx);
    if (!h)
        return JS_FALSE;
    if (h->kind == JHP_HANDLE_PROC)
        pclose((FILE *)h->fp);      /* popen() streams need pclose() */
    else
        fclose((FILE *)h->fp);
    h->fp = NULL;
    h->used = 0;
    h->kind = JHP_HANDLE_FILE;
    return JS_TRUE;
}

static JSValue js_fseek(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    jhp_request *r = req_of(ctx);
    jhp_file_handle *h;
    int32_t idx = -1, whence = 0;
    int64_t off = 0;

    (void)this_val;
    if (argc < 2)
        return JS_FALSE;
    JS_ToInt32(ctx, &idx, argv[0]);
    JS_ToInt64(ctx, &off, argv[1]);
    if (argc >= 3)
        JS_ToInt32(ctx, &whence, argv[2]);
    h = get_handle(r, idx);
    if (!h)
        return JS_FALSE;
    return fseek((FILE *)h->fp, (long)off, whence) == 0 ? JS_TRUE : JS_FALSE;
}

static JSValue js_ftell(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    jhp_request *r = req_of(ctx);
    jhp_file_handle *h;
    int32_t idx = -1;
    (void)this_val;
    if (argc < 1)
        return JS_NewInt32(ctx, -1);
    JS_ToInt32(ctx, &idx, argv[0]);
    h = get_handle(r, idx);
    if (!h)
        return JS_NewInt32(ctx, -1);
    return JS_NewInt64(ctx, (int64_t)ftell((FILE *)h->fp));
}

static JSValue js_feof(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    jhp_request *r = req_of(ctx);
    jhp_file_handle *h;
    int32_t idx = -1;
    (void)this_val;
    if (argc < 1)
        return JS_TRUE;
    JS_ToInt32(ctx, &idx, argv[0]);
    h = get_handle(r, idx);
    if (!h)
        return JS_TRUE;
    return feof((FILE *)h->fp) ? JS_TRUE : JS_FALSE;
}

static JSValue js_stdin(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    jhp_buf b;
    char tmp[4096];
    size_t n;
    JSValue v;

    (void)this_val; (void)argc; (void)argv;
    jhp_buf_init(&b);
    while ((n = fread(tmp, 1, sizeof(tmp), stdin)) > 0)
        jhp_buf_append(&b, tmp, n);
    v = JS_NewStringLen(ctx, b.data ? b.data : "", b.len);
    jhp_buf_free(&b);
    return v;
}

/* only paths we generated for $_FILES tmp_name count as uploads */
static JSValue js_is_upload(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    const char *p, *tdir, *rest;
    size_t tl;
    int ok = 0;

    (void)this_val;
    if (argc < 1)
        return JS_FALSE;
    p = JS_ToCString(ctx, argv[0]);
    if (!p)
        return JS_EXCEPTION;
    tdir = jhp_temp_dir();
    tl = strlen(tdir);
    if (tl && strncmp(p, tdir, tl) == 0) {
        rest = p + tl;
        if (*rest == '/' || *rest == '\\')
            rest++;
        ok = strncmp(rest, "jhp-upload-", 11) == 0 && !strchr(rest, '/') &&
             !strchr(rest, '\\');
    }
    JS_FreeCString(ctx, p);
    return ok ? JS_TRUE : JS_FALSE;
}

int jhp_install_fs(JSContext *ctx, jhp_request *r)
{
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue o = JS_GetPropertyStr(ctx, global, "__jhp");
    (void)r;

#define FS_FN(name, fn, argc) JS_SetPropertyStr(ctx, o, name, JS_NewCFunction(ctx, fn, name, argc))
    FS_FN("readFile", js_read_file, 1);
    FS_FN("writeFile", js_write_file, 3);
    FS_FN("appendFile", js_append_file, 2);
    FS_FN("exists", js_exists, 1);
    FS_FN("isDir", js_is_dir, 1);
    FS_FN("isFile", js_is_file, 1);
    FS_FN("size", js_size, 1);
    FS_FN("mtime", js_mtime, 1);
    FS_FN("unlink", js_unlink, 1);
    FS_FN("mkdir", js_mkdir, 1);
    FS_FN("rmdir", js_rmdir, 1);
    FS_FN("rename", js_rename, 2);
    FS_FN("copy", js_copy, 2);
    FS_FN("scandir", js_scandir, 1);
    FS_FN("realpath", js_realpath, 1);
    FS_FN("getcwd", js_getcwd, 0);
    FS_FN("chdir", js_chdir, 1);
    FS_FN("tempnam", js_tempnam, 2);
    FS_FN("fopen", js_fopen, 2);
    FS_FN("fread", js_fread, 2);
    FS_FN("fwrite", js_fwrite, 2);
    FS_FN("fclose", js_fclose, 1);
    FS_FN("fseek", js_fseek, 3);
    FS_FN("ftell", js_ftell, 1);
    FS_FN("feof", js_feof, 1);
    FS_FN("stdin", js_stdin, 0);
    FS_FN("isUpload", js_is_upload, 1);
#undef FS_FN
    JS_FreeValue(ctx, o);
    JS_FreeValue(ctx, global);
    return 0;
}
