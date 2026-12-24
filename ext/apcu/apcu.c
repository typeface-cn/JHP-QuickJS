/*
 * ext/apcu - a real shared memory cache, the JHP counterpart of php-apcu.
 *
 * Design: one fixed size shared segment (default 2 MiB) holding a header and
 * an array of slots.  Slots are linearly probed; the whole table is protected
 * by a spin lock that lives inside the segment so it works across worker
 * processes.  Values up to 1008 bytes are stored inline - large objects belong
 * in a file/session cache, exactly like APCu's "not for big data" contract.
 */
#include "jhp_ext.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  include <windows.h>
#else
#  include <fcntl.h>
#  include <sys/mman.h>
#  include <sys/stat.h>
#  include <unistd.h>
#endif

#define APCU_MAGIC 0x41504355u  /* "APCU" */
#define APCU_VERSION 3u
#define APCU_KEY_MAX 63
#define APCU_VAL_MAX 1008
#define APCU_SHM_NAME "jhp_apcu_shared_v1"

enum { APCU_EMPTY = 0, APCU_USED = 1, APCU_FREE = 2 };
enum { APCU_T_STRING = 1, APCU_T_INT = 2, APCU_T_DOUBLE = 3, APCU_T_BOOL = 4 };

typedef struct {
    unsigned char  state;
    unsigned char  type;
    unsigned short klen;
    unsigned int   hash;
    long long      expire_ms;
    unsigned int   vlen;
    char           key[APCU_KEY_MAX + 1];
    unsigned char  value[APCU_VAL_MAX];
} apcu_slot;

typedef struct {
    unsigned int magic;
    unsigned int version;
    unsigned int capacity;
    unsigned int lock;
    long long    hits;
    long long    misses;
    long long    inserts;
    long long    entries;
    unsigned int shm_size;
} apcu_header;

static apcu_header *g_hdr = NULL;
static apcu_slot   *g_slots = NULL;
static void        *g_base = NULL;
static size_t       g_size = 0;
static int          g_ready = 0;

#ifdef _WIN32
static HANDLE g_map = NULL;
#else
static int g_fd = -1;
#endif

/* --------------------------------------------------------------- */
/* shared memory                                                   */
/* --------------------------------------------------------------- */
static void spin_lock(void)
{
#ifdef _WIN32
    while (InterlockedCompareExchange((volatile LONG *)&g_hdr->lock, 1, 0) != 0)
        Sleep(0);
#else
    while (__atomic_exchange_n(&g_hdr->lock, 1u, __ATOMIC_ACQUIRE) != 0) {
        /* spin */
    }
#endif
}

static void spin_unlock(void)
{
#ifdef _WIN32
    InterlockedExchange((volatile LONG *)&g_hdr->lock, 0);
#else
    __atomic_store_n(&g_hdr->lock, 0u, __ATOMIC_RELEASE);
#endif
}

static int shm_attach(size_t size)
{
#ifdef _WIN32
    g_map = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE,
                               (DWORD)(size >> 32), (DWORD)(size & 0xffffffffu), APCU_SHM_NAME);
    if (!g_map)
        return -1;
    g_base = MapViewOfFile(g_map, FILE_MAP_ALL_ACCESS, 0, 0, size);
    if (!g_base) {
        CloseHandle(g_map);
        g_map = NULL;
        return -1;
    }
#else
    g_fd = shm_open("/" APCU_SHM_NAME, O_RDWR | O_CREAT, 0600);
    if (g_fd >= 0) {
        if (ftruncate(g_fd, (off_t)size) == 0) {
            g_base = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, g_fd, 0);
            if (g_base == MAP_FAILED)
                g_base = NULL;
        }
    }
    if (!g_base) {
        g_base = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_ANONYMOUS | MAP_SHARED, -1, 0);
        if (g_base == MAP_FAILED)
            g_base = NULL;
    }
    if (!g_base)
        return -1;
#endif
    g_size = size;
    g_hdr = (apcu_header *)g_base;
    if (g_hdr->magic != APCU_MAGIC || g_hdr->version != APCU_VERSION ||
        g_hdr->shm_size != (unsigned int)size) {
        memset(g_base, 0, size);
        g_hdr->magic = APCU_MAGIC;
        g_hdr->version = APCU_VERSION;
        g_hdr->shm_size = (unsigned int)size;
        g_hdr->capacity = (unsigned int)((size - sizeof(apcu_header)) / sizeof(apcu_slot));
    }
    g_slots = (apcu_slot *)((char *)g_base + sizeof(apcu_header));
    g_ready = 1;
    return 0;
}

static void shm_detach(void)
{
    if (!g_base)
        return;
#ifdef _WIN32
    UnmapViewOfFile(g_base);
    if (g_map)
        CloseHandle(g_map);
    g_map = NULL;
#else
    munmap(g_base, g_size);
    if (g_fd >= 0)
        close(g_fd);
    g_fd = -1;
#endif
    g_base = NULL;
    g_hdr = NULL;
    g_slots = NULL;
    g_ready = 0;
}

/* --------------------------------------------------------------- */
/* table                                                           */
/* --------------------------------------------------------------- */
static unsigned int hash_key(const char *k, size_t len)
{
    unsigned int h = 2166136261u;
    size_t i;
    for (i = 0; i < len; i++) {
        h ^= (unsigned char)k[i];
        h *= 16777619u;
    }
    return h ? h : 1;
}

static apcu_slot *slot_find(const char *key, size_t klen, unsigned int h, int create)
{
    unsigned int cap = g_hdr->capacity, i;
    unsigned int pos = h % cap;
    apcu_slot *free_slot = NULL;
    long long now = jhp_now_ms();

    for (i = 0; i < cap; i++) {
        apcu_slot *s = &g_slots[(pos + i) % cap];
        if (s->state != APCU_USED) {
            if (!free_slot)
                free_slot = s;
            /* an empty slot terminates the cluster, a tombstone does not */
            if (s->state == APCU_EMPTY)
                break;
            continue;
        }
        if (s->hash == h && s->klen == klen && !memcmp(s->key, key, klen)) {
            if (s->expire_ms > 0 && s->expire_ms < now) {
                s->state = APCU_FREE;
                if (g_hdr->entries > 0)
                    g_hdr->entries--;
                return create ? s : NULL;
            }
            return s;
        }
    }
    if (create && free_slot)
        return free_slot;
    return NULL;
}

static void slot_write(apcu_slot *s, const char *key, size_t klen, unsigned int h,
                       const void *data, size_t len, int type, long long ttl)
{
    int is_new = (s->state != APCU_USED);
    s->state = APCU_USED;
    s->type = (unsigned char)type;
    s->klen = (unsigned short)klen;
    s->hash = h;
    s->expire_ms = ttl > 0 ? jhp_now_ms() + ttl : 0;
    s->vlen = (unsigned int)len;
    memcpy(s->key, key, klen);
    s->key[klen] = '\0';
    if (len)
        memcpy(s->value, data, len);
    if (is_new)
        g_hdr->entries++;
    g_hdr->inserts++;
}

/* --------------------------------------------------------------- */
/* JS wrappers                                                     */
/* --------------------------------------------------------------- */
static JSValue js_store(jhp_args *a)
{
    const char *key;
    size_t klen = 0, vlen = 0;
    long long ttl = 0;
    apcu_slot *s;
    unsigned int h;

    if (!g_ready || a->argc < 2)
        return jhp_ret_bool(a, 0);
    key = jhp_arg_string(a, 0, &klen);
    if (!key || klen == 0 || klen > APCU_KEY_MAX)
        return jhp_ret_bool(a, 0);
    if (a->argc >= 3)
        ttl = jhp_arg_int(a, 2, 0) * 1000;
    h = hash_key(key, klen);

    if (JS_IsBool(a->argv[1])) {
        int v = JS_ToBool(a->ctx, a->argv[1]);
        unsigned char b = (unsigned char)(v ? 1 : 0);
        spin_lock();
        s = slot_find(key, klen, h, 1);
        if (s) slot_write(s, key, klen, h, &b, 1, APCU_T_BOOL, ttl);
        spin_unlock();
        return jhp_ret_bool(a, s != NULL);
    }
    if (JS_IsNumber(a->argv[1])) {
        int64_t iv = 0;
        double dv = 0;
        JS_ToFloat64(a->ctx, &dv, a->argv[1]);
        if (JS_ToInt64(a->ctx, &iv, a->argv[1]) == 0 && (double)iv == dv) {
            spin_lock();
            s = slot_find(key, klen, h, 1);
            if (s) slot_write(s, key, klen, h, &iv, sizeof(iv), APCU_T_INT, ttl);
            spin_unlock();
            return jhp_ret_bool(a, s != NULL);
        }
        spin_lock();
        s = slot_find(key, klen, h, 1);
        if (s) slot_write(s, key, klen, h, &dv, sizeof(dv), APCU_T_DOUBLE, ttl);
        spin_unlock();
        return jhp_ret_bool(a, s != NULL);
    }
    {
        const char *val;

        /* arrays and objects have no slot representation: refuse them instead of
           caching String(value) and handing back "[object Object]" later */
        if (!JS_IsString(a->argv[1]))
            return jhp_ret_bool(a, 0);
        val = jhp_arg_string(a, 1, &vlen);
        if (!val || vlen > APCU_VAL_MAX)
            return jhp_ret_bool(a, 0);
        spin_lock();
        s = slot_find(key, klen, h, 1);
        if (s) slot_write(s, key, klen, h, val, vlen, APCU_T_STRING, ttl);
        spin_unlock();
        return jhp_ret_bool(a, s != NULL);
    }
}

static JSValue js_add(jhp_args *a)
{
    const char *key;
    size_t klen = 0;
    unsigned int h;
    int exists;

    if (!g_ready || a->argc < 2)
        return jhp_ret_bool(a, 0);
    key = jhp_arg_string(a, 0, &klen);
    if (!key || !klen || klen > APCU_KEY_MAX)
        return jhp_ret_bool(a, 0);
    h = hash_key(key, klen);
    spin_lock();
    exists = slot_find(key, klen, h, 0) != NULL;
    spin_unlock();
    if (exists)
        return jhp_ret_bool(a, 0);
    return js_store(a);
}

static JSValue js_fetch(jhp_args *a)
{
    const char *key;
    size_t klen = 0;
    unsigned int h;
    apcu_slot *s;
    unsigned char local[APCU_VAL_MAX];
    unsigned int vlen = 0;
    int type = 0, found = 0;

    if (!g_ready || a->argc < 1)
        return jhp_ret_bool(a, 0);
    key = jhp_arg_string(a, 0, &klen);
    if (!key || !klen || klen > APCU_KEY_MAX)
        return jhp_ret_bool(a, 0);
    h = hash_key(key, klen);
    /* Copy under the lock: allocating a JS string may trigger a GC whose
       finalizers could re-enter the cache and deadlock the spin lock. */
    spin_lock();
    s = slot_find(key, klen, h, 0);
    if (s) {
        g_hdr->hits++;
        type = s->type;
        vlen = s->vlen;
        if (vlen > sizeof(local))
            vlen = 0;
        if (vlen)
            memcpy(local, s->value, vlen);
        found = 1;
    } else {
        g_hdr->misses++;
    }
    spin_unlock();
    if (!found)
        return jhp_ret_bool(a, 0);

    switch (type) {
    case APCU_T_STRING:
        return JS_NewStringLen(a->ctx, (const char *)local, vlen);
    case APCU_T_INT: {
        int64_t v = 0;
        if (vlen == sizeof(v))
            memcpy(&v, local, sizeof(v));
        return JS_NewInt64(a->ctx, v);
    }
    case APCU_T_DOUBLE: {
        double d = 0;
        if (vlen == sizeof(d))
            memcpy(&d, local, sizeof(d));
        return JS_NewFloat64(a->ctx, d);
    }
    case APCU_T_BOOL:
        return vlen && local[0] ? JS_TRUE : JS_FALSE;
    default:
        return JS_NULL;
    }
}

static JSValue js_delete(jhp_args *a)
{
    const char *key;
    size_t klen = 0;
    unsigned int h;
    apcu_slot *s;

    if (!g_ready || a->argc < 1)
        return jhp_ret_bool(a, 0);
    key = jhp_arg_string(a, 0, &klen);
    if (!key || !klen || klen > APCU_KEY_MAX)
        return jhp_ret_bool(a, 0);
    h = hash_key(key, klen);
    spin_lock();
    s = slot_find(key, klen, h, 0);
    if (s) {
        s->state = APCU_FREE;
        if (g_hdr->entries > 0)
            g_hdr->entries--;
    }
    spin_unlock();
    return jhp_ret_bool(a, s != NULL);
}

static JSValue js_exists(jhp_args *a)
{
    const char *key;
    size_t klen = 0;
    apcu_slot *s;

    if (!g_ready || a->argc < 1)
        return jhp_ret_bool(a, 0);
    key = jhp_arg_string(a, 0, &klen);
    if (!key || !klen)
        return jhp_ret_bool(a, 0);
    spin_lock();
    s = slot_find(key, klen, hash_key(key, klen), 0);
    spin_unlock();
    return jhp_ret_bool(a, s != NULL);
}

static JSValue js_inc(jhp_args *a, int sign)
{
    const char *key;
    size_t klen = 0;
    long long step = 1;
    unsigned int h;
    apcu_slot *s;
    int64_t cur = 0;

    if (!g_ready || a->argc < 1)
        return jhp_ret_bool(a, 0);
    key = jhp_arg_string(a, 0, &klen);
    if (!key || !klen || klen > APCU_KEY_MAX)
        return jhp_ret_bool(a, 0);
    if (a->argc >= 2)
        step = jhp_arg_int(a, 1, 1);
    h = hash_key(key, klen);
    spin_lock();
    s = slot_find(key, klen, h, 1);
    if (!s) {
        spin_unlock();
        return jhp_ret_bool(a, 0);
    }
    if (s->state == APCU_USED && s->type == APCU_T_INT && s->vlen == sizeof(int64_t))
        memcpy(&cur, s->value, sizeof(cur));
    cur += sign * step;
    {
        char ktmp[APCU_KEY_MAX + 1];
        memcpy(ktmp, key, klen);
        ktmp[klen] = '\0';
        slot_write(s, ktmp, klen, h, &cur, sizeof(cur), APCU_T_INT, 0);
    }
    spin_unlock();
    return jhp_ret_int(a, cur);
}

static JSValue js_inc_cb(jhp_args *a) { return js_inc(a, 1); }
static JSValue js_dec_cb(jhp_args *a) { return js_inc(a, -1); }

static JSValue js_clear(jhp_args *a)
{
    if (!g_ready)
        return jhp_ret_bool(a, 0);
    spin_lock();
    memset(g_slots, 0, sizeof(apcu_slot) * g_hdr->capacity);
    g_hdr->entries = 0;
    spin_unlock();
    return jhp_ret_bool(a, 1);
}

static JSValue js_cache_info(jhp_args *a)
{
    JSValue o;
    if (!g_ready)
        return jhp_ret_bool(a, 0);
    o = JS_NewObject(a->ctx);
    JS_SetPropertyStr(a->ctx, o, "num_slots", JS_NewInt64(a->ctx, g_hdr->capacity));
    JS_SetPropertyStr(a->ctx, o, "num_entries", JS_NewInt64(a->ctx, g_hdr->entries));
    JS_SetPropertyStr(a->ctx, o, "hits", JS_NewInt64(a->ctx, g_hdr->hits));
    JS_SetPropertyStr(a->ctx, o, "misses", JS_NewInt64(a->ctx, g_hdr->misses));
    JS_SetPropertyStr(a->ctx, o, "inserts", JS_NewInt64(a->ctx, g_hdr->inserts));
    JS_SetPropertyStr(a->ctx, o, "memory_size", JS_NewInt64(a->ctx, (int64_t)g_size));
    return o;
}

static JSValue js_sma_info(jhp_args *a)
{
    JSValue o = JS_NewObject(a->ctx);
    JS_SetPropertyStr(a->ctx, o, "num_seg", JS_NewInt32(a->ctx, 1));
    JS_SetPropertyStr(a->ctx, o, "seg_size", JS_NewInt64(a->ctx, (int64_t)g_size));
    JS_SetPropertyStr(a->ctx, o, "avail_mem",
                      JS_NewInt64(a->ctx, (int64_t)(g_size - sizeof(apcu_header))));
    return o;
}

static JSValue js_enabled(jhp_args *a)
{
    return jhp_ret_bool(a, g_ready);
}

/* --------------------------------------------------------------- */
/* module plumbing                                                 */
/* --------------------------------------------------------------- */
static int apcu_module_startup(void)
{
    long long size = 2 * 1024 * 1024;

    /* jhp.apcu.shm_size: bytes, may use K/M suffix */
    {
        char buf[32];
        const char *v = NULL;
        v = jhp_ini_get("jhp.apcu.shm_size", NULL);
        if (v && *v) {
            char *end = NULL;
            long long n = strtoll(v, &end, 10);
            if (end && (*end == 'M' || *end == 'm'))
                n *= 1024 * 1024;
            else if (end && (*end == 'K' || *end == 'k'))
                n *= 1024;
            if (n > 0)
                size = n;
        }
        (void)buf;
    }
    if (size < 262144)
        size = 262144;
    if (shm_attach((size_t)size) != 0) {
        fprintf(stderr, "jhp_apcu: cannot create shared memory segment\n");
        return -1;
    }
    return 0;
}

static void apcu_module_shutdown(void)
{
    shm_detach();
}

static const jhp_function_entry apcu_functions[] = {
    { "apcu_store", js_store, 3 },
    { "apcu_add", js_add, 3 },
    { "apcu_fetch", js_fetch, 1 },
    { "apcu_delete", js_delete, 1 },
    { "apcu_exists", js_exists, 1 },
    { "apcu_inc", js_inc_cb, 2 },
    { "apcu_dec", js_dec_cb, 2 },
    { "apcu_clear_cache", js_clear, 0 },
    { "apcu_cache_info", js_cache_info, 0 },
    { "apcu_sma_info", js_sma_info, 0 },
    { "apcu_enabled", js_enabled, 0 },
    { NULL, NULL, 0 }
};

static jhp_module apcu_module = {
    JHP_MODULE_ABI,
    "jhp_apcu",
    "1.0.0",
    apcu_module_startup,
    NULL,
    NULL,
    apcu_module_shutdown,
    apcu_functions,
    { 0, 0, 0, 0 }
};

JHP_EXT_ENTRY(apcu_module)
