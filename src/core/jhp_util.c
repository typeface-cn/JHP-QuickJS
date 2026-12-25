#include "jhp_util.h"

#ifndef _GNU_SOURCE
#  define _GNU_SOURCE
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#  include <windows.h>
#  include <bcrypt.h>
#  include <direct.h>
#  include <io.h>
#  include <sys/stat.h>
#  pragma comment(lib, "bcrypt.lib")
#else
#  include <errno.h>
#  include <fcntl.h>
#  include <sys/random.h>
#  include <sys/stat.h>
#  include <sys/time.h>
#  include <sys/types.h>
#  include <unistd.h>
#endif

char *jhp_xstrdup(const char *s)
{
    size_t n;
    char *p;
    if (!s)
        return NULL;
    n = strlen(s);
    p = (char *)malloc(n + 1);
    if (!p)
        return NULL;
    memcpy(p, s, n + 1);
    return p;
}

char *jhp_strndup(const char *s, size_t n)
{
    char *p = (char *)malloc(n + 1);
    if (!p)
        return NULL;
    memcpy(p, s, n);
    p[n] = '\0';
    return p;
}

char *jhp_strlower_dup(const char *s)
{
    char *p = jhp_xstrdup(s);
    size_t i;
    if (!p)
        return NULL;
    for (i = 0; p[i]; i++) {
        if (p[i] >= 'A' && p[i] <= 'Z')
            p[i] = (char)(p[i] - 'A' + 'a');
    }
    return p;
}

JHP_API char *jhp_read_file(const char *path, size_t *out_len)
{
    FILE *f;
    long size;
    char *buf;
    size_t got;

    if (out_len)
        *out_len = 0;
    if (!path)
        return NULL;
    f = fopen(path, "rb");
    if (!f)
        return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    size = ftell(f);
    if (size < 0) {
        fclose(f);
        return NULL;
    }
    rewind(f);
    buf = (char *)malloc((size_t)size + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    got = fread(buf, 1, (size_t)size, f);
    fclose(f);
    buf[got] = '\0';
    if (out_len)
        *out_len = got;
    return buf;
}

JHP_API int jhp_write_file(const char *path, const char *data, size_t len)
{
    FILE *f = fopen(path, "wb");
    size_t wrote;
    if (!f)
        return -1;
    wrote = len ? fwrite(data, 1, len, f) : 0;
    fclose(f);
    return wrote == len ? 0 : -1;
}

/* Same as jhp_write_file(), but the file is created with "mode" bits.
 *
 * fopen() honours the umask, so a file written with fopen() is 0644 under the
 * usual 022 until something chmods it - a window in which another local user
 * can read a session file or an upload body.  open(..., O_CREAT, mode) plus
 * fchmod() closes that window: the file is born owner-only and an existing
 * file is narrowed too.  Any failure removes the partial file. */
JHP_API int jhp_write_file_mode(const char *path, const char *data, size_t len, int mode)
{
    if (!path)
        return -1;
#ifdef _WIN32
    {
        FILE *f = fopen(path, "wb");
        size_t wrote;
        int rc;
        if (!f)
            return -1;
        wrote = len ? fwrite(data, 1, len, f) : 0;
        rc = fclose(f);
        (void)mode;                 /* Windows has no POSIX mode bits */
        return (wrote == len && rc == 0) ? 0 : -1;
    }
#else
    {
        int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, (mode_t)mode);
        size_t off = 0;
        int rc = 0;
        if (fd < 0)
            return -1;
        (void)fchmod(fd, (mode_t)mode);
        while (off < len) {
            ssize_t n = write(fd, data + off, len - off);
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0) {
                rc = -1;
                break;
            }
            off += (size_t)n;
        }
        if (close(fd) != 0)
            rc = -1;
        if (rc != 0)
            (void)unlink(path);
        return rc;
    }
#endif
}

int jhp_path_exists(const char *path)
{
#ifdef _WIN32
    struct _stat st;
    return path && _stat(path, &st) == 0;
#else
    struct stat st;
    return path && stat(path, &st) == 0;
#endif
}

int jhp_path_is_dir(const char *path)
{
#ifdef _WIN32
    struct _stat st;
    if (!path || _stat(path, &st) != 0)
        return 0;
    return (st.st_mode & _S_IFDIR) != 0;
#else
    struct stat st;
    if (!path || stat(path, &st) != 0)
        return 0;
    return S_ISDIR(st.st_mode);
#endif
}

int jhp_path_is_file(const char *path)
{
#ifdef _WIN32
    struct _stat st;
    if (!path || _stat(path, &st) != 0)
        return 0;
    return (st.st_mode & _S_IFREG) != 0;
#else
    struct stat st;
    if (!path || stat(path, &st) != 0)
        return 0;
    return S_ISREG(st.st_mode);
#endif
}

int64_t jhp_file_mtime(const char *path)
{
#ifdef _WIN32
    struct _stat st;
    if (!path || _stat(path, &st) != 0)
        return 0;
#else
    struct stat st;
    if (!path || stat(path, &st) != 0)
        return 0;
#endif
    return (int64_t)st.st_mtime;
}

int jhp_mkdir_p(const char *path)
{
    char *tmp, *p;
    int rc = 0;

    if (!path || !*path)
        return -1;
    if (jhp_path_is_dir(path))
        return 0;
    tmp = jhp_xstrdup(path);
    if (!tmp)
        return -1;
    for (p = tmp + 1; *p; p++) {
        if (*p == '/' || *p == '\\') {
            char saved = *p;
            *p = '\0';
            if (!jhp_path_is_dir(tmp)) {
#ifdef _WIN32
                _mkdir(tmp);
#else
                mkdir(tmp, 0777);
#endif
            }
            *p = saved;
        }
    }
#ifdef _WIN32
    if (_mkdir(tmp) != 0 && !jhp_path_is_dir(tmp))
        rc = -1;
#else
    if (mkdir(tmp, 0777) != 0 && !jhp_path_is_dir(tmp))
        rc = -1;
#endif
    free(tmp);
    return rc;
}

int jhp_unlink(const char *path)
{
#ifdef _WIN32
    return _unlink(path);
#else
    return unlink(path);
#endif
}

int jhp_rmdir(const char *path)
{
#ifdef _WIN32
    return _rmdir(path);
#else
    return rmdir(path);
#endif
}

int jhp_path_is_abs(const char *path)
{
    if (!path || !*path)
        return 0;
#ifdef _WIN32
    if ((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) {
        if (path[1] == ':')
            return 1;
    }
    return path[0] == '\\' || path[0] == '/';
#else
    return path[0] == '/';
#endif
}

char *jhp_path_join(const char *a, const char *b)
{
    size_t la, lb;
    char *p;

    if (!a || !*a)
        return jhp_xstrdup(b ? b : "");
    if (!b || !*b)
        return jhp_xstrdup(a);
    if (jhp_path_is_abs(b))
        return jhp_xstrdup(b);
    la = strlen(a);
    lb = strlen(b);
    p = (char *)malloc(la + lb + 2);
    if (!p)
        return NULL;
    memcpy(p, a, la);
    p[la] = JHP_PATH_SEP;
    memcpy(p + la + 1, b, lb + 1);
    return p;
}

const char *jhp_path_basename(const char *path)
{
    const char *p, *last = path;
    if (!path)
        return "";
    for (p = path; *p; p++) {
        if (*p == '/' || *p == '\\')
            last = p + 1;
    }
    return last;
}

const char *jhp_path_ext(const char *path)
{
    const char *base = jhp_path_basename(path);
    const char *dot = strrchr(base, '.');
    if (!dot || dot == base)
        return "";
    return dot;
}

char *jhp_path_dirname(const char *path)
{
    const char *p, *last = NULL;

    if (!path || !*path)
        return jhp_xstrdup(".");
    for (p = path; *p; p++) {
        if (*p == '/' || *p == '\\')
            last = p;
    }
    if (!last)
        return jhp_xstrdup(".");
    if (last == path)
        return jhp_strndup(path, 1);
#ifdef _WIN32
    if (last == path + 2 && path[1] == ':')
        return jhp_strndup(path, 3);   /* keep "C:/" rather than "C:" */
#endif
    return jhp_strndup(path, (size_t)(last - path));
}

char *jhp_path_normalize(const char *path)
{
    char *out;
    size_t oi = 0, pre = 0;
    const char *p = path;
    int absolute;

    if (!path || !*path)
        return jhp_xstrdup(".");
    absolute = jhp_path_is_abs(path);
    out = (char *)malloc(strlen(path) + 2);
    if (!out)
        return NULL;
#ifdef _WIN32
    if (absolute && path[0] != '/' && path[0] != '\\') {
        out[oi++] = (char)toupper((unsigned char)path[0]);
        out[oi++] = ':';
        p = path + 2;
    }
    pre = oi;
#endif
    while (*p) {
        const char *seg;
        size_t seglen;

        while (*p == '/' || *p == '\\')
            p++;
        if (!*p)
            break;
        seg = p;
        while (*p && *p != '/' && *p != '\\')
            p++;
        seglen = (size_t)(p - seg);
        if (seglen == 1 && seg[0] == '.')
            continue;
        if (seglen == 2 && seg[0] == '.' && seg[1] == '.') {
            size_t seg_start = oi;
            int last_is_dotdot;
            size_t floor_ = pre ? pre : (absolute ? 1 : 0);

            while (seg_start > floor_ && out[seg_start - 1] != '/')
                seg_start--;
            last_is_dotdot = (oi - seg_start == 2 && out[seg_start] == '.' &&
                              out[seg_start + 1] == '.');
            if (oi > floor_ && !last_is_dotdot) {
                oi = seg_start ? seg_start - 1 : 0;
                continue;
            }
            if (absolute)
                continue;
            /* relative path: keep the ".." */
        }
        out[oi++] = '/';
        memcpy(out + oi, seg, seglen);
        oi += seglen;
    }
    if (oi == 0) {
        out[oi++] = absolute ? '/' : '.';
    } else if (!absolute && out[0] == '/') {
        memmove(out, out + 1, oi);
        oi--;
    }
    out[oi] = '\0';
    return out;
}

JHP_API char *jhp_temp_dir(void)
{
    static char cached[512];
    static int have = 0;

    if (have)
        return cached;
#ifdef _WIN32
    {
        DWORD n = GetTempPathA((DWORD)sizeof(cached), cached);
        if (n == 0 || n >= sizeof(cached)) {
            strcpy(cached, ".");
        } else {
            size_t l = strlen(cached);
            while (l > 0 && (cached[l - 1] == '\\' || cached[l - 1] == '/'))
                cached[--l] = '\0';
        }
    }
#else
    {
        const char *t = getenv("TMPDIR");
        if (!t || !*t)
            t = "/tmp";
        snprintf(cached, sizeof(cached), "%s", t);
    }
#endif
    have = 1;
    return cached;
}

JHP_API int64_t jhp_now_ms(void)
{
#ifdef _WIN32
    FILETIME ft;
    ULARGE_INTEGER li;
    GetSystemTimeAsFileTime(&ft);
    li.LowPart = ft.dwLowDateTime;
    li.HighPart = ft.dwHighDateTime;
    return (int64_t)(li.QuadPart / 10000ULL) - 11644473600000LL;
#else
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
#endif
}

int64_t jhp_monotonic_ms(void)
{
#ifdef _WIN32
    return (int64_t)GetTickCount64();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
#endif
}

void jhp_sleep_ms(int64_t ms)
{
    if (ms <= 0)
        return;
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    {
        struct timespec ts;
        ts.tv_sec = (time_t)(ms / 1000);
        ts.tv_nsec = (long)((ms % 1000) * 1000000);
        nanosleep(&ts, NULL);
    }
#endif
}

JHP_API int jhp_getpid(void)
{
#ifdef _WIN32
    return (int)GetCurrentProcessId();
#else
    return (int)getpid();
#endif
}

/* CSPRNG: never fall back to rand() - a failed entropy source is a hard error
   so callers can refuse to generate session ids, salts or tokens. */
JHP_API int jhp_random_bytes(unsigned char *buf, size_t len)
{
    if (!len)
        return 1;
    if (!buf)
        return 0;
#ifdef _WIN32
    {
        size_t off = 0;
        while (off < len) {
            ULONG want = (ULONG)(len - off > 0x10000 ? 0x10000 : len - off);
            if (BCryptGenRandom(NULL, buf + off, want, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
                return 0;
            off += want;
        }
        return 1;
    }
#else
    {
        int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
        size_t got = 0;
        if (fd >= 0) {
            while (got < len) {
                ssize_t n = read(fd, buf + got, len - got);
                if (n < 0) {
                    if (errno == EINTR)
                        continue;
                    break;
                }
                if (n == 0)
                    break;
                got += (size_t)n;
            }
            close(fd);
            if (got == len)
                return 1;
        }
#if defined(__linux__)
        got = 0;
        while (got < len) {
            ssize_t n = getrandom(buf + got, len - got, 0);
            if (n < 0) {
                if (errno == EINTR)
                    continue;
                break;
            }
            if (n == 0)
                break;
            got += (size_t)n;
        }
        if (got == len)
            return 1;
#endif
    }
    return 0;
#endif
}

int jhp_utf8_decode(const char *s, size_t len, uint32_t *cp)
{
    const unsigned char *p = (const unsigned char *)s;
    uint32_t c;
    int n, i;

    if (len == 0) {
        *cp = 0;
        return 0;
    }
    c = p[0];
    if (c < 0x80) {
        *cp = c;
        return 1;
    }
    if ((c & 0xE0) == 0xC0) {
        n = 2;
        c &= 0x1F;
    } else if ((c & 0xF0) == 0xE0) {
        n = 3;
        c &= 0x0F;
    } else if ((c & 0xF8) == 0xF0) {
        n = 4;
        c &= 0x07;
    } else {
        *cp = 0xFFFD;
        return 1;
    }
    if ((size_t)n > len) {
        *cp = 0xFFFD;
        return 1;
    }
    for (i = 1; i < n; i++) {
        if ((p[i] & 0xC0) != 0x80) {
            *cp = 0xFFFD;
            return i;
        }
        c = (c << 6) | (p[i] & 0x3F);
    }
    *cp = c;
    return n;
}

int jhp_utf8_strlen(const char *s, size_t len)
{
    size_t i = 0;
    int count = 0;
    while (i < len) {
        uint32_t cp;
        int n = jhp_utf8_decode(s + i, len - i, &cp);
        if (n <= 0)
            n = 1;
        i += (size_t)n;
        count++;
    }
    return count;
}
