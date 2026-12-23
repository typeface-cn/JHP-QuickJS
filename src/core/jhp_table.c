#include "jhp_table.h"

#include <stdlib.h>
#include <string.h>

static uint32_t fnv1a(const char *s)
{
    uint32_t h = 2166136261u;
    while (*s) {
        h ^= (unsigned char)*s++;
        h *= 16777619u;
    }
    return h;
}

static char *dup_str(const char *s, size_t n)
{
    char *p = (char *)malloc(n + 1);
    if (!p)
        return NULL;
    memcpy(p, s, n);
    p[n] = '\0';
    return p;
}

void jhp_table_init(jhp_table *t)
{
    memset(t, 0, sizeof(*t));
}

void jhp_table_free(jhp_table *t)
{
    size_t i;
    for (i = 0; i < t->count; i++) {
        free(t->items[i].key);
        free(t->items[i].value);
    }
    free(t->items);
    free(t->index);
    memset(t, 0, sizeof(*t));
}

static int table_rehash(jhp_table *t, size_t new_cap)
{
    int32_t *idx;
    size_t i;

    idx = (int32_t *)malloc(new_cap * sizeof(int32_t));
    if (!idx)
        return -1;
    for (i = 0; i < new_cap; i++)
        idx[i] = -1;
    for (i = 0; i < t->count; i++) {
        size_t pos = t->items[i].hash & (new_cap - 1);
        while (idx[pos] >= 0)
            pos = (pos + 1) & (new_cap - 1);
        idx[pos] = (int32_t)i;
    }
    free(t->index);
    t->index = idx;
    t->index_cap = new_cap;
    return 0;
}

static int32_t table_find(const jhp_table *t, const char *key, uint32_t h)
{
    size_t pos;
    if (!t->index_cap)
        return -1;
    pos = h & (t->index_cap - 1);
    for (;;) {
        int32_t slot = t->index[pos];
        if (slot < 0)
            return -1;
        if (t->items[slot].hash == h && strcmp(t->items[slot].key, key) == 0)
            return slot;
        pos = (pos + 1) & (t->index_cap - 1);
    }
}

int jhp_table_set_len(jhp_table *t, const char *key, const char *value, size_t vlen)
{
    uint32_t h;
    int32_t found;
    char *copy;

    if (!key)
        return -1;
    h = fnv1a(key);
    found = table_find(t, key, h);
    if (found >= 0) {
        char *v = dup_str(value ? value : "", value ? vlen : 0);
        if (!v)
            return -1;
        free(t->items[found].value);
        t->items[found].value = v;
        return 0;
    }
    if (t->count + 1 > t->cap) {
        size_t ncap = t->cap ? t->cap * 2 : 16;
        jhp_kv *ni = (jhp_kv *)realloc(t->items, ncap * sizeof(jhp_kv));
        if (!ni)
            return -1;
        t->items = ni;
        t->cap = ncap;
    }
    copy = dup_str(key, strlen(key));
    if (!copy)
        return -1;
    t->items[t->count].key = copy;
    t->items[t->count].value = dup_str(value ? value : "", value ? vlen : 0);
    t->items[t->count].hash = h;
    if (!t->items[t->count].value) {
        free(copy);
        return -1;
    }
    t->count++;
    if (t->count * 2 >= t->index_cap) {
        size_t ncap = t->index_cap ? t->index_cap * 2 : 32;
        if (table_rehash(t, ncap) != 0)
            return -1;
    } else {
        size_t pos = h & (t->index_cap - 1);
        while (t->index[pos] >= 0)
            pos = (pos + 1) & (t->index_cap - 1);
        t->index[pos] = (int32_t)(t->count - 1);
    }
    return 0;
}

int jhp_table_set(jhp_table *t, const char *key, const char *value)
{
    return jhp_table_set_len(t, key, value, value ? strlen(value) : 0);
}

const char *jhp_table_get(const jhp_table *t, const char *key)
{
    int32_t slot;
    if (!t || !key)
        return NULL;
    slot = table_find(t, key, fnv1a(key));
    return slot >= 0 ? t->items[slot].value : NULL;
}

size_t jhp_table_count(const jhp_table *t)
{
    return t ? t->count : 0;
}

const char *jhp_table_key_at(const jhp_table *t, size_t i)
{
    return (t && i < t->count) ? t->items[i].key : NULL;
}

const char *jhp_table_value_at(const jhp_table *t, size_t i)
{
    return (t && i < t->count) ? t->items[i].value : NULL;
}
